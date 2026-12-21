#pragma once

// Small, real-time safe DSP building blocks for the rig devices.
// Everything here allocates only in prepare()/resize() and never in the per-sample calls.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace freestudio::rig::dsp {

inline constexpr float kPi = std::numbers::pi_v<float>;

inline float dbToGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
inline float gainToDb(float g) noexcept { return 20.0f * std::log10(std::max(g, 1e-9f)); }

/// Maps a 0..10 knob to 0..1.
inline float knob01(float k) noexcept { return std::clamp(k / 10.0f, 0.0f, 1.0f); }

/// Exponential mapping, e.g. 0..1 to 200 Hz .. 8 kHz.
inline float expMap(float t, float lo, float hi) noexcept { return lo * std::pow(hi / lo, std::clamp(t, 0.0f, 1.0f)); }

/// Flushes denormals and NaN/inf to zero so a misbehaving stage can never poison the chain.
inline float sanitize(float x) noexcept { return (std::isfinite(x) && std::abs(x) > 1e-20f) ? x : 0.0f; }

// ---------------------------------------------------------------------------------------------
// Waveshapers
// ---------------------------------------------------------------------------------------------

/// Fast tanh approximation (Pade 3/2, clamped), accurate to about 0.5% and smooth.
inline float fastTanh(float x) noexcept
{
    x = std::clamp(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/// Asymmetric triode-like curve: positive swing compresses earlier than negative swing.
/// bias shifts the operating point; the DC offset it creates is removed by the caller's high-pass.
inline float triode(float x, float bias) noexcept
{
    const float y = x + bias;
    const float pos = fastTanh(y);
    const float neg = y < 0.0f ? fastTanh(y * 0.6f) / 0.6f : pos;
    return (y >= 0.0f ? pos : std::max(neg, -1.6f)) - fastTanh(bias);
}

inline float hardClip(float x, float t = 1.0f) noexcept { return std::clamp(x, -t, t); }

/// Diode pair to ground: soft knee, then hard-ish.
inline float diodeClip(float x) noexcept { return x / (1.0f + std::abs(x)); }

// ---------------------------------------------------------------------------------------------
// Filters
// ---------------------------------------------------------------------------------------------

/// RBJ cookbook biquad, transposed direct form II.
class Biquad {
public:
    void reset() noexcept { z1_ = z2_ = 0.0f; }

    float process(float x) noexcept
    {
        const float y = b0_ * x + z1_;
        z1_ = b1_ * x - a1_ * y + z2_;
        z2_ = b2_ * x - a2_ * y;
        z1_ = sanitize(z1_);
        z2_ = sanitize(z2_);
        return y;
    }

    void lowpass(double sr, double f, double q) noexcept { design(Type::LP, sr, f, q, 0.0); }
    void highpass(double sr, double f, double q) noexcept { design(Type::HP, sr, f, q, 0.0); }
    void bandpass(double sr, double f, double q) noexcept { design(Type::BP, sr, f, q, 0.0); }
    void peak(double sr, double f, double q, double db) noexcept { design(Type::Peak, sr, f, q, db); }
    void lowShelf(double sr, double f, double db) noexcept { design(Type::LowShelf, sr, f, 0.7071, db); }
    void highShelf(double sr, double f, double db) noexcept { design(Type::HighShelf, sr, f, 0.7071, db); }
    void notch(double sr, double f, double q) noexcept { design(Type::Notch, sr, f, q, 0.0); }

    /// Magnitude response at frequency f (for tests and the UI's EQ curve).
    [[nodiscard]] double magnitude(double sr, double f) const noexcept
    {
        const double w = 2.0 * std::numbers::pi * f / sr;
        const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
        const double nr = b0_ + b1_ * c1 + b2_ * c2, ni = -(b1_ * s1 + b2_ * s2);
        const double dr = 1.0 + a1_ * c1 + a2_ * c2, di = -(a1_ * s1 + a2_ * s2);
        return std::sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
    }

private:
    enum class Type { LP, HP, BP, Peak, LowShelf, HighShelf, Notch };

    void design(Type t, double sr, double f, double q, double db) noexcept
    {
        f = std::clamp(f, 10.0, sr * 0.49);
        const double w0 = 2.0 * std::numbers::pi * f / sr;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / (2.0 * q);
        const double A = std::pow(10.0, db / 40.0);
        double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
        switch (t) {
        case Type::LP: b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = b0; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Type::HP: b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = b0; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Type::BP: b0 = alpha; b1 = 0; b2 = -alpha; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Type::Notch: b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
        case Type::Peak:
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        case Type::LowShelf: {
            const double sa = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + sa); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - sa);
            a0 = (A + 1) + (A - 1) * cw + sa; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - sa;
            break;
        }
        case Type::HighShelf: {
            const double sa = 2 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + sa); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - sa);
            a0 = (A + 1) - (A - 1) * cw + sa; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - sa;
            break;
        }
        }
        b0_ = static_cast<float>(b0 / a0); b1_ = static_cast<float>(b1 / a0); b2_ = static_cast<float>(b2 / a0);
        a1_ = static_cast<float>(a1 / a0); a2_ = static_cast<float>(a2 / a0);
    }

    float b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    float z1_ = 0, z2_ = 0;
};

/// One-pole low-pass / high-pass.
class OnePole {
public:
    void setLowpass(double sr, double f) noexcept { a_ = static_cast<float>(std::exp(-2.0 * std::numbers::pi * f / sr)); }
    void reset() noexcept { z_ = 0.0f; }
    float lowpass(float x) noexcept { z_ = sanitize(x + a_ * (z_ - x)); return z_; }
    float highpass(float x) noexcept { return x - lowpass(x); }

private:
    float a_ = 0.0f, z_ = 0.0f;
};

/// Linear parameter smoother, one per control that is applied per sample.
class Smoothed {
public:
    void prepare(double sr, double ms = 20.0) noexcept { steps_ = std::max(1, static_cast<int>(sr * ms / 1000.0)); }
    void setImmediate(float v) noexcept { value_ = target_ = v; remaining_ = 0; }
    void setTarget(float v) noexcept
    {
        if (v == target_) return;
        target_ = v;
        remaining_ = steps_;
        step_ = (target_ - value_) / static_cast<float>(steps_);
    }
    float next() noexcept
    {
        if (remaining_ > 0) {
            value_ += step_;
            if (--remaining_ == 0) value_ = target_;
        }
        return value_;
    }
    [[nodiscard]] float current() const noexcept { return value_; }

private:
    float value_ = 0, target_ = 0, step_ = 0;
    int steps_ = 1, remaining_ = 0;
};

/// 4x oversampler: zero-stuffing plus a 6th-order Butterworth low-pass for up and down.
/// Waveshapers run at 4x so that high-gain amps do not alias into audible inharmonic fizz.
class Oversampler4x {
public:
    static constexpr int kFactor = 4;

    void prepare(double sr) noexcept
    {
        const double osr = sr * kFactor;
        const double fc = std::min(20000.0, sr * 0.45);
        static constexpr std::array<double, 3> kQ{0.5176, 0.7071, 1.9319};
        for (int i = 0; i < 3; ++i) {
            up_[i].lowpass(osr, fc, kQ[i]);
            down_[i].lowpass(osr, fc, kQ[i]);
        }
        reset();
    }
    void reset() noexcept
    {
        for (auto& b : up_) b.reset();
        for (auto& b : down_) b.reset();
    }

    /// Calls shaper(x) on kFactor oversampled points and returns the decimated output sample.
    template <typename F>
    float process(float x, F&& shaper) noexcept
    {
        float out = 0.0f;
        for (int k = 0; k < kFactor; ++k) {
            float u = (k == 0) ? x * kFactor : 0.0f;
            for (auto& b : up_) u = b.process(u);
            float y = shaper(u);
            for (auto& b : down_) y = b.process(y);
            if (k == 0) out = y; // keep one of every four samples
        }
        return out;
    }

private:
    std::array<Biquad, 3> up_, down_;
};

/// Circular delay line with fractional (linear) read. Size is fixed in prepare().
class DelayLine {
public:
    void resize(std::size_t maxSamples)
    {
        buf_.assign(maxSamples + 4, 0.0f);
        write_ = 0;
    }
    void reset() noexcept { std::fill(buf_.begin(), buf_.end(), 0.0f); }
    void push(float x) noexcept
    {
        buf_[write_] = x;
        if (++write_ == buf_.size()) write_ = 0;
    }
    /// Reads the sample written `delay` samples ago (delay >= 1).
    [[nodiscard]] float read(float delay) const noexcept
    {
        const auto n = static_cast<float>(buf_.size());
        delay = std::clamp(delay, 1.0f, n - 3.0f);
        float pos = static_cast<float>(write_) - delay;
        if (pos < 0.0f) pos += n;
        const auto i0 = static_cast<std::size_t>(pos);
        const auto i1 = (i0 + 1) % buf_.size();
        const float frac = pos - static_cast<float>(i0);
        return buf_[i0] + frac * (buf_[i1] - buf_[i0]);
    }
    [[nodiscard]] std::size_t capacity() const noexcept { return buf_.size(); }

private:
    std::vector<float> buf_;
    std::size_t write_ = 0;
};

/// Sine LFO with a phase offset, for stereo modulation.
class Lfo {
public:
    void reset(float phase = 0.0f) noexcept { phase_ = phase; }
    float next(double sr, float hz) noexcept
    {
        const float v = std::sin(2.0f * kPi * phase_);
        phase_ += static_cast<float>(hz / sr);
        if (phase_ >= 1.0f) phase_ -= 1.0f;
        return v;
    }

private:
    float phase_ = 0.0f;
};

/// Envelope follower with separate attack and release, in linear amplitude.
class EnvelopeFollower {
public:
    void set(double sr, double attackMs, double releaseMs) noexcept
    {
        att_ = static_cast<float>(std::exp(-1.0 / (sr * attackMs / 1000.0)));
        rel_ = static_cast<float>(std::exp(-1.0 / (sr * releaseMs / 1000.0)));
    }
    void reset() noexcept { env_ = 0.0f; }
    float process(float x) noexcept
    {
        const float a = std::abs(x);
        const float c = a > env_ ? att_ : rel_;
        env_ = sanitize(a + c * (env_ - a));
        return env_;
    }

private:
    float att_ = 0.0f, rel_ = 0.0f, env_ = 0.0f;
};

} // namespace freestudio::rig::dsp
