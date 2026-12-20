// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Core/FrameStorage.hpp"
#include "Render/GPULayout.hpp"
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Render/JointRangeAllocator.hpp>
#include <cstdint>

namespace ZHLN::Renderer {

struct FrameResources {
    static constexpr uint32_t kJointBufferRingSize = Vk::kFramesInFlight + 1;
    // Renderer-owned GPU joint palette capacity (joints, all ring slots).
    static constexpr uint32_t kJointPaletteCapacity = kDefaultJointPaletteCapacity;

    // The line and debug vertex streams are typed where the type is known: a buffer
    // carries its own device address and its element count, so neither is kept
    // beside it here. The debug stream is Vk::Buffer on purpose -- positions and
    // surfaces share one allocation.
    PerFrame<Vk::TypedBuffer<LineVertex>> lineVbos;
    // The debug triangle source: persistent, mapped, and shaped like the line
    // buffer next to it rather than like scene geometry. It has no BufferID,
    // because the renderer owns it -- it is written here every frame and read
    // back by the draw that names its address.
    PerFrame<Vk::Buffer> debugVertexBuffers;
    // Every one of these holds exactly one kind of element, so each says which.
    // Done: what a pass sees is a buffer it can index, count, map and address as
    // that element, with no byte arithmetic between the pass and its data.
    PerFrame<Vk::TypedBuffer<ClusterVolume>>         clusterGridBuffers;
    PerFrame<Vk::TypedBuffer<uint32_t>>              lightIndexListBuffers;
    PerFrame<Vk::TypedBuffer<uint32_t>>              globalCounterBuffers;
    PerFrame<Vk::TypedBuffer<FrameUniforms>>         frameUniformBuffers;
    PerFrame<Vk::TypedBuffer<Light>>                 lightStorageBuffers;
    PerFrame<Vk::TypedBuffer<ShadowTile>>            shadowTileBuffers;
    PerFrame<Vk::TypedBuffer<InstanceData>>          instanceDataBuffers;
    PerFrame<Vk::TypedBuffer<VkDrawIndirectCommand>> indirectCommandsBuffers;
    PerFrame<Vk::TypedBuffer<VkDrawIndirectCommand>> indirectCommandsBuffersPass2;
    PerFrame<Vk::TypedBuffer<uint32_t>>              secondPassCandidatesBuffers;
    PerFrame<Vk::TypedBuffer<uint32_t>>              secondPassCountBuffers;

    // Three-slot ring: while GPU frame N-1 reads slots {prev(N-1), curr(N-1)},
    // CPU frame N writes the third slot without clobbering either.
    std::array<Vk::TypedBuffer<Mat4x4>, kJointBufferRingSize> jointBuffers;
    uint32_t                                            currentJointSlot  = 0;
    uint32_t                                            previousJointSlot = kJointBufferRingSize - 1;
    PerFrame<Vk::AccelerationStructure>                 tlas;

    [[nodiscard]] auto CurrentJointBuffer() noexcept -> Vk::TypedBuffer<Mat4x4>& {
        return jointBuffers[currentJointSlot];
    }
    [[nodiscard]] auto CurrentJointBuffer() const noexcept -> const Vk::TypedBuffer<Mat4x4>& {
        return jointBuffers[currentJointSlot];
    }
    [[nodiscard]] auto PreviousJointBuffer() const noexcept -> const Vk::TypedBuffer<Mat4x4>& {
        return jointBuffers[previousJointSlot];
    }
    void AdvanceJointRing() noexcept {
        previousJointSlot = currentJointSlot;
        currentJointSlot  = (currentJointSlot + 1) % kJointBufferRingSize;
    }

    // One frame's slice of every PerFrame<> above: the storage's own names,
    // bound to the slot this frame occupies. Built once when the frame begins,
    // so a pass asks for `frame.lightStorageBuffers` instead of walking into the
    // renderer, finding the frames-in-flight storage, and indexing it with a
    // slot number it had to fetch from presentation state first.
    //
    // Lives next to the storage, so a new per-frame buffer is a two-line change
    // in one place.
    //
    // The joint buffers are not PerFrame<>: they are a separate three-slot ring
    // with its own cursor (AdvanceJointRing, which stays on the renderer because
    // it is the renderer that advances between frames). The slice resolves the
    // two slots this frame reads and writes.
    struct Slice {
        Slice(FrameResources& resources, uint32_t index) noexcept:
            lineVbos(resources.lineVbos[index]), debugVertexBuffers(resources.debugVertexBuffers[index]),
            clusterGridBuffers(resources.clusterGridBuffers[index]),
            lightIndexListBuffers(resources.lightIndexListBuffers[index]), globalCounterBuffers(resources.globalCounterBuffers[index]),
            frameUniformBuffers(resources.frameUniformBuffers[index]), lightStorageBuffers(resources.lightStorageBuffers[index]),
            shadowTileBuffers(resources.shadowTileBuffers[index]), instanceDataBuffers(resources.instanceDataBuffers[index]),
            indirectCommandsBuffers(resources.indirectCommandsBuffers[index]), indirectCommandsBuffersPass2(resources.indirectCommandsBuffersPass2[index]),
            secondPassCandidatesBuffers(resources.secondPassCandidatesBuffers[index]), secondPassCountBuffers(resources.secondPassCountBuffers[index]),
            tlas(resources.tlas[index]), tlasAddresses(resources.tlasAddresses[index]), currentJoint(resources.jointBuffers[resources.currentJointSlot]), previousJoint(resources.jointBuffers[resources.previousJointSlot]) {
        }

        Vk::TypedBuffer<LineVertex>&             lineVbos;
        Vk::Buffer&                              debugVertexBuffers;
        Vk::TypedBuffer<ClusterVolume>&          clusterGridBuffers;
        Vk::TypedBuffer<uint32_t>&               lightIndexListBuffers;
        Vk::TypedBuffer<uint32_t>&               globalCounterBuffers;
        Vk::TypedBuffer<FrameUniforms>&          frameUniformBuffers;
        Vk::TypedBuffer<Light>&                  lightStorageBuffers;
        Vk::TypedBuffer<ShadowTile>&             shadowTileBuffers;
        Vk::TypedBuffer<InstanceData>&           instanceDataBuffers;
        Vk::TypedBuffer<VkDrawIndirectCommand>&  indirectCommandsBuffers;
        Vk::TypedBuffer<VkDrawIndirectCommand>&  indirectCommandsBuffersPass2;
        Vk::TypedBuffer<uint32_t>&               secondPassCandidatesBuffers;
        Vk::TypedBuffer<uint32_t>&               secondPassCountBuffers;
        Vk::AccelerationStructure&          tlas;
        Vk::DeviceAddress<>&                tlasAddresses;
        Vk::TypedBuffer<Mat4x4>&                 currentJoint;
        Vk::TypedBuffer<Mat4x4>&                 previousJoint;
    };

    PerFrame<Vk::DeviceAddress<>>                            tlasAddresses;
    PerFrame<Vk::Buffer>                                          tlasBuffer;
    PerFrame<Vk::Buffer>                                          tlasScratchBuffer;
    PerFrame<Vk::TypedBuffer<VkAccelerationStructureInstanceKHR>> tlasInstanceBuffers;

    void Destroy(Vk::Allocator& allocator) noexcept {
        for (auto& accel: tlas) {
            accel = Vk::AccelerationStructure {};
        }
        for (auto& address: tlasAddresses) {
            address = nullptr;
        }

        DestroyAll(
            allocator, lineVbos, debugVertexBuffers, clusterGridBuffers, lightIndexListBuffers, globalCounterBuffers, frameUniformBuffers, lightStorageBuffers,
            shadowTileBuffers, instanceDataBuffers, indirectCommandsBuffers, indirectCommandsBuffersPass2, secondPassCandidatesBuffers,
            secondPassCountBuffers, jointBuffers, tlasBuffer, tlasScratchBuffer, tlasInstanceBuffers
        );
    }

  private:
    template <typename Owned>
    static void DestroyOne(Vk::Allocator& allocator, Owned& perFrame) noexcept {
        for (auto& resource: perFrame) {
            allocator.DestroyBuffer(resource);
        }
    }

    template <typename... Owned>
    static void DestroyAll(Vk::Allocator& allocator, Owned&... owned) noexcept {
        (DestroyOne(allocator, owned), ...);
    }
};

} // namespace ZHLN::Renderer
