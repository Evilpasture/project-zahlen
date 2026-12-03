// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "vulkan/memory/GeometryView.hpp"
#include <core/ErrorCode.hpp>
#include <cstdint>
#include "vulkan/core/Handles.hpp"
#include "vulkan/memory/BufferSlice.hpp"

namespace ZHLN::Vk {

// Creating an acceleration structure is this domain's one fallible call,
// and it happens at setup: nobody asks whether the device was lost.
enum class RaytracingError : uint8_t {
    AccelerationStructureCreationFailed ZHLN_ANNOTATION(ZHLN::Description<"Acceleration structure creation failed"> {}) = 1,
};

enum class AccelerationStructureType : uint8_t {
    TopLevel,
    BottomLevel,
};

struct AccelerationStructureSizes {
    VkDeviceSize acceleration_structure_size = 0;
    VkDeviceSize build_scratch_size = 0;
    VkDeviceSize update_scratch_size = 0;
};

struct TlasGeometryDesc {
    VkDeviceAddress instance_data = 0;
};

[[nodiscard]] auto GetBLASSizes(VkDevice device, const GeometryView& geometry) noexcept -> AccelerationStructureSizes;
[[nodiscard]] auto GetTLASSizes(VkDevice device, uint32_t instanceCount) noexcept -> AccelerationStructureSizes;

[[nodiscard]] auto CreateAccelerationStructure(
    VkDevice device,
    VkBuffer buffer,
    VkDeviceSize size,
    AccelerationStructureType type
) noexcept -> std::expected<AccelerationStructure, ErrorCode>;
[[nodiscard]] auto GetAccelerationStructureAddress(VkDevice device, VkAccelerationStructureKHR accelerationStructure) noexcept
    -> VkDeviceAddress;

void BuildBLAS(
    VkCommandBuffer cmd,
    const GeometryView& geometry,
    VkAccelerationStructureKHR destination,
    BufferSlice scratch
) noexcept;
void BuildTLAS(
    VkCommandBuffer cmd,
    const TlasGeometryDesc& desc,
    VkAccelerationStructureKHR destination,
    BufferSlice scratch,
    uint32_t instanceCount
) noexcept;

} // namespace ZHLN::Vk
