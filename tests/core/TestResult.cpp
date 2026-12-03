// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// The public error surface: COM::Result<T, E> with a per-API E, the reflected
// message lookup behind it, and ZHLN::StringID for repeated text. Everything
// here is reachable from include/ alone -- no engine-internal header appears in
// this file, which is the point of the migration it pins.

#include "TestsFramework.hpp"
#include <Zahlen/Core/COM/Types.hpp>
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

} // namespace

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

void test_string_id_is_a_wire_word() {
    static_assert(sizeof(StringID) == 4);
    static_assert(std::is_standard_layout_v<StringID>);
    static_assert(std::is_trivially_copyable_v<StringID>);
}

} // namespace ZHLN::Test
