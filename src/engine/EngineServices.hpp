// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/ECS/Entity.hpp>
#include <ecs/ExtensionServices.hpp>
#include <engine/PoseUploads.hpp>
#include <type_traits>

namespace ZHLN {

namespace Renderer {
class RenderContext;
struct SceneData;
} // namespace Renderer
class VisibilityState;
struct CullingStats;
class AssetManager;
class PhysicsContext;
class AudioContext;
class ArticulationContext;
class InputContext;

namespace ECS {
class EventBus;
} // namespace ECS

struct SimServices {
    PhysicsContext&         physics;
    AudioContext&           audio;
    AssetManager&           assets;
    InputContext&           input;
    ArticulationContext&    articulation;
    ECS::EventBus&          events;
    ECS::ExtensionServices& extensions;
    PoseUploadQueue&        poseUploads;
};

struct RenderServices {
    Renderer::RenderContext& render;
    Renderer::SceneData&     scene;
    AssetManager&            assets;
    InputContext&            input;
    ECS::ExtensionServices&  extensions;
    CullingStats&            cullingStats;
    VisibilityState&         visibility;
};

namespace ECS {

template <> struct IsWithheldService<Renderer::RenderContext> : std::true_type {};
template <> struct IsWithheldService<PhysicsContext> : std::true_type {};
template <> struct IsWithheldService<AudioContext> : std::true_type {};
template <> struct IsWithheldService<Renderer::SceneData> : std::true_type {};

template <typename Services>
class SystemGraph;

using SimGraph    = SystemGraph<SimServices>;
using RenderGraph = SystemGraph<RenderServices>;
} // namespace ECS

} // namespace ZHLN
