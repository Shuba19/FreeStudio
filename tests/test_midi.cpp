#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioBackend.hpp"
#include "freestudio/midi/ControllerProfile.hpp"
#include "freestudio/midi/Json.hpp"
#include "freestudio/midi/MidiLearn.hpp"
#include "freestudio/midi/MidiMessage.hpp"
#include "freestudio/midi/PadEngineNode.hpp"
#include "freestudio/midi/PadMode.hpp"
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

using namespace freestudio;
using namespace freestudio::midi;

namespace {

std::vector<MidiMessage> parseAll(std::initializer_list<int> bytes)
{
    MidiParser p;
    std::vector<MidiMessage> out;
    MidiMessage m;
    for (int b : bytes)
        if (p.feed(static_cast<std::uint8_t>(b), m)) out.push_back(m);
    return out;
}

int countOns(const PadEvents& ev, bool repeatOnly = false)
{
    return static_cast<int>(std::count_if(ev.begin(), ev.end(), [&](const PadEvent& e) {
        return e.type == PadEvent::Type::NoteOn && (!repeatOnly || e.repeat);
    }));
}

void testParser()
{
    // Running status: two notes after one status byte.
    auto m = parseAll({0x99, 36, 100, 38, 90});
    CHECK(m.size() == 2);
    CHECK(m[1].isNoteOn() && m[1].data1() == 38 && m[1].channel() == 9);
    // Note-on velocity 0 is a note-off.
    m = parseAll({0x90, 60, 0});
    CHECK(m.size() == 1 && m[0].isNoteOff());
    // A clock byte inside a message does not break it.
    m = parseAll({0xB0, 7, 0xF8, 100});
    CHECK(m.size() == 2);
    CHECK(m[0].kind() == MidiMessage::Kind::Clock);
    CHECK(m[1].kind() == MidiMessage::Kind::ControlChange && m[1].data2() == 100);
    // SysEx is skipped, and the next message parses.
    m = parseAll({0xF0, 0x47, 0x7F, 0x10, 0xF7, 0xC0, 5});
    CHECK(m.size() == 1 && m[0].kind() == MidiMessage::Kind::ProgramChange && m[0].data1() == 5);
    // Stray data bytes with no status are ignored.
    CHECK(parseAll({10, 20, 30}).empty());
    // Pitch bend value.
    m = parseAll({0xE0, 0x00, 0x40});
    CHECK(m.size() == 1 && m[0].pitchBend() == 8192);
}

void testJson()
{
    json::ParseError err;
    auto v = json::parse(R"({"a": [1, 2.5, true, null], "s": "x\u00e9\n", "o": {"k": -3e2}})", &err);
    CHECK(v.has_value());
    CHECK((*v)["a"].asArray().size() == 4);
    CHECK((*v)["a"].asArray()[1].asNumber() == 2.5);
    CHECK((*v)["s"].asString() == "x\xc3\xa9\n");
    CHECK((*v)["o"]["k"].asInt() == -300);
    CHECK((*v)["missing"].isNull());
    // Round trip.
    auto again = json::parse(v->dump());
    CHECK(again.has_value() && again->dump() == v->dump());
    // Errors.
    CHECK(!json::parse("{\"a\": 1,}"));
    CHECK(!json::parse("[1 2]"));
    CHECK(!json::parse("\"open"));
    std::string deep(200, '[');
    CHECK(!json::parse(deep));
}

ControllerProfile mpdLikeProfile()
{
    auto v = json::parse(R"({
      "format": "freestudio-controller", "formatVersion": 1,
      "id": "test.mpd", "name": "Test MPD",
      "match": {"portName": ["MPD218"]},
      "pads": {"channel": 10, "polyPressure": true, "banks": [
        [36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51],
        [52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67]]},
      "controls": [
        {"id": "knob1", "type": "cc", "channel": 1, "number": 3},
        {"id": "enc1", "type": "cc", "channel": 1, "number": 20, "mode": "relative-twos"},
        {"id": "repeat", "type": "cc", "channel": 1, "number": 80, "role": "noteRepeat"},
        {"id": "next", "type": "note", "channel": 1, "number": 100, "role": "bankNext"},
        {"id": "rate", "type": "cc", "channel": 1, "number": 81, "role": "repeatRate"}
      ],
      "leds": {"channel": 10, "off": 0, "assigned": 1, "playing": 127}
    })");
    std::vector<ProfileError> errors;
    auto p = profileFromJson(*v, errors);
    CHECK(p.has_value());
    CHECK(errors.empty());
    return p ? *p : genericPadProfile();
}

void testProfiles()
{
    const auto p = mpdLikeProfile();
    CHECK(p.padChannel == 9);
    CHECK(p.padNotes.size() == 2);
    CHECK(p.matchesPort("MPD218 MIDI 1"));
    CHECK(p.matchesPort("mpd218 midi 1"));
    CHECK(!p.matchesPort("Launchpad"));
    const auto* enc = p.findControl(MidiMessage::cc(0, 20, 1));
    CHECK(enc && enc->mode == EncoderMode::RelativeTwos);
    CHECK(p.findControl(MidiMessage::cc(1, 20, 1)) == nullptr);   // wrong channel

    // Round trip through JSON.
    std::vector<ProfileError> errors;
    auto back = profileFromJson(profileToJson(p), errors);
    CHECK(back.has_value() && errors.empty());
    CHECK(back && back->padNotes == p.padNotes && back->controls.size() == p.controls.size());
    CHECK(back && back->leds.enabled && back->leds.channel == 9);

    // Validation reports every problem.
    auto bad = json::parse(R"({"format": "nope", "formatVersion": 1, "id": "", "name": "x",
        "pads": {"channel": 17, "banks": [[1,2,3]]},
        "controls": [{"id": "k", "type": "cc", "number": 300, "mode": "spin"}]})");
    errors.clear();
    CHECK(!profileFromJson(*bad, errors));
    CHECK(errors.size() >= 6);

    // Library: the longest match wins, bundled profiles load.
    ProfileLibrary lib;
    lib.add(genericPadProfile());
    lib.add(p);
    auto mini = p;
    mini.id = "test.mpd-mini";
    mini.portMatch = {"MPD218 MIDI"};
    lib.add(mini);
    CHECK(lib.match("MPD218 MIDI 1") && lib.match("MPD218 MIDI 1")->id == "test.mpd-mini");
    CHECK(lib.match("Unknown thing") == nullptr);

    ProfileLibrary bundled;
    std::vector<std::string> warnings;
    const int n = bundled.loadDirectory(FREESTUDIO_TEST_PROFILE_DIR, &warnings);
    for (const auto& w : warnings) std::fprintf(stderr, "profile warning: %s\n", w.c_str());
    CHECK(n >= 3);
    CHECK(warnings.empty());
    CHECK(bundled.match("MPD218 MIDI 1") && bundled.match("MPD218 MIDI 1")->id == "com.akaipro.mpd218");
}

void testMidiLearn()
{
    MidiLearn learn;
    learn.arm("mixer/1/volume");
    auto r = learn.handle(MidiMessage::cc(0, 7, 64));
    CHECK(r.learned.has_value() && r.learned->source.number == 7 && r.changes.empty());
    CHECK(!learn.armed());

    // Absolute with no known value: follows immediately.
    r = learn.handle(MidiMessage::cc(0, 7, 127));
    CHECK(r.changes.size() == 1 && std::abs(r.changes[0].value - 1.0f) < 1e-6f);

    // Soft takeover: the app moved the fader to 0.5, the knob sits at 0 and must catch up.
    learn.setCurrentValue("mixer/1/volume", 0.5f);
    CHECK(learn.handle(MidiMessage::cc(0, 7, 10)).changes.empty());
    CHECK(learn.handle(MidiMessage::cc(0, 7, 40)).changes.empty());
    r = learn.handle(MidiMessage::cc(0, 7, 70));   // crossed 0.5 between messages
    CHECK(r.changes.size() == 1);
    r = learn.handle(MidiMessage::cc(0, 7, 20));   // now it follows
    CHECK(r.changes.size() == 1 && std::abs(r.changes[0].value - 20.0f / 127.0f) < 1e-5f);

    // Relative encoder learned through a profile picks the profile's mode.
    const auto p = mpdLikeProfile();
    learn.arm("channel/abc/pitch");
    r = learn.handle(MidiMessage::cc(0, 20, 1), &p);
    CHECK(r.learned && r.learned->mode == EncoderMode::RelativeTwos);
    learn.setCurrentValue("channel/abc/pitch", 0.5f);
    r = learn.handle(MidiMessage::cc(0, 20, 127), &p);   // -1 tick
    CHECK(r.changes.size() == 1 && r.changes[0].value < 0.5f);

    // Relearning a control moves it to the new target.
    learn.arm("mixer/2/volume");
    learn.handle(MidiMessage::cc(0, 7, 5));
    CHECK(learn.mappings().size() == 2);
    CHECK(std::none_of(learn.mappings().begin(), learn.mappings().end(),
                       [](const MidiMapping& m) { return m.target == "mixer/1/volume"; }));

    // Encoder decoding.
    CHECK(MidiLearn::decodeRelative(EncoderMode::RelativeTwos, 127) == -1);
    CHECK(MidiLearn::decodeRelative(EncoderMode::RelativeOffset, 63) == -1);
    CHECK(MidiLearn::decodeRelative(EncoderMode::RelativeSignBit, 65) == -1);
    CHECK(MidiLearn::decodeRelative(EncoderMode::RelativeSignBit, 3) == 3);

    // Save and load.
    std::string err;
    auto loaded = MidiLearn::fromJson(learn.toJson(), &err);
    CHECK(loaded.has_value());
    CHECK(loaded && loaded->mappings().size() == learn.mappings().size());
}

void testPadMode()
{
    PadMode pads;
    PadEvents ev;

    // A hit plays the slot's channel and key.
    pads.press(0, 1.0f, 0.0, ev);
    CHECK(ev.size() == 1 && ev[0].type == PadEvent::Type::NoteOn && ev[0].key == 36 && ev[0].channel == 0);
    pads.release(0, 10.0, ev);
    CHECK(ev.size() == 2 && ev[1].type == PadEvent::Type::NoteOff);

    // Banks: bank B pad 1 plays key 52.
    ev.clear();
    pads.setBank(1);
    pads.press(0, 0.5f, 0.0, ev);
    CHECK(ev.size() == 1 && ev[0].key == 52 && ev[0].bank == 1);
    pads.setBank(0);
    pads.release(0, 5.0, ev);   // releases the bank-B note even after switching banks
    CHECK(ev.size() == 2 && ev[1].key == 52);

    // Note repeat at 1/16 (240 ticks): hold for one bar = 1 press + 15 repeats.
    ev.clear();
    pads.setNoteRepeat(true, 0.0, ev);
    pads.setRepeatRate(RepeatRate::Sixteenth);
    pads.press(2, 0.8f, 0.0, ev);
    for (double t = 0; t < 3840; t += 120) pads.advance(t, t + 120, ev);
    CHECK(countOns(ev) == 16);
    CHECK(countOns(ev, true) == 15);
    // Repeats land exactly on the grid.
    CHECK(std::all_of(ev.begin(), ev.end(), [](const PadEvent& e) {
        return !e.repeat || std::fmod(e.tick, 240.0) == 0.0;
    }));
    pads.release(2, 3840.0, ev);

    // Flam guard: a press 10 ticks before a grid line does not double-fire on it.
    ev.clear();
    pads.press(3, 0.8f, 230.0, ev);
    pads.advance(230.0, 480.0, ev);
    CHECK(countOns(ev) == 1);
    pads.advance(480.0, 481.0, ev);
    CHECK(countOns(ev) == 2);
    pads.release(3, 500.0, ev);

    // Pressure drives repeat velocity.
    ev.clear();
    pads.press(4, 1.0f, 0.0, ev);
    pads.pressure(4, 0.25f);
    pads.advance(1.0, 241.0, ev);
    CHECK(ev.size() >= 3 && std::abs(ev[ev.size() - 1].velocity - 0.25f) < 1e-6f);
    pads.release(4, 241.0, ev);
    pads.setNoteRepeat(false, 241.0, ev);

    // Swing: the second 1/16 moves later.
    ev.clear();
    pads.setNoteRepeat(true, 0.0, ev);
    pads.setRepeatSwing(66.0f);
    pads.press(5, 1.0f, 0.0, ev);
    pads.advance(1.0, 480.0, ev);
    CHECK(countOns(ev, true) == 1);
    CHECK(ev.size() >= 2 && std::abs(ev[ev.size() - 1].tick - (2 * 240 * 0.66)) < 0.01);
    pads.release(5, 480.0, ev);
    pads.setRepeatSwing(50.0f);

    // Latch: repeat keeps going after release, a second press stops it.
    ev.clear();
    pads.setRepeatLatch(true);
    pads.press(1, 1.0f, 0.0, ev);
    pads.release(1, 10.0, ev);
    pads.advance(10.0, 1000.0, ev);
    CHECK(countOns(ev, true) == 4);
    CHECK(pads.padActive(1));
    pads.press(1, 1.0f, 1000.0, ev);
    CHECK(!pads.padActive(1));
    const auto before = ev.size();
    pads.advance(1000.0, 2000.0, ev);
    CHECK(ev.size() == before);
    pads.setRepeatLatch(false);
    pads.setNoteRepeat(false, 2000.0, ev);

    // Choke: open hat (pad 11) is cut by closed hat (pad 7).
    ev.clear();
    pads.press(10, 1.0f, 0.0, ev);
    pads.press(6, 1.0f, 5.0, ev);
    CHECK(std::any_of(ev.begin(), ev.end(), [](const PadEvent& e) {
        return e.type == PadEvent::Type::Choke && e.key == 46;
    }));
    pads.release(10, 6.0, ev);
    pads.release(6, 6.0, ev);

    // Full level and 16 levels.
    ev.clear();
    pads.setFullLevel(true);
    pads.press(0, 0.1f, 0.0, ev);
    CHECK(ev[0].velocity == 1.0f);
    pads.release(0, 1.0, ev);
    pads.setFullLevel(false);
    ev.clear();
    pads.setSixteenLevels(true, 0, 0, PadMode::LevelsParam::Velocity);
    pads.press(3, 1.0f, 0.0, ev);
    CHECK(ev[0].key == 36 && std::abs(ev[0].velocity - 4.0f / 16.0f) < 1e-6f);
    pads.release(3, 1.0, ev);
    ev.clear();
    pads.setSixteenLevels(true, 0, 0, PadMode::LevelsParam::Pitch);
    pads.press(15, 1.0f, 0.0, ev);
    CHECK(ev[0].key == 36 + 7);
    pads.release(15, 1.0, ev);
    pads.setSixteenLevels(false, 0, 0, PadMode::LevelsParam::Velocity);

    // Empty pads play nothing.
    ev.clear();
    pads.slot(0, 9).channel = -1;
    pads.press(9, 1.0f, 0.0, ev);
    CHECK(ev.empty());
}

void testPadController()
{
    const auto profile = mpdLikeProfile();
    PadController ctl(profile);
    PadEvents ev;

    // Pad note on the pad channel -> pad 3 of bank A.
    CHECK(ctl.handle(MidiMessage::noteOn(9, 38, 127), 0.0, ev));
    CHECK(ev.size() == 1 && ev[0].pad == 2 && ev[0].key == 38);
    // Same note on another channel is not a pad, and with no thru channel it is not consumed.
    CHECK(!ctl.handle(MidiMessage::noteOn(0, 38, 127), 0.0, ev));
    // Hardware bank B note selects bank B.
    ev.clear();
    ctl.handle(MidiMessage::noteOn(9, 53, 100), 0.0, ev);
    CHECK(ev.size() == 1 && ev[0].bank == 1 && ev[0].pad == 1 && ev[0].key == 53);

    // Role CC: note repeat while held.
    ctl.handle(MidiMessage::cc(0, 80, 127), 0.0, ev);
    CHECK(ctl.pads().noteRepeat());
    ctl.handle(MidiMessage::cc(0, 80, 0), 0.0, ev);
    CHECK(!ctl.pads().noteRepeat());
    // Repeat rate knob: 0 -> 1/4, 127 -> 1/32T.
    ctl.handle(MidiMessage::cc(0, 81, 0), 0.0, ev);
    CHECK(ctl.pads().repeatRate() == RepeatRate::Quarter);
    ctl.handle(MidiMessage::cc(0, 81, 127), 0.0, ev);
    CHECK(ctl.pads().repeatRate() == RepeatRate::ThirtySecondTriplet);
    // Bank next button.
    ctl.handle(MidiMessage::noteOn(0, 100, 127), 0.0, ev);
    CHECK(ctl.pads().bank() == 1);

    // Generic knob CCs are left for MIDI learn.
    CHECK(!ctl.handle(MidiMessage::cc(0, 3, 64), 0.0, ev));

    // Keyboard thru.
    ctl.setThruChannel(20);
    ev.clear();
    CHECK(ctl.handle(MidiMessage::noteOn(0, 60, 100), 0.0, ev));
    CHECK(ev.size() == 1 && ev[0].channel == 20 && ev[0].pad == 0xFF);

    // LEDs: first collect sends all 16, then only changes.
    ctl.pads().setBank(0);
    std::array<MidiMessage, 16> leds{};
    auto n = ctl.collectLedUpdates(leds);
    CHECK(n == 16);
    CHECK(leds[0].channel() == 9 && leds[0].data1() == 36);
    n = ctl.collectLedUpdates(leds);
    CHECK(n == 0);
    ev.clear();
    ctl.handle(MidiMessage::noteOn(9, 40, 100), 0.0, ev);
    n = ctl.collectLedUpdates(leds);
    CHECK(n == 1 && leds[0].data1() == 40 && leds[0].data2() == 127);
}

void testRecording()
{
    core::Pattern pat;
    pat.length = 16 * core::kStepTicks;   // one bar
    QuantiseSettings q;
    recordHit(pat, "kick", 250.0, 36, 0.9f, q);             // snaps to 240
    recordHit(pat, "kick", 3840.0 + 5.0, 36, 0.5f, q);      // wraps to 0
    recordHit(pat, "kick", 3830.0, 36, 0.7f, q);            // snaps to 3840 -> loop point -> 0, keeps louder
    CHECK(pat.lanes.size() == 1);
    const auto& notes = pat.lanes[0].notes;
    CHECK(notes.size() == 2);
    CHECK(notes[0].start == 0 && std::abs(notes[0].velocity - 0.7f) < 1e-6f);
    CHECK(notes[1].start == 240);
    // Half-strength quantise.
    core::Pattern p2;
    QuantiseSettings half;
    half.strength = 0.5f;
    recordHit(p2, "snare", 260.0, 38, 1.0f, half);
    CHECK(p2.lanes[0].notes[0].start == 250);
    // Quantise off.
    core::Pattern p3;
    QuantiseSettings off;
    off.enabled = false;
    recordHit(p3, "snare", 263.4, 38, 1.0f, off);
    CHECK(p3.lanes[0].notes[0].start == 263);
}

void testEngineNode()
{
    // MIDI pushed into the node makes sound; nothing comes out before that.
    auto node = std::make_unique<PadEngineNode>(genericPadProfile(), 120.0);
    auto* pads = node.get();
    engine::AudioGraph g;
    g.addNode(std::move(node));
    g.send({engine::EngineCommand::Type::Play, 0.0f});
    g.prepare(48000.0, 128);

    std::vector<float> l(128), r(128);
    g.process(l, r);
    CHECK(std::all_of(l.begin(), l.end(), [](float s) { return s == 0.0f; }));

    // Note repeat at 1/16 at 120 BPM (1/16 = 125 ms): run to just under 0.5 s in total,
    // so the grid lines at 125, 250 and 375 ms repeat the press -> 4 hits.
    PadEvents setup;
    pads->controller().pads().setNoteRepeat(true, 0.0, setup);   // configure before the run only
    pads->pushMidi(MidiMessage::noteOn(9, 36, 127));
    float peak = 0.0f;
    const int blocks = static_cast<int>(48000 * 0.5 / 128) - 1;   // plus the silent block above
    for (int b = 0; b < blocks; ++b) {
        std::fill(l.begin(), l.end(), 0.0f);
        std::fill(r.begin(), r.end(), 0.0f);
        g.process(l, r);
        for (float s : l) peak = std::max(peak, std::abs(s));
    }
    CHECK(peak > 0.1f);
    int hits = 0;
    while (pads->popHit()) ++hits;
    CHECK(hits == 4);

    // Regression: repeats whose tick falls between a block's last frame and the next block
    // used to be dropped. A low sample rate and tiny blocks make that gap 10% of the timeline.
    auto node2 = std::make_unique<PadEngineNode>(genericPadProfile(), 120.0);
    auto* p2 = node2.get();
    engine::AudioGraph g2;
    g2.addNode(std::move(node2));
    g2.send({engine::EngineCommand::Type::Play, 0.0f});
    g2.prepare(1000.0, 10);
    p2->controller().pads().setRepeatRate(RepeatRate::ThirtySecondTriplet);
    p2->controller().pads().setNoteRepeat(true, 0.0, setup);
    p2->pushMidi(MidiMessage::noteOn(0, 42, 100));
    std::vector<float> l2(10), r2(10);
    std::vector<double> ticks;
    for (int b = 0; b < 500; ++b) {
        g2.process(l2, r2);
        while (auto h = p2->popHit()) ticks.push_back(h->tick);
    }
    CHECK(ticks.size() > 100);
    bool evenlySpaced = true;
    for (std::size_t k = 2; k < ticks.size(); ++k)
        if (std::abs(ticks[k] - ticks[k - 1] - 80.0) > 1e-6) evenlySpaced = false;
    CHECK(evenlySpaced);
}

} // namespace

int main()
{
    testParser();
    testJson();
    testProfiles();
    testMidiLearn();
    testPadMode();
    testPadController();
    testRecording();
    testEngineNode();
    TEST_MAIN_END();
}
