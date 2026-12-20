// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <Zahlen/Core/EnumFlags.hpp>
#include <cstdint>

// What this device turned out to be able to do, decided once while the logical
// device was being created and carried as one mask from then on.
//
// These are verdicts, not feature bits. Each one is a resolved answer that takes
// extensions, loaded entry points, device limits and engine policy together:
// DescriptorHeaps is five Volk entry points, MeshShaders adds the two draw entry
// points on top of the feature bit and the limit budget, RayTracing is three
// extensions re-checked against what was actually enabled. The raw
// VkPhysicalDevice*Features bits stay where they are, behind Context::HasFeature,
// because those are what the driver reported rather than what the engine decided.
//
// One mask rather than positional booleans: LogicalDevice used to take
// descriptorHeapEnabled, meshShaderEnabled, rayTracingEnabled as three adjacent
// bool arguments, which is a signature that a transposed argument survives.

namespace ZHLN::Vk {

enum class DeviceCaps : uint16_t {
    None                   = 0,
    DescriptorHeaps        = 1U << 0U,
    MeshShaders            = 1U << 1U,
    RayTracing             = 1U << 2U,
    SwapchainMutableFormat = 1U << 3U,
    FifoLatestReady        = 1U << 4U,
    PresentTiming          = 1U << 5U,
    PresentAtAbsoluteTime  = 1U << 6U,
    PresentId2             = 1U << 7U,
    AddressBindingReport   = 1U << 8U,
};

} // namespace ZHLN::Vk

namespace ZHLN {

template <>
inline constexpr bool EnableEnumFlags<Vk::DeviceCaps> = true;

} // namespace ZHLN
