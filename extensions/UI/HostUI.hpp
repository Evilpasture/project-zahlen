// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Common.h>
#include <UI/GUI.hpp>
#include <UI/FontLoader.hpp>
#include <cstdint>
#include <optional>
#include <vector>

namespace ZHLN {
// Owned explicitly by UI-using hosts/tools, never by Core or App.
// No callbacks: the host composes each window and submits before Tick.
class ZHLN_STATIC_API HostUI {
public:
    explicit HostUI(IEngine& engine);
    ~HostUI();
    HostUI(const HostUI&) = delete;
    HostUI& operator=(const HostUI&) = delete;
    auto GetFontAtlas() -> const FontAtlas&;
    void SetBakedFont(GUI::BakedFontAsset asset);
    auto Context() -> GUI::Context& { _gui.SetFontAtlas(GetFontAtlas()); return _gui; }
    auto ConsumeInput(float dt, WindowID window = WindowID::Primary) -> GUI::UIInput;
    void SubmitInput(GUI::UIInput input);
    void Submit(UIDrawData data, WindowID window = WindowID::Primary);
    void BeginFrame();
private:
    IEngine& _engine; // borrowed from the owning host's Ref
    FontAtlas _font {};
    GUI::BakedFontAsset _baked;
    TextureID _texture {};
    GUI::Context _gui;
    uint64_t     _deviceLostToken = 0;
    bool         _fontReady       = false;
    bool         _textureCached   = false;
    std::optional<GUI::UIInput> _supplied;
    std::vector<KeyCode> _suppliedKeys, _keys;
    std::vector<uint32_t> _suppliedChars, _chars;
};
}
