/**
 * @file src/smoke.h
 * @brief The smoke layer — the volumetric part of a wool effect.
 *
 * SANCTIONED CARVE-OUT (see wool AGENTS.md "Smoke carve-out"): everything here
 * lives in the effects-overlay pass and never touches the world render path.
 * The world stays extracted dual-grid meshes (loom's rule); smoke rides above
 * as a separate transparent pass with its own pipeline.
 *
 * Model: a coarse 3D density tile (n^3, default 64^3 — cost: 262k cells,
 * ~2 MB for density+velocity at n=64) in a world AABB around the effect
 * origin. Per frame (CPU here; the same field uploads to a 3D texture for
 * the GPU overlay):
 *   1. emission — inject density (rate from the emission curve) in a sphere
 *      at the origin, with an outward initial velocity;
 *   2. forces — buoyancy (v.z += buoy * density * dt) plus a cheap curl from
 *      the noise volume (grad of the trilinear noise * curl amp * dt);
 *   3. semi-Lagrangian advection — sample density AND velocity at the
 *      backtraced position p - v*dt (trilinear, CLAMPED at the border) —
 *      clamping + zeroed border velocity = closed boundaries, zero net flux;
 *   4. dissipation — density *= max(0, 1 - diss*dt) (mass strictly decreases).
 * Cost per step at n=64: 4 trilinear fetches per cell ≈ 1M fetches, a few
 * ms in C — measured in wool-debug.log [perf] lines, not guessed.
 *
 * Rendering: an effects-local raymarch of the tile per pixel (bounded step
 * count = smoke.steps), sampling light ANALYTICALLY per sample (light colour
 * × distance falloff + cheap ambient — no shadow-map lookups, by design),
 * accumulating absorption/emission, with a soft depth fade against the
 * opaque depth buffer. GPU side: shaders/smoke.* over a 3D density texture.
 *
 * The noise volume is exported/imported as a .plane stack (one 8-bit slice
 * per z, flags = z) — interpretation in flags + filename per the PLANE
 * convention; wool-tests pins load determinism.
 */
#pragma once

/* Bitwise GPU<->CPU parity contract (v2): every float op in the NS solver is
 * written in a FIXED order on both paths (CPU here, shaders/ns.comp on GPU) and
 * contraction is switched OFF so `a + b*c` is never fused into an FMA on the
 * CPU side (GLSL never fuses without fast-math). sqrt/div/min/max are exact
 * on both. This is what lets the parity test compare buffers bit-for-bit. */
#pragma STDC FP_CONTRACT OFF

#include "wfield.h"   /* wf_fbm3d, plane.h, hash */
#include "geom.h"
#include "effect.h"
#include "prof.h"     /* WOOL_PERF_LOG + [perf] contract (no SDL dependency) */
#include "field/field.h"   /* Frame, ltrb32u for the software raymarch */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- noise volume (.plane stack) ----------------------------------------------
 * 8-bit fbm3d volume, one .plane slice per z (shift=3, flags=z), n x n per
 * slice, directory <dir>/z%04u.plane. Generated deterministically from a
 * seed when missing; exported so loom can ship the same volume. */

typedef struct {
    uint32_t n;
    uint8_t* v;        ///< n*n*n, v[(z*n + y)*n + x]
} NoiseVol;

static inline void noisevol_free(NoiseVol* nv) { free(nv->v); nv->v = nullptr; }

static inline void noisevol_generate(NoiseVol* nv, uint32_t n, uint32_t seed) {
    nv->n = n;
    nv->v = (uint8_t*)malloc((size_t)n * n * n);
    const float freq = 3.0f / (float)n;    /* ~3 features across the volume */
    for (uint32_t z = 0; z < n; ++z)
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x) {
                const float f = wf_fbm3d(seed, (float)x * freq, (float)y * freq,
                                         (float)z * freq, 4);
                nv->v[((size_t)z * n + y) * n + x] = (uint8_t)(f * 255.0f + 0.5f);
            }
}

static inline bool noisevol_save(const NoiseVol* nv, const char* dir) {
    wf_mkdir(dir);
    char sub[1024];
    for (uint32_t z = 0; z < nv->n; ++z) {
        Plane pl;
        if (!plane_alloc(&pl, nv->n, nv->n, 3)) return false;   /* 8-bit chunks */
        pl.flags = z;
        for (uint32_t y = 0; y < nv->n; ++y)
            for (uint32_t x = 0; x < nv->n; ++x)
                plane_set(&pl, x, y, nv->v[((size_t)z * nv->n + y) * nv->n + x]);
        snprintf(sub, sizeof sub, "%s/z%04u.plane", dir, z);
        const bool ok = plane_save(&pl, sub);
        plane_free(&pl);
        if (!ok) return false;
    }
    return true;
}

/** @brief Load a .plane noise stack (zero-copy slices; the caller keeps the
 *         file buffers alive — wool keeps one global volume for the process
 *         lifetime). Returns false on any mismatch. */
static inline bool noisevol_load(NoiseVol* nv, const char* dir, uint32_t expect_n) {
    char sub[1024];
    nv->n = expect_n;
    const size_t n3 = (size_t)expect_n * expect_n * expect_n;
    nv->v = (uint8_t*)malloc(n3);
    if (!nv->v) return false;
    /* keep the mapped file buffers alive in a static array (process-lifetime) */
    static uint8_t* keep[256];
    static uint32_t keep_n = 0;
    if (keep_n + expect_n > 256) { free(nv->v); nv->v = nullptr; return false; }
    for (uint32_t z = 0; z < expect_n; ++z) {
        snprintf(sub, sizeof sub, "%s/z%04u.plane", dir, z);
        FILE* fp = fopen(sub, "rb");
        if (!fp) { free(nv->v); nv->v = nullptr; return false; }
        fseek(fp, 0, SEEK_END);
        const long sz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        uint8_t* buf = (uint8_t*)malloc((size_t)sz);
        if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
            free(buf); fclose(fp); free(nv->v); nv->v = nullptr; return false;
        }
        fclose(fp);
        Plane pl;
        if (!plane_load(&pl, buf, (size_t)sz) || pl.width != expect_n ||
            pl.height != expect_n || pl.shift != 3 || pl.flags != z) {
            free(buf); free(nv->v); nv->v = nullptr; return false;
        }
        keep[keep_n++] = buf;
        for (uint32_t y = 0; y < expect_n; ++y)
            for (uint32_t x = 0; x < expect_n; ++x)
                nv->v[((size_t)z * expect_n + y) * expect_n + x] = (uint8_t)plane_get(&pl, x, y);
    }
    return true;
}

/** @brief Trilinear sample of the noise volume in [0,1]^3 (clamped). */
static inline float noisevol_sample(const NoiseVol* nv, float x, float y, float z) {
    const float n = (float)nv->n;
    float fx = fminf(fmaxf(x, 0.0f), 1.0f) * (n - 1.0f);
    float fy = fminf(fmaxf(y, 0.0f), 1.0f) * (n - 1.0f);
    float fz = fminf(fmaxf(z, 0.0f), 1.0f) * (n - 1.0f);
    const int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
    const int x1 = x0 + 1 < (int)n ? x0 + 1 : x0;
    const int y1 = y0 + 1 < (int)n ? y0 + 1 : y0;
    const int z1 = z0 + 1 < (int)n ? z0 + 1 : z0;
    const float ax = fx - (float)x0, ay = fy - (float)y0, az = fz - (float)z0;
    const uint32_t nn = nv->n;
    #define NV(x, y, z) ((float)nv->v[((size_t)(z) * nn + (y)) * nn + (x)] * (1.0f / 255.0f))
    const float c00 = NV(x0, y0, z0) + (NV(x1, y0, z0) - NV(x0, y0, z0)) * ax;
    const float c10 = NV(x0, y1, z0) + (NV(x1, y1, z0) - NV(x0, y1, z0)) * ax;
    const float c01 = NV(x0, y0, z1) + (NV(x1, y0, z1) - NV(x0, y0, z1)) * ax;
    const float c11 = NV(x0, y1, z1) + (NV(x1, y1, z1) - NV(x0, y1, z1)) * ax;
    const float c0 = c00 + (c10 - c00) * ay;
    const float c1 = c01 + (c11 - c01) * ay;
    return c0 + (c1 - c0) * az;
    #undef NV
}

/* --- the smoke tile -------------------------------------------------------------
 * The NS solver runs incompressible Navier–Stokes on a STAGGERED MAC GRID:
 * velocity lives on cell FACES (u: (n+1)*n*n, v: n*(n+1)*n, w: n*n*(n+1)),
 * density + temperature on cell CENTERS. The MAC layout is what makes solid
 * boundaries exact: a face either crosses a solid or it doesn't — there is
 * no fractional wall. All scratch is allocated ONCE here (the perf pass:
 * no per-step malloc) and the active mask/box gate every pass (perf pass).
 *
 * Memory at n=64: faces 3*(n+1)n^2*4B ≈ 3.2 MB, cell fields (density, temp,
 * pa, pb, div, sd, st) 7*n^3*4B ≈ 7.3 MB, vec3 scratch (frc, uc, uc2)
 * 3*3*n^3*4B ≈ 9.4 MB, masks ≈ 1 MB — ≈ 21 MB total, fine at n=96 too
 * (≈ 71 MB). */
typedef struct {
    uint32_t n;          ///< grid resolution (n^3 cells)
    float*   density;    ///< n^3, cell-centered (the raymarch reads this)
    /* --- staggered MAC velocity (world units / s) --- */
    float*   u;          ///< (n+1)*n*n  x-faces, idx ((k*n + j)*(n+1) + i)
    float*   v;          ///< n*(n+1)*n  y-faces, idx ((k*(n+1) + j)*n + i)
    float*   w;          ///< n*n*(n+1)  z-faces, idx ((k*n + j)*n + i)
    float*   temp;       ///< n^3 cell-centered temperature (advected, drives buoyancy)
    float*   pa;         ///< n^3 pressure ping-pong A (warm-started across steps)
    float*   pb;         ///< n^3 pressure ping-pong B
    /* --- persistent scratch (allocated once — perf pass) --- */
    float*   div;        ///< n^3 divergence scratch
    float*   frc;        ///< n^3 * 3 force scratch
    float*   uc;         ///< n^3 * 3 cell-centered velocity (gather/advect ping-pong A)
    float*   uc2;        ///< n^3 * 3 (ping-pong B)
    float*   sd;         ///< n^3 advected density
    float*   st;         ///< n^3 advected temperature
    /* --- solid mask + per-face flags (built once per scene, n^3 SDF samples) --- */
    uint8_t* solid;      ///< n^3 cell solid flags (sampled from the world SDF)
    uint8_t* fsx;        ///< (n+1)*n*n x-face solid flags (a face is solid iff it
    uint8_t* fsy;        ///< n*(n+1)*n y-face  crosses a solid cell — exact MAC
    uint8_t* fsz;        ///< n*n*(n+1) z-face  boundary, no fractional wall)
    uint8_t* active;      ///< n^3 active mask (perf pass: gates every pass)
    int      box[6];     ///< active AABB {ax0,ay0,az0,ax1,ay1,az1} inclusive, from the mask
    float    maxv;       ///< max |cell velocity| of the last step (dilation bound)
    float    bmin[3];    ///< world AABB of the tile
    float    bmax[3];
    float    cell;       ///< world units per cell
    uint32_t seed;
    uint32_t rev;        ///< bumped by every inject/step — the GPU upload check
    uint64_t solids_rev;///< scene revision the solid mask was built for
    int      has_solids; ///< 1 when the mask was built from a world SDF
    /* [perf] last-step phase times in ms (filled under WOOL_PERF) */
    double   t_forces, t_advect, t_project, t_commit, t_step;
    double   dbg_presd;   ///< test hook: sum(sd) right before commit
} SmokeTile;

static inline uint32_t smoke_idx(const SmokeTile* s, uint32_t x, uint32_t y, uint32_t z) {
    return (z * s->n + y) * s->n + x;
}
static inline uint32_t ns_uf(const SmokeTile* s, uint32_t i, uint32_t j, uint32_t k) {
    return ((size_t)k * s->n + j) * (s->n + 1) + i;
}
static inline uint32_t ns_vf(const SmokeTile* s, uint32_t i, uint32_t j, uint32_t k) {
    return ((size_t)k * (s->n + 1) + j) * s->n + i;
}
static inline uint32_t ns_wf(const SmokeTile* s, uint32_t i, uint32_t j, uint32_t k) {
    return ((size_t)k * s->n + j) * s->n + i;
}

static inline void smoke_init(SmokeTile* s, uint32_t n,
                              const float bmin[3], const float bmax[3], uint32_t seed) {
    memset(s, 0, sizeof *s);
    s->n = n;
    const size_t n3 = (size_t)n * n * n;
    const size_t nu = (size_t)(n + 1) * n * n, nv = (size_t)n * (n + 1) * n, nw = (size_t)n * n * (n + 1);
    s->density = (float*)calloc(n3, sizeof(float));
    s->u       = (float*)calloc(nu, sizeof(float));
    s->v       = (float*)calloc(nv, sizeof(float));
    s->w       = (float*)calloc(nw, sizeof(float));
    s->temp    = (float*)calloc(n3, sizeof(float));
    s->pa      = (float*)calloc(n3, sizeof(float));
    s->pb      = (float*)calloc(n3, sizeof(float));
    s->div     = (float*)calloc(n3, sizeof(float));
    s->frc     = (float*)calloc(n3 * 3, sizeof(float));
    s->uc      = (float*)calloc(n3 * 3, sizeof(float));
    s->uc2     = (float*)calloc(n3 * 3, sizeof(float));
    s->sd      = (float*)calloc(n3, sizeof(float));
    s->st      = (float*)calloc(n3, sizeof(float));
    s->solid   = (uint8_t*)calloc(n3, 1);
    s->fsx     = (uint8_t*)calloc(nu, 1);
    s->fsy     = (uint8_t*)calloc(nv, 1);
    s->fsz     = (uint8_t*)calloc(nw, 1);
    s->active  = (uint8_t*)calloc(n3, 1);
    memcpy(s->bmin, bmin, sizeof s->bmin);
    memcpy(s->bmax, bmax, sizeof s->bmax);
    s->cell = n > 0 ? (bmax[0] - bmin[0]) / (float)n : 1.0f;
    s->seed = seed;
    s->rev = 0;
    s->box[0] = s->box[1] = s->box[2] = (int)n;   /* empty box */
    s->box[3] = s->box[4] = s->box[5] = -1;
}

static inline void smoke_free(SmokeTile* s) {
    free(s->density);
    free(s->u); free(s->v); free(s->w); free(s->temp);
    free(s->pa); free(s->pb);
    free(s->div); free(s->frc); free(s->uc); free(s->uc2); free(s->sd); free(s->st);
    free(s->solid); free(s->fsx); free(s->fsy); free(s->fsz); free(s->active);
    memset(s, 0, sizeof *s);
}

/** @brief World -> tile-local [0,1]^3 (clamped). */
static inline void smoke_world_to_local(const SmokeTile* s, const float w[3], float out[3]) {
    for (int a = 0; a < 3; ++a) {
        const float e = s->bmax[a] - s->bmin[a];
        float t = e > 1e-9f ? (w[a] - s->bmin[a]) / e : 0.0f;
        out[a] = fminf(fmaxf(t, 0.0f), 1.0f);
    }
}

/** @brief Trilinear density sample at a WORLD position (clamped at borders). */
static inline float smoke_sample_density(const SmokeTile* s, const float w[3]) {
    float l[3];
    smoke_world_to_local(s, w, l);
    const float n = (float)s->n;
    const float fx = l[0] * (n - 1.0f), fy = l[1] * (n - 1.0f), fz = l[2] * (n - 1.0f);
    const int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
    const int x1 = x0 + 1 < (int)n ? x0 + 1 : x0;
    const int y1 = y0 + 1 < (int)n ? y0 + 1 : y0;
    const int z1 = z0 + 1 < (int)n ? z0 + 1 : z0;
    const float ax = fx - x0, ay = fy - y0, az = fz - z0;
    const uint32_t nn = s->n;
    #define D(x, y, z) (s->density[((size_t)(z) * nn + (y)) * nn + (x)])
    const float c00 = D(x0, y0, z0) + (D(x1, y0, z0) - D(x0, y0, z0)) * ax;
    const float c10 = D(x0, y1, z0) + (D(x1, y1, z0) - D(x0, y1, z0)) * ax;
    const float c01 = D(x0, y0, z1) + (D(x1, y0, z1) - D(x0, y0, z1)) * ax;
    const float c11 = D(x0, y1, z1) + (D(x1, y1, z1) - D(x0, y1, z1)) * ax;
    const float c0 = c00 + (c10 - c00) * ay;
    const float c1 = c01 + (c11 - c01) * ay;
    return c0 + (c1 - c0) * az;
    #undef D
}

/* ============================================================================
 * v2 — incompressible Navier–Stokes on the voxel tile (Stam-style stable
 * fluids, upgraded), coupled to the world's solid voxels.
 *
 * Per fixed step (30 Hz, GPU compute ping-pong in preview/nsgpu; identical
 * op order here on CPU — the parity contract):
 *   0. emission (ns_inject, mode-dependent: burst | plume | mushroom)
 *   1. mask     — active mask + AABB + max|v| (perf pass; gates every pass)
 *   2. forces   — buoyancy from temperature + vorticity confinement
 *   3. advect   — semi-Lagrangian velocity (cell-centered, re-staggered),
 *                 then density + temperature
 *   4. project  — divergence -> Jacobi pressure solve (fixed iteration
 *                 count, warm-started, parallel-safe: each iteration reads
 *                 only the previous buffer) -> subtract pressure gradient
 *   5. commit   — dissipate, zero density in solids, zero solid faces
 *
 * Terrain coupling (the heart of v2):
 *   - solid cell mask sampled from the world SDF once per scene (n^3 samples,
 *     one pass — see ns_build_solids), per-face solid flags derived from it:
 *     a MAC face is solid iff either adjacent cell is solid (exact — a face
 *     either crosses a solid or it doesn't, no fractional wall).
 *   - NO-THROUGH: any velocity face that crosses into a solid is zeroed before
 *     the divergence pass; the pressure solve then sees the wall and enforces
 *     it everywhere downstream.
 *   - FREE-SLIP (not no-slip): the face velocity IS the normal component, so
 *     zeroing it kills only the normal component — tangential velocity lives
 *     on the OTHER faces and survives untouched. Organic smoke slides along
 *     walls and pours over ledges instead of stalling (no-slip would need the
 *     tangential components killed too — that is viscous syrup, not smoke).
 *   - PRESSURE NEUMANN BC: across a solid (or inactive/outside) face the
 *     Jacobi pass uses the cell's own previous pressure as the ghost value
 *     (equal-pressure ghost cell) — this is what makes the Poisson solve
 *     produce flow AROUND obstacles rather than into them.
 *   - NO DENSITY IN SOLIDS: the commit pass zeroes any density that advected
 *     into a solid cell (pinned by wool-tests, bitwise).
 * Consequences that fall out for free: smoke pooling in craters, splitting
 * around the prop, pouring down ledges; an explosion-carved crater just
 * rebuilds the mask (hooks exist; two-way erosion feedback is out of scope).
 *
 * Open top: the tile's z=n faces are NOT solid — smoke can leave through the
 * top (the only mass sink besides dissipation; the conservation test pins it).
 * All other tile boundary faces are closed (zero normal velocity).
 *
 * Mushroom clouds: a hot buoyant column rising into stably stratified air
 * (ambient temperature gradient, tamb_lo -> tamb_hi over the tile) is
 * Rayleigh–Taylor unstable: the plume decelerates, rolls up into a vortex ring
 * at its cap, and drags the stem behind it. v2 provides the setup that lets
 * the instability fire: seeded band-limited perturbation at injection
 * (perturb/perturb-seed, reusing the noise volume) + the ambient gradient.
 * The solver produces the ring as physics, not as a preset.
 * ==========================================================================*/

/** @brief Per-step NS parameters — ONE struct shared by the CPU solver and
 *         the GPU compute path (uploaded to the params SSBO), so both run the
 *         identical cadence and iteration count. */
typedef struct {
    uint32_t n;
    float    dt;          ///< fixed step (1/30 s)
    float    cell;        ///< world units per cell
    float    inv_cell;
    uint32_t iterations;  ///< Jacobi iterations (knob, default 60 — see effect.h)
    float    omega;       ///< weighted-Jacobi relax (1.0 = plain Jacobi; >1 diverges on the Neumann null space)
    float    vorticity;   ///< confinement strength eps
    float    buoyancy;    ///< buoyancy gain: F.z = buoyancy * temperature * (temp - tamb(z))
    float    temperature; ///< temperature scale driving buoyancy
    float    dissipation;
    float    tamb_lo;     ///< ambient temperature at tile bottom (stratification gradient)
    float    tamb_hi;     ///< ambient temperature at tile top (warmer aloft = stable; cap stalls)
    int32_t  obstacles;   ///< terrain coupling on/off
    int32_t  mode;        ///< WOOL_SMOKE_*
    int32_t  emit_on;
    /* emission (one injection per step while emit_on). NOTE: scalar fields
     * only — this struct is uploaded 1:1 as the params SSBO (std430 block in
     * shaders/ns.comp), so no vec3/array members (their std430 stride would
     * not match the C layout). */
    float    emit_ox, emit_oy, emit_oz;
    float    emit_radius; ///< base injection radius (world units), mode scales it
    float    emit_rate;   ///< from the emission curve
    float    emit_speed;  ///< base outward speed
    float    emit_phase;  ///< normalised lifetime (mushroom: cap burst vs stem)
    float    perturb;     ///< injection noise amplitude (RT seeding)
    uint32_t perturb_seed;
    uint32_t turb_seed;   ///< tile seed (the smoke SEED slider) — offsets the
                          ///< turbulence sampler so SEED changes the stir pattern
    float    turb;        ///< per-step curl-of-noise stir amplitude (late-phase symmetry breaker)
    float    erode;       ///< per-step noise-shaped density erosion (late-phase filaments)
    float    wind_x, wind_y, wind_z;   ///< ambient wind (world units/s), added at the advect backtrace
    float    drag;        ///< linear velocity damping 1/s: uc *= 1/(1+drag*dt) in FORCES (0 = off)
    float    cool;        ///< extra temperature relaxation 1/s in COMMIT (0 = decays with density)
    float    stick;       ///< wall tangential damping 0..1 in FORCES (0 = free-slip, 1 = no-slip)
    float    tscale;      ///< turbulence wavelength in cells: e = tscale/n (default 4)
    float    bmin_x, bmin_y, bmin_z;   ///< tile world AABB min (emission in world coords)
    uint32_t pad[1];
} NsParams;

/** @brief Ambient (stratification) temperature at cell k: simple linear
 *         gradient, cost-free. Warmer aloft = stable stratification, so a
 *         rising hot plume's buoyancy (temp - tamb) decays with height and
 *         the cap stalls and rolls instead of streaming off the tile top. */
static inline float ns_tamb(const NsParams* p, uint32_t k) {
    return p->tamb_lo + (p->tamb_hi - p->tamb_lo) * (((float)k + 0.5f) / (float)p->n);
}

/** @brief Reset the tile to rest: zero density/velocity/faces/pressure, temp
 *         = ambient gradient (so the mask sees no phantom heat), empty box.
 *         Called on every trigger (the tile is per-effect). */
static inline void ns_reset(SmokeTile* restrict s, const NsParams* restrict p) {
    const uint32_t n = s->n;
    const size_t n3 = (size_t)n * n * n;
    memset(s->density, 0, n3 * sizeof(float));
    memset(s->u, 0, (size_t)(n + 1) * n * n * sizeof(float));
    memset(s->v, 0, (size_t)n * (n + 1) * n * sizeof(float));
    memset(s->w, 0, (size_t)n * n * (n + 1) * sizeof(float));
    memset(s->pa, 0, n3 * sizeof(float));
    memset(s->pb, 0, n3 * sizeof(float));
    memset(s->active, 0, n3);
    for (uint32_t k = 0; k < n; ++k) {
        const float t = ns_tamb(p, k);
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i)
                s->temp[smoke_idx(s, i, j, k)] = t;
    }
    s->box[0] = s->box[1] = s->box[2] = (int)n;
    s->box[3] = s->box[4] = s->box[5] = -1;
    s->maxv = 0.0f;
    s->rev = 0;
}

/** @brief Fill the per-step params from the effect + play state (shared by
 *         the CPU and GPU paths). origin/rate come from the caller. */
static inline void ns_make_params(NsParams* restrict p, const SmokeTile* restrict s,
                                   const FxSmoke* restrict fx,
                                   const float origin[3], float rate, float dt, float phase) {
    memset(p, 0, sizeof *p);
    p->n = s->n;
    p->dt = dt;
    p->cell = s->cell;
    p->inv_cell = s->cell > 1e-9f ? 1.0f / s->cell : 1.0f;
    p->iterations = fx->iterations ? fx->iterations : 30;
    p->omega = 1.0f;   /* plain Jacobi: weighted over-relaxation (omega > 1)
                        * amplifies the Neumann null space (sum of p drifts) and
                        * diverges — measured in wool-tests (omega=1.7 -> NaN).
                        * Parallel-safe: each iteration reads only the previous
                        * buffer; warm-started from the last step's pressure. */
    p->vorticity = fx->vorticity;
    p->buoyancy = fx->buoyancy;
    p->temperature = fx->temperature;
    p->dissipation = fx->dissipation;
    p->tamb_lo = 0.0f;
    p->tamb_hi = fx->strat; /* stratification gradient (default 0.8: warm aloft —
                             * the plume cap stalls); the STRAT/ATMOSPHERE slider */
    p->obstacles = fx->obstacles ? 1 : 0;
    p->mode = fx->mode;
    p->emit_on = rate > 0.0f ? 1 : 0;
    p->emit_ox = origin[0]; p->emit_oy = origin[1]; p->emit_oz = origin[2];
    p->emit_radius = 1.0f;   /* caller sets the world-space base radius */
    p->emit_rate = rate;
    p->emit_speed = fx->throw;   /* THROW slider (default 8) */
    p->emit_phase = phase;
    p->perturb = fx->perturb;
    p->perturb_seed = fx->perturb_seed;
    p->turb_seed = s->seed;
    p->turb = fx->turb;
    p->erode = fx->erode;
    p->wind_x = fx->wind[0]; p->wind_y = fx->wind[1]; p->wind_z = fx->wind[2];
    p->drag = fx->drag;
    p->cool = fx->cool;
    p->stick = fx->stick;
    p->tscale = fx->tscale > 0.0f ? fx->tscale : 4.0f;
    p->bmin_x = s->bmin[0]; p->bmin_y = s->bmin[1]; p->bmin_z = s->bmin[2];
}

/* --- solid mask ------------------------------------------------------------- */

/** @brief Build the solid cell mask + per-face flags from the world SDF.
 *         COST: one pass, n^3 SDF samples (at n=64: 262k samples, <1 ms).
 *         A cell is solid iff the world SDF at its centre is negative
 *         (the SDF iso-zero lies on the face between solid/empty voxels).
 *         Rebuilt when the scene (terrain/prop) changes — tracked by
 *         solids_rev vs the scene revision. Tile boundary faces are solid
 *         (closed) EXCEPT the z=n top, which stays open (outflow). */
static inline void ns_build_solids(SmokeTile* restrict s, const WField* restrict f) {
    const uint32_t n = s->n;
    const size_t n3 = (size_t)n * n * n;
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const float wx = s->bmin[0] + ((float)i + 0.5f) * s->cell;
                const float wy = s->bmin[1] + ((float)j + 0.5f) * s->cell;
                const float wz = s->bmin[2] + ((float)k + 0.5f) * s->cell;
                const float sd = f ? wf_get_sdf(f, (int32_t)floorf(wx), (int32_t)floorf(wy),
                                                (int32_t)floorf(wz)) : WF_SDF_FAR;
                s->solid[smoke_idx(s, i, j, k)] = sd < 0.0f ? 1 : 0;
            }
    /* per-face flags: a MAC face is solid iff it crosses a solid cell.
     * Tile sides/bottom closed; tile top (z=n) OPEN (outflow). */
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i <= n; ++i) {
                uint8_t f_s = 1;
                if (i > 0 && i < n)
                    f_s = s->solid[smoke_idx(s, i - 1, j, k)] | s->solid[smoke_idx(s, i, j, k)];
                s->fsx[ns_uf(s, i, j, k)] = f_s;
            }
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j <= n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                uint8_t f_s = 1;
                if (j > 0 && j < n)
                    f_s = s->solid[smoke_idx(s, i, j - 1, k)] | s->solid[smoke_idx(s, i, j, k)];
                s->fsy[ns_vf(s, i, j, k)] = f_s;
            }
    for (uint32_t k = 0; k <= n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                uint8_t f_s;
                if (k == n) f_s = 0;                     /* open top: outflow */
                else if (k == 0) f_s = 1;                /* closed bottom */
                else f_s = s->solid[smoke_idx(s, i, j, k - 1)] | s->solid[smoke_idx(s, i, j, k)];
                s->fsz[ns_wf(s, i, j, k)] = f_s;
            }
    s->has_solids = 1;
    (void)n3;
}

/** @brief No-through / free-slip boundary step: zero every velocity face
 *         that crosses a solid (fsx/fsy/fsz). On a MAC grid the face velocity
 *         IS the wall-normal component, so this kills exactly the normal
 *         component and leaves tangential velocity (on the other faces)
 *         untouched — free-slip, pinned bitwise by wool-tests. */
static inline void ns_boundary(SmokeTile* restrict s) {
    const uint32_t n = s->n;
    const size_t nu = (size_t)(n + 1) * n * n, nv = (size_t)n * (n + 1) * n, nw = (size_t)n * n * (n + 1);
    for (size_t i = 0; i < nu; ++i) if (s->fsx[i]) s->u[i] = 0.0f;
    for (size_t i = 0; i < nv; ++i) if (s->fsy[i]) s->v[i] = 0.0f;
    for (size_t i = 0; i < nw; ++i) if (s->fsz[i]) s->w[i] = 0.0f;
}

/* --- backtrace fold (closed boundaries) ---------------------------------------
 * The CFL clamp (|u| <= 0.45*cell/dt) bounds the backtrace displacement to
 * 0.45 cells, so g stays in [-(0.45), n-1+0.45] and ONE reflection suffices —
 * this simple form is mirrored 1:1 in shaders/ns.comp (GLSL), giving bitwise
 * parity. */
static inline float ns_fold(float g, float n1) {
    if (g < 0.0f) g = -g;
    if (g > n1) g = 2.0f * n1 - g;
    return g;
}

/* --- trilinear sampler (FIXED op order — mirrored 1:1 in shaders/ns.comp) ------
 * g is a cell-centered grid of n^3 scalars with element stride `stride`
 * (stride 3, offset c for the interleaved vec3 scratch). */
static inline float ns_tri(const float* restrict g, uint32_t n, size_t stride, size_t off,
                           float fx, float fy, float fz) {
    const float n1 = (float)(n - 1);
    fx = fminf(fmaxf(fx, 0.0f), n1);
    fy = fminf(fmaxf(fy, 0.0f), n1);
    fz = fminf(fmaxf(fz, 0.0f), n1);
    const int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
    const int x1 = x0 + 1 < (int)n ? x0 + 1 : x0;
    const int y1 = y0 + 1 < (int)n ? y0 + 1 : y0;
    const int z1 = z0 + 1 < (int)n ? z0 + 1 : z0;
    const float ax = fx - (float)x0, ay = fy - (float)y0, az = fz - (float)z0;
    const size_t nn = n;
    #define G(X, Y, Z) (g[(((size_t)(Z) * nn + (Y)) * nn + (X)) * stride + off])
    const float c00 = G(x0, y0, z0) + (G(x1, y0, z0) - G(x0, y0, z0)) * ax;
    const float c10 = G(x0, y1, z0) + (G(x1, y1, z0) - G(x0, y1, z0)) * ax;
    const float c01 = G(x0, y0, z1) + (G(x1, y0, z1) - G(x0, y0, z1)) * ax;
    const float c11 = G(x0, y1, z1) + (G(x1, y1, z1) - G(x0, y1, z1)) * ax;
    const float c0 = c00 + (c10 - c00) * ay;
    const float c1 = c01 + (c11 - c01) * ay;
    return c0 + (c1 - c0) * az;
    #undef G
}

/** @brief Band-limited seeded perturbation from the noise volume: the volume
 *         is sampled at a seed-derived fractional offset (fract wrap — the
 *         same 3-feature base frequency = the coarse RT-seeding band). No new
 *         asset; the identical sample runs in the GPU emit pass (R8_UINT
 *         texture + manual trilinear, same op order). */
static inline float ns_perturb_sample(const NoiseVol* restrict nv, float lx, float ly, float lz,
                                      uint32_t seed) {
    const float ox = (float)(wf_hash3d(1, 2, 3, seed) >> 8) * (1.0f / 16777216.0f);
    const float oy = (float)(wf_hash3d(4, 5, 6, seed) >> 8) * (1.0f / 16777216.0f);
    const float oz = (float)(wf_hash3d(7, 8, 9, seed) >> 8) * (1.0f / 16777216.0f);
    lx = lx + ox; lx -= floorf(lx);
    ly = ly + oy; ly -= floorf(ly);
    lz = lz + oz; lz -= floorf(lz);
    return noisevol_sample(nv, lx, ly, lz);
}

/** @brief Turbulence sampler: same noise volume, DIFFERENT seed-derived offset
 *         than ns_perturb_sample (hash constants 11..19 vs 1..9), so the
 *         per-step stir is decorrelated from the injection perturbation.
 *         Mirrored 1:1 in shaders/ns.comp (turb_noise). */
static inline float ns_turb_sample(const NoiseVol* restrict nv, float lx, float ly, float lz,
                                   uint32_t seed) {
    const float ox = (float)(wf_hash3d(11, 12, 13, seed) >> 8) * (1.0f / 16777216.0f);
    const float oy = (float)(wf_hash3d(14, 15, 16, seed) >> 8) * (1.0f / 16777216.0f);
    const float oz = (float)(wf_hash3d(17, 18, 19, seed) >> 8) * (1.0f / 16777216.0f);
    lx = lx + ox; lx -= floorf(lx);
    ly = ly + oy; ly -= floorf(ly);
    lz = lz + oz; lz -= floorf(lz);
    return noisevol_sample(nv, lx, ly, lz);
}

/** @brief Emission step (CPU mirror of the GPU EMIT passes): inject density
 *         + temperature in a sphere at the origin with an outward (mode-biased)
 *         velocity scattered to the MAC faces, plus seeded perturbation.
 *         Modes: burst = single injection; plume = sustained narrower
 *         column biased +z; mushroom = hot compact burst (cap, phase < 0.25)
 *         + short sustained stem (tail) — the emission curve drives the rate,
 *         emit_phase the mode phase. */
static inline void ns_inject(SmokeTile* restrict s, const NsParams* restrict p,
                            const NoiseVol* restrict nv) {
    if (!p->emit_on || p->emit_rate <= 0.0f) return;
    const uint32_t n = s->n;
    const float h = p->cell;
    float radius = p->emit_radius, speed = p->emit_speed;
    float zbias = 0.0f;
    if (p->mode == WOOL_SMOKE_PLUME) { radius *= 0.55f; speed *= 0.8f; zbias = 0.8f; }
    else if (p->mode == WOOL_SMOKE_MUSHROOM) {
        if (p->emit_phase < 0.25f) { radius *= 0.8f; speed *= 1.6f; }   /* hot compact cap */
        else { radius *= 0.35f; speed *= 0.9f; zbias = 1.0f; }           /* sustained stem */
    }
    /* cell bbox of the emission sphere */
    const float lo[3] = { p->emit_ox - radius, p->emit_oy - radius,
                          p->emit_oz - radius };
    const float hi[3] = { p->emit_ox + radius, p->emit_oy + radius,
                          p->emit_oz + radius };
    int x0 = (int)floorf((lo[0] - s->bmin[0]) / h), x1 = (int)ceilf((hi[0] - s->bmin[0]) / h);
    int y0 = (int)floorf((lo[1] - s->bmin[1]) / h), y1 = (int)ceilf((hi[1] - s->bmin[1]) / h);
    int z0 = (int)floorf((lo[2] - s->bmin[2]) / h), z1 = (int)ceilf((hi[2] - s->bmin[2]) / h);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (z0 < 0) z0 = 0;
    if (x1 > (int)n - 1) x1 = (int)n - 1;
    if (y1 > (int)n - 1) y1 = (int)n - 1;
    if (z1 > (int)n - 1) z1 = (int)n - 1;
    const float dt = p->dt;
    for (int k = z0; k <= z1; ++k)
        for (int j = y0; j <= y1; ++j)
            for (int i = x0; i <= x1; ++i) {
                const float wx = s->bmin[0] + ((float)i + 0.5f) * h;
                const float wy = s->bmin[1] + ((float)j + 0.5f) * h;
                const float wz = s->bmin[2] + ((float)k + 0.5f) * h;
                const float dx = wx - p->emit_ox;
                const float dy = wy - p->emit_oy;
                const float dz = wz - p->emit_oz;
                const float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d > radius) continue;
                const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (s->solid[c]) continue;               /* never inject into solids */
                const float fall = 1.0f - d / (radius > 1e-6f ? radius : 1e-6f);
                float pn = 0.0f;
                if (nv && p->perturb > 0.0f) {
                    const float lx = ((float)i + 0.5f) / (float)n;
                    const float ly = ((float)j + 0.5f) / (float)n;
                    const float lz = ((float)k + 0.5f) / (float)n;
                    pn = (2.0f * ns_perturb_sample(nv, lx, ly, lz, p->perturb_seed) - 1.0f) * p->perturb;
                }
                const float amt = p->emit_rate * fall * dt * 8.0f;
                s->density[c] += amt * (1.0f + pn);
                s->temp[c]    += amt * (1.0f + pn);          /* hot = 1 relative to ambient */
                /* outward (mode-biased) velocity, scattered to the 6 faces;
                 * falloff-scaled like the density so the injected velocity is
                 * smooth at the sphere edge (a sharp velocity jump is a huge
                 * divergence source the pressure solve must remove) */
                const float inv = d > 1e-6f ? 1.0f / d : 0.0f;
                const float vs = speed * fall;
                const float vx = dx * inv * vs;
                const float vy = dy * inv * vs;
                const float vz = dz * inv * vs + zbias * vs;
                const uint32_t iu = (uint32_t)i, ju = (uint32_t)j, ku = (uint32_t)k;
                s->u[ns_uf(s, iu, ju, ku)]         += 0.5f * vx;
                s->u[ns_uf(s, iu + 1, ju, ku)]     += 0.5f * vx;
                s->v[ns_vf(s, iu, ju, ku)]          += 0.5f * vy;
                s->v[ns_vf(s, iu, ju + 1, ku)]      += 0.5f * vy;
                s->w[ns_wf(s, iu, ju, ku)]          += 0.5f * vz;
                s->w[ns_wf(s, iu, ju, ku + 1)]      += 0.5f * vz;
                s->active[c] = 1;
            }
    ++s->rev;
}

/* --- mask pass: active mask + AABB + max|v| (perf pass) ---------------------- */
#define NS_DENS_EPS 1e-6f
#define NS_TEMP_EPS 1e-6f
#define NS_VEL_EPS  1e-6f

/** @brief Recompute the active mask from the current field and the AABB in
 *         s->box, plus max face |v| in s->maxv. A cell is active when it holds
 *         density/temperature or touches a nonzero velocity face; solids are
 *         never active. Pure function of the field (the GPU mask pass uses
 *         order-independent atomic min/max for the box, so CPU and GPU agree
 *         bit-for-bit). */
static inline void ns_mask(SmokeTile* restrict s, const NsParams* restrict p) {
    const uint32_t n = s->n;
    int ax0 = (int)n, ay0 = (int)n, az0 = (int)n, ax1 = -1, ay1 = -1, az1 = -1;
    float maxv = 0.0f;
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t c = smoke_idx(s, i, j, k);
                float vmax = 0.0f;
                const float uu = fabsf(s->u[ns_uf(s, i, j, k)]);
                const float uu1 = fabsf(s->u[ns_uf(s, i + 1, j, k)]);
                const float vv = fabsf(s->v[ns_vf(s, i, j, k)]);
                const float vv1 = fabsf(s->v[ns_vf(s, i, j + 1, k)]);
                const float ww = fabsf(s->w[ns_wf(s, i, j, k)]);
                const float ww1 = fabsf(s->w[ns_wf(s, i, j, k + 1)]);
                if (uu > vmax) vmax = uu;
                if (uu1 > vmax) vmax = uu1;
                if (vv > vmax) vmax = vv;
                if (vv1 > vmax) vmax = vv1;
                if (ww > vmax) vmax = ww;
                if (ww1 > vmax) vmax = ww1;
                if (vmax > maxv) maxv = vmax;
                const float tamb = ns_tamb(p, k);
                const bool act = !s->solid[c] &&
                    (fabsf(s->density[c]) > NS_DENS_EPS ||
                     fabsf(s->temp[c] - tamb) > NS_TEMP_EPS ||
                     vmax > NS_VEL_EPS);
                s->active[c] = act ? 1 : 0;
                if (act) {
                    if ((int)i < ax0) ax0 = (int)i; if ((int)i > ax1) ax1 = (int)i;
                    if ((int)j < ay0) ay0 = (int)j; if ((int)j > ay1) ay1 = (int)j;
                    if ((int)k < az0) az0 = (int)k; if ((int)k > az1) az1 = (int)k;
                }
            }
    s->box[0] = ax0; s->box[1] = ay0; s->box[2] = az0;
    s->box[3] = ax1; s->box[4] = ay1; s->box[5] = az1;
    s->maxv = maxv;
}

/** @brief Post-projection divergence residual: max |div| in world units/s.
 *         OPT: only the active box +/- 1 is scanned — a face is nonzero only
 *         between two active cells (the scatter pass zeroes all others every
 *         step), so divergence outside box+1 is exactly 0 and scanning the
 *         full grid is wasted work (n=64: 262k -> ~box cells). The acceptance
 *         metric (< 1e-3 at the default iteration count) is measured from this
 *         and is unchanged in value. */
static inline float ns_max_divergence(const SmokeTile* restrict s) {
    const uint32_t n = s->n;
    const float inv = s->cell > 1e-9f ? 1.0f / s->cell : 1.0f;
    int x0 = s->box[0] - 1, y0 = s->box[1] - 1, z0 = s->box[2] - 1;
    int x1 = s->box[3] + 1, y1 = s->box[4] + 1, z1 = s->box[5] + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (z0 < 0) z0 = 0;
    if (x1 > (int)n - 1) x1 = (int)n - 1;
    if (y1 > (int)n - 1) y1 = (int)n - 1;
    if (z1 > (int)n - 1) z1 = (int)n - 1;
    float m = 0.0f;
    for (int k = z0; k <= z1; ++k)
        for (int j = y0; j <= y1; ++j)
            for (int i = x0; i <= x1; ++i) {
                const float d = (s->u[ns_uf(s, (uint32_t)i + 1, (uint32_t)j, (uint32_t)k)] - s->u[ns_uf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)])
                              + (s->v[ns_vf(s, (uint32_t)i, (uint32_t)j + 1, (uint32_t)k)] - s->v[ns_vf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)])
                              + (s->w[ns_wf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k + 1)] - s->w[ns_wf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)]);
                const float a = fabsf(d) * inv;
                if (a > m) m = a;
            }
    return m;
}

[[maybe_unused]] static inline double ns_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

/** @brief One full NS step (CPU): emission + forces + advection + projection
 *         + commit, all in the fixed deterministic order mirrored by
 *         shaders/ns.comp on the GPU. dt is the FIXED step (1/30 s) — the
 *         caller owns the 30 Hz accumulator. Under WOOL_PERF the phase times
 *         land in s->t_* and as [perf] lines (smoke_forces / smoke_advect /
 *         smoke_project / smoke_step). */
static inline void ns_step(SmokeTile* restrict s, const NsParams* restrict p,
                           const NoiseVol* restrict nv) {
    const double t0 = ns_now_ms();
    const uint32_t n = s->n;
    const float dt = p->dt;
    const float inv_cell = p->inv_cell;
    const float h = p->cell;
    if (p->emit_on) ns_inject(s, p, nv);
    ns_mask(s, p);
    /* dilated box: advection can move a cell's content by at most maxv*dt, so
     * cells outside box+dil sample only zeros — they are written as exact 0 */
    const int dil = (int)ceilf(s->maxv * dt * inv_cell) + 1;
    int dx0 = s->box[0] - dil, dy0 = s->box[1] - dil, dz0 = s->box[2] - dil;
    int dx1 = s->box[3] + dil, dy1 = s->box[4] + dil, dz1 = s->box[5] + dil;
    if (dx0 < 0) dx0 = 0; if (dy0 < 0) dy0 = 0; if (dz0 < 0) dz0 = 0;
    if (dx1 > (int)n - 1) dx1 = (int)n - 1;
    if (dy1 > (int)n - 1) dy1 = (int)n - 1;
    if (dz1 > (int)n - 1) dz1 = (int)n - 1;
    const bool empty = s->box[3] < s->box[0];
    const double tf0 = ns_now_ms();

    /* --- pass 1: gather cell-centered velocity + vorticity magnitude --------
     * uc[c] = 0.5*(faces), frc[c] = omega (cell units), div[c] = |omega|
     * OPT: the loop covers the dilated box EXTENDED BY ONE RING ([dx0-1..dx1+1]
     * clamped — pass 2 reads div at i+-1 and the scatter pass reads uc2 at
     * dx1+1, so the ring must be written as exact 0); inside [dx0..dx1] the
     * real values are gathered. When empty, the dilated box is the full grid,
     * so the all-zero reset behaviour is preserved. */
    const int ex0 = dx0 > 0 ? dx0 - 1 : 0, ey0 = dy0 > 0 ? dy0 - 1 : 0, ez0 = dz0 > 0 ? dz0 - 1 : 0;
    const int ex1 = dx1 + 1 < (int)n ? dx1 + 1 : (int)n - 1;
    const int ey1 = dy1 + 1 < (int)n ? dy1 + 1 : (int)n - 1;
    const int ez1 = dz1 + 1 < (int)n ? dz1 + 1 : (int)n - 1;
    for (int k = ez0; k <= ez1; ++k)
        for (int j = ey0; j <= ey1; ++j)
            for (int i = ex0; i <= ex1; ++i) {
                const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (empty || i < dx0 || i > dx1 || j < dy0 || j > dy1 || k < dz0 || k > dz1 || !s->active[c]) {
                    s->uc[c * 3 + 0] = 0.0f; s->uc[c * 3 + 1] = 0.0f; s->uc[c * 3 + 2] = 0.0f;
                    s->frc[c * 3 + 0] = 0.0f; s->frc[c * 3 + 1] = 0.0f; s->frc[c * 3 + 2] = 0.0f;
                    s->div[c] = 0.0f;
                    continue;
                }
                const float ucx = 0.5f * (s->u[ns_uf(s, i, j, k)] + s->u[ns_uf(s, i + 1, j, k)]);
                const float ucy = 0.5f * (s->v[ns_vf(s, i, j, k)] + s->v[ns_vf(s, i, j + 1, k)]);
                const float ucz = 0.5f * (s->w[ns_wf(s, i, j, k)] + s->w[ns_wf(s, i, j, k + 1)]);
                s->uc[c * 3 + 0] = ucx; s->uc[c * 3 + 1] = ucy; s->uc[c * 3 + 2] = ucz;
                /* curl from the faces directly (cell units): w_y - v_z etc.
                 * Neighbour face indices are clamped to each array's dim
                 * (u: x in [0,n], y/z in [0,n-1]; v: y in [0,n]; w: z in [0,n]) */
                const uint32_t jc = j + 1 < (int)n ? (uint32_t)j + 1 : n - 1;
                const uint32_t kc = k + 1 < (int)n ? (uint32_t)k + 1 : n - 1;
                const uint32_t ic = i + 1 < (int)n ? (uint32_t)i + 1 : n - 1;
                const float wx = (s->w[ns_wf(s, i, jc, k)] - s->w[ns_wf(s, i, j, k)])
                               - (s->v[ns_vf(s, i, j, kc)] - s->v[ns_vf(s, i, j, k)]);
                const float wy = (s->u[ns_uf(s, i, j, kc)] - s->u[ns_uf(s, i, j, k)])
                               - (s->w[ns_wf(s, ic, j, k)] - s->w[ns_wf(s, i, j, k)]);
                const float wz = (s->v[ns_vf(s, ic, j, k)] - s->v[ns_vf(s, i, j, k)])
                               - (s->u[ns_uf(s, i, jc, k)] - s->u[ns_uf(s, i, j, k)]);
                s->frc[c * 3 + 0] = wx; s->frc[c * 3 + 1] = wy; s->frc[c * 3 + 2] = wz;
                s->div[c] = sqrtf(wx * wx + wy * wy + wz * wz);
            }
    /* --- pass 2: forces — buoyancy + vorticity confinement -> uc += F*dt ----
     * (loop restricted to the dilated box like pass 1) */
    for (int k = dz0; k <= dz1; ++k)
        for (int j = dy0; j <= dy1; ++j)
            for (int i = dx0; i <= dx1; ++i) {
                const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (empty || !s->active[c]) continue;
                /* buoyancy from temperature: hot rises, cool sinks */
                float fz = p->buoyancy * p->temperature * (s->temp[c] - ns_tamb(p, k));
                /* vorticity confinement: F = eps * h * (N x omega), N = grad|w|/|grad|w||
                 * (restores the small swirls the solver diffuses away) */
                const int im = i > 0 ? i - 1 : 0, ip = i + 1 < (int)n ? i + 1 : (int)n - 1;
                const int jm = j > 0 ? j - 1 : 0, jp = j + 1 < (int)n ? j + 1 : (int)n - 1;
                const int km = k > 0 ? k - 1 : 0, kp = k + 1 < (int)n ? k + 1 : (int)n - 1;
                const float gx = (s->div[smoke_idx(s, (uint32_t)ip, j, k)]
                                - s->div[smoke_idx(s, (uint32_t)im, j, k)]) * 0.5f;
                const float gy = (s->div[smoke_idx(s, i, (uint32_t)jp, k)]
                                - s->div[smoke_idx(s, i, (uint32_t)jm, k)]) * 0.5f;
                const float gz = (s->div[smoke_idx(s, i, j, (uint32_t)kp)]
                                - s->div[smoke_idx(s, i, j, (uint32_t)km)]) * 0.5f;
                const float gl = sqrtf(gx * gx + gy * gy + gz * gz);
                if (p->vorticity > 0.0f && gl > 1e-9f) {
                    const float nx = gx / gl, ny = gy / gl, nz = gz / gl;
                    const float wx = s->frc[c * 3 + 0] * inv_cell;
                    const float wy = s->frc[c * 3 + 1] * inv_cell;
                    const float wz = s->frc[c * 3 + 2] * inv_cell;
                    const float cx = ny * wz - nz * wy;
                    const float cy = nz * wx - nx * wz;
                    const float cz = nx * wy - ny * wx;
                    const float amp = p->vorticity * h;
                    s->uc[c * 3 + 0] += amp * cx * dt;
                    s->uc[c * 3 + 1] += amp * cy * dt;
                    s->uc[c * 3 + 2] += (amp * cz + fz) * dt;
                } else {
                    s->uc[c * 3 + 2] += fz * dt;
                }
                /* turbulence: divergence-free 2D stir of the noise volume,
                 * F ~ (dN/dy, -dN/dx, 0.3*(dN/dx - dN/dy)) * turb * 6 * inv_cell —
                 * injects small-scale swirl EVERY step (the injection-time
                 * perturb alone leaves the late phase smooth/symmetric).
                 * COST: 4 trilinear noise taps per active cell per step.
                 * Mirrored 1:1 in shaders/ns.comp FORCES_B. */
                if (nv && p->turb > 0.0f) {
                    /* COARSE band: gradient over 2*tscale cells (e = tscale*inv_n,
                     * default tscale=4 -> the original 4*inv_n) — 1-cell noise is
                     * killed by numerical diffusion within a step, so the stir
                     * must live at several-cell scale to survive the projection
                     * and read visually. The TURB SCALE slider sets tscale. */
                    const float inv_n = 1.0f / (float)n;
                    const float lx = ((float)i + 0.5f) * inv_n;
                    const float ly = ((float)j + 0.5f) * inv_n;
                    const float lz = ((float)k + 0.5f) * inv_n;
                    const float e = p->tscale * inv_n;
                    const float gx = ns_turb_sample(nv, lx + e, ly, lz, p->turb_seed)
                                   - ns_turb_sample(nv, lx - e, ly, lz, p->turb_seed);
                    const float gy = ns_turb_sample(nv, lx, ly + e, lz, p->turb_seed)
                                   - ns_turb_sample(nv, lx, ly - e, lz, p->turb_seed);
                    const float ca = 30.0f * inv_cell * p->turb;
                    s->uc[c * 3 + 0] += gy * 0.7f * ca * dt;
                    s->uc[c * 3 + 1] += -gx * 0.7f * ca * dt;
                    s->uc[c * 3 + 2] += (gx * 0.3f - gy * 0.3f) * ca * dt;
                }
                /* wall STICKINESS: blend free-slip (stick=0, the default — the
                 * organic-smoke choice, tangential velocity survives at walls)
                 * toward no-slip (stick=1). A fluid cell with a solid neighbour
                 * in x loses its tangential (y,z) velocity, etc. Solid cells are
                 * never active (ns_mask), so this runs on fluid cells only.
                 * stick=0 -> factor exactly 1.0f (bitwise unchanged). Mirrored
                 * 1:1 in shaders/ns.comp FORCES_B. */
                if (p->stick > 0.0f) {
                    const float kt = 1.0f - p->stick;
                    if ((i > 0 && s->solid[smoke_idx(s, i - 1, j, k)]) ||
                        (i + 1 < (int)n && s->solid[smoke_idx(s, (uint32_t)i + 1, (uint32_t)j, (uint32_t)k)])) {
                        s->uc[c * 3 + 1] *= kt; s->uc[c * 3 + 2] *= kt;
                    }
                    if ((j > 0 && s->solid[smoke_idx(s, i, j - 1, k)]) ||
                        (j + 1 < (int)n && s->solid[smoke_idx(s, (uint32_t)i, (uint32_t)j + 1, (uint32_t)k)])) {
                        s->uc[c * 3 + 0] *= kt; s->uc[c * 3 + 2] *= kt;
                    }
                    if ((k > 0 && s->solid[smoke_idx(s, i, j, k - 1)]) ||
                        (k + 1 < (int)n && s->solid[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k + 1)])) {
                        s->uc[c * 3 + 0] *= kt; s->uc[c * 3 + 1] *= kt;
                    }
                }
                /* DRAG: linear velocity damping uc *= 1/(1+drag*dt) — sets the
                 * plume's throw height (how far it coasts before buoyancy/stall
                 * dominates). drag=0 -> factor exactly 1.0f (bitwise unchanged).
                 * Mirrored 1:1 in shaders/ns.comp FORCES_B. */
                if (p->drag > 0.0f) {
                    const float dr = 1.0f / (1.0f + p->drag * dt);
                    s->uc[c * 3 + 0] *= dr;
                    s->uc[c * 3 + 1] *= dr;
                    s->uc[c * 3 + 2] *= dr;
                }
                /* CFL clamp: |u| <= 0.45*cell/dt keeps the backtrace
                 * displacement <= 0.45 cells/step (stability + the fold in
                 * the advect passes is then a single reflection — mirrored
                 * 1:1 in shaders/ns.comp) */
                const float vcap = 0.45f * h / dt;
                s->uc[c * 3 + 0] = fminf(fmaxf(s->uc[c * 3 + 0], -vcap), vcap);
                s->uc[c * 3 + 1] = fminf(fmaxf(s->uc[c * 3 + 1], -vcap), vcap);
                s->uc[c * 3 + 2] = fminf(fmaxf(s->uc[c * 3 + 2], -vcap), vcap);
            }
    const double tf1 = ns_now_ms();

    /* --- pass 3: advect velocity (semi-Lagrangian on the cell grid) ---------
     * Backtrace coordinates are MIRROR-FOLDED at the closed boundaries (x, y,
     * and the bottom z) — a triangle wave, zero net flux, no border pile-up
     * (clamping would duplicate border mass — the v1 bug). Velocity never
     * flows out the top for the backtrace (clamped there = no inflow). */
    const float n1f = (float)(n - 1);
    /* same one-ring-extended box as pass 1: the scatter pass reads uc2 at
     * dx1+1/dy1+1/dz1+1, which must be exact 0 outside the dilated box */
    for (int k = ez0; k <= ez1; ++k)
        for (int j = ey0; j <= ey1; ++j)
            for (int i = ex0; i <= ex1; ++i) {
                const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (empty || i < dx0 || i > dx1 || j < dy0 || j > dy1 || k < dz0 || k > dz1) {
                    s->uc2[c * 3 + 0] = 0.0f; s->uc2[c * 3 + 1] = 0.0f; s->uc2[c * 3 + 2] = 0.0f;
                    continue;
                }
                /* ambient wind rides the backtrace (zero extra cost): the
                 * cloud drifts/shears with it instead of sitting symmetric */
                const float bx = ns_fold((float)i - (s->uc[c * 3 + 0] + p->wind_x) * dt * inv_cell, n1f);
                const float by = ns_fold((float)j - (s->uc[c * 3 + 1] + p->wind_y) * dt * inv_cell, n1f);
                float bz = (float)k - (s->uc[c * 3 + 2] + p->wind_z) * dt * inv_cell;
                if (bz > n1f) bz = n1f;                 /* no inflow through the open top */
                else bz = ns_fold(bz, n1f);       /* reflect at the closed bottom */
                s->uc2[c * 3 + 0] = ns_tri(s->uc, n, 3, 0, bx, by, bz);
                s->uc2[c * 3 + 1] = ns_tri(s->uc, n, 3, 1, bx, by, bz);
                s->uc2[c * 3 + 2] = ns_tri(s->uc, n, 3, 2, bx, by, bz);
            }
    /* --- pass 4: scatter back to the MAC faces + no-through ------------------
     * A face plays only if BOTH adjacent cells are active (the active-set
     * boundary acts as a zero-normal wall — the region outside is exactly
     * zero, so divergence there is exactly zero). Solid faces are zeroed:
     * the face velocity IS the normal component, so this is free-slip. */
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i <= n; ++i) {
                const bool play = !empty && i > 0 && i < n &&
                    s->active[smoke_idx(s, i - 1, j, k)] && s->active[smoke_idx(s, i, j, k)] &&
                    (int)i >= dx0 && (int)i <= dx1 + 1 && (int)j >= dy0 && (int)j <= dy1 &&
                    (int)k >= dz0 && (int)k <= dz1;
                float val = 0.0f;
                if (play) {
                    const uint32_t cm = smoke_idx(s, i - 1, j, k), cp = smoke_idx(s, i, j, k);
                    val = 0.5f * (s->uc2[cm * 3 + 0] + s->uc2[cp * 3 + 0]);
                }
                if (s->fsx[ns_uf(s, i, j, k)]) val = 0.0f;
                s->u[ns_uf(s, i, j, k)] = val;
            }
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j <= n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const bool play = !empty && j > 0 && j < n &&
                    s->active[smoke_idx(s, i, j - 1, k)] && s->active[smoke_idx(s, i, j, k)] &&
                    (int)i >= dx0 && (int)i <= dx1 && (int)j >= dy0 && (int)j <= dy1 + 1 &&
                    (int)k >= dz0 && (int)k <= dz1;
                float val = 0.0f;
                if (play) {
                    const uint32_t cm = smoke_idx(s, i, j - 1, k), cp = smoke_idx(s, i, j, k);
                    val = 0.5f * (s->uc2[cm * 3 + 1] + s->uc2[cp * 3 + 1]);
                }
                if (s->fsy[ns_vf(s, i, j, k)]) val = 0.0f;
                s->v[ns_vf(s, i, j, k)] = val;
            }
    for (uint32_t k = 0; k <= n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const bool inside = k < n;
                const bool play = !empty && k > 0 &&
                    s->active[smoke_idx(s, i, j, k - 1)] &&
                    (inside ? s->active[smoke_idx(s, i, j, k)] : true) &&
                    (int)i >= dx0 && (int)i <= dx1 && (int)j >= dy0 && (int)j <= dy1 &&
                    (int)k >= dz0 && (int)k <= dz1 + 1;
                float val = 0.0f;
                if (play) {
                    if (inside) {
                        const uint32_t cm = smoke_idx(s, i, j, k - 1), cp = smoke_idx(s, i, j, k);
                        val = 0.5f * (s->uc2[cm * 3 + 2] + s->uc2[cp * 3 + 2]);
                    } else {
                        val = s->uc2[smoke_idx(s, i, j, n - 1) * 3 + 2];   /* open top */
                    }
                }
                if (s->fsz[ns_wf(s, i, j, k)]) val = 0.0f;
                s->w[ns_wf(s, i, j, k)] = val;
            }
    /* --- pass 5: advect density + temperature ------------------------------ */
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t c = smoke_idx(s, i, j, k);
                if (empty || (int)i < dx0 || (int)i > dx1 || (int)j < dy0 ||
                    (int)j > dy1 || (int)k < dz0 || (int)k > dz1) {
                    /* outside the active region: no smoke, ambient temperature */
                    s->sd[c] = 0.0f; s->st[c] = ns_tamb(p, k);
                    continue;
                }
                const float bx = ns_fold((float)i - (s->uc[c * 3 + 0] + p->wind_x) * dt * inv_cell, n1f);
                const float by = ns_fold((float)j - (s->uc[c * 3 + 1] + p->wind_y) * dt * inv_cell, n1f);
                const float bzraw = (float)k - (s->uc[c * 3 + 2] + p->wind_z) * dt * inv_cell;
                if (bzraw > n1f) {
                    /* backtrace left through the open top: OUTFLOW — density
                     * sample is 0 (mass leaves; the only sink besides
                     * dissipation); the inflow temperature is the ambient aloft */
                    s->sd[c] = 0.0f; s->st[c] = p->tamb_hi;
                } else {
                    const float bz = ns_fold(bzraw, n1f);   /* closed bottom: reflect */
                    s->sd[c] = ns_tri(s->density, n, 1, 0, bx, by, bz);
                    s->st[c] = ns_tri(s->temp, n, 1, 0, bx, by, bz);
                }
            }
    const double tf2 = ns_now_ms();

    /* --- pass 6: divergence --------------------------------------------------
     * OPT: only the active box +/- 1 is scanned — the Jacobi solve (pass 7)
     * reads div only there, and pass 1 already zeroes div over the whole grid
     * each step, so cells outside box+1 keep their exact 0. At n=64 with a
     * small cloud (box ~30^3) this cuts the pass from 262k to ~35k cells
     * (measured in [perf] smoke_step). */
    int jx0 = s->box[0] - 1, jy0 = s->box[1] - 1, jz0 = s->box[2] - 1;
    int jx1 = s->box[3] + 1, jy1 = s->box[4] + 1, jz1 = s->box[5] + 1;
    if (jx0 < 0) jx0 = 0; if (jy0 < 0) jy0 = 0; if (jz0 < 0) jz0 = 0;
    if (jx1 > (int)n - 1) jx1 = (int)n - 1;
    if (jy1 > (int)n - 1) jy1 = (int)n - 1;
    if (jz1 > (int)n - 1) jz1 = (int)n - 1;
    for (int k = empty ? 0 : jz0; k <= (empty ? -1 : jz1); ++k)
        for (int j = empty ? 0 : jy0; j <= (empty ? -1 : jy1); ++j)
            for (int i = empty ? 0 : jx0; i <= (empty ? -1 : jx1); ++i) {
                const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (!s->active[c]) { s->div[c] = 0.0f; continue; }
                s->div[c] = (s->u[ns_uf(s, (uint32_t)i + 1, (uint32_t)j, (uint32_t)k)] - s->u[ns_uf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)])
                           + (s->v[ns_vf(s, (uint32_t)i, (uint32_t)j + 1, (uint32_t)k)] - s->v[ns_vf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)])
                           + (s->w[ns_wf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k + 1)] - s->w[ns_wf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)]);
            }
    /* --- pass 7: Jacobi pressure solve (fixed iters, warm-started, ping-pong) --
     * p_new = (sum of 6 neighbor pressures - h*div) / 6, where a solid,
     * inactive or outside-grid neighbor contributes the cell's OWN previous
     * pressure (equal-pressure ghost — the Neumann BC that routes flow around
     * obstacles). Each iteration reads only pa, writes only pb: parallel-safe,
     * deterministic accumulation order per cell. */
    float* pa = s->pa;
    float* pb = s->pb;
    const uint32_t iters = p->iterations ? p->iterations : 30;
    /* Jacobi over the active box +/- 1 (jx0..jz1 computed in pass 6 above;
     * cells further out are never read by the gradient pass, so their pressure
     * value is irrelevant — the GPU path zeroes them, the CPU path leaves them;
     * the parity test compares only u/v/w/density/temp, so this is bitwise-safe) */
    for (uint32_t it = 0; it < iters; ++it) {
        for (int k = empty ? 0 : jz0; k <= (empty ? -1 : jz1); ++k)
            for (int j = empty ? 0 : jy0; j <= (empty ? -1 : jy1); ++j)
                for (int i = empty ? 0 : jx0; i <= (empty ? -1 : jx1); ++i) {
                    const uint32_t c = smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                    if (!s->active[c]) { pb[c] = 0.0f; continue; }
                    const int ni = (int)n;
                    const int im = i > 0 ? i - 1 : -1, ip = i + 1 < ni ? i + 1 : -1;
                    const int jm = j > 0 ? j - 1 : -1, jp = j + 1 < ni ? j + 1 : -1;
                    const int km = k > 0 ? k - 1 : -1, kp = k + 1 < ni ? k + 1 : -1;
                    float sum = 0.0f;
                    sum += (im >= 0 && s->active[smoke_idx(s, (uint32_t)im, j, k)]) ? pa[smoke_idx(s, (uint32_t)im, j, k)] : pa[c];
                    sum += (ip >= 0 && s->active[smoke_idx(s, (uint32_t)ip, j, k)]) ? pa[smoke_idx(s, (uint32_t)ip, j, k)] : pa[c];
                    sum += (jm >= 0 && s->active[smoke_idx(s, i, (uint32_t)jm, k)]) ? pa[smoke_idx(s, i, (uint32_t)jm, k)] : pa[c];
                    sum += (jp >= 0 && s->active[smoke_idx(s, i, (uint32_t)jp, k)]) ? pa[smoke_idx(s, i, (uint32_t)jp, k)] : pa[c];
                    sum += (km >= 0 && s->active[smoke_idx(s, i, j, (uint32_t)km)]) ? pa[smoke_idx(s, i, j, (uint32_t)km)] : pa[c];
                    sum += (kp >= 0 && s->active[smoke_idx(s, i, j, (uint32_t)kp)]) ? pa[smoke_idx(s, i, j, (uint32_t)kp)] : pa[c];
                    /* weighted Jacobi relax: pb = pa + omega*((sum - h*div)/6 - pa);
                     * omega is 1.0 (plain Jacobi) — see ns_make_params */
                    pb[c] = pa[c] + p->omega * ((sum - h * s->div[c]) / 6.0f - pa[c]);
                }
        float* tmp = pa; pa = pb; pb = tmp;
    }
    /* pa now holds the latest pressure */
    /* --- pass 8: subtract the pressure gradient on fluid faces ----------------
     * OPT: only faces in the active box +/- 1 are visited. Faces outside that
     * range are written as exact 0 by the scatter pass (pass 4) every step and
     * never read again (play requires active cells, all inside the box), so
     * skipping them is exact — at n=64 with a small cloud this cuts ~800k face
     * visits to ~the box surface. */
    const int ux1 = jx1 + 1 > (int)n ? (int)n : jx1 + 1;
    const int vy1 = jy1 + 1 > (int)n ? (int)n : jy1 + 1;
    const int wz1 = jz1 + 1 > (int)n ? (int)n : jz1 + 1;
    for (int k = jz0; k <= jz1; ++k)
        for (int j = jy0; j <= jy1; ++j)
            for (int i = jx0; i <= ux1; ++i) {
                const uint32_t f = ns_uf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (s->fsx[f]) { s->u[f] = 0.0f; continue; }
                if (i == 0 || i == (int)n) { s->u[f] = 0.0f; continue; }   /* closed sides */
                const bool play = !empty && s->active[smoke_idx(s, (uint32_t)i - 1, (uint32_t)j, (uint32_t)k)] &&
                                  s->active[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)];
                if (!play) { s->u[f] = 0.0f; continue; }
                s->u[f] -= (pa[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)] - pa[smoke_idx(s, (uint32_t)i - 1, (uint32_t)j, (uint32_t)k)]) * inv_cell;
            }
    for (int k = jz0; k <= jz1; ++k)
        for (int j = jy0; j <= vy1; ++j)
            for (int i = jx0; i <= jx1; ++i) {
                const uint32_t f = ns_vf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (s->fsy[f]) { s->v[f] = 0.0f; continue; }
                if (j == 0 || j == (int)n) { s->v[f] = 0.0f; continue; }
                const bool play = !empty && s->active[smoke_idx(s, (uint32_t)i, (uint32_t)j - 1, (uint32_t)k)] &&
                                  s->active[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)];
                if (!play) { s->v[f] = 0.0f; continue; }
                s->v[f] -= (pa[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)] - pa[smoke_idx(s, (uint32_t)i, (uint32_t)j - 1, (uint32_t)k)]) * inv_cell;
            }
    for (int k = jz0; k <= wz1; ++k)
        for (int j = jy0; j <= jy1; ++j)
            for (int i = jx0; i <= jx1; ++i) {
                const uint32_t f = ns_wf(s, (uint32_t)i, (uint32_t)j, (uint32_t)k);
                if (s->fsz[f]) { s->w[f] = 0.0f; continue; }
                if (k == 0) { s->w[f] = 0.0f; continue; }
                if (k == (int)n) continue;   /* open top: Neumann ghost -> gradient term is 0,
                                             * the scattered outflow velocity survives */
                const bool play = !empty && s->active[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k - 1)] &&
                                  s->active[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)];
                if (!play) { s->w[f] = 0.0f; continue; }
                s->w[f] -= (pa[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k)] - pa[smoke_idx(s, (uint32_t)i, (uint32_t)j, (uint32_t)k - 1)]) * inv_cell;
            }
    const double tf3 = ns_now_ms();

    /* --- pass 9: commit — dissipate, relax temp to ambient, zero solids -----
     * OPT: the debug pre-commit mass sum is fused into this loop (it already
     * visits every cell) instead of a separate full-grid read pass. */
    const float keep = fmaxf(0.0f, 1.0f - p->dissipation * dt);
    double ms = 0.0;
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t j = 0; j < n; ++j)
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t c = smoke_idx(s, i, j, k);
                const float tamb = ns_tamb(p, k);
                ms += (double)s->sd[c];
                float d = s->sd[c] * keep;
                float t = tamb + (s->st[c] - tamb) * keep;
                /* COOLING: extra temperature relaxation toward ambient on top of
                 * the density dissipation — the hot core loses buoyancy sooner,
                 * so the mushroom cap stalls and rolls earlier. cool=0 -> factor
                 * exactly 1.0f (bitwise unchanged). Mirrored 1:1 in ns.comp COMMIT. */
                if (p->cool > 0.0f)
                    t = tamb + (t - tamb) / (1.0f + p->cool * dt);
                /* erosion: noise-shaped density removal proportional to d, so
                 * thin regions vanish first and the late cloud breaks into
                 * filaments instead of one smooth symmetric blob. COST: 1
                 * trilinear noise tap per cell with d>0 per step (the d>0
                 * gate keeps the inactive region tap-free). Mirrored 1:1 in
                 * shaders/ns.comp COMMIT. */
                if (nv && p->erode > 0.0f && d > 0.0f) {
                    /* COARSE band (l*0.25 -> ~4-cell features): 1-cell noise is
                     * averaged away by the raymarch, so filaments must be several
                     * cells wide to read */
                    const float inv_n = 0.25f / (float)n;
                    const float n0 = ns_turb_sample(nv, ((float)i + 0.5f) * inv_n,
                                                    ((float)j + 0.5f) * inv_n,
                                                    ((float)k + 0.5f) * inv_n, p->turb_seed);
                    /* removal only (fmaxf keeps it <= 0): noise-shaped so
                     * some regions erode much faster — thin areas vanish
                     * first, the late cloud breaks into filaments */
                    d -= p->erode * fmaxf(n0 - 0.5f, 0.0f) * 2.0f * d * dt * 8.0f;
                    if (d < 0.0f) d = 0.0f;
                }
                /* NO DENSITY IN SOLIDS (bitwise test). Cells that were inactive
                 * at mask time but received advected mass inside the dilated box
                 * keep it — they go active on the next mask pass; only cells
                 * outside the dilated box are exactly 0 (the advect pass wrote
                 * 0 there), which keeps the outside-region invariant exact. */
                if (s->solid[c]) { d = 0.0f; t = tamb; }
                s->density[c] = d;
                s->temp[c] = t;
            }
    s->dbg_presd = ms;
    /* no-through again after the gradient step: solid faces stay exactly 0 */
    ns_boundary(s);
    ++s->rev;
    const double tf4 = ns_now_ms();
    s->t_forces = tf1 - tf0;
    s->t_advect = tf2 - tf1;
    s->t_project = tf3 - tf2;
    s->t_commit = tf4 - tf3;
    s->t_step = tf4 - t0;
#if defined(WOOL_PERF)
    if (wool_log_fp)
        WOOL_PERF_LOG("[perf] smoke_step n=%u iters=%u: forces %.3f advect %.3f project %.3f commit %.3f total %.3f ms (div %.2e)",
                      n, iters, s->t_forces, s->t_advect, s->t_project, s->t_commit,
                      s->t_step, (double)ns_max_divergence(s));
#endif
}

/** @brief Total smoke mass (density sum) — the dissipation/flux test metric. */
static inline double smoke_mass(const SmokeTile* s) {
    const size_t n3 = (size_t)s->n * s->n * s->n;
    double m = 0.0;
    for (size_t i = 0; i < n3; ++i) m += (double)s->density[i];
    return m;
}

/* --- CPU effects-local raymarch (software/headless path) ---------------------
 * March the tile per pixel with a bounded step count; light is ANALYTIC per
 * sample (light colour x distance falloff + ambient — no shadow lookups);
 * soft depth fade against the opaque z-buffer (view depth). */

/**
 * @brief Raymarch the smoke tile into the frame (0xRRGGBBAA), composited OVER
 *        the already-rasterized opaque scene, clamped to vb.
 * @param zbuf  view-depth buffer of the opaque pass (larger = nearer), fw*fh.
 */
static inline void smoke_raymarch_sw(const SmokeTile* restrict s, const WoolCam* restrict cam,
                               const FxSmoke* restrict fx, uint32_t steps,
                               const WoolLight* restrict sun,
                               const WoolPointLight* restrict points, uint32_t npoints,
                               float ambient, float alpha,
                               Frame* restrict layer, const ltrb32u* restrict vb,
                               const float* restrict zbuf) {
    const uint32_t fw = layer->width, fh = layer->height;
    const int32_t cl = vb ? (int32_t)vb->l : 0, cr = vb ? (int32_t)vb->r : (int32_t)fw - 1;
    const int32_t ct = vb ? (int32_t)vb->t : 0, cb = vb ? (int32_t)vb->b : (int32_t)fh - 1;
    /* ortho ray direction = view forward = -w row normalised */
    const float wl = sqrtf(cam->wx * cam->wx + cam->wy * cam->wy + cam->wz * cam->wz);
    const float dx = -cam->wx / wl, dy = -cam->wy / wl, dz = -cam->wz / wl;
    const float tn = cam->t0 + cam->zr;
    const float sigma = 6.0f * fx->absorb;  /* extinction — ABSORPTION slider (1 = old 6.0) */
    const float fade = 2.0f;            /* soft depth fade range (world units) */
    /* SCATTERING: Henyey-Greenstein phase on the sun term, g = fx->scatter.
     * Normalised so phase(g=0) == 1 (isotropic — bitwise the old behaviour).
     * cos = dot(sunDir, -rayDir): +1 when looking toward the sun (g>0 then
     * brightens the sun-facing rim — the silver-lining look). Mirrored 1:1
     * in shaders/smoke.frag. */
    const float hg = fminf(fmaxf(fx->scatter, -0.95f), 0.95f);
    const float hgc = -(sun->dx * dx + sun->dy * dy + sun->dz * dz);   /* cos(theta) */
    const float hgp = (1.0f - hg * hg) /
        powf(fmaxf(1.0f + hg * hg - 2.0f * hg * hgc, 1e-4f), 1.5f);
    for (int32_t py = ct; py <= cb; ++py)
        for (int32_t px = cl; px <= cr; ++px) {
            /* ray origin on the near plane at this pixel */
            float ox, oy, oz;
            wool_cam_unproject(cam, (float)px, (float)py, tn, &ox, &oy, &oz);
            /* intersect the tile AABB (slab test) */
            float t0 = 0.0f, t1 = 1e30f;
            bool hit = true;
            const float o[3] = { ox, oy, oz }, d[3] = { dx, dy, dz };
            for (int a = 0; a < 3 && hit; ++a) {
                const float lo = s->bmin[a], hi = s->bmax[a];
                if (fabsf(d[a]) < 1e-9f) {
                    if (o[a] < lo || o[a] > hi) hit = false;
                } else {
                    float u1 = (lo - o[a]) / d[a], u2 = (hi - o[a]) / d[a];
                    if (u1 > u2) { const float tmp = u1; u1 = u2; u2 = tmp; }
                    if (u1 > t0) t0 = u1;
                    if (u2 < t1) t1 = u2;
                    if (t0 > t1) hit = false;
                }
            }
            if (!hit || t1 <= t0) continue;
            if (t0 < 0.0f) t0 = 0.0f;
            const uint32_t K = steps ? steps : 1;
            const float ds = (t1 - t0) / (float)K;
            float T = 1.0f;                  /* transmittance */
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;   /* in-scattered light */
            const float amb = ambient * 0.25f;
            for (uint32_t k = 0; k < K && T > 0.01f; ++k) {
                const float tt = t0 + ((float)k + 0.5f) * ds;
                const float wx = ox + dx * tt, wy = oy + dy * tt, wz = oz + dz * tt;
                const float dens = smoke_sample_density(s, (const float[3]){ wx, wy, wz });
                if (dens <= 1e-5f) continue;
                /* v2 temperature tint: lerp cool (smoke color) -> hot by the
                 * sampled temperature (hot = 1 at injection); without an
                 * authored (hot ...) the cool colour is used unchanged */
                float tr = fx->r, tg = fx->g, tb = fx->b;
                if (fx->has_hot) {
                    float l[3];
                    smoke_world_to_local(s, (const float[3]){ wx, wy, wz }, l);
                    const float n1 = (float)s->n - 1.0f;
                    const float fx_ = fminf(fmaxf(l[0], 0.0f), 1.0f) * n1;
                    const float fy_ = fminf(fmaxf(l[1], 0.0f), 1.0f) * n1;
                    const float fz_ = fminf(fmaxf(l[2], 0.0f), 1.0f) * n1;
                    const int x0 = (int)fx_, y0 = (int)fy_, z0 = (int)fz_;
                    const int x1 = x0 + 1 < (int)s->n ? x0 + 1 : x0;
                    const int y1 = y0 + 1 < (int)s->n ? y0 + 1 : y0;
                    const int z1 = z0 + 1 < (int)s->n ? z0 + 1 : z0;
                    const float ax = fx_ - x0, ay = fy_ - y0, az = fz_ - z0;
                    const uint32_t nn = s->n;
                    #define T_(X, Y, Z) (s->temp[((size_t)(Z) * nn + (Y)) * nn + (X)])
                    const float t00 = T_(x0, y0, z0) + (T_(x1, y0, z0) - T_(x0, y0, z0)) * ax;
                    const float t10 = T_(x0, y1, z0) + (T_(x1, y1, z0) - T_(x0, y1, z0)) * ax;
                    const float t01 = T_(x0, y0, z1) + (T_(x1, y0, z1) - T_(x0, y0, z1)) * ax;
                    const float t11 = T_(x0, y1, z1) + (T_(x1, y1, z1) - T_(x0, y1, z1)) * ax;
                    const float t0_ = t00 + (t10 - t00) * ay;
                    const float t1_ = t01 + (t11 - t01) * ay;
                    const float tempv = t0_ + (t1_ - t0_) * az;
                    #undef T_
                    const float m = fminf(fmaxf(tempv, 0.0f), 1.0f);
                    tr = fx->r + (fx->hot[0] - fx->r) * m;
                    tg = fx->g + (fx->hot[1] - fx->g) * m;
                    tb = fx->b + (fx->hot[2] - fx->b) * m;
                }
                /* analytic light per sample: ambient + sun (phase-scattered) + point lights */
                const float sunI = 0.5f * sun->intensity * hgp;
                float sr = amb + sunI;
                float sg = amb + sunI;
                float sb = amb + sunI;
                for (uint32_t pi = 0; pi < npoints && pi < WOOL_MAX_POINT_LIGHTS; ++pi) {
                    const WoolPointLight* pl = &points[pi];
                    const float ldx = pl->x - wx, ldy = pl->y - wy, ldz = pl->z - wz;
                    const float d2 = ldx * ldx + ldy * ldy + ldz * ldz;
                    const float att = pl->intensity / (1.0f + 0.02f * d2);
                    sr += pl->r * att;
                    sg += pl->g * att;
                    sb += pl->b * att;
                }
                /* soft depth fade against the opaque z-buffer */
                float sx, sy, st;
                wool_cam_project(cam, wx, wy, wz, &sx, &sy, &st);
                int ix = (int)sx, iy = (int)sy;
                float scene_t = -1e30f;
                if (ix >= 0 && iy >= 0 && (uint32_t)ix < fw && (uint32_t)iy < fh)
                    scene_t = zbuf[(size_t)iy * fw + (uint32_t)ix];
                float f = 1.0f;
                if (scene_t > -1e29f) {
                    const float diff = scene_t - st;   /* >0: smoke in front of surface */
                    f = fminf(fmaxf(diff / fade, 0.0f), 1.0f);
                }
                /* envelope-driven opacity: alpha scales extinction AND
                 * in-scatter, so alpha==0 renders nothing (fade to 0) */
                const float seg = sigma * dens * ds * f * alpha;
                lr += T * seg * sr * tr;
                lg += T * seg * sg * tg;
                lb += T * seg * sb * tb;
                T *= expf(-seg);
            }
            if (T >= 0.999f) continue;
            const uint32_t pi = (uint32_t)py * fw + (uint32_t)px;
            const uint32_t px0 = layer->data[pi];
            const float br = (float)((px0 >> 24) & 0xFF);
            const float bg = (float)((px0 >> 16) & 0xFF);
            const float bb = (float)((px0 >> 8) & 0xFF);
            float r = br * T + lr * 255.0f;
            float g = bg * T + lg * 255.0f;
            float b = bb * T + lb * 255.0f;
            if (r > 255.0f) r = 255.0f;
            if (g > 255.0f) g = 255.0f;
            if (b > 255.0f) b = 255.0f;
            layer->data[pi] = 0xFFu | ((uint32_t)b << 8) | ((uint32_t)g << 16) | ((uint32_t)r << 24);
        }
    field_frame_mark(layer, cl, ct, cr, cb);
}
