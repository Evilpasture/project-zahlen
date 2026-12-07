// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/Defer.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/Math.hpp>
#include <Zahlen/Core/PageVector.hpp>
#include <Zahlen/Core/Pages.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/Core/Reflection/TypeKey.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Threading/Mutex.hpp>
#include <Zahlen/Threading/SharedMutex.hpp>
#include <Zahlen/Threading/Thread.hpp>
#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

namespace ZHLN::ECS {

template <typename T>
class EventReader;

template <typename T>
class EventWriter;

// Standard-layout, trivially copyable event types share one unified page-aligned
// byte channel across internal typed C++ publishers/readers and raw COM ABI
// publishers/readers (regardless of which side opens the channel first).
template <typename T>
inline constexpr bool IsByteEvent = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>;

enum class RawEventStatus : uint8_t {
    Ok = 0,
    InvalidArgument,
    LayoutMismatch,
};

struct RawEventReadResult {
    RawEventStatus             status = RawEventStatus::Ok;
    std::span<const std::byte> bytes {};
};

// Page-slab-backed, double-buffered ECS event bus shared between core C++
// systems and the COM IEventBus adapter.
//
// Design:
//   * Channel descriptors are bump-allocated from page-aligned slabs. Every
//     channel maintains a pending write buffer (`primary`) guarded by a
//     per-channel write mutex, plus a committed front read buffer (`committed`)
//     populated atomically at frame boundaries via `SwapBuffers()`.
//   * POD event types (`IsByteEvent<T>`) use a single `ByteChannel` backed by
//     page-aligned `PageVector<std::byte>` (automatically satisfying every
//     alignment up to OS page size, e.g. 32/64-byte SIMD events) keyed by
//     `Reflect::TypeKey<T>() == Hash64(CanonicalTypeName<T>())`. Non-POD C++
//     events use `TypedChannel<T>` and reject raw COM byte access cleanly.
//   * Zero steady-state allocation across frames and `Drain<T>()`: swapping
//     flips `primary` <-> `committed` and clears the new `primary` while
//     retaining both mapped page allocations.
//   * Lock-free channel directory reads: channel nodes live at permanent slab
//     addresses in an atomic prepend-only intrusive list. Readers walk
//     `committed` with zero contention against concurrent multi-threaded
//     publishers appending to `primary`.
class EventBus {
  public:
    // The supplied resource must return memory aligned to GetPageSize() for
    // allocations of page-rounded byte counts. It remains caller-owned and must
    // outlive this bus (including any bus the contents are moved into). A null
    // resource uses the OS-page-backed default.
    EventBus() noexcept: EventBus(nullptr) {
    }
    explicit EventBus(std::pmr::memory_resource* pages) noexcept:
        _pages(pages != nullptr ? pages : OsPageMemoryResource()) {
    }
    ~EventBus() noexcept {
        Clear();
    }

    EventBus(const EventBus&)                    = delete;
    auto operator=(const EventBus&) -> EventBus& = delete;

    EventBus(EventBus&& other) noexcept: EventBus(other._pages) {
        TakeFrom(other);
    }

    auto operator=(EventBus&& other) noexcept -> EventBus& {
        if (this != &other) {
            MutexGuard init(_writerInitMutex);
            ClearLocked(); // Retire destination handles before adopting the source.
            TakeFrom(other);
        }
        return *this;
    }

    template <typename T>
        requires std::copy_constructible<T>
    void Push(const T& event) {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            EnsureTypedByteChannel<T>().AppendBytes(std::addressof(event), 1);
        } else {
            EnsureTypedChannel<T>().Emplace(event);
        }
    }

    template <typename T>
        requires std::move_constructible<T>
    void Push(T&& event)
        requires(!std::is_lvalue_reference_v<T>)
    {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            EnsureTypedByteChannel<T>().AppendBytes(std::addressof(event), 1);
        } else {
            EnsureTypedChannel<T>().Emplace(std::move(event));
        }
    }

    template <typename T, typename... Args>
        requires std::constructible_from<T, Args...>
    auto Emplace(Args&&... args) -> T& {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            return EnsureTypedByteChannel<T>().template EmplaceAs<T>(std::forward<Args>(args)...);
        } else {
            return EnsureTypedChannel<T>().Emplace(std::forward<Args>(args)...);
        }
    }

    template <typename T>
        requires std::copy_constructible<T>
    void PushRange(std::span<const T> events) {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if (events.empty()) {
            return;
        }
        if constexpr (IsByteEvent<T>) {
            EnsureTypedByteChannel<T>().AppendBytes(events.data(), events.size());
        } else {
            EnsureTypedChannel<T>().AppendRange(events);
        }
    }

    // Committed (front-buffer) events of type `T` in publish order (promoted
    // by `SwapBuffers()`). Safe to read concurrently with `Push`/`PublishRaw`.
    template <typename T>
    [[nodiscard]] auto View() const noexcept -> std::span<const T> {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            if (const auto* channel = FindByteChannelTyped<T>()) {
                return channel->template CommittedAs<T>();
            }
            return {};
        } else {
            if (const auto* channel = FindTypedChannel<T>()) {
                return channel->View();
            }
            return {};
        }
    }

    // Unswapped (back-buffer) events of type `T` queued since the last swap.
    // Call only when no concurrent publisher is modifying `T`.
    template <typename T>
    [[nodiscard]] auto PendingView() const noexcept -> std::span<const T> {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            if (const auto* channel = FindByteChannelTyped<T>()) {
                return channel->template PendingAs<T>();
            }
            return {};
        } else {
            if (const auto* channel = FindTypedChannel<T>()) {
                return channel->PendingView();
            }
            return {};
        }
    }

    template <typename T>
    [[nodiscard]] auto PendingCount() const noexcept -> size_t {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            if (const auto* channel = FindByteChannelTyped<T>()) {
                return channel->PendingCount();
            }
            return 0;
        } else {
            if (const auto* channel = FindTypedChannel<T>()) {
                return channel->PendingCount();
            }
            return 0;
        }
    }

    template <typename T>
    [[nodiscard]] auto Count() const noexcept -> size_t {
        return View<T>().size();
    }

    template <typename T>
    [[nodiscard]] auto Empty() const noexcept -> bool {
        return View<T>().empty();
    }

    template <typename T>
    [[nodiscard]] auto Reader() const noexcept -> EventReader<T>;

    template <typename T>
    [[nodiscard]] auto Writer() -> EventWriter<T>;

    // Visits every pending (back-buffer) event of type `T` in push order and
    // consumes them while retaining mapped pages for reuse. Events pushed
    // re-entrantly from inside `fn` land in the fresh `primary` buffer.
    template <typename T, typename Fn>
    auto Drain(Fn&& fn) -> size_t {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if constexpr (IsByteEvent<T>) {
            auto* channel = FindByteChannelTyped<T>();
            return channel != nullptr ? channel->template DrainAs<T>(std::forward<Fn>(fn)) : 0;
        } else {
            auto* channel = FindTypedChannel<T>();
            return channel != nullptr ? channel->Drain(std::forward<Fn>(fn)) : 0;
        }
    }

    // --- Raw schema-checked byte API (used by the COM IEventBus adapter) -----

    [[nodiscard]] auto EnsureRawChannel(
        std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
    ) noexcept -> RawEventStatus {
        ByteChannel* channel = nullptr;
        return GetOrCreateRawChannel(typeName, size, alignment, layoutHash, channel);
    }

    [[nodiscard]] auto PublishRaw(
        std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, const void* payload
    ) noexcept -> RawEventStatus {
        if (payload == nullptr) {
            return RawEventStatus::InvalidArgument;
        }
        ByteChannel*         channel = nullptr;
        const RawEventStatus st      = GetOrCreateRawChannel(typeName, size, alignment, layoutHash, channel);
        if (st != RawEventStatus::Ok) {
            return st;
        }
        channel->AppendBytes(payload, 1);
        return RawEventStatus::Ok;
    }

    [[nodiscard]] auto PublishBatchRaw(
        std::string_view           typeName,
        uint32_t                   size,
        uint32_t                   alignment,
        uint64_t                   layoutHash,
        std::span<const std::byte> payloads,
        uint32_t                   count
    ) noexcept -> RawEventStatus {
        if (count == 0) {
            return EnsureRawChannel(typeName, size, alignment, layoutHash);
        }
        if (payloads.data() == nullptr || payloads.size() != static_cast<size_t>(size) * static_cast<size_t>(count)) {
            return RawEventStatus::InvalidArgument;
        }
        ByteChannel*         channel = nullptr;
        const RawEventStatus st      = GetOrCreateRawChannel(typeName, size, alignment, layoutHash, channel);
        if (st != RawEventStatus::Ok) {
            return st;
        }
        channel->AppendBytes(payloads.data(), count);
        return RawEventStatus::Ok;
    }

    [[nodiscard]] auto ReadEventsRaw(
        std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
    ) const noexcept -> RawEventReadResult {
        if (!ValidRawSchemaArgs(typeName, size, alignment, layoutHash)) {
            return {.status = RawEventStatus::InvalidArgument};
        }
        const ChannelNode* node = FindNodeByKey(Hash64(typeName));
        if (node == nullptr) {
            return {.status = RawEventStatus::Ok, .bytes = {}};
        }
        if (!SchemaMatches(*node, typeName, size, alignment, layoutHash)) {
            return {.status = RawEventStatus::LayoutMismatch};
        }
        return {.status = RawEventStatus::Ok, .bytes = static_cast<const ByteChannel*>(node)->CommittedBytes()};
    }

    // Promotes every channel's pending write buffer into its committed read
    // buffer and clears the write buffer (retaining mapped pages). No-op while
    // `SetSwapBlocked(true)` is active (re-entrant plugin calls during a frame).
    void SwapBuffers() noexcept {
        if (_swapBlocked.load(std::memory_order::acquire)) {
            return;
        }
        SwapBuffersForFrame();
    }

    // Unconditional frame-boundary flip invoked by Engine::EvaluateInput after
    // flushing same-frame input events, before physics / system graphs run.
    void SwapBuffersForFrame() noexcept {
        for (ChannelNode* node = _head.load(std::memory_order::acquire); node != nullptr;
             node              = node->next.load(std::memory_order::acquire)) {
            node->swapBuffersFn(node);
        }
    }

    void SetSwapBlocked(bool blocked) noexcept {
        _swapBlocked.store(blocked, std::memory_order::release);
    }

    // Clears both pending and committed events for `T` while keeping mapped
    // page buffers warm.
    template <typename T>
    void ClearChannel() noexcept {
        static_assert(std::is_object_v<T> && !std::is_const_v<T>, "Event types must be non-const value types");
        if (auto* node = FindNodeByKey(Reflect::TypeKey<T>())) {
            node->clearEventsFn(node);
        }
    }

    // Clears both pending and committed events across every registered channel
    // while retaining all channel descriptors and mapped page buffers.
    void ClearEvents() noexcept {
        for (ChannelNode* node = _head.load(std::memory_order::acquire); node != nullptr;
             node              = node->next.load(std::memory_order::acquire)) {
            node->clearEventsFn(node);
        }
    }

    // Drops every channel and releases all mapped pages. Previously issued
    // writers fail safely; a subsequent Writer<T>() obtains a fresh binding.
    void Clear() noexcept {
        MutexGuard init(_writerInitMutex);
        ClearLocked();
    }

    [[nodiscard]] auto ChannelCount() const noexcept -> size_t {
        return _channelCount.load(std::memory_order::acquire);
    }

  private:
    template <typename T>
    friend class EventWriter;

    // Fiber stacks can resume on another worker thread. A TLS-only nesting
    // guard would lose an active lease on migration (or mistake a paused fiber
    // on this thread for the current one), so track the context in the binding.
    // Main fibers use OS thread identity, including before TaskSystem::Init.
    struct WriterCallContext {
        Fiber*          fiber = nullptr;
        std::thread::id thread {};
    };

    [[nodiscard]] static auto WriterContext() noexcept -> WriterCallContext {
        if (auto* fiber = GetCurrentFiber(); fiber != nullptr && !fiber->isMain) {
            return {.fiber = fiber};
        }
        return {.thread = std::this_thread::get_id()};
    }

    struct WriterCallFrame {
        WriterCallContext context;
        WriterCallFrame*  next = nullptr;
    };

    // Intrusively reference counted and allocated separately from _pages:
    // retained writers can outlive both the bus and its caller-owned resource.
    // The bus slot and each writer/operation own one reference; no event storage
    // lives here, only a checked bus reference and its lifecycle lock.
    struct WriterBinding {
        std::atomic<size_t> references {1};
        SharedMutex         lifecycle;
        Mutex            callsMutex {};
        WriterCallFrame* calls = nullptr;
        EventBus*        bus;

        explicit WriterBinding(EventBus& owner) noexcept: bus(&owner) {
        }

        void Retain() noexcept {
            const size_t previous = references.fetch_add(1, std::memory_order::relaxed);
            if (previous == std::numeric_limits<size_t>::max()) {
                Panic("EventBus writer binding reference count overflow");
            }
        }

        void Release() noexcept {
            if (references.fetch_sub(1, std::memory_order::acq_rel) == 1) {
                delete this;
            }
        }

        [[nodiscard]] auto HasActiveCall() noexcept -> bool {
            const auto context = WriterContext();
            MutexGuard guard(callsMutex);
            for (auto* frame = calls; frame != nullptr; frame = frame->next) {
                if (frame->context.fiber == context.fiber && frame->context.thread == context.thread) {
                    return true;
                }
            }
            return false;
        }

        void AddCall(WriterCallFrame& frame) noexcept {
            MutexGuard guard(callsMutex);
            frame.next = calls;
            calls      = &frame;
        }

        void RemoveCall(WriterCallFrame& frame) noexcept {
            MutexGuard guard(callsMutex);
            auto**     link = &calls;
            while (*link != &frame) {
                if (*link == nullptr) {
                    Panic("EventBus writer lease bookkeeping is inconsistent");
                }
                link = &(*link)->next;
            }
            *link = frame.next;
        }
    };

    // One owning pointer; copying it retains the binding, moving transfers the
    // reference, and the last release destroys it. Adopt takes the initial
    // reference produced by new (rather than incrementing it again).
    struct WriterBindingRef {
        WriterBindingRef() noexcept = default;

        [[nodiscard]] static auto Adopt(WriterBinding* binding) noexcept -> WriterBindingRef {
            return WriterBindingRef(binding);
        }

        WriterBindingRef(const WriterBindingRef& other) noexcept: _binding(other._binding) {
            if (_binding != nullptr) {
                _binding->Retain();
            }
        }

        WriterBindingRef(WriterBindingRef&& other) noexcept: _binding(std::exchange(other._binding, nullptr)) {
        }

        ~WriterBindingRef() noexcept {
            if (_binding != nullptr) {
                _binding->Release();
            }
        }

        auto operator=(WriterBindingRef other) noexcept -> WriterBindingRef& {
            std::swap(_binding, other._binding);
            return *this;
        }

        [[nodiscard]] explicit operator bool() const noexcept {
            return _binding != nullptr;
        }

        [[nodiscard]] auto operator->() const noexcept -> WriterBinding* {
            return _binding;
        }

      private:
        explicit WriterBindingRef(WriterBinding* binding) noexcept: _binding(binding) {
        }

        WriterBinding* _binding = nullptr;
    };

    // The slot lock serializes taking a new intrusive reference with releasing
    // the bus's last reference on Clear(). Never hold it while acquiring the
    // lifecycle lock: an active callback can request another writer while Clear
    // waits for that callback's read lease.
    struct WriterBindingSlot {
        mutable Mutex     mutex {};
        WriterBindingRef value;

        [[nodiscard]] auto load() const noexcept -> WriterBindingRef {
            MutexGuard guard(mutex);
            return value;
        }

        void store(WriterBindingRef next) noexcept {
            MutexGuard guard(mutex);
            value = std::move(next);
        }
    };

    struct SlabChunk {
        SlabChunk* prev        = nullptr;
        size_t     mappedBytes = 0;
        size_t     offset      = 0;
    };

    struct ChannelNode {
        uint64_t                  typeKey          = 0;
        std::string_view          typeName {};
        uint32_t                  elementSize      = 0;
        uint32_t                  elementAlignment = 0;
        uint64_t                  layoutHash       = 0;
        bool                      byteCompatible   = false;
        std::atomic<ChannelNode*> next {nullptr};
        void (*destroyFn)(ChannelNode*) noexcept     = nullptr;
        void (*clearEventsFn)(ChannelNode*) noexcept = nullptr;
        void (*swapBuffersFn)(ChannelNode*) noexcept = nullptr;
    };

    // Unified page-aligned byte channel used for every standard-layout,
    // trivially copyable event type (`IsByteEvent<T>`) and every raw COM event.
    // PageAllocator<std::byte> returns OS-page-aligned memory (>= alignof(T)
    // for all alignments up to GetPageSize()), so SIMD-aligned events satisfy
    // alignment without any separate allocator wrapper.
    struct ByteChannel final : ChannelNode {
        mutable Mutex         writeMutex {};
        PageVector<std::byte> primary;
        PageVector<std::byte> committed;
        PageVector<std::byte> scratch;
        bool                  draining = false;

        ByteChannel(
            uint64_t                   key,
            std::string_view           name,
            uint32_t                   size,
            uint32_t                   alignment,
            uint64_t                   hash,
            std::pmr::memory_resource* pages
        ) noexcept:
            primary(pages), committed(pages), scratch(pages) {
            typeKey          = key;
            typeName         = name;
            elementSize      = size;
            elementAlignment = alignment;
            layoutHash       = hash;
            byteCompatible   = true;
            destroyFn        = &DestroySelf;
            clearEventsFn    = &ClearSelf;
            swapBuffersFn    = &SwapSelf;
        }

        void AppendBytes(const void* src, size_t count) {
            if (count == 0) {
                return;
            }
            const size_t totalBytes = count * static_cast<size_t>(elementSize);
            MutexGuard   guard(writeMutex);
            const size_t offset = primary.size();
            primary.resize(offset + totalBytes);
            std::memcpy(primary.data() + offset, src, totalBytes);
        }

        template <typename T, typename... Args>
        auto EmplaceAs(Args&&... args) -> T& {
            MutexGuard   guard(writeMutex);
            const size_t offset = primary.size();
            primary.resize(offset + sizeof(T));
            return *::new (primary.data() + offset) T(std::forward<Args>(args)...);
        }

        [[nodiscard]] auto CommittedBytes() const noexcept -> std::span<const std::byte> {
            return committed.empty() ? std::span<const std::byte> {} : committed.view();
        }

        template <typename T>
        [[nodiscard]] auto CommittedAs() const noexcept -> std::span<const T> {
            if (committed.empty()) {
                return {};
            }
            return std::span<const T>(reinterpret_cast<const T*>(committed.data()), committed.size() / sizeof(T));
        }

        template <typename T>
        [[nodiscard]] auto PendingAs() const noexcept -> std::span<const T> {
            if (primary.empty()) {
                return {};
            }
            return std::span<const T>(reinterpret_cast<const T*>(primary.data()), primary.size() / sizeof(T));
        }

        [[nodiscard]] auto PendingCount() const noexcept -> size_t {
            MutexGuard guard(writeMutex);
            return elementSize != 0 ? primary.size() / static_cast<size_t>(elementSize) : 0;
        }

        void SwapBuffers() noexcept {
            MutexGuard guard(writeMutex);
            primary.swap(committed);
            primary.clear();
        }

        void ClearEvents() noexcept {
            MutexGuard guard(writeMutex);
            primary.clear();
            committed.clear();
        }

        template <typename T, typename Fn>
        auto DrainAs(Fn&& fn) -> size_t {
            bool useScratch = false;
            PageVector<std::byte> nested {primary.resource()};
            {
                MutexGuard guard(writeMutex);
                if (primary.empty()) {
                    return 0;
                }
                if (!draining) {
                    draining   = true;
                    useScratch = true;
                    primary.swap(scratch);
                } else {
                    primary.swap(nested);
                }
            }

            if (useScratch) {
                ZHLN::defer _([&]() noexcept {
                    scratch.clear();
                    MutexGuard guard(writeMutex);
                    draining = false;
                });
                const size_t count = scratch.size() / sizeof(T);
                auto*        items = reinterpret_cast<T*>(scratch.data());
                for (size_t i = 0; i < count; ++i) {
                    fn(items[i]);
                }
                return count;
            }

            const size_t count = nested.size() / sizeof(T);
            auto*        items = reinterpret_cast<T*>(nested.data());
            for (size_t i = 0; i < count; ++i) {
                fn(items[i]);
            }
            return count;
        }

        static void DestroySelf(ChannelNode* base) noexcept {
            std::destroy_at(static_cast<ByteChannel*>(base));
        }

        static void ClearSelf(ChannelNode* base) noexcept {
            static_cast<ByteChannel*>(base)->ClearEvents();
        }

        static void SwapSelf(ChannelNode* base) noexcept {
            static_cast<ByteChannel*>(base)->SwapBuffers();
        }
    };

    template <typename T>
    struct TypedChannel final : ChannelNode {
        mutable Mutex writeMutex {};
        PageVector<T> primary;
        PageVector<T> committed;
        PageVector<T> scratch;
        bool          draining = false;

        explicit TypedChannel(uint64_t key, std::pmr::memory_resource* pages) noexcept:
            primary(pages), committed(pages), scratch(pages) {
            typeKey          = key;
            typeName         = Reflect::CanonicalTypeName<T>();
            elementSize      = static_cast<uint32_t>(sizeof(T));
            elementAlignment = static_cast<uint32_t>(alignof(T));
            layoutHash       = 0;
            byteCompatible   = false;
            destroyFn        = &DestroySelf;
            clearEventsFn    = &ClearSelf;
            swapBuffersFn    = &SwapSelf;
        }

        template <typename... Args>
        auto Emplace(Args&&... args) -> T& {
            MutexGuard guard(writeMutex);
            return primary.emplace_back(std::forward<Args>(args)...);
        }

        void AppendRange(std::span<const T> events)
            requires std::copy_constructible<T>
        {
            MutexGuard guard(writeMutex);
            primary.append(events);
        }

        [[nodiscard]] auto View() const noexcept -> std::span<const T> {
            return committed.empty() ? std::span<const T> {} : committed.view();
        }

        [[nodiscard]] auto PendingView() const noexcept -> std::span<const T> {
            return primary.empty() ? std::span<const T> {} : primary.view();
        }

        [[nodiscard]] auto PendingCount() const noexcept -> size_t {
            MutexGuard guard(writeMutex);
            return primary.size();
        }

        void SwapBuffers() noexcept {
            MutexGuard guard(writeMutex);
            primary.swap(committed);
            primary.clear();
        }

        void ClearEvents() noexcept {
            MutexGuard guard(writeMutex);
            primary.clear();
            committed.clear();
        }

        template <typename Fn>
        auto Drain(Fn&& fn) -> size_t {
            bool          useScratch = false;
            PageVector<T> nested {primary.resource()};
            {
                MutexGuard guard(writeMutex);
                if (primary.empty()) {
                    return 0;
                }
                if (!draining) {
                    draining   = true;
                    useScratch = true;
                    primary.swap(scratch);
                } else {
                    primary.swap(nested);
                }
            }

            if (useScratch) {
                ZHLN::defer _([&]() noexcept {
                    scratch.clear();
                    MutexGuard guard(writeMutex);
                    draining = false;
                });
                const size_t drained = scratch.size();
                for (size_t i = 0; i < drained; ++i) {
                    fn(scratch[i]);
                }
                return drained;
            }

            const size_t drained = nested.size();
            for (size_t i = 0; i < drained; ++i) {
                fn(nested[i]);
            }
            return drained;
        }

        static void DestroySelf(ChannelNode* base) noexcept {
            std::destroy_at(static_cast<TypedChannel<T>*>(base));
        }

        static void ClearSelf(ChannelNode* base) noexcept {
            static_cast<TypedChannel<T>*>(base)->ClearEvents();
        }

        static void SwapSelf(ChannelNode* base) noexcept {
            static_cast<TypedChannel<T>*>(base)->SwapBuffers();
        }
    };

    // Caller holds _writerInitMutex; keep it across the entire retire/transfer
    // sequence during move assignment, so a new Writer cannot be issued into
    // the destination between the two steps.
    void ClearLocked() noexcept {
        auto binding = _writerBinding.load();
        if (binding) {
            if (binding->HasActiveCall()) {
                Panic("EventBus::Clear cannot run inside an active EventWriter callback");
            }
            WriteLockGuard lifetime(binding->lifecycle);
            binding->bus = nullptr;
            _writerBinding.store({});
            ClearStorage();
        } else {
            ClearStorage();
        }
    }

    void ClearStorage() noexcept {
        ChannelNode* node = _head.exchange(nullptr, std::memory_order_acq_rel);
        while (node != nullptr) {
            ChannelNode* next = node->next.load(std::memory_order::relaxed);
            node->destroyFn(node);
            node = next;
        }
        _channelCount.store(0, std::memory_order::release);

        SlabChunk* chunk = std::exchange(_slab, nullptr);
        while (chunk != nullptr) {
            SlabChunk*   prev  = chunk->prev;
            const size_t bytes = chunk->mappedBytes;
            std::destroy_at(chunk);
            _pages->deallocate(chunk, bytes, GetPageSize());
            chunk = prev;
        }
    }

    void TakeFrom(EventBus& other) noexcept {
        MutexGuard init(other._writerInitMutex);
        auto       binding = other._writerBinding.load();
        if (binding) {
            if (binding->HasActiveCall()) {
                Panic("EventBus cannot move from inside an active EventWriter callback");
            }
            WriteLockGuard lifetime(binding->lifecycle);
            TransferStorage(other);
            other._writerBinding.store({});
            _writerBinding.store(binding);
            binding->bus = this;
        } else {
            TransferStorage(other);
        }
    }

    void TransferStorage(EventBus& other) noexcept {
        _pages = other._pages;
        _head.store(other._head.exchange(nullptr, std::memory_order::acq_rel), std::memory_order::release);
        _slab = std::exchange(other._slab, nullptr);
        _channelCount.store(other._channelCount.exchange(0, std::memory_order::acq_rel), std::memory_order::release);
    }

    template <typename T>
    [[nodiscard]] auto BindWriter() -> WriterBindingRef {
        // A drain callback may request another writer while Clear is waiting
        // for this fiber's read lease. The slot's snapshot stays owned even
        // when another fiber is retiring it; only the fiber that already holds
        // the read lease may bypass the initialization mutex.
        auto binding = _writerBinding.load();
        if (binding && binding->HasActiveCall()) {
            EnsureChannel<T>();
            return binding;
        }

        MutexGuard init(_writerInitMutex);
        binding = _writerBinding.load();
        if (!binding) {
            auto* fresh = new (std::nothrow) WriterBinding(*this);
            if (fresh == nullptr) {
                Panic("EventBus could not allocate writer binding");
            }
            binding = WriterBindingRef::Adopt(fresh);
            _writerBinding.store(binding);
        }
        SharedLockGuard lifetime(binding->lifecycle);
        EnsureChannel<T>(); // Preserve Writer<T>()'s eager channel registration.
        return binding;
    }

    [[nodiscard]] auto AllocateInSlabLocked(size_t bytes, size_t alignment) -> void* {
        Assert(alignment <= GetPageSize(), "EventBus channel alignment exceeds OS page size");

        if (_slab != nullptr) {
            const size_t aligned = Math::AlignUp(_slab->offset, alignment);
            if (aligned + bytes <= _slab->mappedBytes) {
                _slab->offset = aligned + bytes;
                return reinterpret_cast<std::byte*>(_slab) + aligned;
            }
        }

        const size_t headerEnd  = Math::AlignUp(sizeof(SlabChunk), alignment);
        const size_t chunkBytes = AlignUpToPage(std::max(GetPageSize(), headerEnd + bytes));
        void*        raw        = _pages->allocate(chunkBytes, GetPageSize());
        if (raw == nullptr) {
            Panic("EventBus could not map {} bytes for channel slab", chunkBytes);
        }

        auto* chunk = std::construct_at(
            static_cast<SlabChunk*>(raw),
            SlabChunk {
                .prev        = _slab,
                .mappedBytes = chunkBytes,
                .offset      = headerEnd + bytes,
            }
        );
        _slab = chunk;
        return reinterpret_cast<std::byte*>(raw) + headerEnd;
    }

    [[nodiscard]] static auto ValidRawSchemaArgs(
        std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
    ) noexcept -> bool {
        return !typeName.empty() && size != 0 && alignment != 0 && (alignment & (alignment - 1)) == 0 &&
               (size % alignment) == 0 && alignment <= GetPageSize() && layoutHash != 0;
    }

    [[nodiscard]] static auto SchemaMatches(
        const ChannelNode& node, std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash
    ) noexcept -> bool {
        return node.byteCompatible && node.typeName == typeName && node.elementSize == size &&
               node.elementAlignment == alignment && node.layoutHash == layoutHash;
    }

    [[nodiscard]] auto CopyNameInSlabLocked(std::string_view name) -> std::string_view {
        void* mem = AllocateInSlabLocked(name.size(), alignof(char));
        std::memcpy(mem, name.data(), name.size());
        return std::string_view(static_cast<const char*>(mem), name.size());
    }

    [[nodiscard]] auto FindNodeByKey(uint64_t target) const noexcept -> const ChannelNode* {
        for (const ChannelNode* node = _head.load(std::memory_order::acquire); node != nullptr;
             node                    = node->next.load(std::memory_order::acquire)) {
            if (node->typeKey == target) {
                return node;
            }
        }
        return nullptr;
    }

    [[nodiscard]] auto FindNodeByKey(uint64_t target) noexcept -> ChannelNode* {
        return const_cast<ChannelNode*>(std::as_const(*this).FindNodeByKey(target));
    }

    template <typename T>
        requires IsByteEvent<T>
    [[nodiscard]] auto FindByteChannelTyped() const noexcept -> const ByteChannel* {
        const ChannelNode* node = FindNodeByKey(Reflect::TypeKey<T>());
        if (node == nullptr) {
            return nullptr;
        }
        Assert(
            SchemaMatches(*node, Reflect::CanonicalTypeName<T>(), sizeof(T), alignof(T), Reflect::LayoutHash<T>()),
            "EventBus typed access collided with an incompatible raw channel schema"
        );
        return static_cast<const ByteChannel*>(node);
    }

    template <typename T>
        requires IsByteEvent<T>
    [[nodiscard]] auto FindByteChannelTyped() noexcept -> ByteChannel* {
        return const_cast<ByteChannel*>(std::as_const(*this).template FindByteChannelTyped<T>());
    }

    template <typename T>
        requires IsByteEvent<T>
    auto EnsureTypedByteChannel() -> ByteChannel& {
        if (auto* existing = FindByteChannelTyped<T>()) {
            return *existing;
        }
        constexpr uint64_t         key  = Reflect::TypeKey<T>();
        constexpr std::string_view name = Reflect::CanonicalTypeName<T>();
        constexpr uint32_t         sz   = static_cast<uint32_t>(sizeof(T));
        constexpr uint32_t         al   = static_cast<uint32_t>(alignof(T));
        constexpr uint64_t         hash = Reflect::LayoutHash<T>();
        return *Lock(_channelCreateMutex, [&]() -> ByteChannel* {
            if (auto* existing = FindByteChannelTyped<T>()) {
                return existing;
            }
            void* memory  = AllocateInSlabLocked(sizeof(ByteChannel), alignof(ByteChannel));
            auto* channel = std::construct_at(static_cast<ByteChannel*>(memory), key, name, sz, al, hash, _pages);
            channel->next.store(_head.load(std::memory_order::relaxed), std::memory_order::relaxed);
            _head.store(channel, std::memory_order::release);
            _channelCount.fetch_add(1, std::memory_order::release);
            return channel;
        });
    }

    [[nodiscard]] auto GetOrCreateRawChannel(
        std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, ByteChannel*& outChannel
    ) noexcept -> RawEventStatus {
        outChannel = nullptr;
        if (!ValidRawSchemaArgs(typeName, size, alignment, layoutHash)) {
            return RawEventStatus::InvalidArgument;
        }
        const uint64_t key = Hash64(typeName);
        if (ChannelNode* existing = FindNodeByKey(key)) {
            if (!SchemaMatches(*existing, typeName, size, alignment, layoutHash)) {
                return RawEventStatus::LayoutMismatch;
            }
            outChannel = static_cast<ByteChannel*>(existing);
            return RawEventStatus::Ok;
        }
        return Lock(_channelCreateMutex, [&]() noexcept -> RawEventStatus {
            if (ChannelNode* existing = FindNodeByKey(key)) {
                if (!SchemaMatches(*existing, typeName, size, alignment, layoutHash)) {
                    return RawEventStatus::LayoutMismatch;
                }
                outChannel = static_cast<ByteChannel*>(existing);
                return RawEventStatus::Ok;
            }
            const std::string_view ownedName = CopyNameInSlabLocked(typeName);
            void*                  memory    = AllocateInSlabLocked(sizeof(ByteChannel), alignof(ByteChannel));
            auto*                  channel =
                std::construct_at(static_cast<ByteChannel*>(memory), key, ownedName, size, alignment, layoutHash, _pages);
            channel->next.store(_head.load(std::memory_order::relaxed), std::memory_order::relaxed);
            _head.store(channel, std::memory_order::release);
            _channelCount.fetch_add(1, std::memory_order::release);
            outChannel = channel;
            return RawEventStatus::Ok;
        });
    }

    template <typename T>
        requires (!IsByteEvent<T>)
    [[nodiscard]] auto FindTypedChannel() const noexcept -> const TypedChannel<T>* {
        const ChannelNode* node = FindNodeByKey(Reflect::TypeKey<T>());
        if (node == nullptr) {
            return nullptr;
        }
        Assert(!node->byteCompatible, "EventBus non-POD typed access collided with a raw byte channel");
        return static_cast<const TypedChannel<T>*>(node);
    }

    template <typename T>
        requires (!IsByteEvent<T>)
    [[nodiscard]] auto FindTypedChannel() noexcept -> TypedChannel<T>* {
        return const_cast<TypedChannel<T>*>(std::as_const(*this).template FindTypedChannel<T>());
    }

    template <typename T>
        requires (!IsByteEvent<T>)
    auto EnsureTypedChannel() -> TypedChannel<T>& {
        if (auto* existing = FindTypedChannel<T>()) {
            return *existing;
        }
        return *Lock(_channelCreateMutex, [&]() -> TypedChannel<T>* {
            if (auto* existing = FindTypedChannel<T>()) {
                return existing;
            }
            void* memory  = AllocateInSlabLocked(sizeof(TypedChannel<T>), alignof(TypedChannel<T>));
            auto* channel = std::construct_at(static_cast<TypedChannel<T>*>(memory), Reflect::TypeKey<T>(), _pages);
            channel->next.store(_head.load(std::memory_order::relaxed), std::memory_order::relaxed);
            _head.store(channel, std::memory_order::release);
            _channelCount.fetch_add(1, std::memory_order::release);
            return channel;
        });
    }

    template <typename T>
    void EnsureChannel() {
        if constexpr (IsByteEvent<T>) {
            (void)EnsureTypedByteChannel<T>();
        } else {
            (void)EnsureTypedChannel<T>();
        }
    }

    std::pmr::memory_resource*                 _pages        = nullptr;
    std::atomic<ChannelNode*>                  _head {nullptr};
    SlabChunk*                                 _slab         = nullptr;
    std::atomic<size_t>                        _channelCount {0};
    std::atomic<bool>                          _swapBlocked {false};
    WriterBindingSlot                          _writerBinding;
    mutable Mutex                              _writerInitMutex {};
    mutable Mutex                              _channelCreateMutex {};
};

// Read-only view of pending events of type `T` for ECS systems (`SystemGraph`).
// Multiple systems declaring `EventReader<T>` share `Access::Read` in `AccessDomain::Event`
// and run in parallel; they are automatically ordered against `EventWriter<T>`.
template <typename T>
class EventReader {
  public:
    using EventType = T;
    static_assert(std::is_object_v<T> && !std::is_const_v<T>, "EventReader<T> requires a non-const value type T");

    constexpr EventReader() noexcept = default;
    constexpr explicit EventReader(std::span<const T> events) noexcept : _events(events) {
    }
    explicit EventReader(const EventBus& bus) noexcept : _events(bus.View<T>()) {
    }

    [[nodiscard]] constexpr auto View() const noexcept -> std::span<const T> {
        return _events;
    }

    [[nodiscard]] constexpr auto Empty() const noexcept -> bool {
        return _events.empty();
    }
    [[nodiscard]] constexpr auto empty() const noexcept -> bool {
        return _events.empty();
    }

    [[nodiscard]] constexpr auto Size() const noexcept -> size_t {
        return _events.size();
    }
    [[nodiscard]] constexpr auto size() const noexcept -> size_t {
        return _events.size();
    }

    [[nodiscard]] constexpr auto begin() const noexcept -> const T* {
        return _events.data();
    }
    [[nodiscard]] constexpr auto end() const noexcept -> const T* {
        return _events.data() + _events.size();
    }

    [[nodiscard]] constexpr auto operator[](size_t index) const noexcept -> const T& {
        return _events[index];
    }

  private:
    std::span<const T> _events {};
};

// Checked writer/consumer handle for events of type `T` in ECS systems (`SystemGraph`).
// Declares `Access::Write` in `AccessDomain::Event` — serializing against other writers or readers
// of `T`, while running in parallel with writers/readers of unrelated event types `U != T`.
// A checked logical handle, not a pointer into the bus's page slab. Copying a
// writer keeps only the small lifetime binding alive; Clear() closes that
// binding before freeing its channels. Moves transfer the binding to the new
// bus, so existing writers follow the moved events. The handle can outlive the
// bus *and its injected page resource* and still report expiry safely.
template <typename T>
class EventWriter {
  public:
    using EventType = T;
    static_assert(std::is_object_v<T> && !std::is_const_v<T>, "EventWriter<T> requires a non-const value type T");

    EventWriter() noexcept = default; // Unbound handles fail checked operations; Push always panics.
    explicit EventWriter(EventBus& bus): _binding(bus.BindWriter<T>()) {
    }

    [[nodiscard]] auto Valid() const noexcept -> bool {
        return Visit([](EventBus&) {});
    }

    // An expired/moved-from writer is a programmer invariant violation, not
    // an environmental failure: Push panics instead of offering a `Try` twin.
    void Push(const T& event) const
        requires std::copy_constructible<T>
    {
        if (!Visit([&](EventBus& bus) { bus.Push<T>(event); })) {
            Panic("EventWriter<T>::Push called with an expired or moved-from writer");
        }
    }

    void Push(T&& event) const
        requires std::move_constructible<T>
    {
        if (!Visit([&](EventBus& bus) { bus.Push<T>(std::move(event)); })) {
            Panic("EventWriter<T>::Push called with an expired or moved-from writer");
        }
    }

    // Emplace deliberately does not return a reference into the bus's storage:
    // such a reference would become invalid after a push, drain, or Clear().
    template <typename... Args>
        requires std::constructible_from<T, Args...>
    void Emplace(Args&&... args) const {
        if (!Visit([&](EventBus& bus) { bus.Emplace<T>(std::forward<Args>(args)...); })) {
            Panic("EventWriter<T>::Emplace called with an expired or moved-from writer");
        }
    }

    void PushRange(std::span<const T> events) const
        requires std::copy_constructible<T>
    {
        if (!Visit([&](EventBus& bus) { bus.PushRange<T>(events); })) {
            Panic("EventWriter<T>::PushRange called with an expired or moved-from writer");
        }
    }

    template <typename Fn>
    auto Drain(Fn&& fn) const -> size_t {
        std::optional<size_t> result;
        if (!Visit([&](EventBus& bus) { result = bus.Drain<T>(std::forward<Fn>(fn)); })) {
            Panic("EventWriter<T>::Drain called with an expired or moved-from writer");
        }
        return *result;
    }

    void Clear() const noexcept {
        if (!Visit([](EventBus& bus) { bus.ClearChannel<T>(); })) {
            Panic("EventWriter<T>::Clear called with an expired or moved-from writer");
        }
    }

    [[nodiscard]] auto PendingCount() const noexcept -> size_t {
        std::optional<size_t> count;
        if (!Visit([&](EventBus& bus) { count = bus.PendingCount<T>(); })) {
            Panic("EventWriter<T>::PendingCount called with an expired or moved-from writer");
        }
        return *count;
    }

  private:
    template <typename Fn>
    auto Visit(Fn&& fn) const -> bool {
        const auto binding = _binding;
        if (!binding) {
            return false;
        }

        // A Drain callback may push or drain the same type again. The outer
        // invocation already holds a read lease, so taking another while Clear
        // is waiting for a write lease would deadlock the current fiber.
        if (binding->HasActiveCall()) {
            std::forward<Fn>(fn)(*binding->bus);
            return true;
        }

        SharedLockGuard lifetime(binding->lifecycle);
        if (binding->bus == nullptr) {
            return false;
        }
        EventBus::WriterCallFrame frame {EventBus::WriterContext()};
        binding->AddCall(frame);
        ZHLN::defer _([&]() noexcept { binding->RemoveCall(frame); });
        std::forward<Fn>(fn)(*binding->bus);
        return true;
    }

    EventBus::WriterBindingRef _binding;
};

template <typename T>
[[nodiscard]] inline auto EventBus::Reader() const noexcept -> EventReader<T> {
    return EventReader<T>(View<T>());
}

template <typename T>
[[nodiscard]] inline auto EventBus::Writer() -> EventWriter<T> {
    return EventWriter<T>(*this);
}

} // namespace ZHLN::ECS
