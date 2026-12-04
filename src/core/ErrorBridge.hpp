// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// src/core/ErrorBridge.hpp -- the seam between the two error vocabularies.
//
// This is the one header that knows both the engine's private error model
// (core/ErrorCode.hpp) and the public COM vocabulary
// (Zahlen/Core/COM/Types.hpp). It sits in src/core/ because both halves of a
// COM seam need it: the engine's adapters in src/engine/com/, and the plugin
// and extension layers whose COM methods forward a code they got from their
// own parser.
//
// src/core/ is the private half of the Core layer, and COM vocabulary is
// already part of that layer (include/Zahlen/Core/COM/), so a Core header
// naming COM::Error is a dependency the layering allows. What the boundary
// check forbids is src/<subsystem>/ reaching for COM, and this is the single
// named exception: nothing else under src/ outside src/engine/com/ includes a
// COM header.
//
// It is never installed, so an out-of-tree consumer never sees it.
//
// The public surface no longer hands out an ErrorCode: a COM call returns
// COM::Result<T, E> where E is the API's own enum, or COM::Error for the
// protocol's own failures. An engine-side failure that has a private category
// has no exact public spelling, so it crosses as Error::SubsystemFailure *after*
// the code is logged on the "ErrorBridge" channel -- SubsystemFailure's only
// promise is that the reason is somewhere, so the crossing is where it is
// written, exactly once. A
// subsystem that wants to spell out its failures declares its own E and maps
// them here; GraphicsError is the first one.

#include <core/ErrorCode.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Log.hpp>

#include <type_traits>

namespace ZHLN::COM {

// Where a code that is about to be erased says what it was. Named here because
// this header is the boundary it belongs to; a host greps for it.
inline constexpr ZHLN::LogChannel kBoundaryLog {"ErrorBridge"};

// Protocol codes are already public vocabulary: pass them through.
[[nodiscard]] constexpr auto ToComError(const Error failure) noexcept -> Error {
    return failure;
}

// An engine-private code becomes the public failure it looks like from outside.
// The two words are inspected, not reinterpreted: a code minted from COM::Error
// keeps its enumerator, and everything else -- a Vulkan call failure, a render
// feature gap, a physics rejection -- is a subsystem failure with a logged
// reason, because those categories are not part of the API.
[[nodiscard]] inline auto ToComError(const ErrorCode code) noexcept -> Error {
    if (const auto known = code.get<Error>()) {
        return *known;
    }
    // Nothing below wrote this one down: the code is engine-private, so the
    // boundary is the last place it is still typed, and therefore the place that
    // writes the reason. Once the model is gone this becomes Collapse(...) over
    // the subsystem's own enum; until then the words are what we can render.
    if (ZHLN::AmbientLogEnabled(ZHLN::LogSeverity::Error)) {
        ZHLN::Log<ZHLN::LogSeverity::Error>(kBoundaryLog, "engine failure crosses as SubsystemFailure: {}", code);
    }
    return Error::SubsystemFailure;
}

// A subsystem enum that has no public E yet. Named overloads above win for the
// two types that do have one.
template <typename E>
    requires std::is_enum_v<E>
[[nodiscard]] auto ToComError(E failure) noexcept -> Error {
    if (ZHLN::AmbientLogEnabled(ZHLN::LogSeverity::Error)) {
        ZHLN::Log<ZHLN::LogSeverity::Error>(kBoundaryLog, "engine failure crosses as SubsystemFailure: {}", failure);
    }
    return Error::SubsystemFailure;
}

} // namespace ZHLN::COM
