#pragma once

#include "freestudio/core/Project.hpp"

#include <cstdint>
#include <string>

namespace freestudio::studio {

/// Twelve mixer strips and six playlist tracks, with reverb and delay buses ready to use.
[[nodiscard]] core::Project blankProject();
/// The File > New project: a drum kit, an 808 and a synth in an empty pattern.
[[nodiscard]] core::Project starterKit();
/// A short finished beat, opened on first start so Play makes music right away.
[[nodiscard]] core::Project demoBeat();

/// A new sampler channel for a sound.
[[nodiscard]] core::Channel samplerChannel(const std::string& source, std::uint32_t color, int insert);

/// The channel colour cycle used across the app.
[[nodiscard]] std::uint32_t paletteColor(std::size_t index);

} // namespace freestudio::studio
