// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Diagnostics.hpp"
#include "Vulkan/Core/FrameStorage.hpp"
#include "Vulkan/Memory/FrameArena.hpp"
#include "Vulkan/Memory/SlabAllocator.hpp"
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

    // Deterministic pool backing: one paged bump arena per frame-in-flight
    // slot for frame-transient buffers, and one free-list slab for buffers
    // allocated and freed mid-run. Subsystems hold BufferSpan views into
    // these pages; Device alone destroys the pages, once, in Release().
    PerFrame<Vk::FrameArena> frameArenas;
    Vk::SlabAllocator        dynamicSlab;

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

    // Span allocation bound to this Device: subsystems ask Device for
    // sub-allocations instead of threading (allocator, frameArenas,
    // transferCmdRing) through every call site. The allocator member is
    // declared before both pools, so it outlives them; Release() destroys
    // the pool pages while the allocator is still alive to destroy them with.
    template <typename T>
    [[nodiscard]] auto AllocatePerFrame(
        size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<PerFrame<Vk::BufferSpan<T>>, ErrorCode> {
        PerFrame<Vk::BufferSpan<T>> resources;
        for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
            auto span = frameArenas[i].Allocate<T>(allocator, count, usage, memUsage, sharing);
            if (!span) {
                return std::unexpected(span.error());
            }
            resources[i] = *span;
        }
        return std::expected<PerFrame<Vk::BufferSpan<T>>, ErrorCode> {std::move(resources)};
    }

    template <typename T>
    [[nodiscard]] auto AllocatePerFrame(
        size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, VkDeviceSize minAlignment,
        Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<PerFrame<Vk::BufferSpan<T>>, ErrorCode> {
        PerFrame<Vk::BufferSpan<T>> resources;
        for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
            auto span = frameArenas[i].Allocate<T>(allocator, count, usage, memUsage, minAlignment, sharing);
            if (!span) {
                return std::unexpected(span.error());
            }
            resources[i] = *span;
        }
        return std::expected<PerFrame<Vk::BufferSpan<T>>, ErrorCode> {std::move(resources)};
    }

    // Raw-byte twin for variable-size payloads (e.g. AS sizes) that have no
    // element type; mirrors FrameArena::AllocateBytes.
    [[nodiscard]] auto AllocatePerFrameBytes(
        size_t bytes, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<PerFrame<Vk::BufferSpan<void>>, ErrorCode> {
        PerFrame<Vk::BufferSpan<void>> resources;
        for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
            auto span = frameArenas[i].AllocateBytes(allocator, bytes, usage, memUsage, sharing);
            if (!span) {
                return std::unexpected(span.error());
            }
            resources[i] = *span;
        }
        return std::expected<PerFrame<Vk::BufferSpan<void>>, ErrorCode> {std::move(resources)};
    }

    [[nodiscard]] auto AllocatePerFrameBytes(
        size_t bytes, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, VkDeviceSize minAlignment,
        Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<PerFrame<Vk::BufferSpan<void>>, ErrorCode> {
        PerFrame<Vk::BufferSpan<void>> resources;
        for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
            auto span = frameArenas[i].AllocateBytes(allocator, bytes, usage, memUsage, minAlignment, sharing);
            if (!span) {
                return std::unexpected(span.error());
            }
            resources[i] = *span;
        }
        return std::expected<PerFrame<Vk::BufferSpan<void>>, ErrorCode> {std::move(resources)};
    }

    template <typename T>
    [[nodiscard]] auto AllocateFrameSlot(
        uint32_t slot, size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage,
        Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<Vk::BufferSpan<T>, ErrorCode> {
        return frameArenas[slot].Allocate<T>(allocator, count, usage, memUsage, sharing);
    }

    template <typename T>
    [[nodiscard]] auto AllocateFrameSlot(
        uint32_t slot, size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, VkDeviceSize minAlignment,
        Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<Vk::BufferSpan<T>, ErrorCode> {
        return frameArenas[slot].Allocate<T>(allocator, count, usage, memUsage, minAlignment, sharing);
    }

    template <typename T>
    [[nodiscard]] auto AllocateDynamic(
        size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<Vk::BufferSpan<T>, ErrorCode> {
        return dynamicSlab.Allocate<T>(allocator, count, usage, memUsage, sharing);
    }

    template <typename T>
    [[nodiscard]] auto AllocateDynamic(
        size_t count, Vk::BufferUsage usage, Vk::MemoryUsage memUsage, VkDeviceSize minAlignment,
        Vk::QueueSharing sharing = Vk::QueueSharing::Exclusive
    ) -> std::expected<Vk::BufferSpan<T>, ErrorCode> {
        return dynamicSlab.Allocate<T>(allocator, count, usage, memUsage, minAlignment, sharing);
    }

    template <typename T>
    [[nodiscard]] auto ZeroDynamic(size_t count, Vk::BufferUsage usage, Vk::QueueSharing sharing = Vk::QueueSharing::AnyQueue)
        -> std::expected<Vk::BufferSpan<T>, ErrorCode> {
        return dynamicSlab.Zero<T>(allocator, transferCmdRing, count, usage, sharing);
    }

    template <typename T>
    void RetireDynamic(const Vk::BufferSpan<T>& span, uint64_t frameSerial) noexcept {
        dynamicSlab.Retire(span, frameSerial);
    }

    void SweepDynamic(uint64_t completedThrough) noexcept {
        dynamicSlab.Sweep(completedThrough);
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
        for (auto& arena: frameArenas) {
            arena.Release(allocator);
        }
        dynamicSlab.Release(allocator);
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
