// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/COM/ArrayView.hpp
//
// Refcounted, read-only variable-length buffer view returned across COM vtables
// inside Result<IArrayView<T>*>. Replaces two-call (T* out, uint32_t capacity)
// out-parameter seams so variable-length queries and actions return in a single
// call through the return slot while keeping heap ownership inside the DSO that
// produced the data.

#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::COM {

template <typename T>
struct IArrayView: IObject {
    static_assert(
        !std::is_const_v<T> && std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>,
        "IArrayView<T> elements must be non-const fixed-layout values."
    );

    [[nodiscard]] virtual Span<const T> Items() const noexcept = 0;

  protected:
    ~IArrayView() = default;
};

namespace TemplatedDetail {

template <typename T>
class EmptyArrayView final: public IArrayView<T> {
  public:
    constexpr EmptyArrayView() noexcept = default;

    uint32_t AddRef() noexcept override {
        return 1;
    }
    uint32_t Release() noexcept override {
        return 1;
    }

    void* QueryInterface(InterfaceID id) noexcept override {
        if (id == InterfaceIdOf<IArrayView<T>>() || id == InterfaceIdOf<IObject>()) {
            return static_cast<IArrayView<T>*>(this);
        }
        return nullptr;
    }

    [[nodiscard]] Span<const T> Items() const noexcept override {
        return {};
    }
};

template <typename T>
class OwnedArrayView final: public Implements<OwnedArrayView<T>, IArrayView<T>> {
  public:
    explicit OwnedArrayView(std::vector<T>&& storage) noexcept: m_storage(std::move(storage)) {
    }

    [[nodiscard]] Span<const T> Items() const noexcept override {
        return Span<const T>(m_storage.data(), m_storage.size());
    }

  private:
    friend class Implements<OwnedArrayView<T>, IArrayView<T>>;
    ~OwnedArrayView() = default;

    std::vector<T> m_storage;
};

template <typename T>
class CopiedArrayView final: public Implements<CopiedArrayView<T>, IArrayView<T>> {
  public:
    CopiedArrayView(std::unique_ptr<T[]> storage, size_t count) noexcept: m_storage(std::move(storage)), m_count(count) {
    }

    [[nodiscard]] Span<const T> Items() const noexcept override {
        return Span<const T>(m_storage.get(), m_count);
    }

  private:
    friend class Implements<CopiedArrayView<T>, IArrayView<T>>;
    ~CopiedArrayView() = default;

    std::unique_ptr<T[]> m_storage;
    size_t               m_count = 0;
};

} // namespace TemplatedDetail

// Process-static empty singleton compiled into the calling DSO. When returned
// across a dynamically loaded plugin boundary (e.g. SVG or Lua), callers must
// drop any Ref<IArrayView<T>> before unloading that plugin (SharedLibrary::Close),
// as ~Ref() dispatches Release() through the producer DSO's vtable.
template <typename T>
[[nodiscard]] auto MakeEmptyArrayView() noexcept -> IArrayView<T>* {
    static_assert(AuditInterfaceABI<IArrayView<T>>(), "IArrayView<T> violates the COM ABI rules.");
    static TemplatedDetail::EmptyArrayView<T> s_empty {};
    return &s_empty;
}

template <typename T>
[[nodiscard]] auto MakeArrayView(std::vector<T>&& items) noexcept -> IArrayView<T>* {
    static_assert(AuditInterfaceABI<IArrayView<T>>(), "IArrayView<T> violates the COM ABI rules.");
    if (items.empty()) {
        return MakeEmptyArrayView<T>();
    }
    auto* obj = new (std::nothrow) TemplatedDetail::OwnedArrayView<T>(std::move(items));
    if (obj == nullptr) [[unlikely]] {
        DebugBreak();
        return MakeEmptyArrayView<T>();
    }
    return static_cast<IArrayView<T>*>(obj);
}

template <typename T>
[[nodiscard]] auto MakeArrayViewCopy(std::span<const T> items) noexcept -> IArrayView<T>* {
    static_assert(AuditInterfaceABI<IArrayView<T>>(), "IArrayView<T> violates the COM ABI rules.");
    if (items.empty()) {
        return MakeEmptyArrayView<T>();
    }
    T* raw = new (std::nothrow) T[items.size()];
    if (raw == nullptr) [[unlikely]] {
        DebugBreak();
        return MakeEmptyArrayView<T>();
    }
    std::unique_ptr<T[]> copy(raw);
    std::copy_n(items.data(), items.size(), copy.get());
    auto* obj = new (std::nothrow) TemplatedDetail::CopiedArrayView<T>(std::move(copy), items.size());
    if (obj == nullptr) [[unlikely]] {
        DebugBreak();
        return MakeEmptyArrayView<T>();
    }
    return static_cast<IArrayView<T>*>(obj);
}

[[nodiscard]] inline auto MakeCharArrayView(std::string_view text) noexcept -> IArrayView<char>* {
    return MakeArrayViewCopy<char>(std::span<const char>(text.data(), text.size()));
}

// Adopt a view pointer that crossed a DSO boundary. The producer allocated it,
// so only the producer can confirm it really is an IArrayView<T> with this
// element layout; VerifyAndAdopt asks it before Items() is ever called. A
// producer that breaks the contract is caught here rather than read through a
// drifted vtable, and the caller still gets a valid empty view.
template <typename T>
[[nodiscard]] auto AdoptArrayView(IArrayView<T>* raw) noexcept -> Ref<IArrayView<T>> {
    if (raw == nullptr) {
        return Ref<IArrayView<T>>::Adopt(MakeEmptyArrayView<T>());
    }
    Ref<IArrayView<T>> verified = VerifyAndAdopt(raw);
    if (!verified) {
        DebugBreak();
        return Ref<IArrayView<T>>::Adopt(MakeEmptyArrayView<T>());
    }
    return verified;
}

template <typename T>
[[nodiscard]] auto AdoptArrayView(Result<IArrayView<T>*> raw) noexcept -> std::expected<Ref<IArrayView<T>>, Error> {
    if (!raw.HasValue()) {
        return std::unexpected(raw.Error());
    }
    if (raw.Value() == nullptr) {
        return std::unexpected(Error::NullArgument);
    }
    Ref<IArrayView<T>> verified = VerifyAndAdopt(raw.Value());
    if (!verified) {
        return std::unexpected(Error::LayoutMismatch);
    }
    return verified;
}

template <typename T>
[[nodiscard]] auto CollectArrayView(IArrayView<T>* raw) -> std::vector<T> {
    const Ref<IArrayView<T>> adopted = AdoptArrayView<T>(raw);
    const Span<const T>      items   = adopted->Items();
    return std::vector<T>(items.begin(), items.end());
}

template <typename T>
[[nodiscard]] auto CollectArrayView(Result<IArrayView<T>*> raw) -> std::expected<std::vector<T>, Error> {
    auto adopted = AdoptArrayView<T>(raw);
    if (!adopted) {
        return std::unexpected(adopted.error());
    }
    const Span<const T> items = (*adopted)->Items();
    return std::vector<T>(items.begin(), items.end());
}

[[nodiscard]] inline auto CollectStringView(IArrayView<char>* raw) -> std::string {
    const Ref<IArrayView<char>> adopted = AdoptArrayView<char>(raw);
    const Span<const char>      chars   = adopted->Items();
    return std::string(chars.data(), chars.size());
}

[[nodiscard]] inline auto CollectStringView(Result<IArrayView<char>*> raw) -> std::expected<std::string, Error> {
    auto adopted = AdoptArrayView<char>(raw);
    if (!adopted) {
        return std::unexpected(adopted.error());
    }
    const Span<const char> chars = (*adopted)->Items();
    return std::string(chars.data(), chars.size());
}

} // namespace ZHLN::COM
