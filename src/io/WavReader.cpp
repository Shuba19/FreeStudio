#include "freestudio/io/WavReader.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace freestudio::io {

namespace {
std::uint32_t u32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
std::uint16_t u16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
} // namespace

std::optional<WavData> readWav(const std::string& path, std::string* error)
{
    auto fail = [&](const char* m) -> std::optional<WavData> { if (error) *error = m; return std::nullopt; };
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail("cannot open file");
    const std::vector<unsigned char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
        return fail("not a RIFF/WAVE file");

    std::uint16_t format = 0, channels = 0, bits = 0;
    std::uint32_t rate = 0;
    const unsigned char* data = nullptr;
    std::size_t dataLen = 0;
    for (std::size_t pos = 12; pos + 8 <= b.size();) {
        const std::size_t len = u32(&b[pos + 4]);
        const std::size_t body = pos + 8;
        if (body + len > b.size() && std::memcmp(&b[pos], "data", 4) != 0) return fail("truncated chunk");
        if (std::memcmp(&b[pos], "fmt ", 4) == 0 && len >= 16) {
            format = u16(&b[body]);
            channels = u16(&b[body + 2]);
            rate = u32(&b[body + 4]);
            bits = u16(&b[body + 14]);
            if (format == 0xFFFE && len >= 26) format = u16(&b[body + 24]); // WAVE_FORMAT_EXTENSIBLE
        } else if (std::memcmp(&b[pos], "data", 4) == 0) {
            data = &b[body];
            dataLen = std::min(len, b.size() - body);
        }
        pos = body + len + (len & 1);
    }
    if (!data || channels == 0 || rate == 0) return fail("missing fmt or data chunk");
    const bool pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
    const bool flt = format == 3 && bits == 32;
    if (!pcm && !flt) return fail("unsupported sample format (use 16/24/32-bit PCM or 32-bit float)");

    const std::size_t bps = bits / 8, frameBytes = bps * channels, frames = dataLen / frameBytes;
    WavData w;
    w.sampleRate = static_cast<int>(rate);
    w.left.resize(frames);
    w.right.resize(frames);
    auto sample = [&](const unsigned char* p) -> float {
        if (flt) { float f; std::memcpy(&f, p, 4); return f; }
        if (bits == 16) return static_cast<float>(static_cast<std::int16_t>(u16(p))) / 32768.0f;
        if (bits == 24) {
            std::int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
            if (v & 0x800000) v |= ~0xFFFFFF;
            return static_cast<float>(v) / 8388608.0f;
        }
        return static_cast<float>(static_cast<std::int32_t>(u32(p))) / 2147483648.0f;
    };
    for (std::size_t i = 0; i < frames; ++i) {
        const unsigned char* f = data + i * frameBytes;
        w.left[i] = sample(f);
        w.right[i] = channels > 1 ? sample(f + bps) : w.left[i];
    }
    return w;
}

} // namespace freestudio::io
