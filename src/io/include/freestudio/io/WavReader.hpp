#pragma once

#include <optional>
#include <string>
#include <vector>

namespace freestudio::io {

struct WavData {
    int sampleRate = 0;
    std::vector<float> left, right; // mono files are copied to both sides
};

/// Reads 16/24/32-bit PCM or 32-bit float WAV, mono or stereo (extra channels are dropped).
/// A small stand-in until libsndfile lands in milestone 4.
std::optional<WavData> readWav(const std::string& path, std::string* error = nullptr);

} // namespace freestudio::io
