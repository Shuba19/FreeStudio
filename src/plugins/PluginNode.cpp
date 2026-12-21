#include "freestudio/plugins/PluginNode.hpp"

#include <algorithm>

namespace freestudio::plugins {

PluginChainNode::PluginChainNode(std::unique_ptr<engine::Node> source, std::vector<SandboxedPlugin*> chain)
    : source_(std::move(source)), chain_(std::move(chain))
{
}

void PluginChainNode::prepare(double sampleRate, std::uint32_t maxFrames)
{
    source_->prepare(sampleRate, maxFrames);
    for (int c = 0; c < 2; ++c) {
        a_[c].assign(maxFrames, 0.0f);
        b_[c].assign(maxFrames, 0.0f);
    }
}

void PluginChainNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    const auto n = std::min<std::size_t>(ctx.frames, a_[0].size());
    std::fill_n(a_[0].begin(), n, 0.0f);
    std::fill_n(a_[1].begin(), n, 0.0f);
    source_->process(ctx, std::span(a_[0].data(), n), std::span(a_[1].data(), n));

    float* cur[2] = {a_[0].data(), a_[1].data()};
    float* nxt[2] = {b_[0].data(), b_[1].data()};
    for (auto* p : chain_) {
        ProcessBlock blk;
        blk.frames = static_cast<std::uint32_t>(n);
        blk.inputs = cur;
        blk.outputs = nxt;
        p->process(blk);
        std::swap(cur[0], nxt[0]);
        std::swap(cur[1], nxt[1]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += cur[0][i];
        right[i] += cur[1][i];
    }
}

PluginInstrumentNode::PluginInstrumentNode(SandboxedPlugin& plugin) : plugin_(plugin) {}

void PluginInstrumentNode::prepare(double /*sampleRate*/, std::uint32_t maxFrames)
{
    pending_.reserve(512);
    out_[0].assign(maxFrames, 0.0f);
    out_[1].assign(maxFrames, 0.0f);
}

bool PluginInstrumentNode::queueMidi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) noexcept
{
    MidiEvent e;
    e.bytes[0] = status;
    e.bytes[1] = d1;
    e.bytes[2] = d2;
    return midi_.push(e);
}

void PluginInstrumentNode::process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept
{
    pending_.clear();  // capacity reserved in prepare(): no allocation below 512 events
    while (pending_.size() < pending_.capacity()) {
        auto e = midi_.pop();
        if (!e)
            break;
        pending_.push_back(*e);
    }
    const auto n = std::min<std::size_t>(ctx.frames, out_[0].size());
    float* outs[2] = {out_[0].data(), out_[1].data()};
    ProcessBlock blk;
    blk.frames = static_cast<std::uint32_t>(n);
    blk.outputs = outs;
    blk.midi = pending_.data();
    blk.midiCount = static_cast<std::uint32_t>(pending_.size());
    plugin_.process(blk);
    for (std::size_t i = 0; i < n; ++i) {
        left[i] += outs[0][i];
        right[i] += outs[1][i];
    }
}

} // namespace freestudio::plugins
