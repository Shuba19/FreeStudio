#include "freestudio/rig/Catalog.hpp"

#include <vector>

namespace freestudio::rig {

std::span<const DeviceInfo* const> catalog()
{
    static const std::vector<const DeviceInfo*> all = [] {
        std::vector<const DeviceInfo*> v;
        for (auto group : {detail::pedalInfos(), detail::ampInfos(), detail::cabInfos()})
            v.insert(v.end(), group.begin(), group.end());
        return v;
    }();
    return all;
}

const DeviceInfo* findDevice(std::string_view id) noexcept
{
    for (const auto* info : catalog())
        if (info->id == id)
            return info;
    return nullptr;
}

std::unique_ptr<Device> createDevice(std::string_view id)
{
    const auto* info = findDevice(id);
    if (!info)
        return nullptr;
    switch (info->kind) {
    case DeviceKind::Pedal: return detail::createPedal(*info);
    case DeviceKind::AmpHead: return detail::createAmp(*info);
    case DeviceKind::Cabinet: return detail::createCab(*info);
    }
    return nullptr;
}

} // namespace freestudio::rig
