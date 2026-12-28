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
    MissingRequiredInterface ZHLN_ANNOTATION(ZHLN::Description<"A required capability interface in System::Spec::requiredInterfaces is not provided by this host."> {}) = 11,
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

class ComponentAccess;
class EventAccess;

template <FixedComponent T>
[[nodiscard]] consteval auto Read() noexcept -> ComponentAccess;
template <FixedComponent T>
[[nodiscard]] consteval auto Write() noexcept -> ComponentAccess;
template <Event E>
[[nodiscard]] consteval auto ReadEvent() noexcept -> EventAccess;
template <Event E>
[[nodiscard]] consteval auto WriteEvent() noexcept -> EventAccess;

// Only mintable via System::Read<T>() / System::Write<T>() so typeName, size,
// alignment, and layoutHash cannot disagree.
class ComponentAccess {
  public:
    constexpr ComponentAccess() noexcept = default;

    [[nodiscard]] constexpr auto TypeName() const noexcept -> COM::StringView { return _typeName; }
    [[nodiscard]] constexpr auto Size() const noexcept -> uint32_t { return _size; }
    [[nodiscard]] constexpr auto Alignment() const noexcept -> uint32_t { return _alignment; }
    [[nodiscard]] constexpr auto LayoutHash() const noexcept -> uint64_t { return _layoutHash; }
    [[nodiscard]] constexpr auto Writable() const noexcept -> bool { return _writable; }

  private:
    template <FixedComponent T>
    friend consteval auto Read() noexcept -> ComponentAccess;
    template <FixedComponent T>
    friend consteval auto Write() noexcept -> ComponentAccess;

    constexpr ComponentAccess(COM::StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, bool writable) noexcept
        : _typeName(typeName), _size(size), _alignment(alignment), _layoutHash(layoutHash), _writable(writable) {}

    COM::StringView _typeName {};
    uint32_t        _size       = 0;
    uint32_t        _alignment  = 0;
    uint64_t        _layoutHash = 0;
    bool            _writable   = false;
};

// Only mintable via System::ReadEvent<E>() / System::WriteEvent<E>() so
// typeName, size, alignment, and layoutHash cannot disagree.
class EventAccess {
  public:
    constexpr EventAccess() noexcept = default;

    [[nodiscard]] constexpr auto TypeName() const noexcept -> COM::StringView { return _typeName; }
    [[nodiscard]] constexpr auto Size() const noexcept -> uint32_t { return _size; }
    [[nodiscard]] constexpr auto Alignment() const noexcept -> uint32_t { return _alignment; }
    [[nodiscard]] constexpr auto LayoutHash() const noexcept -> uint64_t { return _layoutHash; }
    [[nodiscard]] constexpr auto Writable() const noexcept -> bool { return _writable; }

  private:
    template <Event E>
    friend consteval auto ReadEvent() noexcept -> EventAccess;
    template <Event E>
    friend consteval auto WriteEvent() noexcept -> EventAccess;

    constexpr EventAccess(COM::StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, bool writable) noexcept
        : _typeName(typeName), _size(size), _alignment(alignment), _layoutHash(layoutHash), _writable(writable) {}

    COM::StringView _typeName {};
    uint32_t        _size       = 0;
    uint32_t        _alignment  = 0;
    uint64_t        _layoutHash = 0;
    bool            _writable   = false;
};

struct RunContext {
    float                            dt         = 0.0f;
    float                            alpha      = 0.0f;
    uint64_t                         frameIndex = 0;
    ICommandBuffer*                  commands   = nullptr; // non-null only when System::Spec::usesCommandBuffer == true
    IEventBus*                       events     = nullptr; // borrowed engine event bus
    COM::Span<const ComponentSlice>  slices {};            // 1:1 with System::Spec::accesses, resolved fresh each run
    // Null on a host without that device (a headless ILogicWorld has neither).
    // A system taking ActionReader or AudioPost names the interface in
    // requiredInterfaces and is refused on such a host. Resolve() terminates if
    // it is reached with a null pointer all the same.
    const IActionReader*             actions    = nullptr; // borrowed, read-only action/device queries
    IAudioPost*                      audio      = nullptr; // borrowed audio post capability
    ILogger*                         logger     = nullptr; // borrowed engine logger; may be null, so it is not a required interface
    IServiceRegistry*                services   = nullptr; // borrowed service registry
    ISimulation*                     simulation = nullptr; // borrowed physics capability
};

// The system's per-frame entry point. The frame state arrives as a reflected
// chain node rather than a bare RunContext*, so this boundary is self-describing
// in the same way every other COM boundary is: the node carries the type ID,
// the layout hash and the size of what it points at, and the receiver confirms
// all three before reading a field. A system built against a different
// RunContext layout gets Error::LayoutMismatch instead of reading wrong bytes.
//
// The chain is valid only for the duration of the call. A system that wants to
// keep something from it copies the fields it needs out of the RunContext.
using Callback        = void (*)(const COM::ChainInNode* contextChain, void* userdata) noexcept;
using ResetCallback   = void (*)(void* userdata) noexcept;
using DestroyCallback = void (*)(void* userdata) noexcept;

// Names the chain parameter for a reader: a Callback's first argument is a
// System::ContextChain. Recover the RunContext with DispatchContext below.
using ContextChain = const COM::ChainInNode*;

// Recovers the RunContext from the chain the scheduler passed to a Callback and
// calls `fn` with it. Returns false when the chain did not carry a RunContext
// this build agrees with, in which case `fn` is not called at all -- so a
// drifted context is a skipped call, never undefined behaviour.
//
//   static void MoveSystem(System::ContextChain chain, void* userdata) noexcept {
//       System::DispatchContext(chain, [&](const System::RunContext& ctx) noexcept {
//           ...
//       });
//   }
template <typename Fn>
[[nodiscard]] inline auto DispatchContext(const COM::ChainInNode* contextChain, Fn&& fn) noexcept -> bool {
    bool dispatched = false;
    const COM::Result<void> outcome =
        COM::DispatchInChain<RunContext>(contextChain, [&](const RunContext& ctx) noexcept -> COM::Result<void> {
            dispatched = true;
            std::forward<Fn>(fn)(ctx);
            return COM::Success;
        });
    return dispatched && outcome.HasValue();
}

struct Spec {
    COM::StringView                  name {};
    Stage                       stage             = Stage::Update;
    Placement                   placement         = Placement::Append;
    COM::StringView                  anchor {};
    COM::Span<const ComponentAccess> accesses {};
    COM::Span<const EventAccess>     eventAccesses {};
    // Capability interfaces this system reads out of RunContext and cannot run
    // without, named by InterfaceIdOf<Iface>() -- for example
    // COM::InterfaceIdOf<IActionReader>(), COM::InterfaceIdOf<IAudioPost>() or
    // COM::InterfaceIdOf<ISimulation>(). The scheduler refuses the spec with
    // Error::MissingRequiredInterface when the host that will run it does not
    // provide one, instead of handing the system a null pointer to dereference
    // once per frame. Leave it empty when the system needs nothing beyond the
    // component slices it declared above.
    COM::Span<const COM::InterfaceID> requiredInterfaces {};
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
    return ComponentAccess(
        Reflect::CanonicalTypeName<T>(),
        static_cast<uint32_t>(sizeof(T)),
        static_cast<uint32_t>(alignof(T)),
        Reflect::LayoutHash<T>(),
        false
    );
}

template <FixedComponent T>
[[nodiscard]] consteval auto Write() noexcept -> ComponentAccess {
    return ComponentAccess(
        Reflect::CanonicalTypeName<T>(),
        static_cast<uint32_t>(sizeof(T)),
        static_cast<uint32_t>(alignof(T)),
        Reflect::LayoutHash<T>(),
        true
    );
}

template <Event E>
[[nodiscard]] consteval auto ReadEvent() noexcept -> EventAccess {
    return EventAccess(
        Reflect::CanonicalTypeName<E>(),
        static_cast<uint32_t>(sizeof(E)),
        static_cast<uint32_t>(alignof(E)),
        Reflect::LayoutHash<E>(),
        false
    );
}

template <Event E>
[[nodiscard]] consteval auto WriteEvent() noexcept -> EventAccess {
    return EventAccess(
        Reflect::CanonicalTypeName<E>(),
        static_cast<uint32_t>(sizeof(E)),
        static_cast<uint32_t>(alignof(E)),
        Reflect::LayoutHash<E>(),
        true
    );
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

