/*
 * Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
 * SPDX-License-Identifier: GPL-3.0-or-later
 */


#pragma once
#include <Zahlen/Common.h>
#include <Zahlen/Config.hpp>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ZHLN_BufferFlags : uint8_t {
    ZHLN_BUFFER_CONTIGUOUS = 1 << 0,
    ZHLN_BUFFER_ALIGNED_16 = 1 << 1,
    ZHLN_BUFFER_ALIGNED_32 = 1 << 2,
    ZHLN_BUFFER_WRITABLE   = 1 << 3,
} ZHLN_BufferFlags;

typedef struct ZHLN_BufferView {
    void*    buf;
    void*    obj;
    size_t   len;
    uint32_t itemsize;

    char format[8];
    int  readonly;

    uint32_t ndim;
    size_t   shape[4];
    size_t   strides[4];

    uint32_t flags;
    // Opaque producer cookie. Zero means "no owner named". The engine does not
    // interpret this value; the subsystem that hands out the view defines what
    // it stores here.
    uint32_t owner_type;
} ZHLN_BufferView;

#ifdef __cplusplus
}

#include <type_traits>
namespace ZHLN {
using BufferView = ::ZHLN_BufferView;
static_assert(isDebug || (std::is_trivially_default_constructible_v<BufferView> && std::is_trivially_copyable_v<BufferView>) );
}
#endif
