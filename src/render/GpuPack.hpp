// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "render/GpuLayout.hpp"
#include <Zahlen/Render/Meshlet.hpp>
#include <Zahlen/Render/ParticleEmitterDesc.hpp>
#include <Zahlen/Render/FrameData.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <cstdint>

namespace ZHLN::Renderer::GpuPack {

// --- Host enum -> shader enum -------------------------------------------------
//
// The shader's enums are emitted from uniforms.slang by utils/zshader and are the
// shader's business: a graphics programmer may reorder, insert or renumber them
// without touching a public header, a component layout or a contract hash. The
// host enums in Render/Types.hpp and Render/ParticleEmitterDesc.hpp answer to the
// C++/COM ABI instead. These two functions are the only place the pair is
// related, so a mismatch is a compile error here rather than a static_assert that
// ties the two ABIs together.

[[nodiscard]] constexpr auto ToGpuLightType(LightType type) noexcept -> Slang::LightType {
    switch (type) {
        case LightType::Directional: return Slang::LightType::Directional;
        case LightType::Point: return Slang::LightType::Point;
        case LightType::Spot: return Slang::LightType::Spot;
        case LightType::Area: return Slang::LightType::Area;
        case LightType::Sun: return Slang::LightType::Sun;
    }
    // Unreachable for a value of this type; Point is the default the shader treats
    // as a cheap fallback if a host ever writes an ordinal no case covers.
    return Slang::LightType::Point;
}

[[nodiscard]] constexpr auto ToGpuParticleAlignment(ParticleAlignment alignment) noexcept -> Slang::ParticleAlignment {
    switch (alignment) {
        case ParticleAlignment::CameraBillboard: return Slang::ParticleAlignment::CameraBillboard;
        case ParticleAlignment::VelocityStretched: return Slang::ParticleAlignment::VelocityStretched;
        case ParticleAlignment::GroundFlat: return Slang::ParticleAlignment::GroundFlat;
    }
    return Slang::ParticleAlignment::CameraBillboard;
}

[[nodiscard]] auto PackMeshlet(const MeshletDesc& desc) noexcept -> GPUMeshlet;

[[nodiscard]] auto PackParticleEmitter(const ParticleEmitterDesc& desc, uint32_t textureIndex, uint32_t blendMode) noexcept
    -> ParticleEmitterParams;

[[nodiscard]] auto PackMeshParticleEmitter(const MeshParticleEmitterDesc& desc) noexcept -> MeshParticleEmitterParams;

[[nodiscard]] auto PackLight(const LightDesc& desc, const Mat4x4& worldToView, int32_t shadowTileBase) noexcept -> Light;

[[nodiscard]] auto PackFrameData(const FrameData& frame) noexcept -> FrameUniforms;

} // namespace ZHLN::Renderer::GpuPack
