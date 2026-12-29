// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Fixed-layout authoring values for transient immediate geometry. No frame
// containers or backend headers.
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp>

namespace ZHLN {

struct BillboardQuad {
    ZHLN::FVec3        position {};
    float             size     = 1.0f;
    float             rotation = 0.0f;
    ZHLN::FVec4        color {1.0f, 1.0f, 1.0f, 1.0f};
    ParticleAlignment facing = ParticleAlignment::CameraBillboard;
    ZHLN::FVec3        velocity {};
};

struct LineSegment {
    ZHLN::FVec3 start {};
    ZHLN::FVec3 end {};
    ZHLN::FVec4 colorStart {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec4 colorEnd {1.0f, 1.0f, 1.0f, 1.0f};
};

} // namespace ZHLN
