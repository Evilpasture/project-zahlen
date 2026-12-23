// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/Zahlen.hpp>

namespace {

struct CubeLayer {
    void Start(ZHLN::IEngine& engine) {
        ZHLN::SpawnBox(engine, {1.0f, 1.0f, 1.0f});
    }
};

} // namespace

int main() {
    return ZHLN::Main(
        std::move(ZHLN::App() // This creates a scene with a single cube.
            .Title("Cube")
            .AddLayer(CubeLayer {}))
    );
}
