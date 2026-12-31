// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// CPU-side per-frame scene inputs. ECS systems fill this before BeginFrame;
// FrameScope consumes it after GPU sync. No Vulkan, no Context. Transient
// immediate geometry and particle submissions do not live here -- the
// renderer owns those queues (see Features/TransientDraw.hpp).
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/View.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <span>

namespace ZHLN::Renderer {

struct SceneData {
    float                    dt = 0.0166f;
    Array<Render::Light>     lights;

    void Clear() noexcept {
        lights.clear();
    }
};

} // namespace ZHLN::Renderer
