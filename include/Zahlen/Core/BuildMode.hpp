// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Build-mode predicates, kept on their own so a lower layer (render, audio,
// window) can ask "is this a dev build?" without pulling in Zahlen/Config.hpp --
// that header drags the engine-wide configuration struct and the version
// surface along with it. Zahlen/Config.hpp includes this, so ZHLN::isDev is
// available from both spellings.

namespace ZHLN {

#if defined(ZHLN_DEV_MODE)
inline constexpr bool isDev = true;
#else
inline constexpr bool isDev = false;
#endif

} // namespace ZHLN
