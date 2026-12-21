#include "vinyl_cli.hpp"

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/io/WavReader.hpp"
#include "freestudio/io/WavWriter.hpp"
#include "freestudio/vinyl/ScratchDeck.hpp"
#include "freestudio/vinyl/TimecodeGenerator.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

using namespace freestudio;

void vinylUsage()
{
    std::puts("\n"
              "turntable vinyl control:\n"
              "       freestudio-cli timecode <out.wav> [format] [seconds] [speed]   synthesise a timecode signal\n"
              "       freestudio-cli scratch-render <timecode.wav> <track.wav> <out.wav> [format] [relative]\n"
              "       freestudio-cli scratch <track.wav> [format] [relative]          live: record on the inputs\n"
              "       freestudio-cli formats                                           list timecode formats");
}

static std::shared_ptr<const vinyl::TimecodeLookup> loadFormat(const char* id)
{
    const auto* f = vinyl::findTimecodeFormat(id ? id : "serato_2a");
    if (!f) {
        std::fprintf(stderr, "unknown timecode format '%s' (try: freestudio-cli formats)\n", id);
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

int vinylCommand(const std::string& cmd, int argc, char** argv)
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
#ifdef FREESTUDIO_HAVE_JACK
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
        auto backend = io::makeJackBackend("freestudio-scratch", true);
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
