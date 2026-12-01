// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/GLTFFixture.hpp"
#include "helpers/TestScene.hpp"
#include <Discord/IPresenceClient.hpp>
#include <FreeCam/FreeCam.hpp>
#include <HTTP/IHttpClient.hpp>
#include <Image/Image.hpp>
#include <SVG/ISvgRasterizer.hpp>
#include <Screenshot/Screenshot.hpp>
#include <Terrain/ITerrainLayer.hpp>
#include <VFX/IVfxLayer.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <lua/Plugin.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/FileSystem/Paths.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/PluginManifest.hpp>
#include <Zahlen/PluginManifestGraph.hpp>
#include <Zahlen/PluginManifestRegistry.hpp>
#include <Zahlen/Core/ErrorDescribe.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::Test {

namespace {

[[nodiscard]] auto RunAppCli(const App& app, std::initializer_list<std::string_view> tokens) -> AppRunResult {
    std::vector<std::string> storage;
    storage.reserve(tokens.size() + 1);
    storage.emplace_back("test-plugin");
    for (const auto token: tokens) {
        storage.emplace_back(token);
    }
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (auto& s: storage) {
        argv.push_back(s.data());
    }
    return app.Run(std::span<char* const>(argv));
}

[[nodiscard]] auto BaseHeadlessApp(std::string_view title) -> App {
    return App().Title(title).Resolution(64, 48).Headless(true).Validation(false).VSync(false).MeshShading(false).LogLevel(LogLevel::Quiet);
}

} // namespace

struct UnrecognizedPluginExtension {
    uint32_t magic = 0xDEADBEEFu;
};

void test_plugin_missing_optional_malformed_and_chain_rejection() {
    // Missing required plugin fails before engine creation.
    bool       started = false;
    const auto missing = BaseHeadlessApp("MissingPlugin").LoadPlugin("definitely_nonexistent_plugin_xyz").OnStart([&](COM::IEngine&) { started = true; }).Run();
    ExpectFalse(missing.has_value());
    if (!missing)
        ExpectTrue(missing.error() == AppError::PluginNotFound);
    ExpectFalse(started);

    // CLI --plugin validation: missing value and missing plugin both fail; --help skips plugin open.
    const auto missingVal = RunAppCli(BaseHeadlessApp("CliPluginNoVal"), {"--plugin"});
    ExpectFalse(missingVal.has_value());
    if (!missingVal)
        ExpectTrue(missingVal.error() == CommandLineError::MissingValue);

    const auto helpSkip =
        RunAppCli(BaseHeadlessApp("CliPluginHelp").LoadPlugin("definitely_nonexistent_plugin_xyz"), {"--plugin", "also_missing_xyz", "--help"});
    ExpectTrue(helpSkip.has_value() && *helpSkip == AppExitReason::CliHelpRequested);

    // Optional LoadPlugin (required = false) silently skips a missing shared library and runs normally.
    uint64_t   optionalFrames = 0;
    const auto optionalOk     = BaseHeadlessApp("OptionalMissingPlugin")
                                    .MaxFrames(1)
                                    .LoadPlugin("definitely_nonexistent_plugin_xyz", nullptr, false)
                                    .LoadPlugin((std::filesystem::temp_directory_path() / "zhln_absent_plugin_xyz.so").string(), nullptr, false)
                                    .AfterTick([&](COM::IEngine& e) { optionalFrames = e.CurrentFrame(); })
                                    .Run();
    ExpectTrue(optionalOk.has_value());
    ExpectEq(optionalFrames, uint64_t {1});

    // Existing invalid file fails even when optional (broken plugin is never silently ignored).
    TempDir    tmp;
    const auto bogusSo = tmp.Path() / SharedLibrary::FormatFileNames("zahlen_plugin_bogus").front();
    {
        std::ofstream out(bogusSo, std::ios::binary);
        out << "not a valid shared library";
    }
    const auto corruptRes = BaseHeadlessApp("CorruptPlugin").LoadPlugin(bogusSo.string(), nullptr, false).Run();
    ExpectFalse(corruptRes.has_value());
    if (!corruptRes)
        ExpectTrue(corruptRes.error() == AppError::PluginLoadFailed);

    // Unrecognized InChain extension rejected cleanly by plugin factory.
    const auto unknownExt = BaseHeadlessApp("UnknownChain").LoadPlugin("freecam", COM::InChain(UnrecognizedPluginExtension {})).Run();
    ExpectFalse(unknownExt.has_value());
    if (!unknownExt)
        ExpectTrue(unknownExt.error() == COM::Error::UnsupportedExtension);

    // Layout hash drift rejected cleanly across the .so boundary.
    FreeCam::Component     payload {};
    const COM::ChainInNode drifted {
        .sType      = COM::ChainTypeID<FreeCam::Component>(),
        .layoutHash = Reflect::LayoutHash<FreeCam::Component>() ^ 0x1u,
        .size       = static_cast<uint32_t>(sizeof(FreeCam::Component)),
        .reserved   = 0,
        .data       = &payload,
        .pNext      = nullptr,
    };
    const auto driftedRes = BaseHeadlessApp("LayoutMismatch").LoadPlugin("freecam", &drifted).Run();
    ExpectFalse(driftedRes.has_value());
    if (!driftedRes)
        ExpectTrue(driftedRes.error() == COM::Error::LayoutMismatch);
}

void test_plugin_manifest_parsing() {
    using ZHLN::Plugin::ParsePluginManifest;

    const std::string valid  = R"toml([plugin]
name        = "animation"
library     = "zahlen_plugin_animation"
api         = 1
description = "Skeletal animation host layer"
requires    = ["character_controller", "camera"]
optional_requires = ["freecam"]
auto_load   = false
hot_reload  = true
)toml";
    auto              parsed = ParsePluginManifest(valid);
    ExpectTrue(parsed.has_value());
    if (!parsed)
        return;
    ExpectEq(parsed->name, std::string("animation"));
    ExpectEq(parsed->library, std::string("zahlen_plugin_animation"));
    ExpectEq(parsed->description, std::string("Skeletal animation host layer"));
    ExpectEq(parsed->required, (std::vector<std::string> {"character_controller", "camera"}));
    ExpectEq(parsed->optional, (std::vector<std::string> {"freecam"}));
    ExpectEq(parsed->api, uint32_t {1});
    ExpectFalse(parsed->autoLoad);
    ExpectTrue(parsed->hotReload);

    ExpectFalse(ParsePluginManifest("[plugin]\nlibrary = \"x\"\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nname = \"x\"\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nbogus = 1\n").has_value());
    ExpectFalse(ParsePluginManifest("[other]\nname = \"x\"\nlibrary = \"y\"\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nname = \"x\"\nlibrary = \"x\"\nrequires = [\"x\"]\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nname = \"x\"\nlibrary = \"x\"\napi = 99\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nname = \"x\"\nlibrary = \"x\"\nname = \"y\"\n").has_value());
    ExpectFalse(ParsePluginManifest("[plugin]\nname = \"x\"\nlibrary = \"x\"\nrequires = [\"a\", \"a\"]\n").has_value());
    ExpectTrue(ZHLN::Plugin::IsValidPluginName("animation"));
    ExpectFalse(ZHLN::Plugin::IsValidPluginName("Animation"));
    ExpectFalse(ZHLN::Plugin::IsValidPluginName("-animation"));
    ExpectFalse(ZHLN::Plugin::IsValidPluginName("animation-"));
    ExpectFalse(ZHLN::Plugin::IsValidPluginName(""));
}

void test_plugin_graph_resolves_required_dependency_order() {
    using ZHLN::Plugin::PluginManifest;
    using ZHLN::Plugin::PluginManifestGraph;

    auto manifest = [](std::string name, std::vector<std::string> deps = {}) {
        PluginManifest m;
        m.name     = std::move(name);
        m.library  = "zahlen_plugin_" + m.name;
        m.required = std::move(deps);
        return m;
    };

    PluginManifestGraph graph;
    ExpectTrue(graph.Add(manifest("c", {"b"})));
    ExpectTrue(graph.Add(manifest("a")));
    ExpectTrue(graph.Add(manifest("b", {"a"})));
    ExpectTrue(graph.Add(manifest("d")));
    ExpectTrue(graph.Finalize(std::vector<std::string> {"c", "d"}));

    const auto order = graph.Order();
    ExpectEq(order.size(), size_t {4});
    std::vector<std::string> names;
    names.reserve(order.size());
    for (const auto& entry: order)
        names.push_back(entry.name);
    ExpectEq(names, (std::vector<std::string> {"a", "b", "c", "d"}));

    bool cSeesB = false;
    for (const auto& entry: order) {
        if (entry.name == "c") {
            cSeesB = std::ranges::find(entry.before, std::string("b")) != entry.before.end();
        }
    }
    ExpectTrue(cSeesB);

    PluginManifestGraph cyclic;
    ExpectTrue(cyclic.Add(manifest("x", {"y"})));
    ExpectTrue(cyclic.Add(manifest("y", {"x"})));
    ExpectFalse(cyclic.Finalize(std::vector<std::string> {"x", "y"}));

    PluginManifestGraph missing;
    ExpectTrue(missing.Add(manifest("a")));
    ExpectFalse(missing.Finalize(std::vector<std::string> {"a", "no_such_plugin"}));
}

void test_plugin_registry_orders_required_dependencies() {
    using ZHLN::Plugin::PluginManifestRegistry;

    TempDir tmp;

    auto writePlugin = [&](std::string name, std::vector<std::string> deps = {}) {
        const std::filesystem::path manifestPath = tmp.Path() / ("zahlen_plugin_" + name + std::string(ZHLN::Plugin::kManifestSuffix));
        std::ofstream               out(manifestPath);
        out << "[plugin]\n";
        out << "name = \"" << name << "\"\n";
        out << "library = \"zahlen_plugin_" << name << "\"\n";
        out << "api = 1\n";
        if (!deps.empty()) {
            out << "requires = [";
            for (size_t i = 0; i < deps.size(); ++i) {
                if (i != 0)
                    out << ", ";
                out << "\"" << deps[i] << "\"";
            }
            out << "]\n";
        }
        out << "auto_load = false\n";
        out << "hot_reload = true\n";
        const std::filesystem::path soPath = tmp.Path() / SharedLibrary::FormatFileNames("zahlen_plugin_" + name).front();
        std::ofstream               soOut(soPath, std::ios::binary);
        soOut << "dummy";
    };

    writePlugin("b");
    writePlugin("a", {"b"});
    writePlugin("c");

    // Also place a manifest-less shared library beside the manifest-backed ones
    // to verify synthesized discovery names match SynthesizeManifest().name.
    const std::filesystem::path legacySo = tmp.Path() / SharedLibrary::FormatFileNames("zahlen_plugin_legacy").front();
    {
        std::ofstream legacyOut(legacySo, std::ios::binary);
        legacyOut << "dummy";
    }

    PluginManifestRegistry registry;
    const auto             discovered = registry.Discover({tmp.Path()});
    ExpectTrue(discovered.has_value());
    if (!discovered)
        return;

    const auto resolved = registry.ResolveOrder(*discovered, std::vector<std::string> {"a", "c"});
    ExpectTrue(resolved.has_value());
    if (!resolved)
        return;
    ExpectEq(resolved->size(), size_t {3});
    ExpectEq((*resolved)[0].name, std::string("b"));
    ExpectEq((*resolved)[1].name, std::string("a"));
    ExpectEq((*resolved)[2].name, std::string("c"));
    ExpectEq((*resolved)[1].libraryStem, std::string("zahlen_plugin_a"));
    ExpectTrue((*resolved)[1].hotReload);

    const auto legacyOrder = registry.ResolveOrder(*discovered, std::vector<std::string> {"legacy"});
    ExpectTrue(legacyOrder.has_value());
    if (legacyOrder && ExpectEq(legacyOrder->size(), size_t {1})) {
        ExpectEq((*legacyOrder)[0].name, std::string("legacy"));
        ExpectEq((*legacyOrder)[0].libraryStem, std::string("zahlen_plugin_legacy"));
    }

    const auto unknown = registry.ResolveOrder(*discovered, std::vector<std::string> {"no_such_plugin"});
    ExpectFalse(unknown.has_value());
}

namespace {

[[nodiscard]] auto BuildTreePluginSearchDirs() -> std::vector<std::filesystem::path> {
    const std::filesystem::path enginePath = SharedLibrary::RuntimeModulePath();
    const std::filesystem::path exeDir     = FS::Paths::ExecutableDir();
    const std::filesystem::path engineDir  = enginePath.parent_path();
    const std::filesystem::path buildRoot  = exeDir.parent_path().parent_path();
    return {
        exeDir,
        exeDir / "plugins",
        exeDir.parent_path() / "lib",
        exeDir.parent_path() / "bin",
        engineDir / "lib",
        engineDir,
        buildRoot / "lib",
        buildRoot / "bin",
    };
}

struct OpenedTestPlugin {
    // Library must outlive layer so Release() executes while plugin text is mapped.
    SharedLibrary            library;
    COM::Ref<COM::IAppLayer> layer;
};

[[nodiscard]] auto OpenTestPlugin(std::string_view name, const COM::ChainInNode* config = nullptr)
    -> std::expected<OpenedTestPlugin, ErrorCode> {
    const auto searchDirs = BuildTreePluginSearchDirs();
    auto       opened     = SharedLibrary::OpenPlugin(name, PluginSearchOptions {.searchDirs = searchDirs});
    if (!opened) {
        return std::unexpected(AppError::PluginLoadFailed);
    }
    if (!opened->has_value()) {
        return std::unexpected(AppError::PluginNotFound);
    }
    SharedLibrary library = std::move((*opened)->library);
    const auto    factory = COM::ResolveVerifiedSymbol<&COM::CreateAppLayerRaw>(library);
    if (factory == nullptr) {
        return std::unexpected(AppError::PluginAbiMismatch);
    }
    auto created = COM::CreateAppLayer(factory, config);
    if (!created) {
        return std::unexpected(created.error());
    }
    return OpenedTestPlugin {.library = std::move(library), .layer = std::move(*created)};
}

} // namespace

void test_plugin_tier1_manifests_and_dependency_resolution() {
    using ZHLN::Plugin::PluginManifestRegistry;

    auto discoveryDirs = BuildTreePluginSearchDirs();
    std::reverse(discoveryDirs.begin(), discoveryDirs.end());

    PluginManifestRegistry registry;
    const auto             discovered = registry.Discover(std::move(discoveryDirs));
    if (!ExpectTrue(discovered.has_value())) {
        return;
    }

    // All four Tier-1 runtime plugins ship manifests beside their .so libraries.
    for (const std::string_view pluginName: {"freecam", "screenshot", "character_controller", "animation"}) {
        const auto it = std::ranges::find_if(*discovered, [&](const auto& d) { return d.name == pluginName; });
        if (!ExpectTrue(it != discovered->end())) {
            continue;
        }
        ExpectTrue(it->hasManifest);
        ExpectTrue(it->libraryFound);
    }

    // Requesting "animation" pulls in "character_controller" first via its manifest.
    const auto order = registry.ResolveOrder(*discovered, std::vector<std::string> {"animation"});
    if (ExpectTrue(order.has_value()) && ExpectEq(order->size(), size_t {2})) {
        ExpectEq((*order)[0].name, std::string("character_controller"));
        ExpectEq((*order)[1].name, std::string("animation"));

        // Directly open each resolved entry via SharedLibrary::OpenPlugin using its
        // manifest libraryStem (already prefixed with "zahlen_plugin_") + ABI witness.
        const auto searchDirs = BuildTreePluginSearchDirs();
        for (const auto& entry: *order) {
            auto opened = SharedLibrary::OpenPlugin(entry.libraryStem, PluginSearchOptions {.searchDirs = searchDirs});
            if (!ExpectTrue(opened.has_value() && opened->has_value())) {
                continue;
            }
            SharedLibrary lib     = std::move((*opened)->library);
            const auto    factory = COM::ResolveVerifiedSymbol<&COM::CreateAppLayerRaw>(lib);
            if (!ExpectTrue(factory != nullptr)) {
                continue;
            }
            auto layer = COM::CreateAppLayer(factory, nullptr);
            ExpectTrue(layer.has_value());
        }
    }

    // Exercise App::LoadPlugin("animation") end-to-end: App resolves the manifest
    // graph, loads character_controller before animation, ticks 1 frame, and stops.
    uint64_t   frames = 0;
    const auto res    = BaseHeadlessApp("Tier1Animation")
                            .MaxFrames(1)
                            .LoadPlugin("animation")
                            .AfterTick([&](COM::IEngine& e) { frames = e.CurrentFrame(); })
                            .Run();
    ExpectTrue(res.has_value());
    ExpectEq(frames, uint64_t {1});
}

} // namespace ZHLN::Test
