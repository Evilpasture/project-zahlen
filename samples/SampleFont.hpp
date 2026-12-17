// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <FileSystem/Paths.hpp>
#include <Fonts/Fonts.hpp>
#include <UI/HostUI.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/LoggerView.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace ZHLN::Samples {

inline void LoadVendoredFont(IAssetFileProvider& files, HostUI& hostUI, ILogger* logger) {
    if (!files.VirtualFileExists(Fonts::kVendoredFontVirtualPath)) {
        if (const auto found = FS::Paths::FindDataFile(Fonts::kVendoredFontDataRelPath)) {
            const std::string fontsDir = found->parent_path().parent_path().string();
            (void) files.MountDirectory(std::string_view(fontsDir), "fonts", false);
        }
    }
    if (auto fontAsset = Fonts::LoadBakedFont(files, Fonts::VendoredDefaultFontSource()); !fontAsset) {
        LoggerView {logger}.Warn("Font asset failed to load ({}), using embedded default.", fontAsset.error());
    } else {
        hostUI.SetBakedFont(std::move(*fontAsset));
    }
}

} // namespace ZHLN::Samples
