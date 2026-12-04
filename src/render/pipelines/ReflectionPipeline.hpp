// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "vulkan/Rendering.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"
#include "vulkan/pipeline/FullscreenPass.hpp"
#include <GeneratedGpuTypes.hpp>

namespace ZHLN::Renderer::Passes {
struct GBufferSurface;
}

namespace ZHLN::Renderer {

struct RenderFrame;

// A renderer-owned pass bundle with no per-frame state of its own: the frame it
// dispatches for is an argument, so this class cannot hold a stale view of one.
class ReflectionPipeline {
public:
  ReflectionPipeline() noexcept = default;

  Vk::FullscreenPass<Vk::ReflectedLayout> pass;

  void Dispatch(RenderFrame& frame, Vk::RasterPassContextBase& ctx, const Passes::GBufferSurface& surface, const Slang::ScenePassPushConstants& pc)
      const noexcept;
};

}
