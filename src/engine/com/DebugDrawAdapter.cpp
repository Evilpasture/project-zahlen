// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <render/SceneData.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace ZHLN::COM {

// ------------------------------------------------------------- IDebugDraw
void EngineCOM::AddLine(const FVec3& start, const FVec3& end, const FVec4& colorStart, const FVec4& colorEnd) noexcept {
    m_engine->Scene().AddLine(start, end, colorStart, colorEnd);
}

void EngineCOM::AddBillboards(TextureID texture, Span<const BillboardQuad> quads, bool additive) noexcept {
    if (quads.size != 0 && quads.data == nullptr) {
        if (m_errors) {
            m_errors->RecordDetail(
                Error::NullArgument,
                WireLogSource {.function = StringView("IDebugDraw::AddBillboards"), .channel = StringView("Engine.DebugDraw")},
                StringView("AddBillboards received null quad pointer with non-zero count")
            );
        }
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddBillboards skipped null quad span.");
        }
        return;
    }
    if (quads.size != 0) m_engine->Scene().AddBillboards(texture, std::span<const BillboardQuad>(quads), additive);
}

void EngineCOM::AddDebugTriangles(Span<const VertexPosition> positions,
 Span<const VertexSurface> surfaces) noexcept {
    if ((positions.size != 0 && positions.data == nullptr) ||
        (surfaces.size != 0 && surfaces.data == nullptr)) {
        if (m_errors) {
            m_errors->RecordDetail(
                Error::NullArgument,
                WireLogSource {.function = StringView("IDebugDraw::AddDebugTriangles"), .channel = StringView("Engine.DebugDraw")},
                StringView("AddDebugTriangles received null vertex span")
            );
        }
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped null vertex span.");
        }
        return;
    }
    if (positions.size != surfaces.size || positions.size % 3 != 0) {
        if (m_errors) {
            m_errors->RecordDetail(
                Error::InvalidArgument,
                WireLogSource {.function = StringView("IDebugDraw::AddDebugTriangles"), .channel = StringView("Engine.DebugDraw")},
                StringView("AddDebugTriangles received mismatched or non-triangle vertex count")
            );
        }
        if constexpr (isDev) {
            LogTo<LogSeverity::Warning>(
                m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped invalid vertex counts ({}, {}).", positions.size, surfaces.size
            );
        }
        return;
    }
    if (positions.size != 0) m_engine->Scene().AddDebugTriangles(std::span<const VertexPosition>(positions),
                                                                 std::span<const VertexSurface>(surfaces));
}

void EngineCOM::SubmitParticles(const ChainInNode* chain) noexcept {
    if (chain == nullptr) {
        if (m_errors) {
            m_errors->RecordDetail(
                Error::NullArgument,
                WireLogSource {.function = StringView("IDebugDraw::SubmitParticles"), .channel = StringView("Engine.DebugDraw")},
                StringView("SubmitParticles received null chain")
            );
        }
        return;
    }
    std::optional<ParticleEmitterSubmission> submission;
    const auto valid = DispatchInChain<ParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
        submission = value;
        return Success;
    });
    if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
        if (m_errors) {
            m_errors->RecordDetail(
                !valid.HasValue() ? ErrorCode(valid.Error()) : ErrorCode(Error::InvalidArgument),
                WireLogSource {.function = StringView("IDebugDraw::SubmitParticles"), .channel = StringView("Engine.DebugDraw")},
                StringView("SubmitParticles skipped invalid emitter submission")
            );
        }
        return;
    }
    m_engine->Scene().particleEmitters.push_back(*submission);
}

void EngineCOM::SubmitMeshParticles(const ChainInNode* chain) noexcept {
    if (chain == nullptr) {
        if (m_errors) {
            m_errors->RecordDetail(
                Error::NullArgument,
                WireLogSource {.function = StringView("IDebugDraw::SubmitMeshParticles"), .channel = StringView("Engine.DebugDraw")},
                StringView("SubmitMeshParticles received null chain")
            );
        }
        return;
    }
    std::optional<MeshParticleEmitterSubmission> submission;
    const auto valid = DispatchInChain<MeshParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
        submission = value;
        return Success;
    });
    if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
        if (m_errors) {
            m_errors->RecordDetail(
                !valid.HasValue() ? ErrorCode(valid.Error()) : ErrorCode(Error::InvalidArgument),
                WireLogSource {.function = StringView("IDebugDraw::SubmitMeshParticles"), .channel = StringView("Engine.DebugDraw")},
                StringView("SubmitMeshParticles skipped invalid emitter submission")
            );
        }
        return;
    }
    m_engine->Scene().meshParticleEmitters.push_back(*submission);
}

void EngineCOM::Clear() noexcept { m_engine->Scene().Clear(); }

} // namespace ZHLN::COM
