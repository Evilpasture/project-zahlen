// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/App.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/Engine/SceneSpawn.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>

int main(int argc, char* argv[]) {
    using namespace ZHLN;
    return App() // This creates a scene with a single cube.
        .Title("Cube")
        .OnStart([](COM::IEngine& e) {
            // One cube: generated on the CPU, uploaded as streams, composed here.
            const auto cube = GeometryPrimitives::MakeBox(FVec3 {1.0f, 1.0f, 1.0f});
            SceneSpawn::Visual(
                SceneSpawn::CtxOf(e), cube,
                SceneSpawn::MeshOptions {}, COM::MaterialConfig::Basic()
            );
        })
        .Main(argc, argv);
}
