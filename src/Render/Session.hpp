// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Context.hpp"
#include "Render/Frame.hpp"
#include "Render/PipelineCompiler.hpp"
#include "Render/Features/TransientDraw.hpp"
#include <expected>
#include <optional>
#include <span>

namespace ZHLN::Renderer {

/// The whole renderer behind the Context facade: the six subsystems composed
/// by value in strict dependency order, so member declaration order *is* the
/// construction order and reverse destruction order -- Device first and last,
/// outliving every reference the others store to it. Context owns one of
/// these; the subsystems never point back at it, and the only way in is the
/// four operations below plus the recorded-frame view.
struct Session {
    Device            device;
    Vk::HeapManager   heaps;
    // The open descriptor-heap frame transaction. Declared after `heaps` so
    // the token closes before the heap it points at is torn down.
    std::optional<Vk::HeapFrameScope> heapFrame;
    // Built whole by SceneBindings::Create in InitBindless (move-assigned
    // into this shell); peers formed their references at construction, so
    // the address must not move, and nothing calls into it before then.
    SceneBindings     bindings;
    PipelineCompiler  compiler {device, heaps, bindings};
    ResourceStore     resources {device, heaps, bindings};
    PresentationState presentation;
    FrameExecution    frame {device, heaps, bindings, resources, presentation};
    FeatureBank       features {device, heaps, bindings, resources, presentation, frame, compiler};

    explicit Session(PresentationTarget& target) noexcept: presentation(target, device, heaps) {
    }

    /// Opens this frame's descriptor-heap transaction; the previous token
    /// closes as the new one replaces it. `heapFrame` owns the token, so
    /// Release only has to reset the optional.
    void BeginFrameScope(uint32_t frameIndex) noexcept {
        heapFrame = heaps.BeginFrameScope(frameIndex);
    }

    /// The init sequence, in dependency order -- device and diagnostics,
    /// shadow resources, heaps, culling, core pipelines, presenter, compute
    /// pools, post-processing, UI, parallel recorders -- stopping at the
    /// first failure. `width`/`height` are the framebuffer size Context::Create
    /// negotiated with the target.
    [[nodiscard]] auto Init(const Config& cfg, int width, int height) -> std::expected<void, ErrorCode>;

    /// Bakes (or short-circuits) the environment radiance into the IBL payload
    /// and rebinds the static IBL descriptors. The payload itself lives in
    /// SceneBindings; the bake runs through this session's compiler.
    [[nodiscard]] auto ApplyEnvironmentRadiance(const EnvironmentRadianceDesc& desc) noexcept -> std::expected<void, ErrorCode>;

    /// Opens one frame across the subsystems: slot waits, staging and
    /// deletion-queue rollover, heap scope, profiler drain, recorder resets.
    /// Engaged `true` = the frame is open; engaged `false` = skipped (the
    /// resized path could not produce a framebuffer size, mirroring the empty
    /// optional Context::BeginFrame used to return).
    [[nodiscard]] auto BeginFrame() noexcept -> std::expected<bool, ErrorCode>;

    /// Acquires one destination image for recording, gathering the bindings,
    /// frame state and address block PresentationState needs from the members
    /// that own them.
    [[nodiscard]] auto AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<TargetKey>;

    /// Releases every subsystem in dependency order, draining first when
    /// `shouldDrain` says the device is healthy enough to wait on. Member
    /// destruction afterwards is the plain reverse-order teardown.
    void Release(bool shouldDrain) noexcept;

    /// Resets the joint ranges retiring in the now-idle current joint buffer.
    /// Called from BeginFrame between the slot waits and the frame open.
    void ClearRetiringJointRanges() noexcept;

    /// The recorded-frame view over this session's frame execution state and
    /// feature bundle at the presenter's current slot.
    [[nodiscard]] auto CurrentFrame() noexcept -> Frame {
        return Frame {frame, features, presentation.presenter.frameIndex};
    }

    /// Transient immediate geometry (see Features/TransientDraw.hpp): appended
    /// to the FeatureBank queue and flushed by the next RenderScene /
    /// DispatchSimulations, cleared at EndFrame/AbortFrame. Ribbon points are
    /// copied; the caller's spans need only live through these calls.
    void AddLines(std::span<const LineSegment> lines) noexcept;
    /// Ribbons queue their authored points verbatim; extrusion happens at
    /// flush time against the rendered view's CameraPose.
    void AddRibbons(std::span<const TransientRibbon> ribbons) noexcept;
    void AddBillboards(TextureID texture, std::span<const BillboardQuad> quads, bool additive) noexcept;
    void AddTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces) noexcept;
    void SubmitParticleEmitters(std::span<const ParticleEmitterSubmission> submissions) noexcept;
    void SubmitMeshParticleEmitters(std::span<const MeshParticleEmitterSubmission> submissions) noexcept;
    void ClearImmediateDraws() noexcept;

    // Session-level init orchestration over its three peers: bindless heap
    // bring-up (SceneBindings heaps + system textures, skeletal resources,
    // lighting LUTs, debug VBOs) and render-target recreation on resize.
    [[nodiscard]] auto InitBindless() -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto RecreateTargets(VkExtent2D ext) -> std::expected<void, ErrorCode>;

  private:
    [[nodiscard]] auto InitCorePipelines() -> std::expected<void, ErrorCode>;
};

} // namespace ZHLN::Renderer
