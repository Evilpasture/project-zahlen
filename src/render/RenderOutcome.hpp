// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// render/RenderOutcome.hpp
//
// The renderer's internal result spellings. They were public
// (<Zahlen/Render/FrameResult.hpp>, <Zahlen/Render/Info.hpp>) while the engine's
// ErrorCode was public; now that the error model lives in src/core/ -- the
// private half of the Core layer, next to Pages.cpp and SharedLibrary.cpp --
// these aliases travel with it. A caller outside src/ never needs them: the public
// vocabulary is the FrameResult and RenderFeatureError enums, carried in
// COM::Result<T, E>.

#include <core/ErrorCode.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <Zahlen/Render/Info.hpp>

#include <expected>
#include <optional>

namespace ZHLN::Renderer {

template <typename T>
using FrameOutcome = std::expected<std::optional<T>, ErrorCode>;

using RenderResult = std::expected<void, ErrorCode>;

} // namespace ZHLN::Renderer
