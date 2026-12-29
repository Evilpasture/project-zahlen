// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Render/Outcome.hpp>
#include <Render/Render.hpp>
#include <Zahlen/Render/View.hpp>

namespace ZHLN::Renderer {

struct FeatureBank;
struct FrameExecution;
struct TargetKey;

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Pipelines {

struct UI {
    [[nodiscard]] static auto Execute(FeatureBank& features, FrameExecution& frame, const UIView& view, UIDrawData uiData, const TargetKey& targetKey) noexcept
        -> FrameOutcome<FrameSkipped>;
};

} // namespace ZHLN::Renderer::Pipelines
