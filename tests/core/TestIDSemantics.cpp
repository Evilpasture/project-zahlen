// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <Animation/AnimationID.hpp>
#include <Zahlen/Audio/AudioTypes.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Format.hpp>
#include <Zahlen/Core/HashMap.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Input/Input.hpp>
#include <FileSystem/FileWatcher.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <string_view>
#include <type_traits>
#include <unordered_map>

namespace {

template <typename ID>
consteval bool CheckABISafeIDLayout(std::size_t expectedSize) {
    return sizeof(ID) == expectedSize &&
           std::is_standard_layout_v<ID> &&
           std::is_trivially_copyable_v<ID>;
}

static_assert(CheckABISafeIDLayout<ZHLN::AudioClipID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::MaterialID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::CollisionShapeID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::WindowID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::TextureID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::BufferID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::PipelineID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::VoiceID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::AudioBusID>(1));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::RagdollID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Entity>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::BodyID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::DynamicBodyID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::CharacterID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::ConstraintID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::Physics::HingeConstraintID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::FS::FileWatchID>(8));
static_assert(CheckABISafeIDLayout<ZHLN::AnimationID>(4));

template <typename ID>
void VerifyDefaultInvalidAndValid(const ID& validSample) {
    ID uninit;
    constexpr ID valueInit {};

    ZHLN::Test::ExpectFalse(uninit.IsValid());
    ZHLN::Test::ExpectFalse(static_cast<bool>(uninit));
    ZHLN::Test::ExpectFalse(valueInit.IsValid());
    ZHLN::Test::ExpectFalse(static_cast<bool>(valueInit));
    ZHLN::Test::ExpectEq(uninit, valueInit);

    ZHLN::Test::ExpectTrue(validSample.IsValid());
    ZHLN::Test::ExpectTrue(static_cast<bool>(validSample));
    ZHLN::Test::ExpectNe(validSample, valueInit);
}

template <typename ID>
void VerifyCOMWrappers(const ID& validSample) {
    const ZHLN::COM::Result<ID> failed {ZHLN::COM::Error::InvalidArgument};
    ZHLN::Test::ExpectFalse(failed.HasValue());
    ZHLN::Test::ExpectFalse(failed.Value().IsValid());
    ZHLN::Test::ExpectEq(failed.ValueOr(ID {}), ID {});

    const ZHLN::COM::Result<ID> ok {validSample};
    ZHLN::Test::ExpectTrue(ok.HasValue());
    ZHLN::Test::ExpectEq(ok.Value(), validSample);

    const ZHLN::COM::Option<ID> empty {};
    ZHLN::Test::ExpectFalse(empty.HasValue());
    ZHLN::Test::ExpectFalse(empty.Value().IsValid());

    const ZHLN::COM::Option<ID> present {validSample};
    ZHLN::Test::ExpectTrue(present.HasValue());
    ZHLN::Test::ExpectEq(present.Value(), validSample);
}

template <typename ID>
void VerifyContainersAndMaps(const ID& idA, const ID& idB) {
    ZHLN::Array<ID> arr(4);
    for (const ID& elem : arr) {
        ZHLN::Test::ExpectFalse(elem.IsValid());
        ZHLN::Test::ExpectEq(elem, ID {});
    }

    std::unordered_map<ID, int> stdMap;
    stdMap.emplace(idA, 11);
    stdMap.emplace(idB, 22);
    ZHLN::Test::ExpectEq(stdMap.size(), std::size_t {2});
    ZHLN::Test::ExpectEq(stdMap.at(idA), 11);
    ZHLN::Test::ExpectEq(stdMap.at(idB), 22);

    if constexpr (sizeof(ID) == 4 || sizeof(ID) == 8) {
        ZHLN::HashMap<ID, int> fastMap;
        fastMap.Insert(idA, 101);
        fastMap.Insert(idB, 202);
        const auto foundA = fastMap.Find(idA);
        const auto foundB = fastMap.Find(idB);
        ZHLN::Test::ExpectTrue(foundA.has_value() && *foundA == 101);
        ZHLN::Test::ExpectTrue(foundB.has_value() && *foundB == 202);
        ZHLN::Test::ExpectFalse(fastMap.Find(ID {}).has_value());
        ZHLN::Test::ExpectTrue(fastMap.Erase(idA));
        ZHLN::Test::ExpectFalse(fastMap.Find(idA).has_value());
    }
}

struct IDSemanticsTestSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> default_init_and_sentinels_across_all_id_families() {
            VerifyDefaultInvalidAndValid(ZHLN::AudioClipID {42});
            VerifyDefaultInvalidAndValid(ZHLN::MaterialID {7});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::CollisionShapeID {9});
            VerifyDefaultInvalidAndValid(ZHLN::WindowID::Primary);
            VerifyDefaultInvalidAndValid(ZHLN::SystemTextures::White);
            VerifyDefaultInvalidAndValid(ZHLN::BufferID {1});
            VerifyDefaultInvalidAndValid(ZHLN::PipelineID {1});
            VerifyDefaultInvalidAndValid(ZHLN::VoiceID {1});
            VerifyDefaultInvalidAndValid(ZHLN::AudioBusID {ZHLN::AudioBus::Master});
            VerifyDefaultInvalidAndValid(ZHLN::AudioBusID {ZHLN::AudioBus::SFX});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::RagdollID {1});
            // Entity is a primary key, not a pointer: no IsValid() and no
            // operator bool(); the null key is the universal zero key ({0, 0}),
            // and liveness is a world query (IEntities::IsAlive).
            {
                constexpr ZHLN::Entity nullKey {};
                ZHLN::Test::ExpectEq(nullKey, ZHLN::Entity {});
                ZHLN::Test::ExpectEq(nullKey.Pack(), uint64_t {0});
                ZHLN::Test::ExpectNe(ZHLN::Entity {0, 1}, nullKey);
                ZHLN::Test::ExpectEq(ZHLN::Entity::Unpack(ZHLN::Entity {3, 7}.Pack()), ZHLN::Entity {3, 7});
            }
            VerifyDefaultInvalidAndValid(ZHLN::Physics::BodyID {0, 1});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::DynamicBodyID {0, 1});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::CharacterID {3, 1});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::ConstraintID {0, 1});
            VerifyDefaultInvalidAndValid(ZHLN::Physics::HingeConstraintID {2, 1});
            VerifyDefaultInvalidAndValid(ZHLN::FS::FileWatchID {1});
            VerifyDefaultInvalidAndValid(ZHLN::AnimationID {1});

            // Universal zero sentinel across every handle and ID family.
            ZHLN::Test::ExpectEq(ZHLN::Physics::RagdollID {}, ZHLN::Physics::RagdollID {0});
            ZHLN::Test::ExpectEq(std::format("{}", ZHLN::Physics::RagdollID {}), std::string_view {"0"});
            ZHLN::Test::ExpectEq(ZHLN::AudioBusID {}.value, uint8_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Entity {}.index, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Entity {}.generation, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Physics::BodyID {}.index, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Physics::BodyID {}.generation, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Physics::ConstraintID {}.index, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::Physics::ConstraintID {}.generation, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::AnimationID {}.id, uint32_t {0});
            ZHLN::Test::ExpectEq(ZHLN::PlayerSeat {}.value, uint8_t {0});
            ZHLN::Test::ExpectFalse(ZHLN::PlayerSeat {}.IsValid());
            ZHLN::Test::ExpectEq(ZHLN::GamepadSlot {}.value, uint8_t {0});
            ZHLN::Test::ExpectFalse(ZHLN::GamepadSlot {}.IsValid());

            // Built-in constants remain valid and distinct.
            ZHLN::Test::ExpectEq(ZHLN::WindowID::Primary, ZHLN::WindowID {1});
            ZHLN::Test::ExpectEq(std::format("{}", ZHLN::WindowID::Primary), std::string_view {"1"});
            ZHLN::Test::ExpectTrue(ZHLN::SystemTextures::Black.IsValid());
            ZHLN::Test::ExpectTrue(ZHLN::SystemTextures::White.IsValid());
            ZHLN::Test::ExpectTrue(ZHLN::SystemTextures::FlatNormal.IsValid());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> com_result_option_containers_and_formatting() {
            VerifyCOMWrappers(ZHLN::AudioClipID {123});
            VerifyCOMWrappers(ZHLN::MaterialID {456});
            VerifyCOMWrappers(ZHLN::Physics::CollisionShapeID {789});
            VerifyCOMWrappers(ZHLN::WindowID::Primary);
            VerifyCOMWrappers(ZHLN::TextureID {5});
            VerifyCOMWrappers(ZHLN::BufferID {6});
            VerifyCOMWrappers(ZHLN::PipelineID {7});
            VerifyCOMWrappers(ZHLN::VoiceID {8});
            VerifyCOMWrappers(ZHLN::AudioBusID {ZHLN::AudioBus::Music});
            VerifyCOMWrappers(ZHLN::Physics::RagdollID {1});
            {
                const ZHLN::COM::Result<ZHLN::Entity> failed {ZHLN::COM::Error::InvalidArgument};
                ZHLN::Test::ExpectFalse(failed.HasValue());
                ZHLN::Test::ExpectEq(failed.ValueOr(ZHLN::Entity {}), ZHLN::Entity {});
                const ZHLN::COM::Result<ZHLN::Entity> ok {ZHLN::Entity {0, 1}};
                ZHLN::Test::ExpectTrue(ok.HasValue());
                ZHLN::Test::ExpectEq(ok.Value(), ZHLN::Entity {0, 1});
                const ZHLN::COM::Option<ZHLN::Entity> empty {};
                ZHLN::Test::ExpectFalse(empty.HasValue());
                const ZHLN::COM::Option<ZHLN::Entity> present {ZHLN::Entity {0, 1}};
                ZHLN::Test::ExpectTrue(present.HasValue());
            }
            VerifyCOMWrappers(ZHLN::Physics::BodyID {0, 1});
            VerifyCOMWrappers(ZHLN::Physics::DynamicBodyID {1, 1});
            VerifyCOMWrappers(ZHLN::Physics::ConstraintID {0, 1});

            VerifyContainersAndMaps(ZHLN::AudioClipID {1}, ZHLN::AudioClipID {2});
            VerifyContainersAndMaps(ZHLN::TextureID {10}, ZHLN::TextureID {20});
            VerifyContainersAndMaps(ZHLN::Physics::RagdollID {1}, ZHLN::Physics::RagdollID {2});
            {
                std::unordered_map<ZHLN::Entity, int> map;
                map.emplace(ZHLN::Entity {0, 1}, 1);
                map.emplace(ZHLN::Entity {1, 1}, 2);
                ZHLN::Test::ExpectEq(map.at(ZHLN::Entity {0, 1}), 1);
                ZHLN::Test::ExpectEq(map.at(ZHLN::Entity {1, 1}), 2);
                ZHLN::Test::ExpectEq(map.size(), std::size_t {2});
            }
            VerifyContainersAndMaps(ZHLN::Physics::BodyID {0, 1}, ZHLN::Physics::BodyID {1, 1});
            VerifyContainersAndMaps(
                ZHLN::Physics::DynamicBodyID {0, 1},
                ZHLN::Physics::DynamicBodyID {1, 1}
            );
            VerifyContainersAndMaps(ZHLN::Physics::ConstraintID {0, 1}, ZHLN::Physics::ConstraintID {1, 1});
            VerifyContainersAndMaps(ZHLN::AudioBusID {ZHLN::AudioBus::Master}, ZHLN::AudioBusID {ZHLN::AudioBus::SFX});
            VerifyContainersAndMaps(ZHLN::FS::FileWatchID {1}, ZHLN::FS::FileWatchID {2});
            VerifyContainersAndMaps(ZHLN::AnimationID {1}, ZHLN::AnimationID {2});

            std::array<char, 64> buf {};
            const auto sv = ZHLN::FormatTo(buf, "tex={}", ZHLN::TextureID {42});
            ZHLN::Test::ExpectEq(sv, std::string_view {"tex=42"});
            const auto hexSv = ZHLN::FormatTo(buf, "tex={:x}", ZHLN::TextureID {0x2a});
            ZHLN::Test::ExpectEq(hexSv, std::string_view {"tex=2a"});
            ZHLN::Test::ExpectEq(std::format("{:#x}", ZHLN::AudioClipID {0x2a}), std::string_view {"0x2a"});
            return {};
        }
    };
};

} // namespace
