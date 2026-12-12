// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <UI/HostUI.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <algorithm>
#include <span>
#include <string>
#include <utility>

namespace ZHLN {
HostUI::~HostUI() {
    if (_texture != TextureID {} && _fontGeneration == _engine.Graphics()->DeviceGeneration()) _engine.Graphics()->UnloadTexture(_texture);
}
void HostUI::SetBakedFont(GUI::BakedFontAsset asset) {
    if (_texture != TextureID {} && _fontGeneration == _engine.Graphics()->DeviceGeneration()) _engine.Graphics()->UnloadTexture(_texture);
    _texture = TextureID {};
    _baked = std::move(asset);
    _fontGeneration = ~uint64_t {0};
}
auto HostUI::GetFontAtlas() -> const FontAtlas& {
    const auto generation = _engine.Graphics()->DeviceGeneration();
    if (_fontGeneration == generation) return _font;
    if (_baked.coverage.empty()) _baked = GUI::GetDefaultBakedFont();
    _texture = TextureID {}; // old-device handles must never be unloaded on the new device
    _font = GUI::BuildFontAtlas(_baked);
    if (_baked.atlasWidth && _baked.atlasHeight && !_baked.coverage.empty()) {
        std::vector<uint32_t> rgba(_baked.coverage.size());
        for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = (uint32_t(_baked.coverage[i]) << 24) | 0x00ffffffu;
        auto texture = _engine.Graphics()->CreateTexture(
            {_baked.atlasWidth, _baked.atlasHeight}, rgba, TextureFormat::RGBA8_UNorm
        );
        if (texture.HasValue()) { _texture = texture.Value(); _font = GUI::BuildFontAtlas(_baked, _texture); }
    }
    _fontGeneration = generation;
    return _font;
}
void HostUI::SubmitInput(GUI::UIInput input) {
    _suppliedKeys.assign(input.pressedKeys.begin(), input.pressedKeys.end());
    _suppliedChars.assign(input.characterStream.begin(), input.characterStream.end());
    input.pressedKeys = _suppliedKeys; input.characterStream = _suppliedChars;
    _supplied = input;
}
auto HostUI::ConsumeInput(float dt, WindowID window) -> GUI::UIInput {
    if (_supplied && window == WindowID::Primary) {
        auto out = *_supplied; out.dt = dt; out.viewport = _engine.WindowHost()->WindowExtent(window);
        out.pressedKeys = _suppliedKeys; out.characterStream = _suppliedChars;
        _supplied.reset(); return out;
    }
    const HostInputInfo state = _engine.WindowHost()->ReadHostInput(window, true);
    _keys.assign(state.pressedKeys, state.pressedKeys + state.pressedKeyCount);
    _chars.assign(state.characters, state.characters + state.characterCount);
    return GUI::UIInput {
        .viewport = _engine.WindowHost()->WindowExtent(window), .dt = dt,
        .mouseX = state.mouseX, .mouseY = state.mouseY, .mouseScroll = state.mouseWheel,
        .mouseDown = {state.IsMouseButtonDown(MouseButton::Left), state.IsMouseButtonDown(MouseButton::Right), state.IsMouseButtonDown(MouseButton::Middle)},
        .modifiers = state.modifiers, .pressedKeys = _keys, .characterStream = _chars,
        .clipboard = {
            .userdata = &_engine,
            .set = +[](void* data, std::string_view text) { (void)static_cast<IEngine*>(data)->WindowHost()->SetClipboardText(text); },
            .get = +[](void* data) -> std::string {
                auto& engine = *static_cast<IEngine*>(data);
                auto  text   = engine.WindowHost()->ClipboardText();
                if (!text.has_value()) return {};
                return std::move(*text);
            },
        },
    };
}
void HostUI::BeginFrame() {
    for (const auto id: _engine.WindowHost()->Windows()) {
        _engine.WindowHost()->SubmitUI(id, UISubmitInfo {});
    }
}
void HostUI::Submit(UIDrawData data, WindowID window) {
    _engine.WindowHost()->SubmitUI(window, UISubmitInfo {
        .batches = data.batches, .positions = data.positions, .surfaces = data.surfaces,
        .wantsCaptureMouse = data.wantsCaptureMouse, .wantsCaptureKeyboard = data.wantsCaptureKeyboard});
    const auto size = _engine.WindowHost()->WindowExtent(window);
    if (_engine.WindowHost()->GetCursorMode(window) == CursorMode::Custom && !_engine.WindowHost()->IsMouseCaptured(window) && size.width && size.height) {
        const auto state = _engine.WindowHost()->ReadHostInput(window, false);
        const CustomCursor cursor(std::clamp(state.mouseX, 0.0f, float(size.width - 1)), std::clamp(state.mouseY, 0.0f, float(size.height - 1)));
        const auto draw = cursor.DrawData();
        _engine.WindowHost()->SubmitUI(window, UISubmitInfo {.batches = draw.batches, .positions = draw.positions, .surfaces = draw.surfaces,
            .wantsCaptureMouse = data.wantsCaptureMouse, .wantsCaptureKeyboard = data.wantsCaptureKeyboard, .append = true});
    }
}
}
