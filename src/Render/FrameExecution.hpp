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
#include "Render/Material.hpp"
#include <Zahlen/Render/Vertex.hpp>
#include "Vulkan/Rendering.hpp"
#include <Core/ErrorCode.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Core/BatchResult.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/ImmediateDrawTypes.hpp>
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
class FrameExecution {
  public:
    Device&            device;
    Vk::HeapManager&   heaps;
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

  private:
    // Frame-lifecycle state, moved only through the mutators below. The
    // serial stands apart from the open flag: it advances only once a
    // frame's resources have reset cleanly (see Session::BeginFrame),
    // never on a failed begin. The mutators are private to the owner:
    // Session drives the lifecycle and Context may force-close on abort
    // paths; passes observe through FrameOpen() / FrameSerial() and
    // cannot drive it, even with a Frame& in hand.
    friend struct Session;
    friend class Context;

    bool     _frameOpen   = false;
    uint64_t _frameSerial = 0;

    void BeginFrame() noexcept {
        _frameOpen = true;
    }
    void EndFrame() noexcept {
        _frameOpen = false;
    }
    void AdvanceFrameSerial() noexcept {
        ++_frameSerial;
    }

  public:
    [[nodiscard]] auto FrameOpen() const noexcept -> bool {
        return _frameOpen;
    }
    [[nodiscard]] auto FrameSerial() const noexcept -> uint64_t {
        return _frameSerial;
    }

    static constexpr size_t      kParallelRecordingSlots = 2;
    PerFrame<Vk::ParallelCommandRecorder<kParallelRecordingSlots>> parallelRecorders;
    Vk::CommandPools<Vk::kFramesInFlight, Vk::QueueTags::Compute>  computePools;
    std::deque<WorkerCmdContext>                                   workerCmds;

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
        Vk::BufferSpan<TParticle> buffer {};  // slab-owned; see Device::dynamicSlab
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
        PerFrame<Vk::BufferSpan<Particle>> buffers {};
    };
    ZHLN::Array<BillboardSlot> billboardSlots;
    ZHLN::Array<Particle>      billboardStaging;
    uint32_t                   billboardSerial = 0;

    static constexpr uint32_t kMaxLineVertices  = 500'000;
    static constexpr uint32_t kMaxDebugVertices = 500'000;

    FrameExecution(Device& deviceRef, Vk::HeapManager& heapsRef, SceneBindings& bindingsRef, ResourceStore& resourcesRef, PresentationState& presentationRef) noexcept:
        device(deviceRef),
        heaps(heapsRef),
        bindings(bindingsRef),
        resources(resourcesRef),
        presentation(presentationRef),
        targets(device.ctx, device.allocator, device.graphicsCmdRing) {
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitLineBuffers() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitDebugVertexBuffers() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitParallelRecorders();


    void ApplySettings(GraphicsSettings incoming) noexcept;

    /// Resolves one emitter's storage, growing it to `maxParticles` when needed.
    /// Defined here because it is a template: the two maps differ in particle type
    /// and in nothing else.
    template <typename TParticle>
    [[nodiscard]] auto EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, uint64_t emitterId, uint32_t maxParticles)
        -> Vk::DeviceAddress<TParticle>;
    // Transient-draw processors: the per-frame submissions queued on the
    // context (see Features/TransientDraw.hpp) are consumed through these --
    // emitter submissions at dispatch time, billboards and immediate
    // triangles at scene-record time.
    void SubmitParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const Particles::Emitter& desc, TextureID texture, bool additive);
    void SubmitMeshParticleEmitter(uint64_t emitterId, uint32_t maxParticles, const Particles::MeshEmitter& desc, const MeshBuffers& mesh, MaterialID mat);
    void DrawBillboards(TextureID texture, std::span<const BillboardQuad> billboards, bool additive);
    void DrawDebugTriangles(std::span<const VertexPosition> positions, std::span<const VertexSurface> surfaces, const Material& material) noexcept;

    void EvictInactiveEmitters() noexcept;
    void ClearEmitterBuffers() noexcept;

    void               BuildTLAS(VkCommandBuffer cmd, std::span<const SkinnedBlasEntry> skinnedBlas) noexcept;

    [[nodiscard]] auto ForkSecondariesActive() const noexcept -> bool {
        return frameState.inForkSecondary;
    }
    void ExecuteFork(VkCommandBuffer cmd, std::span<const Vk::ForkCall> bodies) noexcept;

    void               ApplyImageDebugNames() const noexcept;

    // The frame half of Session::Release(): emitter buffers retire
    // into the caller's deletion queue, recordings abort, and the target
    // graph, per-frame storage and accumulation history are destroyed
    // against the device allocator this struct already references.
    void Release() noexcept;
};

template <typename TParticle>
auto FrameExecution::EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, const uint64_t emitterId, const uint32_t maxParticles)
    -> Vk::DeviceAddress<TParticle> {
    if (maxParticles == 0) {
        if (auto storage = emitters.Find(emitterId)) {
            device.RetireDynamic(storage->buffer, _frameSerial);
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

    storage->lastSeenFrame = _frameSerial;
    if (storage->buffer.Count() >= maxParticles) {
        storage->allocationWarningLogged = false;
        return storage->buffer.Address();
    }

    // Allocated and cleared on the GPU in one fill: the simulation's first frame
    // reads zeros rather than whatever the heap handed back. Any queue family may
    // touch it -- compute advances the particles, graphics draws them.
    auto created = device.ZeroDynamic<TParticle>(
        maxParticles,
        Vk::BufferUsage::Storage | Vk::BufferUsage::Vertex | Vk::BufferUsage::ShaderDeviceAddress, Vk::QueueSharing::AnyQueue
    );
    if (!created) {
        if (!storage->allocationWarningLogged) {
            kRenderLog.Warn("Could not allocate particle storage for emitter {} ({} particles): {}", emitterId, maxParticles, created.error());
            storage->allocationWarningLogged = true;
        }
        return nullptr;
    }

    // A grown emitter retires its old storage into the slab: the block only
    // returns to the free list once the frame that may still read it has
    // completed (see SlabAllocator::Retire/Sweep).
    device.RetireDynamic(storage->buffer, _frameSerial);
    storage->buffer                  = *created;
    storage->allocationWarningLogged = false;
    return storage->buffer.Address();
}

} // namespace ZHLN::Renderer
