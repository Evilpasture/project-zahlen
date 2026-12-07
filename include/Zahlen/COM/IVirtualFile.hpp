// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IVirtualFile.hpp
//
// The read-only file view that crosses a module boundary. It used to be
// declared inside IAssetLibrary.hpp, so a plugin that only wanted to read bytes
// from the host had to include the whole asset library to name the type -- and
// the asset library was the thing being asked for a file, which is exactly the
// coupling this batch removes. Both IAssetFileProvider (the host's file seam)
// and IAssetLibrary (while its own path surface still exists) return it, so it
// has a header of its own.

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
        return {reinterpret_cast<const char*>(bytes.data), bytes.size};
    }

  protected:
    ~IVirtualFile() = default;
};

static_assert(COM::AuditInterfaceABI<IVirtualFile>(), "IVirtualFile violates the COM ABI rules.");

} // namespace ZHLN
