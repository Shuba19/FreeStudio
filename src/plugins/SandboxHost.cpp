// The plugin side of the sandbox: runs inside freestudio-plugin-host, one plugin per process.
#include "freestudio/plugins/HostProcess.hpp"
#include "freestudio/plugins/SandboxProtocol.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <thread>
#include <unistd.h>

namespace freestudio::plugins {

using sandbox::SharedBlock;

namespace {

struct HostState {
    SharedBlock* shared = nullptr;
    std::unique_ptr<PluginInstance> plugin;
    std::mutex pluginMutex;          // main thread holds it while (re)activating or restoring state
    std::atomic<bool> active{false};
};

void audioLoop(HostState& hs)
{
    // Best effort real-time priority. Works with rtkit/limits.conf set up for audio; otherwise
    // we stay SCHED_OTHER and the DAW's deadline still protects the session.
    sched_param sp{};
    sp.sched_priority = 70;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    SharedBlock& sh = *hs.shared;
    float* inputs[2] = {sh.in[0], sh.in[1]};
    float* outputs[2] = {sh.out[0], sh.out[1]};
    while (true) {
        if (sem_wait(&sh.toHost) != 0) {
            if (errno == EINTR)
                continue;
            return;
        }
        if (sh.quit.load())
            return;
        const auto seq = sh.requestSeq.load(std::memory_order_acquire);
        const std::uint32_t frames = std::min(sh.frames, sandbox::kMaxFrames);

        std::unique_lock lock(hs.pluginMutex, std::try_to_lock);
        if (lock.owns_lock() && hs.active.load() && hs.plugin) {
            ProcessBlock b;
            b.frames = frames;
            b.inputs = inputs;
            b.outputs = outputs;
            b.midi = sh.midi;
            b.midiCount = std::min(sh.midiCount, sandbox::kMaxMidi);
            b.params = sh.params;
            b.paramCount = std::min(sh.paramCount, sandbox::kMaxParams);
            b.transportPlaying = sh.transportPlaying != 0;
            b.tempoBpm = sh.tempoBpm;
            hs.plugin->process(b);
        } else {
            for (auto* o : outputs)
                std::memset(o, 0, frames * sizeof(float));
        }
        lock = {};
        sh.doneSeq.store(seq, std::memory_order_release);
        sem_post(&sh.toEngine);
    }
}

void reply(int fd, const std::string& line)
{
    const std::string msg = line + "\n";
    std::size_t sent = 0;
    while (sent < msg.size()) {
        const auto n = write(fd, msg.data() + sent, msg.size() - sent);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return;
        sent += static_cast<std::size_t>(n);
    }
}

std::string fmt(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

/// Returns false when the host should exit.
bool handle(HostState& hs, int fd, const std::string& line)
{
    const auto f = splitTabs(line);
    if (f.empty())
        return true;
    const std::string& cmd = f[0];
    auto err = [&](const std::string& m) { reply(fd, "err\t" + escapeField(m)); };

    if (cmd == "quit") {
        reply(fd, "ok");
        return false;
    }
    if (cmd == "load" && f.size() >= 4) {
        auto format = parseFormat(f[1]);
        if (!format)
            return err("unknown format"), true;
        std::string error;
        bool ok = false;
        {
            std::lock_guard lock(hs.pluginMutex);
            hs.active = false;
            hs.plugin.reset();
            hs.plugin = loadPlugin(*format, f[2], f[3], error);
            ok = hs.plugin != nullptr;
        }
        // Reply only after the lock is released (here and below): the DAW may send the next
        // audio block the moment it reads "ok", and the audio loop skips blocks while the main
        // thread holds the plugin. Replying under the lock made the first block after
        // load/activate/restore come back silent now and then.
        if (!ok)
            return err(error), true;
        reply(fd, "ok\t" + serialize(hs.plugin->info()));
        return true;
    }
    if (!hs.plugin)
        return err("no plugin loaded"), true;

    if (cmd == "activate" && f.size() >= 3) {
        std::string error;
        bool ok = false;
        {
            std::lock_guard lock(hs.pluginMutex);
            hs.active = false;
            ok = hs.plugin->activate(std::stod(f[1]), static_cast<std::uint32_t>(std::stoul(f[2])), error);
            hs.active = ok;
        }
        if (!ok)
            return err(error), true;
        reply(fd, "ok");
    } else if (cmd == "params") {
        const auto params = hs.plugin->parameters();
        std::string out = "ok\t" + std::to_string(params.size());
        for (const auto& p : params)
            out += "\t" + std::to_string(p.id) + "\t" + escapeField(p.name) + "\t" + fmt(p.minValue) + "\t" +
                   fmt(p.maxValue) + "\t" + fmt(p.defaultValue) + "\t" + (p.stepped ? "1" : "0");
        reply(fd, out);
    } else if (cmd == "get" && f.size() >= 2) {
        auto v = hs.plugin->parameterValue(static_cast<std::uint32_t>(std::stoul(f[1])));
        if (!v)
            return err("unknown parameter"), true;
        reply(fd, "ok\t" + fmt(*v));
    } else if (cmd == "save") {
        auto blob = hs.plugin->saveState();
        if (!blob)
            return err("plugin has no state support"), true;
        reply(fd, "ok\t" + sandbox::hexEncode(*blob));
    } else if (cmd == "restore" && f.size() >= 2) {
        auto blob = sandbox::hexDecode(f[1]);
        bool ok = false;
        {
            std::lock_guard lock(hs.pluginMutex);
            ok = blob && hs.plugin->loadState(*blob);
        }
        if (!ok)
            return err("plugin rejected the state"), true;
        reply(fd, "ok");
    } else {
        err("unknown command: " + cmd);
    }
    return true;
}

} // namespace

int runSandboxHost()
{
    // Die with the DAW: if it crashes, nothing keeps plugin processes around.
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    signal(SIGPIPE, SIG_IGN);

    void* mem = mmap(nullptr, sizeof(SharedBlock), PROT_READ | PROT_WRITE, MAP_SHARED, sandbox::kShmFd, 0);
    if (mem == MAP_FAILED) {
        std::fprintf(stderr, "freestudio-plugin-host: no shared memory on fd %d\n", sandbox::kShmFd);
        return 2;
    }
    HostState hs;
    hs.shared = static_cast<SharedBlock*>(mem);
    if (hs.shared->magic != sandbox::kMagic || hs.shared->version != sandbox::kVersion) {
        std::fprintf(stderr, "freestudio-plugin-host: protocol mismatch (stale helper binary?)\n");
        return 2;
    }

    std::thread audio([&] { audioLoop(hs); });

    std::string buffer;
    bool running = true;
    while (running) {
        pollfd p{sandbox::kControlFd, POLLIN, 0};
        const int r = poll(&p, 1, 20);
        if (r < 0 && errno != EINTR)
            break;
        if (r > 0) {
            char buf[65536];
            const auto n = read(sandbox::kControlFd, buf, sizeof buf);
            if (n <= 0)
                break;  // the DAW closed the socket
            buffer.append(buf, static_cast<std::size_t>(n));
            std::size_t nl;
            while (running && (nl = buffer.find('\n')) != std::string::npos) {
                const std::string line = buffer.substr(0, nl);
                buffer.erase(0, nl + 1);
                running = handle(hs, sandbox::kControlFd, line);
            }
        }
        if (hs.plugin)
            hs.plugin->idle();
    }

    hs.shared->quit = 1;
    sem_post(&hs.shared->toHost);
    audio.join();
    {
        std::lock_guard lock(hs.pluginMutex);
        hs.active = false;
        if (hs.plugin)
            hs.plugin->deactivate();
        hs.plugin.reset();
    }
    return 0;
}

} // namespace freestudio::plugins
