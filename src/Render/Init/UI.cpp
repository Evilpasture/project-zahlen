// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Internal.hpp"
#include <Core/ErrorCode.hpp>

namespace ZHLN::Renderer {

auto Context::Impl::SetupUI() -> std::expected<void, ErrorCode> {
    return uiRenderer.Init(*this);
}

}
