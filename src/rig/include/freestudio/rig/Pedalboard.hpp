#pragma once

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/engine/SpscQueue.hpp"
#include "freestudio/rig/Device.hpp"
#include "freestudio/rig/Dsp.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace freestudio::rig {

/// A serial chain of pedals, amp heads and cabinets: input -> slot 0 -> slot 1 -> ... -> output.
///
/// Threading model (matches the engine's rules):
///  - Editing (add, remove, move, prepare, collectGarbage) happens on the UI thread only.
///  - process() runs on the audio thread. It never locks, allocates or frees.
///  - Each edit publishes an immutable Snapshot (a list of device pointers) through a lock-free
///    queue. The audio thread swaps to it between buffers and hands the old one back.
///  - Removed devices are freed on the UI thread only after the audio thread has retired every
///    snapshot that could still point at them.
///  - Parameter changes and bypass go straight to the device's atomics; no snapshot needed.
class Pedalboard {
public:
    Pedalboard();
    ~Pedalboard();
    Pedalboard(const Pedalboard&) = delete;
    Pedalboard& operator=(const Pedalboard&) = delete;

    // --- UI thread -------------------------------------------------------------------------
    void prepare(double sampleRate, std::uint32_t maxFrames);

    /// Inserts at `index` (clamped; default end). Prepares the device if the board is prepared.
    /// Returns the slot index, or -1 when the board is full.
    int insert(std::unique_ptr<Device> device, std::size_t index = SIZE_MAX);
    void remove(std::size_t index);
    void move(std::size_t from, std::size_t to);
    void clear();

    [[nodiscard]] std::size_t size() const noexcept { return devices_.size(); }
    [[nodiscard]] Device& at(std::size_t index) { return *devices_.at(index); }
    [[nodiscard]] const Device& at(std::size_t index) const { return *devices_.at(index); }

    void setInputGainDb(float db) noexcept;
    void setOutputGainDb(float db) noexcept;
    [[nodiscard]] float inputGainDb() const noexcept { return inputDb_.load(std::memory_order_relaxed); }
    [[nodiscard]] float outputGainDb() const noexcept { return outputDb_.load(std::memory_order_relaxed); }

    /// Peak output level since the last call, for the UI meter.
    float takeOutputPeak() noexcept { return outputPeak_.exchange(0.0f, std::memory_order_relaxed); }

    /// Frees retired snapshots and removed devices. Call from the UI timer (e.g. every 50 ms).
    void collectGarbage();

    // --- Audio thread ----------------------------------------------------------------------
    void process(std::span<float> left, std::span<float> right) noexcept;

    static constexpr std::size_t kMaxSlots = 32;
    static constexpr std::uint32_t kBypassFadeSamples = 480; // 10 ms at 48 kHz

private:
    struct Snapshot {
        std::uint64_t generation = 0;
        std::vector<Device*> chain;
    };
    struct Grave {
        std::unique_ptr<Device> device;
        std::uint64_t removedIn; // first generation that no longer contains the device
    };

    void publish();
    void reclaim();

    // UI side
    std::vector<std::unique_ptr<Device>> devices_;
    std::vector<Grave> graveyard_;
    std::uint64_t generation_ = 0;
    std::uint64_t retiredUpTo_ = 0; // highest generation the audio thread has finished with
    std::uint64_t collected_ = 0;   // snapshots handed back and freed
    bool dirty_ = false;            // a publish was deferred because too many snapshots were in flight
    double sampleRate_ = 0.0;
    std::uint32_t maxFrames_ = 0;

    // Shared
    engine::SpscQueue<Snapshot*, 64> pending_;
    engine::SpscQueue<Snapshot*, 64> retired_;
    std::atomic<float> inputDb_{0.0f}, outputDb_{0.0f}, outputPeak_{0.0f};

    // Audio side
    Snapshot* current_ = nullptr;
    std::vector<float> dryL_, dryR_; // sized in prepare()
    dsp::Smoothed inGain_, outGain_;
};

/// Engine node that runs a source node (an instrument, a sample, a live input) through a Pedalboard.
class PedalboardNode final : public engine::Node {
public:
    PedalboardNode(std::unique_ptr<engine::Node> source, Pedalboard& board);
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

private:
    std::unique_ptr<engine::Node> source_;
    Pedalboard& board_;
    std::vector<float> l_, r_;
};

} // namespace freestudio::rig
