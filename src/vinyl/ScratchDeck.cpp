#include "freestudio/vinyl/ScratchDeck.hpp"

#include <cmath>

namespace freestudio::vinyl {

ScratchDeck::ScratchDeck(std::shared_ptr<const TimecodeLookup> lookup, std::shared_ptr<const DeckSample> sample,
                         DecoderSettings settings)
    : decoder_(std::move(lookup), settings), sample_(std::move(sample))
{
}

void ScratchDeck::prepare(double sampleRate, std::uint32_t /*maxFrames*/)
{
    decoder_.prepare(sampleRate);
    trackPos_ = 0.0;
    lastMotion_ = 0.0;
}

float ScratchDeck::sampleAt(const std::vector<float>& ch, double index) const noexcept
{
    // 4-point cubic Hermite. Silence outside the sample.
    const auto n = static_cast<long long>(ch.size());
    const double fl = std::floor(index);
    const auto i = static_cast<long long>(fl);
    if (i < -1 || i > n)
        return 0.0f;
    const auto t = static_cast<float>(index - fl);
    auto at = [&](long long k) { return (k >= 0 && k < n) ? ch[static_cast<std::size_t>(k)] : 0.0f; };
    const float xm1 = at(i - 1), x0 = at(i), x1 = at(i + 1), x2 = at(i + 2);
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

void ScratchDeck::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const auto mode = static_cast<DeckMode>(mode_.load(std::memory_order_relaxed));
    const double scale = speedScale_.load(std::memory_order_relaxed);
    const double cue = cue_.load(std::memory_order_relaxed);
    const float gain = gain_.load(std::memory_order_relaxed);
    const bool hasInput = ctx.inputLeft.size() >= ctx.frames && ctx.inputRight.size() >= ctx.frames;
    const double carrierHz = decoder_.format().carrierHz;
    const DeckSample& s = *sample_;

    for (std::uint32_t i = 0; i < ctx.frames; ++i) {
        decoder_.processSample(hasInput ? ctx.inputLeft[i] : 0.0f, hasInput ? ctx.inputRight[i] : 0.0f);

        const double motion = decoder_.motionCycles();
        const bool locked = decoder_.locked();
        if (mode == DeckMode::Absolute && locked) {
            trackPos_ = decoder_.positionSeconds() * scale + cue;
        } else {
            trackPos_ += (motion - lastMotion_) / carrierHz * scale;
        }
        lastMotion_ = motion;

        const double index = trackPos_ * s.sampleRate;
        left[i] += gain * sampleAt(s.left, index);
        right[i] += gain * sampleAt(s.right.empty() ? s.left : s.right, index);
    }

    tSpeed_.store(decoder_.speed() * scale, std::memory_order_relaxed);
    tTrack_.store(trackPos_, std::memory_order_relaxed);
    tLocked_.store(decoder_.locked(), std::memory_order_relaxed);
    tLevel_.store(decoder_.level(), std::memory_order_relaxed);
}

} // namespace freestudio::vinyl
