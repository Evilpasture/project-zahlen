// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Render/RenderIDs.hpp>
#include <cstdint>
#include <memory>

namespace ZHLN::GUI {
struct FontAtlasAccess;
} // namespace ZHLN::GUI

namespace ZHLN {

// Immutable, opaque handle to a baked font atlas (non-empty glyph table,
// positive nominal fontSize, and positive atlas dimensions). There is no
// empty sentinel state: callers that may lack an atlas hold
// `std::optional<FontAtlas>`. Copying shares the underlying glyph data.
class ZHLN_STATIC_API FontAtlas {
  public:
    FontAtlas() = delete;
    ~FontAtlas() noexcept;
    FontAtlas(const FontAtlas&) noexcept;
    auto operator=(const FontAtlas&) noexcept -> FontAtlas&;
    FontAtlas(FontAtlas&&) noexcept;
    auto operator=(FontAtlas&&) noexcept -> FontAtlas&;

    [[nodiscard]] auto Texture() const noexcept -> TextureID;
    [[nodiscard]] auto FontSize() const noexcept -> float;
    [[nodiscard]] auto LineHeight(float scale) const noexcept -> float;
    [[nodiscard]] auto ScaleFor(float pixels) const noexcept -> float;
    [[nodiscard]] auto GlyphCount() const noexcept -> uint32_t;
    [[nodiscard]] auto IsSDF() const noexcept -> bool;
    [[nodiscard]] auto Contains(uint32_t codepoint) const noexcept -> bool;
    [[nodiscard]] auto GlyphAdvance(uint32_t codepoint, float scale) const noexcept -> float;

  private:
    friend struct GUI::FontAtlasAccess;
    struct [[gnu::visibility("hidden")]] Data;

    explicit FontAtlas(std::shared_ptr<const Data> data) noexcept;

    std::shared_ptr<const Data> _data;
};

} // namespace ZHLN
