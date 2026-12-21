#pragma once

#include "freestudio/rig/Device.hpp"

#include <memory>
#include <span>
#include <string_view>

namespace freestudio::rig {

/// Every built-in pedal, amp head and cabinet, in display order.
std::span<const DeviceInfo* const> catalog();

/// Looks up a model by id ("rig.amp.obsidian-ht"). Returns nullptr when unknown.
const DeviceInfo* findDevice(std::string_view id) noexcept;

/// Creates a fresh instance with default settings, or nullptr for an unknown id.
std::unique_ptr<Device> createDevice(std::string_view id);

// Factories, one per source file, used by the catalog.
namespace detail {
std::span<const DeviceInfo* const> pedalInfos();
std::span<const DeviceInfo* const> ampInfos();
std::span<const DeviceInfo* const> cabInfos();
std::unique_ptr<Device> createPedal(const DeviceInfo& info);
std::unique_ptr<Device> createAmp(const DeviceInfo& info);
std::unique_ptr<Device> createCab(const DeviceInfo& info);
} // namespace detail

} // namespace freestudio::rig
