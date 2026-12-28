// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Header-only Bevy-style system registration over the stable COM scheduler.

#include <Zahlen/ECS/Query.hpp>

#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IActionReader.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IAudioPost.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Core/Reflection/Callable.hpp>
#include <Zahlen/Engine/FrameTypes.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <expected>
#include <functional>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN {

class Commands {
  public:
    Commands() noexcept = default;
    explicit Commands(ICommandBuffer* buffer) noexcept: _buffer(buffer) {}

    [[nodiscard]] auto Spawn() const noexcept -> Entity { return _buffer != nullptr ? _buffer->CreateEntity() : Entity {}; }
    template <FixedComponent... Ts>
    [[nodiscard]] auto Spawn(const Ts&... components) const noexcept -> Entity {
        return _buffer != nullptr ? _buffer->template Spawn<Ts...>(components...) : Entity {};
    }
    void Despawn(Entity entity) const noexcept { if (_buffer != nullptr) _buffer->Despawn(entity); }
    // The transport Attach below can fail on raw bytes crossing a DLL
    // boundary, but T here is a compile-time type: size, alignment and
    // layout hash are consteval guarantees, so there is no layout error
    // left to report. Discard the transport result here instead of
    // making every system cast it away.
    template <FixedComponent T>
    void Attach(Entity entity, const T& component) const noexcept {
        if (_buffer != nullptr) {
            (void)_buffer->template Attach<T>(entity, component);
        }
    }
    template <FixedComponent T>
    void Detach(Entity entity) const noexcept { if (_buffer != nullptr) _buffer->template Detach<T>(entity); }

    [[nodiscard]] auto Get() const noexcept -> ICommandBuffer* { return _buffer; }

  private:
    ICommandBuffer* _buffer = nullptr;
};

template <Event E>
class EventReader {
  public:
    EventReader() noexcept = default;
    explicit EventReader(IEventBus* events) noexcept: _events(events) {}
    [[nodiscard]] auto Read() const noexcept -> COM::Result<COM::Span<const E>> {
        return _events != nullptr ? _events->template Read<E>() : COM::Error::InvalidArgument;
    }

  private:
    IEventBus* _events = nullptr;
};

template <Event E>
class EventWriter {
  public:
    EventWriter() noexcept = default;
    explicit EventWriter(IEventBus* events) noexcept: _events(events) {}
    [[nodiscard]] auto Publish(const E& event) const noexcept -> COM::Result<void> {
        return _events != nullptr ? _events->Publish(event) : COM::Error::InvalidArgument;
    }
    [[nodiscard]] auto PublishBatch(COM::Span<const E> events) const noexcept -> COM::Result<void> {
        return _events != nullptr ? _events->PublishBatch(events) : COM::Error::InvalidArgument;
    }

  private:
    IEventBus* _events = nullptr;
};

class ActionReader {
  public:
    ActionReader() noexcept = default;
    explicit ActionReader(const IActionReader* reader) noexcept: _reader(reader) {}
    [[nodiscard]] auto Get() const noexcept -> const IActionReader* { return _reader; }
    [[nodiscard]] auto operator->() const noexcept -> const IActionReader* { return _reader; }
    [[nodiscard]] explicit operator bool() const noexcept { return _reader != nullptr; }

  private:
    const IActionReader* _reader = nullptr;
};

// Borrowed physics capability for scheduled systems. Unlike the scoped
// ActionReader / AudioPost views, this is the full ISimulation surface:
// it is therefore restricted to Stage::PrePhysics and Stage::FixedStep
// (enforced by the scheduler), and systems declaring it are serialized
// against each other through a Service hazard.
class Simulation {
  public:
    Simulation() noexcept = default;
    explicit Simulation(ISimulation* simulation) noexcept: _simulation(simulation) {}
    [[nodiscard]] auto Get() const noexcept -> ISimulation* { return _simulation; }
    [[nodiscard]] auto operator->() const noexcept -> ISimulation* { return _simulation; }
    [[nodiscard]] explicit operator bool() const noexcept { return _simulation != nullptr; }

  private:
    ISimulation* _simulation = nullptr;
};

class AudioPost {
  public:
    AudioPost() noexcept = default;
    explicit AudioPost(IAudioPost* audio) noexcept: _audio(audio) {}
    [[nodiscard]] auto Get() const noexcept -> IAudioPost* { return _audio; }
    [[nodiscard]] auto operator->() const noexcept -> IAudioPost* { return _audio; }
    [[nodiscard]] explicit operator bool() const noexcept { return _audio != nullptr; }

  private:
    IAudioPost* _audio = nullptr;
};

template <typename T>
class Res {
  public:
    Res() noexcept = default;
    explicit Res(COM::Ref<T> service) noexcept: _service(std::move(service)) {}
    [[nodiscard]] auto operator->() const noexcept -> T* { return _service.Get(); }
    [[nodiscard]] auto operator*() const noexcept -> T& { return *_service; }
    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(_service); }

  private:
    COM::Ref<T> _service {};
};

// First-class optional COM service wrapper. Prefer this over
// std::optional<Res<T>>; ZHLN::Optional<Res<T>> is non-deduced when
// Optional.hpp selects its fallback alias.
template <typename T>
class OptionalRes {
  public:
    OptionalRes() noexcept = default;
    explicit OptionalRes(COM::Ref<T> service) noexcept: _service(std::move(service)) {}
    [[nodiscard]] auto Get() const noexcept -> T* { return _service.Get(); }
    [[nodiscard]] auto operator->() const noexcept -> T* { return _service.Get(); }
    [[nodiscard]] auto operator*() const noexcept -> T& { return *_service; }
    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(_service); }
    [[nodiscard]] auto has_value() const noexcept -> bool { return static_cast<bool>(_service); }

  private:
    COM::Ref<T> _service {};
};

template <typename T>
struct Local {
    T* ptr = nullptr;
    [[nodiscard]] auto operator->() const noexcept -> T* { return ptr; }
    [[nodiscard]] auto operator*() const noexcept -> T& { return *ptr; }
    [[nodiscard]] explicit operator bool() const noexcept { return ptr != nullptr; }
};

namespace SystemRegistrationDetail {

template <typename T> struct QueryTraits { static constexpr bool value = false; static constexpr size_t count = 0; };
template <typename... Ts> struct QueryTraits<Query<Ts...>> {
    static constexpr bool value = true;
    static constexpr size_t count = sizeof...(Ts);
    static consteval auto Accesses() { return Query<Ts...>::Accesses(); }
};

template <typename T> struct EventReaderTraits { static constexpr bool value = false; };
template <Event E> struct EventReaderTraits<EventReader<E>> { static constexpr bool value = true; using Type = E; };
template <typename T> struct EventWriterTraits { static constexpr bool value = false; };
template <Event E> struct EventWriterTraits<EventWriter<E>> { static constexpr bool value = true; using Type = E; };

template <typename T> struct ResTraits { static constexpr bool value = false; };
template <typename T> struct ResTraits<Res<T>> { static constexpr bool value = true; using Type = T; };
template <typename T> struct OptionalServiceTraits { static constexpr bool value = false; static constexpr bool isWrapper = false; };
template <typename T> struct OptionalServiceTraits<OptionalRes<T>> {
    static constexpr bool value = true;
    static constexpr bool isWrapper = true;
    using Type = T;
};
// The pattern names std::optional, not the Optional alias. When Optional.hpp
// takes its fallback branch (no C++26 std::optional<T&>), Optional<T> is spelled
// OptionalDetail::Select<T>::type, and a template argument that appears only
// behind that alias is non-deduced in a partial-specialization pattern -- so
// OptionalServiceTraits<Optional<Res<T>>> would silently never match. Prefer
// OptionalRes<T> for optional services.
template <typename T> struct OptionalServiceTraits<std::optional<Res<T>>> {
    static constexpr bool value = true;
    static constexpr bool isWrapper = false;
    using Type = T;
};
static_assert(OptionalServiceTraits<OptionalRes<IServiceRegistry>>::value);
static_assert(OptionalServiceTraits<std::optional<Res<IServiceRegistry>>>::value);
template <typename T> struct LocalTraits { static constexpr bool value = false; };
template <typename T> struct LocalTraits<Local<T>> { static constexpr bool value = true; using Type = T; };

template <typename Param>
using Clean = std::remove_cvref_t<Param>;

template <auto Fn, size_t I>
using Param = typename Reflect::CallableInspector<Fn>::template ParameterType<I>;

template <auto Fn, size_t... Is>
consteval auto CountAccesses(std::index_sequence<Is...>) -> size_t {
    return (size_t {0} + ... + QueryTraits<Clean<Param<Fn, Is>>>::count);
}

template <auto Fn, size_t... Is>
consteval auto CountEvents(std::index_sequence<Is...>) -> size_t {
    return (size_t {0} + ... + (EventReaderTraits<Clean<Param<Fn, Is>>>::value || EventWriterTraits<Clean<Param<Fn, Is>>>::value ? 1u : 0u));
}

template <auto Fn, size_t... Is>
consteval auto HasSimulation(std::index_sequence<Is...>) -> bool {
    return (false || ... || std::is_same_v<Clean<Param<Fn, Is>>, Simulation>);
}

template <auto Fn, size_t... Is>
consteval auto HasRes(std::index_sequence<Is...>) -> bool {
    return (false || ... || ResTraits<Clean<Param<Fn, Is>>>::value);
}

template <auto Fn, size_t... Is>
consteval auto HasCommands(std::index_sequence<Is...>) -> bool {
    return (false || ... || std::is_same_v<Clean<Param<Fn, Is>>, Commands>);
}

// Each wrapper parameter names one capability pointer in System::RunContext.
// Declaring it in System::Spec::requiredInterfaces is what lets the scheduler
// refuse the system up front on a host that does not provide that capability,
// instead of Resolve() below finding a null pointer mid-frame. Commands and the
// event wrappers also have to be named here for the same reason: Resolve()
// terminates rather than returning, so a missing capability is a hard stop
// unless it is caught at registration.
//
// A capability is either required, which means it is listed here and Resolve()
// terminates on a null pointer, or optional, which means it is not listed here
// and the system checks for null. ILogger* is the optional case today. Every
// other wrapper is required, and a system that can run without the capability
// does not take the wrapper for it.
template <typename T>
struct CapabilityOf {
    static constexpr bool            value = false;
    static constexpr COM::InterfaceID id {};
};
template <> struct CapabilityOf<Commands> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<ICommandBuffer>();
};
template <typename E> struct CapabilityOf<EventReader<E>> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<IEventBus>();
};
template <typename E> struct CapabilityOf<EventWriter<E>> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<IEventBus>();
};
template <> struct CapabilityOf<ActionReader> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<IActionReader>();
};
template <> struct CapabilityOf<AudioPost> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<IAudioPost>();
};
template <> struct CapabilityOf<Simulation> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<ISimulation>();
};
template <typename T> struct CapabilityOf<Res<T>> {
    static constexpr bool            value = true;
    static constexpr COM::InterfaceID id = COM::InterfaceIdOf<IServiceRegistry>();
};
// OptionalRes<T> and std::optional<Res<T>> are truly optional: they yield an
// empty value when IServiceRegistry (or the requested service) is absent.

template <auto Fn, size_t... Is>
consteval auto CountRequiredInterfaces(std::index_sequence<Is...>) -> size_t {
    return (size_t {0} + ... + (CapabilityOf<Clean<Param<Fn, Is>>>::value ? 1u : 0u));
}

// Duplicate IDs are collapsed: a system taking EventReader<A> and EventWriter<B>
// needs IEventBus once, not twice. The list carries its own count rather than
// relying on the array size, because collapsing duplicates leaves the tail of
// the array unused and a zeroed InterfaceID is not "no requirement" -- it is a
// requirement no host can satisfy.
template <size_t Capacity>
struct RequiredInterfaceList {
    std::array<COM::InterfaceID, (Capacity > 0 ? Capacity : 1)> ids {};
    size_t                                                    count = 0;
};

template <auto Fn, size_t... Is>
consteval auto BuildRequiredInterfaces(std::index_sequence<Is...>) {
    RequiredInterfaceList<CountRequiredInterfaces<Fn>(std::index_sequence<Is...> {})> out {};
    ([&] {
        using C = CapabilityOf<Clean<Param<Fn, Is>>>;
        if constexpr (C::value) {
            const COM::InterfaceID id   = C::id;
            bool                   seen = false;
            for (size_t i = 0; i < out.count; ++i) {
                if (out.ids[i] == id) seen = true;
            }
            if (!seen) out.ids[out.count++] = id;
        }
    }(), ...);
    return out;
}

template <auto Fn, size_t... Is>
consteval auto CountLocals(std::index_sequence<Is...>) -> size_t {
    return (size_t {0} + ... + (LocalTraits<Clean<Param<Fn, Is>>>::value ? 1u : 0u));
}

template <auto Fn, size_t I>
consteval auto QueryOffset() -> size_t {
    size_t offset = 0;
    [&]<size_t... Is>(std::index_sequence<Is...>) {
        (([&] { if constexpr (Is < I) offset += QueryTraits<Clean<Param<Fn, Is>>>::count; }()), ...);
    }(std::make_index_sequence<Reflect::CallableInspector<Fn>::ParameterCount()> {});
    return offset;
}

template <auto Fn, size_t... Is>
consteval auto BuildAccesses(std::index_sequence<Is...>) {
    constexpr size_t n = CountAccesses<Fn>(std::index_sequence<Is...> {});
    std::array<System::ComponentAccess, n> out {};
    size_t at = 0;
    ([&] {
        using Q = QueryTraits<Clean<Param<Fn, Is>>>;
        if constexpr (Q::value) {
            for (const auto access: Q::Accesses()) out[at++] = access;
        }
    }(), ...);
    return out;
}

template <auto Fn, size_t... Is>
consteval auto BuildEventAccesses(std::index_sequence<Is...>) {
    constexpr size_t n = CountEvents<Fn>(std::index_sequence<Is...> {});
    std::array<System::EventAccess, n> out {};
    size_t at = 0;
    ([&] {
        using E = Clean<Param<Fn, Is>>;
        if constexpr (EventReaderTraits<E>::value) out[at++] = System::ReadEvent<typename EventReaderTraits<E>::Type>();
        else if constexpr (EventWriterTraits<E>::value) out[at++] = System::WriteEvent<typename EventWriterTraits<E>::Type>();
    }(), ...);
    return out;
}

template <typename T>
struct LocalSlot {
    static_assert(std::default_initializable<T>, "Local<T> requires a default-initializable state type.");
    static_assert(std::is_nothrow_destructible_v<T>, "Local<T> must have a non-throwing destructor.");
    T value {};
    void Reset() noexcept {
        std::destroy_at(std::addressof(value));
        std::construct_at(std::addressof(value));
    }
};
struct EmptyLocalSlot { void Reset() noexcept {} };
template <typename Param> struct LocalSlotFor { using Type = EmptyLocalSlot; };
template <typename T> struct LocalSlotFor<Local<T>> { using Type = LocalSlot<T>; };

template <auto Fn, size_t A, size_t B, size_t N>
consteval auto LocalPairsUnique() -> bool {
    if constexpr (A >= N) {
        return true;
    } else if constexpr (B >= N) {
        return LocalPairsUnique<Fn, A + 1, A + 2, N>();
    } else {
        using Left = Clean<Param<Fn, A>>;
        using Right = Clean<Param<Fn, B>>;
        if constexpr (LocalTraits<Left>::value && LocalTraits<Right>::value && std::is_same_v<Left, Right>) {
            return false;
        }
        return LocalPairsUnique<Fn, A, B + 1, N>();
    }
}

template <auto Fn, size_t... Is>
consteval auto LocalsUnique(std::index_sequence<Is...>) -> bool {
    return LocalPairsUnique<Fn, 0, 1, sizeof...(Is)>();
}

template <auto Fn, size_t... Is>
struct UserState {
    std::tuple<typename LocalSlotFor<Clean<Param<Fn, Is>>>::Type...> locals {};
    bool missingResLogged = false;
    static void Reset(void* raw) noexcept {
        auto& state = *static_cast<UserState*>(raw);
        state.missingResLogged = false;
        std::apply([](auto&... slot) { (slot.Reset(), ...); }, state.locals);
    }
};

template <auto Fn, size_t I, typename State>
auto Resolve(const System::RunContext& context, State& state) {
    using P = Clean<Param<Fn, I>>;
    if constexpr (QueryTraits<P>::value) {
        auto query = P::FromSliceSpan(context.slices, QueryOffset<Fn, I>());
        if (!query.HasValue()) std::terminate();
        return query.Value();
    } else if constexpr (std::is_same_v<P, Commands>) {
        if (context.commands == nullptr) std::terminate();
        return Commands(context.commands);
    } else if constexpr (EventReaderTraits<P>::value) {
        if (context.events == nullptr) std::terminate();
        return P(context.events);
    } else if constexpr (EventWriterTraits<P>::value) {
        if (context.events == nullptr) std::terminate();
        return P(context.events);
    } else if constexpr (std::is_same_v<P, ActionReader>) {
        if (context.actions == nullptr) std::terminate();
        return ActionReader(context.actions);
    } else if constexpr (std::is_same_v<P, AudioPost>) {
        if (context.audio == nullptr) std::terminate();
        return AudioPost(context.audio);
    } else if constexpr (std::is_same_v<P, Simulation>) {
        if (context.simulation == nullptr) std::terminate();
        return Simulation(context.simulation);
    } else if constexpr (ResTraits<P>::value) {
        using T = typename ResTraits<P>::Type;
        static_assert(std::is_base_of_v<COM::IObject, T>, "Res<T> requires a COM interface service.");
        if (context.services == nullptr) return P {};
        auto service = context.services->Query<T>();
        if (!service) return P {};
        return P(std::move(service));
    } else if constexpr (OptionalServiceTraits<P>::value) {
        using T = typename OptionalServiceTraits<P>::Type;
        static_assert(std::is_base_of_v<COM::IObject, T>, "OptionalRes<T> requires a COM interface service.");
        if (context.services == nullptr) return P {};
        auto service = context.services->Query<T>();
        if (!service) return P {};
        if constexpr (OptionalServiceTraits<P>::isWrapper) {
            return P(std::move(service));
        } else {
            return P {Res<T>(std::move(service))};
        }
    } else if constexpr (LocalTraits<P>::value) {
        return Local<typename LocalTraits<P>::Type> {std::addressof(std::get<I>(state.locals).value)};
    } else if constexpr (std::is_same_v<P, FrameDt>) {
        return FrameDt {context.dt};
    } else if constexpr (std::is_same_v<P, FrameAlpha>) {
        return FrameAlpha {context.alpha};
    } else if constexpr (std::is_same_v<P, FrameIndex>) {
        return FrameIndex {context.frameIndex};
    } else if constexpr (std::is_same_v<P, ILogger*> || std::is_same_v<P, const ILogger*>) {
        // Logging is optional: the logger is the one capability a host may lend
        // as null, so it is not a required interface and a system that takes it
        // checks the pointer.
        return static_cast<P>(context.logger);
    } else {
        static_assert(!std::is_same_v<P, P>, "Unsupported AddSystem parameter. See Zahlen/ECS/Systems.hpp supported parameter list.");
    }
}

template <typename P>
[[nodiscard]] constexpr auto IsResolvedServicePresent(const P& arg) noexcept -> bool {
    if constexpr (ResTraits<Clean<P>>::value) {
        return static_cast<bool>(arg);
    } else {
        return true;
    }
}

template <auto Fn, size_t... Is>
void Invoke(const System::RunContext& context, UserState<Fn, Is...>& state) {
    if constexpr (HasRes<Fn>(std::index_sequence<Is...> {})) {
        auto resolved = std::tuple<Clean<Param<Fn, Is>>...> {Resolve<Fn, Is>(context, state)...};
        const bool ready = std::apply([](const auto&... arg) noexcept {
            return (IsResolvedServicePresent(arg) && ...);
        }, resolved);
        if (!ready) {
            if (!state.missingResLogged) {
                state.missingResLogged = true;
                ILogger::Error(
                    context.logger,
                    "system '{}' skipped: required Res<T> service is unavailable (use OptionalRes<T> for optional services).",
                    Reflect::CallableInspector<Fn>::NameCString()
                );
            }
            return;
        }
        std::apply([](auto&&... arg) {
            std::invoke(Fn, std::move(arg)...);
        }, std::move(resolved));
    } else {
        std::invoke(Fn, Resolve<Fn, Is>(context, state)...);
    }
}

template <auto Fn>
struct Registration {
    using Inspector = Reflect::CallableInspector<Fn>;
    static constexpr size_t kParameterCount = Inspector::ParameterCount();
    static constexpr auto kIndices = std::make_index_sequence<kParameterCount> {};
    static constexpr size_t kAccessCount = CountAccesses<Fn>(kIndices);
    static constexpr size_t kEventCount = CountEvents<Fn>(kIndices);
    static constexpr size_t kLocalCount = CountLocals<Fn>(kIndices);
    static constexpr bool kHasRes = HasRes<Fn>(kIndices);
    static constexpr bool kHasState = (kLocalCount != 0) || kHasRes;
    static constexpr auto kAccesses = BuildAccesses<Fn>(kIndices);
    static constexpr auto kEventAccesses = BuildEventAccesses<Fn>(kIndices);
    static constexpr auto kRequiredInterfaces = BuildRequiredInterfaces<Fn>(kIndices);
    using State = decltype([]<size_t... Is>(std::index_sequence<Is...>) { return UserState<Fn, Is...> {}; }(kIndices));

    static_assert(!Inspector::isMemberFunction, "AddSystem<&Fn>() requires a free or static function.");
    static_assert(std::is_void_v<typename Inspector::ReturnType>, "Scheduled systems must return void.");
    static_assert(LocalsUnique<Fn>(kIndices), "A system may declare each Local<T> type only once.");
    static_assert(kAccessCount == kAccesses.size());
    static_assert(kEventCount == kEventAccesses.size());
    static_assert(CountRequiredInterfaces<Fn>(kIndices) >= kRequiredInterfaces.count);

    static void Destroy(void* userdata) noexcept {
        delete static_cast<State*>(userdata);
    }

    // The frame state arrives as a chain node, so the layout is confirmed before
    // a single field is read. A system registered against a different
    // System::RunContext than the running host publishes does not execute this
    // call; it is skipped, not undefined behaviour.
    static void Run(System::ContextChain contextChain, void* userdata) noexcept {
        System::DispatchContext(contextChain, [&](const System::RunContext& context) noexcept {
            if constexpr (!kHasState) {
                State empty {};
                Invoke<Fn>(context, empty);
            } else {
                if (userdata == nullptr) return;
                Invoke<Fn>(context, *static_cast<State*>(userdata));
            }
        });
    }
};

} // namespace SystemRegistrationDetail

[[nodiscard]] inline auto RegisterSystem(
    ISystemScheduler& scheduler, System::Spec spec
) noexcept -> std::expected<uint64_t, System::Error> {
    const auto registered = scheduler.RegisterSystem(spec);
    if (!registered.HasValue()) return std::unexpected(registered.Error());
    return registered.Value();
}

template <auto Fn>
[[nodiscard]] auto RegisterSystem(
    ISystemScheduler& scheduler, System::Stage stage, System::Placement placement = System::Placement::Append,
    std::string_view anchor = {}, const void* owner = nullptr
) noexcept -> std::expected<uint64_t, System::Error> {
    using R = SystemRegistrationDetail::Registration<Fn>;
    using State = typename R::State;
    static_assert(R::kParameterCount == Reflect::CallableInspector<Fn>::ParameterCount());

    State* state = nullptr;
    if constexpr (R::kHasState) {
        state = new (std::nothrow) State();
        if (state == nullptr) return std::unexpected(System::Error::AllocationFailed);
    }

    const System::Spec spec {
        .name = COM::StringView(Reflect::CallableInspector<Fn>::NameCString()),
        .stage = stage,
        .placement = placement,
        .anchor = COM::StringView(anchor),
        .accesses = COM::Span<const System::ComponentAccess>(R::kAccesses.data(), R::kAccesses.size()),
        .eventAccesses = COM::Span<const System::EventAccess>(R::kEventAccesses.data(), R::kEventAccesses.size()),
        .requiredInterfaces = COM::Span<const COM::InterfaceID>(R::kRequiredInterfaces.ids.data(), R::kRequiredInterfaces.count),
        .run = &R::Run,
        .userdata = state,
        .usesCommandBuffer = SystemRegistrationDetail::HasCommands<Fn>(R::kIndices),
        .usesSimulation    = SystemRegistrationDetail::HasSimulation<Fn>(R::kIndices),
        .reset = R::kHasState ? &State::Reset : nullptr,
        .destroy = R::kHasState ? &R::Destroy : nullptr,
        .ownerTag = COM::OwnerTag(owner),
    };
    const auto registered = scheduler.RegisterSystem(spec);
    if (!registered.HasValue()) {
        if constexpr (R::kHasState) delete state;
        return std::unexpected(registered.Error());
    }
    return registered.Value();
}

template <auto Fn>
[[nodiscard]] auto AddSystem(
    ISystemScheduler& scheduler, System::Stage stage, System::Placement placement = System::Placement::Append,
    std::string_view anchor = {}, const void* owner = nullptr
) noexcept -> std::expected<uint64_t, System::Error> {
    return RegisterSystem<Fn>(scheduler, stage, placement, anchor, owner);
}

template <auto Fn>
[[nodiscard]] auto AddSystem(
    ISystemScheduler& scheduler, System::Stage stage, const void* owner
) noexcept -> std::expected<uint64_t, System::Error> {
    return RegisterSystem<Fn>(scheduler, stage, System::Placement::Append, {}, owner);
}

} // namespace ZHLN
