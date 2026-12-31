// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IVirtualFile.hpp
//
// The read-only file view that crosses a module boundary. Kept in its own
// header so plugins reading host bytes do not pull in IAssetLibrary.hpp. Both
// IAssetFileProvider and IAssetLibrary return it.

#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <string_view>
#include <type_traits>

namespace ZHLN {

// Refcounted read-only virtual file view. Uncompressed .pak entries pin the
// underlying mapped archive for zero-copy reads.
struct IVirtualFile : COM::IObject {
    [[nodiscard]] virtual COM::Span<const std::byte> Bytes() const noexcept = 0;
    [[nodiscard]] virtual bool                  IsZeroCopy() const noexcept = 0;

    [[nodiscard]] auto Text() const noexcept -> std::string_view {
        const auto bytes = Bytes();
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

  protected:
    ~IVirtualFile() = default;
};

static_assert(COM::AuditInterfaceABI<IVirtualFile>(), "IVirtualFile violates the COM ABI rules.");

} // namespace ZHLN
