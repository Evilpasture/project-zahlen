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
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/String.hpp>

#include <cstdint>
#include <expected>
#include <type_traits>

namespace ZHLN {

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

// Optional ChainInNode slice for CreateEngine. Emitted by CreateEngine only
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

// Exported DSO entrypoints stay in ZHLN::COM so the version script can name
// them. There are no default arguments here on purpose: a default is evaluated
// in the caller's translation unit, so a defaulted argument is a value the
// caller chose, not one the library agreed to. The inline ZHLN::CreateEngine
// overloads below keep their defaults, because they never cross the boundary.
//
// Returns a raw pointer rather than Ref<IEngine>: Result<T> carries T across
// the boundary by value and so requires a trivially copyable T, which a
// reference-counting handle is not. The reference is already taken -- adopt
// it, do not AddRef it. Pass nullptr (or COM::InChain()) for defaults.
//
// What makes this safe to call from a plugin built against another header set
// is the symbol itself: the mangled name below encodes both parameter types, so
// the dynamic linker resolves this exact signature or fails to load at all.
// Named explicitly, as ZHLN::COM::CreateEngine(...). The owning std::expected
// spelling that most callers want is ZHLN::CreateEngine, declared below.
ZHLN_API auto CreateEngine(
    const ChainInNode* configChain,
    ILogger*           logger
) noexcept -> COM::Result<IEngine*>;

using CreateEngineFn = Result<IEngine*> (*)(const ChainInNode*, ILogger*) noexcept;
static_assert(AuditFunctionABI<static_cast<CreateEngineFn>(&CreateEngine)>(),
              "CreateEngine violates the COM ABI rules.");

// Returns an AddRef'd character view owned independently of the DSO mapping;
// adopt with COM::AdoptArrayView<char> or COM::CollectStringView.
[[nodiscard]] ZHLN_API auto RenderGraphDump(AAMode mode) noexcept -> COM::IArrayView<char>*;
static_assert(AuditFunctionABI<&RenderGraphDump>(), "RenderGraphDump violates the COM ABI rules.");

} // namespace COM

// The owning, std::expected-returning spellings. They are function *objects*
// rather than functions, and that is deliberate rather than decorative.
//
// The exported factories above are called ZHLN::COM::CreateEngine, and their
// first parameter is a COM::ChainInNode* -- so an unqualified call such as
// CreateEngine(COM::InChain(cfg), log) would pull ZHLN::COM into the overload
// set by argument-dependent lookup, and the two candidates would then differ
// only in return type. That call is ambiguous, and it is the natural way to
// write it.
//
// [basic.lookup.argdep] gives the way out: argument-dependent lookup is not
// performed at all when ordinary unqualified lookup finds a declaration that is
// neither a function nor a function template. A variable is neither, so these
// are variables, every existing unqualified call keeps working and keeps
// resolving here, and ZHLN::COM::CreateEngine stays reachable when -- and only
// when -- it is named.
//
// Inline, so std::expected is built and consumed in the consumer's own
// translation unit and never travels across the boundary.
struct CreateEngineOwned {
    [[nodiscard]] auto operator()(
        const COM::ChainInNode* configChain = nullptr,
        ILogger*                logger      = nullptr
    ) const noexcept -> std::expected<COM::Ref<IEngine>, COM::Error> {
        const COM::Result<IEngine*> created = COM::CreateEngine(configChain, logger);
        if (!created.HasValue()) return std::unexpected(created.Error());
        // The engine came out of the shared library, so its static type is a
        // claim until its own QueryInterface confirms it.
        COM::Ref<IEngine> engine = COM::VerifyAndAdopt(created.Value());
        if (!engine) return std::unexpected(COM::Error::LayoutMismatch);
        return engine;
    }

    [[nodiscard]] auto operator()(
        const EngineConfig& cfg,
        ILogger*            logger = nullptr
    ) const noexcept -> std::expected<COM::Ref<IEngine>, COM::Error> {
        const DeviceLostConfig deviceLost {.policy = cfg.deviceLostPolicy};
        const COM::ChainInNode deviceLostNode = COM::MakeInNode(deviceLost);
        const COM::ChainInNode* tail = cfg.deviceLostPolicy != DeviceLostPolicy::Recover ? &deviceLostNode : nullptr;
        return (*this)(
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
    }
};
inline constexpr CreateEngineOwned CreateEngine {};

} // namespace ZHLN
