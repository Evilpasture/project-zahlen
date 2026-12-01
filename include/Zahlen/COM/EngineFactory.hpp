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
// RenderConfig, PhysicsConfig). Service pointers (ILogger*, IErrorRegistry*)
// travel directly as nullable factory parameters rather than single-pointer
// wrapper nodes. An older consumer passes only the slices it knows; new slices
// are added as separate structs without shifting a vtable or reading past a
// caller-allocated struct, and accidental layout edits to a shipped slice fail
// cleanly with Error::LayoutMismatch.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/COM/LoggerTypes.hpp>
#include <Zahlen/COM/ErrorTypes.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>

#include <cstdint>
#include <expected>
#include <type_traits>

namespace ZHLN::COM {

[[nodiscard]] consteval auto EngineContractHash() noexcept -> uint64_t {
    return CombinedContractHash<
        IEngine,
        IGraphicsDevice,
        ICapturedFrame,
        IMaterialView,
        IEntities,
        ISimulation,
        IAudioDevice,
        IAssetLibrary,
        IVirtualFile,
        IPrefabRig,
        IAssetImporter,
        IActionContext,
        IState,
        IDebugDraw,
        IFramePipeline,
        ILogger,
        ILoggerHub,
        IErrorRegistry,
        IArrayView<WindowID>,
        IArrayView<char>,
        IArrayView<Entity>,
        IArrayView<Physics::BodyID>,
        IArrayView<Physics::ContactEvent>,
        IArrayView<TriggerEvent>,
        IArrayView<SettingEntry>>();
}

struct AppConfig {
    String64 appName            {"Zahlen Engine"};
    LogLevel logLevel           = LogLevel::Moderate;
    uint32_t maxFramesPerSecond = 0;
};

struct WindowConfig {
    uint32_t width      = 1280;
    uint32_t height     = 720;
    bool     fullscreen = false;
    bool     vsync      = true;
    bool     headless   = false;
};

struct RenderConfig {
    ValidationMode      validationMode         = ValidationMode::On;
    bool                enableMeshShading      = true;
    bool                enablePipelineBinaries = true;
    Span<const uint8_t> initialPipelineBinary  = {};
    ByteSink            crashDumpSink          = nullptr;
    void*               crashDumpSinkUser      = nullptr;
};

static_assert(std::is_standard_layout_v<AppConfig> && std::is_trivially_copyable_v<AppConfig>);
static_assert(std::is_standard_layout_v<WindowConfig> && std::is_trivially_copyable_v<WindowConfig>);
static_assert(std::is_standard_layout_v<RenderConfig> && std::is_trivially_copyable_v<RenderConfig>);
static_assert(std::is_standard_layout_v<PhysicsConfig> && std::is_trivially_copyable_v<PhysicsConfig>);

// Returns a raw pointer rather than Ref<IEngine>: Result<T> carries T across
// the boundary by value and so requires a trivially copyable T, which a
// reference-counting handle is not. The reference is already taken -- adopt
// it, do not AddRef it. Pass nullptr (or COM::InChain()) for defaults.
// `contractHash` stamps the caller's compile-time view of every engine COM
// interface and inline Result<T>/Option<T> return layout; mismatches fail
// cleanly with Error::LayoutMismatch before any engine state is created.
ZHLN_API auto CreateEngineRaw(
    const ChainInNode* configChain  = nullptr,
    ILogger*           logger       = nullptr,
    IErrorRegistry*    errors       = nullptr,
    uint64_t           contractHash = EngineContractHash()
) noexcept -> Result<IEngine*>;

using CreateEngineRawFn = Result<IEngine*> (*)(const ChainInNode*, ILogger*, IErrorRegistry*, uint64_t) noexcept;
static_assert(AuditFunctionABI<static_cast<CreateEngineRawFn>(&CreateEngineRaw)>(),
              "CreateEngineRaw violates the COM ABI rules.");

// Inline, so std::expected is built and consumed in the consumer's own
// translation unit and never travels across the boundary.
[[nodiscard]] inline auto CreateEngine(
    const ChainInNode* configChain = nullptr,
    ILogger*           logger      = nullptr,
    IErrorRegistry*    errors      = nullptr
) noexcept -> std::expected<Ref<IEngine>, ErrorCode> {
    const Result<IEngine*> created = CreateEngineRaw(configChain, logger, errors);
    if (!created.HasValue()) return std::unexpected(created.error);
    return Ref<IEngine>::Adopt(created.value);
}

[[nodiscard]] inline auto CreateEngine(
    const EngineConfig& cfg,
    ILogger*            logger = nullptr,
    IErrorRegistry*     errors = nullptr
) noexcept -> std::expected<Ref<IEngine>, ErrorCode> {
    const Result<IEngine*> created = CreateEngineRaw(
        InChain(
            AppConfig {
                .appName            = cfg.appName,
                .logLevel           = cfg.logLevel,
                .maxFramesPerSecond = cfg.fpsLimit,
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
                .initialPipelineBinary  = Span<const uint8_t>(cfg.initialPipelineBinaryData.data(), cfg.initialPipelineBinaryData.size()),
                .crashDumpSink          = cfg.crashDumpSink,
                .crashDumpSinkUser      = cfg.crashDumpSinkUser,
            },
            cfg.physics
        ),
        logger,
        errors
    );
    if (!created.HasValue()) return std::unexpected(created.error);
    return Ref<IEngine>::Adopt(created.value);
}

[[nodiscard]] ZHLN_API auto RenderGraphDump(AAMode mode) noexcept -> StringView;

} // namespace ZHLN::COM
