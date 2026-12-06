// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Assets/TextureCache.hpp
//
// Public entry point for statically linked consumers of the string-keyed,
// refcounted texture deduplication cache (COM::ITextureCache). Dynamic hosts
// load zahlen_plugin_assets instead and query COM::ITextureCache from
// engine.Services().

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/Core/COM/Ref.hpp>

namespace ZHLN::Assets {

// Creates an unregistered COM::ITextureCache bound to `engine`.
[[nodiscard]] auto CreateTextureCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ITextureCache>;

// Queries `engine.Services()` for an existing COM::ITextureCache; if none is
// registered, creates one, registers it on `engine.Services()`, and returns it.
// Returns an empty Ref if allocation or service registration fails.
[[nodiscard]] auto EnsureTextureCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ITextureCache>;

} // namespace ZHLN::Assets
