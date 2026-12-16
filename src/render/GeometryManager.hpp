// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "render/DrawCommands.hpp"
#include "render/GenerationalPool.hpp"
#include "render/Mesh.hpp"
#include "vulkan/Rendering.hpp"
#include "vulkan/core/FrameStorage.hpp"
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <core/Error.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace ZHLN::Renderer {

class GeometryManager {
  public:
    GeometryManager(
        Vk::Context&                                 ctx,
        Vk::Allocator&                               allocator,
        Vk::StagingRingBuffer&                       transferRingBuffer,
        Vk::CommandRing<Vk::QueueType::Transfer, 8>& transferCmdRing,
        Vk::DeletionQueue&                           deletionQueue
    ) noexcept: _ctx(ctx), _allocator(allocator), _transferRing(transferRingBuffer), _transferCmdRing(transferCmdRing), _deletionQueue(deletionQueue) {
    }
    ~GeometryManager() {
        RetireAll();
    }

    GeometryManager(const GeometryManager&)                        = delete;
    auto operator=(const GeometryManager&) -> GeometryManager&     = delete;
    GeometryManager(GeometryManager&&) noexcept                    = delete;
    auto operator=(GeometryManager&&) noexcept -> GeometryManager& = delete;

    struct BufferSource {
        std::span<const std::byte> bytes          = {};
        size_t                     allocationSize = 0;
        uint32_t                   stride         = 1;

        [[nodiscard]] auto TotalSize() const noexcept -> size_t {
            return bytes.empty() ? allocationSize : bytes.size();
        }

        [[nodiscard]] auto ElementCount() const noexcept -> uint32_t {
            return (bytes.empty() || stride == 0) ? 0U : static_cast<uint32_t>(bytes.size() / stride);
        }
    };

    [[nodiscard]] auto CreateBuffer(const BufferSource& source, Vk::BufferUsage usage) -> std::expected<BufferID, ErrorCode>;
    [[nodiscard]] auto CreateBufferAt(BufferID handle, const BufferSource& source, Vk::BufferUsage usage) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto CreateUninitializedBuffer(size_t allocationSize, Vk::BufferUsage usage, uint32_t elementCount = 0)
        -> std::expected<BufferID, ErrorCode>;

    [[nodiscard]] auto Adopt(Vk::Buffer buffer, uint32_t vertexCount, Vk::DeviceAddress<> address) -> BufferID;

    [[nodiscard]] static constexpr auto BufferCapacity() noexcept -> size_t {
        return decltype(_buffers)::Capacity();
    }
    [[nodiscard]] static constexpr auto BufferSlotIndex(BufferID handle) noexcept -> uint32_t {
        return decltype(_buffers)::SlotIndex(handle);
    }
    template <typename Predicate>
    [[nodiscard]] auto RelocateBufferIf(BufferID handle, Predicate&& slotReserved) -> BufferID {
        return _buffers.RelocateIf(handle, std::forward<Predicate>(slotReserved));
    }
    void RebuildBufferFreeList() {
        _buffers.RebuildFreeList();
    }

    [[nodiscard]] auto Update(BufferID handle, const void* data, size_t size) noexcept -> std::expected<void, ErrorCode>;

    void RecordPendingUpdates(VkCommandBuffer cmd) noexcept;
    void AdvanceUploadFrame() noexcept;
    void DiscardPendingUpdates() noexcept;
    [[nodiscard]] auto HasPendingUpdates() const noexcept -> bool {
        return !_pendingCopies.empty();
    }

    void Destroy(BufferID handle);

    [[nodiscard]] auto Resolve(BufferID handle) const noexcept -> NativeMesh* {
        return _buffers.Resolve(handle);
    }

    void RegisterMaterial(MaterialID id, Material material) {
        _materials.Insert(id, material);
    }
    void UnregisterMaterial(MaterialID id) {
        _materials.Erase(id);
    }

    [[nodiscard]] auto FindMaterial(MaterialID id) const noexcept -> ZHLN::Optional<const Material&> {
        return _materials.Find(id);
    }

    [[nodiscard]] auto ReferencesPipeline(PipelineID pipeline, MaterialID ignoreKey = MaterialID {}) const noexcept -> bool {
        if (pipeline == PipelineID {}) {
            return false;
        }
        bool referenced = false;
        _materials.ForEach([&](const MaterialID& key, const Material& mat) {
            if (key != ignoreKey && (mat.pipeline == pipeline || mat.prePassPipeline == pipeline)) {
                referenced = true;
            }
        });
        return referenced;
    }

    void ClearMaterials() noexcept {
        _materials.Clear();
    }

    [[nodiscard]] auto CreateSkinnedScratchBuffer(uint32_t vertexCount) -> BufferID;
    [[nodiscard]] auto CreateSkinnedScratchBufferAt(BufferID handle, uint32_t vertexCount) -> std::expected<void, ErrorCode>;

    void RetireAll() noexcept;

  private:
    static constexpr uint32_t kUploadRingSize = Vk::kFramesInFlight + 1;

    struct UploadSlot {
        Vk::Buffer buffer;
        size_t     offset = 0;
    };

    struct PendingBufferCopy {
        VkBuffer     srcBuffer = VK_NULL_HANDLE;
        BufferID dstID {};
        VkDeviceSize srcOffset = 0;
        VkDeviceSize size      = 0;
    };

    [[nodiscard]] auto AllocateGpuBuffer(size_t size, Vk::BufferUsage usage) -> std::expected<Vk::Buffer, ErrorCode>;
    [[nodiscard]] auto UploadBuffer(const BufferSource& source, Vk::BufferUsage usage)
        -> std::expected<std::pair<Vk::Buffer, Vk::DeviceAddress<>>, ErrorCode>;
    [[nodiscard]] auto AllocateSkinnedScratch(uint32_t vertexCount) -> std::expected<Vk::Buffer, ErrorCode>;
    [[nodiscard]] auto AdoptAt(BufferID handle, Vk::Buffer buffer, uint32_t vertexCount, Vk::DeviceAddress<> address) -> bool;
    void               Retire(NativeMesh& mesh) noexcept;

    Vk::Context&                                 _ctx;
    Vk::Allocator&                               _allocator;
    Vk::StagingRingBuffer&                       _transferRing;
    Vk::CommandRing<Vk::QueueType::Transfer, 8>& _transferCmdRing;
    Vk::DeletionQueue&                           _deletionQueue;

    GenerationalPool<NativeMesh, 16384, BufferID> _buffers;

    // Materials are keyed because appearance is a value a device deduplicates;
    // geometry is not, because buffers are the caller's. That asymmetry is the
    // whole of r29.
    ZHLN::HashMap<MaterialID, Material> _materials;

    std::array<UploadSlot, kUploadRingSize> _uploadSlots {};
    uint32_t                                _currentUploadSlot = 0;
    std::vector<PendingBufferCopy>          _pendingCopies;
};

} // namespace ZHLN::Renderer
