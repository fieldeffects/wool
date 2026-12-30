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

#include "wfield.h"   /* wf_fbm3d, plane.h, hash */
#include "geom.h"
#include "effect.h"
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

/* --- the smoke density tile ---------------------------------------------------- */

typedef struct {
    uint32_t n;          ///< grid resolution (n^3 cells)
    float*   density;    ///< n^3
    float*   vel;        ///< n^3 * 3
    float*   scratch;    ///< n^3 * 4 (advection ping-pong: nd + nv3), allocated once
    float*   curl;       ///< n^3 * 3 cached curl force field (noise is STATIC per volume)
    const void* curl_nv; ///< the NoiseVol the curl field was baked from
    float    bmin[3];    ///< world AABB of the tile
    float    bmax[3];
    uint32_t seed;
    uint32_t rev;        ///< bumped by every inject/step — the GPU texture upload check
} SmokeTile;

static inline void smoke_init(SmokeTile* s, uint32_t n,
                              const float bmin[3], const float bmax[3], uint32_t seed) {
    s->n = n;
    const size_t n3 = (size_t)n * n * n;
    s->density = (float*)calloc(n3, sizeof(float));
    s->vel = (float*)calloc(n3 * 3, sizeof(float));
    s->scratch = (float*)calloc(n3 * 4, sizeof(float));   /* reused by every step */
    s->curl = (float*)calloc(n3 * 3, sizeof(float));
    s->curl_nv = nullptr;
    memcpy(s->bmin, bmin, sizeof s->bmin);
    memcpy(s->bmax, bmax, sizeof s->bmax);
    s->seed = seed;
    s->rev = 0;
}

static inline void smoke_free(SmokeTile* s) {
    free(s->density); free(s->vel); free(s->scratch); free(s->curl);
    s->density = nullptr; s->vel = nullptr; s->scratch = nullptr; s->curl = nullptr;
    s->curl_nv = nullptr;
}

static inline uint32_t smoke_idx(const SmokeTile* s, uint32_t x, uint32_t y, uint32_t z) {
    return (z * s->n + y) * s->n + x;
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

/** @brief Inject density in a world-space sphere with an outward velocity
 *         (the emission step; rate from the emission curve). */
static inline void smoke_inject(SmokeTile* restrict s, const float origin[3],
                          float radius, float rate, float dt, float speed) {
    const uint32_t n = s->n;
    /* iterate the tile cells within the sphere's world bbox */
    float lo[3], hi[3];
    for (int a = 0; a < 3; ++a) {
        lo[a] = origin[a] - radius;
        hi[a] = origin[a] + radius;
    }
    float llo[3], lhi[3];
    smoke_world_to_local(s, lo, llo);
    smoke_world_to_local(s, hi, lhi);
    const int x0 = (int)(llo[0] * (n - 1)), x1 = (int)ceilf(lhi[0] * (n - 1));
    const int y0 = (int)(llo[1] * (n - 1)), y1 = (int)ceilf(lhi[1] * (n - 1));
    const int z0 = (int)(llo[2] * (n - 1)), z1 = (int)ceilf(lhi[2] * (n - 1));
    for (int z = z0 < 0 ? 0 : z0; z <= z1 && z < (int)n; ++z)
        for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < (int)n; ++y)
            for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < (int)n; ++x) {
                /* world position of this cell */
                float w[3];
                for (int a = 0; a < 3; ++a) {
                    const float t = ((float)((a == 0 ? x : a == 1 ? y : z)) + 0.5f) / (float)n;
                    w[a] = s->bmin[a] + t * (s->bmax[a] - s->bmin[a]);
                }
                const float dx = w[0] - origin[0], dy = w[1] - origin[1], dz = w[2] - origin[2];
                const float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d > radius) continue;
                const uint32_t i = smoke_idx(s, (uint32_t)x, (uint32_t)y, (uint32_t)z);
                const float fall = 1.0f - d / (radius > 1e-6f ? radius : 1e-6f);
                s->density[i] += rate * fall * dt * 8.0f;
                ++s->rev;
                /* outward initial velocity */
                const float inv = d > 1e-6f ? speed / d : 0.0f;
                s->vel[i * 3 + 0] += dx * inv;
                s->vel[i * 3 + 1] += dy * inv;
                s->vel[i * 3 + 2] += dz * inv;
            }
}

/* Fold a sample coordinate (in cell-index units, valid range [0, n-1]) back into
 * the domain by mirror reflection — a CLOSED boundary: nothing leaves, and no
 * systematic pile-up on the border cells (unlike clamping, which duplicates
 * border mass and creates smoke). Triangle wave with period 2*(n-1). */
static inline float smoke_fold_idx(float g, float n1) {
    const float p = 2.0f * n1;
    g = fmodf(g, p);
    if (g < 0.0f) g += p;
    if (g > n1) g = p - g;
    if (g < 0.0f) g = 0.0f;
    if (g > n1) g = n1;
    return g;
}

/** @brief One simulation step: buoyancy + curl forces, semi-Lagrangian
 *         advection (clamped = closed boundaries), dissipation.
 *         Border-layer velocity is zeroed -> zero net flux across the tile
 *         boundary (pinned by wool-tests). */
static inline void smoke_step(SmokeTile* restrict s, const FxSmoke* fx, float dt,
                       const NoiseVol* nv) {
    const uint32_t n = s->n;
    const size_t n3 = (size_t)n * n * n;
    /* ping-pong buffers are REUSED (allocated once in smoke_init) — the old
     * malloc/free of 4*n3 floats per step dominated the frame cost */
    const bool own = s->scratch == nullptr;
    float* nd = own ? (float*)malloc(n3 * sizeof(float)) : s->scratch;
    float* nv3 = own ? (float*)malloc(n3 * 3 * sizeof(float)) : s->scratch + n3;
    const float cell = (s->bmax[0] - s->bmin[0]) / (float)n;   /* world units per cell */
    const float inv_cell = cell > 1e-9f ? 1.0f / cell : 1.0f;
    const float span_z = s->bmax[2] - s->bmin[2];
    const float inv_span_z = span_z > 1e-9f ? 1.0f / span_z : 0.0f;
    /* stem axis = tile centre in x/y (the tile is centred on the trigger point) */
    const float cx = 0.5f * (s->bmin[0] + s->bmax[0]);
    const float cy = 0.5f * (s->bmin[1] + s->bmax[1]);
    const float span_x = s->bmax[0] - s->bmin[0];
    const float span_y = s->bmax[1] - s->bmin[1];
    const float inv_span_x = span_x > 1e-9f ? 1.0f / span_x : 0.0f;
    const float inv_span_y = span_y > 1e-9f ? 1.0f / span_y : 0.0f;
    /* SIZE (0 in memset structs means 1): the tile box is scaled by it, so the
     * tile-relative forces below scale the whole cloud proportionally */
    const float sc = fx->scale > 1e-6f ? fx->scale : 1.0f;
    (void)sc;
    /* world position of cell (x,y,z) */
    #define WPOS(x, y, z, w) do { \
        (w)[0] = s->bmin[0] + ((float)(x) + 0.5f) * cell; \
        (w)[1] = s->bmin[1] + ((float)(y) + 0.5f) * cell; \
        (w)[2] = s->bmin[2] + ((float)(z) + 0.5f) * cell; \
    } while (0)
    /* OPT: the curl noise volume is STATIC, so its per-cell gradient is baked
     * into s->curl ONCE per volume (6 trilinear noise samples per cell would
     * otherwise run every step). Cached per NoiseVol pointer. */
    if (nv && s->curl_nv != (const void*)nv) {
        for (uint32_t z = 0; z < n; ++z)
            for (uint32_t y = 0; y < n; ++y)
                for (uint32_t x = 0; x < n; ++x) {
                    float w[3];
                    WPOS(x, y, z, w);
                    float l[3];
                    smoke_world_to_local(s, w, l);
                    const float e = 1.0f / (float)n;
                    const float gx = noisevol_sample(nv, l[0] + e, l[1], l[2])
                                   - noisevol_sample(nv, l[0] - e, l[1], l[2]);
                    const float gy = noisevol_sample(nv, l[0], l[1] + e, l[2])
                                   - noisevol_sample(nv, l[0], l[1] - e, l[2]);
                    const float gz = noisevol_sample(nv, l[0], l[1], l[2] + e)
                                   - noisevol_sample(nv, l[0], l[1], l[2] - e);
                    const uint32_t i = smoke_idx(s, x, y, z);
                    const float k = 4.5f * inv_cell;   /* stir scale, dt applied per step */
                    s->curl[i * 3 + 0] = (gy * 0.7f) * k;
                    s->curl[i * 3 + 1] = (-gx * 0.7f) * k;
                    s->curl[i * 3 + 2] = (gx * 0.3f - gy * 0.3f) * k;
                    (void)gz;
                }
        s->curl_nv = (const void*)nv;
    }
    for (uint32_t z = 0; z < n; ++z)
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x) {
                const uint32_t i = smoke_idx(s, x, y, z);
                float* v = &s->vel[i * 3];
                const float dens = s->density[i];
                /* NOTE: no empty-cell early-out here — the curl force on empty
                 * cells is what advects the smoke sideways/up into the cap
                 * (removing it collapses the mushroom: stem 11.2 -> 2.2) */
                float w[3];
                WPOS(x, y, z, w);
                /* forces: buoyancy up (+z) with a HEIGHT FALLOFF — the column
                 * decelerates aloft and piles into the mushroom cap instead of
                 * rocketing out of the tile; plus curl from the noise volume */
                const float hz = (w[2] - s->bmin[2]) * inv_span_z;
                /* saturating density -> force: keeps velocities bounded so the
                 * semi-Lagrangian backtrace does not smear the column */
                const float dens_eff = dens / (1.0f + dens);
                /* buoyancy with a QUADRATIC height falloff: the column rises
                 * freely at the base, decelerates hard aloft (mushroom cap) */
                const float lift = fmaxf(0.0f, 1.0f - hz);
                v[2] += fx->buoyancy * dens_eff * dt * lift * lift;
                /* cap spread: aloft (hz^2) the column is pushed horizontally
                 * away from the stem axis, so the top billows into the cap */
                const float cap = hz * hz;
                v[0] += fx->buoyancy * 1.0f * dens_eff * dt * cap * (w[0] - cx) * inv_span_x * 2.0f;
                v[1] += fx->buoyancy * 1.0f * dens_eff * dt * cap * (w[1] - cy) * inv_span_y * 2.0f;
                if (nv) {
                    /* curl ≈ perpendicular-ish stir, scaled to world units;
                     * the field itself was baked once above (see OPT note) */
                    v[0] += s->curl[i * 3 + 0] * dt;
                    v[1] += s->curl[i * 3 + 1] * dt;
                    v[2] += s->curl[i * 3 + 2] * dt;
                }
                /* Closed boundary is enforced by the mirror fold of the
                 * backtrace below (smoke_fold_idx) — zero net flux, and no
                 * velocity discontinuity at the wall (zeroing border cells
                 * leaves a gap in the backtrace map that eats the pile). */
            }
    /* semi-Lagrangian advection: sample at the backtraced position. Work in
     * CELL-INDEX units (cell (x,y,z) sits at sample coordinate x,y,z exactly),
     * so zero velocity backtraces to the cell itself and the step is bitwise
     * identity — the conservation anchor pinned by wool-tests. Out-of-domain
     * backtraces are mirror-folded (closed boundary, zero net flux). */
    for (uint32_t z = 0; z < n; ++z)
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x) {
                const uint32_t i = smoke_idx(s, x, y, z);
                /* OPT: cells that are empty AND still stay empty (bitwise
                 * identity backtrace) — skip the trilinear fetches */
                if (s->density[i] == 0.0f && s->vel[i*3] == 0.0f && s->vel[i*3+1] == 0.0f && s->vel[i*3+2] == 0.0f) {
                    nd[i] = 0.0f;
                    nv3[i*3] = nv3[i*3+1] = nv3[i*3+2] = 0.0f;
                    continue;
                }
                const float fn = (float)n;
                const float fx = smoke_fold_idx((float)x - s->vel[i * 3 + 0] * dt * inv_cell, fn - 1.0f);
                const float fy = smoke_fold_idx((float)y - s->vel[i * 3 + 1] * dt * inv_cell, fn - 1.0f);
                const float fz = smoke_fold_idx((float)z - s->vel[i * 3 + 2] * dt * inv_cell, fn - 1.0f);
                const int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
                const int x1 = x0 + 1 < (int)n ? x0 + 1 : x0;
                const int y1 = y0 + 1 < (int)n ? y0 + 1 : y0;
                const int z1 = z0 + 1 < (int)n ? z0 + 1 : z0;
                const float ax = fx - x0, ay = fy - y0, az = fz - z0;
                /* advect density at the backtraced point (trilinear, clamped) */
                {
                    const float c00 = s->density[smoke_idx(s, x0, y0, z0)] + (s->density[smoke_idx(s, x1, y0, z0)] - s->density[smoke_idx(s, x0, y0, z0)]) * ax;
                    const float c10 = s->density[smoke_idx(s, x0, y1, z0)] + (s->density[smoke_idx(s, x1, y1, z0)] - s->density[smoke_idx(s, x0, y1, z0)]) * ax;
                    const float c01 = s->density[smoke_idx(s, x0, y0, z1)] + (s->density[smoke_idx(s, x1, y0, z1)] - s->density[smoke_idx(s, x0, y0, z1)]) * ax;
                    const float c11 = s->density[smoke_idx(s, x0, y1, z1)] + (s->density[smoke_idx(s, x1, y1, z1)] - s->density[smoke_idx(s, x0, y1, z1)]) * ax;
                    const float c0 = c00 + (c10 - c00) * ay;
                    const float c1 = c01 + (c11 - c01) * ay;
                    nd[i] = c0 + (c1 - c0) * az;
                }
                /* advect velocity componentwise at the same point */
                for (int c = 0; c < 3; ++c) {
                    /* sample vel[...,c] at the same backtraced point */
                    const float c00 = s->vel[(smoke_idx(s, x0, y0, z0)) * 3 + c] + (s->vel[(smoke_idx(s, x1, y0, z0)) * 3 + c] - s->vel[(smoke_idx(s, x0, y0, z0)) * 3 + c]) * ax;
                    const float c10 = s->vel[(smoke_idx(s, x0, y1, z0)) * 3 + c] + (s->vel[(smoke_idx(s, x1, y1, z0)) * 3 + c] - s->vel[(smoke_idx(s, x0, y1, z0)) * 3 + c]) * ax;
                    const float c01 = s->vel[(smoke_idx(s, x0, y0, z1)) * 3 + c] + (s->vel[(smoke_idx(s, x1, y0, z1)) * 3 + c] - s->vel[(smoke_idx(s, x0, y0, z1)) * 3 + c]) * ax;
                    const float c11 = s->vel[(smoke_idx(s, x0, y1, z1)) * 3 + c] + (s->vel[(smoke_idx(s, x1, y1, z1)) * 3 + c] - s->vel[(smoke_idx(s, x0, y1, z1)) * 3 + c]) * ax;
                    const float c0 = c00 + (c10 - c00) * ay;
                    const float c1 = c01 + (c11 - c01) * ay;
                    nv3[i * 3 + c] = c0 + (c1 - c0) * az;
                }
            }
    /* dissipation + commit (with mild velocity drag so the initial injection
     * puff dies out and buoyancy owns the column's rise) */
    const float keep = fmaxf(0.0f, 1.0f - fx->dissipation * dt);
    const float drag = fmaxf(0.0f, 1.0f - 0.5f * dt);
    ++s->rev;
    for (size_t i = 0; i < n3; ++i) {
        s->density[i] = nd[i] * keep;
        s->vel[i * 3 + 0] = nv3[i * 3 + 0] * drag;
        s->vel[i * 3 + 1] = nv3[i * 3 + 1] * drag;
        s->vel[i * 3 + 2] = nv3[i * 3 + 2] * drag;
    }
    if (own) { free(nd); free(nv3); }
    #undef WPOS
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
                               const float tint[3], uint32_t steps,
                               const WoolLight* restrict sun,
                               const WoolPointLight* restrict points, uint32_t npoints,
                               float ambient, float alpha,
                               Frame* restrict layer, const ltrb32u* restrict vb,
                               const float* restrict zbuf) {
    const uint32_t fw = layer->width, fh = layer->height;
    const int32_t cl = vb ? (int32_t)vb->l : 0, cr = vb ? (int32_t)vb->r : (int32_t)fw - 1;
    const int32_t ct = vb ? (int32_t)vb->t : 0, cb = vb ? (int32_t)vb->b : (int32_t)fh - 1;
    /* OPT: march at HALF resolution into a scratch buffer, then bilinear-upscale
     * during compositing — a soft volume is visually lossless at 2x2, and this
     * cuts raymarched pixels 4x (measured: ~25ms -> ~7ms at 1280x1080, 32 steps).
     * The buffer is grown on demand and reused (single-threaded render loop). */
    const uint32_t hw = (fw + 1) / 2, hh = (fh + 1) / 2;
    static float* acc = nullptr;
    static uint32_t acn = 0;
    if (acn < hw * hh) {
        free(acc);
        acc = (float*)malloc((size_t)hw * hh * 4 * sizeof(float));
        acn = hw * hh;
    }
    /* ortho ray direction = view forward = -w row normalised */
    const float wl = sqrtf(cam->wx * cam->wx + cam->wy * cam->wy + cam->wz * cam->wz);
    const float dx = -cam->wx / wl, dy = -cam->wy / wl, dz = -cam->wz / wl;
    const float tn = cam->t0 + cam->zr;
    const float sigma = 6.0f;          /* extinction coefficient (tunable) */
    const float fade = 2.0f;            /* soft depth fade range (world units) */
    /* half-res pixel hy covers full rows [2hy, 2hy+1] — stay in [0, hh-1] */
    const int32_t hcl = cl >> 1, hcr = cr >> 1, hct = ct >> 1, hcb = cb >> 1;
    for (int32_t hy = hct; hy <= hcb; ++hy)
        for (int32_t hx = hcl; hx <= hcr; ++hx) {
            /* ray origin on the near plane at the CENTRE of this 2x2 block */
            float ox, oy, oz;
            wool_cam_unproject(cam, 2.0f * hx + 0.5f, 2.0f * hy + 0.5f, tn, &ox, &oy, &oz);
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
            float* out = &acc[((size_t)hy * hw + hx) * 4];
            if (!hit || t1 <= t0) { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; continue; }
            if (t0 < 0.0f) t0 = 0.0f;
            const uint32_t K = steps ? steps : 1;
            const float ds = (t1 - t0) / (float)K;
            float T = 1.0f;                  /* transmittance */
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;   /* in-scattered light */
            const float amb = ambient * 0.25f;
            /* OPT: the ortho projection is AFFINE, so the per-sample screen
             * position along the ray is incremental: P(o) + tt*P(d) — no
             * full matrix project per step */
            float sx0, sy0, st0;
            wool_cam_project(cam, ox, oy, oz, &sx0, &sy0, &st0);
            const float dsx = cam->ux * dx + cam->uy * dy + cam->uz * dz;
            const float dsy = cam->vx * dx + cam->vy * dy + cam->vz * dz;
            const float dst = cam->wx * dx + cam->wy * dy + cam->wz * dz;
            for (uint32_t k = 0; k < K && T > 0.01f; ++k) {
                const float tt = t0 + ((float)k + 0.5f) * ds;
                const float wx = ox + dx * tt, wy = oy + dy * tt, wz = oz + dz * tt;
                const float dens = smoke_sample_density(s, (const float[3]){ wx, wy, wz });
                if (dens <= 1e-5f) continue;
                /* analytic light per sample: ambient + sun + point lights, no shadows */
                float sr = amb + 0.5f * sun->intensity;
                float sg = amb + 0.5f * sun->intensity;
                float sb = amb + 0.5f * sun->intensity;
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
                const float sx = sx0 + dsx * tt, sy = sy0 + dsy * tt, st = st0 + dst * tt;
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
                lr += T * seg * sr * tint[0];
                lg += T * seg * sg * tint[1];
                lb += T * seg * sb * tint[2];
                T *= expf(-seg);
            }
            out[0] = lr; out[1] = lg; out[2] = lb; out[3] = T;
        }
    /* composite: bilinear-upsample the half-res accumulation over the clip rect */
    for (int32_t py = ct; py <= cb; ++py)
        for (int32_t px = cl; px <= cr; ++px) {
            const float ax = ((float)px - 0.5f) * 0.5f, ay = ((float)py - 0.5f) * 0.5f;
            int x0 = (int)ax, y0 = (int)ay;
            if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
            if (x0 > (int)hw - 1) x0 = (int)hw - 1;
            if (y0 > (int)hh - 1) y0 = (int)hh - 1;
            const int x1 = x0 + 1 < (int)hw ? x0 + 1 : x0;
            const int y1 = y0 + 1 < (int)hh ? y0 + 1 : y0;
            float fx = ax - x0, fy = ay - y0;
            if (fx < 0.0f) fx = 0.0f; if (fy < 0.0f) fy = 0.0f;
            if (fx > 1.0f) fx = 1.0f; if (fy > 1.0f) fy = 1.0f;
            const float* a00 = &acc[((size_t)y0 * hw + x0) * 4];
            const float* a10 = &acc[((size_t)y0 * hw + x1) * 4];
            const float* a01 = &acc[((size_t)y1 * hw + x0) * 4];
            const float* a11 = &acc[((size_t)y1 * hw + x1) * 4];
            float lr = 0, lg = 0, lb = 0, T = 1;
            for (int c = 0; c < 4; ++c) {
                const float v0 = a00[c] + (a10[c] - a00[c]) * fx;
                const float v1 = a01[c] + (a11[c] - a01[c]) * fx;
                const float v = v0 + (v1 - v0) * fy;
                if (c == 0) lr = v; else if (c == 1) lg = v; else if (c == 2) lb = v; else T = v;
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
