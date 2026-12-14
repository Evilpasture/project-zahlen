// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <cstdint>
#include <unordered_map>

namespace ZHLN {

// Renderer-owned per-camera temporal state: current/previous view-proj
// and a frame counter, written by CameraSystem and read by culling and
// render submission. It is a RenderServices resource (like
// VisibilityState), not component data and not RenderContext state, so
// the system graph sees the real write/read hazards and ClearScene can
// drop stale entries.
class CameraHistory {
  public:
    struct FrameState {
        Mat4x4   viewProj     = Mat4x4::Identity();
        Mat4x4   prevViewProj = Mat4x4::Identity();
        uint32_t frameCounter = 0;
    };

    [[nodiscard]] auto Frame(Entity entity) noexcept -> FrameState& {
        return _frames[entity];
    }

    [[nodiscard]] auto Find(Entity entity) const noexcept -> const FrameState* {
        const auto it = _frames.find(entity);
        return it != _frames.end() ? &it->second : nullptr;
    }

    void Clear() noexcept {
        _frames.clear();
    }

  private:
    std::unordered_map<Entity, FrameState> _frames;
};

} // namespace ZHLN
