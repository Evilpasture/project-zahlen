// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Assets/EnvironmentSync.hpp
//
// Host-side environment map & extracted-sun synchronization. Replaces the old
// core-internal RenderSystem::SyncEnvironmentMap and EnvironmentSunSystem.
//
// Reads the singleton Components::EnvironmentMapComponent via COM::IEntities,
// uploads or clears GPU radiance via COM::IGraphicsDevice::SetEnvironmentRadiance
// / ClearEnvironmentRadiance, and reconciles the scene-owned
// Components::EnvironmentSunTagComponent directional light entity against any
// authored sun lights.
//
// Invoked automatically on OnBeforeRender when zahlen_plugin_assets is mounted;
// statically linked hosts that drive engine.Tick() directly call
// SyncEnvironment() before ticking after changing EnvironmentMapComponent or
// caching environment images.

#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Core/COM/Types.hpp>

namespace ZHLN::Assets {

[[nodiscard]] auto SyncEnvironment(COM::IEngine& engine, const COM::IAssetLibrary& assets) noexcept -> COM::Result<void>;

// Convenience overload querying COM::IAssetLibrary from engine.Services().
// Succeeds as a no-op when no asset library service is registered.
[[nodiscard]] auto SyncEnvironment(COM::IEngine& engine) noexcept -> COM::Result<void>;

} // namespace ZHLN::Assets
