// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Scene/Scene.hpp>
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>
#include <filesystem>
namespace ZHLN::Tools {
// This tool raises these, so this tool names them. The signature used to answer
// in whatever carrier held every code in the tree; the plugin's SceneError has
// no enumerator for "the file would not open" and inventing one there would put
// a host-side failure in the scene plugin's vocabulary.
enum class SceneDocumentError : uint8_t {
    ReadFailed ZHLN_ANNOTATION(ZHLN::Description<"the scene document could not be opened or read"> {}) = 1,
    UnsupportedFormat ZHLN_ANNOTATION(ZHLN::Description<"the document's extension is not a format this tool reads (only .toml)"> {}),
    ParseFailed ZHLN_ANNOTATION(ZHLN::Description<"the document was read but a line or field was rejected; the reason was printed"> {}),
};
// Pure parsing: no engine, scene clear, imports or GPU allocation. Hosts can
// prepare every prefab source through their chosen format capability first.
[[nodiscard]] auto ReadSceneDocument(const std::filesystem::path&) -> std::expected<Scene::Document, SceneDocumentError>;
// Explicit replacement convenience. Assets must already be host-prepared, and
// `importers` is the host registry that prepares them: a prefab the document
// names is loaded through it, never through the engine. Hosts running without
// ISceneResourceCache should pass `fallbackResources` to keep owned fallback
// GPU handles alive for the scene's lifetime.
[[nodiscard]] auto LoadSceneDocument(
    IEngine&, IAssetImporters&, const std::filesystem::path&, Scene::InstantiateOptions options = {},
    ResourceScope* fallbackResources = nullptr
) -> bool;
}
