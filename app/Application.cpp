// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PluginSearchDirs.hpp"
#include <App/App.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/ItaniumMangle.hpp>
#include <SharedLibrary/SharedLibrary.hpp>
#include <FileSystem/Paths.hpp>
#include <App/HostAssets.hpp>
#include <App/HostRunner.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>


namespace ZHLN {

auto DefaultPluginSearchDirs() -> std::vector<std::filesystem::path> {
    std::vector<std::filesystem::path> dirs;
    if (const auto exeDir = FS::Paths::ExecutableDir(); !exeDir.empty()) {
        dirs.push_back(exeDir);
        dirs.push_back(exeDir / "plugins");
        if (const auto prefix = exeDir.parent_path(); !prefix.empty() && prefix != exeDir) {
            dirs.push_back(prefix / "lib" / "zahlen" / "plugins");
            dirs.push_back(prefix / "lib64" / "zahlen" / "plugins");
            dirs.push_back(prefix / "lib");
            dirs.push_back(prefix / "lib64");
        }
    }
    if (const auto engineDir = SharedLibrary::RuntimeModuleDirectory(); !engineDir.empty()) {
        dirs.push_back(engineDir / "zahlen" / "plugins");
        dirs.push_back(engineDir / "lib");
        dirs.push_back(engineDir);
    }
    return dirs;
}

namespace {

struct AfterTickCallbackLayer {
    std::function<std::expected<void, AppFailure>(IEngine&, float)> callback;

    auto AfterTick(IEngine& engine, float dt) -> std::expected<void, AppFailure> {
        return callback(engine, dt);
    }
};

// The host's view of a plugin load: an open library, nothing at all, or a
// failure. `std::expected<bool, AppFailure>` could not say which of "loaded" and
// "not found but optional" was which without a comment.
// `shadowCopy` is set only when reopening a library that is already loaded.
// A dynamic loader keys mapped images by path and inode, so reopening the file
// that is already mapped returns the image already in memory and never reads
// the rebuilt one. Loading a private copy at a fresh name is the only way the
// new code actually runs while the old image is still mapped and still in use.
[[nodiscard]] auto OpenPluginLibrary(
    std::string_view spec,
    bool             required,
    ILogger*    logger,
    bool             useDefaultStemPrefix = true,
    bool             shadowCopy          = false
) -> std::expected<std::optional<SharedLibrary>, AppFailure> {

    // std::getenv returns null when the variable is unset and a string_view must
    // never be built from null, so the pointer is narrowed exactly once, here.
    const char* const rawEnv     = std::getenv("ZHLN_PLUGIN_PATH");
    const auto        searchDirs = DefaultPluginSearchDirs();

    auto opened = SharedLibrary::OpenPlugin(
        spec,
        PluginSearchOptions {
            .stemPrefix = useDefaultStemPrefix ? std::string_view("zahlen_plugin_") : std::string_view {},
            .envPath    = (rawEnv != nullptr) ? std::string_view(rawEnv) : std::string_view {},
            .searchDirs = searchDirs,
        }
    );
    if (!opened) {
        // The one thing the loader's rejection cannot say in a code is which file
        // it choked on, which is the whole reason SharedLibrary::OpenPlugin hands
        // back a LoadFailure instead of an enum. So the two runtime values travel:
        // what was asked for, and what was tried. Nothing on this path writes a
        // line; ExitStatus prints it once.
        return std::unexpected(AppFailure(
            AppError::PluginLoadFailed, std::format("'{}': '{}'", spec, opened.error().attemptedPath.string())
        ));
    }
    if (!opened->has_value()) {
        if (required) {
            std::string searched;
            if (rawEnv != nullptr && *rawEnv != '\0') {
                searched += "ZHLN_PLUGIN_PATH=";
                searched += rawEnv;
            }
            for (const auto& dir: searchDirs) {
                if (!searched.empty()) {
                    searched += ", ";
                }
                searched += dir.string();
            }
            const std::string detail = searched.empty()
                                           ? std::string(spec)
                                           : std::format("{} (searched: {}; set ZHLN_PLUGIN_PATH or run 'zahlen install --from official {}')", spec, searched, spec);
            return std::unexpected(AppFailure(AppError::PluginNotFound, detail));
        }
        return std::nullopt;
    }
    // Debug, not Info: the resolved path is what a human needs when a plugin
    // turns out to be the wrong build, and nothing needs it otherwise.
    ILogger::Debug(logger, "Loaded plugin library '{}' from '{}'.", spec, (*opened)->path.string());
    if (!shadowCopy) {
        return std::optional<SharedLibrary> {std::move((*opened)->library)};
    }
    // The search above already resolved the file, so the failure here is a real
    // one: something that was readable a moment ago could not be copied. Report
    // it as a load failure rather than silently reloading the mapped image.
    SharedLibrary shadowed;
    if (!shadowed.OpenShadowed((*opened)->path)) {
        return std::unexpected(AppFailure(
            AppError::PluginLoadFailed,
            std::format("'{}': could not stage a reload copy of '{}'", spec, (*opened)->path.string())
        ));
    }
    return std::optional<SharedLibrary> {std::move(shadowed)};
}
} // namespace

// --- App's host asset context -------------------------------------------------
//
// The one object in the process that touches a filesystem, defined here so that
// App.hpp can name the two interfaces it hands out and nothing else. It is the
// same ZHLN::Host::HostAssets a raw main() or a test fixture builds for itself;
// App just owns one so that a host written against the application facade never
// has to hold a second copy of the same mounts and the same registry.

void App::LogLevelImpl(ZHLN::LogLevel level) noexcept {
    _config.logLevel = level;
}

void App::AddLogSinkImpl(ILogger* sink) {
    if (sink != nullptr) {
        _logSinks.push_back(sink);
    }
}

void App::MountPakImpl(std::string_view pakPath) {
    _mounts.push_back(MountSpec {.hostPath = std::string(pakPath), .virtualPrefix = {}, .isPak = true, .caseInsensitive = false});
}

void App::MountDirectoryImpl(std::string_view hostPath, std::string_view virtualPrefix, bool caseInsensitive) {
    _mounts.push_back(MountSpec {
        .hostPath        = std::string(hostPath),
        .virtualPrefix   = std::string(virtualPrefix),
        .isPak           = false,
        .caseInsensitive = caseInsensitive,
    });
}

void App::AssetProviderImpl(COM::Ref<IAssetFileProvider> provider) noexcept {
    _externalFiles = std::move(provider);
}

void App::AssetImportersImpl(COM::Ref<IAssetImporters> importers) noexcept {
    _externalImporters = std::move(importers);
}

// A plugin is driven through the same five slots as a plain C++ layer, but the
// three frame slots are filled only when the plugin actually implements the
// matching optional interface. That lookup happens once, here, rather than once
// per frame: a plugin that provides no frame callback leaves the pointer null
// and the frame loop below never calls it at all.
namespace {
struct PluginHolder {
    COM::Ref<IPlugin>             plugin;
    COM::Ref<IPluginTick>         tick;
    COM::Ref<IPluginBeforeRender> beforeRender;
    COM::Ref<IPluginAfterTick>    afterTick;
};
} // namespace

auto App::MakePluginSlot(COM::Ref<IPlugin> plugin) -> LayerSlot {
    LayerSlot slot;
    slot.isPlugin = true;
    if (!plugin) {
        return slot;
    }
    auto holder = std::make_shared<PluginHolder>();
    holder->plugin = std::move(plugin);
    // QueryInterface, not a cast: the plugin's own DSO answers for what it
    // implements, and one built against a different declaration of these
    // interfaces simply does not answer for them.
    holder->tick         = COM::Ref<IPluginTick>::Adopt(holder->plugin->Query<IPluginTick>());
    holder->beforeRender = COM::Ref<IPluginBeforeRender>::Adopt(holder->plugin->Query<IPluginBeforeRender>());
    holder->afterTick    = COM::Ref<IPluginAfterTick>::Adopt(holder->plugin->Query<IPluginAfterTick>());

    const bool hasTick         = static_cast<bool>(holder->tick);
    const bool hasBeforeRender = static_cast<bool>(holder->beforeRender);
    const bool hasAfterTick    = static_cast<bool>(holder->afterTick);
    slot.state                 = std::move(holder);

    // A plugin reports in COM's vocabulary, and the slots carry it: the app's
    // phase plus the plugin's own code. A plugin that already wrote the reason
    // and answered SubsystemFailure stays quiet at the top; a concrete code is
    // news, and ExitStatus prints it.
    slot.start = [](void* state, ICapabilityHost& host) -> std::expected<void, AppFailure> {
        const auto res = static_cast<PluginHolder*>(state)->plugin->OnStart(&host);
        if (!res.HasValue()) {
            return std::unexpected(AppFailure::From(AppError::SubsystemFailure, res.Error()));
        }
        return {};
    };
    slot.stop = [](void* state, ICapabilityHost& host) { static_cast<PluginHolder*>(state)->plugin->OnStop(&host); };
    if (hasTick) {
        slot.tick = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
            const auto res = static_cast<PluginHolder*>(state)->tick->OnTick(&host, dt);
            if (!res.HasValue()) {
                return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
            }
            return {};
        };
    }
    if (hasBeforeRender) {
        slot.beforeRender = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
            const auto res = static_cast<PluginHolder*>(state)->beforeRender->OnBeforeRender(&host, dt);
            if (!res.HasValue()) {
                return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
            }
            return {};
        };
    }
    if (hasAfterTick) {
        slot.afterTick = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
            const auto res = static_cast<PluginHolder*>(state)->afterTick->OnAfterTick(&host, dt);
            if (!res.HasValue()) {
                return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
            }
            return {};
        };
    }
    return slot;
}

void App::AddPluginImpl(COM::Ref<IPlugin> plugin) {
    if (plugin) {
        _entries.push_back(LayerEntry {.slot = MakePluginSlot(std::move(plugin))});
    }
}

auto App::ExitStatus(const AppRunResult& result) -> int {
    if (result.has_value()) {
        return EXIT_SUCCESS;
    }
    // Nothing in App logs a failure it returns, and nothing marks one as already
    // written: every failure that reaches here carries its own detail, so this is
    // the one and only error line a failed run gets.
    std::println(stderr, "Error: {}", result.error());
    return EXIT_FAILURE;
}

auto App::ExitStatusForRun(
    const AppRunResult& result, const bool suppressDialogs, const std::optional<DeviceLostReport>& deviceLostReport
) -> int {
    const int status = ExitStatus(result);
    if (!result.has_value() && result.error().code == AppError::DeviceLost && !suppressDialogs &&
        deviceLostReport.has_value() && deviceLostReport->interactive) {
        const auto&       report = *deviceLostReport;
        const std::string title  = std::format("{} - Graphics Device Lost", report.appName);
        std::string       body   = std::format(
            "The graphics device was lost and could not continue.\n\nGPU: {}\n",
            report.gpuName.empty() ? std::string("Unknown") : report.gpuName
        );
        if (report.dumpWritten && !report.dumpPath.empty()) {
            body += std::format("Crash dump saved to: {}\n", report.dumpPath);
        } else if (report.customDumpSink) {
            body += "Crash dump data was forwarded to the application's crash sink.\n";
        }
        body += "\nTry updating your graphics driver or restarting the application.";
        ShowFatalErrorDialog(title, body);
    }
    return status;
}

namespace {

auto SeverityForLogLevel(const ZHLN::LogLevel level) noexcept -> LogSeverity {
    switch (level) {
        case ZHLN::LogLevel::Quiet:
            return LogSeverity::Off;
        case ZHLN::LogLevel::Moderate:
            return LogSeverity::Info;
        case ZHLN::LogLevel::Verbose:
            return LogSeverity::Debug;
    }
    return LogSeverity::Info;
}

// Host-side counterparts of what the engine used to do for itself. Both are
// deliberately forgiving about failure: a cache that cannot be read or written
// only costs the next run its warm start.
[[nodiscard]] auto LoadPipelineBinaries(const std::filesystem::path& path) -> std::vector<uint8_t> {
    constexpr uint64_t kMaxPipelineBinaryBytes = 64ull * 1024 * 1024;
    std::error_code    ec;
    const auto         size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > kMaxPipelineBinaryBytes) {
        return {};
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::vector<uint8_t> out(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size)) {
        return {};
    }
    return out;
}

// Write-then-rename, so a reader never sees a half-written file and the staging
// name carries the process id (parallel ztest shards share the path). The write
// is checked before the rename: a full disk must not atomically replace a good
// cache -- or an earlier crash dump -- with a truncated one.
auto SaveBytes(const std::filesystem::path& path, const std::span<const uint8_t> bytes) -> bool {
    if (bytes.empty() || path.empty()) {
        return false;
    }
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }
    const std::filesystem::path temp = std::filesystem::path(path).concat(std::format(".{}.tmp", GetPID()));
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            std::filesystem::remove(temp, ec);
            return false;
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return false;
    }
    return true;
}

struct CrashDumpState {
    std::filesystem::path path {};
    std::atomic<bool>     written {false};
};

// Crash-dump sink: the engine hands over bytes, the host holds the path and
// records whether a dump file was actually persisted on disk.
void WriteBlobToPath(const void* data, const uint64_t size, void* user) {
    auto* state = static_cast<CrashDumpState*>(user);
    if (data == nullptr || size == 0 || state == nullptr) {
        return;
    }
    if (SaveBytes(state->path, std::span<const uint8_t>(static_cast<const uint8_t*>(data), static_cast<size_t>(size)))) {
        state->written.store(true, std::memory_order_release);
    }
}

// Unnameable runtime runner: App moves all configuration into this private
// type at entry to RunConfigured() so nothing executing ever sees a public App
// object or can hold a back-pointer to it.
struct AppRunner {
    ILogger*                                         logger = nullptr;
    COM::Ref<ILoggerHub>                             ownedLogger;
    ZHLN::Clock*                                     clock = nullptr;
    std::vector<ILogger*>                            logSinks;
    std::vector<AppAccess::MountSpec>                mounts;
    COM::Ref<IAssetFileProvider>                     externalFiles;
    COM::Ref<IAssetImporters>                        externalImporters;
    COM::Ref<Host::HostAssets>                       assets;
    std::function<std::expected<void, AppFailure>()> prepare;
    AppAccess::EngineHook                            start;
    AppAccess::Update                                afterTick;
    using SystemInstaller = std::function<std::expected<void, AppFailure>(IEngine&, const void*)>;
    std::vector<AppAccess::EngineHook>               installers;
    std::vector<SystemInstaller>                     systemInstallers;
    std::vector<AppAccess::LayerEntry>               entries;
    AppAccess::PluginResolverFn                      resolvePlugins = nullptr;
    std::string                                      crashDumpPath;

    [[nodiscard]] auto EnsureLogger(const LogLevel level) noexcept -> ILogger* {
        if (logger != nullptr) {
            return logger;
        }
        if (!ownedLogger) {
            if (auto made = CreateLogger(level)) {
                ownedLogger = std::move(*made);
                for (ILogger* sink: logSinks) {
                    (void) ownedLogger->AddSink(sink);
                }
            }
        }
        return ownedLogger.Get();
    }
};

} // namespace

auto App::RunConfigured(
    App&&                            app,
    const EngineConfig&              config,
    const Update&                    update,
    uint32_t                         fpsLimit,
    std::vector<LayerSlot>           hostLayers,
    std::optional<DeviceLostReport>* outDeviceLost
) -> AppRunResult {
    // Move all state out of App immediately into the private runner; App is
    // empty from here on and no runtime code can ever touch it again.
    AppRunner runner {
        .logger            = app._logger,
        .ownedLogger       = {},
        .clock             = app._clock,
        .logSinks          = std::move(app._logSinks),
        .mounts            = std::move(app._mounts),
        .externalFiles     = std::move(app._externalFiles),
        .externalImporters = std::move(app._externalImporters),
        .assets            = {},
        .prepare           = std::move(app._prepare),
        .start             = std::move(app._start),
        .afterTick         = std::move(app._afterTick),
        .installers        = std::move(app._installers),
        .systemInstallers  = std::move(app._systemInstallers),
        .entries           = std::move(app._entries),
        .resolvePlugins    = std::exchange(app._resolvePlugins, nullptr),
        .crashDumpPath     = std::move(app._crashDumpPath),
    };
    app._logger = nullptr;
    app._clock  = nullptr;

    if (outDeviceLost != nullptr) {
        outDeviceLost->reset();
    }
    // The run's logger: the consumer-injected hub (App::Logger) when set,
    // otherwise the default hub owned by AppRunner, updated to honor this run's
    // config.logLevel.
    ILogger* runLog = runner.EnsureLogger(config.logLevel);
    if (runner.logger == nullptr && runner.ownedLogger) {
        runner.ownedLogger->SetMinSeverity(SeverityForLogLevel(config.logLevel));
    }
    // Leaf logging anywhere in this run resolves through the ambient
    // sink: the engine installs its hub at creation; before that, lines
    // go to the default (stderr) sink. No scoped install needed here.
    if (runner.prepare) {
        if (auto prepared = runner.prepare(); !prepared) {
            runner.entries.clear();
            runner.resolvePlugins = nullptr;
            return std::unexpected(prepared.error());
        }
    }

    // Plugin shared libraries outlive both runtime layer slots (COM::Ref
    // instances) and the engine so Release() executes while plugin text is
    // still mapped, and dlclose runs cleanly in reverse order on return.
    std::vector<SharedLibrary> pluginLibraries;
    auto                       closePluginLibraries = [&]() noexcept {
        while (!pluginLibraries.empty()) {
            pluginLibraries.back().Close();
            pluginLibraries.pop_back();
        }
    };

    // The host's asset context: created inside the private runner only when
    // external IAssetFileProvider / IAssetImporters were not both injected.
    if (!runner.externalFiles || !runner.externalImporters) {
        runner.assets = Host::HostAssets::Create();
        if (!runner.assets) {
            runner.entries.clear();
            runner.resolvePlugins = nullptr;
            closePluginLibraries();
            return std::unexpected(AppFailure(AppError::AssetContextFailed));
        }
        for (const auto& mount: runner.mounts) {
            if (mount.isPak) {
                const auto mounted = runner.assets->MountPak(std::string_view(mount.hostPath));
                if (!mounted) {
                    ZHLN::Log<ZHLN::LogSeverity::Error>(runLog, "App::MountPak '{}' failed: {}", mount.hostPath, COM::FormatError(mounted.Error()));
                }
            } else {
                const auto mounted =
                    runner.assets->MountDirectory(std::string_view(mount.hostPath), std::string_view(mount.virtualPrefix), mount.caseInsensitive);
                if (!mounted) {
                    ZHLN::Log<ZHLN::LogSeverity::Error>(
                        runLog, "App::MountDirectory '{}' failed: {}", mount.hostPath, COM::FormatError(mounted.Error())
                    );
                }
            }
        }
    } else if (!runner.mounts.empty()) {
        ZHLN::Log<ZHLN::LogSeverity::Warning>(
            runLog, "App: ignoring {} mount(s) because external IAssetFileProvider and IAssetImporters were injected.", runner.mounts.size()
        );
    }
    runner.mounts.clear();

    auto buildWireNodes = [](const std::vector<StoredChainNode>& chain) -> std::vector<COM::ChainInNode> {
        std::vector<COM::ChainInNode> wireNodes(chain.size());
        for (size_t i = 0; i < chain.size(); ++i) {
            const auto& src = chain[i];
            wireNodes[i]    = COM::ChainInNode {
                .sType      = src.sType,
                .layoutHash = src.layoutHash,
                .size       = src.size,
                .reserved   = 0,
                .data       = src.hasPayload ? static_cast<const void*>(src.payload.data()) : nullptr,
                .pNext      = (i + 1 < chain.size()) ? &wireNodes[i + 1] : nullptr,
            };
        }
        return wireNodes;
    };

    // `libraryStemOverride` names a manifest-resolved library to load; when empty
    // `req.spec` is used directly (a file path or a manifest-less plugin name).
    auto instantiatePlugin = [&](const PluginRequest& req, std::string_view libraryStemOverride,
                                 std::vector<LayerSlot>& outSlots) -> std::expected<bool, AppFailure> {
        if (req.invalidChain) {
            return std::unexpected(AppFailure(AppError::PluginChainTooDeep, std::string(req.spec)));
        }
        const bool useOverride = !libraryStemOverride.empty();
        auto opened = OpenPluginLibrary(
            useOverride ? libraryStemOverride : std::string_view(req.spec),
            req.required,
            runLog,
            !useOverride
        );
        if (!opened) {
            return std::unexpected(opened.error());
        }
        if (!opened->has_value()) {
            return false;
        }
        // The library arrives open, already having said where it came from.
        SharedLibrary library = std::move(**opened);
        const auto factory = COM::ResolveVerifiedSymbol<&COM::CreatePlugin>(library);
        if (factory == nullptr) {
            if (COM::ResolveSymbol<&COM::CreatePlugin>(library) != nullptr) {
                return std::unexpected(AppFailure(AppError::PluginAbiMismatch, std::string(req.spec)));
            }
            return std::unexpected(AppFailure(AppError::PluginSymbolMissing, std::string(req.spec)));
        }

        auto                    wireNodes = buildWireNodes(req.chain);
        const COM::ChainInNode* head      = wireNodes.empty() ? nullptr : wireNodes.data();

        auto created = CreatePluginFrom(factory, head, runLog);
        if (!created) {
            // The factory answers in COM's protocol vocabulary. A chain it refuses
            // and an ABI witness it rejects are plugin verdicts, not a subsystem
            // failure, so they keep their own AppError -- and the protocol's word
            // travels as the cause, still typed, with the spec beside it.
            const auto refused = ErrorSummary::Of(created.error());
            switch (created.error()) {
                case COM::Error::UnsupportedExtension:
                case COM::Error::DuplicateExtension:
                case COM::Error::NullArgument:
                case COM::Error::InvalidArgument:
                    return std::unexpected(AppFailure(AppError::PluginChainRejected, refused, std::string(req.spec)));
                case COM::Error::LayoutMismatch:
                    return std::unexpected(AppFailure(AppError::PluginAbiMismatch, refused, std::string(req.spec)));
                default: return std::unexpected(AppFailure(AppError::PluginChainRejected, refused, std::string(req.spec)));
            }
        }
        pluginLibraries.push_back(std::move(library));
        outSlots.push_back(MakePluginSlot(std::move(*created)));
        return true;
    };

    // Keep the Engine lifetime inside the shared process/task scope.
    ProcessScope           process;
    auto                   entries        = std::move(runner.entries);
    const PluginResolverFn resolvePlugins = std::exchange(runner.resolvePlugins, nullptr);
    runner.entries.clear();

    // --- Plugin discovery, dependency ordering and loading ------------------
    // Manifest discovery and dependency resolution run only when at least one
    // named plugin was requested (via LoadPlugin() or CLI --plugin). Explicit
    // path specs and manifest-less or unknown names load directly.
    auto IsPathSpec = [](std::string_view spec) -> bool {
        return spec.find_first_of("/\\") != std::string_view::npos;
    };

    struct PendingPlugin {
        PluginRequest         req;
        std::string           libraryStem;  // empty ⇒ load req.spec directly
        std::filesystem::path manifestPath; // empty when synthesized or direct
        bool                  hotReload = false;
    };

    std::vector<std::string>                       registryNames;
    std::unordered_map<std::string, PluginRequest> configuredReqs;
    for (const auto& entry: entries) {
        if (!entry.isPlugin) continue;
        if (!IsPathSpec(entry.plugin.spec)) {
            registryNames.push_back(entry.plugin.spec);
            configuredReqs.try_emplace(entry.plugin.spec, entry.plugin);
        }
    }

    std::vector<ResolvedPlugin>     loadOrder;
    std::unordered_set<std::string> knownNames;
    if (!registryNames.empty() && resolvePlugins != nullptr) {
        auto resolved = resolvePlugins(registryNames);
        if (!resolved) {
            return std::unexpected(std::move(resolved.error()));
        }
        loadOrder = std::move(resolved->loadOrder);
        knownNames.reserve(resolved->knownNames.size());
        for (auto& name: resolved->knownNames) {
            knownNames.insert(std::move(name));
        }
    }

    struct HotReloadPlugin {
        std::string                     libraryStem;
        std::filesystem::path           manifestPath;
        std::filesystem::file_time_type lastWrite;
        PluginRequest                   request;
        size_t                          layerIndex   = 0;
        size_t                          libraryIndex = 0;
    };
    std::vector<LayerSlot> layers;
    layers.reserve(entries.size());

    std::vector<HotReloadPlugin> hotReloadPlugins;

    auto loadOne = [&](const PendingPlugin& pp) -> std::expected<void, AppFailure> {
        auto loaded = instantiatePlugin(pp.req, pp.libraryStem, layers);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        if (!*loaded) {
            return {}; // optional plugin not found on disk; skipped cleanly
        }
        if (pp.hotReload && !pp.libraryStem.empty() && !pp.manifestPath.empty()) {
            std::error_code mtimeEc;
            const auto      mtime = std::filesystem::last_write_time(pp.manifestPath, mtimeEc);
            if (!mtimeEc) {
                hotReloadPlugins.push_back(HotReloadPlugin {
                    .libraryStem  = pp.libraryStem,
                    .manifestPath = pp.manifestPath,
                    .lastWrite    = mtime,
                    .request      = pp.req,
                    .layerIndex   = layers.size() - 1,
                    .libraryIndex = pluginLibraries.size() - 1,
                });
            }
        }
        return {};
    };

    // A plugin name → its entry in `loadOrder`, for prerequisite-only loading
    // that preserves `entries` order for non-plugin layers.
    std::unordered_map<std::string, size_t> loadOrderIndex;
    loadOrderIndex.reserve(loadOrder.size());
    for (size_t i = 0; i < loadOrder.size(); ++i) {
        loadOrderIndex.emplace(loadOrder[i].name, i);
    }

    std::unordered_set<std::string> loadedNames;
    loadedNames.reserve(loadOrder.size());

    auto loadResolved = [&](this auto&& self, std::string_view name, const PluginRequest* explicitReq) -> std::expected<void, AppFailure> {
        const std::string key(name);
        if (loadedNames.contains(key)) {
            return {};
        }
        auto it = loadOrderIndex.find(key);
        if (it == loadOrderIndex.end()) {
            return std::unexpected(AppFailure(AppError::PluginNotFound, std::string(name)));
        }
        const ResolvedPlugin& entry = loadOrder[it->second];
        // Load only this plugin's prerequisites first so unrelated plugins
        // stay in their registered `entries` positions relative to C++ layers.
        for (const auto& dep: entry.before) {
            if (!loadedNames.contains(dep)) {
                if (auto depLoaded = self(dep, nullptr); !depLoaded) {
                    return depLoaded;
                }
            }
        }
        if (!loadedNames.insert(entry.name).second) {
            return {};
        }
        PluginRequest req {.spec = entry.name, .required = true};
        if (explicitReq != nullptr) {
            req = *explicitReq;
        } else if (auto cfgIt = configuredReqs.find(entry.name); cfgIt != configuredReqs.end()) {
            req = cfgIt->second;
        }
        PendingPlugin pp {
            .req          = std::move(req),
            .libraryStem  = entry.libraryStem,
            .manifestPath = entry.manifestPath,
            .hotReload    = entry.hotReload,
        };
        return loadOne(pp);
    };

    // App guarantees core asset services ("assets") as a strict invariant:
    // load it first with required = true before any user layer starts, without
    // baking zahlen_assets into host binaries. When the caller passed "assets"
    // (or a custom *plugin_assets* library), honor its request (including any
    // custom config chain) while keeping it required. When no other named
    // plugin was requested, open "assets" directly without invoking the
    // manifest registry ("assets" has no dependencies, so argument-free
    // App::Main() stays free of manifest discovery).
    if (auto it = std::ranges::find_if(entries, [](const LayerEntry& entry) {
            return entry.isPlugin &&
                   (entry.plugin.spec == "assets" || entry.plugin.spec.find("plugin_assets") != std::string::npos);
        });
        it != entries.end()) {
        PluginRequest req = it->plugin;
        req.required      = true;
        const auto loaded = (!IsPathSpec(req.spec) && knownNames.contains(req.spec))
                                ? loadResolved(req.spec, &req)
                                : loadOne(PendingPlugin {.req = std::move(req)});
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        loadedNames.insert(it->plugin.spec);
        loadedNames.insert("assets");
    } else {
        const auto loaded = loadOrderIndex.contains("assets")
                                ? loadResolved("assets", nullptr)
                                : loadOne(PendingPlugin {.req = PluginRequest {.spec = "assets", .required = true}});
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        loadedNames.insert("assets");
    }

    // Process `entries` in order so non-plugin layers keep their position
    // relative to plugins. Registry plugins load their required dependencies
    // (from `loadOrder`) before themselves.
    // Move the live C++ layer out of App: `layers` becomes its sole owner, so
    // layers.clear() (below, while the engine and ProcessScope are alive)
    // destroys it and any COM references it owns. App keeps no live layer.
    for (auto& entry: entries) {
        if (!entry.isPlugin) {
            layers.push_back(std::move(entry.slot));
            continue;
        }
        if (loadedNames.contains(entry.plugin.spec)) {
            continue; // already loaded as a dependency of an earlier plugin
        }
        if (!IsPathSpec(entry.plugin.spec) && knownNames.contains(entry.plugin.spec)) {
            if (auto loaded = loadResolved(entry.plugin.spec, &entry.plugin); !loaded) {
                return std::unexpected(loaded.error());
            }
            continue;
        }
        // Direct path spec or unknown name: load directly without the registry.
        PendingPlugin pp {.req = entry.plugin};
        if (auto loaded = loadOne(pp); !loaded) {
            return std::unexpected(loaded.error());
        }
        loadedNames.insert(entry.plugin.spec);
    }

    // Load any remaining resolved registry plugins (such as dependencies pulled
    // in by the resolver).
    for (const auto& entry: loadOrder) {
        if (loadedNames.contains(entry.name)) {
            continue;
        }
        if (auto loaded = loadResolved(entry.name, nullptr); !loaded) {
            return std::unexpected(loaded.error());
        }
    }

    // Non-plugin layers were already pushed above in `entries` order.

    // The engine owns no filesystem. The two paths it used to hard-code are host
    // policy now, and deliberately the same ones (CacheDir()/pipeline_cache.bin
    // and CacheDir()/gpu_crash_dump.bin) so an existing cache and dump still
    // resolve. Crash dumps are pushed -- a device fault happens inside the engine,
    // possibly while the device is being torn down -- while the pipeline cache is
    // pulled below, because the host decides when the engine goes away. Both
    // paths outlive the engine.
    const std::filesystem::path hostCacheDir = FS::Paths::CacheDir();
    CrashDumpState              crashDumpState {
                     .path = runner.crashDumpPath.empty() ? hostCacheDir / "gpu_crash_dump.bin" : std::filesystem::path(runner.crashDumpPath),
    };
    const bool                  usingDefaultDumpSink = (config.crashDumpSink == nullptr);
    const std::filesystem::path hostPipelinePath     = hostCacheDir / "pipeline_cache.bin";
    std::vector<uint8_t>        hostPipelineBytes;
    EngineConfig                hostConfig = config;
    if (usingDefaultDumpSink) {
        hostConfig.crashDumpSink     = &WriteBlobToPath;
        hostConfig.crashDumpSinkUser = &crashDumpState;
    }
    if (hostConfig.enablePipelineBinaries && hostConfig.initialPipelineBinaryData.empty()) {
        hostPipelineBytes                    = LoadPipelineBinaries(hostPipelinePath);
        hostConfig.initialPipelineBinaryData = hostPipelineBytes;
    }

    auto created = CreateEngine(hostConfig, runLog);
    if (!created) {
        // Nothing below wrote this down: a concrete COM code is news, and an
        // erased one (SubsystemFailure) was written by the bridge that erased it.
        // Either way ExitStatus is the single line.
        layers.clear();
        closePluginLibraries();
        return std::unexpected(AppFailure::From(AppError::SubsystemFailure, created.error()));
    }
    COM::Ref<IEngine>        engine            = std::move(*created);
    const GraphicsDeviceInfo initialDeviceInfo = engine->Graphics()->GetDeviceInfo();
    const std::string        gpuName(std::string_view(initialDeviceInfo.gpuName));
    const PresentationMode   presentationMode  = initialDeviceInfo.presentationMode;
    const std::string        appName(std::string_view(hostConfig.appName));
    bool                     deviceLost        = false;
    const auto               makeDeviceLostFailure = [&](const FramePipelineError err) -> AppFailure {
        std::string subject = std::format("gpu={}", gpuName.empty() ? std::string("unknown") : gpuName);
        if (usingDefaultDumpSink && crashDumpState.written.load(std::memory_order_acquire)) {
            subject += std::format(", dump={}", crashDumpState.path.string());
        } else if (!usingDefaultDumpSink) {
            subject += ", dump=custom-sink";
        }
        return AppFailure(AppError::DeviceLost, ErrorSummary::Of(err), std::move(subject));
    };

    auto pipeline = engine.cast<IFramePipeline>();
    if (!pipeline) {
        // No plugin was involved: the engine came up without the capability the
        // host stages frames through.
        layers.clear();
        pipeline = {};
        engine   = {};
        closePluginLibraries();
        return std::unexpected(AppFailure(AppError::FramePipelineMissing));
    }

    // Publish host-owned services on the engine's generic COM registry before
    // any installer or plugin layer OnStart queries them.
    if (IServiceRegistry* services = engine->Services(); services != nullptr) {
        IAssetFileProvider* filesSvc = runner.externalFiles ? runner.externalFiles.Get() : runner.assets->Files();
        IAssetImporters*    impsSvc  = runner.externalImporters ? runner.externalImporters.Get() : runner.assets->Importers();
        const auto          regFiles = services->Register<IAssetFileProvider>(filesSvc);
        const auto          regImps  = regFiles.HasValue()
                                           ? services->Register<IAssetImporters>(impsSvc)
                                           : COM::Result<uint64_t, ServiceRegistryError>(regFiles.Error());
        if (!regImps.HasValue()) {
            ILogger::Error(runLog, "Failed to register host asset services: {}.", COM::FormatError(regImps.Error()));
            services->ClearServices();
            layers.clear();
            pipeline = {};
            engine   = {};
            closePluginLibraries();
            return std::unexpected(AppFailure(AppError::AssetContextFailed));
        }
    }

    // Append App::AfterTick before any trailing CLI host layers so user
    // post-frame callbacks observe the final frame before --capture or --frames
    // closes the engine.
    if (runner.afterTick) {
        layers.push_back(MakeLayerSlot<AfterTickCallbackLayer>(std::move(runner.afterTick)));
        runner.afterTick = {};
    }
    for (auto& hostLayer: hostLayers) {
        layers.push_back(std::move(hostLayer));
    }

    // A headless run has no window host to focus.
    if (auto* windowHost = engine->WindowHost()) {
        windowHost->FocusWindow(windowHost->PrimaryWindow());
    }
    std::optional<AppFailure> frameError;
    const uint8_t             appSystemsOwner = 0;
    for (const auto& install: runner.installers) {
        if (const auto installed = install(*engine.Get()); !installed) {
            frameError = installed.error();
            break;
        }
        if (!engine->IsRunning()) {
            break;
        }
    }
    if (!frameError && engine->IsRunning()) {
        for (const auto& installSystem: runner.systemInstallers) {
            if (const auto installed = installSystem(*engine.Get(), &appSystemsOwner); !installed) {
                frameError = installed.error();
                break;
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
    }

    size_t enteredLayers = 0;
    if (!frameError && engine->IsRunning()) {
        for (const auto& layer: layers) {
            if (layer.isPlugin) {
                // A plugin joins the stop list only once its OnStart has
                // returned success. IPlugin promises that a failed OnStart is
                // not followed by OnStop, and plugins act on that: AssetsPlugin
                // undoes its own partial registration inside OnStart, so
                // stopping it again would tear down what it already released.
                if (layer.start != nullptr) {
                    if (const auto started = layer.start(layer.state.get(), *engine.Get()); !started) {
                        frameError = started.error();
                        break;
                    }
                }
                ++enteredLayers;
            } else {
                ++enteredLayers; // failed Start may own partial resources needing Stop
                if (layer.start != nullptr) {
                    if (const auto started = layer.start(layer.state.get(), *engine.Get()); !started) {
                        frameError = started.error();
                        break;
                    }
                }
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
    }
    if (!frameError && engine->IsRunning() && runner.start) {
        if (const auto started = runner.start(*engine.Get()); !started) {
            frameError = started.error();
        }
    }

    FramePacer       pacer(fpsLimit);
    ZHLN::Clock      defaultClock({.maxDeltaTime = 0.1f});
    ZHLN::Clock&     frameClock = runner.clock != nullptr ? *runner.clock : defaultClock;
    Clock::TimePoint lastWall   = Clock::SteadyClock::now();
    // Hot-reload loop: each frame, check whether a hot-reload plugin's manifest
    // changed on disk. If so, stop its layer, unload the old library and load
    // the new one in place, keeping the engine and all other layers running.
    while (!frameError && engine->IsRunning()) {
        for (auto& hr: hotReloadPlugins) {
            std::error_code ec;
            const auto      mtime = std::filesystem::last_write_time(hr.manifestPath, ec);
            if (ec || mtime == hr.lastWrite) {
                continue;
            }
            ICapabilityHost& hostRef = *engine.Get();
            auto&            slot    = layers[hr.layerIndex];
            auto&            lib     = pluginLibraries[hr.libraryIndex];

            // Build and start the replacement *before* touching the running
            // one. Every failure below leaves the old plugin exactly as it was:
            // still started, still ticked this frame, its library still mapped.
            // The half-built replacement is destroyed on the way out and has
            // never seen a frame, so a reload that cannot complete costs a log
            // line rather than the plugin.
            // shadowCopy: the previous image is still mapped and still running,
            // so this must be a private copy of the rebuilt file, not a second
            // handle to the image already in memory.
            auto reopened = OpenPluginLibrary(hr.libraryStem, true, runLog, false, true);
            if (!reopened || !reopened->has_value()) {
                ILogger::Error(runLog, "Hot reload failed to reopen plugin '{}'.", hr.libraryStem);
                hr.lastWrite = mtime;
                continue;
            }
            SharedLibrary replacement = std::move(**reopened);
            const auto    factory     = COM::ResolveVerifiedSymbol<&COM::CreatePlugin>(replacement);
            if (factory == nullptr) {
                ILogger::Error(runLog, "Hot-reloaded plugin '{}' has an incompatible factory ABI.", hr.libraryStem);
                replacement.Close();
                hr.lastWrite = mtime;
                continue;
            }
            auto                    wireNodes = buildWireNodes(hr.request.chain);
            const COM::ChainInNode* head      = wireNodes.empty() ? nullptr : wireNodes.data();
            auto                    recreated = CreatePluginFrom(factory, head, runLog);
            if (!recreated) {
                ILogger::Error(runLog, "Hot-reloaded plugin '{}' failed to initialize: {}.", hr.libraryStem, recreated.error());
                replacement.Close();
                hr.lastWrite = mtime;
                continue;
            }
            auto replacementSlot = MakePluginSlot(std::move(*recreated));
            if (replacementSlot.start != nullptr) {
                if (const auto started = replacementSlot.start(replacementSlot.state.get(), hostRef); !started) {
                    // The new plugin could not start. It is destroyed here,
                    // without ever being ticked, and the running one never
                    // learned that anything happened.
                    ILogger::Error(runLog, "Hot-reloaded plugin '{}' failed to start: {}.", hr.libraryStem, started.error());
                    replacementSlot = {};
                    replacement.Close();
                    hr.lastWrite = mtime;
                    continue;
                }
            }

            // The replacement is running. Only now is the old one stopped, and
            // its instance is released before its library is unmapped.
            if (slot.stop != nullptr) {
                slot.stop(slot.state.get(), hostRef);
            }
            // OnStop is expected to unregister everything the plugin registered.
            // These calls cost nothing when it did, and when it did not they
            // clear what it left behind before the instance is released and the
            // registry could hand a dangling pointer to a system. They see the
            // IPlugin pointer, which is the address a plugin that registers
            // with `this` passes as its owner tag.
            const void* owner = static_cast<const PluginHolder*>(slot.state.get())->plugin.Get();
            if (auto* services = engine->Services()) {
                services->UnregisterOwner(owner);
            }
            if (auto* scheduler = engine->Scheduler()) {
                scheduler->UnregisterOwner(owner);
            }
            slot = std::move(replacementSlot);
            lib.Close();
            lib = std::move(replacement);
            hr.lastWrite = mtime;
            ILogger::Info(runLog, "Hot-reloaded plugin '{}'.", hr.libraryStem);
        }

        const auto frameStart = FramePacer::BeginFrame();
        ProcessScope::PollCrashes(engine.Get());
        engine->ProcessEvents();
        if (!engine->IsRunning()) {
            break;
        }

        const Clock::TimePoint     now     = Clock::SteadyClock::now();
        const auto                 wallDt  = static_cast<float>(std::chrono::duration<double>(now - lastWall).count());
        lastWall                           = now;
        const auto                 pacing  = engine->Graphics()->PacedDeltaTime();
        const std::optional<float> pacedDt = pacing.HasValue() ? std::optional<float>(pacing.Value()) : std::nullopt;
        const float                dt      = frameClock.Advance(pacer.SelectDelta(wallDt, pacedDt));
        for (const auto& layer: layers) {
            if (layer.tick != nullptr) {
                if (const auto updated = layer.tick(layer.state.get(), *engine.Get(), dt); !updated) {
                    frameError = updated.error();
                    break;
                }
                if (!engine->IsRunning()) {
                    break;
                }
            }
        }
        if (frameError || !engine->IsRunning()) {
            break;
        }
        if (update) {
            if (auto updated = update(*engine.Get(), dt); !updated) {
                frameError = updated.error();
                break;
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
        if (auto advanced = pipeline->AdvanceFrame(dt); !advanced.HasValue()) {
            // FrameFailure wrote the erased case where it erased it; a concrete
            // FramePipelineError (FrameInProgress, InvalidDeltaTime, DeviceLost)
            // is carried, because this is the first place that sees it.
            if (advanced.Error() == FramePipelineError::DeviceLost) {
                deviceLost = true;
                frameError = makeDeviceLostFailure(advanced.Error());
            } else {
                frameError = AppFailure::From(AppError::FrameTickFailed, advanced.Error());
            }
            break;
        }
        for (const auto& layer: layers) {
            if (layer.beforeRender != nullptr) {
                if (const auto result = layer.beforeRender(layer.state.get(), *engine.Get(), dt); !result) {
                    frameError = result.error();
                    break;
                }
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
        if (frameError || !engine->IsRunning()) {
            pipeline->CancelFrame();
            break;
        }
        if (auto finished = pipeline->FinishFrame(); !finished.HasValue()) {
            if (finished.Error() == FramePipelineError::DeviceLost) {
                deviceLost = true;
                frameError = makeDeviceLostFailure(finished.Error());
            } else {
                frameError = AppFailure::From(AppError::FrameTickFailed, finished.Error());
            }
            break;
        }
        for (const auto& layer: layers) {
            if (layer.afterTick != nullptr) {
                if (const auto after = layer.afterTick(layer.state.get(), *engine.Get(), dt); !after) {
                    frameError = after.error();
                    break;
                }
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
        if (frameError || !engine->IsRunning()) {
            break;
        }
        pacer.EndFrame(frameStart, pacedDt);
    }

    // A fatal device loss can already be latched when the loop exits without
    // finishing a frame (for example failed RecreateGraphicsDevice or
    // ProvokeDeviceLost, or a canceled frame after a frame-boundary loss).
    // When no frame is pending, FinishFrame() is a side-effect-free refusal:
    // NoPendingFrame if healthy, DeviceLost if lost.
    if (!deviceLost && !pipeline->FramePending()) {
        if (const auto probe = pipeline->FinishFrame();
            !probe.HasValue() && probe.Error() == FramePipelineError::DeviceLost) {
            deviceLost = true;
            frameError = makeDeviceLostFailure(FramePipelineError::DeviceLost);
        }
    }
    if (!deviceLost && frameError &&
        (frameError->cause == ErrorSummary::Of(COM::Error::DeviceLost) ||
         frameError->cause == ErrorSummary::Of(FramePipelineError::DeviceLost))) {
        deviceLost = true;
        frameError = makeDeviceLostFailure(FramePipelineError::DeviceLost);
    }

    // Stop entered layers in reverse order while engine and ProcessScope live,
    // then destroy plugin instances before unloading their shared libraries.
    for (const auto& layer: std::ranges::reverse_view(std::span(layers).first(enteredLayers))) {
        if (layer.stop != nullptr) {
            layer.stop(layer.state.get(), *engine.Get());
        }
    }
    layers.clear();

    if (auto* scheduler = engine->Scheduler()) {
        scheduler->UnregisterOwner(&appSystemsOwner);
    }

    // Release any remaining service registrations in reverse registration order
    // while plugin DSOs and the engine are still alive (before ~Engine and dlclose).
    if (IServiceRegistry* services = engine->Services(); services != nullptr) {
        services->ClearServices();
    }

    // Pull, not push: the binaries are a cache, and the host is the one deciding
    // that the engine ends here, so it takes them now instead of being called
    // back from the destructor.
    if (!deviceLost && hostConfig.enablePipelineBinaries) {
        if (const auto binaries = engine->Graphics()->PipelineBinaryData(); binaries && !binaries->empty()) {
            (void)SaveBytes(hostPipelinePath, *binaries);
        }
    }

    runner.installers.clear();
    runner.systemInstallers.clear();
    entries.clear();
    runner.start = {};
    runner.afterTick = {};
    runner.prepare = {};
    pipeline = {};
    engine   = {};
    closePluginLibraries();

    if (deviceLost && outDeviceLost != nullptr) {
        *outDeviceLost = DeviceLostReport {
            .appName        = appName.empty() ? std::string("Zahlen Engine") : appName,
            .gpuName        = gpuName,
            .dumpPath       = crashDumpState.path.string(),
            .dumpWritten    = usingDefaultDumpSink && crashDumpState.written.load(std::memory_order_acquire),
            .customDumpSink = !usingDefaultDumpSink,
            .interactive    = CanShowFatalErrorDialog(hostConfig.headless, presentationMode == PresentationMode::OffscreenOnly),
        };
    }

    if (frameError) {
        return std::unexpected(*frameError);
    }
    return AppExitReason::UserClosed;
}

} // namespace ZHLN
