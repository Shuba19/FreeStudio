#include "freestudio/io/LatencyProbe.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace freestudio::io {

LatencyProbe::LatencyProbe(Options options) : opts_(options)
{
    opts_.pings = std::clamp<std::uint32_t>(opts_.pings, 1, kMaxPings);
}

void LatencyProbe::prepare(double sampleRate, std::uint32_t, std::uint32_t, std::uint32_t)
{
    sampleRate_ = sampleRate;
    now_ = 0;
    nextPing_ = static_cast<std::uint64_t>(opts_.intervalSeconds * sampleRate); // let the device settle
    waiting_ = false;
    count_.store(0);
    timeouts_.store(0);
}

void LatencyProbe::process(const AudioBlock& block) noexcept
{
    const auto frames = block.frames;
    const auto timeout = static_cast<std::uint64_t>(opts_.timeoutSeconds * sampleRate_);

    // Listen first: the input block was captured before this output block plays.
    if (waiting_ && block.numInputs > 0) {
        const float* in = block.inputs[0];
        for (std::uint32_t i = 0; i < frames; ++i) {
            if (std::fabs(in[i]) >= opts_.threshold) {
                const auto n = count_.load(std::memory_order_relaxed);
                if (n < kMaxPings) {
                    results_[n] = static_cast<std::uint32_t>(now_ + i - emittedAt_);
                    count_.store(n + 1, std::memory_order_release);
                }
                waiting_ = false;
                nextPing_ = now_ + i + static_cast<std::uint64_t>(opts_.intervalSeconds * sampleRate_);
                break;
            }
        }
    }
    if (waiting_ && now_ + frames - emittedAt_ > timeout) {
        timeouts_.fetch_add(1, std::memory_order_relaxed);
        waiting_ = false;
        nextPing_ = now_ + frames;
    }

    for (std::uint32_t c = 0; c < block.numOutputs; ++c)
        std::fill_n(block.outputs[c], frames, 0.0f);
    if (!waiting_ && !done() && nextPing_ < now_ + frames && opts_.outputChannel < block.numOutputs) {
        const auto pos = static_cast<std::uint32_t>(nextPing_ > now_ ? nextPing_ - now_ : 0);
        block.outputs[opts_.outputChannel][pos] = opts_.clickLevel;
        emittedAt_ = now_ + pos;
        waiting_ = true;
    }
    now_ += frames;
}

std::optional<std::uint32_t> LatencyProbe::roundTripFrames() const
{
    const auto n = std::min<std::uint32_t>(answered(), kMaxPings);
    if (n == 0)
        return std::nullopt;
    std::vector<std::uint32_t> v(results_.begin(), results_.begin() + n);
    std::nth_element(v.begin(), v.begin() + n / 2, v.end());
    return v[n / 2];
}

} // namespace freestudio::io
