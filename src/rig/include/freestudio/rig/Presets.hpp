#pragma once

#include "freestudio/rig/ChainPreset.hpp"

#include <span>
#include <string_view>

namespace freestudio::rig {

struct BuiltinPreset {
    std::string_view slug;     // "desert-crunch"
    std::string_view json;     // a freestudio-rig document
};

/// Factory rig presets that ship with the app.
std::span<const BuiltinPreset> builtinPresets();
const BuiltinPreset* findBuiltinPreset(std::string_view slug) noexcept;

} // namespace freestudio::rig
