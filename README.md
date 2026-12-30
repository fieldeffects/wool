# wool — standalone effect editor for loom

Wool authors **explosion and smoke effects** for [loom](../loom) (the
isometric volumetric-field engine in `fieldeffects/loom`). It is a standalone
program in its own repo — connected to loom through **shared submodules
(pinned identically)** and **exported effect files**, never embedded, never
merged.

```
wool window
┌────────────────────────────────────────────────────┐
│ sidebar │ stats │  ┌─ fixed ortho ISOMETRIC viewport ─┐ │
│ toggles │ scene │  │  generated test scene: loom-style │ │
│         │ LIGHT │  │  fractal-noise terrain block + a   │ │
│         │ BLAST │  │  .manifold prop, extracted with    │ │
│         │ SPARKS│  │  Surface Nets, rendered with loom's │ │
│         │ SMOKE │  │  mesh pipeline (sun + point lights,│ │
│         │         │  │  Lambert + Blinn-Phong PBR-lite,   │ │
│         │         │  │  one shadow map, MSAA) + the       │ │
│         │         │  │  effect overlay (blast / sparks / │ │
│         │         │  │  smoke raymarch)                   │ │
│         │ rack    │  └────────────────────────────────┘ │
│         │ panels  │   TRIGGER button or click-in-viewport│
└────────────────────────────────────────────────────┘
```

## What it does

A **live-preview effect lab**. One window shows a small generated test scene
(flat terrain block from loom-style fractal value noise — small, fast,
deterministic seed — plus one authored voxel prop loaded from a `.manifold`
asset). The **TRIGGER** button (or a click in the viewport) plays the
currently authored effect on the surface point under the cursor. The rack
panels (declared in s7) tune the effect; **SAVE** exports it.

### Effect model — stage 1: a rack, not a node editor

An effect is a time-parameterized composition of four layers, each driven by
curves and sliders (`src/effect.h`):

| layer | what it is |
|-------|-----------|
| **Light** | one transient point light: colour, intensity curve over lifetime, radius/attenuation, position offset. Drives the preview's point-light path (`r=1` is exactly loom's attenuation). |
| **Blast core** | a small dynamic mesh (analytic sphere deformed by the noise volume) scaled along a radius curve, rendered through the regular mesh path with an **emissive material** (id 7) so world lighting + the light layer illuminate around it. |
| **Sparks** | GPU-analytic particles: spawn state seeded from the blast noise seed; `p += v·t`, `v.z −= g·t²` computed **in the shader** from spawn state — zero per-frame CPU update. Emissive soft-round billboards, no textures. |
| **Smoke** | the volumetric layer (see the carve-out below). |

Each curve is a small editor widget (drag control points, cubic Catmull-Rom).
Every parameter maps to a named key in the exported s7 table.

### Smoke: the sanctioned carve-out

Loom's rule 14 prohibits raymarching for the **world surface** path. Wool's
build prompt explicitly sanctions an exception for the **smoke/effects
overlay**, which must remain a separate pass with its own pipeline:

- a transparent pass composited over the opaque mesh pass;
- a coarse 3D density tile (default 64³) advected with semi-Lagrangian
  advection + buoyancy + dissipation (closed boundaries, zero net flux —
  pinned by tests);
- an effects-local **raymarch** of the tile per pixel with a bounded step
  count, sampling light **analytically** (light colour × distance falloff +
  ambient; no shadow-map lookups), with soft depth fade against the opaque
  depth buffer;
- precomputed noise volume exported as a `.plane` stack.

The world stays extracted dual-grid meshes (Surface Nets over a dense SDF
tile — same algorithm and boundary rules as loom). See AGENTS.md for the
binding rules of the carve-out, including "state the cost of each technique
in the code".

## Export format — the loom connection

Each authored effect saves as **one s7 file** (`<exe>/effects/<name>.scm`):

```scheme
((version 1)
 (name "nuke")   ; the default effect loaded on start
 (light (enabled 1) (lifetime 1.2) (color 1.0 0.55 0.2)
        (intensity ((0 9) (0.15 4) (1 0)))
        (cr ((0 1) (1 1))) (cg ((0 1) (1 1))) (cb ((0 1) (1 1)))
        (radius 10) (offset (0 0 1.5)))
 (blast (enabled 1) (lifetime 0.8) (radius ((0 0.5) (0.12 7) (0.5 2) (1 0)))
        (rise ((0 0) (1 0)))
        (noise 0.6) (seed 20260101) (stretch 1.8) (color 1.0 0.8 0.4))
 (sparks (enabled 1) (lifetime 1.5) (count 220) (speed ((0 14) (1 6)))
         (gravity 9) (size 0.35) (seed 777) (color 1.0 0.7 0.3))
 (smoke (enabled 1) (lifetime 3) (emission ((0 1) (0.3 0.6) (1 0)))
        (buoyancy 2.2) (dissipation 0.35) (expansion 0.5) (scale 1)
        (grid 64) (steps 32) (seed 4242) (color 0.25 0.24 0.26)))
```

An association list with `(version 1)` first, named blocks per layer, curves
as control-point arrays `((t v) …)` with t normalised to [0,1] over the layer
lifetime. Human-editable, hot-reloadable (`WOOL_LOAD=<path>` at startup or the
LOAD button). Floats round-trip bit-exact (`%.9g`) — pinned by `wool-tests`.

Volumetric data (the smoke noise volume) exports as a **`.plane` stack**
(`assets/noise3d/z%04u.plane`, 8-bit slices, `flags = z`; interpretation in
flags + filename body per the PLANE convention).

Wool **never writes loom's data structures**. Loom's loader (a small, separate
PR to loom) reads the s7 table and evaluates the curves in C — light slot
values over lifetime, blast mesh transform, spark spawn state, smoke tile
spawning. **Per-frame evaluation in C, parameters in s7** — the standard loom
split. The moment loom's loader exists, a saved wool effect must play in loom
with visually identical timing and palette.

## Building and running

```bash
git submodule update --init --recursive
./build-linux.sh                    # build/linux-Release/{wool,wool-tests,make_prop}
./build/linux-Release/make_prop     # author assets/prop/crystal.manifold (once)
./build/linux-Release/wool          # interactive (needs a display + Vulkan)
./build/linux-Release/wool-tests
./build/linux-Release/wool --headless   # checks + wool_headless.ppm captures
```

CMake presets mirror loom's (`linux-debug`, `linux-release`,
`linux-release-perf` with `WOOL_PERF=ON`, `windows-debug`,
`windows-release`); `./build-windows.ps1` on Windows. All deps build from
submodules — no system SDK. First run generates `assets/noise3d/` (the
.plane noise stack) and `effects/` next to the binary.

### Verification

- `wool-tests` — effect-table round-trip (save → load → bit-identical),
  curve evaluation determinism, smoke tile advection sanity (mass decreases
  with dissipation, bitwise conservation at zero force, closed boundaries
  never create mass), `.plane` noise volume load, field `.plane` stack
  round-trip, scene determinism, `.manifold` prop writer/reader round-trip.
- `wool --headless` — builds the UI through the s7 layout, generates the
  fixed-seed scene, triggers the effect at the viewport centre, renders with
  the software path, writes `wool_headless.ppm` (blast peak) and
  `wool_headless_smoke.ppm` — effect looks are diffable.
- Debug hooks: `WOOL_WIN=WxH`, `WOOL_LOG=<path>`, `WOOL_PROFILE=1`,
  `WOOL_TEST_QUIT_AT=<frame>`, `WOOL_DUMP_FRAME=<path>`, `WOOL_MESH_SW=1`,
  `WOOL_LOAD=<effect.scm>`, `WOOL_TRIGGER_AT=<sx,sy>`, `WOOL_EFFECT=<name>`.
- All diagnostics go to **`wool-debug.log` next to the binary** (truncated per
  run, flushed per line; `[perf]`/`[stats]` file-only; `WOOL_LOG=<path>`
  overrides). Performance claims come from `[perf]` timings there, never
  speculation.

## Repository map

```
src/prof.h        WOOL_LOG/WOOL_ERR/WOOL_ZONE + wool-debug.log
src/geom.h        loom-identical iso camera rows, lights, materials, picking
src/wmesh.h       WVertex (64 B, loom's SNVertex layout) + WMesh
src/wfield.h      dense SDF tile: noise, terrain, brushes, exact EDT SDF,
                  snets extraction, .plane stack IO, .manifold prop IO
src/effect.h      curves + 4 layers + play state + s7 export/import
src/smoke.h       noise volume (.plane stack) + density tile + advection + CPU raymarch
src/viewport.h    ST_VIEWPORT plugin (bg/grid/markers + sw overlay hook)
src/curveview.h   ST_CURVE plugin (the curve editor widget)
src/preview_sw.h  software raster + blast builder + spark billboards (headless/fallback)
src/preview_gpu.h Vulkan preview: loom's mesh pipeline + spark/smoke overlay passes
src/wool.h/.h     app state, s7 UI build, scene, rack, events, run loop, headless
src/*.scm         UI in s7: common/palette/tuning + one module per panel + init
shaders/          layer/line (field backend) + mesh/shadow/overlay + spark/smoke
tests/test_wool.c wool-tests
utility/make_prop.c  authors assets/prop/crystal.manifold
```

## Open decisions (assumptions stated, not guessed silently)

- Smoke grid resolution / step count vs. frame budget — measure `[perf]`
  first, then pick (defaults 64³ / 32 steps are the starting hypothesis).
- Sparks in loom's 4-point-light budget vs. purely emissive overlay —
  currently purely emissive.
- Emissive representation in loom's PBR-lite table — wool uses an extra
  `emis` term in the material uniform (id 7); loom's loader PR should adopt
  the same convention.
