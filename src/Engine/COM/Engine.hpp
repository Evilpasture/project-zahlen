// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Internal single-allocation COM::Engine declaration shared by the focused
// per-interface adapter translation units under src/Engine/COM/.

#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/COM/ISystemScheduler.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Core/ErrorBridge.hpp>
#include <Zahlen/COM/IProfiler.hpp>
#include <Zahlen/COM/ITaskSystem.hpp>
#include <Engine/Engine.hpp>
#include <Engine/COM/EntityLifecycleList.hpp>
#include <Engine/COM/EventBusAdapter.hpp>
#include <Engine/COM/SystemSchedulerAdapter.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN::Renderer {
struct MaterialBuildDesc;
} // namespace ZHLN::Renderer

namespace ZHLN::COM {

// Validate boundary views before forming std views or doing pointer arithmetic.
template <typename T>
[[nodiscard]] inline bool Valid(Span<T> value) noexcept {
    return value.size == 0 || value.data != nullptr;
}

[[nodiscard]] inline bool Valid(StringView value) noexcept {
    return value.size == 0 || value.data != nullptr;
}

[[nodiscard]] inline auto Text(StringView value) noexcept -> std::string_view {
    return value.size ? std::string_view(value) : std::string_view {};
}

template <typename T>
[[nodiscard]] inline auto ReadNode(const ChainInNode* chain) noexcept -> Result<T> {
    if (!chain) return Error::NullArgument;
    std::optional<T> value;
    const auto result = DispatchInChain<T>(chain, [&](const T& node) -> Result<void> {
        value = node;
        return Success;
    });
    if (!result.HasValue()) return ToComError(result.Error());
    if (!value) return Error::InvalidArgument;
    return *value;
}

[[nodiscard]] constexpr auto SafeView(StringView sv) noexcept -> std::string_view {
    if (sv.data == nullptr || sv.size == 0) {
        return {};
    }
    return {sv.data, sv.size};
}

void PublishEngineComponents(ZHLN::Engine& engine);

class Engine final:
    public Implements<
        Engine,
        IEngine,
        IGraphicsDevice,
        IEntities,
        IEntityLifecycle,
        ISimulation,
        IAudioDevice,
        IActionContext,
        IState,
        IDebugDraw,
        IFramePipeline,
        IWindowHost> {
  public:
    using IGraphicsDevice::CreateBuffer;
    using IGraphicsDevice::CreateRenderTexture;
    using IGraphicsDevice::CreateTexture;
    using IGraphicsDevice::CreateTextureCube;
    using IGraphicsDevice::SetEnvironmentRadiance;
    using IGraphicsDevice::UpdateBuffer;

    // UI geometry is queued on the device, not on a window: a headless engine
    // renders it into its offscreen target the same way a windowed one renders
    // it into a window. The window-side consequence of a submission, syncing
    // the UI capture flags, is applied here because this class owns both.
    void SubmitUI(WindowID window, const ChainInNode* chain) noexcept override;

    Engine(
        std::unique_ptr<ZHLN::Engine> engine,
        Ref<ILogger>                  logger,
        Ref<IServiceRegistry>         services,
        Ref<EventBusAdapter>          events,
        Ref<SystemSchedulerAdapter>   scheduler
    ) noexcept;

    [[nodiscard]] void* QueryInterface(InterfaceID id) noexcept override;
    [[nodiscard]] void* Borrow(InterfaceID id) const noexcept override;
    void                TraceDiagnostics() const noexcept override;

    // True when this engine lends `id`, and QueryInterface and Borrow both
    // consult it before anything else. A subsystem that did not come up is not
    // lent at all: a headless run has no window host, and an engine whose audio
    // device did not initialize has no audio device. One predicate keeps the
    // two entry points from disagreeing about a base subobject this class
    // carries regardless.
    [[nodiscard]] bool LendsInterface(InterfaceID id) const noexcept;

    // --- IEngine ---
    [[nodiscard]] bool IsRunning() const noexcept override;
    void ProcessEvents() noexcept override;
    void RequestClose() noexcept override;
    Result<void> Tick(float dt) noexcept override;
    void ClearScene() noexcept override;
    [[nodiscard]] uint64_t CurrentFrame() const noexcept override;

    // --- IWindowHost ---
    Result<WindowID> AddWindow(const ChainInNode* chain) noexcept override;
    void RemoveWindow(WindowID window) noexcept override;
    [[nodiscard]] bool IsWindowRunning(WindowID window) const noexcept override;
    void CloseWindow(WindowID window) noexcept override;
    void FocusWindow(WindowID window) noexcept override;
    void SetCursorMode(WindowID window, CursorMode mode) noexcept override;
    [[nodiscard]] CursorMode GetCursorMode(WindowID window) const noexcept override;
    void CaptureMouse(WindowID window, bool captured) noexcept override;
    [[nodiscard]] bool IsMouseCaptured(WindowID window) const noexcept override;
    Result<void> SetClipboardText(StringView text) noexcept override;
    Result<IArrayView<char>*> ReadClipboardText() const noexcept override;
    void SetFileDropCallback(WindowID window, FileDropCallback callback, void* userdata) noexcept override;
    HostInputInfo ReadHostInput(WindowID window, bool consume) noexcept override;
    [[nodiscard]] WindowID PrimaryWindow() const noexcept override;
    [[nodiscard]] IArrayView<WindowID>* ListWindows() const noexcept override;
    [[nodiscard]] Extent2D WindowExtent(WindowID window) const noexcept override;
    [[nodiscard]] bool IsWindowFocused(WindowID window) const noexcept override;

    // --- IFramePipeline ---
    Result<void, FramePipelineError> AdvanceFrame(float dt) noexcept override;
    Result<void, FramePipelineError> FinishFrame() noexcept override;
    void CancelFrame() noexcept override;
    [[nodiscard]] bool FramePending() const noexcept override;
    [[nodiscard]] Option<float> PacedDeltaTime() const noexcept override;

    // --- IEntityLifecycle & IEntities ---
    Result<uint64_t> AddCleanupCallback(EntityCleanupCallback callback, void* userdata) noexcept override;
    void RemoveCleanupCallback(uint64_t token) noexcept override;
    [[nodiscard]] Entity CreateEntity() noexcept override;
    void Despawn(Entity entity) noexcept override;
    [[nodiscard]] bool IsAlive(Entity entity) const noexcept override;
    [[nodiscard]] bool IsEngineComponent(StringView typeName) const noexcept override;
    [[nodiscard]] void* Attach(Entity entity, StringView typeName, uint32_t size, uint32_t alignment,
        uint64_t layoutHash) noexcept override;
    [[nodiscard]] void* AttachValue(Entity entity, StringView typeName, const void* value, uint32_t size,
        uint32_t alignment, uint64_t layoutHash) noexcept override;
    bool Detach(Entity entity, StringView typeName) noexcept override;
    [[nodiscard]] void* Get(Entity entity, StringView typeName) const noexcept override;
    [[nodiscard]] IArrayView<Entity>* ListEntitiesWith(StringView typeName) const noexcept override;
    [[nodiscard]] Result<ComponentSlice> Slice(
        StringView typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, bool writable
    ) const noexcept override;

    // --- IState ---
    [[nodiscard]] ZHLN::CullingStats CullingStats() const noexcept override;
    void ResetCullingStats() noexcept override;
    void SetCullingEnabled(bool enabled) noexcept override;
    void SetFreezeFrustum(bool freeze) noexcept override;
    [[nodiscard]] int PhysicsDrawMode() const noexcept override;
    void SetPhysicsDrawMode(int mode) noexcept override;

    // --- IDebugDraw ---
    void AddLine(const FVec3& start, const FVec3& end, const FVec4& colorStart, const FVec4& colorEnd) noexcept override;
    void AddRibbon(Span<const FVec3> points, const FVec4& colorStart, const FVec4& colorEnd, float width) noexcept override;
    void AddBillboards(TextureID texture, Span<const BillboardQuad> quads, bool additive) noexcept override;
    void AddDebugTriangles(Span<const VertexPosition> positions,
        Span<const VertexSurface> surfaces) noexcept override;
    void SubmitParticles(const ChainInNode* chain) noexcept override;
    void SubmitMeshParticles(const ChainInNode* chain) noexcept override;
    void Clear() noexcept override;

    // --- IGraphicsDevice ---
    Result<uint32_t> AllocateJoints(uint32_t count) noexcept override;
    Result<void> RetainJoints(uint32_t offset) noexcept override;
    void FreeJoints(uint32_t offset, uint32_t count) noexcept override;
    Result<void> UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept override;
    Result<uint32_t> AllocateMorphDeltas(Span<const float> deltas) noexcept override;
    void FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept override;
    Result<TextureID> CreateTextureCube(const ChainInNode* chain) noexcept override;
    Result<TextureID> CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept override;
    void DestroyRenderTexture(TextureID texture) noexcept override;
    Result<void> SetEnvironmentRadiance(const ChainInNode* chain) noexcept override;
    Result<void> ClearEnvironmentRadiance() noexcept override;
    Result<CapturedImage> AcquireCapturedImage() noexcept override;
    void SetResolution(Extent2D resolution) noexcept override;
    void SetViewport(ViewportRect viewport) noexcept override;
    [[nodiscard]] ViewportRect Viewport() const noexcept override;
    [[nodiscard]] uint32_t FrameIndex() const noexcept override;
    [[nodiscard]] GraphicsDeviceInfo GetDeviceInfo() const noexcept override;
    [[nodiscard]] uint64_t DeviceGeneration() const noexcept override;
    Result<void> RecreateGraphicsDevice() noexcept override;
    void ApplySettings(Span<const SettingEntry> entries) noexcept override;
    [[nodiscard]] Option<SettingEntry> GetSetting(uint64_t keyHash) const noexcept override;
    [[nodiscard]] IArrayView<SettingEntry>* ReadSettingsSnapshot() const noexcept override;
    [[nodiscard]] Result<IArrayView<uint8_t>*> ReadPipelineBinaryData() const noexcept override;
    Result<BufferID> AllocateBuffer(BufferUsage usage, size_t byteSize, uint32_t stride) noexcept override;
    Result<BufferID> CreateBuffer(BufferUsage usage, Span<const std::byte> initialData, uint32_t stride) noexcept override;
    Result<BufferID> CreateMeshletBuffer(Span<const Render::Meshlet> meshlets) noexcept override;
    void RetainBuffer(BufferID handle) noexcept override;
    void DestroyBuffer(BufferID handle) noexcept override;
    Result<void> UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept override;
    Result<TextureID> CreateTexture(const ChainInNode* chain) noexcept override;
    void RetainTexture(TextureID handle) noexcept override;
    void UnloadTexture(TextureID handle) noexcept override;
    Result<void> BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept override;
    Result<MaterialID> CreateMaterial(const ChainInNode* descChain) noexcept override;
    Result<void> RegisterMaterial(MaterialID id, const ChainInNode* descChain) noexcept override;
    Result<MaterialConfig> GetMaterial(MaterialID id) const noexcept override;
    Result<IMaterialView*> AcquireMaterialView(MaterialID id) const noexcept override;
    void RetainMaterial(MaterialID id) noexcept override;
    void UnregisterMaterial(MaterialID id) noexcept override;

    // --- ISimulation ---
    [[nodiscard]] Result<Physics::CollisionShapeID> CreateTriangleMeshShape(
        Span<const FVec3> vertices, Span<const uint32_t> indices
        ) noexcept override;
    [[nodiscard]] bool HasTriangleMeshShape(Physics::CollisionShapeID id) const noexcept override;
    void DestroyTriangleMeshShape(Physics::CollisionShapeID id) noexcept override;
    [[nodiscard]] Physics::RaycastResult Raycast(DVec3 origin, FVec3 direction, float maxDistance,
        Physics::BodyID ignore) const noexcept override;
    [[nodiscard]] Result<Physics::ShapeCastResult> Shapecast(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation, FVec3 direction, float maxDistance,
        Physics::BodyID ignore
        ) const noexcept override;
    [[nodiscard]] IArrayView<Physics::BodyID>* QueryBodiesInSphere(DVec3 center, float radius) const noexcept override;
    [[nodiscard]] Result<IArrayView<Physics::BodyID>*> Overlap(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation
        ) const noexcept override;
    [[nodiscard]] Option<DVec3> BodyPosition(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Physics::BodyStateSnapshot BodyState(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Option<FVec3> BodyLinearVelocity(Physics::BodyID body) const noexcept override;
    [[nodiscard]] float CharacterGroundOffset(Physics::CharacterID body) const noexcept override;
    [[nodiscard]] FVec3 CharacterVelocity(Physics::CharacterID body) const noexcept override;
    [[nodiscard]] bool IsCharacterOnGround(Physics::CharacterID body) const noexcept override;
    [[nodiscard]] bool IsBodyDynamic(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Physics::DynamicBodyID AsDynamic(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Physics::KinematicBodyID AsKinematic(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Physics::CharacterID AsCharacter(Physics::BodyID body) const noexcept override;
    void AddImpulse(Physics::DynamicBodyID body, FVec3 impulse) noexcept override;
    void SetVelocity(Physics::DynamicBodyID body, FVec3 velocity) noexcept override;
    void SetVelocity(Physics::CharacterID body, FVec3 velocity) noexcept override;
    void SetPose(Physics::KinematicBodyID body, DVec3 position, Quat rotation) noexcept override;
    void SetPose(Physics::CharacterID body, DVec3 position) noexcept override;
    Result<Physics::ConstraintID> CreateConstraint(
        Physics::BodyID body1, Physics::BodyID body2, const ChainInNode* constraintChain
        ) noexcept override;
    void SetTargetAngle(Physics::HingeConstraintID constraint, RadF angle) noexcept override;
    void SetTargetPosition(Physics::SliderConstraintID constraint, float position) noexcept override;
    void SetCollisionFilter(Physics::BodyID body, Physics::CollisionFilter filter) noexcept override;
    Physics::PhysicsMaterialID RegisterMaterial(Physics::SurfaceMaterial material) noexcept override;
    void DestroyBody(Physics::BodyID body) noexcept override;
    void DestroyBodies(Span<const Physics::BodyID> bodies) noexcept override;
    void QueueKinematicPose(uint32_t jointOffset, Span<const Mat4x4> modelJoints) noexcept override;
    void DestroyRagdolls(Span<const Physics::RagdollID> ragdolls) noexcept override;
    void ClearMeshShapeCache() noexcept override;
    void Step(float deltaTime) noexcept override;
    Result<Physics::StaticBodyID> CreateStaticBody(const ChainInNode* shapeChain) noexcept override;
    Result<Physics::KinematicBodyID> CreateKinematicBody(const ChainInNode* shapeChain) noexcept override;
    Result<Physics::DynamicBodyID> CreateDynamicBody(const ChainInNode* shapeChain) noexcept override;
    Result<Physics::CharacterID> CreateCharacter(const ChainInNode* shapeChain) noexcept override;
    [[nodiscard]] Physics::DebugDrawData DebugGeometry(bool shapes, bool constraints, bool wireframe) noexcept override;
    [[nodiscard]] bool IsSensor(Physics::BodyID body) const noexcept override;
    [[nodiscard]] Entity EntityForBody(Physics::BodyID body) const noexcept override;
    [[nodiscard]] IArrayView<Physics::ContactEvent>* ReadContactEvents() const noexcept override;
    [[nodiscard]] IArrayView<TriggerEvent>* ReadTriggerEvents() const noexcept override;

    // --- IAudioDevice ---
    [[nodiscard]] bool Initialized() const noexcept override;
    void PostEvent(const ChainInNode* eventChain) noexcept override;
    Result<VoiceID> CreateVoice(Span<const uint8_t> encodedBytes, const ChainInNode* voiceChain) noexcept override;
    void CacheClip(AudioClipID clipId, Span<const std::byte> encodedBytes, AudioPlaybackMode mode) noexcept override;
    void ReleaseClip(AudioClipID clipId) noexcept override;
    void ClearClips() noexcept override;
    [[nodiscard]] bool HasClip(AudioClipID clipId) const noexcept override;
    void PlayVoice(VoiceID voice) noexcept override;
    void StopVoice(VoiceID voice, float fadeOutSeconds) noexcept override;
    [[nodiscard]] bool IsVoiceValid(VoiceID voice) const noexcept override;
    void SetVoiceVolume(VoiceID voice, float volume) noexcept override;
    void SetVoiceLooping(VoiceID voice, bool looping) noexcept override;
    void SetVoicePosition(VoiceID voice, FVec3 position) noexcept override;

    // --- IActionContext ---
    void ConfigureActionMap(const ChainInNode* mapChain) noexcept override;
    bool RemoveActionMap(StringView mapName) noexcept override;
    [[nodiscard]] bool HasActionMap(StringView mapName) const noexcept override;
    [[nodiscard]] bool IsActionMapEnabled(StringView mapName) const noexcept override;
    bool SetActionMapEnabled(StringView mapName, bool enabled) noexcept override;
    bool SetActionMapEnabledForSeat(StringView mapName, PlayerSeat seat, bool enabled) noexcept override;
    void ConfigureAction(const ChainInNode* actionChain) noexcept override;
    void AddBinding(StringView mapName, ActionID action, const InputBinding& binding) noexcept override;
    void RebindAction(
        StringView mapName, ActionID action, uint32_t slotIndex, const InputBinding& binding) noexcept override;
    bool ClearBindings(StringView mapName, ActionID action) noexcept override;
    void SnapshotDefaults() noexcept override;
    bool ResetActionMapToDefaults(StringView mapName) noexcept override;
    void ResetAllToDefaults() noexcept override;
    void ConfigureRouting(const ChainInNode* routingChain) noexcept override;
    InputRoutingConfig GetRouting() const noexcept override;
    [[nodiscard]] ActionState Action(ActionID id) const noexcept override;
    [[nodiscard]] ActionState ActionForSeat(ActionID id, PlayerSeat seat) const noexcept override;
    [[nodiscard]] bool KeyDown(KeyCode key) const noexcept override;
    [[nodiscard]] bool KeyPressed(KeyCode key) const noexcept override;
    [[nodiscard]] bool KeyReleased(KeyCode key) const noexcept override;
    [[nodiscard]] Axis2DValue MousePosition() const noexcept override;
    [[nodiscard]] Axis2DValue MouseDelta() const noexcept override;
    [[nodiscard]] float MouseWheel() const noexcept override;
    [[nodiscard]] InputDeviceKind LastActiveDevice() const noexcept override;
    [[nodiscard]] bool KeyDownForSeat(KeyCode key, PlayerSeat seat) const noexcept override;
    [[nodiscard]] bool MouseButtonDownForSeat(MouseButton button, PlayerSeat seat) const noexcept override;
    [[nodiscard]] Axis2DValue MouseDeltaForSeat(PlayerSeat seat) const noexcept override;
    [[nodiscard]] float MouseWheelForSeat(PlayerSeat seat) const noexcept override;
    [[nodiscard]] uint32_t ConnectedGamepadCount() const noexcept override;
    [[nodiscard]] bool GamepadConnected(GamepadSlot slot) const noexcept override;
    [[nodiscard]] bool GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept override;
    [[nodiscard]] float GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept override;
    [[nodiscard]] PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept override;
    bool AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept override;
    [[nodiscard]] bool MouseButtonDown(MouseButton button) const noexcept override;
    [[nodiscard]] bool MouseButtonPressed(MouseButton button) const noexcept override;
    [[nodiscard]] bool MouseButtonReleased(MouseButton button) const noexcept override;
    [[nodiscard]] KeyModifiers Modifiers() const noexcept override;
    [[nodiscard]] bool HasModifiers(KeyModifiers required, bool exact) const noexcept override;
    [[nodiscard]] bool GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept override;
    [[nodiscard]] bool GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept override;
    [[nodiscard]] StickSample GamepadLeftStick(GamepadSlot slot) const noexcept override;
    [[nodiscard]] StickSample GamepadRightStick(GamepadSlot slot) const noexcept override;
    [[nodiscard]] float GamepadLeftTrigger(GamepadSlot slot) const noexcept override;
    [[nodiscard]] float GamepadRightTrigger(GamepadSlot slot) const noexcept override;
    bool SetGamepadRumble(GamepadSlot slot, const GamepadRumble& rumble) noexcept override;
    uint32_t RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept override;
    void StopRumble(GamepadSlot slot) noexcept override;
    void StopAllRumble() noexcept override;
    void BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept override;
    void CancelBindingCapture() noexcept override;
    [[nodiscard]] Option<InputBinding> TakeCapturedBinding() noexcept override;
    [[nodiscard]] BindingCaptureStatus CaptureStatus() const noexcept override;
    IArrayView<char>* ExportBindings() const noexcept override;
    Result<void, InputBindingParseError> DeserializeBindings(StringView text) noexcept override;

  private:
    friend class Implements<
        Engine,
        IEngine,
        IGraphicsDevice,
        IEntities,
        IEntityLifecycle,
        ISimulation,
        IAudioDevice,
        IActionContext,
        IState,
        IDebugDraw,
        IFramePipeline,
        IWindowHost>;

    ~Engine();

    [[nodiscard]] static auto FrameFailure(ErrorCode code) noexcept -> FramePipelineError;
    [[nodiscard]] static auto ApplyMaterialConfigSlice(Renderer::MaterialBuildDesc& out, const MaterialConfig& node) noexcept -> Result<void>;
    [[nodiscard]] static auto AssembleMaterialBuildDesc(const ChainInNode* descChain) noexcept -> Result<Renderer::MaterialBuildDesc>;

    [[nodiscard]] bool WindowExists(WindowID window) const noexcept {
        const auto ids = m_engine->WindowIDs();
        return std::ranges::find(ids, window) != ids.end();
    }

    struct DropSubscription {
        WindowID         window;
        FileDropCallback callback;
        void*            userdata;
    };
    std::map<WindowID, std::unique_ptr<DropSubscription>> m_dropSubscriptions;

    [[nodiscard]] auto Session() const noexcept -> KernelSession& { return m_engine->Session(); }
    [[nodiscard]] auto Device() const noexcept -> Renderer::Context& { return m_engine->Render(); }
    [[nodiscard]] auto Sim() const noexcept -> PhysicsContext& { return m_engine->Physics(); }
    [[nodiscard]] auto Sound() const noexcept -> AudioContext& { return m_engine->Audio(); }
    [[nodiscard]] auto Reader() const noexcept -> const InputContext& { return std::as_const(*m_engine).Input(); }
    [[nodiscard]] auto Inputs() const noexcept -> InputContext& { return m_engine->Input(); }

    uint64_t m_nextCreatedMaterialId = 1;
    // Declared before m_engine: members destroy in reverse order so the logger
    // outlives every teardown log line.
    Ref<ILogger>                          m_logger;
    std::unique_ptr<ZHLN::Engine>         m_engine;
    // Declared after m_logger/m_engine and cleared explicitly at the start of
    // ~Engine() so registered services and scheduled plugin systems unwind
    // cleanly before subsystems die.
    Ref<IServiceRegistry>                 m_services;
    Ref<EventBusAdapter>                  m_events;
    Ref<SystemSchedulerAdapter>           m_scheduler;
    Ref<IProfiler>                        m_profiler;
    Ref<ITaskSystem>                      m_tasks;
    std::shared_ptr<EntityLifecycleState> m_cleanupListeners;
};

} // namespace ZHLN::COM
