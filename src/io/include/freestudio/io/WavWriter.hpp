#pragma once

#include <string>
#include <vector>

namespace freestudio::io {

/// Writes a 32-bit float stereo WAV file. libsndfile replaces this in milestone 4.
bool writeWavStereoFloat(const std::string& path, const std::vector<float>& left,
                         const std::vector<float>& right, int sampleRate);

} // namespace freestudio::io
