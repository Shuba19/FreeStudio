#pragma once

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/midi/PadMode.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace freestudio::midi {

/// Audio-graph node that turns controller MIDI into sound: PadController logic plus
/// a small built-in synthesized drum kit, so pads can be tested before the sampler
/// exists (milestone 1). When the sampler lands, the PadEvents go to channels instead.
///
/// Threads: the MIDI thread calls pushMidi(); the audio thread calls process();
/// the UI thread pops recorded hits and LED messages. All queues are SPSC.
class PadEngineNode final : public engine::Node {
public:
    explicit PadEngineNode(const ControllerProfile& profile, double bpm = 140.0);

    /// Configure before the graph starts. Not thread-safe while running
    /// (milestone 2 moves pad settings into engine commands).
    PadController& controller() noexcept { return controller_; }

    bool pushMidi(const MidiMessage& m) noexcept { return midiIn_.push(m); }
    std::optional<PadEvent> popHit() noexcept { return hits_.pop(); }       // note-ons, for recording and UI
    std::optional<MidiMessage> popLed() noexcept { return ledOut_.pop(); }  // to the controller's MIDI out

    void setTempo(double bpm) noexcept { bpm_.store(bpm, std::memory_order_relaxed); }
    [[nodiscard]] TickPos position() const noexcept { return position_.load(std::memory_order_relaxed); }

    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    struct Voice {
        bool active = false;
        std::int16_t channel = -1;
        std::uint8_t key = 0;
        double phase = 0.0;
        float freq = 0.0f, freqEnd = 0.0f, pitchDecay = 0.0f;
        float amp = 0.0f, decay = 0.0f, noise = 0.0f, tone = 1.0f;
        float env = 0.0f, pitchEnv = 0.0f;
        float lp = 0.0f;        // one-pole state for the noise
        float lpCoef = 1.0f;
        float release = 1.0f;   // multiplier per sample while choking
        bool choking = false;
        std::uint32_t age = 0;
    };

    void startVoice(const PadEvent& e) noexcept;
    void chokeVoices(const PadEvent& e) noexcept;
    float noise() noexcept;

    PadController controller_;
    engine::SpscQueue<MidiMessage, 1024> midiIn_;
    engine::SpscQueue<PadEvent, 512> hits_;
    engine::SpscQueue<MidiMessage, 256> ledOut_;
    PadEvents events_;
    std::array<Voice, 32> voices_{};
    std::atomic<double> bpm_;
    std::atomic<double> position_{0.0};
    double sampleRate_ = 48000.0;
    std::uint32_t rng_ = 0x12345678u;
    std::uint32_t ageCounter_ = 0;
};

} // namespace freestudio::midi
