#include "freestudio/rig/Device.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace freestudio::rig {

std::string_view toString(DeviceKind kind) noexcept
{
    switch (kind) {
    case DeviceKind::Pedal: return "pedal";
    case DeviceKind::AmpHead: return "amp";
    case DeviceKind::Cabinet: return "cab";
    }
    return "unknown";
}

namespace {
std::string_view shortId(std::string_view id)
{
    // "rig.pedal.verdant-drive" -> "pedal.verdant-drive"
    constexpr std::string_view prefix = "rig.";
    return id.starts_with(prefix) ? id.substr(prefix.size()) : id;
}
} // namespace

std::string DeviceInfo::artworkPath() const { return "rig/" + std::string(shortId(id)) + ".svg"; }
std::string DeviceInfo::layoutPath() const { return "rig/" + std::string(shortId(id)) + ".layout.json"; }

std::optional<std::size_t> DeviceInfo::paramIndex(std::string_view paramId) const noexcept
{
    for (std::size_t i = 0; i < params.size(); ++i)
        if (params[i].id == paramId)
            return i;
    return std::nullopt;
}

Device::Device(const DeviceInfo& info) : info_(info)
{
    assert(info.params.size() <= kMaxParams);
    resetParamsToDefault();
}

void Device::resetParamsToDefault() noexcept
{
    for (std::size_t i = 0; i < info_.params.size(); ++i)
        values_[i].store(info_.params[i].defaultValue, std::memory_order_relaxed);
}

void Device::setParam(std::size_t index, float value) noexcept
{
    if (index >= info_.params.size() || !std::isfinite(value))
        return;
    const auto& pi = info_.params[index];
    value = std::clamp(value, pi.min, pi.max);
    if (pi.toggle)
        value = value >= 0.5f * (pi.min + pi.max) ? pi.max : pi.min;
    values_[index].store(value, std::memory_order_relaxed);
}

bool Device::setParam(std::string_view id, float value) noexcept
{
    if (auto i = info_.paramIndex(id)) {
        setParam(*i, value);
        return true;
    }
    return false;
}

float Device::param(std::size_t index) const noexcept
{
    return index < info_.params.size() ? values_[index].load(std::memory_order_relaxed) : 0.0f;
}

std::optional<float> Device::param(std::string_view id) const noexcept
{
    if (auto i = info_.paramIndex(id))
        return param(*i);
    return std::nullopt;
}

} // namespace freestudio::rig
