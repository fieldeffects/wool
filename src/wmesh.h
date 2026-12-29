/**
 * @file src/wmesh.h
 * @brief Wool's mesh format — byte-identical vertex layout to loom's SNVertex
 *        (editor/snets.h), so the preview's GPU pipeline is loom's mesh
 *        pipeline with the same vertex input, and the software raster shares
 *        the same triangle-walking code shape.
 *
 * Wool never needs the material-influence blend fields (no texturing/blending
 * in the preview), but keeping the 64-byte layout means loom's shaders and
 * vertex-input setup carry over unchanged (nblend = 0, bid/bw zeroed).
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

#define W_BLEND_MAX 4

/** @brief One mesh vertex — exactly 64 bytes, same field order as loom's
 *         SNVertex: pos3f, normal3f, mat u32, nblend u32, bid u32[4],
 *         bw f32[4]. Non-indexed triangle soup (6 verts per quad). */
typedef struct {
    float    px, py, pz;                   ///< 12
    float    nx, ny, nz;                   ///< 12  gradient normal
    uint32_t mat;                          ///< 4   flat material
    uint32_t nblend;                       ///< 4   0 in wool (no influence blend)
    uint32_t bid[W_BLEND_MAX];            ///< 16  unused (zeroed)
    float    bw[W_BLEND_MAX];             ///< 16  unused (zeroed)
} WVertex;                                ///< 64 bytes

/** @brief A triangle-soup mesh (the extracted world, the blast core, …). */
typedef struct {
    WVertex* v;
    uint32_t vert_count;   ///< 6 per emitted quad
    uint32_t vert_cap;
    uint32_t tri_count;    ///< 2 per quad
    uint32_t revision;     ///< bumped by every (re)build — the GPU upload check
    bool     empty;
} WMesh;

static inline void wmesh_init(WMesh* m) { *m = (WMesh){0}; }

static inline void wmesh_free(WMesh* m) { free(m->v); m->v = nullptr; m->vert_count = m->vert_cap = 0; }

/** @brief Ensure capacity for @p extra more vertices; returns the tail. */
static inline WVertex* wmesh_reserve(WMesh* m, uint32_t extra) {
    if (m->vert_count + extra > m->vert_cap) {
        uint32_t nc = m->vert_cap ? m->vert_cap * 2 : 1024;
        while (nc < m->vert_count + extra) nc *= 2;
        m->v = (WVertex*)realloc(m->v, (size_t)nc * sizeof(WVertex));
        m->vert_cap = nc;
    }
    return m->v + m->vert_count;
}

/** @brief Append 6 vertices (2 triangles) forming one quad a,b,c,d. */
static inline void wmesh_quad(WMesh* m, const WVertex* a, const WVertex* b,
                               const WVertex* c, const WVertex* d) {
    WVertex* t = wmesh_reserve(m, 6);
    t[0] = *a; t[1] = *b; t[2] = *c;
    t[3] = *a; t[4] = *c; t[5] = *d;
    m->vert_count += 6;
    m->tri_count += 2;
}
