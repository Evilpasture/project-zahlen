// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EnvironmentSync.hpp"

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <array>
#include <numbers>
#include <string_view>
#include <vector>

namespace ZHLN::Assets {

namespace {

void ReconcileEnvironmentSun(
    COM::IEntities&                               entities,
    const COM::Option<EnvironmentSun>&            cookedSun
) noexcept {
    using EnvironmentSunTagComponent = Components::EnvironmentSunTagComponent;
    using LightComponent             = Components::LightComponent;
    using PendingDestroy             = Components::PendingDestroy;
    using SunTagComponent            = Components::SunTagComponent;

    const std::vector<Entity> ownedList = entities.EntitiesWith<EnvironmentSunTagComponent>();
    Entity owned {};
    for (const Entity candidate: ownedList) {
        if (entities.Get<PendingDestroy>(candidate) == nullptr) {
            owned = candidate;
            break;
        }
    }

    bool authoredSun = false;
    for (const Entity entity: entities.EntitiesWith<LightComponent>()) {
        const auto* light = entities.Get<LightComponent>(entity);
        if (entities.Get<EnvironmentSunTagComponent>(entity) == nullptr &&
            entities.Get<PendingDestroy>(entity) == nullptr &&
            light != nullptr && light->type == LightType::Sun) {
            authoredSun = true;
            break;
        }
    }
    if (!authoredSun) {
        for (const Entity entity: entities.EntitiesWith<SunTagComponent>()) {
            if (entities.Get<EnvironmentSunTagComponent>(entity) == nullptr &&
                entities.Get<PendingDestroy>(entity) == nullptr) {
                authoredSun = true;
                break;
            }
        }
    }

    if (authoredSun || !cookedSun.HasValue()) {
        for (const Entity entity: ownedList) {
            if (entities.Get<PendingDestroy>(entity) == nullptr) {
                entities.Despawn(entity);
            }
        }
        return;
    }

    const EnvironmentSun& sun    = cookedSun.Value();
    const auto&           dir    = sun.direction;
    const auto&           energy = sun.irradiance;
    const LightComponent  extracted {
        .type      = LightType::Sun,
        .color     = FVec3 {energy[0], energy[1], energy[2]} * std::numbers::pi_v<float>,
        .intensity = 1.0f,
        .direction = FVec3 {dir[0], dir[1], dir[2]}.Normalized(),
    };

    if (owned == Entity {}) {
        const Entity created = entities.CreateEntity();
        entities.Attach(created, EnvironmentSunTagComponent {});
        entities.Attach(created, extracted);
    } else if (auto* existingLight = entities.Get<LightComponent>(owned)) {
        *existingLight = extracted;
    } else {
        entities.Attach(owned, extracted);
    }

    // Remove any duplicate cooked-sun tag entities after a scene import/edit.
    for (const Entity entity: ownedList) {
        if (entity != owned && entities.Get<PendingDestroy>(entity) == nullptr) {
            entities.Despawn(entity);
        }
    }
}

} // namespace

auto SyncEnvironment(COM::IEngine& engine, const COM::IAssetLibrary& assets) noexcept -> COM::Result<void> {
    COM::IEntities*       entities = engine.Entities();
    COM::IGraphicsDevice* graphics = engine.Graphics();
    if (entities == nullptr || graphics == nullptr) {
        return COM::Error::SubsystemFailure;
    }

    const std::vector<Entity> envEntities = entities->EntitiesWith<Components::EnvironmentMapComponent>();
    const Components::EnvironmentMapComponent* env = nullptr;
    for (const Entity e: envEntities) {
        if (entities->Get<Components::PendingDestroy>(e) == nullptr) {
            env = entities->Get<Components::EnvironmentMapComponent>(e);
            break;
        }
    }

    if (env == nullptr || env->source.empty()) {
        ReconcileEnvironmentSun(*entities, {});
        return graphics->ClearEnvironmentRadiance();
    }

    const std::string_view key(env->source);
    const auto             cached = assets.GetEnvironmentImage(COM::StringView {key.data(), key.size()});
    if (!cached.HasValue()) {
        ReconcileEnvironmentSun(*entities, {});
        return COM::Error::AssetNotCached;
    }

    const auto& img = cached.Value();
    ReconcileEnvironmentSun(*entities, img.sun);

    const COM::Span<const std::array<float, 3>> sh =
        img.sun.HasValue() ? COM::Span<const std::array<float, 3>>(img.sun.Value().diffuseSH.data(), img.sun.Value().diffuseSH.size())
                           : COM::Span<const std::array<float, 3>> {};

    return graphics->SetEnvironmentRadiance(COM::InChain(COM::EnvironmentRadianceInfo {
        .rgba         = img.rgba,
        .lightingRgba = img.lightingRgba,
        .diffuseSH    = sh,
        .extent       = img.extent,
        .contentHash  = img.contentHash,
        .renderSkybox = env->renderSkybox != 0,
    }));
}

auto SyncEnvironment(COM::IEngine& engine) noexcept -> COM::Result<void> {
    COM::IServiceRegistry* services = engine.Services();
    if (services == nullptr) return COM::Success;
    const auto assets = services->Query<COM::IAssetLibrary>();
    if (!assets) return COM::Success;
    return SyncEnvironment(engine, *assets);
}

} // namespace ZHLN::Assets
