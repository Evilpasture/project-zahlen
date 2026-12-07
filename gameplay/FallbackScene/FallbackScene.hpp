// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Toolkit/Graphics/ResourceScope.hpp>
#include <Scene/Scene.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/ECS/Entity.hpp>
namespace ZHLN {
class HostUI;
namespace FallbackScene {
// Host-owned scene/popup state; no globals, module, registry or teardown hook.
// The host explicitly drives Update and DrawUI and clears it before retiring
// its process/task scope. Geometry remains engine scene-owned, not preset-owned.
class DefaultPreset {
  public:
    DefaultPreset()                                                                 = default;
    DefaultPreset(const DefaultPreset&)                                             = delete;
    auto operator=(const DefaultPreset&) -> DefaultPreset&                          = delete;
    DefaultPreset(DefaultPreset&&) noexcept                                         = default;
    auto                      operator=(DefaultPreset&&) noexcept -> DefaultPreset& = default;
    void BuildFallbackScene(IEngine&, IAssetImporters&, Scene::InstantiateOptions options = {});
    [[nodiscard]] static auto FallbackScene() noexcept -> const Scene::Document&;
    void                      Update(IEngine&, float dt);
    [[nodiscard]] auto        DrawUI(IEngine&, HostUI&, float dt) -> COM::Result<void>;
    [[nodiscard]] bool        IsActive() const noexcept;
    void                      ClearFallback() noexcept;

  private:
    bool              _active = false;
    COM::Ref<IEngine> _owner;
    // Retained GPU handles when ISceneResourceCache is not mounted; destroyed before _owner.
    ResourceScope     _fallbackResources;
    Entity            _emblem {};
    Entity                 _pointLight {};
    float                  _time       = 0;
    bool                   _animate    = true;
    bool                   _popup      = true;
};
} // namespace FallbackScene
} // namespace ZHLN
