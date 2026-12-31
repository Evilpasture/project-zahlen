// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/EulerAngles.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <algorithm>
#include <cmath>

namespace ZHLN {

// Quaternion is stored as x, y, z, w. The matrix is column-major and uses
// column vectors: translation * rotation * scale. Rotation is assumed unit.
[[nodiscard]] inline auto ComposeTransform(FVec3 translation, FVec4 rotation, FVec3 scale) noexcept -> Mat4x4 {
    const auto x = rotation.x, y = rotation.y, z = rotation.z, w = rotation.w;
    auto result = Mat4x4::Identity();
    result[0, 0] = (1.0f - 2.0f * (y * y + z * z)) * scale.x;
    result[1, 0] = (2.0f * (x * y + z * w)) * scale.x;
    result[2, 0] = (2.0f * (x * z - y * w)) * scale.x;
    result[0, 1] = (2.0f * (x * y - z * w)) * scale.y;
    result[1, 1] = (1.0f - 2.0f * (x * x + z * z)) * scale.y;
    result[2, 1] = (2.0f * (y * z + x * w)) * scale.y;
    result[0, 2] = (2.0f * (x * z + y * w)) * scale.z;
    result[1, 2] = (2.0f * (y * z - x * w)) * scale.z;
    result[2, 2] = (1.0f - 2.0f * (x * x + y * y)) * scale.z;
    result[0, 3] = translation.x;
    result[1, 3] = translation.y;
    result[2, 3] = translation.z;
    return result;
}

[[nodiscard]] inline auto ComposeTransform(FVec3 translation, Quat rotation, FVec3 scale) noexcept -> Mat4x4 {
    return ComposeTransform(translation, rotation.AsVec4(), scale);
}

struct TransformParts {
    FVec3 translation {};
    Quat rotation = Quat::Identity();
    FVec3 scale {1.0f, 1.0f, 1.0f};
};

// Decompose the three matrix columns; a reflection is assigned to X. Shear
// is approximated as rotation and scale, as in the legacy decomposition.
[[nodiscard]] inline auto DecomposeTransform(const Mat4x4& matrix) noexcept -> TransformParts {
    TransformParts result;
    result.translation = {matrix[0, 3], matrix[1, 3], matrix[2, 3]};
    // Direct indexing also avoids constrained-member mangling conflicts in GCC modules.
    const FVec3 c0 {matrix[0, 0], matrix[1, 0], matrix[2, 0]};
    const FVec3 c1 {matrix[0, 1], matrix[1, 1], matrix[2, 1]};
    const FVec3 c2 {matrix[0, 2], matrix[1, 2], matrix[2, 2]};
    auto sx = c0.Length();
    const auto sy = c1.Length();
    const auto sz = c2.Length();
    if (Dot(c0, Cross(c1, c2)) < 0.0f) sx = -sx;
    result.scale = {sx, sy, sz};
    constexpr auto epsilon = 1e-5f;
    const auto a = std::abs(sx) > epsilon ? c0 / sx : FVec3::UnitX();
    const auto b = std::abs(sy) > epsilon ? c1 / sy : FVec3::UnitY();
    const auto c = std::abs(sz) > epsilon ? c2 / sz : FVec3::UnitZ();
    const auto trace = a.x + b.y + c.z;
    if (trace >= 0.0f) {
        const auto s = std::sqrt(trace + 1.0f);
        const auto k = 0.5f / s;
        result.rotation = {(b.z - c.y) * k, (c.x - a.z) * k, (a.y - b.x) * k, 0.5f * s};
    } else if (a.x >= b.y && a.x >= c.z) {
        const auto s = std::sqrt(1.0f + a.x - b.y - c.z);
        const auto k = 0.5f / s;
        result.rotation = {0.5f * s, (b.x + a.y) * k, (a.z + c.x) * k, (b.z - c.y) * k};
    } else if (b.y >= c.z) {
        const auto s = std::sqrt(1.0f + b.y - c.z - a.x);
        const auto k = 0.5f / s;
        result.rotation = {(b.x + a.y) * k, 0.5f * s, (c.y + b.z) * k, (c.x - a.z) * k};
    } else {
        const auto s = std::sqrt(1.0f + c.z - a.x - b.y);
        const auto k = 0.5f / s;
        result.rotation = {(a.z + c.x) * k, (c.y + b.z) * k, 0.5f * s, (a.y - b.x) * k};
    }
    result.rotation = result.rotation.Normalized();
    return result;
}

} // namespace ZHLN
