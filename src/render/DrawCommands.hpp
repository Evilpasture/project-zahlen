// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"
#include <Zahlen/Math/Vec4.hpp>

#include "vulkan/Rendering.hpp"

#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include "render/GpuLayout.hpp"
#include "render/Material.hpp"
#include <core/Error.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ZHLN::Renderer {

struct NativeMesh {
    Vk::Buffer                 buffer;
    uint32_t                   vertexCount = 0;

    Vk::DeviceAddress<>        vboAddress;
    Vk::AccelerationStructure  blas;
    Vk::DeviceAddress<>        blasAddress;
    Vk::Buffer                 blasBuffer;

    NativeMesh() = default;

    NativeMesh(
        Vk::Buffer                buf,
        uint32_t                  count,
        Vk::DeviceAddress<>       vboAddr,
        Vk::AccelerationStructure b    = {},
        Vk::DeviceAddress<>       addr = nullptr,
        Vk::Buffer                bBuf = {}
    ): buffer(std::move(buf)), vertexCount(count), vboAddress(vboAddr), blas(std::move(b)), blasAddress(addr), blasBuffer(std::move(bBuf)) {
    }
};

struct NativeMaterial {
    VkPipeline pipeline     = VK_NULL_HANDLE;
    VkPipeline meshPipeline = VK_NULL_HANDLE;

    NativeMaterial() = default;
    NativeMaterial(const NativeMaterial&) = delete;
    auto operator=(const NativeMaterial&) -> NativeMaterial& = delete;
    NativeMaterial(NativeMaterial&&) = delete;
    auto operator=(NativeMaterial&&) -> NativeMaterial& = delete;

    [[nodiscard]] bool HasMeshPipeline() const noexcept {
        return meshPipeline != VK_NULL_HANDLE;
    }
};
static_assert(std::is_trivially_destructible_v<NativeMaterial> && !std::is_copy_constructible_v<NativeMaterial>);

[[nodiscard]] auto PackMaterialSamplerAddresses(const MaterialSamplerAddresses& addresses, size_t first) noexcept -> uint32_t;

struct DrawCommand {
    InstanceData         instanceData;
    NativeMaterial*      material;
    NativeMaterial*      prePassMaterial;

    Vk::DeviceAddress<>                    blasAddress;
    Vk::DeviceAddress<VertexPosition>      skinPosAddress;
    Vk::DeviceAddress<VertexTangentFrame>  skinFrameAddress;

    Vk::DeviceAddress<uint32_t>            skinDataAddress;
    BufferID                           skinnedVertexBuffer;
    uint32_t             jointOffset;
    uint32_t             morphOffset;
    uint32_t             activeMorphCount;
    ZHLN::FVec4                           morphWeights;

    DrawFlags            flags;
};

// Matrix now value-initializes its storage, so default construction need not
// be trivial. The queue still requires safe bytewise copying and destruction.
static_assert(std::is_trivially_copyable_v<DrawCommand> && std::is_trivially_destructible_v<DrawCommand>);

struct SkinnedBlasEntry {
    BufferID        scratch;
    Vk::DeviceAddress<> address;
};

[[nodiscard]] auto RebuildSkinnedBLAS(
    VkCommandBuffer cmd, Vk::Context& ctx, Vk::Allocator& allocator, Vk::DeletionQueue& deletionQueue, const DrawCommand& drawCmd,
    NativeMesh& scratchMesh
) -> std::expected<Vk::DeviceAddress<>, ErrorCode>;

struct CSGDrawCommand {
    DrawCommand eyeDraw;
    uint32_t    eyeInstanceIdx;

    struct Cutter {
        DrawCommand  draw;
        uint32_t     instanceIdx;
        CSGOperation operation;
    };
    ZHLN::Array<Cutter> cutters;
};

struct ParticleEmitterCommand {
    BufferID          gpuBuffer;
    uint32_t              maxParticles;
    ParticleEmitterParams params;

    bool simulate = true;
};

static_assert(std::is_trivially_copyable_v<ParticleEmitterCommand> && std::is_standard_layout_v<ParticleEmitterCommand>);

struct DecalDrawCommand {
    Mat4x4 transform;
    Mat4x4 invTransform;
    uint32_t   albedoIndex;
    uint32_t   normalIndex;
    float      roughness;
    float      metallic;
};

struct MeshParticleEmitterCommand {
    BufferID                  gpuBuffer;
    uint32_t                  maxParticles;
    MeshParticleEmitterParams params;
    // The emitter draws this buffer set. It used to name an AssetID and let the
    // renderer look the mesh up; the command now carries what it draws.
    ZHLN::MeshBuffers         mesh;
    MaterialID                materialAsset;
};

struct RenderQueues {
    ZHLN::Array<DrawCommand>                drawQueue;
    ZHLN::Array<CSGDrawCommand>             csgDrawQueue;
    ZHLN::Array<ParticleEmitterCommand>     particleEmittersQueue;
    ZHLN::Array<MeshParticleEmitterCommand> meshParticleQueue;
    ZHLN::Array<DecalDrawCommand>           decalQueue;
};

}
