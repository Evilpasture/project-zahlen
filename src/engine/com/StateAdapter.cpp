// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <physics/Physics.hpp>
#include <render/RenderContext.hpp>

namespace ZHLN::COM {

// ----------------------------------------------------------------- IState
ZHLN::CullingStats EngineCOM::CullingStats() const noexcept {
    return m_engine->CullingStatsSnapshot();
}

void EngineCOM::ResetCullingStats() noexcept {
    m_engine->ResetCullingStats();
}

void EngineCOM::SetCullingEnabled(bool enabled) noexcept {
    m_engine->SetCullingEnabled(enabled);
}

void EngineCOM::SetFreezeFrustum(bool freeze) noexcept {
    m_engine->SetFreezeFrustum(freeze);
}

int EngineCOM::PhysicsDrawMode() const noexcept {
    return m_engine->PhysicsDrawMode();
}

void EngineCOM::SetPhysicsDrawMode(int mode) noexcept {
    m_engine->SetPhysicsDrawMode(mode);
}

} // namespace ZHLN::COM
