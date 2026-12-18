// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Animation/Context.hpp>
#include <Animation/Components.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/ECS/Entity.hpp>

namespace ZHLN {
struct IEngine;
struct IEntities;
struct IAssetLibrary;
struct IGraphicsDevice;
struct ISimulation;
} // namespace ZHLN

namespace ZHLN::Animation {

ZHLN_STATIC_API void Sync(IEntities& entities, Context& anim);

ZHLN_STATIC_API void PublishResults(
    IEntities&         entities,
    const Context& anim,
    bool (*skipRigidNodes)(const IEntities&, Entity) = nullptr);

ZHLN_STATIC_API void Step(
    IEntities&           entities,
    Context&         anim,
    float                     dt,
    const IAssetLibrary* assets     = nullptr,
    IGraphicsDevice*     graphics   = nullptr,
    ISimulation*         simulation = nullptr,
    PoseUploadCallback        sink       = {});

ZHLN_STATIC_API void Step(IEngine& engine, Context& anim, float dt);

struct Layer {
    Context context;

    void Tick(IEngine& engine, float dt) {
        Step(engine, context, dt);
    }

    void Stop(IEngine&) noexcept {
        context.Clear();
        context.InvalidateRigs();
    }
};

} // namespace ZHLN::Animation
