// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Simulation/MeshParticleUpdate.hpp"
#include "Render/Frame.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/Simulation/ParticleUpdateResources.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

using MeshParticleComputePush = Slang::MeshParticleComputePush;
static_assert(GPUABI::ScenePassPayload<MeshParticleComputePush>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

void MeshParticleUpdate::operator()(VkCommandBuffer cmd) const noexcept {
    if (!particles.mesh.pipeline.Valid() || frame.execution.queues.MeshParticleEmitters().empty()) {
        return;
    }

    for (const auto& emitter: frame.execution.queues.MeshParticleEmitters()) {
        if (!emitter.particleBuffer) {
            continue;
        }

        const MeshParticleComputePush pushPC = {
            .particleBufferAddr = emitter.particleBuffer.Get(),
            .particleCount      = emitter.maxParticles,
            .deltaTime          = dt,
            .p                  = emitter.params
        };

        particles.mesh.DispatchHeapThreads<Shaders::Modules::MeshParticleUpdateCS>(cmd, emitter.maxParticles, 1, 1, pushPC);
    }
}

} // namespace ZHLN::Renderer::Passes
