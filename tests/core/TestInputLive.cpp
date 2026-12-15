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

struct GameplayInput {
    static constexpr std::string_view kActionMap = "gameplay";

    ZHLN::ActionState jump ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Key(ZHLN::KeyCode::Space)> {}) {};
    ZHLN::Axis2DValue move ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::WASD()> {}) {};
    ZHLN::Axis2DValue lookDelta ZHLN_ANNOTATION(ZHLN::BindDelta<ZHLN::InputBinding::MouseDelta2D()> {}) {};
    ZHLN::ActionState moveState ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::WASD()> {}) {};
    ZHLN::ActionState lookState ZHLN_ANNOTATION(ZHLN::BindDelta<ZHLN::InputBinding::MouseDelta2D()> {}) {};
    ZHLN::ActionState elevateState ZHLN_ANNOTATION(ZHLN::Bind<ZHLN::InputBinding::Composite1DKeys(ZHLN::KeyCode::Q, ZHLN::KeyCode::E)> {}) {};
};

[[nodiscard]] auto MakeInputEngine() -> ZHLN::COM::Ref<ZHLN::IEngine> {
    auto res = ZHLN::Test::Scene::CreateHeadlessEngine("InputLiveTest", 64, 64);
    return res ? std::move(*res) : ZHLN::COM::Ref<ZHLN::IEngine>{};
}

struct InputLiveTestSuite {
    ZHLN::TaskSystem::Scope taskScope {1, 16};

    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> action_maps_bindings_and_defaults_roundtrip() {
            auto engine = MakeInputEngine();
            if (!engine) return {};
            auto& actions = *engine->Actions();

            actions.ConfigureMap<GameplayInput>({.name = "gameplay", .priority = 10, .enabled = true});

            ZHLN::Test::ExpectTrue(actions.HasActionMap("gameplay"));
            ZHLN::Test::ExpectTrue(actions.IsActionMapEnabled("gameplay"));

            // Serialize, rebind/clear, deserialize, and reset to defaults without manual SnapshotDefaults().
            // Verify Bind vs BindDelta clamping flags and ActionState kind inference from bindings.
            const std::string serialized = actions.SerializeBindings();
            ZHLN::Test::ExpectTrue(!serialized.empty());
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.jump\tDigital\t1\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.move\tAxis2D\t1\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.look_delta\tAxis2D\t0\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.move_state\tAxis2D\t1\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.look_state\tAxis2D\t0\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("action\tgameplay\tgameplay.elevate_state\tAxis1D\t1\t") != std::string::npos);

            const ZHLN::ActionID jumpId {"gameplay.jump"};
            actions.RebindAction("gameplay", jumpId, 0, ZHLN::InputBinding::Key(ZHLN::KeyCode::Enter));
            ZHLN::Test::ExpectTrue(actions.ResetActionMapToDefaults("gameplay"));
            ZHLN::Test::ExpectTrue(actions.SerializeBindings().find("bind\tgameplay\tgameplay.jump\tKey\tSpace\t") != std::string::npos);

            ZHLN::Test::ExpectTrue(actions.ClearBindings("gameplay", jumpId));
            ZHLN::Test::ExpectTrue(actions.DeserializeBindings(std::string_view(serialized)).HasValue());

            const auto badParse = actions.DeserializeBindings("NOT_A_VALID_HEADER\n");
            ZHLN::Test::ExpectFalse(badParse.HasValue());
            ZHLN::Test::ExpectEq(badParse.Error(), ZHLN::InputBindingParseError::InvalidHeader);

            const GameplayInput snapshot = actions.Read<GameplayInput>();
            ZHLN::Test::ExpectFalse(snapshot.jump.Down());
            ZHLN::Test::ExpectEq(snapshot.move.x, 0.0f);
            ZHLN::Test::ExpectEq(snapshot.lookDelta.y, 0.0f);
            ZHLN::Test::ExpectFalse(actions.KeyDown(ZHLN::KeyCode::Space));
            ZHLN::Test::ExpectTrue(actions.SetActionMapEnabled("gameplay", false));
            ZHLN::Test::ExpectFalse(actions.IsActionMapEnabled("gameplay"));
            ZHLN::Test::ExpectTrue(actions.RemoveActionMap("gameplay"));
            ZHLN::Test::ExpectFalse(actions.HasActionMap("gameplay"));
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> explicit_map_name_read_and_deferred_map_order() {
            auto engine = MakeInputEngine();
            if (!engine) return {};
            auto& actions = *engine->Actions();

            actions.ConfigureMap<GameplayInput>({.name = "alt"});
            ZHLN::Test::ExpectTrue(actions.HasActionMap("alt"));
            const GameplayInput altSnapshot = actions.Read<GameplayInput>("alt");
            ZHLN::Test::ExpectFalse(altSnapshot.jump.Down());
            ZHLN::Test::ExpectTrue(actions.SerializeBindings().find("action\talt\talt.look_delta\tAxis2D\t0\t") != std::string::npos);

            const ZHLN::InputBinding fireBinding = ZHLN::InputBinding::Key(ZHLN::KeyCode::F);
            actions.ConfigureAction(ZHLN::ActionConfig {
                .mapName    = "deferred",
                .actionName = "fire",
                .kind       = ZHLN::ActionKind::Digital,
                .bindings   = {&fireBinding, 1},
            });
            ZHLN::Test::ExpectTrue(actions.HasActionMap("deferred"));

            actions.ConfigureActionMap(ZHLN::ActionMapConfig {
                .name     = "deferred",
                .priority = 25,
                .enabled  = true,
            });
            const std::string serialized = actions.SerializeBindings();
            ZHLN::Test::ExpectTrue(serialized.find("map\tdeferred\t25\t") != std::string::npos);
            ZHLN::Test::ExpectTrue(serialized.find("bind\tdeferred\tfire\tKey\tF\t") != std::string::npos);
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
