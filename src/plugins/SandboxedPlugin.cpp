#include "freestudio/plugins/SandboxedPlugin.hpp"

#include "Process.hpp"
#include "freestudio/plugins/SandboxProtocol.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace freestudio::plugins {

using sandbox::SharedBlock;

std::string_view toString(SandboxState s)
{
    switch (s) {
    case SandboxState::NotStarted: return "not started";
    case SandboxState::Running: return "running";
    case SandboxState::Crashed: return "crashed";
    case SandboxState::Hung: return "hung";
    }
    return "?";
}

namespace {

std::int64_t monotonicNs()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

timespec toTimespec(std::int64_t ns)
{
    return {static_cast<time_t>(ns / 1'000'000'000), static_cast<long>(ns % 1'000'000'000)};
}

const char* kHex = "0123456789abcdef";

} // namespace

namespace sandbox {

std::string hexEncode(const std::string& in)
{
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        out += kHex[c >> 4];
        out += kHex[c & 15];
    }
    return out;
}

std::optional<std::string> hexDecode(std::string_view in)
{
    if (in.size() % 2)
        return std::nullopt;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(in.size() / 2);
    for (std::size_t i = 0; i < in.size(); i += 2) {
        const int hi = val(in[i]), lo = val(in[i + 1]);
        if (hi < 0 || lo < 0)
            return std::nullopt;
        out += static_cast<char>(hi * 16 + lo);
    }
    return out;
}

} // namespace sandbox

using sandbox::hexDecode;
using sandbox::hexEncode;

// ===========================================================================
// DAW side
// ===========================================================================

SandboxedPlugin::SandboxedPlugin(SandboxOptions options) : options_(std::move(options)) {}

SandboxedPlugin::~SandboxedPlugin() { stopHost(); }

bool SandboxedPlugin::startHost(std::string& error)
{
    shmFd_ = memfd_create("freestudio-plugin", MFD_CLOEXEC);
    if (shmFd_ < 0 || ftruncate(shmFd_, sizeof(SharedBlock)) != 0) {
        error = std::string("shared memory: ") + std::strerror(errno);
        return false;
    }
    void* mem = mmap(nullptr, sizeof(SharedBlock), PROT_READ | PROT_WRITE, MAP_SHARED, shmFd_, 0);
    if (mem == MAP_FAILED) {
        error = std::string("mmap: ") + std::strerror(errno);
        return false;
    }
    // Lock the block in RAM so the audio thread never page-faults on it (best effort: may fail
    // without the audio group's memlock limit).
    mlock(mem, sizeof(SharedBlock));
    std::memset(mem, 0, sizeof(SharedBlock));
    shared_ = static_cast<SharedBlock*>(mem);
    shared_->magic = sandbox::kMagic;
    shared_->version = sandbox::kVersion;
    sem_init(&shared_->toHost, 1, 0);
    sem_init(&shared_->toEngine, 1, 0);

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
        error = std::string("socketpair: ") + std::strerror(errno);
        return false;
    }
    controlFd_ = sv[0];
    pid_ = detail::spawn({options_.helperPath, "--sandbox"}, {{shmFd_, sandbox::kShmFd}, {sv[1], sandbox::kControlFd}});
    close(sv[1]);
    if (pid_ < 0) {
        error = "could not start " + options_.helperPath;
        return false;
    }
    seq_ = 0;
    missedSinceNs_ = 0;
    hangRequested_ = false;
    stopping_ = false;
    readBuffer_.clear();
    state_ = SandboxState::Running;
    watchdog_ = std::thread([this, pid = pid_] { watch(pid); });
    return true;
}

void SandboxedPlugin::watch(int pid)
{
    int status = 0;
    bool killed = false;
    while (true) {
        const int r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR))
            break;
        if (hangRequested_.load() && !killed) {
            kill(pid, SIGKILL);
            killed = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!stopping_.load()) {
        if (killed) {
            markFailed(SandboxState::Hung, "stopped responding for more than " +
                                               std::to_string(options_.hangTimeoutMs) + " ms and was stopped");
        } else {
            detail::RunResult rr;
            rr.exited = WIFEXITED(status);
            rr.exitCode = rr.exited ? WEXITSTATUS(status) : 0;
            rr.signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
            markFailed(SandboxState::Crashed, rr.exited && rr.exitCode == 0 ? std::string("host process exited")
                                                                            : detail::describeFailure(rr, 0));
        }
    }
    exited_ = true;
    if (shared_)
        sem_post(&shared_->toEngine);  // wake the audio thread if it is waiting on us
}

void SandboxedPlugin::markFailed(SandboxState s, std::string reason)
{
    {
        std::lock_guard lock(reasonMutex_);
        failureReason_ = std::move(reason);
    }
    state_ = s;
}

std::string SandboxedPlugin::failureReason() const
{
    std::lock_guard lock(reasonMutex_);
    return failureReason_;
}

void SandboxedPlugin::stopHost()
{
    if (pid_ > 0) {
        stopping_ = true;
        const auto prev = state_.exchange(SandboxState::NotStarted);
        // Wait for any process() call still inside the shared block (bounded by blockTimeoutMs).
        while (inProcess_.load() != 0)
            std::this_thread::yield();
        if (prev == SandboxState::Running) {
            std::string reply, err;
            const int saved = options_.controlTimeoutMs;
            options_.controlTimeoutMs = 500;
            request("quit", reply, err);
            options_.controlTimeoutMs = saved;
        }
        shared_->quit = 1;
        sem_post(&shared_->toHost);
        for (int i = 0; i < 100 && !exited_.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!exited_.load())
            kill(pid_, SIGKILL);
        if (watchdog_.joinable())
            watchdog_.join();
        pid_ = -1;
        exited_ = false;
    }
    if (controlFd_ >= 0)
        close(controlFd_);
    controlFd_ = -1;
    if (shared_) {
        sem_destroy(&shared_->toHost);
        sem_destroy(&shared_->toEngine);
        munmap(shared_, sizeof(SharedBlock));
    }
    shared_ = nullptr;
    if (shmFd_ >= 0)
        close(shmFd_);
    shmFd_ = -1;
}

bool SandboxedPlugin::request(const std::string& line, std::string& reply, std::string& error)
{
    if (controlFd_ < 0) {
        error = "plugin host is not running";
        return false;
    }
    const std::string msg = line + "\n";
    std::size_t sent = 0;
    while (sent < msg.size()) {
        const auto n = send(controlFd_, msg.data() + sent, msg.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            error = "plugin host connection lost";
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options_.controlTimeoutMs);
    while (true) {
        const auto nl = readBuffer_.find('\n');
        if (nl != std::string::npos) {
            reply = readBuffer_.substr(0, nl);
            readBuffer_.erase(0, nl + 1);
            if (reply.rfind("ok", 0) == 0) {
                reply = reply.size() > 3 ? reply.substr(3) : std::string{};
                return true;
            }
            error = reply.size() > 4 ? unescapeField(reply.substr(4)) : "plugin host error";
            return false;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            error = "plugin host did not answer in time";
            return false;
        }
        pollfd p{controlFd_, POLLIN, 0};
        const int r = poll(&p, 1, static_cast<int>(std::min<long long>(left, 100)));
        if (r < 0 && errno != EINTR) {
            error = "plugin host connection lost";
            return false;
        }
        if (r > 0) {
            char buf[65536];
            const auto n = read(controlFd_, buf, sizeof buf);
            if (n <= 0) {
                error = "plugin host connection lost";
                return false;
            }
            readBuffer_.append(buf, static_cast<std::size_t>(n));
        }
    }
}

bool SandboxedPlugin::load(PluginFormat format, const std::string& id, const std::string& path, std::string& error)
{
    std::lock_guard lock(mutex_);
    if (pid_ < 0 && !startHost(error))
        return false;
    std::string reply;
    // A yabridge plugin starts Wine on its first load, which can take tens of seconds.
    const int savedTimeout = options_.controlTimeoutMs;
    if (isYabridgePath(path))
        options_.controlTimeoutMs = std::max(savedTimeout, 60000);
    const bool ok =
        request("load\t" + std::string(toString(format)) + "\t" + escapeField(id) + "\t" + escapeField(path), reply, error);
    options_.controlTimeoutMs = savedTimeout;
    if (!ok)
        return false;
    auto info = deserialize(reply);
    if (!info) {
        error = "bad reply from plugin host";
        return false;
    }
    info_ = std::move(*info);
    isInstrument_ = info_->kind == PluginKind::Instrument;
    format_ = format;
    id_ = id;
    path_ = path;
    return true;
}

bool SandboxedPlugin::activate(double sampleRate, std::uint32_t maxFrames, std::string& error)
{
    std::lock_guard lock(mutex_);
    if (maxFrames > sandbox::kMaxFrames) {
        error = "buffer size above " + std::to_string(sandbox::kMaxFrames) + " frames is not supported";
        return false;
    }
    std::string reply;
    if (!request("activate\t" + std::to_string(sampleRate) + "\t" + std::to_string(maxFrames), reply, error))
        return false;
    sampleRate_ = sampleRate;
    maxFrames_ = maxFrames;
    return true;
}

std::optional<PluginInfo> SandboxedPlugin::info() const
{
    std::lock_guard lock(mutex_);
    return info_;
}

std::vector<ParamInfo> SandboxedPlugin::parameters(std::string& error)
{
    std::lock_guard lock(mutex_);
    std::vector<ParamInfo> out;
    std::string reply;
    if (!request("params", reply, error))
        return out;
    const auto f = splitTabs(reply);
    // count, then 6 fields per parameter: id name min max default stepped
    for (std::size_t i = 1; i + 6 <= f.size(); i += 6) {
        ParamInfo p;
        p.id = static_cast<std::uint32_t>(std::stoul(f[i]));
        p.name = f[i + 1];
        p.minValue = std::stod(f[i + 2]);
        p.maxValue = std::stod(f[i + 3]);
        p.defaultValue = std::stod(f[i + 4]);
        p.stepped = f[i + 5] == "1";
        out.push_back(std::move(p));
    }
    return out;
}

std::optional<double> SandboxedPlugin::parameterValue(std::uint32_t id)
{
    std::lock_guard lock(mutex_);
    std::string reply, error;
    if (!request("get\t" + std::to_string(id), reply, error))
        return std::nullopt;
    return std::stod(reply);
}

std::optional<std::string> SandboxedPlugin::saveState()
{
    std::lock_guard lock(mutex_);
    std::string reply, error;
    if (state_ != SandboxState::Running || !request("save", reply, error))
        return lastState_;  // a crashed plugin still saves with the project: its last known state
    auto blob = hexDecode(reply);
    if (blob)
        lastState_ = blob;
    return lastState_;
}

bool SandboxedPlugin::loadState(const std::string& blob, std::string& error)
{
    std::lock_guard lock(mutex_);
    lastState_ = blob;
    std::string reply;
    return request("restore\t" + hexEncode(blob), reply, error);
}

bool SandboxedPlugin::restart(std::string& error)
{
    std::lock_guard lock(mutex_);
    if (!info_) {
        error = "nothing was loaded";
        return false;
    }
    stopHost();
    if (!startHost(error))
        return false;
    std::string reply;
    if (!request("load\t" + std::string(toString(format_)) + "\t" + escapeField(id_) + "\t" + escapeField(path_), reply, error))
        return false;
    if (lastState_ && !request("restore\t" + hexEncode(*lastState_), reply, error))
        return false;
    if (sampleRate_ > 0 &&
        !request("activate\t" + std::to_string(sampleRate_) + "\t" + std::to_string(maxFrames_), reply, error))
        return false;
    return true;
}

bool SandboxedPlugin::setParameter(std::uint32_t id, double value) noexcept
{
    const auto head = paramHead_.load(std::memory_order_relaxed);
    const auto next = (head + 1) % kParamQueue;
    if (next == paramTail_.load(std::memory_order_acquire))
        return false;
    paramQueue_[head] = {id, value};
    paramHead_.store(next, std::memory_order_release);
    return true;
}

void SandboxedPlugin::fallback(const ProcessBlock& b) noexcept
{
    for (int c = 0; c < 2; ++c) {
        if (!isInstrument_.load(std::memory_order_relaxed) && b.inputs)
            std::memmove(b.outputs[c], b.inputs[c], b.frames * sizeof(float));  // bypass: dry signal
        else
            std::memset(b.outputs[c], 0, b.frames * sizeof(float));
    }
}

void SandboxedPlugin::process(const ProcessBlock& b) noexcept
{
    struct Guard {
        std::atomic<int>& n;
        explicit Guard(std::atomic<int>& c) : n(c) { n.fetch_add(1); }
        ~Guard() { n.fetch_sub(1); }
    } guard(inProcess_);

    if (state_.load() != SandboxState::Running || b.frames > sandbox::kMaxFrames || !shared_) {
        fallback(b);
        return;
    }
    SharedBlock& sh = *shared_;
    for (int c = 0; c < 2; ++c) {
        if (b.inputs)
            std::memcpy(sh.in[c], b.inputs[c], b.frames * sizeof(float));
        else
            std::memset(sh.in[c], 0, b.frames * sizeof(float));
    }
    sh.frames = b.frames;
    sh.midiCount = std::min(b.midiCount, sandbox::kMaxMidi);
    if (sh.midiCount)
        std::memcpy(sh.midi, b.midi, sh.midiCount * sizeof(MidiEvent));
    std::uint32_t pc = 0;
    for (; pc < b.paramCount && pc < sandbox::kMaxParams; ++pc)
        sh.params[pc] = b.params[pc];
    auto tail = paramTail_.load(std::memory_order_relaxed);
    while (pc < sandbox::kMaxParams && tail != paramHead_.load(std::memory_order_acquire)) {
        sh.params[pc++] = {0, paramQueue_[tail].id, paramQueue_[tail].value};
        tail = (tail + 1) % kParamQueue;
    }
    paramTail_.store(tail, std::memory_order_release);
    sh.paramCount = pc;
    sh.transportPlaying = b.transportPlaying ? 1u : 0u;
    sh.tempoBpm = b.tempoBpm;

    const std::uint64_t seq = ++seq_;
    sh.requestSeq.store(seq, std::memory_order_release);
    sem_post(&sh.toHost);

    const std::int64_t now = monotonicNs();
    const timespec deadline = toTimespec(now + std::int64_t(options_.blockTimeoutMs) * 1'000'000);
    while (true) {
        const int rc = sem_clockwait(&sh.toEngine, CLOCK_MONOTONIC, &deadline);
        if (state_.load() != SandboxState::Running) {
            fallback(b);
            return;
        }
        if (rc == 0) {
            if (sh.doneSeq.load(std::memory_order_acquire) < seq)
                continue;  // a late reply to an earlier block; keep waiting for ours
            for (int c = 0; c < 2; ++c)
                std::memcpy(b.outputs[c], sh.out[c], b.frames * sizeof(float));
            missedSinceNs_ = 0;
            return;
        }
        if (errno == EINTR)
            continue;
        // Timed out: this block is lost (dry/silent). If it keeps happening, call it a hang and
        // let the watchdog kill the process; the audio thread never kills or logs itself.
        const auto t = monotonicNs();
        if (missedSinceNs_ == 0)
            missedSinceNs_ = t;
        else if (t - missedSinceNs_ > std::int64_t(options_.hangTimeoutMs) * 1'000'000)
            hangRequested_ = true;
        fallback(b);
        return;
    }
}

} // namespace freestudio::plugins
