// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <print>
#include "SceneDocument.hpp"
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Log.hpp>
#include <toml/SceneTOML.hpp>
#include <toml/TOML.hpp>
#include <fstream>
#include <iterator>
#include <string>

namespace ZHLN::Tools {
auto ReadSceneDocument(const std::filesystem::path& path) -> std::expected<Scene::Document, SceneDocumentError> {
    const auto ext = path.extension().string();
    if (ext == ".toml") {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return std::unexpected(SceneDocumentError::ReadFailed);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad())
            return std::unexpected(SceneDocumentError::ReadFailed);
        auto parsedDoc = ReflectTOML::ParseWithDiagnostics<Scene::Document>(text);
        if (!parsedDoc) {
            const auto& failure = parsedDoc.error();
            if (!failure.detail.empty()) {
                if (failure.line > 0) {
                    std::println(stderr, "[SceneDocument] '{}' line {}: {} ({})", path.string(), failure.line, failure.detail, failure.code);
                } else {
                    // Schema/type mismatch from ParseObject: no line, but
                    // the field path and reason are in detail.
                    std::println(stderr, "[SceneDocument] '{}': {} ({})", path.string(), failure.detail, failure.code);
                }
            }
            return std::unexpected(SceneDocumentError::ParseFailed);
        }
        return std::move(*parsedDoc);
    }

    return std::unexpected(SceneDocumentError::UnsupportedFormat);
}
auto LoadSceneDocument(
    IEngine&                     engine,
    IAssetImporters&             importers,
    const std::filesystem::path& path,
    Scene::InstantiateOptions    options,
    ResourceScope*               fallbackResources
) -> bool {
    const auto parsed = ReadSceneDocument(path);
    if (!parsed) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("document '{}': {}", path.string(), parsed.error());
        return false;
    }
    const auto assetLibrary = engine.Services() != nullptr
                                  ? engine.Services()->Query<IAssetLibrary>()
                                  : COM::Ref<IAssetLibrary> {};
    if (const auto valid = Scene::Validate(assetLibrary.Get(), *parsed); !valid) {
        ZHLN::Log<ZHLN::LogSeverity::Error>("document dependencies '{}': {}", path.string(), valid.error());
        return false;
    }
    engine.ClearScene();
    if (fallbackResources != nullptr) {
        fallbackResources->Reset();
    }
    auto instance = Scene::Instantiate(engine, *parsed, importers, options);
    if (!instance) {
        engine.ClearScene();
        ZHLN::Log<ZHLN::LogSeverity::Error>("instantiate '{}': {}", path.string(), instance.error());
        return false;
    }
    if (fallbackResources != nullptr) {
        *fallbackResources = std::move(instance->fallbackResources);
    }
    return true;
}
}
