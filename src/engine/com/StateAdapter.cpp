// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <physics/Physics.hpp>
#include <render/RenderContext.hpp>

namespace ZHLN::COM {

// ----------------------------------------------------------------- IState
ZHLN::CullingStats Engine::CullingStats() const noexcept {
    return m_engine->CullingStatsSnapshot();
}

void Engine::ResetCullingStats() noexcept {
    m_engine->ResetCullingStats();
}

void Engine::SetCullingEnabled(bool enabled) noexcept {
    m_engine->SetCullingEnabled(enabled);
}

void Engine::SetFreezeFrustum(bool freeze) noexcept {
    m_engine->SetFreezeFrustum(freeze);
}

int Engine::PhysicsDrawMode() const noexcept {
    return m_engine->PhysicsDrawMode();
}

void Engine::SetPhysicsDrawMode(int mode) noexcept {
    m_engine->SetPhysicsDrawMode(mode);
}

} // namespace ZHLN::COM
