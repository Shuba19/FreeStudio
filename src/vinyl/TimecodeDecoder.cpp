#include "freestudio/vinyl/TimecodeDecoder.hpp"

#include <cmath>
#include <numbers>

namespace freestudio::vinyl {

TimecodeDecoder::TimecodeDecoder(std::shared_ptr<const TimecodeLookup> lookup, DecoderSettings settings)
    : lookup_(std::move(lookup)), settings_(settings)
{
    const auto& f = format();
    // Map the raw channels onto a canonical pair (x, y) = (a*cos t, sin t) where t grows
    // when the record turns forwards and bits sit on the positive peaks of x.
    polSign_ = f.invertPolarity ? -1.0f : 1.0f;
    phaseSign_ = f.invertPhase ? -1.0f : 1.0f;
    prepare(48000.0);
}

void TimecodeDecoder::prepare(double sampleRate)
{
    sampleRate_ = sampleRate;
    dcAlpha_ = static_cast<float>(1.0 - std::exp(-2.0 * std::numbers::pi * 1.0 / sampleRate)); // ~1 Hz
    envDecay_ = static_cast<float>(std::exp(-1.0 / (0.05 * sampleRate)));                       // 50 ms
    // Critically damped-ish (zeta 0.8) second-order loop at trackingHz.
    const double wT = 2.0 * std::numbers::pi * settings_.trackingHz / sampleRate;
    alpha_ = 2.0 * 0.8 * wT;
    beta_ = wT * wT;
    reset();
}

void TimecodeDecoder::reset() noexcept
{
    dcX_ = dcY_ = env_ = 0.0f;
    signal_ = false;
    silentSamples_ = 0;
    lastPhase_ = measured_ = pos_ = vel_ = motion_ = 0.0;
    yPositive_ = false;
    bitRef_ = 0.0f;
    forwards_ = true;
    bitstream_ = 0;
    valid_ = 0;
    locked_ = false;
    jumps_ = bitsRead_ = bitsValid_ = 0;
}

void TimecodeDecoder::processSample(float left, float right) noexcept
{
    const auto& f = format();
    const float primary = f.primaryIsLeft ? left : right;
    const float secondary = f.primaryIsLeft ? right : left;

    float x = polSign_ * primary;
    float y = polSign_ * phaseSign_ * secondary;
    dcX_ += dcAlpha_ * (x - dcX_);
    dcY_ += dcAlpha_ * (y - dcY_);
    x -= dcX_;
    y -= dcY_;

    const float r = std::sqrt(x * x + y * y);
    env_ = std::max(r, env_ * envDecay_);
    const bool loud = env_ > settings_.squelch && r > 0.25f * env_;

    // --- Motion path -----------------------------------------------------------
    const double phase = std::atan2(static_cast<double>(y), static_cast<double>(x)) / (2.0 * std::numbers::pi);
    if (loud) {
        double d = phase - lastPhase_;
        d -= std::round(d); // wrap to [-0.5, 0.5]
        measured_ += d;
    }
    lastPhase_ = phase;

    const double before = pos_;
    const double predicted = pos_ + vel_;
    const double err = measured_ - predicted;
    pos_ = predicted + alpha_ * err;
    vel_ += beta_ * err;
    motion_ += pos_ - before;

    if (env_ > settings_.squelch) {
        signal_ = true;
        silentSamples_ = 0;
    } else if (signal_ && ++silentSamples_ > static_cast<std::uint32_t>(0.1 * sampleRate_)) {
        // 100 ms of silence: needle lifted or record stopped dead. Forget the absolute lock.
        signal_ = false;
        locked_ = false;
        valid_ = 0;
    }

    // --- Bit path: zero crossings of y with hysteresis --------------------------
    if (!loud)
        return;
    const float hyst = 0.1f * env_;
    if (!yPositive_ && y > hyst) {
        yPositive_ = true;
        if (x > 0.0f)
            readBit(x, true);
    } else if (yPositive_ && y < -hyst) {
        yPositive_ = false;
        if (x > 0.0f)
            readBit(x, false);
    }
}

void TimecodeDecoder::readBit(float amplitude, bool forwards) noexcept
{
    const auto& f = format();
    ++bitsRead_;

    if (bitRef_ <= 0.0f)
        bitRef_ = amplitude;
    const std::uint32_t b = amplitude > bitRef_ ? 1u : 0u;
    bitRef_ += (amplitude - bitRef_) / 64.0f; // mean of the peaks sits between the 0 and 1 levels

    if (forwards != forwards_) {
        forwards_ = forwards;
        valid_ = 0;
    }

    // The bitstream is kept in the order the bits lie on the record, whichever way it turns.
    const std::uint32_t previous = bitstream_;
    std::uint32_t expected;
    if (forwards) {
        bitstream_ = (bitstream_ >> 1) | (b << (f.bits - 1));
        expected = f.forward(previous);
    } else {
        bitstream_ = ((bitstream_ << 1) & f.mask()) | b;
        expected = f.reverse(previous);
    }

    if (bitstream_ == expected) {
        ++valid_;
        ++bitsValid_;
    } else {
        valid_ = 0;
    }
    if (valid_ < settings_.validBits)
        return;

    const auto index = lookup_->lookup(bitstream_);
    if (!index)
        return;
    // Forwards, the newest bit is the code's MSB, which belongs to cycle `index`.
    // Backwards, the newest bit is the LSB, which belongs to cycle index - (bits - 1).
    const double cycle = forwards ? double(*index) : double(*index) - double(f.bits - 1);

    // The bit is read where the carrier phase is a whole cycle, so the tracked position
    // can only be off by a whole number of cycles.
    const double shift = std::round(cycle - pos_);
    if (shift != 0.0) {
        if (locked_ && std::abs(shift) > 1.0)
            ++jumps_;
        pos_ += shift;
        measured_ += shift;
    }
    locked_ = true;
}

} // namespace freestudio::vinyl
