# Procedural Lightning System (VFX)

## 1. Post-Mortem of Removed Implementation

The previous implementation (`Lightning.cpp` / `Lightning.hpp`) treated
sub-second procedural visual effects like persistent scene geometry:

* **Manual GPU resource bookkeeping**: Every bolt created dynamic GPU vertex
  and index buffers (`CreateBuffer`) and a unique custom material
  (`RegisterMaterial`).
* **Device loss polling**: On every update, bolts polled
  `graphics.IsBufferValid(bolt.mesh.positions)` across the COM vtable to check
  whether the GPU had reset.
* **Manual destruction**: `ReleaseBoltGPU` tracked and destroyed vertex buffers
  and materials on bolt expiry or scene clear.
* **CPU-GPU synchronization overhead**: Bolts modulated
  `drawBuffers.vertexCount` against allocated buffer capacities instead of
  streaming transient primitives.

## 2. Target Architecture

### Core Rule: Transient Geometry Uses Ephemeral Streams

A lightning bolt lives for 0.1 to 0.3 seconds. It must never own a `BufferID`
or `MaterialID`.

### A. Rendering Options

1. **Immediate debug stream (preferred)**:
   Draw through `IDebugDraw::AddLine` / `IDebugDraw::AddDebugTriangles` or a
   dedicated per-frame transient line/ribbon renderer.
   * Vertices write into the renderer's pre-allocated per-frame ring buffer.
   * Zero allocations, zero `BufferID`s, and zero destruction calls.
   * Frame reset clears transient geometry automatically.
2. **Volumetric or billboard quad chain**:
   Emit through `IDebugDraw::AddBillboards` or a transient ribbon particle
   emitter.

### B. State Representation (Pure ECS)

Lightning state belongs in a single component:

```cpp
namespace ZHLN::VFX {

struct LightningBoltComponent {
    FVec3    start {};
    FVec3    target {};
    FVec3    color {0.88f, 0.95f, 1.0f};
    float    intensity   = 20.0f;
    float    age         = 0.0f;
    float    lifetime    = 0.25f;
    uint32_t seed        = 0;
    uint8_t  branchCount = 3;
};

} // namespace ZHLN::VFX
```

### C. System Execution

* **System**: A single scheduled system function in `System::Stage::Update` or
  `System::Stage::Render`:
  ```cpp
  void StepLightning(
      Query<const LightningBoltComponent&> bolts,
      Commands commands,
      IDebugDraw& debugDraw,
      FrameDt dt
  );
  ```
* **Flash light**: An ephemeral child entity with `LightComponent` (point light
  at ground strike), despawned when `age >= lifetime`.
* **Audio**: Post an `AudioEvent` with `kLightningClip` directly to
  `IAudioDevice::PostEvent` once upon strike initiation.
