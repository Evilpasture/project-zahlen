// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Terrain.hpp"
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
namespace ZHLN::Terrain {
namespace {
// The graphics device answers in COM::Error; this extension answers in its own
// Error. An upload or a registration that the device refused is the same thing
// here, and the reason is already in the log.
[[nodiscard]] auto MapComError(const COM::Error /*err*/) noexcept -> Error {
    return Error::UploadFailed;
}
} // namespace

struct System::Impl {
    struct Tile {
        Entity     entity;
        Geometry   geometry;
        CreateInfo info;
        AssetID    meshID;
        MaterialID materialID;
        MeshID     mesh {};
        uint64_t   deviceGeneration = 0;
    };
    COM::Ref<COM::IEngine> engine;
    std::vector<Tile>      tiles;
    void                   ReleaseMesh(Tile& tile) {
        if (engine && tile.mesh != MeshID {} && tile.deviceGeneration == engine->DeviceGeneration()) {
            auto& graphics = *engine->Graphics();
            graphics.UnregisterMesh(tile.meshID);
            graphics.DestroyMesh(tile.mesh);
        }
        tile.mesh = {};
    }
    auto Refresh(Tile& tile) -> std::expected<void, Error> {
        auto&          entities = *engine->Entities();
        auto&          graphics = *engine->Graphics();
        const uint64_t gen      = engine->DeviceGeneration();
        if (tile.deviceGeneration != gen) {
            tile.mesh = {};
        }
        if (tile.mesh == MeshID {}) {
            const auto& g     = tile.geometry;
            const auto  built = graphics.UploadMesh({.positions = g.positions, .tangentFrames = g.frames, .surfaces = g.surfaces}, tile.info.buildBLAS);
            if (!built.HasValue())
                return std::unexpected(MapComError(built.Error()));
            tile.mesh             = built.Value();
            tile.deviceGeneration = gen;
        }
        if (const auto reg = graphics.RegisterMesh(tile.meshID, tile.mesh); !reg.HasValue())
            return std::unexpected(MapComError(reg.Error()));
        const auto* config    = entities.Get<TileComponent>(tile.entity);
        const float roughness = config ? config->roughness : tile.info.roughness;
        const float metallic  = config ? config->metallic : tile.info.metallic;
        if (!std::isfinite(roughness) || roughness < 0 || roughness > 1 || !std::isfinite(metallic) || metallic < 0 || metallic > 1)
            return std::unexpected(Error::InvalidData);
        COM::MaterialConfig cfg = graphics.FindMaterial(tile.materialID).HasValue()
                                         ? graphics.FindMaterial(tile.materialID).Value()
                                         : COM::MaterialConfig::Basic();
        cfg.roughness = roughness;
        cfg.metallic  = metallic;
        if (const auto reg = graphics.RegisterMaterial(tile.materialID, cfg); !reg.HasValue())
            return std::unexpected(MapComError(reg.Error()));
        return {};
    }
};
System::System(): _impl(std::make_unique<Impl>()) {
}
System::~System() {
    Clear();
}
System::System(System&&) noexcept = default;
auto System::operator=(System&& other) noexcept -> System& {
    if (this != &other) {
        Clear();
        _impl = std::move(other._impl);
    }
    return *this;
}
void System::Start(COM::IEngine& engine) {
    if (!_impl)
        _impl = std::make_unique<Impl>();
    if (_impl->engine.Get() == &engine)
        return;
    Clear();
    _impl->engine = COM::Ref<COM::IEngine>(&engine);
}
auto System::Create(Geometry geometry, const CreateInfo& info) -> std::expected<Entity, Error> {
    if (!_impl || !_impl->engine)
        return std::unexpected(Error::NotStarted);
    const auto     n      = geometry.sampleCount;
    const uint64_t count  = n >= 2 ? uint64_t(n - 1) * (n - 1) * 6 : 0;
    const auto     finite = [](float v) { return std::isfinite(v); };
    if (n < 2 || n > 2048 || !finite(geometry.worldSize) || geometry.worldSize <= 0 || geometry.heights.size() != size_t(n) * n ||
        geometry.positions.size() != count || geometry.frames.size() != count || geometry.surfaces.size() != count ||
        !std::ranges::all_of(
            geometry.positions, [&](const auto& vertex) { return finite(vertex.position[0]) && finite(vertex.position[1]) && finite(vertex.position[2]); }
        ) ||
        !std::ranges::all_of(geometry.heights, finite) || !finite(info.position.x) || !finite(info.position.y) || !finite(info.position.z) ||
        !finite(info.roughness) || info.roughness < 0 || info.roughness > 1 || !finite(info.metallic) || info.metallic < 0 || info.metallic > 1)
        return std::unexpected(Error::InvalidData);
    auto&        engine   = *_impl->engine.Get();
    auto&        entities = *engine.Entities();
    const auto   world    = CreateTranslation(info.position);
    const Entity entity   = entities.Spawn(
        Components::NameComponent {.name = String64("HostTerrain")}, Components::TransformComponent {.position = info.position},
        Components::WorldTransformComponent {.world = world, .previous = world}, TileComponent {.roughness = info.roughness, .metallic = info.metallic}
    );
    if (entity == Entity {})
        return std::unexpected(Error::InvalidArgument);
    const auto identity = std::to_string(entity.index) + "_" + std::to_string(entity.generation);
    Impl::Tile tile {
        .entity     = entity,
        .geometry   = std::move(geometry),
        .info       = info,
        .meshID     = HashAssetID("host_terrain_mesh_" + identity),
        .materialID = HashMaterialID("host_terrain_mat_" + identity)
    };
    const auto fail = [&](Error error) -> std::expected<Entity, Error> {
        _impl->ReleaseMesh(tile);
        engine.Graphics()->UnregisterMaterial(tile.materialID);
        entities.Despawn(entity);
        return std::unexpected(error);
    };
    if (auto refreshed = _impl->Refresh(tile); !refreshed)
        return fail(refreshed.error());
    if (!entities.Attach(
            entity, Components::MeshComponent {.meshAsset = tile.meshID, .materialAsset = tile.materialID, .cullRadius = tile.geometry.worldSize * 1.5f}
        ))
        return fail(Error::InvalidArgument);
    if (info.createPhysics) {
        const auto body = engine.Simulation()->CreateStaticBody(
            Physics::HeightField {.heights = tile.geometry.heights, .sampleCount = n, .worldSize = tile.geometry.worldSize},
            Physics::Pose {.position = info.position.Cast<double>()}
        );
        if (!body.HasValue())
            return fail(MapComError(body.Error()));
        if (!entities.Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()})) {
            engine.Simulation()->DestroyBody(body.Value());
            return fail(Error::InvalidArgument);
        }
    }
    _impl->tiles.push_back(std::move(tile));
    return entity;
}
auto System::BeforeRender(COM::IEngine& engine, float) -> std::expected<void, Error> {
    if (!_impl || _impl->engine.Get() != &engine)
        return std::unexpected(Error::NotStarted);
    auto& entities = *engine.Entities();
    auto& graphics = *engine.Graphics();
    std::erase_if(_impl->tiles, [&](auto& tile) {
        if (entities.IsAlive(tile.entity) && !entities.Get<Components::PendingDestroy>(tile.entity))
            return false;
        _impl->ReleaseMesh(tile);
        graphics.UnregisterMaterial(tile.materialID);
        return true;
    });
    for (auto& tile: _impl->tiles)
        if (auto refreshed = _impl->Refresh(tile); !refreshed)
            return refreshed;
    return {};
}
auto System::SampleHeightAt(float x, float z) const noexcept -> float {
    if (!_impl || !_impl->engine || !std::isfinite(x) || !std::isfinite(z))
        return 0;
    auto& entities = *_impl->engine->Entities();
    for (const auto& tile: _impl->tiles) {
        if (!entities.IsAlive(tile.entity) || entities.Get<Components::PendingDestroy>(tile.entity))
            continue;
        const auto* transform = entities.Get<Components::TransformComponent>(tile.entity);
        const auto  pos       = transform ? transform->position : tile.info.position;
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            continue;
        const auto& g  = tile.geometry;
        const float lx = x - pos.x, lz = z - pos.z, half = g.worldSize * 0.5f;
        if (lx < -half || lx > half || lz < -half || lz > half)
            continue;
        const float nx = (lx + half) / g.worldSize * float(g.sampleCount - 1), nz = (lz + half) / g.worldSize * float(g.sampleCount - 1);
        const auto  x0 = std::min(static_cast<uint32_t>(nx), g.sampleCount - 1), z0 = std::min(static_cast<uint32_t>(nz), g.sampleCount - 1);
        const auto  x1 = std::min(x0 + 1, g.sampleCount - 1), z1 = std::min(z0 + 1, g.sampleCount - 1);
        const float tx = nx - float(x0), tz = nz - float(z0);
        const auto  h = [&](uint32_t a, uint32_t b) { return g.heights[a + b * g.sampleCount]; };
        return pos.y + std::lerp(std::lerp(h(x0, z0), h(x1, z0), tx), std::lerp(h(x0, z1), h(x1, z1), tx), tz);
    }
    return 0;
}
auto System::Size() const noexcept -> size_t {
    return _impl ? _impl->tiles.size() : 0;
}
void System::Remove(Entity entity) {
    if (!_impl || !_impl->engine)
        return;
    auto& entities = *_impl->engine->Entities();
    auto& graphics = *_impl->engine->Graphics();
    std::erase_if(_impl->tiles, [&](auto& tile) {
        if (tile.entity != entity)
            return false;
        _impl->ReleaseMesh(tile);
        graphics.UnregisterMaterial(tile.materialID);
        entities.Despawn(entity);
        return true;
    });
}
void System::Clear() {
    if (!_impl)
        return;
    if (_impl->engine) {
        auto& entities = *_impl->engine->Entities();
        auto& graphics = *_impl->engine->Graphics();
        for (auto& tile: _impl->tiles) {
            _impl->ReleaseMesh(tile);
            graphics.UnregisterMaterial(tile.materialID);
            entities.Despawn(tile.entity);
        }
    }
    _impl->tiles.clear();
    _impl->engine = {};
}
void System::Stop(COM::IEngine&) {
    Clear();
}
} // namespace ZHLN::Terrain
