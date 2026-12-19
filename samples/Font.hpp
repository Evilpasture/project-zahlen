// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <FileSystem/Paths.hpp>
#include <Fonts/Fonts.hpp>
#include <UI/Host.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace ZHLN::Samples {

[[nodiscard]] inline auto LoadVendoredFont(IAssetFileProvider& files, HostUI& hostUI) -> std::expected<void, Fonts::BMError> {
    if (!files.VirtualFileExists(Fonts::kVendoredFontVirtualPath)) {
        if (const auto found = FS::Paths::FindDataFile(Fonts::kVendoredFontDataRelPath)) {
            const std::string fontsDir = found->parent_path().parent_path().string();
            (void) files.MountDirectory(std::string_view(fontsDir), "fonts", false);
        }
    }
    if (auto fontAsset = Fonts::LoadBakedFont(files, Fonts::VendoredDefaultFontSource()); !fontAsset) {
        return std::unexpected(fontAsset.error());
    } else {
        hostUI.SetBakedFont(std::move(*fontAsset));
    }
    return {};
}

} // namespace ZHLN::Samples
