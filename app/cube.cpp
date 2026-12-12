// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/App.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include <Zahlen/Render/RenderComponents.hpp>

namespace {

struct CubeLayer {
    ZHLN::ResourceScope resources {};
    ZHLN::Entity        cube {};

    void Start(ZHLN::IEngine& engine) {
        resources.Reset(*engine.Graphics());
        auto& graphics = *engine.Graphics();
        auto& entities = *engine.Entities();
        constexpr ZHLN::MaterialID material {0x435542455F4D4154ULL};
        if (!graphics.RegisterMaterial(material, ZHLN::MaterialConfig::Basic()).HasValue()) return;
        resources.Track(material);

        const auto geometry = ZHLN::GeometryPrimitives::MakeBox({1.0f, 1.0f, 1.0f});
        const auto uploaded = ZHLN::MeshUpload::Upload(
            graphics,
            ZHLN::MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces));
        if (!uploaded.HasValue()) return;
        resources.Track(uploaded.Value());

        cube = entities.Spawn(
            ZHLN::Components::NameComponent {.name = ZHLN::String64("Cube")},
            ZHLN::Components::TransformComponent {},
            ZHLN::Components::WorldTransformComponent {},
            ZHLN::Components::MeshComponent {.buffers = uploaded.Value(), .materialAsset = material},
            ZHLN::Components::PBRComponent {}
        );
    }

    void Stop(ZHLN::IEngine& engine) {
        if (cube.IsValid()) engine.Entities()->Despawn(cube);
        cube = {};
        resources.Reset();
    }
};

} // namespace

int main(int argc, char* argv[]) {
    return ZHLN::App() // This creates a scene with a single cube.
        .Title("Cube")
        .AddLayer(CubeLayer {})
        .Main(argc, argv);
}
