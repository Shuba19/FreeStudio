#pragma once

#include "freestudio/plugins/PluginInstance.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace freestudio::plugins {

namespace sandbox {
struct SharedBlock;
}

/// Where a sandboxed plugin is in its life. The mixer shows a badge for anything but Running.
enum class SandboxState : std::uint8_t { NotStarted, Running, Crashed, Hung };

std::string_view toString(SandboxState s);

struct SandboxOptions {
    std::string helperPath;        // freestudio-plugin-host
    /// How long the audio thread waits for one block. Live use: a fraction of the buffer period.
    /// Offline render sets this high, since nothing has to keep up with a sound card.
    int blockTimeoutMs = 20;
    /// After this much time of back-to-back missed blocks, the plugin counts as hung and is killed.
    int hangTimeoutMs = 2000;
    int controlTimeoutMs = 10000;  // load, activate, state calls
};

/// A plugin running in its own freestudio-plugin-host process.
///
/// The DAW owns one of these per plugin slot. If the plugin crashes or hangs, process()
/// keeps returning (silence for instruments, dry signal for effects), state() changes, and
/// the UI can offer restart(), which starts a new process and restores the last saved state.
class SandboxedPlugin {
public:
    explicit SandboxedPlugin(SandboxOptions options);
    ~SandboxedPlugin();
    SandboxedPlugin(const SandboxedPlugin&) = delete;
    SandboxedPlugin& operator=(const SandboxedPlugin&) = delete;

    // ---- UI thread ----
    bool load(PluginFormat format, const std::string& id, const std::string& path, std::string& error);
    bool activate(double sampleRate, std::uint32_t maxFrames, std::string& error);
    [[nodiscard]] std::optional<PluginInfo> info() const;
    std::vector<ParamInfo> parameters(std::string& error);
    std::optional<double> parameterValue(std::uint32_t id);
    std::optional<std::string> saveState();
    bool loadState(const std::string& blob, std::string& error);
    /// Starts a fresh host process after a crash or hang and restores the last saved state.
    bool restart(std::string& error);
    [[nodiscard]] SandboxState state() const noexcept { return state_.load(); }
    [[nodiscard]] std::string failureReason() const;
    [[nodiscard]] int hostPid() const noexcept { return pid_; }

    /// Queues a parameter change for the next block. Real-time safe; drops changes if the
    /// queue is full (at most 256 per block).
    bool setParameter(std::uint32_t id, double value) noexcept;

    // ---- audio thread ----
    /// Real-time safe: no locks, no allocation. Waits at most blockTimeoutMs on the plugin.
    void process(const ProcessBlock& block) noexcept;

private:
    bool startHost(std::string& error);
    void stopHost();
    bool request(const std::string& line, std::string& reply, std::string& error);
    void watch(int pid);
    void markFailed(SandboxState s, std::string reason);
    void fallback(const ProcessBlock& block) noexcept;

    SandboxOptions options_;
    sandbox::SharedBlock* shared_ = nullptr;
    int shmFd_ = -1;
    int controlFd_ = -1;
    int pid_ = -1;
    std::thread watchdog_;

    std::atomic<SandboxState> state_{SandboxState::NotStarted};
    std::atomic<bool> hangRequested_{false};  // set by the audio thread, acted on by the watchdog
    std::atomic<bool> stopping_{false};
    std::atomic<bool> exited_{false};
    std::atomic<int> inProcess_{0};
    std::atomic<bool> isInstrument_{false};
    mutable std::mutex mutex_;  // serializes UI-side calls; never taken on the audio thread
    mutable std::mutex reasonMutex_;
    std::string failureReason_;
    std::string readBuffer_;

    // What restart() needs to rebuild the plugin.
    std::optional<PluginInfo> info_;
    PluginFormat format_ = PluginFormat::Clap;
    std::string id_, path_;
    double sampleRate_ = 0;
    std::uint32_t maxFrames_ = 0;
    std::optional<std::string> lastState_;

    // Audio thread only.
    std::uint64_t seq_ = 0;
    std::int64_t missedSinceNs_ = 0;

    // Lock-free parameter queue, UI -> audio thread.
    struct PendingParam {
        std::uint32_t id;
        double value;
    };
    static constexpr std::uint32_t kParamQueue = 256;
    PendingParam paramQueue_[kParamQueue]{};
    std::atomic<std::uint32_t> paramHead_{0}, paramTail_{0};
};

} // namespace freestudio::plugins
