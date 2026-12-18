// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <ECS/ExtensionServices.hpp>
#include <Engine/PoseUploads.hpp>
#include <type_traits>

namespace ZHLN {

namespace Renderer {
class Context;
struct SceneData;
} // namespace Renderer
class VisibilityState;
class CameraHistory;
struct CullingStats;
class PhysicsContext;
class AudioContext;
class ArticulationContext;
class InputContext;

namespace ECS {
class EventBus;
} // namespace ECS

struct SimServices {
    PhysicsContext&               physics;
    ZHLN::Optional<AudioContext&> audio {};
    ZHLN::Optional<InputContext&> input {};
    ArticulationContext&          articulation;
    ECS::EventBus&                events;
    ECS::ExtensionServices&       extensions;
    PoseUploadQueue&              poseUploads;
};

struct RenderServices {
    Renderer::Context& render;
    Renderer::SceneData&     scene;
    InputContext&            input;
    ECS::ExtensionServices&  extensions;
    CullingStats&            cullingStats;
    VisibilityState&         visibility;
    CameraHistory&           cameraHistory;
};

namespace ECS {

template <> struct IsWithheldService<Renderer::Context> : std::true_type {};
template <> struct IsWithheldService<PhysicsContext> : std::true_type {};
template <> struct IsWithheldService<AudioContext> : std::true_type {};
template <> struct IsWithheldService<Renderer::SceneData> : std::true_type {};

template <typename Services>
class SystemGraph;

using SimGraph    = SystemGraph<SimServices>;
using RenderGraph = SystemGraph<RenderServices>;
} // namespace ECS

} // namespace ZHLN
