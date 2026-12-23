// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/MaterialFamilyTag.hpp"
#include "Render/Passes/Forward/Forward.hpp"
#include "Render/Passes/GBuffer/Base.hpp"
#include "Render/SceneHeapLayout.hpp"
#include "Vulkan/Header.hpp"
#include "Vulkan/Pipeline/Graphics.hpp"
#include <ShaderBindings.hpp>
#include <concepts>
#include <cstddef>
#include <tuple>
#include <utility>

// What a family is built from: the pass contract its pipelines have to satisfy,
// and the two shader module sets that draw it -- the vertex-stage set, and the
// task/mesh-stage fallback.
//
// The direction is family -> everything else, not contract -> family. A call site
// names the family once, so a forward contract can no longer be handed the
// deferred shaders by a typo, and no two families can end up sharing one slot in
// the registry's variant table: the slot is derived from the same tag that names
// the contract and the modules. The pairing exists in exactly one place, here,
// instead of once per call site.
namespace ZHLN::Renderer {

template <MaterialFamilyTag Family>
struct MaterialFamilyPipelines;

// The compact deferred path: one opaque surface, no blend variants.
template <>
struct MaterialFamilyPipelines<MaterialFamilies::Deferred> {
    using pass_contract = Passes::GBufferBase;
    using vertex        = Vk::GraphicsShaderModules<Shaders::Modules::BasicVS, Shaders::Modules::BasicPS>;
    using mesh          = Vk::GraphicsShaderModules<Shaders::Modules::BasicTask, Shaders::Modules::BasicMesh, Shaders::Modules::BasicPS>;
    static constexpr uint32_t scene_set = kSceneHeapSet0;
};

// The forward path owns the translucent, clearcoat, sheen, anisotropy and
// transmission materials, so it is the family with blend variants.
template <>
struct MaterialFamilyPipelines<MaterialFamilies::Forward> {
    using pass_contract = Passes::Forward;
    using vertex        = Vk::GraphicsShaderModules<Shaders::Modules::BasicVSForward, Shaders::Modules::ForwardPS>;
    using mesh          = Vk::GraphicsShaderModules<Shaders::Modules::BasicTask, Shaders::Modules::BasicMeshForward, Shaders::Modules::ForwardPS>;
    static constexpr uint32_t scene_set = kSceneHeapSet0;
};

template <typename T>
concept MaterialFamilyBinding =
    requires {
        typename T::pass_contract;
        typename T::vertex;
        typename T::mesh;
        { T::scene_set } -> std::convertible_to<uint32_t>;
    } && Vk::GraphicsPassContract<typename T::pass_contract> && Vk::GraphicsShaderModule<typename T::vertex> &&
    Vk::GraphicsShaderModule<typename T::mesh>;

namespace MaterialFamilies {

// The two static_asserts CreateMaterial used to repeat at every call site, asked
// once per family in the list: the primary set is vertex stages and the fallback
// is task/mesh stages, or the mesh variant would be built from the wrong one.
template <typename Family>
[[nodiscard]] consteval auto BindsVertexAndMesh() noexcept -> bool {
    using Binding = MaterialFamilyPipelines<Family>;
    return MaterialFamilyBinding<Binding> && !Binding::vertex::is_mesh_pipeline && Binding::mesh::is_mesh_pipeline;
}

[[nodiscard]] consteval auto EveryFamilyBindsVertexAndMesh() noexcept -> bool {
    return []<size_t... I>(std::index_sequence<I...>) consteval {
        return (BindsVertexAndMesh<std::tuple_element_t<I, List>>() && ...);
    }(std::make_index_sequence<std::tuple_size_v<List>> {});
}

static_assert(
    EveryFamilyBindsVertexAndMesh(),
    "every material family binds a pass contract and two shader sets: vertex stages first, task/mesh stages as the fallback"
);

template <typename Family>
[[nodiscard]] consteval auto SceneSetMatches() noexcept -> bool {
    using Binding = MaterialFamilyPipelines<Family>;
    return SceneGraphicsModuleMatches<Binding::scene_set, typename Binding::vertex>() &&
           SceneGraphicsModuleMatches<Binding::scene_set, typename Binding::mesh>();
}

[[nodiscard]] consteval auto EveryFamilyMatchesSceneSet() noexcept -> bool {
    return []<size_t... I>(std::index_sequence<I...>) consteval {
        return (SceneSetMatches<std::tuple_element_t<I, List>>() && ...);
    }(std::make_index_sequence<std::tuple_size_v<List>> {});
}

static_assert(
    EveryFamilyMatchesSceneSet(),
    "every material family's vertex and mesh shaders must bind GlobalSceneRegistry at the family's declared scene_set with matching binding indices"
);

} // namespace MaterialFamilies

} // namespace ZHLN::Renderer
