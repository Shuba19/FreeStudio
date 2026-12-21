#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::io {

/// Which driver layer talks to the sound card.
/// Auto tries them in the order of defaultBackendOrder() and takes the first that works.
enum class BackendKind : std::uint8_t { Auto, PipeWire, Jack, Alsa, Dummy };

[[nodiscard]] std::string_view toString(BackendKind kind) noexcept;
[[nodiscard]] std::optional<BackendKind> backendFromString(std::string_view text) noexcept;

/// The order Auto tries: PipeWire native, then the JACK API (jackd or pipewire-jack),
/// then ALSA straight to the hardware, then the dummy clock so the app still runs.
[[nodiscard]] const std::vector<BackendKind>& defaultBackendOrder();

/// One endpoint a backend can open: a card's PCM (ALSA), a sink/source node (PipeWire)
/// or the running server (JACK).
struct DeviceInfo {
    /// Stable ID that survives reboots and replugging, saved in settings.
    /// ALSA: "hw:CARD=USB,DEV=0" (card name, not index). PipeWire: node.name. JACK: "jack".
    std::string id;
    std::string name;          ///< Human-readable, for the device menu.
    BackendKind backend = BackendKind::Dummy;
    std::uint32_t maxInputs = 0;
    std::uint32_t maxOutputs = 0;
    std::vector<double> sampleRates;          ///< Rates the device accepts; empty = unknown.
    std::vector<std::uint32_t> bufferSizes;   ///< Period sizes worth offering; empty = unknown.
    double currentRate = 0.0;                 ///< 0 = not known or not fixed.
    bool isDefault = false;
    bool busy = false;                        ///< Opened by someone else (ALSA hw only).

    friend bool operator==(const DeviceInfo&, const DeviceInfo&) = default;
};

/// What the user asked for. A backend's open() fills in what it actually granted.
struct AudioConfig {
    BackendKind backend = BackendKind::Auto;
    std::string outputDevice;      ///< DeviceInfo::id; empty = the backend's default.
    std::string inputDevice;       ///< Empty = same as output, or the default source.
    double sampleRate = 48000.0;
    std::uint32_t bufferSize = 256;  ///< Frames per callback (JACK buffer, PipeWire quantum, ALSA period).
    std::uint32_t periods = 2;       ///< ALSA only: periods in the hardware ring.
    /// Device output channels (0-based) that carry the master bus left and right.
    std::uint32_t masterLeft = 0;
    std::uint32_t masterRight = 1;
    /// Device input channels opened for recording and monitoring; empty = no capture.
    std::vector<std::uint32_t> inputChannels;
    /// PipeWire only: force the graph quantum and rate while we run, instead of asking politely.
    bool exclusive = false;
    std::string clientName = "freestudio";
    /// Measured round trip minus reported round trip, in frames (from the latency test).
    /// Recording shifts takes earlier by reported + this, so they line up with the beat.
    std::int32_t latencyCorrection = 0;
    /// Threads that compute the mixer: 0 = automatic, 1 = only the audio thread.
    std::uint32_t threads = 0;

    /// Highest output channel index used + 1, at least 2.
    [[nodiscard]] std::uint32_t outputChannelCount() const noexcept;
    /// Highest input channel index used + 1, or 0.
    [[nodiscard]] std::uint32_t inputChannelCount() const noexcept;

    friend bool operator==(const AudioConfig&, const AudioConfig&) = default;
};

/// Latency the way the user feels it. All values in frames at sampleRate.
struct LatencyInfo {
    double sampleRate = 48000.0;
    std::uint32_t bufferFrames = 0;    ///< One callback.
    std::uint32_t outputFrames = 0;    ///< Callback -> speaker (buffering plus what the driver reports).
    std::uint32_t inputFrames = 0;     ///< Mic -> callback.

    [[nodiscard]] double toMs(std::uint32_t frames) const noexcept
    {
        return sampleRate > 0 ? 1000.0 * frames / sampleRate : 0.0;
    }
    [[nodiscard]] double outputMs() const noexcept { return toMs(outputFrames); }
    [[nodiscard]] double inputMs() const noexcept { return toMs(inputFrames); }
    [[nodiscard]] double roundTripMs() const noexcept { return toMs(inputFrames + outputFrames); }
};

/// Standard choices for the settings dialog.
[[nodiscard]] const std::vector<double>& commonSampleRates();
[[nodiscard]] const std::vector<std::uint32_t>& commonBufferSizes();

/// Picks the entry of `options` closest to `wanted` (options must be non-empty).
[[nodiscard]] double nearestRate(const std::vector<double>& options, double wanted);
[[nodiscard]] std::uint32_t nearestBuffer(const std::vector<std::uint32_t>& options, std::uint32_t wanted);

} // namespace freestudio::io
