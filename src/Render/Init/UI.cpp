// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/FeatureBank.hpp"
#include <Core/ErrorCode.hpp>

namespace ZHLN::Renderer {

auto FeatureBank::SetupUI() -> std::expected<void, ErrorCode> {
    return uiRenderer.Init(device, bindings, resources.textureManager, presentation.presenter.GetPresentFormat());
}

} // namespace ZHLN::Renderer
