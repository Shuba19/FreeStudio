#include "beatloom/io/WavReader.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace beatloom::io {

namespace {
std::uint32_t u32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
std::uint16_t u16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
} // namespace

std::optional<WavData> readWav(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    const std::vector<unsigned char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
        return std::nullopt;

    std::uint16_t format = 0, channels = 0, bits = 0;
    std::uint32_t rate = 0;
    const unsigned char* data = nullptr;
    std::size_t dataSize = 0;
    for (std::size_t p = 12; p + 8 <= b.size();) {
        const std::uint32_t size = u32(&b[p + 4]);
        const unsigned char* body = &b[p + 8];
        const std::size_t avail = std::min<std::size_t>(size, b.size() - p - 8);
        if (std::memcmp(&b[p], "fmt ", 4) == 0 && avail >= 16) {
            format = u16(body);
            channels = u16(body + 2);
            rate = u32(body + 4);
            bits = u16(body + 14);
            if (format == 0xFFFE && avail >= 26) // WAVE_FORMAT_EXTENSIBLE: real format in the sub-GUID
                format = u16(body + 24);
        } else if (std::memcmp(&b[p], "data", 4) == 0) {
            data = body;
            dataSize = avail;
        }
        p += 8 + size + (size & 1u);
    }
    if (!data || channels == 0 || rate == 0)
        return std::nullopt;
    const bool isFloat = format == 3 && bits == 32;
    const bool isPcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
    if (!isFloat && !isPcm)
        return std::nullopt;

    const std::size_t bytes = bits / 8u;
    const std::size_t frames = dataSize / (bytes * channels);
    WavData w;
    w.sampleRate = static_cast<int>(rate);
    w.left.resize(frames);
    w.right.resize(frames);
    auto sample = [&](const unsigned char* s) -> float {
        if (isFloat) {
            float f;
            std::memcpy(&f, s, 4);
            return f;
        }
        if (bits == 16)
            return static_cast<float>(static_cast<std::int16_t>(u16(s))) / 32768.0f;
        if (bits == 24) {
            std::int32_t v = s[0] | (s[1] << 8) | (s[2] << 16);
            if (v & 0x800000)
                v -= 0x1000000;
            return static_cast<float>(v) / 8388608.0f;
        }
        return static_cast<float>(static_cast<double>(static_cast<std::int32_t>(u32(s))) / 2147483648.0);
    };
    for (std::size_t i = 0; i < frames; ++i) {
        const unsigned char* f = data + i * bytes * channels;
        w.left[i] = sample(f);
        w.right[i] = channels > 1 ? sample(f + bytes) : w.left[i];
    }
    return w;
}

} // namespace beatloom::io
