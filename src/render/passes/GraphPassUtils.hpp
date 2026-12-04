// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "render/RenderConstants.hpp"
#include "vulkan/graph/RenderPassDecl.hpp"
#include <Zahlen/Core/Reflection/Enums.hpp>

namespace ZHLN::Renderer::Passes::TemplatedDetail {

// Concatenates Vk::TypeList usage lists so templated pass wrappers can assemble
// conditional resource packs into one flat Vk::RenderPass base.
template <typename... Lists>
struct Concat;
template <>
struct Concat<> {
    using type = Vk::TypeList<>;
};
template <typename... Usages>
struct Concat<Vk::TypeList<Usages...>> {
    using type = Vk::TypeList<Usages...>;
};
template <typename... A, typename... B, typename... Rest>
struct Concat<Vk::TypeList<A...>, Vk::TypeList<B...>, Rest...> {
    using type = typename Concat<Vk::TypeList<A..., B...>, Rest...>::type;
};

// Vk::RenderPass<Name, Usages...> given the usages already collected in a
// TypeList, so a template can assemble its pack from conditional pieces and
// still inherit the one base the frame graph recognises.
template <Vk::ResourceName Name, typename UsageList>
struct RenderPassOf;
template <Vk::ResourceName Name, typename... Usages>
struct RenderPassOf<Name, Vk::TypeList<Usages...>>: Vk::RenderPass<Name, Usages...> {
};

// CompileTimeFrameGraph::WriteScopeStart times a pass by looking its name up
// with Reflect::StringToEnum<Stage>; a name the enum does not carry runs with
// no query and no row, silently. Every templated pass asserts its name here so
// a renamed instantiation fails to compile instead of disappearing from the
// profiler. Reflection is a hard requirement, so ReflectionAvailable is always
// true here and the name must resolve.
template <Vk::ResourceName Name>
inline constexpr bool kNameProfilesAsStage = Reflect::StringToEnum<Stage>(Name.string_view()).has_value();

} // namespace ZHLN::Renderer::Passes::TemplatedDetail
