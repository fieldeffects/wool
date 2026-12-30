# wool v2 — Navier–Stokes smoke: measured performance + parity

All numbers below are `[perf]` lines from `wool-debug.log`, measured on
**Intel Arc B580 (BMG G21), Mesa 26.3.2, Vulkan 1.2 compute** in this
container, via `WOOL_SIM_GPU=1 ./wool --headless` (a bare headless Vulkan
device — no surface — runs blocking sim steps with timestamp queries; the
preview path records the same dispatches into the frame's command buffer).
CPU numbers are single-threaded clang `-O3 -std=gnu23` on the same machine.
Per AGENTS.md, every claim here comes from a measured line, not speculation.

How to reproduce:

```bash
cmake --build build/linux-Release -j 8
cd build/linux-Release
WOOL_SIM_GPU=1 ./wool --headless          # parity + [perf] smoke_gpu_* / smoke_step_cpu / smoke_gpu_step sweeps
WOOL_SIM_GPU=1 WOOL_SIM_GPU_TRACE=1 WOOL_SIM_GPU_STEPS=3 ./wool --headless   # per-step divergence trace
# perf preset (WOOL_PERF=ON) for the CPU [perf] smoke_step / sw_smoke_raymarch lines:
cmake --preset linux-release-perf && cmake --build build/linux-Release-Perf -j 8
cd build/linux-Release-Perf && WOOL_PROFILE=1 ./wool --headless
```

## Sim step budget (the acceptance line: ≤ 3 ms per step at 30 Hz, GPU, 64³)

GPU compute step, n=64³, default effect (burst emission on), per-step ms from
timestamp queries (`smoke_gpu_step` lines; phase breakdown in parens):

| iterations | step ms | emit | forces | advect | project | commit |
|-----------:|--------:|-----:|-------:|-------:|--------:|-------:|
| 20 | 1.52 | 0.030 | 0.018 | 0.051 | 0.143 | 0.486 |
| 30 | 1.57 | 0.029 | 0.017 | 0.052 | 0.194 | 0.486 |
| 40 | 1.62 | 0.030 | 0.018 | 0.052 | 0.244 | 0.485 |
| 60 (default) | 1.72–1.84 | 0.029 | 0.017 | 0.053 | 0.346–0.366 | 0.486–0.583 |

- **64³ at the default 60 Jacobi iterations: 1.72–1.84 ms/step ≤ 3 ms ✓.**
  At the fixed 30 Hz cadence that is one step every 33 ms; against a 60 FPS
  frame (16.7 ms) the step lands on every other frame, i.e. **≈ 0.9 ms/frame
  amortized ≤ 1.5 ms ✓**.
- Jacobi iteration delta at 64³: project phase 0.143 → 0.346 ms for
  20 → 60 iterations (≈ 5 µs/iteration at 64³); whole-step delta +0.2 ms.
  **Recommended default: 60** — the projection residual acceptance (< 1e-3)
  is pinned at 60 (measured sweep: 20 → 6.8e-2, 30 → 1.4e-2, 40 → 1.6e-3,
  **60 → 2.8e-4**, 80 → 1.7e-4; in the headless effect run the [perf] div
  readout converges 2.4e-1 → 4.5e-4 over 90 steps at 60).
- The remaining ~0.8 ms of the step outside the bracketed phases is the MASK
  pass (full n³ active-mask + box/maxv reduction; the per-workgroup
  shared-memory reduction keeps it to ONE atomic per 8³ cells — the naive
  per-cell atomic on the single stats word cost 39 ms at 64³, measured, and
  was replaced) plus RESET_STATS and the face scatter dispatches.

n=96³ (mushroom-quality grid), same table:

| iterations | step ms | project | commit |
|-----------:|--------:|--------:|-------:|
| 20 | 4.89 | 0.393 | 1.627 |
| 30 | 4.90 | 0.534 | 1.627 |
| 40 | 5.09 | 0.676 | 1.630 |
| 60 | **5.33** | 0.961 | 1.712 |

- **96³ exceeds the 3 ms step budget by 2.3 ms (1.8×) at the default 60
  iterations.** Resolution honesty: the vortex-ring cap reads at **both**
  64³ (golden capture: ring mass 31.8 > core 7.2 at the cap slice) and 96³
  (ring 109.5 > core 15.0), so **grid 64 stays the documented default**;
  `(grid 96)` is the user-selectable higher-quality option and its cost is
  stated here rather than shipped silently.
- CPU fallback (headless / no-compute path): 64³ = 2.3–2.5 ms/step in the
  isolated sweep (3.5–4.0 ms/step inside the perf-build effect run),
  96³ = 7.6–8.4 ms/step.

Memory (one-time, at alloc): 64³ ≈ 24 MB of field buffers (MAC faces
3·(n+1)n²·4 B, cell fields 7·n³·4 B, vec3 scratch 4·3·n³·4 B, masks n³·4 B);
96³ ≈ 60 MB. Stated in src/smoke.h.

## Raymarch (render pass) cost

The overlay raymarch is unchanged in structure from the perf pass: same
bounded step count (`(steps …)`, default 32), same analytic lighting, same
soft depth fade, same SN clip. v2 changes only the **source** of the density
sample: binding 1 of `smoke.frag` is now the sim's `vec2 cell[]` SSBO
(density in `.x`, temperature in `.y`) read with a manual trilinear that
mirrors `ns_tri` op-for-op, instead of a `sampler3D`. Cost per step is the
same class (one trilinear + light math per pixel per step; the manual chain
is 8 SSBO reads + lerps vs one hardware trilinear — same memory traffic,
slightly more instructions; measured delta not separable in this container).
Temperature rides in the **same** SSBO's `.y` — no second texture, no
per-frame upload on the GPU-sim path (the smoke sets bind the sim buffer
directly; a COMPUTE→FRAGMENT barrier precedes the draw). On the CPU-sim
fallback the tile is mirrored into a device-local SSBO per step (n³·8 B —
2 MiB at 64³ per 30 Hz step).

SW-path raymarch for reference (`[perf] sw_smoke_raymarch`, perf preset,
headless): 26–39 ms at 1280×1080, 64³, 32 steps on the CPU — the GPU
fragment pass is the one that matters interactively and its step count is
unchanged from the perf pass.

Measured `[perf] smoke_gpu_record` (host time to record the dispatches into
the frame cmd buffer) is logged in WOOL_PERF builds; GPU-side step time above
is from timestamp queries, not host timing.

## GPU ↔ CPU parity (the v2 contract)

`WOOL_SIM_GPU=1 ./wool --headless` runs the **full NS step** (emit, mask,
forces, advect, scatter, div, Jacobi × iterations, gradient, commit) K=20
times on the GPU and the identical K steps on the CPU with the same
`NsParams`, then compares u/v/w/density/temp.

- Both sides are contraction-free by construction: CPU has
  `#pragma STDC FP_CONTRACT OFF` (src/smoke.h); the GPU shader marks every
  buffer member and local `precise`, which makes glslang emit 314
  `NoContraction` decorations in `ns.comp.spv`. Jacobi is parallel-safe
  (each iteration reads only the previous pressure buffer), the accumulation
  order per cell is fixed and mirrored 1:1 between `ns_step` and `ns.comp`.
- Measured result on Arc B580 / Mesa 26.3.2: **not bitwise** — worst
  max-abs-diff after 20 steps is **4.17e-6** (u), 3.96e-6 (v), 3.70e-6 (w),
  3.58e-6 (density), 3.70e-6 (temp) over ~266k/262k words; the per-step trace
  shows the diff starts at ~1 ulp (2e-6 on O(1) velocities, 7e-8 on density)
  and stays bounded — the projection does not amplify it chaotically. The
  residual is driver-level ulp differences in `OpFDiv`/`OpSqrt`, which are
  not app-controllable (contraction is already off on both sides).
- Therefore the test pins the prompt's stated-tolerance fallback explicitly:
  `CHECK(bitwise || worst <= 1e-4)` — 24× headroom over the measured 4.17e-6 —
  and logs `BITWISE` vs `within tolerance` plus the measured worst diff. The
  contract is not quietly lost: the test fails above 1e-4 and reports which.

## Interactive frame

The container's X server cannot sustain the swapchain loop (the app is
quit/resize-stormed after the first presented frame), so the ≥ 60 FPS
interactive claim is supported here by the measured phase budget, not by an
end-to-end FPS number: GPU sim step 1.72–1.84 ms at 64³/60 iters (every other
frame at 60 FPS → 0.9 ms amortized), raymarch step count unchanged from the
perf pass, mesh/shadow passes unchanged. The interactive binary does start on
the Arc B580 with `ns compute on` and presents its first frame
(`[prof] frame 1: draw 3.5 ms, tris 0` on the empty scene). Debug hook added
for such environments: `WOOL_IGNORE_QUIT=1` keeps running past SDL_QUIT.
