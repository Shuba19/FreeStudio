#include "freestudio/studio/Templates.hpp"

#include "freestudio/studio/SampleBank.hpp"

#include <array>
#include <string_view>

namespace freestudio::studio {

using core::kBarTicks;
using core::kStepTicks;

namespace {
constexpr std::array<std::uint32_t, 8> kPalette{0xff6b6b, 0xffb547, 0x7bd88f, 0x5ec8ff, 0xa78bfa, 0xff5fa2, 0x3ee6b8, 0xf0e6d2};

void steps(core::Pattern& p, const core::Channel& c, std::string_view pattern, std::uint8_t key = 60)
{
    // '.' = rest, '1'-'9' = velocity
    for (std::size_t i = 0; i < pattern.size(); ++i)
        if (pattern[i] != '.')
            p.laneFor(c.id).notes.push_back(
                {static_cast<core::Ticks>(i) * kStepTicks, kStepTicks, key, static_cast<float>(pattern[i] - '0') / 9.0f, false});
}

void note(core::Pattern& p, const core::Channel& c, int step, int length, int key, float velocity, bool slide = false)
{
    p.laneFor(c.id).notes.push_back({step * kStepTicks, length * kStepTicks, static_cast<std::uint8_t>(key), velocity, slide});
}
} // namespace

std::uint32_t paletteColor(std::size_t index) { return kPalette[index % kPalette.size()]; }

core::Channel samplerChannel(const std::string& source, std::uint32_t color, int insert)
{
    core::Channel c;
    c.id = core::newId();
    c.name = sampleDisplayName(source);
    c.deviceUri = "freestudio:sampler";
    c.sample = source;
    c.color = color;
    c.insert = insert;
    return c;
}

core::Project blankProject()
{
    core::Project p;
    struct Strip {
        const char* name;
        std::uint32_t color;
    };
    static constexpr std::array<Strip, core::kFixedInserts> kStrips{{{"Master", 0xe7eaf3}, {"Kick", 0xff6b6b},
        {"Snare", 0xffb547}, {"808", 0xff5fa2}, {"Hats", 0x3ee6b8}, {"Perc", 0xa78bfa}, {"Synth", 0x7bd88f},
        {"Vox", 0xf0e6d2}, {"Deck", 0xf0e6d2}, {"FX", 0xa78bfa}, {"Reverb", 0x5ec8ff}, {"Delay", 0x5ec8ff}}};
    for (const auto& s : kStrips) {
        core::MixerInsert m;
        m.name = s.name;
        m.color = s.color;
        p.mixer.push_back(std::move(m));
    }
    p.mixer[core::kReverbInsert].rig =
        R"({"format":"freestudio-rig","formatVersion":1,"name":"Reverb bus","chain":[{"device":"rig.pedal.glasshouse-verb","params":{"decay":6,"tone":6,"predelay":18,"mix":100}}]})";
    p.mixer[core::kDelayInsert].rig =
        R"({"format":"freestudio-rig","formatVersion":1,"name":"Delay bus","chain":[{"device":"rig.pedal.ember-echo","params":{"time":321,"feedback":4,"tone":5,"mix":100}}]})";
    static constexpr std::array<const char*, 6> kTracks{"Drums", "Hats", "808", "Melody", "Vinyl", "FX"};
    static constexpr std::array<std::uint32_t, 6> kColors{0xff6b6b, 0x3ee6b8, 0xff5fa2, 0x7bd88f, 0xf0e6d2, 0xa78bfa};
    for (std::size_t i = 0; i < kTracks.size(); ++i)
        (void)p.addTrack(core::TrackKind::Pattern, kTracks[i], kColors[i]);
    p.patterns.push_back({core::newId(), "Pattern 1", kBarTicks, {}});
    return p;
}

core::Project starterKit()
{
    auto p = blankProject();
    p.channels.push_back(samplerChannel("builtin:kick", kPalette[0], 1));
    p.channels.push_back(samplerChannel("builtin:snare", kPalette[1], 2));
    p.channels.push_back(samplerChannel("builtin:clap", kPalette[1], 2));
    p.channels.push_back(samplerChannel("builtin:hat", kPalette[6], 4));
    p.channels.push_back(samplerChannel("builtin:openhat", kPalette[3], 4));
    p.channels.push_back(samplerChannel("builtin:perc", kPalette[4], 5));
    p.channels[3].chokeGroup = p.channels[4].chokeGroup = 1;
    p.channels[3].volume = p.channels[4].volume = 0.62f;
    p.channels[0].volume = 0.74f;
    p.channels[1].volume = 0.71f;
    p.channels[2].volume = 0.66f;
    p.channels[5].volume = 0.62f;

    core::Channel bass;
    bass.id = core::newId();
    bass.name = "808 Glide";
    bass.deviceUri = "freestudio:808";
    bass.color = kPalette[5];
    bass.insert = 3;
    bass.oneShot = false;
    bass.pianoRoll = true;
    bass.volume = 0.68f;
    bass.decay = 0.6f;
    p.channels.push_back(bass);

    core::Channel pluck = bass;
    pluck.id = core::newId();
    pluck.name = "Pluck";
    pluck.deviceUri = "freestudio:pluck";
    pluck.color = kPalette[2];
    pluck.insert = 6;
    pluck.volume = 0.63f;
    pluck.decay = 0.45f;
    p.channels.push_back(pluck);
    p.mixer[6].reverbSend = 0.45f;
    p.mixer[6].delaySend = 0.4f;
    p.mixer[2].reverbSend = 0.25f;
    return p;
}

core::Project demoBeat()
{
    auto p = starterKit();
    p.tracks[1].name = "Vox";
    p.tempoBpm = 142.0;
    p.swing = 54.0;
    p.channels.push_back(samplerChannel("builtin:vox", kPalette[7], 7));
    p.channels.back().volume = 0.6f;
    p.channels.push_back(samplerChannel("builtin:riser", kPalette[4], 9));
    p.channels.back().volume = 0.55f;
    p.channels.push_back(samplerChannel("builtin:impact", kPalette[4], 9));
    p.channels.back().volume = 0.7f;
    p.mixer[7].reverbSend = 0.55f;
    p.mixer[7].delaySend = 0.5f;
    p.mixer[3].rig =
        R"({"format":"freestudio-rig","formatVersion":1,"name":"808 grit","outputGainDb":-1,"chain":[{"device":"rig.pedal.velvet-squeeze","params":{"sustain":3,"attack":12,"level":5,"blend":70}},{"device":"rig.pedal.verdant-drive","bypassed":true,"params":{"drive":2.5,"tone":4,"level":5}}]})";
    const auto& ch = p.channels;

    p.patterns.clear();
    const auto add = [&](const char* name, int bars) -> core::Pattern& {
        p.patterns.push_back({core::newId(), name, bars * kBarTicks, {}});
        return p.patterns.back();
    };
    p.patterns.reserve(8);
    auto& hook = add("Hook drums", 1);
    steps(hook, ch[0], "9.......8.6.....");
    steps(hook, ch[1], "....8.......8...");
    steps(hook, ch[2], "....7.......7..5");
    steps(hook, ch[3], "8.567.548.567.67");
    steps(hook, ch[4], "......6.........");
    steps(hook, ch[5], "...5.....6...4..");
    auto& intro = add("Intro drums", 1);
    steps(intro, ch[0], "9.........6.....");
    steps(intro, ch[2], "............7...");
    steps(intro, ch[3], "7...6...7...6.4.");

    auto& bass = add("808 Glide", 2);   // F minor
    note(bass, ch[6], 0, 5, 29, 0.95f);
    note(bass, ch[6], 6, 2, 29, 0.7f);
    note(bass, ch[6], 8, 4, 32, 0.85f);
    note(bass, ch[6], 12, 4, 36, 0.9f, true);
    note(bass, ch[6], 16, 6, 29, 0.95f);
    note(bass, ch[6], 22, 2, 27, 0.75f, true);
    note(bass, ch[6], 24, 3, 25, 0.85f);
    note(bass, ch[6], 28, 4, 27, 0.8f, true);

    auto& melody = add("Pluck melody", 2);
    static constexpr int kMelody[][3] = {{0, 2, 72}, {2, 2, 75}, {4, 2, 68}, {8, 2, 72}, {10, 2, 77}, {12, 3, 75},
                                         {16, 2, 72}, {18, 2, 68}, {20, 2, 65}, {24, 4, 70}, {28, 3, 67}};
    for (const auto& n : kMelody)
        note(melody, ch[7], n[0], n[1], n[2], n[0] % 8 == 0 ? 0.85f : 0.65f);
    for (const int key : {53, 60, 68})
        note(melody, ch[7], 0, 14, key, 0.45f);
    for (const int key : {49, 56, 65})
        note(melody, ch[7], 16, 14, key, 0.45f);

    auto& vox = add("Vox chops", 2);
    steps(vox, ch[8], ".......7.........");
    note(vox, ch[8], 22, 1, 63, 0.6f);
    note(vox, ch[8], 23, 1, 58, 0.6f);
    auto& riser = add("Riser", 1);
    steps(riser, ch[9], "7");
    auto& impact = add("Impact", 1);
    steps(impact, ch[10], "8");

    const auto place = [&](const core::Pattern& pat, int track, int bar, int bars) {
        core::Clip c;
        c.patternId = pat.id;
        c.track = track;
        c.start = bar * kBarTicks;
        c.length = bars * kBarTicks;
        p.playlist.push_back(std::move(c));
    };
    place(intro, 0, 0, 4);
    place(hook, 0, 4, 4);
    place(hook, 0, 8, 4);
    place(hook, 0, 12, 4);
    place(bass, 2, 4, 4);
    place(bass, 2, 8, 4);
    place(bass, 2, 12, 4);
    place(melody, 3, 0, 8);
    place(melody, 3, 8, 8);
    place(vox, 1, 8, 8);
    place(riser, 5, 3, 1);
    place(impact, 5, 4, 1);
    place(riser, 5, 7, 1);
    place(impact, 5, 8, 1);
    core::Clip crackle;
    crackle.track = 4;
    crackle.length = 4 * kBarTicks;
    crackle.sample = "builtin:crackle";
    p.playlist.push_back(std::move(crackle));
    return p;
}

} // namespace freestudio::studio
