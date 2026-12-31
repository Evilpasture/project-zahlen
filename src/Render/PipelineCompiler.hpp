// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Renderer.hpp"
#include "Render/SceneBindings.hpp"
#include "Vulkan/Pipeline/Builder.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Pipeline/FullscreenPass.hpp"
#include "Vulkan/Pipeline/HeapBindings.hpp"
#include <Core/ErrorCode.hpp>
#include <initializer_list>
#include <span>
#include <type_traits>

namespace ZHLN::Renderer {

template <typename PassT>
struct GraphicsPassDesc {
    PassT&                  pass;
    Vk::VertexStageSource   vs;
    Vk::FragmentStageSource ps;
    VkFormat                colorFormat;
    bool                    additive = false;
};

template <typename PassT>
GraphicsPassDesc(PassT&, Vk::VertexStageSource, Vk::FragmentStageSource, VkFormat, bool = false) -> GraphicsPassDesc<PassT>;

/// The device-side state every heap pipeline build reaches for, bundled once
/// at init: the device handle and its context queries, the scene bindings
/// (scene mappings, bake bindings; the heap manager behind its operations)
/// and the pipeline binary
/// store. The build helpers used to take `(Device&, SceneBindings&)` just to
/// unpack device.ctx.Device(), the bindings' heap operations and
/// &device.pipelineBinaries at every call; they are methods here instead. One
/// compiler lives with the subsystems it serves (Session holds it, FeatureBank
/// shares it): the VkDevice handle is resolved per call through _ctx.Device(),
/// so constructing it beside the Device -- before the handle exists -- is safe.
///
/// Tell, don't ask: the context, bindings and binary store stay private.
/// Callers get operations (BuildPassHelper, BuildSceneGraphics, ...),
/// capability answers (SupportsMultiviewMesh) and the two immutable bake
/// binding tables -- never the device handle or the heap manager. State that
/// only existed for IBLProcessor::Bake's uploads/dispatches (allocator,
/// command ring) is not compiler state at all and is passed to Bake directly.
class PipelineCompiler {
  public:
    PipelineCompiler(Device& deviceArg, SceneBindings& bindingsRef) noexcept:
        _ctx(deviceArg.ctx),
        _bindings(bindingsRef),
        _binaries(&deviceArg.pipelineBinaries) {
    }

    PipelineCompiler(const PipelineCompiler&)                    = delete;
    auto operator=(const PipelineCompiler&) -> PipelineCompiler& = delete;

    // Capability query instead of leaking Vk::Context&: does this physical
    // device support the multiview mesh-shader path Shadow compiles?
    [[nodiscard]] auto SupportsMultiviewMesh() const noexcept -> bool {
        return _ctx.MeshShadersSupported() &&
               _ctx.HasFeature<VkPhysicalDeviceMeshShaderFeaturesEXT>([](const VkPhysicalDeviceMeshShaderFeaturesEXT& f) noexcept -> bool {
                   return f.multiviewMeshShader == VK_TRUE;
               });
    }

    // Scene graphics pipeline (Shadow cascades/atlas): injects the scene
    // heap mappings, binary store and VkDevice; the caller only configures
    // pipeline state. The mapping arena stays alive until Build() returns.
    template <typename Configure>
    [[nodiscard]] auto BuildSceneGraphics(Vk::ShaderStagesView stages, Configure&& configure) const noexcept {
        Vk::HeapMappingArena mappingArena {_bindings.HeapManagerRef()};
        return [&] {
            const auto* sceneMappings = mappingArena.Map(_bindings.sceneHeapMappings);
            auto        builder       = std::forward<Configure>(configure)(
                Vk::PipelineBuilder {}.Shaders(stages).HeapMappings(sceneMappings, sceneMappings).Binaries(_binaries)
            );
            // Lvalue on purpose: the untyped builder's const& Build returns
            // expected<Pipeline>; the const&& overload would select the
            // typed-pipeline state machine instead.
            return builder.Build(_ctx.Device());
        }();
    }

    // Heap-indexed bake compute pass (IBL): wraps the mapping arena so the
    // caller never touches the heap manager or the device handle.
    [[nodiscard]] auto BuildComputePass(const Vk::ShaderDesc& shader, const Vk::HeapPassBindings& bindings) const noexcept
        -> std::expected<Vk::ComputePass<Vk::ComputeDomains::Dynamic>, ErrorCode> {
        Vk::HeapMappingArena mappingArena {_bindings.HeapManagerRef()};
        return [&] {
            return Vk::CreateHeapComputePass(_ctx.Device(), shader, mappingArena.Map(bindings.mappings), bindings.indexPushOffset, _binaries);
        }();
    }

    // The immutable bake binding tables, for WriteParameters calls that
    // legitimately need the table itself (not the manager behind it).
    [[nodiscard]] auto BakeHeapBindings() const noexcept -> const Vk::HeapPassBindings& {
        return _bindings.bakeHeapBindings;
    }
    [[nodiscard]] auto IblBakeHeapBindings() const noexcept -> const Vk::HeapPassBindings& {
        return _bindings.iblBakeHeapBindings;
    }

    [[nodiscard]] auto CreateImmediateScope() noexcept {
        return _bindings.HeapManagerRef().CreateImmediateScope();
    }

    template <typename LayoutT>
    [[nodiscard]] auto BuildPassHelper(
        Vk::FullscreenPass<LayoutT>&  pass,
        Vk::VertexStageSource         vs,
        Vk::FragmentStageSource       ps,
        std::initializer_list<VkFormat> colorFormats,
        bool                            additive      = false,
        const Vk::HeapMappingTable*     extraMappings = nullptr
    ) noexcept -> std::expected<void, ErrorCode> {
        return LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return pass.BuildHeap(
                _ctx.Device(), _bindings.HeapManagerRef(), shaders.View(), colorFormats, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive, _binaries,
                extraMappings
            );
        });
    }

    template <typename LayoutT>
    [[nodiscard]] auto BuildPassVariants(
        Vk::FullscreenPass<LayoutT>&        pass,
        Vk::VertexStageSource               vs,
        Vk::FragmentStageSource             ps,
        std::initializer_list<VkFormat>     colorFormats,
        std::span<const VkSpecializationInfo> specInfos,
        bool                                  additive      = false,
        const Vk::HeapMappingTable*           extraMappings = nullptr
    ) noexcept -> std::expected<void, ErrorCode> {
        return LoadAndCreateShaders(vs, ps).and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return pass.BuildHeapVariants(
                _ctx.Device(), _bindings.HeapManagerRef(), shaders.View(), colorFormats, specInfos, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive,
                _binaries, extraMappings
            );
        });
    }

    template <typename PassT>
    [[nodiscard]] auto BuildDescribedPass(const GraphicsPassDesc<PassT>& desc) noexcept -> std::expected<void, ErrorCode> {
        return BuildPassHelper(desc.pass, desc.vs, desc.ps, {desc.colorFormat}, desc.additive);
    }

    // Binds one heap-indexed compute pass: reflect the descriptor set, allocate its
    // heap rows, then build the pipeline against those rows. The reflected layout is
    // a local -- it is consumed entirely inside this call, so nothing keeps a copy of
    // it alive on the frame the way the old per-pass layout fields did.
    template <Vk::ShaderProgram Module, typename PushConstants>
    [[nodiscard]] auto BuildBoundTyped(Vk::BoundComputePass<Vk::TypedComputePass<Module, PushConstants>>& bound) -> std::expected<void, ErrorCode> {
        const auto          shader = Vk::CreateShaderDesc<Module>();
        Vk::ReflectedLayout layout;
        if (!layout.Build(_ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
            return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
        }
        if (auto built = _bindings.BuildFramePassBindings(layout.sets[0], bound.bindings); !built) {
            return std::unexpected(built.error());
        }
        Vk::HeapMappingArena mappingArena {_bindings.HeapManagerRef()};
        return [&] {
            return bound.pass.Init(_ctx.Device(), mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, _binaries);
        }();
    }

    // The runtime-SPIR-V twin of BuildBoundTyped, for passes that are not template
    // instantiations over a shader module.
    [[nodiscard]] auto BuildBoundDynamic(Vk::BoundComputePass<Vk::DynamicComputePass>& bound, std::span<const uint8_t> spirv)
        -> std::expected<void, ErrorCode> {
        const auto          shader = Vk::CreateShaderDesc(spirv);
        Vk::ReflectedLayout layout;
        if (!layout.Build(_ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
            return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
        }
        if (auto built = _bindings.BuildFramePassBindings(layout.sets[0], bound.bindings); !built) {
            return std::unexpected(built.error());
        }
        Vk::HeapMappingArena mappingArena {_bindings.HeapManagerRef()};
        return [&] {
            return bound.pass.BuildHeap(_ctx.Device(), shader, mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, _binaries);
        }();
    }

  private:
    Vk::Context&             _ctx;
    SceneBindings&           _bindings;
    Vk::PipelineBinaryStore* _binaries = nullptr;
};

static_assert(!std::is_aggregate_v<PipelineCompiler>, "PipelineCompiler is operations over private state, not a data bag.");

} // namespace ZHLN::Renderer
