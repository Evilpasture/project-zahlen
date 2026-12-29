// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What an emitter *is*, in scene terms.
//
// These are the parameters a host authors: gravity, drag, the spawn volume, the
// lifetime and velocity ranges, the colour ramp, sizes, spin, and how the emitted
// billboards face the camera. They are value types (ZHLN::FVec2/FVec3/FVec4), so
// a host includes no Jolt header to author one, with no padding, no lane-sharing
// and no field the renderer owns -- the texture, the
// blend mode and the storage layout are not emitter physics.
//
// The shader reads its own struct (ParticleEmitterParams, emitted from the Slang
// module by utils/zshader), and src/Render/GPUPack.cpp writes that struct from these
// fields at the submit boundary, so a host never sees an offset, a stub, or a
// texture index it must resolve itself.

#include <Zahlen/Math/Vec2.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/IDs.hpp>

namespace ZHLN {

// How an emitted billboard faces the world. Authored vocabulary, so it is sized by
// the C++ ABI; GpuPack maps it to the shader's own enum at submit.
enum class ParticleAlignment : uint8_t {
    CameraBillboard = 0,
    VelocityStretched,
    GroundFlat,
};

namespace Particles {

// One particle emitter's physics. Field for field what the update and render passes
// need; the order here is the author's order, not the shader's.
struct Emitter {
    ZHLN::FVec3 gravity {0.0f, -9.81f, 0.0f};
    float        drag = 0.2f;

    ZHLN::FVec3 turbulence {0.0f, 0.0f, 0.0f};
    float        turbulenceFreq = 0.1f;

    // The spawn volume: a sphere of spawnRadius, or the box spawnBoxExtent when the
    // radius is zero. A non-zero loopBoundary wraps particles past it.
    ZHLN::FVec3 spawnOrigin {0.0f, 0.0f, 0.0f};
    float        spawnRadius = 0.0f;
    ZHLN::FVec3 spawnBoxExtent {10.0f, 10.0f, 10.0f};
    float        loopBoundary = 0.0f;

    ZHLN::FVec3 initVelMin {-1.0f, -1.0f, -1.0f};
    float        lifetimeMin = 1.0f;
    ZHLN::FVec3 initVelMax {1.0f, 1.0f, 1.0f};
    float        lifetimeMax = 3.0f;

    ZHLN::FVec4 startColor {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec4 endColor {1.0f, 1.0f, 1.0f, 0.0f};
    // Width and height of the billboard a particle is born with, and the pair it
    // dies with. Two components of plain data, not a shader lane.
    ZHLN::FVec2 startSize {0.1f, 0.1f};
    ZHLN::FVec2 endSize {0.0f, 0.0f};

    float spinSpeed = 0.0f;
    // How the emitted quad faces the world: the camera, its own velocity, or the
    // ground plane.
    ParticleAlignment alignment = ParticleAlignment::CameraBillboard;
};

// The same, for emitters whose particles are meshes: rotation velocities and a
// uniform scale range stand in for the billboard sizes.
struct MeshEmitter {
    ZHLN::FVec3 gravity {0.0f, -9.81f, 0.0f};
    float        drag = 0.2f;

    ZHLN::FVec3 turbulence {0.0f, 0.0f, 0.0f};
    float        turbulenceFreq = 0.1f;

    ZHLN::FVec3 spawnOrigin {0.0f, 0.0f, 0.0f};
    float        spawnRadius = 0.0f;
    ZHLN::FVec3 spawnBoxExtent {10.0f, 10.0f, 10.0f};
    float        loopBoundary = 0.0f;

    ZHLN::FVec3 initVelMin {-5.0f, 0.0f, -5.0f};
    float        lifetimeMin = 1.0f;
    ZHLN::FVec3 initVelMax {5.0f, 10.0f, 5.0f};
    float        lifetimeMax = 3.0f;

    ZHLN::FVec3 rotVelMin {-3.14f, -3.14f, -3.14f};
    float        scaleMin = 0.1f;
    ZHLN::FVec3 rotVelMax {3.14f, 3.14f, 3.14f};
    float        scaleMax = 0.5f;

    ZHLN::FVec4 startColor {1.0f, 1.0f, 1.0f, 1.0f};
    ZHLN::FVec4 endColor {1.0f, 1.0f, 1.0f, 1.0f};
};

} // namespace Particles

// One emitter submission to the renderer: the authored desc plus the stable
// identity and draw resources it needs, carried by value -- the renderer
// resolves nothing when it consumes the submission.
struct ParticleEmitterSubmission {
    uint64_t             emitterId    = 0;
    uint32_t             maxParticles = 0;
    Particles::Emitter  desc {};
    TextureID            texture {};
    bool                 additive = false;
};

struct MeshParticleEmitterSubmission {
    uint64_t                 emitterId    = 0;
    uint32_t                 maxParticles = 0;
    Particles::MeshEmitter  desc {};
    // The buffers this emitter draws: resolved by the renderer at consume time.
    MeshBuffers              mesh {};
    MaterialID               mat {};
};

} // namespace ZHLN
