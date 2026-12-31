// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace ZHLN::Vk {

// Workgroup size comes from utils/zshader reflecting [numthreads] into
// ShaderBindings.hpp as Module::LocalSize; the engine never decodes SPIR-V.

struct WorkgroupSize {
    uint32_t x = 1;
    uint32_t y = 1;
    uint32_t z = 1;

    [[nodiscard]] constexpr auto operator==(const WorkgroupSize&) const noexcept -> bool = default;
};

// Module::Bytes() is declaration-only (bytes live in ShaderBytecode.cpp), so
// the stated Module::LocalSize is the only source here.
template <typename Module>
inline constexpr WorkgroupSize LocalSizeOf = Module::LocalSize;

} // namespace ZHLN::Vk
