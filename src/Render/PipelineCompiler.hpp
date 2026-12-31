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

/// Device handle is resolved per call via _ctx.Device(), so constructing this
/// beside Device (before the handle exists) is safe.
class PipelineCompiler {
  public:
    PipelineCompiler(Device& deviceArg, Vk::HeapManager& heapsRef, SceneBindings& bindingsRef) noexcept:
        _ctx(deviceArg.ctx),
        _heaps(heapsRef),
        _bindings(bindingsRef),
        _binaries(&deviceArg.pipelineBinaries) {
    }

    PipelineCompiler(const PipelineCompiler&)                    = delete;
    auto operator=(const PipelineCompiler&) -> PipelineCompiler& = delete;

    [[nodiscard]] auto SupportsMultiviewMesh() const noexcept -> bool {
        return _ctx.MeshShadersSupported() &&
               _ctx.HasFeature<VkPhysicalDeviceMeshShaderFeaturesEXT>([](const VkPhysicalDeviceMeshShaderFeaturesEXT& f) noexcept -> bool {
                   return f.multiviewMeshShader == VK_TRUE;
               });
    }

    template <typename Configure>
    [[nodiscard]] auto BuildSceneGraphics(Vk::ShaderStagesView stages, Configure&& configure) const noexcept {
        Vk::HeapMappingArena mappingArena {_heaps};
        const auto* sceneMappings = mappingArena.Map(_bindings.sceneHeapMappings);
        auto        builder       = std::forward<Configure>(configure)(
            Vk::PipelineBuilder {}.Shaders(stages).HeapMappings(sceneMappings, sceneMappings).Binaries(_binaries)
        );
        // Lvalue selects the untyped Build() const& returning Pipeline.
        return builder.Build(_ctx.Device());
    }

    [[nodiscard]] auto BuildComputePass(const Vk::ShaderDesc& shader, const Vk::HeapPassBindings& bindings) const noexcept
        -> std::expected<Vk::ComputePass<Vk::ComputeDomains::Dynamic>, ErrorCode> {
        Vk::HeapMappingArena mappingArena {_heaps};
        return Vk::CreateHeapComputePass(_ctx.Device(), shader, mappingArena.Map(bindings.mappings), bindings.indexPushOffset, _binaries);
    }

    [[nodiscard]] auto BakeHeapBindings() const noexcept -> const Vk::HeapPassBindings& {
        return _bindings.bakeHeapBindings;
    }
    [[nodiscard]] auto IblBakeHeapBindings() const noexcept -> const Vk::HeapPassBindings& {
        return _bindings.iblBakeHeapBindings;
    }

    [[nodiscard]] auto CreateImmediateScope() noexcept {
        return _heaps.CreateImmediateScope();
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
                _ctx.Device(), _heaps, shaders.View(), colorFormats, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive, _binaries,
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
                _ctx.Device(), _heaps, shaders.View(), colorFormats, specInfos, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, additive,
                _binaries, extraMappings
            );
        });
    }

    template <typename PassT>
    [[nodiscard]] auto BuildDescribedPass(const GraphicsPassDesc<PassT>& desc) noexcept -> std::expected<void, ErrorCode> {
        return BuildPassHelper(desc.pass, desc.vs, desc.ps, {desc.colorFormat}, desc.additive);
    }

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
        Vk::HeapMappingArena mappingArena {_heaps};
        return bound.pass.Init(_ctx.Device(), mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, _binaries);
    }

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
        Vk::HeapMappingArena mappingArena {_heaps};
        return bound.pass.BuildHeap(_ctx.Device(), shader, mappingArena.Map(bound.bindings.mappings), bound.bindings.indexPushOffset, _binaries);
    }

  private:
    Vk::Context&             _ctx;
    Vk::HeapManager&         _heaps;
    SceneBindings&           _bindings;
    Vk::PipelineBinaryStore* _binaries = nullptr;
};

static_assert(!std::is_aggregate_v<PipelineCompiler>, "PipelineCompiler is operations over private state, not a data bag.");

} // namespace ZHLN::Renderer
