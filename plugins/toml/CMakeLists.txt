# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# plugins/toml -- the TOML half of zahlen_serialization.
#
# The target is created one directory up, in ../CMakeLists.txt; see
# ../json/CMakeLists.txt for why the two directories are one target. What lives
# here is this directory's translation unit.
#
#   TOML.hpp       reflection-driven TOML read and write
#   SceneTOML.hpp  Jolt vector bindings; what makes a core ZHLN::Scene::Document a
#                  document. The world editor's Ctrl+S path uses it directly
#                  (utils/editor/main.cpp); utils/scene/SceneDocument.cpp reads it.
#   UITOML.hpp     the same for GUI::UINode (app/exec/UIEditor.cpp, ZHLN_HAS_UI_TOML).
#
# No third-party dependency: the parser is charconv and a hand-rolled reader.
# UITOML.hpp reaches <UI/UITree.hpp>: the schema left core for extensions/UI. The
# header names GUI::UINode in its signatures, but UINode is a plain aggregate, so
# only the include root is needed -- this directory publishes extensions/ itself.
# The schema implementation (zahlen_ui_schema) is not linked into
# zahlen_serialization, and zahlen_ui is not needed to compile or link this.

set(ZHLN_TOML_SOURCES
    TOML.cpp
)

target_sources(zahlen_serialization PRIVATE ${ZHLN_TOML_SOURCES})
