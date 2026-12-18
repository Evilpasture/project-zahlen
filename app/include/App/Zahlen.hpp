// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The application-layer umbrella: one include for the full framework surface
// shipped by Zahlen::Application (engine vocabulary, COM capabilities, math,
// input, physics, rendering, command line, host paths, and App lifecycle).
//
// It belongs to the *application* layer, not the engine: it lives in
// app/include/, so only targets that carry that include root can see it, and
// Core targets still cannot reach an application header. The engine keeps its
// per-subsystem includes and has no engine-wide header of its own
// (ARCHITECTURE.md §1.3). Optional subsystems (e.g. glTF, BSP, Animation, UI,
// Camera, FreeCam, Interaction) stay opt-in via their own headers.
//
// Public umbrella header for COM application hosts; Jolt stays private to the engine.

// --- platform & core vocabulary (Platform.hpp must precede intrinsics) -------
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Format.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Print.hpp>
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>
#include <Zahlen/Core/String.hpp>

// --- math and threading ------------------------------------------------------
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>

// --- fixed-layout engine vocabulary and COM capabilities ---------------------
#include <Zahlen/Audio/AudioComponents.hpp>
#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/ECS/PrimaryCamera.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Render/PrimitiveResources.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/GUI/UIData.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/LoggerView.hpp>

// --- host policy (not linked into the engine) --------------------------------
#include <CommandLine/CommandLine.hpp>
#include <FileSystem/Paths.hpp>
#include <App/App.hpp>
#include <App/AppOutcome.hpp>
#include <App/HostRunner.hpp>
#include <App/QualityPresets.hpp>
#include <App/Spawn.hpp>

// --- common C++ vocabulary already carried by the framework API --------------
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <new>
#include <numbers>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
