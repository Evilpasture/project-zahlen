// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/FeatureBank.hpp"
#include "Render/Init/PassDescriptors.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/Resources.hpp"
#include "Render/SceneHeapLayout.hpp"
#include "Render/Passes/AA/SMAAVariants.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Core/EngineLog.hpp>
#include <Core/Error.hpp>
#include <span>
#include <tuple>

namespace ZHLN::Renderer {

auto FeatureBank::BuildSMAAPipeline() -> std::expected<void, ErrorCode> {
    // Edge detection and neighborhood blending have no specialization: one
    // pipeline each. Only the weight pass carries the two search-radius
    // vk::constant_id values from SMAA.slang.
    return BuildPassHelper(device, bindings, antiAliasing.smaaEdge, Vk::MakeStageSource<Shaders::Modules::SmaaEdgeVS>(),
               Vk::MakeStageSource<Shaders::Modules::SmaaEdgePS>(), {VK_FORMAT_R8G8_UNORM}
    )
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // One pair of SPIR-V modules, three VkPipelines. BuildPassVariants
            // -> BuildHeapVariants gives the same VkSpecializationInfo to BOTH
            // stages, so SmaaWeightVS's search window (offset[2]) and
            // SmaaWeightPS's [loop] search bounds always agree. The variants
            // live in FullscreenPass::pipelines; the single `pipeline` field
            // stays empty and the draw must select by index (SMAAPasses.cpp).
            //
            // kSMAAWeightVariants has static storage duration, which is what
            // VkSpecializationInfo::pData needs out to pipeline creation.
            Vk::Specialization<Passes::SMAAWeightSpec> spec;
            Reflect::ForEachFieldInfo<Passes::SMAAWeightSpec>(spec);
            const auto specInfos = spec.Infos(std::span {Passes::kSMAAWeightVariants});

            return BuildPassVariants(device, bindings, antiAliasing.smaaWeight, Vk::MakeStageSource<Shaders::Modules::SmaaWeightVS>(),
                Vk::MakeStageSource<Shaders::Modules::SmaaWeightPS>(), {VK_FORMAT_R8G8B8A8_UNORM}, specInfos
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            return BuildPassHelper(device, bindings, antiAliasing.smaaBlend, Vk::MakeStageSource<Shaders::Modules::SmaaBlendVS>(),
                Vk::MakeStageSource<Shaders::Modules::SmaaBlendPS>(), {VK_FORMAT_R16G16B16A16_SFLOAT}
            );
        });
}


namespace {

// Binds one heap-indexed compute pass: reflect the descriptor set, allocate its
// heap rows, then build the pipeline against those rows. The reflected layout is
// a local -- it is consumed entirely inside this call, so nothing keeps a copy of
// it alive on the frame the way the old per-pass layout fields did.
template <Vk::ShaderProgram Module, typename PushConstants>
auto BuildBoundTyped(Device& deviceRef, SceneBindings& bindingsRef, Vk::BoundComputePass<Vk::TypedComputePass<Module, PushConstants>>& bound) -> std::expected<void, ErrorCode> {
    const auto          shader = Vk::CreateShaderDesc<Module>();
    Vk::ReflectedLayout layout;
    if (!layout.Build(deviceRef.ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    if (auto built =
            Vk::BuildHeapPassBindings(bindingsRef.heapManager, layout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, bound.bindings);
        !built) {
        return std::unexpected(built.error());
    }
    Vk::HeapMappingArena mappingArena {bindingsRef.heapManager};
    return bound.pass.Init(deviceRef.ctx.Device(), mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, &deviceRef.pipelineBinaries);
}

// The runtime-SPIR-V twin of BuildBoundTyped, for passes that are not template
// instantiations over a shader module.
auto BuildBoundDynamic(Device& deviceRef, SceneBindings& bindingsRef, Vk::BoundComputePass<Vk::DynamicComputePass>& bound, std::span<const uint8_t> spirv)
    -> std::expected<void, ErrorCode> {
    const auto          shader = Vk::CreateShaderDesc(spirv);
    Vk::ReflectedLayout layout;
    if (!layout.Build(deviceRef.ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    if (auto built =
            Vk::BuildHeapPassBindings(bindingsRef.heapManager, layout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, bound.bindings);
        !built) {
        return std::unexpected(built.error());
    }
    Vk::HeapMappingArena mappingArena {bindingsRef.heapManager};
    return bound.pass.BuildHeap(deviceRef.ctx.Device(), shader, mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, &deviceRef.pipelineBinaries);
}

} // namespace

auto FeatureBank::BuildLightingResources() -> std::expected<void, ErrorCode> {
    return std::expected<void, ErrorCode> {}
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // The sun shadow mask ships two modules -- the RT one declares the TLAS,
            // the NORT one compiles without rayQuery -- and which of them a device
            // can run is a runtime answer, so the bundle is built from bytes rather
            // than from a compile-time module type.
            const auto maskSpirv = device.ctx.RayTracingSupported() ? Shaders::Modules::SunShadowMaskCS::Bytes() : Shaders::Modules::SunShadowMaskNortCS::Bytes();
            return BuildBoundDynamic(device, bindings, lighting.sunShadowMask, maskSpirv);
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            return BuildBoundDynamic(device, bindings, lighting.sunShadowDenoise, Shaders::Modules::SunShadowDenoiseCS::Bytes());
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildBoundTyped(device, bindings, lighting.gtao); })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            return BuildBoundDynamic(device, bindings, lighting.rcgiResolve, Shaders::Modules::RcgiResolveCS::Bytes());
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // The ray-traced passes are only reachable on a device that supports RT;
            // the bundles stay empty (and the passes stay gated) when it is absent.
            if (!device.ctx.RayTracingSupported()) {
                return {};
            }
            return BuildBoundDynamic(device, bindings, lighting.rcgiProbeSetup, Shaders::Modules::RcgiProbeSetupCS::Bytes());
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if (!device.ctx.RayTracingSupported()) {
                return {};
            }
            return BuildBoundDynamic(device, bindings, lighting.rcgiCascadeTraceMerge, Shaders::Modules::RcgiCascadeTraceMergeCS::Bytes());
        });
}


auto FeatureBank::BuildPostProcessResources() -> std::expected<void, ErrorCode> {
    return BuildBoundDynamic(device, bindings, post.bloomThreshold, Shaders::Modules::BloomThresholdCS::Bytes())
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildBoundDynamic(device, bindings, post.bloomDown, Shaders::Modules::BloomDownCS::Bytes()); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildBoundDynamic(device, bindings, post.bloomUp, Shaders::Modules::BloomUpCS::Bytes()); });
}


auto FeatureBank::BuildForwardResolveResources() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneShaderSetMatches<kSceneHeapSet1, Shaders::ForwardResolve>(),
        "ForwardResolve shaders (RT and NoRT) must bind GlobalSceneRegistry at Set 1 (matching sceneSet1HeapMappings) and pass-local bindings at Set 0."
    );
    if (!forward.oitSupported) {
        return {};
    }

    const auto spirv = device.ctx.RayTracingSupported() ? Shaders::Modules::ForwardResolveCS::Bytes() : Shaders::Modules::ForwardResolveNortCS::Bytes();
    const auto shader = Vk::CreateShaderDesc(spirv);
    Vk::ReflectedLayout layout;
    if (!layout.Build(device.ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    if (auto built = Vk::BuildHeapPassBindings(
            bindings.heapManager, layout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, forward.transResolve.bindings
        );
        !built) {
        return std::unexpected(built.error());
    }
    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          mappings = mappingArena.Map(forward.transResolve.bindings.mappings, bindings.sceneSet1HeapMappings);
    return forward.transResolve.pass.BuildHeap(
        device.ctx.Device(), shader, mappings, forward.transResolve.bindings.indexPushOffset, &device.pipelineBinaries
    );
}


auto FeatureBank::BakeSMAALUTs() -> std::expected<void, ErrorCode> {
    using SMAALUTPush = Slang::SMAALUTPush;

    const Vk::ShaderDesc shader = Vk::CreateShaderDesc<Shaders::Modules::SmaaLutCS>();
    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    return Vk::CreateHeapComputePass(device.ctx.Device(), shader, mappingArena.Map(bindings.bakeHeapBindings.mappings), bindings.bakeHeapBindings.indexPushOffset, &device.pipelineBinaries)
        .and_then([&](Vk::DynamicComputePass pass) -> std::expected<void, ErrorCode> {
            return resources.BakeComputeTexture2D<Shaders::Bake, Shaders::Modules::SmaaLutCS>(
                       pass, 160, 560, VK_FORMAT_R8G8B8A8_UNORM, SMAALUTPush {.width = 160, .height = 560, .mode = 0}
            )
                .and_then([&](uint32_t areaIdx) -> std::expected<uint32_t, ErrorCode> {
                    antiAliasing.smaaAreaTexIdx = areaIdx;
                    return resources.BakeComputeTexture2D<Shaders::Bake, Shaders::Modules::SmaaLutCS>(
                        pass, 64, 16, VK_FORMAT_R8G8B8A8_UNORM, SMAALUTPush {.width = 64, .height = 16, .mode = 1}
                    );
                })
                .transform([&](uint32_t searchIdx) -> void {
                    antiAliasing.smaaSearchTexIdx = searchIdx;
                    kLog.Debug("Area and search LUTs baked on GPU.");
                });
        });
}


auto FeatureBank::BuildLightingPipeline() -> std::expected<void, ErrorCode> {
    struct SpecData {
        int enableRTR = 0;
    };

    Vk::Specialization<SpecData> spec;
    Reflect::ForEachFieldInfo<SpecData>(spec);

    const std::array variants  = {SpecData {.enableRTR = 0}, SpecData {.enableRTR = 1}};
    const auto       specInfos = spec.Infos(std::span {variants});

    if (device.ctx.RayTracingSupported()) {
        return BuildPassVariants(device, bindings, post.lighting, Vk::MakeStageSource<Shaders::Modules::LightingVS>(),
            Vk::MakeStageSource<Shaders::Modules::LightingPS>(), {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8_UNORM}, specInfos
        );
    }
    return BuildPassVariants(device, bindings, post.lighting, Vk::MakeStageSource<Shaders::Modules::LightingNortVS>(),
        Vk::MakeStageSource<Shaders::Modules::LightingNortPS>(), {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8_UNORM}, specInfos
    );
}


auto FeatureBank::BuildReflectionPipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet1, Shaders::Modules::ReflectionVS, Shaders::Modules::ReflectionNortVS>() &&
            SceneShaderSetMatches<kSceneHeapSet1, Shaders::Reflection>(),
        "Reflection shaders (RT and NoRT) must bind GlobalSceneRegistry at Set 1 (matching sceneSet1HeapMappings) and pass-local bindings at Set 0."
    );
    struct SpecData {
        int enableSSR = 0;
        int enableRTR = 0;
    };

    Vk::Specialization<SpecData> spec;
    Reflect::ForEachFieldInfo<SpecData>(spec);

    const std::array variants = {
        SpecData {.enableSSR = 0, .enableRTR = 0}, SpecData {.enableSSR = 1, .enableRTR = 0}, SpecData {.enableSSR = 0, .enableRTR = 1},
        SpecData {.enableSSR = 1, .enableRTR = 1}
    };
    const auto specInfos = spec.Infos(std::span {variants});

    if (device.ctx.RayTracingSupported()) {
        return BuildPassVariants(device, bindings, reflectionPipeline.pass, Vk::MakeStageSource<Shaders::Modules::ReflectionVS>(),
            Vk::MakeStageSource<Shaders::Modules::ReflectionPS>(), {VK_FORMAT_R16G16B16A16_SFLOAT}, specInfos, false, &bindings.sceneSet1HeapMappings
        );
    }
    return BuildPassVariants(device, bindings, reflectionPipeline.pass, Vk::MakeStageSource<Shaders::Modules::ReflectionNortVS>(),
        Vk::MakeStageSource<Shaders::Modules::ReflectionNortPS>(), {VK_FORMAT_R16G16B16A16_SFLOAT}, specInfos, false, &bindings.sceneSet1HeapMappings
    );
}


auto FeatureBank::BuildSpecializedLightingPipelines() -> std::expected<void, ErrorCode> {
    return BuildLightingPipeline().and_then([&]() -> std::expected<void, ErrorCode> { return BuildReflectionPipelines(); });
}


auto FeatureBank::InitPostProcessing() -> std::expected<void, ErrorCode> {
    bindings.defaultSampler = Vk::Sampler::LinearClampToEdge();
    bindings.pointSampler   = Vk::Sampler::NearestClampToEdge();

    bindings.WritePointSamplerToHeap(bindings.pointSampler);
    return std::expected<void, ErrorCode> {}
        .and_then([&]() -> std::expected<void, ErrorCode> {
            auto passes = std::make_tuple(
                GraphicsPassDesc {
                    .pass        = antiAliasing.fxaa,
                    .vs          = Vk::MakeStageSource<Shaders::Modules::FxaaVS>(),
                    .ps          = Vk::MakeStageSource<Shaders::Modules::FxaaPS>(),
                    .colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT
                },
                // The SMAA pack is built by BuildSMAAPipeline() below, not by
                // BuildDescribedPass: the weight pass needs three specialized
                // pipeline variants, and BuildPassHelper would silently discard
                // them.
                GraphicsPassDesc {
                    .pass        = post.blit,
                    .vs          = Vk::MakeStageSource<Shaders::Modules::BlitVS>(),
                    .ps          = Vk::MakeStageSource<Shaders::Modules::BlitPS>(),
                    .colorFormat = presentation.presenter.GetPresentFormat()
                }
            );
            return std::apply(
                [this](auto&&... descs) -> std::expected<void, ErrorCode> {
                    std::expected<void, ErrorCode> fold {};
                    ((fold = fold.and_then([this, &descs]() -> std::expected<void, ErrorCode> { return BuildDescribedPass(device, bindings, descs); })), ...);
                    return fold;
                },
                passes
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildSMAAPipeline(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildSpecializedLightingPipelines(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildLightingResources(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildPostProcessResources(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildForwardResolveResources(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return fog.Build(device.ctx.Device(), bindings.heapManager, &device.pipelineBinaries); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildParticlePipelines(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildMeshParticlePipelines(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildDecalPipeline(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BakeSMAALUTs(); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return fog.InitializeNoise(device.ctx, device.allocator, device.stagingRingBuffer, device.graphicsCmdRing); })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            bindings.InitPassSamplerDescriptors(*this);
            return {};
        });
}


void FeatureBank::Release(Vk::Allocator& allocator) noexcept {
    uiRenderer.DestroyBuffers(allocator);
    shadows.DestroyResources(allocator);
    fog.DestroyNoise(allocator);
    forward.DestroyOITBuffers(allocator);
    allocator.DestroyBuffer(clusterBoundsBuffer);
    post.ltcMat = {};
    post.ltcAmp = {};
}

} // namespace ZHLN::Renderer
