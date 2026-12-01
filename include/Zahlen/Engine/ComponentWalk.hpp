// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// "Every component in the scene vocabulary", for the code that has to visit all
// of them: the registry's registration pass, COM's publication to hosts, and the
// scripting layer's binder table.
//
// Reflect::ForEachNestedType walks the nested types of one class, and the
// vocabulary is four structs by domain. This header is that seam, kept separate
// from Components.hpp so the ~113 translation units that include the components
// do not also pull in the reflection machinery. A component added to a domain
// header is picked up here with no edit at any call site.

#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Engine/Components.hpp>

namespace ZHLN {

template <typename F>
constexpr void ForEachComponent(F&& visit) {
    Reflect::ForEachNestedType<PhysicsComponents>(visit);
    Reflect::ForEachNestedType<RenderComponents>(visit);
    Reflect::ForEachNestedType<AudioComponents>(visit);
    Reflect::ForEachNestedType<EngineComponents>(visit);
}

} // namespace ZHLN
