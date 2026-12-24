// zahlen -- command line.
//
// Every command here is a thin layer over ZHLN::Store; if a behaviour is not
// testable through Store, it belongs in Store instead of here.
#include "zahlen/project.hpp"
#include "zahlen/zahlen.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN { namespace {

constexpr int UsageError = 2;

void Usage() {
    std::puts(R"(Usage: zahlen <command> [options]

Project (when zahlen.toml is present)
  init [--plugin] [name]       Scaffold zahlen.toml, src/main.cpp (or src/plugin.cpp), .gitignore
  add <pkg>...                 Add dependencies, install closure, update lockfile
  remove <pkg>...              Remove dependencies and update lockfile
  lock                         Resolve zahlen.toml and write zahlen.lock
  sync                         Reconcile store with zahlen.toml / zahlen.lock
  build [opts] [-- <cmake>...] Generate .zahlen/ CMake project and build
  run [opts] [-- <args>...]    Build (unless --no-build) and run the executable
  dist [--out <dir>] [-- ...]  Build and bundle runnable dist/ via cmake --install
  clean                        Remove .zahlen/ build and generated cache

Toolchains (also under `zahlen toolchain <subcommand>`)
Packages
  install <path|dir>...        Install archives from a directory or file
  install <remote>[:<name>]    Install a toolchain, or one package, from a remote
  sync [options]               Install the active package set from a newer release
  verify <path|dir|remote>     Check archives without installing anything
  list [--files] [--json]      Installed toolchains, active one marked
  info <toolchain-id>          Compiler, profile, ABI, packages, requirements
  use <toolchain-id>           Make a toolchain active (future builds only)
  prefix [toolchain-id]        The prefix to hand to CMake
  env [toolchain-id]           Exports for building and running
  which <tool>                 Resolve an engine tool, active or not
  remove <toolchain-id>        Delete a whole toolchain
  remove --package <name>      Delete one package from a toolchain
  shims enable|disable         ~/.local/bin shims for engine tools

Publishing and trust
  index <dir> [--out <file>]   Write index.json describing the archives in <dir>
  key add <file> [--name <n>]  Trust a publisher's ed25519 key
  key list                     Trusted keys
  key remove <fingerprint>     Forget a key
  remote add <name> <url>      Register a remote (path, file://, https://)
  remote list                  Configured remotes
  remote remove <name>         Forget a remote

Install options
  --only <a,b,...>        Only these packages or components
  --toolchain <id>        Which toolchain to take from a remote
  --version <tag>         Official release tag (install, sync); default: latest
  --activate              (sync) make the installed toolchain active afterwards
  --dry-run               (sync) print the package set, download nothing
  --require-checksums     Fail unless SHA256SUMS covers every archive
  -s, --require-signatures
                          Fail unless a trusted key signs the checksums
  --ignore-missing        Install even if a required package is absent, and say so
  --force                 Overwrite, or remove the active toolchain
  -q, --quiet             Suppress per-file progress

Environment
  ZHLN_ROOT      Store root.  default: )"
#if defined(_WIN32)
                  R"(%LOCALAPPDATA%\zahlen
  ZHLN_BIN_DIR   Shim directory.  default: %LOCALAPPDATA%\zahlen\bin)"
#else
                  R"(${XDG_DATA_HOME:-$HOME/.local/share}/zahlen
  ZHLN_BIN_DIR   Shim directory.  default: $HOME/.local/bin)"
#endif
                  R"()");
}

std::string Join(const std::vector<std::string>& items, std::string_view separator) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i != 0)
            out += separator;
        out += items[i];
    }
    return out;
}

std::vector<std::string> SplitList(std::string_view text) {
    std::vector<std::string> items;
    std::string              current;
    for (char c: text) {
        if (c == ',') {
            if (!current.empty())
                items.push_back(Trim(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty())
        items.push_back(Trim(current));
    return items;
}

struct Args {
    std::vector<std::string>           positional;
    std::map<std::string, std::string> values;
    std::set<std::string>              flags;

    bool Has(const std::string& flag) const {
        return flags.count(flag) != 0;
    }
    std::string Value(const std::string& key, std::string fallback = {}) const {
        const auto found = values.find(key);
        return found == values.end() ? fallback : found->second;
    }
};

// Reject unknown options before opening a store or doing network I/O.
auto ParseArgs(int argc, char** argv, int from, const std::set<std::string>& valued,
               const std::set<std::string>& flags) -> std::expected<Args, Fail> {
    Args args;
    bool positionalOnly = false;
    for (int i = from; i < argc; ++i) {
        std::string argument = argv[i];
        if (!positionalOnly && argument == "--") {
            positionalOnly = true;
            continue;
        }
        if (!positionalOnly && argument.size() > 1 && argument[0] == '-') {
            const size_t prefix = StartsWith(argument, "--") ? 2 : 1;
            const size_t equals = argument.find('=');
            const std::string key = argument.substr(prefix, equals == std::string::npos ? equals : equals - prefix);
            if (valued.count(key) != 0) {
                std::string value;
                if (equals != std::string::npos)
                    value = argument.substr(equals + 1);
                else if (i + 1 < argc && argv[i + 1][0] != '-')
                    value = argv[++i];
                if (value.empty())
                    return std::unexpected(Fail {"option '--" + key + "' needs a value", UsageError});
                if (!args.values.emplace(key, value).second)
                    return std::unexpected(Fail {"option '--" + key + "' was supplied more than once", UsageError});
            } else if (flags.count(key) != 0 && equals == std::string::npos) {
                args.flags.insert(key);
            } else {
                return std::unexpected(Fail {"unknown option '" + argument + "'; use 'zahlen help'", UsageError});
            }
        } else {
            args.positional.push_back(argument);
        }
    }
    return args;
}

struct Source {
    enum class Kind { Archive, Directory, Remote } kind = Kind::Archive;
    std::string value;
    // The part after the colon in `remote:name`. It is a selection, not a name
    // for the remote: `install up:zahlen-gltf` is `install up --only zahlen-gltf`
    // plus that package's closure. Dropping it -- which is what this program used
    // to do -- turns every package-named install into the whole toolchain.
    std::string packages;
};

void PrintBuildHint(const fs::path& prefix) {
    const fs::path toolchain = prefix / "share" / "zahlen" / "ZahlenToolchain.cmake";
    log::Say("Build your game with:");
    if (PathExists(toolchain)) {
        log::Say("  cmake -S . -B build --toolchain=\"" + ToUtf8(toolchain) + "\"");
    } else {
        log::Say("  cmake -S . -B build -DCMAKE_PREFIX_PATH=\"" + ToUtf8(prefix) + "\"");
    }
}

bool DirHasPackageFiles(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(Native(dir), ec))
        return false;
    for (const auto& entry: fs::directory_iterator(Native(dir), ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string name = entry.path().filename().string();
        if (name == "index.json" || name == "SHA256SUMS")
            return true;
        if (StartsWith(name, "zahlen-") &&
            (EndsWith(name, ".tar.gz") || EndsWith(name, ".tar.zst") || EndsWith(name, ".tar")))
            return true;
    }
    return false;
}

bool IsLocalBareInput(const std::string& text) {
    const fs::path  path = FromUtf8(text);
    std::error_code ec;
    if (fs::is_regular_file(Native(path), ec))
        return true;
    return DirHasPackageFiles(path);
}

Source Classify(const std::string& text) {
    Source          source;
    std::error_code ec;
    if (fs::is_directory(Native(FromUtf8(text)), ec)) {
        source.kind  = Source::Kind::Directory;
        source.value = text;
        return source;
    }
    if (fs::is_regular_file(Native(FromUtf8(text)), ec)) {
        source.kind  = Source::Kind::Archive;
        source.value = text;
        return source;
    }
    const size_t colon = text.find(':');
    if (colon != std::string::npos && colon > 0 && text.find('/') > colon) { // "name:rest", not "C:\dir" or "https://"
        source.kind     = Source::Kind::Remote;
        source.value    = text.substr(0, colon);
        source.packages = text.substr(colon + 1);
        return source;
    }
    source.kind  = Source::Kind::Archive; // will fail with "no such archive"
    source.value = text;
    return source;
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
auto CommandInstall(Store& store, const Args& args) -> std::expected<void, Fail> {
    InstallOptions options;
    options.only              = SplitList(args.Value("only"));
    options.requireChecksums  = args.Has("require-checksums");
    options.requireSignatures = args.Has("require-signatures") || args.Has("s");
    options.force             = args.Has("force");
    options.ignoreMissing     = args.Has("ignore-missing");
    options.toolchain         = args.Value("toolchain");
    options.release = args.Value("version");
    std::vector<std::string> inputs = args.positional;
    auto remotes = store.Remotes();
    if (!remotes)
        return std::unexpected(std::move(remotes.error()));
    const auto bareName = [](const std::string& text) {
        return !text.empty() && text.find_first_of("/\\:.") == std::string::npos;
    };
    // Bare names match local archive files or directories containing package
    // files, then registered remotes, and otherwise official component names.
    // Unrelated project folders (such as ./assets) do not shadow components;
    // pass ./name to force a local path.
    bool shorthand = inputs.empty() || !args.Value("from").empty();
    if (!shorthand && inputs.size() == 1 && bareName(inputs[0]) &&
        !IsLocalBareInput(inputs[0])) {
        if (remotes->count(inputs[0]) != 0 || inputs[0] == "official")
            inputs[0] += ":";
        else
            shorthand = true;
    }
    if (!shorthand && inputs.size() > 1 && std::all_of(inputs.begin(), inputs.end(), [&](const auto& input) {
            return bareName(input) && !IsLocalBareInput(input) && remotes->count(input) == 0;
        }))
        shorthand = true;
    if (shorthand) {
        if (!options.only.empty() && !inputs.empty())
            return std::unexpected(Fail {"name components directly or use --only, not both", UsageError});
        for (const auto& input: inputs) {
            if (!bareName(input))
                return std::unexpected(Fail {"--from accepts component names, not paths or remote:name; use 'zahlen install <directory>' for local archives", UsageError});
        }
        if (!inputs.empty())
            options.only = inputs;
        else if (options.only.empty())
            options.only = {"application"};
        inputs = {args.Value("from", "official") + ":"};
        options.requireSignatures = true;
        options.requireChecksums = true;
    }
    if (!options.release.empty() && (inputs.size() != 1 || inputs[0] != "official:"))
        return std::unexpected(Fail {"--version selects an official release; use component names without a path or custom remote", UsageError});

    InstallReport report;
    for (const auto& text: inputs) {
        const Source source = Classify(text);
        if (source.kind == Source::Kind::Remote && !source.packages.empty()) {
            // `remote:pkg` and `--only pkg` are the same request written twice.
            // Accepting both invites a reader to think they mean different things.
            if (!options.only.empty()) {
                return std::unexpected(Fail {
                    "'" + text + "' already names a package; drop --only, or drop the name and keep --only",
                    UsageError
                });
            }
            options.only = SplitList(source.packages);
            if (options.only.empty())
                return std::unexpected(Fail {"'" + text + "' has an empty package name after the colon", UsageError});
        }
        switch (source.kind) {
            case Source::Kind::Archive: {
                auto next = store.InstallArchive(FromUtf8(source.value), options, std::move(report));
                if (!next)
                    return std::unexpected(std::move(next.error()));
                report = std::move(*next);
                break;
            }
            case Source::Kind::Directory: {
                auto next = store.InstallDirectory(FromUtf8(source.value), options, std::move(report));
                if (!next)
                    return std::unexpected(std::move(next.error()));
                report = std::move(*next);
                break;
            }
            case Source::Kind::Remote: {
                if (inputs.size() > 1) {
                    return std::unexpected(Fail {"install one remote at a time", UsageError});
                }
                auto next = InstallFromRemote(store, source.value, options);
                if (!next)
                    return std::unexpected(std::move(next.error()));
                report = std::move(*next);
                break;
            }
        }
    }
    auto finished = store.Finish(std::move(report), options.ignoreMissing);
    if (!finished)
        return std::unexpected(std::move(finished.error()));
    if (shorthand && !finished->toolchain.empty()) {
        auto prefix = store.Prefix(finished->toolchain);
        if (!prefix)
            return std::unexpected(std::move(prefix.error()));
        PrintBuildHint(*prefix);
    }
    return {};
}

// Releases are immutable toolchains, so there is no "update in place". The
// upgrade verb installs exactly the packages the active toolchain currently has
// (plus their dependency closure) from a newer release, into the new toolchain
// id, then optionally repoints ACTIVE. Everything else -- signed index, hash
// checks, closure resolution, archive validation -- is the ordinary install
// path; only the component list comes from the store instead of argv.
auto CommandSync(Store& store, const Args& args) -> std::expected<void, Fail> {
    if (!args.positional.empty())
        return std::unexpected(Fail {"sync takes no positional arguments; use --version, --from, --activate or --dry-run", UsageError});

    const std::string remote = args.Value("from", "official");
    const std::string tag    = args.Value("version");
    if (remote != "official" && !tag.empty())
        return std::unexpected(Fail {"--version selects an official release; omit --from when pinning a tag", UsageError});

    auto active = store.Active();
    if (!active)
        return std::unexpected(std::move(active.error()));
    if (!active->has_value())
        return std::unexpected(Fail {"nothing is active; run 'zahlen install' first", 1});

    auto packages = store.Packages(**active);
    if (!packages)
        return std::unexpected(std::move(packages.error()));
    if (packages->empty())
        return std::unexpected(Fail {"active toolchain '" + **active + "' has no packages to sync", 1});

    InstallOptions options;
    for (const auto& package: *packages)
        options.only.push_back(package.info.package);
    options.requireChecksums  = true;
    options.requireSignatures = true;
    options.force             = args.Has("force");
    options.release           = remote == "official" ? tag : std::string {};

    const std::string target = remote == "official"
        ? "official " + (tag.empty() ? std::string("latest") : tag)
        : remote;
    log::Say("sync " + std::to_string(options.only.size()) + " packages from " + target +
             " (active: " + **active + ")");
    if (args.Has("dry-run")) {
        for (const auto& name: options.only)
            log::Say("  would install " + name);
        log::Say("dry run: nothing downloaded or installed");
        return {};
    }

    auto report = InstallFromRemote(store, remote, options);
    if (!report)
        return std::unexpected(std::move(report.error()));
    const bool announceActive = !args.Has("activate");
    auto finished = store.Finish(std::move(*report), options.ignoreMissing, announceActive);
    if (!finished)
        return std::unexpected(std::move(finished.error()));
    const std::string installed = finished->toolchain;
    if (installed.empty())
        return {};

    // An upgrade that reports two different prefixes is worse than no hint:
    // the installed one is what the packages contain, the active one is what
    // CMake will pick up next. Say which is which.
    auto prefix = store.Prefix(installed);
    if (!prefix)
        return std::unexpected(std::move(prefix.error()));

    if (installed == **active) {
        log::Say("already on " + installed + "; nothing to activate");
        return {};
    }
    if (args.Has("activate")) {
        auto switched = store.SetActive(installed);
        if (!switched)
            return std::unexpected(std::move(switched.error()));
        log::Warn("switching changes future builds only: already-linked binaries keep the "
                  "toolchain they were built against");
        log::Say("active toolchain: " + installed);
        log::Say("prefix: " + ToUtf8(*prefix));
        PrintBuildHint(*prefix);
    } else {
        log::Say("installed " + installed + "; activate it with 'zahlen use " + installed + "'");
        log::Say("prefix (when active): " + ToUtf8(*prefix));
    }
    return {};
}

auto CommandVerify(Store& store, const Args& args) -> std::expected<void, Fail> {
    InstallOptions options;
    options.only              = SplitList(args.Value("only"));
    options.requireChecksums  = args.Has("require-checksums");
    options.requireSignatures = args.Has("require-signatures") || args.Has("s");
    options.toolchain = args.Value("toolchain");
    if (args.positional.empty())
        return std::unexpected(Fail {"verify needs a path or remote:<name>", UsageError});

    size_t checked = 0;
    for (const auto& text: args.positional) {
        const Source source = Classify(text);
        if (source.kind == Source::Kind::Remote) {
            if (!source.packages.empty()) {
                if (!options.only.empty()) {
                    return std::unexpected(Fail {"'" + text + "' already names a package; drop --only", UsageError});
                }
                options.only = SplitList(source.packages);
            }
            auto remoteChecked = VerifyRemote(store, source.value, options);
            if (!remoteChecked)
                return std::unexpected(std::move(remoteChecked.error()));
            checked += *remoteChecked;
            continue;
        }
        if (source.kind == Source::Kind::Directory) {
            // Every archive gets the full treatment: layout, metadata, checksums
            // and signatures, so `verify` reports exactly what `install` would
            // refuse -- and writes nothing while doing it.
            std::vector<fs::path> archives;
            std::error_code       ec;
            for (const auto& entry: fs::directory_iterator(Native(FromUtf8(source.value)), ec)) {
                if (!entry.is_regular_file())
                    continue;
                const std::string name = entry.path().filename().string();
                if (!StartsWith(name, "zahlen-"))
                    continue;
                if (!EndsWith(name, ".tar.gz") && !EndsWith(name, ".tar.zst") && !EndsWith(name, ".tar")) {
                    continue;
                }
                archives.push_back(entry.path());
            }
            std::sort(archives.begin(), archives.end());
            if (archives.empty()) {
                return std::unexpected(Fail {"no zahlen-*.tar.{gz,zst} archives in " + source.value + " (use '--from official' or 'zahlen-<name>' to install a component)"});
            }
            for (const auto& archive: archives) {
                auto verified = store.VerifyArchive(archive, options);
                if (!verified)
                    return std::unexpected(std::move(verified.error()));
                ++checked;
            }
            continue;
        }
        auto verified = store.VerifyArchive(FromUtf8(source.value), options);
        if (!verified)
            return std::unexpected(std::move(verified.error()));
        ++checked;
    }
    log::Say("verified " + std::to_string(checked) + " source(s)");
    return {};
}

auto CommandIndex(const Args& args) -> std::expected<void, Fail> {
    if (args.positional.size() != 1)
        return std::unexpected(Fail {"index needs exactly one directory", UsageError});
    const fs::path directory  = FromUtf8(args.positional[0]);
    auto           toolchains = BuildIndex(directory);
    if (!toolchains)
        return std::unexpected(std::move(toolchains.error()));
    const std::string json = BuildIndexJson(*toolchains);
    const std::string out  = args.Value("out");
    if (out.empty()) {
        std::fwrite(json.data(), 1, json.size(), stdout);
    } else {
        auto written = WriteFile(FromUtf8(out), json);
        if (!written)
            return std::unexpected(std::move(written.error()));
        log::Say("wrote " + out);
    }
    return {};
}

auto CommandList(Store& store, const Args& args) -> std::expected<void, Fail> {
    auto toolchains = store.Toolchains();
    if (!toolchains)
        return std::unexpected(std::move(toolchains.error()));
    const auto& ids    = *toolchains;
    auto        active = store.Active();
    if (!active)
        return std::unexpected(std::move(active.error()));
    const auto& current = *active;
    if (ids.empty()) {
        log::Say("no toolchains installed in " + ToUtf8(store.Root()));
        return {};
    }
    if (args.Has("files")) {
        for (const auto& id: ids) {
            std::printf("# %s\n", ToUtf8(store.ToolchainDir(id)).c_str());
            auto packages = store.Packages(id);
            if (!packages)
                return std::unexpected(std::move(packages.error()));
            for (const auto& package: *packages) {
                for (const auto& file: package.files)
                    std::printf("%s\n", file.c_str());
            }
        }
        return {};
    }
    if (args.Has("json")) {
        std::printf("{\"format\":%d,\"active\":\"%s\",\"toolchains\":[", PackageFormat, current ? current->c_str() : "");
        bool first = true;
        for (const auto& id: ids) {
            auto info = store.ReadToolchain(id);
            if (!info)
                return std::unexpected(std::move(info.error()));
            std::printf(
                "%s\n  {\"id\":\"%s\",\"profile\":\"%s\",\"version\":\"%s\",\"packages\":[", first ? "" : ",", id.c_str(), info->profile.c_str(),
                info->version.c_str()
            );
            first             = false;
            bool firstPackage = true;
            auto packages     = store.Packages(id);
            if (!packages)
                return std::unexpected(std::move(packages.error()));
            for (const auto& package: *packages) {
                std::printf("%s\"%s\"", firstPackage ? "" : ",", package.info.package.c_str());
                firstPackage = false;
            }
            std::printf("]}");
        }
        std::printf("\n]}\n");
        return {};
    }

    std::printf("%-2s %-56s %-11s %s\n", "", "TOOLCHAIN", "PROFILE", "PACKAGES");
    for (const auto& id: ids) {
        std::string profile = "-";
        // A toolchain whose own descriptor is unreadable is still worth listing:
        // the row says so instead of the command failing.
        if (auto info = store.ReadToolchain(id)) {
            profile = info->profile.empty() ? "-" : info->profile;
        }
        size_t count = 0;
        if (auto packages = store.Packages(id))
            count = packages->size();
        std::printf("%-2s %-56s %-11s %zu\n", (current && *current == id) ? "*" : " ", id.c_str(), profile.c_str(), count);
    }
    if (current) {
        auto prefix = store.Prefix();
        if (!prefix)
            return std::unexpected(std::move(prefix.error()));
        const fs::path toolchain = *prefix / "share" / "zahlen" / "ZahlenToolchain.cmake";
        if (PathExists(toolchain)) {
            std::printf("\n* active. Toolchain: %s\n", ToUtf8(toolchain).c_str());
        } else {
            std::printf("\n* active. Point CMake at: %s\n", ToUtf8(*prefix).c_str());
        }
    }
    return {};
}

auto CommandInfo(Store& store, const Args& args) -> std::expected<void, Fail> {
    if (args.positional.size() != 1)
        return std::unexpected(Fail {"info needs a toolchain id", UsageError});
    const std::string id   = args.positional[0];
    auto              info = store.ReadToolchain(id);
    if (!info)
        return std::unexpected(std::move(info.error()));
    std::printf("toolchain   %s\n", id.c_str());
    std::printf("version     %s  (%s %s, %s)\n", info->version.c_str(), info->compiler.c_str(), info->compilerVersion.c_str(), info->processor.c_str());
    std::printf("commit      %s\n", info->commit.c_str());
    std::printf("profile     %s\n", info->profile.c_str());
    std::printf("abi         %s\n", info->abi.c_str());
    auto prefix = store.Prefix(id);
    if (!prefix)
        return std::unexpected(std::move(prefix.error()));
    std::printf("prefix      %s\n\n", ToUtf8(*prefix).c_str());
    auto packages = store.Packages(id);
    if (!packages)
        return std::unexpected(std::move(packages.error()));
    for (const auto& package: *packages) {
        std::printf(
            "package     %-24s -> %s\n", package.info.package.c_str(),
            package.info.dependencies.empty() ? "(no dependencies)" : Join(package.info.dependencies, " ").c_str()
        );
    }
    return {};
}

auto CommandEnv(Store& store, const Args& args) -> std::expected<void, Fail> {
    const std::string id       = args.positional.empty() ? "" : args.positional[0];
    auto              resolved = store.Prefix(id);
    if (!resolved)
        return std::unexpected(std::move(resolved.error()));
    const std::string prefix = ToUtf8(*resolved);
    const std::string shell  = args.Value("shell", "posix");
    if (shell == "posix" || shell == "sh" || shell == "bash") {
        std::printf("# zahlen toolchain environment (eval \"$(zahlen env)\")\n");
        std::printf("export ZHLN_PREFIX='%s'\n", prefix.c_str());
        std::printf("export CMAKE_PREFIX_PATH='%s'\n", prefix.c_str());
        std::printf("export PATH='%s/bin':\"$PATH\"\n", prefix.c_str());
        std::printf("export ZHLN_DATA_DIR='%s/share/zahlen'\n", prefix.c_str());
        std::printf("export LD_LIBRARY_PATH='%s/lib'${LD_LIBRARY_PATH:+\":$LD_LIBRARY_PATH\"}\n", prefix.c_str());
    } else if (shell == "powershell" || shell == "pwsh") {
        std::printf("$env:ZHLN_PREFIX = '%s'\n", prefix.c_str());
        std::printf("$env:CMAKE_PREFIX_PATH = '%s'\n", prefix.c_str());
        std::printf("$env:PATH = '%s\\bin;' + $env:PATH\n", prefix.c_str());
        std::printf("$env:ZHLN_DATA_DIR = '%s\\share\\zahlen'\n", prefix.c_str());
    } else if (shell == "cmd") {
        std::printf("set ZHLN_PREFIX=%s\n", prefix.c_str());
        std::printf("set CMAKE_PREFIX_PATH=%s\n", prefix.c_str());
        std::printf("set PATH=%s\\bin;%%PATH%%\n", prefix.c_str());
        std::printf("set ZHLN_DATA_DIR=%s\\share\\zahlen\n", prefix.c_str());
    } else {
        return std::unexpected(Fail {"unknown shell '" + shell + "' (posix, cmd or powershell)", UsageError});
    }
    return {};
}

auto CommandWhich(Store& store, const Args& args) -> std::expected<void, Fail> {
    if (args.positional.size() != 1)
        return std::unexpected(Fail {"which needs one tool name", UsageError});
    const std::string tool = args.positional[0];
    if (tool.find('/') != std::string::npos || tool.find('\\') != std::string::npos) {
        return std::unexpected(Fail {"give a tool name, not a path", UsageError});
    }
    std::error_code ec;
    if (auto active = store.Prefix()) {
        const fs::path activeTool = *active / "bin" / tool;
        if (fs::is_regular_file(Native(activeTool), ec)) {
            std::printf("%s\n", ToUtf8(activeTool).c_str());
            return {};
        }
    }
    auto toolchains = store.Toolchains();
    if (!toolchains)
        return std::unexpected(std::move(toolchains.error()));
    bool found = false;
    for (const auto& id: *toolchains) {
        const fs::path candidate = store.ToolchainDir(id) / "usr" / "bin" / tool;
        if (fs::is_regular_file(Native(candidate), ec)) {
            std::printf("%s (inactive: %s)\n", ToUtf8(candidate).c_str(), id.c_str());
            found = true;
        }
    }
    if (!found)
        return std::unexpected(Fail {"'" + tool + "' is not provided by any installed toolchain"});
    // Found, but not in the active toolchain: exit 1 without an error line, which
    // is what a shell asking "can I run this after `zahlen use`?" wants to see.
    return std::unexpected(Fail {"", 1});
}

auto CommandKey(Store& store, const Args& args) -> std::expected<void, Fail> {
    if (args.positional.empty())
        return std::unexpected(Fail {"key needs add, list or remove", UsageError});
    const std::string action = args.positional[0];
    if (action == "list") {
        auto trusted = store.Keys();
        if (!trusted)
            return std::unexpected(std::move(trusted.error()));
        if (trusted->empty()) {
            log::Say("no trusted keys in " + ToUtf8(store.Root() / "keys"));
            return {};
        }
        for (const auto& [fingerprint, name]: *trusted) {
            std::printf("%s  %s\n", fingerprint.c_str(), name.empty() ? "" : name.c_str());
        }
        return {};
    }
    if (action == "add") {
        if (args.positional.size() != 2)
            return std::unexpected(Fail {"key add needs a key file", UsageError});
        return store.KeyAdd(FromUtf8(args.positional[1]), args.Value("name"));
    }
    if (action == "remove") {
        if (args.positional.size() != 2) {
            return std::unexpected(Fail {"key remove needs a fingerprint", UsageError});
        }
        return store.KeyRemove(AsciiLower(args.positional[1]));
    }
    return std::unexpected(Fail {"unknown key action '" + action + "'", UsageError});
}

auto CommandRemote(Store& store, const Args& args) -> std::expected<void, Fail> {
    if (args.positional.empty())
        return std::unexpected(Fail {"remote needs add, list or remove", UsageError});
    const std::string action = args.positional[0];
    if (action == "list") {
        auto remotes = store.Remotes();
        if (!remotes)
            return std::unexpected(std::move(remotes.error()));
        if (remotes->empty()) {
            log::Say("no remotes configured");
            return {};
        }
        for (const auto& [name, url]: *remotes) {
            std::printf("%-16s %s\n", name.c_str(), url.c_str());
        }
        return {};
    }
    if (action == "add") {
        if (args.positional.size() != 3) {
            return std::unexpected(Fail {"remote add needs a name and a url", UsageError});
        }
        return store.RemoteAdd(args.positional[1], args.positional[2]);
    }
    if (action == "remove") {
        if (args.positional.size() != 2) {
            return std::unexpected(Fail {"remote remove needs a name", UsageError});
        }
        return store.RemoteRemove(args.positional[1]);
    }
    return std::unexpected(Fail {"unknown remote action '" + action + "'", UsageError});
}

auto RequireProjectRoot() -> std::expected<fs::path, Fail> {
    std::error_code ec;
    const fs::path  cwd = fs::current_path(ec);
    if (auto root = FindProjectRoot(ec ? fs::path(".") : cwd))
        return *root;
    return std::unexpected(Fail {"no zahlen.toml found in current or parent directories (run 'zahlen init' first)"});
}

auto ParseBuildOptions(const Args& args) -> std::expected<ProjectBuildOptions, Fail> {
    ProjectBuildOptions opts;
    if (args.Has("release") && args.Has("debug"))
        return std::unexpected(Fail {"pass --release or --debug, not both", UsageError});
    if (args.Has("release"))
        opts.buildType = "Release";
    else if (args.Has("debug"))
        opts.buildType = "Debug";
    opts.offline        = args.Has("offline");
    opts.clean          = args.Has("clean");
    opts.noBuild        = args.Has("no-build");
    opts.remoteOverride = args.Value("from");
    opts.distOut        = args.Value("out");
    return opts;
}

auto Run(int argc, char** argv) -> std::expected<void, Fail> {
    if (argc < 2) {
        Usage();
        return {};
    }
    std::string command     = argv[1];
    int         parseFrom   = 2;
    bool        forceGlobal = false;
    if (command == "-h" || command == "--help" || command == "help") {
        Usage();
        return {};
    }
    if (command == "--version" || command == "version") {
        std::printf("zahlen %s (package format %d)\n", std::string(ToolVersion).c_str(), PackageFormat);
        return {};
    }
    if (command == "toolchain") {
        if (argc < 3 || std::string_view(argv[2]) == "--help" || std::string_view(argv[2]) == "-h") {
            Usage();
            return argc < 3 ? std::unexpected(Fail {"toolchain needs a subcommand", UsageError}) : std::expected<void, Fail>{};
        }
        command     = argv[2];
        parseFrom   = 3;
        forceGlobal = true;
    }

    if (argc == parseFrom + 1 && (std::string_view(argv[parseFrom]) == "--help" || std::string_view(argv[parseFrom]) == "-h")) {
        Usage();
        return {};
    }
    const std::set<std::string> toolchainCommands = {"install", "sync", "verify", "list", "info", "use", "prefix", "env", "which", "remove", "shims"};
    const std::set<std::string> projectCommands   = {"init", "add", "lock", "build", "run", "dist", "clean"};
    const std::set<std::string> publishCommands   = {"index", "key", "remote"};
    const bool validCmd = forceGlobal ? (toolchainCommands.count(command) != 0)
                                      : (toolchainCommands.count(command) != 0 || projectCommands.count(command) != 0 || publishCommands.count(command) != 0);
    if (!validCmd)
        return std::unexpected(Fail {"unknown command '" + command + "'; use 'zahlen help'", UsageError});
    std::set<std::string> valued;
    std::set<std::string> flags = {"quiet", "q"};
    if (command == "install" || command == "verify") {
        valued = {"only", "toolchain"};
        flags.insert({"require-checksums", "require-signatures", "s"});
    }
    if (command == "install") {
        valued.insert({"from", "version"});
        flags.insert({"force", "ignore-missing"});
    }
    if (command == "sync") {
        valued.insert({"from", "version"});
        flags.insert({"activate", "dry-run", "force", "offline"});
    }
    if (command == "init") flags.insert({"force", "plugin"});
    if (command == "add" || command == "lock") {
        valued.insert("from");
        flags.insert({"offline", "force"});
    }
    if (command == "build") {
        valued.insert("from");
        flags.insert({"release", "debug", "offline", "clean", "force"});
    }
    if (command == "run") {
        valued.insert("from");
        flags.insert({"release", "debug", "offline", "clean", "no-build", "force"});
    }
    if (command == "dist") {
        valued.insert({"from", "out"});
        flags.insert({"release", "debug", "offline", "clean", "force"});
    }
    if (command == "list") flags.insert({"files", "json"});
    if (command == "remove") {
        valued.insert({"package", "from"});
        flags.insert({"force", "offline"});
    }
    if (command == "env") valued.insert("shell");
    if (command == "index") valued.insert("out");
    if (command == "key") valued.insert("name");
    auto parsed = ParseArgs(argc, argv, parseFrom, valued, flags);
    if (!parsed)
        return std::unexpected(std::move(parsed.error()));
    const Args& args = *parsed;
    log::SetQuiet(args.Has("quiet") || args.Has("q"));

    // `index` reads the directory it is handed and writes --out; it never opens a
    // store, so the elevated-install guard in ResolveEnv does not apply to it. That
    // guard has to stay for the commands that do write into a user's data directory
    // (`zahlen install` as root is still refused below), but gating `index` on it broke
    // the release packaging: scripts/package-toolchain.sh runs zahlen inside a build
    // container as root, where ResolveEnv failed with "refusing to run elevated".
    if (command == "index")
        return CommandIndex(args);

    auto resolved = ResolveEnv(args.Has("force"));
    if (!resolved)
        return std::unexpected(std::move(resolved.error()));
    const Env env = *resolved;
    Store     store(env, args.Has("force"));

    std::error_code cwdEc;
    const fs::path  cwd         = fs::current_path(cwdEc);
    const auto      projectRoot = FindProjectRoot(cwdEc ? fs::path(".") : cwd);

    // Context-aware project dispatch (Jakob's Law): inside a zahlen.toml project,
    // `sync` and bare `remove <dep>` operate on the project unless forced global
    // via `zahlen toolchain ...` or global-only flags.
    const bool projectSync = !forceGlobal && command == "sync" && projectRoot.has_value() &&
                             args.positional.empty() && !args.Has("activate") && !args.Has("dry-run") && args.Value("version").empty();
    bool projectRemove = false;
    if (!forceGlobal && command == "remove" && projectRoot.has_value() && args.Value("package").empty() && !args.positional.empty()) {
        auto installed = store.Toolchains();
        const bool isToolchainId = installed && std::find(installed->begin(), installed->end(), args.positional[0]) != installed->end();
        projectRemove = !isToolchainId;
    }

    // Mutating commands take the store lock; read-only ones do not, so `zahlen
    // list` still answers while an install is running.
    const bool mutating = command == "install" || command == "sync" || command == "remove" || command == "use" || command == "key" || command == "remote" || command == "shims" ||
                          command == "add" || command == "lock";
    std::optional<StoreLock> lock;
    if (mutating) {
        auto acquired = StoreLock::Acquire(env.root);
        if (!acquired)
            return std::unexpected(std::move(acquired.error()));
        lock.emplace(std::move(*acquired));
    }

    if (command == "init") {
        if (args.positional.size() > 1)
            return std::unexpected(Fail {"init takes at most one project name", UsageError});
        const ProjectKind kind = args.Has("plugin") ? ProjectKind::Plugin : ProjectKind::App;
        return ProjectInit(store, cwdEc ? fs::path(".") : cwd, args.positional.empty() ? "" : args.positional[0], args.Has("force"), kind);
    }
    if (command == "clean") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        return ProjectClean(*root);
    }
    if (command == "add") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        auto synced = ProjectAdd(store, *root, args.positional, args.Value("from"), args.Has("offline"));
        if (!synced)
            return std::unexpected(std::move(synced.error()));
        return {};
    }
    if (command == "lock") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        auto synced = ProjectSync(store, *root, args.Value("from"), args.Has("offline"));
        if (!synced)
            return std::unexpected(std::move(synced.error()));
        return {};
    }
    if (projectSync) {
        auto synced = ProjectSync(store, *projectRoot, args.Value("from"), args.Has("offline"));
        if (!synced)
            return std::unexpected(std::move(synced.error()));
        return {};
    }
    if (projectRemove) {
        auto synced = ProjectRemove(store, *projectRoot, args.positional, args.Value("from"), args.Has("offline"));
        if (!synced)
            return std::unexpected(std::move(synced.error()));
        return {};
    }
    if (command == "build") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        auto opts = ParseBuildOptions(args);
        if (!opts)
            return std::unexpected(std::move(opts.error()));
        opts->cmakeArgs = args.positional;
        auto built = ProjectBuild(store, *root, *opts);
        if (!built)
            return std::unexpected(std::move(built.error()));
        return {};
    }
    if (command == "run") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        auto opts = ParseBuildOptions(args);
        if (!opts)
            return std::unexpected(std::move(opts.error()));
        auto rc = ProjectRun(store, *root, *opts, args.positional);
        if (!rc)
            return std::unexpected(std::move(rc.error()));
        if (*rc != 0)
            return std::unexpected(Fail {"executable exited with status " + std::to_string(*rc), *rc});
        return {};
    }
    if (command == "dist") {
        auto root = RequireProjectRoot();
        if (!root)
            return std::unexpected(std::move(root.error()));
        auto opts = ParseBuildOptions(args);
        if (!opts)
            return std::unexpected(std::move(opts.error()));
        opts->cmakeArgs = args.positional;
        auto out = ProjectDist(store, *root, *opts);
        if (!out)
            return std::unexpected(std::move(out.error()));
        return {};
    }

    if (command == "install")
        return CommandInstall(store, args);
    if (command == "sync")
        return CommandSync(store, args);
    if (command == "verify")
        return CommandVerify(store, args);
    if (command == "list")
        return CommandList(store, args);
    if (command == "info")
        return CommandInfo(store, args);
    if (command == "env")
        return CommandEnv(store, args);
    if (command == "which")
        return CommandWhich(store, args);
    if (command == "key")
        return CommandKey(store, args);
    if (command == "remote")
        return CommandRemote(store, args);
    if (command == "prefix") {
        auto prefix = store.Prefix(args.positional.empty() ? "" : args.positional[0]);
        if (!prefix)
            return std::unexpected(std::move(prefix.error()));
        std::printf("%s\n", ToUtf8(*prefix).c_str());
        return {};
    }
    if (command == "use") {
        if (args.positional.size() != 1)
            return std::unexpected(Fail {"use needs exactly one toolchain id", UsageError});
        const std::string id     = args.positional[0];
        auto              active = store.Active();
        if (!active)
            return std::unexpected(std::move(active.error()));
        if (active->has_value() && **active != id) {
            log::Warn("switching changes future builds only: already-linked binaries keep the "
                      "toolchain they were built against");
        }
        auto switched = store.SetActive(id);
        if (!switched)
            return std::unexpected(std::move(switched.error()));
        log::Say("active toolchain: " + id);
        auto prefix = store.Prefix();
        if (!prefix)
            return std::unexpected(std::move(prefix.error()));
        log::Say("prefix: " + ToUtf8(*prefix));
        return {};
    }
    if (command == "remove") {
        if (args.positional.empty() && args.Value("package").empty()) {
            return std::unexpected(Fail {"remove needs a toolchain id, or --package <name>", UsageError});
        }
        if (!args.Value("package").empty()) {
            auto removed = store.RemovePackage(args.Value("package"), args.positional.empty() ? "" : args.positional[0]);
            if (!removed)
                return std::unexpected(std::move(removed.error()));
        } else {
            auto removed = store.RemoveToolchain(args.positional[0], args.Has("force"));
            if (!removed)
                return std::unexpected(std::move(removed.error()));
        }
        return {};
    }
    if (command == "shims") {
        if (args.positional.empty())
            return std::unexpected(Fail {"shims needs enable or disable", UsageError});
        if (args.positional[0] == "enable") {
            return store.ShimsEnable();
        } else if (args.positional[0] == "disable") {
            return store.ShimsDisable();
        } else {
            return std::unexpected(Fail {"shims needs enable or disable", UsageError});
        }
        return {};
    }
    return std::unexpected(Fail {"unknown command '" + command + "' ('zahlen --help' lists them)", UsageError});
}

}} // namespace ZHLN

// The single place that turns a failure into an exit status. Everything below
// reports by returning; nothing unwinds.
int main(int argc, char** argv) {
    auto result = ZHLN::Run(argc, argv);
    if (!result) {
        std::fprintf(stderr, "zahlen: error: %s\n", result.error().message.c_str());
        return result.error().code;
    }
    return 0;
}
