# Step 3 — Dawn Presents the Engine

**Status: COMPLETE, 2026-11-23.**

```
=== SDL ===
Mesh 1 mean brightness 47.6
Mesh 2 mean brightness 27.8
GIZMO: with=5961 without=5916 difference=45 (distinct brightness 141)
Frame 20: PIXELS 5916, distinct brightness values 140
crash markers: 0

=== DAWN ===
Mesh 1 mean brightness 47.6
Mesh 2 mean brightness 27.8
GIZMO: with=5961 without=5916 difference=45 (distinct brightness 141)
Frame 20: PIXELS 5916, distinct brightness values 140
crash markers: 0
dawn errors:   0
```

**The engine's real scene now renders through Dawn, with numbers identical to
SDL_GPU — including the light gizmo.** Switch with `PRIME_GPU_BACKEND=dawn`.

---

## How the switch works

Both backends are **linked into one binary** and selected at runtime.

```
Engine/Rendering/GPU/
  GPU.hpp          the seam: 8 concepts, backend-neutral
  GPU.cpp          the dispatcher: one definition of each public name
  SDL/GPU_SDL.cpp  backend 1 (namespace Prime::GPU::SDL)
  Dawn/GPU_Dawn.cpp backend 2 (namespace Prime::GPU::Dawn)
```

**Why each backend has its own namespace:** both define functions with the same
signatures. If both defined them in `Prime::GPU`, the linker would collide on
duplicate symbols. Separate namespaces remove the collision and leave exactly one
definition of each public name — in `GPU.cpp`.

**Why a dispatcher and not one backend per build:** comparing the two in the same
binary is exactly how the seam gets proven. The cost is one branch per call, on
coarse-grained operations (one per draw), so it is unmeasurable.

## The surface: X11 only, and why

Dawn needs a **native window handle**. This Dawn build (`dawn[x11,vulkan]`) has
X11 surface support but **no Wayland**: `src/dawn/native/Surface.cpp:185` guards
the Wayland case with `#if defined(DAWN_USE_WAYLAND)`, which this build did not
define. A Wayland surface returns `Unsupported sType`.

So the Dawn path asks SDL for X11 explicitly, before `SDL_Init`:

```cpp
SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11");
```

On a Wayland session that goes through **XWayland**, which is present here
(`DISPLAY=:0`). Verified end to end: `present: status=1`.

**No Xlib include anywhere in the engine.** SDL hands over the `Display*`
directly:

```cpp
void*  xdisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
Sint64 xwindow  = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
```

That matters because Xlib `#define`s `None`, `Success`, `Bool`, `Status`,
`Always`, `True`, `False`, `Above`, `Below` as **bare tokens** — they collide with
Dawn's enum members and turn the header into nonsense. Letting SDL supply the
pointer sidesteps the whole war. (A rebuild with the `wayland` vcpkg feature would
also work, and is the honest long-term answer for a Wayland desktop.)

## The bug that mattered most: SDL-shaped guards

Dawn ran with **zero errors** and reported **0 pixels**. Every call succeeded;
nothing drew. Three separate checks demanded raw SDL handles that do not exist in
the Dawn path:

| Site | Guard | Why it broke Dawn |
|---|---|---|
| `Mesh::draw` | `ctx->commandBuffer == nullptr \|\| ctx->renderPass == nullptr` | Both are SDL_GPU-only. Under Dawn the platform owns the encoder, so both are null **by design** — every draw was rejected before doing anything |
| `drawLightGizmo` | `ctx->renderPass == nullptr` | Same. The gizmo never recorded, and the on/off A/B reported `difference=0` — which reads as "not visible" rather than "never recorded" |
| All five probes | `app.gpu == nullptr` | There is no SDL_GPUDevice in the Dawn path, so every probe returned `-1` |

**The fix in every case is the same principle:** a draw needs *a pass to record
into*, not a particular backend's handles. The seam's `ctx->gpuPass` is that on
both paths.

```cpp
if (ctx->gpuPass == nullptr) return;   // correct on both backends
```

**This is the single most important lesson of Step 3.** A guard written for one
backend silently deletes the other — and it fails *quietly*, because the call
that would have drawn simply returns. The seam makes the backend neutral; the
guards must be neutral too.

## The second bug: stale uniform pushes

With the gizmo drawing, Dawn reported:

```
[DAWN ERROR] In entries[0], binding index 0 not present in the bind group layout.
```

`Mesh::draw()` pushes a fragment uniform for shading. The gizmo's fragment shader
declares **zero** uniforms — so binding an entry to its group 3 layout is a
validation error that invalidates the whole command buffer.

The cause was **pending state leaking across draws**: the mesh's push was still
pending when the gizmo drew, so the gizmo tried to bind a uniform its layout does
not have. Two fixes:

1. **Only bind a group the pipeline actually declares** — check the pipeline's own
   `vsUniforms`/`fsUniforms`, not the call ordering.
2. **Consume pending pushes at the end of each draw** — a draw's uniforms belong to
   that draw only.

## The third bug: shutdown in the wrong order

Dawn aborted at exit with `*** buffer overflow detected ***` — which reads like
memory corruption but is really **teardown order**. Nothing released the Dawn
device, so `SDL_Quit()` closed the X11 display while Dawn still held a surface
built from it and its worker threads were alive.

**The rule: a GPU device must be released before the window system it draws
into.** `EngineShutdown()` now releases the Dawn device first:

```cpp
if (primeGPUBackend() == GPUBackend::Dawn) {
    Prime::GPU::Device* dev = Prime::GPU::createDevice();
    if (dev != nullptr) Prime::GPU::destroyDevice(dev);
}
cleanup_sdl();
```

`destroy_window` also needed a Dawn path — it was calling
`SDL_ReleaseWindowFromGPUDevice` with a null device.

## One helper, not five copies

Every probe needs pixels. Rather than five copies of the same 60-line
render-and-readback block, there is one:

```cpp
bool TLWindow::renderOffscreenDawn(Exposed* node, bool drawGizmo,
                                   std::vector<uint8_t>& pixels);
```

Only the **counting** differs between probes, and it differs by one line. Five
copies of the same setup is exactly the duplication that lets copies drift — and a
probe that measures the wrong thing is worse than no probe.

**The clear colour differs between backends:** SDL clears to the window's colour
(`0, 0.3, 0.4`), the Dawn pass clears to black. Each probe's Dawn branch skips
black; the SDL branch skips the window colour. Hardcoding one rule for both would
make the numbers incomparable.

## What Dawn does NOT do yet

- **No depth prepass.** The Dawn path records one colour+depth pass. A prepass is
  an optimisation (it skips shading hidden fragments), not a correctness
  requirement — the picture is right either way.
- **No Wayland.** Requires a Dawn rebuild with the `wayland` feature.
- **Bind groups are created per draw.** Correct, but not free. A real
  implementation caches them per pipeline and only varies the dynamic offset.
- **`FrameContext` still carries two raw SDL handles** (`commandBuffer`,
  `renderPass`). They are null under Dawn and unused there. Removing them is the
  last piece of Step 4.

## Build changes

`PBS/PBS.py` links Dawn, which makes it a hard build dependency:

```python
DAWN_ROOT = Path(os.environ.get("VCPKG_ROOT", Path.home() / "vcpkg")) / "installed" / "x64-linux"
```

**The link line is the fragile part.** Dawn is static and pulls in abseil; every
`libabsl_*.a` must sit inside `--start-group`/`--end-group` because abseil's pieces
reference each other **circularly**. A single pass leaves unresolved `absl::lts_*`
symbols. 91 abseil libraries are linked this way.

## Next: Step 4

Remove SDL_GPU entirely. Windowing and input stay on SDL; Dawn becomes the only
renderer. The last SDL references in engine headers are `FrameContext`'s two
handles — removing them finishes the job.
