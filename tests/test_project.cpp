#include "freestudio/core/Project.hpp"
#include "check.hpp"

#include <cmath>

using namespace freestudio::core;

namespace {
void tracksOwnTheirStrip()
{
    Project p;
    p.mixer.resize(kFixedInserts);
    p.patterns.push_back({});
    p.patterns[0].id = "main";
    CHECK(p.addTrack(TrackKind::Pattern, "Drums", 0) == 0);
    CHECK(p.addTrack(TrackKind::Midi, "Keys", 0) == 1);
    CHECK(p.addTrack(TrackKind::Audio, "Vox", 0, 1) == 1);   // between the two
    CHECK(p.tracks[2].name == "Keys" && p.tracks[2].insert == 12 && p.tracks[1].insert == 13);
    CHECK(p.mixer.size() == 14 && p.mixer[13].name == "Vox");
    CHECK(p.channels.size() == 1 && p.channels[0].insert == 12 && p.trackOfChannel(p.channels[0].id) == 2);

    const int clip = p.addMidiClip(2, kBarTicks, kBarTicks);
    CHECK(clip == 0 && p.patterns.size() == 2);
    Clip audio;
    audio.sample = "x.wav";
    CHECK(p.accepts(0, audio) && p.accepts(1, audio) && !p.accepts(2, audio) && !p.accepts(3, audio));
    CHECK(!p.accepts(1, p.playlist[0]) && p.accepts(2, p.playlist[0]));

    p.removeTrack(1);   // everything after it moves up, in the list and in the mixer
    CHECK(p.tracks[1].name == "Keys" && p.playlist[0].track == 1 && p.mixer.size() == 13 && p.channels[0].insert == 12);
    p.removeTrack(1);
    CHECK(p.playlist.empty() && p.channels.empty() && p.patterns.size() == 1 && p.mixer.size() == 12);

    while (p.addTrack(TrackKind::Audio, "x", 0) >= 0) {}
    CHECK(p.mixer.size() == static_cast<std::size_t>(kMaxInserts));
}

void cutsKeepTheSound()
{
    Project p;
    p.tracks.resize(1);
    Clip c;
    c.sample = "x.wav";
    c.start = 1000;
    c.length = 1000;
    c.fadeIn = 100;
    c.fadeOut = 200;
    p.playlist = {c};
    CHECK(!p.slice(0, 1000) && !p.slice(0, 2000) && p.slice(0, 1400));
    const auto a = p.playlist[0], b = p.playlist[1];
    CHECK(a.offset == 0 && a.length == 400 && a.fadeIn == 100 && a.fadeOut == 0);
    CHECK(b.start == 1400 && b.offset == 400 && b.length == 600 && b.fadeIn == 0 && b.fadeOut == 200);
    c.reversed = true;   // the first part on the timeline is the last part of the file
    p.playlist = {c};
    CHECK(p.slice(0, 1400));
    CHECK(p.playlist[0].offset == 600 && p.playlist[1].offset == 0);
    c.reversed = false;
    p.trim(c, 500, 2000);   // nothing before the start of the file
    CHECK(c.start == 1000 && c.length == 1000);
    p.trim(c, 1900, 2000);
    CHECK(c.offset == 900 && c.length == 100 && c.fadeIn + c.fadeOut <= 100);
}

void automationRamps()
{
    AutomationLane l;
    CHECK(l.at(5, 0.3f) == 0.3f);
    l.points = {{100, 0.0f}, {200, 1.0f}, {200, 0.5f}};
    CHECK(l.at(0, 9) == 0.0f && std::abs(l.at(150, 9) - 0.5f) < 1e-6f && l.at(300, 9) == 0.5f);
    l.enabled = false;
    MixerInsert m;
    m.automation = {l};
    m.volume = 0.7f;
    CHECK(m.valueAt(StripParam::Volume, 150) == 0.7f);
    for (const auto& i : stripParams())
        CHECK(info(i.param).param == i.param && stripParamFromId(i.id) == i.param);
}
} // namespace

int main()
{
    tracksOwnTheirStrip();
    cutsKeepTheSound();
    automationRamps();
    Pattern p;
    CHECK(p.toggleStep("kick", 0));
    CHECK(p.toggleStep("kick", 4));
    CHECK(p.lanes.size() == 1);
    CHECK(p.lanes[0].notes.size() == 2);
    CHECK(p.lanes[0].notes[1].start == 4 * kStepTicks);
    CHECK(!p.toggleStep("kick", 0)); // toggling again removes the note
    CHECK(p.lanes[0].notes.size() == 1);

    Project proj;
    proj.tempoBpm = 120.0;
    CHECK(std::abs(proj.ticksToSeconds(kPpq) - 0.5) < 1e-9); // one beat at 120 BPM
    TEST_MAIN_END();
}
