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
#include <Engine/World.hpp>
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
    struct HookBridge {
        Engine*                            engine;
        const Engine::PhysicsSubstepHooks* hooks;
    } bridge {&engine, &character};
    World::SubstepHooks hooks {};
    if (character.preStep != nullptr || character.postStep != nullptr) {
        hooks.userData = &bridge;
        if (character.preStep != nullptr) {
            hooks.preStep = +[](void* raw, float fixedDt) {
                const auto* b = static_cast<const HookBridge*>(raw);
                b->hooks->preStep(*b->engine, fixedDt);
            };
        }
        if (character.postStep != nullptr) {
            hooks.postStep = +[](void* raw) {
                const auto* b = static_cast<const HookBridge*>(raw);
                b->hooks->postStep(*b->engine);
            };
        }
    }
    engine.GetWorld().StepPhysics(dt, ctx.fixedSteps, ctx.alpha, hooks);
    return {};
}

auto PrePhysicsGraph(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    engine.GetWorld().RunPrePhysics(dt, ctx.alpha);
    return {};
}

auto UpdateGraph(Engine& engine, float dt, const FrameContext& ctx) -> std::expected<void, ErrorCode> {
    engine.GetWorld().RunUpdate(dt, ctx.alpha);
    return {};
}

auto CommandPlayback(Engine& engine, float, const FrameContext&) -> std::expected<void, ErrorCode> {
    engine.GetWorld().PlaybackCommands();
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
    engine.GetWorld().UpdateTransformHistory(dt, ctx.alpha);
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

void BuildSimulationGraphs(World& world, const bool includeAudio) {
    auto& prePhysicsGraph = world.GetPrePhysicsGraph();
    auto& fixedStepGraph  = world.GetFixedStepGraph();
    auto& updateGraph     = world.GetUpdateGraph();

    prePhysicsGraph.Clear();
    fixedStepGraph.Clear();
    updateGraph.Clear();

    // Every graph node derives its name, thunk and component hazards from its
    // callable's signature.
    updateGraph.AddSystem<&VisualInterpolationSystem::Update>();
    updateGraph.AddSystem<&ArticulationSystem::Update>();
    updateGraph.AddSystem<&TransformSystem::Update>();
    if (includeAudio) {
        updateGraph.AddSystem<&AudioSystem>();
    }
    updateGraph.AddSystem<&TickLifespans>();

    prePhysicsGraph.Compile();
    fixedStepGraph.Compile();
    updateGraph.Compile();
}

void BuildRenderGraph(RenderGraph& renderGraph) {
    renderGraph.Clear();

    // Camera projection runs first in RenderGraph.
    renderGraph.DeclareExternalWrites("ExternalPreRenderWrites", {ECS::Write<Components::CameraComponent>()});
    renderGraph.AddSystem<&CameraSystem::Update>();
    renderGraph.AddSystem<&LODSystem::GraphUpdate>();
    renderGraph.AddSystem<&DecalSystem::Update>();
    renderGraph.AddSystem<&LightingSystem::Update>();
    renderGraph.AddSystem<&CullingSystem::GraphUpdate>();

    renderGraph.Compile();
}

void BuildSystemGraphs(Engine& engine) {
    BuildSimulationGraphs(engine.GetWorld(), /*includeAudio=*/true);
    BuildRenderGraph(engine.GetRenderGraph());
}

void SeedBaselineScene(ECS::Registry& reg) {
    if (reg.GetEntitiesWith<Components::MainCameraTagComponent>().empty()) {
        reg.Create(Components::MainCameraTagComponent {}, Components::CameraComponent {});
    }
}

} // namespace ZHLN
