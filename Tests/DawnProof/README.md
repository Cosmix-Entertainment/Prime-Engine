# Dawn Proof — Step 0 Gate

**Status: PASSED, 2026-11-23.**

The hard gate before any engine migration work. If this fails, the migration is
not viable and nothing else should start.

## Result

```
=== STEP 0: DAWN VIABILITY GATE ===

OK 1: instance created (Vulkan backend requested)
OK 2: adapter = 'NVIDIA GeForce RTX 5080' (NVIDIA: 620.70.06 620.70.6.0), backend = Vulkan
OK 3: device created
OK 4: WGSL shader compiled
OK 5: 256x256 RGBA8 offscreen texture created
OK 6: pipeline created with ZERO vertex buffers
OK 7: draw submitted
OK 8: buffer mapped

Centre pixel RGB: (255, 127, 0)
ORANGE PIXELS: 26450 of 65536
NON-BLACK PIXELS: 26450 of 65536

RESULT: PASS - Dawn draws and reads back on this machine.
```

The centre pixel is exactly the orange written by the shader. 26450 pixels of
65536 is the expected area for the triangle.

**What this proves:**

- Dawn finds a **Vulkan** adapter on this machine (RTX 5080). The Vulkan 1.1
  requirement is satisfied by the same driver SDL_GPU uses at 1.0.
- WGSL compiles at runtime.
- A pipeline with **ZERO vertex buffers** is legal — the trick the light gizmo
  uses survives the move.
- Drawing into an offscreen texture works.
- Pixels can be read back to the CPU — the evidence method Prime-Engine uses
  everywhere.

## Building

```
$HOME/vcpkg/vcpkg install dawn[x11,vulkan]:x64-linux
./build.sh
./dawn_proof
```

Dawn is **not** packaged for Fedora 44. It was built via vcpkg (6.5 minutes),
producing `libwebgpu_dawn.a` plus abseil.

**The link line is the fragile part.** Dawn is static and pulls in abseil;
every `libabsl_*.a` must be linked inside `--start-group`/`--end-group` because
abseil's pieces reference each other circularly. A single pass leaves
unresolved symbols. `build.sh` handles this.

## The traps hit while building this

Every one of these was my bug, not Dawn's. They are recorded because they will
recur during the engine migration.

1. **`StringView` is not null-terminated.** `AdapterInfo::device` and
   `description` are `wgpu::StringView`. Printing them with `%s` makes `printf`
   call `strlen` and walk off the end — a **segfault** that looks like Dawn
   failing. Use `%.*s` with an explicit length.

2. **`MapAsyncStatus::Success` is 1, not 0.** Printing "0=Success" made a
   working map look like a failure. Same for `BufferMapState`: Unmapped=1,
   Pending=2, **Mapped=3**.

3. **Read-only maps must use `GetConstMappedRange`.** After `MapAsync` with
   `MapMode::Read`, calling `GetMappedRange()` returns **null** — Dawn's
   `CanGetMappedRange()` refuses a writable access on a read-only mapping and
   logs "Mapping is read-only. Use GetConstMappedRange instead." The buffer
   reports state Mapped and the callback reports Success, so everything looks
   fine while the pointer stays null. Source: `src/dawn/native/Buffer.cpp`.

4. **Unchecked null pointers look like Dawn bugs.** `GetMappedRange` returned
   null and the code indexed it anyway, producing a segfault at the readback
   loop. Check before dereferencing.

5. **`UINT64_MAX` timeouts need the `TimedWaitAny` instance feature.** Without
   it, `WaitAny` fails with "Timeout waits are either not enabled or not
   supported". Enable it in `InstanceDescriptor::requiredFeatures`.

6. **Callback mode matters.** `AllowSpontaneous` never delivered the map
   callback (the program hung). `AllowProcessEvents` + explicit
   `instance.ProcessEvents()` in the wait loop works.

7. **`InstanceDescriptor` has no `backendType` field** in this Dawn version —
   the instance enables every backend it was built with. Prove the backend on
   the *adapter* instead, which is the honest check anyway.

## Bonus finding: SPIR-V is supported

`InstanceFeatureName::ShaderSourceSPIRV` exists, so Dawn accepts **precompiled
SPIR-V** — not only WGSL text. That matters a lot for the migration:
Prime-Engine's shaders are already compiled to SPIR-V by Slang, so Dawn can be
fed the same bytes SDL is fed today instead of switching to a WGSL text
pipeline. The gate requests this feature so it stays available.

## What is NOT proven yet

- A **window and swapchain**. This gate is offscreen only. Dawn needs a surface,
  which means SDL windowing integration — a Step 2 concern.
- **Uniforms.** WebGPU has no push constants, so the per-draw push pattern must
  be rebuilt with bind groups and dynamic offsets. Not exercised here.
- **Depth buffer.** The gate uses a colour-only pass.
- **Multiple draw calls in one pass** with different uniforms.

Those are all Step 2 work, behind the seam.
