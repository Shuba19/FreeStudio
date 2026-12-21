#pragma once

// Live playing: a sound card input (a guitar or bass plugged into the interface) played
// through a Pedalboard in real time.
//
//   sound card input --> LiveInputNode --> Pedalboard --> master out
//
// The GUI's input picker uses listInputChoices() to show "Scarlett 2i2: Input 1" style
// entries and applyInputChoice() to turn the pick into an AudioConfig for the device manager.

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioCallback.hpp"
#include "freestudio/io/AudioDevice.hpp"
#include "freestudio/rig/Pedalboard.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace freestudio::io { class AudioDeviceManager; }

namespace freestudio::rig {

/// How the engine's stereo input becomes the rig's input.
enum class InputMode : std::uint8_t {
    Mono,     ///< Use the first opened input on both sides. Right for one guitar in one jack.
    MonoSum,  ///< Average the two opened inputs (a stereo source, or a guitar on either jack).
    Stereo,   ///< Keep left and right separate (a stereo keyboard or effects return).
};

/// Engine node that outputs the live input block (ProcessContext::inputLeft/Right).
/// Silent when the backend has no inputs. Real-time safe.
class LiveInputNode final : public engine::Node {
public:
    void prepare(double sampleRate, std::uint32_t maxFrames) override;
    void process(const engine::ProcessContext& ctx, std::span<float> left, std::span<float> right) noexcept override;

    // Any thread.
    void setMode(InputMode mode) noexcept { mode_.store(mode, std::memory_order_relaxed); }
    [[nodiscard]] InputMode mode() const noexcept { return mode_.load(std::memory_order_relaxed); }
    /// Input trim before the first pedal, -24..+24 dB. Smoothed on the audio thread.
    void setGainDb(float db) noexcept;
    [[nodiscard]] float gainDb() const noexcept { return gainDb_.load(std::memory_order_relaxed); }
    /// Mutes the input without stopping audio (the "tuner mute" use case).
    void setMuted(bool muted) noexcept { muted_.store(muted, std::memory_order_relaxed); }
    [[nodiscard]] bool muted() const noexcept { return muted_.load(std::memory_order_relaxed); }

    /// Peak of the raw input since the last call, before trim, for the input meter. 1.0 = clipping.
    float takeInputPeak() noexcept { return peak_.exchange(0.0f, std::memory_order_relaxed); }
    /// True once any non-silent input has arrived since the last call ("signal present" light).
    bool takeSignalSeen() noexcept { return signal_.exchange(false, std::memory_order_relaxed); }

private:
    std::atomic<InputMode> mode_{InputMode::Mono};
    std::atomic<float> gainDb_{0.0f};
    std::atomic<bool> muted_{false};
    std::atomic<float> peak_{0.0f};
    std::atomic<bool> signal_{false};
    dsp::Smoothed gain_;
};

/// One entry in the input picker: a single input channel on one device.
struct InputChoice {
    io::BackendKind backend = io::BackendKind::Auto;
    std::string deviceId;    ///< DeviceInfo::id, goes to AudioConfig::inputDevice.
    std::string deviceName;
    std::uint32_t channel = 0; ///< 0-based device input channel.
    std::string label;       ///< "Scarlett 2i2 USB: Input 1"
    bool isDefault = false;  ///< On the default device.
};

/// Lists every input channel of every device the manager can see (Auto = every backend).
/// Devices with no inputs are left out. Opens devices briefly to probe them, so call it from
/// the UI thread when the picker opens, not every frame.
[[nodiscard]] std::vector<InputChoice> listInputChoices(io::AudioDeviceManager& manager,
                                                        io::BackendKind kind = io::BackendKind::Auto);
/// Same, from a device list the caller already has.
[[nodiscard]] std::vector<InputChoice> inputChoicesFrom(const std::vector<io::DeviceInfo>& devices);

/// Returns `base` changed to capture `choice` as the first (and only) input channel.
/// Keeps the output device, rate and buffer. When the choice is on another backend than
/// `base` asks for, the backend switches too, because one backend runs at a time.
[[nodiscard]] io::AudioConfig applyInputChoice(io::AudioConfig base, const InputChoice& choice);

/// Ready-made live rig: owns the graph and the device callback, borrows the board.
///
///   rig::Pedalboard board;            // fill it, or rig::apply(preset, board)
///   rig::LiveRig live(board);
///   manager.open(applyInputChoice(cfg, pick), live.callback());
///   ... live.input().takeInputPeak(), board.takeOutputPeak() for meters ...
///   manager.close();                  // before live and board are destroyed
class LiveRig {
public:
    explicit LiveRig(Pedalboard& board, std::uint32_t masterLeft = 0, std::uint32_t masterRight = 1);
    LiveRig(const LiveRig&) = delete;
    LiveRig& operator=(const LiveRig&) = delete;

    [[nodiscard]] io::AudioIoCallback& callback() noexcept { return callback_; }
    [[nodiscard]] LiveInputNode& input() noexcept { return *input_; }
    [[nodiscard]] Pedalboard& board() noexcept { return board_; }
    [[nodiscard]] engine::AudioGraph& graph() noexcept { return graph_; }

private:
    Pedalboard& board_;
    LiveInputNode* input_ = nullptr; // owned by the graph's PedalboardNode
    engine::AudioGraph graph_;
    io::GraphCallback callback_;
};

} // namespace freestudio::rig
