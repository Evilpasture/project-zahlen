// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Core/FrameStorage.hpp"
#include "Vulkan/Memory/BufferSpan.hpp"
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
    PerFrame<Vk::BufferSpan<LineVertex>> lineVbos;
    // The debug triangle source: persistent, mapped, and shaped like the line
    // buffer next to it rather than like scene geometry. It has no BufferID,
    // because the renderer owns it -- it is written here every frame and read
    // back by the draw that names its address.
    PerFrame<Vk::BufferSpan<void>> debugVertexBuffers;
    // Every one of these holds exactly one kind of element, so each says which.
    // Done: what a pass sees is a buffer it can index, count, map and address as
    // that element, with no byte arithmetic between the pass and its data.
    PerFrame<Vk::BufferSpan<ClusterVolume>>         clusterGridBuffers;
    PerFrame<Vk::BufferSpan<uint32_t>>              lightIndexListBuffers;
    PerFrame<Vk::BufferSpan<uint32_t>>              globalCounterBuffers;
    PerFrame<Vk::BufferSpan<FrameUniforms>>         frameUniformBuffers;
    PerFrame<Vk::BufferSpan<Light>>                 lightStorageBuffers;
    PerFrame<Vk::BufferSpan<ShadowTile>>            shadowTileBuffers;
    PerFrame<Vk::BufferSpan<InstanceData>>          instanceDataBuffers;
    PerFrame<Vk::BufferSpan<VkDrawIndirectCommand>> indirectCommandsBuffers;
    PerFrame<Vk::BufferSpan<VkDrawIndirectCommand>> indirectCommandsBuffersPass2;
    PerFrame<Vk::BufferSpan<uint32_t>>              secondPassCandidatesBuffers;
    PerFrame<Vk::BufferSpan<uint32_t>>              secondPassCountBuffers;

    // Three-slot ring: while GPU frame N-1 reads slots {prev(N-1), curr(N-1)},
    // CPU frame N writes the third slot without clobbering either.
    std::array<Vk::BufferSpan<Mat4x4>, kJointBufferRingSize> jointBuffers;

  private:
    // The ring cursors are FrameResources' own bookkeeping: they move only in
    // AdvanceJointRing, and the one retirement sweep that needs the current
    // slot asks through ClearRetiringForCurrentSlot instead of reading them.
    uint32_t _currentJointSlot  = 0;
    uint32_t _previousJointSlot = kJointBufferRingSize - 1;

  public:
    PerFrame<Vk::AccelerationStructure>                 tlas;

    [[nodiscard]] auto CurrentJointBuffer() noexcept -> Vk::BufferSpan<Mat4x4>& {
        return jointBuffers[_currentJointSlot];
    }
    [[nodiscard]] auto CurrentJointBuffer() const noexcept -> const Vk::BufferSpan<Mat4x4>& {
        return jointBuffers[_currentJointSlot];
    }
    [[nodiscard]] auto PreviousJointBuffer() const noexcept -> const Vk::BufferSpan<Mat4x4>& {
        return jointBuffers[_previousJointSlot];
    }
    void AdvanceJointRing() noexcept {
        _previousJointSlot = _currentJointSlot;
        _currentJointSlot  = (_currentJointSlot + 1) % kJointBufferRingSize;
    }

    // Reset every retiring range staged for the slot this frame writes, in
    // the caller's mapped words. The slot index is the ring's business; the
    // caller only supplies the allocator and the clear.
    template <typename ClearFn>
    void ClearRetiringForCurrentSlot(JointRangeAllocator& allocator, ClearFn&& clearRange) noexcept {
        allocator.ClearRetiringForSlot(_currentJointSlot, kJointBufferRingSize, std::forward<ClearFn>(clearRange));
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
            tlas(resources.tlas[index]), tlasAddresses(resources.tlasAddresses[index]), currentJoint(resources.jointBuffers[resources._currentJointSlot]), previousJoint(resources.jointBuffers[resources._previousJointSlot]) {
        }

        Vk::BufferSpan<LineVertex>&             lineVbos;
        Vk::BufferSpan<void>&                              debugVertexBuffers;
        Vk::BufferSpan<ClusterVolume>&          clusterGridBuffers;
        Vk::BufferSpan<uint32_t>&               lightIndexListBuffers;
        Vk::BufferSpan<uint32_t>&               globalCounterBuffers;
        Vk::BufferSpan<FrameUniforms>&          frameUniformBuffers;
        Vk::BufferSpan<Light>&                  lightStorageBuffers;
        Vk::BufferSpan<ShadowTile>&             shadowTileBuffers;
        Vk::BufferSpan<InstanceData>&           instanceDataBuffers;
        Vk::BufferSpan<VkDrawIndirectCommand>&  indirectCommandsBuffers;
        Vk::BufferSpan<VkDrawIndirectCommand>&  indirectCommandsBuffersPass2;
        Vk::BufferSpan<uint32_t>&               secondPassCandidatesBuffers;
        Vk::BufferSpan<uint32_t>&               secondPassCountBuffers;
        Vk::AccelerationStructure&          tlas;
        Vk::DeviceAddress<>&                tlasAddresses;
        Vk::BufferSpan<Mat4x4>&                 currentJoint;
        Vk::BufferSpan<Mat4x4>&                 previousJoint;
    };

    PerFrame<Vk::DeviceAddress<>>                            tlasAddresses;
    PerFrame<Vk::BufferSpan<void>>                                          tlasBuffer;
    PerFrame<Vk::BufferSpan<void>>                                          tlasScratchBuffer;
    PerFrame<Vk::BufferSpan<VkAccelerationStructureInstanceKHR>> tlasInstanceBuffers;

    // The BufferSpan fields own nothing: their pages belong to the Device's
    // frame arenas and are destroyed once, there, in Device::Release. What
    // still owns a handle here is the per-slot TLAS handles.
    void Destroy(Vk::Allocator& allocator) noexcept {
        (void)allocator;
        for (auto& accel: tlas) {
            accel = Vk::AccelerationStructure {};
        }
        for (auto& address: tlasAddresses) {
            address = nullptr;
        }
    }
};

} // namespace ZHLN::Renderer
