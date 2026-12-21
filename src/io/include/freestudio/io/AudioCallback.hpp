#pragma once

#include <cstdint>
#include <vector>

namespace freestudio::engine { class AudioGraph; }

namespace freestudio::io {

/// One block of device audio, non-interleaved float in [-1, 1].
/// Backends convert to and from the card's native format and channel layout.
struct AudioBlock {
    const float* const* inputs = nullptr;  ///< numInputs channel pointers (config.inputChannels order).
    std::uint32_t numInputs = 0;
    float* const* outputs = nullptr;       ///< numOutputs device channels, 0..outputChannelCount()-1.
    std::uint32_t numOutputs = 0;
    std::uint32_t frames = 0;
};

/// What a backend drives. process() runs on the real-time thread:
/// no locks, no allocation, no I/O. prepare() runs before start on a normal thread.
class AudioIoCallback {
public:
    virtual ~AudioIoCallback() = default;
    virtual void prepare(double sampleRate, std::uint32_t maxFrames, std::uint32_t numInputs,
                         std::uint32_t numOutputs) = 0;
    virtual void process(const AudioBlock& block) noexcept = 0;
};

/// Feeds the stereo engine graph to two device outputs and silences the rest.
/// Optionally mixes the captured inputs into the master (direct monitoring in software).
class GraphCallback final : public AudioIoCallback {
public:
    GraphCallback(engine::AudioGraph& graph, std::uint32_t masterLeft, std::uint32_t masterRight);

    void prepare(double sampleRate, std::uint32_t maxFrames, std::uint32_t numInputs,
                 std::uint32_t numOutputs) override;
    void process(const AudioBlock& block) noexcept override;

    /// Set before start. Mono inputs go to both sides; pairs are not detected yet.
    void setMonitorInputs(bool on) noexcept { monitorInputs_ = on; }

private:
    engine::AudioGraph& graph_;
    std::uint32_t masterLeft_, masterRight_;
    bool monitorInputs_ = false;
    std::vector<float> left_, right_;
};

} // namespace freestudio::io
