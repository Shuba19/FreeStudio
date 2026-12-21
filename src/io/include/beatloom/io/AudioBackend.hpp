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

    [[nodiscard]] const std::vector<float>& left() const { return left_; }
    [[nodiscard]] const std::vector<float>& right() const { return right_; }

private:
    double sampleRate_;
    std::uint32_t blockSize_;
    std::uint64_t totalFrames_;
    std::vector<float> left_, right_;
};

#ifdef BEATLOOM_HAVE_JACK
/// Real-time backend via the JACK API (also served by PipeWire).
std::unique_ptr<AudioBackend> makeJackBackend(const std::string& clientName);
#endif

} // namespace beatloom::io
