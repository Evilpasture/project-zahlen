// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Core/Profiler.hpp>
#include "Zahlen/Math/Math3D.hpp"
#include "Render/Internal.hpp"
#include "Render/Pipelines/ComputeSim.hpp"
#include "Render/Pipelines/DeferredPBR.hpp"
#include "Render/Pipelines/UI.hpp"
#include "Vulkan/Diagnostics/GPUProfiler.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Core/BatchResult.hpp>
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Threading/TaskSystem.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <Core/ErrorCode.hpp>
#include <cstdlib>
#include <cstring>
#include <Render/SceneData.hpp>
#include <span>
#include <utility>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer {

Frame::Frame(Device& owner, uint32_t frameInFlight) noexcept:
    Slice(owner.frames, frameInFlight), renderer(owner), inFlight(frameInFlight), graphResources(owner.targets.Graph()), settings(owner.settings),
    state(owner.frameState), viewProj(owner.current_view_proj), unjitteredViewProj(owner.unjittered_view_proj), view(owner.view_matrix),
    shadowProjView(owner.shadowProjView), uniforms(owner.currentUniforms), dt(owner.currentDt), viewport(owner.EffectiveViewport()),
    meshShading(owner.MeshShadingActive()), activeLineVertexCount(owner.activeLineVertexCount) {
}

auto Frame::ActiveDepthTarget() noexcept -> Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>& {
    return renderer.ActiveDepthTarget();
}

namespace Diag {

auto DisableGpuCulling() noexcept -> bool {
    static const bool enabled = std::getenv("ZHLN_NO_GPU_CULLING") != nullptr;
    return enabled;
}

auto ForkSequentialForced() noexcept -> bool {
    static const bool enabled = std::getenv("ZHLN_FORK_SEQUENTIAL") != nullptr;
    return enabled;
}

} // namespace Diag

namespace {

template <typename... Ptrs>
[[nodiscard]] constexpr auto AnyNull(Ptrs... ptrs) noexcept -> bool {
    return (... || (ptrs == nullptr));
}

} // namespace

auto Device::FrameHeapAddresses() const noexcept -> std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> {
    std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> addresses {};
    for (const auto& entry: Slang::kFrameAddressMeta) {
        // Engine policy: which CPU resource serves each named field. Field
        // placement (offset, binding, order) is generated metadata; this
        // choice is not.
        addresses[static_cast<size_t>(entry.field)] = [&]() noexcept -> VkDeviceAddress {
            switch (entry.field) {
                case Slang::FrameAddressField::frameAddress:
                    return frames.frameUniformBuffers[presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::lightsAddress:
                    return frames.lightStorageBuffers[presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::instancesAddress:
                    return frames.instanceDataBuffers[presenter.frameIndex].Address().Get();
                case Slang::FrameAddressField::jointsAddress:
                    return frames.CurrentJointBuffer().Address().Get();
                case Slang::FrameAddressField::previousJointsAddress:
                    return frames.PreviousJointBuffer().Address().Get();
                case Slang::FrameAddressField::morphDeltasAddress:
                    return morphDeltasBuffer.Address().Get();
            }
            std::unreachable();
        }();
    }
    return addresses;
}

void Device::BindHeapsAndPushFrame(VkCommandBuffer cmd) const noexcept {
    heapManager.BindHeaps(cmd);
    const auto addresses = FrameHeapAddresses();
    Vk::PushHeapFrameAddresses(cmd, GPUABI::kScenePushLayout, addresses);
}

auto Context::GetFramebufferSize() const -> std::optional<Extent2D> {
    Extent2D size = _impl->presentationTarget.GetFramebufferExtent();
    if (size.width == 0 || size.height == 0) {
        return std::nullopt;
    }
    return size;
}

auto Context::Impl::DispatchSkinningPasses(VkCommandBuffer cmd) -> BatchResult<SkinnedBlasEntry, ErrorCode> {
    BatchResult<SkinnedBlasEntry, ErrorCode> outcome;
    if (!frameState.hasSkinned || cmd == VK_NULL_HANDLE) {
        return outcome;
    }

    ZHLN::ScopedTimer profTimer("GPU Compute Skinning");

    for (const auto& drawCmd: queues.Draws()) {
        if (drawCmd.skinnedVertexBuffer != BufferID {}) {
            auto* scratchMesh = geometry.Resolve(drawCmd.skinnedVertexBuffer);

            const uint32_t vertexCount = drawCmd.instanceData.vertexCount;
            if (drawCmd.skinPosAddress == nullptr || drawCmd.skinFrameAddress == nullptr || scratchMesh == nullptr || vertexCount > scratchMesh->vertexCount) {
                continue;
            }

            const Vk::BufferSlice output {scratchMesh->buffer};
            const VkDeviceSize    posBytes   = static_cast<VkDeviceSize>(scratchMesh->vertexCount) * sizeof(VertexPosition);
            const VkDeviceSize    frameBytes = static_cast<VkDeviceSize>(scratchMesh->vertexCount) * sizeof(VertexTangentFrame);
            const auto            positions  = output.Subspan(0, posBytes);
            const auto            framesOut  = output.Subspan(posBytes, frameBytes);
            if (positions.Size() != posBytes || framesOut.Size() != frameBytes) {
                continue;
            }

            SkinningConstants pcs {
                .inPosAddr        = drawCmd.skinPosAddress.Get(),
                .inFrameAddr      = drawCmd.skinFrameAddress.Get(),
                .inSkinAddr       = drawCmd.skinDataAddress.Get(),
                .outPosAddr       = positions.Address().Get(),
                .outFrameAddr     = framesOut.Address().Get(),
                .jointsAddr       = frames.CurrentJointBuffer().Address().Get(),
                .morphDeltasAddr  = morphDeltasBuffer.Address().Get(),
                .vertexCount      = vertexCount,
                .jointOffset      = drawCmd.jointOffset,
                .morphOffset      = drawCmd.morphOffset,
                .activeMorphCount = drawCmd.activeMorphCount,
                .morphWeights     = drawCmd.morphWeights
            };

            compute.skinning.DispatchHeapThreads<Shaders::Modules::SkinningCS>(cmd, vertexCount, 1, 1, pcs);
        }
    }

    auto postSkinStage  = Vk::BarrierStage::Vertex;
    auto postSkinAccess = Vk::BarrierAccess::ShaderRead;
    if (ctx.RayTracingSupported()) {
        postSkinStage  = postSkinStage | Vk::BarrierStage::AccelerationStructureBuild;
        postSkinAccess = postSkinAccess | Vk::BarrierAccess::AccelerationStructureRead;
    }
    Vk::MemoryBarrier {
        Vk::BarrierStage::Compute,
        Vk::BarrierAccess::ShaderWrite,
        postSkinStage,
        postSkinAccess,
    }
        .Record(cmd);

    if (ctx.RayTracingSupported()) {
        ZHLN::ScopedTimer profTimerBLAS("GPU Skinned BLAS Rebuilds");
        for (const auto& drawCmd: queues.Draws()) {
            if (drawCmd.skinnedVertexBuffer == BufferID {}) {
                continue;
            }

            const bool alreadyRebuilt =
                std::ranges::any_of(outcome.successes, [&](const SkinnedBlasEntry& entry) { return entry.scratch == drawCmd.skinnedVertexBuffer; });
            if (alreadyRebuilt) {
                continue;
            }
            auto* scratchMesh = geometry.Resolve(drawCmd.skinnedVertexBuffer);
            if (scratchMesh == nullptr) {
                continue;
            }

            auto rebuilt = RebuildSkinnedBLAS(cmd, ctx, allocator, deletionQueue, drawCmd, *scratchMesh);

            // BatchResult::Add accepts std::expected<T, E>.
            // .transform() maps Vk::DeviceAddress<> to SkinnedBlasEntry on success,
            // while preserving the ErrorCode on failure.
            outcome.Add(rebuilt.transform([&](auto addr) -> SkinnedBlasEntry { return {.scratch = drawCmd.skinnedVertexBuffer, .address = addr}; }));
        }

        Vk::MemoryBarrier::AccelerationStructureBuildToBuild().Record(cmd);
    }
    return outcome;
}

void Context::Impl::BuildTLAS(VkCommandBuffer cmd, std::span<const SkinnedBlasEntry> skinnedBlas) noexcept {
    if (!ctx.RayTracingSupported() || queues.Draws().empty()) {
        return;
    }

    tlasInstancesScratch.clear();
    tlasInstancesScratch.reserve(queues.Draws().size());

    using enum DrawFlags;

    for (uint32_t i = 0; i < queues.Draws().size(); ++i) {
        const auto& drawCmd = queues.Draws()[i];

        Vk::DeviceAddress<> blasAddress = drawCmd.blasAddress;
        if (drawCmd.skinnedVertexBuffer != BufferID {}) {
            blasAddress = nullptr;
            for (const auto& entry: skinnedBlas) {
                if (entry.scratch == drawCmd.skinnedVertexBuffer) {
                    blasAddress = entry.address;
                    break;
                }
            }
        }

        if (blasAddress == nullptr || ((drawCmd.flags & ExcludeFromTLAS) != None)) {
            continue;
        }

        const auto& t = drawCmd.instanceData.world;

        VkAccelerationStructureInstanceKHR inst {
            .transform = [&]() -> VkTransformMatrixKHR {
                VkTransformMatrixKHR m;
                for (int row = 0; row < 3; ++row) {
                    for (int col = 0; col < 4; ++col) {
                        m.matrix[row][col] = t[static_cast<size_t>(row), static_cast<size_t>(col)];
                    }
                }
                return m;
            }(),
            .instanceCustomIndex = i,
            // kRayMaskSkyboxLayer / kRayMaskWorld / kRayMaskTransparent in uniforms.slang:
            // keep background, opaque world, and transparent layers isolated in one TLAS
            // so opaque shadows/RCGI ignore glass while ForwardResolve traces it.
            .mask = ((drawCmd.flags & Background) != None)
                        ? 0x01u
                        : ((((drawCmd.instanceData.flags & 0xFFu) == 2u) || ((drawCmd.instanceData.flags & ((1u << 10) | (1u << 21))) != 0u))
                               ? 0x04u
                               : 0x02u),
            .instanceShaderBindingTableRecordOffset = 0,
            .flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR,
            .accelerationStructureReference         = blasAddress.Get()
        };

        tlasInstancesScratch.push_back(inst);
    }

    if (tlasInstancesScratch.empty()) {
        return;
    }

    auto& instanceBuf = frames.tlasInstanceBuffers[presenter.frameIndex];

    auto mappedInstances = instanceBuf.Map(allocator);
    if (!mappedInstances)
        return;
    std::memcpy(mappedInstances->Data(), tlasInstancesScratch.data(), tlasInstancesScratch.size() * sizeof(VkAccelerationStructureInstanceKHR));

    Vk::TlasGeometryDesc geom = {.instance_data = instanceBuf.Address().Get()};

    auto& scratch = frames.tlasScratchBuffer[presenter.frameIndex];
    Vk::BuildTLAS(cmd, geom, frames.tlas[presenter.frameIndex].Get(), Vk::BufferSlice {scratch}, tlasInstancesScratch.size());

    Vk::MemoryBarrier::AccelerationStructureBuildToTrace().Record(cmd);
}

void Context::Impl::ApplySceneView(const SceneView& view) noexcept {
    const Mat4x4 proj       = view.projMatrix;
    const Mat4x4 viewMatrix = view.viewMatrix;
    const Mat4x4 unjittered = proj * viewMatrix;

    current_view_proj    = view.viewProjMatrix;
    unjittered_view_proj = unjittered;

    currentUniforms.viewProj           = view.viewProjMatrix;
    currentUniforms.unjitteredViewProj = unjittered;
    currentUniforms.invViewProj        = Inverse(unjittered);
    currentUniforms.camPos             = {view.worldPosition.x, view.worldPosition.y, view.worldPosition.z, view.time};
    if (view.frameIndex != 0) {
        currentUniforms.frameIndex = view.frameIndex;
    }

    const uint32_t fi = presenter.frameIndex;
    const bool oitActive = forward.oitSupported && forward.transMaxNodes > 0 && forward.transHeadBuffer.Valid() && forward.transNodeBuffer.Valid() &&
                           forward.transCounterBuffer.Valid();
    currentUniforms.transHeadAddress    = oitActive ? forward.transHeadBuffer.Address().Get() : 0ull;
    currentUniforms.transNodeAddress    = oitActive ? forward.transNodeBuffer.Address().Get() : 0ull;
    currentUniforms.transCounterAddress = oitActive ? forward.transCounterBuffer.Address().Get() : 0ull;
    currentUniforms.shadowTilesAddress  = frames.shadowTileBuffers[fi].Valid() ? frames.shadowTileBuffers[fi].Address().Get() : 0ull;
    currentUniforms.clusterGridAddress  = frames.clusterGridBuffers[fi].Valid() ? frames.clusterGridBuffers[fi].Address().Get() : 0ull;
    currentUniforms.clusterIndexAddress = frames.lightIndexListBuffers[fi].Valid() ? frames.lightIndexListBuffers[fi].Address().Get() : 0ull;
    currentUniforms.transMaxNodes       = oitActive ? forward.transMaxNodes : 0u;
    currentUniforms.transScreenWidth    = oitActive ? forward.transWidth : 0u;
    currentUniforms.transScreenHeight   = oitActive ? forward.transHeight : 0u;
    currentUniforms.transFlags          = (oitActive ? 1u : 0u) | ((ctx.RayTracingSupported() && currentUniforms.enableRTR != 0) ? 2u : 0u);

    auto mapped = frames.frameUniformBuffers[fi].Map(allocator);
    if (!mapped) {
        return;
    }
    auto* gpu                = mapped->Data();
    gpu->viewProj            = view.viewProjMatrix;
    gpu->unjitteredViewProj  = unjittered;
    gpu->invViewProj         = Inverse(unjittered);
    gpu->invProj             = Inverse(proj);
    gpu->camPos              = currentUniforms.camPos;
    gpu->frameIndex          = currentUniforms.frameIndex;
    gpu->transHeadAddress    = currentUniforms.transHeadAddress;
    gpu->transNodeAddress    = currentUniforms.transNodeAddress;
    gpu->transCounterAddress = currentUniforms.transCounterAddress;
    gpu->shadowTilesAddress  = currentUniforms.shadowTilesAddress;
    gpu->clusterGridAddress  = currentUniforms.clusterGridAddress;
    gpu->clusterIndexAddress = currentUniforms.clusterIndexAddress;
    gpu->transMaxNodes       = currentUniforms.transMaxNodes;
    gpu->transScreenWidth    = currentUniforms.transScreenWidth;
    gpu->transScreenHeight   = currentUniforms.transScreenHeight;
    gpu->transFlags          = currentUniforms.transFlags;
}

void Context::Impl::PrepareSceneFrame(VkCommandBuffer cmd, const SceneView& view) noexcept {
    geometry.RecordPendingUpdates(cmd);
    ApplySceneView(view);

    const auto skinnedBlas = DispatchSkinningPasses(cmd);
    if (skinnedBlas.HasErrors() && diagnostics.invalidDrawWarningCount.fetch_add(1, std::memory_order::relaxed) < 5) {
        kLog.Warn("PrepareSceneFrame: skinned BLAS rebuild failed: {}", *skinnedBlas.FirstError());
    }

    if (queues.Draws().size() > kGpuCullingMaxInstances) {
        queues.Draws().resize(kGpuCullingMaxInstances);
    }

    if (pendingLines.empty()) {
        activeLineVertexCount = 0;
    } else {
        const uint32_t maxVertices = std::min(static_cast<uint32_t>(pendingLines.size() * 2), kMaxLineVertices);

        activeLineVertexCount = 0;
        if (auto mapped = frames.lineVbos[presenter.frameIndex].Map(allocator)) {
            auto*    dst  = mapped->Data();
            uint32_t vIdx = 0;
            for (const auto& line: pendingLines) {
                if (vIdx + 2 > maxVertices) {
                    break;
                }

                dst[vIdx++] = {
                    .position = {line.start.x, line.start.y, line.start.z},
                    .color    = Math::PackColor(line.colorStart.x, line.colorStart.y, line.colorStart.z, line.colorStart.w)
                };
                dst[vIdx++] = {
                    .position = {line.end.x, line.end.y, line.end.z},
                    .color    = Math::PackColor(line.colorEnd.x, line.colorEnd.y, line.colorEnd.z, line.colorEnd.w)
                };
            }
            activeLineVertexCount = vIdx;
        }
    }
    pendingLines = {};
    queues.Sort();

    auto drawCount = queues.Draws().size();
    auto csgCount  = queues.CsgDraws().size();

    if (drawCount > 0 || csgCount > 0) {
        auto mapped = frames.instanceDataBuffers[presenter.frameIndex].Map(allocator);
        if (!mapped) {
            activeLineVertexCount = 0;
            queues.Draws().clear();
            queues.CsgDraws().clear();
            return;
        }
        auto* dst = mapped->Data();

        for (size_t i = 0; i < drawCount; ++i) {
            dst[i] = queues.Draws()[i].instanceData;
        }

        uint32_t csgOffset = drawCount;
        for (auto& csgCmd: queues.CsgDraws()) {
            dst[csgOffset]        = csgCmd.eyeDraw.instanceData;
            csgCmd.eyeInstanceIdx = csgOffset++;

            for (auto& cutter: csgCmd.cutters) {
                dst[csgOffset]     = cutter.draw.instanceData;
                cutter.instanceIdx = csgOffset++;
            }
        }
    }
    BuildTLAS(cmd, skinnedBlas.SuccessView());
}

namespace {

template <typename Recorder, typename Scheduler, size_t... Is>
auto RecordForkBodies(Recorder& rec, Scheduler& scheduler, std::span<const Vk::ForkCall> bodies, std::index_sequence<Is...>) noexcept -> Vk::RecordingBatch {
    return rec.Record(scheduler, ([&body = bodies[Is]](Vk::RecordingSlot slot) noexcept { body(slot.cmd); })...);
}

} // namespace

void Context::Impl::ExecuteFork(VkCommandBuffer cmd, std::span<const Vk::ForkCall> bodies) noexcept {
    auto& self = *this;

    using Recorder          = std::remove_reference_t<decltype(self.parallelRecorders[0])>;
    constexpr size_t kSlots = Recorder::Slots();
    const size_t     count  = bodies.size();

    if (Diag::ForkSequentialForced()) {
        for (const Vk::ForkCall& body: bodies) {
            body(cmd);
        }
        return;
    }

    if (count < 2 || count > kSlots) {
        for (const Vk::ForkCall& body: bodies) {
            body(cmd);
        }
        return;
    }

    // The secondaries are new command buffers, so they do not inherit the
    // primary's heap state: each slot is begun through a context that
    // re-establishes both heap segments (as inheritance info) and pushes the
    // frame address block. A fork records compute and raster bodies alike, so
    // the context carries no rendering inheritance here.
    auto& rec = self.parallelRecorders[self.presenter.frameIndex];
    rec.SetContext(self.CreateSecondaryContext());

    const bool previousInheritance  = self.frameState.inForkSecondary;
    self.frameState.inForkSecondary = true;

    TaskSystemScheduler scheduler;
    Vk::RecordingBatch  recorded;
    if (count == 2) {
        recorded = RecordForkBodies(rec, scheduler, bodies, std::make_index_sequence<2> {});
    } else if constexpr (kSlots >= 3) {
        if (count == 3) {
            recorded = RecordForkBodies(rec, scheduler, bodies, std::make_index_sequence<3> {});
        } else if constexpr (kSlots >= 4) {
            recorded = RecordForkBodies(rec, scheduler, bodies, std::make_index_sequence<4> {});
        }
    }

    self.frameState.inForkSecondary = previousInheritance;
    if (!recorded) {
        // A fork executes its secondaries as one unit or not at all, so every
        // failed slot sinks the whole fork -- which is why the batch reports all
        // of them: one message per broken slot says whether the command pool ran
        // dry once or whether the fork is simply too wide for this frame.
        recorded.ForEachError([](const Vk::RecordingFailure& failure) {
            kLog.Warn("Fork secondary {} failed to record ({}); skipping this fork.", failure.index, failure.error);
        });
        return;
    }
    Vk::ExecuteCommands(cmd, rec.GetCommandBuffers().first(bodies.size()));
}

auto Context::BeginFrame() noexcept -> FrameOutcome<FrameScope> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_impl == nullptr || _released) {
        return std::optional<FrameScope> {};
    }
    auto&          primarySync = _impl->presenter.sync;
    const uint32_t slot        = _impl->presenter.frameIndex;

    if (auto res = primarySync.WaitSlotIdle(slot); !res) {
        NoteError(res.error());
        return std::unexpected(res.error());
    }
    for (auto& dest: _impl->destinations.Windows()) {
        if (dest.IsPrimary()) {
            continue;
        }
        auto& sess = dest.Presenter();
        if (auto res = sess.sync.WaitSlotIdle(sess.frameIndex); !res) {
            NoteError(res.error());
            return std::unexpected(res.error());
        }
    }

    // WaitSlotIdle above proves CurrentJointBuffer() is GPU-idle: safe to
    // reset retiring joint ranges in it (once per frame, one Map total).
    ClearRetiringJointRanges();

    auto& submittedStaging = _impl->submittedStaging;
    auto& frame_index      = _impl->presenter.frameIndex;
    auto& deletionQueue    = _impl->deletionQueue;
    if (submittedStaging) {
        submittedStaging->Wait();
        submittedStaging.reset();
    }

    deletionQueue.BeginFrame(frame_index);
    _impl->textureManager.BeginFrame(frame_index);
    _impl->frameOpen = true;
    // Open the frame's descriptor-heap transaction; the previous one closes as the
    // new token replaces it.
    _impl->heapFrame = _impl->heapManager.BeginFrameScope(frame_index);
    _impl->uiRenderer.BeginFrame();

    float timestampPeriod = _impl->ctx.PhysicalInfo().properties.properties.limits.timestampPeriod;
    _impl->diagnostics.gpuProfiler.RetrieveResults(frame_index, timestampPeriod, [](std::string_view name, float durationMS) -> void {
        CPUProfiler::Record(name, durationMS);
    });

    _impl->diagnostics.gpuProfiler.RetrievePipelineStats(frame_index, [this](std::string_view, const Profiler::PipelineStats& stats) -> void {
        auto& acc = _impl->diagnostics.pendingPipelineCounters;
        acc.iaPrimitives += stats.iaPrimitives;
        acc.vsInvocations += stats.vsInvocations;
        acc.clipperInvocations += stats.clipperInvocations;
        acc.clipperPrimitivesOut += stats.clipperPrimitivesOut;
        acc.gsInvocations += stats.gsInvocations;
        acc.gsPrimitives += stats.gsPrimitives;
        acc.fsInvocations += stats.fsInvocations;
        acc.csInvocations += stats.csInvocations;
        acc.taskInvocations += stats.taskInvocations;
        acc.meshInvocations += stats.meshInvocations;
    });

    // compute timeline is now stepped on-demand in PrepareComputeSubmit()

    _impl->diagnostics.gpuProfiler.Reset(frame_index);
    if (auto reset = _impl->computePools[frame_index].Reset(); !reset) [[unlikely]] {
        _impl->frameOpen = false;
        NoteError(reset.error());
        return std::unexpected(AsFrameError(reset.error()));
    }
    if (auto reset = _impl->parallelRecorders[frame_index].Reset(); !reset) [[unlikely]] {
        _impl->frameOpen = false;
        NoteError(reset.error());
        return std::unexpected(AsFrameError(reset.error()));
    }

    for (auto& worker: _impl->workerCmds) {
        worker.cmdCount[frame_index].store(0, std::memory_order::relaxed);
        if (auto reset = worker.pools[frame_index].Reset(); !reset) [[unlikely]] {
            _impl->frameOpen = false;
            NoteError(reset.error());
            return std::unexpected(AsFrameError(reset.error()));
        }
    }

    _impl->destinations.BeginFrame();
    ++_impl->frameSerial;
    _impl->EvictInactiveEmitters();

    _impl->billboardSerial = 0;
    _impl->frameState.Reset();
    _impl->sceneTarget.reset();

    auto& resized = _impl->frameState.resized;
    if (resized) {
        auto fbSize = GetFramebufferSize();
        if (!fbSize.has_value()) {
            return std::optional<FrameScope> {};
        }

        VkExtent2D ext = {.width = fbSize->width, .height = fbSize->height};

        if (!_impl->RecreateTargets(ext)) {
            return std::unexpected(FrameResult::TargetRecreationFailed);
        }

        resized = false;
    }

    return FrameScope {*this};
}

namespace {

// One answer for the frame out of the per-window batch.
//
// Device loss outranks every other window's failure: it is the only one a
// caller can act on (recreate the device), and it explains the rest. After that
// the first failure in window order decides -- the batch is per window, but this
// entry point has always spoken for the frame, and one failure is enough to make
// the frame a failure. A frame in which every window merely presented, or was
// skipped, is a frame that went out; it reports Suboptimal only if some window
// asked for its swapchain to be rebuilt, which is what EndFrame meant before.
[[nodiscard]] auto SummarizePresentations(const PresentBatch& windows) noexcept -> FrameOutcome<PresentSuboptimal> {
    const auto deviceLost = std::ranges::find_if(windows.errors, [](const PresentFailure& failure) { return failure.error == FrameResult::DeviceLost; });
    if (deviceLost != windows.errors.end()) {
        return std::unexpected(deviceLost->error);
    }
    if (const auto* first = windows.FirstError(); first != nullptr) {
        return std::unexpected(first->error);
    }
    const bool rebuilt =
        std::ranges::any_of(windows.successes, [](const PresentOutcome& window) { return window.disposition == PresentDisposition::Suboptimal; });
    if (!rebuilt) {
        return std::optional<PresentSuboptimal> {};
    }
    return PresentSuboptimal {};
}

} // namespace

auto Context::EndFrame() noexcept -> FrameOutcome<PresentSuboptimal> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_impl == nullptr || _released) {
        return std::optional<PresentSuboptimal> {};
    }
    struct EndFrameGuard {
        Context::Impl* impl;
        explicit EndFrameGuard(Context::Impl* i) noexcept: impl(i) {
        }
        ~EndFrameGuard() noexcept {
            if (impl != nullptr) {
                impl->destinations.AbortRecordings();
                impl->frameOpen = false;
                impl->queues.Clear();
                impl->frameState.Reset();
                impl->sceneTarget.reset();
                impl->destinations.SetActive(0);
            }
        }
        EndFrameGuard(const EndFrameGuard&)                    = delete;
        auto operator=(const EndFrameGuard&) -> EndFrameGuard& = delete;
        EndFrameGuard(EndFrameGuard&&)                         = delete;
        auto operator=(EndFrameGuard&&) -> EndFrameGuard&      = delete;
    } frameGuard {_impl.get()};

    const uint32_t primarySlotBefore = _impl->presenter.frameIndex;
    const auto     windows           = _impl->PresentUsedWindows();
    auto           summary           = SummarizePresentations(windows);
    const bool     lostOnPresent     = !summary && IsDeviceLost(summary.error());
    if (_impl->presenter.frameIndex == primarySlotBefore) {
        _impl->presenter.AdvanceFrame();
    }

    _impl->frames.AdvanceJointRing();
    _impl->geometry.AdvanceUploadFrame();

    if (_impl->submittedStaging) {
        if (lostOnPresent) {
            _impl->submittedStaging->SkipWaitOnDestroy();
        } else {
            _impl->submittedStaging->Wait();
        }
        _impl->submittedStaging.reset();
    }

    _impl->accumulationHistory.Swap();

    std::swap(_impl->targets.Graph().shadowMap, _impl->targets.ShadowMapPrev());
    _impl->targets.SwapCascadeViews();

    if (!summary) {
        NoteError(summary.error());
    }
    return summary;
}

auto Context::AcquireTarget(const PresentationTarget& target) noexcept -> FrameOutcome<FrameTarget> {
    if (IsLost()) {
        return std::unexpected(FrameResult::DeviceLost);
    }
    if (_impl == nullptr || _released) {
        return std::optional<FrameTarget> {};
    }
    auto acquired = _impl->AcquireTarget(target);
    if (!acquired) {
        NoteError(acquired.error());
    }
    return acquired;
}

auto Context::GetAcquiredTarget(const PresentationTarget& target) noexcept -> std::optional<FrameTarget> {
    return _impl->TargetAttachment(target);
}

auto Context::ReleaseTarget(const PresentationTarget& target) noexcept -> std::expected<void, ErrorCode> {
    if (_impl == nullptr || _released) {
        return {};
    }
    return _impl->ReleaseTarget(target);
}

auto Context::CreateRenderTexture(Extent2D extent, TextureFormat format) -> std::expected<TextureID, ErrorCode> {
    auto created = _impl->CreateRenderTexture(extent, format);
    if (created && created->IsValid()) {
        _impl->virtualResources.RecordRenderTexture(*created, extent, format);
    }
    return created;
}

void Context::DestroyRenderTexture(TextureID handle) noexcept {
    if (IsInert()) {
        return;
    }
    if (_impl->DestroyRenderTexture(handle)) {
        _impl->virtualResources.EraseTexture(handle);
    } else {
        _impl->virtualResources.MarkTextureExternalReleased(handle);
    }
}

auto Context::RenderScene(const SceneView& view, const GraphicsSettings& settings) noexcept -> FrameOutcome<FrameSkipped> {
    auto resolved = _impl->ResolveTarget(view.target);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const VkCommandBuffer cmd = resolved->recorder.Handle();
    _impl->destinations.SetActive(resolved->window.id);
    _impl->sceneTarget = resolved->image;
    _impl->settings    = settings;

    Pipelines::DeferredPBR::Execute(*_impl, cmd, view, settings);

    _impl->sceneTarget.reset();
    resolved->layout                         = Vk::AttachmentLayout::ColorAttachment;
    resolved->drawn                          = true;
    _impl->diagnostics.warnedUnwrittenTarget = false;
    return std::nullopt;
}

void Context::SubmitUI(WindowID window, const UIDrawData& data, bool append) {
    if (!append)
        std::erase_if(_impl->submittedUI, [window](const auto& value) { return value.window == window; });
    if (data.Empty() || data.positions.size() != data.surfaces.size())
        return;
    for (const auto& batch: data.batches) {
        if (batch.vertexStart > data.positions.size() || batch.vertexCount > data.positions.size() - batch.vertexStart)
            return;
    }
    _impl->submittedUI.push_back(
        {window, {data.batches.begin(), data.batches.end()}, {data.positions.begin(), data.positions.end()}, {data.surfaces.begin(), data.surfaces.end()}}
    );
}
bool Context::HasSubmittedUI(WindowID window) const noexcept {
    return std::ranges::any_of(_impl->submittedUI, [window](const auto& value) { return value.window == window; });
}
void Context::ClearSubmittedUI() noexcept {
    if (_impl == nullptr || _released) {
        return;
    }
    _impl->submittedUI.clear();
}
auto Context::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    for (const auto& data: _impl->submittedUI) {
        if (data.window != window)
            continue;
        const auto drawn = RenderUI(
            UIView {.viewport = {}, .target = target, .frameIndex = GetFrameIndex()},
            UIDrawData {.batches = data.batches, .positions = data.positions, .surfaces = data.surfaces}
        );
        if (!drawn)
            return std::unexpected(drawn.error());
    }
    return std::optional<FrameSkipped> {};
}
auto FrameScope::RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr)
        return std::optional<FrameSkipped> {};
    return _rc->RenderSubmittedUI(window, target);
}

auto Context::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> {
    return Pipelines::UI::Execute(*_impl, view, uiData);
}

auto Context::DispatchSimulations(float dt) noexcept -> RenderResult {
    return Pipelines::ComputeSim::Submit(*_impl, dt);
}

void Context::ApplySimulationData(const SceneData& scene) noexcept {
    for (const ParticleEmitterSubmission& em: scene.particleEmitters) {
        SubmitParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.texture, em.additive);
    }
    for (const MeshParticleEmitterSubmission& em: scene.meshParticleEmitters) {
        SubmitMeshParticleEmitter(em.emitterId, em.maxParticles, em.desc, em.mesh, em.mat);
    }
}

void Context::ApplyDrawData(const SceneData& scene) noexcept {
    _impl->pendingLines = std::span<const LineSegment> {scene.lines.data(), scene.lines.size()};
    for (const BillboardBatch& batch: scene.billboards) {
        DrawBillboards(batch.texture, std::span<const BillboardQuad> {batch.quads.data(), batch.quads.size()}, batch.additive);
    }
    if (!scene.debugTriPositions.empty()) {
        constexpr MaterialID kPhysicsDebugMaterialID = HashMaterialID("builtin_physics_debug_solid_material");
        Material             mat {};
        if (auto existing = GetGPUMaterial(kPhysicsDebugMaterialID)) {
            mat = *existing;
        } else if (auto created = CreateMaterial(MaterialBuildDesc::Transparent({1.0f, 1.0f, 1.0f, 1.0f}, 0.1f, true))) {
            mat = *created;
            RegisterGPUMaterial(kPhysicsDebugMaterialID, mat);
        } else {
            return;
        }
        DrawDebugTriangles(
            std::span<const VertexPosition> {scene.debugTriPositions.data(), scene.debugTriPositions.size()},
            std::span<const VertexSurface> {scene.debugTriSurfaces.data(), scene.debugTriSurfaces.size()}, mat
        );
    }
}

void Context::AbortFrame() noexcept {
    if (!_impl || _released) {
        return;
    }
    _impl->destinations.AbortRecordings();
    _impl->frameOpen    = false;
    _impl->pendingLines = {};
    _impl->queues.Clear();
    _impl->frameState.Reset();
    _impl->sceneTarget.reset();
    _impl->destinations.SetActive(0);
}

FrameScope::FrameScope(Context& rc) noexcept: _rc(&rc) {
}

FrameScope::FrameScope(FrameScope&& other) noexcept: _rc(other._rc), _ended(other._ended) {
    other._rc    = nullptr;
    other._ended = true;
}

auto FrameScope::operator=(FrameScope&& other) noexcept -> FrameScope& {
    if (this == &other) {
        return *this;
    }
    if (_rc != nullptr && !_ended) {
        _rc->AbortFrame();
    }
    _rc          = other._rc;
    _ended       = other._ended;
    other._rc    = nullptr;
    other._ended = true;
    return *this;
}

FrameScope::~FrameScope() {
    Cancel();
}

void FrameScope::Cancel() noexcept {
    if (_rc != nullptr && !_ended) {
        _rc->AbortFrame();
        _ended = true;
    }
}

PreparedScene::PreparedScene(PreparedScene&& other) noexcept: _rc(other._rc), _frameSerial(other._frameSerial) {
    other._rc          = nullptr;
    other._frameSerial = 0;
}

auto PreparedScene::operator=(PreparedScene&& other) noexcept -> PreparedScene& {
    if (this != &other) {
        _rc                = other._rc;
        _frameSerial       = other._frameSerial;
        other._rc          = nullptr;
        other._frameSerial = 0;
    }
    return *this;
}

auto FrameScope::PrepareScene(
    const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, const SceneData& scene
) noexcept -> std::expected<PreparedScene, ErrorCode> {
    if (_rc == nullptr) {
        return std::unexpected(ScenePrepareError::RendererUnavailable);
    }
    auto frameSerial = _rc->PrepareScene(cam, frame, shadowProjView, std::span<const Render::Light> {scene.lights.data(), scene.lights.size()}, scene.dt);
    if (!frameSerial) {
        return std::unexpected(frameSerial.error());
    }
    return PreparedScene {_rc, *frameSerial};
}

auto FrameScope::DispatchSimulations(const PreparedScene& prepared, const SceneData& scene, float dt) noexcept -> RenderResult {
    if (_rc == nullptr) {
        return {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
    _rc->ApplySimulationData(scene);
    return _rc->DispatchSimulations(dt);
}

auto FrameScope::RenderScene(
    const PreparedScene& prepared, const SceneView& view, const GraphicsSettings& settings, const SceneData& scene
) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return FrameSkipped {};
    }
    if (prepared._rc != _rc || prepared._frameSerial != _rc->GetFrameSerial()) {
        return std::unexpected(ScenePrepareError::InvalidPreparedScene);
    }
    _rc->ApplyDrawData(scene);
    return _rc->RenderScene(view, settings);
}

auto FrameScope::RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped> {
    if (_rc == nullptr) {
        return FrameSkipped {};
    }
    return _rc->RenderUI(view, uiData);
}

auto FrameScope::End() && noexcept -> FrameOutcome<PresentSuboptimal> {
    if (_rc == nullptr || _ended) {
        return {};
    }
    _ended = true;
    return _rc->EndFrame();
}

auto Context::Impl::ProvokeDeviceLostInternal() const -> std::expected<void, ErrorCode> {
    if (!compute.hangGpu.pipeline.Valid()) {
        return {};
    }

    if (ctx.PhysicalInfo().properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        Log("Skipping hang-GPU dispatch on CPU Vulkan device '{}'; it would SIGSEGV a worker thread.", ctx.PhysicalInfo().properties.properties.deviceName);
        return {};
    }

    if (const VkCommandBuffer cmd = FrameCommand(); cmd != VK_NULL_HANDLE) {
        compute.hangGpu.Bind(cmd);
        compute.hangGpu.DispatchGroups(cmd, 1, 1, 1);
    } else {
        if (auto immediate = Vk::ExecuteImmediate(
                graphicsCmdRing,
                [&](auto immediateCmd) -> auto {
                    compute.hangGpu.Bind(immediateCmd);
                    compute.hangGpu.DispatchGroups(immediateCmd, 1, 1, 1);
                }
            );
            !immediate) [[unlikely]] {
            return std::unexpected(immediate.error());
        }
    }
    return {};
}

} // namespace ZHLN::Renderer
