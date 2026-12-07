// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Toolkit/SceneSpawn/SceneSpawn.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>

namespace {

struct CubeLayer {
    ZHLN::SceneSpawner spawner {};

    void Start(ZHLN::IEngine& e) {
        spawner.Reset(e);
        spawner.Visual(ZHLN::PrimitiveRecipe::Box(ZHLN::FVec3 {1.0f, 1.0f, 1.0f}));
    }

    void Stop(ZHLN::IEngine&) {
        spawner.Reset();
    }
};

} // namespace

int main(int argc, char* argv[]) {
    return ZHLN::App() // This creates a scene with a single cube.
        .Title("Cube")
        .AddLayer(CubeLayer {})
        .Main(argc, argv);
}
