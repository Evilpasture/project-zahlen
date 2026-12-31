// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Memory/GeometryView.hpp"
#include <Core/ErrorCode.hpp>
#include <cstdint>
#include "Vulkan/Core/Handles.hpp"
#include "Vulkan/Memory/BufferSlice.hpp"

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
    AccelerationStructureType type,
    VkDeviceSize offset = 0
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
