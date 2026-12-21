#include "beatloom/core/Project.hpp"
#include "beatloom/engine/AudioGraph.hpp"
#include "beatloom/io/AudioBackend.hpp"
#include "beatloom/io/WavWriter.hpp"
#include "beatloom/midi/MidiBackend.hpp"
#include "beatloom/midi/MidiLearn.hpp"
#include "beatloom/midi/PadEngineNode.hpp"

#include <chrono>
#include <cstdio>
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace beatloom;

static void usage()
{
    std::puts("usage: beatloom-cli render <out.wav> [seconds]\n"
              "       beatloom-cli play [seconds]           (needs JACK or PipeWire-JACK)\n"
              "       beatloom-cli midi list                (MIDI devices and the profile each matches)\n"
              "       beatloom-cli midi monitor [seconds]   (print everything controllers send)\n"
              "       beatloom-cli midi learn <target> [seconds]\n"
              "       beatloom-cli pads [seconds] [profile.json]  (play the test kit from a pad controller)\n"
              "       beatloom-cli pads-demo <out.wav>      (scripted pad performance, no hardware needed)");
}

static void printMessage(const midi::MidiMessage& m)
{
    using K = midi::MidiMessage::Kind;
    const char* name = "other";
    switch (m.kind()) {
    case K::NoteOn: name = m.isNoteOn() ? "note-on" : "note-off"; break;
    case K::NoteOff: name = "note-off"; break;
    case K::PolyPressure: name = "poly-pressure"; break;
    case K::ControlChange: name = "cc"; break;
    case K::ProgramChange: name = "program"; break;
    case K::ChannelPressure: name = "pressure"; break;
    case K::PitchBend: name = "pitch-bend"; break;
    case K::Clock: return;   // too chatty
    default: break;
    }
    std::printf("port %u  ch %2d  %-13s %3d %3d\n", m.port, m.channel() + 1, name, m.data1(), m.data2());
    std::fflush(stdout);
}

/// Scripted performance through the real pad pipeline: MIDI in, pad mode with note
/// repeat and choke, test kit out, hits recorded into a pattern. Proves the chain
/// without hardware.
static int padsDemo(const char* outPath)
{
    const double sr = 48000.0, bpm = 90.0;
    const std::uint32_t block = 128;
    auto node = std::make_unique<midi::PadEngineNode>(midi::genericPadProfile(), bpm);
    auto* pads = node.get();
    engine::AudioGraph graph;
    graph.addNode(std::move(node));
    graph.send({engine::EngineCommand::Type::Play, 0.0f});
    graph.prepare(sr, block);
    pads->controller().pads().setRepeatRate(midi::RepeatRate::Sixteenth);

    // (beat, MIDI) script over 4 bars. Ch 10 = index 9. 36 kick, 38 snare, 42 closed hat, 46 open hat.
    struct Ev { double beat; midi::MidiMessage msg; bool repeatOn = false; bool repeatOff = false; };
    std::vector<Ev> script;
    for (int bar = 0; bar < 4; ++bar) {
        const double b0 = bar * 4.0;
        script.push_back({b0 + 0.0, midi::MidiMessage::noteOn(9, 36, 120)});
        script.push_back({b0 + 0.1, midi::MidiMessage::noteOff(9, 36)});
        script.push_back({b0 + 1.5, midi::MidiMessage::noteOn(9, 36, 90)});
        script.push_back({b0 + 1.6, midi::MidiMessage::noteOff(9, 36)});
        script.push_back({b0 + 1.0, midi::MidiMessage::noteOn(9, 38, 110)});
        script.push_back({b0 + 1.1, midi::MidiMessage::noteOff(9, 38)});
        script.push_back({b0 + 3.0, midi::MidiMessage::noteOn(9, 38, 115)});
        script.push_back({b0 + 3.1, midi::MidiMessage::noteOff(9, 38)});
        // Hold the closed hat with note repeat for beats 0-3, then an open hat on the "and" of 4.
        script.push_back({b0 + 0.0, {}, true});
        script.push_back({b0 + 0.0, midi::MidiMessage::noteOn(9, 42, 80)});
        script.push_back({b0 + 3.4, midi::MidiMessage::noteOff(9, 42)});
        script.push_back({b0 + 3.4, {}, false, true});
        script.push_back({b0 + 3.5, midi::MidiMessage::noteOn(9, 46, 90)});
        script.push_back({b0 + 3.6, midi::MidiMessage::noteOff(9, 46)});
    }
    std::stable_sort(script.begin(), script.end(), [](const Ev& a, const Ev& b) { return a.beat < b.beat; });

    const double seconds = 4 * 4 * 60.0 / bpm + 1.0;
    const auto total = static_cast<std::uint64_t>(seconds * sr);
    std::vector<float> left(total, 0.0f), right(total, 0.0f);
    std::size_t next = 0;
    midi::PadEvents scratch;
    core::Pattern pattern;
    pattern.length = 4 * 4 * core::kPpq;   // record all 4 bars
    for (std::uint64_t pos = 0; pos < total; pos += block) {
        const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(block, total - pos));
        const double beat = pads->position() / static_cast<double>(core::kPpq);
        while (next < script.size() && script[next].beat <= beat) {
            const auto& e = script[next++];
            // Note-repeat switching is a configuration call here; a controller would send its role CC.
            if (e.repeatOn) pads->controller().pads().setNoteRepeat(true, pads->position(), scratch);
            else if (e.repeatOff) pads->controller().pads().setNoteRepeat(false, pads->position(), scratch);
            else pads->pushMidi(e.msg);
        }
        graph.process(std::span<float>(left.data() + pos, n), std::span<float>(right.data() + pos, n));
        while (auto hit = pads->popHit())
            midi::recordHit(pattern, "ch" + std::to_string(hit->channel), hit->tick, hit->key, hit->velocity, {});
    }
    if (!io::writeWavStereoFloat(outPath, left, right, static_cast<int>(sr))) {
        std::fprintf(stderr, "could not write %s\n", outPath);
        return 1;
    }
    std::printf("rendered %.1f s to %s; recorded pattern:\n", seconds, outPath);
    for (const auto& lane : pattern.lanes) {
        std::printf("  %-5s", lane.channelId.c_str());
        for (const auto& note : lane.notes) std::printf(" %lld", static_cast<long long>(note.start / core::kStepTicks));
        std::printf("   (steps)\n");
    }
    return 0;
}

static int midiCommand(int argc, char** argv)
{
#ifdef BEATLOOM_HAVE_ALSA
    const std::string sub = argc >= 3 ? argv[2] : "list";
    auto backend = midi::makeAlsaSeqBackend();
    if (!backend->open("beatloom")) {
        std::fputs("could not open the ALSA sequencer (is /dev/snd/seq there?)\n", stderr);
        return 1;
    }
    midi::ProfileLibrary profiles;
    std::vector<std::string> warnings;
    profiles.loadDefaultLocations(&warnings);
    for (const auto& w : warnings) std::fprintf(stderr, "profile: %s\n", w.c_str());

    auto inputs = [&] {
        std::vector<midi::MidiPortInfo> v;
        for (auto& p : backend->ports())
            if (p.canRead && p.clientName != "Midi Through") v.push_back(p);
        return v;
    };

    if (sub == "list") {
        for (const auto& p : backend->ports()) {
            const auto* prof = profiles.match(p.matchName());
            std::printf("%-7s %-28s %-24s %s%s  %s\n", p.id.c_str(), p.clientName.c_str(), p.name.c_str(),
                        p.canRead ? "in" : "  ", p.canWrite ? "/out" : "    ",
                        prof ? prof->name.c_str() : "(no profile: generic pads + MIDI learn)");
        }
        return 0;
    }

    if (sub == "monitor" || sub == "learn") {
        const bool learning = sub == "learn";
        if (learning && argc < 4) { usage(); return 1; }
        const double seconds = std::stod(argc >= (learning ? 5 : 4) ? argv[learning ? 4 : 3] : "30");
        // The handler runs on the MIDI thread; hand messages to this thread through a queue.
        engine::SpscQueue<midi::MidiMessage, 1024> queue;
        backend->setMessageHandler([&](const midi::MidiMessage& m) { queue.push(m); });
        backend->setHotplugHandler([&](const midi::MidiPortInfo& p, bool added) {
            if (added && p.canRead) {
                backend->connectInput(p.id);
                std::printf("connected %s (%s)\n", p.clientName.c_str(), p.id.c_str());
            }
        });
        for (const auto& p : inputs()) {
            backend->connectInput(p.id);
            std::printf("listening to %s %s (%s)\n", p.clientName.c_str(), p.name.c_str(), p.id.c_str());
        }
        midi::MidiLearn learn;
        if (learning) {
            learn.arm(argv[3]);
            std::printf("move a knob, fader or pad to bind it to \"%s\"...\n", argv[3]);
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        while (std::chrono::steady_clock::now() < until) {
            while (auto m = queue.pop()) {
                if (!learning) { printMessage(*m); continue; }
                auto r = learn.handle(*m);
                if (r.learned) {
                    std::fputs(learn.toJson().dump().c_str(), stdout);
                    return 0;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return learning ? 1 : 0;
    }
    usage();
    return 1;
#else
    (void)argc;
    (void)argv;
    std::fputs("built without ALSA MIDI support\n", stderr);
    return 1;
#endif
}

static int padsLive(int argc, char** argv)
{
#if defined(BEATLOOM_HAVE_ALSA) && defined(BEATLOOM_HAVE_JACK)
    const double seconds = argc >= 3 ? std::stod(argv[2]) : 60.0;
    midi::ProfileLibrary profiles;
    profiles.loadDefaultLocations();
    auto backend = midi::makeAlsaSeqBackend();
    if (!backend->open("beatloom")) {
        std::fputs("could not open the ALSA sequencer\n", stderr);
        return 1;
    }
    // Pick the first controller input; prefer one with a profile.
    std::optional<midi::MidiPortInfo> port;
    const midi::ControllerProfile* profile = nullptr;
    for (const auto& p : backend->ports()) {
        if (!p.canRead || p.clientName == "Midi Through") continue;
        const auto* prof = profiles.match(p.matchName());
        if (!port || (prof && !profile)) { port = p; profile = prof; }
    }
    midi::ControllerProfile chosen = midi::genericPadProfile();
    if (argc >= 4) {
        std::vector<midi::ProfileError> errors;
        auto loaded = midi::loadProfile(argv[3], errors);
        if (!loaded) {
            for (const auto& e : errors) std::fprintf(stderr, "%s: %s\n", e.field.c_str(), e.message.c_str());
            return 1;
        }
        chosen = *loaded;
    } else if (profile) {
        chosen = *profile;
    }
    if (!port) {
        std::fputs("no MIDI controller found\n", stderr);
        return 1;
    }
    std::printf("controller: %s (%s), profile: %s\n", port->clientName.c_str(), port->id.c_str(), chosen.name.c_str());

    auto node = std::make_unique<midi::PadEngineNode>(chosen, 90.0);
    auto* pads = node.get();
    pads->controller().setThruChannel(0);
    engine::AudioGraph graph;
    graph.addNode(std::move(node));
    graph.send({engine::EngineCommand::Type::Play, 0.0f});
    backend->setMessageHandler([pads](const midi::MidiMessage& m) { pads->pushMidi(m); });
    backend->connectInput(port->id);
    if (port->canWrite) backend->connectOutput(port->id);

    auto audio = io::makeJackBackend("beatloom");
    if (!audio->start(graph)) {
        std::fputs("could not connect to JACK/PipeWire\n", stderr);
        return 1;
    }
    std::puts("play the pads (Ctrl+C to stop)");
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < until) {
        while (auto led = pads->popLed()) backend->send(*led);
        while (auto hit = pads->popHit())
            std::printf("hit bank %c pad %2d  key %3d  vel %.2f%s\n", 'A' + hit->bank, hit->pad + 1, hit->key,
                        static_cast<double>(hit->velocity), hit->repeat ? "  (repeat)" : "");
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    audio->stop();
    backend->close();
    return 0;
#else
    (void)argc;
    (void)argv;
    std::fputs("pads needs both ALSA (MIDI) and JACK/PipeWire-JACK (audio); try pads-demo\n", stderr);
    return 1;
#endif
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    const std::string cmd = argv[1];
    if (cmd == "midi") return midiCommand(argc, argv);
    if (cmd == "pads") return padsLive(argc, argv);
    if (cmd == "pads-demo") {
        if (argc < 3) { usage(); return 1; }
        return padsDemo(argv[2]);
    }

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
