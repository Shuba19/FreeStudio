#pragma once

#include "freestudio/engine/AudioGraph.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace freestudio::rig {

/// A plucked-string (Karplus-Strong) "DI guitar" that plays a short riff on a loop.
/// It exists so the rig can be heard and tested without a guitar plugged in.
class DemoGuitarNode final : public engine::Node {
public:
    enum class Riff { PowerChords, CleanArpeggio };
    explicit DemoGuitarNode(Riff riff = Riff::PowerChords, double bpm = 100.0);

    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    struct Hit {
        double beat;              // start, in beats from the loop start
        std::array<float, 3> hz;  // up to three strings (0 = unused)
        float decay;              // per-sample loss; lower = palm mute
        float velocity;
    };
    struct Voice {
        std::vector<float> buf;
        std::size_t idx = 0, len = 0;
        float decay = 0.996f, last = 0.0f;
        bool active = false;
    };

    void trigger(const Hit& h);

    std::vector<Hit> hits_;
    double beatsPerLoop_ = 8.0;
    double bpm_;
    double sampleRate_ = 48000.0;
    std::uint64_t pos_ = 0;
    std::size_t next_ = 0;
    std::array<Voice, 6> voices_;
    std::size_t nextVoice_ = 0;
    std::uint32_t noise_ = 0x12345678u;
};

} // namespace freestudio::rig
