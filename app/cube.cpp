// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Graphics/ResourceScope.hpp>
#include <SceneSpawn/SceneSpawn.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>

namespace {

struct CubeLayer {
    ZHLN::ResourceScope fallbackScope {};

    void Start(ZHLN::COM::IEngine& e) {
        fallbackScope.Reset(e);
        (void)ZHLN::SceneSpawn::Visual(
            ZHLN::SceneSpawn::CtxOf(e), fallbackScope,
            ZHLN::COM::PrimitiveRecipe::Box(ZHLN::FVec3 {1.0f, 1.0f, 1.0f}),
            ZHLN::SceneSpawn::MeshOptions {}, ZHLN::COM::MaterialConfig::Basic()
        );
    }

    void Stop(ZHLN::COM::IEngine&) {
        fallbackScope.Reset();
    }
};

} // namespace

int main(int argc, char* argv[]) {
    return ZHLN::App() // This creates a scene with a single cube.
        .Title("Cube")
        .AddLayer(CubeLayer {})
        .Main(argc, argv);
}
