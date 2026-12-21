#pragma once

#include "beatloom/engine/AudioGraph.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace beatloom::io {

/// Drives an AudioGraph from a device (JACK/PipeWire) or offline (render, tests).
class AudioBackend {
public:
    virtual ~AudioBackend() = default;
    virtual bool start(engine::AudioGraph& graph) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual double sampleRate() const = 0;
    [[nodiscard]] virtual std::string name() const = 0;
};

/// Renders the graph as fast as possible into memory. Used for export and tests.
class OfflineBackend final : public AudioBackend {
public:
    OfflineBackend(double sampleRate, std::uint32_t blockSize, std::uint64_t totalFrames);
    bool start(engine::AudioGraph& graph) override;
    void stop() override {}
    [[nodiscard]] double sampleRate() const override { return sampleRate_; }
    [[nodiscard]] std::string name() const override { return "offline"; }

    /// Optional stereo input fed to the graph block by block (zero-padded if shorter).
    void setInput(std::vector<float> left, std::vector<float> right);

    [[nodiscard]] const std::vector<float>& left() const { return left_; }
    [[nodiscard]] const std::vector<float>& right() const { return right_; }

private:
    double sampleRate_;
    std::uint32_t blockSize_;
    std::uint64_t totalFrames_;
    std::vector<float> left_, right_;
    std::vector<float> inLeft_, inRight_;
};

#ifdef BEATLOOM_HAVE_JACK
/// Real-time backend via the JACK API (also served by PipeWire).
/// With withInputs, also registers in_L/in_R and connects them to the first two
/// physical capture ports (e.g. a turntable on the interface's line or phono inputs).
std::unique_ptr<AudioBackend> makeJackBackend(const std::string& clientName, bool withInputs = false);
#endif

} // namespace beatloom::io
