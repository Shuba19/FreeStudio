#pragma once
// Conversions between the engine's planar float and the interleaved integer or float
// formats sound cards use. Real-time safe: no allocation, no branches on format inside loops.

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace freestudio::io::detail {

enum class SampleFormat : std::uint8_t { Float32, Int32, Int24In32, Int24Packed, Int16 };

[[nodiscard]] constexpr std::uint32_t bytesPerSample(SampleFormat f) noexcept
{
    switch (f) {
    case SampleFormat::Float32:
    case SampleFormat::Int32:
    case SampleFormat::Int24In32: return 4;
    case SampleFormat::Int24Packed: return 3;
    case SampleFormat::Int16: return 2;
    }
    return 4;
}

[[nodiscard]] inline float clampUnit(float s) noexcept { return std::clamp(s, -1.0f, 1.0f); }

/// planar[c][i] -> interleaved device frames. Device channels >= numPlanar get silence.
inline void interleave(const float* const* planar, std::uint32_t numPlanar, void* dst,
                       std::uint32_t deviceChannels, std::uint32_t frames, SampleFormat fmt) noexcept
{
    auto* out = static_cast<std::uint8_t*>(dst);
    const auto bps = bytesPerSample(fmt);
    for (std::uint32_t i = 0; i < frames; ++i) {
        for (std::uint32_t c = 0; c < deviceChannels; ++c) {
            const float s = c < numPlanar ? clampUnit(planar[c][i]) : 0.0f;
            std::uint8_t* p = out + (static_cast<std::size_t>(i) * deviceChannels + c) * bps;
            switch (fmt) {
            case SampleFormat::Float32: std::memcpy(p, &s, 4); break;
            case SampleFormat::Int32: {
                const auto v = static_cast<std::int32_t>(static_cast<double>(s) * 2147483647.0);
                std::memcpy(p, &v, 4);
                break;
            }
            case SampleFormat::Int24In32: {
                const auto v = static_cast<std::int32_t>(s * 8388607.0f);
                std::memcpy(p, &v, 4);
                break;
            }
            case SampleFormat::Int24Packed: {
                const auto v = static_cast<std::int32_t>(s * 8388607.0f);
                p[0] = static_cast<std::uint8_t>(v & 0xff);
                p[1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
                p[2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
                break;
            }
            case SampleFormat::Int16: {
                const auto v = static_cast<std::int16_t>(s * 32767.0f);
                std::memcpy(p, &v, 2);
                break;
            }
            }
        }
    }
}

[[nodiscard]] inline float readSample(const std::uint8_t* p, SampleFormat fmt) noexcept
{
    switch (fmt) {
    case SampleFormat::Float32: { float f; std::memcpy(&f, p, 4); return f; }
    case SampleFormat::Int32: { std::int32_t v; std::memcpy(&v, p, 4); return static_cast<float>(v / 2147483648.0); }
    case SampleFormat::Int24In32: {
        std::int32_t v; std::memcpy(&v, p, 4);
        v = static_cast<std::int32_t>(static_cast<std::uint32_t>(v) << 8) >> 8; // sign-extend 24 bits
        return static_cast<float>(v) / 8388608.0f;
    }
    case SampleFormat::Int24Packed: {
        std::int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
        v = static_cast<std::int32_t>(static_cast<std::uint32_t>(v) << 8) >> 8;
        return static_cast<float>(v) / 8388608.0f;
    }
    case SampleFormat::Int16: { std::int16_t v; std::memcpy(&v, p, 2); return static_cast<float>(v) / 32768.0f; }
    }
    return 0.0f;
}

/// Interleaved device frames -> planar, picking `channelMap[k]` into planar[k].
inline void deinterleave(const void* src, std::uint32_t deviceChannels, const std::uint32_t* channelMap,
                         float* const* planar, std::uint32_t numPlanar, std::uint32_t frames,
                         SampleFormat fmt) noexcept
{
    const auto* in = static_cast<const std::uint8_t*>(src);
    const auto bps = bytesPerSample(fmt);
    for (std::uint32_t k = 0; k < numPlanar; ++k) {
        const auto c = channelMap[k];
        for (std::uint32_t i = 0; i < frames; ++i)
            planar[k][i] = c < deviceChannels
                               ? readSample(in + (static_cast<std::size_t>(i) * deviceChannels + c) * bps, fmt)
                               : 0.0f;
    }
}

} // namespace freestudio::io::detail
