#include "beatloom/core/Project.hpp"
#include "beatloom/engine/AudioGraph.hpp"
#include "beatloom/io/AudioBackend.hpp"
#include "beatloom/io/WavReader.hpp"
#include "beatloom/io/WavWriter.hpp"
#include "beatloom/vinyl/ScratchDeck.hpp"
#include "beatloom/vinyl/TimecodeGenerator.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

using namespace beatloom;

static void usage()
{
    std::puts("usage: beatloom-cli render <out.wav> [seconds]\n"
              "       beatloom-cli play [seconds]        (needs JACK or PipeWire-JACK)\n"
              "\n"
              "turntable vinyl control:\n"
              "       beatloom-cli timecode <out.wav> [format] [seconds] [speed]   synthesise a timecode signal\n"
              "       beatloom-cli scratch-render <timecode.wav> <track.wav> <out.wav> [format] [relative]\n"
              "       beatloom-cli scratch <track.wav> [format] [relative]          live: record on the inputs\n"
              "       beatloom-cli formats                                           list timecode formats");
}

static std::shared_ptr<const vinyl::TimecodeLookup> loadFormat(const char* id)
{
    const auto* f = vinyl::findTimecodeFormat(id ? id : "serato_2a");
    if (!f) {
        std::fprintf(stderr, "unknown timecode format '%s' (try: beatloom-cli formats)\n", id);
        return nullptr;
    }
    auto lut = vinyl::TimecodeLookup::build(*f);
    if (!lut)
        std::fprintf(stderr, "format '%s' has inconsistent LFSR parameters\n", id);
    return lut;
}

static std::shared_ptr<const vinyl::DeckSample> loadTrack(const char* path)
{
    auto wav = io::readWav(path);
    if (!wav) {
        std::fprintf(stderr, "could not read %s (16/24/32-bit PCM or float WAV)\n", path);
        return nullptr;
    }
    auto s = std::make_shared<vinyl::DeckSample>();
    s->left = std::move(wav->left);
    s->right = std::move(wav->right);
    s->sampleRate = wav->sampleRate;
    return s;
}

static int vinylCommand(const std::string& cmd, int argc, char** argv)
{
    auto arg = [&](int i) -> const char* { return argc > i ? argv[i] : nullptr; };
    auto isRelative = [&](int i) { return arg(i) && std::string(arg(i)) == "relative"; };

    if (cmd == "formats") {
        for (const auto& f : vinyl::timecodeFormats())
            std::printf("%-15s %-45s %u Hz, %.0f min\n", std::string(f.id).c_str(),
                        std::string(f.description).c_str(), f.carrierHz, f.lengthSeconds() / 60.0);
        return 0;
    }
    if (cmd == "timecode" && arg(2)) {
        auto lut = loadFormat(arg(3));
        if (!lut)
            return 1;
        const double seconds = arg(4) ? std::stod(arg(4)) : 10.0;
        const double speed = arg(5) ? std::stod(arg(5)) : 1.0;
        const double sr = 48000.0;
        std::vector<float> l, r;
        vinyl::TimecodeGenerator(lut).renderConstant(speed < 0 ? 60.0 : 0.0, speed, sr, l, r,
                                                      static_cast<std::size_t>(seconds * sr));
        if (!io::writeWavStereoFloat(arg(2), l, r, static_cast<int>(sr)))
            return 1;
        std::printf("wrote %.1f s of %s timecode at %.2fx to %s\n", seconds, std::string(lut->format().id).c_str(),
                    speed, arg(2));
        return 0;
    }
    if (cmd == "scratch-render" && arg(4)) {
        auto tc = io::readWav(arg(2));
        auto track = loadTrack(arg(3));
        auto lut = loadFormat(arg(5));
        if (!tc || !track || !lut)
            return 1;
        engine::AudioGraph graph;
        auto deck = std::make_unique<vinyl::ScratchDeck>(lut, track);
        auto* d = deck.get();
        d->setMode(isRelative(6) ? vinyl::DeckMode::Relative : vinyl::DeckMode::Absolute);
        graph.addNode(std::move(deck));
        graph.send({engine::EngineCommand::Type::Play, 0.0f});
        io::OfflineBackend backend(tc->sampleRate, 256, tc->left.size());
        backend.setInput(tc->left, tc->right);
        backend.start(graph);
        if (!io::writeWavStereoFloat(arg(4), backend.left(), backend.right(), tc->sampleRate))
            return 1;
        std::printf("rendered %s; decoder %s, %llu jumps, %.1f%% valid bits\n", arg(4),
                    d->decoder().locked() ? "locked" : "not locked",
                    static_cast<unsigned long long>(d->decoder().jumps()),
                    d->decoder().bitsRead() ? 100.0 * double(d->decoder().bitsValid()) / double(d->decoder().bitsRead()) : 0.0);
        return 0;
    }
    if (cmd == "scratch" && arg(2)) {
#ifdef BEATLOOM_HAVE_JACK
        auto track = loadTrack(arg(2));
        auto lut = loadFormat(arg(3));
        if (!track || !lut)
            return 1;
        engine::AudioGraph graph;
        auto deck = std::make_unique<vinyl::ScratchDeck>(lut, track);
        auto* d = deck.get();
        d->setMode(isRelative(4) ? vinyl::DeckMode::Relative : vinyl::DeckMode::Absolute);
        graph.addNode(std::move(deck));
        graph.send({engine::EngineCommand::Type::Play, 0.0f});
        auto backend = io::makeJackBackend("beatloom-scratch", true);
        if (!backend->start(graph)) {
            std::fputs("could not connect to JACK/PipeWire\n", stderr);
            return 1;
        }
        std::puts("scratching: put the timecode record on, Ctrl+C to quit");
        for (;;) {
            std::printf("\r%s  speed %+6.3f  track %7.2f s  level %5.3f   ", d->locked() ? "LOCK" : "----",
                        d->speed(), d->trackSeconds(), static_cast<double>(d->signalLevel()));
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
#else
        std::fputs("built without JACK support\n", stderr);
        return 1;
#endif
    }
    return -1;
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    const std::string cmd = argv[1];
    if (const int rc = vinylCommand(cmd, argc, argv); rc >= 0)
        return rc;

    engine::AudioGraph graph;
    graph.addNode(std::make_unique<engine::SineNode>(440.0));       // A4
    graph.addNode(std::make_unique<engine::SineNode>(55.0, 0.3f));  // an 808-ish sub, for fun
    graph.send({engine::EngineCommand::Type::Play, 0.0f});

    if (cmd == "render" && argc >= 3) {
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

    if (cmd == "play") {
#ifdef BEATLOOM_HAVE_JACK
        const double seconds = argc >= 3 ? std::stod(argv[2]) : 2.0;
        auto backend = io::makeJackBackend("beatloom");
        if (!backend->start(graph)) {
            std::fputs("could not connect to JACK/PipeWire\n", stderr);
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        backend->stop();
        return 0;
#else
        std::fputs("built without JACK support\n", stderr);
        return 1;
#endif
    }

    usage();
    return 1;
}
