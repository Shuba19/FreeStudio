#pragma once
// Private helpers shared by the device backends. Not installed.

#include <algorithm>
#include <cstdint>
#include <thread>
#include <vector>

namespace freestudio::io::detail {

bool alsaAvailable();
bool jackAvailable();
bool pipewireAvailable();

/// Asks for SCHED_FIFO on the calling thread. Needs the user in the "audio" group
/// (rtprio in limits.conf) or rtkit; returns false if refused, and audio still runs.
bool makeCurrentThreadRealtime(int priority = 70) noexcept;

/// Planar scratch buffers sized once, before the audio thread starts.
struct PlanarBuffers {
    std::vector<std::vector<float>> data;
    std::vector<float*> ptrs;

    void resize(std::uint32_t channels, std::uint32_t frames)
    {
        data.assign(channels, std::vector<float>(frames, 0.0f));
        ptrs.resize(channels);
        for (std::uint32_t c = 0; c < channels; ++c)
            ptrs[c] = data[c].data();
    }
    [[nodiscard]] std::uint32_t channels() const noexcept { return static_cast<std::uint32_t>(ptrs.size()); }
};

} // namespace freestudio::io::detail

#include <atomic>

namespace freestudio::io::detail {

/// Lock-free single-producer single-consumer FIFO of interleaved float frames.
/// Carries captured audio from PipeWire's capture stream to the playback callback.
class FrameRing {
public:
    void resize(std::uint32_t channels, std::uint32_t capacityFrames)
    {
        channels_ = channels;
        capacity_ = capacityFrames;
        data_.assign(static_cast<std::size_t>(channels) * capacityFrames, 0.0f);
        write_.store(0);
        read_.store(0);
    }

    [[nodiscard]] std::uint32_t channels() const noexcept { return channels_; }
    [[nodiscard]] std::uint64_t available() const noexcept
    {
        return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire);
    }

    /// Writes up to `frames` from planar[ch][i]; returns frames dropped because the ring was full.
    std::uint32_t write(const float* const* planar, std::uint32_t frames) noexcept
    {
        const auto w = write_.load(std::memory_order_relaxed);
        const auto space = capacity_ - (w - read_.load(std::memory_order_acquire));
        const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(space, frames));
        for (std::uint32_t i = 0; i < n; ++i)
            for (std::uint32_t c = 0; c < channels_; ++c)
                data_[((w + i) % capacity_) * channels_ + c] = planar[c][i];
        write_.store(w + n, std::memory_order_release);
        return frames - n;
    }

    /// Reads `frames` into planar; missing frames become silence. Returns frames missing.
    std::uint32_t read(float* const* planar, std::uint32_t frames) noexcept
    {
        const auto r = read_.load(std::memory_order_relaxed);
        const auto avail = write_.load(std::memory_order_acquire) - r;
        const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(avail, frames));
        for (std::uint32_t c = 0; c < channels_; ++c) {
            for (std::uint32_t i = 0; i < n; ++i)
                planar[c][i] = data_[((r + i) % capacity_) * channels_ + c];
            for (std::uint32_t i = n; i < frames; ++i)
                planar[c][i] = 0.0f;
        }
        read_.store(r + n, std::memory_order_release);
        return frames - n;
    }

    /// Consumer side: drop frames so at most `keep` remain (bounds drift between two streams).
    void trimTo(std::uint64_t keep) noexcept
    {
        const auto avail = available();
        if (avail > keep)
            read_.fetch_add(avail - keep, std::memory_order_acq_rel);
    }

private:
    std::uint32_t channels_ = 0;
    std::uint64_t capacity_ = 1;
    std::vector<float> data_;
    std::atomic<std::uint64_t> write_{0}, read_{0};
};

} // namespace freestudio::io::detail
