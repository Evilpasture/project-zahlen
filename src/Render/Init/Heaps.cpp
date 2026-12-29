// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Context.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/IBLProcessor.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/Resources.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/SceneHeapLayout.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Core/EngineLog.hpp>
#include <Core/Error.hpp>
#include <array>
#include <cstring>
#include <format>
#include <vector>

namespace ZHLN::Renderer {

namespace {

[[nodiscard]] auto HashEnvironmentPixels(const EnvironmentRadianceDesc& desc) noexcept -> uint64_t {
    const uint32_t width  = desc.extent.width;
    const uint32_t height = desc.extent.height;
    uint64_t       hash   = Hash64(reinterpret_cast<const char*>(&width), sizeof(width));
    hash ^= Hash64(reinterpret_cast<const char*>(&height), sizeof(height)) + kGolden64 + (hash << 6) + (hash >> 2);
    hash ^= Hash64(reinterpret_cast<const char*>(desc.rgba.data()), desc.rgba.size_bytes()) + kGolden64 + (hash << 6) + (hash >> 2);
    if (!desc.lightingRgba.empty()) {
        hash ^= Hash64(reinterpret_cast<const char*>(desc.lightingRgba.data()), desc.lightingRgba.size_bytes()) + kGolden64 + (hash << 6) + (hash >> 2);
    }
    if (!desc.diffuseSH.empty()) {
        hash ^= Hash64(reinterpret_cast<const char*>(desc.diffuseSH.data()), desc.diffuseSH.size_bytes()) + kGolden64 + (hash << 6) + (hash >> 2);
    }
    return hash == 0 ? 1 : hash;
}

} // namespace


enum class BindlessSetupError : uint8_t {
    DefaultTextureRegistrationFailed ZHLN_ANNOTATION(ZHLN::Description<"Default bindless texture registration returned unexpected indices"> {}) = 1,
};

auto SceneBindings::InitBindless(ResourceStore& resources, FrameExecution& frame, FeatureBank& features)
    -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<
            kSceneHeapSet0, Shaders::Modules::BasicVS, Shaders::Modules::BasicPS, Shaders::Modules::ShadowAtlasVS, Shaders::Modules::ForwardPS,
            Shaders::Modules::ForwardCapturePS, Shaders::Modules::ParticleUpdateCS, Shaders::Modules::MeshParticleUpdateCS>(),
        "Bindless layout inputs must all bind GlobalSceneRegistry at Set 0 with matching binding indices."
    );
    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::BasicVS>(), Vk::MakeStageSource<Shaders::Modules::BasicPS>())
        .and_then([&](auto&& basicStages) -> std::expected<void, ErrorCode> {
            const auto basicView     = basicStages.View();
            const auto reflectInputs = std::to_array<Vk::ReflectedStageInput>({
                {.shader = basicView.Vertex(), .stage = VK_SHADER_STAGE_VERTEX_BIT},
                {.shader = basicView.Fragment(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
                {.shader = Vk::CreateShaderDesc<Shaders::Modules::ShadowAtlasVS>(), .stage = VK_SHADER_STAGE_VERTEX_BIT},
                {.shader = Vk::CreateShaderDesc<Shaders::Modules::ForwardPS>(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
                {.shader = Vk::CreateShaderDesc<Shaders::Modules::ForwardCapturePS>(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
                {.shader = Vk::CreateShaderDesc<Shaders::Modules::ParticleUpdateCS>(), .stage = VK_SHADER_STAGE_COMPUTE_BIT},
                {.shader = Vk::CreateShaderDesc<Shaders::Modules::MeshParticleUpdateCS>(), .stage = VK_SHADER_STAGE_COMPUTE_BIT},
            });
            if (!bindlessLayout.Build(device.ctx.Device(), std::span {reflectInputs})) {
                return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
            }

            return {};
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // Mip chains are generated on upload (Upload2DDesc::generateMips),
            // and the LOD range must let the sampler use them: clamping to
            // LOD 0 forced every minified texel through mip 0 at full
            // anisotropy -- the worst-case fetch pattern for the gbuffer, and
            // shimmer at distance instead of filtered textures. The Blender
            // Cycles reference renders the fidelity goldens come from mip-map
            // properly, so the clamp was a deviation from them as well.
            globalSampler = Vk::Sampler::LinearRepeat()
                                .WithAnisotropy(device.ctx.PhysicalInfo().properties.properties.limits.maxSamplerAnisotropy)
                                .WithLodRange(0.0F, VK_LOD_CLAMP_NONE);
            clampSampler  = Vk::Sampler::LinearClampToEdge();

            return InitSceneHeaps(resources, globalSampler, clampSampler);
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return InitBakeHeapBindings(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return resources.InitSkeletalAnimationResources(frame); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return features.InitLightingLUTs(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return InitializeSystemTextures(resources); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return InitializeBlueNoiseTexture(resources); })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            WriteSceneStaticImageDescriptors();
            return {};
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            kLog.Debug("Pre-allocating persistently mapped per-frame debug VBOs...");
            return frame.InitDebugVertexBuffers();
        });
}


auto SceneBindings::InitSceneHeaps(ResourceStore& resources, Vk::Sampler globalSamplerValue, Vk::Sampler clampSamplerValue) noexcept
    -> std::expected<void, ErrorCode> {
    globalSampler = globalSamplerValue;
    clampSampler  = clampSamplerValue;
    auto init_res = heapManager.Init(
        device.ctx, device.allocator, kSceneStaticResourceSlots + kGlobalTextureSlots, kSceneStaticSamplerSlots + kPassStaticSamplerSlots, kFrameTransientResourceSlots,
        kImmediateTransientResourceSlots, Vk::HeapConfig {.enableCapacityWarnings = isDev}
    );
    if (!init_res) {
        return std::unexpected(init_res.error());
    }

    if (heapManager.PushDataMaxSize() < GPUABI::kScenePushLayout.requiredSize) [[unlikely]] {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    // Registration is one step: an ID that comes back is already written.
    auto globalSlot = heapManager.RegisterSampler(globalSampler);
    auto clampSlot  = heapManager.RegisterSampler(clampSampler);
    // The point sampler is chosen by the post-process feature after this point, so
    // its slot is reserved and bound there.
    auto pointSlot = heapManager.ReserveSampler();
    if (!globalSlot || !clampSlot || !pointSlot) {
        return std::unexpected(Vk::DescriptorHeapError::SamplerSlotsExhausted);
    }
    globalSamplerSlot = *globalSlot;
    clampSamplerSlot  = *clampSlot;
    pointSamplerSlot  = *pointSlot;

    constexpr std::array modes = {
        Vk::SamplerAddressMode::Repeat,
        Vk::SamplerAddressMode::ClampToEdge,
        Vk::SamplerAddressMode::MirroredRepeat,
    };
    static_assert(kMaterialSamplerVariantCount == modes.size() * modes.size());
    auto materialBase = heapManager.RegisterSamplerArray(kMaterialSamplerVariantCount, [&](uint32_t variant) {
        const uint32_t s = variant / static_cast<uint32_t>(modes.size());
        const uint32_t t = variant % static_cast<uint32_t>(modes.size());
        return globalSampler.WithLodRange(0.0F, VK_LOD_CLAMP_NONE).WithAddressModes(modes[s], modes[t], modes[0]);
    });
    if (!materialBase) {
        return std::unexpected(materialBase.error());
    }
    materialSamplerBaseSlot = *materialBase;

    // The IBL and lighting images do not exist yet: their mappings are baked into
    // pipelines first, so the slots are reserved here and bound when the images
    // are created.
    auto iblSlot   = heapManager.ReserveImage();
    auto brdfSlot  = heapManager.ReserveImage();
    auto transSlot = heapManager.ReserveImage();
    auto depthSlot = heapManager.ReserveImage();
    if (!iblSlot || !brdfSlot || !transSlot || !depthSlot) {
        return std::unexpected(Vk::DescriptorHeapError::ResourceSlotsExhausted);
    }
    iblPrefilteredSlot = *iblSlot;
    iblBrdfLutSlot     = *brdfSlot;
    transLightingSlot  = *transSlot;
    decalDepthSlot     = *depthSlot;

    if (auto reserved = resources.textureManager.ReserveBindlessRegion(); !reserved) [[unlikely]] {
        return std::unexpected(reserved.error());
    }

    BuildSceneHeapMappings(resources.textureManager);

    return {};
}


void SceneBindings::BuildSceneHeapMappings(const TextureManager& textureManager) noexcept {
    // One GlobalSceneRegistry layout, two descriptor sets: the scene block is
    // addressable at Set 0 (its own heap passes) and Set 1 (shared into other
    // passes' pMappings at pipeline build). Both mappings are complete;
    // extras for undeclared variables are legal, missing ones are not
    // (VUID-VkGraphicsPipelineCreateInfo-flags-11312).
    const auto buildSceneBlock = [this, &textureManager](uint32_t set) {
        auto builder = Vk::HeapMappingBuilder(heapManager);
        std::move(builder).Sampler(set, SceneBinding<"defaultSampler">(), globalSamplerSlot);
        // The six frame addresses: binding numbers and push offsets come from
        // the generated metadata (the Slang field <-> binding association),
        // not a positional six-element convention.
        for (const auto& entry : Slang::kFrameAddressMeta) {
            if (entry.uniformBuffer) {
                std::move(builder).UniformBufferAddress(set, entry.binding, entry.offset);
            } else {
                std::move(builder).StorageBufferAddress(set, entry.binding, entry.offset);
            }
        }
        return std::move(builder)
            .SampledImage(set, SceneBinding<"prefilteredMap">(), iblPrefilteredSlot)
            .SampledImage(set, SceneBinding<"brdfLUT">(), iblBrdfLutSlot)
            .Sampler(set, SceneBinding<"clampSampler">(), clampSamplerSlot)
            .SampledImage(set, SceneBinding<"texTransLighting">(), transLightingSlot)
            .SamplerArray(set, SceneBinding<"materialSamplers">(), materialSamplerBaseSlot)
            .BindlessTextureArray(set, SceneBinding<"globalTextures">(), textureManager.BindlessBaseSlotID())
            .Build();
    };

    sceneHeapMappings     = buildSceneBlock(kSceneHeapSet0);
    sceneSet1HeapMappings = buildSceneBlock(kSceneHeapSet1);
}


void SceneBindings::BuildDecalHeapMappings(const TextureManager& textureManager) noexcept {
    BuildSceneHeapMappings(textureManager);

    decalHeapMappings = Vk::HeapMappingBuilder(heapManager).SampledImage(0, 0, decalDepthSlot).Sampler(0, 1, pointSamplerSlot).Build();
}


void SceneBindings::WriteSceneStaticImageDescriptors() noexcept {
    if (bindlessLayout.HasBinding(kSceneHeapSet0, SceneBinding<"prefilteredMap">()) && iblPayload.prefilteredView.Handle() != VK_NULL_HANDLE) {
        heapManager.BindImage(iblPrefilteredSlot, iblPayload.prefilteredView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (bindlessLayout.HasBinding(kSceneHeapSet0, SceneBinding<"brdfLUT">()) && iblPayload.brdfLutView.Handle() != VK_NULL_HANDLE) {
        heapManager.BindImage(iblBrdfLutSlot, iblPayload.brdfLutView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
}


void SceneBindings::WritePointSamplerToHeap(Vk::Sampler pointSamplerValue) noexcept {
    heapManager.BindSampler(pointSamplerSlot, pointSamplerValue);
}


void SceneBindings::WriteTransLightingToHeap(const TargetManager& targets) noexcept {
    const auto& transLightingTarget = targets.Graph().transLightingTarget;
    if (!transLightingTarget.Valid() || !transLightingSlot.Valid()) {
        return;
    }

    heapManager.BindImage(transLightingSlot, transLightingTarget.image.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}


void SceneBindings::InitPassSamplerDescriptors(FeatureBank& features) noexcept {
    // An equirectangular lookup wraps around the horizon and clamps at the poles.
    const Vk::Sampler skySampler = Vk::Sampler::LinearRepeat().WithAddressModes(
        Vk::SamplerAddressMode::Repeat, Vk::SamplerAddressMode::ClampToEdge, Vk::SamplerAddressMode::ClampToEdge
    );

    Vk::InitHeapPassSamplers<Shaders::Hiz>(heapManager, features.culling.hizHeapBindings, Vk::UnreadSampler<"pointSampler">(pointSampler));
    Vk::InitHeapPassSamplers<Shaders::Culling>(heapManager, features.culling.cullingHeapBindings, Vk::SamplerSlot<"g_pointSampler">(pointSampler));
    Vk::InitHeapPassSamplers<Shaders::Lighting>(
        heapManager, features.post.lighting.heapBindings, Vk::SamplerSlot<"smp">(defaultSampler), Vk::SamplerSlot<"shadowSampler">(shadowSampler),
        Vk::SamplerSlot<"clampSampler">(clampSampler), Vk::SamplerSlot<"pointSampler">(pointSampler)
    );
    // The sun shadow mask pass uses the shared comparison sampler.
    Vk::InitHeapPassSamplers<Shaders::SunShadowMask>(
        heapManager, features.lighting.sunShadowMask.Bindings(), Vk::SamplerSlot<"shadowSampler">(shadowSampler), Vk::SamplerSlot<"pointSampler">(pointSampler)
    );
    Vk::InitHeapPassSamplers<Shaders::Reflection>(
        heapManager, features.reflectionPipeline.pass.heapBindings, Vk::SamplerSlot<"smp">(defaultSampler), Vk::SamplerSlot<"pointSampler">(pointSampler),
        Vk::SamplerSlot<"clampSampler">(clampSampler), Vk::SamplerSlot<"skySampler">(skySampler)
    );
    Vk::InitHeapPassSamplers<Shaders::Fxaa>(heapManager, features.antiAliasing.fxaa.heapBindings, Vk::SamplerSlot<"smp">(defaultSampler));
    Vk::InitHeapPassSamplers<Shaders::SmaaEdge>(heapManager, features.antiAliasing.smaaEdge.heapBindings, Vk::SamplerSlot<"pointSampler">(pointSampler));
    Vk::InitHeapPassSamplers<Shaders::SmaaWeight>(
        heapManager, features.antiAliasing.smaaWeight.heapBindings, Vk::SamplerSlot<"linearSampler">(defaultSampler), Vk::SamplerSlot<"pointSampler">(pointSampler)
    );
    Vk::InitHeapPassSamplers<Shaders::SmaaBlend>(heapManager, features.antiAliasing.smaaBlend.heapBindings, Vk::SamplerSlot<"linearSampler">(defaultSampler));
    Vk::InitHeapPassSamplers<Shaders::Blit>(heapManager, features.post.blit.heapBindings, Vk::SamplerSlot<"smp">(defaultSampler));

    // Lighting and post-process samplers are registered here with every other
    // pass's, reading each bundle's bindings directly.
    Vk::InitHeapPassSamplers<Shaders::Gtao>(heapManager, features.lighting.gtao.Bindings(), Vk::SamplerSlot<"pointSampler">(pointSampler));
    Vk::InitHeapPassSamplers<Shaders::BloomThreshold>(heapManager, features.post.bloomThreshold.Bindings(), Vk::SamplerSlot<"smp">(defaultSampler));
    Vk::InitHeapPassSamplers<Shaders::BloomDown>(heapManager, features.post.bloomDown.Bindings(), Vk::SamplerSlot<"smp">(defaultSampler));
    Vk::InitHeapPassSamplers<Shaders::BloomUp>(heapManager, features.post.bloomUp.Bindings(), Vk::SamplerSlot<"smp">(defaultSampler));
    if (features.forward.transResolve.Valid()) {
        Vk::InitHeapPassSamplers<Shaders::ForwardResolve>(
            heapManager, features.forward.transResolve.Bindings(), Vk::SamplerSlot<"pointSampler">(pointSampler), Vk::SamplerSlot<"shadowSampler">(shadowSampler)
        );
    }
    features.fog.InitSamplers(heapManager, shadowSampler);
}


auto ResourceStore::InitSkeletalAnimationResources(FrameExecution& frame) -> std::expected<void, ErrorCode> {
    defer                  rollback([&] {
        for (auto& buffer: frame.frames.jointBuffers) {
            device.allocator.DestroyBuffer(buffer);
        }
        device.allocator.DestroyBuffer(morphDeltasBuffer);
    });
    std::vector<Mat4x4> identities(FrameResources::kJointPaletteCapacity, Mat4x4::Identity());
    for (uint32_t i = 0; i < FrameResources::kJointBufferRingSize; ++i) {
        auto jb_res = Vk::TypedBuffer<Mat4x4>::Create(
            device.allocator, FrameResources::kJointPaletteCapacity, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
        );
        if (!jb_res) {
            return std::unexpected(ErrorCode(jb_res.error()));
        }
        frame.frames.jointBuffers[i] = std::move(*jb_res);
        Vk::Debug::SetBufferName(device.ctx, frame.frames.jointBuffers[i].Handle(), std::format("JointPalette.Frame{}", i));

        auto mapped = frame.frames.jointBuffers[i].Map(device.allocator);
        if (!mapped) {
            return std::unexpected(mapped.error());
        }
        std::memcpy(mapped->Data(), identities.data(), identities.size() * sizeof(Mat4x4));
    }

    // Floats, because that is what a morph delta is: four of them per vertex, a
    // million vertices' worth.
    auto mdb_res = Vk::TypedBuffer<float>::Create(
        device.allocator, 4U * 1000000U, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
    );
    if (!mdb_res) {
        return std::unexpected(ErrorCode(mdb_res.error()));
    }
    morphDeltasBuffer = std::move(*mdb_res);
    Vk::Debug::SetBufferName(device.ctx, morphDeltasBuffer.Handle(), "MorphDeltas");
    rollback.Dismiss();
    return {};
}


auto FeatureBank::InitLightingLUTs() -> std::expected<void, ErrorCode> {
    auto started = Vk::StagingContext::Begin(device.allocator, device.ctx);
    if (!started) {
        return std::unexpected(started.error());
    }
    auto staging = std::move(*started);

    auto ibl = IBLProcessor::Bake(device, bindings);
    if (!ibl) {
        return std::unexpected(ibl.error());
    }
    bindings.iblPayload = std::move(*ibl);
    kLog.Debug("Uploading Linearly Transformed Cosines (LTC) LUTs...");

    using namespace Resource;
    constexpr size_t kDdsHeaderBytes = 128;
    const size_t     matRawSize      = ltc_mat.size() - kDdsHeaderBytes;
    const size_t     ampRawSize      = ltc_amp.size() - kDdsHeaderBytes;
    auto             stagingRes      = Vk::Buffer::Create(device.allocator, matRawSize + ampRawSize, Vk::BufferUsage::TransferSrc, Vk::MemoryUsage::CPUOnly);
    if (!stagingRes) {
        return std::unexpected(stagingRes.error());
    }
    auto  ltcStaging = std::move(*stagingRes);
    defer _([&] { device.allocator.DestroyBuffer(ltcStaging); });
    {
        auto mapped = ltcStaging.Map(device.allocator);
        if (!mapped) {
            return std::unexpected(mapped.error());
        }
        std::memcpy(mapped->Data(), ltc_mat.data() + kDdsHeaderBytes, matRawSize);
        std::memcpy(mapped->cast<std::byte>() + matRawSize, ltc_amp.data() + kDdsHeaderBytes, ampRawSize);
    }

    constexpr auto kLtcUsage = Vk::ImageUsage::TransferDst | Vk::ImageUsage::Sampled;
    auto           makeLtc   = [&] { return Vk::Image::Create(device.allocator, Vk::ImageConfig::Texture2D({64, 64}, VK_FORMAT_R16G16B16A16_SFLOAT, kLtcUsage)); };
    bool           submitted = false;
    auto           matImg    = makeLtc();
    if (!matImg) {
        return std::unexpected(matImg.error());
    }
    defer _([&] {
        if (submitted) {
            bindings.submittedStaging->Wait();
        }
        device.allocator.DestroyImage(*matImg);
    });
    auto  ampImg = makeLtc();
    if (!ampImg) {
        return std::unexpected(ampImg.error());
    }
    defer _([&] {
        if (submitted) {
            bindings.submittedStaging->Wait();
        }
        device.allocator.DestroyImage(*ampImg);
    });

    defer _([&] { std::move(staging).Abort(); });
    staging.UploadImage2DBuffer(matImg->Handle(), 64, 64, 1, ltcStaging.Handle(), 0);
    staging.UploadImage2DBuffer(ampImg->Handle(), 64, 64, 1, ltcStaging.Handle(), matRawSize);
    staging.AddBuffer(std::move(ltcStaging));
    auto work = std::move(staging).ExecuteAsync();
    if (!work) {
        return std::unexpected(work.error());
    }
    bindings.submittedStaging = std::make_unique<Vk::SubmittedStagingWork>(std::move(*work));
    submitted        = true;

    const Vk::ImageView matView = matImg->View();
    const Vk::ImageView ampView = ampImg->View();

    bindings.ltcMatImage = std::move(*matImg);
    bindings.ltcAmpImage = std::move(*ampImg);
    post.ltcMat = matView;
    post.ltcAmp = ampView;
    frame.ApplyImageDebugNames(bindings, resources, presentation);
    return {};
}


auto SceneBindings::InitBakeHeapBindings() noexcept -> std::expected<void, ErrorCode> {
    // The bake bindings are the BRDF integration pass's bindings: one storage
    // image written by `brdf_lut.slang`, reflected from that shader locally.
    auto bakeLayout = Vk::ReflectedLayout {};
    if (!bakeLayout.Build(device.ctx.Device(), Vk::CreateShaderDesc<Shaders::Modules::BrdfLutCS>(), VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    if (auto built = Vk::BuildHeapPassBindings(
            heapManager, bakeLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Immediate, bakeHeapBindings
        );
        !built) {
        return std::unexpected(built.error());
    }

    const auto iblShader = Vk::CreateShaderDesc<Shaders::Modules::IblSpecularCS>();
    if (!iblBakeDescLayout.Build(device.ctx.Device(), iblShader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    if (auto built = Vk::BuildHeapPassBindings(
            heapManager, iblBakeDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Immediate, iblBakeHeapBindings
        );
        !built) {
        return std::unexpected(built.error());
    }
    const Vk::Sampler equirectSampler = Vk::Sampler::LinearRepeat().WithAddressModes(
        Vk::SamplerAddressMode::Repeat, Vk::SamplerAddressMode::ClampToEdge, Vk::SamplerAddressMode::ClampToEdge
    );
    Vk::InitHeapPassSamplers<Shaders::IblBake>(heapManager, iblBakeHeapBindings, Vk::SamplerSlot<"radianceSampler">(equirectSampler));
    return {};
}


auto Context::HasEnvironmentRadiance() const noexcept -> bool {
    return _bindings && _bindings->iblPayload.environmentMode != 0;
}


auto SceneBindings::SetEnvironmentRadianceImpl(const EnvironmentRadianceDesc& desc, const GraphicsSettings& settings) noexcept
    -> std::expected<void, ErrorCode> {
    const bool  hasPixels = !desc.rgba.empty();
    if (hasPixels && (desc.extent.width > kMaxEnvironmentRadianceExtent || desc.extent.height > kMaxEnvironmentRadianceExtent)) {
        return std::unexpected(EnvironmentBakeError::RadianceTooLarge);
    }
    if ((hasPixels &&
         (desc.extent.width == 0 || desc.extent.height == 0 || desc.rgba.size() != static_cast<size_t>(desc.extent.width) * desc.extent.height * 4)) ||
        (!hasPixels && (desc.extent.width != 0 || desc.extent.height != 0)) || (!desc.lightingRgba.empty() && desc.lightingRgba.size() != desc.rgba.size()) ||
        (!desc.diffuseSH.empty() && (desc.lightingRgba.empty() || desc.diffuseSH.size() != 9))) {
        return std::unexpected(EnvironmentBakeError::InvalidRadianceData);
    }

    const uint64_t hash = hasPixels ? desc.contentHash != 0 ? desc.contentHash : HashEnvironmentPixels(desc) : 0;
    const int      mode = hasPixels ? !desc.renderSkybox ? 2 : (desc.lightingRgba.empty() ? 1 : 3) : 0;
    if (iblPayload.contentHash == hash && (mode != 3 || iblPayload.visualSkyView.Handle() != VK_NULL_HANDLE)) {
        iblPayload.environmentMode = mode;
        return {};
    }

    const auto& sky = settings.environment;

    const auto source = hasPixels ?
                            IBLProcessor::RadianceSource {
                                .rgba         = desc.lightingRgba.empty() ? desc.rgba.data() : desc.lightingRgba.data(),
                                .visualRgba   = desc.lightingRgba.empty() ? nullptr : desc.rgba.data(),
                                .diffuseSH    = desc.diffuseSH,
                                .width        = desc.extent.width,
                                .height       = desc.extent.height,
                                .renderSkybox = desc.renderSkybox ? 1 : 0
                            } :
                            IBLProcessor::RadianceSource {};

    if (auto waited = Vk::WaitIdle(device.ctx.Device()); !waited) {
        return std::unexpected(waited.error());
    }
    auto baked = IBLProcessor::Bake(device, *this, sky, source);
    if (!baked) {
        return std::unexpected(baked.error());
    }
    baked->contentHash = hash;

    std::swap(iblPayload, *baked);
    WriteSceneStaticImageDescriptors();
    baked->Destroy(device.allocator);
    return {};
}


auto Context::SetEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept -> std::expected<void, ErrorCode> {
    auto res = _bindings->SetEnvironmentRadianceImpl(desc, _frame->settings);
    if (res) {
        _resources->virtualResources.RecordEnvironment(
            desc.rgba, desc.lightingRgba, desc.diffuseSH, desc.extent, desc.contentHash, desc.renderSkybox
        );
    }
    return res;
}


auto SceneBindings::InitializeSystemTextures(ResourceStore& resources) noexcept -> std::expected<void, ErrorCode> {
    Log("Registering fallback system texture slots...");

    std::array<uint8_t, 4> blackPixel  = {0, 0, 0, 0};
    std::array<uint8_t, 4> whitePixel  = {255, 255, 255, 255};
    std::array<uint8_t, 4> normalPixel = {128, 128, 255, 255};

    return resources.textureManager.Upload2D(blackPixel.data(), 1, 1, Rgba8Format(false))
        .and_then([&, whitePixel, normalPixel](uint32_t blackIdx) -> std::expected<void, ErrorCode> {
            return resources.textureManager.Upload2D(whitePixel.data(), 1, 1, Rgba8Format(true))
                .and_then([&, blackIdx, normalPixel](uint32_t whiteIdx) -> std::expected<void, ErrorCode> {
                    return resources.textureManager.Upload2D(normalPixel.data(), 1, 1, Rgba8Format(false))
                        .and_then([&, blackIdx, whiteIdx](uint32_t normalIdx) -> std::expected<void, ErrorCode> {
                            if (blackIdx != kFallbackBlackTextureIndex || whiteIdx != kFallbackWhiteTextureIndex || normalIdx != kFallbackNormalTextureIndex) {
                                return std::unexpected(BindlessSetupError::DefaultTextureRegistrationFailed);
                            }
                            return {};
                        });
                });
        });
}


void SceneBindings::Release(Vk::Allocator& allocator, bool drainDevice) noexcept {
    if (submittedStaging && !drainDevice) {
        submittedStaging->SkipWaitOnDestroy();
    }
    submittedStaging.reset();
    heapFrame.reset();
    iblPayload.Destroy(allocator);
    allocator.DestroyImage(ltcMatImage);
    allocator.DestroyImage(ltcAmpImage);
}


auto SceneBindings::FrameHeapAddresses(const FrameExecution& frame, const PresentationState& presentation, const ResourceStore& resources) const noexcept
    -> std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> {
    std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> addresses {};
    for (const auto& entry: Slang::kFrameAddressMeta) {
        // Engine policy: which CPU resource serves each named field. Field
        // placement (offset, binding, order) is generated metadata; this
        // choice is not.
        addresses[static_cast<size_t>(entry.field)] = [&]() noexcept -> VkDeviceAddress {
            switch (entry.field) {
                case Slang::FrameAddressField::frameAddress:
                    return frame.frames.frameUniformBuffers[presentation.presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::lightsAddress:
                    return frame.frames.lightStorageBuffers[presentation.presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::instancesAddress:
                    return frame.frames.instanceDataBuffers[presentation.presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::jointsAddress:
                    return frame.frames.CurrentJointBuffer().Address().Get();
                case Slang::FrameAddressField::previousJointsAddress:
                    return frame.frames.PreviousJointBuffer().Address().Get();
                case Slang::FrameAddressField::morphDeltasAddress:
                    return resources.morphDeltasBuffer.Address().Get();
            }
            std::unreachable();
        }();
    }
    return addresses;
}

void SceneBindings::BindHeapsAndPushFrame(
    VkCommandBuffer          cmd,
    const FrameExecution&    frame,
    const PresentationState& presentation,
    const ResourceStore&     resources
) const noexcept {
    heapManager.BindHeaps(cmd);
    const auto addresses = FrameHeapAddresses(frame, presentation, resources);
    Vk::PushHeapFrameAddresses(cmd, GPUABI::kScenePushLayout, addresses);
}

} // namespace ZHLN::Renderer
