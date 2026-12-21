#pragma once
// Engine adapters for sandboxed plugins.

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/plugins/SandboxedPlugin.hpp"

#include <atomic>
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

/// Live playing: what a producer hears while playing a keyboard or a guitar into FreeStudio.
///
/// Source is either a sandboxed instrument fed by MIDI from a controller, or the audio input
/// (mic, guitar, turntable) when there is no instrument. The source then runs through a serial
/// chain of sandboxed effects and is added to the output. MIDI arrives from the MIDI thread
/// through a lock-free queue; each event is placed in the block by its arrival time, so notes
/// keep their timing within a buffer instead of snapping to block starts.
class LivePluginNode final : public engine::Node {
public:
    LivePluginNode(SandboxedPlugin* instrument, std::vector<SandboxedPlugin*> effects);
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

    /// Any thread except the audio thread; one producer at a time (the MIDI thread).
    /// timeNs: arrival time on CLOCK_MONOTONIC, 0 = "now" (start of the next block).
    bool queueMidi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2, std::uint64_t timeNs = 0) noexcept;
    /// Note-off for every key on every channel at the next block (stuck notes, stopping).
    void allNotesOff() noexcept { panic_.store(true); }

    [[nodiscard]] std::uint64_t droppedMidi() const noexcept { return dropped_.load(); }
    [[nodiscard]] bool hasInstrument() const noexcept { return instrument_ != nullptr; }

private:
    struct TimedMidi {
        std::uint64_t timeNs = 0;
        std::uint8_t bytes[3]{};
    };
    static constexpr std::size_t kMaxEvents = 512;  // the sandbox's per-block MIDI limit
    SandboxedPlugin* instrument_;
    std::vector<SandboxedPlugin*> effects_;
    engine::SpscQueue<TimedMidi, 1024> queue_;
    bool held_[16][128]{};  // audio thread only: keys down, for allNotesOff()
    std::vector<MidiEvent> pending_;
    std::vector<float> a_[2], b_[2];
    double sampleRate_ = 48000.0;
    std::uint64_t lastBlockNs_ = 0;
    std::atomic<bool> panic_{false};
    std::atomic<std::uint64_t> dropped_{0};
};

/// CLOCK_MONOTONIC in nanoseconds, the clock MIDI backends stamp messages with.
std::uint64_t monotonicNowNs() noexcept;

} // namespace freestudio::plugins
