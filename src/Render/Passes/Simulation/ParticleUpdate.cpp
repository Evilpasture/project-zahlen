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
    if (!particles.particles.pipeline.Valid() || frame.execution.queues.ParticleEmitters().empty()) {
        return;
    }

    for (const auto& emitter: frame.execution.queues.ParticleEmitters()) {
        if (!emitter.simulate) {
            continue;
        }
        if (!emitter.particleBuffer) {
            continue;
        }

        const ComputePushConstants particlePC = {
            .particleBufferAddr = emitter.particleBuffer.Get(),
            .particleCount      = emitter.maxParticles,
            .deltaTime          = dt,
            .p                  = emitter.params
        };

        particles.particles.DispatchHeapThreads<Shaders::Modules::ParticleUpdateCS>(cmd, emitter.maxParticles, 1, 1, particlePC);
    }
}

} // namespace ZHLN::Renderer::Passes
