// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// An owning reference, not a pointer alias: the count and the delete live in the
// binary that created the object, so a Ref is only valid against a COM object
// whose vtable is still alive.

#include <Zahlen/Core/COM/IObject.hpp>

#include <utility>

namespace ZHLN::COM {

template <typename T>
class Ref {
public:
    constexpr Ref() noexcept = default;

    explicit Ref(T* pointer) noexcept: m_ptr(pointer) {
        if (m_ptr != nullptr) m_ptr->AddRef();
    }

    ~Ref() noexcept {
        if (m_ptr != nullptr) m_ptr->Release();
    }

    Ref(const Ref& other) noexcept: m_ptr(other.m_ptr) {
        if (m_ptr != nullptr) m_ptr->AddRef();
    }

    Ref(Ref&& other) noexcept: m_ptr(std::exchange(other.m_ptr, nullptr)) {
    }

    // Acquire before release, always. Two Refs can name the same object, and
    // `this != &other` does not catch that: releasing first can run the
    // destructor and leave AddRef to touch freed memory. Releasing last also
    // means a destructor that reaches back into this Ref sees a finished
    // object rather than a half-assigned one.
    Ref& operator=(const Ref& other) noexcept {
        if (other.m_ptr != nullptr) other.m_ptr->AddRef();
        T* previous = m_ptr;
        m_ptr       = other.m_ptr;
        if (previous != nullptr) previous->Release();
        return *this;
    }

    // A move consumes other's reference instead of adding one, so the
    // pointer is taken first and the old one released once this Ref is
    // already consistent. Self-move leaves the object empty but valid.
    Ref& operator=(Ref&& other) noexcept {
        if (this == &other) return *this;
        T* adopted  = std::exchange(other.m_ptr, nullptr);
        T* previous = m_ptr;
        m_ptr       = adopted;
        if (previous != nullptr) previous->Release();
        return *this;
    }

    // Interface cast (any_cast-style name; Query<T> carries the result):
    // empty Ref when the object does not expose Target.
    template <typename Target>
    [[nodiscard]] auto cast() const noexcept -> Ref<Target> {
        if (m_ptr == nullptr) return {};
        return Ref<Target>::Adopt(m_ptr->template Query<Target>());
    }

    [[nodiscard]] static Ref Adopt(T* raw) noexcept {
        Ref adopted;
        adopted.m_ptr = raw;
        return adopted;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return m_ptr != nullptr;
    }

    [[nodiscard]] T* operator->() const noexcept {
        return m_ptr;
    }

    [[nodiscard]] T& operator*() const noexcept {
        return *m_ptr;
    }

    [[nodiscard]] T* Get() const noexcept {
        return m_ptr;
    }

private:
    T* m_ptr = nullptr;
};

// Verify a pointer that arrived from another DSO, then adopt it.
//
// The static type of a returned interface pointer is a claim, not a fact: the
// caller and the library were compiled separately, so only the library can say
// what it actually returned. Slots 0..2 of IObject (AddRef, Release,
// QueryInterface) are frozen on every COM object, so asking the producer whether
// it really implements T is safe even when the answer is no, and the producer's
// own QueryInterface compares InterfaceIdOf<T>() before slot 3+ is reached.
// This rejects any COM object that is not exactly T -- including a view whose
// element layout drifted -- but it cannot make a non-COM pointer safe: a pointer
// whose vtable is not an IObject vtable has no valid slot 2 to call.
//
// The factory's reference is released whether or not the query matched; the
// reference a successful QueryInterface added is the one adopted.
template <typename T>
[[nodiscard]] auto VerifyAndAdopt(T* raw) noexcept -> Ref<T> {
    if (raw == nullptr) return {};
    T* verified = raw->template Query<T>();
    raw->Release();
    return Ref<T>::Adopt(verified);
}

// Verify a borrowed pointer that arrived from another DSO, and take a fresh
// reference to it.
//
// The sibling of VerifyAndAdopt, for the other ownership convention. There the
// callee hands over a reference it owns; here the caller keeps its own
// reference and only lends the pointer, so releasing it would drop a reference
// this code never took. The producer's QueryInterface both confirms the
// pointer really is a T and adds the reference that is adopted, and the pointer
// the caller passed is left exactly as it was.
template <typename T>
[[nodiscard]] auto VerifyAndRetain(T* borrowed) noexcept -> Ref<T> {
    if (borrowed == nullptr) return {};
    return Ref<T>::Adopt(borrowed->template Query<T>());
}

} // namespace ZHLN::COM
