// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "World.hpp"
#include <Core/EngineLog.hpp>
#include <Threading/Mutex.hpp>
#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

namespace ZHLN::Physics {

namespace {

template <typename T>
[[nodiscard]] auto AllocateAligned(size_t elementCount, size_t alignment) -> T* {
    return static_cast<T*>(::operator new[](elementCount * sizeof(T), std::align_val_t {alignment}));
}

template <typename T>
void DeallocateAligned(T* ptr, size_t alignment) noexcept {
    if (ptr != nullptr) {
        ::operator delete[](ptr, std::align_val_t {alignment});
    }
}

void AllocateTransformFrame(TransformFrame& frame, size_t cap) {
    frame.count             = 0;
    frame.positions         = AllocateAligned<JPH::Real>(cap * 4, sizeof(JPH::Real) * 4);
    frame.prevPositions     = AllocateAligned<JPH::Real>(cap * 4, sizeof(JPH::Real) * 4);
    frame.rotations         = AllocateAligned<float>(cap * 4, sizeof(float) * 4);
    frame.prevRotations     = AllocateAligned<float>(cap * 4, sizeof(float) * 4);
    frame.linearVelocities  = AllocateAligned<float>(cap * 4, sizeof(float) * 4);
    frame.angularVelocities = AllocateAligned<float>(cap * 4, sizeof(float) * 4);
    frame.characterFlags    = AllocateAligned<uint8_t>(cap, CACHE_LINE);
    frame.slotToDense       = AllocateAligned<uint32_t>(cap, CACHE_LINE);
    frame.denseToSlot       = AllocateAligned<uint32_t>(cap, CACHE_LINE);
    frame.slotGenerations   = AllocateAligned<uint32_t>(cap, CACHE_LINE);
    frame.slotStates        = AllocateAligned<SlotState>(cap, CACHE_LINE);

    std::memset(frame.positions, 0, cap * 4 * sizeof(JPH::Real));
    std::memset(frame.prevPositions, 0, cap * 4 * sizeof(JPH::Real));
    std::memset(frame.rotations, 0, cap * 4 * sizeof(float));
    std::memset(frame.prevRotations, 0, cap * 4 * sizeof(float));
    std::memset(frame.linearVelocities, 0, cap * 4 * sizeof(float));
    std::memset(frame.angularVelocities, 0, cap * 4 * sizeof(float));
    std::memset(frame.characterFlags, 0, cap * sizeof(uint8_t));
    std::memset(frame.slotToDense, 0, cap * sizeof(uint32_t));
    std::memset(frame.denseToSlot, 0, cap * sizeof(uint32_t));
    std::memset(frame.slotGenerations, 0, cap * sizeof(uint32_t));
    std::fill_n(frame.slotStates, cap, SlotState::Empty);
}

void DeallocateTransformFrame(TransformFrame& frame) noexcept {
    frame.count = 0;
    DeallocateAligned(std::exchange(frame.positions, nullptr), sizeof(JPH::Real) * 4);
    DeallocateAligned(std::exchange(frame.prevPositions, nullptr), sizeof(JPH::Real) * 4);
    DeallocateAligned(std::exchange(frame.rotations, nullptr), sizeof(float) * 4);
    DeallocateAligned(std::exchange(frame.prevRotations, nullptr), sizeof(float) * 4);
    DeallocateAligned(std::exchange(frame.linearVelocities, nullptr), sizeof(float) * 4);
    DeallocateAligned(std::exchange(frame.angularVelocities, nullptr), sizeof(float) * 4);
    DeallocateAligned(std::exchange(frame.characterFlags, nullptr), CACHE_LINE);
    DeallocateAligned(std::exchange(frame.slotToDense, nullptr), CACHE_LINE);
    DeallocateAligned(std::exchange(frame.denseToSlot, nullptr), CACHE_LINE);
    DeallocateAligned(std::exchange(frame.slotGenerations, nullptr), CACHE_LINE);
    DeallocateAligned(std::exchange(frame.slotStates, nullptr), CACHE_LINE);
}

} // namespace

// ============================================================================
// TransformFrame & TransformBuffer
// ============================================================================

void TransformFrame::WriteInitialPose(uint32_t dense, JPH::RVec3Arg pos, JPH::QuatArg rot, uint8_t charFlags) noexcept {
    const size_t base = static_cast<size_t>(dense) * 4;

    positions[base + 0] = pos.GetX();
    positions[base + 1] = pos.GetY();
    positions[base + 2] = pos.GetZ();
    positions[base + 3] = static_cast<JPH::Real>(0);

    prevPositions[base + 0] = pos.GetX();
    prevPositions[base + 1] = pos.GetY();
    prevPositions[base + 2] = pos.GetZ();
    prevPositions[base + 3] = static_cast<JPH::Real>(0);

    rotations[base + 0] = rot.GetX();
    rotations[base + 1] = rot.GetY();
    rotations[base + 2] = rot.GetZ();
    rotations[base + 3] = rot.GetW();

    prevRotations[base + 0] = rot.GetX();
    prevRotations[base + 1] = rot.GetY();
    prevRotations[base + 2] = rot.GetZ();
    prevRotations[base + 3] = rot.GetW();

    linearVelocities[base + 0] = 0.0f;
    linearVelocities[base + 1] = 0.0f;
    linearVelocities[base + 2] = 0.0f;
    linearVelocities[base + 3] = 0.0f;

    angularVelocities[base + 0] = 0.0f;
    angularVelocities[base + 1] = 0.0f;
    angularVelocities[base + 2] = 0.0f;
    angularVelocities[base + 3] = 0.0f;

    characterFlags[dense] = charFlags;
}

void TransformFrame::WriteTeleportPose(uint32_t dense, JPH::RVec3Arg pos, JPH::QuatArg rot) noexcept {
    const size_t base = static_cast<size_t>(dense) * 4;

    positions[base + 0]     = pos.GetX();
    positions[base + 1]     = pos.GetY();
    positions[base + 2]     = pos.GetZ();
    positions[base + 3]     = static_cast<JPH::Real>(0);
    prevPositions[base + 0] = pos.GetX();
    prevPositions[base + 1] = pos.GetY();
    prevPositions[base + 2] = pos.GetZ();
    prevPositions[base + 3] = static_cast<JPH::Real>(0);

    rotations[base + 0]     = rot.GetX();
    rotations[base + 1]     = rot.GetY();
    rotations[base + 2]     = rot.GetZ();
    rotations[base + 3]     = rot.GetW();
    prevRotations[base + 0] = rot.GetX();
    prevRotations[base + 1] = rot.GetY();
    prevRotations[base + 2] = rot.GetZ();
    prevRotations[base + 3] = rot.GetW();
}

void TransformFrame::WriteTeleportPosition(uint32_t dense, JPH::RVec3Arg pos) noexcept {
    const size_t base       = static_cast<size_t>(dense) * 4;
    positions[base + 0]     = pos.GetX();
    positions[base + 1]     = pos.GetY();
    positions[base + 2]     = pos.GetZ();
    positions[base + 3]     = static_cast<JPH::Real>(0);
    prevPositions[base + 0] = pos.GetX();
    prevPositions[base + 1] = pos.GetY();
    prevPositions[base + 2] = pos.GetZ();
    prevPositions[base + 3] = static_cast<JPH::Real>(0);
}

void TransformFrame::SwapEraseDense(uint32_t dstDense, uint32_t srcDense) noexcept {
    if (dstDense == srcDense) {
        return;
    }
    const size_t dst = static_cast<size_t>(dstDense) * 4;
    const size_t src = static_cast<size_t>(srcDense) * 4;
    for (size_t i = 0; i < 4; ++i) {
        positions[dst + i]         = positions[src + i];
        prevPositions[dst + i]     = prevPositions[src + i];
        rotations[dst + i]         = rotations[src + i];
        prevRotations[dst + i]     = prevRotations[src + i];
        linearVelocities[dst + i]  = linearVelocities[src + i];
        angularVelocities[dst + i] = angularVelocities[src + i];
    }
    characterFlags[dstDense] = characterFlags[srcDense];
}

void TransformBuffer::Init(uint32_t maxBodies) {
    capacity = maxBodies;
    frontIndex.store(0, std::memory_order::relaxed);
    AllocateTransformFrame(frames[0], capacity);
    AllocateTransformFrame(frames[1], capacity);
}

void TransformBuffer::Shutdown() noexcept {
    DeallocateTransformFrame(frames[0]);
    DeallocateTransformFrame(frames[1]);
    capacity = 0;
    frontIndex.store(0, std::memory_order::relaxed);
}

void TransformBuffer::BeginWriteFromFront() noexcept {
    const uint32_t        fIdx  = frontIndex.load(std::memory_order::acquire);
    const TransformFrame& front = frames[fIdx];
    TransformFrame&       back  = frames[1u - fIdx];

    const size_t liveCount = front.count;
    back.count             = liveCount;
    if (liveCount == 0) {
        return;
    }

    const size_t posBytes = liveCount * 4 * sizeof(JPH::Real);
    const size_t auxBytes = liveCount * 4 * sizeof(float);

    std::memcpy(back.positions, front.positions, posBytes);
    std::memcpy(back.prevPositions, front.positions, posBytes);
    std::memcpy(back.rotations, front.rotations, auxBytes);
    std::memcpy(back.prevRotations, front.rotations, auxBytes);
    std::memcpy(back.linearVelocities, front.linearVelocities, auxBytes);
    std::memcpy(back.angularVelocities, front.angularVelocities, auxBytes);
    std::memcpy(back.characterFlags, front.characterFlags, liveCount * sizeof(uint8_t));
}

void TransformBuffer::PublishTableMetadataToBack(const BodyTable& table) noexcept {
    table.CopyMetadataTo(GetWriteBuffer());
}

// ============================================================================
// BodyTable (Fixed-Capacity — Never Reallocates)
// ============================================================================

void BodyTable::Init(uint32_t maxBodies) {
    _slotCapacity = maxBodies;

    _generations.resize(_slotCapacity);
    _slotStates.resize(_slotCapacity);
    _slotMotionTypes.resize(_slotCapacity);
    _slotBodyIDs.resize(_slotCapacity);
    _slotMaterialIDs.resize(_slotCapacity);
    _slotIsSensor.resize(_slotCapacity);

    _joltIndexToBodyID.resize(_slotCapacity + 1);
    _joltBodyPtrs.resize(_slotCapacity + 1, nullptr);

    _slotToDense.resize(_slotCapacity, 0u);
    _denseToSlot.resize(_slotCapacity, 0u);
    _freeSlots.resize(_slotCapacity, 0u);

    _bodyIDs.resize(_slotCapacity);
    _materialIDs.resize(_slotCapacity, 0u);
    _userData.resize(_slotCapacity, 0u);
    _categories.resize(_slotCapacity, 0xFFFFFFFFu);
    _masks.resize(_slotCapacity, 0xFFFFFFFFu);
    _spawnPositions.resize(_slotCapacity, JPH::RVec3::sZero());
    _spawnRotations.resize(_slotCapacity, JPH::Quat::sIdentity());

    for (size_t i = 0; i < _joltIndexToBodyID.size(); ++i) {
        _joltIndexToBodyID[i].store(0u, std::memory_order::relaxed);
        _joltBodyPtrs[i] = nullptr;
    }

    for (uint32_t i = 0; i < maxBodies; ++i) {
        _generations[i].store(1u, std::memory_order::relaxed);
        _slotStates[i].store(SlotState::Empty, std::memory_order::relaxed);
        _slotMotionTypes[i].store(JPH::EMotionType::Static, std::memory_order::relaxed);
        _slotBodyIDs[i].store(JPH::BodyID::cInvalidBodyID, std::memory_order::relaxed);
        _slotMaterialIDs[i].store(0u, std::memory_order::relaxed);
        _slotIsSensor[i].store(0u, std::memory_order::relaxed);
        _freeSlots[i] = (maxBodies - 1u) - i;
    }

    _count.store(0u, std::memory_order::relaxed);
    _freeCount.store(_slotCapacity, std::memory_order::relaxed);
}

void BodyTable::Shutdown() noexcept {
    _generations.clear();
    _slotStates.clear();
    _slotMotionTypes.clear();
    _slotBodyIDs.clear();
    _slotMaterialIDs.clear();
    _slotIsSensor.clear();
    _joltIndexToBodyID.clear();
    _joltBodyPtrs.clear();
    _slotToDense.clear();
    _denseToSlot.clear();
    _freeSlots.clear();
    _bodyIDs.clear();
    _materialIDs.clear();
    _userData.clear();
    _categories.clear();
    _masks.clear();
    _spawnPositions.clear();
    _spawnRotations.clear();
    _count.store(0u, std::memory_order::relaxed);
    _freeCount.store(0u, std::memory_order::relaxed);
    _slotCapacity = 0;
}

auto BodyTable::Reserve(SlotState pendingState, JPH::EMotionType motion, JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot, bool isSensor) -> BodyID {
    ZHLN::MutexGuard guard(_allocMutex);
    size_t           available = _freeCount.load(std::memory_order::relaxed);
    if (available == 0) {
        ZHLN::Panic("BodyTable: Exhausted fixed body capacity ({})! Increase PhysicsConfig::maxBodies.", _slotCapacity);
    }

    const uint32_t slot = _freeSlots[--available];
    _freeCount.store(available, std::memory_order::release);

    const uint32_t gen    = _generations[slot].load(std::memory_order::acquire);
    _spawnPositions[slot] = spawnPos;
    _spawnRotations[slot] = spawnRot;
    _slotMotionTypes[slot].store(motion, std::memory_order::relaxed);
    _slotBodyIDs[slot].store(JPH::BodyID::cInvalidBodyID, std::memory_order::relaxed);
    _slotMaterialIDs[slot].store(0u, std::memory_order::relaxed);
    _slotIsSensor[slot].store(isSensor ? 1u : 0u, std::memory_order::release);
    _slotStates[slot].store(pendingState, std::memory_order::release);

    return BodyID {.index = slot, .generation = gen};
}

auto BodyTable::ReserveRigid(JPH::EMotionType motion, JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot, bool isSensor) -> BodyID {
    return Reserve(SlotState::PendingCreateRigid, motion, spawnPos, spawnRot, isSensor);
}

auto BodyTable::ReserveCharacter(JPH::RVec3Arg spawnPos, JPH::QuatArg spawnRot) -> BodyID {
    return Reserve(SlotState::PendingCreateChar, JPH::EMotionType::Kinematic, spawnPos, spawnRot, false);
}

auto BodyTable::PublishRigid(
    BodyID handle, JPH::BodyID joltId, uint32_t materialID, uint32_t category, uint32_t mask, bool isSensor
) noexcept -> uint32_t {
    if (!HoldsSlot(handle)) {
        return kNoDense;
    }
    const uint32_t slot = handle.index;

    const uint32_t dense = ClaimDense();
    BindDense(slot, dense);
    SetDenseEntry(dense, joltId, materialID, handle.Pack(), category, mask);

    _slotBodyIDs[slot].store(joltId.GetIndexAndSequenceNumber(), std::memory_order::release);
    _slotMaterialIDs[slot].store(materialID, std::memory_order::relaxed);
    _slotIsSensor[slot].store(isSensor ? 1u : 0u, std::memory_order::release);

    const uint32_t joltIndex = joltId.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
    ZHLN::Assert(
        joltIndex < _joltIndexToBodyID.size(),
        "BodyTable::PublishRigid: Jolt body index ({}) exceeds the index map ({})!",
        joltIndex,
        _joltIndexToBodyID.size()
    );
    StoreJoltBodyID(joltIndex, handle.Pack());

    // Only transition PendingCreateRigid -> Alive if a concurrent DestroyBody did not
    // already mark this slot PendingDestroy.
    SlotState expected = SlotState::PendingCreateRigid;
    MarkSlotState(slot, expected, SlotState::Alive);

    return dense;
}

auto BodyTable::PublishCharacter(BodyID handle, uint32_t category, uint32_t mask) noexcept -> uint32_t {
    if (!HoldsSlot(handle)) {
        return kNoDense;
    }
    const uint32_t slot = handle.index;

    const uint32_t dense = ClaimDense();
    BindDense(slot, dense);
    SetDenseEntry(dense, JPH::BodyID(), 0u, handle.Pack(), category, mask);

    _slotBodyIDs[slot].store(JPH::BodyID::cInvalidBodyID, std::memory_order::release);
    _slotMaterialIDs[slot].store(0u, std::memory_order::relaxed);

    SlotState expected = SlotState::PendingCreateChar;
    MarkSlotState(slot, expected, SlotState::Character);

    return dense;
}

void BodyTable::RecordPrecreatedRigid(BodyID handle, JPH::BodyID joltId, uint32_t materialID) noexcept {
    if (!HoldsSlot(handle)) {
        return;
    }
    const uint32_t slot      = handle.index;
    const uint32_t joltIndex = joltId.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
    ZHLN::Assert(
        joltIndex < _joltIndexToBodyID.size(),
        "BodyTable::RecordPrecreatedRigid: Jolt body index ({}) exceeds the index map ({})!",
        joltIndex,
        _joltIndexToBodyID.size()
    );

    _slotBodyIDs[slot].store(joltId.GetIndexAndSequenceNumber(), std::memory_order::release);
    _slotMaterialIDs[slot].store(materialID, std::memory_order::relaxed);
    StoreJoltBodyID(joltIndex, handle.Pack());
}

auto BodyTable::MarkPendingDestroy(BodyID handle) noexcept -> bool {
    if (!HoldsSlot(handle)) {
        return false;
    }

    const uint32_t slot       = handle.index;
    SlotState      expected   = _slotStates[slot].load(std::memory_order::acquire);
    while (GetSlotPredicate(expected).isDestructible) {
        if (_slotStates[slot].compare_exchange_weak(
                expected,
                SlotState::PendingDestroy,
                std::memory_order::acq_rel,
                std::memory_order::acquire
            )) {
            return true;
        }
    }
    return false;
}

auto BodyTable::JoltBodyOf(BodyID handle) const noexcept -> JPH::BodyID {
    // A stale handle answers with an invalid ID rather than reading a recycled slot: the
    // destroy path uses this call to tell a rigid body from a character.
    if (!HoldsSlot(handle)) {
        return JPH::BodyID();
    }
    return JPH::BodyID(_slotBodyIDs[handle.index].load(std::memory_order::acquire));
}

void BodyTable::ForgetJoltBody(JPH::BodyID joltId) noexcept {
    const uint32_t joltIndex = joltId.GetIndexAndSequenceNumber() & JPH::BodyID::cMaxBodyIndex;
    ZHLN::Assert(
        joltIndex < _joltIndexToBodyID.size(),
        "BodyTable::ForgetJoltBody: Jolt body index ({}) exceeds the index map ({})!",
        joltIndex,
        _joltIndexToBodyID.size()
    );

    StoreJoltBodyID(joltIndex, 0u);
    _joltBodyPtrs[joltIndex] = nullptr;
}

void BodyTable::RemoveDenseAndReleaseSlot(BodyID handle, TransformFrame& backFrame) noexcept {
    const uint32_t slot      = handle.index;
    const uint32_t denseIdx  = _slotToDense[slot];
    const uint32_t lastDense = static_cast<uint32_t>(_count.load(std::memory_order::acquire)) - 1u;

    if (denseIdx != lastDense) {
        backFrame.SwapEraseDense(denseIdx, lastDense);

        _bodyIDs[denseIdx]     = _bodyIDs[lastDense];
        _userData[denseIdx]    = _userData[lastDense];
        _categories[denseIdx]  = _categories[lastDense];
        _masks[denseIdx]       = _masks[lastDense];
        _materialIDs[denseIdx] = _materialIDs[lastDense];

        RebindMovedDense(denseIdx, _denseToSlot[lastDense]);
    }

    _slotBodyIDs[slot].store(JPH::BodyID::cInvalidBodyID, std::memory_order::release);
    _slotIsSensor[slot].store(0u, std::memory_order::relaxed);
    _slotStates[slot].store(SlotState::Empty, std::memory_order::release);
    uint32_t nextGen = _generations[slot].load(std::memory_order::relaxed) + 1u;
    if (nextGen == 0u) nextGen = 1u;
    _generations[slot].store(nextGen, std::memory_order::release);
    ReleaseDense();

    ZHLN::MutexGuard guard(_allocMutex);
    const size_t     fIdx = _freeCount.load(std::memory_order::relaxed);
    _freeSlots[fIdx]      = slot;
    _freeCount.store(fIdx + 1u, std::memory_order::release);
}

void BodyTable::CopyMetadataTo(TransformFrame& back) const noexcept {
    back.count = _count.load(std::memory_order::acquire);
    if (_slotCapacity == 0) {
        return;
    }

    std::memcpy(back.slotToDense, _slotToDense.data(), _slotCapacity * sizeof(uint32_t));
    std::memcpy(back.denseToSlot, _denseToSlot.data(), _slotCapacity * sizeof(uint32_t));

    for (size_t i = 0; i < _slotCapacity; ++i) {
        back.slotGenerations[i] = _generations[i].load(std::memory_order::relaxed);
        back.slotStates[i]      = _slotStates[i].load(std::memory_order::relaxed);
    }
}

auto BodyTable::RestoreTables(const uint8_t* cursor, size_t slotCount, size_t liveCount) noexcept -> const uint8_t* {
    ZHLN::MutexGuard guard(_allocMutex);

    for (size_t i = 0; i < slotCount; ++i) {
        uint32_t generation = 0;
        std::memcpy(&generation, cursor, sizeof(uint32_t));
        _generations[i].store(generation, std::memory_order::relaxed);
        cursor += sizeof(uint32_t);
    }

    std::memcpy(_slotToDense.data(), cursor, slotCount * sizeof(uint32_t));
    cursor += slotCount * sizeof(uint32_t);
    std::memcpy(_denseToSlot.data(), cursor, slotCount * sizeof(uint32_t));
    cursor += slotCount * sizeof(uint32_t);

    for (size_t i = 0; i < slotCount; ++i) {
        const SlotState restored = (*cursor <= std::to_underlying(SlotState::PendingDestroy)) ? static_cast<SlotState>(*cursor) : SlotState::Empty;
        _slotStates[i].store(restored, std::memory_order::relaxed);
        cursor += 1;
    }

    size_t freeCount = 0;
    for (uint32_t i = 0; i < slotCount; ++i) {
        if (_slotStates[i].load(std::memory_order::relaxed) == SlotState::Empty) {
            _freeSlots[freeCount++] = i;
        }
    }
    _freeCount.store(freeCount, std::memory_order::release);
    _count.store(liveCount, std::memory_order::release);

    return cursor;
}

// ============================================================================
// World
// ============================================================================

void World::Init(uint32_t inMaxBodies, JPH::PhysicsSystem* inSystem, JPH::JobSystem* inJobSystem, JPH::TempAllocator* inTempAlloc) {
    ZHLN::Assert(inMaxBodies > 0 && inMaxBodies < 10000000, "PhysicsWorld::Init: inMaxBodies ({}) is out of bounds!", inMaxBodies);

    system        = inSystem;
    bodyInterface = &inSystem->GetBodyInterface();
    jobSystem     = inJobSystem;
    tempAllocator = inTempAlloc;
    maxJoltBodies = inMaxBodies;
    time          = 0.0;
    isStepping.store(false, std::memory_order::relaxed);

    bodyTable.Init(inMaxBodies);
    transforms.Init(inMaxBodies);
    transforms.PublishTableMetadataToBack(bodyTable);
    transforms.Swap();
    transforms.PublishTableMetadataToBack(bodyTable);

    mailbox.Init(256);

    contactCapacity = 4096;
    contactBuffer.resize(contactCapacity);
    contactCount.store(0u, std::memory_order::relaxed);

    materialCapacity = 16;
    materialCount    = 0;
    materials.resize(materialCapacity);

    constraintCapacity = inMaxBodies;
    constraints.resize(constraintCapacity, nullptr);
    constraintStates.resize(constraintCapacity, SlotState::Empty);
    constraintGenerations.resize(constraintCapacity);
    freeConstraintSlots.resize(constraintCapacity);

    for (uint32_t i = 0; i < constraintCapacity; ++i) {
        constraintGenerations[i].store(1u, std::memory_order::relaxed);
        freeConstraintSlots[i] = (inMaxBodies - 1u) - i;
    }
    freeConstraintCount = constraintCapacity;
}

void World::Shutdown() {
    mailbox.Shutdown();
    transforms.Shutdown();
    bodyTable.Shutdown();

    contactBuffer.clear();
    materials.clear();
    materialCount    = 0;
    materialCapacity = 0;

    // Constraints are reference counted, and Jolt's ConstraintManager stores
    // bare pointers: it never deletes them. PhysicsCommand::CreateConstraint
    // hands the system the one reference it owns (`AddRef` then `AddConstraint`),
    // so this is the only place that reference is ever released -- dropping the
    // vector alone leaks every constraint for the life of the process.
    if (system != nullptr) {
        for (JPH::Constraint* constraint: system->GetConstraints()) {
            system->RemoveConstraint(constraint);
            constraint->Release();
        }
    }

    constraints.clear();
    constraintStates.clear();
    constraintGenerations.clear();
    freeConstraintSlots.clear();
    constraintCapacity  = 0;
    freeConstraintCount = 0;
}

void World::RegisterMaterial(uint32_t id, float friction, float restitution) {
    ZHLN::MutexGuard guard(materialMutex);
    for (size_t i = 0; i < materialCount; ++i) {
        if (materials[i].id == id) {
            materials[i].friction    = friction;
            materials[i].restitution = restitution;
            return;
        }
    }
    if (materialCount >= materials.size()) {
        const size_t newCap = materials.empty() ? 16u : materials.size() * 2u;
        materials.resize(newCap);
        materialCapacity = newCap;
    }
    materials[materialCount++] = MaterialData {.id = id, .friction = friction, .restitution = restitution};
}

auto World::ResolveMaterial(uint32_t id) const -> MaterialData {
    constexpr MaterialData materialDefault {.id = 0u, .friction = 0.2f, .restitution = 0.0f};
    if (id == 0u) {
        return materialDefault;
    }
    ZHLN::MutexGuard guard(materialMutex);
    for (size_t i = 0; i < materialCount; ++i) {
        if (materials[i].id == id) {
            return materials[i];
        }
    }
    return materialDefault;
}

auto World::GetOrRegisterMaterial(float friction, float restitution) -> uint32_t {
    if (friction == 0.2f && restitution == 0.0f) {
        return 0u;
    }
    ZHLN::MutexGuard guard(materialMutex);
    for (size_t i = 0; i < materialCount; ++i) {
        if (materials[i].friction == friction && materials[i].restitution == restitution) {
            return materials[i].id;
        }
    }
    const uint32_t id = nextMaterialID++;
    if (materialCount >= materials.size()) {
        const size_t newCap = materials.empty() ? 16u : materials.size() * 2u;
        materials.resize(newCap);
        materialCapacity = newCap;
    }
    materials[materialCount++] = MaterialData {.id = id, .friction = friction, .restitution = restitution};
    return id;
}

auto World::AllocateConstraintID() -> ConstraintID {
    ZHLN::MutexGuard guard(constraintMutex);
    if (freeConstraintCount == 0) {
        ZHLN::Panic("PhysicsWorld: Exhausted fixed constraint capacity ({})!", constraintCapacity);
    }

    const uint32_t slot = freeConstraintSlots[--freeConstraintCount];
    const uint32_t gen  = constraintGenerations[slot].load(std::memory_order::relaxed);
    return ConstraintID {.index = slot, .generation = gen};
}

void World::RemoveConstraintSlot(uint32_t slot) noexcept {
    ZHLN::MutexGuard guard(constraintMutex);
    uint32_t         nextGen = constraintGenerations[slot].load(std::memory_order::relaxed) + 1u;
    if (nextGen == 0u) nextGen = 1u;
    constraintGenerations[slot].store(nextGen, std::memory_order::relaxed);
    constraintStates[slot]                     = SlotState::Empty;
    freeConstraintSlots[freeConstraintCount++] = slot;
}

auto World::SaveState() const -> JPH::Array<std::byte> {
    const TransformFrame& snap         = transforms.GetReadSnapshot();
    const size_t          currentCount = snap.count;
    const size_t          slotCap      = bodyTable.SlotCapacity();

    const size_t posSize     = currentCount * sizeof(JPH::Real) * 4;
    const size_t rotSize     = currentCount * sizeof(float) * 4;
    const size_t velSize     = currentCount * sizeof(float) * 4;
    const size_t mappingSize = slotCap * (sizeof(uint32_t) * 3 + sizeof(uint8_t));
    const size_t totalSize   = sizeof(WorldStateHeader) + posSize + rotSize + (velSize * 2) + mappingSize;

    JPH::Array<std::byte> buffer;
    buffer.resize(totalSize);
    auto* ptr = buffer.data();

    WorldStateHeader header;
    header.bodyCount    = static_cast<uint32_t>(currentCount);
    header.slotCapacity = static_cast<uint32_t>(slotCap);
    header.worldTime    = time;
    std::memcpy(ptr, &header, sizeof(WorldStateHeader));
    ptr += sizeof(WorldStateHeader);

    if (currentCount > 0) {
        std::memcpy(ptr, snap.positions, posSize);
        ptr += posSize;
        std::memcpy(ptr, snap.rotations, rotSize);
        ptr += rotSize;
        std::memcpy(ptr, snap.linearVelocities, velSize);
        ptr += velSize;
        std::memcpy(ptr, snap.angularVelocities, velSize);
        ptr += velSize;
    }

    if (slotCap > 0) {
        std::memcpy(ptr, snap.slotGenerations, slotCap * sizeof(uint32_t));
        ptr += (slotCap * sizeof(uint32_t));
        std::memcpy(ptr, snap.slotToDense, slotCap * sizeof(uint32_t));
        ptr += (slotCap * sizeof(uint32_t));
        std::memcpy(ptr, snap.denseToSlot, slotCap * sizeof(uint32_t));
        ptr += (slotCap * sizeof(uint32_t));
        std::memcpy(ptr, snap.slotStates, slotCap * sizeof(SlotState));
    }

    return buffer;
}

auto World::LoadState(const uint8_t* data, size_t size) -> bool {
    if (isStepping.load(std::memory_order::acquire) || size < sizeof(WorldStateHeader)) {
        return false;
    }
    const auto* header = reinterpret_cast<const WorldStateHeader*>(data);
    if (header->magic != WorldStateHeader::ZHLN || header->version != WorldStateHeader::Version) {
        return false;
    }

    const size_t slotCap    = bodyTable.SlotCapacity();
    const size_t savedCount = header->bodyCount;
    if (header->slotCapacity != slotCap) {
        return false;
    }
    const size_t expectedSize =
        sizeof(WorldStateHeader) + savedCount * (sizeof(JPH::Real) + sizeof(float) * 3) * 4 + slotCap * (sizeof(uint32_t) * 3 + sizeof(uint8_t));
    if (savedCount > slotCap || size < expectedSize) {
        return false;
    }

    ZHLN::MutexGuard abiGuard(shadowLock);

    const uint8_t* ptr     = data + sizeof(WorldStateHeader);
    const size_t   posSize = savedCount * sizeof(JPH::Real) * 4;
    const size_t   rotSize = savedCount * sizeof(float) * 4;
    const size_t   velSize = savedCount * sizeof(float) * 4;

    TransformFrame& back = transforms.GetWriteBuffer();
    back.count           = savedCount;
    if (savedCount > 0) {
        std::memcpy(back.positions, ptr, posSize);
        std::memcpy(back.prevPositions, ptr, posSize);
        ptr += posSize;
        std::memcpy(back.rotations, ptr, rotSize);
        std::memcpy(back.prevRotations, ptr, rotSize);
        ptr += rotSize;
        std::memcpy(back.linearVelocities, ptr, velSize);
        ptr += velSize;
        std::memcpy(back.angularVelocities, ptr, velSize);
        ptr += velSize;
    } else {
        ptr += posSize + rotSize + velSize * 2;
    }

    // Generations, both dense maps, the slot states, the free list and the live count are
    // one restore, under the table's own lock. The slot tables are the last thing in the
    // stream, so the cursor it returns has nothing left to read.
    // The publish/swap below runs after that lock is released, which is safe for the same
    // reason the restore is: `isStepping` was false on entry, so nothing else in the world
    // is reserving, publishing or reading the tables while this runs.
    bodyTable.RestoreTables(ptr, slotCap, savedCount);
    time = header->worldTime;

    transforms.PublishTableMetadataToBack(bodyTable);
    transforms.Swap();

    const TransformFrame& snap = transforms.GetReadSnapshot();
    for (size_t i = 0; i < savedCount; ++i) {
        const JPH::BodyID bid = bodyTable.JoltBodyOfDense(i);
        if (bid.IsInvalid()) {
            continue;
        }

        const JPH::RVec3 p(snap.positions[i * 4 + 0], snap.positions[i * 4 + 1], snap.positions[i * 4 + 2]);
        const JPH::Quat  q(snap.rotations[i * 4 + 0], snap.rotations[i * 4 + 1], snap.rotations[i * 4 + 2], snap.rotations[i * 4 + 3]);
        const JPH::Vec3  lv(snap.linearVelocities[i * 4 + 0], snap.linearVelocities[i * 4 + 1], snap.linearVelocities[i * 4 + 2]);
        const JPH::Vec3  av(snap.angularVelocities[i * 4 + 0], snap.angularVelocities[i * 4 + 1], snap.angularVelocities[i * 4 + 2]);

        bodyInterface->SetPositionAndRotation(bid, p, q, JPH::EActivation::Activate);
        bodyInterface->SetLinearVelocity(bid, lv);
        bodyInterface->SetAngularVelocity(bid, av);
    }

    return true;
}

} // namespace ZHLN::Physics
