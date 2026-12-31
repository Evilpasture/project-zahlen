// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/FrameExecution.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/Frame.hpp"
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Core/Profiler.hpp>
#include <Threading/TaskSystem.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ranges>
#include <utility>

namespace ZHLN::Renderer {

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

struct TaskSystemScheduler {
    template <typename... Tasks>
    void Dispatch(Tasks&&... tasks) const {
        TaskSystem::ParallelInvoke(std::forward<Tasks>(tasks)...);
    }
};

template <typename Recorder, typename Scheduler, size_t... Is>
auto RecordForkBodies(Recorder& rec, Scheduler& scheduler, std::span<const Vk::ForkCall> bodies, std::index_sequence<Is...>) noexcept -> Vk::RecordingBatch {
    return rec.Record(scheduler, ([&body = bodies[Is]](Vk::RecordingSlot slot) noexcept { body(slot.cmd); })...);
}

} // namespace

auto Frame::DispatchSkinningPasses(VkCommandBuffer cmd) -> BatchResult<SkinnedBlasEntry, ErrorCode> {
    BatchResult<SkinnedBlasEntry, ErrorCode> outcome;
    if (!execution.frameState.hasSkinned || cmd == VK_NULL_HANDLE) {
        return outcome;
    }

    ZHLN::ScopedTimer profTimer("GPU Compute Skinning");

    for (const auto& drawCmd: execution.queues.Draws()) {
        if (drawCmd.skinnedVertexBuffer != BufferID {}) {
            auto* scratchMesh = resources.geometry.Resolve(drawCmd.skinnedVertexBuffer);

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
                .jointsAddr       = execution.frames.CurrentJointBuffer().Address().Get(),
                .morphDeltasAddr  = resources.morphDeltasBuffer.Address().Get(),
                .vertexCount      = vertexCount,
                .jointOffset      = drawCmd.jointOffset,
                .morphOffset      = drawCmd.morphOffset,
                .activeMorphCount = drawCmd.activeMorphCount,
                .morphWeights     = drawCmd.morphWeights
            };

            features.compute.skinning.DispatchHeapThreads<Shaders::Modules::SkinningCS>(cmd, vertexCount, 1, 1, pcs);
        }
    }

    auto postSkinStage  = Vk::BarrierStage::Vertex;
    auto postSkinAccess = Vk::BarrierAccess::ShaderRead;
    if (device.ctx.RayTracingSupported()) {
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

    if (device.ctx.RayTracingSupported()) {
        ZHLN::ScopedTimer profTimerBLAS("GPU Skinned BLAS Rebuilds");
        for (const auto& drawCmd: execution.queues.Draws()) {
            if (drawCmd.skinnedVertexBuffer == BufferID {}) {
                continue;
            }

            const bool alreadyRebuilt =
                std::ranges::any_of(outcome.successes, [&](const SkinnedBlasEntry& entry) { return entry.scratch == drawCmd.skinnedVertexBuffer; });
            if (alreadyRebuilt) {
                continue;
            }
            auto* scratchMesh = resources.geometry.Resolve(drawCmd.skinnedVertexBuffer);
            if (scratchMesh == nullptr) {
                continue;
            }

            auto rebuilt = RebuildSkinnedBLAS(cmd, device.ctx, device.allocator, device.deletionQueue, drawCmd, *scratchMesh);

            // BatchResult::Add accepts std::expected<T, E>.
            // .transform() maps Vk::DeviceAddress<> to SkinnedBlasEntry on success,
            // while preserving the ErrorCode on failure.
            outcome.Add(rebuilt.transform([&](auto addr) -> SkinnedBlasEntry { return {.scratch = drawCmd.skinnedVertexBuffer, .address = addr}; }));
        }

        Vk::MemoryBarrier::AccelerationStructureBuildToBuild().Record(cmd);
    }
    return outcome;
}


void FrameExecution::BuildTLAS(VkCommandBuffer cmd, std::span<const SkinnedBlasEntry> skinnedBlas) noexcept {
    if (!device.ctx.RayTracingSupported() || queues.Draws().empty()) {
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

    auto& instanceBuf = frames.tlasInstanceBuffers[presentation.presenter.frameIndex];

    auto mappedInstances = instanceBuf.Map(device.allocator);
    if (!mappedInstances)
        return;
    std::memcpy(mappedInstances->Data(), tlasInstancesScratch.data(), tlasInstancesScratch.size() * sizeof(VkAccelerationStructureInstanceKHR));

    Vk::TlasGeometryDesc geom = {.instance_data = instanceBuf.Address().Get()};

    auto& scratch = frames.tlasScratchBuffer[presentation.presenter.frameIndex];
    Vk::BuildTLAS(cmd, geom, frames.tlas[presentation.presenter.frameIndex].Get(), scratch.Slice(), tlasInstancesScratch.size());

    Vk::MemoryBarrier::AccelerationStructureBuildToTrace().Record(cmd);
}


void Frame::ApplySceneView(const SceneView& sceneView) noexcept {
    const Mat4x4 proj       = sceneView.projMatrix;
    const Mat4x4 viewMatrix = sceneView.viewMatrix;
    const Mat4x4 unjittered = proj * viewMatrix;

    execution.current_view_proj    = sceneView.viewProjMatrix;
    execution.unjittered_view_proj = unjittered;

    execution.currentUniforms.viewProj           = sceneView.viewProjMatrix;
    execution.currentUniforms.unjitteredViewProj = unjittered;
    execution.currentUniforms.invViewProj        = Inverse(unjittered);
    execution.currentUniforms.camPos             = {sceneView.worldPosition.x, sceneView.worldPosition.y, sceneView.worldPosition.z, sceneView.time};
    if (sceneView.frameIndex != 0) {
        execution.currentUniforms.frameIndex = sceneView.frameIndex;
    }

    const bool oitActive = features.forward.oitSupported && features.forward.transMaxNodes > 0 &&
                           features.forward.transHeadBuffer.Valid() && features.forward.transNodeBuffer.Valid() &&
                           features.forward.transCounterBuffer.Valid();
    execution.currentUniforms.transHeadAddress    = oitActive ? features.forward.transHeadBuffer.Address().Get() : 0ull;
    execution.currentUniforms.transNodeAddress    = oitActive ? features.forward.transNodeBuffer.Address().Get() : 0ull;
    execution.currentUniforms.transCounterAddress = oitActive ? features.forward.transCounterBuffer.Address().Get() : 0ull;
    execution.currentUniforms.shadowTilesAddress  = shadowTileBuffers.Valid() ? shadowTileBuffers.Address().Get() : 0ull;
    execution.currentUniforms.clusterGridAddress  = clusterGridBuffers.Valid() ? clusterGridBuffers.Address().Get() : 0ull;
    execution.currentUniforms.clusterIndexAddress = lightIndexListBuffers.Valid() ? lightIndexListBuffers.Address().Get() : 0ull;
    execution.currentUniforms.transMaxNodes       = oitActive ? features.forward.transMaxNodes : 0u;
    execution.currentUniforms.transScreenWidth    = oitActive ? features.forward.transWidth : 0u;
    execution.currentUniforms.transScreenHeight   = oitActive ? features.forward.transHeight : 0u;
    execution.currentUniforms.transFlags          = (oitActive ? 1u : 0u) | ((device.ctx.RayTracingSupported() && execution.currentUniforms.enableRTR != 0) ? 2u : 0u);

    auto mapped = frameUniformBuffers.Map(device.allocator);
    if (!mapped) {
        return;
    }
    auto* gpu                = mapped->Data();
    gpu->viewProj            = sceneView.viewProjMatrix;
    gpu->unjitteredViewProj  = unjittered;
    gpu->invViewProj         = Inverse(unjittered);
    gpu->invProj             = Inverse(proj);
    gpu->camPos              = execution.currentUniforms.camPos;
    gpu->frameIndex          = execution.currentUniforms.frameIndex;
    gpu->transHeadAddress    = execution.currentUniforms.transHeadAddress;
    gpu->transNodeAddress    = execution.currentUniforms.transNodeAddress;
    gpu->transCounterAddress = execution.currentUniforms.transCounterAddress;
    gpu->shadowTilesAddress  = execution.currentUniforms.shadowTilesAddress;
    gpu->clusterGridAddress  = execution.currentUniforms.clusterGridAddress;
    gpu->clusterIndexAddress = execution.currentUniforms.clusterIndexAddress;
    gpu->transMaxNodes       = execution.currentUniforms.transMaxNodes;
    gpu->transScreenWidth    = execution.currentUniforms.transScreenWidth;
    gpu->transScreenHeight   = execution.currentUniforms.transScreenHeight;
    gpu->transFlags          = execution.currentUniforms.transFlags;
}


void Frame::PrepareSceneFrame(VkCommandBuffer cmd, const SceneView& sceneView) noexcept {
    resources.geometry.RecordPendingUpdates(cmd);
    ApplySceneView(sceneView);

    const auto skinnedBlas = DispatchSkinningPasses(cmd);
    if (skinnedBlas.HasErrors() && device.diagnostics.invalidDrawWarningCount.fetch_add(1, std::memory_order::relaxed) < 5) {
        kLog.Warn("PrepareSceneFrame: skinned BLAS rebuild failed: {}", *skinnedBlas.FirstError());
    }

    if (execution.queues.Draws().size() > kGpuCullingMaxInstances) {
        execution.queues.Draws().resize(kGpuCullingMaxInstances);
    }

    // Line segments submitted on the context since the last frame (see
    // Features/TransientDraw.hpp) are packed here, once, and the queue is
    // drained: this frame's debug lines, nobody else's.
    auto& transientLines = features.transientDraws.lines;
    if (transientLines.empty()) {
        execution.activeLineVertexCount = 0;
    } else {
        const uint32_t maxVertices = std::min(static_cast<uint32_t>(transientLines.size() * 2), FrameExecution::kMaxLineVertices);

        execution.activeLineVertexCount = 0;
        if (auto mapped = lineVbos.Map(device.allocator)) {
            auto*    dst  = mapped->Data();
            uint32_t vIdx = 0;
            for (const auto& line: transientLines) {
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
            execution.activeLineVertexCount = vIdx;
        }
    }
    transientLines.clear();
    execution.queues.Sort();

    auto drawCount = execution.queues.Draws().size();
    auto csgCount  = execution.queues.CsgDraws().size();

    if (drawCount > 0 || csgCount > 0) {
        auto mapped = execution.frames.instanceDataBuffers[presentation.presenter.frameIndex].Map(device.allocator);
        if (!mapped) {
            execution.activeLineVertexCount = 0;
            execution.queues.Draws().clear();
            execution.queues.CsgDraws().clear();
            return;
        }
        auto* dst = mapped->Data();

        for (size_t i = 0; i < drawCount; ++i) {
            dst[i] = execution.queues.Draws()[i].instanceData;
        }

        uint32_t csgOffset = drawCount;
        for (auto& csgCmd: execution.queues.CsgDraws()) {
            dst[csgOffset]        = csgCmd.eyeDraw.instanceData;
            csgCmd.eyeInstanceIdx = csgOffset++;

            for (auto& cutter: csgCmd.cutters) {
                dst[csgOffset]     = cutter.draw.instanceData;
                cutter.instanceIdx = csgOffset++;
            }
        }
    }
    execution.BuildTLAS(cmd, skinnedBlas.SuccessView());
}


void FrameExecution::ExecuteFork(VkCommandBuffer cmd, std::span<const Vk::ForkCall> bodies) noexcept {
    using Recorder          = std::remove_reference_t<decltype(parallelRecorders[0])>;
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
    auto& rec = parallelRecorders[presentation.presenter.frameIndex];
    rec.SetContext(
        bindings.CreateSecondaryContext(
            CollectFrameAddressBlock(FrameResources::Slice {frames, presentation.presenter.frameIndex}, resources.morphDeltasBuffer.Address().Get())
        )
    );

    const bool previousInheritance  = frameState.inForkSecondary;
    frameState.inForkSecondary = true;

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

    frameState.inForkSecondary = previousInheritance;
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



std::expected<void, ErrorCode> FrameExecution::InitParallelRecorders() {
    uint32_t workerCount = TaskSystem::GetWorkerCount() + 1;
    if (workerCount == 0) {
        workerCount = 1;
    }
    workerCmds.resize(workerCount);

    for (auto& worker: workerCmds) {
        for (auto& pool: worker.pools) {
            auto created = Vk::CommandPool<Vk::QueueTags::Graphics>::Create(device.ctx.Device(), device.ctx.GraphicsQueue());
            if (!created) [[unlikely]] {
                return std::unexpected(created.error());
            }
            pool = std::move(*created);
            if (auto res = pool.AllocateSecondary(256); !res) [[unlikely]] {
                return std::unexpected(res.error());
            }
        }
    }

    for (auto& recorder: parallelRecorders) {
        if (auto initialized = recorder.Init(device.ctx.Device(), device.ctx.GraphicsQueue()); !initialized) {
            return std::unexpected(initialized.error());
        }
    }
    return {};
}

void FrameExecution::Release() noexcept {
    _frameOpen = false;
    ClearEmitterBuffers();
    targets.Clear();
    for (auto& history: accumulationHistory) {
        history.Destroy(device.allocator);
    }
    frames.Destroy(device.allocator);
}


Frame::Frame(
    Device&            deviceRef,
    Vk::HeapManager&   heapsRef,
    SceneBindings&     bindingsRef,
    ResourceStore&     resourcesRef,
    PresentationState& presentationRef,
    FrameExecution&    executionRef,
    FeatureBank&       featuresRef,
    uint32_t           frameInFlight
) noexcept:
    Slice(executionRef.frames, frameInFlight),
    device(deviceRef),
    heaps(heapsRef),
    bindings(bindingsRef),
    resources(resourcesRef),
    presentation(presentationRef),
    execution(executionRef),
    features(featuresRef),
    inFlight(frameInFlight),
    targets(executionRef.targets),
    graphResources(executionRef.targets.Graph()),
    settings(executionRef.settings),
    state(executionRef.frameState),
    viewProj(executionRef.current_view_proj),
    unjitteredViewProj(executionRef.unjittered_view_proj),
    view(executionRef.view_matrix),
    shadowProjView(executionRef.shadowProjView),
    uniforms(executionRef.currentUniforms),
    dt(executionRef.currentDt),
    viewport(presentationRef.EffectiveViewport(executionRef.targets)),
    meshShading(deviceRef.MeshShadingActive()),
    activeLineVertexCount(executionRef.activeLineVertexCount) {
}

Frame::Frame(FrameExecution& executionRef, FeatureBank& featuresRef, const uint32_t frameInFlight) noexcept:
    Frame(executionRef.device, executionRef.heaps, executionRef.bindings, executionRef.resources, executionRef.presentation, executionRef, featuresRef, frameInFlight) {
}

auto Frame::ActiveDepthTarget() noexcept -> Vk::RenderTarget<Vk::Format::D32_SFloat_S8_UInt>& {
    return presentation.ActiveDepthTarget();
}

} // namespace ZHLN::Renderer
