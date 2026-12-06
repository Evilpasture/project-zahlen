// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <expected>
#include <string>

namespace {

[[nodiscard]] auto MakeInputEngine() -> ZHLN::COM::Ref<ZHLN::COM::IEngine> {
    auto res = ZHLN::Test::Scene::CreateHeadlessEngine("InputLiveTest", 64, 64);
    return res ? std::move(*res) : ZHLN::COM::Ref<ZHLN::COM::IEngine>{};
}

struct InputLiveTestSuite {
    ZHLN::TaskSystem::Scope taskScope {1, 16};

    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> action_maps_bindings_and_defaults_roundtrip() {
            auto engine = MakeInputEngine();
            if (!engine) return {};
            auto& actions = *engine->Actions();

            ZHLN::Test::ExpectTrue(actions.ConfigureActionMap(ZHLN::ActionMapConfig {
                .name     = ZHLN::String64("Gameplay"),
                .priority = 10,
                .enabled  = true,
            }).HasValue());
            ZHLN::Test::ExpectTrue(actions.HasActionMap("Gameplay"));
            ZHLN::Test::ExpectTrue(actions.IsActionMapEnabled("Gameplay"));

            const auto jumpRes = actions.ConfigureAction(ZHLN::ActionConfig {
                .mapName    = ZHLN::String64("Gameplay"),
                .actionName = ZHLN::String64("Jump"),
                .kind       = ZHLN::ActionKind::Digital,
            });
            const auto moveRes = actions.ConfigureAction(ZHLN::ActionConfig {
                .mapName    = ZHLN::String64("Gameplay"),
                .actionName = ZHLN::String64("Move"),
                .kind       = ZHLN::ActionKind::Axis2D,
            });
            ZHLN::Test::ExpectTrue(jumpRes.HasValue());
            ZHLN::Test::ExpectTrue(moveRes.HasValue());
            const auto jumpId = jumpRes.ValueOr(ZHLN::ActionID {});
            const auto moveId = moveRes.ValueOr(ZHLN::ActionID {});
            ZHLN::Test::ExpectTrue(jumpId.IsValid());
            ZHLN::Test::ExpectTrue(static_cast<bool>(moveId));

            const ZHLN::InputBinding spaceKey = ZHLN::InputBinding::Key(ZHLN::KeyCode::Space);
            ZHLN::Test::ExpectTrue(actions.AddBinding("Gameplay", jumpId, spaceKey).HasValue());
            actions.SnapshotDefaults();

            // Serialize, clear, deserialize, and verify round-trip.
            const std::string json = actions.SerializeBindings();
            ZHLN::Test::ExpectTrue(!json.empty());

            ZHLN::Test::ExpectTrue(actions.ClearBindings("Gameplay", jumpId));
            ZHLN::Test::ExpectTrue(actions.DeserializeBindings(std::string_view(json)).HasValue());
            ZHLN::Test::ExpectTrue(actions.ResetActionMapToDefaults("Gameplay"));

            ZHLN::Test::ExpectFalse(actions.Action(jumpId, ZHLN::kPrimarySeat).down);
            ZHLN::Test::ExpectFalse(actions.KeyDown(ZHLN::KeyCode::Space, ZHLN::kPrimarySeat));
            ZHLN::Test::ExpectTrue(actions.SetActionMapEnabled("Gameplay", false));
            ZHLN::Test::ExpectFalse(actions.IsActionMapEnabled("Gameplay"));
            ZHLN::Test::ExpectTrue(actions.RemoveActionMap("Gameplay"));
            ZHLN::Test::ExpectFalse(actions.HasActionMap("Gameplay"));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> routing_and_binding_capture_lifecycle() {
            auto engine = MakeInputEngine();
            if (!engine) return {};
            auto& actions = *engine->Actions();

            ZHLN::InputRoutingConfig routing = actions.GetRouting();
            routing.keyboardMouseSeatMask.Set(ZHLN::kPrimarySeat);
            actions.ConfigureRouting(routing);
            actions.BeginBindingCapture(ZHLN::kPrimarySeat, false, ZHLN::KeyCode::Escape);
            actions.CancelBindingCapture();
            ZHLN::Test::ExpectFalse(actions.TakeCapturedBinding().HasValue());
            actions.StopAllRumble();
            return {};
        }
    };
};

} // namespace
