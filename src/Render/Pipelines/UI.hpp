// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Render/Internal.hpp"
#include <Render/Render.hpp>
#include <Zahlen/Render/View.hpp>
#include <Render/Outcome.hpp>

namespace ZHLN::Renderer::Pipelines {

struct UI {
    [[nodiscard]] static auto Execute(Context::Impl& impl, const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped>;
};

}
