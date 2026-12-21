#include "beatloom/core/Project.hpp"
#include "beatloom/engine/AudioGraph.hpp"
#include "beatloom/io/AudioBackend.hpp"
#include "beatloom/io/WavWriter.hpp"
#include "plugins_cli.hpp"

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
              "       beatloom-cli plugins ...           (scan, list and try plugins; run without args for help)");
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
