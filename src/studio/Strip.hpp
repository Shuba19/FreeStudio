#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace freestudio::studio {

/// Pan of a send: moves the signal to one side without losing the other side's part.
/// Row = output side, column = input side.
struct SendMatrix {
    float ll = 0.0f, lr = 0.0f, rl = 0.0f, rr = 0.0f;

    static SendMatrix of(float level, float pan) noexcept
    {
        constexpr float kSide = std::numbers::sqrt2_v<float> / 2.0f;
        const float g = level * level, p = std::clamp(pan, -1.0f, 1.0f), a = std::abs(p);
        const float away = g * (1.0f - a), toward = g * (1.0f - a * (1.0f - kSide)), across = g * a * kSide;
        return p >= 0 ? SendMatrix{away, 0.0f, across, toward} : SendMatrix{toward, across, 0.0f, away};
    }
    [[nodiscard]] bool silent() const noexcept { return ll == 0.0f && rr == 0.0f; }
};

/// Gain, soft saturation and the one-knob filter at the top of a mixer strip. Settings glide
/// over each block, so automation and knob drags stay free of clicks.
class StripInput {
public:
    void prepare(double sampleRate) noexcept
    {
        rate_ = sampleRate;
        reset();
    }
    void reset() noexcept
    {
        for (auto& c : z_)
            c[0] = c[1] = 0.0f;
        fresh_ = true;
    }

    void process(float gainDb, float drive, float filter, float* l, float* r, std::uint32_t n) noexcept
    {
        const float gain = std::pow(10.0f, gainDb / 20.0f);
        if (fresh_) {
            gain_ = gain;
            drive_ = drive;
            filter_ = filter;
            fresh_ = false;
        }
        const bool plain = gain == 1.0f && gain_ == 1.0f, clean = drive <= 0.0f && drive_ <= 0.0f,
                   open = filter == 0.0f && filter_ == 0.0f;
        if (open)
            for (auto& c : z_)
                c[0] = c[1] = 0.0f;
        if (!(plain && clean && open)) {
            float* side[2] = {l, r};
            for (std::uint32_t at = 0; at < n; at += kChunk) {
                const auto end = std::min(n, at + kChunk);
                const float t0 = static_cast<float>(at) / static_cast<float>(n), dt = 1.0f / static_cast<float>(n);
                const float mid = t0 + dt * 0.5f * static_cast<float>(end - at);
                const auto sat = saturation(drive_ + (drive - drive_) * mid);
                const auto svf = tune(filter_ + (filter - filter_) * mid);
                for (int c = 0; c < 2; ++c)
                    for (auto k = at; k < end; ++k) {
                        float x = side[c][k] * (gain_ + (gain - gain_) * (t0 + dt * static_cast<float>(k - at)));
                        if (!clean)
                            x += sat.mix * (std::tanh(x * sat.push) * sat.level - x);
                        if (!open)
                            x += svf.mix * (step(svf, z_[c], x) - x);
                        side[c][k] = x;
                    }
            }
        }
        gain_ = gain;
        drive_ = drive;
        filter_ = filter;
    }

private:
    static constexpr std::uint32_t kChunk = 16;
    struct Saturation {
        float push, level, mix;
    };
    struct Filter {
        float a1, a2, a3, k, mix;
        bool high;
    };

    /// Quiet parts come up by at most 6 dB and peaks go down by as much, so the level stays close.
    static Saturation saturation(float drive) noexcept
    {
        const float push = 1.0f + 3.0f * std::max(0.0f, drive);
        return {push, 1.0f / std::sqrt(push), std::min(1.0f, drive * 5.0f)};
    }
    /// Two-pole state-variable filter (trapezoidal, stable while its cutoff moves).
    [[nodiscard]] Filter tune(float x) const noexcept
    {
        const float a = std::min(1.0f, std::abs(x));
        const float hz = x < 0 ? 20000.0f * std::pow(80.0f / 20000.0f, a) : 20.0f * std::pow(9000.0f / 20.0f, a);
        const float g = std::tan(std::numbers::pi_v<float> * std::min(0.49f, hz / static_cast<float>(rate_)));
        constexpr float k = 1.2f;   // a slight bump at the cutoff
        const float a1 = 1.0f / (1.0f + g * (g + k));
        return {a1, g * a1, g * g * a1, k, std::min(1.0f, a * 40.0f), x > 0};
    }
    static float step(const Filter& f, float (&z)[2], float in) noexcept
    {
        const float v3 = in - z[1], v1 = f.a1 * z[0] + f.a2 * v3, v2 = z[1] + f.a2 * z[0] + f.a3 * v3;
        z[0] = 2.0f * v1 - z[0];
        z[1] = 2.0f * v2 - z[1];
        return f.high ? in - f.k * v1 - v2 : v2;
    }

    double rate_ = 48000.0;
    float gain_ = 1.0f, drive_ = 0.0f, filter_ = 0.0f;
    float z_[2][2]{};
    bool fresh_ = true;
};

} // namespace freestudio::studio
