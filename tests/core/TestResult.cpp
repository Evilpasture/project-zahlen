// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// The public error surface: COM::Result<T, E> with a per-API E, the reflected
// message lookup behind it, and ZHLN::StringID for repeated text. Everything
// here is reachable from include/ alone -- no engine-internal header appears in
// this file, which is the point of the migration it pins.

#include "TestsFramework.hpp"
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/ErrorDetail.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <Zahlen/Core/StringID.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <type_traits>
#include <utility>

namespace {

// An API that has something to say declares its own vocabulary. Nothing about
// this enum is registered anywhere: the annotations are compile-time.
enum class UploadError : uint8_t {
    DeviceLost ZHLN_ANNOTATION(ZHLN::Description<"The device went away mid-upload"> {}) = 1,
    BufferTooLarge ZHLN_ANNOTATION(ZHLN::Description<"The buffer exceeds the device limit"> {}),
};

enum class PlainError : uint8_t {
    Something = 1,
};

// Two more vocabularies with a reason: one carries a line, one whose annotation
// is a std::format template rather than a finished sentence.
enum class DetailError : uint8_t {
    Missing    ZHLN_ANNOTATION(ZHLN::Description<"The asset is not in the pack"> {})    = 1,
    Unreadable ZHLN_ANNOTATION(ZHLN::Description<"The asset could not be read"> {}) = 2,
};

enum class TemplateError : uint8_t {
    NotFound ZHLN_ANNOTATION(ZHLN::Description<"there is no asset at '{}'"> {}) = 1,
};

} // namespace

template <>
inline constexpr bool ZHLN::EnableErrorEnum<DetailError> = true;

template <>
inline constexpr bool ZHLN::EnableErrorEnum<TemplateError> = true;

namespace ZHLN::Test {

void test_result_carries_the_apis_own_error_type() {
    const COM::Result<uint32_t, UploadError> ok {7u};
    Expect(ok.HasValue());
    Expect(*ok) == 7u;

    const COM::Result<uint32_t, UploadError> failed {UploadError::DeviceLost};
    Expect(!failed.HasValue());
    Expect(failed.Error()) == UploadError::DeviceLost;
    Expect(failed.ValueOr(9u)) == 9u;
}

void test_result_defaults_to_the_protocol_error() {
    // `Result<T>` still spells the protocol's own failure, so a method that can
    // only fail the way COM itself fails keeps one word for it.
    static_assert(std::is_same_v<decltype(std::declval<const COM::Result<uint32_t>&>().Error()), COM::Error>);
    const COM::Result<uint32_t> nullArg {COM::Error::NullArgument};
    Expect(!nullArg.HasValue());
    Expect(nullArg.Error()) == COM::Error::NullArgument;
}

void test_result_void_and_expected_conversion() {
    const COM::Result<void, UploadError> ok {COM::Success};
    Expect(ok.HasValue());

    COM::Result<void, UploadError> bad {UploadError::BufferTooLarge};
    const std::expected<void, UploadError> converted = bad;
    Expect(!converted.has_value());
    Expect(converted.error()) == UploadError::BufferTooLarge;

    const std::expected<uint32_t, UploadError> value = COM::Result<uint32_t, UploadError> {3u};
    Expect(value.has_value());
    Expect(*value) == 3u;
}

void test_result_stays_a_wire_value() {
    // E is what crosses: an enum, never a std::string or a std::error_code.
    static_assert(std::is_standard_layout_v<COM::Result<uint32_t, UploadError>>);
    static_assert(std::is_trivially_copyable_v<COM::Result<uint32_t, UploadError>>);
    static_assert(std::is_standard_layout_v<COM::Result<void, UploadError>>);
    static_assert(std::is_trivially_copyable_v<COM::Result<void, UploadError>>);
    // The value occupies one word; the error byte and the ok byte share the second.
    static_assert(sizeof(COM::Result<uint32_t, COM::Error>) == 2 * sizeof(uint32_t));
}

void test_error_message_reads_the_reflected_annotation() {
    const std::string_view text = COM::ErrorMessage(UploadError::DeviceLost);
    Expect(text) == std::string_view("The device went away mid-upload");

    // No annotation: the enumerator name is the message.
    Expect(COM::ErrorMessage(PlainError::Something)) == std::string_view("Something");

    const std::string formatted = COM::FormatError(UploadError::BufferTooLarge);
    Expect(formatted.find("UploadError")) != std::string::npos;
    Expect(formatted.find("BufferTooLarge")) != std::string::npos;
    Expect(formatted.find("exceeds the device limit")) != std::string::npos;
}

void test_public_enums_are_formatable_without_a_registry() {
    // FrameResult is a public enum with Description annotations; formatting it
    // goes through the same compile-time table, with no registry in the way.
    const std::string text = COM::FormatError(FrameResult::DeviceLost);
    Expect(text.find("FrameResult::DeviceLost") != std::string::npos);
}

void test_string_id_interns_and_dedupes() {
    const StringID first  = InternString("Engine.DebugDraw");
    const StringID second = InternString("Engine.DebugDraw");
    const StringID other  = InternString("Lua");

    Expect(static_cast<bool>(first));
    Expect(first) == second;
    Expect(first) != other;

    Expect(ResolveString(first)) == std::string_view("Engine.DebugDraw");
    Expect(ResolveString(other)) == std::string_view("Lua");

    // The reserved id resolves to the empty string rather than reading out of
    // the table.
    Expect(ResolveString(StringID {}).empty());

    // Formatting resolves straight into the format context: no intermediate
    // std::string is built on the error path.
    Expect(std::format("{}", other)) == std::string("Lua");
}

void test_error_detail_carries_the_code_and_the_reason() {
    // An aggregate, so a failure site names both halves and nothing else.
    const ErrorDetail<DetailError> missing {.code = DetailError::Missing, .detail = "assets/helmet.bin"};

    // The code is still the code: a caller that only branches on it needs no
    // member call, and it compares against the enumerator directly.
    Expect(missing == DetailError::Missing);
    Expect(static_cast<DetailError>(missing)) == DetailError::Missing;

    // Two failures with the same code but different reasons are not the same
    // failure. Without the defaulted comparison this would compare equal,
    // because the right-hand side would convert to the code and drop its text.
    const ErrorDetail<DetailError> other {.code = DetailError::Missing, .detail = "assets/body.bin"};
    Expect(!(missing == other));
    Expect(missing == ErrorDetail<DetailError> {.code = DetailError::Missing, .detail = "assets/helmet.bin"});

    // The detail is what the code cannot say; the code's own message is still
    // the compile-time annotation, reached through FormatError.
    Expect(missing.detail) == std::string("assets/helmet.bin");
    Expect(COM::FormatError(missing.code).find("not in the pack") != std::string::npos);
}

void test_a_template_message_never_renders_its_braces() {
    // The enumerator's annotation is a template: "there is no asset at '{}'".
    Expect(COM::ErrorMessage(TemplateError::NotFound).find("{}") != std::string_view::npos);

    // Formatting it would print a sentence with a hole, so both rendering paths
    // fall back to the label instead, and the site that has the path fills the
    // template through Reflect::FormatEnumMessage.
    Expect(COM::FormatError(TemplateError::NotFound).find('{') == std::string::npos);
    Expect(COM::FormatError(TemplateError::NotFound).find("NotFound") != std::string::npos);
    Expect(std::format("{}", TemplateError::NotFound).find('{') == std::string::npos);
    Expect(Reflect::FormatEnumMessage(TemplateError::NotFound, "assets/helmet.bin")) ==
        std::string("there is no asset at 'assets/helmet.bin'");
}

void test_string_id_is_a_wire_word() {
    static_assert(sizeof(StringID) == 4);
    static_assert(std::is_standard_layout_v<StringID>);
    static_assert(std::is_trivially_copyable_v<StringID>);
}

} // namespace ZHLN::Test
