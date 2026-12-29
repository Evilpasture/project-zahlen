// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Diagnostics.hpp"
#include "Vulkan/Rendering.hpp"
#include <Core/ErrorCode.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <cstdint>
#include <expected>

namespace ZHLN::Renderer {

struct Config;
struct SceneBindings;
struct ResourceStore;
struct PresentationState;
struct FrameExecution;
struct FeatureBank;

/// The Vulkan device and everything that is torn down with it, declared first
/// because every other subsystem reaches it by reference: the context, the
/// allocator, the two command rings and their staging rings, the deletion
/// queue every deferred destruction drains through, the pipeline binary
/// store, and the diagnostics that watch all of it. What the frame, the
/// heaps, the resources, the presentation state and the features hold lives
/// in their own subsystem headers; this struct holds none of it.
struct Device {
    Vk::Context   ctx;
    Vk::Allocator allocator;

    mutable Vk::CommandRing<Vk::QueueTags::Graphics, 8> graphicsCmdRing;
    mutable Vk::CommandRing<Vk::QueueTags::Transfer, 8> transferCmdRing;
    Vk::StagingRingBuffer                               stagingRingBuffer;
    mutable Vk::StagingRingBuffer                       transferRingBuffer;
    Vk::DeletionQueue                                   deletionQueue;

    Vk::PipelineBinaryStore pipelineBinaries;
    Diagnostics             diagnostics;
    String64                appName;
    bool                    drainOnDestroy   = true;
    bool                    enableMeshShading = true;

    Device() noexcept: diagnostics(ctx) {
    }

    [[nodiscard]] bool MeshShadingActive() const noexcept {
        return enableMeshShading && ctx.MeshShadersSupported();
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitDiagnosticsAndProfiling();

    // Dispatches the hang-gpu compute pass from FeatureBank when a frame
    // command buffer is recording, and on an immediate command otherwise.
    [[nodiscard]] auto ProvokeDeviceLostInternal(const FeatureBank& features, const PresentationState& presentation) const
        -> std::expected<void, ErrorCode>;

    // The device half of Context::ReleaseDevice(): drain the deletion queue
    // every subsystem retired its resources into, then tear the rings down
    // with drainDevice so a dead device never blocks on a wait, detach the
    // allocator's address tracker, and shut diagnostics down. The allocator
    // and the Vk::Context that own the rest are members declared above, so
    // they are destroyed last when the owning unique_ptr resets.
    void Release(bool drainDevice) noexcept {
        deletionQueue.Drain();
        stagingRingBuffer.Cleanup(drainDevice);
        transferRingBuffer.Cleanup(drainDevice);
        (void)graphicsCmdRing.Cleanup(drainDevice);
        (void)transferCmdRing.Cleanup(drainDevice);
        allocator.DetachAddressTracker();
        diagnostics.gpuDiagnostics.Shutdown();
    }
};

/// The composition root's init sequence: the one function that knows every
/// subsystem, because it constructs them. Runs in dependency order -- device
/// and diagnostics, shadow resources, heaps, culling, core pipelines,
/// presenter, compute pools, post-processing, UI, parallel recorders -- and
/// stops at the first failure.
[[nodiscard]] auto InitSubsystems(
    Device&            device,
    SceneBindings&     bindings,
    ResourceStore&     resources,
    PresentationState& presentation,
    FrameExecution&    frame,
    FeatureBank&       features,
    const Config&      cfg,
    int                width,
    int                height
) -> std::expected<void, ErrorCode>;

} // namespace ZHLN::Renderer

template <>
struct ZHLN::Vk::FormatOf<float[3]> {
    static constexpr auto value = VK_FORMAT_R32G32B32_SFLOAT;
};
template <>
struct ZHLN::Vk::FormatOf<ZHLN::Packed1010102> {
    static constexpr auto value = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
};
template <>
struct ZHLN::Vk::FormatOf<ZHLN::PackedHalf2> {
    static constexpr auto value = VK_FORMAT_R16G16_SFLOAT;
};
template <>
struct ZHLN::Vk::FormatOf<ZHLN::PackedRGBA8> {
    static constexpr auto value = VK_FORMAT_R8G8B8A8_UNORM;
};
