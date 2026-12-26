// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IServiceRegistry.hpp
//
// Generic, thread-safe COM service registry owned by IEngine. Hosts register
// cross-cutting services (such as IAssetFileProvider and IAssetImporters)
// before starting layers, and dynamically loaded plugins register or query
// sibling plugin capabilities across DSO boundaries without touching the
// engine's header set or core binary.
//
// Lookup validates the interface identity, and nothing else has to be declared
// anywhere for that to work:
//   * id.high -- the canonical interface name,
//   * id.low  -- InterfaceSignatureHash<Iface>(), checked by QueryInterface()
//                inside the provider's own DSO, with the registry lock released,
//                so a provider built against a different declaration of the same
//                interface does not answer.
//
// A service is stored only after its own QueryInterface has confirmed it really
// implements the interface being registered, so a drifted view interface is
// rejected at registration rather than handed out at lookup.
//
// Lifetime invariant: every shared library that allocated a registered service
// must stay mapped until its token is unregistered or ClearServices() completes.

#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/EnumFlags.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>

#include <cstdint>
#include <type_traits>

namespace ZHLN {

enum class ServiceRegistryError : uint8_t {
    NullArgument         ZHLN_ANNOTATION(ZHLN::Description<"Service pointer passed to the registry is null."> {})                                = 1,
    UnsupportedInterface ZHLN_ANNOTATION(ZHLN::Description<"Service object failed QueryInterface verification for the requested InterfaceID."> {})       = 2,
    AlreadyRegistered    ZHLN_ANNOTATION(ZHLN::Description<"An active binding already exists for this interface without ReplaceExisting set."> {}) = 3,
    AllocationFailed     ZHLN_ANNOTATION(ZHLN::Description<"Registry entry allocation failed."> {})                                                = 4,
};

enum class ServiceRegisterFlags : uint32_t {
    None            = 0,
    ReplaceExisting = 1u << 0, // Push on top of existing binding (LIFO override).
};

} // namespace ZHLN

// Opt-ins must precede the first Result<_, ServiceRegistryError> and flag ops.
template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::ServiceRegistryError> = true;

namespace ZHLN {
template <>
inline constexpr bool EnableEnumFlags<ServiceRegisterFlags> = true;
} // namespace ZHLN

namespace ZHLN {

struct IServiceRegistry : COM::IObject {
    // Verifies `service->QueryInterface(id) != nullptr` before storing
    // Ref<IObject>. A service that cannot confirm its own identity is rejected
    // with UnsupportedInterface rather than stored. Returns a non-zero monotonic
    // registration token on success. Pass a non-zero `ownerTag` (e.g.
    // COM::OwnerTag(this)) to bulk-unregister every service registered by that
    // owner via UnregisterServicesByOwner().
    [[nodiscard]] virtual COM::Result<uint64_t, ServiceRegistryError> RegisterService(
        COM::InterfaceID     id,
        COM::IObject*        service,
        ServiceRegisterFlags flags,
        uint64_t             ownerTag
    ) noexcept = 0;

    // Unregisters the service bound to `token` (no-op for zero or unknown tokens).
    virtual void UnregisterService(uint64_t token) noexcept = 0;

    // Unregisters every service registered with `ownerTag` in reverse
    // registration order (no-op for zero or unknown tags).
    virtual void UnregisterServicesByOwner(uint64_t ownerTag) noexcept = 0;

    // Looks up the top-most active entry for `id.high`, releases the reader
    // lock, then invokes `QueryInterface(id)` so `id.low`
    // (InterfaceSignatureHash<T>) is checked across DSOs. Returns an already
    // AddRef'd pointer (adopt via Ref<T>::Adopt), or nullptr when absent or when
    // the interface identity does not match.
    [[nodiscard]] virtual void* QueryService(COM::InterfaceID id) const noexcept = 0;

    // True when the top-most active entry for `id.high` answers QueryInterface
    // for this `id`.
    [[nodiscard]] virtual bool HasService(COM::InterfaceID id) const noexcept = 0;

    // Releases every registered Ref<IObject> in strict reverse registration
    // order (outside the registry lock).
    virtual void ClearServices() noexcept = 0;

    // --- Caller-side inline templates (compiled in consumer TU) ---
    template <typename Iface>
        requires std::is_base_of_v<COM::IObject, Iface>
    [[nodiscard]] auto Register(
        Iface*               service,
        ServiceRegisterFlags flags    = ServiceRegisterFlags::None,
        uint64_t             ownerTag = 0
    ) noexcept -> COM::Result<uint64_t, ServiceRegistryError> {
        return RegisterService(
            COM::InterfaceIdOf<Iface>(), static_cast<COM::IObject*>(service), flags, ownerTag
        );
    }

    template <typename Iface>
        requires std::is_base_of_v<COM::IObject, Iface>
    [[nodiscard]] auto Register(Iface* service, const void* owner, ServiceRegisterFlags flags = ServiceRegisterFlags::None) noexcept
        -> COM::Result<uint64_t, ServiceRegistryError> {
        return Register<Iface>(service, flags, COM::OwnerTag(owner));
    }

    void UnregisterOwner(const void* owner) noexcept {
        UnregisterServicesByOwner(COM::OwnerTag(owner));
    }

    template <typename Iface>
        requires std::is_base_of_v<COM::IObject, Iface>
    [[nodiscard]] auto Query() const noexcept -> COM::Ref<Iface> {
        return COM::Ref<Iface>::Adopt(
            static_cast<Iface*>(QueryService(COM::InterfaceIdOf<Iface>()))
        );
    }

    template <typename Iface>
        requires std::is_base_of_v<COM::IObject, Iface>
    [[nodiscard]] auto Has() const noexcept -> bool {
        return HasService(COM::InterfaceIdOf<Iface>());
    }

  protected:
    ~IServiceRegistry() = default;
};

static_assert(COM::AuditInterfaceABI<IServiceRegistry>(), "IServiceRegistry violates the COM ABI rules.");

} // namespace ZHLN
