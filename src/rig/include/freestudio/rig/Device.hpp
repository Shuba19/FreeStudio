#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace freestudio::rig {

enum class DeviceKind : std::uint8_t { Pedal, AmpHead, Cabinet };

std::string_view toString(DeviceKind kind) noexcept;

/// Describes one control on a pedal or amp. Values are stored in natural units
/// (0..10 for amp-style knobs, ms, Hz, dB, %), so presets read like a real rig sheet.
struct ParamInfo {
    std::string_view id;     // stable key used in presets and artwork layouts, e.g. "drive"
    std::string_view name;   // label shown on the faceplate, e.g. "Drive"
    float min = 0.0f;
    float max = 10.0f;
    float defaultValue = 5.0f;
    std::string_view unit;   // "", "ms", "Hz", "dB", "%"
    bool toggle = false;     // two-position switch rather than a knob
};

/// Static, catalog-level description of a device model.
struct DeviceInfo {
    std::string_view id;          // "rig.pedal.verdant-drive"; stable forever, used in presets
    std::string_view name;        // "Verdant Drive"
    DeviceKind kind = DeviceKind::Pedal;
    std::string_view category;    // "overdrive", "delay", "high-gain amp", ...
    std::string_view inspiredBy;  // a generic description of the circuit family; never a trademark
    std::string_view description;
    std::span<const ParamInfo> params;

    /// Path of the default artwork, relative to the theme's art root: "rig/<short id>.svg".
    [[nodiscard]] std::string artworkPath() const;
    /// Path of the faceplate layout that places interactive controls on the artwork.
    [[nodiscard]] std::string layoutPath() const;
    [[nodiscard]] std::optional<std::size_t> paramIndex(std::string_view paramId) const noexcept;
};

/// A pedal, amp head or cabinet. Processing is stereo and in place.
///
/// Threading: setParam()/setBypassed() may be called from any thread (atomics).
/// prepare() runs on the UI thread while the device is not in a live chain.
/// process() runs on the audio thread and must not lock, allocate or do I/O.
class Device {
public:
    static constexpr std::size_t kMaxParams = 12;

    explicit Device(const DeviceInfo& info);
    virtual ~Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    [[nodiscard]] const DeviceInfo& info() const noexcept { return info_; }

    void setParam(std::size_t index, float value) noexcept;
    bool setParam(std::string_view id, float value) noexcept;
    [[nodiscard]] float param(std::size_t index) const noexcept;
    [[nodiscard]] std::optional<float> param(std::string_view id) const noexcept;
    void resetParamsToDefault() noexcept;

    void setBypassed(bool b) noexcept { bypassed_.store(b, std::memory_order_relaxed); }
    [[nodiscard]] bool bypassed() const noexcept { return bypassed_.load(std::memory_order_relaxed); }

    virtual void prepare(double sampleRate, std::uint32_t maxFrames) = 0;
    virtual void reset() noexcept {}
    virtual void process(std::span<float> left, std::span<float> right) noexcept = 0;

    /// Audio-thread state for click-free bypass, owned by the Pedalboard.
    float bypassMix = 0.0f; // 0 = fully active, 1 = fully bypassed

protected:
    /// Shorthand for the current value of parameter i, for use in process().
    [[nodiscard]] float p(std::size_t i) const noexcept { return values_[i].load(std::memory_order_relaxed); }

private:
    const DeviceInfo& info_;
    std::array<std::atomic<float>, kMaxParams> values_{};
    std::atomic<bool> bypassed_{false};
};

} // namespace freestudio::rig
