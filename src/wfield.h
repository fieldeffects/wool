/**
 * @file src/wfield.h
 * @brief Wool's preview-scene volume: a small DENSE SDF field (not loom's
 *        sparse chunked SField — wool's test scene is one fixed-size block,
 *        generated once per seed, never edited per frame).
 *
 * Pipeline (same shape as loom's, single dense grid instead of 32³ chunks):
 *
 *   occupancy + material grid  (terrain columns; props via wfield_prop_load)
 *        │  wfield_compute_sdf — exact squared EDT (Felzenszwalb 1D passes),
 *        │  signed by occupancy; the SDF is computed WHEN THE SCENE IS
 *        │  AUTHORED, never deferred (inherited loom rule §4.2)
 *        ▼
 *   wfield_extract_sn — Naive Surface Nets over the whole grid as ONE mesh
 *        (dual vertex = average of the dual cell's edge zero-crossings;
 *        primal edges whose far sample lies outside the grid are never
 *        emitted — no side walls at the grid boundary, same rule as loom)
 *        ▼
 *   WMesh (64-byte vertices, loom's SNVertex layout) → preview renderer
 *
 * IO: .plane stacks for the field itself (sdf/mat slices, loom's convention)
 * and .manifold assets for voxel props (manifold submodule reader; wool also
 * carries the folder-form writer, exercised by the tests).
 */
#pragma once

#include "wmesh.h"
#include "plane/plane.h"
#include "manifold.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
    #include <windows.h>   /* DWORD, GetFileAttributesA (wf_is_dir) */
    /* undef windows.h macros that collide with field.h enum names — this
     * header can be the first include in a TU (tests), before field.h */
    #undef near
    #undef far
    #undef TRANSPARENT
    #undef OPAQUE
    #undef ERROR
    #include <direct.h>    /* _mkdir */
#else
    #include <sys/stat.h>
#endif

#define WF_SDF_FAR 64.0f

typedef struct {
    int32_t x0, y0, z0;        ///< grid origin (world coords of cell (x0,y0,z0))
    uint32_t sx, sy, sz;       ///< grid dims in cells
    float*   sdf;              ///< sx*sy*sz floats, cell-centre samples
    uint8_t* mat;              ///< sx*sy*sz material ids
    uint8_t* occ;              ///< scratch occupancy used at build time
} WField;

static inline uint32_t wf_idx(const WField* f, int32_t x, int32_t y, int32_t z) {
    return ((uint32_t)(z - f->z0) * f->sy + (uint32_t)(y - f->y0)) * f->sx
         + (uint32_t)(x - f->x0);
}
static inline bool wf_in(const WField* f, int32_t x, int32_t y, int32_t z) {
    return x >= f->x0 && x < f->x0 + (int32_t)f->sx &&
           y >= f->y0 && y < f->y0 + (int32_t)f->sy &&
           z >= f->z0 && z < f->z0 + (int32_t)f->sz;
}
static inline float wf_get_sdf(const WField* f, int32_t x, int32_t y, int32_t z) {
    if (!wf_in(f, x, y, z)) return WF_SDF_FAR;
    return f->sdf[wf_idx(f, x, y, z)];
}
static inline uint8_t wf_get_mat(const WField* f, int32_t x, int32_t y, int32_t z) {
    if (!wf_in(f, x, y, z)) return 0;
    return f->mat[wf_idx(f, x, y, z)];
}

static inline void wf_init(WField* f, int32_t x0, int32_t y0, int32_t z0,
                           uint32_t sx, uint32_t sy, uint32_t sz) {
    memset(f, 0, sizeof *f);
    f->x0 = x0; f->y0 = y0; f->z0 = z0;
    f->sx = sx; f->sy = sy; f->sz = sz;
    const size_t n = (size_t)sx * sy * sz;
    f->sdf = (float*)malloc(n * sizeof(float));
    f->mat = (uint8_t*)calloc(n, 1);
    f->occ = (uint8_t*)calloc(n, 1);
    for (size_t i = 0; i < n; ++i) f->sdf[i] = WF_SDF_FAR;
}

static inline void wf_free(WField* f) {
    free(f->sdf); free(f->mat); free(f->occ);
    f->sdf = nullptr; f->mat = nullptr; f->occ = nullptr;
}

/* --- deterministic value noise (loom's sfield hash/fbm, same constants) ------ */

static inline uint32_t wf_hash2d(int32_t x, int32_t y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return h;
}

static inline uint32_t wf_hash3d(int32_t x, int32_t y, int32_t z, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u
               ^ (uint32_t)z * 0xC2B2AE3Du ^ seed * 0x27D4EB2Fu;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return h;
}

static inline float wf_vnoise01(uint32_t seed, float x, float y) {
    const int32_t xi = (int32_t)floorf(x), yi = (int32_t)floorf(y);
    const float fx = x - (float)xi, fy = y - (float)yi;
    const float u = fx * fx * (3.0f - 2.0f * fx);
    const float v = fy * fy * (3.0f - 2.0f * fy);
    const float a = (float)(wf_hash2d(xi,     yi,     seed) >> 8) * (1.0f / 16777216.0f);
    const float b = (float)(wf_hash2d(xi + 1, yi,     seed) >> 8) * (1.0f / 16777216.0f);
    const float c = (float)(wf_hash2d(xi,     yi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    const float d = (float)(wf_hash2d(xi + 1, yi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

static inline float wf_fbm(uint32_t seed, float x, float y, int octaves) {
    float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * wf_vnoise01(seed + (uint32_t)i * 0x9E3779B9u, x * freq, y * freq);
        norm += amp;
        amp *= 0.5f;
        freq *= 2.0f;
    }
    return sum / norm;
}

/** @brief 3D value noise (for the smoke noise volume and the blast blob
 *         displacement) — same hash family, one more axis. */
static inline float wf_vnoise3d(uint32_t seed, float x, float y, float z) {
    const int32_t xi = (int32_t)floorf(x), yi = (int32_t)floorf(y), zi = (int32_t)floorf(z);
    const float fx = x - (float)xi, fy = y - (float)yi, fz = z - (float)zi;
    const float u = fx * fx * (3.0f - 2.0f * fx);
    const float v = fy * fy * (3.0f - 2.0f * fy);
    const float w = fz * fz * (3.0f - 2.0f * fz);
    const float n000 = (float)(wf_hash3d(xi, yi, zi, seed) >> 8) * (1.0f / 16777216.0f);
    const float n100 = (float)(wf_hash3d(xi + 1, yi, zi, seed) >> 8) * (1.0f / 16777216.0f);
    const float n010 = (float)(wf_hash3d(xi, yi + 1, zi, seed) >> 8) * (1.0f / 16777216.0f);
    const float n110 = (float)(wf_hash3d(xi + 1, yi + 1, zi, seed) >> 8) * (1.0f / 16777216.0f);
    const float n001 = (float)(wf_hash3d(xi, yi, zi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    const float n101 = (float)(wf_hash3d(xi + 1, yi, zi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    const float n011 = (float)(wf_hash3d(xi, yi + 1, zi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    const float n111 = (float)(wf_hash3d(xi + 1, yi + 1, zi + 1, seed) >> 8) * (1.0f / 16777216.0f);
    const float x00 = n000 + (n100 - n000) * u;
    const float x10 = n010 + (n110 - n010) * u;
    const float x01 = n001 + (n101 - n001) * u;
    const float x11 = n011 + (n111 - n011) * u;
    const float y0 = x00 + (x10 - x00) * v;
    const float y1 = x01 + (x11 - x01) * v;
    return y0 + (y1 - y0) * w;
}

static inline float wf_fbm3d(uint32_t seed, float x, float y, float z, int octaves) {
    float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * wf_vnoise3d(seed + (uint32_t)i * 0x9E3779B9u, x * freq, y * freq, z * freq);
        norm += amp;
        amp *= 0.5f;
        freq *= 2.0f;
    }
    return sum / norm;
}

/* --- terrain (loom's sfield_terrain_h shape: fbm + broad swell) ---------------- */

static inline float wf_terrain_h(uint32_t seed, float x, float y, float feature, float max_h) {
    const float n     = wf_fbm(seed,                 x / feature,       y / feature,       4);
    const float swell = wf_fbm(seed ^ 0x5BF03635u,   x / (feature * 2.6f), y / (feature * 2.6f), 2);
    const float t = n * 0.7f + swell * swell * 0.3f;
    return 2.0f + t * (max_h - 2.0f);
}

/* --- brushes on occupancy (union/subtract/paint), SDF recomputed after ------- */

typedef enum { WF_UNION = 0, WF_SUBTRACT, WF_PAINT } WFieldOp;

/** @brief Stamp an analytic rounded box into the OCCUPANCY grid (SDF is
 *         recomputed once after the whole scene is authored). Returns the
 *         number of cells whose occupancy changed. */
static inline uint32_t wf_brush_box_occ(WField* restrict f, float cx, float cy, float cz,
                                         float hx, float hy, float hz, float round,
                                         uint8_t mat, WFieldOp op) {
    uint32_t changed = 0;
    const int32_t x0 = (int32_t)floorf(cx - hx) - 2, x1 = (int32_t)ceilf(cx + hx) + 2;
    const int32_t y0 = (int32_t)floorf(cy - hy) - 2, y1 = (int32_t)ceilf(cy + hy) + 2;
    const int32_t z0 = (int32_t)floorf(cz - hz) - 2, z1 = (int32_t)ceilf(cz + hz) + 2;
    for (int32_t z = z0; z <= z1; ++z)
        for (int32_t y = y0; y <= y1; ++y)
            for (int32_t x = x0; x <= x1; ++x) {
                if (!wf_in(f, x, y, z)) continue;
                /* cell centre vs rounded box */
                const float px = (float)x + 0.5f - cx;
                const float py = (float)y + 0.5f - cy;
                const float pz = (float)z + 0.5f - cz;
                const float qx = fabsf(px) - (hx - round);
                const float qy = fabsf(py) - (hy - round);
                const float qz = fabsf(pz) - (hz - round);
                const float outside = sqrtf(fmaxf(qx, 0.0f) * fmaxf(qx, 0.0f)
                                           + fmaxf(qy, 0.0f) * fmaxf(qy, 0.0f)
                                           + fmaxf(qz, 0.0f) * fmaxf(qz, 0.0f))
                                    + fminf(fmaxf(fmaxf(qx, qy), qz), 0.0f) - round;
                const bool inside = outside < 0.0f;
                const uint32_t i = wf_idx(f, x, y, z);
                uint8_t nv = f->occ[i];
                if (op == WF_UNION)         { if (inside) nv = 1; }
                else if (op == WF_SUBTRACT) { if (inside) nv = 0; }
                else                        { if (inside && f->occ[i]) nv = 1; }
                if (op != WF_SUBTRACT && inside && nv) f->mat[i] = mat;
                if (nv != f->occ[i]) { f->occ[i] = nv; ++changed; }
            }
    return changed;
}

static inline uint32_t wf_brush_sphere_occ(WField* restrict f, float cx, float cy, float cz,
                                            float radius, uint8_t mat, WFieldOp op) {
    return wf_brush_box_occ(f, cx, cy, cz, radius, radius, radius, radius, mat, op);
}

/* --- exact squared EDT (Felzenszwalb–Huttenlocher 1D passes per axis) -------
 * Computes dist² from every cell to the nearest cell of the SEEDED set.
 * Two EDTs (seeded with solid / with empty) give the signed distance field:
 *   sdf = occ ? -dist_to_empty : +dist_to_solid
 * which is exact at cell centres; the iso-zero lies on the face between a
 * solid and an empty cell — the same place loom's ±0.5 band puts it, but
 * smooth further out. Cost: O(sx*sy*sz) per pass, 3 passes per EDT — at the
 * preview's 96×96×32 ≈ 295k cells that is well under a millisecond per axis. */

static inline void wf_edt1d(float* d, float* tmp, int32_t n, int32_t stride) {
    /* d[i*stride] = squared distance along one line; in-place FH algorithm */
    int32_t* v = (int32_t*)malloc((size_t)n * sizeof(int32_t));
    float* z = (float*)malloc((size_t)(n + 1) * sizeof(float));
    int32_t k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    for (int32_t q = 1; q < n; ++q) {
        const float dq = d[(size_t)q * stride];
        float s = ((dq + (float)q * q) - (d[(size_t)v[k] * stride] + (float)v[k] * v[k]))
                / (2.0f * (float)(q - v[k]));
        while (s <= z[k]) {
            --k;
            s = ((dq + (float)q * q) - (d[(size_t)v[k] * stride] + (float)v[k] * v[k]))
              / (2.0f * (float)(q - v[k]));
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e20f;
    }
    k = 0;
    for (int32_t q = 0; q < n; ++q) {
        while (z[k + 1] < (float)q) ++k;
        const int32_t vq = v[k];
        const float dq = (float)(q - vq) * (float)(q - vq) + d[(size_t)vq * stride];
        tmp[(size_t)q * stride] = dq;
    }
    free(v); free(z);
}

static inline void wf_edt(const uint8_t* seed, uint32_t sx, uint32_t sy, uint32_t sz, float* out) {
    float* d   = (float*)malloc((size_t)sx * sy * sz * sizeof(float));
    float* tmp = (float*)malloc((size_t)sx * sy * sz * sizeof(float));
    const size_t n = (size_t)sx * sy * sz;
    for (size_t i = 0; i < n; ++i) d[i] = seed[i] ? 0.0f : 1e20f;
    for (uint32_t z = 0; z < sz; ++z)
        for (uint32_t y = 0; y < sy; ++y)
            wf_edt1d(d + ((size_t)z * sy + y) * sx, tmp + ((size_t)z * sy + y) * sx, (int32_t)sx, 1);
    memcpy(d, tmp, n * sizeof(float));
    for (uint32_t z = 0; z < sz; ++z)
        for (uint32_t x = 0; x < sx; ++x)
            wf_edt1d(d + ((size_t)z * sy) * sx + x, tmp + ((size_t)z * sy) * sx + x, (int32_t)sy, (int32_t)sx);
    memcpy(d, tmp, n * sizeof(float));
    for (uint32_t y = 0; y < sy; ++y)
        for (uint32_t x = 0; x < sx; ++x)
            wf_edt1d(d + (size_t)y * sx + x, tmp + (size_t)y * sx + x, (int32_t)sz, (int32_t)(sx * sy));
    memcpy(d, tmp, n * sizeof(float));
    for (size_t i = 0; i < n; ++i) out[i] = sqrtf(d[i]);
    free(d); free(tmp);
}

/** @brief Compute the SDF over the whole grid from the occupancy grid. */
static inline void wfield_compute_sdf(WField* restrict f) {
    const size_t n = (size_t)f->sx * f->sy * f->sz;
    uint8_t* empty = (uint8_t*)malloc(n);
    for (size_t i = 0; i < n; ++i) empty[i] = f->occ[i] ? 0 : 1;
    float* d_solid = (float*)malloc(n * sizeof(float));
    float* d_empty = (float*)malloc(n * sizeof(float));
    wf_edt(f->occ,  f->sx, f->sy, f->sz, d_solid);   /* dist to nearest solid */
    wf_edt(empty,  f->sx, f->sy, f->sz, d_empty);   /* dist to nearest empty */
    for (size_t i = 0; i < n; ++i) {
        float s = f->occ[i] ? -d_empty[i] : d_solid[i];
        if (s >  WF_SDF_FAR) s =  WF_SDF_FAR;
        if (s < -WF_SDF_FAR) s = -WF_SDF_FAR;
        f->sdf[i] = s;
    }
    free(empty); free(d_solid); free(d_empty);
}

/* --- scene build: terrain block --------------------------------------------- */

typedef struct {
    uint32_t seed;
    float    max_height;
    float    feature;
    uint32_t rocks;
    uint8_t  material;        ///< terrain material (wool-materials table index)
    uint32_t size_x, size_y; ///< terrain footprint in cells
} WFTerrainParams;

/** @brief Fill the occupancy grid with a heightmap terrain block spanning the
 *         full grid xy (loom's "one exact-box UNION stamp per column" shape),
 *         plus `rocks` seeded boulders. */
static inline void wfield_scene_terrain(WField* restrict f, WFTerrainParams p) {
    const int32_t ztop = f->z0 + (int32_t)f->sz;
    for (int32_t y = f->y0; y < f->y0 + (int32_t)f->sy; ++y)
        for (int32_t x = f->x0; x < f->x0 + (int32_t)f->sx; ++x) {
            const float h = wf_terrain_h(p.seed, (float)x, (float)y, p.feature, p.max_height);
            const int32_t hz = (int32_t)floorf(h + 0.5f);
            if (hz > f->z0)
                wf_brush_box_occ(f, (float)x + 0.5f, (float)y + 0.5f,
                                 (f->z0 + hz) * 0.5f, 0.5f, 0.5f, (float)(hz - f->z0) * 0.5f,
                                 0.0f, p.material, WF_UNION);
        }
    for (uint32_t r = 0; r < p.rocks; ++r) {
        const uint32_t h1 = wf_hash2d((int32_t)r, 1, p.seed);
        const uint32_t h2 = wf_hash2d((int32_t)r, 2, p.seed);
        const uint32_t h3 = wf_hash2d((int32_t)r, 3, p.seed);
        const float fx = (float)(h1 >> 8) / 16777216.0f;
        const float fy = (float)(h2 >> 8) / 16777216.0f;
        const float fr = 1.5f + 2.5f * ((float)(h3 >> 8) / 16777216.0f);
        const float cx = (float)f->x0 + fx * (float)f->sx;
        const float cy = (float)f->y0 + fy * (float)f->sy;
        /* sit on the surface: approximate height at that column */
        const float hh = wf_terrain_h(p.seed, cx, cy, p.feature, p.max_height);
        (void)ztop;
        wf_brush_sphere_occ(f, cx, cy, hh + fr * 0.3f, fr, 3, WF_UNION);
    }
}

/* --- .manifold prop loading (folder or packed, via the manifold submodule) --- */

static inline ManifoldStatus wf_mf_load_layer(void* ctx, const ManifoldNode* layer,
                                      const unsigned char** data, size_t* len,
                                      char* err, size_t errlen) {
    const char* rel = manifold_get_str(layer, "file");
    if (!rel || rel[0] == '/' || rel[0] == '\\' || strchr(rel, ':') || strstr(rel, "..")) {
        if (err) snprintf(err, errlen, "unsafe layer path");
        return MANIFOLD_EIO;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", (const char*)ctx, rel);
    FILE* fp = fopen(path, "rb");
    if (!fp) { if (err) snprintf(err, errlen, "cannot open %s", path); return MANIFOLD_EIO; }
    fseek(fp, 0, SEEK_END);
    const long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char* buf = (unsigned char*)malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) {
        free(buf); fclose(fp);
        if (err) snprintf(err, errlen, "cannot read %s", path);
        return MANIFOLD_EIO;
    }
    fclose(fp);
    *data = buf; *len = (size_t)n;
    return MANIFOLD_OK;   /* caller frees */
}

static inline bool wf_is_dir(const char* path) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

/**
 * @brief Load a .manifold voxel asset and UNION it into the occupancy grid at
 *        world offset (ox,oy,oz) (asset voxel (0,0,0) lands at that cell).
 *        Occupancy = alpha (SPEC §6), material = palette R (palette encoding)
 *        or nearest table colour (rgba). The SDF is NOT recomputed here —
 *        call wfield_compute_sdf after all unions.
 * @return true on success.
 */
static inline bool wfield_prop_load(WField* restrict f, const char* path,
                             int32_t ox, int32_t oy, int32_t oz,
                             const uint8_t mat_fallback) {
    char err[256];
    ManifoldDoc doc; memset(&doc, 0, sizeof doc);
    ManifoldPacked packed; memset(&packed, 0, sizeof packed);
    const bool packed_form = !wf_is_dir(path);
    const ManifoldNode* root = nullptr;
    const ManifoldNode** layers = nullptr;
    size_t nlayers = 0;
    ManifoldSource msrc; memset(&msrc, 0, sizeof msrc);

    if (packed_form) {
        if (manifold_open_packed(path, &packed, err, sizeof err) != MANIFOLD_OK) {
            fprintf(stderr, "[wool] manifold_open_packed %s: %s\n", path, err);
            return false;
        }
        root = packed.doc.root;
        layers = packed.layers;
        nlayers = packed.nlayers;
    } else {
        char mp[1024];
        snprintf(mp, sizeof mp, "%s/manifest.scm", path);
        doc = manifoldscm_parse_file(mp);
        if (!doc.root) {
            fprintf(stderr, "[wool] manifoldscm parse %s: %s\n", mp, doc.error ? doc.error : "?");
            free(doc.error);
            return false;
        }
        root = doc.root;
        msrc.load_layer = wf_mf_load_layer;
        msrc.load_scm = nullptr;
        msrc.ctx = (void*)path;
        nlayers = manifold_collect_layers(root, &layers);
    }

    ManifoldIssue issues[16];
    const size_t ni = manifold_validate(root, &msrc, issues, 16);
    for (size_t i = 0; i < ni && i < 16; ++i)
        if (strncmp(issues[i].msg, "duplicate key", 13) != 0) {
            fprintf(stderr, "[wool] manifold validate %s: %s\n", path, issues[i].msg);
            if (packed_form) manifold_packed_free(&packed); else { free((void*)layers); manifold_doc_free(doc); }
            return false;
        }

    const ManifoldNode* dims = manifold_key(root, "dims");
    if (!dims || dims->count < 4) { fprintf(stderr, "[wool] %s: no dims\n", path); return false; }
    const int64_t W = dims->items[1]->i, H = dims->items[2]->i, D = dims->items[3]->i;
    const char* axis = manifold_get_str(root, "axis"); if (!axis) axis = "z";
    const char* enc  = manifold_get_str(root, "encoding"); if (!enc) enc = "rgba";
    (void)W; (void)H; (void)D;
    const char ax = axis[0];
    char uk[2] = { 'x', 0 }, vk[2] = { 'y', 0 };
    if (ax == 'x')      { uk[0] = 'y'; vk[0] = 'z'; }
    else if (ax == 'y') { uk[0] = 'x'; vk[0] = 'z'; }
    const char sk[2] = { ax, 0 };

    bool ok = true;
    for (size_t li = 0; li < nlayers && ok; ++li) {
        const ManifoldNode* L = layers[li];
        int64_t s = 0, a = 0, b = 0, w = 0, h = 0;
        if (!manifold_get_int(L, sk, &s) || !manifold_get_int(L, uk, &a) ||
            !manifold_get_int(L, vk, &b) || !manifold_get_int(L, "w", &w) ||
            !manifold_get_int(L, "h", &h)) { ok = false; break; }
        const unsigned char* data = nullptr;
        size_t len = 0;
        if (packed_form) {
            for (size_t i = 0; i < packed.nlayers; ++i)
                if (packed.layers[i] == L) { data = packed.data + packed.off[i]; len = packed.len[i]; break; }
            if (!data) { ok = false; break; }
        } else {
            if (wf_mf_load_layer(msrc.ctx, L, &data, &len, err, sizeof err) != MANIFOLD_OK) {
                fprintf(stderr, "[wool] %s: %s\n", path, err);
                ok = false;
                break;
            }
        }
        ManifoldImage img;
        size_t consumed = 0;
        if (manifold_image_decode(data, len, &img, &consumed, err, sizeof err) != MANIFOLD_OK) {
            fprintf(stderr, "[wool] %s: decode: %s\n", path, err);
            ok = false;
        } else {
            for (int64_t py = 0; py < h && ok; ++py)
                for (int64_t px = 0; px < w && ok; ++px) {
                    const unsigned char* p = img.pixels + ((size_t)py * img.width + (size_t)px) * 4;
                    const uint8_t A = p[3];
                    if (A != 0 && A != 255) continue;
                    if (A != 255) continue;
                    int64_t vx, vy, vz;
                    if      (ax == 'z') { vx = a + px; vy = b + py; vz = s; }
                    else if (ax == 'y') { vx = a + px; vy = s;     vz = b + py; }
                    else                { vx = s;     vy = a + px; vz = b + py; }
                    const int32_t wx = ox + (int32_t)vx, wy = oy + (int32_t)vy, wz = oz + (int32_t)vz;
                    if (!wf_in(f, wx, wy, wz)) continue;
                    const uint32_t i = wf_idx(f, wx, wy, wz);
                    uint8_t m = mat_fallback;
                    if (strcmp(enc, "palette") == 0) m = p[0] < 8 ? p[0] : 7;
                    f->occ[i] = 1;
                    f->mat[i] = m;
                }
            manifold_image_free(&img);
        }
        if (!packed_form) free((void*)data);
    }
    if (packed_form) manifold_packed_free(&packed);
    else { free((void*)layers); manifold_doc_free(doc); }
    return ok;
}

/** @brief Folder-form .manifold WRITER (palette encoding, axis z) — shared by
 *         the tests (writer -> reader round-trip).
 *         mat[] is W*H*D palette indices, 0 = empty; empty slices omitted,
 *         slices cropped to their solid bbox (loom's convention). */
static inline bool wool_manifold_write(const char* dir, const char* name,
                                uint32_t W, uint32_t H, uint32_t D,
                                const uint8_t* mat) {
#if defined(_WIN32)
    _mkdir(dir);
#else
    mkdir(dir, 0755);
#endif
    char sub[1024];
    snprintf(sub, sizeof sub, "%s/layers", dir);
#if defined(_WIN32)
    _mkdir(sub);
#else
    mkdir(sub, 0755);
#endif
    snprintf(sub, sizeof sub, "%s/manifest.scm", dir);
    FILE* mf = fopen(sub, "wb");
    if (!mf) return false;
    fprintf(mf, "(manifold\n  (version 1)\n  (name \"");
    for (const char* p = name; *p; ++p) {   /* escape only \\ and \" */
        if (*p == '\\' || *p == '"') fputc('\\', mf);
        fputc(*p, mf);
    }
    fprintf(mf, "\")\n  (dims %u %u %u)\n  (axis z)\n  (encoding palette)\n"
                "  (palette\n"
                "    (0 (color 0 0 0))\n"
                "    (1 (color 158 140 120))\n"
                "    (2 (color 115 153 97))\n"
                "    (3 (color 130 171 255))\n"
                "    (4 (color 255 204 107))\n"
                "    (5 (color 247 140 108))\n"
                "    (6 (color 130 255 217))\n"
                "    (7 (color 255 217 140))\n"
                "  )\n  (layers\n", W, H, D);
    for (uint32_t z = 0; z < D; ++z) {
        /* bbox of solid cells in this slice */
        int64_t minx = W, miny = H, maxx = -1, maxy = -1;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x)
                if (mat[((size_t)z * H + y) * W + x]) {
                    if ((int64_t)x < minx) minx = x;
                    if ((int64_t)x > maxx) maxx = x;
                    if ((int64_t)y < miny) miny = y;
                    if ((int64_t)y > maxy) maxy = y;
                }
        if (maxx < 0) continue;   /* empty slice omitted */
        const uint32_t w = (uint32_t)(maxx - minx + 1), h = (uint32_t)(maxy - miny + 1);
        Plane pl;
        if (!plane_alloc(&pl, w, h, 5)) { fclose(mf); return false; }
        for (uint32_t py = 0; py < h; ++py)
            for (uint32_t px = 0; px < w; ++px) {
                const uint8_t m = mat[((size_t)z * H + (uint32_t)(miny + (int64_t)py)) * W
                                     + (uint32_t)(minx + (int64_t)px)];
                plane_set(&pl, px, py, m ? (0xFF000000u | m) : 0u);  /* A=occupancy, R=idx */
            }
        snprintf(sub, sizeof sub, "%s/layers/%03u.plane", dir, z);
        const bool ok = plane_save(&pl, sub);
        plane_free(&pl);
        if (!ok) { fclose(mf); return false; }
        fprintf(mf, "    (layer (z %u) (x %lld) (y %lld) (w %u) (h %u) (file \"layers/%03u.plane\"))\n",
                z, (long long)minx, (long long)miny, w, h, z);
    }
    fprintf(mf, "  ))\n");
    fclose(mf);
    return true;
}

/* --- .plane stack IO for the field (loom's sdf/mat slice convention) -------- */

static inline void wf_mkdir(const char* path) {
#if defined(_WIN32)
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

/** @brief Save the field as a .plane stack: dir/sdf/z%04u.plane (shift=5,
 *         32-bit float bits, flags=z) + dir/mat/z%04u.plane (shift=3, flags=z). */
static inline bool wfield_save(const WField* f, const char* dir) {
    wf_mkdir(dir);
    char sub[1024];
    snprintf(sub, sizeof sub, "%s/sdf", dir); wf_mkdir(sub);
    snprintf(sub, sizeof sub, "%s/mat", dir); wf_mkdir(sub);
    for (uint32_t z = 0; z < f->sz; ++z) {
        Plane ps, pm;
        if (!plane_alloc(&ps, f->sx, f->sy, 5)) return false;
        if (!plane_alloc(&pm, f->sx, f->sy, 3)) { plane_free(&ps); return false; }
        ps.flags = f->z0 + (int32_t)z;
        pm.flags = f->z0 + (int32_t)z;
        for (uint32_t y = 0; y < f->sy; ++y)
            for (uint32_t x = 0; x < f->sx; ++x) {
                const uint32_t i = ((size_t)z * f->sy + y) * f->sx + x;
                uint32_t bits;
                memcpy(&bits, &f->sdf[i], sizeof bits);
                plane_set(&ps, x, y, bits);
                plane_set(&pm, x, y, f->mat[i]);
            }
        snprintf(sub, sizeof sub, "%s/sdf/z%04d.plane", dir, f->z0 + (int32_t)z);
        const bool ok1 = plane_save(&ps, sub);
        snprintf(sub, sizeof sub, "%s/mat/z%04d.plane", dir, f->z0 + (int32_t)z);
        const bool ok2 = plane_save(&pm, sub);
        plane_free(&ps); plane_free(&pm);
        if (!ok1 || !ok2) return false;
    }
    return true;
}

/** @brief Load a .plane stack written by wfield_save (dims from the field). */
static inline bool wfield_load(WField* f, const char* dir) {
    char sub[1024];
    for (uint32_t z = 0; z < f->sz; ++z) {
        snprintf(sub, sizeof sub, "%s/sdf/z%04d.plane", dir, f->z0 + (int32_t)z);
        FILE* fp = fopen(sub, "rb");
        if (!fp) return false;
        fseek(fp, 0, SEEK_END);
        const long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        uint8_t* buf = (uint8_t*)malloc((size_t)n);
        if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) { free(buf); fclose(fp); return false; }
        fclose(fp);
        Plane ps;
        if (!plane_load(&ps, buf, (size_t)n)) { free(buf); return false; }
        if (ps.width != f->sx || ps.height != f->sy || ps.shift != 5) { free(buf); return false; }
        snprintf(sub, sizeof sub, "%s/mat/z%04d.plane", dir, f->z0 + (int32_t)z);
        fp = fopen(sub, "rb");
        if (!fp) { free(buf); return false; }
        fseek(fp, 0, SEEK_END);
        const long n2 = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        uint8_t* buf2 = (uint8_t*)malloc((size_t)n2);
        if (!buf2 || fread(buf2, 1, (size_t)n2, fp) != (size_t)n2) { free(buf2); fclose(fp); free(buf); return false; }
        fclose(fp);
        Plane pm;
        if (!plane_load(&pm, buf2, (size_t)n2)) { free(buf2); free(buf); return false; }
        if (pm.width != f->sx || pm.height != f->sy || pm.shift != 3) { free(buf2); free(buf); return false; }
        for (uint32_t y = 0; y < f->sy; ++y)
            for (uint32_t x = 0; x < f->sx; ++x) {
                const uint32_t i = ((size_t)z * f->sy + y) * f->sx + x;
                uint32_t bits = (uint32_t)plane_get(&ps, x, y);
                memcpy(&f->sdf[i], &bits, sizeof bits);
                f->mat[i] = (uint8_t)plane_get(&pm, x, y);
                f->occ[i] = f->sdf[i] < 0.0f ? 1 : 0;
            }
        free(buf); free(buf2);
    }
    return true;
}

/* --- Naive Surface Nets extraction over the dense grid (one mesh) -----------
 * Same contract as loom's snets_extract (editor/snets.h), minus chunking:
 *  - samples are cell CENTRES: cell (x,y,z) -> point (x+0.5, y+0.5, z+0.5)
 *  - a dual cell (2x2x2 samples) straddling iso-zero gets one vertex = the
 *    average of its straddling edge zero-crossings (linear interpolation)
 *  - a primal edge (two adjacent samples along an axis) straddling iso-zero
 *    emits one quad joining the 4 dual vertices around it; winding flips with
 *    the sign of the first sample so faces point out of the solid
 *  - an edge whose FAR sample lies outside the grid is never emitted (no side
 *    walls at the grid boundary — loom's workspace-boundary rule)
 *  - normals = gradient of the trilinearly interpolated field (central
 *    differences, clamped at the grid border), never face normals
 *  - material = the solid cell of the bracketing pair, flat per quad
 */
static inline void wfield_extract_sn_impl(const WField* restrict f, WMesh* restrict mesh,
                                           bool crystal) {
    const int32_t x0 = f->x0, y0 = f->y0, z0 = f->z0;
    const int32_t x1 = x0 + (int32_t)f->sx, y1 = y0 + (int32_t)f->sy, z1 = z0 + (int32_t)f->sz;
    mesh->vert_count = 0;
    mesh->tri_count = 0;
    mesh->empty = true;

    /* dual vertex per dual cell, stored in a grid of (sx-1)*(sy-1)*(sz-1) */
    const uint32_t dxn = f->sx > 1 ? f->sx - 1 : 1;
    const uint32_t dyn = f->sy > 1 ? f->sy - 1 : 1;
    const uint32_t dzn = f->sz > 1 ? f->sz - 1 : 1;
    WVertex* dv = (WVertex*)calloc((size_t)dxn * dyn * dzn, sizeof(WVertex));
    uint8_t*  has = (uint8_t*)calloc((size_t)dxn * dyn * dzn, 1);
#define DVID(i, j, k) (((uint32_t)(k) * dyn + (uint32_t)(j)) * dxn + (uint32_t)(i))

    /* field sample at cell centre (clamped reads at the border read the border
     * cell — the boundary-edge rule below keeps the outermost layer clean) */
    #define SDF_AT(x, y, z) wf_get_sdf(f, (x), (y), (z))
    /* gradient by central differences of the trilinear field ≈ central
     * differences of samples at the vertex, clamped to the grid */
    #define GRAD_AT(x, y, z, gx, gy, gz) do { \
        const int32_t gxx = (x) + 1 < x1 ? 1 : 0, gxm = (x) - 1 >= x0 ? -1 : 0; \
        const int32_t gyy = (y) + 1 < y1 ? 1 : 0, gym = (y) - 1 >= y0 ? -1 : 0; \
        const int32_t gzz = (z) + 1 < z1 ? 1 : 0, gzm = (z) - 1 >= z0 ? -1 : 0; \
        (gx) = (SDF_AT((x) + gxx, (y), (z)) - SDF_AT((x) + gxm, (y), (z))) * 0.5f; \
        (gy) = (SDF_AT((x), (y) + gyy, (z)) - SDF_AT((x), (y) + gym, (z))) * 0.5f; \
        (gz) = (SDF_AT((x), (y), (z) + gzz) - SDF_AT((x), (y), (z) + gzm)) * 0.5f; \
    } while (0)

    /* pass 1: dual vertices */
    for (int32_t z = z0; z < z1 - 1; ++z)
        for (int32_t y = y0; y < y1 - 1; ++y)
            for (int32_t x = x0; x < x1 - 1; ++x) {
                const float s[8] = {
                    SDF_AT(x, y, z),     SDF_AT(x + 1, y, z),
                    SDF_AT(x, y + 1, z), SDF_AT(x + 1, y + 1, z),
                    SDF_AT(x, y, z + 1),     SDF_AT(x + 1, y, z + 1),
                    SDF_AT(x, y + 1, z + 1), SDF_AT(x + 1, y + 1, z + 1),
                };
                bool neg = false, pos = false;
                for (int i = 0; i < 8; ++i) { if (s[i] < 0.0f) neg = true; else pos = true; }
                if (!(neg && pos)) continue;
                /* average of the straddling edge crossings among the 12 edges */
                float px = 0.0f, py = 0.0f, pz = 0.0f;
                int cnt = 0;
                /* edges along x: (x,y,z)-(x+1,y,z) for the 4 (y,z) corners */
                for (int c = 0; c < 4; ++c) {
                    const int yy = y + (c & 1), zz = z + (c >> 1);
                    const float a = SDF_AT(x, yy, zz), b = SDF_AT(x + 1, yy, zz);
                    if ((a < 0.0f) != (b < 0.0f)) {
                        const float t = a / (a - b);
                        px += (float)x + 0.5f + t;
                        py += (float)yy + 0.5f;
                        pz += (float)zz + 0.5f;
                        ++cnt;
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    const int xx = x + (c & 1), zz = z + (c >> 1);
                    const float a = SDF_AT(xx, y, zz), b = SDF_AT(xx, y + 1, zz);
                    if ((a < 0.0f) != (b < 0.0f)) {
                        const float t = a / (a - b);
                        px += (float)xx + 0.5f;
                        py += (float)y + 0.5f + t;
                        pz += (float)zz + 0.5f;
                        ++cnt;
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    const int xx = x + (c & 1), yy = y + (c >> 1);
                    const float a = SDF_AT(xx, yy, z), b = SDF_AT(xx, yy, z + 1);
                    if ((a < 0.0f) != (b < 0.0f)) {
                        const float t = a / (a - b);
                        px += (float)xx + 0.5f;
                        py += (float)yy + 0.5f;
                        pz += (float)z + 0.5f + t;
                        ++cnt;
                    }
                }
                if (!cnt) continue;
                const float inv = 1.0f / (float)cnt;
                WVertex* v = &dv[DVID(x - x0, y - y0, z - z0)];
                v->px = px * inv; v->py = py * inv; v->pz = pz * inv;
                /* gradient normal at the vertex (world == grid coords + origin;
                 * the +0.5 offsets cancel in the differences) */
                float gx, gy, gz;
                GRAD_AT(x, y, z, gx, gy, gz);
                /* +grad points out of solid (SDF grows away from it) */
                const float l = sqrtf(gx * gx + gy * gy + gz * gz);
                if (l > 1e-9f) { v->nx = gx / l; v->ny = gy / l; v->nz = gz / l; }
                else { v->nx = 0.0f; v->ny = 0.0f; v->nz = 1.0f; }
                v->mat = 0; v->nblend = 0;
                memset(v->bid, 0, sizeof v->bid);
                memset(v->bw, 0, sizeof v->bw);
                has[DVID(x - x0, y - y0, z - z0)] = 1;
            }

    /* pass 2: primal edges -> quads. Edge (p, p+axis) emitted iff p is inside
     * the grid AND p+axis is inside (boundary rule: far sample outside the
     * grid -> never emitted). */
    for (int axis = 0; axis < 3; ++axis) {
        for (int32_t z = z0; z < z1 - (axis == 2 ? 0 : 1); ++z)
            for (int32_t y = y0; y < y1 - (axis == 1 ? 0 : 1); ++y)
                for (int32_t x = x0; x < x1 - (axis == 0 ? 0 : 1); ++x) {
                    int32_t x2 = x, y2 = y, z2 = z;
                    if (axis == 0) x2 = x + 1;
                    else if (axis == 1) y2 = y + 1;
                    else z2 = z + 1;
                    const float a = SDF_AT(x, y, z), b = SDF_AT(x2, y2, z2);
                    if ((a < 0.0f) == (b < 0.0f)) continue;
                    /* the 4 dual cells around the edge, in CYCLIC order around
                     * the edge (so the quad q0,q1,q2,q3 is a proper cycle) */
                    int32_t cx[4], cy[4], cz[4];
                    if (axis == 0) {          /* edge along x: cycle in (y,z) */
                        cx[0] = x; cy[0] = y;     cz[0] = z;
                        cx[1] = x; cy[1] = y;     cz[1] = z - 1;
                        cx[2] = x; cy[2] = y - 1; cz[2] = z - 1;
                        cx[3] = x; cy[3] = y - 1; cz[3] = z;
                    } else if (axis == 1) {   /* edge along y: cycle in (x,z) */
                        cx[0] = x;     cy[0] = y; cz[0] = z;
                        cx[1] = x - 1; cy[1] = y; cz[1] = z;
                        cx[2] = x - 1; cy[2] = y; cz[2] = z - 1;
                        cx[3] = x;     cy[3] = y; cz[3] = z - 1;
                    } else {                  /* edge along z: cycle in (x,y) */
                        cx[0] = x;     cy[0] = y;     cz[0] = z;
                        cx[1] = x;     cy[1] = y - 1; cz[1] = z;
                        cx[2] = x - 1; cy[2] = y - 1; cz[2] = z;
                        cx[3] = x - 1; cy[3] = y;     cz[3] = z;
                    }
                    WVertex q[4];
                    bool ok = true;
                    for (int i = 0; i < 4; ++i) {
                        if (cx[i] < x0 || cx[i] >= x1 - 1 ||
                            cy[i] < y0 || cy[i] >= y1 - 1 ||
                            cz[i] < z0 || cz[i] >= z1 - 1) { ok = false; break; }
                        if (!has[DVID(cx[i] - x0, cy[i] - y0, cz[i] - z0)]) { ok = false; break; }
                        q[i] = dv[DVID(cx[i] - x0, cy[i] - y0, cz[i] - z0)];
                    }
                    if (!ok) continue;
                    /* material = the solid cell of the bracketing pair */
                    const uint32_t mat = a < 0.0f ? wf_get_mat(f, x, y, z)
                                                   : wf_get_mat(f, x2, y2, z2);
                    for (int i = 0; i < 4; ++i) q[i].mat = mat;
                    /* winding: the geometric quad normal (diagonal cross) must
                     * point OUT of the solid (same side as the SDF gradient at
                     * the edge midpoint); flip the two triangles if not. This
                     * is deterministic and axis-independent. */
                    const float mx = ((float)x + (float)x2) * 0.5f + 0.5f;
                    const float my = ((float)y + (float)y2) * 0.5f + 0.5f;
                    const float mz = ((float)z + (float)z2) * 0.5f + 0.5f;
                    float gx, gy, gz;
                    GRAD_AT(x, y, z, gx, gy, gz);
                    const float e1x = q[2].px - q[0].px, e1y = q[2].py - q[0].py, e1z = q[2].pz - q[0].pz;
                    const float e2x = q[3].px - q[1].px, e2y = q[3].py - q[1].py, e2z = q[3].pz - q[1].pz;
                    float nx = e1y * e2z - e1z * e2y;
                    float ny = e1z * e2x - e1x * e2z;
                    float nz = e1x * e2y - e1y * e2x;
                    const bool flip = (nx * gx + ny * gy + nz * gz) < 0.0f;
                    (void)mx; (void)my; (void)mz;
                    WVertex* t = wmesh_reserve(mesh, 6);
                    if (!flip) {
                        t[0] = q[0]; t[1] = q[1]; t[2] = q[2];
                        t[3] = q[0]; t[4] = q[2]; t[5] = q[3];
                    } else {
                        t[0] = q[0]; t[1] = q[2]; t[2] = q[1];
                        t[3] = q[0]; t[4] = q[3]; t[5] = q[2];
                    }
                    if (crystal) {
                        /* flat per-quad face normal (faceted "crystal" look)
                         * instead of the per-vertex gradient (smooth) normal */
                        const float fl = sqrtf(nx * nx + ny * ny + nz * nz);
                        const float sgn = flip ? -1.0f : 1.0f;
                        if (fl > 1e-9f) {
                            const float fnx = sgn * nx / fl, fny = sgn * ny / fl, fnz = sgn * nz / fl;
                            for (int i = 0; i < 6; ++i) {
                                t[i].nx = fnx; t[i].ny = fny; t[i].nz = fnz;
                            }
                        }
                    }
                    mesh->vert_count += 6;
                    mesh->tri_count += 2;
                    mesh->empty = false;
                }
    }
    ++mesh->revision;
    free(dv);
    free(has);
#undef DVID
#undef SDF_AT
#undef GRAD_AT
}

/** @brief Naive Surface Nets, SMOOTH shading (per-vertex gradient normals). */
static inline void wfield_extract_sn(const WField* restrict f, WMesh* restrict mesh) {
    wfield_extract_sn_impl(f, mesh, false);
}

/** @brief Naive Surface Nets, CRYSTAL shading (flat per-quad face normals —
 *         faceted look). Same vertices/winding as the smooth variant. */
static inline void wfield_extract_sn_crystal(const WField* restrict f, WMesh* restrict mesh) {
    wfield_extract_sn_impl(f, mesh, true);
}
