// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Read/post audio capability shared by scheduled systems and IAudioDevice.

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>

namespace ZHLN {

struct IAudioDevice;

// Non-virtual forwarding view. The wrappers compile in the caller's
// translation unit and leave IAudioDevice's existing virtual slots unchanged.
struct IAudioPost : COM::IObject {
    [[nodiscard]] bool Initialized() const noexcept;
    void PostEvent(const COM::ChainInNode* eventChain) noexcept;
    void PostEvent(const AudioEvent& event) noexcept;
    [[nodiscard]] bool HasClip(AssetID assetId) const noexcept;

  protected:
    ~IAudioPost() = default;

  private:
    [[nodiscard]] auto Device() const noexcept -> const IAudioDevice&;
    [[nodiscard]] auto Device() noexcept -> IAudioDevice&;
};

static_assert(COM::AuditInterfaceABI<IAudioPost>(), "IAudioPost violates the COM ABI rules.");

} // namespace ZHLN

namespace ZHLN::COM {

template <>
struct InterfaceContract<ZHLN::IAudioPost> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return InterfaceContractHash<ZHLN::IAudioPost>();
    }
};

} // namespace ZHLN::COM
