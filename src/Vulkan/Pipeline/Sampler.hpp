// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include <cstdint>
#include <type_traits>

namespace ZHLN::Vk {

enum class SamplerFilter : uint8_t {
    Nearest,
    Linear,
};

enum class SamplerAddressMode : uint8_t {
    Repeat,
    MirroredRepeat,
    ClampToEdge,
    ClampToBorder,
};

// Value-type sampler description (16 bytes, trivially copyable); VkSamplerCreateInfo is synthesized in AsCreateInfo().
class Sampler {
  public:
    constexpr Sampler() noexcept = default;

    [[nodiscard]] static constexpr auto LinearRepeat() noexcept -> Sampler {
        return {};
    }

    [[nodiscard]] static constexpr auto NearestRepeat() noexcept -> Sampler {
        return Sampler {}.WithFilter(SamplerFilter::Nearest);
    }

    [[nodiscard]] static constexpr auto LinearClampToEdge() noexcept -> Sampler {
        return Sampler {}.WithAddressMode(SamplerAddressMode::ClampToEdge);
    }

    [[nodiscard]] static constexpr auto NearestClampToEdge() noexcept -> Sampler {
        return NearestRepeat().WithAddressMode(SamplerAddressMode::ClampToEdge);
    }

    [[nodiscard]] static constexpr auto LinearClampToBorder(VkBorderColor color = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK) noexcept -> Sampler {
        return Sampler {}.WithBorderColor(color);
    }

    // Shadow-map sampler: linear, clamp-to-border, compare enabled -- missing any one reads depth as a colour.
    [[nodiscard]] static constexpr auto Shadow(VkCompareOp op = VK_COMPARE_OP_LESS_OR_EQUAL) noexcept -> Sampler {
        return LinearClampToBorder(VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE).WithDepthCompare(op);
    }

    [[nodiscard]] constexpr auto WithFilter(SamplerFilter value) const noexcept -> Sampler {
        Sampler result = *this;
        result._state  = Field(result._state, kFilterShift, kTwoBitMask, FilterToken(value));
        return result;
    }

    [[nodiscard]] constexpr auto WithAddressMode(SamplerAddressMode value) const noexcept -> Sampler {
        return WithAddressModes(value, value, value);
    }

    [[nodiscard]] constexpr auto WithAddressModes(SamplerAddressMode u, SamplerAddressMode v, SamplerAddressMode w) const noexcept -> Sampler {
        Sampler result = *this;
        result._state  = Field(
            Field(Field(result._state, kAddressUShift, kTwoBitMask, AddressToken(u)), kAddressVShift, kTwoBitMask, AddressToken(v)),
            kAddressWShift,
            kTwoBitMask,
            AddressToken(w)
        );
        return result;
    }

    // A border colour implies ClampToBorder on every axis.
    [[nodiscard]] constexpr auto WithBorderColor(VkBorderColor value) const noexcept -> Sampler {
        Sampler result = WithAddressMode(SamplerAddressMode::ClampToBorder);
        result._state  = Field(result._state, kBorderShift, kThreeBitMask, BorderToken(value));
        return result;
    }

    [[nodiscard]] constexpr auto WithLodRange(float min, float max) const noexcept -> Sampler {
        Sampler result = *this;
        result._minLod = min;
        result._maxLod = max;
        return result;
    }

    [[nodiscard]] constexpr auto WithoutMips() const noexcept -> Sampler {
        return WithLodRange(0.0F, 0.0F);
    }

    // Anisotropy requires linear filtering (VUID-VkSamplerCreateInfo-anisotropyEnable-01070/01071).
    [[nodiscard]] constexpr auto WithAnisotropy(float max) const noexcept -> Sampler {
        Sampler result        = WithFilter(SamplerFilter::Linear);
        result._maxAnisotropy = max < 1.0F ? 1.0F : max;
        result._state |= kAnisotropyBit;
        return result;
    }

    [[nodiscard]] constexpr auto WithoutAnisotropy() const noexcept -> Sampler {
        Sampler result        = *this;
        result._state         = result._state & ~kAnisotropyBit;
        result._maxAnisotropy = 1.0F;
        return result;
    }

    [[nodiscard]] constexpr auto WithDepthCompare(VkCompareOp op = VK_COMPARE_OP_LESS_OR_EQUAL) const noexcept -> Sampler {
        Sampler result = *this;
        result._state  = Field(result._state, kCompareOpShift, kThreeBitMask, CompareOpToken(op)) | kCompareBit;
        return result;
    }

    [[nodiscard]] constexpr auto WithoutDepthCompare() const noexcept -> Sampler {
        Sampler result = *this;
        result._state  = Field(result._state & ~kCompareBit, kCompareOpShift, kThreeBitMask, CompareOpToken(VK_COMPARE_OP_ALWAYS));
        return result;
    }

    [[nodiscard]] constexpr auto Mipmapped() const noexcept -> bool {
        return _maxLod > _minLod;
    }

    [[nodiscard]] constexpr auto ClampsToBorder() const noexcept -> bool;

    [[nodiscard]] constexpr auto Anisotropic() const noexcept -> bool {
        return (_state & kAnisotropyBit) != 0;
    }

    [[nodiscard]] constexpr auto DepthCompare() const noexcept -> bool {
        return (_state & kCompareBit) != 0;
    }

    [[nodiscard]] constexpr auto Valid() const noexcept -> bool {
        return _minLod >= 0.0F && _maxLod >= _minLod && _maxAnisotropy >= 1.0F;
    }
    explicit constexpr operator bool() const noexcept {
        return Valid();
    }

    [[nodiscard]] constexpr auto AsCreateInfo() const noexcept -> VkSamplerCreateInfo {
        const uint32_t filterToken = TokenAt(kFilterShift, kTwoBitMask);
        const bool     anisotropic = Anisotropic();
        return {
            .sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext                   = nullptr,
            .flags                   = 0,
            .magFilter               = DecodeFilter(filterToken),
            .minFilter               = DecodeFilter(filterToken),
            .mipmapMode              = DecodeMipmapMode(filterToken),
            .addressModeU            = DecodeAddress(TokenAt(kAddressUShift, kTwoBitMask)),
            .addressModeV            = DecodeAddress(TokenAt(kAddressVShift, kTwoBitMask)),
            .addressModeW            = DecodeAddress(TokenAt(kAddressWShift, kTwoBitMask)),
            .mipLodBias              = 0.0F,
            .anisotropyEnable        = anisotropic ? VK_TRUE : VK_FALSE,
            .maxAnisotropy           = anisotropic ? _maxAnisotropy : 1.0F,
            .compareEnable           = DepthCompare() ? VK_TRUE : VK_FALSE,
            .compareOp               = DecodeCompareOp(TokenAt(kCompareOpShift, kThreeBitMask)),
            .minLod                  = _minLod,
            .maxLod                  = _maxLod,
            .borderColor             = DecodeBorder(TokenAt(kBorderShift, kThreeBitMask)),
            .unnormalizedCoordinates = VK_FALSE,
        };
    }

    friend constexpr auto operator==(Sampler, Sampler) noexcept -> bool = default;

  private:
    // Canonical: an off switch contributes its default, so operator== compares behaviour, not history.
    static constexpr uint32_t kFilterShift    = 0;
    static constexpr uint32_t kAddressUShift  = 2;
    static constexpr uint32_t kAddressVShift  = 4;
    static constexpr uint32_t kAddressWShift  = 6;
    static constexpr uint32_t kBorderShift    = 8;
    static constexpr uint32_t kCompareOpShift = 11;
    static constexpr uint32_t kAnisotropyBit  = 1u << 14;
    static constexpr uint32_t kCompareBit     = 1u << 15;
    static constexpr uint32_t kTwoBitMask     = 0x3u;
    static constexpr uint32_t kThreeBitMask   = 0x7u;

    [[nodiscard]] static constexpr auto Field(uint32_t state, uint32_t shift, uint32_t mask, uint32_t token) noexcept -> uint32_t {
        return (state & ~(mask << shift)) | (token << shift);
    }

    [[nodiscard]] constexpr auto TokenAt(uint32_t shift, uint32_t mask) const noexcept -> uint32_t {
        return (_state >> shift) & mask;
    }

    [[nodiscard]] static constexpr auto FilterToken(SamplerFilter value) noexcept -> uint32_t {
        switch (value) {
            case SamplerFilter::Nearest: return 0;
            case SamplerFilter::Linear: return 1;
        }
        return 1;
    }

    [[nodiscard]] static constexpr auto AddressToken(SamplerAddressMode value) noexcept -> uint32_t {
        switch (value) {
            case SamplerAddressMode::Repeat: return 0;
            case SamplerAddressMode::MirroredRepeat: return 1;
            case SamplerAddressMode::ClampToEdge: return 2;
            case SamplerAddressMode::ClampToBorder: return 3;
        }
        return 0;
    }

    [[nodiscard]] static constexpr auto BorderToken(VkBorderColor value) noexcept -> uint32_t {
        switch (value) {
            case VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK: return 0;
            case VK_BORDER_COLOR_INT_TRANSPARENT_BLACK: return 1;
            case VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK: return 2;
            case VK_BORDER_COLOR_INT_OPAQUE_BLACK: return 3;
            case VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE: return 4;
            case VK_BORDER_COLOR_INT_OPAQUE_WHITE: return 5;
            default: return 0;
        }
    }

    [[nodiscard]] static constexpr auto CompareOpToken(VkCompareOp value) noexcept -> uint32_t {
        switch (value) {
            case VK_COMPARE_OP_NEVER: return 0;
            case VK_COMPARE_OP_LESS: return 1;
            case VK_COMPARE_OP_EQUAL: return 2;
            case VK_COMPARE_OP_LESS_OR_EQUAL: return 3;
            case VK_COMPARE_OP_GREATER: return 4;
            case VK_COMPARE_OP_NOT_EQUAL: return 5;
            case VK_COMPARE_OP_GREATER_OR_EQUAL: return 6;
            case VK_COMPARE_OP_ALWAYS: return 7;
            default: return 7;
        }
    }

    [[nodiscard]] static constexpr auto DecodeFilter(uint32_t token) noexcept -> VkFilter {
        return token == FilterToken(SamplerFilter::Nearest) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    }
    [[nodiscard]] static constexpr auto DecodeMipmapMode(uint32_t token) noexcept -> VkSamplerMipmapMode {
        return token == FilterToken(SamplerFilter::Nearest) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }
    [[nodiscard]] static constexpr auto DecodeAddress(uint32_t token) noexcept -> VkSamplerAddressMode {
        switch (token) {
            case 1: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case 2: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            case 3: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    }
    [[nodiscard]] static constexpr auto DecodeBorder(uint32_t token) noexcept -> VkBorderColor {
        switch (token) {
            case 1: return VK_BORDER_COLOR_INT_TRANSPARENT_BLACK;
            case 2: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
            case 3: return VK_BORDER_COLOR_INT_OPAQUE_BLACK;
            case 4: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
            case 5: return VK_BORDER_COLOR_INT_OPAQUE_WHITE;
            default: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        }
    }
    [[nodiscard]] static constexpr auto DecodeCompareOp(uint32_t token) noexcept -> VkCompareOp {
        switch (token) {
            case 0: return VK_COMPARE_OP_NEVER;
            case 1: return VK_COMPARE_OP_LESS;
            case 2: return VK_COMPARE_OP_EQUAL;
            case 3: return VK_COMPARE_OP_LESS_OR_EQUAL;
            case 4: return VK_COMPARE_OP_GREATER;
            case 5: return VK_COMPARE_OP_NOT_EQUAL;
            case 6: return VK_COMPARE_OP_GREATER_OR_EQUAL;
            default: return VK_COMPARE_OP_ALWAYS;
        }
    }

    static constexpr auto DefaultState() noexcept -> uint32_t {
        return (FilterToken(SamplerFilter::Linear) << kFilterShift) | (CompareOpToken(VK_COMPARE_OP_ALWAYS) << kCompareOpShift);
    }

    uint32_t _state         = DefaultState();
    float    _minLod        = 0.0F;
    float    _maxLod        = VK_LOD_CLAMP_NONE;
    float    _maxAnisotropy = 1.0F;
};

[[nodiscard]] constexpr auto Sampler::ClampsToBorder() const noexcept -> bool {
    constexpr uint32_t border = AddressToken(SamplerAddressMode::ClampToBorder);
    return TokenAt(kAddressUShift, kTwoBitMask) == border || TokenAt(kAddressVShift, kTwoBitMask) == border
           || TokenAt(kAddressWShift, kTwoBitMask) == border;
}

static_assert(sizeof(Sampler) == 16, "Sampler must be exactly 16 bytes: a batch is a list of these, not of create infos.");
static_assert(std::is_trivially_copyable_v<Sampler>);

static_assert(Sampler {}.AsCreateInfo().magFilter == VK_FILTER_LINEAR && Sampler {}.AsCreateInfo().minFilter == VK_FILTER_LINEAR);
static_assert(Sampler {}.AsCreateInfo().mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR);
static_assert(Sampler {}.AsCreateInfo().addressModeU == VK_SAMPLER_ADDRESS_MODE_REPEAT);
static_assert(Sampler {}.AsCreateInfo().addressModeV == VK_SAMPLER_ADDRESS_MODE_REPEAT);
static_assert(Sampler {}.AsCreateInfo().addressModeW == VK_SAMPLER_ADDRESS_MODE_REPEAT);
static_assert(Sampler {}.AsCreateInfo().anisotropyEnable == VK_FALSE && Sampler {}.AsCreateInfo().maxAnisotropy == 1.0F);
static_assert(Sampler {}.AsCreateInfo().compareEnable == VK_FALSE && Sampler {}.AsCreateInfo().compareOp == VK_COMPARE_OP_ALWAYS);
static_assert(Sampler {}.AsCreateInfo().borderColor == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
static_assert(Sampler {}.AsCreateInfo().maxLod == VK_LOD_CLAMP_NONE && Sampler {}.AsCreateInfo().unnormalizedCoordinates == VK_FALSE);
static_assert(Sampler {}.Valid() && Sampler {}.Mipmapped());

static_assert(Sampler::NearestClampToEdge().AsCreateInfo().minFilter == VK_FILTER_NEAREST);
static_assert(Sampler::NearestClampToEdge().AsCreateInfo().mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST);
static_assert(Sampler::NearestClampToEdge().AsCreateInfo().addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
static_assert(Sampler::NearestClampToEdge().AsCreateInfo().addressModeW == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

static_assert([] {
    const VkSamplerCreateInfo info =
        Sampler::LinearRepeat().WithAddressModes(SamplerAddressMode::Repeat, SamplerAddressMode::ClampToEdge, SamplerAddressMode::MirroredRepeat).AsCreateInfo();
    return info.addressModeU == VK_SAMPLER_ADDRESS_MODE_REPEAT && info.addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
           && info.addressModeW == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
}());

static_assert(Sampler::LinearClampToBorder().AsCreateInfo().borderColor == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
static_assert(Sampler::LinearClampToBorder().AsCreateInfo().addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER);
static_assert(Sampler::LinearClampToBorder(VK_BORDER_COLOR_INT_OPAQUE_WHITE).AsCreateInfo().borderColor == VK_BORDER_COLOR_INT_OPAQUE_WHITE);

static_assert(Sampler::Shadow().AsCreateInfo().compareEnable == VK_TRUE);
static_assert(Sampler::Shadow().AsCreateInfo().compareOp == VK_COMPARE_OP_LESS_OR_EQUAL);
static_assert(Sampler::Shadow().AsCreateInfo().borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE);
static_assert(Sampler::Shadow(VK_COMPARE_OP_GREATER).AsCreateInfo().compareOp == VK_COMPARE_OP_GREATER);
static_assert(Sampler::Shadow().DepthCompare() && Sampler::Shadow().ClampsToBorder());

static_assert(Sampler::NearestRepeat().WithAnisotropy(8.0F).AsCreateInfo().minFilter == VK_FILTER_LINEAR);
static_assert(Sampler::NearestRepeat().WithAnisotropy(8.0F).AsCreateInfo().anisotropyEnable == VK_TRUE);
static_assert(Sampler::NearestRepeat().WithAnisotropy(8.0F).AsCreateInfo().maxAnisotropy == 8.0F);
static_assert(Sampler::NearestRepeat().WithAnisotropy(0.25F).AsCreateInfo().maxAnisotropy == 1.0F);
static_assert(!Sampler::NearestRepeat().WithAnisotropy(8.0F).WithoutAnisotropy().AsCreateInfo().anisotropyEnable);

static_assert(Sampler::LinearRepeat().WithoutMips().AsCreateInfo().maxLod == 0.0F);
static_assert(!Sampler::LinearRepeat().WithoutMips().Mipmapped());
static_assert(Sampler::LinearRepeat().WithLodRange(0.0F, 5.0F).Mipmapped());

static_assert(Sampler::LinearClampToBorder().ClampsToBorder() && !Sampler::LinearRepeat().ClampsToBorder());
static_assert(!Sampler::LinearRepeat().WithAddressModes(SamplerAddressMode::Repeat, SamplerAddressMode::ClampToEdge, SamplerAddressMode::Repeat).ClampsToBorder());

static_assert(Sampler {}.Valid() && static_cast<bool>(Sampler {}));
static_assert(!Sampler::LinearRepeat().WithLodRange(4.0F, 1.0F).Valid());
static_assert(!Sampler::LinearRepeat().WithLodRange(-1.0F, 1.0F).Valid());

static_assert(Sampler::LinearRepeat().WithDepthCompare().WithoutDepthCompare() == Sampler::LinearRepeat());
static_assert(Sampler::LinearRepeat().WithAnisotropy(8.0F).WithoutAnisotropy() == Sampler::LinearRepeat());
static_assert(Sampler::NearestRepeat() != Sampler::LinearRepeat());
static_assert(Sampler::Shadow() == Sampler::LinearClampToBorder(VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE).WithDepthCompare());

} // namespace ZHLN::Vk
