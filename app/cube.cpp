// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/App.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>

int main(int argc, char* argv[]) {
    using namespace ZHLN;
    return App() // This creates a scene with a single cube.
        .Title("Cube")
        .OnStart([](COM::IEngine& e) { (void)e.Assets()->SpawnVisual(COM::BoxMeshDesc {.halfExtents = {1, 1, 1}}); })
        .Main(argc, argv);
}
