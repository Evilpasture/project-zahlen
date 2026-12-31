// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/FrameResult.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <cstdint>
#include <expected>
#include <Render/Outcome.hpp>

// Types that live above the renderer: it borrows them through references and
// never owns one, so they stay where they are and are only named here.
namespace ZHLN {
struct Camera;
struct FrameData;
struct SceneView;
struct UIView;
struct GraphicsSettings;
} // namespace ZHLN

namespace ZHLN::Renderer {

class Context;
struct SceneData;

enum class ScenePrepareError : uint8_t {
    RendererUnavailable ZHLN_ANNOTATION(ZHLN::Description<"Cannot prepare scene without an active renderer context">{}) = 1,
    InvalidProjection ZHLN_ANNOTATION(ZHLN::Description<"Camera aspect, FOV, nearZ, or farZ is non-finite or out of range">{}) = 2,
    FrameUniformMapFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to map the per-frame uniform buffer">{}) = 3,
    LightBufferMapFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to map the per-frame light storage buffer">{}) = 4,
    InvalidPreparedScene ZHLN_ANNOTATION(ZHLN::Description<"PreparedScene token does not match the active frame serial">{}) = 5,
    ShadowTileBufferMapFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to map the per-frame shadow tile buffer">{}) = 6,
};

// Frame-scoped, move-only capability token proving that projection parameters
// are valid and frameUniformBuffers[slot] & lightStorageBuffers[slot] have been
// written for this frame. Only FrameScope::PrepareScene() can mint one.
class PreparedScene {
  public:
    PreparedScene(const PreparedScene&)                    = delete;
    auto operator=(const PreparedScene&) -> PreparedScene& = delete;
    PreparedScene(PreparedScene&& other) noexcept;
    auto operator=(PreparedScene&& other) noexcept -> PreparedScene&;

  private:
    friend class FrameScope;
    explicit PreparedScene(Context* rc, uint64_t frameSerial) noexcept: _rc(rc), _frameSerial(frameSerial) {}

    Context* _rc          = nullptr;
    uint64_t _frameSerial = 0;
};

// Capability token for one GPU frame. BeginFrame returns it; End() presents.
// Destructor aborts (does not present) if End() was not called.
class FrameScope {
  public:
    FrameScope() noexcept = default;
    FrameScope(FrameScope&& other) noexcept;
    auto operator=(FrameScope&& other) noexcept -> FrameScope&;
    ~FrameScope();

    FrameScope(const FrameScope&)                    = delete;
    auto operator=(const FrameScope&) -> FrameScope& = delete;

    [[nodiscard]] explicit operator bool() const noexcept {
        return _rc != nullptr;
    }

    // Mints the proof token after validating camera optics and uploading
    // frameUniformBuffers[slot], lightStorageBuffers[slot], and shadow tiles.
    [[nodiscard]] auto PrepareScene(
        const Camera& cam, const FrameData& frame, const ZHLN::Mat4x4& shadowProjView, const SceneData& scene
    ) noexcept -> std::expected<PreparedScene, ErrorCode>;

    // Emitters go to the compute queue. Lines/billboards/debug tris wait for RenderScene.
    // Both flush the transient queues submitted on the context since the last
    // frame (see Features/TransientDraw.hpp); SceneData no longer carries them.
    [[nodiscard]] auto DispatchSimulations(const PreparedScene& prepared, float dt) noexcept -> RenderResult;

    [[nodiscard]] auto RenderScene(
        const PreparedScene& prepared, const SceneView& view, const GraphicsSettings& settings
    ) noexcept -> FrameOutcome<FrameSkipped>;

    [[nodiscard]] auto RenderSubmittedUI(WindowID window, const FrameTarget& target) noexcept -> FrameOutcome<FrameSkipped>;

    [[nodiscard]] auto RenderUI(const UIView& view, UIDrawData uiData) noexcept -> FrameOutcome<FrameSkipped>;

    [[nodiscard]] auto End() && noexcept -> FrameOutcome<PresentSuboptimal>;

    // Drop the frame without presenting (errors, early return).
    void Cancel() noexcept;

  private:
    friend class Context;
    explicit FrameScope(Context& rc) noexcept;

    Context* _rc    = nullptr;
    bool     _ended = false;
};

} // namespace ZHLN::Renderer
