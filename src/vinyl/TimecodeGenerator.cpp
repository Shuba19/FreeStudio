#include "freestudio/vinyl/TimecodeGenerator.hpp"

#include <cmath>
#include <numbers>

namespace freestudio::vinyl {

TimecodeGenerator::TimecodeGenerator(std::shared_ptr<const TimecodeLookup> lookup, float level, float zeroBitRatio)
    : lookup_(std::move(lookup)), level_(level), zero_(zeroBitRatio)
{
}

float TimecodeGenerator::amplitudeOfCycle(long long n) const noexcept
{
    const auto& f = lookup_->format();
    if (n < 0 || n >= static_cast<long long>(f.length))
        return zero_;
    return f.bitOf(lookup_->codeAt(static_cast<std::uint32_t>(n))) ? 1.0f : zero_;
}

void TimecodeGenerator::render(std::span<const double> positionCycles, std::span<float> left,
                               std::span<float> right) const
{
    const auto& f = lookup_->format();
    const float pol = f.invertPolarity ? -1.0f : 1.0f;
    const float ph = f.invertPhase ? -1.0f : 1.0f;
    for (std::size_t i = 0; i < positionCycles.size(); ++i) {
        const double c = positionCycles[i];
        const double n = std::floor(c);
        const double frac = c - n;
        // Hold each cycle's amplitude around its peak, crossfade near the trough.
        const float a0 = amplitudeOfCycle(static_cast<long long>(n));
        const float a1 = amplitudeOfCycle(static_cast<long long>(n) + 1);
        float a = a0;
        if (frac > 0.75)
            a = a1;
        else if (frac > 0.25) {
            const auto t = static_cast<float>((frac - 0.25) * 2.0);
            a = a0 + (a1 - a0) * t * t * (3.0f - 2.0f * t);
        }
        const double theta = 2.0 * std::numbers::pi * c;
        const float x = a * static_cast<float>(std::cos(theta));
        const float y = static_cast<float>(std::sin(theta));
        const float primary = level_ * pol * x;
        const float secondary = level_ * pol * ph * y;
        left[i] = f.primaryIsLeft ? primary : secondary;
        right[i] = f.primaryIsLeft ? secondary : primary;
    }
}

void TimecodeGenerator::renderConstant(double startSeconds, double speed, double sampleRate,
                                       std::vector<float>& left, std::vector<float>& right,
                                       std::size_t frames) const
{
    const double hz = lookup_->format().carrierHz;
    std::vector<double> pos(frames);
    for (std::size_t i = 0; i < frames; ++i)
        pos[i] = (startSeconds + speed * double(i) / sampleRate) * hz;
    left.resize(frames);
    right.resize(frames);
    render(pos, left, right);
}

} // namespace freestudio::vinyl
