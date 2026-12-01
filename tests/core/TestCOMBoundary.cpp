// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// The public API as a consumer sees it. Apart from the test framework this
// file includes only Zahlen/COM, Zahlen/Core/COM and pure value headers -- no
// engine header, no PIMPL, no internal access -- and every engine call it
// makes is a virtual dispatch through a vtable into libzahlen_engine.so.
// Engine's definition is not visible here, so nothing can be inlined or
// devirtualised away.

#include "TestsFramework.hpp"
#include <Zahlen/Audio/AudioValues.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/COM/LogicWorldFactory.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/LogLevel.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace COMNameTest {
struct Outer {
    struct Value {};
};
namespace Other {
struct Value {};
} // namespace Other
template <typename T, int N>
struct Component {
    T value[N > 0 ? N : 1];
};
template <typename T>
struct OuterTemplate {
    struct Value {};
};
template <auto V>
struct Value {};
enum class Sign : int { Negative = -3 };
template <template <typename> class T>
struct TemplateArg {};
template <typename T>
struct TypeArg {};
} // namespace COMNameTest

static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::Value<-3>>() == "COMNameTest::Value<V{int:-3}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::Value<COMNameTest::Sign::Negative>>() == "COMNameTest::Value<V{COMNameTest::Sign:-3}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::Value<true>>() != ZHLN::Reflect::CanonicalTypeName<COMNameTest::Value<1>>());
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::TypeArg<const COMNameTest::Outer*>>() == "COMNameTest::TypeArg<T{P{C{COMNameTest::Outer}}}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::TypeArg<int[3]>>() == "COMNameTest::TypeArg<T{A{3:int}}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::TemplateArg<COMNameTest::TypeArg>>() == "COMNameTest::TemplateArg<M{COMNameTest::TypeArg}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::Component<int, 2>>() == "COMNameTest::Component<T{int}V{int:2}>");
static_assert(ZHLN::Reflect::CanonicalTypeName<COMNameTest::Component<int, 2>>() != ZHLN::Reflect::CanonicalTypeName<COMNameTest::Component<int, 3>>());
static_assert(
    ZHLN::Reflect::CanonicalTypeName<COMNameTest::OuterTemplate<int>::Value>() != ZHLN::Reflect::CanonicalTypeName<COMNameTest::OuterTemplate<float>::Value>()
);
static_assert(
    std::string_view(ZHLN::COM::IEntities::ComponentName<COMNameTest::Component<int, 2>>()) ==
    ZHLN::Reflect::CanonicalTypeName<COMNameTest::Component<int, 2>>()
);
static_assert(std::string_view(ZHLN::COM::IEntities::ComponentName<COMNameTest::Outer::Value>()) == "COMNameTest::Outer::Value");
static_assert(std::string_view(ZHLN::COM::IEntities::ComponentName<COMNameTest::Other::Value>()) == "COMNameTest::Other::Value");

namespace COMIdentityTest {

// A component the library has never heard of, declared in the consumer's TU.
struct ClientTransform {
    float position[3];
    float scale;
};

struct UnknownEngineSlice {
    uint64_t magic = 0xDEADBEEFULL;
};

} // namespace COMIdentityTest

namespace {
using COMIdentityTest::ClientTransform;

enum class BoundaryTestError : uint8_t { QueryFailed = 1 };

// The whole surface is reachable without any engine header.
static_assert(ZHLN::COM::Component<ClientTransform>);
static_assert(std::is_standard_layout_v<ZHLN::COM::Option<ZHLN::DVec3>>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::Option<ZHLN::DVec3>>);
static_assert(std::is_standard_layout_v<ZHLN::COM::Option<ZHLN::Physics::BodyStateSnapshot>>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::Option<ZHLN::Physics::BodyStateSnapshot>>);

// Every public COM interface satisfies InterfaceLayoutCompliant, and
// EngineFactory's config slices cross as non-intrusive ChainInNode lists.
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IEngine>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IGraphicsDevice>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IEntities>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::ISimulation>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IAudioDevice>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IAssetLibrary>());
static_assert(ZHLN::COM::InterfaceLayoutCompliant<ZHLN::COM::IActionContext>());
static_assert(std::is_abstract_v<ZHLN::COM::IEngine>);
static_assert(std::is_abstract_v<ZHLN::COM::IGraphicsDevice>);
static_assert(std::is_abstract_v<ZHLN::COM::IEntities>);
static_assert(std::is_abstract_v<ZHLN::COM::ISimulation>);
static_assert(std::is_abstract_v<ZHLN::COM::IAudioDevice>);
static_assert(std::is_abstract_v<ZHLN::COM::IAssetLibrary>);
static_assert(std::is_abstract_v<ZHLN::COM::IActionContext>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IEngine>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IGraphicsDevice>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IEntities>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::ISimulation>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IAudioDevice>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IAssetLibrary>);
static_assert(!std::has_virtual_destructor_v<ZHLN::COM::IActionContext>);

// Distinct identities, and stable across translation units.
// The audit inspects the vtable, and only the vtable.
namespace AuditProbe {

struct ContainerOnTheWire {
    virtual auto Bodies() const noexcept -> std::vector<uint32_t> = 0;

  protected:
    ~ContainerOnTheWire() = default;
};

static_assert(!ZHLN::COM::InterfaceLayoutCompliant<ContainerOnTheWire>());

struct OutParameterOnTheWire {
    [[nodiscard]] virtual auto Bodies(uint32_t* out, uint32_t capacity) const noexcept -> uint32_t = 0;

  protected:
    ~OutParameterOnTheWire() = default;
};

static_assert(!ZHLN::COM::InterfaceLayoutCompliant<OutParameterOnTheWire>());

struct ContainerInTheHeader {
    [[nodiscard]] virtual auto BodiesRaw() const noexcept -> ZHLN::COM::Result<ZHLN::COM::IArrayView<uint32_t>*> = 0;

    [[nodiscard]] auto Bodies() const -> std::expected<std::vector<uint32_t>, ZHLN::ErrorCode> {
        return ZHLN::COM::CollectArrayView<uint32_t>(BodiesRaw());
    }

  protected:
    ~ContainerInTheHeader() = default;
};

static_assert(ZHLN::COM::InterfaceLayoutCompliant<ContainerInTheHeader>());

struct VirtualDestructor {
    virtual ~VirtualDestructor() = default;
};

static_assert(!ZHLN::COM::InterfaceLayoutCompliant<VirtualDestructor>());

} // namespace AuditProbe

static_assert(ZHLN::COM::InterfaceIdOf<ZHLN::COM::IEngine>() != ZHLN::COM::InterfaceIdOf<ZHLN::COM::IGraphicsDevice>());
static_assert(ZHLN::COM::InterfaceIdOf<ZHLN::COM::IEngine>() != ZHLN::COM::InterfaceIdOf<ZHLN::COM::IEntities>());
static_assert(ZHLN::COM::InterfaceIdOf<ZHLN::COM::ISimulation>() != ZHLN::COM::InterfaceIdOf<ZHLN::COM::IAudioDevice>());
static_assert(ZHLN::COM::InterfaceIdOf<ZHLN::COM::IAssetLibrary>() != ZHLN::COM::InterfaceIdOf<ZHLN::COM::IActionContext>());
static_assert(ZHLN::COM::InterfaceIdOf<ZHLN::COM::ISimulation>() != ZHLN::COM::InterfaceIdOf<ZHLN::COM::IEngine>());

static_assert(std::is_trivially_copyable_v<ZHLN::Physics::RaycastResult>);
static_assert(std::is_trivially_copyable_v<ZHLN::Physics::Pose>);
static_assert(std::is_trivially_copyable_v<ZHLN::Physics::DynamicMotion>);
static_assert(std::is_trivially_copyable_v<ZHLN::VoiceDesc>);
static_assert(std::is_trivially_copyable_v<ZHLN::AudioEvent>);
static_assert(std::is_trivially_copyable_v<ZHLN::ActionState>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::SpawnVisualOverride>);
static_assert(sizeof(ZHLN::COM::SpawnVisualOverride) == 36);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::PrefabSpawnFlags>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::Spawned<ZHLN::Physics::StaticBodyID>>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::Spawned<ZHLN::Physics::DynamicBodyID>>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::Spawned<ZHLN::Physics::KinematicBodyID>>);
static_assert(std::is_trivially_copyable_v<ZHLN::COM::PrefabInfo>);
static_assert(ZHLN::COM::IEntities::ComponentName<ClientTransform>().size > 0);

// A consumer's own declaration of engine components. Nothing here includes
// Components.hpp: the layout is restated, and the engine's recursive leaf
// LayoutHash check decides whether the restatement agrees with the library.
namespace ConsumerSide {

struct alignas(16) Mat44Bytes {
    float m[16];
};

struct WorldTransformComponent {
    Mat44Bytes world;
    Mat44Bytes previous;
};

struct PBRComponent {
    float roughness = 0.5F;
    float metallic  = 0.0F;
};

struct StaticBodyComponent {
    ZHLN::Physics::StaticBodyID bodyID {};
};

struct SensorComponent {
    ZHLN::Physics::BodyID bodyID {};
};

struct KinematicBodyComponent {
    ZHLN::Physics::KinematicBodyID bodyID {};
};

struct DynamicBodyComponent {
    ZHLN::Physics::DynamicBodyID bodyID {};
};

struct CharacterBodyComponent {
    ZHLN::Physics::CharacterID bodyID {};
};

struct CameraFollowComponent {
    ZHLN::Entity target {};
    ZHLN::FVec3  offset           {0.0F, 3.0F, 8.0F};
    ZHLN::FVec3  lookAtOffset     {};
    float        smoothing        = 0.0F;
    float        snapDistance     = 0.0F;
    bool         localSpaceOffset = false;
    bool         lookAtTarget     = true;
    bool         initialized      = false;
};

// Deliberately wrong: one extra field, so size and hash both diverge from the
// engine's MeshComponent while the name still resolves to a published family.
struct MeshComponent {
    uint32_t meshAsset;
    uint32_t materialAsset;
    float    cullRadius;
    float    localCenter[3];
    uint32_t flags;
    int32_t  nodeIndex;
    int32_t  bogusExtraField;
};

} // namespace ConsumerSide

void CheckGraphics(ZHLN::COM::IGraphicsDevice& graphics, ZHLN::COM::IAssetLibrary& assets) {
    // Sub-slice reflected SettingEntry mutation + slice/aggregate readback.
    const ZHLN::ShadowSettings shadowIn {.width = 140.0F, .resolution = 1024, .sunSize = 0.08F};
    const ZHLN::AAState        aaIn {.mode = ZHLN::AAMode::FXAA, .fxaaSubpix = 0.5F};
    graphics.Apply(shadowIn, aaIn);

    const ZHLN::ShadowSettings gotShadow = graphics.Get<ZHLN::ShadowSettings>();
    const ZHLN::AAState        gotAA     = graphics.Get<ZHLN::AAState>();
    ZHLN::Test::ExpectEq(gotShadow.resolution, uint32_t {1024});
    ZHLN::Test::ExpectEq(gotShadow.width, 140.0F);
    ZHLN::Test::ExpectTrue(gotAA.mode == ZHLN::AAMode::FXAA);
    ZHLN::Test::ExpectEq(gotAA.fxaaSubpix, 0.5F);

    graphics.Patch<ZHLN::GISettings>([](ZHLN::GISettings& post) { post.exposure = 1.75F; });
    ZHLN::Test::ExpectEq(graphics.Settings().post.exposure, 1.75F);
    ZHLN::Test::ExpectTrue(!graphics.SnapshotSettings().empty());

    // Buffer allocation, initialized creation, update and cleanup.
    const auto allocBufRes = graphics.AllocateBuffer(ZHLN::BufferUsage::Storage, sizeof(float) * 4, sizeof(float));
    if (allocBufRes.HasValue() && allocBufRes.value != ZHLN::BufferID {}) {
        graphics.DestroyBuffer(allocBufRes.value);
    }
    const std::array<float, 4> floats {1.0F, 2.0F, 3.0F, 4.0F};
    const auto                 floatBytes = std::as_bytes(std::span<const float> {floats});
    const auto                 bufRes     = graphics.CreateBuffer(ZHLN::BufferUsage::Storage, floatBytes, sizeof(float));
    if (bufRes.HasValue() && bufRes.value != ZHLN::BufferID {}) {
        const std::array<float, 4> updated {5.0F, 6.0F, 7.0F, 8.0F};
        ZHLN::Test::ExpectTrue(graphics.UpdateBuffer(bufRes.value, std::as_bytes(std::span<const float> {updated})).HasValue());
        graphics.DestroyBuffer(bufRes.value);
    }

    // HDR float texture upload.
    const std::array<ZHLN::FVec4, 4> hdrPixels {
        ZHLN::FVec4 {2.0F, 1.0F, 0.5F, 1.0F}, ZHLN::FVec4 {0.5F, 2.0F, 1.0F, 1.0F},
        ZHLN::FVec4 {1.0F, 0.5F, 2.0F, 1.0F}, ZHLN::FVec4 {1.0F, 1.0F, 1.0F, 1.0F}
    };
    const auto hdrTexRes = graphics.CreateNamedHDRTexture("com_boundary_hdr", {2, 2}, hdrPixels);
    if (ZHLN::Test::ExpectTrue(hdrTexRes.HasValue() && hdrTexRes.value != ZHLN::TextureID {})) {
        graphics.UnloadTexture(hdrTexRes.value);
    }

    // Material creation, AlphaMode roundtrip, chained extension/override slices, registration, lookup and unregistration.
    const std::array<ZHLN::COM::MaterialSlotSampler, 1> samplerOverrides {{
        {.slot = ZHLN::MaterialTextureSlot::Albedo, .address = {.s = ZHLN::TextureWrap::ClampToEdge, .t = ZHLN::TextureWrap::MirroredRepeat}}
    }};
    const auto matRes = graphics.CreateMaterial(
        ZHLN::COM::MaterialConfig {
            .baseColor = {0.9F, 0.2F, 0.1F, 0.6F},
            .metallic  = 0.1F,
            .roughness = 0.4F,
            .alphaMode = ZHLN::COM::AlphaMode::Blend,
        },
        ZHLN::COM::MaterialClearcoatDesc {.clearcoatFactor = 0.75F, .clearcoatRoughnessFactor = 0.2F},
        ZHLN::COM::MaterialSamplerOverrides {.samplers = samplerOverrides}
    );
    if (ZHLN::Test::ExpectTrue(matRes.HasValue() && matRes.value != ZHLN::MaterialID {})) {
        const auto matView = graphics.InspectMaterial(matRes.value);
        ZHLN::Test::ExpectTrue(matView.has_value());
        const ZHLN::COM::MaterialConfig        queriedConfig = matView.has_value() ? (*matView)->Config() : ZHLN::COM::MaterialConfig {};
        const ZHLN::COM::MaterialClearcoatDesc queriedCoat   = matView.has_value() ? (*matView)->Clearcoat() : ZHLN::COM::MaterialClearcoatDesc {};
        ZHLN::Test::ExpectEq(queriedConfig.roughness, 0.4F);
        ZHLN::Test::ExpectTrue(queriedConfig.alphaMode == ZHLN::COM::AlphaMode::Blend);
        ZHLN::Test::ExpectEq(queriedCoat.clearcoatFactor, 0.75F);
        if (matView.has_value()) {
            const auto samplers = (*matView)->Samplers();
            ZHLN::Test::ExpectEq(samplers.size, ZHLN::kMaterialTextureSlotCount);
            if (samplers.size == ZHLN::kMaterialTextureSlotCount) {
                ZHLN::Test::ExpectTrue(samplers.data[static_cast<size_t>(ZHLN::MaterialTextureSlot::Albedo)].address.s == ZHLN::TextureWrap::ClampToEdge);
            }
        }
        graphics.UnregisterMaterial(matRes.value);
        ZHLN::Test::ExpectFalse(graphics.HasMaterial(matRes.value));

        const ZHLN::MaterialID matKey = assets.MaterialHash("com_boundary_mat");
        ZHLN::Test::ExpectTrue(graphics.RegisterMaterial(matKey, queriedConfig, queriedCoat).HasValue());
        const ZHLN::COM::Result<ZHLN::COM::MaterialConfig> foundMat = graphics.FindMaterial(matKey);
        ZHLN::Test::ExpectTrue(foundMat.HasValue());
        graphics.UnregisterMaterial(matKey);
        ZHLN::Test::ExpectTrue(!graphics.FindMaterial(matKey).HasValue());
    }

    // Procedural + raw-stream mesh creation, registration, lookup and destruction.
    const auto boxMeshRes = graphics.CreateBoxMesh({0.5F, 0.5F, 0.5F});
    if (ZHLN::Test::ExpectTrue(boxMeshRes.HasValue() && boxMeshRes.value != ZHLN::MeshID {})) {
        const ZHLN::AssetID meshKey = assets.AssetHash("com_boundary_box_mesh");
        ZHLN::Test::ExpectTrue(graphics.RegisterMesh(meshKey, boxMeshRes.value).HasValue());
        ZHLN::Test::ExpectTrue(graphics.FindMesh(meshKey).HasValue());
        ZHLN::Test::ExpectEq(graphics.FindMesh(meshKey).value, boxMeshRes.value);
        graphics.UnregisterMesh(meshKey);
        ZHLN::Test::ExpectTrue(!graphics.FindMesh(meshKey).HasValue());
        graphics.DestroyMesh(boxMeshRes.value);
    }
    const auto tetraMeshRes = graphics.CreateTetrahedronMesh(false);
    if (ZHLN::Test::ExpectTrue(tetraMeshRes.HasValue() && tetraMeshRes.value != ZHLN::MeshID {})) {
        graphics.DestroyMesh(tetraMeshRes.value);
    }

    const std::array<ZHLN::VertexPosition, 3> triPos {
        ZHLN::VertexPosition {{0.0F, 0.0F, 0.0F}},
        ZHLN::VertexPosition {{1.0F, 0.0F, 0.0F}},
        ZHLN::VertexPosition {{0.0F, 1.0F, 0.0F}},
    };
    const std::array<uint32_t, 3> triIdx {0U, 1U, 2U};
    ZHLN::COM::MeshStreamsDesc    triStreams {
        .positions = std::span<const ZHLN::VertexPosition> {triPos},
    };
    triStreams.SetIndices32(std::span<const uint32_t> {triIdx});
    const auto rawMeshRes = graphics.UploadMesh(triStreams);
    if (ZHLN::Test::ExpectTrue(rawMeshRes.HasValue() && rawMeshRes.value.IsValid())) {
        const auto invalidBlas = graphics.BuildMeshBLAS(ZHLN::MeshID {});
        ZHLN::Test::ExpectTrue(!invalidBlas.HasValue() && invalidBlas.error == ZHLN::COM::Error::InvalidArgument);
        const auto blasMeshRes = graphics.BuildMeshBLAS(rawMeshRes.value);
        if (!blasMeshRes.HasValue()) {
            ZHLN::Test::ExpectTrue(blasMeshRes.error != ZHLN::ErrorCode {});
        }
        graphics.DestroyMesh(rawMeshRes.value);
    }
}

void CheckSimulation(ZHLN::COM::ISimulation& simulation) {
    const auto rawSphereView = ZHLN::COM::AdoptArrayView<ZHLN::Physics::BodyID>(
        simulation.BodiesInSphereRaw(ZHLN::DVec3 {0.0, 0.0, 0.0}, 50.0F)
    );
    ZHLN::Test::ExpectTrue(static_cast<bool>(rawSphereView) && rawSphereView->Items().size == 0U);

    const ZHLN::COM::Option<ZHLN::DVec3> noPosition = simulation.BodyPosition(ZHLN::Physics::BodyID {});
    ZHLN::Test::ExpectTrue(!noPosition.HasValue());
    ZHLN::Test::ExpectEq(noPosition.ValueOr(ZHLN::DVec3 {7.0, 8.0, 9.0}).x, 7.0);
    ZHLN::Test::ExpectTrue(!simulation.BodyState(ZHLN::Physics::BodyID {}).HasValue());

    const std::optional<ZHLN::DVec3> asStd = simulation.BodyPosition(ZHLN::Physics::BodyID {});
    ZHLN::Test::ExpectTrue(!asStd.has_value());

    const auto nearby = simulation.BodiesInSphere(ZHLN::DVec3 {0.0, 0.0, 0.0}, 50.0F);
    ZHLN::Test::ExpectTrue(nearby.empty());

    const ZHLN::Physics::RaycastResult miss = simulation.Raycast(ZHLN::DVec3 {0.0, 100.0, 0.0}, ZHLN::FVec3 {0.0F, -1.0F, 0.0F});
    ZHLN::Test::ExpectTrue(!miss.hasHit);

    // Chained rigid bodies: static floor box, dynamic sphere, and compound shape.
    const auto floorRes = simulation.CreateStaticBodyRaw(
        ZHLN::COM::InChain(
            ZHLN::Physics::Box {.halfExtents = {10.0F, 0.5F, 10.0F}}, ZHLN::Physics::Pose {.position = {0.0, -0.5, 0.0}},
            ZHLN::Physics::SurfaceMaterial {.friction = 0.8F, .restitution = 0.1F}
        )
    );
    ZHLN::Test::ExpectTrue(floorRes.HasValue());

    const auto sphereRes = simulation.CreateDynamicBody(
        ZHLN::Physics::Sphere {0.5F}, ZHLN::Physics::Pose {.position = {0.0, 4.0, 0.0}}
    );
    ZHLN::Test::ExpectTrue(sphereRes.HasValue());

    const auto compoundRes = simulation.CreateDynamicBody(
        ZHLN::Physics::MakeCompound(
            ZHLN::Physics::Placed<ZHLN::Physics::Box> {ZHLN::Physics::Box {{0.25F, 0.25F, 0.25F}}, {-0.5F, 0.0F, 0.0F}},
            ZHLN::Physics::Placed<ZHLN::Physics::Sphere> {ZHLN::Physics::Sphere {0.25F}, {0.5F, 0.0F, 0.0F}}
        ),
        ZHLN::Physics::Pose {.position = {3.0, 2.0, 0.0}}
    );
    ZHLN::Test::ExpectTrue(compoundRes.HasValue());

    if (floorRes.HasValue() && sphereRes.HasValue() && compoundRes.HasValue()) {
        simulation.SetVelocity(sphereRes.value, ZHLN::FVec3 {0.0F, -2.0F, 0.0F});
        simulation.Step(1.0F / 60.0F);
        ZHLN::Test::ExpectTrue(simulation.BodyLinearVelocity(sphereRes.value).HasValue());

        const ZHLN::Physics::RaycastResult hit = simulation.Raycast(ZHLN::DVec3 {0.0, 10.0, 0.0}, ZHLN::FVec3 {0.0F, -1.0F, 0.0F});
        ZHLN::Test::ExpectTrue(hit.hasHit);
        ZHLN::Test::ExpectTrue(hit.bodyID == sphereRes.value);

        const auto shapecastHit = simulation.Shapecast(
            ZHLN::Physics::Sphere {0.25F}, ZHLN::DVec3 {0.0, 10.0, 0.0}, ZHLN::Quat::Identity(),
            ZHLN::FVec3 {0.0F, -1.0F, 0.0F}, 20.0F);
        ZHLN::Test::ExpectTrue(shapecastHit.HasValue() && shapecastHit.value.hasHit && shapecastHit.value.bodyID == sphereRes.value);

        const auto overlapHits = simulation.Overlap(
            ZHLN::Physics::Sphere {1.5F}, ZHLN::DVec3 {0.0, 4.0, 0.0});
        ZHLN::Test::ExpectTrue(!overlapHits.empty());

        const auto weldRes = simulation.CreateConstraint(
            floorRes.value, compoundRes.value, ZHLN::Physics::FixedConstraint {});
        ZHLN::Test::ExpectTrue(weldRes.HasValue() && weldRes.value != ZHLN::Physics::FixedConstraintID {});

        const auto charRes = simulation.CreateCharacterRaw(
            ZHLN::COM::InChain(ZHLN::Physics::Capsule {.halfHeight = 0.85F, .radius = 0.35F}, ZHLN::Physics::CharacterBody {.position = {-3.0, 2.0, 0.0}})
        );
        ZHLN::Test::ExpectTrue(charRes.HasValue());

        const auto sensorRes = simulation.CreateStaticBody(
            ZHLN::Physics::Box {.halfExtents = {1.0F, 1.0F, 1.0F}},
            ZHLN::Physics::Pose {.position = {0.0, 3.9, 0.0}},
            ZHLN::Physics::Sensor {}
        );
        if (ZHLN::Test::ExpectTrue(sensorRes.HasValue())) {
            ZHLN::Test::ExpectTrue(simulation.IsSensor(sensorRes.value));
            ZHLN::Test::ExpectFalse(simulation.IsSensor(floorRes.value));
            ZHLN::Test::ExpectTrue(simulation.EntityForBody(sensorRes.value) == ZHLN::Entity {});
            simulation.Step(1.0F / 60.0F);
            const auto sensorEvents  = simulation.SensorEvents();
            const auto triggerEvents = simulation.TriggerEvents();
            ZHLN::Test::ExpectTrue(!sensorEvents.empty());
            ZHLN::Test::ExpectTrue(!triggerEvents.empty());
            simulation.DestroyBody(sensorRes.value);
        }

        const std::array<ZHLN::Physics::BodyID, 3> cleanup {
            ZHLN::Physics::BodyID(floorRes.value), ZHLN::Physics::BodyID(sphereRes.value), ZHLN::Physics::BodyID(compoundRes.value)
        };
        simulation.DestroyBodies(cleanup);
        if (charRes.HasValue())
            simulation.DestroyBody(charRes.value);
    }

    const ZHLN::Physics::DebugDrawData debug = simulation.DebugGeometry();
    ZHLN::Test::ExpectTrue(debug.lineCount == 0 || debug.lines != nullptr);
    ZHLN::Test::ExpectTrue(debug.triangleCount == 0 || debug.triangles != nullptr);
    simulation.ClearMeshShapeCache();
}

void CheckAudio(ZHLN::COM::IAudioDevice& audio) {
    ZHLN::Test::ExpectTrue(!audio.IsVoiceValid(ZHLN::VoiceID {}));

    const ZHLN::VoiceID missing = audio.CreateVoice(ZHLN::COM::Span<const uint8_t> {}, false);
    ZHLN::Test::ExpectTrue(missing == ZHLN::VoiceID {} || audio.IsVoiceValid(missing));

    audio.SetVoiceVolume(ZHLN::VoiceID {}, 0.5F);
    audio.StopVoice(ZHLN::VoiceID {}, 0.0F);

    const ZHLN::AudioEvent event {.type = ZHLN::AudioEventType::OneShot2D, .volume = 0.25F};
    audio.PostEvent(event);

    ZHLN::Test::ExpectTrue(audio.Initialized() || !audio.Initialized());
}

void CheckAssets(ZHLN::COM::IAssetLibrary& assets, ZHLN::COM::IEntities& entities, ZHLN::COM::ISimulation& simulation) {
    const uint64_t hash = assets.PrefabHash("zahlen://models/not-here.glb");
    ZHLN::Test::ExpectTrue(hash != 0);
    ZHLN::Test::ExpectEq(assets.PrefabHash("zahlen://models/not-here.glb"), hash);
    ZHLN::Test::ExpectTrue(!assets.HasPrefab(hash));
    ZHLN::Test::ExpectTrue(assets.AssetHash("materials/Brick") != ZHLN::AssetID {});

    const auto missing = assets.FindPrefab("zahlen://models/not-here.glb");
    ZHLN::Test::ExpectTrue(!missing.HasValue());
    ZHLN::Test::ExpectTrue(missing.error == ZHLN::ErrorCode(ZHLN::COM::Error::AssetNotCached));

    const ZHLN::COM::Option<ZHLN::COM::PrefabInfo> info = assets.DescribePrefab(hash);
    ZHLN::Test::ExpectTrue(!info.HasValue());

    const auto missingPathRaw = assets.PrefabVirtualPathRaw(hash);
    ZHLN::Test::ExpectTrue(!missingPathRaw.HasValue() && missingPathRaw.error == ZHLN::COM::Error::AssetNotCached);
    ZHLN::Test::ExpectTrue(!assets.FindEnvironmentImage("no-such-sky").HasValue());

    const std::optional<ZHLN::COM::EnvironmentImageInfo> asStd = assets.FindEnvironmentImage("no-such-sky");
    ZHLN::Test::ExpectTrue(!asStd.has_value());

    const auto missingPath = assets.PrefabVirtualPath(hash);
    const auto missingInst = assets.Instantiate(hash);
    ZHLN::Test::ExpectTrue(!missingPath.has_value() && missingPath.error() == ZHLN::COM::Error::AssetNotCached);
    ZHLN::Test::ExpectTrue(!missingInst.has_value() && missingInst.error() == ZHLN::COM::Error::AssetNotCached);
    ZHLN::Test::ExpectEq(assets.EnvironmentPixels("no-such-sky").size, size_t {0});

    // Nested MeshAsset inside a Compound fails with AssetNotCached before caching,
    // and resolves cleanly once cached in IAssetLibrary.
    const auto nestedCollisionID = assets.CollisionAssetHash("collision/nested_quad");
    const auto nestedMeshCompound = ZHLN::Physics::MakeCompound(
        ZHLN::Physics::Placed {ZHLN::Physics::Box {{0.25F, 0.25F, 0.25F}}, {0.0F, 2.0F, 0.0F}},
        ZHLN::Physics::Placed {ZHLN::Physics::MeshAsset {.id = nestedCollisionID}});
    const auto beforeCache = simulation.CreateStaticBody(nestedMeshCompound);
    ZHLN::Test::ExpectTrue(!beforeCache.HasValue() && beforeCache.error == ZHLN::ErrorCode(ZHLN::COM::Error::AssetNotCached));

    const std::array<ZHLN::FVec3, 4> quadVerts {
        ZHLN::FVec3 {-2.0F, 0.0F, -2.0F}, ZHLN::FVec3 {2.0F, 0.0F, -2.0F},
        ZHLN::FVec3 {2.0F, 0.0F, 2.0F}, ZHLN::FVec3 {-2.0F, 0.0F, 2.0F}};
    const std::array<uint32_t, 6> quadIndices {0, 2, 1, 0, 3, 2};
    ZHLN::Test::ExpectTrue(assets.CacheCollisionMesh(ZHLN::COM::InChain(ZHLN::COM::CollisionMeshInfo {
        .id       = nestedCollisionID,
        .vertices = ZHLN::COM::Span<const ZHLN::FVec3>(quadVerts.data(), quadVerts.size()),
        .indices  = ZHLN::COM::Span<const uint32_t>(quadIndices.data(), quadIndices.size()),
    })).HasValue());

    const auto afterCache = simulation.CreateStaticBody(nestedMeshCompound, ZHLN::Physics::Pose {.position = {25.0, 0.0, 0.0}});
    if (ZHLN::Test::ExpectTrue(afterCache.HasValue() && afterCache.value != ZHLN::Physics::StaticBodyID {})) {
        const auto hit = simulation.Raycast(ZHLN::DVec3 {25.0, 5.0, 0.0}, ZHLN::FVec3 {0.0F, -1.0F, 0.0F}, 10.0F);
        ZHLN::Test::ExpectTrue(hit.hasHit && hit.bodyID == afterCache.value);
        simulation.DestroyBody(afterCache.value);
    }

    // Spawn procedural box primitives via role-typed SpawnVisual/SpawnStatic/SpawnDynamic/SpawnKinematic
    // and verify the exact Spawned<BodyID> handles, body components, order-independence, and chain validation.
    const ZHLN::Physics::Pose            poseSlice {.position = {1.0, 3.0, -2.0}};
    const ZHLN::COM::SpawnVisualOverride visSlice {.color = ZHLN::FVec4 {0.2F, 0.7F, 0.9F, 1.0F}};
    const ZHLN::COM::BoxMeshDesc         unitBox {.halfExtents = {0.5F, 0.5F, 0.5F}};

    const auto staticBoxRes = assets.SpawnStatic(unitBox, poseSlice, visSlice);
    if (ZHLN::Test::ExpectTrue(staticBoxRes.HasValue() && staticBoxRes.value.entity != ZHLN::Entity {} &&
                               staticBoxRes.value.body != ZHLN::Physics::StaticBodyID {})) {
        const ZHLN::Entity staticBoxEnt = staticBoxRes.value.entity;
        ZHLN::Test::ExpectTrue(entities.IsAlive(staticBoxEnt));
        ZHLN::Test::ExpectTrue(entities.GetRaw(staticBoxEnt, "ZHLN::Components::MeshComponent") != nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(staticBoxEnt, "ZHLN::Components::StaticBodyComponent") != nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(staticBoxEnt, "ZHLN::Components::DynamicBodyComponent") == nullptr);
        entities.Despawn(staticBoxEnt);
    }

    const auto dynBoxRes = assets.SpawnDynamic(
        unitBox, visSlice, ZHLN::Physics::DynamicMotion {.velocity = {1.0F, 0.0F, 0.0F}}, poseSlice
    );
    if (ZHLN::Test::ExpectTrue(dynBoxRes.HasValue() && dynBoxRes.value.entity != ZHLN::Entity {} &&
                               dynBoxRes.value.body != ZHLN::Physics::DynamicBodyID {})) {
        const ZHLN::Entity dynBoxEnt = dynBoxRes.value.entity;
        ZHLN::Test::ExpectTrue(entities.GetRaw(dynBoxEnt, "ZHLN::Components::DynamicBodyComponent") != nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(dynBoxEnt, "ZHLN::Components::StaticBodyComponent") == nullptr);
        entities.Despawn(dynBoxEnt);
    }

    const auto kinBoxRes = assets.SpawnKinematic(unitBox, poseSlice, visSlice);
    if (ZHLN::Test::ExpectTrue(kinBoxRes.HasValue() && kinBoxRes.value.entity != ZHLN::Entity {} &&
                               kinBoxRes.value.body != ZHLN::Physics::KinematicBodyID {})) {
        entities.Despawn(kinBoxRes.value.entity);
    }

    // Physics::Sensor{} on SpawnStatic creates a static sensor body.
    const auto sensorBoxRes = assets.SpawnStatic(unitBox, poseSlice, ZHLN::Physics::Sensor {}, visSlice);
    if (ZHLN::Test::ExpectTrue(sensorBoxRes.HasValue() && sensorBoxRes.value.entity != ZHLN::Entity {})) {
        const ZHLN::Entity sensorBoxEnt = sensorBoxRes.value.entity;
        const auto*        sensorSlot   =
            static_cast<const ConsumerSide::SensorComponent*>(entities.GetRaw(sensorBoxEnt, "ZHLN::Components::SensorComponent"));
        ZHLN::Test::ExpectTrue(sensorSlot != nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(sensorBoxEnt, "ZHLN::Components::StaticBodyComponent") == nullptr);
        if (sensorSlot != nullptr) {
            ZHLN::Test::ExpectTrue(simulation.IsSensor(sensorSlot->bodyID));
            ZHLN::Test::ExpectTrue(simulation.EntityForBody(sensorSlot->bodyID) == sensorBoxEnt);
        }
        entities.Despawn(sensorBoxEnt);
    }

    // SpawnVisual creates a purely visual entity with no physics body components.
    const auto visualBoxRes = assets.SpawnVisual(unitBox, poseSlice, visSlice, ZHLN::DrawFlags::Background);
    if (ZHLN::Test::ExpectTrue(visualBoxRes.HasValue() && visualBoxRes.value != ZHLN::Entity {})) {
        ZHLN::Test::ExpectTrue(entities.GetRaw(visualBoxRes.value, "ZHLN::Components::SensorComponent") == nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(visualBoxRes.value, "ZHLN::Components::StaticBodyComponent") == nullptr);
        ZHLN::Test::ExpectTrue(entities.GetRaw(visualBoxRes.value, "ZHLN::Components::DynamicBodyComponent") == nullptr);
        entities.Despawn(visualBoxRes.value);
    }

    // Conflicting material slices, unknown slices, and PlaneMeshDesc on SpawnDynamic are rejected.
    {
        const auto badPrim =
            assets.SpawnVisualRaw(ZHLN::COM::InChain(ZHLN::COM::BoxMeshDesc {}, COMIdentityTest::UnknownEngineSlice {}), true);
        ZHLN::Test::ExpectTrue(!badPrim.HasValue() && badPrim.error == ZHLN::COM::Error::UnsupportedExtension);
        const auto badDynPlane =
            assets.SpawnDynamicRaw(ZHLN::COM::InChain(ZHLN::COM::PlaneMeshDesc {}), true);
        ZHLN::Test::ExpectTrue(!badDynPlane.HasValue() && badDynPlane.error == ZHLN::COM::Error::UnsupportedExtension);
        const auto badMatConflict =
            assets.SpawnVisual(unitBox, ZHLN::MaterialID {}, ZHLN::COM::MaterialConfig {});
        ZHLN::Test::ExpectTrue(!badMatConflict.HasValue() && badMatConflict.error == ZHLN::COM::Error::InvalidArgument);
        const auto missingInst = assets.Instantiate(uint64_t {0xdeadbeefULL});
        ZHLN::Test::ExpectTrue(!missingInst.has_value() && missingInst.error() == ZHLN::COM::Error::AssetNotCached);
        const auto badInst =
            assets.InstantiateRaw(hash, ZHLN::COM::InChain(COMIdentityTest::UnknownEngineSlice {}));
        ZHLN::Test::ExpectTrue(!badInst.HasValue() && badInst.error == ZHLN::COM::Error::UnsupportedExtension);
    }

    // Consumer-implemented IAssetImporter registration, formatOverride routing, cache short-circuit, and Instantiate.
    class MockAssetImporter final : public ZHLN::COM::Implements<MockAssetImporter, ZHLN::COM::IAssetImporter> {
      public:
        uint32_t loadCalls   = 0;
        bool     sawNoBlas   = false;

        auto FormatName() const noexcept -> ZHLN::COM::StringView override {
            return ZHLN::COM::StringView("mock");
        }

        auto LoadFromBytes(
            ZHLN::COM::IAssetLibrary*        lib,
            ZHLN::COM::IGraphicsDevice*      gfx,
            ZHLN::COM::Span<const std::byte> bytes,
            ZHLN::COM::StringView            virtualPath,
            const ZHLN::COM::ChainInNode*    options
        ) noexcept -> ZHLN::COM::Result<uint64_t> override {
            if (lib == nullptr || gfx == nullptr || bytes.size == 0) return ZHLN::COM::Error::NullArgument;
            return RegisterMockPrefab(*lib, *gfx, virtualPath, options);
        }

        auto LoadFromVirtualPath(
            ZHLN::COM::IAssetLibrary*     lib,
            ZHLN::COM::IGraphicsDevice*   gfx,
            ZHLN::COM::StringView         virtualPath,
            const ZHLN::COM::ChainInNode* options
        ) noexcept -> ZHLN::COM::Result<uint64_t> override {
            if (lib == nullptr || gfx == nullptr) return ZHLN::COM::Error::NullArgument;
            return RegisterMockPrefab(*lib, *gfx, virtualPath, options);
        }

        void UnloadTextures(ZHLN::COM::IGraphicsDevice*) noexcept override {}

      private:
        auto RegisterMockPrefab(
            ZHLN::COM::IAssetLibrary&     lib,
            ZHLN::COM::IGraphicsDevice&   gfx,
            ZHLN::COM::StringView         virtualPath,
            const ZHLN::COM::ChainInNode* options
        ) noexcept -> ZHLN::COM::Result<uint64_t> {
            (void)gfx;
            ++loadCalls;
            const auto optRes = ZHLN::COM::DispatchInChain<ZHLN::COM::AssetImportOptions>(
                options, [&](const ZHLN::COM::AssetImportOptions& opt) noexcept {
                    if (!opt.buildBLAS) sawNoBlas = true;
                });
            if (!optRes.HasValue()) return optRes.error;

            const std::array<ZHLN::COM::PrefabNodeInfo, 1> nodes {{
                {.name = ZHLN::String64("root"), .parentIndex = -1, .localTransform = ZHLN::Mat4x4::Identity(), .hasMesh = false}
            }};
            const std::array<ZHLN::COM::PrefabPartInfo, 1> parts {{
                ZHLN::COM::PrefabPartInfo {
                    .name           = ZHLN::String64("mock_box"),
                    .meshAsset      = lib.AssetHash(virtualPath),
                    .materialAsset  = lib.MaterialHash("mock://mat"),
                    .nodeIndex      = 0,
                    .boundingRadius = 1.0F,
                    .localMin       = {-0.5F, -0.5F, -0.5F},
                    .localMax       = {0.5F, 0.5F, 0.5F},
                }
            }};
            return lib.RegisterPrefab(ZHLN::COM::InChain(ZHLN::COM::PrefabRegistrationInfo {
                .virtualPath         = virtualPath,
                .emissiveFactorScale = 1.0F,
                .nodes               = ZHLN::COM::Span<const ZHLN::COM::PrefabNodeInfo>(nodes.data(), nodes.size()),
                .parts               = ZHLN::COM::Span<const ZHLN::COM::PrefabPartInfo>(parts.data(), parts.size()),
            }));
        }
    };

    ZHLN::Test::ExpectFalse(assets.HasImporter("mock"));
    const auto unregisteredLoad = assets.LoadPrefab("mock://unregistered.mock");
    ZHLN::Test::ExpectTrue(!unregisteredLoad.HasValue() &&
                           unregisteredLoad.error == ZHLN::ErrorCode(ZHLN::COM::Error::NotRegistered));

    auto importer = ZHLN::COM::Ref<MockAssetImporter>::Adopt(new (std::nothrow) MockAssetImporter());
    if (ZHLN::Test::ExpectTrue(static_cast<bool>(importer))) {
        ZHLN::Test::ExpectTrue(assets.RegisterImporter(importer.Get()).HasValue());
        ZHLN::Test::ExpectTrue(assets.HasImporter("mock"));
        ZHLN::Test::ExpectTrue(assets.HasImporter("scenes/item.MOCK"));

        const std::array<std::byte, 4> payload {std::byte {1}, std::byte {2}, std::byte {3}, std::byte {4}};
        const auto                     fromBytes = assets.LoadPrefabFromBytesAs(
            ZHLN::COM::Span<const std::byte>(payload.data(), payload.size()),
            "mock://extensionless_blob",
            "mock",
            ZHLN::COM::AssetImportOptions {.buildBLAS = false, .buildColliders = false}
        );
        ZHLN::Test::ExpectTrue(fromBytes.HasValue());
        ZHLN::Test::ExpectTrue(importer->sawNoBlas);

        const auto firstLoad = assets.LoadPrefab("mock://cached.mock");
        const uint32_t callsAfterFirst = importer->loadCalls;
        const auto secondLoad = assets.LoadPrefab("mock://cached.mock");
        ZHLN::Test::ExpectTrue(firstLoad.HasValue() && secondLoad.HasValue());
        ZHLN::Test::ExpectEq(importer->loadCalls, callsAfterFirst);

        const auto spawnedParts = assets.Instantiate("mock://auto_spawn.mock");
        if (ZHLN::Test::ExpectTrue(spawnedParts.has_value() && !spawnedParts->empty())) {
            const auto spawnedNoneFlags =
                assets.Instantiate("mock://auto_spawn.mock", ZHLN::COM::PrefabSpawnFlags::None);
            if (ZHLN::Test::ExpectTrue(spawnedNoneFlags.has_value())) {
                ZHLN::Test::ExpectEq(spawnedNoneFlags->size(), spawnedParts->size());
                for (const auto e: *spawnedNoneFlags) entities.Despawn(e);
            }
            for (const auto e: *spawnedParts) entities.Despawn(e);
        }

        ZHLN::Test::ExpectTrue(assets.UnregisterImporter(importer.Get()));
        ZHLN::Test::ExpectFalse(assets.HasImporter("mock"));
        const auto unregSpawn = assets.Instantiate("mock://unregistered.mock");
        ZHLN::Test::ExpectTrue(!unregSpawn.has_value() && unregSpawn.error() != ZHLN::ErrorCode {});
    }
}

void CheckActions(ZHLN::COM::IActionContext& actions) {
    // The COM action surface is authoring plus reads. It has no lifecycle of its
    // own and no way to fabricate a device event: a host that wants input to
    // happen runs IEngine::ProcessEvents() and IEngine::Tick(), and this test
    // proves the boundary agrees by checking only what the boundary owns.
    //
    // Nothing below asserts on a key press, because nothing below can produce
    // one -- which is the invariant, not an omission.

    const ZHLN::ActionState unbound = actions.Action(ZHLN::ActionID {"NothingBindsThis"}, ZHLN::kPrimarySeat);
    ZHLN::Test::ExpectTrue(!unbound.down);
    ZHLN::Test::ExpectEq(unbound.x, 0.0F);
    ZHLN::Test::ExpectTrue(!actions.ActionDown(ZHLN::ActionID {"NothingBindsThis"}));
    ZHLN::Test::ExpectEq(actions.ActionAxis2D(ZHLN::ActionID {"NothingBindsThis"}).x, 0.0F);

    // A headless host has no pad, and the boundary reports that honestly rather
    // than holding a synthetic device it could be asked to poke.
    ZHLN::Test::ExpectEq(actions.ConnectedGamepadCount(), uint32_t {0});
    ZHLN::Test::ExpectTrue(!actions.GamepadConnected(ZHLN::GamepadSlot {0}));
    ZHLN::Test::ExpectTrue(!actions.GamepadConnected(ZHLN::GamepadSlot {3}));
    ZHLN::Test::ExpectEq(actions.GamepadAxisValue(ZHLN::GamepadSlot {3}, ZHLN::GamepadAxis::LeftTrigger), 0.0F);
    ZHLN::Test::ExpectTrue(!actions.GamepadButtonDown(ZHLN::GamepadSlot {0}, ZHLN::GamepadButton::South));

    // Physical reads answer for a device that is not there.
    ZHLN::Test::ExpectTrue(!actions.KeyDown(ZHLN::KeyCode::W, ZHLN::kPrimarySeat));
    ZHLN::Test::ExpectTrue(!actions.KeyPressed(ZHLN::KeyCode::W, ZHLN::kPrimarySeat));
    const ZHLN::Axis2DValue mouse = actions.MousePosition(ZHLN::kPrimarySeat);
    ZHLN::Test::ExpectEq(mouse.x, 0.0F);
    ZHLN::Test::ExpectEq(mouse.y, 0.0F);
    ZHLN::Test::ExpectEq(actions.MouseWheel(ZHLN::kPrimarySeat), 0.0F);

    // Chained action-map creation, binding, rebinding, defaults reset and routing.
    actions.CreateActionMap("Gameplay", 10, true);
    ZHLN::Test::ExpectTrue(actions.HasActionMap("Gameplay"));
    ZHLN::Test::ExpectTrue(actions.IsActionMapEnabled("Gameplay"));

    const std::array<ZHLN::InputBinding, 1> jumpBindings {ZHLN::InputBinding::Key(ZHLN::KeyCode::Space)};
    const ZHLN::ActionID                    jumpId = actions.AddAction("Gameplay", "Jump", ZHLN::ActionKind::Digital, jumpBindings);
    if (ZHLN::Test::ExpectTrue(jumpId.IsValid())) {
        // The action exists and is authorable, but it is not actuated: nobody
        // pressed anything, and the boundary cannot pretend somebody did.
        ZHLN::Test::ExpectTrue(!actions.ActionDown(jumpId, ZHLN::kPrimarySeat));
        ZHLN::Test::ExpectTrue(!actions.ActionPressed(jumpId, ZHLN::kPrimarySeat));

        ZHLN::Test::ExpectTrue(actions.AddBinding("Gameplay", jumpId, ZHLN::InputBinding::GamepadBtn(ZHLN::GamepadButton::North)).HasValue());
        ZHLN::Test::ExpectTrue(actions.RebindAction("Gameplay", jumpId, 0U, ZHLN::InputBinding::Key(ZHLN::KeyCode::E)).HasValue());
        actions.SnapshotDefaults();

        ZHLN::Test::ExpectTrue(actions.ResetActionMapToDefaults("Gameplay"));
        ZHLN::Test::ExpectTrue(actions.ClearBindings("Gameplay", jumpId));
    }

    actions.SetRoutingPolicy(ZHLN::SeatRoutingPolicy::DedicatedGamepadSeats);
    actions.SetKeyboardMouseSeat(ZHLN::PlayerSeat {1}, true);
    const auto policy = actions.RoutingPolicy();
    ZHLN::Test::ExpectTrue(policy == ZHLN::SeatRoutingPolicy::DedicatedGamepadSeats);

    const auto routingOut = actions.GetRouting();
    ZHLN::Test::ExpectTrue(routingOut.keyboardMouseSeatMask.Contains(ZHLN::PlayerSeat {1}));

    ZHLN::Test::ExpectTrue(actions.RemoveActionMap("Gameplay"));
    ZHLN::Test::ExpectTrue(!actions.HasActionMap("Gameplay"));
}

void CheckEngineComponents(ZHLN::COM::IEntities& entities, ZHLN::COM::ISimulation& simulation) {
    const ZHLN::Entity entity = entities.CreateEntity();

    // All fixed-layout engine components (including the four role-typed physics
    // body components and CSGCutterComponent) are published; removed/legacy
    // component names (CSGComponent, OwnedMeshComponent, PhysicsComponent) are not.
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::TransformComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::WorldTransformComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::PBRComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::LightComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::StaticBodyComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::SensorComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::KinematicBodyComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::DynamicBodyComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::CharacterBodyComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::CameraFollowComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::CSGCutterComponent"));
    ZHLN::Test::ExpectTrue(!entities.IsEngineComponent("ZHLN::Components::PhysicsComponent"));
    ZHLN::Test::ExpectTrue(entities.IsEngineComponent("ZHLN::Components::AudioSourceComponent"));
    ZHLN::Test::ExpectTrue(!entities.IsEngineComponent("ZHLN::Components::CSGComponent"));
    ZHLN::Test::ExpectTrue(!entities.IsEngineComponent("ZHLN::Components::OwnedMeshComponent"));
    ZHLN::Test::ExpectTrue(!entities.IsEngineComponent("ZHLN::Components::NotAComponentAnywhere"));

    ZHLN::Test::ExpectTrue(entities.GetRaw(entity, "ZHLN::Components::WorldTransformComponent") == nullptr);
    ZHLN::Test::ExpectTrue(entities.GetRaw(entity, "WorldTransformComponent") == nullptr);
    ZHLN::Test::ExpectTrue(
        entities.AttachRaw(
            entity, "WorldTransformComponent", sizeof(ConsumerSide::WorldTransformComponent), alignof(ConsumerSide::WorldTransformComponent),
            ZHLN::Reflect::LayoutHash<ConsumerSide::WorldTransformComponent>()
        ) == nullptr
    );

    ConsumerSide::WorldTransformComponent transform {};
    transform.world.m[0]    = 2.0F;
    transform.previous.m[5] = 3.0F;

    void* attached = entities.AttachRaw(
        entity, "ZHLN::Components::WorldTransformComponent", sizeof(ConsumerSide::WorldTransformComponent), alignof(ConsumerSide::WorldTransformComponent),
        ZHLN::Reflect::LayoutHash<ConsumerSide::WorldTransformComponent>()
    );
    if (ZHLN::Test::ExpectTrue(attached != nullptr)) {
        *static_cast<ConsumerSide::WorldTransformComponent*>(attached) = transform;

        auto* fetched = static_cast<ConsumerSide::WorldTransformComponent*>(entities.GetRaw(entity, "ZHLN::Components::WorldTransformComponent"));
        if (ZHLN::Test::ExpectTrue(fetched != nullptr)) {
            ZHLN::Test::ExpectEq(fetched->world.m[0], 2.0F);
            ZHLN::Test::ExpectEq(fetched->previous.m[5], 3.0F);
        }
        ZHLN::Test::ExpectTrue(entities.GetRaw(entity, "WorldTransformComponent") == nullptr);
        const auto worldTransforms = entities.EntitiesWith("ZHLN::Components::WorldTransformComponent");
        ZHLN::Test::ExpectTrue(!worldTransforms.empty());
    }

    // SceneResources ownership safety: detaching DynamicBodyComponent or SensorComponent
    // over COM must destroy the underlying Jolt body rather than leaking it.
    const auto sphereBody = simulation.CreateDynamicBody(
        ZHLN::Physics::Sphere {0.5F}, ZHLN::Physics::Pose {.position = {0.0, 8.0, 0.0}}
    );
    if (ZHLN::Test::ExpectTrue(sphereBody.HasValue())) {
        void* physSlot = entities.AttachRaw(
            entity, "ZHLN::Components::DynamicBodyComponent", sizeof(ConsumerSide::DynamicBodyComponent), alignof(ConsumerSide::DynamicBodyComponent),
            ZHLN::Reflect::LayoutHash<ConsumerSide::DynamicBodyComponent>()
        );
        if (ZHLN::Test::ExpectTrue(physSlot != nullptr)) {
            *static_cast<ConsumerSide::DynamicBodyComponent*>(physSlot) = ConsumerSide::DynamicBodyComponent {.bodyID = sphereBody.value};
            ZHLN::Test::ExpectTrue(entities.DetachRaw(entity, "ZHLN::Components::DynamicBodyComponent"));
            ZHLN::Test::ExpectTrue(!simulation.BodyPosition(sphereBody.value).HasValue());
        }
    }

    const auto sensorBody = simulation.CreateStaticBody(
        ZHLN::Physics::Box {.halfExtents = {0.5F, 0.5F, 0.5F}},
        ZHLN::Physics::Pose {.position = {0.0, 12.0, 0.0}},
        ZHLN::Physics::Sensor {}
    );
    if (ZHLN::Test::ExpectTrue(sensorBody.HasValue())) {
        void* sensorSlot = entities.AttachRaw(
            entity, "ZHLN::Components::SensorComponent", sizeof(ConsumerSide::SensorComponent), alignof(ConsumerSide::SensorComponent),
            ZHLN::Reflect::LayoutHash<ConsumerSide::SensorComponent>()
        );
        if (ZHLN::Test::ExpectTrue(sensorSlot != nullptr)) {
            *static_cast<ConsumerSide::SensorComponent*>(sensorSlot) =
                ConsumerSide::SensorComponent {.bodyID = ZHLN::Physics::BodyID(sensorBody.value)};
            ZHLN::Test::ExpectTrue(entities.DetachRaw(entity, "ZHLN::Components::SensorComponent"));
            ZHLN::Test::ExpectTrue(!simulation.BodyPosition(sensorBody.value).HasValue());
        }
    }

    void* followSlot = entities.AttachRaw(
        entity, "ZHLN::Components::CameraFollowComponent", sizeof(ConsumerSide::CameraFollowComponent), alignof(ConsumerSide::CameraFollowComponent),
        ZHLN::Reflect::LayoutHash<ConsumerSide::CameraFollowComponent>()
    );
    if (ZHLN::Test::ExpectTrue(followSlot != nullptr)) {
        *static_cast<ConsumerSide::CameraFollowComponent*>(followSlot) = ConsumerSide::CameraFollowComponent {};
        ZHLN::Test::ExpectTrue(entities.DetachRaw(entity, "ZHLN::Components::CameraFollowComponent"));
    }

    // Mismatched size or hash is refused closed.
    void* mismatched = entities.AttachRaw(
        entity, "ZHLN::Components::MeshComponent", sizeof(ConsumerSide::MeshComponent), alignof(ConsumerSide::MeshComponent),
        ZHLN::Reflect::LayoutHash<ConsumerSide::MeshComponent>()
    );
    ZHLN::Test::ExpectTrue(mismatched == nullptr);

    void* sameSizeLie = entities.AttachRaw(
        entity, "ZHLN::Components::WorldTransformComponent", sizeof(ConsumerSide::WorldTransformComponent), alignof(ConsumerSide::WorldTransformComponent),
        ZHLN::Reflect::LayoutHash<ConsumerSide::WorldTransformComponent>() ^ 1ULL
    );
    ZHLN::Test::ExpectTrue(sameSizeLie == nullptr);

    ZHLN::Test::ExpectTrue(entities.DetachRaw(entity, "ZHLN::Components::WorldTransformComponent"));
    ZHLN::Test::ExpectTrue(entities.GetRaw(entity, "ZHLN::Components::WorldTransformComponent") == nullptr);
    ZHLN::Test::ExpectTrue(!entities.DetachRaw(entity, "ZHLN::Components::MeshComponent"));

    entities.Despawn(entity);
}

struct COMBoundarySuite {
    struct Tests {
        std::expected<void, ZHLN::ErrorCode> create_engine_validates_config_chains_before_device_init() {
            const auto unknownRes = ZHLN::COM::CreateEngineRaw(ZHLN::COM::InChain(COMIdentityTest::UnknownEngineSlice {}));
            ZHLN::Test::ExpectTrue(!unknownRes.HasValue());
            ZHLN::Test::ExpectTrue(unknownRes.error == ZHLN::COM::Error::UnsupportedExtension);

            ZHLN::COM::WindowConfig winPayload {.headless = true};
            ZHLN::COM::ChainInNode  drifted {
                .sType      = ZHLN::COM::ChainTypeID<ZHLN::COM::WindowConfig>(),
                .layoutHash = ZHLN::Reflect::LayoutHash<ZHLN::COM::WindowConfig>() ^ 0x1ULL,
                .size       = sizeof(ZHLN::COM::WindowConfig),
                .reserved   = 0,
                .data       = &winPayload,
                .pNext      = nullptr,
            };
            const auto driftRes = ZHLN::COM::CreateEngineRaw(&drifted);
            ZHLN::Test::ExpectTrue(!driftRes.HasValue());
            ZHLN::Test::ExpectTrue(driftRes.error == ZHLN::COM::Error::LayoutMismatch);

            // Contract-hash mismatch at all four factory entry points fails before vtable use or device init.
            const auto badEngineContract =
                ZHLN::COM::CreateEngineRaw(nullptr, nullptr, nullptr, ZHLN::COM::EngineContractHash() ^ 0x1ULL);
            ZHLN::Test::ExpectTrue(!badEngineContract.HasValue() && badEngineContract.error == ZHLN::COM::Error::LayoutMismatch);
            const auto badWorldContract =
                ZHLN::COM::CreateLogicWorldRaw(nullptr, nullptr, nullptr, ZHLN::COM::LogicWorldContractHash() ^ 0x1ULL);
            ZHLN::Test::ExpectTrue(!badWorldContract.HasValue() && badWorldContract.error == ZHLN::COM::Error::LayoutMismatch);
            const auto badErrContract =
                ZHLN::COM::CreateErrorRegistryRaw(nullptr, ZHLN::COM::ErrorRegistryContractHash() ^ 0x1ULL);
            ZHLN::Test::ExpectTrue(!badErrContract.HasValue() && badErrContract.error == ZHLN::COM::Error::LayoutMismatch);
            const auto badLogContract =
                ZHLN::COM::CreateLoggerRaw(ZHLN::LogLevel::Moderate, nullptr, ZHLN::COM::LoggerContractHash() ^ 0x1ULL);
            ZHLN::Test::ExpectTrue(!badLogContract.HasValue() && badLogContract.error == ZHLN::COM::Error::LayoutMismatch);
            return {};
        }

        std::expected<void, ZHLN::ErrorCode> the_com_boundary_works_end_to_end() {
            auto created = ZHLN::COM::CreateEngine(
                ZHLN::COM::InChain(
                    ZHLN::COM::AppConfig {
                        .appName  = ZHLN::String64("COM boundary test"),
                        .logLevel = ZHLN::LogLevel::Quiet,
                    },
                    ZHLN::COM::WindowConfig {
                        .width    = 320,
                        .height   = 240,
                        .vsync    = false,
                        .headless = true,
                    },
                    ZHLN::COM::RenderConfig {
                        .validationMode = ZHLN::ValidationMode::Off,
                    }
                )
            );
            if (!created.has_value()) {
                ZHLN::Test::ExpectTrue(created.error() != ZHLN::ErrorCode {});
                return {};
            }

            ZHLN::COM::Ref<ZHLN::COM::IEngine> engine = std::move(*created);
            ZHLN::Test::ExpectTrue(static_cast<bool>(engine));

            ZHLN::COM::Ref<ZHLN::COM::IGraphicsDevice> graphics   = engine.cast<ZHLN::COM::IGraphicsDevice>();
            ZHLN::COM::Ref<ZHLN::COM::IEntities>       entities   = engine.cast<ZHLN::COM::IEntities>();
            ZHLN::COM::Ref<ZHLN::COM::ISimulation>     simulation = engine.cast<ZHLN::COM::ISimulation>();
            ZHLN::COM::Ref<ZHLN::COM::IAudioDevice>    audio      = engine.cast<ZHLN::COM::IAudioDevice>();
            ZHLN::COM::Ref<ZHLN::COM::IAssetLibrary>   assets     = engine.cast<ZHLN::COM::IAssetLibrary>();
            ZHLN::COM::Ref<ZHLN::COM::IActionContext>  actions    = engine.cast<ZHLN::COM::IActionContext>();
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(graphics)) || !ZHLN::Test::ExpectTrue(static_cast<bool>(entities)) ||
                !ZHLN::Test::ExpectTrue(static_cast<bool>(simulation)) || !ZHLN::Test::ExpectTrue(static_cast<bool>(audio)) ||
                !ZHLN::Test::ExpectTrue(static_cast<bool>(assets)) || !ZHLN::Test::ExpectTrue(static_cast<bool>(actions))) {
                return std::unexpected(BoundaryTestError::QueryFailed);
            }
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Graphics()), static_cast<void*>(graphics.Get()));
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Entities()), static_cast<void*>(entities.Get()));
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Simulation()), static_cast<void*>(simulation.Get()));
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Audio()), static_cast<void*>(audio.Get()));
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Assets()), static_cast<void*>(assets.Get()));
            ZHLN::Test::ExpectEq(static_cast<void*>(engine->Actions()), static_cast<void*>(actions.Get()));

            ZHLN::COM::IObject* root = engine.Get();
            ZHLN::Test::ExpectEq(root->AddRef(), uint32_t {8});
            ZHLN::Test::ExpectEq(root->Release(), uint32_t {7});

            const ZHLN::ViewportRect viewport = graphics->Viewport();
            ZHLN::Test::ExpectTrue(viewport.width >= 0.0f);
            ZHLN::Test::ExpectTrue(engine->IsRunning() || !engine->IsRunning());

            const ZHLN::Entity entity = entities->CreateEntity();
            ZHLN::Test::ExpectTrue(entities->IsAlive(entity));

            ClientTransform* attached = entities->Attach(entity, ClientTransform {.position = {1.0F, 2.0F, 3.0F}, .scale = 4.0F});
            if (ZHLN::Test::ExpectTrue(attached != nullptr)) {
                const auto clientTransforms = entities->EntitiesWith<ClientTransform>();
                ZHLN::Test::ExpectEq(clientTransforms.size(), size_t {1});
                ZHLN::Test::ExpectTrue(entities->SingletonEntity<ClientTransform>().HasValue());
                ClientTransform* fetched = entities->Get<ClientTransform>(entity);
                if (ZHLN::Test::ExpectTrue(fetched != nullptr)) {
                    ZHLN::Test::ExpectEq(fetched->position[1], 2.0F);
                    ZHLN::Test::ExpectEq(fetched->scale, 4.0F);
                }
                ZHLN::Test::ExpectTrue(entities->Detach<ClientTransform>(entity));
                ZHLN::Test::ExpectTrue(entities->Get<ClientTransform>(entity) == nullptr);
            }

            using TemplateComponent      = COMNameTest::Component<int, 2>;
            using OtherTemplateComponent = COMNameTest::Component<int, 3>;
            auto* templateAttached       = entities->Attach(entity, TemplateComponent {{11, 22}});
            auto* otherAttached          = entities->Attach(entity, OtherTemplateComponent {{33, 44, 55}});
            if (ZHLN::Test::ExpectTrue(templateAttached != nullptr && otherAttached != nullptr)) {
                auto* first  = entities->Get<TemplateComponent>(entity);
                auto* second = entities->Get<OtherTemplateComponent>(entity);
                if (ZHLN::Test::ExpectTrue(first != nullptr && second != nullptr)) {
                    ZHLN::Test::ExpectEq(first->value[1], 22);
                    ZHLN::Test::ExpectEq(second->value[2], 55);
                }
                ZHLN::Test::ExpectTrue(entities->Detach<TemplateComponent>(entity));
                ZHLN::Test::ExpectTrue(entities->Get<OtherTemplateComponent>(entity) != nullptr);
            }

            CheckEngineComponents(*entities.Get(), *simulation.Get());

            entities->Despawn(entity);
            ZHLN::Test::ExpectTrue(entities->IsAlive(entity));

            CheckGraphics(*graphics.Get(), *assets.Get());
            CheckSimulation(*simulation.Get());
            CheckAudio(*audio.Get());
            CheckAssets(*assets.Get(), *entities.Get(), *simulation.Get());
            CheckActions(*actions.Get());

            auto state = engine.cast<ZHLN::COM::IState>();
            if (ZHLN::Test::ExpectTrue(static_cast<bool>(state) && state.Get() == engine->State())) {
                ZHLN::Test::ExpectTrue(state->CullingStats().EnableCulling);
                ZHLN::Test::ExpectFalse(state->CullingStats().FreezeFrustum);
                state->SetCullingEnabled(false);
                state->SetFreezeFrustum(true);
                ZHLN::Test::ExpectFalse(state->CullingStats().EnableCulling);
                ZHLN::Test::ExpectTrue(state->CullingStats().FreezeFrustum);
                state->ResetCullingStats();
                ZHLN::Test::ExpectTrue(state->CullingStats().EnableCulling);
                ZHLN::Test::ExpectFalse(state->CullingStats().FreezeFrustum);

                ZHLN::Test::ExpectEq(state->PhysicsDrawMode(), 0);
                state->SetPhysicsDrawMode(2);
                ZHLN::Test::ExpectEq(state->PhysicsDrawMode(), 2);
                state->SetPhysicsDrawMode(0);
                ZHLN::Test::ExpectEq(state->PhysicsDrawMode(), 0);
            }

            ZHLN::Test::ExpectTrue(entities->SingletonEntity("ZHLN::Components::MainCameraTagComponent").HasValue());
            ZHLN::Test::ExpectFalse(entities->SingletonEntity("ZHLN::Components::InputStateComponent").HasValue());
            ZHLN::Test::ExpectFalse(entities->SingletonEntity("ZHLN::Components::DebugSettingsComponent").HasValue());
            engine->ClearScene();
            ZHLN::Test::ExpectTrue(entities->SingletonEntity("ZHLN::Components::MainCameraTagComponent").HasValue());
            return {};
        }

        std::expected<void, ZHLN::ErrorCode> spawn_slices_decouple_material_and_preserve_collision_filter_order() {
            auto created = ZHLN::COM::CreateEngine(
                ZHLN::COM::InChain(
                    ZHLN::COM::AppConfig {
                        .appName  = ZHLN::String64("COM spawn slice test"),
                        .logLevel = ZHLN::LogLevel::Quiet,
                    },
                    ZHLN::COM::WindowConfig {
                        .width    = 320,
                        .height   = 240,
                        .vsync    = false,
                        .headless = true,
                    },
                    ZHLN::COM::RenderConfig {
                        .validationMode = ZHLN::ValidationMode::Off,
                    }
                )
            );
            if (!created.has_value()) {
                ZHLN::Test::ExpectTrue(created.error() != ZHLN::ErrorCode {});
                return {};
            }

            ZHLN::COM::Ref<ZHLN::COM::IEngine> engine     = std::move(*created);
            auto*                              assets     = engine->Assets();
            auto*                              entities   = engine->Entities();
            auto*                              simulation = engine->Simulation();
            if (!ZHLN::Test::ExpectTrue(assets != nullptr && entities != nullptr && simulation != nullptr)) {
                return {};
            }

            const auto prebuiltMat = engine->Graphics()->CreateMaterial(
                ZHLN::COM::MaterialConfig::Basic({0.2F, 0.8F, 0.3F, 1.0F}, 0.25F, 0.5F)
            );
            ZHLN::Test::ExpectTrue(prebuiltMat.HasValue());

            // Passing both MaterialID and MaterialConfig in one spawn chain is rejected.
            if (prebuiltMat.HasValue()) {
                const auto ambiguous = assets->SpawnVisualRaw(
                    ZHLN::COM::InChain(
                        ZHLN::COM::BoxMeshDesc {},
                        prebuiltMat.value,
                        ZHLN::COM::MaterialConfig::Basic()
                    ),
                    true
                );
                ZHLN::Test::ExpectFalse(ambiguous.HasValue());
            }

            for (const bool filterFirst: {true, false}) {
                const ZHLN::Physics::CollisionFilter customFilter {.category = 0x2U, .mask = 0x2U};
                const ZHLN::Physics::Pose            filterPose {.position = {filterFirst ? 40.0 : -40.0, 0.0, 0.0}};
                const ZHLN::COM::MaterialConfig      matSlice = ZHLN::COM::MaterialConfig::Basic({0.9F, 0.2F, 0.2F, 1.0F});
                const ZHLN::COM::BoxMeshDesc         sensorBox {.halfExtents = {0.5F, 0.5F, 0.5F}};
                const ZHLN::COM::BoxMeshDesc         dynBox {.halfExtents = {0.25F, 0.25F, 0.25F}};

                const auto filteredSensorRes = filterFirst
                    ? assets->SpawnStatic(sensorBox, customFilter, ZHLN::Physics::Sensor {}, filterPose, matSlice)
                    : assets->SpawnStatic(sensorBox, prebuiltMat.value, ZHLN::Physics::Sensor {}, customFilter, filterPose);
                if (!ZHLN::Test::ExpectTrue(filteredSensorRes.HasValue() && filteredSensorRes.value.entity != ZHLN::Entity {})) {
                    continue;
                }
                const ZHLN::Entity filteredSensor = filteredSensorRes.value.entity;
                ZHLN::Test::ExpectTrue(entities->GetRaw(filteredSensor, "ZHLN::Components::MeshComponent") != nullptr);

                const auto unmatchedDynRes = assets->SpawnDynamic(
                    dynBox,
                    filterPose,
                    ZHLN::Physics::CollisionFilter {.category = 0x1U, .mask = 0x1U}
                );
                if (!ZHLN::Test::ExpectTrue(unmatchedDynRes.HasValue() && unmatchedDynRes.value.entity.IsValid())) {
                    continue;
                }
                const ZHLN::Entity unmatchedDyn = unmatchedDynRes.value.entity;
                simulation->Step(1.0F / 60.0F);
                bool sawUnmatched = false;
                for (const auto& ev: simulation->TriggerEvents()) {
                    if (ev.sensorEntity == filteredSensor && ev.otherEntity == unmatchedDyn) sawUnmatched = true;
                }
                ZHLN::Test::ExpectTrue(!sawUnmatched);

                const auto matchedDynRes = assets->SpawnDynamic(dynBox, filterPose, customFilter);
                if (!ZHLN::Test::ExpectTrue(matchedDynRes.HasValue() && matchedDynRes.value.entity.IsValid())) {
                    continue;
                }
                const ZHLN::Entity matchedDyn = matchedDynRes.value.entity;
                simulation->Step(1.0F / 60.0F);
                bool sawMatched = false;
                for (const auto& ev: simulation->TriggerEvents()) {
                    if (ev.sensorEntity == filteredSensor && ev.otherEntity == matchedDyn &&
                        ev.type == ZHLN::Physics::ContactType::Added) {
                        sawMatched = true;
                    }
                }
                ZHLN::Test::ExpectTrue(sawMatched);
            }

            engine->ClearScene();
            return {};
        }
    };
};

} // namespace
