// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Assets/AssetLibrary.hpp
//
// Public entry point for statically linked consumers of the runtime prefab and
// environment-image cache (COM::IAssetLibrary). Dynamic hosts load
// zahlen_plugin_assets instead and query COM::IAssetLibrary from
// engine.Services().
//
// Lifetime: the returned IAssetLibrary borrows `engine` (no strong reference
// back to IEngine, so registering it in engine.Services() never forms a cycle).
// Drop or ClearCache() any standalone reference before destroying `engine`.
// Libraries registered via EnsureAssetLibrary() or zahlen_plugin_assets are
// released automatically by IServiceRegistry::ClearServices() inside ~Engine()
// while Graphics(), Simulation(), and Entities() are still alive.

#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

namespace ZHLN::Assets {

// Creates an unregistered COM::IAssetLibrary bound to `engine`.
[[nodiscard]] auto CreateAssetLibrary(COM::IEngine& engine) noexcept -> COM::Ref<COM::IAssetLibrary>;

// Queries `engine.Services()` for an existing COM::IAssetLibrary; if none is
// registered, creates one, registers it on `engine.Services()`, and returns it.
// Returns an empty Ref if allocation or service registration fails.
[[nodiscard]] auto EnsureAssetLibrary(COM::IEngine& engine) noexcept -> COM::Ref<COM::IAssetLibrary>;

} // namespace ZHLN::Assets
