// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "PhysicsWorld.hpp"
#include <Zahlen/Physics/PhysicsIDs.hpp>
#include <atomic>
#include <cmath>
#include <physics/Physics.hpp>

namespace ZHLN::Physics {

class ContactListener final: public JPH::ContactListener {
  public:
    explicit ContactListener(PhysicsWorld* world): _world(world) {
    }
    ~ContactListener() override;

    auto OnContactValidate(const JPH::Body& b1, const JPH::Body& b2, JPH::RVec3Arg, const JPH::CollideShapeResult&) -> JPH::ValidateResult override {
        const uint32_t d1 = GetDense(b1.GetID());
        const uint32_t d2 = GetDense(b2.GetID());
        if (d1 == 0xFFFFFFFFu || d2 == 0xFFFFFFFFu) {
            return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
        }

        const auto& bt = _world->bodyTable;
        if ((bt.categories[d1] & bt.masks[d2]) == 0u || (bt.categories[d2] & bt.masks[d1]) == 0u) {
            return JPH::ValidateResult::RejectContact;
        }
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings&) override {
        Record(ContactType::Added, b1, b2, m);
    }

    void OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings&) override {
        Record(ContactType::Persisted, b1, b2, m);
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
        const size_t idx = _world->contactCount.fetch_add(1, std::memory_order::relaxed);
        if (idx >= _world->contactCapacity) {
            return;
        }
        RawContactRecord& ev = _world->contactBuffer[idx];
        ev                   = RawContactRecord {};
        ev.type              = ContactType::Removed;
        const BodyID h1      = LookupBodyID(pair.GetBody1ID());
        const BodyID h2      = LookupBodyID(pair.GetBody2ID());
        if (h1.Pack() > h2.Pack()) {
            ev.body1 = h2;
            ev.body2 = h1;
        } else {
            ev.body1 = h1;
            ev.body2 = h2;
        }
        ev.flags = (IsSlotSensor(h1) || IsSlotSensor(h2)) ? kContactFlagSensor : 0u;
        std::atomic_thread_fence(std::memory_order::release);
    }

  private:
    PhysicsWorld* _world;

    static auto DecodeBodyID(uint64_t raw) noexcept -> BodyID {
        return raw != 0 ? BodyID::Unpack(raw) : BodyID::Null();
    }

    auto IsSlotSensor(BodyID handle) const noexcept -> bool {
        const auto& bt = _world->bodyTable;
        if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::relaxed) != handle.generation) {
            return false;
        }
        return bt.slotIsSensor[handle.index].load(std::memory_order::relaxed) != 0u;
    }

    auto GetDense(JPH::BodyID id) const noexcept -> uint32_t {
        const auto& bt     = _world->bodyTable;
        const auto  handle = LookupBodyID(id);
        if (handle.index >= bt.slotCapacity || bt.generations[handle.index].load(std::memory_order::relaxed) != handle.generation) {
            return 0xFFFFFFFFu;
        }
        return bt.slotToDense[handle.index];
    }

    auto LookupBodyID(JPH::BodyID id) const noexcept -> BodyID {
        const uint32_t jIdx = id.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
        return DecodeBodyID(_world->bodyTable.joltIndexToBodyID[jIdx].load(std::memory_order::relaxed));
    }

    void Record(ContactType type, const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& manifold) noexcept {
        const size_t idx = _world->contactCount.fetch_add(1, std::memory_order::relaxed);
        if (idx >= _world->contactCapacity) {
            return;
        }

        RawContactRecord& ev = _world->contactBuffer[idx];
        ev                   = RawContactRecord {};
        ev.type              = type;

        const uint64_t r1 = b1.GetUserData();
        const uint64_t r2 = b2.GetUserData();
        JPH::Vec3      n  = manifold.mWorldSpaceNormal;

        if (r1 > r2) {
            ev.body1 = DecodeBodyID(r2);
            ev.body2 = DecodeBodyID(r1);
            n        = -n;
        } else {
            ev.body1 = DecodeBodyID(r1);
            ev.body2 = DecodeBodyID(r2);
        }

        const JPH::RVec3 p = manifold.GetWorldSpaceContactPointOn1(0);
        ev.px              = p.GetX();
        ev.py              = p.GetY();
        ev.pz              = p.GetZ();
        ev.nx              = n.GetX();
        ev.ny              = n.GetY();
        ev.nz              = n.GetZ();

        const bool sensor = b1.IsSensor() || b2.IsSensor();
        ev.flags          = sensor ? kContactFlagSensor : 0u;
        if (sensor) {
            ev.impulse      = 0.0f;
            ev.slidingSpeed = 0.0f;
        } else {
            const JPH::Vec3 v1        = b1.IsStatic() ? JPH::Vec3::sZero() : b1.GetPointVelocity(p);
            const JPH::Vec3 v2        = b2.IsStatic() ? JPH::Vec3::sZero() : b2.GetPointVelocity(p);
            const JPH::Vec3 dv        = (r1 > r2) ? (v2 - v1) : (v1 - v2);
            const float     normalVel = dv.Dot(n);
            ev.impulse                = std::abs(normalVel);
            ev.slidingSpeed           = dv.LengthSq() - (normalVel * normalVel);
        }
        std::atomic_thread_fence(std::memory_order::release);
    }
};

class CharacterListener final: public JPH::CharacterContactListener {
  public:
    explicit CharacterListener(PhysicsWorld* world): _world(world) {
    }
    ~CharacterListener() override;

    auto OnContactValidate(const JPH::CharacterVirtual* inChar, const JPH::CharacterContact& inContact) -> bool override {
        return Filter(inChar->GetUserData(), inContact.mBodyB);
    }

    auto OnCharacterContactValidate(const JPH::CharacterVirtual* inChar, const JPH::CharacterContact& inContact) -> bool override {
        return Filter(inChar->GetUserData(), inContact.mCharacterB->GetUserData());
    }

    void OnContactAdded(const JPH::CharacterVirtual* inChar, const JPH::CharacterContact& inContact,
                        JPH::CharacterContactSettings& ioSettings) override {
        if (inContact.mIsSensorB) {
            ioSettings.mCanPushCharacter   = false;
            ioSettings.mCanReceiveImpulses = false;
        }
        RecordCharacterContact(ContactType::Added, inChar, inContact);
    }

    void OnContactPersisted(const JPH::CharacterVirtual* inChar, const JPH::CharacterContact& inContact,
                            JPH::CharacterContactSettings& ioSettings) override {
        if (inContact.mIsSensorB) {
            ioSettings.mCanPushCharacter   = false;
            ioSettings.mCanReceiveImpulses = false;
        }
        RecordCharacterContact(ContactType::Persisted, inChar, inContact);
    }

    void OnContactRemoved(const JPH::CharacterVirtual* inChar, const JPH::BodyID& inBodyID2,
                          const JPH::SubShapeID&) override {
        const size_t idx = _world->contactCount.fetch_add(1, std::memory_order::relaxed);
        if (idx >= _world->contactCapacity) {
            return;
        }

        const uint64_t r1 = inChar->GetUserData();
        const uint32_t jIdx2 = inBodyID2.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
        const uint64_t r2    = _world->bodyTable.joltIndexToBodyID[jIdx2].load(std::memory_order::relaxed);

        const BodyID h1 = r1 != 0 ? BodyID::Unpack(r1) : BodyID::Null();
        const BodyID h2 = r2 != 0 ? BodyID::Unpack(r2) : BodyID::Null();

        RawContactRecord& ev = _world->contactBuffer[idx];
        ev                   = RawContactRecord {};
        ev.type              = ContactType::Removed;
        if (h1.Pack() > h2.Pack()) {
            ev.body1 = h2;
            ev.body2 = h1;
        } else {
            ev.body1 = h1;
            ev.body2 = h2;
        }
        const auto& bt = _world->bodyTable;
        if (h2.index < bt.slotCapacity && bt.generations[h2.index].load(std::memory_order::relaxed) == h2.generation &&
            bt.slotIsSensor[h2.index].load(std::memory_order::relaxed) != 0u) {
            ev.flags = kContactFlagSensor;
        }
        std::atomic_thread_fence(std::memory_order::release);
    }

  private:
    PhysicsWorld* _world;

    void RecordCharacterContact(ContactType type, const JPH::CharacterVirtual* inChar,
                                const JPH::CharacterContact& inContact) noexcept {
        const size_t idx = _world->contactCount.fetch_add(1, std::memory_order::relaxed);
        if (idx >= _world->contactCapacity) {
            return;
        }

        const uint64_t r1 = inChar->GetUserData();
        const uint64_t r2 = inContact.mUserData;
        JPH::Vec3      n  = inContact.mContactNormal;

        RawContactRecord& ev = _world->contactBuffer[idx];
        ev                   = RawContactRecord {};
        ev.type              = type;
        if (r1 > r2) {
            ev.body1 = r2 != 0 ? BodyID::Unpack(r2) : BodyID::Null();
            ev.body2 = r1 != 0 ? BodyID::Unpack(r1) : BodyID::Null();
            n        = -n;
        } else {
            ev.body1 = r1 != 0 ? BodyID::Unpack(r1) : BodyID::Null();
            ev.body2 = r2 != 0 ? BodyID::Unpack(r2) : BodyID::Null();
        }
        ev.px    = inContact.mPosition.GetX();
        ev.py    = inContact.mPosition.GetY();
        ev.pz    = inContact.mPosition.GetZ();
        ev.nx    = n.GetX();
        ev.ny    = n.GetY();
        ev.nz    = n.GetZ();
        ev.flags = inContact.mIsSensorB ? kContactFlagSensor : 0u;
        std::atomic_thread_fence(std::memory_order::release);
    }

    auto Filter(uint64_t u1, JPH::BodyID id2) const noexcept -> bool {
        const auto&    bt    = _world->bodyTable;
        const uint32_t jIdx2 = id2.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
        const uint64_t u2    = bt.joltIndexToBodyID[jIdx2].load(std::memory_order::relaxed);
        if (u2 == 0) {
            return false;
        }

        const uint32_t d1 = bt.slotToDense[BodyID::Unpack(u1).index];
        const uint32_t d2 = bt.slotToDense[BodyID::Unpack(u2).index];
        return ((bt.categories[d1] & bt.masks[d2]) != 0u) && ((bt.categories[d2] & bt.masks[d1]) != 0u);
    }

    auto Filter(uint64_t u1, uint64_t u2) const noexcept -> bool {
        if (u1 == 0 || u2 == 0) {
            return false;
        }
        const auto&    bt = _world->bodyTable;
        const uint32_t d1 = bt.slotToDense[BodyID::Unpack(u1).index];
        const uint32_t d2 = bt.slotToDense[BodyID::Unpack(u2).index];
        return ((bt.categories[d1] & bt.masks[d2]) != 0u) && ((bt.categories[d2] & bt.masks[d1]) != 0u);
    }
};

} // namespace ZHLN::Physics
