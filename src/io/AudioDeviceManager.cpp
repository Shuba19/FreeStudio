#include "freestudio/io/AudioDeviceManager.hpp"

#include <algorithm>

namespace freestudio::io {

AudioDeviceManager::AudioDeviceManager(BackendFactory factory) : factory_(std::move(factory)) {}

AudioDeviceManager::~AudioDeviceManager()
{
    stopWatching();
    close();
}

std::vector<DeviceInfo> AudioDeviceManager::devices(BackendKind kind)
{
    std::vector<DeviceInfo> out;
    const auto kinds = kind == BackendKind::Auto ? defaultBackendOrder() : std::vector<BackendKind>{kind};
    for (auto k : kinds) {
        auto b = factory_(k);
        if (!b)
            continue;
        auto list = b->listDevices();
        out.insert(out.end(), list.begin(), list.end());
    }
    return out;
}

bool AudioDeviceManager::tryBackend(BackendKind kind, const AudioConfig& wanted, std::string& why)
{
    auto b = factory_(kind);
    if (!b) {
        why += std::string(toString(kind)) + ": not built in. ";
        return false;
    }
    AudioConfig cfg = wanted;
    cfg.backend = kind;
    if (!b->open(cfg)) {
        why += b->lastError() + ". ";
        return false;
    }
    if (!b->start(*callback_)) {
        why += b->lastError() + ". ";
        b->close();
        return false;
    }
    backend_ = std::move(b);
    return true;
}

bool AudioDeviceManager::openLocked(const AudioConfig& wanted, std::string& why)
{
    if (wanted.backend != BackendKind::Auto)
        return tryBackend(wanted.backend, wanted, why);

    // Auto: device IDs belong to one backend, so Auto always uses each backend's default device.
    AudioConfig cfg = wanted;
    cfg.outputDevice.clear();
    cfg.inputDevice.clear();
    for (auto k : defaultBackendOrder())
        if (tryBackend(k, cfg, why))
            return true;
    return false;
}

bool AudioDeviceManager::open(const AudioConfig& wanted, AudioIoCallback& callback)
{
    close();
    std::vector<Event> events;
    bool ok = false;
    {
        std::lock_guard lock(mutex_);
        callback_ = &callback;
        wanted_ = wanted;
        lost_ = false;
        error_.clear();
        ok = openLocked(wanted, error_);
        if (ok) {
            deviceKind_ = backend_->kind();
            scanner_ = factory_(deviceKind_);
            lastDevices_ = scanner_ ? scanner_->listDevices() : std::vector<DeviceInfo>{};
            const auto first = wanted.backend == BackendKind::Auto ? defaultBackendOrder().front() : wanted.backend;
            if (backend_->kind() != first)
                events.push_back({Event::Type::FellBack, "using " + std::string(toString(backend_->kind())) +
                                                             " (" + error_ + ")"});
        }
    }
    emit(events);
    return ok;
}

void AudioDeviceManager::close()
{
    std::lock_guard lock(mutex_);
    if (backend_) {
        backend_->stop();
        backend_->close();
        backend_.reset();
    }
    scanner_.reset();
    lost_ = false;
}

bool AudioDeviceManager::running() const
{
    std::lock_guard lock(mutex_);
    return backend_ && backend_->state() == BackendState::Running;
}

BackendKind AudioDeviceManager::activeBackend() const
{
    std::lock_guard lock(mutex_);
    return backend_ ? backend_->kind() : BackendKind::Auto;
}

AudioConfig AudioDeviceManager::wantedConfig() const
{
    std::lock_guard lock(mutex_);
    return wanted_;
}

AudioConfig AudioDeviceManager::actualConfig() const
{
    std::lock_guard lock(mutex_);
    return backend_ ? backend_->actualConfig() : AudioConfig{};
}

LatencyInfo AudioDeviceManager::latency() const
{
    std::lock_guard lock(mutex_);
    return backend_ ? backend_->latency() : LatencyInfo{};
}

std::uint64_t AudioDeviceManager::xruns() const
{
    std::lock_guard lock(mutex_);
    return backend_ ? backend_->xruns() : 0;
}

bool AudioDeviceManager::realtime() const
{
    std::lock_guard lock(mutex_);
    return backend_ && backend_->realtime();
}

std::string AudioDeviceManager::lastError() const
{
    std::lock_guard lock(mutex_);
    return error_;
}

bool AudioDeviceManager::waitingForDevice() const
{
    std::lock_guard lock(mutex_);
    return lost_;
}

void AudioDeviceManager::setListener(Listener listener)
{
    std::lock_guard lock(listenerMutex_);
    listener_ = std::move(listener);
}

void AudioDeviceManager::setAutoReconnect(bool on)
{
    std::lock_guard lock(mutex_);
    autoReconnect_ = on;
}

void AudioDeviceManager::emit(const std::vector<Event>& events)
{
    if (events.empty())
        return;
    std::lock_guard lock(listenerMutex_);
    if (listener_)
        for (const auto& e : events)
            listener_(e);
}

bool AudioDeviceManager::containsDevice(const std::vector<DeviceInfo>& list, const std::string& id)
{
    return std::any_of(list.begin(), list.end(), [&](const DeviceInfo& d) { return d.id == id; });
}

void AudioDeviceManager::fallBackToDummyLocked()
{
    if (backend_) {
        backend_->stop();
        backend_->close();
        backend_.reset();
    }
    lost_ = true;
    // Keep the transport and the UI meters alive on a silent clock until the card is back.
    std::string why;
    if (callback_)
        tryBackend(BackendKind::Dummy, wanted_, why);
}

void AudioDeviceManager::pollLocked(std::vector<Event>& events)
{
    if (!callback_)
        return;

    // 1. The backend noticed the loss itself (ALSA -ENODEV, JACK shutdown, PipeWire error).
    if (!lost_ && backend_ && backend_->state() == BackendState::DeviceLost) {
        const auto what = backend_->actualConfig().outputDevice;
        fallBackToDummyLocked();
        events.push_back({Event::Type::DeviceLost, std::string(toString(deviceKind_)) + " device " + what + " was lost"});
    }

    // 2. Hotplug scan of the backend we want to run on.
    if (!scanner_ || deviceKind_ == BackendKind::Dummy)
        return;
    auto list = scanner_->listDevices();
    if (list != lastDevices_) {
        std::string msg;
        for (const auto& d : list)
            if (!containsDevice(lastDevices_, d.id))
                msg += "+ " + d.name + " (" + d.id + ")\n";
        for (const auto& d : lastDevices_)
            if (!containsDevice(list, d.id))
                msg += "- " + d.name + " (" + d.id + ")\n";
        lastDevices_ = list;
        events.push_back({Event::Type::DevicesChanged, msg});
    }

    const std::string& wantedId = wanted_.backend == BackendKind::Auto ? std::string() : wanted_.outputDevice;
    const bool present = wantedId.empty() ? !list.empty() : containsDevice(list, wantedId);

    // 3. The device vanished but the backend did not say so (PipeWire just pauses the stream).
    if (!lost_ && !present) {
        fallBackToDummyLocked();
        events.push_back({Event::Type::DeviceLost, "device " + (wantedId.empty() ? std::string("default") : wantedId) +
                                                       " disappeared"});
        return;
    }

    // 4. It came back: reopen with the settings the user asked for.
    if (lost_ && autoReconnect_ && present) {
        if (backend_) {
            backend_->stop();
            backend_->close();
            backend_.reset();
        }
        std::string why;
        AudioConfig cfg = wanted_;
        cfg.backend = deviceKind_;
        if (wanted_.backend == BackendKind::Auto) {
            cfg.outputDevice.clear();
            cfg.inputDevice.clear();
        }
        if (tryBackend(deviceKind_, cfg, why)) {
            lost_ = false;
            events.push_back({Event::Type::Reconnected, std::string(toString(deviceKind_)) + " is back"});
        } else {
            error_ = why;
            tryBackend(BackendKind::Dummy, wanted_, why);
        }
    }
}

void AudioDeviceManager::poll()
{
    std::vector<Event> events;
    {
        std::lock_guard lock(mutex_);
        pollLocked(events);
    }
    emit(events);
}

void AudioDeviceManager::startWatching(std::chrono::milliseconds interval)
{
    stopWatching();
    watcher_ = std::jthread([this, interval](std::stop_token st) {
        while (!st.stop_requested()) {
            poll();
            // Sleep in small steps so stopWatching() returns quickly.
            for (auto slept = std::chrono::milliseconds(0); slept < interval && !st.stop_requested();
                 slept += std::chrono::milliseconds(20))
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });
}

void AudioDeviceManager::stopWatching()
{
    if (watcher_.joinable()) {
        watcher_.request_stop();
        watcher_.join();
    }
}

} // namespace freestudio::io
