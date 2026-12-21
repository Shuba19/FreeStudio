#include "freestudio/io/WavWriter.hpp"

#include <cstdint>
#include <fstream>

namespace freestudio::io {

namespace {
template <typename T>
void put(std::ofstream& out, T v)
{
    out.write(reinterpret_cast<const char*>(&v), sizeof(T)); // little-endian hosts only, fine for x86/ARM Linux
}
} // namespace

bool writeWavStereoFloat(const std::string& path, const std::vector<float>& left,
                         const std::vector<float>& right, int sampleRate)
{
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;

    const auto frames = static_cast<std::uint32_t>(std::min(left.size(), right.size()));
    const std::uint16_t channels = 2, bits = 32, format = 3; // 3 = IEEE float
    const std::uint32_t dataBytes = frames * channels * (bits / 8);

    out.write("RIFF", 4);
    put<std::uint32_t>(out, 36 + dataBytes);
    out.write("WAVEfmt ", 8);
    put<std::uint32_t>(out, 16);
    put<std::uint16_t>(out, format);
    put<std::uint16_t>(out, channels);
    put<std::uint32_t>(out, static_cast<std::uint32_t>(sampleRate));
    put<std::uint32_t>(out, static_cast<std::uint32_t>(sampleRate) * channels * (bits / 8));
    put<std::uint16_t>(out, static_cast<std::uint16_t>(channels * (bits / 8)));
    put<std::uint16_t>(out, bits);
    out.write("data", 4);
    put<std::uint32_t>(out, dataBytes);
    for (std::uint32_t i = 0; i < frames; ++i) {
        put<float>(out, left[i]);
        put<float>(out, right[i]);
    }
    return static_cast<bool>(out);
}

} // namespace freestudio::io
