// Live playing with plugins: `freestudio-cli plugins play`, plus `render-inst` (the same chain,
// offline, with a scripted phrase) and `doctor` (checks for Windows plugins and yabridge).
#include "plugins_live.hpp"

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioDeviceManager.hpp"
#include "freestudio/io/AudioSettings.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/plugins/PluginNode.hpp"
#include "freestudio/plugins/PluginRegistry.hpp"
#include "freestudio/plugins/PluginScanner.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"
#ifdef FREESTUDIO_HAVE_ALSA
#include "freestudio/midi/MidiBackend.hpp"
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <poll.h>
#include <string>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace freestudio;
using namespace freestudio::plugins;
namespace fs = std::filesystem;

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }

struct Chain {
    std::vector<std::unique_ptr<SandboxedPlugin>> plugins;
    SandboxedPlugin* instrument = nullptr;
    std::vector<SandboxedPlugin*> effects;
};

/// Loads (but does not activate) the plugins named by key. The first may be an instrument;
/// the rest must be effects, in signal order.
bool loadChain(const std::vector<std::string>& keys, int blockTimeoutMs, Chain& chain)
{
    PluginRegistry reg;
    reg.loadCache(PluginRegistry::defaultCachePath());
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const PluginInfo* info = reg.find(keys[i]);
        if (!info) {
            std::fprintf(stderr, "unknown plugin %s (run `plugins scan`, then `plugins list`)\n", keys[i].c_str());
            return false;
        }
        if (info->kind == PluginKind::Instrument && i > 0) {
            std::fprintf(stderr, "%s is an instrument: put it first, effects after it\n", info->name.c_str());
            return false;
        }
        SandboxOptions o;
        o.helperPath = findHostExecutable();
        o.blockTimeoutMs = blockTimeoutMs;
        auto sp = std::make_unique<SandboxedPlugin>(o);
        std::string err;
        std::printf("loading %s%s...\n", info->name.c_str(), info->bridge.empty() ? "" : " (Windows, via yabridge)");
        std::fflush(stdout);
        if (!sp->load(info->format, info->id, info->path, err)) {
            std::fprintf(stderr, "could not load %s: %s\n", info->name.c_str(), err.c_str());
            return false;
        }
        if (info->kind == PluginKind::Instrument)
            chain.instrument = sp.get();
        else
            chain.effects.push_back(sp.get());
        chain.plugins.push_back(std::move(sp));
    }
    return true;
}

/// Activates every plugin at the rate and buffer the sound card actually gave us, on the
/// non-real-time thread the backend calls prepare() from, then hands over to the graph.
class LiveCallback final : public io::AudioIoCallback {
public:
    LiveCallback(engine::AudioGraph& graph, const io::AudioConfig& cfg, Chain& chain)
        : graph_(graph, cfg.masterLeft, cfg.masterRight), chain_(chain)
    {
    }
    void prepare(double sampleRate, std::uint32_t maxFrames, std::uint32_t numInputs, std::uint32_t numOutputs) override
    {
        std::lock_guard lock(mutex_);
        error_.clear();
        for (auto& p : chain_.plugins) {
            std::string err;
            if (!p->activate(sampleRate, std::min(maxFrames, 4096u), err))
                error_ += (p->info() ? p->info()->name : std::string("plugin")) + ": " + err + "\n";
        }
        graph_.prepare(sampleRate, maxFrames, numInputs, numOutputs);
    }
    void process(const io::AudioBlock& block) noexcept override { graph_.process(block); }
    std::string error()
    {
        std::lock_guard lock(mutex_);
        return error_;
    }

private:
    io::GraphCallback graph_;
    Chain& chain_;
    std::mutex mutex_;
    std::string error_;
};

/// The computer keyboard as a piano, for playing without a MIDI keyboard (FL Studio users
/// know this as "typing keyboard to piano"). Terminals report key presses but not releases,
/// so each note lasts a fixed 300 ms.
class TypingKeyboard {
public:
    explicit TypingKeyboard(LivePluginNode& node) : node_(node) {}
    ~TypingKeyboard() { restore(); }

    bool start()
    {
        if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &saved_) != 0)
            return false;
        termios raw = saved_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        active_ = true;
        return true;
    }

    /// Reads waiting keys; returns false when the user pressed q or Esc.
    bool poll()
    {
        releaseDue();
        char c = 0;
        while (read(STDIN_FILENO, &c, 1) == 1) {
            if (c == 'q' || c == 27)
                return false;
            if (c == 'z') { octave_ = std::max(1, octave_ - 1); std::printf("octave %d\n", octave_); continue; }
            if (c == 'x') { octave_ = std::min(8, octave_ + 1); std::printf("octave %d\n", octave_); continue; }
            static const char* kKeys = "awsedftgyhujkolp;'";  // white and black keys from C, as on FL
            const char* at = std::strchr(kKeys, c);
            if (!at || c == 0)
                continue;
            const int note = 12 * (octave_ + 1) + static_cast<int>(at - kKeys);
            if (note > 127)
                continue;
            node_.queueMidi(0x90, static_cast<std::uint8_t>(note), 100, monotonicNowNs());
            held_.push_back({static_cast<std::uint8_t>(note), std::chrono::steady_clock::now() + std::chrono::milliseconds(300)});
        }
        std::fflush(stdout);
        return true;
    }

    void restore()
    {
        if (active_)
            tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
        active_ = false;
    }

private:
    void releaseDue()
    {
        const auto now = std::chrono::steady_clock::now();
        for (auto it = held_.begin(); it != held_.end();) {
            if (it->second <= now) {
                node_.queueMidi(0x80, it->first, 0, monotonicNowNs());
                it = held_.erase(it);
            } else {
                ++it;
            }
        }
    }

    LivePluginNode& node_;
    termios saved_{};
    bool active_ = false;
    int octave_ = 4;
    std::vector<std::pair<std::uint8_t, std::chrono::steady_clock::time_point>> held_;
};

void playUsage()
{
    std::puts("usage: freestudio-cli plugins play <format:id> [<effect format:id> ...] [seconds]\n"
              "           [--midi NAME] [--no-midi] [--backend B] [--device D] [--rate R] [--buffer N] [--out L,R] [--in LIST]\n"
              "  First plugin an instrument: play it from every MIDI keyboard or pad controller (or the one whose\n"
              "  name contains NAME), or from the computer keyboard (a w s e d ... = C C# D D# E; z/x octave; q quits).\n"
              "  First plugin an effect: your audio input (guitar, mic: --in 1 or --in 1,2) through the chain.");
}

} // namespace

int pluginsPlay(int argc, char** argv)
{
    std::vector<std::string> keys;
    io::AudioConfig cfg;
    if (auto saved = io::loadAudioConfig(io::defaultAudioSettingsPath()))
        cfg = *saved;
    double seconds = 0;  // 0 = until q or Ctrl+C
    std::string midiName;
    bool useMidi = true;
    bool inGiven = false;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--midi") midiName = need();
        else if (a == "--no-midi") useMidi = false;
        else if (a == "--backend") {
            auto k = io::backendFromString(need());
            if (!k) { std::fputs("unknown backend\n", stderr); return 1; }
            cfg.backend = *k;
        } else if (a == "--device") cfg.outputDevice = need();
        else if (a == "--input-device") cfg.inputDevice = need();
        else if (a == "--rate") cfg.sampleRate = std::stod(need());
        else if (a == "--buffer") cfg.bufferSize = static_cast<std::uint32_t>(std::stoul(need()));
        else if (a == "--out") {
            auto ch = io::parseChannelList(need());
            if (!ch || ch->size() != 2) { std::fputs("--out takes two channels, like 1,2\n", stderr); return 1; }
            cfg.masterLeft = (*ch)[0];
            cfg.masterRight = (*ch)[1];
        } else if (a == "--in") {
            auto ch = io::parseChannelList(need());
            if (!ch) { std::fputs("bad --in list\n", stderr); return 1; }
            cfg.inputChannels = *ch;
            inGiven = true;
        } else if (a.find(':') != std::string::npos) keys.push_back(a);
        else if (!a.empty() && (std::isdigit(static_cast<unsigned char>(a[0])) != 0)) seconds = std::stod(a);
        else { playUsage(); return 1; }
    }
    if (keys.empty()) {
        playUsage();
        return 1;
    }

    // Wait at most two buffer periods for a plugin (at least 3 ms). Waiting longer could not
    // save the block anyway: the sound card would already have run dry.
    const int timeoutMs = std::max(3, static_cast<int>(std::ceil(2000.0 * cfg.bufferSize / cfg.sampleRate)));
    Chain chain;
    if (!loadChain(keys, timeoutMs, chain))
        return 1;
    if (!chain.instrument && !inGiven && cfg.inputChannels.empty())
        cfg.inputChannels = {0, 1};  // effects only: take inputs 1 and 2

    auto node = std::make_unique<LivePluginNode>(chain.instrument, chain.effects);
    LivePluginNode* live = node.get();
    engine::AudioGraph graph;
    graph.addNode(std::move(node));
    graph.send({engine::EngineCommand::Type::Play, 0.0f});

#ifdef FREESTUDIO_HAVE_ALSA
    std::unique_ptr<midi::MidiBackend> midiIn;
    int connected = 0;
    if (useMidi) {
        midiIn = midi::makeAlsaSeqBackend();
        if (midiIn && midiIn->open("freestudio")) {
            midiIn->setMessageHandler([live](const midi::MidiMessage& m) {
                if (m.size > 0 && m.bytes[0] < 0xF0)  // channel messages only; clock and SysEx stay out
                    live->queueMidi(m.bytes[0], m.bytes[1], m.bytes[2], m.timeNs);
            });
            for (const auto& p : midiIn->ports()) {
                if (!p.canRead || p.clientName == "Midi Through" || p.clientName.rfind("freestudio", 0) == 0)
                    continue;
                if (!midiName.empty() && p.matchName().find(midiName) == std::string::npos)
                    continue;
                if (midiIn->connectInput(p.id) >= 0) {
                    std::printf("MIDI in: %s\n", p.matchName().c_str());
                    ++connected;
                }
            }
        } else {
            midiIn.reset();
        }
    }
    if (useMidi && connected == 0 && chain.instrument)
        std::puts("no MIDI keyboard found: play from the computer keyboard instead");
#else
    (void)useMidi;
    if (chain.instrument)
        std::puts("built without ALSA MIDI: play from the computer keyboard");
#endif

    LiveCallback callback(graph, cfg, chain);
    io::AudioDeviceManager audio;
    audio.setListener([](const io::AudioDeviceManager::Event& e) {
        std::printf("[audio] %s\n", e.message.c_str());
        std::fflush(stdout);
    });
    if (!audio.open(cfg, callback)) {
        std::fprintf(stderr, "could not open audio: %s\n", audio.lastError().c_str());
        return 1;
    }
    if (const auto err = callback.error(); !err.empty()) {
        std::fprintf(stderr, "%s", err.c_str());
        return 1;
    }
    audio.startWatching();
    const auto actual = audio.actualConfig();
    const auto lat = audio.latency();
    std::printf("playing on %s, %.0f Hz, buffer %u (%.1f ms out)%s\n", std::string(io::toString(audio.activeBackend())).c_str(),
                actual.sampleRate, actual.bufferSize, lat.toMs(lat.outputFrames),
                audio.realtime() ? ", real-time priority" : ", no real-time priority (join the audio group)");

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    TypingKeyboard keyboard(*live);
    const bool typing = chain.instrument && keyboard.start();
    std::puts(typing ? "play: a w s e d f t g y h u j k = notes, z/x = octave, q = quit"
                     : (seconds > 0 ? "playing..." : "playing, Ctrl+C to stop"));
    std::fflush(stdout);

    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!gStop.load() && (seconds <= 0 || std::chrono::steady_clock::now() < until)) {
        if (typing && !keyboard.poll())
            break;
        for (const auto& p : chain.plugins)
            if (p->state() == SandboxState::Crashed || p->state() == SandboxState::Hung) {
                const auto name = p->info() ? p->info()->name : std::string("plugin");
                std::printf("%s %s (%s); restarting it\n", name.c_str(), std::string(toString(p->state())).c_str(),
                            p->failureReason().c_str());
                std::string err;
                if (!p->restart(err))
                    std::printf("restart failed: %s\n", err.c_str());
            }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    keyboard.restore();
    live->allNotesOff();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    audio.close();
#ifdef FREESTUDIO_HAVE_ALSA
    if (midiIn)
        midiIn->close();
#endif
    std::printf("stopped (%llu xruns)\n", static_cast<unsigned long long>(audio.xruns()));
    return 0;
}

int pluginsRenderInst(int argc, char** argv)
{
    // render-inst <instrument> <out.wav> [effects...]
    if (argc < 2) {
        std::puts("usage: freestudio-cli plugins render-inst <instrument format:id> <out.wav> [<effect format:id> ...]");
        return 1;
    }
    std::vector<std::string> keys{argv[0]};
    for (int i = 2; i < argc; ++i)
        keys.push_back(argv[i]);
    Chain chain;
    if (!loadChain(keys, 5000, chain))
        return 1;
    if (!chain.instrument) {
        std::fprintf(stderr, "%s is not an instrument\n", argv[0]);
        return 1;
    }
    const double sr = 48000;
    const std::uint32_t block = 256;
    for (auto& p : chain.plugins) {
        std::string err;
        if (!p->activate(sr, block, err)) {
            std::fprintf(stderr, "could not activate: %s\n", err.c_str());
            return 1;
        }
    }
    LivePluginNode live(chain.instrument, chain.effects);
    live.prepare(sr, block);
    // A C minor phrase at 120 BPM, eighth notes, then a held chord.
    const int phrase[] = {60, 63, 67, 70, 72, 70, 67, 63};
    std::vector<float> L, R, l(block), r(block);
    engine::ProcessContext ctx;
    ctx.sampleRate = sr;
    ctx.frames = block;
    const std::uint64_t eighth = static_cast<std::uint64_t>(sr * 0.25);
    const std::uint64_t total = static_cast<std::uint64_t>(sr * 4.0);
    int lastNote = -1;
    for (std::uint64_t pos = 0; pos < total; pos += block) {
        const std::uint64_t step = pos / eighth;
        if (pos % eighth < block) {
            if (lastNote >= 0)
                live.queueMidi(0x80, static_cast<std::uint8_t>(lastNote), 0);
            if (step < 8) {
                lastNote = phrase[step];
                live.queueMidi(0x90, static_cast<std::uint8_t>(lastNote), 100);
            } else if (step == 8) {
                for (int n : {60, 63, 67})
                    live.queueMidi(0x90, static_cast<std::uint8_t>(n), 90);
                lastNote = -1;
            } else if (step == 14) {
                live.allNotesOff();
            }
        }
        std::fill(l.begin(), l.end(), 0.0f);
        std::fill(r.begin(), r.end(), 0.0f);
        live.process(ctx, l, r);
        L.insert(L.end(), l.begin(), l.end());
        R.insert(R.end(), r.begin(), r.end());
    }
    for (const auto& p : chain.plugins)
        if (p->state() != SandboxState::Running)
            std::fprintf(stderr, "warning: a plugin %s: %s\n", std::string(toString(p->state())).c_str(), p->failureReason().c_str());
    if (!io::writeWavStereoFloat(argv[1], L, R, static_cast<int>(sr))) {
        std::fprintf(stderr, "could not write %s\n", argv[1]);
        return 1;
    }
    std::printf("rendered a 4 s phrase through %s to %s\n", argv[0], argv[1]);
    return 0;
}

int pluginsDoctor()
{
    // What an FL Studio user moving to Linux needs: their Windows plugins, through yabridge.
    auto onPath = [](const char* exe) {
        const char* path = std::getenv("PATH");
        if (!path)
            return false;
        std::string p = path;
        std::size_t start = 0;
        while (start <= p.size()) {
            const auto colon = p.find(':', start);
            const auto dir = p.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
            std::error_code ec;
            if (!dir.empty() && fs::exists(fs::path(dir) / exe, ec))
                return true;
            if (colon == std::string::npos)
                break;
            start = colon + 1;
        }
        return false;
    };
    PluginRegistry reg;
    const bool haveCache = reg.loadCache(PluginRegistry::defaultCachePath());
    int native = 0, bridged = 0;
    for (const auto& p : reg.plugins())
        (p.bridge.empty() ? native : bridged)++;
    std::printf("plugins: %d native Linux, %d Windows via yabridge%s\n", native, bridged,
                haveCache ? "" : " (no scan yet: run `plugins scan`)");
    const bool wine = onPath("wine");
    const bool yabridge = onPath("yabridgectl");
    std::printf("wine:      %s\n", wine ? "found" : "not found (needed for Windows plugins)");
    std::printf("yabridge:  %s\n", yabridge ? "found" : "not found (https://github.com/robbert-vdh/yabridge)");
    int windowsOnly = 0;
    for (const auto& f : reg.failures())
        if (f.reason.find("yabridge") != std::string::npos) {
            if (windowsOnly++ == 0)
                std::puts("Windows-only plugins found where Linux plugins go (they need yabridge):");
            std::printf("  %s\n", f.path.c_str());
        }
    std::puts("\nTo use the Windows plugins you used in FL Studio:\n"
              "  1. Install them with Wine, as on Windows (VST3 lands in C:\\Program Files\\Common Files\\VST3).\n"
              "  2. yabridgectl add \"$HOME/.wine/drive_c/Program Files/Common Files/VST3\"\n"
              "  3. yabridgectl sync            (creates bridges in ~/.vst3/yabridge)\n"
              "  4. freestudio-cli plugins scan\n"
              "FL Studio's own instruments and effects (Sytrus, Harmor, Gross Beat, ...) load only where\n"
              "Image-Line sells them as VST3 for other DAWs, and those are Windows builds.");
    return 0;
}
