// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ICapabilityHost.hpp
//
// The capability lookup, in one place. Two objects in the engine host a whole
// engine's worth of subsystems -- IEngine and ILogicWorld -- and a plugin is
// handed whichever one it was loaded into. Both derive from this interface, so
// plugin code written against ICapabilityHost works against either host and does
// not have to know which one it got.
//
// Borrowing is not querying. Query<T>() is how a caller takes its own reference
// to an object it intends to keep, and every successful query costs an AddRef
// and a matching Release. Borrowing is how a caller reaches a subsystem the host
// already owns and will outlive: nothing is added, nothing is released, and the
// pointer is good for exactly as long as the host is.

#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

#include <concepts>

namespace ZHLN {

// A host that owns capabilities the caller did not create.
struct ICapabilityHost : COM::IObject {
    // Returns a borrowed, non-owning pointer to the interface `id`, or nullptr
    // when this host does not provide it.
    //
    // The interface ID is the whole check: it carries both the canonical
    // interface name and InterfaceSignatureHash<Iface>(), so a host built
    // against a different declaration of the same interface does not answer
    // with a pointer the caller cannot use. A caller that needs an owning
    // reference instead -- one that outlives the host, or one it will hand to
    // another thread -- uses Query<T>() or Ref<T>::As() on the host.
    //
    // Must not be Released. Must not be retained past the host's own lifetime.
    [[nodiscard]] virtual void* Borrow(COM::InterfaceID id) const noexcept = 0;

    // The typed spelling of the virtual above. Constrained so that borrowing
    // something which is not a COM interface is a compile error at the call
    // site rather than a nullptr at runtime, and so the caller needs the
    // interface's own header included -- a forward declaration is enough to
    // name Iface, but not to hash its virtual table into InterfaceIdOf.
    template <COM::Interface Iface>
    [[nodiscard]] auto Borrow() const noexcept -> Iface* {
        static_assert(
            requires { sizeof(Iface); },
            "Include the COM header of the interface before borrowing it: its InterfaceID hashes the full virtual table.");
        return static_cast<Iface*>(Borrow(COM::InterfaceIdOf<Iface>()));
    }

  protected:
    ~ICapabilityHost() = default;
};

static_assert(COM::AuditInterfaceABI<ICapabilityHost>(), "ICapabilityHost violates the COM ABI rules.");

} // namespace ZHLN
