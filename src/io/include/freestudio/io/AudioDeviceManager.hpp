#pragma once

#include "freestudio/io/AudioBackend.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace freestudio::io {

/// Owns the running backend. Picks a driver (Auto falls back PipeWire -> JACK -> ALSA ->
/// dummy), watches for cards coming and going, and brings audio back when a lost card
/// returns. The UI talks to this, never to a backend directly.
class AudioDeviceManager {
public:
    struct Event {
        enum class Type : std::uint8_t {
            DevicesChanged,  ///< A card or node appeared or disappeared.
            DeviceLost,      ///< The running device vanished; audio moved to the dummy clock.
            Reconnected,     ///< The wanted device is back and running again.
            FellBack,        ///< open() could not use the first choice and took another backend.
        };
        Type type;
        std::string message;
    };
    using Listener = std::function<void(const Event&)>;
    using BackendFactory = std::function<std::unique_ptr<AudioBackend>(BackendKind)>;

    explicit AudioDeviceManager(BackendFactory factory = &makeBackend);
    ~AudioDeviceManager();
    AudioDeviceManager(const AudioDeviceManager&) = delete;
    AudioDeviceManager& operator=(const AudioDeviceManager&) = delete;

    /// Devices of one backend (Auto = every available backend).
    [[nodiscard]] std::vector<DeviceInfo> devices(BackendKind kind);

    /// Opens and starts `wanted`, falling back through the Auto order when needed.
    /// The callback must outlive the manager or the next close().
    bool open(const AudioConfig& wanted, AudioIoCallback& callback);
    void close();

    [[nodiscard]] bool running() const;
    [[nodiscard]] BackendKind activeBackend() const;
    [[nodiscard]] AudioConfig wantedConfig() const;
    [[nodiscard]] AudioConfig actualConfig() const;
    [[nodiscard]] LatencyInfo latency() const;
    [[nodiscard]] std::uint64_t xruns() const;
    [[nodiscard]] bool realtime() const;
    [[nodiscard]] std::string lastError() const;
    /// True while running on the dummy clock because the wanted device is gone.
    [[nodiscard]] bool waitingForDevice() const;

    /// Called from the watcher thread (or from poll() in tests). Keep it short.
    void setListener(Listener listener);
    void setAutoReconnect(bool on);
    /// Watches every `interval` for hotplug and device loss.
    void startWatching(std::chrono::milliseconds interval = std::chrono::milliseconds(1000));
    void stopWatching();
    /// One watcher step. Public so tests and a GUI timer can drive it.
    void poll();

private:
    bool openLocked(const AudioConfig& wanted, std::string& why);
    bool tryBackend(BackendKind kind, const AudioConfig& wanted, std::string& why);
    void pollLocked(std::vector<Event>& events);
    void fallBackToDummyLocked();
    void emit(const std::vector<Event>& events);
    [[nodiscard]] static bool containsDevice(const std::vector<DeviceInfo>& list, const std::string& id);

    BackendFactory factory_;
    mutable std::mutex mutex_;
    std::unique_ptr<AudioBackend> backend_;
    AudioIoCallback* callback_ = nullptr;
    AudioConfig wanted_;
    bool lost_ = false;
    bool autoReconnect_ = true;
    std::string error_;
    std::vector<DeviceInfo> lastDevices_;
    BackendKind deviceKind_ = BackendKind::Dummy;   ///< Backend of the real device we want back.
    std::unique_ptr<AudioBackend> scanner_;          ///< Lists devices of deviceKind_.

    Listener listener_;
    std::mutex listenerMutex_;
    std::jthread watcher_;
};

} // namespace freestudio::io
