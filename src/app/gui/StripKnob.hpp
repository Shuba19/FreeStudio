#pragma once

#include "Studio.hpp"
#include "Surface.hpp"

namespace freestudio::app {

/// "+2.0 dB", "30% left", "low-pass 40%": a mixer value in words.
[[nodiscard]] QString stripText(core::StripParam param, double value);
/// A pot or fader of a mixer strip, with MIDI learn and automation in its menu.
[[nodiscard]] Param stripKnob(Studio& studio, int insert, core::StripParam param);

} // namespace freestudio::app
