#pragma once
// Engine adapters for sandboxed plugins.

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"

#include <memory>
#include <vector>

namespace freestudio::plugins {

/// A source node followed by a serial chain of sandboxed effects, as on a mixer insert.
/// The source renders into a scratch buffer, each plugin processes in place, and the result
/// is added to the graph's output. Plugins that crash or hang pass the dry signal through.
///
/// Stand-in until the milestone 2 graph has real insert slots; the chain logic carries over.
class PluginChainNode final : public engine::Node {
public:
    PluginChainNode(std::unique_ptr<engine::Node> source, std::vector<SandboxedPlugin*> chain);
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    std::unique_ptr<engine::Node> source_;
    std::vector<SandboxedPlugin*> chain_;  // not owned; the mixer slot owns the plugin
    std::vector<float> a_[2], b_[2];
};

/// A sandboxed instrument driven by MIDI events. Events are queued from the UI or sequencer
/// thread (lock free) and delivered at the start of the next block.
class PluginInstrumentNode final : public engine::Node {
public:
    explicit PluginInstrumentNode(SandboxedPlugin& plugin);
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;
    bool queueMidi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) noexcept;

private:
    SandboxedPlugin& plugin_;
    engine::SpscQueue<MidiEvent, 512> midi_;
    std::vector<MidiEvent> pending_;
    std::vector<float> out_[2];
};

} // namespace freestudio::plugins
