// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/ErrorEnum.hpp>
#include <concepts>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ZHLN {

// A failure with a reason: the typed code plus the one thing the code cannot
// say -- the line, the field, the URL, the certificate. A value type, so it
// never crosses a COM ABI: an error that has to cross one is collapsed at the
// boundary (the host's one line) instead, and text never enters Result.
//
// Deliberately an aggregate. A failure site builds it with designated
// initializers (`ErrorDetail {.code = Error::NotFound, .detail = path}`) and
// member functions do not stop it being one. Deriving from it to add a line
// number *would*: a designated initializer cannot name a base-class member
// (C++20 [dcl.init.aggr]), so a located failure -- TOML::ParseFailure,
// ManifestIssue, RegistryIssue, Wire::Failure -- stays its own flat struct and
// satisfies DetailedError rather than inheriting from this one.
template <ErrorEnum E>
struct ErrorDetail {
    E           code {};
    std::string detail {};

    // Same-type conversion, not a foreign one: a caller that only branches on
    // the failure writes `res.error() == Error::UnknownField`, and gets the
    // code out of the detail without a member call. (The rule elsewhere in this
    // codebase forbids implicit conversion *between* vocabularies; this one
    // never leaves E.)
    constexpr operator E() const noexcept {
        return code;
    }

    friend constexpr auto operator==(const ErrorDetail& lhs, E rhs) noexcept -> bool {
        return lhs.code == rhs;
    }

    // Without this, `a == b` would convert the right side to E (through the
    // conversion above) and silently ignore both details: two failures with
    // different reasons would compare equal.
    friend auto operator==(const ErrorDetail& lhs, const ErrorDetail& rhs) noexcept -> bool = default;
};

// What generic code -- a log line, an app report, the test harness -- may assume
// of a rich failure, so it never has to know which subsystem's struct it holds.
// Both halves are required on purpose: a struct with a code and a path
// (Core/SharedLibrary.hpp's LoadFailure) is not one of these, because there is
// no reason string to show.
template <typename T>
concept DetailedError = requires (const T& failure) {
    requires ErrorEnum<std::remove_cvref_t<decltype(failure.code)>>;
    { failure.detail } -> std::convertible_to<std::string_view>;
};

} // namespace ZHLN
