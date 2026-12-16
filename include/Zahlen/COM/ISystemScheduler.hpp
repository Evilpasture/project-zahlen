// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ISystemScheduler.hpp
//
// Parallel ECS system scheduling over the COM ABI. Plugins register pure-data
// System::Spec nodes into the engine's PrePhysicsGraph, UpdateGraph, or RenderGraph with explicit
// component and event Read/Write access declarations (using System::Read<T>(),
// System::Write<T>(), System::ReadEvent<E>(), and System::WriteEvent<E>()).
//
// Built-in core anchor names usable with System::Spec::anchor:
//   - System::Stage::PrePhysics: user systems run before the fixed-step physics loop.
//   - System::Stage::FixedStep: user systems run once per 60 Hz physics
//     substep, after impulse playback and before the physics step.
//   - System::Stage::Update: "VisualInterpolationSystem", "ArticulationSystem",
//     "TransformSystem", "AudioSystem", "TickLifespans"
//   - System::Stage::Render: "ExternalPreRenderWrites", "CameraSystem", "LODSystem",
//     "DecalSystem", "LightingSystem", "CullingSystem"

#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IAudioPost.hpp>
#include <Zahlen/COM/ICommandBuffer.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>

#include <cstdint>
#include <type_traits>

namespace ZHLN::System {

enum class Error : uint8_t {
    NullArgument            ZHLN_ANNOTATION(ZHLN::Description<"Required descriptor chain or callback pointer is null."> {})                            = 1,
    InvalidArgument         ZHLN_ANNOTATION(ZHLN::Description<"System specification field is empty, malformed, or out of bounds."> {})                  = 2,
    DuplicateName           ZHLN_ANNOTATION(ZHLN::Description<"A system with the same name is already registered in this stage."> {})                   = 3,
    AnchorNotFound          ZHLN_ANNOTATION(ZHLN::Description<"Requested Before/After anchor system name does not exist in this stage."> {})            = 4,
    ComponentLayoutMismatch ZHLN_ANNOTATION(ZHLN::Description<"Declared component size, alignment, or LayoutHash disagrees with ECS storage."> {})      = 5,
    ComponentNotAccessible  ZHLN_ANNOTATION(ZHLN::Description<"Component is an unpublished native type or a read-only component requested writable."> {}) = 6,
    ConflictingAccess       ZHLN_ANNOTATION(ZHLN::Description<"System declares conflicting overlapping accesses to the same component."> {})            = 7,
    UnsupportedStage        ZHLN_ANNOTATION(ZHLN::Description<"Requested System::Stage value is not recognized."> {})                                   = 8,
    SchedulerBusy           ZHLN_ANNOTATION(ZHLN::Description<"Cannot add or remove systems while a frame graph is executing."> {})                     = 9,
    AllocationFailed        ZHLN_ANNOTATION(ZHLN::Description<"Failed to allocate scheduled system node state."> {})                                    = 10,
};

enum class Stage : uint8_t {
    Update     = 0, // Parallel simulation graph (UpdateGraph, before MainECBPlayback / SceneCleanup).
    Render     = 1, // Parallel visibility/extraction graph (RenderGraph, before RenderSystem).
    PrePhysics = 2, // Parallel graph run once before the fixed-step physics loop.
    FixedStep  = 3, // Parallel graph run once per 60 Hz physics substep, after impulse playback and before the physics step.
};

enum class Placement : uint8_t {
    Append = 0, // Append in registration order; runs in parallel unless hazard edges serialize it.
    Before = 1, // Place immediately before `anchor` with an explicit ordering edge to `anchor`.
    After  = 2, // Place immediately after `anchor` with an explicit ordering edge from `anchor`.
};

struct ComponentAccess {
    COM::StringView typeName {};
    uint32_t   size       = 0;
    uint32_t   alignment  = 0;
    uint64_t   layoutHash = 0;
    bool       writable   = false;
};

struct EventAccess {
    COM::StringView typeName {};
    uint32_t   size       = 0;
    uint32_t   alignment  = 0;
    uint64_t   layoutHash = 0;
    bool       writable   = false;
};

struct RunContext {
    float                            dt         = 0.0f;
    float                            alpha      = 0.0f;
    uint64_t                         frameIndex = 0;
    ICommandBuffer*                  commands   = nullptr; // non-null only when System::Spec::usesCommandBuffer == true
    IEventBus*                       events     = nullptr; // borrowed engine event bus
    COM::Span<const ComponentSlice>  slices {};            // 1:1 with System::Spec::accesses, resolved fresh each run
    const IActionReader*             actions    = nullptr; // borrowed, read-only action/device queries
    IAudioPost*                      audio      = nullptr; // borrowed audio post capability
    ILogger*                         logger     = nullptr; // borrowed engine logger
    IServiceRegistry*                services   = nullptr; // borrowed service registry
    ISimulation*                     simulation = nullptr; // borrowed physics capability
};

using Callback        = void (*)(const RunContext* ctx, void* userdata) noexcept;
using ResetCallback   = void (*)(void* userdata) noexcept;
using DestroyCallback = void (*)(void* userdata) noexcept;

struct Spec {
    COM::StringView                  name {};
    Stage                       stage             = Stage::Update;
    Placement                   placement         = Placement::Append;
    COM::StringView                  anchor {};
    COM::Span<const ComponentAccess> accesses {};
    COM::Span<const EventAccess>     eventAccesses {};
    Callback                    run               = nullptr;
    void*                       userdata          = nullptr;
    bool                        usesCommandBuffer = false;
    // Declares that the callback consumes RunContext::simulation. The
    // scheduler serializes Simulation users against each other (a Service
    // hazard), and rejects the spec outside Stage::PrePhysics / FixedStep.
    bool                        usesSimulation    = false;
    bool                        enabled           = true;
    ResetCallback               reset             = nullptr; // called when ClearScene resets this system's state
    DestroyCallback             destroy           = nullptr; // called on unregister/teardown to free userdata
    uint64_t                    ownerTag          = 0;       // optional owner grouping for UnregisterSystemsByOwner
};

static_assert(std::is_standard_layout_v<ComponentAccess> && std::is_trivially_copyable_v<ComponentAccess>);
static_assert(std::is_standard_layout_v<EventAccess> && std::is_trivially_copyable_v<EventAccess>);
static_assert(std::is_standard_layout_v<RunContext> && std::is_trivially_copyable_v<RunContext>);
static_assert(std::is_standard_layout_v<Spec> && std::is_trivially_copyable_v<Spec>);

template <FixedComponent T>
[[nodiscard]] consteval auto Read() noexcept -> ComponentAccess {
    return ComponentAccess {
        .typeName   = Reflect::CanonicalTypeName<T>(),
        .size       = static_cast<uint32_t>(sizeof(T)),
        .alignment  = static_cast<uint32_t>(alignof(T)),
        .layoutHash = Reflect::LayoutHash<T>(),
        .writable   = false,
    };
}

template <FixedComponent T>
[[nodiscard]] consteval auto Write() noexcept -> ComponentAccess {
    return ComponentAccess {
        .typeName   = Reflect::CanonicalTypeName<T>(),
        .size       = static_cast<uint32_t>(sizeof(T)),
        .alignment  = static_cast<uint32_t>(alignof(T)),
        .layoutHash = Reflect::LayoutHash<T>(),
        .writable   = true,
    };
}

template <Event E>
[[nodiscard]] consteval auto ReadEvent() noexcept -> EventAccess {
    return EventAccess {
        .typeName   = Reflect::CanonicalTypeName<E>(),
        .size       = static_cast<uint32_t>(sizeof(E)),
        .alignment  = static_cast<uint32_t>(alignof(E)),
        .layoutHash = Reflect::LayoutHash<E>(),
        .writable   = false,
    };
}

template <Event E>
[[nodiscard]] consteval auto WriteEvent() noexcept -> EventAccess {
    return EventAccess {
        .typeName   = Reflect::CanonicalTypeName<E>(),
        .size       = static_cast<uint32_t>(sizeof(E)),
        .alignment  = static_cast<uint32_t>(alignof(E)),
        .layoutHash = Reflect::LayoutHash<E>(),
        .writable   = true,
    };
}

} // namespace ZHLN::System

template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::System::Error> = true;

namespace ZHLN {

struct ISystemScheduler : COM::IObject {
    // Registers a system described by a COM::InChain(System::Spec{...}) node
    // and recompiles the target graph. Returns a non-zero monotonic token.
    [[nodiscard]] virtual COM::Result<uint64_t, System::Error> RegisterSystem(
        const COM::ChainInNode* specChain
    ) noexcept = 0;

    virtual void UnregisterSystem(uint64_t token) noexcept = 0;
    virtual void UnregisterSystemsByOwner(uint64_t ownerTag) noexcept = 0;
    virtual bool SetSystemEnabled(uint64_t token, bool enabled) noexcept = 0;

    // True when any core or plugin system named `name` is present in `stage`.
    [[nodiscard]] virtual bool     HasSystem(System::Stage stage, COM::StringView name) const noexcept = 0;

    // Total number of nodes (core + plugin) currently registered in `stage`.
    [[nodiscard]] virtual uint32_t SystemCount(System::Stage stage) const noexcept = 0;

    // --- Consumer-TU ergonomics ---------------------------------------------

    [[nodiscard]] auto RegisterSystem(const System::Spec& spec) noexcept -> COM::Result<uint64_t, System::Error> {
        return RegisterSystem(COM::InChain(spec));
    }

    void UnregisterOwner(const void* owner) noexcept {
        UnregisterSystemsByOwner(COM::OwnerTag(owner));
    }

  protected:
    ~ISystemScheduler() = default;
};

static_assert(COM::AuditInterfaceABI<ISystemScheduler>(), "ISystemScheduler violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<ISystemScheduler> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        std::size_t h = CombinedContractHash<
            ISystemScheduler, ICommandBuffer, IEventBus, IActionContext, IActionReader, IAudioDevice, IAudioPost, ILogger, IServiceRegistry, ISimulation>();
        HashCombine(h, Reflect::LayoutHash<ComponentSlice>());
        HashCombine(h, Reflect::LayoutHash<System::ComponentAccess>());
        HashCombine(h, Reflect::LayoutHash<System::EventAccess>());
        HashCombine(h, Reflect::LayoutHash<System::RunContext>());
        HashCombine(h, Reflect::LayoutHash<System::Spec>());
        return h;
    }
};

} // namespace ZHLN::COM
