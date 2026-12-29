// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/DrawCommands.hpp"
#include "Render/DrawQueueManager.hpp"
#include "Render/FrameResources.hpp"
#include "Render/GPULayout.hpp"
#include "Render/Log.hpp"
#include "Render/PresentationState.hpp"
#include "Render/ResourceStore.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/TargetManager.hpp"
#include "Vulkan/Rendering.hpp"
#include <Core/ErrorCode.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Core/BatchResult.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/DebugDrawTypes.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/View.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <span>

namespace ZHLN::Renderer {

struct FeatureBank;

/// Per-frame transient state: reset between frames, read by whatever part of
/// the recording asks about it. Declared here because FrameExecution owns
/// the one live copy and Frame binds to it as `frame.state`.
struct FrameTransientState {
    bool computeSubmitted = false;

    bool inForkSecondary = false;

    bool hasSkinned = false;

    bool resized            = true;
    bool clusterBoundsDirty = true;

    void Reset() noexcept {
        computeSubmitted = false;
        inForkSecondary  = false;
        hasSkinned       = false;
    }
};

struct WorkerCmdContext {
    std::array<Vk::CommandPool<Vk::QueueTags::Graphics>, Vk::kFramesInFlight> pools;
    std::array<std::atomic<uint32_t>, Vk::kFramesInFlight>                    cmdCount {};
};

/// One frame in flight, owned end to end: the target graph, the per-frame
/// storage rings, the accumulation history, the draw queues, the settings
/// the frame records under, the transient frame state, the parallel
/// recorders and compute pools, the pending lines and emitter storage, the
/// TLAS scratch, and the live view/projection/uniform inputs every pass
/// reads through Frame. FeatureBank is the one peer above it, so the calls
/// that dispatch feature pipelines take it as an argument.
struct FrameExecution {
    Device&            device;
    SceneBindings&     bindings;
    ResourceStore&     resources;
    PresentationState& presentation;

    TargetManager targets;

    FrameResources frames;
    // Both halves share the same physical type; the explicit graph resolvers
    // identify whichever half is Previous or Current on a given frame.
    PingPong<Vk::RenderTarget<Res_AccumCurrent>> accumulationHistory;

    DrawQueueManager queues;
    GraphicsSettings settings {};

    FrameTransientState frameState;
    bool                frameOpen   = false;
    uint64_t            frameSerial = 0;

    static constexpr size_t      kParallelRecordingSlots = 2;
    PerFrame<Vk::ParallelCommandRecorder<kParallelRecordingSlots>> parallelRecorders;
    Vk::CommandPools<Vk::kFramesInFlight, Vk::QueueTags::Compute>  computePools;
    std::deque<WorkerCmdContext>                                   workerCmds;

    std::span<const LineSegment> pendingLines;
    uint32_t                     activeLineVertexCount = 0;

    ZHLN::Array<VkAccelerationStructureInstanceKHR> tlasInstancesScratch;

    Mat4x4       current_view_proj    = Mat4x4::Identity();
    Mat4x4       unjittered_view_proj = Mat4x4::Identity();
    Mat4x4       view_matrix          = Mat4x4::Identity();
    Mat4x4       shadowProjView       = Mat4x4::Identity();
    FrameUniforms currentUniforms     {};
    float         currentDt           = 0.0166f;

    // One emitter's particle storage. A renderer-owned buffer, and a typed one: the
    // count of particles it holds is its own Count(), so nothing beside it has to
    // remember the capacity it was allocated for.
    template <typename TParticle>
    struct EmitterStorageT {
        Vk::TypedBuffer<TParticle> buffer {};
        uint64_t              lastSeenFrame           = 0;
        bool                  allocationWarningLogged = false;
    };
    HashMap<uint64_t, EmitterStorageT<Particle>>   particleEmitters;
    HashMap<uint64_t, EmitterStorageT<Particle3D>> meshParticleEmitters;

    // A billboard group's per-frame vertex data. Each slot's buffers are mapped and
    // refilled where they are drawn, so the slot keeps no capacity beside them: a
    // buffer that is too small is replaced, and its Count() says so.
    struct BillboardSlot {
        uint32_t          textureIndex = 0;
        uint32_t          blendMode    = 0;
        ParticleAlignment alignment    = ParticleAlignment::CameraBillboard;
        uint32_t          serial       = 0;
        PerFrame<Vk::TypedBuffer<Particle>> buffers {};
    };
    ZHLN::Array<BillboardSlot> billboardSlots;
    ZHLN::Array<Particle>      billboardStaging;
    uint32_t                   billboardSerial = 0;

    static constexpr uint32_t kMaxLineVertices  = 500'000;
    static constexpr uint32_t kMaxDebugVertices = 500'000;

    FrameExecution(Device& deviceRef, SceneBindings& bindingsRef, ResourceStore& resourcesRef, PresentationState& presentationRef) noexcept:
        device(deviceRef),
        bindings(bindingsRef),
        resources(resourcesRef),
        presentation(presentationRef),
        targets(device.ctx, device.allocator, device.graphicsCmdRing) {
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitLineBuffers() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitDebugVertexBuffers() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitParallelRecorders();

    [[nodiscard]] auto UploadLights(FeatureBank& features, std::span<const Render::Light> lights, const FVec3& viewPos, const Mat4x4& viewMatrix) noexcept
        -> std::expected<uint32_t, ErrorCode>;

    void ApplySettings(GraphicsSettings incoming) noexcept;

    /// Resolves one emitter's storage, growing it to `maxParticles` when needed.
    /// Defined here because it is a template: the two maps differ in particle type
    /// and in nothing else.
    template <typename TParticle>
    [[nodiscard]] auto EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, uint64_t emitterId, uint32_t maxParticles)
        -> Vk::DeviceAddress<TParticle>;
    void EvictInactiveEmitters(Vk::DeletionQueue& deletionQueue) noexcept;
    void ClearEmitterBuffers(Vk::DeletionQueue& deletionQueue) noexcept;

    [[nodiscard]] auto DispatchSkinningPasses(FeatureBank& features, VkCommandBuffer cmd) -> BatchResult<SkinnedBlasEntry, ErrorCode>;
    void               BuildTLAS(VkCommandBuffer cmd, std::span<const SkinnedBlasEntry> skinnedBlas) noexcept;
    void               ApplySceneView(FeatureBank& features, const SceneView& view) noexcept;
    void               PrepareSceneFrame(FeatureBank& features, VkCommandBuffer cmd, const SceneView& view) noexcept;

    [[nodiscard]] auto ForkSecondariesActive() const noexcept -> bool {
        return frameState.inForkSecondary;
    }
    void ExecuteFork(VkCommandBuffer cmd, std::span<const Vk::ForkCall> bodies) noexcept;

    void RecordSceneFrame(FeatureBank& features, Vk::CommandBuffer<Vk::QueueTags::Graphics> cmd, const SceneView& view, const GraphicsSettings& settings);

    [[nodiscard]] std::expected<void, ErrorCode> RecreateTargets(FeatureBank& features, VkExtent2D ext);
    void               ApplyImageDebugNames(const SceneBindings& bindingsRef, ResourceStore& resourcesRef, const PresentationState& presentationRef) const noexcept;

    // The frame half of Context::ReleaseDevice(): emitter buffers retire
    // into the caller's deletion queue, recordings abort, and the target
    // graph, per-frame storage and accumulation history are destroyed
    // against the device allocator this struct already references.
    void Release(Vk::DeletionQueue& deletionQueue, bool drainDevice) noexcept;
};

template <typename TParticle>
auto FrameExecution::EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, const uint64_t emitterId, const uint32_t maxParticles)
    -> Vk::DeviceAddress<TParticle> {
    if (maxParticles == 0) {
        if (auto storage = emitters.Find(emitterId)) {
            device.deletionQueue.Enqueue(std::move(storage->buffer));
            emitters.Erase(emitterId);
        }
        return nullptr;
    }

    if (!emitters.Find(emitterId)) {
        emitters.InsertMove(emitterId, EmitterStorageT<TParticle> {});
    }
    auto storage = emitters.Find(emitterId);
    if (!storage) {
        return nullptr;
    }

    storage->lastSeenFrame = frameSerial;
    if (storage->buffer.Count() >= maxParticles) {
        storage->allocationWarningLogged = false;
        return storage->buffer.Address();
    }

    // Allocated and cleared on the GPU in one fill: the simulation's first frame
    // reads zeros rather than whatever the heap handed back. Any queue family may
    // touch it -- compute advances the particles, graphics draws them.
    auto created = Vk::TypedBuffer<TParticle>::Zero(
        device.allocator, device.transferCmdRing, maxParticles,
        Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex | Vk::BufferUsage::ShaderDeviceAddress, Vk::QueueSharing::AnyQueue
    );
    if (!created) {
        if (!storage->allocationWarningLogged) {
            kRenderLog.Warn("Could not allocate particle storage for emitter {} ({} particles): {}", emitterId, maxParticles, created.error());
            storage->allocationWarningLogged = true;
        }
        return nullptr;
    }

    // A grown emitter retires its old storage: the frame that reads it has already
    // been recorded, so the release is deferred like any other.
    device.deletionQueue.Enqueue(std::move(storage->buffer));
    storage->buffer                  = std::move(*created);
    storage->allocationWarningLogged = false;
    return storage->buffer.Address();
}

} // namespace ZHLN::Renderer
