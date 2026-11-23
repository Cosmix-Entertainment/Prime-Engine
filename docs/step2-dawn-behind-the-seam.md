# Step 2 — Dawn Behind the Seam

**Status: GATE PASSED, 2026-11-23.**

```
=== STEP 2 GATE: SDL ===
  centre pixel RGBA: (74,68,58,255)
drawn pixels:      3872
distinct brightness: 22

=== STEP 2 GATE: Dawn ===
  centre pixel RGBA: (74,68,58,255)
drawn pixels:      3872
distinct brightness: 22

RESULT: GATE PASSED - both backends drew the SAME pixels.
```

Not "similar" — **identical**, pixel for pixel, including the centre RGBA value.

---

## How the gate works

`Tests/SeamGate/seam_gate.cpp` contains **one** drawing routine. It is compiled
twice: once with `GPU_SDL.cpp` linked in, once with `GPU_Dawn.cpp`. There is no
`#ifdef` in the drawing code and no branch on backend — that is the whole point.
If the two produce the same pixels, the seam is faithful.

It uses the **engine's real shader** (`Generated/Shaders/triangle.h`), the real
`GlobalParams` (mvp + model, 128 bytes) and the real `LightParams` (48 bytes), so
it does not prove "Dawn can draw a triangle" — it proves "Dawn can draw *this
engine's* triangle with *this engine's* binding layout".

Build and run: `Tests/SeamGate/build.sh`.

## The finding that mattered: SPIR-V 1.5 is rejected

Dawn drew **nothing** at first. Every call succeeded — device, pipeline,
draw — with no error surfaced. The pixels were `(0,0,0,0)`: the texture was never
written.

The cause, found only after installing an uncaptured-error callback:

```
[DAWN ERROR] type=2: Produced invalid SPIRV. Please file a bug at https://crbug.com/tint.
 - While calling [Device].CreateShaderModule([ShaderModuleDescriptor]).
```

**slangc emits SPIR-V 1.5 by default.** Dawn validates through spirv-tools
against `SPV_ENV_VULKAN_1_1`, which accepts at most **SPIR-V 1.3**. A 1.5 module
is rejected, the pipeline becomes invalid, and everything downstream silently
does nothing.

Verified with `spirv-val` on this machine:

| SPIR-V version | `--target-env vulkan1.1` |
|---|---|
| 1.5 | `Invalid SPIR-V binary version 1.5 for target environment SPIR-V 1.3` |
| 1.4 | same rejection — this spirv-tools build tops out at 1.3 |
| **1.3** | **passes cleanly, both stages** |

**The fix is one flag**, in `PBS/Shaders.py`:

```python
SPIRV_PROFILE = "spirv_1_3"
...
"-profile", SPIRV_PROFILE,
```

The spelling is **lowercase**. `-profile SPIRV_1_3` is rejected as
`unknown profile 'SPIRV_1_3'`, even though the help text lists it in uppercase —
a trap worth recording.

SDL_GPU accepts 1.3 too, so **one version serves both backends**. No shader
rewrite, no second copy of the shaders.

## The traps hit building the Dawn backend

1. **`codeSize` counts `uint32_t` WORDS, not bytes.** Dawn's own source says:
   *"the application must ensure that `code` points at `codeSize` uint32_ts"*.
   Passing bytes makes Dawn read half the module. Fixed with `size / 4`.

2. **The uncaptured-error callback goes on the DEVICE DESCRIPTOR, not the
   device.** There is no method to add it afterwards. Without it, every
   validation failure is silent and "nothing drew" has no cause anywhere.

3. **`VertexAttribute`'s first field is `nextInChain`**, so a positional
   brace-init `{format, offset, location}` puts the format into `nextInChain` and
   fails to compile. Designated initializers (`.format =`, `.offset =`,
   `.shaderLocation =`) make field order irrelevant.

4. **`MapAsyncStatus::Success` is 1, not 0.** Same trap as Step 0.

5. **Read-only maps need `GetConstMappedRange`.** `GetMappedRange` returns null on
   a `MapMode::Read` mapping by design.

6. **`bytesPerRow` in a texture→buffer copy must be 256-aligned.** A width whose
   row is already a multiple (256, 512, 1024) hides the rule completely; any
   other width produces garbage rows with no error. The backend pads, copies,
   then de-pads row by row.

7. **A bind group entry bound with `kWholeSize` exceeds
   `maxUniformBufferBindingSize`** on a 64 KB ring and fails validation. The
   exact push size must be recorded and bound.

8. **A build failure must STOP the gate script.** An earlier version ran
   yesterday's binary after a failed compile and reported a confident, wrong
   answer. `build.sh` now exits on any build error.

## The architecture, as implemented

**No push constants.** SDL pushes per-draw uniforms straight into the command
buffer; WebGPU cannot. The Dawn pass owns a **64 KB uniform ring buffer**; each
`pushUniform` appends at an offset aligned to `minUniformBufferOffsetAlignment`
(read from the device limits, not assumed to be 256), and each draw binds its
slice with a **dynamic offset**.

**No staging.** `Queue::WriteBuffer` replaces SDL's transfer-buffer / copy-pass /
map / memcpy / unmap / submit dance. One call.

**Descriptor set = bind group.** Slang emits `[[vk::binding(0,1)]]` and
`[[vk::binding(0,3)]]` — descriptor sets 1 and 3 — and Dawn maps descriptor set
N to bind group N. So the engine's existing shaders map directly. Groups 0 and 2
are declared empty because a PipelineLayout's array is indexed by group number
and must be contiguous.

## What Step 2 does NOT do

`wrapPass` returns null in the Dawn backend, deliberately. The window's frame
pass is opened by the SDL platform layer, and Dawn cannot adopt an SDL render
pass. That is not a gap in the seam — it is the scope of Step 2, which proves
Dawn **offscreen**. Surfaces and swapchains are Step 3, and they replace the
platform's pass entirely rather than wrapping it.

Still unproven: a window + swapchain, presenting to a surface, and the full
engine scene drawn through Dawn.

## Verified alongside

The engine still renders through SDL exactly as before:

```
Mesh 1 mean brightness 47.6
Mesh 2 mean brightness 27.8
Frame 20: PIXELS 5916, distinct brightness values 140
```

## Next: Step 3

- `PRIME_GPU_BACKEND=dawn|sdl` selecting the backend at runtime.
- Dawn window surface integration (Dawn needs an `SDL_Window` to make a surface).
- Swapchain presentation.
- Remove `FrameContext`'s two raw SDL handles — the last 4 SDL references in
  engine headers outside the platform layer.
