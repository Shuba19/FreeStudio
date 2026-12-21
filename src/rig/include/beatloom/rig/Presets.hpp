#pragma once

#include "beatloom/rig/ChainPreset.hpp"

#include <span>
#include <string_view>

namespace beatloom::rig {

struct BuiltinPreset {
    std::string_view slug;     // "desert-crunch"
    std::string_view json;     // a beatloom-rig document
};

/// Factory rig presets that ship with the app.
std::span<const BuiltinPreset> builtinPresets();
const BuiltinPreset* findBuiltinPreset(std::string_view slug) noexcept;

} // namespace beatloom::rig
