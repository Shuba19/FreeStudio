#pragma once

#include "freestudio/io/AudioCallback.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace freestudio::io {

/// Measures true round-trip latency with a loopback cable (output -> input).
/// Sends a click every `interval`, times its arrival on the first input, and keeps the
/// median of several pings. Compare with AudioBackend::latency() to get the correction
/// that lines recordings up with the beat.
class LatencyProbe final : public AudioIoCallback {
public:
    struct Options {
        std::uint32_t outputChannel = 0;
        float clickLevel = 0.5f;
        float threshold = 0.1f;
        double intervalSeconds = 0.25;
        double timeoutSeconds = 1.0;
        std::uint32_t pings = 9;
    };

    LatencyProbe() : LatencyProbe(Options{}) {}
    explicit LatencyProbe(Options options);

    void prepare(double sampleRate, std::uint32_t maxFrames, std::uint32_t numInputs,
                 std::uint32_t numOutputs) override;
    void process(const AudioBlock& block) noexcept override;

    /// Pings answered so far (read from any thread).
    [[nodiscard]] std::uint32_t answered() const noexcept { return count_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint32_t timeouts() const noexcept { return timeouts_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool done() const noexcept { return answered() >= opts_.pings; }
    /// Median round trip in frames, once at least one ping came back.
    [[nodiscard]] std::optional<std::uint32_t> roundTripFrames() const;

private:
    static constexpr std::size_t kMaxPings = 64;
    Options opts_;
    double sampleRate_ = 48000.0;
    std::uint64_t now_ = 0;
    std::uint64_t nextPing_ = 0;
    std::uint64_t emittedAt_ = 0;
    bool waiting_ = false;
    std::array<std::uint32_t, kMaxPings> results_{};
    std::atomic<std::uint32_t> count_{0};
    std::atomic<std::uint32_t> timeouts_{0};
};

} // namespace freestudio::io
