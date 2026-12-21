#pragma once

#include "freestudio/rig/Pedalboard.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace freestudio::rig {

/// Serialized form of a pedalboard: what goes in an "effect-chain" .fspack (content/rig.json)
/// and in project.json for a rig insert.
///
/// {
///   "format": "freestudio-rig", "formatVersion": 1, "name": "Desert crunch",
///   "inputGainDb": 0, "outputGainDb": -3,
///   "chain": [
///     { "device": "rig.pedal.verdant-drive", "bypassed": false, "params": { "drive": 3.5, "tone": 6, "level": 7 } },
///     { "device": "rig.amp.union-crunch", "params": { "gain": 6 } },
///     { "device": "rig.cab.closed-412" }
///   ]
/// }
struct ChainPreset {
    static constexpr std::string_view kFormat = "freestudio-rig";
    static constexpr int kFormatVersion = 1;

    struct Entry {
        std::string device;
        bool bypassed = false;
        std::vector<std::pair<std::string, float>> params; // only the ones that are set
    };

    std::string name;
    float inputGainDb = 0.0f;
    float outputGainDb = 0.0f;
    std::vector<Entry> chain;
};

/// Captures the current state of a board (UI thread).
ChainPreset capture(const Pedalboard& board, std::string name);

/// Replaces the board's chain with the preset (UI thread). Unknown devices and parameters are
/// skipped and reported as warnings, so a preset from a newer version still loads what it can.
std::vector<std::string> apply(const ChainPreset& preset, Pedalboard& board);

std::string toJson(const ChainPreset& preset);
/// Returns nullopt on a syntax or format error, with a message in `error`.
std::optional<ChainPreset> fromJson(std::string_view text, std::string* error = nullptr);

} // namespace freestudio::rig
