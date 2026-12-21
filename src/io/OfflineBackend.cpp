#include "beatloom/io/AudioBackend.hpp"

#include <algorithm>
#include <span>

namespace beatloom::io {

OfflineBackend::OfflineBackend(double sampleRate, std::uint32_t blockSize, std::uint64_t totalFrames)
    : sampleRate_(sampleRate), blockSize_(blockSize), totalFrames_(totalFrames)
{
}

void OfflineBackend::setInput(std::vector<float> left, std::vector<float> right)
{
    inLeft_ = std::move(left);
    inRight_ = std::move(right);
}

bool OfflineBackend::start(engine::AudioGraph& graph)
{
    left_.assign(totalFrames_, 0.0f);
    right_.assign(totalFrames_, 0.0f);
    graph.prepare(sampleRate_, blockSize_);
    const bool hasInput = !inLeft_.empty() || !inRight_.empty();
    if (hasInput) {
        inLeft_.resize(totalFrames_, 0.0f);
        inRight_.resize(totalFrames_, 0.0f);
    }

    for (std::uint64_t pos = 0; pos < totalFrames_; pos += blockSize_) {
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(blockSize_, totalFrames_ - pos));
        const std::span<float> l(left_.data() + pos, n), r(right_.data() + pos, n);
        if (hasInput)
            graph.process(l, r, std::span<const float>(inLeft_.data() + pos, n),
                          std::span<const float>(inRight_.data() + pos, n));
        else
            graph.process(l, r);
    }
    return true;
}

} // namespace beatloom::io
