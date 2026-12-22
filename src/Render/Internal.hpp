// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Zahlen/Core/BatchResult.hpp"
#include "Presentation/Target.hpp"
#include "Render/ComputePassResources.hpp"
#include "Render/DeviceLoss.hpp"
#include "Render/DrawCommands.hpp"
#include "Render/FrameDestinations.hpp"
#include "Render/FrameResources.hpp"
#include "Render/GeometryManager.hpp"
#include "Render/GPULayout.hpp"
#include "Render/JointRangeAllocator.hpp"
#include "Render/PipelineRegistry.hpp"
#include "Render/Diagnostics.hpp"
#include "Render/Renderer.hpp"
#include "Render/TargetManager.hpp"
#include "Render/TextureManager.hpp"
#include "Render/Features/Shadow.hpp"
#include "Render/Features/VolumetricFogSystem.hpp"
#include "Render/Passes/SceneDrawResources.hpp"
#include "Render/Passes/AA/Resources.hpp"
#include "Render/Passes/Culling/Resources.hpp"
#include "Render/Passes/Forward/Resources.hpp"
#include "Render/Passes/GBuffer/DecalResources.hpp"
#include "Render/Passes/PostProcess/Resources.hpp"
#include "Render/Passes/Simulation/ParticleUpdateResources.hpp"
#include "Render/UI/UI.hpp"
#include "Vulkan/Rendering.hpp"
#include "Vulkan/Diagnostics/GPU.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Core/MemoryPool.hpp>
#include <Core/RadixSort.hpp>
#include <Core/Error.hpp>
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <Threading/Mutex.hpp>
#include <Threading/TaskSystem.hpp>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <Render/Render.hpp>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer {

struct TaskSystemScheduler {
    template <typename... Tasks>
    void Dispatch(Tasks&&... tasks) const {
        TaskSystem::ParallelInvoke(std::forward<Tasks>(tasks)...);
    }
};

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer {

[[nodiscard]] inline auto AsFrameError(ErrorCode code) noexcept -> ErrorCode {
    return IsDeviceLost(code) ? ErrorCode {FrameResult::DeviceLost} : code;
}

void ApplyImageDebugNames(Context::Impl& impl) noexcept;

using GlobalSceneLayout    = Vk::ReflectedLayout;
using CullingLayout        = Vk::ReflectedLayout;
using HiZGenerateLayout    = Vk::ReflectedLayout;
using ClusterCullingLayout = Vk::ReflectedLayout;
using BakeLayout           = Vk::ReflectedLayout;
using DecalLayout          = Vk::ReflectedLayout;

namespace Resource {
}

struct Context::Impl: Device {
    struct UISubmission {
        WindowID                    window;
        std::vector<UIBatch>        batches;
        std::vector<VertexPosition> positions;
        std::vector<VertexSurface>  surfaces;
    };
    std::vector<UISubmission> submittedUI;

    struct RenderState {
        SceneDrawResources<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL> initialState;
        Vk::TypedImage<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>                                           finalColor;
        Vk::TypedImage<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>                                           bloomFinal;
        SceneDrawResources<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL> resourcesForAA;
        SceneDrawResources<VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL> aaResult;
    };

    static constexpr uint32_t SHADOW_RES   = TargetManager::kShadowResolution;
    static constexpr uint32_t NUM_CASCADES = TargetManager::kCascades;

    static constexpr uint32_t kMaxLineVertices               = 500'000;
    static constexpr uint32_t kMaxDebugVertices              = 500'000;
    static constexpr uint32_t kGpuCullingMaxInstances        = 8'192;
    static constexpr uint32_t kGpuCullingMaxBatches          = 256;
    static constexpr uint32_t kGpuCullingMaxVisibleInstances = kGpuCullingMaxInstances * kGpuCullingMaxBatches;

    PresentationTarget&                                           presentationTarget;
    String64                                                      appName;
    Vk::PipelineBinaryStore                                       pipelineBinaries;
    PresentationMode                                              presentationMode = PresentationMode::NativeSwapchain;
    DeviceLostPolicy                                              deviceLostPolicy = DeviceLostPolicy::Recover;
    std::atomic<bool>                                             deviceLost {false};
    bool                                                          drainOnDestroy   = true;
    Vk::CommandPools<Vk::kFramesInFlight, Vk::QueueTags::Compute> computePools;
    mutable Vk::CommandRing<Vk::QueueTags::Compute, 8>            computeCmdRing;

    std::unique_ptr<Vk::SubmittedStagingWork> submittedStaging;
    bool                                      frameOpen = false;

    PerFrame<Vk::ParallelCommandRecorder<kParallelRecordingSlots>> parallelRecorders;

    Vk::ReflectedLayout bindlessLayout;

    Vk::HeapMappingTable sceneHeapMappings;
    // GlobalSceneRegistry at Set 1 (see BuildSceneHeapMappings): composed into
    // any heap pass whose module references `scene` at Set 1 (decal, sky fill).
    Vk::HeapMappingTable sceneSet1HeapMappings;
    Vk::HeapMappingTable decalHeapMappings;

    // Depth reduction, the GPU draw cull, and the two cluster passes: one
    // family, owned by the passes that dispatch them. Takes the place of the
    // three heap-binding slots that used to sit here, so construction and
    // destruction order relative to its neighbours is unchanged.
    CullingResources culling;

    // The pipelines the shared SceneDraw helpers draw with: the stencil trio
    // for CSG, the pair for mesh particles.
    CsgResources          csg;
    MeshParticlePipelines meshParticles;
    Vk::HeapPassBindings  bakeHeapBindings;
    Vk::HeapPassBindings  iblBakeHeapBindings;
    Vk::HeapPassBindings  volumetricClearHeapBindings;
    Vk::HeapPassBindings  volumetricFogInjectHeapBindings;
    Vk::HeapPassBindings  volumetricLightInjectHeapBindings;
    Vk::HeapPassBindings  volumetricIntegrationHeapBindings;
    Vk::HeapPassBindings  volumetricTemporalHeapBindings;

    Vk::Sampler globalSampler;
    Vk::Sampler clampSampler = Vk::Sampler::LinearClampToEdge();
    Vk::Sampler shadowSampler;
    Vk::Sampler defaultSampler;
    Vk::Sampler pointSampler;
    Vk::Sampler blueNoiseSampler;

    Vk::SamplerSlotID globalSamplerSlot;
    Vk::SamplerSlotID materialSamplerBaseSlot; // Nine contiguous S/T wrap combinations.
    Vk::SamplerSlotID clampSamplerSlot;
    Vk::SamplerSlotID pointSamplerSlot;
    Vk::TextureSlotID iblPrefilteredSlot;
    Vk::TextureSlotID iblBrdfLutSlot;
    Vk::TextureSlotID transLightingSlot;
    Vk::TextureSlotID decalDepthSlot;

    // The six AA pipelines, owned as one group by the passes that read them.
    AntiAliasingResources antiAliasing;

    // The three standalone compute passes, dispatched from Impl itself.
    ComputePassResources compute;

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

    // The emitter-advance pipelines: billboard and mesh particle simulation.
    ParticleUpdateResources particleUpdate;

    // Decals, and the forward pass's lines and billboard particles.
    DecalResources               decals;
    ForwardResources             forward;
    std::span<const LineSegment> pendingLines;

    std::expected<void, ErrorCode> BuildLinePipeline();
    std::expected<void, ErrorCode> InitLineBuffers() noexcept;

    std::expected<void, ErrorCode> InitDebugVertexBuffers() noexcept;

    std::expected<void, ErrorCode>               InitSceneHeaps(Vk::Sampler globalSamplerValue, Vk::Sampler clampSamplerValue) noexcept;
    void                                         BuildSceneHeapMappings() noexcept;
    void                                         BuildDecalHeapMappings() noexcept;
    void                                         WriteSceneStaticImageDescriptors() noexcept;
    void                                         WritePointSamplerToHeap(Vk::Sampler pointSamplerValue) noexcept;
    void                                         WriteTransLightingToHeap() noexcept;
    void                                         InitPassSamplerDescriptors() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitBakeHeapBindings() noexcept;
    template <typename Declared, Vk::ShaderProgram... Modules, typename PushT>
    [[nodiscard]] auto BakeComputeTexture2D(const Vk::DynamicComputePass& pass, uint32_t width, uint32_t height, VkFormat format, const PushT& push)
        -> std::expected<uint32_t, ErrorCode>;

    Vk::ReflectedLayout iblBakeDescLayout;

    Vk::Image ltcMatImage;
    Vk::Image ltcAmpImage;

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

    ZHLN::Array<int32_t> lightTileBases;

    ZHLN::Array<Light> gpuLights;

    ZHLN::Array<Render::Light> submittedLights;

    uint32_t packedLightCount = 0;

    UI uiRenderer;

    struct RenderTexture {
        Vk::ImageSlice image;

        Vk::AttachmentView   attachmentView;
        Vk::AttachmentLayout layout = Vk::AttachmentLayout::Undefined;
        bool                 drawn  = false;
    };
    std::unordered_map<TextureID, RenderTexture> renderTextures;

    static inline std::atomic<uint64_t> nextRendererId {1};
    uint64_t                            rendererId      = nextRendererId.fetch_add(1, std::memory_order::relaxed);
    uint64_t                            frameSerial     = 0;
    uint64_t                            nextAcquisition = 1;
    struct ForkReplayer {
        explicit ForkReplayer(Context::Impl& self) noexcept: impl(&self) {
        }
        Context::Impl* impl;
        [[nodiscard]] auto   ForkSecondariesActive() const noexcept -> bool {
            return impl->frameState.inForkSecondary;
        }
        void ExecuteFork(VkCommandBuffer cmd, std::span<const Vk::ForkCall> bodies) noexcept;
    };
    static_assert(Vk::ForkRecorder<ForkReplayer>);
    std::unique_ptr<ForkReplayer> forkReplayer;

    [[nodiscard]] auto ForkExecutor() const noexcept -> ForkReplayer* {
        return forkReplayer.get();
    }

    struct DestinationVend {
        FrameDestinations::Window* entry   = nullptr;
        bool                       created = false;
    };

    [[nodiscard]] auto FindOrCreateDestination(const PresentationTarget& aux, bool primary) noexcept -> std::expected<DestinationVend, ErrorCode>;

    [[nodiscard]] auto
        ReconcileDestination(FrameDestinations::Window& dest, Vk::CommandRecorder<>& recorder) noexcept -> std::expected<Vk::AttachmentLayout, ErrorCode>;
    [[nodiscard]] auto TargetAttachment(const PresentationTarget& aux) const noexcept -> std::optional<FrameTarget>;
    [[nodiscard]] auto AcquireTarget(const PresentationTarget& aux) noexcept -> FrameOutcome<FrameTarget>;

    struct ResolvedTarget {
        FrameDestinations::Window& window;
        Vk::CommandRecorder<>&     recorder;
        Vk::ImageSlice             image;
        Vk::AttachmentLayout&      layout;
        bool&                      drawn;
    };
    [[nodiscard]] auto ResolveTarget(const FrameTarget& target) noexcept -> std::expected<ResolvedTarget, ErrorCode>;
    [[nodiscard]] auto FrameCommand() const noexcept -> VkCommandBuffer;
    [[nodiscard]] auto ReleaseTarget(const PresentationTarget& aux) noexcept -> std::expected<void, ErrorCode>;
    void               DestroyDestinations() noexcept;
    [[nodiscard]] auto CreateRenderTextureImpl(TextureID explicitID, Extent2D extent, TextureFormat format) noexcept
        -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept -> std::expected<TextureID, ErrorCode>;
    [[nodiscard]] auto CreateRenderTextureWithID(TextureID id, Extent2D extent, TextureFormat format) noexcept -> std::expected<void, ErrorCode>;
    void               DestroyRenderTexture(TextureID handle) noexcept;
    [[nodiscard]] auto UploadTexture2DWithID(
        TextureID id, Extent2D extent, std::span<const std::byte> pixels, TextureFormat format, MipMode mips
    ) -> std::expected<void, ErrorCode>;
    void               RegisterMaterialUnrecorded(MaterialID id, Material mat) noexcept;
    [[nodiscard]] auto SetEnvironmentRadianceImpl(const EnvironmentRadianceDesc& desc) noexcept -> std::expected<void, ErrorCode>;
    /// Resolves one emitter's storage, growing it to `maxParticles` when needed.
    /// Defined here because it is a template: the two maps differ in particle type
    /// and in nothing else.
    template <typename TParticle>
    [[nodiscard]] auto EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, uint64_t emitterId, uint32_t maxParticles)
        -> Vk::DeviceAddress<TParticle>;
    void               EvictInactiveEmitters() noexcept;
    void               ClearEmitterBuffers() noexcept;

    [[nodiscard]] auto PresentUsedWindows() noexcept -> PresentBatch;

    std::optional<Vk::ImageSlice> sceneTarget;

    void ApplySceneView(const SceneView& view) noexcept;

    void PrepareSceneFrame(VkCommandBuffer cmd, const SceneView& view) noexcept;

    Diagnostics diagnostics;
    // No loss state lives here. Whether the device is gone is carried by the code a
    // call returns -- IsDeviceLost (render/DeviceLoss.hpp) is the predicate, and it
    // remembers nothing -- while the one channel "DeviceLost" line per loss is
    // emitted by whoever observes the loss (Engine::Present or
    // Engine::ProvokeDeviceLost), never by recovery, which is also reached by a
    // deliberate reset.

    PipelineRegistry pipelines;

    JointRangeAllocator  jointAllocator {FrameResources::kJointPaletteCapacity};
    VirtualResourceState virtualResources;

    float                            lastAspectRatio = 0.0f;
    DegF                             lastFov {0.0f};
    float                            lastNearZ = 0.0f;
    float                            lastFarZ  = 0.0f;
    Slang::ClusterBoundsPushConstants clusterBoundsPush {};
    bool                             clusterBoundsValid = false;

    ZHLN::Array<VkAccelerationStructureInstanceKHR> tlasInstancesScratch;

    void WriteCheckpoint(VkCommandBuffer cmd, std::string_view name) const noexcept {
        diagnostics.gpuDiagnostics.WriteCheckpoint(cmd, name);
    }

    explicit Impl(PresentationTarget& target):
        presentationTarget(target), diagnostics(ctx), pipelines(ctx, heapManager, pipelineBinaries, sceneHeapMappings, deletionQueue) {
    }

    ~Impl() {
        // Runs from Context::ReleaseDevice(), which takes ownership of this
        // object on entry: so it runs at a defined point, in order, and only once,
        // instead of whenever the host's unique_ptr happens to unwind. The drain and
        // the fault dump belong to higher callers -- Destroy() drains and dumps when
        // it observes a loss, the frame observer dumps before recovery -- so nothing
        // is waited for or dumped here.
        if (submittedStaging && !drainOnDestroy) {
            submittedStaging->SkipWaitOnDestroy();
        }
        submittedStaging.reset();
        frameOpen = false;

        ClearEmitterBuffers();
        geometry.RetireAll();

        pipelines.RetireAll();
        uiRenderer.DestroyBuffers(allocator);
        shadows.DestroyResources(allocator);
        fog.DestroyNoise(allocator);
        textureManager.Reset();
        iblPayload.Destroy(allocator);
        post.ltcMat = {};
        post.ltcAmp = {};
        allocator.DestroyImage(ltcMatImage);
        allocator.DestroyImage(ltcAmpImage);
        targets.Clear();
        primaryDepthTarget.Destroy(allocator);
        for (auto& history: accumulationHistory) {
            history.Destroy(allocator);
        }
        presenter.Cleanup();

        frames.Destroy(allocator);
        allocator.DestroyBuffer(clusterBoundsBuffer);
        allocator.DestroyBuffer(morphDeltasBuffer);

        deletionQueue.Drain();
        // Tear down every staging ring and command ring explicitly with
        // `drainOnDestroy` so their implicit destructors never block on
        // vkDeviceWaitIdle / vkWaitSemaphores after VK_ERROR_DEVICE_LOST (and
        // command rings still destroy their pools/timelines without leaking).
        stagingRingBuffer.Cleanup(drainOnDestroy);
        transferRingBuffer.Cleanup(drainOnDestroy);
        (void)computeCmdRing.Cleanup(drainOnDestroy);
        (void)graphicsCmdRing.Cleanup(drainOnDestroy);
        (void)transferCmdRing.Cleanup(drainOnDestroy);
        allocator.DetachAddressTracker();
        diagnostics.gpuDiagnostics.Shutdown();
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitSubsystems(const Config& cfg, int width, int height);
    [[nodiscard]] std::expected<void, ErrorCode> InitDiagnosticsAndProfiling();
    [[nodiscard]] std::expected<void, ErrorCode> InitCorePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> InitParallelRecorders();
    [[nodiscard]] std::expected<void, ErrorCode> BuildSpecializedLightingPipelines();

    [[nodiscard]] RenderResult UploadSubmittedLights(const Camera& cam) noexcept;
    void AllocateShadowTiles(const FVec3& viewPos) noexcept;

    [[nodiscard]] auto ProvokeDeviceLostInternal() const -> std::expected<void, ErrorCode>;

    [[nodiscard]] std::expected<void, ErrorCode> BuildSkinningPipeline();

    [[nodiscard]] auto DispatchSkinningPasses(VkCommandBuffer cmd) -> BatchResult<SkinnedBlasEntry, ErrorCode>;

    void BuildTLAS(VkCommandBuffer cmd, std::span<const SkinnedBlasEntry> skinnedBlas) noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> InitShadowResources();
    [[nodiscard]] std::expected<void, ErrorCode> InitCullingResources();
    [[nodiscard]] std::expected<void, ErrorCode> BuildDecalPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildEmissivePipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildParticlePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildMeshParticlePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> InitBindless();
    // Builds every LightingResources bundle: the GTAO, shadow, reflection and
    // GI dispatches and their denoisers. Splitting this from the bloom chain is
    // what lets each domain own its own heap rows.
    [[nodiscard]] std::expected<void, ErrorCode> BuildLightingResources();
    [[nodiscard]] std::expected<void, ErrorCode> BuildPostProcessResources();
    [[nodiscard]] std::expected<void, ErrorCode> BakeSMAALUTs();

    [[nodiscard]] std::expected<void, ErrorCode> BuildFXAAPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildSMAAPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildLightingPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildReflectionPipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildBlitPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildHangGpuPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> InitPostProcessing();
    [[nodiscard]] std::expected<void, ErrorCode> InitCSGPipelines();
    [[nodiscard]] std::expected<void, ErrorCode> SetupUI();
    [[nodiscard]] std::expected<void, ErrorCode> BuildHiZPipeline();

    [[nodiscard]] auto InitializeSystemTextures() noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto InitializeBlueNoiseTexture() -> std::expected<void, ErrorCode>;

    void RecordSceneFrame(Vk::CommandBuffer<Vk::QueueTags::Graphics> cmd, const SceneView& view, const GraphicsSettings& settings);

    [[nodiscard]] std::expected<void, ErrorCode> RecreateTargets(VkExtent2D ext);
    [[nodiscard]] std::expected<void, ErrorCode> EnsureDepthTarget(FrameDestinations::Window& destination) noexcept;

    void ApplySettings(GraphicsSettings incoming) noexcept;

    [[nodiscard]] std::expected<void, ErrorCode> InitSkeletalAnimationResources();
    [[nodiscard]] std::expected<void, ErrorCode> InitLightingLUTs();

    [[nodiscard]] std::expected<Vk::OwnedShaderStages, ErrorCode> LoadAndCreateShaders(Vk::VertexStageSource vs, Vk::FragmentStageSource ps) const noexcept;
};

template <typename Declared, Vk::ShaderProgram... Modules, typename PushT>
auto Context::Impl::BakeComputeTexture2D(const Vk::DynamicComputePass& pass, uint32_t width, uint32_t height, VkFormat format, const PushT& push)
    -> std::expected<uint32_t, ErrorCode> {
    static_assert(Vk::GpuTriviallyCopyable<PushT>);
    const auto imageConfig = Vk::ImageConfig::Texture2D({width, height}, format, Vk::ImageUsage::Storage | Vk::ImageUsage::Sampled);
    return Vk::Image::Create(allocator, imageConfig).and_then([&](Vk::Image image) -> std::expected<uint32_t, ErrorCode> {
        defer                   _([&] { allocator.DestroyImage(image); });
        const Vk::ImageView     view      = image.View();
        auto                    heapScope = heapManager.CreateImmediateScope();
        const Vk::HeapBlockBase block     = heapScope.WriteParameters<Declared>(bakeHeapBindings, Vk::Slot<"outTexture">(view));

        if (auto immediate = Vk::ExecuteImmediate(
                graphicsCmdRing,
                [&](VkCommandBuffer cmd) -> auto {
                    heapScope.Bind(cmd);
                    view.DiscardTo<VK_IMAGE_LAYOUT_GENERAL>(cmd);
                    pass.DispatchHeapIndexedThreads<Modules...>(cmd, block, width, height, 1, push);
                    view.Transition<VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL>(cmd);
                }
            );
            !immediate) [[unlikely]] {
            return std::unexpected(immediate.error());
        }
        return textureManager.Adopt(std::move(image), view);
    });
}

// Shaders are C++-generated and statically verified, so the embedded bytes are
// the only source: there is no disk read to fall back from and nothing to reload.
template <VkShaderStageFlagBits Stage>
[[nodiscard]] inline auto LoadShaderData(const Vk::ShaderStageSource<Stage>& src) -> Vk::ShaderBytecode {
    const auto bytes = std::as_bytes(src.fallback);
    if (bytes.empty() || bytes.size() % sizeof(uint32_t) != 0) {
        return {};
    }

    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(uint32_t) != 0) {
        std::vector<uint32_t> aligned(bytes.size() / sizeof(uint32_t));
        std::ranges::copy(bytes, std::as_writable_bytes(std::span {aligned}).begin());
        return {.storage = std::move(aligned)};
    }
    return {.fallback = bytes};
}

template <typename TParticle>
auto Context::Impl::EnsureEmitterStorage(HashMap<uint64_t, EmitterStorageT<TParticle>>& emitters, const uint64_t emitterId, const uint32_t maxParticles)
    -> Vk::DeviceAddress<TParticle> {
    if (maxParticles == 0) {
        if (auto storage = emitters.Find(emitterId)) {
            deletionQueue.Enqueue(std::move(storage->buffer));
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
        allocator, transferCmdRing, maxParticles,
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
    deletionQueue.Enqueue(std::move(storage->buffer));
    storage->buffer                  = std::move(*created);
    storage->allocationWarningLogged = false;
    return storage->buffer.Address();
}

template <typename Element = void, typename... Args>
[[nodiscard]] auto CreatePerFrame(Vk::Allocator& alloc, const Args&... args) -> std::expected<PerFrame<Vk::TypedBuffer<Element>>, ErrorCode> {
    PerFrame<Vk::TypedBuffer<Element>> resources;
    defer _([&] {
        for (auto& resource: resources) {
            alloc.DestroyBuffer(resource);
        }
    });
    for (auto& resource: resources) {
        auto created = Vk::TypedBuffer<Element>::Create(alloc, args...);
        if (!created) {
            return std::unexpected(created.error());
        }
        resource = std::move(*created);
    }
    return std::expected<PerFrame<Vk::TypedBuffer<Element>>, ErrorCode> {std::move(resources)};
}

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
