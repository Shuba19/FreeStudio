#include "beatloom/engine/AudioGraph.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace beatloom::engine {

SineNode::SineNode(double frequencyHz, float gain) : frequency_(frequencyHz), gain_(gain) {}

void SineNode::prepare(double /*sampleRate*/, std::uint32_t /*maxFrames*/) { phase_ = 0.0; }

void SineNode::process(const ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const double inc = 2.0 * std::numbers::pi * frequency_ / ctx.sampleRate;
    for (std::uint32_t i = 0; i < ctx.frames; ++i) {
        const auto s = gain_ * static_cast<float>(std::sin(phase_));
        left[i] += s;
        right[i] += s;
        phase_ += inc;
        if (phase_ >= 2.0 * std::numbers::pi)
            phase_ -= 2.0 * std::numbers::pi;
    }
}

void AudioGraph::addNode(std::unique_ptr<Node> node) { nodes_.push_back(std::move(node)); }

void AudioGraph::prepare(double sampleRate, std::uint32_t maxFrames)
{
    sampleRate_ = sampleRate;
    for (auto& n : nodes_)
        n->prepare(sampleRate, maxFrames);
}

void AudioGraph::drainCommands() noexcept
{
    while (auto cmd = commands_.pop()) {
        switch (cmd->type) {
        case EngineCommand::Type::Play: playing_ = true; break;
        case EngineCommand::Type::Stop: playing_ = false; break;
        case EngineCommand::Type::SetMasterGain: masterGain_ = cmd->value; break;
        }
    }
}

void AudioGraph::process(std::span<float> left, std::span<float> right) noexcept
{
    drainCommands();

    const auto frames = static_cast<std::uint32_t>(std::min(left.size(), right.size()));
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    if (!playing_)
        return;

    const ProcessContext ctx{sampleRate_, frames};
    for (auto& n : nodes_)
        n->process(ctx, left, right);

    for (std::uint32_t i = 0; i < frames; ++i) {
        left[i] *= masterGain_;
        right[i] *= masterGain_;
    }
}

} // namespace beatloom::engine
