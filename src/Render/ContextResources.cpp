// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Presentation/Target.hpp"
#include "Render/Context.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/GPUPack.hpp"
#include "Render/Log.hpp"
#include "Render/Passes/Forward/Forward.hpp"
#include "Render/Passes/GBuffer/Base.hpp"
#include "Render/PipelineFormats.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/Resources.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/Session.hpp"
#include <Core/EngineLog.hpp>
#include <Core/ErrorCode.hpp>
#include <Core/Ranges.hpp>
#include <Render/Outcome.hpp>
#include <Zahlen/Core/Math.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ZHLN::Renderer {

enum class BlueNoiseError : uint8_t {
    UnexpectedLayout ZHLN_ANNOTATION(ZHLN::Description<"Blue noise blob is not a whole square of 8-bit RGBA texels"> {}) = 1,
};


void ResourceStore::Release() noexcept {
    geometry.RetireAll();
    pipelines.RetireAll();
    textureManager.Reset();
    renderTextures.clear();
    // morphDeltasBuffer is a slab span: Device releases the slab pages.
}

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer {

namespace {
inline constexpr uint64_t kEmitterStorageIdleFrameLimit = 120;
}

auto Context::GetGPUMaterial(MaterialID id) const noexcept -> std::optional<Material> {
    if (const auto found = _session->resources.geometry.FindMaterial(id)) {
        return *found;
    }
    return std::nullopt;
}

void ResourceStore::RegisterMaterialUnrecorded(MaterialID id, Material mat) noexcept {
    if (id == MaterialID {}) {
        return;
    }
    // Retain incoming textures before releasing replaced textures so shared
    // slots never transiently drop to zero.
    mat.ForEachTexture([this](TextureID tex) noexcept {
        textureManager.Retain(tex);
    });
    PipelineID              oldPipeline {};
    PipelineID              oldPrePassPipeline {};
    std::optional<Material> oldMaterial;
    if (const auto existing = geometry.FindMaterial(id)) {
        oldMaterial        = *existing;
        oldPipeline        = existing->pipeline;
        oldPrePassPipeline = existing->prePassPipeline;
    }
    geometry.RegisterMaterial(id, mat);
    if (oldMaterial) {
        oldMaterial->ForEachTexture([this](TextureID tex) noexcept {
            if (textureManager.Release(tex)) {
                if (const auto rt = renderTextures.find(tex); rt != renderTextures.end()) {
                    device.deletionQueue.EnqueueAttachmentView(device.ctx.Device(), std::move(rt->second.attachmentView));
                    renderTextures.erase(rt);
                }
                virtualResources.EraseTexture(tex);
            }
        });
    }
    if (oldPipeline != PipelineID {} && oldPipeline != mat.pipeline && !geometry.ReferencesPipeline(oldPipeline)) {
        pipelines.Destroy(oldPipeline);
    }
    if (oldPrePassPipeline != PipelineID {} && oldPrePassPipeline != mat.prePassPipeline &&
        !geometry.ReferencesPipeline(oldPrePassPipeline)) {
        pipelines.Destroy(oldPrePassPipeline);
    }
}

void Context::RegisterGPUMaterial(MaterialID id, Material mat) noexcept {
    if (id == MaterialID {}) {
        return;
    }
    _session->resources.RegisterMaterialUnrecorded(id, mat);
    _session->resources.virtualResources.RecordMaterial(id, MaterialToBuildDesc(mat));
}

void Context::RetainGPUMaterial(MaterialID id) noexcept {
    if (IsInert() || id == MaterialID {}) {
        return;
    }
    (void)_session->resources.geometry.RetainMaterial(id);
}

void Context::UnregisterGPUMaterial(MaterialID id) noexcept {
    if (IsInert()) {
        return;
    }
    if (const auto removed = _session->resources.geometry.UnregisterMaterial(id)) {
        _session->resources.virtualResources.EraseMaterial(id);
        removed->ForEachTexture([this](TextureID tex) noexcept {
            if (_session->resources.textureManager.Release(tex)) {
                if (const auto rt = _session->resources.renderTextures.find(tex); rt != _session->resources.renderTextures.end()) {
                    _session->device.deletionQueue.EnqueueAttachmentView(_session->device.ctx.Device(), std::move(rt->second.attachmentView));
                    _session->resources.renderTextures.erase(rt);
                }
                _session->resources.virtualResources.EraseTexture(tex);
            }
        });
        if (removed->pipeline != PipelineID {} && !_session->resources.geometry.ReferencesPipeline(removed->pipeline)) {
            _session->resources.pipelines.Destroy(removed->pipeline);
        }
        if (removed->prePassPipeline != PipelineID {} && !_session->resources.geometry.ReferencesPipeline(removed->prePassPipeline)) {
            _session->resources.pipelines.Destroy(removed->prePassPipeline);
        }
    }
}

void FrameExecution::EvictInactiveEmitters() noexcept {
    const auto evict = [this](auto& emitters) {
        std::vector<uint64_t> idleEmitters;
        emitters.ForEach([this, &idleEmitters](const uint64_t& emitterId, const auto& storage) {
            if (frameSerial >= storage.lastSeenFrame && frameSerial - storage.lastSeenFrame >= kEmitterStorageIdleFrameLimit) {
                idleEmitters.push_back(emitterId);
            }
        });

        for (const uint64_t emitterId: idleEmitters) {
            if (auto storage = emitters.Find(emitterId)) {
                device.RetireDynamic(storage->buffer, frameSerial);
                emitters.Erase(emitterId);
            }
        }
    };
    evict(particleEmitters);
    evict(meshParticleEmitters);
}

void FrameExecution::ClearEmitterBuffers() noexcept {
    const auto retire = [this](auto& emitters) {
        emitters.ForEach([this](const uint64_t&, auto& storage) { device.RetireDynamic(storage.buffer, frameSerial); });
        emitters.Clear();
    };
    retire(particleEmitters);
    retire(meshParticleEmitters);
    for (auto& slot: billboardSlots) {
        for (auto& buffer: slot.buffers) {
            device.RetireDynamic(buffer, frameSerial);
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

auto Context::CreateBuffer(Render::Buffer desc) -> BufferID {
    if (desc.usage == BufferUsage::SkinScratch) {
        const size_t   byteSize    = desc.data.empty() ? desc.size : desc.data.size_bytes();
        const uint32_t vertexCount = desc.stride == 0 ? 0U : static_cast<uint32_t>(byteSize / desc.stride);
        const BufferID id          = _session->resources.geometry.CreateSkinnedScratchBuffer(vertexCount);
        if (id) {
            _session->resources.virtualResources.RecordBuffer(id, desc.usage, byteSize, desc.stride, {});
        }
        return id;
    }

    const Vk::BufferUsage         vkUsage = ToVkBufferUsage(desc.usage, desc.data.empty());
    GeometryManager::BufferSource source {
        .bytes          = desc.data,
        .allocationSize = desc.data.empty() ? desc.size : 0,
        .stride         = desc.stride,
    };
    const BufferID id = _session->resources.geometry.CreateBuffer(source, vkUsage).value_or(BufferID {});
    if (id) {
        _session->resources.virtualResources.RecordBuffer(id, desc.usage, source.TotalSize(), desc.stride, desc.data);
    }
    return id;
}

auto Context::CreateMeshletBuffer(std::span<const Render::Meshlet> meshlets) -> BufferID {
    if (meshlets.empty()) {
        return BufferID {};
    }
    std::vector<GPUMeshlet> packed(meshlets.size());
    for (size_t i = 0; i < meshlets.size(); ++i) {
        packed[i] = GPUPack::PackMeshlet(meshlets[i]);
    }
    return CreateBuffer<BufferUsage::Storage>(packed);
}

auto Context::UploadMeshlets(const MeshletBuildResult& built) -> MeshletStreams {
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

void Context::SubmitParticleEmitter(
    const uint64_t             emitterId,
    const uint32_t             maxParticles,
    const Particles::Emitter& desc,
    const TextureID        texture,
    const bool                 additive
) {
    const Vk::DeviceAddress<> particleBuffer = _session->frame.EnsureEmitterStorage(_session->frame.particleEmitters, emitterId, maxParticles);
    if (!particleBuffer) {
        return;
    }

    const uint32_t textureIndex = _session->resources.textureManager.GetBindlessIndex(texture);
    _session->frame.queues.ParticleEmitters().push_back(
        {.particleBuffer = particleBuffer, .maxParticles = maxParticles, .params = GPUPack::PackParticleEmitter(desc, textureIndex, additive ? 1u : 0u)}
    );
}

void Context::SubmitMeshParticleEmitter(
    const uint64_t                 emitterId,
    const uint32_t                 maxParticles,
    const Particles::MeshEmitter& desc,
    const MeshBuffers&             mesh,
    const MaterialID               mat
) {
    const Vk::DeviceAddress<> particleBuffer = _session->frame.EnsureEmitterStorage(_session->frame.meshParticleEmitters, emitterId, maxParticles);
    if (!particleBuffer) {
        return;
    }

    _session->frame.queues.MeshParticleEmitters().push_back(
        {.particleBuffer = particleBuffer, .maxParticles = maxParticles, .params = GPUPack::PackMeshParticleEmitter(desc), .mesh = mesh, .materialAsset = mat}
    );
}

void Context::DrawBillboards(TextureID texture, std::span<const BillboardQuad> billboards, bool additive) {
    if (billboards.empty()) {
        return;
    }

    const uint32_t serial = _session->frame.billboardSerial++;

    const uint32_t textureIndex = _session->resources.textureManager.GetBindlessIndex(texture);
    const uint32_t blendMode    = additive ? 1u : 0u;

    // Group by facing so each draw gets one alignment. Iterating the host enum
    // itself keeps the ordinals the renderer's business: a fourth alignment only
    // has to be named here and in ToGpuParticleAlignment.
    constexpr ParticleAlignment kAlignments[] = {
        ParticleAlignment::CameraBillboard, ParticleAlignment::VelocityStretched, ParticleAlignment::GroundFlat
    };
    for (const ParticleAlignment alignment: kAlignments) {
        _session->frame.billboardStaging.clear();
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
            _session->frame.billboardStaging.push_back(packed);
        }

        const auto count = static_cast<uint32_t>(_session->frame.billboardStaging.size());
        if (count == 0) {
            continue;
        }

        FrameExecution::BillboardSlot* group = nullptr;
        for (auto& candidate: _session->frame.billboardSlots) {
            if (candidate.textureIndex == textureIndex && candidate.blendMode == blendMode && candidate.alignment == alignment && candidate.serial == serial) {
                group = &candidate;
                break;
            }
        }
        if (group == nullptr) {
            _session->frame.billboardSlots.push_back({.textureIndex = textureIndex, .blendMode = blendMode, .alignment = alignment, .serial = serial});
            group = &_session->frame.billboardSlots.back();
        }

        const uint32_t          frameSlot = Vk::FrameSlot(_session->presentation.presenter.frameIndex);
        Vk::BufferSpan<Particle>& slotBuf = group->buffers[frameSlot];

        // The buffer says how much room it has, so the slot keeps no capacity of its
        // own: too small means replace it, and a failed replacement leaves nothing
        // behind that claims to be big enough.
        if (slotBuf.Count() < count) {
            auto created = _session->device.AllocateDynamic<Particle>(
                count, Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex | Vk::BufferUsage::ShaderDeviceAddress,
                Vk::MemoryUsage::CPUToGPU, Vk::QueueSharing::AnyQueue
            );
            if (!created) {
                continue;
            }
            _session->device.RetireDynamic(slotBuf, _session->frame.frameSerial);
            slotBuf = *created;
        }
        if (!slotBuf.Valid()) {
            continue;
        }

        // Written straight into the frame's own mapping: billboards are rebuilt from
        // scratch every frame, so there is nothing to preserve, nothing to clear, and
        // no reason to stage anything into a buffer this renderer owns.
        auto mapped = slotBuf.Map(_session->device.allocator);
        if (!mapped) [[unlikely]] {
            continue;
        }
        std::memcpy(mapped->Data(), _session->frame.billboardStaging.data(), static_cast<size_t>(count) * sizeof(Particle));

        _session->frame.queues.ParticleEmitters().push_back(
            {.particleBuffer = slotBuf.Address(),
             .maxParticles   = count,
             .params         = {.textureIndex = textureIndex, .alignment = GPUPack::ToGpuParticleAlignment(alignment), .blendMode = blendMode},
             .simulate       = false}
        );
    }
}


PipelineStatsCapture Context::CapturePipelineStats() noexcept {
    if (!_session->device.diagnostics.gpuProfiler.PipelineStatsAvailable()) {
        return {};
    }
    _session->device.diagnostics.pendingPipelineCounters = {};
    _session->device.diagnostics.gpuProfiler.SetPipelineStatsEnabled(true);
    return PipelineStatsCapture {&_session->device};
}

PipelineStatsCapture::PipelineStatsCapture(PipelineStatsCapture&& other) noexcept: _device(std::exchange(other._device, nullptr)) {
}

auto PipelineStatsCapture::operator=(PipelineStatsCapture&& other) noexcept -> PipelineStatsCapture& {
    if (this != &other) {
        if (_device != nullptr) {
            _device->diagnostics.gpuProfiler.SetPipelineStatsEnabled(false);
        }
        _device = std::exchange(other._device, nullptr);
    }
    return *this;
}

PipelineStatsCapture::~PipelineStatsCapture() noexcept {
    if (_device != nullptr) {
        _device->diagnostics.gpuProfiler.SetPipelineStatsEnabled(false);
    }
}

GpuPipelineCounters PipelineStatsCapture::Consume() noexcept {
    if (_device == nullptr) {
        return {};
    }
    return std::exchange(_device->diagnostics.pendingPipelineCounters, GpuPipelineCounters {});
}

auto Context::GetInfo() const noexcept -> RenderInfo {
    if (_session == nullptr || _released) {
        return _cachedInfo;
    }
    const auto&        props      = _session->device.ctx.PhysicalInfo().properties.properties;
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
        .rendererName         = _session->device.appName,
        .gpuName              = props.deviceName,
        .deviceType           = deviceType,
        .presentationMode     = _session->presentation.presentationMode,
        .pacingPolicy         = _session->presentation.presenter.GetPresentTiming().policy,
        .meshShadingSupported = _session->device.ctx.MeshShadersSupported(),
        .meshShadingActive    = _session->device.MeshShadingActive(),
        .rayTracingSupported  = _session->device.ctx.RayTracingSupported(),
    };
}

auto Context::GetFrameIndex() const noexcept -> uint32_t {
    return _session->presentation.presenter.frameIndex;
}

auto Context::GetFrameSerial() const noexcept -> uint64_t {
    return _session->frame.frameSerial;
}

auto Context::GetPacedDeltaTime() const noexcept -> std::optional<float> {
    return _session->presentation.presenter.GetPacedDeltaTime();
}

auto Context::GetPresentTiming() const noexcept -> PresentTimingMetrics {
    return _session->presentation.presenter.GetPresentTiming();
}

void Context::SetResolution(Extent2D res) {
    if (res.width > 0 && res.height > 0 && _session->presentation.presentationTarget.IsHeadless()) {
        _session->presentation.presentationTarget.SetFramebufferExtent(res.width, res.height);
    }
    _session->frame.frameState.resized = true;
}

void Context::SetViewport(const ViewportRect& rect) noexcept {
    _session->presentation.viewportX = rect.x;
    _session->presentation.viewportY = rect.y;
    _session->presentation.viewportW = rect.width;
    _session->presentation.viewportH = rect.height;
}

auto Context::GetViewport() const noexcept -> ViewportRect {
    // Camera projection precedes the first BeginFrame, which lazily allocates
    // sceneColor. Use the actual target extent until those graph resources
    // exist; otherwise the first camera frame silently keeps identity matrices.
    const auto& extent = _session->frame.targets.Graph().sceneColor.extent;
    if (extent.width == 0 || extent.height == 0) {
        const auto fb = _session->presentation.presentationTarget.GetFramebufferExtent();
        if (_session->presentation.viewportW <= 1 || _session->presentation.viewportH <= 1)
            return {.x = 0, .y = 0, .width = fb.width, .height = fb.height};
        const auto x = std::min(_session->presentation.viewportX, fb.width);
        const auto y = std::min(_session->presentation.viewportY, fb.height);
        return {.x = x, .y = y, .width = std::min(_session->presentation.viewportW, fb.width - x), .height = std::min(_session->presentation.viewportH, fb.height - y)};
    }
    const VkViewport vp = _session->presentation.EffectiveViewport(_session->frame.targets);
    return ViewportRect {
        .x      = static_cast<uint32_t>(vp.x),
        .y      = static_cast<uint32_t>(vp.y),
        .width  = static_cast<uint32_t>(vp.width),
        .height = static_cast<uint32_t>(vp.height),
    };
}

auto Context::GetViewportAspect() const noexcept -> float {
    const ViewportRect vp = GetViewport();
    if (vp.height == 0) {
        return 1.0f;
    }
    return static_cast<float>(vp.width) / static_cast<float>(vp.height);
}

void Context::RetainBuffer(BufferID handle) noexcept {
    if (IsInert() || !handle.IsValid()) {
        return;
    }
    (void)_session->resources.geometry.RetainBuffer(handle);
}

void Context::DestroyBuffer(BufferID handle) {
    if (IsInert()) {
        return;
    }
    if (_session->resources.geometry.Destroy(handle)) {
        _session->resources.virtualResources.EraseBuffer(handle);
    }
}

auto Context::UpdateBuffer(BufferID handle, std::span<const std::byte> bytes) noexcept -> std::expected<void, ErrorCode> {
    auto updated = _session->resources.geometry.Update(handle, bytes.data(), bytes.size());
    if (updated) {
        _session->resources.virtualResources.UpdateBuffer(handle, bytes);
    }
    return updated;
}

static_assert(ActiveGBuffer::count == 4, "The compact deferred path owns SceneColor, Velocity, NormRough and the BakedMask ownership field only.");
static_assert(ActiveGBuffer::array[3] == VK_FORMAT_R8_UINT, "The baked-light ownership field is one R8 lane of bits, not a weight.");
static_assert(Vk::PassAttachmentFormats<Passes::GBufferBase>::depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT);
static_assert(Vk::PassAttachmentFormats<Passes::Forward>::color_count == 1);
static_assert(Vk::PassAttachmentFormats<Passes::Forward>::color_formats[0] == VK_FORMAT_R16G16B16A16_SFLOAT);
static_assert(Vk::PassAttachmentFormats<Passes::Forward>::depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT);

auto Context::CreateMaterial(const MaterialBuildDesc& desc) -> std::expected<Material, ErrorCode> {
    const bool transmission  = !desc.unlit && desc.transmissionFactor > 0.0f;
    const bool hasClearcoat  = !desc.unlit && (desc.clearcoatFactor > 1.0f / 255.0f || desc.clearcoatMap != TextureID {} ||
                                               desc.clearcoatRoughnessMap != TextureID {} || desc.clearcoatNormalMap != TextureID {});
    const bool hasAnisotropy = !desc.unlit && (desc.anisotropyStrength > 1.0f / 255.0f || desc.anisotropyMap != TextureID {});
    const bool hasSheen      = !desc.unlit &&
                               (desc.sheenColorFactor.x > 1.0f / 255.0f || desc.sheenColorFactor.y > 1.0f / 255.0f || desc.sheenColorFactor.z > 1.0f / 255.0f ||
                                desc.sheenColorMap != TextureID {} || desc.sheenRoughnessMap != TextureID {});
    // Keep full material evaluation for these paths in Forward.
    // Emission is deliberately not a forward-only feature: lit emitters retain
    // the deferred normal/AO/velocity path and get their radiance composited
    // additively into LightingGI before the reflection pass.
    const bool forwardOnly = desc.unlit || hasClearcoat || hasAnisotropy || hasSheen || desc.specularEnabled;
    const bool forward     = desc.alphaBlend || desc.additiveBlend || desc.alphaMode == 2 || transmission || forwardOnly;
    const bool alphaBlend  = !desc.additiveBlend && (desc.alphaBlend || desc.alphaMode == 2 || transmission);
    const bool depthWrite  = !transmission && forwardOnly && !alphaBlend && !desc.additiveBlend;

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

    // The family names its own pass contract and shader sets, so the branch says
    // which family builds this material and nothing else.
    std::expected<Material, ErrorCode> mat_res =
        forward ? _session->resources.pipelines.CreateMaterial<MaterialFamilies::Forward>(flags)
                : _session->resources.pipelines.CreateMaterial<MaterialFamilies::Deferred>(flags);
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

auto Context::CreateTexture(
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
            auto uploaded = _session->resources.textureManager.UploadUnnamed(
                pixels.data(), extent.width, extent.height, Rgba8Format(format == TextureFormat::RGBA8_SRGB), generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _session->resources.virtualResources.RecordTexture2D(*uploaded, extent, format, mips, pixels);
            }
            return uploaded;
        }
        case TextureFormat::RGBA16F: {
            auto uploaded = _session->resources.textureManager.UploadUnnamed(
                pixels.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _session->resources.virtualResources.RecordTexture2D(*uploaded, extent, format, mips, pixels);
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
            auto uploaded = _session->resources.textureManager.UploadUnnamed(
                halfs.data(), extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT, generateMips
            );
            if (uploaded && uploaded->IsValid()) {
                _session->resources.virtualResources.RecordTexture2D(
                    *uploaded, extent, TextureFormat::RGBA16F, mips, std::as_bytes(std::span<const uint16_t>(halfs))
                );
            }
            return uploaded;
        }
    }
    return std::unexpected(TextureDataError::UnsupportedFormat);
}

auto Context::CreateTextureCube(std::array<std::span<const std::byte>, 6> faces, uint32_t faceSize) -> std::expected<TextureID, ErrorCode> {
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
    auto uploaded = _session->resources.textureManager.UploadCube(faceData.data(), faceSize);
    if (uploaded && uploaded->IsValid()) {
        _session->resources.virtualResources.RecordTextureCube(*uploaded, faceSize, faces);
    }
    return uploaded;
}

auto ResourceStore::UploadTexture2DWithID(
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

void Context::RetainTexture(TextureID handle) noexcept {
    if (IsInert()) {
        return;
    }
    _session->resources.textureManager.Retain(handle);
}

void Context::UnloadTexture(TextureID handle) {
    if (IsInert()) {
        return;
    }
    if (_session->resources.textureManager.Unload(handle)) {
        _session->resources.virtualResources.EraseTexture(handle);
    } else {
        _session->resources.virtualResources.MarkTextureExternalReleased(handle);
    }
}

auto SceneBindings::InitializeBlueNoiseTexture(ResourceStore& resources) -> std::expected<void, ErrorCode> {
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
    auto       imageRes    = Vk::Image::Create(device.allocator, imageConfig);
    if (!imageRes) {
        return std::unexpected(imageRes.error());
    }

    Vk::Image           image = std::move(*imageRes);
    defer               _([&] { device.allocator.DestroyImage(image); });
    const Vk::ImageView view    = image.View();
    auto                staging = device.stagingRingBuffer.Allocate(bytes);
    if (!staging) {
        return std::unexpected(staging.error());
    }
    std::memcpy(staging->mappedData, Resource::blue_noise_rgba.data(), bytes);

    if (auto immediate = Vk::ExecuteImmediate(
            device.graphicsCmdRing, device.stagingRingBuffer,
            [&](VkCommandBuffer cmd) {
                view.DiscardTo<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL>(cmd);

                const VkBufferImageCopy2 region = {
                    .sType             = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                    .pNext             = nullptr,
                    .bufferOffset      = staging->slice.offset,
                    .bufferRowLength   = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource  = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1},
                    .imageOffset       = {},
                    .imageExtent       = {w, h, 1},
                };
                Vk::CopyBufferToImage(cmd, staging->slice.buffer, image.Handle(), region);
                view.Transition<VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
            }
        );
        !immediate) [[unlikely]] {
        return std::unexpected(immediate.error());
    }

    Vk::Debug::SetImageName(device.ctx, image.Handle(), "BlueNoise.LDR_RGBA_0");

    blueNoiseSampler  = Vk::Sampler::NearestRepeat().WithoutMips();
    auto blueNoiseIdx = resources.textureManager.Adopt(std::move(image), view);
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

    const auto geometry = Vk::GeometryView::Triangles<VertexPosition>(scratchMesh.buffer.Address(), scratchMesh.vertexCount)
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
            // CreateAccelerationStructure owns this domain, so a success that
            // still hands back an unusable handle reports through it.
            allocator.DestroyBuffer(scratchMesh.blasBuffer);
            return std::unexpected(Vk::RaytracingError::AccelerationStructureCreationFailed);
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
    // The scratch buffer was created with ShaderDeviceAddress, so the slice reads the
    // address it captured; nothing here restates it.
    Vk::BuildBLAS(cmd, geometry, scratchMesh.blas.Get(), Vk::BufferSlice {scratchBuf});
    deletionQueue.Enqueue(std::move(scratchBuf));
    return scratchMesh.blasAddress;
}

auto Context::UpdateJointMatrices(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) -> RenderResult {
    if (matrices.empty()) return {};
    auto&      buffer   = _session->frame.frames.CurrentJointBuffer();
    const auto capacity = buffer.Count();
    if (offset > capacity || matrices.size() > capacity - offset) {
        return std::unexpected(ErrorCode {RenderFeatureError::JointPaletteOutOfRange});
    }
    auto mapped = buffer.Map(_session->device.allocator);
    if (!mapped) return std::unexpected(mapped.error());
    std::memcpy(mapped->Data() + offset, matrices.data(), matrices.size_bytes());
    _session->resources.virtualResources.RecordJointUpdate(offset, matrices);
    return {};
}

auto Context::AllocateJoints(uint32_t count) noexcept -> uint32_t {
    // Never map jointBuffers here: allocation can happen between frames
    // while the GPU still reads in-flight ring slots. Fresh bump ranges are
    // already Identity from InitSkeletalAnimationResources; reused ranges
    // were reset to Identity by ClearRetiringJointRanges() before promotion.
    return _session->resources.jointAllocator.Allocate(count);
}
void Context::ClearRetiringJointRanges() noexcept {
    if (_session != nullptr) {
        _session->ClearRetiringJointRanges();
    }
}
auto Context::RetainJoints(uint32_t offset) noexcept -> bool { return _session->resources.jointAllocator.Retain(offset); }
void Context::FreeJoints(uint32_t offset, uint32_t count) noexcept {
    if (IsInert()) {
        return;
    }
    if (_session->resources.jointAllocator.Release(offset, count)) {
        _session->resources.virtualResources.ClearJointRange(offset, count);
    }
}

auto Context::ExtractVirtualResources() noexcept -> VirtualResourceState {
    VirtualResourceState state = std::move(_session->resources.virtualResources);
    state.jointAllocator       = std::move(_session->resources.jointAllocator);
    state.settings             = GetSettings();
    state.hasSettings          = true;
    if (_session->presentation.viewportW > 0U || _session->presentation.viewportH > 0U) {
        state.customViewport = ViewportRect {
            .x      = _session->presentation.viewportX,
            .y      = _session->presentation.viewportY,
            .width  = _session->presentation.viewportW,
            .height = _session->presentation.viewportH,
        };
    }
    return state;
}

auto Context::AdoptVirtualResources(VirtualResourceState state) noexcept -> std::expected<void, ErrorCode> {
    state.retainBackups = (_deviceLostPolicy == DeviceLostPolicy::Recover);
    if (state.customViewport.has_value()) {
        SetViewport(*state.customViewport);
    }
    if (state.hasSettings) {
        ApplySettings(state.settings);
    }

    _session->resources.jointAllocator = std::move(state.jointAllocator);
    if (!state.jointShadow.empty()) {
        for (auto& jointBuffer: _session->frame.frames.jointBuffers) {
            const size_t capacity = jointBuffer.Count();
            const size_t count    = std::min(state.jointShadow.size(), capacity);
            if (count == 0U) {
                continue;
            }
            if (auto mapped = jointBuffer.Map(_session->device.allocator)) {
                std::memcpy(mapped->Data(), state.jointShadow.data(), count * sizeof(Mat4x4));
            }
        }
    }

    const size_t morphVec4Capacity = _session->resources.morphDeltasBuffer.Count() / 4U;
    if (morphVec4Capacity > 0U) {
        if (auto mapped = _session->resources.morphDeltasBuffer.Map(_session->device.allocator)) {
            float* dst = mapped->Data();
            state.morphDeltas.ForEachLive([dst, morphVec4Capacity](uint32_t offset, std::span<const float> deltas) noexcept {
                const size_t vec4Count = deltas.size() / 4U;
                if (static_cast<size_t>(offset) <= morphVec4Capacity && vec4Count <= morphVec4Capacity - offset) {
                    std::memcpy(dst + static_cast<size_t>(offset) * 4U, deltas.data(), deltas.size_bytes());
                }
            });
        }
    }

    if (!state.buffers.empty()) {
        defer rebuildFreeList([this] { _session->resources.geometry.RebuildBufferFreeList(); });
        for (const auto& [id, rec]: state.buffers) {
            std::expected<void, ErrorCode> restored;
            if (rec.usage == BufferUsage::SkinScratch) {
                const uint32_t vertexCount = rec.stride == 0U ? 0U : static_cast<uint32_t>(rec.byteSize / rec.stride);
                restored                   = _session->resources.geometry.CreateSkinnedScratchBufferAt(id, vertexCount);
            } else {
                const std::span<const std::byte> dataView(rec.bytes.data(), rec.bytes.size());
                const uint32_t                   stride =
                    (!dataView.empty() && (rec.stride == 0U || (dataView.size() % rec.stride) != 0U)) ? 1U : rec.stride;
                const GeometryManager::BufferSource source {
                    .bytes          = dataView,
                    .allocationSize = dataView.empty() ? rec.byteSize : 0U,
                    .stride         = stride,
                };
                restored = _session->resources.geometry.CreateBufferAt(id, source, ToVkBufferUsage(rec.usage, rec.allocatedEmpty));
            }
            if (!restored) {
                if (IsDeviceLost(restored.error())) {
                    return std::unexpected(restored.error());
                }
                kRenderLog.Warn("Virtual restore skipped buffer {}: {}", id, restored.error());
            }
        }
    }

    if (_session->device.ctx.RayTracingSupported()) {
        for (const auto& [id, rec]: state.buffers) {
            if (!rec.blas.has_value() || _session->resources.geometry.Resolve(id) == nullptr) {
                continue;
            }
            const VirtualBlasSpec& blas = *rec.blas;
            if (blas.indices.IsValid() && _session->resources.geometry.Resolve(blas.indices) == nullptr) {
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
        if (auto restored = _session->resources.UploadTexture2DWithID(id, rec.extent, rec.pixels, rec.format, rec.mips); !restored) {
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
        if (auto restored = _session->resources.textureManager.UploadCubeWithID(id, facePtrs.data(), rec.faceSize); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped cube texture {}: {}", id, restored.error());
        }
    }

    for (const auto& [id, rec]: state.renderTextures) {
        if (auto restored = _session->resources.CreateRenderTextureWithID(id, rec.extent, rec.format); !restored) {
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
        _session->resources.RegisterMaterialUnrecorded(id, *created);
    }
    // Restore exact externalRef/refCount for textures held only by materials.
    for (const auto& [id, rec]: state.textures2D) {
        if (rec.externalReleased) {
            _session->resources.textureManager.ClearExternalRef(id);
        }
    }
    for (const auto& [id, rec]: state.textureCubes) {
        if (rec.externalReleased) {
            _session->resources.textureManager.ClearExternalRef(id);
        }
    }
    for (const auto& [id, rec]: state.renderTextures) {
        if (rec.externalReleased) {
            _session->resources.textureManager.ClearExternalRef(id);
        }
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
        if (auto restored = _session->bindings.SetEnvironmentRadianceImpl(desc, _session->frame.settings); !restored) {
            if (IsDeviceLost(restored.error())) {
                return std::unexpected(restored.error());
            }
            kRenderLog.Warn("Virtual restore skipped environment radiance: {}", restored.error());
        }
    }

    _session->resources.virtualResources = std::move(state);
    return {};
}

auto Context::AllocateMorphDeltas(std::span<const float> deltas) -> uint32_t {
    const size_t     vec4Capacity = _session->resources.morphDeltasBuffer.Count() / 4U;
    ZHLN::MutexGuard guard(_session->resources.virtualResources.mutex);
    const uint32_t   offset =
        _session->resources.virtualResources.morphDeltas.Allocate(deltas, vec4Capacity, _session->resources.virtualResources.retainBackups);
    if (offset == std::numeric_limits<uint32_t>::max()) {
        return UINT32_MAX;
    }
    if (auto mapped = _session->resources.morphDeltasBuffer.Map(_session->device.allocator)) {
        std::memcpy(mapped->Data() + static_cast<size_t>(offset) * 4U, deltas.data(), deltas.size_bytes());
    }
    return offset;
}

void Context::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept {
    if (IsInert() || count == 0U) {
        return;
    }
    const size_t     vec4Capacity = _session->resources.morphDeltasBuffer.Count() / 4U;
    ZHLN::MutexGuard guard(_session->resources.virtualResources.mutex);
    _session->resources.virtualResources.morphDeltas.Free(offset, count, vec4Capacity);
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif

auto Context::SetShadowResolution(uint32_t resolution) -> std::expected<void, ErrorCode> {

    return _session->frame.targets.ResizeShadows(resolution).transform([&]() -> void {
        _session->frame.settings.shadows.resolution = resolution;
    });
}

void FrameExecution::ApplySettings(GraphicsSettings incoming) noexcept {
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

void Context::ApplySettings(GraphicsSettings newSettings) noexcept {
    _session->frame.ApplySettings(newSettings);
}

const GraphicsSettings& Context::GetSettings() const noexcept {
    if (_session == nullptr || _released) {
        return _cachedSettings;
    }
    return _session->frame.settings;
}

void Context::SetAAState(AAState state) {
    _session->frame.settings.antiAliasing = state;
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// The COM door takes buffer handles, so the mesh it describes is assembled here
// and thrown away: what outlives the call is the BLAS, which hangs off the
// position buffer's NativeMesh.
auto Context::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept
    -> RenderResult {
    Mesh mesh;
    mesh.positions   = positions;
    mesh.indices = indices;
    mesh.vertexCount = vertexCount;
    mesh.indexCount  = indexCount;
    return BuildMeshBLAS(mesh);
}

auto Context::BuildMeshBLAS(Mesh& mesh) noexcept -> RenderResult {
    auto& device    = _session->device;
    auto& resources = _session->resources;
    if (!device.ctx.RayTracingSupported()) {
        return std::unexpected(RenderFeatureError::FeatureNotSupported);
    }

    auto* posMesh = resources.geometry.Resolve(mesh.positions);
    if (posMesh == nullptr) {
        return std::unexpected(RenderFeatureError::UnresolvedMeshID);
    }
    auto* indexMesh = mesh.indices != BufferID {} ? resources.geometry.Resolve(mesh.indices) : nullptr;

    const auto geometry = Vk::GeometryView::Triangles<VertexPosition>(posMesh->buffer.Address(), mesh.vertexCount)
                              .MaybeIndexed((indexMesh != nullptr) ? indexMesh->buffer.Address() : Vk::DeviceAddress<> {nullptr}, mesh.indexCount);

    const Vk::AccelerationStructureSizes sizes = Vk::GetBLASSizes(device.ctx.Device(), geometry);

    auto bufferRes = Vk::Buffer::Create(
        device.allocator, sizes.acceleration_structure_size, Vk::BufferUsage::AccelerationStructureStorage | Vk::BufferUsage::ShaderDeviceAddress,
        Vk::MemoryUsage::GPUOnly
    );
    if (!bufferRes) {
        return std::unexpected(bufferRes.error());
    }
    defer _([&] { device.allocator.DestroyBuffer(*bufferRes); });
    auto  blasResult =
        Vk::CreateAccelerationStructure(device.ctx.Device(), bufferRes->Handle(), sizes.acceleration_structure_size, Vk::AccelerationStructureType::BottomLevel);
    if (!blasResult) {
        return std::unexpected(blasResult.error());
    }
    Vk::AccelerationStructure blas = std::move(*blasResult);

    auto scratchRes = Vk::Buffer::Create(
        device.allocator, sizes.build_scratch_size, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::GPUOnly,
        device.ctx.AccelerationStructureScratchAlignment()
    );
    if (!scratchRes) {
        return std::unexpected(scratchRes.error());
    }
    defer _([&] { device.allocator.DestroyBuffer(*scratchRes); });

    auto tempPoolRes = Vk::CommandPool<Vk::QueueTags::Graphics>::Create(device.ctx.Device(), device.ctx.GraphicsQueue());
    if (!tempPoolRes) [[unlikely]] {
        return std::unexpected(tempPoolRes.error());
    }
    auto tempPool  = std::move(*tempPoolRes);
    auto allocated = tempPool.Allocate(1);
    if (!allocated) {
        return std::unexpected(allocated.error());
    }
    auto recording = Vk::CommandRecorder<>::Begin(tempPool[0]);
    if (!recording) {
        return std::unexpected(recording.error());
    }
    auto* const cmd = recording->Handle();
    resources.geometry.RecordPendingUpdates(cmd);
    Vk::MemoryBarrier::TransferToAccelerationStructureBuild().Record(cmd);
    Vk::BuildBLAS(cmd, geometry, blas.Get(), Vk::BufferSlice {*scratchRes});
    auto executable = std::move(*recording).End();
    if (!executable) {
        return std::unexpected(executable.error());
    }

    auto submitted = device.ctx.GraphicsQueue().SubmitAndWait(
        std::move(*executable), device.transferRingBuffer.GetSemaphore(), device.transferRingBuffer.GetCurrentValue(),
        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
    );
    if (!submitted) {
        if (!IsDeviceLost(submitted.error())) {
            // Best effort: the submit already failed and the caller gets that
            // error, so a failed drain changes nothing it can act on.
            (void) device.ctx.GraphicsQueue().WaitIdle();
        }
        return std::unexpected(submitted.error());
    }

    device.deletionQueue.EnqueueAccelerationStructure(device.ctx.Device(), std::move(posMesh->blas));
    device.deletionQueue.Enqueue(std::move(posMesh->blasBuffer));
    posMesh->blasAddress = Vk::DeviceAddress<> {Vk::GetAccelerationStructureAddress(device.ctx.Device(), blas.Get())};
    posMesh->blasBuffer  = std::move(*bufferRes);
    posMesh->blas        = std::move(blas);
    resources.virtualResources.RecordBufferBLAS(mesh.positions, mesh.indices, mesh.vertexCount, mesh.indexCount);
    return {};
}

enum class FrameCaptureError : uint8_t {
    DestinationNotRecorded ZHLN_ANNOTATION(ZHLN::Description<"No completed frame was drawn into the presentation target"> {}) = 1,
    InvalidLayout ZHLN_ANNOTATION(ZHLN::Description<"Readback byte count did not match frame extent and format"> {}) = 2,
};

auto Context::CaptureFrame() noexcept -> std::expected<CapturedFrame, ErrorCode> {

    // -------------------------------------------------------------------------
    // Path A: the presentation target, when there is one to read back
    // -------------------------------------------------------------------------
    if (!_session->presentation.presenter.swapchain.Valid()) {
        const auto dest = _session->presentation.destinations.Find(_session->presentation.presentationTarget);
        if (_session->frame.frameOpen || !dest || !dest->acquired || !dest->acquired->drawn) {
            return std::unexpected(FrameCaptureError::DestinationNotRecorded);
        }

        const auto&   frameImage   = *dest->acquired;
        VkImage       source       = frameImage.image.Handle();
        VkExtent2D    extent       = frameImage.image.Extent2D();
        VkImageLayout sourceLayout = Vk::ToVkImageLayout(frameImage.layout);

        const auto imageBytes = static_cast<size_t>(extent.width) * extent.height * 4u;

        auto stagingRes = Vk::Buffer::Create(_session->device.allocator, imageBytes, Vk::BufferUsage::TransferDst, Vk::MemoryUsage::GPUToCPU);
        if (!stagingRes) {
            return std::unexpected(stagingRes.error());
        }
        auto  stagingBuffer = std::move(*stagingRes);
        defer _([&] { _session->device.allocator.DestroyBuffer(stagingBuffer); });

        if (auto immediate = Vk::ExecuteImmediate(
                _session->device.graphicsCmdRing,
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

        auto mapped = stagingBuffer.Map(_session->device.allocator);
        if (!mapped) {
            return std::unexpected(mapped.error());
        }

        const auto* const rgba = mapped->cast<const uint8_t>();

        auto frame = CapturedFrame::Create(
            {extent.width, extent.height}, PixelFormat::Rgba8, std::vector<uint8_t>(rgba, rgba + imageBytes)
        );
        if (!frame) {
            return std::unexpected(FrameCaptureError::InvalidLayout);
        }
        return std::move(*frame);
    }

    // -------------------------------------------------------------------------
    // Path B: the HDR scene color, tone-mapped for display
    // -------------------------------------------------------------------------
    const auto   extent     = _session->frame.targets.Graph().hdrSceneColor.extent;
    const size_t imageBytes = static_cast<size_t>(extent.width) * extent.height * sizeof(uint16_t) * 4;

    auto stagingRes = Vk::Buffer::Create(_session->device.allocator, imageBytes, Vk::BufferUsage::TransferDst, Vk::MemoryUsage::GPUToCPU);
    if (!stagingRes) {
        return std::unexpected(stagingRes.error());
    }
    auto  stagingBuffer = std::move(*stagingRes);
    defer _([&] { _session->device.allocator.DestroyBuffer(stagingBuffer); });

    if (auto immediate = Vk::ExecuteImmediate(
            _session->device.graphicsCmdRing,
            [&](VkCommandBuffer cmd) -> void {
                const auto& hdrTarget = _session->frame.targets.Graph().hdrSceneColor;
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

    auto mapped = stagingBuffer.Map(_session->device.allocator);
    if (!mapped) {
        return std::unexpected(mapped.error());
    }

    const auto* const halfFloats   = mapped->cast<const uint16_t>();
    const bool        isFullBright = _session->frame.currentUniforms.fullBright != 0;
    const size_t      pixels       = static_cast<size_t>(extent.width) * extent.height;

    std::vector<uint8_t> rgbPixels(pixels * 3);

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

        rgbPixels[(i * 3) + 0] = red;
        rgbPixels[(i * 3) + 1] = green;
        rgbPixels[(i * 3) + 2] = blue;
    }
    auto result = CapturedFrame::Create({extent.width, extent.height}, PixelFormat::Rgb8, std::move(rgbPixels));
    if (!result) {
        return std::unexpected(FrameCaptureError::InvalidLayout);
    }
    return std::move(*result);
}

auto Context::ProvokeDeviceLost() -> std::expected<void, ErrorCode> {
    if (IsInert()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    auto provoked = _session->device.ProvokeDeviceLostInternal(_session->features, _session->presentation);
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
