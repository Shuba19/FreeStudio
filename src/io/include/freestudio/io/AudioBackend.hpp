#pragma once

#include "freestudio/engine/AudioGraph.hpp"
#include "freestudio/io/AudioCallback.hpp"
#include "freestudio/io/AudioDevice.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace freestudio::io {

enum class BackendState : std::uint8_t {
    Closed,      ///< Nothing open.
    Open,        ///< Device opened and configured, not running.
    Running,     ///< Callback is being called.
    DeviceLost,  ///< Card unplugged or server gone while running. stop() + close() and reopen.
    Error,
};

[[nodiscard]] std::string_view toString(BackendState state) noexcept;

/// Drives an AudioIoCallback from a device (PipeWire, JACK, ALSA), a fake clock (Dummy)
/// or as fast as possible (Offline). Life cycle: open -> start -> stop -> close.
/// All methods except the callback itself are called from one non-real-time thread.
class AudioBackend {
public:
    virtual ~AudioBackend() = default;

    [[nodiscard]] virtual BackendKind kind() const = 0;
    [[nodiscard]] virtual std::string name() const = 0;

    /// Devices this backend can open right now. May open devices briefly to probe them.
    [[nodiscard]] virtual std::vector<DeviceInfo> listDevices() = 0;

    /// Opens the device and negotiates rate, buffer and channels.
    /// Succeeds with the nearest settings the hardware grants; see actualConfig().
    virtual bool open(const AudioConfig& config) = 0;
    virtual bool start(AudioIoCallback& callback) = 0;
    virtual void stop() = 0;
    virtual void close() = 0;

    /// Convenience used by the CLI and tests: opens with defaultConfig() if needed, plays the
    /// graph's master on the configured outputs and feeds the first two inputs to the graph.
    virtual bool start(engine::AudioGraph& graph);
    /// Config start(graph) uses when the backend is not open yet.
    void setDefaultConfig(const AudioConfig& config) { defaultConfig_ = config; }

    [[nodiscard]] const AudioConfig& actualConfig() const noexcept { return actual_; }
    [[nodiscard]] double sampleRate() const noexcept { return actual_.sampleRate; }
    [[nodiscard]] virtual LatencyInfo latency() const;
    [[nodiscard]] BackendState state() const noexcept { return state_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t xruns() const noexcept { return xruns_.load(std::memory_order_relaxed); }
    [[nodiscard]] const std::string& lastError() const noexcept { return error_; }
    /// True when the audio thread got real-time (SCHED_FIFO) priority.
    [[nodiscard]] bool realtime() const noexcept { return realtime_.load(std::memory_order_relaxed); }

protected:
    bool fail(std::string message);
    void setState(BackendState s) noexcept { state_.store(s, std::memory_order_release); }

    AudioConfig actual_;
    std::atomic<BackendState> state_{BackendState::Closed};
    std::atomic<std::uint64_t> xruns_{0};
    std::atomic<bool> realtime_{false};
    std::string error_;
    AudioConfig defaultConfig_;

private:
    std::unique_ptr<GraphCallback> ownedGraphCallback_;
};

/// Renders as fast as possible into memory. Used for export and tests.
class OfflineBackend final : public AudioBackend {
public:
    OfflineBackend(double sampleRate, std::uint32_t blockSize, std::uint64_t totalFrames);

    BackendKind kind() const override { return BackendKind::Dummy; }
    std::string name() const override { return "offline"; }
    std::vector<DeviceInfo> listDevices() override { return {}; }
    bool open(const AudioConfig& config) override;
    using AudioBackend::start;
    bool start(AudioIoCallback& callback) override;
    void stop() override {}
    void close() override { setState(BackendState::Closed); }

    /// Optional stereo input fed block by block as inputs 1 and 2 (zero-padded if shorter).
    void setInput(std::vector<float> left, std::vector<float> right);

    [[nodiscard]] const std::vector<float>& left() const { return out_[0]; }
    [[nodiscard]] const std::vector<float>& right() const { return out_[1]; }
    [[nodiscard]] const std::vector<std::vector<float>>& outputs() const { return out_; }

private:
    std::uint64_t totalFrames_;
    std::vector<std::vector<float>> out_{2};
    std::vector<std::vector<float>> inputs_;
};

/// Options for the dummy backend, which runs the callback on a timer with no hardware.
struct DummyOptions {
    /// Copy outputs back to inputs after this many frames: a virtual loopback cable for tests
    /// of latency measurement and recording. 0 = inputs are silent.
    std::uint32_t loopbackDelayFrames = 0;
    std::uint32_t loopbackFromOutput = 0;   ///< Which output channel feeds every input.
    bool realTimePacing = true;             ///< false = run blocks back to back (fast tests).
};

/// Device backends. Each returns nullptr when that backend was not compiled in.
[[nodiscard]] std::unique_ptr<AudioBackend> makeBackend(BackendKind kind);
[[nodiscard]] std::unique_ptr<AudioBackend> makeDummyBackend(DummyOptions options = {});
[[nodiscard]] std::unique_ptr<AudioBackend> makeAlsaBackend();
[[nodiscard]] std::unique_ptr<AudioBackend> makeJackBackend();
[[nodiscard]] std::unique_ptr<AudioBackend> makePipeWireBackend();

/// Turntable-thread compatible shortcut: JACK client `clientName`, inputs 1+2 opened when
/// withInputs. Same as makeJackBackend() + setDefaultConfig(). nullptr without JACK.
[[nodiscard]] std::unique_ptr<AudioBackend> makeJackBackend(const std::string& clientName, bool withInputs = false);

/// Backends compiled into this build, in Auto order.
[[nodiscard]] std::vector<BackendKind> compiledBackends();

/// Quick runtime check: is the PipeWire daemon / JACK server reachable, does ALSA see a card?
[[nodiscard]] bool backendAvailable(BackendKind kind);

} // namespace freestudio::io
