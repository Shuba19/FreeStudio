#pragma once

#include <cstdint>
#include <string>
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
};

/// One channel in the channel rack (sampler, synth or plugin instrument).
struct Channel {
    std::string id;              // stable UUID
    std::string name;
    std::string deviceUri;       // e.g. "freestudio:sampler", an LV2 URI or a CLAP id
};

/// A pattern holds notes for many channels at once, as in pattern-first DAWs.
struct Pattern {
    struct Lane {
        std::string channelId;
        std::vector<Note> notes;
    };
    std::string id;
    std::string name;
    Ticks length = 16 * kStepTicks;
    std::vector<Lane> lanes;

    /// Toggle a step-sequencer step for a channel. Returns true if the step is now on.
    bool toggleStep(const std::string& channelId, int step);
};

/// A pattern block placed on a playlist track.
struct Clip {
    std::string patternId;
    int track = 0;
    Ticks start = 0;
};

struct Project {
    static constexpr const char* kFormat = "freestudio-project";
    static constexpr int kFormatVersion = 1;

    double tempoBpm = 140.0;
    std::vector<Channel> channels;
    std::vector<Pattern> patterns;
    std::vector<Clip> playlist;

    /// Convert ticks to seconds at the project tempo (no tempo map yet).
    [[nodiscard]] double ticksToSeconds(Ticks t) const;
};

} // namespace freestudio::core
