// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/COM/Types.hpp
//
// The vocabulary that crosses a shared-library boundary. Each type is a fixed
// layout of scalar words: no allocator, no CRT state, no standard-library
// container object, and nothing whose layout a second standard library could
// disagree about. Ordinary Zahlen code keeps using std::string_view, std::span
// and std::expected -- the conversion lives at the boundary declaration.

#include <Zahlen/Core/Description.hpp>
// The rendering travels with the vocabulary. ZHLN::ErrorCode carried a
// std::formatter of its own, so `std::format("{}", someError)` worked in any
// translation unit that could see an error at all; a plain enum has no such
// member, and the formatter lives in EnumFormat.hpp. Including it here keeps
// that property: a TU that can name a COM error can print one.
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <Zahlen/Core/Reflection/Enums.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN::COM {

// Failures the COM protocol or surface itself produces. Subsystem APIs
// declare their own E (GraphicsError, EngineError, ...) and return
// Result<T, E>; this enum is the default E for protocol-level failures.
enum class Error : uint8_t {
    AllocationFailed     ZHLN_ANNOTATION(ZHLN::Description<"COM object allocation failed."> {}) = 1,
    AssetNotCached       ZHLN_ANNOTATION(ZHLN::Description<"Requested asset is not present in the engine cache."> {}) = 2,
    NullArgument         ZHLN_ANNOTATION(ZHLN::Description<"Required COM pointer or chain node payload is null."> {}) = 3,
    LayoutMismatch       ZHLN_ANNOTATION(ZHLN::Description<"COM chain node size or reflected layout hash disagrees with the library."> {}) = 4,
    UnsupportedExtension ZHLN_ANNOTATION(ZHLN::Description<"COM chain contains an unrecognized structure type."> {}) = 5,
    DuplicateExtension   ZHLN_ANNOTATION(ZHLN::Description<"COM chain contains duplicate structure types or a cycle."> {}) = 6,
    InvalidArgument      ZHLN_ANNOTATION(ZHLN::Description<"COM descriptor arguments are incomplete or invalid."> {}) = 7,
    NotRegistered        ZHLN_ANNOTATION(ZHLN::Description<"The requested code, category or record is not present in the registry."> {}) = 8,
    // An engine-side failure whose category is engine-private: the call could
    // not complete, and the reason was written to the log. An API that has a
    // vocabulary worth switching on declares its own E and returns that
    // instead of this -- which is the whole point of Result<T, E>.
    SubsystemFailure     ZHLN_ANNOTATION(ZHLN::Description<"The engine failed inside a subsystem; the reason is in the log."> {}) = 9,
    DeviceLost           ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost and the engine is closing."> {})         = 10,
};

class StringView {
  public:
    constexpr StringView() noexcept = default;
    constexpr StringView(const char* text, size_t length) noexcept
        : _data(text), _size(text != nullptr ? length : 0) {
    }
    constexpr StringView(std::string_view view) noexcept
        : _data(view.data()), _size(view.data() != nullptr ? view.size() : 0) {
    }
    constexpr StringView(const char* text) noexcept
        : StringView(text != nullptr ? std::string_view(text) : std::string_view {}) {
    }

    [[nodiscard]] constexpr const char* data() const noexcept { return _data; }
    [[nodiscard]] constexpr size_t      size() const noexcept { return _size; }
    [[nodiscard]] constexpr bool        empty() const noexcept { return _size == 0; }

    [[nodiscard]] constexpr operator std::string_view() const noexcept {
        return _data != nullptr ? std::string_view(_data, _size) : std::string_view {};
    }

  private:
    const char* _data = nullptr;
    size_t      _size = 0;
};

static_assert(std::is_standard_layout_v<StringView> && std::is_trivially_copyable_v<StringView>);
static_assert(sizeof(StringView) == sizeof(const char*) + sizeof(size_t));

template <typename T>
class Span {
  public:
    using element_type = T;
    using value_type   = std::remove_cv_t<T>;

    constexpr Span() noexcept = default;
    constexpr Span(T* pointer, size_t count) noexcept
        : _data(pointer), _size(pointer != nullptr ? count : 0) {
    }
    constexpr Span(std::span<T> view) noexcept
        : _data(view.data()), _size(view.data() != nullptr ? view.size() : 0) {
    }

    // A contiguous range converts in one step. Building the std::span here is
    // *inside* the constructor, not a second user-defined conversion at the
    // call site, so Span<const std::byte> accepts a std::array<std::byte, N>
    // directly.
    template <typename Range>
        requires (!std::is_same_v<std::remove_cvref_t<Range>, Span> &&
                  !std::is_same_v<std::remove_cvref_t<Range>, std::span<T>> &&
                  requires(Range&& range) { std::span<T>(std::forward<Range>(range)); })
    constexpr Span(Range&& range) noexcept: Span(std::span<T>(std::forward<Range>(range))) {
    }

    [[nodiscard]] constexpr T*     data() const noexcept { return _data; }
    [[nodiscard]] constexpr size_t size() const noexcept { return _size; }
    [[nodiscard]] constexpr bool   empty() const noexcept { return _size == 0; }
    [[nodiscard]] constexpr T&     operator[](size_t index) const noexcept { return _data[index]; }
    [[nodiscard]] constexpr T*     begin() const noexcept { return _data; }
    [[nodiscard]] constexpr T*     end() const noexcept { return _data != nullptr ? _data + _size : nullptr; }

    [[nodiscard]] constexpr operator std::span<T>() const noexcept {
        return _data != nullptr ? std::span<T>(_data, _size) : std::span<T> {};
    }

    [[nodiscard]] constexpr operator std::span<const T>() const noexcept requires (!std::is_const_v<T>) {
        return _data != nullptr ? std::span<const T>(_data, _size) : std::span<const T> {};
    }

  private:
    T*     _data = nullptr;
    size_t _size = 0;
};

static_assert(std::is_standard_layout_v<Span<const std::byte>> && std::is_trivially_copyable_v<Span<const std::byte>>);
static_assert(sizeof(Span<const std::byte>) == sizeof(const std::byte*) + sizeof(size_t));

// Forward declaration matches Core/COM/IObject.hpp so Types.hpp avoids adding
// a reflection header include while still folding Span<Elem>'s element layout
// into every WireContractHash / InterfaceSignatureHash evaluation.
template <typename T>
struct WirePointeeTrait;

template <typename Elem>
struct WirePointeeTrait<Span<Elem>> {
    using type = std::remove_cv_t<Elem>;
};

// Safe fallback value stored inside disengaged Option<T> and failed Result<T>
// payloads. All IDs, pointers and query results self-initialize to their
// invalid/null state via T {}.
template <typename T>
struct SafeSentinel {
    [[nodiscard]] static constexpr auto Value() noexcept -> T {
        return T {};
    }
};

// Presence as a value, not as a protocol. A `bool` return plus a `T*`
// out-parameter is a C habit that survives into C++ only because the ABI
// forbids std::optional: it makes the caller declare storage before it knows
// whether anything will be put there, it cannot be returned or chained, and
// it leaves the out-parameter's state on a miss as a thing you have to
// document rather than a thing the type says. Option<T> is a fixed layout of
// T plus a flag, so it crosses as an ordinary return value and the ABI audit
// accepts it on the wire.
//
// The conversion to std::optional is the same bargain Result makes with
// std::expected: the wire type is what the vtable traffics in, the standard
// type is one implicit conversion away in the caller's own translation unit.
// A class, not an aggregate: the payload and the flag are one invariant, so
// neither is reachable except through Value() (and the dereference operators,
// which are the same promise in shorter form). An empty Option is a legitimate
// state -- "the protocol has no such value" -- which is why the default
// constructor stays; there is nothing ambiguous about it.
template <typename T>
class [[nodiscard]] Option {
  public:
    static_assert(std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>,
                  "COM::Option<T> carries T by value across the boundary; T must be a fixed-layout value.");

    constexpr Option() noexcept = default;
    constexpr Option(T val) noexcept: _value(val), _engaged(true) {
    }
    constexpr Option(std::nullopt_t) noexcept {
    }

    [[nodiscard]] constexpr auto HasValue() const noexcept -> bool {
        return _engaged;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return _engaged;
    }

    [[nodiscard]] constexpr auto Value() noexcept -> T& { return _value; }
    [[nodiscard]] constexpr auto Value() const noexcept -> const T& { return _value; }

    [[nodiscard]] constexpr auto operator->() noexcept -> T* { return &_value; }
    [[nodiscard]] constexpr auto operator->() const noexcept -> const T* { return &_value; }
    [[nodiscard]] constexpr auto operator*() noexcept -> T& { return _value; }
    [[nodiscard]] constexpr auto operator*() const noexcept -> const T& { return _value; }

    [[nodiscard]] constexpr auto ValueOr(T fallback) const noexcept -> T {
        return _engaged ? _value : fallback;
    }

    [[nodiscard]] constexpr operator std::optional<T>() const noexcept {
        if (_engaged) return _value;
        return std::nullopt;
    }

  private:
    // Same access, same order, same types: standard-layout and trivially
    // copyable are what the ABI needs, and privacy does not disturb either.
    T    _value   = SafeSentinel<T>::Value();
    bool _engaged = false;
};

static_assert(std::is_standard_layout_v<Option<uint32_t>> && std::is_trivially_copyable_v<Option<uint32_t>>);

// Result<T, E>: T is the success payload, E is the API's own error enum.
// E must be fixed-layout (enum or scalar struct) -- never std::string or
// std::error_code on the wire. Human-readable text comes from formatter<E>
// (reflection over kEnumEntries, zero allocation) or from an interned
// StringID; neither is stored in Result. Default E = COM::Error keeps
// existing `Result<T>` spellings compiling for protocol-level failures.
// A success that carries nothing. Result<void> has no default constructor;
// return `Success` explicitly.
struct [[nodiscard]] SuccessTag {
    explicit constexpr SuccessTag() noexcept = default;
};
inline constexpr SuccessTag Success {};

template <typename T, typename E = Error>
class [[nodiscard]] Result {
  public:
    static_assert(std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T>,
                  "COM::Result<T, E> carries T by value across the boundary; T must be a fixed-layout value.");
    static_assert(std::is_enum_v<E> || (std::is_standard_layout_v<E> && std::is_trivially_copyable_v<E>),
                  "COM::Result<T, E> carries E by value across the boundary; E must be a fixed-layout enum or struct.");

    constexpr Result(T val) noexcept: _value(val), _ok(true) {
    }
    constexpr Result(E err) noexcept: _error(err), _ok(false) {
    }
    // Deleted so a Result is always explicitly either a value or a failure.
    Result() = delete;

    [[nodiscard]] constexpr auto HasValue() const noexcept -> bool { return _ok; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return _ok; }

    [[nodiscard]] constexpr auto Value() noexcept -> T& { return _value; }
    [[nodiscard]] constexpr auto Value() const noexcept -> const T& { return _value; }
    [[nodiscard]] constexpr auto Error() const noexcept -> E { return _error; }

    [[nodiscard]] constexpr auto operator->() noexcept -> T* { return &_value; }
    [[nodiscard]] constexpr auto operator->() const noexcept -> const T* { return &_value; }
    [[nodiscard]] constexpr auto operator*() noexcept -> T& { return _value; }
    [[nodiscard]] constexpr auto operator*() const noexcept -> const T& { return _value; }

    [[nodiscard]] constexpr auto ValueOr(T fallback) const noexcept -> T {
        return _ok ? _value : fallback;
    }

    [[nodiscard]] constexpr operator std::expected<T, E>() const {
        if (_ok) return _value;
        return std::unexpected(_error);
    }

  private:
    T    _value = SafeSentinel<T>::Value();
    E    _error {};
    bool _ok = true;
};

static_assert(std::is_standard_layout_v<Result<uint32_t>> && std::is_trivially_copyable_v<Result<uint32_t>>);

template <typename E>
class [[nodiscard]] Result<void, E> {
  public:
    static_assert(std::is_enum_v<E> || (std::is_standard_layout_v<E> && std::is_trivially_copyable_v<E>),
                  "COM::Result<void, E> carries E by value across the boundary; E must be a fixed-layout enum or struct.");

    constexpr Result(SuccessTag) noexcept: _ok(true) {
    }
    constexpr Result(E err) noexcept: _error(err), _ok(false) {
    }
    // Deleted on purpose, and for the same reason as the payload form: `return {};`
    // in a method that returns Result<void> is a success nobody spelled. A
    // successful void call writes `return Success;`.
    Result() = delete;

    [[nodiscard]] constexpr auto HasValue() const noexcept -> bool { return _ok; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return _ok; }
    [[nodiscard]] constexpr auto Error() const noexcept -> E { return _error; }

    [[nodiscard]] constexpr operator std::expected<void, E>() const {
        if (_ok) return {};
        return std::unexpected(_error);
    }

  private:
    E    _error {};
    bool _ok = false;
};

static_assert(std::is_standard_layout_v<Result<void>> && std::is_trivially_copyable_v<Result<void>>);

// Message text for one enumerator of a reflected error enum. The view points at
// the compile-time reflection table, so this is a lookup, not an allocation:
// `Log("{}", ErrorMessage(res.error))` costs nothing on the error path.
// Empty when E carries no Description annotations (or the value is not a
// declared enumerator).
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] constexpr auto ErrorMessage(E value) noexcept -> std::string_view {
    constexpr auto& entries = Reflect::kEnumEntries<E>;
    const auto      ordinal = std::to_underlying(value);
    for (const auto& entry : entries) {
        if (std::to_underlying(entry.value) == ordinal) {
            return !entry.message.empty() ? std::string_view(entry.message) : std::string_view(entry.name);
        }
    }
    return {};
}

// "Enum::Member: message", for a report or a CLI line where a caller has
// decided it wants text. This is the one place an error is rendered into a
// std::string, and it happens on request -- Result<T, E> never stores one.
//
// An enumerator whose Description is a std::format template renders as its label
// alone: "ZHLN::CDN::Error::NotFound: the CDN has no asset at '{}' (HTTP 404)."
// would put braces in a log line a reader takes for a quote. The site that has
// the URL calls Reflect::FormatEnumMessage(e, url, status) and gets the sentence.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] inline auto FormatError(E value) -> std::string {
    return Reflect::FormatErrorText(value);
}

// Non-owning opaque owner tag for grouping registrations (systems, services)
// so a plugin or layer tears down everything it registered in one call without
// hoarding individual uint64_t tokens. Zero means unowned.
[[nodiscard]] inline auto OwnerTag(const void* owner) noexcept -> uint64_t {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(owner));
}

} // namespace ZHLN::COM
