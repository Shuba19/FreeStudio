#pragma once

#include "freestudio/engine/SpscQueue.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace freestudio::engine {

struct ProcessContext {
    double sampleRate = 48000.0;
    std::uint32_t frames = 0;
    /// Stereo audio input for this block (e.g. a turntable on the line inputs).
    /// Empty when the backend has no inputs. Same length as the output block when present.
    std::span<const float> inputLeft{};
    std::span<const float> inputRight{};
};

/// A node in the audio graph: an instrument, an effect or the master bus.
/// process() runs on the real-time thread and must be real-time safe.
class Node {
public:
    virtual ~Node() = default;
    virtual void prepare(double sampleRate, std::uint32_t maxFrames) = 0;
    /// Add this node's output into the stereo buffers.
    virtual void process(const ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept = 0;
};

/// Built-in test instrument: a sine oscillator.
class SineNode final : public Node {
public:
    explicit SineNode(double frequencyHz, float gain = 0.2f);
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    double frequency_;
    float gain_;
    double phase_ = 0.0;
};

/// Messages the UI thread sends to the audio thread.
struct EngineCommand {
    enum class Type : std::uint8_t { Play, Stop, SetMasterGain };
    Type type = Type::Stop;
    float value = 0.0f;
};

/// Minimal graph: nodes are summed into a master bus.
/// Milestone 2 replaces the node list with compiled, immutable snapshots.
class AudioGraph {
public:
    void addNode(std::unique_ptr<Node> node);   // UI thread, before start
    void prepare(double sampleRate, std::uint32_t maxFrames);

    /// Called from the audio callback. Real-time safe.
    void process(std::span<float> left, std::span<float> right) noexcept;
    /// Same, with a stereo input block handed to every node through ProcessContext.
    void process(std::span<float> left, std::span<float> right,
                 std::span<const float> inLeft, std::span<const float> inRight) noexcept;

    /// UI-thread side of the command queue.
    bool send(const EngineCommand& cmd) noexcept { return commands_.push(cmd); }

    [[nodiscard]] bool playing() const noexcept { return playing_; }

private:
    void drainCommands() noexcept;

    std::vector<std::unique_ptr<Node>> nodes_;
    SpscQueue<EngineCommand, 256> commands_;
    double sampleRate_ = 48000.0;
    float masterGain_ = 1.0f;
    bool playing_ = false;
};

} // namespace freestudio::engine
