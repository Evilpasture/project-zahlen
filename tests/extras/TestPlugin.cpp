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
#include <Scene/ISceneService.hpp>
#include <Screenshot/Screenshot.hpp>
#include <Services/ScopedService.hpp>
#include <Terrain/ITerrainLayer.hpp>
#include <VFX/IVfxLayer.hpp>
#include <Zahlen/App.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <lua/Plugin.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <FileSystem/Paths.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/PluginManifest.hpp>
#include <Zahlen/PluginManifestGraph.hpp>
#include <Zahlen/PluginManifestRegistry.hpp>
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
        ExpectTrue(missingVal.error() == AppError::InvalidArguments);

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
        ExpectTrue(unknownExt.error() == AppError::PluginChainRejected);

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
        ExpectTrue(driftedRes.error() == AppError::PluginAbiMismatch);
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
    -> std::expected<OpenedTestPlugin, ZHLN::Test::TestFailure> {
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

namespace ServiceRegistryTest {

struct ITestServiceA : COM::IObject {
    [[nodiscard]] virtual int32_t Tag() const noexcept = 0;

  protected:
    ~ITestServiceA() = default;
};

struct ITestServiceB : COM::IObject {
    [[nodiscard]] virtual int32_t Tag() const noexcept = 0;

  protected:
    ~ITestServiceB() = default;
};

static_assert(COM::AuditInterfaceABI<ITestServiceA>());
static_assert(COM::AuditInterfaceABI<ITestServiceB>());

} // namespace ServiceRegistryTest

namespace {

using ServiceRegistryTest::ITestServiceA;
using ServiceRegistryTest::ITestServiceB;

class TestServiceAImpl final : public COM::Implements<TestServiceAImpl, ITestServiceA> {
  public:
    TestServiceAImpl(
        int32_t                tag,
        std::vector<int32_t>*  releaseLog  = nullptr,
        COM::IServiceRegistry* reenterWith = nullptr
    ) noexcept
        : _tag(tag), _releaseLog(releaseLog), _reenterWith(reenterWith) {
    }

    ~TestServiceAImpl() noexcept {
        if (_reenterWith != nullptr) {
            // Proves Ref<IObject>::Release runs outside the registry write lock.
            (void) _reenterWith->Query<ITestServiceA>();
        }
        if (_releaseLog != nullptr) {
            _releaseLog->push_back(_tag);
        }
    }

    [[nodiscard]] auto Tag() const noexcept -> int32_t override {
        return _tag;
    }

  private:
    int32_t                _tag         = 0;
    std::vector<int32_t>*  _releaseLog  = nullptr;
    COM::IServiceRegistry* _reenterWith = nullptr;
};

class TestServiceBImpl final : public COM::Implements<TestServiceBImpl, ITestServiceB> {
  public:
    explicit TestServiceBImpl(int32_t tag, std::vector<int32_t>* releaseLog = nullptr) noexcept
        : _tag(tag), _releaseLog(releaseLog) {
    }

    ~TestServiceBImpl() noexcept {
        if (_releaseLog != nullptr) {
            _releaseLog->push_back(_tag);
        }
    }

    [[nodiscard]] auto Tag() const noexcept -> int32_t override {
        return _tag;
    }

  private:
    int32_t               _tag        = 0;
    std::vector<int32_t>* _releaseLog = nullptr;
};

} // namespace

void test_plugin_service_registry_contracts_and_lifo() {
    auto engineRes = COM::CreateEngine(COM::InChain(COM::WindowConfig {.headless = true}));
    if (!ExpectTrue(engineRes.has_value())) {
        return;
    }
    COM::Ref<COM::IEngine> engine   = std::move(*engineRes);
    COM::IServiceRegistry* services = engine->Services();
    if (!ExpectTrue(services != nullptr)) {
        return;
    }

    // Error descriptions are registered and formattable.
    ExpectTrue(!COM::FormatError(COM::ServiceRegistryError::AlreadyRegistered).empty());

    // Null rejection.
    const auto nullReg = services->Register<ITestServiceA>(nullptr);
    ExpectTrue(!nullReg.HasValue());
    ExpectEq(nullReg.Error(), COM::ServiceRegistryError::NullArgument);

    auto a1 = COM::Ref<ITestServiceA>::Adopt(new TestServiceAImpl(1));
    auto a2 = COM::Ref<ITestServiceA>::Adopt(new TestServiceAImpl(2));
    auto a3 = COM::Ref<ITestServiceA>::Adopt(new TestServiceAImpl(3));
    auto b1 = COM::Ref<ITestServiceB>::Adopt(new TestServiceBImpl(99));

    // Signature-hash mismatch (id.low tampered) rejected on register.
    COM::InterfaceID badSigId = COM::InterfaceIdOf<ITestServiceA>();
    badSigId.low ^= 0x1ULL;
    const auto badSigReg = services->RegisterServiceRaw(
        badSigId, COM::ContractHashOf<ITestServiceA>(), a1.Get(), COM::ServiceRegisterFlags::None
    );
    ExpectTrue(!badSigReg.HasValue());
    ExpectEq(badSigReg.Error(), COM::ServiceRegistryError::UnsupportedInterface);

    // Wrong interface object rejected on register.
    const auto wrongIfaceReg = services->RegisterServiceRaw(
        COM::InterfaceIdOf<ITestServiceA>(), COM::ContractHashOf<ITestServiceA>(), b1.Get(), COM::ServiceRegisterFlags::None
    );
    ExpectTrue(!wrongIfaceReg.HasValue());
    ExpectEq(wrongIfaceReg.Error(), COM::ServiceRegistryError::UnsupportedInterface);

    // Register A1, reject duplicate without ReplaceExisting.
    const auto tok1 = services->Register<ITestServiceA>(a1.Get());
    if (!ExpectTrue(tok1.HasValue() && tok1.Value() != 0)) {
        return;
    }
    const auto dup = services->Register<ITestServiceA>(a2.Get());
    ExpectTrue(!dup.HasValue());
    ExpectEq(dup.Error(), COM::ServiceRegistryError::AlreadyRegistered);

    // Verify normal lookup, signature mismatch rejection, and contractHash mismatch rejection.
    ExpectTrue(services->Has<ITestServiceA>());
    if (auto got = services->Query<ITestServiceA>(); ExpectTrue(static_cast<bool>(got))) {
        ExpectEq(got->Tag(), 1);
    }
    ExpectTrue(services->QueryServiceRaw(badSigId, COM::ContractHashOf<ITestServiceA>()) == nullptr);
    ExpectTrue(!services->HasService(badSigId, COM::ContractHashOf<ITestServiceA>()));
    const uint64_t badContract = COM::ContractHashOf<ITestServiceA>() ^ 0xA5A5ULL;
    ExpectTrue(services->QueryServiceRaw(COM::InterfaceIdOf<ITestServiceA>(), badContract) == nullptr);
    ExpectTrue(!services->HasService(COM::InterfaceIdOf<ITestServiceA>(), badContract));

    // LIFO overrides with ReplaceExisting and restoration on unregister.
    const auto tok2 = services->Register<ITestServiceA>(a2.Get(), COM::ServiceRegisterFlags::ReplaceExisting);
    const auto tok3 = services->Register<ITestServiceA>(a3.Get(), COM::ServiceRegisterFlags::ReplaceExisting);
    if (!ExpectTrue(tok2.HasValue() && tok3.HasValue())) {
        return;
    }
    ExpectEq(services->Query<ITestServiceA>()->Tag(), 3);

    // Override with mismatched contractHash must NOT silently fall through to shadowed entry.
    const auto tokBadContract = services->RegisterServiceRaw(
        COM::InterfaceIdOf<ITestServiceA>(), badContract, a1.Get(), COM::ServiceRegisterFlags::ReplaceExisting
    );
    if (!ExpectTrue(tokBadContract.HasValue())) {
        return;
    }
    ExpectTrue(!services->Has<ITestServiceA>());
    ExpectTrue(!static_cast<bool>(services->Query<ITestServiceA>()));
    ExpectTrue(services->UnregisterService(tokBadContract.Value()));
    ExpectEq(services->Query<ITestServiceA>()->Tag(), 3);

    // Removing middle override preserves top; removing top restores A1.
    ExpectTrue(services->UnregisterService(tok2.Value()));
    ExpectTrue(!services->UnregisterService(tok2.Value()));
    ExpectTrue(!services->UnregisterService(0));
    ExpectEq(services->Query<ITestServiceA>()->Tag(), 3);
    ExpectTrue(services->UnregisterService(tok3.Value()));
    ExpectEq(services->Query<ITestServiceA>()->Tag(), 1);
    ExpectTrue(services->UnregisterService(tok1.Value()));
    ExpectTrue(!services->Has<ITestServiceA>());

    // ScopedService RAII registration, move semantics, Release, and Reset.
    {
        ScopedService guard;
        ExpectTrue(!guard.Active());
        const auto sr = guard.Register<ITestServiceB>(*services, b1.Get());
        ExpectTrue(sr.HasValue());
        ExpectTrue(guard.Active());
        ExpectTrue(services->Has<ITestServiceB>());

        ScopedService moved(std::move(guard));
        ExpectTrue(!guard.Active());
        ExpectTrue(moved.Active());
        ExpectEq(services->Query<ITestServiceB>()->Tag(), 99);
    }
    ExpectTrue(!services->Has<ITestServiceB>());

    {
        ScopedService guard;
        ExpectTrue(guard.Register<ITestServiceB>(*services, b1.Get()).HasValue());
        const uint64_t releasedToken = guard.Release();
        ExpectTrue(!guard.Active());
        ExpectTrue(releasedToken != 0);
        ExpectTrue(services->Has<ITestServiceB>());
        ExpectTrue(services->UnregisterService(releasedToken));
    }
    ExpectTrue(!services->Has<ITestServiceB>());

    // Strict reverse-order release on ClearServices() + re-entrant Query() inside dtor.
    std::vector<int32_t> releaseOrder;
    {
        auto r10 = COM::Ref<ITestServiceA>::Adopt(new TestServiceAImpl(10, &releaseOrder, services));
        auto r20 = COM::Ref<ITestServiceB>::Adopt(new TestServiceBImpl(20, &releaseOrder));
        auto r30 = COM::Ref<ITestServiceA>::Adopt(new TestServiceAImpl(30, &releaseOrder, services));
        ExpectTrue(services->Register<ITestServiceA>(r10.Get()).HasValue());
        ExpectTrue(services->Register<ITestServiceB>(r20.Get()).HasValue());
        ExpectTrue(services->Register<ITestServiceA>(r30.Get(), COM::ServiceRegisterFlags::ReplaceExisting).HasValue());
    }
    ExpectTrue(releaseOrder.empty());
    services->ClearServices();
    if (ExpectEq(releaseOrder.size(), size_t {3})) {
        ExpectEq(releaseOrder[0], 30);
        ExpectEq(releaseOrder[1], 20);
        ExpectEq(releaseOrder[2], 10);
    }
}

void test_plugin_service_registry_cross_dso_and_unload() {
    // Part 1: Register and query a plugin-allocated COM interface across a .so
    // boundary, verify hash mismatches are rejected, then clear before dlclose.
    {
        auto opened = OpenTestPlugin("gltf", nullptr);
        if (!ExpectTrue(opened.has_value())) {
            return;
        }
        auto engineRes = COM::CreateEngine(COM::InChain(COM::WindowConfig {.headless = true}));
        if (!ExpectTrue(engineRes.has_value())) {
            return;
        }
        COM::Ref<COM::IEngine> engine   = std::move(*engineRes);
        COM::IServiceRegistry* services = engine->Services();
        auto                   importer = opened->layer.cast<COM::IAssetImporter>();
        if (!ExpectTrue(services != nullptr && static_cast<bool>(importer))) {
            return;
        }
        const auto reg = services->Register<COM::IAssetImporter>(importer.Get());
        ExpectTrue(reg.HasValue());

        auto queried = services->Query<COM::IAssetImporter>();
        if (ExpectTrue(static_cast<bool>(queried))) {
            const COM::StringView fmt = queried->FormatName();
            ExpectTrue(fmt.size > 0 && fmt.data != nullptr);
        }

        // Cross-DSO signature-hash and contractHash mismatches both return nullptr.
        COM::InterfaceID tamperedId = COM::InterfaceIdOf<COM::IAssetImporter>();
        tamperedId.low ^= 0xFFULL;
        ExpectTrue(services->QueryServiceRaw(tamperedId, COM::ContractHashOf<COM::IAssetImporter>()) == nullptr);
        ExpectTrue(
            services->QueryServiceRaw(
                COM::InterfaceIdOf<COM::IAssetImporter>(), COM::ContractHashOf<COM::IAssetImporter>() ^ 0xFFULL
            ) == nullptr
        );

        queried       = {};
        importer      = {};
        opened->layer = {};
        // Clear services while plugin DSO is still mapped, before engine & library tear down.
        services->ClearServices();
        engine = {};
    }

    // Part 2: End-to-end App::Run registers host IAssetFileProvider and
    // IAssetImporters on IEngine::Services(); glTF, BSP, VFX, and HTTP plugins
    // start, register importers, tick, stop (unregister), and unload cleanly.
    bool sawFiles     = false;
    bool sawImporters = false;
    bool hasGltf      = false;
    bool hasBsp       = false;
    auto app          = BaseHeadlessApp("ServiceRegistryPlugins")
                   .MaxFrames(1)
                   .LoadPlugin("gltf")
                   .LoadPlugin("bsp")
                   .LoadPlugin("vfx")
                   .LoadPlugin("http")
                   .OnStart([&](COM::IEngine& e) {
                       COM::IServiceRegistry* svc = e.Services();
                       if (svc == nullptr) {
                           return;
                       }
                       auto files     = svc->Query<COM::IAssetFileProvider>();
                       auto importers = svc->Query<COM::IAssetImporters>();
                       sawFiles       = static_cast<bool>(files);
                       sawImporters   = static_cast<bool>(importers);
                       if (importers) {
                           hasGltf = importers->Has(COM::StringView("mesh.glb", 8));
                           hasBsp  = importers->Has(COM::StringView("map.bsp", 7));
                       }
                   });
    const auto runRes = app.Run();
    ExpectTrue(runRes.has_value());
    ExpectTrue(sawFiles);
    ExpectTrue(sawImporters);
    ExpectTrue(hasGltf);
    ExpectTrue(hasBsp);
    // OnStop unregistered both format importers before unloading the .so files.
    ExpectTrue(!app.Importers()->Has(COM::StringView("mesh.glb", 8)));
    ExpectTrue(!app.Importers()->Has(COM::StringView("map.bsp", 7)));

    // Config-less plugins reject unexpected chain nodes cleanly.
    for (const std::string_view pluginName: {"gltf", "bsp", "http", "scene"}) {
        const auto rejected = BaseHeadlessApp("RejectUnexpectedChain")
                                  .LoadPlugin(std::string(pluginName), COM::InChain(UnrecognizedPluginExtension {}))
                                  .Run();
        ExpectTrue(!rejected.has_value());
    }
}

void test_plugin_scene_manifest_service_and_toml_roundtrip() {
    using ZHLN::Plugin::PluginManifestRegistry;

    // 1. Manifest discovery finds zahlen_plugin_scene beside its .so with
    //    optional_requires = ["assets"].
    auto discoveryDirs = BuildTreePluginSearchDirs();
    std::reverse(discoveryDirs.begin(), discoveryDirs.end());
    PluginManifestRegistry registry;
    const auto             discovered = registry.Discover(std::move(discoveryDirs));
    if (!ExpectTrue(discovered.has_value())) {
        return;
    }
    const auto sceneIt = std::ranges::find_if(*discovered, [](const auto& d) { return d.name == "scene"; });
    if (ExpectTrue(sceneIt != discovered->end())) {
        ExpectTrue(sceneIt->hasManifest);
        ExpectTrue(sceneIt->libraryFound);
        ExpectEq(sceneIt->libraryStem, std::string("zahlen_plugin_scene"));
        ExpectTrue(std::ranges::find(sceneIt->manifest.optional, std::string_view("assets")) != sceneIt->manifest.optional.end());
    }

    // 2. Loading "scene" standalone (without "assets") works for prefab-free
    //    TOML documents, validates, instantiates, extracts, and checks errors.
    constexpr std::string_view kSampleToml = R"(
name = "plugin_smoke"

[camera]
position = [1.0, 2.0, 3.0]
fov = 65.0

[[entities]]
name = "crate"
shape = "Box"
halfExtents = [0.5, 0.5, 0.5]
body = "Static"

[[entities]]
name = "trigger"
shape = "Empty"

[[lights]]
name = "sun"
type = "Point"
intensity = 2.0
)";

    bool sawServiceStandalone  = false;
    bool sawTextureCacheAssets = false;
    {
        auto app = BaseHeadlessApp("ScenePluginStandalone")
                       .MaxFrames(1)
                       .LoadPlugin("scene")
                       .OnStart([&](COM::IEngine& e) {
                           auto svc = e.Services()->Query<ZHLN::Scene::ISceneService>();
                           sawServiceStandalone = static_cast<bool>(svc);
                           if (!svc) {
                               return;
                           }
                           ExpectTrue(svc->ValidateTOML(kSampleToml).HasValue());
                           const auto badParse = svc->ValidateTOML("name = [unterminated");
                           ExpectTrue(!badParse.HasValue() && badParse.Error() == ZHLN::Scene::PluginError::ParseFailed);

                           const auto missingVirtual = svc->LoadVirtualTOML("scenes/does_not_exist.toml", {.buildBLAS = false});
                           ExpectTrue(!missingVirtual.HasValue() && missingVirtual.Error() == ZHLN::Scene::PluginError::FileReadFailed);

                           const auto summary = svc->InstantiateTOML(kSampleToml, {.buildBLAS = false, .clearBeforeLoad = false});
                           if (ExpectTrue(summary.HasValue())) {
                               ExpectEq(summary.Value().entityCount, uint32_t {2});
                               ExpectEq(summary.Value().lightCount, uint32_t {1});
                           }

                           const auto extracted = svc->ExtractTOML();
                           if (ExpectTrue(extracted.has_value())) {
                               ExpectTrue(extracted->find("crate") != std::string::npos);
                               ExpectTrue(extracted->find("trigger") != std::string::npos);
                               ExpectTrue(extracted->find("sun") != std::string::npos);
                           }
                       });
        ExpectTrue(app.Run().has_value());
        ExpectTrue(sawServiceStandalone);
    }

    // 3. Loading "assets" + "scene" also publishes COM::ITextureCache and
    //    serves virtual .toml files strictly through COM::IAssetFileProvider.
    const auto tmpDir = std::filesystem::temp_directory_path() / "zahlen_test_scene_plugin_vfs";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    {
        std::ofstream out(tmpDir / "level.toml", std::ios::binary);
        out << kSampleToml;
    }
    bool loadedVirtual = false;
    {
        auto app = BaseHeadlessApp("ScenePluginWithAssets")
                       .MaxFrames(1)
                       .MountDirectory(tmpDir.string(), "scenes")
                       .LoadPlugin("assets")
                       .LoadPlugin("scene")
                       .OnStart([&](COM::IEngine& e) {
                           auto texCache = e.Services()->Query<COM::ITextureCache>();
                           sawTextureCacheAssets = static_cast<bool>(texCache);
                           auto svc = e.Services()->Query<ZHLN::Scene::ISceneService>();
                           if (!ExpectTrue(static_cast<bool>(svc))) {
                               return;
                           }
                           const auto summary = svc->LoadVirtualTOML("scenes/level.toml", {.buildBLAS = false, .clearBeforeLoad = true});
                           if (ExpectTrue(summary.HasValue())) {
                               ExpectEq(summary.Value().entityCount, uint32_t {2});
                               ExpectEq(summary.Value().lightCount, uint32_t {1});
                               loadedVirtual = true;
                           }
                       });
        ExpectTrue(app.Run().has_value());
    }
    std::filesystem::remove_all(tmpDir, ec);
    ExpectTrue(sawTextureCacheAssets);
    ExpectTrue(loadedVirtual);
}

} // namespace ZHLN::Test
