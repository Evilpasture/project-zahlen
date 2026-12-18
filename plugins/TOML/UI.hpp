// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Include this (not TOML/TOML.hpp alone) to round-trip a GUI::UINode as a
// document. The tree itself is format-free -- UI/Tree.hpp knows
// nothing about TOML -- and the colours on NodeBox are JPH::Float4, so they
// need the same `[r, g, b, a]` bindings Scene.hpp already provides for
// scene files:
//
//     #include <UI/Tree.hpp>
//     #include <TOML/UI.hpp>
//
//     const auto tree = ReflectTOML::Parse<ZHLN::GUI::UINode>(text);
//     const auto text = ReflectTOML::Serialize(tree);
//
// Kind, Direction and Alignment come out as quoted enumerator names, children
// as [[children]] tables, and a missing key keeps the field default -- the
// same contract as a scene document.

#include <UI/Tree.hpp>
#include <TOML/Scene.hpp>
