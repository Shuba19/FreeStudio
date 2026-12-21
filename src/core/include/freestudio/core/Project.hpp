#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::core {

/// Musical time is stored in ticks so tempo changes never move notes.
using Ticks = std::int64_t;
inline constexpr Ticks kPpq = 960;            // ticks per quarter note
inline constexpr Ticks kStepTicks = kPpq / 4;  // one 1/16 step

struct Note {
    Ticks start = 0;
    Ticks length = kStepTicks;
    std::uint8_t key = 60;       // MIDI note number
    float velocity = 0.8f;       // 0..1
    bool slide = false;          // glide the sounding note to this key instead of starting a new one

    friend bool operator==(const Note&, const Note&) = default;
};

/// One channel in the channel rack (sampler, synth or plugin instrument).
struct Channel {
    std::string id;              // stable UUID
    std::string name;
    std::string deviceUri;       // "freestudio:sampler", "freestudio:808", "freestudio:pluck",
                                 // or a plugin key such as "clap:com.example.synth"
    std::string sample;          // sampler only: "builtin:kick" or a file path
    std::string pluginState;     // plugin channels only: base64 of the plugin's opaque state
    std::uint32_t color = 0x3ee6b8;  // 0xRRGGBB
    float volume = 0.8f;         // 0..1 fader position, see faderGain()
    float pan = 0.0f;            // -1..1
    float pitch = 0.0f;          // semitones
    float decay = 0.5f;          // 0..1, synths and gated samples: how long a note rings
    float tone = 0.5f;           // 0..1, synths: brightness or drive
    bool oneShot = true;         // sampler: play to the end and ignore note length
    bool muted = false;
    bool pianoRoll = false;      // show the note preview instead of step buttons
    int chokeGroup = 0;          // 0 = none; a hit cuts the other channels in the group
    int insert = 0;              // mixer insert, 0 = master

    friend bool operator==(const Channel&, const Channel&) = default;
};

/// A pattern holds notes for many channels at once, as in pattern-first DAWs.
struct Pattern {
    struct Lane {
        std::string channelId;
        std::vector<Note> notes;
        friend bool operator==(const Lane&, const Lane&) = default;
    };
    std::string id;
    std::string name;
    Ticks length = 16 * kStepTicks;
    std::vector<Lane> lanes;

    /// Toggle a step-sequencer step for a channel. Returns true if the step is now on.
    bool toggleStep(const std::string& channelId, int step, std::uint8_t key = 60);
    /// The channel's notes, or nullptr when it has none in this pattern.
    [[nodiscard]] const Lane* lane(const std::string& channelId) const;
    /// The channel's lane, created on first use.
    Lane& laneFor(const std::string& channelId);

    friend bool operator==(const Pattern&, const Pattern&) = default;
};

/// A block on a playlist track: a pattern, or an audio file when `sample` is set.
struct Clip {
    std::string patternId;
    int track = 0;
    Ticks start = 0;
    Ticks length = 0;            // 0 = one pass of the pattern; longer clips repeat it
    std::string sample;          // audio clip source, same format as Channel::sample
    Ticks offset = 0;            // where in the pattern or file the clip begins (after slicing)
    Ticks fadeIn = 0;            // audio clips only, as are the next two
    Ticks fadeOut = 0;
    bool reversed = false;       // plays the same part of the file backwards

    friend bool operator==(const Clip&, const Clip&) = default;
};

enum class TrackKind : std::uint8_t {
    Pattern,   // channel rack patterns and loose sounds; each channel picks its own mixer strip
    Midi,      // one instrument, with note clips of its own
    Audio,     // audio clips
};

struct PlaylistTrack {
    std::string name;
    std::uint32_t color = 0x3ee6b8;
    bool muted = false;
    bool solo = false;
    TrackKind kind = TrackKind::Pattern;
    int insert = -1;             // MIDI and audio tracks: their own mixer strip
    std::string channelId;       // MIDI tracks: the instrument, a channel in the rack

    friend bool operator==(const PlaylistTrack&, const PlaylistTrack&) = default;
};

/// A plugin effect on a mixer insert.
struct PluginSlot {
    std::string id;              // stable UUID of this slot
    std::string key;             // "clap:..." or "lv2:..."
    std::string name;            // shown when the plugin is missing
    std::string state;           // base64 of the plugin's opaque state
    bool bypassed = false;

    friend bool operator==(const PluginSlot&, const PluginSlot&) = default;
};

/// The pots and the fader of a mixer strip. Each can be automated and MIDI-learned.
enum class StripParam : std::uint8_t { Gain, Drive, Filter, Pan, Volume, ReverbSend, ReverbPan, DelaySend, DelayPan };
inline constexpr std::size_t kStripParamCount = 9;

struct AutomationPoint {
    Ticks tick = 0;
    float value = 0.0f;          // in the parameter's own units

    friend bool operator==(const AutomationPoint&, const AutomationPoint&) = default;
};

/// How one strip parameter moves over the song: straight lines between points.
struct AutomationLane {
    StripParam param = StripParam::Volume;
    bool enabled = true;
    std::vector<AutomationPoint> points;   // sorted by tick

    [[nodiscard]] float at(double tick, float fallback) const noexcept;
    friend bool operator==(const AutomationLane&, const AutomationLane&) = default;
};

/// One mixer strip. The first twelve are fixed: strip 0 is the master, 10 and 11 the reverb and
/// delay buses. MIDI and audio tracks add their own strips after them.
/// Signal order: gain, saturation, filter, pedalboard, plugins, fader and pan, then the sends.
struct MixerInsert {
    std::string name;
    std::uint32_t color = 0x8b93a9;
    float gain = 0.0f;           // dB before everything else, -24..24
    float drive = 0.0f;          // 0..1 soft saturation, 0 = off
    float filter = 0.0f;         // -1..1: low-pass to the left, high-pass to the right, 0 = off
    float volume = 0.8f;         // 0..1 fader position, see faderGain()
    float pan = 0.0f;
    float reverbSend = 0.0f;     // 0..1, after the fader
    float delaySend = 0.0f;
    float reverbPan = 0.0f;      // -1..1 pan of what goes to the bus, 0 = as it is on the strip
    float delayPan = 0.0f;
    bool muted = false;
    bool solo = false;
    std::string rig;             // pedalboard as a freestudio-rig JSON document; empty = no pedals
    std::vector<PluginSlot> plugins;  // run after the pedalboard
    std::vector<AutomationLane> automation;   // at most one lane per parameter; plays in song mode

    [[nodiscard]] const AutomationLane* lane(StripParam p) const;
    [[nodiscard]] AutomationLane* lane(StripParam p);
    /// The parameter's value at a song position, automated or not.
    [[nodiscard]] float valueAt(StripParam p, double tick) const noexcept;

    friend bool operator==(const MixerInsert&, const MixerInsert&) = default;
};

struct StripParamInfo {
    StripParam param;
    const char* id;              // in project files and MIDI-learn targets
    const char* name;
    float min, max, fallback;
    float MixerInsert::*field;
};
/// In StripParam order.
[[nodiscard]] std::span<const StripParamInfo> stripParams() noexcept;
[[nodiscard]] inline const StripParamInfo& info(StripParam p) noexcept { return stripParams()[static_cast<std::size_t>(p)]; }
[[nodiscard]] std::optional<StripParam> stripParamFromId(std::string_view id) noexcept;

inline constexpr int kFixedInserts = 12;   // master, nine strips, reverb and delay
inline constexpr int kMaxInserts = 64;
inline constexpr int kReverbInsert = 10;
inline constexpr int kDelayInsert = 11;
inline constexpr Ticks kBarTicks = 4 * kPpq;   // 4/4 only for now

/// Fader position to linear gain: 0.8 is 0 dB, 1.0 is about +6 dB, 0 is silence.
[[nodiscard]] float faderGain(float position) noexcept;
[[nodiscard]] float faderDb(float position) noexcept;

/// A random RFC 4122 version 4 UUID.
[[nodiscard]] std::string newId();

struct Project {
    static constexpr const char* kFormat = "freestudio-project";
    static constexpr int kFormatVersion = 2;   // 2: MIDI and audio tracks, strip pots, automation

    double tempoBpm = 140.0;
    std::vector<Channel> channels;
    std::vector<Pattern> patterns;
    std::vector<Clip> playlist;
    std::vector<PlaylistTrack> tracks;
    std::vector<MixerInsert> mixer;
    double swing = 50.0;                 // 50 = straight, 66 = triplet feel, 75 = the most
    Ticks loopStart = 0, loopEnd = 0;    // song loop region; equal = loop the whole song

    [[nodiscard]] const Channel* channel(const std::string& id) const;
    [[nodiscard]] Channel* channel(const std::string& id);
    [[nodiscard]] const Pattern* pattern(const std::string& id) const;
    [[nodiscard]] Pattern* pattern(const std::string& id);
    /// How long a clip plays, resolving length 0 to one pass of its pattern.
    [[nodiscard]] Ticks clipLength(const Clip& clip) const;
    /// End of the last clip, rounded up to a bar.
    [[nodiscard]] Ticks songLength() const;

    /// Adds a track. MIDI and audio tracks get their own mixer strip, and MIDI tracks an
    /// instrument channel. It goes in at `at`, or last when that is negative. Returns its index,
    /// or -1 when the mixer is full.
    int addTrack(TrackKind kind, std::string name, std::uint32_t color, int at = -1);
    /// Deletes a track with its clips, and the strip, instrument and note clips that were only its own.
    void removeTrack(int index);
    /// Puts a new, empty note clip with its own pattern on a MIDI track. Returns the clip's index.
    int addMidiClip(int track, Ticks start, Ticks length);
    /// Whether a clip may lie on a track: no audio on MIDI tracks, only audio on audio tracks.
    [[nodiscard]] bool accepts(int track, const Clip& clip) const;
    /// Moves a clip's edges and keeps its content where it is on the timeline. Audio stops at the
    /// beginning of its file.
    void trim(Clip& clip, Ticks start, Ticks end) const;
    /// Cuts a clip in two at a song position. The second part goes to the end of the playlist.
    bool slice(int index, Ticks at);
    /// The MIDI track that plays this channel, or -1.
    [[nodiscard]] int trackOfChannel(const std::string& channelId) const;

    friend bool operator==(const Project&, const Project&) = default;

    /// Convert ticks to seconds at the project tempo (no tempo map yet).
    [[nodiscard]] double ticksToSeconds(Ticks t) const;
};

} // namespace freestudio::core
