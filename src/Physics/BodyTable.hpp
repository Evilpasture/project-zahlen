// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "AtomicBuffer.hpp"
#include "TransformBuffer.hpp"
// clang-format off
#include <Jolt/Jolt.h>
// clang-format on
#include <Jolt/Core/Array.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/MotionType.h>
#include <Zahlen/Physics/IDs.hpp>
#include <Threading/Mutex.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ZHLN::Physics {

struct SlotPredicate {
    bool isActive;
    bool isDestructible;
};

[[nodiscard]] constexpr auto GetSlotPredicate(SlotState state) noexcept -> SlotPredicate {
    switch (state) {
        case SlotState::Alive:
        case SlotState::Character:
            return {.isActive = true, .isDestructible = true};
        case SlotState::PendingCreateRigid:
        case SlotState::PendingCreateChar:
            return {.isActive = false, .isDestructible = true};
        case SlotState::Empty:
        case SlotState::PendingDestroy:
            break;
    }
    return {.isActive = false, .isDestructible = false};
}

// Fixed-capacity generational slot map bounded strictly by `cfg.maxBodies`. Because no
// buffer ever reallocates after `Init()`, every view it hands out stays valid for the life
// of the table, which is what the lock-free query filters and the worker-thread ID checks
// rely on.
//
// The public API is made of *transitions*, not field accessors. A body enters the table
// through `ReserveRigid`/`ReserveCharacter`, becomes visible through `PublishRigid`/
// `PublishCharacter` (which claim the dense index, bind both directions of the dense map,
// fill the dense entry, record the Jolt index and run the pending -> live CAS in one go),
// and leaves through `Retire`. There is no way to move `slotToDense` without
// `denseToSlot`, no way to raise the live count without filling the entry it counts, and
// no way to desynchronise the free list from the slot states, because none of those is a
// separate call.
//
// Two things are given out flat on purpose: `Mapping()` for the SIMD sync pass, which
// walks the tables directly and cannot afford a call per body, and `RestoreTables`, which
// is the only writer that rewrites the table wholesale.
class alignas(64) BodyTable {
  public:
    /// Returned by the lookups whose answer can be "no such slot".
    static constexpr uint32_t kNoDense = 0xFFFFFFFFu;

    struct SpawnPose {
        JPH::RVec3 position;
        JPH::Quat  rotation;
    };

    /// The flat tables the lock-free sync pass reads. Valid until `Shutdown()`; the
    /// pointers never move, the contents are the sync pass's business.
    struct MappingView {
        const void**                 bodyPtrs;
        const std::atomic<uint32_t>* generations;
        const uint32_t*              slotToDense;
        size_t                       slotCapacity;
    };

    void Init(uint32_t maxBodies);
    void Shutdown() noexcept;

    [[nodiscard]] auto SlotCapacity() const noexcept -> size_t {
        return _slotCapacity;
    }

    // --- reservation ---------------------------------------------------------
    /// Takes the next free slot in `PendingCreateRigid` and records the pose it will
    /// appear at. `isSensor` is stored now because the contact filters may run before the
    /// publish command is executed.
    [[nodiscard]] auto ReserveRigid(JPH::EMotionType motion, JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot, bool isSensor) -> BodyID;
    [[nodiscard]] auto ReserveCharacter(JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot) -> BodyID;

    // --- publication ---------------------------------------------------------
    /// Publishes a reserved rigid slot as a live body: dense index, both directions of the
    /// dense map, the whole dense entry, the slot's Jolt ID and material, the Jolt index
    /// table, and the `PendingCreateRigid -> Alive` CAS. Returns the dense index the
    /// caller needs for the initial transform write, or `kNoDense` if a concurrent destroy
    /// claimed the slot first.
    [[nodiscard]] auto PublishRigid(BodyID handle, JPH::BodyID joltId, uint32_t materialID, uint32_t category, uint32_t mask, bool isSensor) noexcept
        -> uint32_t;

    /// The same for a character: dense entry with no Jolt body and no material, and the
    /// `PendingCreateChar -> Character` CAS.
    [[nodiscard]] auto PublishCharacter(BodyID handle, uint32_t category, uint32_t mask) noexcept -> uint32_t;

    /// The world-idle fast path: the Jolt body already exists when the create command is
    /// published, so its index entry is recorded here and `PublishRigid` owns the rest.
    void RecordPrecreatedRigid(BodyID handle, JPH::BodyID joltId, uint32_t materialID) noexcept;

    // --- destruction ---------------------------------------------------------
    /// `PendingDestroy` only if the slot is currently destructible.
    [[nodiscard]] auto MarkPendingDestroy(BodyID handle) noexcept -> bool;

    /// The Jolt body behind a slot, or an invalid ID for a character (and for a stale
    /// handle).
    [[nodiscard]] auto JoltBodyOf(BodyID handle) const noexcept -> JPH::BodyID;

    /// Drops the Jolt index entry for a body that is about to be destroyed, so concurrent
    /// readers stop resolving it before Jolt frees the index.
    void ForgetJoltBody(JPH::BodyID joltId) noexcept;

    /// Releases the dense entry (swap-erase, including the moved slot's back-reference),
    /// bumps the generation, empties the slot and pushes it onto the free list.
    void RemoveDenseAndReleaseSlot(BodyID handle, TransformFrame& backFrame) noexcept;

    // --- questions -----------------------------------------------------------
    /// In range, and the slot's generation still names this handle. Every caller used to
    /// spell this test out; it is one question, so it is one method.
    [[nodiscard]] auto HoldsSlot(BodyID handle) const noexcept -> bool {
        return handle.IsValid() && handle.index < _slotCapacity &&
               _generations[handle.index].load(std::memory_order::acquire) == handle.generation;
    }

    [[nodiscard]] auto IsSlotActive(BodyID handle) const noexcept -> bool {
        return HoldsSlot(handle) && GetSlotPredicate(State(handle)).isActive;
    }

    /// The four slot readers below assume `HoldsSlot(handle)`; they index the slot
    /// arrays directly rather than re-testing the handle they were just handed.
    [[nodiscard]] auto State(BodyID handle) const noexcept -> SlotState {
        return _slotStates[handle.index].load(std::memory_order::acquire);
    }

    [[nodiscard]] auto MotionType(BodyID handle) const noexcept -> JPH::EMotionType {
        return _slotMotionTypes[handle.index].load(std::memory_order::acquire);
    }

    [[nodiscard]] auto IsSensor(BodyID handle) const noexcept -> bool {
        return HoldsSlot(handle) && _slotIsSensor[handle.index].load(std::memory_order::acquire) != 0u;
    }

    [[nodiscard]] auto MaterialOf(BodyID handle) const noexcept -> uint32_t {
        return _slotMaterialIDs[handle.index].load(std::memory_order::relaxed);
    }

    [[nodiscard]] auto SpawnPoseOf(BodyID handle) const noexcept -> SpawnPose {
        return {.position = _spawnPositions[handle.index], .rotation = _spawnRotations[handle.index]};
    }

    /// Dense index of a live slot, or `kNoDense`.
    [[nodiscard]] auto DenseOf(BodyID handle) const noexcept -> uint32_t {
        return HoldsSlot(handle) ? _slotToDense[handle.index] : kNoDense;
    }

    [[nodiscard]] auto JoltBodyOfDense(uint32_t dense) const noexcept -> JPH::BodyID {
        return _bodyIDs[dense];
    }

    /// Jolt body index -> the packed `BodyID` that owns it, validated against the slot
    /// generation, or an invalid handle.
    [[nodiscard]] auto ResolveBody(JPH::BodyID joltId) const noexcept -> BodyID {
        const uint32_t joltIndex = joltId.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
        if (joltIndex >= _joltIndexToBodyID.size()) {
            return {};
        }
        const uint64_t raw = _joltIndexToBodyID[joltIndex].load(std::memory_order::acquire);
        if (raw == 0u) {
            return {};
        }
        const BodyID handle = BodyID::Unpack(raw);
        return HoldsSlot(handle) ? handle : BodyID {};
    }

    /// The collision filter between two dense entries. `true` when either side has no
    /// entry, which is the answer the contact validator gave before it had one.
    [[nodiscard]] auto PairsCollide(uint32_t denseA, uint32_t denseB) const noexcept -> bool {
        if (denseA == kNoDense || denseB == kNoDense) {
            return true;
        }
        return (_categories[denseA] & _masks[denseB]) != 0u && (_categories[denseB] & _masks[denseA]) != 0u;
    }

    /// Replaces the pair of dense filter words, but only for a slot that is still the
    /// handle's and still active.
    void SetFilter(BodyID handle, uint32_t category, uint32_t mask) noexcept {
        if (!IsSlotActive(handle)) {
            return;
        }
        const uint32_t dense = _slotToDense[handle.index];
        _categories[dense]   = category;
        _masks[dense]        = mask;
    }

    // --- bulk ----------------------------------------------------------------
    [[nodiscard]] auto Mapping() noexcept -> MappingView {
        return {
            .bodyPtrs     = _joltBodyPtrs.data(),
            .generations  = _generations.data(),
            .slotToDense  = _slotToDense.data(),
            .slotCapacity = _slotCapacity
        };
    }

    /// Copies the slot metadata the transform frames carry alongside the poses.
    void CopyMetadataTo(TransformFrame& back) const noexcept;

    /// Rebuilds generations, both dense maps, slot states, the free list and the live
    /// count from the save stream; returns the cursor past the restored tables. Takes
    /// `_allocMutex` for the rewrite itself: the caller is `World::LoadState`, which is
    /// gated on `!isStepping` and runs only against a quiesced world, so no reservation can
    /// race the rebuild from outside the lock.
    auto RestoreTables(const uint8_t* cursor, size_t slotCount, size_t liveCount) noexcept -> const uint8_t*;

  private:
    /// Shared body of the two reservation entry points; the caller names the state it is
    /// reserving for, which is the only thing that differs.
    [[nodiscard]] auto Reserve(SlotState pendingState, JPH::EMotionType motion, JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot, bool isSensor)
        -> BodyID;

    [[nodiscard]] auto ClaimDense() noexcept -> uint32_t {
        return static_cast<uint32_t>(_count.fetch_add(1u, std::memory_order::acq_rel));
    }

    void ReleaseDense() noexcept {
        _count.fetch_sub(1u, std::memory_order::release);
    }

    /// Fills one whole dense entry; it is never filled field by field.
    void SetDenseEntry(uint32_t dense, JPH::BodyID joltId, uint32_t materialID, uint64_t userData, uint32_t category, uint32_t mask) noexcept {
        _bodyIDs[dense]     = joltId;
        _materialIDs[dense] = materialID;
        _userData[dense]    = userData;
        _categories[dense]  = category;
        _masks[dense]       = mask;
    }

    void BindDense(uint32_t slot, uint32_t dense) noexcept {
        _slotToDense[slot]  = dense;
        _denseToSlot[dense] = slot;
    }

    void RebindMovedDense(uint32_t dense, uint32_t moverSlot) noexcept {
        _slotToDense[moverSlot] = dense;
        _denseToSlot[dense]     = moverSlot;
    }

    void StoreJoltBodyID(uint32_t joltIndex, uint64_t packed) noexcept {
        _joltIndexToBodyID[joltIndex].store(packed, std::memory_order::release);
    }

    /// Returns `false` when a concurrent destroy claimed the slot first; the publish path
    /// ignores that answer on purpose, because the destroy path already owns the slot.
    auto MarkSlotState(uint32_t slot, SlotState expected, SlotState desired) noexcept -> bool {
        return _slotStates[slot].compare_exchange_strong(expected, desired, std::memory_order::acq_rel, std::memory_order::acquire);
    }

    mutable ZHLN::Mutex _allocMutex {};
    std::atomic<size_t> _count {0};
    std::atomic<size_t> _freeCount {0};
    size_t              _slotCapacity = 0;

    AtomicBuffer<uint32_t>         _generations;
    AtomicBuffer<SlotState>        _slotStates;
    AtomicBuffer<JPH::EMotionType> _slotMotionTypes;
    AtomicBuffer<uint32_t>         _slotBodyIDs;
    AtomicBuffer<uint32_t>         _slotMaterialIDs;
    AtomicBuffer<uint8_t>          _slotIsSensor;
    AtomicBuffer<uint64_t>         _joltIndexToBodyID;
    JPH::Array<const void*>        _joltBodyPtrs;

    JPH::Array<uint32_t>    _slotToDense;
    JPH::Array<uint32_t>    _denseToSlot;
    JPH::Array<uint32_t>    _freeSlots;
    JPH::Array<JPH::BodyID> _bodyIDs;
    JPH::Array<uint32_t>    _materialIDs;
    JPH::Array<uint64_t>    _userData;
    JPH::Array<uint32_t>    _categories;
    JPH::Array<uint32_t>    _masks;
    JPH::Array<JPH::RVec3>  _spawnPositions;
    JPH::Array<JPH::Quat>   _spawnRotations;
};

// Standard layout forbids mixing access specifiers among the data members; it does not
// require them to be public. Every member above is private, so the guarantee the
// lock-free readers were written against still holds.
static_assert(std::is_standard_layout_v<BodyTable>);

} // namespace ZHLN::Physics
