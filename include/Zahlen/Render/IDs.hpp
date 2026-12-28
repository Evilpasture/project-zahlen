// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace ZHLN {

namespace Renderer {
class TextureManager;
template <typename T, size_t MaxObjects, typename IDType>
class GenerationalPool;
} // namespace Renderer

// One OS window in the session. A plain key, like the IDs below: the engine
// owns the windows, and a caller that has a WindowID can address one without
// holding a `Window&` across a frame (which device loss, AddWindow and
// RemoveWindow all invalidate). Engines that draw one window use Primary.
struct WindowTag {};

template <>
class ResourceID<WindowTag, 0> {
  public:
    constexpr ResourceID() noexcept = default;
    constexpr explicit ResourceID(uint64_t raw) noexcept : _raw(raw) {}

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return _raw != 0;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }
    constexpr auto operator<=>(const ResourceID&) const noexcept = default;

    static const ResourceID Primary;

  private:
    friend struct WindowTag;
    friend struct std::hash<ResourceID<WindowTag, 0>>;
    friend struct std::formatter<ResourceID<WindowTag, 0>, char>;
    template <typename T>
    friend constexpr auto TemplatedDetail::AppendResourceID(char* buf, size_t max_len, const T& val, int base, bool uppercase) noexcept -> size_t;

    uint64_t _raw = 0;
};

inline constexpr ResourceID<WindowTag, 0> ResourceID<WindowTag, 0>::Primary {1};

using WindowID = ResourceID<WindowTag, 0>;

// Naming taxonomy (avoid "Handle"):
//
//   1. inert numeric key         -> *ID   (the classes in this header)
//   2. non-owning domain facade  -> a noun (GraphicsDevice, Simulation, DebugDraw)
//   3. scoped begin/end token    -> *Scope (FrameScope, SessionScope, FrameTarget)
//   4. owning allocation         -> std::unique_ptr<T> / *Instance
//
// Nothing below owns GPU memory or has methods that act on a resource: these are
// opaque keys you hand *to* an API. The renderer resolves them to real objects.
struct TextureTag {
  private:
    friend class Renderer::TextureManager;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};

struct BufferTag {
  private:
    template <typename T, size_t MaxObjects, typename IDType>
    friend class Renderer::GenerationalPool;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};

struct PipelineTag {
  private:
    template <typename T, size_t MaxObjects, typename IDType>
    friend class Renderer::GenerationalPool;
    template <typename T>
    [[nodiscard]] static constexpr auto Raw(T id) noexcept -> uint64_t {
        return id._raw;
    }
};

using TextureID  = ResourceID<TextureTag, 0>;
using BufferID   = ResourceID<BufferTag, 0>;
using PipelineID = ResourceID<PipelineTag, 0>;

// One mesh's GPU buffer set, as the caller holds it: eight BufferIDs and three
// counts, which is everything a draw needs and nothing else. It lives on the
// component rather than in a registry, so whoever uploaded the buffers owns
// them, there is no AssetID -> MeshID alias to keep in sync, and there is no
// second place a mesh can hide.
// Producer invariant: `MeshUpload::Upload`, `RegisterPrefab`, and
// `ReplacePrefabGPUResources` enforce that `positions.IsValid()` iff
// `vertexCount != 0`. Downstream consumers check `positions.IsValid()` for
// absence without re-checking `vertexCount`.
struct MeshBuffers {
    BufferID positions {};
    BufferID tangentFrames {};
    BufferID surfaces {};
    BufferID skin {};
    BufferID indices {};
    BufferID meshlets {};
    BufferID meshletVertices {};
    BufferID meshletTriangles {};
    uint32_t vertexCount  = 0;
    uint32_t indexCount   = 0;
    uint32_t meshletCount = 0;

    [[nodiscard]] constexpr auto Indexed() const noexcept -> bool {
        return indices.IsValid() && indexCount != 0;
    }

    // Mesh shading is optional: a caller that never cooked meshlets leaves the
    // three buffers invalid and the draw falls back to vertex shading.
    [[nodiscard]] constexpr auto HasMeshlets() const noexcept -> bool {
        return meshletCount != 0 && meshlets.IsValid() && meshletVertices.IsValid() && meshletTriangles.IsValid();
    }

    // Two buffer sets are the same set when they name the same buffers. This is
    // what a test means by "the frame drew what the component held".
    [[nodiscard]] friend constexpr auto operator==(const MeshBuffers&, const MeshBuffers&) noexcept -> bool = default;
};

static_assert(sizeof(WindowID) == 8 && std::is_standard_layout_v<WindowID> && std::is_trivially_copyable_v<WindowID>);
static_assert(sizeof(BufferID) == 8 && std::is_standard_layout_v<BufferID> && std::is_trivially_copyable_v<BufferID>);
static_assert(sizeof(PipelineID) == 8 && std::is_standard_layout_v<PipelineID> && std::is_trivially_copyable_v<PipelineID>);
static_assert(sizeof(TextureID) == 8 && std::is_standard_layout_v<TextureID> && std::is_trivially_copyable_v<TextureID>);
static_assert(std::is_standard_layout_v<MeshBuffers> && std::is_trivially_copyable_v<MeshBuffers>);

// A material key. Mesh IDs and material IDs are different domains and cannot
// be mixed.
struct MaterialTag {};
using MaterialID = ResourceID<MaterialTag, 0>;

[[nodiscard]] constexpr auto HashMaterialID(std::string_view name) noexcept -> MaterialID {
    return MaterialID {Hash64(name)};
}

static_assert(sizeof(MaterialID) == 8 && std::is_standard_layout_v<MaterialID> && std::is_trivially_copyable_v<MaterialID>);

namespace SystemTextures {
inline constexpr TextureID Black      = TextureID {1};
inline constexpr TextureID White      = TextureID {2};
inline constexpr TextureID FlatNormal = TextureID {3};
} // namespace SystemTextures

// The renderer context is what mints a FrameTarget, so it is the one friend this
// header names -- and it lives in ZHLN::Renderer, not ZHLN, because nothing on
// the public side owns one.
namespace Renderer {
class Context;
} // namespace Renderer

// A non-owning capability for exactly one acquired presentation image and its
// command stream. Copy it within that frame; EndFrame, ReleaseTarget, a rebuild,
// or renderer destruction invalidates it. Rendering checks the identity rather
// than trying to turn a stale texture-shaped integer into a different target.
class FrameTarget {
  public:
    constexpr FrameTarget() noexcept = default;

    [[nodiscard]] constexpr auto IsValid() const noexcept -> bool {
        return _renderer != 0 && _frame != 0 && _window != 0 && _acquisition != 0;
    }
    explicit constexpr operator bool() const noexcept { return IsValid(); }

    // An offscreen image still records into this frame's acquired command
    // stream. It cannot be passed as a frame target without that association.
    // The texture must be a render texture (CreateRenderTexture): it is the
    // same TextureID used for bindless sampling, with the attachment
    // side looked up in the render-texture registry at resolve time.
    [[nodiscard]] constexpr auto ForTexture(TextureID texture) const noexcept -> FrameTarget {
        if (!IsValid() || !texture) {
            return {};
        }
        FrameTarget result = *this;
        result._texture = texture;
        return result;
    }

    friend constexpr auto operator==(const FrameTarget&, const FrameTarget&) noexcept -> bool = default;

  private:
    friend class Renderer::Context;

    constexpr FrameTarget(uint64_t renderer, uint64_t frame, uint64_t window, uint64_t acquisition) noexcept:
        _renderer(renderer), _frame(frame), _window(window), _acquisition(acquisition) {}

    uint64_t  _renderer    = 0;
    uint64_t  _frame       = 0;
    uint64_t  _window      = 0;
    uint64_t  _acquisition = 0;
    TextureID _texture {};
};

static_assert(std::is_trivially_copyable_v<FrameTarget>);

} // namespace ZHLN
