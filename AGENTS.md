# wool — standalone effect-authoring tool for loom

> Wool authors explosion and smoke effects for **loom** (the isometric
> volumetric-field engine in `fieldeffects/loom`). Wool is a **standalone
> program in its own repo** — deeply connected to loom through shared
> submodules (pinned identically to loom) and exported effect files. It is
> never embedded in loom, never merged into it.
>
> **Status:** stage-1 effect lab (rack, not a node editor)
> **Scope:** a live-preview effect lab: one window, a fixed isometric
> viewport showing a generated test scene, and s7-declared panels that tune
> the effect. Save exports the effect for loom to play.
> **Primary languages:** C23 and S7 Scheme (inherited from loom)

---

## 1. Relationship to loom

Wool inherits loom's engineering rules **verbatim** (see loom's AGENTS.md —
read it first; this file restates the ones that bind wool directly):

- **C23, never C++.** Compile as C (`-std=c2x`/C23). No C++ toolchain, STL, or
  C++ ABI dependencies. CMake enforces C23 on wool's targets and treats
  warnings as errors (`-Wall -Wextra -Wpedantic -Werror`, `/W4 /WX` on MSVC).
- **s7 is the content plane for ALL UI and data.** UI is declared in s7
  (`src/*.scm`), never constructed in C; per-frame updates go through the
  bindings (`set-text`, direct `field_set_text_data`), never per-frame
  Scheme evaluation. Effect parameters are exported as s7 tables.
- **encode-uid/decode-uid for every UID.** A 32-bit UID is `[ AA BB CC DD ]`
  built with `encode-uid` (src/common.scm). A raw hex UID literal anywhere in
  the project is a bug; palette/colour hex literals are the only allowed
  `#x…` values in `.scm` files.
- **Palette from palette.scm.** All UI colours live in `src/palette.scm`
  (a clone of loom's); the C host reads them back via `s7_name_to_value`.
  Never hardcode a UI hex in C.
- **Debug output to `wool-debug.log` next to the running binary**
  (`WOOL_LOG=<path>` overrides; truncated at start, flushed per line;
  `[perf]`/`[stats]` are file-only so an IDE console pipe can never block
  the loop; errors also go to stderr). Gitignored — never commit it.
  Verbose per-frame timing: build the `linux-release-perf` preset
  (`WOOL_PERF=ON`), runtime knob `WOOL_PROFILE=1`. Never scrape an IDE
  console — the log file is the source of truth. **Every performance claim
  comes from `[perf]` timings in wool-debug.log, not speculation.**
- **No AI attribution** in any commit message, PR description, or issue —
  no `Co-authored-by:`/`Signed-off-by:` trailers, ever. Never modify
  `git config` (`user.name`/`user.email`), never pass `--author` to
  `git commit`.
- **Shared stack pinned identically to loom** (see `.gitmodules`):
  `field/` (GUI backend + node/stencil model + `field_s7.h`), `plane/`
  (`.plane` loader), `s7/`, `manifold/` (`.manifold` voxel assets),
  `glfw/` (reference host only), `third_party/` (SDL3, Vulkan-Headers,
  Vulkan-Loader, glslang, tracy). Do not bump a pin without loom bumping it
  first.
- **The field GUI library is a submodule** (`field/`): when a change is
  rational there, modify `field` directly (on its own branch), never work
  around it in the host.
- **C owns mechanism; Scheme owns content.** Per-frame simulation, per-cell
  and per-pixel work stays in C; Scheme defines what the numbers are.
- Slider style rule (docs/gui.md in loom): sliders that tune a parameter
  keep the grip style (`SS_GRIP`); sliders representing an amount — sizes,
  counts, positions, indices — use the ribbon style (`SS_RIBBON`).
  "How much/many" → ribbon, "how strongly/which way" → grip.
- Version control: read-only git operations are always allowed; commits,
  pushes, merges etc. only by explicit request. No AI attribution trailers.

### The smoke carve-out (sanctioned exception to loom's rule 14)

Loom's AGENTS.md rule 14 prohibits raymarch/splat/cube render paths for the
**world surface**. Wool's build prompt explicitly sanctions an exception:

> The smoke/effects **overlay pass** may use a transparent sorted pass, a
> coarse 3D density tile with semi-Lagrangian advection + buoyancy +
> dissipation, and an effects-local raymarch with analytic lighting. The
> prohibition protects the world render path; the overlay is a separate pass
> with its own pipeline.

Rules of the carve-out (binding):

1. The world in wool's preview is **extracted dual-grid meshes** (Naive
   Surface Nets over a dense SDF tile — same algorithm and boundary rules as
   loom's `editor/snets.h`), rendered through the regular mesh pipeline.
   Raymarching/cubes/splats are prohibited for the world, exactly as in
   loom.
2. Smoke lives **only** in the effects overlay pass (`src/smoke.h`,
   `shaders/smoke.*`), a separate transparent pipeline drawn after the opaque
   mesh pass. It never replaces or alters the world path.
3. Smoke must read as a **field** (volumetric density), never as textured
   billboard sprites.
4. Every auxiliary technique states its **cost in the code where it
   matters** (grid resolution × cells, step count × pixels, memory bytes).
5. The same carve-out applies to loom's future effect pass (a separate PR to
   loom): parameters in s7, per-frame evaluation in C.

### What wool deliberately does NOT build (stage 1)

- No node-graph UI — the effect is a **rack** of four layers (light, blast,
  sparks, smoke), each driven by curves + sliders.
- No undo/redo beyond revert-to-saved (LOAD restores the last saved table).
- No per-pixel dynamic node evaluation — curves are evaluated per frame in C
  at layer granularity, not per pixel in Scheme.
- Wool never writes loom's data structures; it exports s7 tables + `.plane`
  stacks that loom's loader (separate PR) reads.

---

## 2. What wool is

One window: a **fixed orthographic isometric viewport** (identical projection
math to loom: `VP_HS=12, VP_VS=6, VP_ES=12`, yaw 0, fit zoom — see
`src/geom.h`) showing a small generated test scene — a flat terrain block
from loom-style fractal value noise (small, fast, deterministic seed) plus
one authored voxel prop loaded from a `.manifold` asset
(`assets/prop/crystal.manifold`, authored by `utility/make_prop.c`). A
**TRIGGER** button (and click-in-viewport) plays the currently authored
effect on the surface point under the cursor. Panels tune the effect; SAVE
exports it.

### Effect model (stage 1: a rack)

An effect is a time-parameterized composition of four layers, each driven
by curves and sliders (src/effect.h):

- **Light** — one transient point light (colour, intensity curve over
  lifetime, radius/attenuation, position offset). Drives the preview's
  point-light path (loom's unshadowed, distance-attenuated Lambert; `radius`
  scales the attenuation so `r=1` is exactly loom's formula).
- **Blast core** — a small dynamic mesh (analytic sphere deformed by the
  noise volume) scaled along a radius curve, rendered through the regular
  mesh path with an **emissive material** (material id 7, the `emis` term in
  the material uniform — wool's answer to loom's open "emissive
  representation" decision).
- **Sparks** — GPU-analytic particles: spawn state seeded from the blast
  noise seed; `p += v·t`, `v.z −= g·t²` computed **in the shader** from spawn
  state (zero per-frame CPU update on the GPU path; the CPU path evaluates
  the identical formula for the headless capture). Emissive billboards with a
  soft round falloff — no textures.
- **Smoke** — the volumetric layer (the carve-out above).

Each curve is the curve editor widget (drag control points, cubic
Catmull-Rom interpolation — `src/curveview.h`). Every parameter maps to a
named key in the exported s7 table.

### Export format (the loom connection)

Each authored effect saves as **one s7 file** (`<exe>/effects/<name>.scm`):
an association list with `(version 1)` first, then named blocks per layer —
`(light …) (blast …) (sparks …) (smoke …)` — curves stored as control-point
arrays `((t v) …)`. Human-editable, hot-reloadable (`WOOL_LOAD=<path>`).
Volumetric data (the smoke noise volume) exports as a **`.plane` stack**
(`assets/noise3d/z%04u.plane`, 8-bit slices, flags = z; interpretation in
flags + filename body per the PLANE convention).

Loom's loader (a small, separate PR to loom) reads the s7 table and evaluates
the curves in C: light slot values over lifetime, blast mesh transform, spark
spawn state, smoke tile spawning. **Per-frame evaluation in C, parameters in
s7 — the standard loom split.** The moment loom's loader exists, a saved
wool effect must play in loom with visually identical timing and palette.

---

## 3. Architecture

```
src/prof.h         WOOL_LOG/WOOL_ERR/WOOL_ZONE, wool-debug.log (WOOL_LOG override)
src/geom.h         camera rows (loom-identical iso projection), lights, materials, picking
src/wmesh.h        WVertex (64 B, loom's SNVertex layout) + WMesh
src/wfield.h       dense SDF tile: noise, terrain, brushes, exact EDT SDF,
                   snets extraction (one mesh), .plane stack IO, .manifold prop IO
src/effect.h       curves + the 4 layers + play state + s7 export/import (version 1)
src/smoke.h        noise volume (.plane stack) + v2 MAC-grid NS solver (CPU) +
                   density tile + CPU raymarch; FP_CONTRACT OFF (GPU parity contract)
src/nsgpu.h        v2 NS solver on GPU compute (headless device or renderer's),
                   deferred step recording into the frame cmd buffer
src/viewport.h     ST_VIEWPORT plugin: bg/grid/markers + sw overlay hook
src/curveview.h    ST_CURVE plugin: the curve editor widget
src/preview_sw.h  software raster + blast builder + spark billboards (headless/fallback)
src/preview_gpu.h  Vulkan preview (loom's mesh pipeline pattern + effects passes)
src/wool.h         app state, s7 UI build, scene build, rack polling, events
src/wool_app.h     wool_run (SDL3 loop) + wool_headless (checks + PPMs + WOOL_SIM_GPU parity)
src/*.scm          UI declared in s7: common/palette/tuning + one module per panel + init
shaders/           layer/line (field backend) + mesh/shadow/overlay + spark/smoke (effects)
                   + ns.comp (v2 solver, one pass per push constant, precise/NoContraction)
tests/test_wool.c  wool-tests: effect round-trip, curve determinism, smoke
                   advection sanity, .plane noise load, field stack, prop IO,
                   v2 NS suite (projection residual, solids invariants, parity, modes)
utility/make_prop.c  authors assets/prop/crystal.manifold (self-validating)
```

### Rendering

- The preview renderer models loom's mesh GPU pipeline: Vulkan via the field
  backend's device, MSAA, one directional sun + point lights, Lambert +
  Blinn-Phong PBR-lite, one shadow map, overlay composite clipped to the
  viewport node (SN stencil) — **the same lighting model loom uses**, so
  what you tune in wool is what loom shows.
- `--headless` (and `WOOL_MESH_SW=1`) renders through the software path
  (`src/preview_sw.h`): same camera rows, same light/palette parameters —
  plain Lambert, no shadow map (loom's documented software-path difference).
- Effects overlay: sparks as alpha-blended instanced billboards drawn in the
  mesh pass after the opaque geometry; smoke as a fullscreen effects pass
  raymarching the density 3D texture with analytic lighting and soft depth
  fade (the sanctioned carve-out; separate pipeline, never the world path).

### Verification

- `wool-tests` — the data-level suite (see tests/test_wool.c).
- `wool --headless` — builds the UI through the s7 layout, generates the
  fixed-seed scene, triggers the effect at the viewport centre, renders with
  the software path and writes `wool_headless.ppm` (blast peak) +
  `wool_headless_smoke.ppm` (late smoke) — effect looks are diffable.
- Debug hooks: `WOOL_WIN=WxH`, `WOOL_LOG=<path>`, `WOOL_PROFILE=1`,
  `WOOL_TEST_QUIT_AT=<frame>`, `WOOL_DUMP_FRAME=<path>`, `WOOL_MESH_SW=1`,
  `WOOL_LOAD=<effect.scm>`, `WOOL_TRIGGER_AT=<sx,sy>`, `WOOL_EFFECT=<name>`.

---

## 4. Build

Mirror of loom's build (all deps from submodules, no system SDK):

```bash
git submodule update --init --recursive
./build-linux.sh                    # build/linux-Release/{wool,wool-tests,make_prop}
./build/linux-Release/wool          # interactive (needs a display + Vulkan)
./build/linux-Release/wool-tests
./build/linux-Release/wool --headless
```

CMake presets mirror loom's: `linux-debug`, `linux-release`,
`linux-release-perf` (WOOL_PERF=ON), `windows-debug`, `windows-release`
(same build dirs as `build-linux.sh` / `build-windows.ps1`).
`./build-windows.ps1` on Windows. First run generates
`assets/noise3d/` (the .plane noise stack) and `effects/` next to the binary;
run `make_prop` once to author `assets/prop/crystal.manifold`.

---

## 5. Open decisions (state assumptions, don't guess silently)

- Smoke grid resolution and raymarch step count vs. frame budget — **measured
  in v2** (docs/perf-v2.md): 64³ GPU step 1.7–1.8 ms ≤ 3 ms at 30 Hz
  (`[perf] smoke_gpu_step`), raymarch steps 32 unchanged; 96³ is 5.3 ms
  (over budget, stated) and the vortex ring reads at both resolutions, so
  64³ stays the default and 96³ is a documented user option. Jacobi default
  is 60 iterations (residual < 1e-3 pinned there; sweep in docs/perf-v2.md).
- GPU↔CPU parity: bitwise is the contract; on Arc B580/Mesa it is not
  reachable (driver OpFDiv/OpSqrt ulps — contraction is off on both sides:
  CPU `FP_CONTRACT OFF`, GPU `precise`/NoContraction), so the headless test
  pins the stated tolerance ≤ 1e-4 over 20 steps (measured 4.2e-6).
- Whether sparks get a light contribution in loom's 4-point-light budget or
  stay purely emissive in the overlay — currently purely emissive.
- Emissive material representation in loom's PBR-lite table — wool uses an
  extra `emis` term in the material uniform (id 7 = emissive slot); loom's
  loader PR should adopt the same convention so saved effects match.
- Effect file naming/discovery beyond `WOOL_EFFECT`/`WOOL_LOAD` (a picker
  list) — deferred.

---

## 6. Version control and attribution (copied from loom's AGENTS.md §14–15)

- All read-only git operations are always allowed — run them without asking.
- All other version control actions (commit, push, merge, rebase, stash,
  reset, clean, tag creation, branch changes, etc.) only by explicit
  request.
- Feature branches are short-lived: when a feature is developed on a
  dedicated branch, rebase it onto the target branch first, then merge, then
  delete the branch — only the main branch survives (main in wool, master in
  loom, main in field/).
- NEVER add `Co-authored-by:`, `Signed-off-by:`, or any AI attribution
  trailers to commit messages, pull request descriptions, or issues.
- NEVER modify `git config` (`user.name` or `user.email`) and NEVER pass
  `--author` when running `git commit`.
- All commits and PRs must be attributed solely to the local Git user.
