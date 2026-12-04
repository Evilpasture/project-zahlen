// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/AssetImportError.hpp
//
// The vocabulary of the format-importer seam: what a plugin that turns bytes into
// a registered prefab can say about a file it would not import.
//
// It lives in its own header because two interfaces name it -- IAssetImporter,
// which a plugin implements, and IAssetImporters, which the host owns -- and
// neither should have to include the other to spell its own return type.
//
// It is deliberately *not* COM::Error. A malformed glTF and a texture the GPU
// refused are different answers: one means "these bytes are not an asset of this
// format", the other means "the asset is fine, the device is not", and a caller
// that retries, substitutes, or reports to a user has to be able to tell them
// apart without reading a log. Nothing on this seam writes to the log; the code
// that decides a failure matters renders it, once, with the value in hand.

#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <cstdint>

namespace ZHLN::COM {

enum class AssetImportError : uint8_t {
    InvalidArgument ZHLN_ANNOTATION(ZHLN::Description<"An argument was null, empty, or inconsistent"> {}) = 1,
    FileNotFound    ZHLN_ANNOTATION(ZHLN::Description<"A file the asset references is not in the provider"> {}),
    FileUnreadable  ZHLN_ANNOTATION(ZHLN::Description<"A file the asset references could not be read"> {}),
    MalformedAsset  ZHLN_ANNOTATION(ZHLN::Description<"The bytes are not a well-formed asset of this format"> {}),
    UnsupportedFeature ZHLN_ANNOTATION(ZHLN::Description<"The asset uses a feature this importer does not implement"> {}),
    TextureUploadFailed ZHLN_ANNOTATION(ZHLN::Description<"A texture upload to the graphics device was refused"> {}),
    GraphicsError   ZHLN_ANNOTATION(ZHLN::Description<"A mesh, material or prefab registration was refused by the device or the library"> {}),
    AllocationFailed ZHLN_ANNOTATION(ZHLN::Description<"Memory for the imported asset could not be allocated"> {}),
    NotRegistered   ZHLN_ANNOTATION(ZHLN::Description<"No registered importer claims this format"> {}),
    UnsupportedOptions ZHLN_ANNOTATION(ZHLN::Description<"A node in the import option chain was not recognised by this importer"> {}),
};

} // namespace ZHLN::COM

// The opt-in that makes this enum a vocabulary rather than a bag of numbers. It
// precedes every `Result<_, AssetImportError>` in the headers that include this
// one, because an explicit specialization has to come before its first use.
template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::COM::AssetImportError> = true;
