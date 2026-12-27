// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginSearchDirs.hpp"
#include <App/App.hpp>
#include <App/PluginManifestRegistry.hpp>
#include <SharedLibrary/SharedLibrary.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN {

namespace {

[[nodiscard]] auto PluginDiscoveryDirs() -> std::vector<std::filesystem::path> {
    // PluginManifestRegistry::Discover gives later directories higher priority
    // on duplicate plugin names, whereas OpenPlugin searches earlier dirs
    // first. Reverse DefaultPluginSearchDirs() and append ZHLN_PLUGIN_PATH
    // (also reversed) so manifest precedence matches library loading.
    auto dirs = DefaultPluginSearchDirs();
    std::ranges::reverse(dirs);
    if (const char* const rawEnv = std::getenv("ZHLN_PLUGIN_PATH"); rawEnv != nullptr && *rawEnv != '\0') {
        auto envDirs = SharedLibrary::SplitSearchPath(rawEnv);
        std::ranges::reverse(envDirs);
        for (auto& dir: envDirs) {
            dirs.push_back(std::move(dir));
        }
    }
    return dirs;
}

// A registry issue's runtime half: the path it happened at and whatever text the
// registry wrote (a cycle, an unparsable key). The code is the cause and stays
// typed; these two are data and are joined here because neither can be an
// annotation.
[[nodiscard]] auto RegistryIssueSubject(const Plugin::RegistryIssue& issue) -> std::string {
    if (issue.path.empty()) {
        return issue.detail;
    }
    if (issue.detail.empty()) {
        return issue.path.string();
    }
    return std::format("{}: {}", issue.detail, issue.path.string());
}

} // namespace

void App::AppendChainNodes(PluginRequest& request, const COM::ChainInNode* config) {
    size_t depth = 0;
    for (const COM::ChainInNode* node = config; node != nullptr; node = node->pNext) {
        if (++depth > COM::TemplatedDetail::kMaxChainDepth) {
            request.invalidChain = true;
            request.chain.clear();
            break;
        }
        StoredChainNode stored {
            .sType      = node->sType,
            .layoutHash = node->layoutHash,
            .size       = node->size,
            .hasPayload = node->data != nullptr,
        };
        if (node->data != nullptr && node->size > 0) {
            stored.payload.resize(node->size);
            std::memcpy(stored.payload.data(), node->data, node->size);
        }
        request.chain.push_back(std::move(stored));
    }
}

auto App::CapturePluginRequest(std::string_view spec, bool required, const COM::ChainInNode* config) -> PluginRequest {
    PluginRequest req {
        .spec     = std::string(spec),
        .required = required,
    };
    AppendChainNodes(req, config);
    return req;
}

// Kept in its own translation unit alongside ResolveNamedPlugins so hosts that
// call neither LoadPlugin() nor CLI argument overloads never link the plugin
// manifest registry, parser, or dependency graph out of libzahlen_application.
void App::LoadPluginImpl(std::string_view spec, const COM::ChainInNode* config, bool required) {
    LoadPluginRequestImpl(CapturePluginRequest(spec, required, config));
}

void App::LoadPluginRequestImpl(PluginRequest req) {
    const std::string spec = req.spec;
    for (auto& existing: _entries) {
        if (existing.isPlugin && existing.plugin.spec == spec) {
            existing.plugin = std::move(req);
            _resolvePlugins = &ResolveNamedPlugins;
            return;
        }
    }
    _entries.push_back(
        LayerEntry {
            .plugin   = std::move(req),
            .isPlugin = true,
        }
    );
    _resolvePlugins = &ResolveNamedPlugins;
}

auto App::ResolveNamedPlugins(std::span<const std::string> names) -> std::expected<PluginResolution, AppFailure> {
    using ZHLN::Plugin::DiscoveredPlugin;
    using ZHLN::Plugin::PluginManifestRegistry;

    PluginManifestRegistry registry;
    const auto             discovered = registry.Discover(PluginDiscoveryDirs());
    if (!discovered) {
        return std::unexpected(AppFailure(
            AppError::PluginLoadFailed, ErrorSummary::Of(discovered.error().code), RegistryIssueSubject(discovered.error())
        ));
    }
    const std::vector<DiscoveredPlugin>& discoveredPlugins = *discovered;

    // A manifest-less or otherwise unknown name is not routed through the
    // registry: it loads directly by spec so a missing plugin still reports
    // PluginNotFound.
    auto isKnown = [&](std::string_view name) -> bool {
        for (const auto& plugin: discoveredPlugins) {
            if (plugin.name == name) {
                return true;
            }
        }
        return false;
    };

    PluginResolution         resolution;
    std::vector<std::string> knownNames;
    knownNames.reserve(names.size());
    for (const auto& name: names) {
        if (isKnown(name)) {
            knownNames.push_back(name);
        }
    }
    resolution.knownNames = knownNames;

    // Resolve the registry-managed names into dependency order. A requested
    // name pulls in its required dependencies automatically; a dependency
    // cycle is a startup error.
    if (!knownNames.empty()) {
        auto resolved = registry.ResolveOrder(discoveredPlugins, std::move(knownNames));
        if (!resolved) {
            return std::unexpected(AppFailure(
                AppError::PluginLoadFailed, ErrorSummary::Of(resolved.error().code), RegistryIssueSubject(resolved.error())
            ));
        }

        // Manifest path per library stem, for hot-reload change detection.
        std::unordered_map<std::string, std::filesystem::path> manifestPathByStem;
        for (const auto& plugin: discoveredPlugins) {
            if (plugin.hasManifest && !plugin.manifestPath.empty()) {
                manifestPathByStem.emplace(plugin.libraryStem, plugin.manifestPath);
            }
        }

        resolution.loadOrder.reserve(resolved->size());
        for (auto& entry: *resolved) {
            std::filesystem::path manifestPath;
            if (auto it = manifestPathByStem.find(entry.libraryStem); it != manifestPathByStem.end()) {
                manifestPath = it->second;
            }
            resolution.loadOrder.push_back(ResolvedPlugin {
                .name         = std::move(entry.name),
                .libraryStem  = std::move(entry.libraryStem),
                .manifestPath = std::move(manifestPath),
                .before       = std::move(entry.before),
                .hotReload    = entry.hotReload,
            });
        }
    }

    return resolution;
}

} // namespace ZHLN
