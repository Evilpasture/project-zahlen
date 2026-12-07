// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// src/engine/com/ErrorTypes.hpp
//
// Fixed-layout wire types for IErrorRegistry. Everything here is
// standard-layout and trivially copyable so it can cross the shared-library
// boundary in chain nodes and interface calls.

#include <Zahlen/COM/LoggerTypes.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <core/ErrorCode.hpp>
#include <Zahlen/Core/String.hpp>
#include <cstdint>
#include <type_traits>

namespace ZHLN::COM {

struct IErrorRegistry;

// One enumerator of a registered error category. The registry copies the
// strings; the views only need to outlive the RegisterCategory call.
struct ErrorEnumEntry {
    uint32_t   value = 0;
    StringView name {};
    StringView message {};
};

// Filled by IErrorRegistry::Describe through an out-chain. Strings longer
// than the fixed capacity are truncated, never allocated.
struct ErrorDescription {
    String64  category {};
    String64  name {};
    String256 message {};
};

// The most recent RecordDetail call on a registry: the code plus the human
// context ("part 3: activeMorphCount=6 > 4") a returning function attached to
// it, and where it was recorded.
//
// Every string here is a fixed-capacity member owned by the payload, not a view
// into the recording DSO. That is the whole point of the type: the reason a
// plugin calls RecordDetail before it fails is that its code is about to be
// unloaded, so a payload that borrowed its .rodata would dangle precisely when
// the record is read. Paths longer than the capacity are truncated, like every
// other wire string (see ErrorDescription); nothing is allocated.
//
// The code travels as its two raw words; ErrorCode is only instantiated
// through ToErrorCode(), when a reader actually has an error.
struct ErrorRecord {
    uint32_t  categoryHash = 0;
    uint32_t  codeValue    = 0;
    String256 detail {};
    String64  file {};
    String128 function {};
    uint32_t  line   = 0;
    //: Owned copy of LogSource::channel (declared in Zahlen/COM/LoggerTypes.hpp
    //: with the rest of the wire logging types): a plugin's channel literal must
    //: not outlive the plugin.
    String32  channel {};

    [[nodiscard]] auto ToErrorCode() const noexcept -> ErrorCode {
        return ErrorCode(categoryHash, codeValue);
    }
};

static_assert(std::is_standard_layout_v<ErrorEnumEntry> && std::is_trivially_copyable_v<ErrorEnumEntry>);
static_assert(std::is_standard_layout_v<WireLogSource> && std::is_trivially_copyable_v<WireLogSource>);
static_assert(std::is_standard_layout_v<ErrorDescription> && std::is_trivially_copyable_v<ErrorDescription>);
static_assert(std::is_standard_layout_v<ErrorRecord> && std::is_trivially_copyable_v<ErrorRecord>);

} // namespace ZHLN::COM
