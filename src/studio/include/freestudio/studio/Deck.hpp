#pragma once

#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/studio/SampleBank.hpp"
#include "freestudio/vinyl/TimecodeDecoder.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>

namespace freestudio::studio {

/// The scratch deck: a sample on a platter that is moved by its motor, by hand (dragging the
/// record on screen) or by a timecode record on the audio input.
///
/// Setters and telemetry are atomics and safe from any thread. load() and collectGarbage() belong
/// to the UI thread, process() to the audio thread, prepare() to neither while audio runs.
class Deck {
public:
    ~Deck();

    // --- UI thread ---
    /// Puts a sample on the platter. With a lookup, the deck follows that timecode format.
    bool load(std::shared_ptr<const Sample> sample, std::shared_ptr<const vinyl::TimecodeLookup> timecode = nullptr);
    void collectGarbage();

    void setMotor(bool on) noexcept { motor_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool motor() const noexcept { return motor_.load(std::memory_order_relaxed); }
    /// Hold the record and move it so `seconds` is under the needle. Call as the mouse moves.
    void hold(double seconds) noexcept
    {
        target_.store(seconds, std::memory_order_relaxed);
        held_.store(true, std::memory_order_release);
    }
    void letGo() noexcept { held_.store(false, std::memory_order_release); }
    void seek(double seconds) noexcept { seek_.store(seconds, std::memory_order_release); }

    std::atomic<float> gain{0.8f};       ///< Linear.
    std::atomic<float> filter{0.0f};     ///< -1 = low-pass closed, 0 = off, 1 = high-pass closed.
    std::atomic<float> pitch{0.0f};      ///< Motor speed offset: 0.08 = +8 %.
    std::atomic<bool> loop{true};
    std::atomic<bool> absolute{false};   ///< Timecode: needle position = sample position.

    [[nodiscard]] double seconds() const noexcept { return tPos_.load(std::memory_order_relaxed); }
    [[nodiscard]] double speed() const noexcept { return tSpeed_.load(std::memory_order_relaxed); }
    [[nodiscard]] float inputLevel() const noexcept { return tLevel_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool timecodeLocked() const noexcept { return tLocked_.load(std::memory_order_relaxed); }

    void prepare(double sampleRate);

    // --- audio thread ---
    void process(std::span<const float> inLeft, std::span<const float> inRight, float* left, float* right,
                 std::uint32_t frames) noexcept;

private:
    struct Record {
        std::shared_ptr<const Sample> sample;
        std::unique_ptr<vinyl::TimecodeDecoder> decoder;
        double lastMotion = 0.0;
    };

    engine::SpscQueue<Record*, 8> pending_, retired_;
    Record* current_ = nullptr;
    double sampleRate_ = 48000.0;
    double pos_ = 0.0, speed_ = 0.0;
    float gainNow_ = 0.0f, filterNow_ = 0.0f;
    float low_[2]{}, band_[2]{};

    std::atomic<bool> motor_{false}, held_{false};
    std::atomic<double> target_{0.0}, seek_{-1.0};
    std::atomic<double> tPos_{0.0}, tSpeed_{0.0};
    std::atomic<float> tLevel_{0.0f};
    std::atomic<bool> tLocked_{false};
};

} // namespace freestudio::studio
