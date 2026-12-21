// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/FixedArray.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace ZHLN {

struct Frustum {
    FixedArray<FVec4, 2> mX {}, mY {}, mZ {}, mW {};

    void Update(const Mat4x4& vp) {
        FVec4 r0{vp[0, 0], vp[0, 1], vp[0, 2], vp[0, 3]};
        FVec4 r1{vp[1, 0], vp[1, 1], vp[1, 2], vp[1, 3]};
        FVec4 r2{vp[2, 0], vp[2, 1], vp[2, 2], vp[2, 3]};
        FVec4 r3{vp[3, 0], vp[3, 1], vp[3, 2], vp[3, 3]};

        std::array<FVec4, 6> planes {};
        planes[0] = r3 + r0;
        planes[1] = r3 - r0;
        planes[2] = r3 + r1;
        planes[3] = r3 - r1;
        planes[4] = r2;
        planes[5] = r3 - r2;

        for (auto& plane: planes) {
            float len = FVec3{plane.x, plane.y, plane.z}.Length();
            if (len > 1e-6f) {
                plane /= len;
            }
        }

        mX[0] = {planes[0].x, planes[1].x, planes[2].x, planes[3].x};
        mY[0] = {planes[0].y, planes[1].y, planes[2].y, planes[3].y};
        mZ[0] = {planes[0].z, planes[1].z, planes[2].z, planes[3].z};
        mW[0] = {planes[0].w, planes[1].w, planes[2].w, planes[3].w};

        mX[1] = {planes[4].x, planes[5].x, 0.0f, 0.0f};
        mY[1] = {planes[4].y, planes[5].y, 0.0f, 0.0f};
        mZ[1] = {planes[4].z, planes[5].z, 0.0f, 0.0f};
        mW[1] = {planes[4].w, planes[5].w, 1e10f, 1e10f};
    }

    [[nodiscard]] auto IsSphereVisible(FVec3 center, float radius) const -> bool {
        const float inflatedRadius = -(radius + 0.5f);

        FVec4 cX   = FVec4::Splat(center.x);
        FVec4 cY   = FVec4::Splat(center.y);
        FVec4 cZ   = FVec4::Splat(center.z);
        FVec4 negR = FVec4::Splat(inflatedRadius);

        FVec4 dist0 = mX[0] * cX + mY[0] * cY + mZ[0] * cZ + mW[0];
        if (dist0.AnyLess(negR)) {
            return false;
        }

        FVec4 dist1 = mX[1] * cX + mY[1] * cY + mZ[1] * cZ + mW[1];
        return !dist1.AnyLess(negR);
    }
};

struct Camera {
    FVec3 position = {0.0f, 2.0f, 10.0f};
    DegF yaw      {-90.0f};
    DegF pitch    {0.0f};

    DegF  fov   {45.0f};
    float nearZ = 0.1f;
    float farZ  = 1000.0f;

    [[nodiscard]] auto Forward() const noexcept -> FVec3 {
        const RadF pitchRad = pitch.ToRadians();
        const RadF yawRad   = yaw.ToRadians();
        return FVec3 {Cos(yawRad) * Cos(pitchRad), Sin(pitchRad), Sin(yawRad) * Cos(pitchRad)}.Normalized();
    }

    [[nodiscard]] auto Right() const noexcept -> FVec3 {
        return Cross(Forward(), FVec3::UnitY()).Normalized();
    }

    [[nodiscard]] auto Up() const noexcept -> FVec3 {
        return Cross(Right(), Forward()).Normalized();
    }

    [[nodiscard]] auto GetViewMatrix() const -> Mat4x4 {
        return CreateLookAt(position, position + Forward(), FVec3::UnitY());
    }

    void SetPose(FVec3 newPosition, DegF newYaw, DegF newPitch) noexcept {
        position = newPosition;
        yaw      = newYaw;
        pitch    = newPitch.Clamped(DegF {-89.0F}, DegF {89.0F});
    }

    void Rotate(DegF deltaYaw, DegF deltaPitch) noexcept {
        yaw += deltaYaw;
        pitch = (pitch + deltaPitch).Clamped(DegF {-89.0F}, DegF {89.0F});
    }

    void SetOptics(DegF newFov, float newNearZ, float newFarZ) noexcept {
        fov   = newFov.Clamped(DegF {1.0F}, DegF {179.0F});
        nearZ = std::max(newNearZ, 0.001F);
        farZ  = std::max(newFarZ, nearZ + 0.001F);
    }

    // Orients the camera along a direction vector (position unchanged).
    void SetDirection(FVec3 direction) noexcept {
        const float lenSq = direction.LengthSquared();
        if (lenSq <= 1e-12F) {
            return;
        }
        const FVec3 dir = direction / std::sqrt(lenSq);
        pitch           = RadF {std::asin(std::clamp(dir.y, -1.0F, 1.0F))}.ToDegrees().Clamped(DegF {-89.0F}, DegF {89.0F});
        const float horizSq = (dir.x * dir.x) + (dir.z * dir.z);
        if (horizSq > 1e-12F) {
            yaw = RadF {std::atan2(dir.z, dir.x)}.ToDegrees();
        }
    }

    [[nodiscard]] auto GetProjectionMatrix(float aspectRatio) const -> Mat4x4 {
        return CreatePerspective(fov.ToRadians(), aspectRatio, nearZ, farZ);
    }

    void LookAt(FVec3 target) noexcept {
        SetDirection(target - position);
    }
};

} // namespace ZHLN
