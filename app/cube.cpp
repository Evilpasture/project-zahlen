// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/App.hpp>
#include <App/Spawn.hpp>

namespace {

struct CubeLayer {
    ZHLN::ResourceScope resources {};
    ZHLN::Entity        cube {};

    void Start(ZHLN::IEngine& engine) {
        resources.Reset(*engine.Graphics());
        cube = ZHLN::SpawnBox(engine, resources, {1.0f, 1.0f, 1.0f});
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
