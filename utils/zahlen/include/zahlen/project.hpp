// zahlen -- project manifest (zahlen.toml), lockfile (zahlen.lock), and CMake
// build/dist orchestration.
#pragma once

#include "zahlen/zahlen.hpp"
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ZHLN {

inline constexpr std::string_view ProjectManifestFile  = "zahlen.toml";
inline constexpr std::string_view ProjectLockFile      = "zahlen.lock";
inline constexpr std::string_view ProjectCacheDir      = ".zahlen";
inline constexpr std::string_view ProjectCMakeHookFile = "zahlen.cmake";

enum class ProjectKind : uint8_t {
    App,
    Plugin,
};

struct PluginMetadata {
    std::string              name;        // unique plugin id (lowercase [a-z0-9_.-], defaults from [project].name)
    std::string              description; // optional human-readable description
    std::vector<std::string> requiresList;
    std::vector<std::string> optionalRequires;
    uint32_t                 api       = 1;
    bool                     autoLoad  = false;
    bool                     hotReload = true;
};

struct ProjectManifest {
    std::string                        name;
    std::string                        version = "0.1.0";
    std::string                        engine  = "*"; // "*", version/tag ("0.15.2" / "v0.15.2"), or exact toolchain id
    ProjectKind                        kind    = ProjectKind::App;
    PluginMetadata                     plugin;
    std::vector<std::string>           sources;
    std::vector<std::string>           includeDirs;
    std::vector<std::string>           assets;
    std::string                        cmakeHook;             // optional [build].cmake hook path (defaults to zahlen.cmake if present)
    std::string                        buildType = "Release"; // Release | Debug | RelWithDebInfo
    std::string                        remote    = "official";
    std::map<std::string, std::string> dependencies; // component/package -> version requirement ("*")
};

struct LockedPackage {
    std::string              name;
    std::string              component;
    std::string              sha256;
    std::vector<std::string> requiresList;
    std::vector<std::string> provides;
};

struct ProjectLock {
    int                        version = 1;
    std::string                toolchainId;
    std::string                engine;
    std::string                profile;
    std::string                abi;
    std::string                remote = "official";
    std::vector<LockedPackage> packages;
};

struct ProjectBuildOptions {
    std::string buildType; // empty -> manifest.buildType
    bool        offline = false;
    bool        clean   = false;
    bool        noBuild = false;
    std::string remoteOverride;
    std::string              distOut; // empty -> <project>/dist
    std::vector<std::string> cmakeArgs;
};

// Walk upward from start searching for zahlen.toml.
auto FindProjectRoot(const fs::path& start) -> std::optional<fs::path>;

auto ReadProjectManifest(const fs::path& path) -> std::expected<ProjectManifest, Fail>;
auto WriteProjectManifest(const fs::path& path, const ProjectManifest& manifest) -> std::expected<void, Fail>;

auto ReadProjectLock(const fs::path& path) -> std::expected<ProjectLock, Fail>;
auto WriteProjectLock(const fs::path& path, const ProjectLock& lock) -> std::expected<void, Fail>;

// Generate companion zahlen_plugin_<name>.manifest.toml from manifest metadata.
auto PluginLibraryStem(const ProjectManifest& manifest) -> std::string;
auto RenderPluginManifest(const ProjectManifest& manifest) -> std::expected<std::string, Fail>;

// Generate .zahlen/generated/CMakeLists.txt content from manifest + lock + store prefix.
auto RenderProjectCMakeLists(const fs::path& projectRoot, const ProjectManifest& manifest, const ProjectLock& lock, const fs::path& prefix)
    -> std::expected<std::string, Fail>;

// High-level project verbs (Jakob's Law: Cargo / uv conventions).
auto ProjectInit(Store& store, const fs::path& dir, const std::string& requestedName, bool force, ProjectKind kind = ProjectKind::App)
    -> std::expected<void, Fail>;
auto ProjectSync(Store& store, const fs::path& projectRoot, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail>;
auto ProjectAdd(Store& store, const fs::path& projectRoot, const std::vector<std::string>& packages, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail>;
auto ProjectRemove(Store& store, const fs::path& projectRoot, const std::vector<std::string>& packages, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail>;
auto ProjectBuild(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options) -> std::expected<fs::path, Fail>;
auto ProjectRun(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options, const std::vector<std::string>& appArgs)
    -> std::expected<int, Fail>;
auto ProjectDist(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options) -> std::expected<fs::path, Fail>;
auto ProjectClean(const fs::path& projectRoot) -> std::expected<void, Fail>;

} // namespace ZHLN
