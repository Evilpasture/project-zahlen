// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "render/DrawCommands.hpp"
#include "render/GenerationalPool.hpp"
#include "render/Mesh.hpp"
#include "vulkan/Rendering.hpp"
#include "vulkan/core/FrameStorage.hpp"
#include <Zahlen/Asset/AssetID.hpp>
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

    [[nodiscard]] auto CreateUninitializedBuffer(size_t allocationSize, Vk::BufferUsage usage, uint32_t elementCount = 0)
        -> std::expected<BufferID, ErrorCode>;

    [[nodiscard]] auto Adopt(Vk::Buffer buffer, uint32_t vertexCount, Vk::DeviceAddress<> address) -> BufferID;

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

    [[nodiscard]] auto AllocateMeshID(Mesh mesh) -> MeshID {
        static std::atomic<uint64_t> s_nextMeshId {1};
        const MeshID                 id {s_nextMeshId.fetch_add(1, std::memory_order_relaxed)};
        _meshPool.Insert(id, mesh);
        return id;
    }

    [[nodiscard]] auto ResolveMeshID(MeshID id) const noexcept -> ZHLN::Optional<const Mesh&> {
        return _meshPool.Find(id);
    }

    [[nodiscard]] auto ResolveMeshIDMut(MeshID id) noexcept -> ZHLN::Optional<Mesh&> {
        return _meshPool.Find(id);
    }

    [[nodiscard]] auto EraseMeshID(MeshID id) noexcept -> ZHLN::Optional<Mesh> {
        if (const auto found = _meshPool.Find(id)) {
            const Mesh copy = *found;
            _meshPool.Erase(id);
            return copy;
        }
        return {};
    }

    void SyncMeshAliases(MeshID id, const Mesh& updated) {
        _meshAliases.ForEach([&](const AssetID& assetId, const MeshID& boundId) {
            if (boundId == id) {
                _meshes.Insert(assetId, updated);
            }
        });
    }

    void RegisterMesh(AssetID id, Mesh mesh) {
        if (id == AssetID {}) {
            return;
        }
        if (const auto existing = _meshAliases.Find(id)) {
            _meshPool.Insert(*existing, mesh);
            _meshes.Insert(id, mesh);
            return;
        }
        const MeshID meshId = AllocateMeshID(mesh);
        _meshes.Insert(id, mesh);
        _meshAliases.Insert(id, meshId);
    }

    [[nodiscard]] auto RegisterMeshID(AssetID id, MeshID meshId) -> bool {
        if (id == AssetID {} || meshId == MeshID {}) {
            return false;
        }
        const auto found = _meshPool.Find(meshId);
        if (!found) {
            return false;
        }
        _meshes.Insert(id, *found);
        _meshAliases.Insert(id, meshId);
        return true;
    }

    void UnregisterMesh(AssetID id) {
        _meshes.Erase(id);
        _meshAliases.Erase(id);
    }
    void RegisterMaterial(MaterialID id, Material material) {
        _materials.Insert(id, material);
    }
    void UnregisterMaterial(MaterialID id) {
        _materials.Erase(id);
    }

    [[nodiscard]] auto FindMesh(AssetID id) const noexcept -> ZHLN::Optional<const Mesh&> {
        return _meshes.Find(id);
    }
    [[nodiscard]] auto FindMeshID(AssetID id) const noexcept -> ZHLN::Optional<const MeshID&> {
        return _meshAliases.Find(id);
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

    void ClearMeshes() noexcept {
        _meshes.Clear();
        _meshAliases.Clear();
        _meshPool.Clear();
    }

    void ClearMaterials() noexcept {
        _materials.Clear();
    }

    [[nodiscard]] auto CreateSkinnedScratchBuffer(uint32_t vertexCount) -> BufferID;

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
    void               Retire(NativeMesh& mesh) noexcept;

    Vk::Context&                                 _ctx;
    Vk::Allocator&                               _allocator;
    Vk::StagingRingBuffer&                       _transferRing;
    Vk::CommandRing<Vk::QueueType::Transfer, 8>& _transferCmdRing;
    Vk::DeletionQueue&                           _deletionQueue;

    GenerationalPool<NativeMesh, 16384, BufferID> _buffers;

    ZHLN::HashMap<MeshID, Mesh>         _meshPool;
    ZHLN::HashMap<AssetID, Mesh>        _meshes;
    ZHLN::HashMap<AssetID, MeshID>      _meshAliases;
    ZHLN::HashMap<MaterialID, Material> _materials;

    std::array<UploadSlot, kUploadRingSize> _uploadSlots {};
    uint32_t                                _currentUploadSlot = 0;
    std::vector<PendingBufferCopy>          _pendingCopies;
};

} // namespace ZHLN::Renderer
