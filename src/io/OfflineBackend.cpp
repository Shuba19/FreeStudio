#include "beatloom/io/AudioBackend.hpp"

#include <algorithm>
#include <span>

namespace beatloom::io {

OfflineBackend::OfflineBackend(double sampleRate, std::uint32_t blockSize, std::uint64_t totalFrames)
    : sampleRate_(sampleRate), blockSize_(blockSize), totalFrames_(totalFrames)
{
}

bool OfflineBackend::start(engine::AudioGraph& graph)
{
    left_.assign(totalFrames_, 0.0f);
    right_.assign(totalFrames_, 0.0f);
    graph.prepare(sampleRate_, blockSize_);

    for (std::uint64_t pos = 0; pos < totalFrames_; pos += blockSize_) {
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(blockSize_, totalFrames_ - pos));
        graph.process(std::span<float>(left_.data() + pos, n), std::span<float>(right_.data() + pos, n));
    }
    return true;
}

} // namespace beatloom::io
