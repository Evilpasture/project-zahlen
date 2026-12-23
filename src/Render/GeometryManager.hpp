// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/DrawCommands.hpp"
#include "Render/GenerationalPool.hpp"
#include "Render/Mesh.hpp"
#include "Vulkan/Rendering.hpp"
#include "Vulkan/Core/FrameStorage.hpp"
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Core/Error.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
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
        Vk::CommandRing<Vk::QueueTags::Transfer, 8>& transferCmdRing,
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

    [[nodiscard]] auto RetainBuffer(BufferID handle) noexcept -> bool;
    // Decrements NativeMesh::refCount; destroys and returns true only at 0.
    bool               Destroy(BufferID handle);

    [[nodiscard]] auto Resolve(BufferID handle) const noexcept -> NativeMesh* {
        return _buffers.Resolve(handle);
    }

    void RegisterMaterial(MaterialID id, Material material) {
        if (auto existing = _materials.Find(id)) {
            existing->material = material;
            return;
        }
        _materials.Insert(id, MaterialEntry {.material = material, .refCount = 1});
    }
    [[nodiscard]] auto RetainMaterial(MaterialID id) noexcept -> bool {
        if (auto existing = _materials.Find(id)) {
            ++existing->refCount;
            return true;
        }
        return false;
    }
    // Decrements refCount; erases and returns the removed Material only at 0.
    [[nodiscard]] auto UnregisterMaterial(MaterialID id) -> std::optional<Material> {
        auto existing = _materials.Find(id);
        if (!existing) {
            return std::nullopt;
        }
        if (existing->refCount > 1) {
            --existing->refCount;
            return std::nullopt;
        }
        const Material removed = existing->material;
        _materials.Erase(id);
        return removed;
    }

    [[nodiscard]] auto FindMaterial(MaterialID id) const noexcept -> ZHLN::Optional<const Material&> {
        if (const auto existing = _materials.Find(id)) {
            return existing->material;
        }
        return std::nullopt;
    }

    [[nodiscard]] auto ReferencesPipeline(PipelineID pipeline, MaterialID ignoreKey = MaterialID {}) const noexcept -> bool {
        if (pipeline == PipelineID {}) {
            return false;
        }
        bool referenced = false;
        _materials.ForEach([&](const MaterialID& key, const MaterialEntry& entry) {
            if (key != ignoreKey && (entry.material.pipeline == pipeline || entry.material.prePassPipeline == pipeline)) {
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
        Vk::Buffer   buffer;
        size_t       offset = 0;
    };

    // A queued copy is named by ID only, and resolved when it is recorded: the
    // caller may have destroyed the buffer between queueing and recording, and
    // that resolution is what makes the copy safe. Renderer-owned buffers never
    // queue copies at all -- the ones the CPU refills are mapped, and the ones it
    // fills once are written through the upload ring at creation.
    struct PendingBufferCopy {
        VkBuffer     srcBuffer = VK_NULL_HANDLE;
        BufferID     dstID {};
        VkDeviceSize srcOffset = 0;
        VkDeviceSize size      = 0;
    };

    [[nodiscard]] auto Adopt(Vk::Buffer buffer, uint32_t vertexCount) -> BufferID;

    [[nodiscard]] auto AllocateGpuBuffer(size_t size, Vk::BufferUsage usage) -> std::expected<Vk::Buffer, ErrorCode>;
    [[nodiscard]] auto UploadBuffer(const BufferSource& source, Vk::BufferUsage usage) -> std::expected<Vk::Buffer, ErrorCode>;
    [[nodiscard]] auto AllocateSkinnedScratch(uint32_t vertexCount) -> std::expected<Vk::Buffer, ErrorCode>;
    [[nodiscard]] auto AdoptAt(BufferID handle, Vk::Buffer buffer, uint32_t vertexCount) -> bool;
    void               Retire(NativeMesh& mesh) noexcept;

    Vk::Context&                                 _ctx;
    Vk::Allocator&                               _allocator;
    Vk::StagingRingBuffer&                       _transferRing;
    Vk::CommandRing<Vk::QueueTags::Transfer, 8>& _transferCmdRing;
    Vk::DeletionQueue&                           _deletionQueue;

    GenerationalPool<NativeMesh, 16384, BufferID> _buffers;

    // Materials are keyed because appearance is a value a device deduplicates;
    // geometry is not, because buffers are the caller's. Both carry self-owned
    // slot refCounts so Rank-2 entities and Rank-1 blueprints can share handles
    // safely in any teardown order.
    struct MaterialEntry {
        Material material {};
        uint32_t refCount = 1;
    };
    ZHLN::HashMap<MaterialID, MaterialEntry> _materials;

    std::array<UploadSlot, kUploadRingSize> _uploadSlots {};
    uint32_t                                _currentUploadSlot = 0;
    std::vector<PendingBufferCopy>          _pendingCopies;
};

} // namespace ZHLN::Renderer
