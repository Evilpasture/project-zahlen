// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Render/DebugDrawTypes.hpp>

namespace ZHLN {

static_assert(std::is_standard_layout_v<BillboardQuad> && std::is_trivially_copyable_v<BillboardQuad>);
static_assert(std::is_standard_layout_v<ParticleEmitterSubmission> && std::is_trivially_copyable_v<ParticleEmitterSubmission>);
static_assert(std::is_standard_layout_v<MeshParticleEmitterSubmission> && std::is_trivially_copyable_v<MeshParticleEmitterSubmission>);

// Submissions are copied into the engine's per-frame draw list during the call.
// Span storage need only live through the call; no caller allocations are kept.
struct IDebugDraw : COM::IObject {
    virtual void AddLine(const FVec3& start, const FVec3& end,
                         const FVec4& colorStart, const FVec4& colorEnd) noexcept = 0;
    virtual void AddBillboards(TextureID texture, COM::Span<const BillboardQuad> quads,
                               bool additive) noexcept = 0;
    virtual void AddDebugTriangles(COM::Span<const VertexPosition> positions,
                                   COM::Span<const VertexSurface> surfaces) noexcept = 0;
    // Supported nodes: ParticleEmitterSubmission / MeshParticleEmitterSubmission.
    // Each node includes the authored emitter desc plus stable identity and
    // draw resources; these are values, never SceneData or GPU internals.
    virtual void SubmitParticles(const COM::ChainInNode* emitterChain) noexcept = 0;
    virtual void SubmitMeshParticles(const COM::ChainInNode* emitterChain) noexcept = 0;
    virtual void Clear() noexcept = 0;

    void AddLine(const FVec3& start, const FVec3& end, const FVec4& color) noexcept {
        AddLine(start, end, color, color);
    }
    void SubmitParticles(const ParticleEmitterSubmission& submission) noexcept {
        SubmitParticles(COM::InChain(submission));
    }
    void SubmitMeshParticles(const MeshParticleEmitterSubmission& submission) noexcept {
        SubmitMeshParticles(COM::InChain(submission));
    }
protected:
    ~IDebugDraw() = default;
};

static_assert(COM::AuditInterfaceABI<IDebugDraw>(), "IDebugDraw violates the COM ABI rules.");

} // namespace ZHLN
