// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Simulation/ParticleUpdate.hpp"
#include "Render/Frame.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/Simulation/ParticleUpdateResources.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

using ComputePushConstants = Slang::ComputePushConstants;
static_assert(GPUABI::ScenePassPayload<ComputePushConstants>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

void ParticleUpdate::operator()(VkCommandBuffer cmd) const noexcept {
    if (!particles.particles.pipeline.Valid() || frame.renderer.queues.ParticleEmitters().empty()) {
        return;
    }

    for (const auto& emitter: frame.renderer.queues.ParticleEmitters()) {
        if (!emitter.simulate) {
            continue;
        }
        auto* buffer = frame.renderer.geometry.Resolve(emitter.gpuBuffer);
        if (buffer == nullptr) {
            continue;
        }

        const ComputePushConstants particlePC = {
            .particleBufferAddr = frame.renderer.ctx.BufferAddress(buffer->buffer.Handle()),
            .particleCount      = emitter.maxParticles,
            .deltaTime          = dt,
            .p                  = emitter.params
        };

        particles.particles.DispatchHeapThreads<Shaders::Modules::ParticleUpdateCS>(cmd, emitter.maxParticles, 1, 1, particlePC);
    }
}

} // namespace ZHLN::Renderer::Passes
