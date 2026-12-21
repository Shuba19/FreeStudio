#pragma once

#include "freestudio/vinyl/TimecodeFormat.hpp"

#include <memory>
#include <span>
#include <vector>

namespace freestudio::vinyl {

/// Synthesises the signal a timecode record would produce for a given motion.
/// Used by the tests and by `freestudio-cli timecode`, so the decoder can be exercised
/// without a turntable. The bit-0 amplitude ratio is a guess; real records differ.
class TimecodeGenerator {
public:
    explicit TimecodeGenerator(std::shared_ptr<const TimecodeLookup> lookup, float level = 0.5f,
                               float zeroBitRatio = 0.6f);

    /// positionCycles[i] = where the needle is at sample i, in carrier cycles.
    void render(std::span<const double> positionCycles, std::span<float> left, std::span<float> right) const;

    /// Convenience: constant speed from startSeconds for `frames` samples.
    void renderConstant(double startSeconds, double speed, double sampleRate, std::vector<float>& left,
                        std::vector<float>& right, std::size_t frames) const;

private:
    [[nodiscard]] float amplitudeOfCycle(long long n) const noexcept;
    std::shared_ptr<const TimecodeLookup> lookup_;
    float level_, zero_;
};

} // namespace freestudio::vinyl
