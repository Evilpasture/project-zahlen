// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <type_traits>

namespace ZHLN {

// One frame's UI geometry as it crosses the COM boundary on
// IGraphicsDevice::SubmitUI. The device copies everything during the call, so
// the caller's spans need to live only for the call.
struct UISubmitInfo {
    COM::Span<const UIBatch>        batches {};
    COM::Span<const VertexPosition> positions {};
    COM::Span<const VertexSurface>  surfaces {};
    bool                            wantsCaptureMouse    = false;
    bool                            wantsCaptureKeyboard = false;
    bool                            append               = false;
};
static_assert(std::is_standard_layout_v<UISubmitInfo> && std::is_trivially_copyable_v<UISubmitInfo>);

}
