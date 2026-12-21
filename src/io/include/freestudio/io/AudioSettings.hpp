#pragma once

#include "freestudio/io/AudioDevice.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace freestudio::io {

/// Audio settings as a small key=value file, e.g. ~/.config/freestudio/audio.conf:
///   backend=pipewire
///   output=alsa_output.usb-Focusrite_Scarlett_2i2-00.pro-output-0
///   rate=48000
///   buffer=128
///   master=3,4          (1-based, as printed on the interface)
///   inputs=1,2
///   threads=0            (mixer threads; 0 = automatic, 1 = no multithreading)
/// Unknown keys are ignored so newer files still load.
[[nodiscard]] std::string serializeAudioConfig(const AudioConfig& config);
[[nodiscard]] AudioConfig parseAudioConfig(std::string_view text, std::string* warnings = nullptr);

/// $XDG_CONFIG_HOME/freestudio/audio.conf, or ~/.config/freestudio/audio.conf.
[[nodiscard]] std::string defaultAudioSettingsPath();
[[nodiscard]] std::optional<AudioConfig> loadAudioConfig(const std::string& path);
bool saveAudioConfig(const std::string& path, const AudioConfig& config);

/// Parses "1,2,5-8" (1-based, as on the hardware) into 0-based channel indices.
[[nodiscard]] std::optional<std::vector<std::uint32_t>> parseChannelList(std::string_view text);

} // namespace freestudio::io
