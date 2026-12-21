#pragma once

#include "freestudio/vinyl/TimecodeFormat.hpp"

#include <cstdint>
#include <memory>
#include <span>

namespace freestudio::vinyl {

struct DecoderSettings {
    /// Bandwidth of the motion tracker. Higher follows fast scratches more tightly,
    /// lower gives a cleaner pitch at steady speed. 60 to 120 Hz is a reasonable range.
    double trackingHz = 80.0;
    /// Below this input amplitude (linear, 1.0 = full scale) the record counts as stopped
    /// or the needle as lifted. About -46 dBFS. Guess: tune per interface and cartridge.
    float squelch = 0.005f;
    /// Consecutive bits that must match the LFSR before a position is trusted.
    unsigned validBits = 24;
};

/// Turns the stereo signal of a timecode record into a position and a speed.
///
/// Two paths run on every sample:
///  - Motion: the carrier's phase, atan2(secondary, primary), is unwrapped and smoothed by a
///    second-order tracking loop. This gives sub-cycle position and speed with a few ms of lag,
///    and works at any speed and direction, even when the data bits cannot be read.
///  - Absolute position: at each positive peak of the primary channel one bit is read; once
///    `validBits` bits in a row agree with the LFSR, the code is looked up and the motion
///    path's position is snapped to the true cycle on the record (needle drops).
///
/// processSample() is real-time safe: no locks, no allocation.
class TimecodeDecoder {
public:
    explicit TimecodeDecoder(std::shared_ptr<const TimecodeLookup> lookup, DecoderSettings settings = {});

    void prepare(double sampleRate);
    void reset() noexcept;

    void processSample(float left, float right) noexcept;

    /// Position on the record in carrier cycles. Relative to where tracking started until locked().
    [[nodiscard]] double positionCycles() const noexcept { return pos_; }
    [[nodiscard]] double positionSeconds() const noexcept { return pos_ / format().carrierHz; }
    /// Total motion in cycles, ignoring snaps from needle drops. For relative mode.
    [[nodiscard]] double motionCycles() const noexcept { return motion_; }
    /// 1.0 = nominal speed (33 1/3 rpm for a 33 record), negative = backwards.
    [[nodiscard]] double speed() const noexcept { return vel_ * sampleRate_ / format().carrierHz; }
    /// True once a valid absolute position has been read since the signal last dropped out.
    [[nodiscard]] bool locked() const noexcept { return locked_; }
    /// True while the input is above the squelch level.
    [[nodiscard]] bool hasSignal() const noexcept { return signal_; }
    /// Peak level of the carrier (linear).
    [[nodiscard]] float level() const noexcept { return env_; }
    /// Number of times the position jumped by more than one cycle (needle drops, skips).
    [[nodiscard]] std::uint64_t jumps() const noexcept { return jumps_; }
    /// Count of bits read and of bits that agreed with the LFSR (for a signal-quality meter).
    [[nodiscard]] std::uint64_t bitsRead() const noexcept { return bitsRead_; }
    [[nodiscard]] std::uint64_t bitsValid() const noexcept { return bitsValid_; }

    [[nodiscard]] const TimecodeFormat& format() const noexcept { return lookup_->format(); }

private:
    void readBit(float amplitude, bool forwards) noexcept;

    std::shared_ptr<const TimecodeLookup> lookup_;
    DecoderSettings settings_;
    double sampleRate_ = 48000.0;
    float polSign_ = 1.0f, phaseSign_ = 1.0f;

    // Conditioning
    float dcAlpha_ = 0.0f, envDecay_ = 0.0f;
    float dcX_ = 0.0f, dcY_ = 0.0f, env_ = 0.0f;
    bool signal_ = false;
    std::uint32_t silentSamples_ = 0;

    // Motion tracking
    double alpha_ = 0.0, beta_ = 0.0;
    double lastPhase_ = 0.0, measured_ = 0.0;
    double pos_ = 0.0, vel_ = 0.0, motion_ = 0.0;

    // Bit reading
    bool yPositive_ = false;
    float bitRef_ = 0.0f;
    bool forwards_ = true;
    std::uint32_t bitstream_ = 0;
    unsigned valid_ = 0;
    bool locked_ = false;
    std::uint64_t jumps_ = 0, bitsRead_ = 0, bitsValid_ = 0;
};

} // namespace freestudio::vinyl
