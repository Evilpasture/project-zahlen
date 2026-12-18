// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Screenshot/Screenshot.hpp>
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
#include <Zahlen/Core/Reflection/Annotations.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <FileSystem/Paths.hpp>
#include <App/HostAssets.hpp>
#include <App/HostRunner.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Log.hpp>
#include <App/PluginManifestRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <Zahlen/Core/Platform.hpp>
#include <cstdlib>
#include <cstring>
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

namespace {

struct BuiltinHostOptions {
    uint32_t frames                  ZHLN_ANNOTATION(Description<"Close after this many completed frames (0: unlimited)"> {})               = 0;
    std::string capture              ZHLN_ANNOTATION(Description<"Capture a PNG after --frames completed frames (default: 1) and exit"> {}) = {};
    std::vector<std::string> plugin  ZHLN_ANNOTATION(Description<"Load an IAppLayer shared library plugin (repeatable)"> {})                = {};
};

struct FrameLimitLayer {
    uint32_t limit = 0;

    void AfterTick(IEngine& engine) const noexcept {
        if (engine.CurrentFrame() >= limit) {
            engine.RequestClose();
        }
    }
};

struct CliCaptureLayer {
    Screenshot::CaptureLayer    capture;
    std::string                 path;
    Screenshot::CaptureOutcome* outcome = nullptr;

    CliCaptureLayer(std::string outputPath, uint32_t afterFrames, Screenshot::CaptureOutcome& out)
        : capture(outputPath, afterFrames, out), path(std::move(outputPath)), outcome(&out) {
    }

    void Start(IEngine& engine) noexcept {
        capture.Start(engine);
    }

    void AfterTick(IEngine& engine) {
        capture.AfterTick(engine);
        if (outcome->Succeeded()) {
            LoggerView {engine.Logger()}.Info(
                "Wrote {}x{} PNG '{}' (mean luma {}).", outcome->extent.width, outcome->extent.height, path, outcome->metrics.meanLuma
            );
        }
    }
};

struct AfterTickCallbackLayer {
    std::function<std::expected<void, AppFailure>(IEngine&, float)> callback;

    auto AfterTick(IEngine& engine, float dt) -> std::expected<void, AppFailure> {
        return callback(engine, dt);
    }
};

[[nodiscard]] auto DefaultPluginSearchDirs() -> std::vector<std::filesystem::path> {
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

// The host's view of a plugin load: an open library, nothing at all, or a
// failure. `std::expected<bool, AppFailure>` could not say which of "loaded" and
// "not found but optional" was which without a comment.
[[nodiscard]] auto OpenPluginLibrary(
    std::string_view spec,
    bool             required,
    ILogger*    logger,
    bool             useDefaultStemPrefix = true
) -> std::expected<std::optional<SharedLibrary>, AppFailure> {
    // One view for the whole function: the null check, the channel and the
    // severity all live in the wrapper instead of in every call.
    const LoggerView log {logger};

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
            return std::unexpected(AppFailure(AppError::PluginNotFound, std::string(spec)));
        }
        return std::nullopt;
    }
    // Debug, not Info: the resolved path is what a human needs when a plugin
    // turns out to be the wrong build, and nothing needs it otherwise.
    log.Debug("Loaded plugin library '{}' from '{}'.", spec, (*opened)->path.string());
    return std::optional<SharedLibrary> {std::move((*opened)->library)};
}
} // namespace

// --- App's host asset context -------------------------------------------------
//
// The one object in the process that touches a filesystem, defined here so that
// App.hpp can name the two interfaces it hands out and nothing else. It is the
// same ZHLN::Host::HostAssets a raw main() or a test fixture builds for itself;
// App just owns one so that a host written against the application facade never
// has to hold a second copy of the same mounts and the same registry.

struct App::AssetContextImpl {
    COM::Ref<Host::HostAssets> assets;
};

auto App::AssetContext() noexcept -> AssetContextImpl* {
    if (_assets != nullptr) {
        return _assets->assets ? _assets.get() : nullptr;
    }
    // Remembered either way: a failed creation must not be retried on every
    // Files()/Importers() call, and Run() reports it as the run's error
    // through the null context it then observes.
    auto context = std::make_shared<AssetContextImpl>();
    context->assets = Host::HostAssets::Create();
    _assets = std::move(context);
    return _assets->assets ? _assets.get() : nullptr;
}

auto App::Files() noexcept -> IAssetFileProvider* {
    const auto* context = AssetContext();
    return context != nullptr ? context->assets->Files() : nullptr;
}

auto App::Importers() noexcept -> IAssetImporters* {
    const auto* context = AssetContext();
    return context != nullptr ? context->assets->Importers() : nullptr;
}

auto App::MountPak(std::string_view pakPath) -> App& {
    const auto* context = AssetContext();
    if (context == nullptr) {
        return *this;
    }
    const auto mounted = context->assets->MountPak(pakPath);
    if (!mounted) {
        // The provider answers in its own vocabulary now (NotFound, MountFailed,
        // BadArchive...), so the code is the whole story: no cause was erased, so
        // no line was written below, and this is the one line it gets.
        kLog.Error("App::MountPak '{}' failed: {}", pakPath, COM::FormatError(mounted.Error()));
    }
    return *this;
}

auto App::MountDirectory(std::string_view hostPath, std::string_view virtualPrefix, bool caseInsensitive) -> App& {
    const auto* context = AssetContext();
    if (context == nullptr) {
        return *this;
    }
    const auto mounted = context->assets->MountDirectory(hostPath, virtualPrefix, caseInsensitive);
    if (!mounted) {
        kLog.Error("App::MountDirectory '{}' failed: {}", hostPath, COM::FormatError(mounted.Error()));
    }
    return *this;
}

auto App::LoadPrefab(IEngine& engine, std::string_view virtualPath) -> std::expected<uint64_t, AppFailure> {
    const auto* context = AssetContext();
    if (context == nullptr) {
        return std::unexpected(AppFailure(AppError::AssetContextFailed));
    }
    IServiceRegistry* services = engine.Services();
    const auto             library  = services != nullptr ? services->Query<IAssetLibrary>() : COM::Ref<IAssetLibrary> {};
    if (!library) {
        return std::unexpected(AppFailure(AppError::AssetContextFailed));
    }
    const auto loaded = context->assets->LoadPrefab(library.Get(), engine.Graphics(), engine.Simulation(), virtualPath);
    if (!loaded.HasValue()) {
        // The importer seam hands over its own vocabulary (FileNotFound,
        // MalformedAsset, UnsupportedOptions...) but not the path it was reading,
        // so the code is the cause and the path is the subject. Without the second
        // half the run would print "a file is missing" and name no file, and
        // without the first it would name the file and forget why it was refused.
        return std::unexpected(AppFailure(
            AppError::AssetLoadFailed, ErrorSummary::Of(loaded.Error()), std::string(virtualPath)
        ));
    }
    return loaded.Value();
}

auto App::MakePluginSlot(COM::Ref<IAppLayer> plugin) -> LayerSlot {
    using Holder = COM::Ref<IAppLayer>;
    LayerSlot slot;
    if (!plugin) {
        return slot;
    }
    slot.state = std::make_shared<Holder>(std::move(plugin));
    // A plugin layer reports in COM's vocabulary, and the four slots carry it:
    // the app's phase plus the plugin's own code. A plugin that already wrote the
    // reason and answered SubsystemFailure stays quiet at the top; a concrete
    // code is news, and ExitStatus prints it.
    slot.start = [](void* state, IEngine& engine) -> std::expected<void, AppFailure> {
        const auto res = (*static_cast<Holder*>(state))->OnStart(&engine);
        if (!res.HasValue()) {
            return std::unexpected(AppFailure::From(AppError::SubsystemFailure, res.Error()));
        }
        return {};
    };
    slot.tick = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
        const auto res = (*static_cast<Holder*>(state))->OnTick(&engine, dt);
        if (!res.HasValue()) {
            return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
        }
        return {};
    };
    slot.beforeRender = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
        const auto res = (*static_cast<Holder*>(state))->OnBeforeRender(&engine, dt);
        if (!res.HasValue()) {
            return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
        }
        return {};
    };
    slot.afterTick = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
        const auto res = (*static_cast<Holder*>(state))->OnAfterTick(&engine, dt);
        if (!res.HasValue()) {
            return std::unexpected(AppFailure::From(AppError::FrameTickFailed, res.Error()));
        }
        return {};
    };
    slot.stop = [](void* state, IEngine& engine) { (*static_cast<Holder*>(state))->OnStop(&engine); };
    return slot;
}

auto App::CapturePluginRequest(std::string_view spec, bool required, const COM::ChainInNode* config) -> PluginRequest {
    PluginRequest req {
        .spec     = std::string(spec),
        .required = required,
    };
    size_t depth = 0;
    for (const COM::ChainInNode* node = config; node != nullptr; node = node->pNext) {
        if (++depth > COM::TemplatedDetail::kMaxChainDepth) {
            req.invalidChain = true;
            req.chain.clear();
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
        req.chain.push_back(std::move(stored));
    }
    return req;
}

auto App::AddPlugin(COM::Ref<IAppLayer> plugin) -> App& {
    if (plugin) {
        _entries.push_back(LayerEntry {.slot = MakePluginSlot(std::move(plugin))});
    }
    return *this;
}

auto App::LoadPlugin(std::string_view spec, const COM::ChainInNode* config, bool required) -> App& {
    _entries.push_back(
        LayerEntry {
            .plugin   = CapturePluginRequest(spec, required, config),
            .isPlugin = true,
        }
    );
    return *this;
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

auto App::ExitStatusForRun(const AppRunResult& result) const -> int {
    const int status = ExitStatus(result);
    if (!result.has_value() && result.error().code == AppError::DeviceLost && !_suppressDialogs &&
        _lastDeviceLostReport.has_value() && _lastDeviceLostReport->interactive) {
        const auto&       report = *_lastDeviceLostReport;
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

auto App::RunFromCLI(EngineConfig config, std::span<char* const> args, const Update& update) -> AppRunResult {
    BuiltinHostOptions hostOptions {};
    ZHLN::CLI::Parser  cli = _cli;
    cli.Bind(hostOptions);
    const CLI::ParseConfig parseCfg {.programTitle = std::string_view(config.appName)};
    auto                   parsed = ParseEngineConfig(args, config, cli.Flags(), parseCfg);
    if (!parsed) {
        // The parser answers with a value -- its verdict, and the token it choked
        // on -- and writes no error line, because only this layer's ExitStatus
        // prints. One failure, one line, and the line names the flag.
        return std::unexpected(AppFailure(
            AppError::InvalidArguments, ErrorSummary::Of(parsed.error().code), parsed.error().token
        ));
    }
    if (parsed->helpRequested) {
        return AppExitReason::CliHelpRequested;
    }
    if (parsed->versionRequested) {
        return AppExitReason::CliVersionRequested;
    }
    if (parsed->graphRequested) {
        return AppExitReason::CliGraphRequested;
    }

    std::vector<LayerSlot>     hostLayers;
    Screenshot::CaptureOutcome captureOutcome;
    const uint32_t             captureFrame = hostOptions.frames > 0 ? hostOptions.frames : 1u;
    if (!hostOptions.capture.empty()) {
        // CaptureLayer closes the engine once captureFrame completes (success or
        // failure), so --capture already enforces the frame budget on its own.
        hostLayers.push_back(MakeLayerSlot<CliCaptureLayer>(hostOptions.capture, captureFrame, captureOutcome));
    } else if (hostOptions.frames > 0) {
        hostLayers.push_back(MakeLayerSlot<FrameLimitLayer>(hostOptions.frames));
    }

    auto result = RunConfigured(config, update, parsed->fpsLimit, hostOptions.plugin, std::move(hostLayers));
    if (!result || hostOptions.capture.empty() || captureOutcome.Succeeded()) {
        return result;
    }
    if (captureOutcome.status == Screenshot::CaptureStatus::ReadFailed) {
        return std::unexpected(AppFailure(AppError::CaptureReadFailed));
    }
    if (captureOutcome.status == Screenshot::CaptureStatus::WriteFailed) {
        return std::unexpected(AppFailure(AppError::CaptureWriteFailed, std::move(hostOptions.capture)));
    }
    return std::unexpected(AppFailure(AppError::CaptureClosedEarly, std::format("{}", captureFrame)));
}

namespace {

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

} // namespace

auto App::RunConfigured(
    const EngineConfig&          config,
    const Update&                update,
    uint32_t                     fpsLimit,
    std::span<const std::string> cliPlugins,
    std::vector<LayerSlot>       hostLayers
) -> AppRunResult {
    _lastDeviceLostReport.reset();
    // The run's logger: the consumer-injected hub (App::Logger) when set,
    // otherwise a default hub created here and owned by this stack frame.
    // Plugin libraries are opened before the engine exists, so their load
    // failures already have somewhere to go; a second run in the same
    // process creates a fresh hub honoring its own config.logLevel.
    COM::Ref<ILoggerHub> ownedLogger;
    ILogger*             runLog = _logger;
    if (runLog == nullptr) {
        if (auto made = CreateLogger(config.logLevel)) {
            ownedLogger = std::move(*made);
            for (ILogger* sink: _logSinks) {
                (void) ownedLogger->AddSink(sink);
            }
            runLog = ownedLogger.Get();
        }
    }
    const LoggerView log {runLog};
    // Leaf logging anywhere in this run resolves through the ambient
    // sink: the engine installs its hub at creation; before that, lines
    // go to the default (stderr) sink. No scoped install needed here.
    if (_prepare) {
        if (auto prepared = _prepare(); !prepared) {
            _entries.clear();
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

    // The host's asset context: the mounts App owns and the registry the format
    // plugins install themselves into. Created on first use here (if the host
    // never mounted anything) and registered onto engine->Services() once the
    // engine is created, before any installer or layer OnStart runs.
    const auto* assetContext = AssetContext();
    if (assetContext == nullptr) {
        _entries.clear();
        closePluginLibraries();
        return std::unexpected(AppFailure(AppError::AssetContextFailed));
    }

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
        const auto factory = COM::ResolveVerifiedSymbol<&COM::CreateAppLayerRaw>(library);
        if (factory == nullptr) {
            if (COM::ResolveSymbol<&COM::CreateAppLayerRaw>(library) != nullptr) {
                return std::unexpected(AppFailure(AppError::PluginAbiMismatch, std::string(req.spec)));
            }
            return std::unexpected(AppFailure(AppError::PluginSymbolMissing, std::string(req.spec)));
        }

        auto                    wireNodes = buildWireNodes(req.chain);
        const COM::ChainInNode* head      = wireNodes.empty() ? nullptr : wireNodes.data();

        auto created = CreateAppLayer(factory, head);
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
    ProcessScope process;
    auto         entries = std::move(_entries);
    _entries.clear();

    // --- Plugin discovery, dependency ordering and loading ------------------
    // Manifests declare start-order constraints (requires) and whether the
    // host may hot-reload a plugin in a live process. Registry-managed plugins
    // are loaded in dependency order; explicit path specs and manifest-less or
    // unknown names load directly as before.
    using ZHLN::Plugin::DiscoveredPlugin;
    using ZHLN::Plugin::LoadEntry;
    using ZHLN::Plugin::PluginManifestRegistry;

    auto IsPathSpec = [](std::string_view spec) -> bool {
        return spec.find_first_of("/\\") != std::string_view::npos;
    };

    PluginManifestRegistry registry;
    const auto             discovered = registry.Discover(PluginDiscoveryDirs());
    if (!discovered) {
        return std::unexpected(AppFailure(
            AppError::PluginLoadFailed, ErrorSummary::Of(discovered.error().code), RegistryIssueSubject(discovered.error())
        ));
    }
    const std::vector<DiscoveredPlugin>& discoveredPlugins = *discovered;

    struct PendingPlugin {
        PluginRequest req;
        std::string   libraryStem; // empty ⇒ load req.spec directly
        bool          hotReload    = false;
    };

    std::vector<std::string>                     registryNames;
    std::vector<PluginRequest>                   directReqs;
    std::unordered_map<std::string, PluginRequest> configuredReqs;
    for (const auto& entry: entries) {
        if (!entry.isPlugin) continue;
        if (IsPathSpec(entry.plugin.spec)) {
            directReqs.push_back(entry.plugin);
        } else {
            registryNames.push_back(entry.plugin.spec);
            configuredReqs.try_emplace(entry.plugin.spec, entry.plugin);
        }
    }
    for (const auto& spec: cliPlugins) {
        PluginRequest req {.spec = spec, .required = true};
        if (IsPathSpec(spec)) {
            directReqs.push_back(std::move(req));
        } else {
            registryNames.push_back(spec);
            configuredReqs.try_emplace(spec, std::move(req));
        }
    }

    // A manifest-less or otherwise unknown name is not routed through the
    // registry: it loads directly by spec so a missing plugin still reports
    // PluginNotFound exactly as before this change.
    auto isKnown = [&](std::string_view name) -> bool {
        for (const auto& plugin: discoveredPlugins) {
            if (plugin.name == name) {
                return true;
            }
        }
        return false;
    };
    std::vector<std::string> knownNames;
    for (const auto& name: registryNames) {
        if (isKnown(name)) {
            knownNames.push_back(name);
        } else if (auto it = configuredReqs.find(name); it != configuredReqs.end()) {
            directReqs.push_back(it->second);
        }
    }
    registryNames = std::move(knownNames);

    // Resolve the registry-managed names into dependency order. A requested
    // name pulls in its required dependencies automatically; a dependency
    // cycle is a startup error.
    std::vector<LoadEntry> loadOrder;
    if (!registryNames.empty()) {
        auto resolved = registry.ResolveOrder(discoveredPlugins, std::move(registryNames));
        if (!resolved) {
            return std::unexpected(AppFailure(
                AppError::PluginLoadFailed, ErrorSummary::Of(resolved.error().code), RegistryIssueSubject(resolved.error())
            ));
        }
        loadOrder = *resolved;
    }

    // Manifest path per library stem, for hot-reload change detection.
    std::unordered_map<std::string, std::filesystem::path> manifestPathByStem;
    for (const auto& plugin: discoveredPlugins) {
        if (plugin.hasManifest && !plugin.manifestPath.empty()) {
            manifestPathByStem.emplace(plugin.libraryStem, plugin.manifestPath);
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
    layers.reserve(entries.size() + cliPlugins.size());

    std::vector<HotReloadPlugin> hotReloadPlugins;

    auto loadOne = [&](const PendingPlugin& pp) -> std::expected<void, AppFailure> {
        auto loaded = instantiatePlugin(pp.req, pp.libraryStem, layers);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        if (!*loaded) {
            return {}; // optional plugin not found on disk; skipped cleanly
        }
        if (pp.hotReload && !pp.libraryStem.empty()) {
            auto it = manifestPathByStem.find(pp.libraryStem);
            if (it != manifestPathByStem.end()) {
                std::error_code mtimeEc;
                const auto      mtime = std::filesystem::last_write_time(it->second, mtimeEc);
                if (!mtimeEc) {
                    hotReloadPlugins.push_back(HotReloadPlugin {
                        .libraryStem  = pp.libraryStem,
                        .manifestPath = it->second,
                        .lastWrite    = mtime,
                        .request      = pp.req,
                        .layerIndex   = layers.size() - 1,
                        .libraryIndex = pluginLibraries.size() - 1,
                    });
                }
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
    loadedNames.reserve(loadOrder.size() + directReqs.size());

    auto loadResolved = [&](this auto&& self, std::string_view name, const PluginRequest* explicitReq) -> std::expected<void, AppFailure> {
        const std::string key(name);
        if (loadedNames.contains(key)) {
            return {};
        }
        auto it = loadOrderIndex.find(key);
        if (it == loadOrderIndex.end()) {
            return std::unexpected(AppFailure(AppError::PluginNotFound, std::string(name)));
        }
        const LoadEntry& entry = loadOrder[it->second];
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
            .req         = std::move(req),
            .libraryStem = entry.libraryStem,
            .hotReload   = entry.hotReload,
        };
        return loadOne(pp);
    };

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
        if (!IsPathSpec(entry.plugin.spec) && isKnown(entry.plugin.spec)) {
            if (auto loaded = loadResolved(entry.plugin.spec, &entry.plugin); !loaded) {
                return std::unexpected(loaded.error());
            }
            continue;
        }
        // Direct path spec or unknown name: load directly as before.
        PendingPlugin pp {.req = entry.plugin, .libraryStem = {}, .hotReload = false};
        if (auto loaded = loadOne(pp); !loaded) {
            return std::unexpected(loaded.error());
        }
        loadedNames.insert(entry.plugin.spec);
    }

    // Load any remaining resolved registry plugins (from CLI `--plugin` flags
    // or auto-pulled dependencies), then direct path specs and unknown names
    // from `cliPlugins`, in their original order.
    for (const auto& entry: loadOrder) {
        if (loadedNames.contains(entry.name)) {
            continue;
        }
        if (auto loaded = loadResolved(entry.name, nullptr); !loaded) {
            return std::unexpected(loaded.error());
        }
    }
    for (const auto& req: directReqs) {
        if (loadedNames.contains(req.spec)) {
            continue;
        }
        PendingPlugin pp {.req = req, .libraryStem = {}, .hotReload = false};
        if (auto loaded = loadOne(pp); !loaded) {
            return std::unexpected(loaded.error());
        }
        loadedNames.insert(req.spec);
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
                     .path = _crashDumpPath.empty() ? hostCacheDir / "gpu_crash_dump.bin" : std::filesystem::path(_crashDumpPath),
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
        const auto regFiles = services->Register<IAssetFileProvider>(assetContext->assets->Files());
        const auto regImps  = regFiles.HasValue()
                                  ? services->Register<IAssetImporters>(assetContext->assets->Importers())
                                  : COM::Result<uint64_t, ServiceRegistryError>(regFiles.Error());
        if (!regImps.HasValue()) {
            log.Error("Failed to register host asset services: {}.", COM::FormatError(regImps.Error()));
            services->ClearServices();
            layers.clear();
            pipeline = {};
            engine   = {};
            closePluginLibraries();
            return std::unexpected(AppFailure(AppError::AssetContextFailed));
        }
    }


    // Runtime-required asset services, without baking zahlen_assets into
    // this binary: unless the host explicitly requested an assets plugin
    // (LoadPlugin / --plugin), load the stock assets plugin now. Spawning
    // is deferred (PrimitiveRecipeComponent intents), so it does not
    // matter that this layer starts after user layers: intents spawned
    // earlier resolve as soon as the plugin's resolution system runs.
    // A custom asset plugin the host asked for stays in charge instead.
    {
        const auto assetsRequested = [&] {
            for (const auto& entry: entries) {
                if (entry.isPlugin &&
                    (entry.plugin.spec == "assets" || entry.plugin.spec.find("plugin_assets") != std::string::npos)) {
                    return true;
                }
            }
            for (const auto& name: cliPlugins) {
                if (name == "assets" || name.find("plugin_assets") != std::string::npos) {
                    return true;
                }
            }
            return false;
        }();
        if (!assetsRequested && engine->Services() != nullptr &&
            !engine->Services()->Query<IAssetLibrary>()) {
            PluginRequest req {.spec = "assets", .required = false};
            std::vector<LayerSlot> assetSlots;
            auto loaded = instantiatePlugin(req, {}, assetSlots);
            if (loaded && *loaded && !assetSlots.empty()) {
                layers.insert(layers.begin(), std::move(assetSlots.front()));
                loadedNames.insert("assets");
            }
        }
    }

    // Append App::AfterTick before any trailing CLI host layers so user
    // post-frame callbacks observe the final frame before --capture or --frames
    // closes the engine.
    if (_afterTick) {
        layers.push_back(MakeLayerSlot<AfterTickCallbackLayer>(std::move(_afterTick)));
        _afterTick = {};
    }
    for (auto& hostLayer: hostLayers) {
        layers.push_back(std::move(hostLayer));
    }

    engine->WindowHost()->FocusWindow(engine->WindowHost()->PrimaryWindow());
    std::optional<AppFailure> frameError;
    const uint8_t             appSystemsOwner = 0;
    for (const auto& install: _installers) {
        if (const auto installed = install(*engine.Get()); !installed) {
            frameError = installed.error();
            break;
        }
        if (!engine->IsRunning()) {
            break;
        }
    }
    if (!frameError && engine->IsRunning()) {
        for (const auto& installSystem: _systemInstallers) {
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
            ++enteredLayers; // failed Start may own partial resources needing Stop
            if (layer.start != nullptr) {
                if (const auto started = layer.start(layer.state.get(), *engine.Get()); !started) {
                    frameError = started.error();
                    break;
                }
            }
            if (!engine->IsRunning()) {
                break;
            }
        }
    }
    if (!frameError && engine->IsRunning() && _start) {
        if (const auto started = _start(*engine.Get()); !started) {
            frameError = started.error();
        }
    }

    FramePacer       pacer(fpsLimit);
    ZHLN::Clock      defaultClock({.maxDeltaTime = 0.1f});
    ZHLN::Clock&     frameClock = _clock != nullptr ? *_clock : defaultClock;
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
            IEngine& engineRef = *engine.Get();
            auto&         slot      = layers[hr.layerIndex];
            auto&         lib       = pluginLibraries[hr.libraryIndex];
            if (slot.stop != nullptr) {
                slot.stop(slot.state.get(), engineRef);
            }
            slot = {}; // release the old plugin instance before dlclose
            lib.Close();
            auto reopened = OpenPluginLibrary(hr.libraryStem, true, runLog, false);
            if (!reopened || !reopened->has_value()) {
                log.Error("Hot reload failed to reopen plugin '{}'.", hr.libraryStem);
                hr.lastWrite = mtime;
                continue;
            }
            lib = std::move(**reopened);
            const auto factory = COM::ResolveVerifiedSymbol<&COM::CreateAppLayerRaw>(lib);
            if (factory == nullptr) {
                log.Error("Hot-reloaded plugin '{}' has an incompatible factory ABI.", hr.libraryStem);
                hr.lastWrite = mtime;
                continue;
            }
            auto                    wireNodes = buildWireNodes(hr.request.chain);
            const COM::ChainInNode* head      = wireNodes.empty() ? nullptr : wireNodes.data();
            auto                    recreated = CreateAppLayer(factory, head);
            if (!recreated) {
                log.Error("Hot-reloaded plugin '{}' failed to initialize: {}.", hr.libraryStem, recreated.error());
                hr.lastWrite = mtime;
                continue;
            }
            slot = MakePluginSlot(std::move(*recreated));
            if (slot.start != nullptr) {
                if (const auto started = slot.start(slot.state.get(), engineRef); !started) {
                    log.Error("Hot-reloaded plugin '{}' failed to start: {}.", hr.libraryStem, started.error());
                }
            }
            hr.lastWrite = mtime;
            log.Info("Hot-reloaded plugin '{}'.", hr.libraryStem);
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

    _installers.clear();
    _systemInstallers.clear();
    entries.clear();
    _start = {};
    _afterTick = {};
    _prepare = {};
    pipeline = {};
    engine   = {};
    closePluginLibraries();

    if (deviceLost) {
        _lastDeviceLostReport = DeviceLostReport {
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
