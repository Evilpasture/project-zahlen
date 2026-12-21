// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/EngineFactory.hpp
//
// The one symbol a consumer has to resolve out of libzahlen_engine. It is an
// ordinary C++ function: GCC and Clang both implement the Itanium C++ ABI, so
// the mangled name, the vtable layout and the calling convention agree without
// an extern "C" shim or a hand-written dispatch struct.
//
// Creation options cross as a non-intrusive reflected ChainInNode list
// (COM::InChain(...)) over granular config slices (AppConfig, WindowConfig,
// RenderConfig, PhysicsConfig). The ILogger* service travels directly as a
// nullable factory parameter rather than single-pointer wrapper nodes.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/LoggerTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/String.hpp>

#include <cstdint>
#include <expected>
#include <type_traits>

namespace ZHLN {

// Root creation contract: covers only IEngine and the interfaces directly
// reachable from its own virtual signatures. Subsystem capabilities are
// verified lazily and independently per plugin/caller via IEngine::Borrow.
[[nodiscard]] consteval auto EngineContractHash() noexcept -> uint64_t {
    return COM::CombinedContractHash<
        IEngine,
        ILogger,
        ILoggerHub>();
}

struct AppConfig {
    String64 appName  {"Zahlen Engine"};
    LogLevel logLevel = LogLevel::Moderate;
};

struct WindowConfig {
    uint32_t width      = 1280;
    uint32_t height     = 720;
    bool     fullscreen = false;
    bool     vsync      = true;
    bool     headless   = false;
};

struct RenderConfig {
    ValidationMode           validationMode         = ValidationMode::On;
    bool                     enableMeshShading      = true;
    bool                     enablePipelineBinaries = true;
    COM::Span<const uint8_t> initialPipelineBinary  = {};
    ByteSink                 crashDumpSink          = nullptr;
    void*                    crashDumpSinkUser      = nullptr;
};

// Optional ChainInNode slice for CreateEngineRaw. Emitted by CreateEngine only
// when non-default (DeviceLostPolicy::Terminate) so RenderConfig's reflected
// layout hash stays unchanged for existing callers, while an older engine
// library fails loudly with UnsupportedExtension instead of silently ignoring
// Terminate.
struct DeviceLostConfig {
    DeviceLostPolicy policy = DeviceLostPolicy::Recover;
};

static_assert(std::is_standard_layout_v<AppConfig> && std::is_trivially_copyable_v<AppConfig>);
static_assert(std::is_standard_layout_v<WindowConfig> && std::is_trivially_copyable_v<WindowConfig>);
static_assert(std::is_standard_layout_v<RenderConfig> && std::is_trivially_copyable_v<RenderConfig>);
static_assert(std::is_standard_layout_v<PhysicsConfig> && std::is_trivially_copyable_v<PhysicsConfig>);
static_assert(std::is_standard_layout_v<DeviceLostConfig> && std::is_trivially_copyable_v<DeviceLostConfig>);

namespace COM {

// Exported raw DSO entrypoints stay in ZHLN::COM for stable version-script rules.
// Returns a raw pointer rather than Ref<IEngine>: Result<T> carries T across
// the boundary by value and so requires a trivially copyable T, which a
// reference-counting handle is not. The reference is already taken -- adopt
// it, do not AddRef it. Pass nullptr (or COM::InChain()) for defaults.
ZHLN_API auto CreateEngineRaw(
    const ChainInNode* configChain  = nullptr,
    ILogger*           logger       = nullptr,
    uint64_t           contractHash = EngineContractHash()
) noexcept -> COM::Result<IEngine*>;

using CreateEngineRawFn = Result<IEngine*> (*)(const ChainInNode*, ILogger*, uint64_t) noexcept;
static_assert(AuditFunctionABI<static_cast<CreateEngineRawFn>(&CreateEngineRaw)>(),
              "CreateEngineRaw violates the COM ABI rules.");

// Returns an AddRef'd character view owned independently of the DSO mapping;
// adopt with COM::AdoptArrayView<char> or COM::CollectStringView.
[[nodiscard]] ZHLN_API auto RenderGraphDump(AAMode mode) noexcept -> COM::IArrayView<char>*;
static_assert(AuditFunctionABI<&RenderGraphDump>(), "RenderGraphDump violates the COM ABI rules.");

} // namespace COM

// Inline, so std::expected is built and consumed in the consumer's own
// translation unit and never travels across the boundary.
[[nodiscard]] inline auto CreateEngine(
    const COM::ChainInNode* configChain = nullptr,
    ILogger*                logger      = nullptr
) noexcept -> std::expected<COM::Ref<IEngine>, COM::Error> {
    const COM::Result<IEngine*> created = COM::CreateEngineRaw(configChain, logger);
    if (!created.HasValue()) return std::unexpected(created.Error());
    return COM::Ref<IEngine>::Adopt(created.Value());
}

[[nodiscard]] inline auto CreateEngine(
    const EngineConfig& cfg,
    ILogger*            logger = nullptr
) noexcept -> std::expected<COM::Ref<IEngine>, COM::Error> {
    const DeviceLostConfig  deviceLost {.policy = cfg.deviceLostPolicy};
    const COM::ChainInNode  deviceLostNode = COM::MakeInNode(deviceLost);
    const COM::ChainInNode* tail = cfg.deviceLostPolicy != DeviceLostPolicy::Recover ? &deviceLostNode : nullptr;
    const COM::Result<IEngine*> created = COM::CreateEngineRaw(
        COM::InChainWithTail(
            tail,
            AppConfig {
                .appName  = cfg.appName,
                .logLevel = cfg.logLevel,
            },
            WindowConfig {
                .width      = cfg.width,
                .height     = cfg.height,
                .fullscreen = cfg.fullscreen,
                .vsync      = cfg.vsync,
                .headless   = cfg.headless,
            },
            RenderConfig {
                .validationMode         = cfg.validationMode,
                .enableMeshShading      = cfg.enableMeshShading,
                .enablePipelineBinaries = cfg.enablePipelineBinaries,
                .initialPipelineBinary  = COM::Span<const uint8_t>(cfg.initialPipelineBinaryData.data(), cfg.initialPipelineBinaryData.size()),
                .crashDumpSink          = cfg.crashDumpSink,
                .crashDumpSinkUser      = cfg.crashDumpSinkUser,
            },
            cfg.physics
        ),
        logger
    );
    if (!created.HasValue()) return std::unexpected(created.Error());
    return COM::Ref<IEngine>::Adopt(created.Value());
}

} // namespace ZHLN
