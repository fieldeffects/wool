/**
 * @file src/geom.h
 * @brief Shared camera math, lights, materials, and mesh picking for wool's
 *        preview — adapted from loom's editor/meshsw.h.
 *
 * The preview camera is loom's fixed orthographic isometric view, with the SAME
 * projection math (AGENTS.md §5.1) so what you tune in wool is what loom
 * shows. The three ORTHOGONAL view rows are derived once and serve every
 * consumer (CPU picking, the GPU UBO matrix, the software raster), so they
 * can never drift apart:
 *
 *   row_u = z * ( HS*(c-s),  -HS*(c+s),   0  )
 *   row_v = z * ( VS*(c+s),   VS*(c-s), -ES  )
 *   row_w = z * (  c+s,        c-s,       1  )     (view depth; larger = nearer)
 *   screen = (dot(u,p) + ox, dot(v,p) + oy)
 *
 * With the default yaw rot = 0 (c=1, s=0) this reduces to the classic
 *   screen_x = (world_x - world_y) * HS + ox
 *   screen_y = (world_x + world_y) * VS - world_z * ES + oy
 *
 * Header-only, single-translation-unit style like the rest of src/.
 */
#pragma once

#include "wmesh.h"   /* WVertex / WMesh */

#include <math.h>
#include <stdlib.h>
#include <string.h>

/** @brief Isometric projection scales (pixels per world unit) — identical to
 *         loom's viewport (editor/viewport.h), so the preview matches loom. */
#define VP_HS 12.0f
#define VP_VS 6.0f
#define VP_ES 12.0f

/** @brief The derived ortho camera (one per frame; cheap to rebuild). */
typedef struct {
    float ux, uy, uz;        ///< screen-x row (pixels per world unit)
    float vx, vy, vz;        ///< screen-y row
    float wx, wy, wz;        ///< view-depth row (larger = nearer)
    float u2, v2, w2;        ///< squared row lengths (for unproject)
    float ox, oy;            ///< screen-space projection origin (pan applied)
    uint32_t fw, fh;         ///< frame size in pixels
    float zr;                ///< half the view-depth range (world units)
    float t0;                ///< view depth mapped to the projection centre
} WoolCam;

/** @brief Directional light (toward the light); defaults match loom's tuning.scm. */
typedef struct {
    float dx, dy, dz;        ///< NORMALISED direction TOWARD the light
    float ambient;           ///< 0..1
    float intensity;         ///< >= 0 (1 = plain Lambert)
} WoolLight;

/** @brief Max simultaneous point lights (loom's budget is 4). Wool uses slot 0
 *         for the scene point light and slot 1 for the effect's transient
 *         light layer. */
#define WOOL_MAX_POINT_LIGHTS 4

/** @brief A point light: world position + colour + intensity. Unshadowed
 *         (the directional shadow map stays sun-only), distance-attenuated
 *         Lambert — exactly loom's model. `radius` scales the attenuation:
 *         att = I / (1 + 0.02*(d/r)^2), which is exactly loom's
 *         att = I / (1 + 0.02*d^2) at r = 1. The effect light layer drives it. */
typedef struct {
    float x, y, z;           ///< world position
    float r, g, b;           ///< colour, 0..1
    float intensity;         ///< >= 0
    float radius;            ///< attenuation radius (world units); 1 = loom default
} WoolPointLight;

/** @brief Per-material shading parameters (s7 tuning table feeds this; the
 *         GPU uniform and the software palette both derive from it). */
typedef struct {
    float r, g, b;           ///< albedo 0..1
    float rough;             ///< 0 mirror .. 1 diffuse-only
    float metal;             ///< 0 dielectric .. 1 metal
    float emis;              ///< emissive strength (wool extension: the blast core
                             ///< and spark materials are unlit; see AGENTS.md
                             ///< "emissive representation" open decision)
} WoolMaterial;

/** @brief Material table size (ids 0..7, index 0 unused/black) — same as loom. */
#define WOOL_MAT_MAX 8

/** @brief Default material table (also the software palette fallback).
 *         Id 7 is wool's emissive slot (blast core); loom keeps it violet. */
static inline void wool_materials_default(WoolMaterial mats[WOOL_MAT_MAX]) {
    memset(mats, 0, WOOL_MAT_MAX * sizeof(WoolMaterial));
    static const WoolMaterial def[WOOL_MAT_MAX] = {
        { 0.00f, 0.00f, 0.00f, 1.00f, 0.0f, 0.0f },   /* 0 unused */
        { 0.62f, 0.55f, 0.47f, 0.80f, 0.0f, 0.0f },   /* 1 terrain dirt  */
        { 0.45f, 0.60f, 0.38f, 0.85f, 0.0f, 0.0f },   /* 2 grass         */
        { 0.51f, 0.67f, 1.00f, 0.45f, 0.1f, 0.0f },   /* 3 wet stone     */
        { 1.00f, 0.80f, 0.42f, 0.60f, 0.0f, 0.0f },   /* 4 amber         */
        { 0.97f, 0.55f, 0.42f, 0.50f, 0.0f, 0.0f },   /* 5 coral         */
        { 0.51f, 1.00f, 0.85f, 0.35f, 0.6f, 0.0f },   /* 6 chrome mint   */
        { 1.00f, 0.85f, 0.55f, 0.40f, 0.0f, 1.0f },   /* 7 EMISSIVE slot (blast core) */
    };
    memcpy(mats, def, sizeof def);
}

/**
 * @brief Directional-light ortho matrix for the shadow pass (column-major,
 *        clip = M * vec4(world,1), depth 0..1 — near = 0). Identical to
 *        loom's editor_light_matrix; the box is fit to the preview scene
 *        bounds so the whole test scene shadows.
 */
static inline void wool_light_matrix(const WoolLight* restrict l,
                                     float bx0, float by0, float bz0,
                                     float bx1, float by1, float bz1,
                                     float out[16]) {
    const float cx = (bx0 + bx1) * 0.5f;
    const float cy = (by0 + by1) * 0.5f;
    const float cz = (bz0 + bz1) * 0.5f;
    float fx = -l->dx, fy = -l->dy, fz = -l->dz;    /* forward */
    float ux = 0.0f, uy = 0.0f, uz = 1.0f;
    if (fabsf(fx) < 1e-3f && fabsf(fy) < 1e-3f && fabsf(fz) > 0.999f) {
        ux = 1.0f; uy = 0.0f; uz = 0.0f;
    }
    const float rx = uy * fz - uz * fy;
    const float ry = uz * fx - ux * fz;
    const float rz = ux * fy - uy * fx;
    const float tx = fy * rz - fz * ry;
    const float ty = fz * rx - fx * rz;
    const float tz = fx * ry - fy * rx;
    const float r = fmaxf(fmaxf(fabsf(bx1 - bx0), fabsf(by1 - by0)),
                          fabsf(bz1 - bz0)) * 0.75f + 4.0f;
    const float iw = 1.0f / r;
    const float id = 1.0f / (4.0f * r);
    out[0]  = rx * iw; out[1]  = tx * iw; out[2]  = fx * id; out[3]  = 0.0f;
    out[4]  = ry * iw; out[5]  = ty * iw; out[6]  = fy * id; out[7]  = 0.0f;
    out[8]  = rz * iw; out[9]  = tz * iw; out[10] = fz * id; out[11] = 0.0f;
    out[12] = -(rx * cx + ry * cy + rz * cz) * iw;
    out[13] = -(tx * cx + ty * cy + tz * cz) * iw;
    out[14] = -(fx * cx + fy * cy + fz * cz) * id + 0.5f;
    out[15] = 1.0f;
}

/** @brief Cached view transform (cos/sin of yaw + projection origin). */
typedef struct {
    float c, s;       ///< cos/sin of yaw
    float zoom;      ///< uniform scale
    float ox, oy;     ///< projection origin: viewport centre + pan
} ViewTrig;

/** @brief Build the camera from a ViewTrig (the viewport plugin publishes one;
 *         identical math to loom's editor_cam_from_trig). */
static inline void wool_cam_from_trig(WoolCam* restrict cam, const ViewTrig* restrict t,
                                       uint32_t fw, uint32_t fh) {
    cam->ux = t->zoom * VP_HS * (t->c - t->s);
    cam->uy = -t->zoom * VP_HS * (t->c + t->s);
    cam->uz = 0.0f;
    cam->vx = t->zoom * VP_VS * (t->c + t->s);
    cam->vy = t->zoom * VP_VS * (t->c - t->s);
    cam->vz = -t->zoom * VP_ES;
    cam->wx = t->zoom * (t->c + t->s);
    cam->wy = t->zoom * (t->c - t->s);
    cam->wz = t->zoom;
    cam->u2 = cam->ux * cam->ux + cam->uy * cam->uy + cam->uz * cam->uz;
    cam->v2 = cam->vx * cam->vx + cam->vy * cam->vy + cam->vz * cam->vz;
    cam->w2 = cam->wx * cam->wx + cam->wy * cam->wy + cam->wz * cam->wz;
    cam->ox = t->ox;
    cam->oy = t->oy;
    cam->fw = fw;
    cam->fh = fh;
    cam->zr = 600.0f;
    cam->t0 = 0.0f;
}

/** @brief Project a world point: screen pixels + view depth (larger = nearer). */
static inline void wool_cam_project(const WoolCam* restrict cam,
                                    float px, float py, float pz,
                                    float* restrict sx, float* restrict sy, float* restrict t) {
    *sx = cam->ux * px + cam->uy * py + cam->uz * pz + cam->ox;
    *sy = cam->vx * px + cam->vy * py + cam->vz * pz + cam->oy;
    *t  = cam->wx * px + cam->wy * py + cam->wz * pz;
}

/** @brief Inverse: the world point with given screen coords and view depth. */
static inline void wool_cam_unproject(const WoolCam* restrict cam,
                                      float sx, float sy, float t,
                                      float* restrict px, float* restrict py, float* restrict pz) {
    const float u = sx - cam->ox, v = sy - cam->oy;
    *px = (u / cam->u2) * cam->ux + (v / cam->v2) * cam->vx + (t / cam->w2) * cam->wx;
    *py = (u / cam->u2) * cam->uy + (v / cam->v2) * cam->vy + (t / cam->w2) * cam->wy;
    *pz = (u / cam->u2) * cam->uz + (v / cam->v2) * cam->vz + (t / cam->w2) * cam->wz;
}

/**
 * @brief The 4x4 view-projection for the GPU uniform (column-major,
 *        clip = M * vec4(world, 1); Vulkan depth 0..1). Identical to loom's
 *        editor_cam_vp.
 */
static inline void wool_cam_vp(const WoolCam* restrict cam, float out[16]) {
    const float iw = 2.0f / (float)cam->fw;
    const float ih = 2.0f / (float)cam->fh;
    const float id = 1.0f / (2.0f * cam->zr);
    out[0]  = cam->ux * iw;
    out[1]  = cam->vx * -ih;
    out[2]  = -cam->wx * id;
    out[3]  = 0.0f;
    out[4]  = cam->uy * iw;
    out[5]  = cam->vy * -ih;
    out[6]  = -cam->wy * id;
    out[7]  = 0.0f;
    out[8]  = cam->uz * iw;
    out[9]  = cam->vz * -ih;
    out[10] = -cam->wz * id;
    out[11] = 0.0f;
    out[12] = cam->ox * iw - 1.0f;
    out[13] = 1.0f - cam->oy * ih;
    out[14] = 0.5f + cam->t0 * id;
    out[15] = 1.0f;
}

/* --- picking ----------------------------------------------------------------- */

/** @brief A pick ray (orthographic): origin on the near plane, unit dir. */
typedef struct {
    float ox, oy, oz;
    float dx, dy, dz;
} WoolRay;

static inline void wool_cam_ray(const WoolCam* restrict cam, float sx, float sy,
                               WoolRay* restrict r) {
    const float tn = cam->t0 + cam->zr, tf = cam->t0 - cam->zr;
    float ax, ay, az, bx, by, bz;
    wool_cam_unproject(cam, sx, sy, tn, &ax, &ay, &az);
    wool_cam_unproject(cam, sx, sy, tf, &bx, &by, &bz);
    r->ox = ax; r->oy = ay; r->oz = az;
    const float l = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay) + (bz - az) * (bz - az));
    r->dx = (bx - ax) / l; r->dy = (by - ay) / l; r->dz = (bz - az) / l;
}

/** @brief A mesh-pick hit. */
typedef struct {
    float px, py, pz;        ///< world hit point
    float nx, ny, nz;        ///< triangle normal (outward, from winding)
    uint32_t mat;            ///< triangle material
    int32_t  mesh;           ///< owning mesh index (-1 = none)
} WoolHit;

/** @brief World-space AABB of one mesh — the pick pre-filter. */
typedef struct {
    float lox, loy, loz, hix, hiy, hiz;
    bool  valid;
} WoolAabb;

static inline void wool_mesh_aabb(const WMesh* restrict m, WoolAabb* restrict out) {
    if (!m || m->vert_count == 0 || !m->v) { out->valid = false; return; }
    float lox = 1e30f, loy = 1e30f, loz = 1e30f;
    float hix = -1e30f, hiy = -1e30f, hiz = -1e30f;
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        const WVertex* v = &m->v[i];
        if (v->px < lox) lox = v->px;  if (v->px > hix) hix = v->px;
        if (v->py < loy) loy = v->py;  if (v->py > hiy) hiy = v->py;
        if (v->pz < loz) loz = v->pz;  if (v->pz > hiz) hiz = v->pz;
    }
    out->lox = lox; out->loy = loy; out->loz = loz;
    out->hix = hix; out->hiy = hiy; out->hiz = hiz;
    out->valid = true;
}

/** @brief Ray vs AABB (slab test); true = the ray intersects the box at t >= 0. */
static inline bool wool_ray_aabb(const WoolRay* restrict r, const WoolAabb* restrict b) {
    if (!b->valid) return false;
    const float o[3] = { r->ox, r->oy, r->oz };
    const float d[3] = { r->dx, r->dy, r->dz };
    const float lo[3] = { b->lox, b->loy, b->loz };
    const float hi[3] = { b->hix, b->hiy, b->hiz };
    float tmin = 0.0f, tmax = 1e30f;
    for (int a = 0; a < 3; ++a) {
        if (fabsf(d[a]) < 1e-9f) {
            if (o[a] < lo[a] || o[a] > hi[a]) return false;
        } else {
            float t1 = (lo[a] - o[a]) / d[a], t2 = (hi[a] - o[a]) / d[a];
            if (t1 > t2) { const float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
    }
    return true;
}

/**
 * @brief Nearest ray/mesh hit over an array of meshes (Möller–Trumbore).
 *        Identical algorithm to loom's sw_pick. Wool's preview passes the world
 *        mesh plus the blast-core extra, so the click-to-trigger picks the
 *        surface point under the cursor.
 * @return true on hit.
 */
static inline bool wool_pick(const WoolRay* restrict r,
                      const WMesh* const* restrict meshes, uint32_t mesh_count,
                      const WoolAabb* restrict aabbs,
                      WoolHit* restrict out) {
    bool found = false;
    float best_t = 1e30f;
    const float eps = 1e-6f;
    for (uint32_t mi = 0; mi < mesh_count; ++mi) {
        const WMesh* m = meshes[mi];
        if (aabbs && !wool_ray_aabb(r, &aabbs[mi])) continue;
        for (uint32_t i = 0; i + 2 < m->vert_count; i += 3) {
            const WVertex* a = &m->v[i];
            const WVertex* b = &m->v[i + 1];
            const WVertex* c = &m->v[i + 2];
            const float e1x = b->px - a->px, e1y = b->py - a->py, e1z = b->pz - a->pz;
            const float e2x = c->px - a->px, e2y = c->py - a->py, e2z = c->pz - a->pz;
            const float px = r->dy * e2z - r->dz * e2y;
            const float py = r->dz * e2x - r->dx * e2z;
            const float pz = r->dx * e2y - r->dy * e2x;
            const float det = e1x * px + e1y * py + e1z * pz;
            if (fabsf(det) < eps) continue;
            const float inv = 1.0f / det;
            const float tx = r->ox - a->px, ty = r->oy - a->py, tz = r->oz - a->pz;
            const float u = (tx * px + ty * py + tz * pz) * inv;
            if (u < 0.0f || u > 1.0f) continue;
            const float qx = ty * e1z - tz * e1y;
            const float qy = tz * e1x - tx * e1z;
            const float qz = tx * e1y - ty * e1x;
            const float v = (r->dx * qx + r->dy * qy + r->dz * qz) * inv;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float t = (e2x * qx + e2y * qy + e2z * qz) * inv;
            if (t < eps || t >= best_t) continue;
            best_t = t;
            found = true;
            out->px = r->ox + r->dx * t;
            out->py = r->oy + r->dy * t;
            out->pz = r->oz + r->dz * t;
            float nx = e1y * e2z - e1z * e2y;
            float ny = e1z * e2x - e1x * e2z;
            float nz = e1x * e2y - e1y * e2x;
            if (det < 0.0f) { nx = -nx; ny = -ny; nz = -nz; }  /* keep outward */
            out->nx = nx; out->ny = ny; out->nz = nz;
            out->mat = a->mat;
            out->mesh = (int32_t)mi;
        }
    }
    return found;
}
