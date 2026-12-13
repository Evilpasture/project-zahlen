// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/App.hpp>
#include <App/Spawn.hpp>

namespace {

struct CubeLayer {
    // RAII-owned: the guard despawns the cube when the layer dies, so
    // there is no Stop() and no validity check to write.
    ZHLN::ScopedEntity cube;

    void Start(ZHLN::IEngine& engine) {
        cube = ZHLN::SpawnBoxScoped(engine, {1.0f, 1.0f, 1.0f});
    }
};

} // namespace

int main(int argc, char* argv[]) {
    return ZHLN::App() // This creates a scene with a single cube.
        .Title("Cube")
        .AddLayer(CubeLayer {})
        .Main(argc, argv);
}
