// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/FrameResources.hpp"
#include "Render/GPULayout.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/TargetManager.hpp"
#include "Vulkan/Header.hpp"
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <cstdint>

namespace ZHLN::Renderer {

/// One recorded frame.
///
/// Three kinds of thing, and nothing else:
///
///   * its identity -- which frames-in-flight slot it occupies;
///   * its storage  -- FrameResources::Slice: this frame's line VBO, light array,
///                     cluster grid, TLAS and joint-ring slots as plain
///                     references, so `frame.lightStorageBuffers` is the whole
///                     access path;
///   * its inputs   -- the matrices, uniforms, timestep, viewport and mesh
///                     shading decision the frame was started with, plus the
///                     targets it draws into and the settings it runs under.
///
/// Everything that outlives the frame is reached through the subsystem
/// references below -- `frame.device`, `frame.heaps`, `frame.bindings`,
/// `frame.resources`, `frame.presentation`, `frame.execution` (this frame's
/// owning state), and `frame.features` -- so a pass can see where the frame
/// ends and route each access to the subsystem that owns the field.
///
/// Lifetime: created by the frame loop when a frame begins, gone when its
/// recording ends. It is a struct of references, so a temporary cannot bind to
/// the `Frame&` a pass takes: the frame owns one, and passes borrow it.
struct Frame: FrameResources::Slice {
    Frame(
        Device&            deviceRef,
        Vk::HeapManager&   heapsRef,
        SceneBindings&     bindingsRef,
        ResourceStore&     resourcesRef,
        PresentationState& presentationRef,
        FrameExecution&    executionRef,
        FeatureBank&       featuresRef,
        uint32_t           inFlight
    ) noexcept;

    /// The recording entry points' constructor: everything but the feature
    /// bundle and the slot is reached through the execution state this frame
    /// belongs to, so callers name the two things that are actually theirs.
    Frame(FrameExecution& executionRef, FeatureBank& featuresRef, uint32_t inFlight) noexcept;

    Device&            device;
    Vk::HeapManager&   heaps;
    SceneBindings&     bindings;
    ResourceStore&     resources;
    PresentationState& presentation;
    FrameExecution&    execution;
    FeatureBank&       features;

    /// The slot in every PerFrame<> this frame owns. This is what call sites used
    /// to fetch as `presenter.frameIndex` -- a frames-in-flight counter that lives
    /// on presentation state for reasons that have nothing to do with buffers. The
    /// swapchain image this frame presents into is a different number and stays
    /// with the destination.
    uint32_t inFlight = 0;

    /// The target manager this frame draws into. The graph binder
    /// (ResourceBinder::AutoBind) reaches the target graph through this name.
    TargetManager& targets;

    /// The render targets this frame draws into (TargetManager::Graph()).
    TargetManager::GraphResources& graphResources;

    /// The configuration this frame is recorded under, as it stood when the frame
    /// began.
    const GraphicsSettings& settings;

    /// computeSubmitted / inForkSecondary / hasSkinned / resized / clusterBoundsDirty.
    FrameTransientState& state;

    /// Frame inputs. FrameExecution holds the one live copy -- they are written by
    /// the app-facing entry points before and while the frame records -- and the
    /// frame sees them as its own; binding them here keeps that single source of
    /// truth while giving pass code frame language instead of a walk into the
    /// execution state.
    const Mat4x4&        viewProj;
    const Mat4x4&        unjitteredViewProj;
    const Mat4x4&        view;
    const Mat4x4&        shadowProjView;
    const FrameUniforms& uniforms;
    const float&         dt;

    /// Resolved once when the frame begins instead of recomputed by every pass
    /// that asks: EffectiveViewport() over the scene-color extent, and whether
    /// mesh shading is available and enabled this frame.
    VkViewport viewport {};
    bool       meshShading = false;

    const uint32_t& activeLineVertexCount;

    /// The depth target of the destination this frame presents into.
    [[nodiscard]] auto ActiveDepthTarget() noexcept -> Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>&;

    // The recording verbs: what the frame does with its execution state and
    // feature bundle, said on the frame itself instead of on FrameExecution
    // taking the frame back as a parameter.
    [[nodiscard]] auto UploadLights(std::span<const Render::Light> lights, const FVec3& viewPos, const Mat4x4& viewMatrix) noexcept
        -> std::expected<uint32_t, ErrorCode>;
    [[nodiscard]] auto DispatchSkinningPasses(VkCommandBuffer cmd) -> BatchResult<SkinnedBlasEntry, ErrorCode>;
    void               ApplySceneView(const SceneView& sceneView) noexcept;
    void               PrepareSceneFrame(VkCommandBuffer cmd, const SceneView& sceneView) noexcept;
    void               RecordSceneFrame(Vk::CommandBuffer<Vk::QueueTags::Graphics> cmd, const SceneView& sceneView, const GraphicsSettings& sceneSettings);

    /// This frame's heap-push addresses as a value, collected from the slice
    /// above and the morph-delta buffer: reading them out once, here, is what
    /// lets SceneBindings' stream entry points take a block instead of three
    /// subsystems.
    [[nodiscard]] auto AddressBlock() const noexcept -> FrameAddressBlock {
        return CollectFrameAddressBlock(*this, resources.morphDeltasBuffer.Address().Get());
    }
};

} // namespace ZHLN::Renderer
