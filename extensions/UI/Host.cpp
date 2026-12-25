// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include <UI/Host.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ITextureCache.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <algorithm>
#include <span>
#include <string>
#include <utility>

namespace ZHLN {
namespace {
constexpr std::string_view kFontAtlasCacheName = "host_ui/font_atlas";
} // namespace

HostUI::HostUI(IEngine& engine): _engine(engine) {}
HostUI::~HostUI() {
    if (_textureCached) {
        if (auto* services = _engine.Services()) {
            if (auto cache = services->Query<ITextureCache>()) cache->ReleaseTexture(_texture);
        }
    } else if (auto* gfx = _engine.Graphics()) {
        gfx->UnloadTexture(_texture);
    }
}
void HostUI::SetBakedFont(GUI::BakedFontAsset asset) {
    if (_textureCached) {
        if (auto* services = _engine.Services()) {
            if (auto cache = services->Query<ITextureCache>()) cache->ReleaseTexture(_texture);
        }
    } else if (auto* gfx = _engine.Graphics()) {
        gfx->UnloadTexture(_texture);
    }
    _texture       = TextureID {};
    _textureCached = false;
    _baked         = std::move(asset);
    _font.reset();
}
auto HostUI::GetFontAtlas() -> const FontAtlas& {
    if (_font) return *_font;
    if (_baked.coverage.empty() || _baked.glyphs.empty()) _baked = GUI::GetDefaultBakedFont();
    _texture       = TextureID {};
    _textureCached = false;
    if (_baked.atlasWidth && _baked.atlasHeight && !_baked.coverage.empty()) {
        std::vector<uint32_t> rgba(_baked.coverage.size());
        for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = (uint32_t(_baked.coverage[i]) << 24) | 0x00ffffffu;
        // Prefer ITextureCache for deduplication across HostUI instances; fall
        // back to IGraphicsDevice::CreateTexture when the assets plugin is
        // omitted. Both paths yield virtualized TextureIDs that survive resets.
        if (auto* services = _engine.Services()) {
            if (auto cache = services->Query<ITextureCache>()) {
                const auto acquired = cache->AcquireTexture(
                    kFontAtlasCacheName, {_baked.atlasWidth, _baked.atlasHeight}, rgba, TextureFormat::RGBA8_UNorm, MipMode::Single
                );
                if (acquired.HasValue()) {
                    _texture       = acquired.Value();
                    _textureCached = true;
                }
            }
        }
        if (!_textureCached) {
            if (auto* gfx = _engine.Graphics()) {
                auto texture = gfx->CreateTexture({_baked.atlasWidth, _baked.atlasHeight}, rgba, TextureFormat::RGBA8_UNorm, MipMode::Single);
                if (texture.HasValue()) {
                    _texture = texture.Value();
                }
            }
        }
    }
    _font = GUI::BuildFontAtlas(_baked, _texture);
    if (!_font) _font = GUI::DefaultFontAtlas();
    return *_font;
}
void HostUI::SubmitInput(GUI::UIInput input) {
    _suppliedKeys.assign(input.pressedKeys.begin(), input.pressedKeys.end());
    _suppliedChars.assign(input.characterStream.begin(), input.characterStream.end());
    input.pressedKeys = _suppliedKeys; input.characterStream = _suppliedChars;
    _supplied = input;
}
auto HostUI::ConsumeInput(float dt, WindowID window) -> GUI::UIInput {
    // A headless engine lends no window host. Its UI lays out against the device
    // viewport and has no physical input or clipboard to read, so the frame
    // input carries the viewport and nothing else.
    IWindowHost* windows = _engine.WindowHost();
    const auto   viewport = [&] {
        if (windows != nullptr) return windows->WindowExtent(window);
        const auto rect = _engine.Graphics()->Viewport();
        return Extent2D {rect.width, rect.height};
    }();
    if (_supplied && window == WindowID::Primary) {
        auto out = *_supplied; out.dt = dt; out.viewport = viewport;
        out.pressedKeys = _suppliedKeys; out.characterStream = _suppliedChars;
        _supplied.reset(); return out;
    }
    if (windows == nullptr) {
        return GUI::UIInput {.viewport = viewport, .dt = dt};
    }
    const HostInputInfo state = windows->ReadHostInput(window, true);
    _keys.assign(state.pressedKeys, state.pressedKeys + state.pressedKeyCount);
    _chars.assign(state.characters, state.characters + state.characterCount);
    return GUI::UIInput {
        .viewport = viewport, .dt = dt,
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
    // Clearing the frame's UI goes to the device: every window, or the one
    // offscreen target of an engine that has no window host.
    if (auto* windows = _engine.WindowHost()) {
        for (const auto id: windows->Windows()) {
            _engine.Graphics()->SubmitUI(id, UISubmitInfo {});
        }
        return;
    }
    _engine.Graphics()->SubmitUI(WindowID::Primary, UISubmitInfo {});
}
void HostUI::Submit(UIDrawData data, WindowID window) {
    _engine.Graphics()->SubmitUI(window, UISubmitInfo {
        .batches = data.batches, .positions = data.positions, .surfaces = data.surfaces,
        .wantsCaptureMouse = data.wantsCaptureMouse, .wantsCaptureKeyboard = data.wantsCaptureKeyboard});
    // The custom cursor is a window overlay: it follows the host mouse and is
    // drawn only while the window shows a custom cursor. An engine without a
    // window host draws none.
    auto* windows = _engine.WindowHost();
    if (windows == nullptr) return;
    const auto size = windows->WindowExtent(window);
    if (windows->GetCursorMode(window) == CursorMode::Custom && !windows->IsMouseCaptured(window) && size.width && size.height) {
        const auto state = windows->ReadHostInput(window, false);
        const CustomCursor cursor(std::clamp(state.mouseX, 0.0f, float(size.width - 1)), std::clamp(state.mouseY, 0.0f, float(size.height - 1)));
        const auto draw = cursor.DrawData();
        _engine.Graphics()->SubmitUI(window, UISubmitInfo {.batches = draw.batches, .positions = draw.positions, .surfaces = draw.surfaces,
            .wantsCaptureMouse = data.wantsCaptureMouse, .wantsCaptureKeyboard = data.wantsCaptureKeyboard, .append = true});
    }
}
}
