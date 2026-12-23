// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Memory/Allocator.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Rendering.hpp"
#include <cstdint>

namespace ZHLN::Renderer {

struct ForwardResources {
    // Adds deferred lit material emission into LightingGI before reflection.
    Vk::TypedPipeline<1, true> emissive;
    Vk::Pipeline               line;
    Vk::TypedPipeline<1, false> particles;

    // Depth-only A-buffer capture pipelines (vertex + optional mesh shader).
    Vk::TypedPipeline<0, true> transCapture;
    Vk::TypedPipeline<0, true> transCaptureMesh;

    // Dual-path (Raster exact back-to-front / RT multi-bounce refraction + BVH reflection)
    // compute resolve pass. Built from ForwardResolveCS when RT is supported, else
    // ForwardResolveNortCS.
    Vk::BoundComputePass<Vk::DynamicComputePass> transResolve;

    // Per-pixel linked-list (A-buffer) GPU storage owned across window resizes.
    Vk::TypedBuffer<uint32_t> transHeadBuffer;
    Vk::Buffer                transNodeBuffer;
    Vk::TypedBuffer<uint32_t> transCounterBuffer;
    uint32_t                  transWidth    = 0;
    uint32_t                  transHeight   = 0;
    uint32_t                  transMaxNodes = 0;
    bool                      oitSupported  = false;

    void DestroyOITBuffers(Vk::Allocator& allocator) noexcept {
        allocator.DestroyBuffer(transHeadBuffer);
        allocator.DestroyBuffer(transNodeBuffer);
        allocator.DestroyBuffer(transCounterBuffer);
        transWidth    = 0;
        transHeight   = 0;
        transMaxNodes = 0;
    }
};

} // namespace ZHLN::Renderer
