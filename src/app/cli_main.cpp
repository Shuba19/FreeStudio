#include "freestudio/core/Project.hpp"
#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/AudioDeviceManager.hpp"
#include "freestudio/io/AudioSettings.hpp"
#include "freestudio/io/LatencyProbe.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/LiveInput.hpp"
#include "freestudio/rig/Presets.hpp"
#include "midi_cli.hpp"
#include "plugins_cli.hpp"
#include "rig_cli.hpp"
#include "vinyl_cli.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace freestudio;

static void usage()
{
    std::puts(
        "usage: freestudio-cli render <out.wav> [seconds]\n"
        "       freestudio-cli devices [--backend B]\n"
        "       freestudio-cli play    [seconds] [audio options]\n"
        "       freestudio-cli watch   [seconds] [audio options]   play and report hotplug/device loss\n"
        "       freestudio-cli latency [audio options]             loopback cable from output to input 1\n"
        "       freestudio-cli settings                            print the saved settings\n"
        "\n"
        "audio options (default: the saved settings, else Auto at 48000 Hz / 256):\n"
        "  --backend auto|pipewire|jack|alsa|dummy\n"
        "  --device ID        output device ID from `devices` (e.g. hw:CARD=USB,DEV=0)\n"
        "  --input-device ID  capture device, if different\n"
        "  --rate HZ  --buffer FRAMES  --periods N (ALSA)\n"
        "  --out L,R          output channels for the master, 1-based (e.g. 3,4)\n"
        "  --in LIST          input channels to open, 1-based (e.g. 1,2 or 1-8)\n"
        "  --exclusive        PipeWire: force our rate and buffer on the graph\n"
        "  --save             save these options as the new settings");
    vinylUsage();
    midiUsage();
    rigUsage();
    std::puts("       freestudio-cli rig-inputs [--backend B]          list sound card inputs to play through\n"
              "       freestudio-cli rig-live <preset> [seconds] [audio options] [--mode mono|sum|stereo] [--gain DB]\n"
              "                                           play your guitar through a rig, live (0 seconds = until Ctrl+C)\n"
              "                                           pick the jack with --in (e.g. --in 2); use --buffer 64 or 128 for low latency");
    std::puts("\nplugins:\n       freestudio-cli plugins ...   scan, list, try and play VST3/CLAP/LV2 plugins live (run without args for help)");
}

struct Options {
    io::AudioConfig config;
    bool save = false;
    double seconds = 2.0;
    bool ok = true;
};

static Options parseOptions(int argc, char** argv, int first)
{
    Options o;
    if (auto saved = io::loadAudioConfig(io::defaultAudioSettingsPath()))
        o.config = *saved;
    auto need = [&](int& i) -> const char* {
        if (i + 1 >= argc) {
            std::fprintf(stderr, "%s needs a value\n", argv[i]);
            o.ok = false;
            return "";
        }
        return argv[++i];
    };
    for (int i = first; i < argc && o.ok; ++i) {
        const std::string a = argv[i];
        if (a == "--backend") {
            const auto k = io::backendFromString(need(i));
            if (!k) { std::fputs("unknown backend\n", stderr); o.ok = false; }
            else o.config.backend = *k;
        } else if (a == "--device") o.config.outputDevice = need(i);
        else if (a == "--input-device") o.config.inputDevice = need(i);
        else if (a == "--rate") o.config.sampleRate = std::stod(need(i));
        else if (a == "--buffer") o.config.bufferSize = static_cast<std::uint32_t>(std::stoul(need(i)));
        else if (a == "--periods") o.config.periods = static_cast<std::uint32_t>(std::stoul(need(i)));
        else if (a == "--out") {
            auto ch = io::parseChannelList(need(i));
            if (!ch || ch->size() != 2) { std::fputs("--out takes two channels, like 1,2\n", stderr); o.ok = false; }
            else { o.config.masterLeft = (*ch)[0]; o.config.masterRight = (*ch)[1]; }
        } else if (a == "--in") {
            auto ch = io::parseChannelList(need(i));
            if (!ch) { std::fputs("bad --in list\n", stderr); o.ok = false; }
            else o.config.inputChannels = *ch;
        } else if (a == "--exclusive") o.config.exclusive = true;
        else if (a == "--save") o.save = true;
        else if (!a.empty() && a[0] != '-') o.seconds = std::stod(a);
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); o.ok = false; }
    }
    return o;
}

static void printStatus(const io::AudioDeviceManager& m)
{
    const auto c = m.actualConfig();
    const auto l = m.latency();
    std::printf("backend %s, device %s, %.0f Hz, buffer %u",
                std::string(io::toString(m.activeBackend())).c_str(),
                c.outputDevice.empty() ? "(default)" : c.outputDevice.c_str(), c.sampleRate, c.bufferSize);
    if (c.periods)
        std::printf(" x %u periods", c.periods);
    std::printf(", master on %u+%u", c.masterLeft + 1, c.masterRight + 1);
    if (!c.inputChannels.empty())
        std::printf(", %zu inputs", c.inputChannels.size());
    std::printf("\nlatency: out %.1f ms, in %.1f ms, round trip %.1f ms; real-time priority: %s\n", l.outputMs(),
                l.inputMs(), l.roundTripMs(), m.realtime() ? "yes" : "no (add yourself to the audio group)");
}

static int listDevices(int argc, char** argv)
{
    auto o = parseOptions(argc, argv, 2);
    if (!o.ok)
        return 1;
    io::AudioDeviceManager m;
    const auto kinds = o.config.backend == io::BackendKind::Auto ? io::compiledBackends()
                                                                  : std::vector<io::BackendKind>{o.config.backend};
    for (auto k : kinds) {
        const bool up = io::backendAvailable(k);
        std::printf("[%s] %s\n", std::string(io::toString(k)).c_str(), up ? "available" : "not running / no card");
        for (const auto& d : m.devices(k)) {
            std::printf("  %s%s  %s\n    %u in / %u out", d.isDefault ? "* " : "  ", d.id.c_str(), d.name.c_str(),
                        d.maxInputs, d.maxOutputs);
            if (d.currentRate > 0)
                std::printf(", running at %.0f Hz", d.currentRate);
            if (!d.sampleRates.empty()) {
                std::printf(", rates");
                for (double r : d.sampleRates)
                    std::printf(" %.0f", r);
            }
            if (!d.bufferSizes.empty())
                std::printf(", buffers %u-%u", d.bufferSizes.front(), d.bufferSizes.back());
            if (d.busy)
                std::printf(", BUSY (in use by another program)");
            std::printf("\n");
        }
    }
    return 0;
}

static int runLive(const std::string& cmd, int argc, char** argv)
{
    auto o = parseOptions(argc, argv, 2);
    if (!o.ok)
        return 1;

    engine::AudioGraph graph;
    graph.addNode(std::make_unique<engine::SineNode>(440.0));
    graph.addNode(std::make_unique<engine::SineNode>(55.0, 0.3f));
    graph.send({engine::EngineCommand::Type::Play, 0.0f});

    io::GraphCallback tone(graph, o.config.masterLeft, o.config.masterRight);
    io::LatencyProbe::Options po;
    po.outputChannel = o.config.masterLeft;
    io::LatencyProbe probe(po);
    io::AudioIoCallback* cb = &tone;
    if (cmd == "latency") {
        if (o.config.inputChannels.empty())
            o.config.inputChannels = {0};
        cb = &probe;
    }

    // Declared after the callbacks so it stops the audio thread before they are destroyed.
    io::AudioDeviceManager m;
    m.setListener([](const io::AudioDeviceManager::Event& e) {
        static const char* names[] = {"devices changed", "DEVICE LOST", "reconnected", "fell back"};
        std::printf("[%s] %s\n", names[static_cast<int>(e.type)], e.message.c_str());
        std::fflush(stdout);
    });

    if (!m.open(o.config, *cb)) {
        std::fprintf(stderr, "could not open audio: %s\n", m.lastError().c_str());
        return 1;
    }
    printStatus(m);
    if (o.save) {
        const auto path = io::defaultAudioSettingsPath();
        std::printf(io::saveAudioConfig(path, o.config) ? "saved %s\n" : "could not save %s\n", path.c_str());
    }

    if (cmd == "latency") {
        std::puts("measuring: connect output to input 1 with a cable, volume up, monitoring off...");
        for (int i = 0; i < 100 && !probe.done(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto rt = probe.roundTripFrames();
        if (!rt) {
            std::printf("no click came back (%u timeouts). Check the cable and input gain.\n", probe.timeouts());
            return 1;
        }
        const auto l = m.latency();
        const auto reported = l.inputFrames + l.outputFrames;
        const auto correction = static_cast<std::int32_t>(*rt) - static_cast<std::int32_t>(reported);
        std::printf("measured round trip: %u frames (%.2f ms), reported %u frames; correction %+d frames\n", *rt,
                    l.toMs(*rt), reported, correction);
        if (o.save) {
            auto cfg = o.config;
            cfg.latencyCorrection = correction;
            io::saveAudioConfig(io::defaultAudioSettingsPath(), cfg);
            std::puts("correction saved");
        }
        return 0;
    }

    if (cmd == "watch")
        m.startWatching(std::chrono::milliseconds(500));
    std::this_thread::sleep_for(std::chrono::duration<double>(o.seconds));
    m.stopWatching();
    std::printf("xruns: %llu\n", static_cast<unsigned long long>(m.xruns()));
    m.close();
    return 0;
}

static int rigInputs(int argc, char** argv)
{
    auto o = parseOptions(argc, argv, 2);
    if (!o.ok)
        return 1;
    io::AudioDeviceManager m;
    const auto choices = rig::listInputChoices(m, o.config.backend);
    if (choices.empty()) {
        std::puts("no inputs found (is the interface plugged in and the audio server running?)");
        return 1;
    }
    for (const auto& c : choices)
        std::printf("%s [%s] %s\n    --backend %s --input-device %s --in %u\n", c.isDefault ? "*" : " ",
                    std::string(io::toString(c.backend)).c_str(), c.label.c_str(),
                    std::string(io::toString(c.backend)).c_str(), c.deviceId.c_str(), c.channel + 1);
    return 0;
}

static int rigLive(int argc, char** argv)
{
    if (argc < 3) {
        usage();
        return 1;
    }
    // Pull out the rig-only flags, then hand the rest to the shared audio option parser.
    rig::InputMode mode = rig::InputMode::Mono;
    float gainDb = 0.0f;
    std::vector<char*> rest{argv[0], argv[1]};
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--mode" && i + 1 < argc) {
            const std::string v = argv[++i];
            mode = v == "stereo" ? rig::InputMode::Stereo : v == "sum" ? rig::InputMode::MonoSum : rig::InputMode::Mono;
        } else if (a == "--gain" && i + 1 < argc) {
            gainDb = std::stof(argv[++i]);
        } else {
            rest.push_back(argv[i]);
        }
    }
    auto o = parseOptions(static_cast<int>(rest.size()), rest.data(), 2);
    if (!o.ok)
        return 1;
    // parseOptions() defaults to 2 seconds; a live rig runs until Ctrl+C unless told otherwise.
    static const std::vector<std::string> kTakesValue{"--backend", "--device", "--input-device", "--rate",
                                                      "--buffer", "--periods", "--out", "--in"};
    bool secondsGiven = false;
    for (std::size_t i = 2; i < rest.size(); ++i)
        if (rest[i][0] != '-' && std::find(kTakesValue.begin(), kTakesValue.end(), rest[i - 1]) == kTakesValue.end())
            secondsGiven = true;
    if (!secondsGiven)
        o.seconds = 0.0;
    if (o.config.inputChannels.empty())
        o.config.inputChannels = {0};

    std::string text;
    if (const auto* bp = rig::findBuiltinPreset(argv[2])) {
        text = std::string(bp->json);
    } else {
        std::ifstream in(argv[2]);
        if (!in) {
            std::fprintf(stderr, "no factory preset or file named '%s' (see rig-list)\n", argv[2]);
            return 1;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    std::string err;
    auto preset = rig::fromJson(text, &err);
    if (!preset) {
        std::fprintf(stderr, "%s: %s\n", argv[2], err.c_str());
        return 1;
    }

    rig::Pedalboard board;
    for (const auto& w : rig::apply(*preset, board))
        std::fprintf(stderr, "warning: %s\n", w.c_str());
    rig::LiveRig live(board, o.config.masterLeft, o.config.masterRight);
    live.input().setMode(mode);
    live.input().setGainDb(gainDb);

    // Declared after the rig so it stops the audio thread before the rig is destroyed.
    io::AudioDeviceManager m;
    if (!m.open(o.config, live.callback())) {
        std::fprintf(stderr, "could not open audio: %s\n", m.lastError().c_str());
        return 1;
    }
    printStatus(m);
    if (m.activeBackend() == io::BackendKind::Dummy)
        std::puts("note: running on the silent dummy clock, so there is no real input. Check `rig-inputs`.");
    std::printf("playing through '%s' (input %u). Turn your amp or headphones down before you start.\n",
                preset->name.c_str(), o.config.inputChannels.front() + 1);

    auto meter = [](float peak) {
        const float db = 20.0f * std::log10(std::max(peak, 1e-6f));
        const int bars = std::clamp(static_cast<int>((db + 60.0f) / 3.0f), 0, 20);
        static char buf[32];
        for (int i = 0; i < 20; ++i)
            buf[i] = i < bars ? '#' : '.';
        buf[20] = 0;
        return std::string(buf) + (peak >= 0.99f ? " CLIP" : "     ");
    };
    const auto start = std::chrono::steady_clock::now();
    while (o.seconds <= 0.0 ||
           std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < o.seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        board.collectGarbage();
        std::printf("\rin  %s   out %s   xruns %llu ", meter(live.input().takeInputPeak()).c_str(),
                    meter(board.takeOutputPeak()).c_str(), static_cast<unsigned long long>(m.xruns()));
        std::fflush(stdout);
    }
    std::printf("\n");
    m.close();
    return 0;
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    const std::string cmd = argv[1];
    if (cmd == "plugins")
        return runPluginsCommand(argc - 2, argv + 2);
    if (const int rc = vinylCommand(cmd, argc, argv); rc >= 0)
        return rc;
    if (const int rc = midiCliCommand(cmd, argc, argv); rc >= 0)
        return rc;
    if (cmd == "rig-inputs")
        return rigInputs(argc, argv);
    if (cmd == "rig-live")
        return rigLive(argc, argv);
    if (const int rc = rigCommand(cmd, argc, argv); rc >= 0)
        return rc;

    if (cmd == "render" && argc >= 3) {
        engine::AudioGraph graph;
        graph.addNode(std::make_unique<engine::SineNode>(440.0));       // A4
        graph.addNode(std::make_unique<engine::SineNode>(55.0, 0.3f));  // an 808-ish sub, for fun
        graph.send({engine::EngineCommand::Type::Play, 0.0f});
        const double seconds = argc >= 4 ? std::stod(argv[3]) : 2.0;
        const double sr = 48000.0;
        io::OfflineBackend backend(sr, 256, static_cast<std::uint64_t>(seconds * sr));
        backend.start(graph);
        if (!io::writeWavStereoFloat(argv[2], backend.left(), backend.right(), static_cast<int>(sr))) {
            std::fprintf(stderr, "could not write %s\n", argv[2]);
            return 1;
        }
        std::printf("rendered %.1f s to %s\n", seconds, argv[2]);
        return 0;
    }
    if (cmd == "devices")
        return listDevices(argc, argv);
    if (cmd == "play" || cmd == "watch" || cmd == "latency")
        return runLive(cmd, argc, argv);
    if (cmd == "settings") {
        const auto path = io::defaultAudioSettingsPath();
        auto cfg = io::loadAudioConfig(path);
        std::printf("# %s%s\n%s", path.c_str(), cfg ? "" : " (not saved yet, defaults shown)",
                    io::serializeAudioConfig(cfg ? *cfg : io::AudioConfig{}).c_str());
        return 0;
    }
    usage();
    return 1;
}
