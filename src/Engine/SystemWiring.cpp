// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SystemWiring.hpp"
#include "System/Articulation.hpp"
#include "System/Audio.hpp"
#include "System/Camera.hpp"
#include "System/Culling.hpp"
#include "System/Decal.hpp"
#include "System/LOD.hpp"
#include "System/Lifespan.hpp"
#include "System/Lighting.hpp"
#include "System/PhysicsState.hpp"
#include "System/Physics.hpp"
#include "System/Render.hpp"
#include "System/Transform.hpp"
#include "System/CharacterMotor.hpp"
#include <Audio/Audio.hpp>
#include <Zahlen/Core/Profiler.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Core/ErrorCode.hpp>
#include <ECS/ECS.hpp>
#include <ECS/EntityCommandBuffer.hpp>
#include <ECS/SystemGraph.hpp>
#include <Physics/Physics.hpp>
#include <Render/SceneData.hpp>
#include <Engine/Engine.hpp>
#include <Engine/Frame.hpp>
#include <Engine/FramePlan.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Render/Render.hpp>
#include <Window/PlatformHost.hpp>
#include <Window/Window.hpp>
#include <string_view>
#include <cstdio>


namespace ZHLN {
namespace { namespace Steps {

auto Physics(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    const auto& character = engine.GetPhysicsSubstepHooks();
    ZHLN::ScopedTimer profTimer("ECS System: Physics & Movement");
    engine.Physics().ClearContactEvents();
    for (uint32_t step = 0; step < ctx.fixedSteps; ++step) {
        if (character.preStep != nullptr) {
            character.preStep(engine, kFixedStepDt);
        }
        CharacterMotorSystem::PreStep(engine, kFixedStepDt);
        // A private buffer is played here, not at simulation-graph or main
        // buffer playback: hooks in the next substep must see consumed commands.
        engine.GetUpdateGraph().InvokeSequentialAndPlayback<&PhysicsSystem::CommitImpulses>(engine.MakeFrame(dt, ctx.alpha));
        // COM FixedStep systems run here, once per substep at the fixed dt,
        // after impulse playback and before the Jolt step they feed.
        engine.GetFixedStepGraph().Execute(engine.MakeFrame(kFixedStepDt, ctx.alpha));
        engine.Physics().Step(kFixedStepDt);
        CharacterMotorSystem::PostStep(engine);
        if (character.postStep != nullptr) {
            character.postStep(engine);
        }
    }
    return {};
}

auto PrePhysicsGraph(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    engine.ResetWorkerScratch();
    const Frame frame = engine.MakeFrame(dt, ctx.alpha);
    engine.GetPrePhysicsGraph().Execute(frame);
    return {};
}

auto UpdateGraph(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    // Before Execute, and on this thread: the scratch arenas are per-worker and
    // this is the last point at which no worker holds a pointer into one.
    engine.ResetWorkerScratch();
    const Frame frame = engine.MakeFrame(dt, ctx.alpha);
    engine.GetUpdateGraph().Execute(frame);
    return {};
}

auto CommandPlayback(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    engine.Commands().Playback();
    return {};
}

auto CleanupScene(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    engine.ProcessPendingDestroy();
    return {};
}

auto AudioFlush(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    engine.Audio().FlushEvents();
    return {};
}

auto Camera(Engine&, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    // Kept as a frame-plan anchor for modules; camera tracking and projection
    // run as the first system in RenderGraph.
    return {};
}

auto LOD(Engine&, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    // Preserved as a named Phase::Camera anchor for external modules; actual LOD
    // selection runs inside RenderGraph (LODSystem::GraphUpdate) in parallel with
    // DecalSystem and LightingSystem ahead of CullingSystem.
    return {};
}

auto RenderGraph(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    // Only reset lights extracted by RenderGraph; caller-queued IDebugDraw
    // geometry (lines, ribbons, billboards, debug triangles) submitted before
    // FinishFrame must reach RenderSystem and is cleared at FinishFrame exit.
    engine.Scene().lights.clear();
    engine.ResetWorkerScratch();
    const Frame frame = engine.MakeFrame(dt, ctx.alpha);
    engine.GetRenderGraph().Execute(frame);
    return {};
}

auto TransformHistory(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    ZHLN::ScopedTimer profTimer("ECS System: Update Transform History");
    engine.GetUpdateGraph().InvokeSequential<&TransformSystem::UpdateTransformHistory>(engine.MakeFrame(dt, ctx.alpha));
    return {};
}

}} // namespace ::Steps

// Core's own steps, and the names modules anchor to.
//
// This runs once per engine, not once per scene: the plan a module composed into
// has to survive a scene rebuild, and clearing it here is what used to leave a
// module with no anchor and append its steps where they did not belong. The
// names below are the plan's public vocabulary -- a module placing itself
// relative to one of these is depending on this function, so a rename here is a
// breaking change to every module that anchored to it, reported as
// FramePlanError::AnchorMissing rather than absorbed.
void BuildCoreFramePlan(FramePlan& plan, FrameStepFn presentStep, FrameStepFn uiInputStep) {
    using Phase = FramePhase;

    // A core step that cannot be placed is a programming error in this function,
    // not a composition problem to return to a caller: the names are literals,
    // duplicated only by a careless edit here.
    const auto require = [](std::expected<void, FramePlanError> placed) -> void {
        if (!placed) {
            ZHLN::Panic("core frame plan rejected a step: {}", ToString(placed.error()));
        }
    };

    require(plan.Append(Phase::UI, "EvaluateInput", uiInputStep));
    require(plan.Append(Phase::PrePhysics, "PrePhysicsSystems", Steps::PrePhysicsGraph));
    require(plan.Append(Phase::Physics, "PhysicsSystem", Steps::Physics));
    require(plan.Append(Phase::Simulation, "UpdateGraph", Steps::UpdateGraph));
    require(plan.Append(Phase::Simulation, "MainECBPlayback", Steps::CommandPlayback));
    require(plan.Append(Phase::Simulation, "SceneCleanup", Steps::CleanupScene));
    require(plan.Append(Phase::Simulation, "AudioFlush", Steps::AudioFlush));
    require(plan.Append(Phase::Camera, "CameraSystems", Steps::Camera));
    require(plan.Append(Phase::Camera, "LODSystem", Steps::LOD));
    require(plan.Append(Phase::Visibility, "RenderGraph", Steps::RenderGraph));
    require(plan.Append(Phase::Present, "RenderSystem", presentStep));
    require(plan.Append(Phase::History, "TransformHistory", Steps::TransformHistory));
}

void BuildSystemGraphs(Engine& engine) {
    auto& prePhysicsGraph = engine.GetPrePhysicsGraph();
    auto& fixedStepGraph  = engine.GetFixedStepGraph();
    auto& updateGraph = engine.GetUpdateGraph();
    auto& renderGraph = engine.GetRenderGraph();

    prePhysicsGraph.Clear();
    fixedStepGraph.Clear();
    updateGraph.Clear();
    renderGraph.Clear();

    // Every graph node derives its name, thunk and component hazards from its
    // callable's signature. Camera projection runs first in RenderGraph.
    updateGraph.AddSystem<&VisualInterpolationSystem::Update>();
    updateGraph.AddSystem<&ArticulationSystem::Update>();
    updateGraph.AddSystem<&TransformSystem::Update>();
    updateGraph.AddSystem<&AudioSystem>();
    updateGraph.AddSystem<&TickLifespans>();

    renderGraph.DeclareExternalWrites("ExternalPreRenderWrites", {ECS::Write<Components::CameraComponent>()});
    renderGraph.AddSystem<&CameraSystem::Update>();
    renderGraph.AddSystem<&LODSystem::GraphUpdate>();
    renderGraph.AddSystem<&DecalSystem::Update>();
    renderGraph.AddSystem<&LightingSystem::Update>();
    renderGraph.AddSystem<&CullingSystem::GraphUpdate>();

    prePhysicsGraph.Compile();
    fixedStepGraph.Compile();
    updateGraph.Compile();
    renderGraph.Compile();
}

void SeedBaselineScene(ECS::Registry& reg) {
    if (reg.GetEntitiesWith<Components::MainCameraTagComponent>().empty()) {
        reg.Create(Components::MainCameraTagComponent {}, Components::CameraComponent {});
    }
}

} // namespace ZHLN
