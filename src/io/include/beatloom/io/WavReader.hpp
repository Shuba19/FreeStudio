#pragma once

#include <optional>
#include <string>
#include <vector>

namespace beatloom::io {

struct WavData {
    std::vector<float> left, right; ///< mono files fill both
    int sampleRate = 0;
};

/// Reads 16/24/32-bit PCM and 32-bit float WAV, mono or stereo (extra channels dropped).
/// Minimal on purpose: libsndfile replaces this in milestone 4.
std::optional<WavData> readWav(const std::string& path);

} // namespace beatloom::io
