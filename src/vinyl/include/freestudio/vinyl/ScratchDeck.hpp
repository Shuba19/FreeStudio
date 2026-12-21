#pragma once

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/vinyl/TimecodeDecoder.hpp"

#include <atomic>
#include <memory>
#include <vector>

namespace freestudio::vinyl {

/// Audio loaded into a deck. Immutable once handed over.
struct DeckSample {
    std::vector<float> left, right;
    double sampleRate = 48000.0;
    [[nodiscard]] double seconds() const { return double(left.size()) / sampleRate; }
};

/// How the record's position drives the sample.
enum class DeckMode : int {
    /// Needle position = track position. Needle drops jump; the run-out is the end of the track.
    Absolute = 0,
    /// Only motion counts. Needle drops are ignored, so a worn or skipping record still scratches.
    Relative = 1,
};

/// A graph node that plays a sample under the control of a timecode record on the
/// backend's stereo input. Turning the platter forwards plays, backwards plays in
/// reverse, holding it stops: the "tactile vinyl" feel for any sample or loop.
///
/// Setters are safe to call from the UI thread while audio runs. The telemetry
/// getters are safe from any thread.
class ScratchDeck final : public engine::Node {
public:
    ScratchDeck(std::shared_ptr<const TimecodeLookup> lookup, std::shared_ptr<const DeckSample> sample,
                DecoderSettings settings = {});

    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

    void setMode(DeckMode m) noexcept { mode_.store(static_cast<int>(m), std::memory_order_relaxed); }
    /// Multiplier on record speed, e.g. 33.333/45 when a 33 record is played at 45 rpm.
    void setSpeedScale(double s) noexcept { speedScale_.store(s, std::memory_order_relaxed); }
    /// Track time at the start of the record's timecode (absolute mode). Negative adds lead-in.
    void setCueSeconds(double s) noexcept { cue_.store(s, std::memory_order_relaxed); }
    void setGain(float g) noexcept { gain_.store(g, std::memory_order_relaxed); }

    // Telemetry for the UI.
    [[nodiscard]] double speed() const noexcept { return tSpeed_.load(std::memory_order_relaxed); }
    [[nodiscard]] double trackSeconds() const noexcept { return tTrack_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool locked() const noexcept { return tLocked_.load(std::memory_order_relaxed); }
    [[nodiscard]] float signalLevel() const noexcept { return tLevel_.load(std::memory_order_relaxed); }

    /// Direct access for tests and offline tools. Not thread safe while audio runs.
    [[nodiscard]] const TimecodeDecoder& decoder() const noexcept { return decoder_; }

private:
    [[nodiscard]] float sampleAt(const std::vector<float>& ch, double index) const noexcept;

    TimecodeDecoder decoder_;
    std::shared_ptr<const DeckSample> sample_;
    double trackPos_ = 0.0;     // seconds into the sample
    double lastMotion_ = 0.0;

    std::atomic<int> mode_{static_cast<int>(DeckMode::Absolute)};
    std::atomic<double> speedScale_{1.0};
    std::atomic<double> cue_{0.0};
    std::atomic<float> gain_{1.0f};

    std::atomic<double> tSpeed_{0.0}, tTrack_{0.0};
    std::atomic<bool> tLocked_{false};
    std::atomic<float> tLevel_{0.0f};
};

} // namespace freestudio::vinyl
