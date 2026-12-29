// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Render/Outcome.hpp>
#include <Zahlen/Render/View.hpp>

namespace ZHLN::Renderer {

struct FrameExecution;
struct FeatureBank;

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Pipelines {

struct ComputeSim {
    [[nodiscard]] static auto Submit(FrameExecution& execution, FeatureBank& features, float dt) noexcept -> RenderResult;
};

} // namespace ZHLN::Renderer::Pipelines
