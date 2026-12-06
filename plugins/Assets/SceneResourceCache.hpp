// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Assets/SceneResourceCache.hpp
//
// Public entry point for statically linked consumers of the runtime primitive,
// stream-mesh, and inline-material cache (COM::ISceneResourceCache). Dynamic
// hosts load zahlen_plugin_assets instead and query COM::ISceneResourceCache
// from engine.Services().
//
// Lifetime: mirrors AssetLibrary.hpp — the returned cache borrows `engine` (no
// strong reference cycle), hooks IEntityLifecycle for deterministic teardown on
// Despawn()/ClearScene(), and hooks IEngine::AddDeviceLostCallback for
// single-point device-lost recovery. Registered caches are released inside
// ~Engine() via IServiceRegistry::ClearServices() while subsystems are live.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

namespace ZHLN::Assets {

// Creates an unregistered COM::ISceneResourceCache bound to `engine`.
[[nodiscard]] auto CreateSceneResourceCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ISceneResourceCache>;

// Queries `engine.Services()` for an existing COM::ISceneResourceCache; if none
// is registered, creates one, registers it on `engine.Services()`, and returns
// it. Returns an empty Ref if allocation or service registration fails.
[[nodiscard]] auto EnsureSceneResourceCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ISceneResourceCache>;

} // namespace ZHLN::Assets
