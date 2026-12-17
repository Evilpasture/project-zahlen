// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Common.h>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/BuildMode.hpp>
#include <Zahlen/Core/ByteSink.hpp>
#include <Zahlen/Render/DeviceLostPolicy.hpp>
#include <Zahlen/Render/ValidationMode.hpp>
#include <bit>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <version>

#if defined(__APPLE__) && defined(__MACH__)
#include <TargetConditionals.h>
#endif

// ZHLN_VERSION_MAJOR/MINOR/PATCH come from the generated <Zahlen/Version.hpp>,
// which the top-level CMakeLists.txt configures from PROJECT_VERSION -- the one
// hand-written version number in the tree. Nothing here names a version.
#include <Zahlen/Version.hpp>

#define ZHLN_STR_HELPER(x) #x
#define ZHLN_STR(x)        ZHLN_STR_HELPER(x)

#define ZHLN_VERSION_STR ZHLN_STR(ZHLN_VERSION_MAJOR) "." ZHLN_STR(ZHLN_VERSION_MINOR) "." ZHLN_STR(ZHLN_VERSION_PATCH)

#ifndef ZHLN_TARGET_TRIPLE
#define ZHLN_TARGET_TRIPLE "unknown"
#endif

namespace ZHLN {

constexpr std::string_view GetSTLVersion() noexcept {
#if defined(_LIBCPP_VERSION)
    return "LLVM libc++ " ZHLN_STR(_LIBCPP_VERSION);
#elif defined(__GLIBCXX__)
#if defined(_GLIBCXX_RELEASE)
    return "GNU libstdc++ " ZHLN_STR(_GLIBCXX_RELEASE) " (Date: " ZHLN_STR(__GLIBCXX__) ")";
#else
    return "GNU libstdc++ (Date: " ZHLN_STR(__GLIBCXX__) ")";
#endif
#elif defined(_MSVC_STL_VERSION)
    return "MSVC STL " ZHLN_STR(_MSVC_STL_VERSION);
#else
    return "Unknown Standard Library";
#endif
}

struct Version {
    uint32_t                          major;
    uint32_t                          minor;
    uint32_t                          patch;
    static constexpr std::string_view String = ZHLN_VERSION_STR;
};

inline constexpr Version EngineVersion {.major = ZHLN_VERSION_MAJOR, .minor = ZHLN_VERSION_MINOR, .patch = ZHLN_VERSION_PATCH};

ZHLN_API auto GetGitCommitHash() noexcept -> std::string_view;

#if defined(__clang__)
inline constexpr std::string_view Compiler = "Clang (" __VERSION__ ")";
#elif defined(__GNUC__)
inline constexpr std::string_view Compiler = "GCC (" __VERSION__ ")";
#elif defined(_MSC_VER)
inline constexpr std::string_view Compiler = "MSVC";
#else
inline constexpr std::string_view Compiler = "Unknown Compiler";
#endif

#if defined(NDEBUG)
inline constexpr std::string_view BuildType = "Release";
#else
inline constexpr std::string_view BuildType = "Debug";
#endif

#if defined(ZHLN_DEBUG)
inline constexpr bool isDebug = true;
#else
inline constexpr bool isDebug = false;
#endif

#if defined(__ASAN_ENABLED__)
inline constexpr std::string_view Sanitizers = "enabled";
#else
inline constexpr std::string_view Sanitizers = "disabled";
#endif

#if defined(_WIN32) || defined(_WIN64)
inline constexpr std::string_view PlatformName = "Windows";
inline constexpr bool             isWindows    = true;
inline constexpr bool             isLinux      = false;
inline constexpr bool             isMac        = false;
#elif defined(__linux__) && !defined(__ANDROID__)
inline constexpr std::string_view PlatformName = "Linux";
inline constexpr bool             isWindows    = false;
inline constexpr bool             isLinux      = true;
inline constexpr bool             isMac        = false;
#elif defined(__APPLE__) && defined(__MACH__)
#if TARGET_OS_MAC && !TARGET_OS_IPHONE
inline constexpr std::string_view PlatformName = "macOS";
inline constexpr bool             isWindows    = false;
inline constexpr bool             isLinux      = false;
inline constexpr bool             isMac        = true;
#else
inline constexpr std::string_view PlatformName = "Apple iOS/Other";
inline constexpr bool             isWindows    = false;
inline constexpr bool             isLinux      = false;
inline constexpr bool             isMac        = false;
#endif
#else
inline constexpr std::string_view PlatformName = "Unknown Platform";
inline constexpr bool             isWindows    = false;
inline constexpr bool             isLinux      = false;
inline constexpr bool             isMac        = false;
#endif

#if defined(ZHLN_PROJECT_ROOT)
static constexpr std::string_view ProjectRoot = ZHLN_PROJECT_ROOT;
#else
static constexpr std::string_view ProjectRoot = "";
#endif

#if defined(__x86_64__) || defined(_M_X64)
inline constexpr std::string_view Architecture = "x86_64";
inline constexpr bool             isX64        = true;
inline constexpr bool             isARM64      = false;
#elif defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::string_view Architecture = "ARM64";
inline constexpr bool             isX64        = false;
inline constexpr bool             isARM64      = true;
#else
inline constexpr std::string_view Architecture = "Unknown Arch";
inline constexpr bool             isX64        = false;
inline constexpr bool             isARM64      = false;
#endif

#if defined(__x86_64__) || defined(_M_X64)
inline constexpr size_t CacheLineSize = 64;
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(__APPLE__)
inline constexpr size_t CacheLineSize = 128;
#else
inline constexpr size_t CacheLineSize = 64;
#endif
#else
inline constexpr size_t CacheLineSize = 64;
#endif

inline constexpr bool isLittleEndian = (std::endian::native == std::endian::little);
inline constexpr bool isBigEndian    = (std::endian::native == std::endian::big);

#if defined(ZHLN_IN_DOCKER)
inline constexpr bool isDocker = true;
#else
inline constexpr bool isDocker = false;
#endif

struct PhysicsConfig {
    uint32_t maxBodies             = 1024;
    uint32_t maxBodyPairs          = 1024;
    uint32_t maxContactConstraints = 1024;
    uint32_t tempAllocatorSize     = 32 * 1024 * 1024;
};

// The one value that configures an engine and its kernel/renderer. Hosts own
// their callback composition separately; no CLI or process commands live here.
struct EngineConfig {
    PhysicsConfig physics {.maxBodies = 5000, .maxBodyPairs = 10000, .maxContactConstraints = 10000,
                           .tempAllocatorSize = 64 * 1024 * 1024};
    String64       appName {"Zahlen Engine"};
    uint32_t       width          = 1280;
    uint32_t       height         = 720;
    bool           vsync          = true;
    bool           fullscreen     = false;
    ValidationMode   validationMode   = ValidationMode::On;
    // Reflected by CLI::Parser as `--device-lost-policy <Recover|Terminate>`
    // using exact enumerator casing, matching `validationMode` and `logLevel`.
    DeviceLostPolicy deviceLostPolicy = DeviceLostPolicy::Recover;
    bool             headless         = false;
    bool           enableMeshShading = true;
    // Vulkan pipeline binaries (VK_KHR_pipeline_binary) are only a cache:
    // pipeline creation falls back to full compilation when the store is
    // disabled. Turning this off skips the global-key query at renderer
    // startup, the host-side cache load/persist, and all store lookups -- the
    // escape hatch for driver stacks where the pipeline-binary entry points
    // misbehave.
    bool           enablePipelineBinaries = true;
    // Non-owning input: Kernel copies these bytes into its own storage before
    // creating a renderer, including for later device-lost recovery.
    std::span<const uint8_t> initialPipelineBinaryData;
    // A null sink means a fault is still reported on stderr and the vendor
    // binary is dropped -- there is nowhere in the engine to put it.
    ByteSink crashDumpSink     = nullptr;
    void*    crashDumpSinkUser = nullptr;
    // Pipeline binaries are not pushed back: they are a cache, not an event, and
    // the host owns the engine's lifetime, so it pulls them from
    // Graphics()->PipelineBinaryData() right before letting go. The input side is
    // initialPipelineBinaryData above.
    // Seeds EngineImpl::maxFramesPerSecond at creation and is never read
    // again -- the loop asks the engine, not this struct. The field name is
    // the CLI contract: CLI::Parser derives --fps-limit from it by reflection.
    uint32_t fpsLimit = 0;
    LogLevel logLevel = LogLevel::Moderate;
};

}
