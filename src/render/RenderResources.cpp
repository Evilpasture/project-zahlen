// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/GpuPack.hpp"
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include "render/RenderInternal.hpp"
#include "render/Resources.hpp"
#include <Zahlen/Render/RenderIDs.hpp>
#include "Zahlen/Math/Geometry2D.hpp"
#include "Zahlen/Render/GraphicsSettings.hpp"
#include "Zahlen/Render/RenderIDs.hpp"
#include "Zahlen/Render/Types.hpp"
#include "Zahlen/Render/Vertex.hpp"
#include "render/passes/forward/ForwardPass.hpp"
#include "render/passes/gbuffer/GBufferBasePass.hpp"
#include "render/PipelineFormats.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Math.hpp>
#include <core/Ranges.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <core/ErrorCode.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include "render/RenderLog.hpp"
#include <render/RenderOutcome.hpp>

namespace ZHLN::Renderer {

enum class BlueNoiseError : uint8_t {
    UnexpectedLayout ZHLN_ANNOTATION(ZHLN::Description<"Blue noise blob is not a whole square of 8-bit RGBA texels"> {}) = 1,
};

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer {

namespace {
inline constexpr uint64_t kEmitterStorageIdleFrameLimit = 120;
}

auto RenderContext::GetGPUMaterial(MaterialID id) const noexcept -> std::optional<Material> {
    if (const auto found = _impl->geometry.FindMaterial(id)) {
        return *found;
    }
    return std::nullopt;
}

void RenderContext::Impl::RegisterMaterialUnrecorded(MaterialID id, Material mat) noexcept {
    if (id == MaterialID {}) {
        return;
    }
    PipelineID oldPipeline {};
    PipelineID oldPrePassPipeline {};
    if (const auto existing = geometry.FindMaterial(id)) {
        oldPipeline        = existing->pipeline;
        oldPrePassPipeline = existing->prePassPipeline;
    }
    geometry.RegisterMaterial(id, mat);
    if (oldPipeline != PipelineID {} && oldPipeline != mat.pipeline && !geometry.ReferencesPipeline(oldPipeline)) {
        pipelines.Destroy(oldPipeline);
    }
    if (oldPrePassPipeline != PipelineID {} && oldPrePassPipeline != mat.prePassPipeline &&
        !geometry.ReferencesPipeline(oldPrePassPipeline)) {
        pipelines.Destroy(oldPrePassPipeline);
    }
}

void RenderContext::RegisterGPUMaterial(MaterialID id, Material mat) noexcept {
    if (id == MaterialID {}) {
        return;
    }
    _impl->RegisterMaterialUnrecorded(id, mat);
    _impl->virtualResources.RecordMaterial(id, MaterialToBuildDesc(mat));
}

void RenderContext::UnregisterGPUMaterial(MaterialID id) noexcept {
    if (IsInert()) {
        return;
    }
    _impl->virtualResources.EraseMaterial(id);
    if (const auto mat = _impl->geometry.FindMaterial(id)) {
        const PipelineID oldPipeline        = mat->pipeline;
        const PipelineID oldPrePassPipeline = mat->prePassPipeline;
        _impl->geometry.UnregisterMaterial(id);
        if (oldPipeline != PipelineID {} && !_impl->geometry.ReferencesPipeline(oldPipeline)) {
            _impl->pipelines.Destroy(oldPipeline);
        }
        if (oldPrePassPipeline != PipelineID {} && !_impl->geometry.ReferencesPipeline(oldPrePassPipeline)) {
            _impl->pipelines.Destroy(oldPrePassPipeline);
        }
    }
}

auto RenderContext::Impl::EnsureEmitterStorage(EmitterStorageMap& emitters, const uint64_t emitterId, const uint32_t maxParticles, const size_t particleStride)
    -> BufferID {
    if (maxParticles == 0) {
        if (auto storage = emitters.Find(emitterId)) {
            if (storage->buffer != BufferID {}) {
                geometry.Destroy(storage->buffer);
            }
            emitters.Erase(emitterId);
        }
        return BufferID {};
    }
    if (particleStride == 0 || static_cast<size_t>(maxParticles) > std::numeric_limits<size_t>::max() / particleStride) {
        kRenderLog.Warn("Emitter {} requested an overflowing particle buffer (count={}, stride={}).", emitterId, maxParticles, particleStride);
        return BufferID {};
    }

    if (!emitters.Find(emitterId)) {
        emitters.Insert(emitterId, EmitterStorage {});
    }
    auto storage = emitters.Find(emitterId);
    if (!storage) {
        return BufferID {};
    }

    storage->lastSeenFrame = frameSerial;
    if (storage->buffer != BufferID {} && storage->capacity == maxParticles) {
        storage->allocationWarningLogged = false;
        return storage->buffer;
    }

    const size_t allocationSize = static_cast<size_t>(maxParticles) * particleStride;
    auto         created        = geometry.CreateBuffer({.allocationSize = allocationSize}, Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex);
    if (!created || *created == BufferID {}) {
        if (!storage->allocationWarningLogged) {
            if (!created) {
                kRenderLog.Warn("Could not allocate particle storage for emitter {} ({} particles): {}", emitterId, maxParticles, created.error());
            } else {
                kRenderLog.Warn("Could not allocate particle storage for emitter {} ({} particles): geometry buffer pool is full.", emitterId, maxParticles
                );
            }
            storage->allocationWarningLogged = true;
        }
        return BufferID {};
    }

    if (storage->buffer != BufferID {}) {
        geometry.Destroy(storage->buffer);
    }
    storage->buffer                  = *created;
    storage->capacity                = maxParticles;
    storage->allocationWarningLogged = false;
    return storage->buffer;
}

void RenderContext::Impl::EvictInactiveEmitters() noexcept {
    const auto evict = [this](EmitterStorageMap& emitters) {
        std::vector<uint64_t> idleEmitters;
        emitters.ForEach([this, &idleEmitters](const uint64_t& emitterId, const EmitterStorage& storage) {
            if (frameSerial >= storage.lastSeenFrame && frameSerial - storage.lastSeenFrame >= kEmitterStorageIdleFrameLimit) {
                idleEmitters.push_back(emitterId);
            }
        });

        for (const uint64_t emitterId: idleEmitters) {
            if (auto storage = emitters.Find(emitterId)) {
                if (storage->buffer != BufferID {}) {
                    geometry.Destroy(storage->buffer);
                }
                emitters.Erase(emitterId);
            }
        }
    };
    evict(particleEmitters);
    evict(meshParticleEmitters);
}

void RenderContext::Impl::ClearEmitterBuffers() noexcept {
    const auto destroy = [this](EmitterStorageMap& emitters) {
        emitters.ForEach([this](const uint64_t&, EmitterStorage& storage) {
            if (storage.buffer != BufferID {}) {
                geometry.Destroy(storage.buffer);
            }
        });
        emitters.Clear();
    };
    destroy(particleEmitters);
    destroy(meshParticleEmitters);
    for (auto& slot: billboardSlots) {
        for (uint32_t f = 0; f < Vk::kFramesInFlight; ++f) {
            if (slot.buffers[f] != BufferID {}) {
                geometry.Destroy(slot.buffers[f]);
            }
            slot.buffers[f]    = BufferID {};
            slot.capacities[f] = 0;
        }
    }
}

namespace {

[[nodiscard]] constexpr auto ToVkBufferUsage(BufferUsage usage, bool allocatedEmpty) noexcept -> Vk::BufferUsage {
    switch (usage) {
        case BufferUsage::Vertex:
            return Vk::BufferUsage::Vertex;
        case BufferUsage::Index:
            return Vk::BufferUsage::Index;
        case BufferUsage::Storage:
            return allocatedEmpty ? (Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex) : Vk::BufferUsage::Storage;
        case BufferUsage::Uniform:
            return Vk::BufferUsage::Uniform;
        case BufferUsage::SkinScratch:
            return Vk::BufferUsage::None;
    }
    return Vk::BufferUsage::None;
}

} // namespace

auto RenderContext::CreateBuffer(Render::Buffer desc) -> BufferID {
    if (desc.usage == BufferUsage::SkinScratch) {
        const size_t   byteSize    = desc.data.empty() ? desc.size : desc.data.size_bytes();
        const uint32_t vertexCount = desc.stride == 0 ? 0U : static_cast<uint32_t>(byteSize / desc.stride);
        const BufferID id          = _impl->geometry.CreateSkinnedScratchBuffer(vertexCount);
        if (id) {
            _impl->virtualResources.RecordBuffer(id, desc.usage, byteSize, desc.stride, {});
        }
        return id;
    }

    const Vk::BufferUsage         vkUsage = ToVkBufferUsage(desc.usage, desc.data.empty());
    GeometryManager::BufferSource source {
        .bytes          = desc.data,
        .allocationSize = desc.data.empty() ? desc.size : 0,
        .stride         = desc.stride,
    };
    const BufferID id = _impl->geometry.CreateBuffer(source, vkUsage).value_or(BufferID {});
    if (id) {
        _impl->virtualResources.RecordBuffer(id, desc.usage, source.TotalSize(), desc.stride, desc.data);
    }
    return id;
}

auto RenderContext::CreateMeshletBuffer(std::span<const Render::Meshlet> meshlets) -> BufferID {
    if (meshlets.empty()) {
        return BufferID {};
    }
    std::vector<GPUMeshlet> packed(meshlets.size());
    for (size_t i = 0; i < meshlets.size(); ++i) {
        packed[i] = GpuPack::PackMeshlet(meshlets[i]);
    }
    return CreateBuffer<BufferUsage::Storage>(packed);
}

auto RenderContext::UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams {
    if (built.Empty() || built.vertices.empty() || built.triangles.empty()) {
        return {};
    }

    const BufferID meshlets  = CreateMeshletBuffer(built.meshlets);
    const BufferID vertices  = CreateBuffer<BufferUsage::Storage>(built.vertices);
    const BufferID triangles = CreateBuffer<BufferUsage::Storage>(built.triangles);
    if (meshlets == BufferID {} || vertices == BufferID {} || triangles == BufferID {}) {
        DestroyBuffer(meshlets);
        DestroyBuffer(vertices);
        DestroyBuffer(triangles);
        return {};
    }

    return MeshletStreams {
        .meshlets  = meshlets,
        .vertices  = vertices,
        .triangles = triangles,
        .count     = static_cast<uint32_t>(built.meshlets.size()),
    };
}

void RenderContext::SubmitParticleEmitter(
    const uint64_t             emitterId,
    const uint32_t             maxParticles,
    const Particles::Emitter& desc,
    const TextureID        texture,
    const bool                 additive
) {
    const BufferID gpuBuffer = _impl->EnsureEmitterStorage(_impl->particleEmitters, emitterId, maxParticles, sizeof(Particle));
    if (gpuBuffer == BufferID {}) {
        return;
    }

    const uint32_t textureIndex = _impl->textureManager.GetBindlessIndex(texture);
    _impl->queues.ParticleEmitters().push_back(
        {.gpuBuffer = gpuBuffer, .maxParticles = maxParticles, .params = GpuPack::PackParticleEmitter(desc, textureIndex, additive ? 1u : 0u)}
    );
}

void RenderContext::SubmitMeshParticleEmitter(
    const uint64_t                 emitterId,
    const uint32_t                 maxParticles,
    const Particles::MeshEmitter& desc,
    const MeshBuffers&             mesh,
    const MaterialID               mat
) {
    const BufferID gpuBuffer = _impl->EnsureEmitterStorage(_impl->meshParticleEmitters, emitterId, maxParticles, sizeof(Particle3D));
    if (gpuBuffer == BufferID {}) {
        return;
    }

    _impl->queues.MeshParticleEmitters().push_back(
        {.gpuBuffer = gpuBuffer, .maxParticles = maxParticles, .params = GpuPack::PackMeshParticleEmitter(desc), .mesh = mesh, .materialAsset = mat}
    );
}

void RenderContext::DrawBillboards(TextureID texture, std::span<const BillboardQuad> billboards, bool additive) {
    if (billboards.empty()) {
        return;
    }

    const uint32_t serial = _impl->billboardSerial++;

    const uint32_t textureIndex = _impl->textureManager.GetBindlessIndex(texture);
    const uint32_t blendMode    = additive ? 1u : 0u;

    // Group by facing so each draw gets one alignment. Iterating the host enum
    // itself keeps the ordinals the renderer's business: a fourth alignment only
    // has to be named here and in ToGpuParticleAlignment.
    constexpr ParticleAlignment kAlignments[] = {
        ParticleAlignment::CameraBillboard, ParticleAlignment::VelocityStretched, ParticleAlignment::GroundFlat
    };
    for (const ParticleAlignment alignment: kAlignments) {
        _impl->billboardStaging.clear();
        for (const BillboardQuad& quad: billboards) {
            if (quad.facing != alignment) {
                continue;
            }
            const FVec3 position = quad.position;
            const FVec3 velocity = (quad.facing == ParticleAlignment::VelocityStretched) ? FVec3{quad.velocity} : FVec3::Zero();

            Particle packed {};
            packed.position = ZHLN::FVec4{FVec4{position, 1.0f}};
            packed.velocity = ZHLN::FVec4{FVec4{velocity, 0.0f}};
            packed.color    = quad.color;
            packed.params = {0.0f, 0.0f, quad.size, quad.rotation};
            _impl->billboardStaging.push_back(packed);
        }

        const auto count = static_cast<uint32_t>(_impl->billboardStaging.size());
        if (count == 0) {
            continue;
        }

        Impl::BillboardSlot* group = nullptr;
        for (auto& candidate: _impl->billboardSlots) {
            if (candidate.textureIndex == textureIndex && candidate.blendMode == blendMode && candidate.alignment == alignment && candidate.serial == serial) {
                group = &candidate;
                break;
            }
        }
        if (group == nullptr) {
            _impl->billboardSlots.push_back({.textureIndex = textureIndex, .blendMode = blendMode, .alignment = alignment, .serial = serial});
            group = &_impl->billboardSlots.back();
        }

        const uint32_t frameSlot = Vk::FrameSlot(_impl->presenter.frameIndex);
        BufferID&  slotBuf   = group->buffers[frameSlot];
        uint32_t&      slotCap   = group->capacities[frameSlot];

        if (slotCap < count) {
            if (slotBuf != BufferID {}) {
                DestroyBuffer(slotBuf);
            }
            const auto created = _impl->geometry.CreateUninitializedBuffer(
                static_cast<size_t>(count) * sizeof(Particle), Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex, count
            );
            if (created.has_value()) {
                slotBuf = *created;
                slotCap = count;
            }
        }
        if (slotBuf == BufferID {}) {
            continue;
        }

        if (auto updated = UpdateBuffer(slotBuf, _impl->billboardStaging); !updated) [[unlikely]] {
            kRenderLog.Warn("Particle buffer update failed.");
            continue;
        }
        _impl->queues.ParticleEmitters().push_back(
            {.gpuBuffer    = slotBuf,
             .maxParticles = count,
             .params       = {.textureIndex = textureIndex, .alignment = GpuPack::ToGpuParticleAlignment(alignment), .blendMode = blendMode},
             .simulate     = false}
        );
    }
}


PipelineStatsCapture RenderContext::CapturePipelineStats() noexcept {
    if (!_impl->diagnostics.gpuProfiler.PipelineStatsAvailable()) {
        return {};
    }
    _impl->diagnostics.pendingPipelineCounters = {};
    _impl->diagnostics.gpuProfiler.SetPipelineStatsEnabled(true);
    return PipelineStatsCapture {_impl.get()};
}

PipelineStatsCapture::PipelineStatsCapture(PipelineStatsCapture&& other) noexcept: _impl(std::exchange(other._impl, nullptr)) {
}

auto PipelineStatsCapture::operator=(PipelineStatsCapture&& other) noexcept -> PipelineStatsCapture& {
    if (this != &other) {
        if (_impl != nullptr) {
            _impl->diagnostics.gpuProfiler.SetPipelineStatsEnabled(false);
        }
        _impl = std::exchange(other._impl, nullptr);
    }
    return *this;
}

PipelineStatsCapture::~PipelineStatsCapture() noexcept {
    if (_impl != nullptr) {
        _impl->diagnostics.gpuProfiler.SetPipelineStatsEnabled(false);
    }
}

GpuPipelineCounters PipelineStatsCapture::Consume() noexcept {
    if (_impl == nullptr) {
        return {};
    }
    return std::exchange(_impl->diagnostics.pendingPipelineCounters, GpuPipelineCounters {});
}

auto RenderContext::GetInfo() const noexcept -> RenderInfo {
    if (_impl == nullptr || _released) {
        return _cachedInfo;
    }
    const auto&        props      = _impl->ctx.PhysicalInfo().properties.properties;
    PhysicalDeviceType deviceType = PhysicalDeviceType::Other;
    switch (props.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
            deviceType = PhysicalDeviceType::IntegratedGPU;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
            deviceType = PhysicalDeviceType::DiscreteGPU;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
            deviceType = PhysicalDeviceType::VirtualGPU;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:
            deviceType = PhysicalDeviceType::CPU;
            break;
        default:
            break;
    }
    return RenderInfo {
        .rendererName         = _impl->appName,
        .gpuName              = props.deviceName,
        .deviceType           = deviceType,
        .presentationMode     = _impl->presentationMode,
        .pacingPolicy         = _impl->presenter.GetPresentTiming().policy,
        .meshShadingSupported = _impl->ctx.MeshShadersSupported(),
        .meshShadingActive    = _impl->MeshShadingActive(),
        .rayTracingSupported  = _impl->ctx.RayTracingSupported(),
    };
}

auto RenderContext::GetFrameIndex() const noexcept -> uint32_t {
    return _impl->presenter.frameIndex;
}

auto RenderContext::GetPacedDeltaTime() const noexcept -> std::optional<float> {
    return _impl->presenter.GetPacedDeltaTime();
}

auto RenderContext::GetPresentTiming() const noexcept -> PresentTimingMetrics {
    return _impl->presenter.GetPresentTiming();
}

void RenderContext::SetResolution(Extent2D res) {
    if (res.width > 0 && res.height > 0 && _impl->presentationTarget.IsHeadless()) {
        _impl->presentationTarget.SetFramebufferExtent(res.width, res.height);
    }
    _impl->frameState.resized = true;
}

void RenderContext::SetViewport(const ViewportRect& rect) noexcept {
    _impl->viewportX = rect.x;
    _impl->viewportY = rect.y;
    _impl->viewportW = rect.width;
    _impl->viewportH = rect.height;
}

auto RenderContext::GetViewport() const noexcept -> ViewportRect {
    // Camera projection precedes the first BeginFrame, which lazily allocates
    // sceneColor. Use the actual target extent until those graph resources
    // exist; otherwise the first camera frame silently keeps identity matrices.
    const auto& extent = _impl->graphResources.sceneColor.extent;
    if (extent.width == 0 || extent.height == 0) {
        const auto fb = _impl->presentationTarget.GetFramebufferExtent();
        if (_impl->viewportW <= 1 || _impl->viewportH <= 1)
            return {.x = 0, .y = 0, .width = fb.width, .height = fb.height};
        const auto x = std::min(_impl->viewportX, fb.width);
        const auto y = std::min(_impl->viewportY, fb.height);
        return {.x = x, .y = y, .width = std::min(_impl->viewportW, fb.width - x), .height = std::min(_impl->viewportH, fb.height - y)};
    }
    const VkViewport vp = _impl->EffectiveViewport();
    return ViewportRect {
        .x      = static_cast<uint32_t>(vp.x),
        .y      = static_cast<uint32_t>(vp.y),
        .width  = static_cast<uint32_t>(vp.width),
        .height = static_cast<uint32_t>(vp.height),
    };
}

auto RenderContext::GetViewportAspect() const noexcept -> float {
    const ViewportRect vp = GetViewport();
    if (vp.height == 0) {
        return 1.0f;
    }
    return static_cast<float>(vp.width) / static_cast<float>(vp.height);
}

void RenderContext::DestroyBuffer(BufferID handle) {
    if (IsInert()) {
        return;
    }
    _impl->virtualResources.EraseBuffer(handle);
    _impl->geometry.Destroy(handle);
}

auto RenderContext::UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode> {
    auto updated = _impl->geometry.Update(handle, bytes.data(), bytes.size());
    if (updated) {
        _impl->virtualResources.UpdateBuffer(handle, bytes);
    }
    return updated;
}

static_assert(ActiveGBuffer::count == 4, "The compact deferred path owns SceneColor, Velocity, NormRough and the BakedMask ownership field only.");
static_assert(ActiveGBuffer::array[3] == VK_FORMAT_R8_UINT, "The baked-light ownership field is one R8 lane of bits, not a weight.");
static_assert(Vk::PassAttachmentFormats<Passes::GBufferBasePass>::depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT);
static_assert(Vk::PassAttachmentFormats<Passes::ForwardPass>::color_count == 1);
static_assert(Vk::PassAttachmentFormats<Passes::ForwardPass>::color_formats[0] == VK_FORMAT_R16G16B16A16_SFLOAT);
static_assert(Vk::PassAttachmentFormats<Passes::ForwardPass>::depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT);

auto RenderContext::CreateMaterial(const MaterialBuildDesc& desc) -> std::expected<Material, ErrorCode> {
    const bool transmission  = !desc.unlit && desc.transmissionFactor > 0.0f;
    const bool hasClearcoat  = !desc.unlit && (desc.clearcoatFactor > 1.0f / 255.0f || desc.clearcoatMap != TextureID {} ||
                                               desc.clearcoatRoughnessMap != TextureID {} || desc.clearcoatNormalMap != TextureID {});
    const bool hasAnisotropy = !desc.unlit && (desc.anisotropyStrength > 1.0f / 255.0f || desc.anisotropyMap != TextureID {});
    const bool hasSheen      = !desc.unlit &&
                               (desc.sheenColorFactor.x > 1.0f / 255.0f || desc.sheenColorFactor.y > 1.0f / 255.0f || desc.sheenColorFactor.z > 1.0f / 255.0f ||
                                desc.sheenColorMap != TextureID {} || desc.sheenRoughnessMap != TextureID {});
    // These paths previously serialized their data through the discarded
    // attachments. Keep their full material evaluation in ForwardPass instead.
    // Emission is deliberately not a forward-only feature: lit emitters retain
    // the deferred normal/AO/velocity path and get their radiance composited
    // additively into LightingGI before the reflection pass.
    const bool forwardOnly = desc.unlit || hasClearcoat || hasAnisotropy || hasSheen || desc.specularEnabled;
    const bool forward     = desc.alphaBlend || desc.additiveBlend || desc.alphaMode == 2 || transmission || forwardOnly;
    const bool alphaBlend  = !desc.additiveBlend && (desc.alphaBlend || desc.alphaMode == 2 || transmission);
    const bool depthWrite  = transmission || (forwardOnly && !alphaBlend && !desc.additiveBlend);

    Vk::MaterialFlags flags = Vk::MaterialFlags::None;
    if (desc.doubleSided) {
        flags |= Vk::MaterialFlags::DoubleSided;
    }
    if (desc.additiveBlend) {
        flags |= Vk::MaterialFlags::AdditiveBlend;
    } else if (alphaBlend) {
        flags |= Vk::MaterialFlags::TranslucentBlend;
    }
    if (depthWrite) {
        flags |= Vk::MaterialFlags::DepthWrite;
    }

    std::expected<Material, ErrorCode> mat_res =
        forward ?
            _impl->pipelines.CreateMaterial<
                MaterialPipelineFamily::Forward, Vk::GraphicsShaderModules<Shaders::Modules::BasicVSForward, Shaders::Modules::ForwardPS>,
                Vk::GraphicsShaderModules<Shaders::Modules::BasicTask, Shaders::Modules::BasicMeshForward, Shaders::Modules::ForwardPS>, Passes::ForwardPass>(
                flags
            ) :
            _impl->pipelines.CreateMaterial<
                MaterialPipelineFamily::Deferred, Vk::GraphicsShaderModules<Shaders::Modules::BasicVS, Shaders::Modules::BasicPS>,
                Vk::GraphicsShaderModules<Shaders::Modules::BasicTask, Shaders::Modules::BasicMesh, Shaders::Modules::BasicPS>, Passes::GBufferBasePass>(flags);
    if (!mat_res) {
        return std::unexpected(mat_res.error());
    }
    auto basicMat = *mat_res;

    return Material {
        .pipeline                       = basicMat.pipeline,
        .prePassPipeline                = basicMat.prePassPipeline,
        .albedoMap                      = desc.albedoMap,
        .normalMap                      = desc.normalMap,
        .pbrMap                         = desc.pbrMap,
        .emissiveMap                    = desc.emissiveMap,
        .bakedIrradianceMap             = desc.bakedIrradianceMap,
        .bakedIrradianceScale           = std::max(desc.bakedIrradianceScale, 0.0f),
        .baseColorFactor                = desc.baseColor,
        .emissiveFactor                 = desc.emissive,
        .metallicFactor                 = desc.metallic,
        .roughnessFactor                = desc.roughness,
        .alphaCutoff                    = desc.alphaCutoff,
        .alphaMode                      = transmission ? desc.alphaMode : ((desc.alphaMode != 0) ? desc.alphaMode : basicMat.alphaMode),
        .doubleSided                    = desc.doubleSided,
        .unlit                          = desc.unlit,
        .additiveBlend                  = desc.additiveBlend,
        .transmissionFactor             = desc.transmissionFactor,
        .transmissionMap                = desc.transmissionMap,
        .iridescenceFactor              = desc.iridescenceFactor,
        .filmThicknessNm                = desc.filmThicknessNm,
        .filmThicknessMinNm             = desc.filmThicknessMinNm,
        .volumeThicknessM               = desc.volumeThicknessM,
        .ior                            = desc.ior,
        .normalScale                    = desc.normalScale,
        .filmThicknessMap               = desc.filmThicknessMap,
        .iridescenceMap                 = desc.iridescenceMap,
        .volumeThicknessMap             = desc.volumeThicknessMap,
        .clearcoatFactor                = desc.clearcoatFactor,
        .clearcoatRoughnessFactor       = desc.clearcoatRoughnessFactor,
        .clearcoatNormalScale           = desc.clearcoatNormalScale,
        .clearcoatMap                   = desc.clearcoatMap,
        .clearcoatRoughnessMap          = desc.clearcoatRoughnessMap,
        .clearcoatNormalMap             = desc.clearcoatNormalMap,
        .anisotropyStrength             = desc.anisotropyStrength,
        .anisotropyRotation             = desc.anisotropyRotation,
        .anisotropyMap                  = desc.anisotropyMap,
        .sheenColorFactor               = desc.sheenColorFactor,
        .sheenRoughnessFactor           = desc.sheenRoughnessFactor,
        .sheenColorMap                  = desc.sheenColorMap,
        .sheenRoughnessMap              = desc.sheenRoughnessMap,
        .occlusionMap                   = desc.occlusionMap,
        .occlusionStrength              = desc.occlusionStrength,
        .specularEnabled                = desc.specularEnabled,
        .environmentReflectionEnabled   = desc.environmentReflectionEnabled,
        .environmentReflectionAlphaMask = desc.environmentReflectionAlphaMask,
        .environmentReflectionFactor    = desc.environmentReflectionFactor,
        .specularFactor                 = desc.specularFactor,
        .specularColorFactor            = desc.specularColorFactor,
        .specularMap                    = desc.specularMap,
        .specularTexMode                = desc.specularTexMode,
        .textureSamplers                = desc.textureSamplers,
        .textureTransforms              = desc.textureTransforms,
    };
}

auto RenderContext::CreateTexture(
    Extent2D                   extent,
    std::span<const std::byte> pixels,
    TextureFormat              format,
    MipMode                    mips
) -> std::expected<TextureID, ErrorCode> {
    if (mips != MipMode::Generate && mips != MipMode::Single) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const size_t   bpp    = BytesPerPixel(format);
    const uint64_t texels = static_cast<uint64_t>(extent.width) * extent.height;
    if (bpp == 0u || texels == 0u || texels > std::numeric_limits<size_t>::max() / bpp ||
        pixels.size() != static_cast<size_t>(texels) * bpp) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const bool generateMips = (mips == MipMode::Generate);
    switch (format) {
        case TextureFormat::RGBA8_SRGB:
        case TextureFormat::RGBA8_UNorm: {
            auto uploaded = _impl->textureManager.UploadUnnamed(
                pixels.data(), extent.width, extent.height, Rgba8Format(format == TextureFormat::RGBA8_SRGB), generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _impl->virtualResources.RecordTexture2D(*uploaded, extent, format, mips, pixels);
            }
            return uploaded;
        }
        case TextureFormat::RGBA16F: {
            auto uploaded = _impl->textureManager.UploadUnnamed(
                pixels.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _impl->virtualResources.RecordTexture2D(*uploaded, extent, format, mips, pixels);
            }
            return uploaded;
        }
        case TextureFormat::RGBA32F: {
            const size_t          channelCount = static_cast<size_t>(texels) * 4u;
            std::vector<uint16_t> halfs(channelCount);
            for (size_t i = 0; i < channelCount; ++i) {
                float value = 0.0f;
                std::memcpy(&value, pixels.data() + i * sizeof(float), sizeof(float));
                halfs[i] = Math::FloatToHalf(value);
            }
            auto uploaded = _impl->textureManager.UploadUnnamed(
                halfs.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _impl->virtualResources.RecordTexture2D(
                    *uploaded, extent, TextureFormat::RGBA16F, mips, std::as_bytes(std::span<const uint16_t>(halfs))
                );
            }
            return uploaded;
        }
    }
    return std::unexpected(TextureDataError::UnsupportedFormat);
}

auto RenderContext::CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode> {
    if (faceSize == 0) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const uint64_t pixelsPerFace = static_cast<uint64_t>(faceSize) * faceSize;
    if (pixelsPerFace > std::numeric_limits<size_t>::max() / 4) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const size_t               bytesPerFace = static_cast<size_t>(pixelsPerFace) * 4;
    std::array<const void*, 6> faceData {};
    for (size_t i = 0; i < faces.size(); ++i) {
        if (faces[i].size() != bytesPerFace) {
            return std::unexpected(TextureDataError::InvalidPixels);
        }
        faceData[i] = faces[i].data();
    }
    auto uploaded = _impl->textureManager.UploadCube(faceData.data(), faceSize);
    if (uploaded && uploaded->IsValid()) {
        _impl->virtualResources.RecordTextureCube(*uploaded, faceSize, faces);
    }
    return uploaded;
}

auto RenderContext::Impl::UploadTexture2DWithID(
    TextureID                  id,
    Extent2D                   extent,
    std::span<const std::byte> pixels,
    TextureFormat              format,
    MipMode                    mips
) -> std::expected<void, ErrorCode> {
    if (!id.IsValid() || id <= SystemTextures::FlatNormal) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    if (mips != MipMode::Generate && mips != MipMode::Single) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const size_t   bpp    = BytesPerPixel(format);
    const uint64_t texels = static_cast<uint64_t>(extent.width) * extent.height;
    if (bpp == 0u || texels == 0u || texels > std::numeric_limits<size_t>::max() / bpp ||
        pixels.size() != static_cast<size_t>(texels) * bpp) {
        return std::unexpected(TextureDataError::InvalidPixels);
    }
    const bool generateMips = (mips == MipMode::Generate);
    switch (format) {
        case TextureFormat::RGBA8_SRGB:
        case TextureFormat::RGBA8_UNorm:
            return textureManager.UploadWithID(
                id, pixels.data(), extent.width, extent.height, Rgba8Format(format == TextureFormat::RGBA8_SRGB), generateMips
            );
        case TextureFormat::RGBA16F:
            return textureManager.UploadWithID(
                id, pixels.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
        case TextureFormat::RGBA32F: {
            const size_t          channelCount = static_cast<size_t>(texels) * 4u;
            std::vector<uint16_t> halfs(channelCount);
            for (size_t i = 0; i < channelCount; ++i) {
                float value = 0.0f;
                std::memcpy(&value, pixels.data() + i * sizeof(float), sizeof(float));
                halfs[i] = Math::FloatToHalf(value);
            }
            return textureManager.UploadWithID(
                id, halfs.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
        }
    }
    return std::unexpected(TextureDataError::UnsupportedFormat);
}

void RenderContext::UnloadTexture(TextureID handle) {
    if (IsInert()) {
        return;
    }
    _impl->virtualResources.EraseTexture(handle);
    _impl->textureManager.Unload(handle);
}

auto RenderContext::Impl::InitializeBlueNoiseTexture() -> std::expected<void, ErrorCode> {
    constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

    const size_t bytes = Resource::blue_noise_rgba.size();
    const auto   side  = static_cast<size_t>(std::sqrt(static_cast<double>(bytes) / 4));
    if (bytes % 4 != 0 || side * side * 4 != bytes || side == 0 || side > std::numeric_limits<uint32_t>::max()) [[unlikely]] {
        Log("Expected a whole square of 8-bit RGBA texels, got {} bytes.", bytes);
        return std::unexpected(ErrorCode {BlueNoiseError::UnexpectedLayout});
    }

    const auto w = static_cast<uint32_t>(side);
    const auto h = static_cast<uint32_t>(side);

    const auto imageConfig = Vk::ImageConfig::Texture2D({w, h}, kFormat, Vk::ImageUsage::TransferDst | Vk::ImageUsage::Sampled);
    auto       imageRes    = Vk::Image::Create(allocator, imageConfig);
    if (!imageRes) {
        return std::unexpected(imageRes.error());
    }

    Vk::Image           image = std::move(*imageRes);
    defer               _([&] { allocator.DestroyImage(image); });
    const Vk::ImageView view    = image.View();
    auto                staging = stagingRingBuffer.Allocate(bytes);
    if (staging.mappedData == nullptr) {
        return std::unexpected(Vk::StagingError::MemoryMappingFailed);
    }
    std::memcpy(staging.mappedData, Resource::blue_noise_rgba.data(), bytes);

    if (auto immediate = Vk::ExecuteImmediate(
            ctx, graphicsCmdRing, stagingRingBuffer,
            [&](VkCommandBuffer cmd) {
                view.DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(cmd);

                const VkBufferImageCopy2 region = {
                    .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                    .pNext             = nullptr,
                    .bufferOffset      = staging.slice.offset,
                    .bufferRowLength   = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource  = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                    .imageOffset       = {},
                    .imageExtent       = {w, h, 1},
                };
                Vk::CopyBufferToImage(cmd, staging.slice.buffer, image.Handle(), region);
                view.Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
            }
        );
        !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    Vk::Debug::SetImageName(ctx, image.Handle(), "BlueNoise.LDR_RGBA_0");

    blueNoiseSampler  = Vk::Sampler::NearestRepeat().WithoutMips();
    auto blueNoiseIdx = textureManager.Adopt(std::move(image), view);
    if (!blueNoiseIdx) {
        return std::unexpected(blueNoiseIdx.error());
    }
    blueNoiseTexIdx = *blueNoiseIdx;

    Log("Blue noise tile bound as bindless texture {} ({}x{}, single mip).", blueNoiseTexIdx, w, h);
    return {};
}

auto RebuildSkinnedBLAS(
    VkCommandBuffer    cmd,
    Vk::Context&       ctx,
    Vk::Allocator&     allocator,
    Vk::DeletionQueue& deletionQueue,
    const DrawCommand& drawCmd,
    NativeMesh&        scratchMesh
) -> std::expected<Vk::DeviceAddress<>, ErrorCode> {
    if (!ctx.RayTracingSupported()) {
        return std::unexpected(RenderFeatureError::FeatureNotSupported);
    }
    if (cmd == VK_NULL_HANDLE || drawCmd.skinPosAddress == nullptr || scratchMesh.vertexCount == 0) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }

    const auto geometry = Vk::GeometryView::Triangles<VertexPosition>(scratchMesh.vboAddress, scratchMesh.vertexCount)
                              .MaybeIndexed(drawCmd.instanceData.iboAddress, drawCmd.instanceData.indexCount);

    const Vk::AccelerationStructureSizes sizes = Vk::GetBLASSizes(ctx.Device(), geometry);

    const bool creatingBlas = !scratchMesh.blas;
    if (creatingBlas) {
        auto blasBufOpt = Vk::Buffer::Create(
            allocator, sizes.acceleration_structure_size, Vk::BufferUsage::AccelerationStructureStorage | Vk::BufferUsage::ShaderDeviceAddress,
            Vk::MemoryUsage::GPUOnly
        );
        if (!blasBufOpt) {
            return std::unexpected(blasBufOpt.error());
        }
        scratchMesh.blasBuffer = std::move(*blasBufOpt);
        auto blas              = Vk::CreateAccelerationStructure(
            ctx.Device(), scratchMesh.blasBuffer.Handle(), sizes.acceleration_structure_size, Vk::AccelerationStructureType::BottomLevel
        );
        if (!blas) {
            allocator.DestroyBuffer(scratchMesh.blasBuffer);
            return std::unexpected(blas.error());
        }
        scratchMesh.blas = std::move(*blas);
        if (!scratchMesh.blas.Valid()) {
            allocator.DestroyBuffer(scratchMesh.blasBuffer);
            return std::unexpected(Vk::VulkanCallError::VulkanCallFailed);
        }
        scratchMesh.blasAddress = Vk::DeviceAddress<> {Vk::GetAccelerationStructureAddress(ctx.Device(), scratchMesh.blas.Get())};
    }

    auto scratchBufOpt = Vk::Buffer::Create(
        allocator, sizes.build_scratch_size, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::GPUOnly,
        ctx.AccelerationStructureScratchAlignment()
    );
    if (!scratchBufOpt) {
        if (creatingBlas) {
            scratchMesh.blas = {};
            allocator.DestroyBuffer(scratchMesh.blasBuffer);
            scratchMesh.blasAddress = nullptr;
        }
        return std::unexpected(scratchBufOpt.error());
    }
    Vk::Buffer scratchBuf = std::move(*scratchBufOpt);
    Vk::BuildBLAS(cmd, geometry, scratchMesh.blas.Get(), Vk::BufferSlice {scratchBuf, ctx.BufferAddress(scratchBuf.Handle())});
    deletionQueue.Enqueue(std::move(scratchBuf));
    return scratchMesh.blasAddress;
}

void RenderContext::DrawDebugTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces, const Material& material) noexcept {
    if (positions.size() != surfaces.size()) {
        ZHLN::Assert(false, "debug vertex positions and surfaces must have the same count");
        return;
    }
    auto* nativeMesh = _impl->geometry.Resolve(_impl->frames.debugMeshIDs[_impl->presenter.frameIndex]);
    if (nativeMesh == nullptr) {
        return;
    }

    constexpr size_t maxPosSize = RenderContext::Impl::kMaxDebugVertices * sizeof(VertexPosition);

    auto mapped = nativeMesh->buffer.Map(_impl->allocator);
    if (!mapped) {
        return;
    }
    char* basePtr = mapped->cast<char>();

    const size_t count = std::min(positions.size(), static_cast<size_t>(RenderContext::Impl::kMaxDebugVertices));
    if (count > 0) {
        std::memcpy(basePtr, positions.data(), count * sizeof(VertexPosition));
        std::memcpy(basePtr + maxPosSize, surfaces.data(), count * sizeof(VertexSurface));
    }
    nativeMesh->vertexCount = static_cast<uint32_t>(count);
    if (nativeMesh->vertexCount == 0) {
        return;
    }

    const BufferID buffer = _impl->frames.debugMeshIDs[_impl->presenter.frameIndex];
    Mesh               debugMesh {
        .positions     = buffer,
        .surfaces = buffer,
        .skin    = BufferID {},
        .indices   = BufferID {},
        .vertexCount   = nativeMesh->vertexCount,
        .indexCount    = 0
    };
    Draw(material, debugMesh, {.transform = Mat4x4::Identity(), .prevTransform = Mat4x4::Identity(), .cullRadius = 10000.0f});
}

auto RenderContext::UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult {
    if (matrices.empty()) return {};
    auto& buffer = _impl->frames.CurrentJointBuffer();
    const auto capacity = buffer.Size() / sizeof(Mat4x4);
    if (offset > capacity || matrices.size() > capacity - offset) {
        return std::unexpected(ErrorCode {RenderFeatureError::JointPaletteOutOfRange});
    }
    auto mapped = buffer.Map(_impl->allocator);
    if (!mapped) return std::unexpected(mapped.error());
    std::memcpy(mapped->cast<Mat4x4>() + offset, matrices.data(), matrices.size_bytes());
    _impl->virtualResources.RecordJointUpdate(offset, matrices);
    return {};
}

auto RenderContext::AllocateJoints(uint32_t count) noexcept -> uint32_t {
    // Never map jointBuffers here: allocation can happen between frames
    // while the GPU still reads in-flight ring slots. Fresh bump ranges are
    // already Identity from InitSkeletalAnimationResources; reused ranges
    // were reset to Identity by ClearRetiringJointRanges() before promotion.
    return _impl->jointAllocator.Allocate(count);
}
void RenderContext::ClearRetiringJointRanges() noexcept {
    auto& allocator = _impl->jointAllocator;
    if (!allocator.HasRetiring()) return;
    auto& buffer = _impl->frames.CurrentJointBuffer();
    if (buffer.Size() == 0) return;
    // CurrentJointBuffer() is GPU-idle here (BeginFrame's WaitSlotIdle):
    // map it once and reset every retiring range not yet cleared in it.
    auto mapped = buffer.Map(_impl->allocator);
    if (!mapped) return;
    auto* dst = mapped->cast<Mat4x4>();
    allocator.ClearRetiringForSlot(_impl->frames.currentJointSlot, FrameResources::kJointBufferRingSize,
                                   [dst](uint32_t offset, uint32_t count) noexcept {
                                       for (uint32_t i = 0; i < count; ++i) dst[offset + i] = Mat4x4::Identity();
                                   });
}
auto RenderContext::RetainJoints(uint32_t offset) noexcept -> bool { return _impl->jointAllocator.Retain(offset); }
void RenderContext::FreeJoints(uint32_t offset, uint32_t count) noexcept {
    if (IsInert()) {
        return;
    }
    if (_impl->jointAllocator.Release(offset, count)) {
        _impl->virtualResources.ClearJointRange(offset, count);
    }
}

auto RenderContext::ExtractVirtualResources() noexcept -> VirtualResourceState {
    VirtualResourceState state = std::move(_impl->virtualResources);
    state.jointAllocator       = std::move(_impl->jointAllocator);
    state.settings             = GetSettings();
    state.hasSettings          = true;
    if (_impl->viewportW > 0U || _impl->viewportH > 0U) {
        state.customViewport = ViewportRect {
            .x      = _impl->viewportX,
            .y      = _impl->viewportY,
            .width  = _impl->viewportW,
            .height = _impl->viewportH,
        };
    }
    return state;
}

auto RenderContext::AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode> {
    state.retainBackups = (_deviceLostPolicy == DeviceLostPolicy::Recover);
    if (state.customViewport.has_value()) {
        SetViewport(*state.customViewport);
    }
    if (state.hasSettings) {
        ApplySettings(state.settings);
    }

    _impl->jointAllocator = std::move(state.jointAllocator);
    if (!state.jointShadow.empty()) {
        for (auto& jointBuffer: _impl->frames.jointBuffers) {
            const size_t capacity = jointBuffer.Size() / sizeof(Mat4x4);
            const size_t count    = std::min(state.jointShadow.size(), capacity);
            if (count == 0U) {
                continue;
            }
            if (auto mapped = jointBuffer.Map(_impl->allocator)) {
                std::memcpy(mapped->cast<Mat4x4>(), state.jointShadow.data(), count * sizeof(Mat4x4));
            }
        }
    }

    const size_t morphVec4Capacity = _impl->morphDeltasBuffer.Size() / (sizeof(float) * 4U);
    if (morphVec4Capacity > 0U) {
        if (auto mapped = _impl->morphDeltasBuffer.Map(_impl->allocator)) {
            float* dst = mapped->cast<float>();
            state.morphDeltas.ForEachLive([dst, morphVec4Capacity](uint32_t offset, std::span<const float> deltas) noexcept {
                const size_t vec4Count = deltas.size() / 4U;
                if (static_cast<size_t>(offset) <= morphVec4Capacity && vec4Count <= morphVec4Capacity - offset) {
                    std::memcpy(dst + static_cast<size_t>(offset) * 4U, deltas.data(), deltas.size_bytes());
                }
            });
        }
    }

    if (!state.buffers.empty()) {
        std::bitset<GeometryManager::BufferCapacity()> reservedSlots;
        for (const auto& [id, rec]: state.buffers) {
            (void)rec;
            const uint32_t slot = GeometryManager::BufferSlotIndex(id);
            if (slot < reservedSlots.size()) {
                reservedSlots.set(slot);
            }
        }
        defer rebuildFreeList([this] { _impl->geometry.RebuildBufferFreeList(); });
        for (BufferID& dbg: _impl->frames.debugMeshIDs) {
            dbg = _impl->geometry.RelocateBufferIf(dbg, [&](uint32_t slot) noexcept {
                return slot < reservedSlots.size() && reservedSlots.test(slot);
            });
        }
        for (const auto& [id, rec]: state.buffers) {
            std::expected<void, ErrorCode> restored;
            if (rec.usage == BufferUsage::SkinScratch) {
                const uint32_t vertexCount = rec.stride == 0U ? 0U : static_cast<uint32_t>(rec.byteSize / rec.stride);
                restored                   = _impl->geometry.CreateSkinnedScratchBufferAt(id, vertexCount);
            } else {
                const std::span<const std::byte> dataView(rec.bytes.data(), rec.bytes.size());
                const uint32_t                   stride =
                    (!dataView.empty() && (rec.stride == 0U || (dataView.size() % rec.stride) != 0U)) ? 1U : rec.stride;
                const GeometryManager::BufferSource source {
                    .bytes          = dataView,
                    .allocationSize = dataView.empty() ? rec.byteSize : 0U,
                    .stride         = stride,
                };
                restored = _impl->geometry.CreateBufferAt(id, source, ToVkBufferUsage(rec.usage, rec.allocatedEmpty));
            }
            if (!restored) {
                if (IsDeviceLost(restored.error())) {
                    return std::unexpected(restored.error());
                }
                kRenderLog.Warn("Virtual restore skipped buffer {}: {}", id, restored.error());
            }
        }
    }

    if (_impl->ctx.RayTracingSupported()) {
        for (const auto& [id, rec]: state.buffers) {
            if (!rec.blas.has_value() || _impl->geometry.Resolve(id) == nullptr) {
                continue;
            }
            const VirtualBlasSpec& blas = *rec.blas;
            if (blas.indices.IsValid() && _impl->geometry.Resolve(blas.indices) == nullptr) {
                continue;
            }
            Mesh mesh {};
            mesh.positions   = id;
            mesh.indices     = blas.indices;
            mesh.vertexCount = blas.vertexCount;
            mesh.indexCount  = blas.indexCount;
            if (auto built = BuildMeshBLAS(mesh); !built) {
                if (IsDeviceLost(built.error())) {
                    return std::unexpected(built.error());
                }
                if (built.error() != RenderFeatureError::FeatureNotSupported) {
                    kRenderLog.Warn("Virtual restore skipped BLAS for buffer {}: {}", id, built.error());
                }
            }
        }
    }

    for (const auto& [id, rec]: state.textures2D) {
        if (auto restored = _impl->UploadTexture2DWithID(id, rec.extent, rec.pixels, rec.format, rec.mips); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped 2D texture {}: {}", id, restored.error());
        }
    }

    for (const auto& [id, rec]: state.textureCubes) {
        std::array<const void*, 6> facePtrs {};
        for (size_t i = 0; i < facePtrs.size(); ++i) {
            facePtrs[i] = rec.faces[i].data();
        }
        if (auto restored = _impl->textureManager.UploadCubeWithID(id, facePtrs.data(), rec.faceSize); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped cube texture {}: {}", id, restored.error());
        }
    }

    for (const auto& [id, rec]: state.renderTextures) {
        if (auto restored = _impl->CreateRenderTextureWithID(id, rec.extent, rec.format); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped render texture {}: {}", id, restored.error());
        }
    }

    for (const auto& [id, desc]: state.materials) {
        auto created = CreateMaterial(desc);
        if (!created) {
            if (IsDeviceLost(created.error())) {
                return std::unexpected(created.error());
            }
            kRenderLog.Warn("Virtual restore skipped material {}: {}", id, created.error());
            continue;
        }
        _impl->RegisterMaterialUnrecorded(id, *created);
    }

    if (state.environment.has_value()) {
        const VirtualEnvironmentRadiance& env = *state.environment;
        const EnvironmentRadianceDesc     desc {
            .rgba         = env.rgba,
            .lightingRgba = env.lightingRgba,
            .diffuseSH    = env.hasDiffuseSH ? std::span<const std::array<float, 3>>(env.diffuseSH) : std::span<const std::array<float, 3>> {},
            .extent       = env.extent,
            .contentHash  = env.contentHash,
            .renderSkybox = env.renderSkybox,
        };
        if (auto restored = _impl->SetEnvironmentRadianceImpl(desc); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped environment radiance: {}", restored.error());
        }
    }

    _impl->virtualResources = std::move(state);
    return {};
}

auto RenderContext::AllocateMorphDeltas(std::span<const float> deltas) -> uint32_t {
    const size_t     vec4Capacity = _impl->morphDeltasBuffer.Size() / (sizeof(float) * 4U);
    ZHLN::MutexGuard guard(_impl->virtualResources.mutex);
    const uint32_t   offset =
        _impl->virtualResources.morphDeltas.Allocate(deltas, vec4Capacity, _impl->virtualResources.retainBackups);
    if (offset == std::numeric_limits<uint32_t>::max()) {
        return UINT32_MAX;
    }
    if (auto mapped = _impl->morphDeltasBuffer.Map(_impl->allocator)) {
        std::memcpy(mapped->cast<float>() + static_cast<size_t>(offset) * 4U, deltas.data(), deltas.size_bytes());
    }
    return offset;
}

void RenderContext::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept {
    if (IsInert() || count == 0U) {
        return;
    }
    const size_t     vec4Capacity = _impl->morphDeltasBuffer.Size() / (sizeof(float) * 4U);
    ZHLN::MutexGuard guard(_impl->virtualResources.mutex);
    _impl->virtualResources.morphDeltas.Free(offset, count, vec4Capacity);
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif

auto RenderContext::SetShadowResolution(uint32_t resolution) -> std::expected<void, ErrorCode> {
    auto* impl = _impl.get();

    return impl->targets.ResizeShadows(resolution).transform([&]() -> void {
        impl->settings.shadows.resolution = resolution;
    });
}

void RenderContext::Impl::ApplySettings(GraphicsSettings incoming) noexcept {
    const QualityLevel previousTier = settings.qualityPreset;

    if (incoming.shadows.resolution != settings.shadows.resolution) {
        if (auto resized = targets.ResizeShadows(incoming.shadows.resolution); resized) {
            settings.shadows.resolution = incoming.shadows.resolution;
        } else if (IsDeviceLost(resized.error())) {
            // A dead device is not a rejected setting: keeping the old resolution and
            // blaming the value would tell the caller the opposite of what happened.
            // Not counted either -- recovery reports the loss.
            kRenderLog.Error("GPU device lost while resizing shadow targets to {}x{}.", incoming.shadows.resolution, incoming.shadows.resolution);
        } else {
            kRenderLog.Warn("failed to resize shadow targets to {}x{}; keeping {}x{}", incoming.shadows.resolution, incoming.shadows.resolution,
                settings.shadows.resolution, settings.shadows.resolution
            );
            incoming.shadows.resolution = settings.shadows.resolution;
        }
    }

    // Stored exactly as given. Which tier this is, if any, is the caller's
    // determination -- the renderer does not re-derive it.
    settings = incoming;

    if (settings.qualityPreset != previousTier) {
        Log("Graphics quality tier: {} -> {}", static_cast<int>(previousTier), static_cast<int>(settings.qualityPreset));
    }
}

void RenderContext::ApplySettings(GraphicsSettings newSettings) noexcept {
    _impl->ApplySettings(newSettings);
}

const GraphicsSettings& RenderContext::GetSettings() const noexcept {
    if (_impl == nullptr || _released) {
        return _cachedSettings;
    }
    return _impl->settings;
}

void RenderContext::SetAAState(AAState state) {
    _impl->settings.antiAliasing = state;
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// The COM door takes buffer handles, so the mesh it describes is assembled here
// and thrown away: what outlives the call is the BLAS, which hangs off the
// position buffer's NativeMesh.
auto RenderContext::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept
    -> RenderResult {
    Mesh mesh;
    mesh.positions   = positions;
    mesh.indices = indices;
    mesh.vertexCount = vertexCount;
    mesh.indexCount  = indexCount;
    return BuildMeshBLAS(mesh);
}

auto RenderContext::BuildMeshBLAS(Mesh& mesh) noexcept -> RenderResult {
    auto& impl = *_impl;
    if (!impl.ctx.RayTracingSupported()) {
        return std::unexpected(RenderFeatureError::FeatureNotSupported);
    }

    auto* posMesh = impl.geometry.Resolve(mesh.positions);
    if (posMesh == nullptr) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }
    auto* indexMesh = mesh.indices != BufferID {} ? impl.geometry.Resolve(mesh.indices) : nullptr;

    const auto geometry = Vk::GeometryView::Triangles<VertexPosition>(posMesh->vboAddress, mesh.vertexCount)
                              .MaybeIndexed((indexMesh != nullptr) ? indexMesh->vboAddress : nullptr, mesh.indexCount);

    const Vk::AccelerationStructureSizes sizes = Vk::GetBLASSizes(impl.ctx.Device(), geometry);

    auto bufferRes = Vk::Buffer::Create(
        impl.allocator, sizes.acceleration_structure_size, Vk::BufferUsage::AccelerationStructureStorage | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!bufferRes) {
        return std::unexpected(bufferRes.error());
    }
    defer _([&] { impl.allocator.DestroyBuffer(*bufferRes); });
    auto  blasResult =
        Vk::CreateAccelerationStructure(impl.ctx.Device(), bufferRes->Handle(), sizes.acceleration_structure_size, Vk::AccelerationStructureType::BottomLevel);
    if (!blasResult) {
        return std::unexpected(blasResult.error());
    }
    Vk::AccelerationStructure blas = std::move(*blasResult);

    auto scratchRes = Vk::Buffer::Create(
        impl.allocator, sizes.build_scratch_size, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::GPUOnly,
        impl.ctx.AccelerationStructureScratchAlignment()
    );
    if (!scratchRes) {
        return std::unexpected(scratchRes.error());
    }
    defer _([&] { impl.allocator.DestroyBuffer(*scratchRes); });

    auto tempPoolRes = Vk::CommandPool<Vk::QueueType::Graphics>::Create(impl.ctx.Device(), impl.ctx.PhysicalInfo().graphicsFamily);
    if (!tempPoolRes) [[unlikely]] {
        return std::unexpected(tempPoolRes.error());
    }
    auto tempPool  = std::move(*tempPoolRes);
    auto allocated = tempPool.Allocate(1);
    if (!allocated) {
        return std::unexpected(allocated.error());
    }
    auto recording = Vk::CommandRecorder::Begin(tempPool[0]);
    if (!recording) {
        return std::unexpected(recording.error());
    }
    auto* const cmd = recording->Handle();
    impl.geometry.RecordPendingUpdates(cmd);
    Vk::MemoryBarrier::TransferToAccelerationStructureBuild().Record(cmd);
    Vk::BuildBLAS(cmd, geometry, blas.Get(), Vk::BufferSlice {*scratchRes, impl.ctx.BufferAddress(scratchRes->Handle())});
    auto executable = std::move(*recording).End();
    if (!executable) {
        return std::unexpected(executable.error());
    }

    auto submitted = Vk::SubmitAndWait(
        impl.ctx.GraphicsQueue(), std::move(*executable), impl.transferRingBuffer.GetSemaphore(), impl.transferRingBuffer.GetCurrentValue(),
        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
    );
    if (!submitted) {
        if (!IsDeviceLost(submitted.error())) {
            vkQueueWaitIdle(impl.ctx.GraphicsQueue());
        }
        return std::unexpected(submitted.error());
    }

    impl.deletionQueue.EnqueueAccelerationStructure(impl.ctx.Device(), std::move(posMesh->blas));
    impl.deletionQueue.Enqueue(std::move(posMesh->blasBuffer));
    posMesh->blasAddress = Vk::DeviceAddress<> {Vk::GetAccelerationStructureAddress(impl.ctx.Device(), blas.Get())};
    posMesh->blasBuffer  = std::move(*bufferRes);
    posMesh->blas        = std::move(blas);
    impl.virtualResources.RecordBufferBLAS(mesh.positions, mesh.indices, mesh.vertexCount, mesh.indexCount);
    return {};
}

enum class FrameCaptureError : uint8_t {
    DestinationNotRecorded ZHLN_ANNOTATION(ZHLN::Description<"No completed frame was drawn into the presentation target"> {}) = 1,
};

auto RenderContext::CaptureFrame() noexcept -> std::expected<CapturedFrame, ErrorCode> {
    auto* const impl = _impl.get();

    // -------------------------------------------------------------------------
    // Path A: the presentation target, when there is one to read back
    // -------------------------------------------------------------------------
    if (!impl->presenter.swapchain.Valid()) {
        const auto dest = impl->destinations.Find(impl->presentationTarget);
        if (impl->frameOpen || !dest || !dest->acquired || !dest->acquired->drawn) {
            return std::unexpected(FrameCaptureError::DestinationNotRecorded);
        }

        const auto&   frameImage   = *dest->acquired;
        VkImage       source       = frameImage.image.Handle();
        VkExtent2D    extent       = frameImage.image.Extent2D();
        VkImageLayout sourceLayout = Vk::ToVkImageLayout(frameImage.layout);

        const auto imageBytes = static_cast<size_t>(extent.width) * extent.height * 4u;

        auto stagingRes = Vk::Buffer::Create(impl->allocator, imageBytes, Vk::BufferUsage::TransferDst, Vk::MemoryUsage::GPUToCPU);
        if (!stagingRes) {
            return std::unexpected(stagingRes.error());
        }
        auto  stagingBuffer = std::move(*stagingRes);
        defer _([&] { impl->allocator.DestroyBuffer(stagingBuffer); });

        if (auto immediate = Vk::ExecuteImmediate(
                impl->ctx, impl->graphicsCmdRing,
                [&](VkCommandBuffer cmd) -> void {
                    frameImage.image.Transition(
                        cmd,
                        sourceLayout,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT
                    );

                    Vk::CopyImageToBuffer(cmd, source, stagingBuffer.Handle(), extent);

                    frameImage.image.Transition(
                        cmd,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
                    );
                }
            );
            !immediate) [[unlikely]] {
            // A loss is not this site's line to write: recovery reports it once.
            // What belongs here is the failure that is *not* a loss, with this
            // site's name and its own code.
            if (!IsDeviceLost(immediate.error())) {
                kRenderLog.Warn("CaptureFrame: scene color transition failed ({}).", immediate.error());
            }
            return std::unexpected(AsFrameError(immediate.error()));
        }

        auto mapped = stagingBuffer.Map(impl->allocator);
        if (!mapped) {
            return std::unexpected(mapped.error());
        }

        const auto* const rgba   = mapped->cast<const uint8_t>();
        const size_t      pixels = static_cast<size_t>(extent.width) * extent.height;

        CapturedFrame result {
            .extent = {extent.width, extent.height},
            .format = PixelFormat::Rgba8,
            .pixels = std::vector<uint8_t>(rgba, rgba + imageBytes),
        };

        uint64_t lumaSum = 0;
        for (size_t i = 0; i < pixels; ++i) {
            const uint8_t r = rgba[(i * 4) + 0];
            const uint8_t g = rgba[(i * 4) + 1];
            const uint8_t b = rgba[(i * 4) + 2];
            if (rgba[(i * 4) + 3] == 0) {
                ++result.metrics.transparentPixels;
            }

            const uint32_t luma = (2126u * static_cast<uint32_t>(r) + 7152u * static_cast<uint32_t>(g) + 722u * static_cast<uint32_t>(b)) / 10000u;
            lumaSum += luma;
            result.metrics.litPixels += luma > 8u ? 1u : 0u;
        }
        result.metrics.meanLuma = pixels == 0 ? 0.0 : static_cast<double>(lumaSum) / static_cast<double>(pixels);
        return result;
    }

    // -------------------------------------------------------------------------
    // Path B: the HDR scene color, tone-mapped for display
    // -------------------------------------------------------------------------
    const auto   extent     = impl->graphResources.hdrSceneColor.extent;
    const size_t imageBytes = static_cast<size_t>(extent.width) * extent.height * sizeof(uint16_t) * 4;

    auto stagingRes = Vk::Buffer::Create(impl->allocator, imageBytes, Vk::BufferUsage::TransferDst, Vk::MemoryUsage::GPUToCPU);
    if (!stagingRes) {
        return std::unexpected(stagingRes.error());
    }
    auto  stagingBuffer = std::move(*stagingRes);
    defer _([&] { impl->allocator.DestroyBuffer(stagingBuffer); });

    if (auto immediate = Vk::ExecuteImmediate(
            impl->ctx, impl->graphicsCmdRing,
            [&](VkCommandBuffer cmd) -> void {
                const auto& hdrTarget = impl->graphResources.hdrSceneColor;
                hdrTarget.Transition<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL>(cmd);
                Vk::CopyImageToBuffer(cmd, hdrTarget.image.Handle(), stagingBuffer.Handle(), extent);
                hdrTarget.Transition<VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
            }
        );
        !immediate) [[unlikely]] {
        if (!IsDeviceLost(immediate.error())) {
            kRenderLog.Warn("CaptureFrame: HDR scene color copy failed ({}).", immediate.error());
        }
        return std::unexpected(AsFrameError(immediate.error()));
    }

    auto mapped = stagingBuffer.Map(impl->allocator);
    if (!mapped) {
        return std::unexpected(mapped.error());
    }

    const auto* const halfFloats   = mapped->cast<const uint16_t>();
    const bool        isFullBright = impl->currentUniforms.fullBright != 0;
    const size_t      pixels       = static_cast<size_t>(extent.width) * extent.height;

    CapturedFrame result {
        .extent = {extent.width, extent.height},
        .format = PixelFormat::Rgb8,
        .pixels = std::vector<uint8_t>(pixels * 3),
    };

    // The display transform belongs to the renderer, not to the encoder: whether
    // the tone curve applies is a renderer uniform. What the caller receives is
    // already display-referred, so every consumer sees the same image. The curve
    // itself lives in CapturedFrame.hpp so a caller re-encoding a raw frame
    // cannot land on a different one.
    // NaN (a half-float readback can hold one) has no ordering, so it is
    // answered before the clamp rather than cast through it.
    const auto quantize = [](float v) noexcept -> uint8_t {
        if (!(v > 0.0f)) {
            return 0;
        }
        return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f);
    };

    uint64_t lumaSum = 0;
    for (size_t i = 0; i < pixels; ++i) {
        float r = Math::HalfToFloat(halfFloats[(i * 4) + 0]);
        float g = Math::HalfToFloat(halfFloats[(i * 4) + 1]);
        float b = Math::HalfToFloat(halfFloats[(i * 4) + 2]);

        if (!isFullBright) {
            r = Math::AcesFilm(r * kCaptureExposure);
            g = Math::AcesFilm(g * kCaptureExposure);
            b = Math::AcesFilm(b * kCaptureExposure);
        }

        const uint8_t red   = quantize(r);
        const uint8_t green = quantize(g);
        const uint8_t blue  = quantize(b);

        result.pixels[(i * 3) + 0] = red;
        result.pixels[(i * 3) + 1] = green;
        result.pixels[(i * 3) + 2] = blue;

        const uint32_t luma = (2126u * static_cast<uint32_t>(red) + 7152u * static_cast<uint32_t>(green) + 722u * static_cast<uint32_t>(blue)) / 10000u;
        lumaSum += luma;
        result.metrics.litPixels += luma > 8u ? 1u : 0u;
    }
    result.metrics.meanLuma = pixels == 0 ? 0.0 : static_cast<double>(lumaSum) / static_cast<double>(pixels);
    return result;
}

auto RenderContext::ProvokeDeviceLost() -> std::expected<void, ErrorCode> {
    if (IsInert()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    auto provoked = _impl->ProvokeDeviceLostInternal();
    if (!provoked) [[unlikely]] {
        // Returned, not narrated: the recovery path reports the loss once it acts
        // on it, and a caller that fails here propagates the same code up to the
        // frame boundary, which is where it gets said.
        NoteError(provoked.error());
        return std::unexpected(AsFrameError(provoked.error()));
    }
    return {};
}

} // namespace ZHLN::Renderer
