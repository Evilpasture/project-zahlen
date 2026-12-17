// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/App.hpp>
#include <App/Spawn.hpp>

namespace {

struct CubeLayer {
    void Start(ZHLN::IEngine& engine) {
        ZHLN::SpawnBox(engine, {1.0f, 1.0f, 1.0f});
    }
};

} // namespace

int main(int argc, char* argv[]) {
    return ZHLN::App() // This creates a scene with a single cube.
        .Title("Cube")
        .AddLayer(CubeLayer {})
        .Main(argc, argv);
}
