/**
 * @file src/viewport.h
 * @brief Wool's preview viewport — a field plugin sector (NOT part of field).
 *
 * Owns the FIXED orthographic isometric view (yaw 0, fit zoom, centred pan —
 * the identical projection math to loom's editor/viewport.h, VP_HS/VP_VS/
 * VP_ES shared via src/geom.h) and paints the viewport chrome into the
 * field layers: background, the z=0 ground grid, the hover cross, and the
 * effect-origin marker.
 *
 * The SCENE itself (extracted meshes + effect overlay) is drawn either on the
 * GPU (src/preview_gpu.h, composited between NG and FG like loom's mesh
 * overlay) or by the software hook field_viewport_mesh_sw into NG (headless /
 * fallback), exactly loom's split.
 *
 * Usage:
 *     uint32_t t = wool_viewport_register(field);
 *     SectorDescriptor d = { .id = UID, .type = t, .core_type = F_CT_STATIC,
 *                            .bounds = {0, 0, w, h} };
 *     fieldCreateEntity(viewport_node, &d);
 */
#pragma once

#include "../field/field.h"
#include "geom.h"     /* VP_HS/VP_VS/VP_ES, ViewTrig */
#include "prof.h"

#include <math.h>
#include <string.h>

/* UI palette colours — sourced from src/palette.scm via
 * wool_viewport_set_palette(); initialisers mirror palette.scm. Never hardcode
 * a UI hex here. */
static uint32_t vp_col_background = 0x141A1FFF;  /* pal-editor-bg */
static uint32_t vp_col_grid       = 0x2E3C43FF;  /* pal-grid (major lines) */
static uint32_t vp_col_highlight    = 0xC3E88DFF;  /* pal-green (hover + origin) */
static uint32_t vp_col_marker       = 0x009688FF;  /* pal-accent */

static inline void wool_viewport_set_palette(uint32_t background, uint32_t grid,
                                             uint32_t highlight, uint32_t marker) {
    vp_col_background = background;
    vp_col_grid = grid;
    vp_col_highlight = highlight;
    vp_col_marker = marker;
}

/** @brief Extension data for wool viewport entities. */
typedef struct WoolViewport {
    float rot;             ///< yaw (fixed 0 in wool; kept for trig compatibility)
    float zoom;
    float pan_x, pan_y;
    float reserved_left;  ///< left panel column width (scene centres right of it)
    int32_t bx0, by0, bz0, bx1, by1, bz1;   ///< scene bounds (grid extent)
    /* hover cross */
    float hover_x, hover_y, hover_z;
    bool  hover_valid;
    uint32_t hover_px_l, hover_px_t, hover_px_r, hover_px_b;
    bool  hover_px_valid;
    /* effect origin marker (last trigger point; cleared when the effect
     * expires) — pixel bounds tracked so the marker can be ERASED on the TL
     * layer instead of persisting forever */
    float org_x, org_y, org_z;
    bool  org_valid;
    uint32_t org_px_l, org_px_t, org_px_r, org_px_b;
    bool  org_px_valid;
    /* full-redraw signature (scene revision + view) so plain mouse movement
     * does not cost a fullscreen NG rebuild */
    bool     sig_valid;
    uint32_t sig_w, sig_h;
    float    sig_zoom, sig_pan_x, sig_pan_y;
    uint64_t sig_scene_rev;
    uint64_t sig_fx_rev;   ///< bumped whenever the effect overlay changes
} WoolViewport;

static uint32_t wool_viewport_type = FIELD_SECTOR_INVALID;
static Entity*  wool_viewport_entity = nullptr;

/** @brief Software scene-overlay hook (host-set; null on the GPU path):
 *         called at the end of the viewport's full NG rebuild with the layer,
 *         the entity bounds and the cached view trig. */
static void (*wool_viewport_mesh_sw)(Frame* restrict layer, const ltrb32u* restrict bounds,
                                      const ViewTrig* restrict vt);

/** @brief Bumped by the host whenever the effect overlay state changes, so the
 *         software path re-rasterizes the scene+effects. */
static uint64_t wool_viewport_fx_gen;
/** @brief Bumped by the host whenever the extracted scene mesh changes. */
static uint64_t wool_viewport_scene_rev;

static inline void wool_viewport_trig(const Entity* restrict e, ViewTrig* restrict t) {
    const WoolViewport* ext =e->extension;
    t->c    = cosf(ext->rot);
    t->s    = sinf(ext->rot);
    t->zoom = ext->zoom;
    t->ox   = (float)e->bounds.l + (float)e->width * 0.5f + ext->pan_x;
    t->oy   = (float)e->bounds.t + (float)e->height * 0.55f + ext->pan_y;
}

static inline void wool_viewport_project_t(const ViewTrig* restrict t,
                                            float wx, float wy, float wz,
                                            float* restrict sx, float* restrict sy) {
    const float rx = (wx * t->c - wy * t->s) * t->zoom;
    const float ry = (wx * t->s + wy * t->c) * t->zoom;
    const float rz = wz * t->zoom;
    *sx = (rx - ry) * VP_HS + t->ox;
    *sy = (rx + ry) * VP_VS - rz * VP_ES + t->oy;
}

static inline void wool_viewport_project(const Entity* restrict e,
                                        float wx, float wy, float wz,
                                        float* restrict sx, float* restrict sy) {
    ViewTrig t;
    wool_viewport_trig(e, &t);
    wool_viewport_project_t(&t, wx, wy, wz, sx, sy);
}

#define VP_FIT_MARGIN 0.9f

/** @brief Set ext->zoom so the whole scene grid (z=0 plane over the bounds)
 *         fits the VISIBLE viewport (width minus reserved_left). */
static inline float wool_viewport_fit_grid(Entity* restrict e) {
    WoolViewport* ext =e->extension;
    const float c = cosf(ext->rot), s = sinf(ext->rot);
    const float xs[2] = { (float)ext->bx0, (float)ext->bx1 };
    const float ys[2] = { (float)ext->by0, (float)ext->by1 };
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j) {
            const float rx = xs[i] * c - ys[j] * s;
            const float ry = xs[i] * s + ys[j] * c;
            const float sx = (rx - ry) * VP_HS;
            const float sy = (rx + ry) * VP_VS;
            if (sx < minx) minx = sx;
            if (sx > maxx) maxx = sx;
            if (sy < miny) miny = sy;
            if (sy > maxy) maxy = sy;
        }
    const float gw = maxx - minx, gh = maxy - miny;
    const float vis_w = e->width > (uint32_t)ext->reserved_left
                      ? (float)e->width - ext->reserved_left : 1.0f;
    const float vis_h = e->height > 0 ? (float)e->height : 1.0f;
    float z = 1.0f;
    if (gw > 1e-6f && gh > 1e-6f)
        z = fminf(vis_w / gw, vis_h / gh) * VP_FIT_MARGIN;
    if (z > 1.0f) z = 1.0f;
    if (z < 0.01f) z = 0.01f;
    ext->zoom = z;
    return z;
}

/* --- sector handlers ---------------------------------------------------------- */

static inline void* wool_viewport_create(Entity* restrict entity, const SectorDescriptor* d) {
    (void)d;
    WoolViewport* ext =calloc(1, sizeof(WoolViewport));
    ext->rot = 0.0f;
    ext->zoom = 1.0f;
    ext->bx0 = -48; ext->by0 = -48; ext->bz0 = 0;
    ext->bx1 =  48; ext->by1 =  48; ext->bz1 = 32;
    wool_viewport_entity = entity;
    return ext;
}

static inline void wool_viewport_free(Entity* restrict entity) {
    (void)entity;
    if (wool_viewport_entity == entity) wool_viewport_entity = nullptr;
}

static inline void wool_viewport_set_size(Entity* restrict entity, uint32_t w, uint32_t h) {
    entity->width = w;
    entity->height = h;
    entity->bounds.r = entity->bounds.l + (int32_t)w - 1;
    entity->bounds.b = entity->bounds.t + (int32_t)h - 1;
    entity->repaint = true;
}

static inline void wool_viewport_init(Entity* restrict entity) {
    wool_viewport_set_size(entity, entity->width, entity->height);
}

static inline void wool_viewport_fill_rect(Frame* restrict frame, const ltrb32u* restrict b,
                                    uint32_t colour) {
    int32_t l = (int32_t)b->l, t = (int32_t)b->t, r = (int32_t)b->r, bb = (int32_t)b->b;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r >= (int32_t)frame->width)  r = (int32_t)frame->width - 1;
    if (bb >= (int32_t)frame->height) bb = (int32_t)frame->height - 1;
    if (l > r || t > bb) return;
    field_frame_mark(frame, l, t, r, bb);
    const uint32_t w = frame->width;
    for (int32_t y = t; y <= bb; ++y) {
        uint32_t* restrict row = frame->data + (uint32_t)y * w;
        for (int32_t x = l; x <= r; ++x) row[x] = colour;
    }
}

static inline void wool_viewport_draw_line(Frame* restrict frame, const ltrb32u* restrict b,
                                     float x0, float y0, float x1, float y1, uint32_t colour) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = sqrtf(dx * dx + dy * dy);
    const int steps = (int)ceilf(len) + 1;
    if (steps <= 0) return;
    const uint32_t w = frame->width;
    for (int i = 0; i <= steps; ++i) {
        const float fi = (float)i / (float)steps;
        const int32_t px = (int32_t)floorf(x0 + dx * fi);
        const int32_t py = (int32_t)floorf(y0 + dy * fi);
        if (px < (int32_t)b->l || px > (int32_t)b->r || py < (int32_t)b->t || py > (int32_t)b->b)
            continue;
        if ((uint32_t)px < frame->width && (uint32_t)py < frame->height)
            frame->data[(uint32_t)py * w + (uint32_t)px] = colour;
    }
    const int32_t l = (int32_t)floorf(fminf(x0, x1)) - 1;
    const int32_t t = (int32_t)floorf(fminf(y0, y1)) - 1;
    const int32_t r = (int32_t)ceilf(fmaxf(x0, x1)) + 1;
    const int32_t bb = (int32_t)ceilf(fmaxf(y0, y1)) + 1;
    field_frame_mark(frame, l, t, r, bb);
}

static inline void wool_viewport_draw(Entity* restrict entity) {
    Field* field = entity->parent->parent;
    WoolViewport* ext =entity->extension;
    Frame* restrict layer = field->layer[NG];
    const ltrb32u* restrict b = &entity->bounds;

    ViewTrig vt;
    wool_viewport_trig(entity, &vt);

    const bool full = !ext->sig_valid ||
                      ext->sig_w != entity->width || ext->sig_h != entity->height ||
                      ext->sig_zoom != ext->zoom ||
                      ext->sig_pan_x != ext->pan_x || ext->sig_pan_y != ext->pan_y ||
                      ext->sig_scene_rev != wool_viewport_scene_rev ||
                      ext->sig_fx_rev != wool_viewport_fx_gen;

    if (full) {
        ext->sig_valid = true;
        ext->sig_w = entity->width;
        ext->sig_h = entity->height;
        ext->sig_zoom = ext->zoom;
        ext->sig_pan_x = ext->pan_x;
        ext->sig_pan_y = ext->pan_y;
        ext->sig_scene_rev = wool_viewport_scene_rev;
        ext->sig_fx_rev = wool_viewport_fx_gen;

        { WOOL_ZONE("vp:bg_grid");
        wool_viewport_fill_rect(layer, b, vp_col_background);
        /* ground grid on z=0, major lines every 4th cell (loom convention) */
        if (ext->bx1 > ext->bx0 && ext->by1 > ext->by0) {
            for (int32_t gx = ext->bx0; gx <= ext->bx1; ++gx) {
                if (gx % 4 != 0) continue;
                float x0, y0, x1, y1;
                wool_viewport_project_t(&vt, (float)gx, (float)ext->by0, 0.0f, &x0, &y0);
                wool_viewport_project_t(&vt, (float)gx, (float)ext->by1, 0.0f, &x1, &y1);
                wool_viewport_draw_line(layer, b, x0, y0, x1, y1, vp_col_grid);
            }
            for (int32_t gy = ext->by0; gy <= ext->by1; ++gy) {
                if (gy % 4 != 0) continue;
                float x0, y0, x1, y1;
                wool_viewport_project_t(&vt, (float)ext->bx0, (float)gy, 0.0f, &x0, &y0);
                wool_viewport_project_t(&vt, (float)ext->bx1, (float)gy, 0.0f, &x1, &y1);
                wool_viewport_draw_line(layer, b, x0, y0, x1, y1, vp_col_grid);
            }
        }
        WOOL_ZONE_END(); }

        /* software scene overlay (host hook; null on the GPU path) */
        if (wool_viewport_mesh_sw)
            wool_viewport_mesh_sw(layer, b, &vt);
    }

    /* hover cross + effect-origin diamond into TL (above any FG overlays) */
    { WOOL_ZONE("vp:markers");
    Frame* hlayer = field->layer[TL];
    if (ext->hover_px_valid) {
        const ltrb32u old = { ext->hover_px_l, ext->hover_px_t, ext->hover_px_r, ext->hover_px_b };
        field_draw_ltrb_f(hlayer, &old, 0);
        ext->hover_px_valid = false;
    }
    if (ext->org_px_valid) {
        const ltrb32u old = { ext->org_px_l, ext->org_px_t, ext->org_px_r, ext->org_px_b };
        field_draw_ltrb_f(hlayer, &old, 0);
        ext->org_px_valid = false;
    }
    if (ext->hover_valid) {
        const float hx = ext->hover_x, hy = ext->hover_y, hz = ext->hover_z;
        const float r = 0.8f;
        float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
        for (int axis = 0; axis < 3; ++axis) {
            float ax0 = hx, ay0 = hy, az0 = hz, ax1 = hx, ay1 = hy, az1 = hz;
            if (axis == 0) { ax0 -= r; ax1 += r; }
            if (axis == 1) { ay0 -= r; ay1 += r; }
            if (axis == 2) { az0 -= r; az1 += r; }
            float sx0, sy0, sx1, sy1;
            wool_viewport_project_t(&vt, ax0, ay0, az0, &sx0, &sy0);
            wool_viewport_project_t(&vt, ax1, ay1, az1, &sx1, &sy1);
            wool_viewport_draw_line(hlayer, b, sx0, sy0, sx1, sy1, vp_col_highlight);
            if (fminf(sx0, sx1) < minx) minx = fminf(sx0, sx1);
            if (fminf(sy0, sy1) < miny) miny = fminf(sy0, sy1);
            if (fmaxf(sx0, sx1) > maxx) maxx = fmaxf(sx0, sx1);
            if (fmaxf(sy0, sy1) > maxy) maxy = fmaxf(sy0, sy1);
        }
        int hl = (int)floorf(minx) - 1, ht = (int)floorf(miny) - 1;
        int hr = (int)ceilf(maxx) + 1, hb = (int)ceilf(maxy) + 1;
        if (hl < 0) hl = 0;
        if (ht < 0) ht = 0;
        if (hr >= (int)field->width)  hr = (int)field->width - 1;
        if (hb >= (int)field->height) hb = (int)field->height - 1;
        ext->hover_px_l = (uint32_t)hl;
        ext->hover_px_t = (uint32_t)ht;
        ext->hover_px_r = (uint32_t)hr;
        ext->hover_px_b = (uint32_t)hb;
        ext->hover_px_valid = true;
    }
    if (ext->org_valid) {
        /* diamond at the effect origin */
        const float ox = ext->org_x, oy = ext->org_y, oz = ext->org_z;
        const float r = 1.2f;
        const float p[5][3] = {
            { ox - r, oy, oz }, { ox, oy - r, oz }, { ox + r, oy, oz },
            { ox, oy + r, oz }, { ox - r, oy, oz },
        };
        float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
        for (int i = 0; i < 4; ++i) {
            float x0, y0, x1, y1;
            wool_viewport_project_t(&vt, p[i][0], p[i][1], p[i][2], &x0, &y0);
            wool_viewport_project_t(&vt, p[i + 1][0], p[i + 1][1], p[i + 1][2], &x1, &y1);
            wool_viewport_draw_line(hlayer, b, x0, y0, x1, y1, vp_col_marker);
            if (fminf(x0, x1) < minx) minx = fminf(x0, x1);
            if (fminf(y0, y1) < miny) miny = fminf(y0, y1);
            if (fmaxf(x0, x1) > maxx) maxx = fmaxf(x0, x1);
            if (fmaxf(y0, y1) > maxy) maxy = fmaxf(y0, y1);
        }
        int hl = (int)floorf(minx) - 1, ht = (int)floorf(miny) - 1;
        int hr = (int)ceilf(maxx) + 1, hb = (int)ceilf(maxy) + 1;
        if (hl < 0) hl = 0;
        if (ht < 0) ht = 0;
        if (hr >= (int)field->width)  hr = (int)field->width - 1;
        if (hb >= (int)field->height) hb = (int)field->height - 1;
        ext->org_px_l = (uint32_t)hl;
        ext->org_px_t = (uint32_t)ht;
        ext->org_px_r = (uint32_t)hr;
        ext->org_px_b = (uint32_t)hb;
        ext->org_px_valid = true;
    }
    WOOL_ZONE_END(); }

    if (full) {
        const uint32_t self_n = (uint32_t)(entity->parent - field->node);
        for (uint32_t n = self_n + 1; n < field->nodes; ++n) {
            if (!field->node[n].visible) continue;
            for (uint32_t i = 0; i < field->node[n].entities; ++i)
                field->node[n].at[i].repaint = true;
        }
    }
    entity->repaint = false;
}

static inline uint32_t wool_viewport_register(Field* field) {
    (void)field;
    if (wool_viewport_type != FIELD_SECTOR_INVALID) return wool_viewport_type;
    const SectorHandlers h = {
        .create = wool_viewport_create,
        .free   = wool_viewport_free,
        .init   = wool_viewport_init,
        .set    = nullptr,
        .draw   = wool_viewport_draw,
        .scroll = nullptr,
    };
    wool_viewport_type = field_register_sector(&h);
    return wool_viewport_type;
}

static inline void wool_viewport_set_hover(Entity* restrict entity, bool valid,
                                           float x, float y, float z) {
    WoolViewport* ext =entity->extension;
    const bool changed = valid != ext->hover_valid ||
                         (valid && (ext->hover_x != x || ext->hover_y != y || ext->hover_z != z));
    if (!changed) return;
    ext->hover_valid = valid;
    if (valid) { ext->hover_x = x; ext->hover_y = y; ext->hover_z = z; }
    entity->repaint = true;
    entity->parent->parent->repaint = true;
}

static inline void wool_viewport_set_origin(Entity* restrict entity, bool valid,
                                            float x, float y, float z) {
    WoolViewport* ext =entity->extension;
    ext->org_valid = valid;
    if (valid) { ext->org_x = x; ext->org_y = y; ext->org_z = z; }
    entity->repaint = true;
    entity->parent->parent->repaint = true;
}

/** @brief Inverse projection onto the horizontal plane at world height z. */
static inline void wool_viewport_pick_plane(const Entity* restrict entity,
                                                          int sx, int sy, int32_t z,
                                                          float* restrict wx, float* restrict wy) {
    const WoolViewport* ext =entity->extension;
    const float ox = (float)entity->bounds.l + (float)entity->width * 0.5f + ext->pan_x;
    const float oy = (float)entity->bounds.t + (float)entity->height * 0.55f + ext->pan_y;
    const float rz = (float)z * ext->zoom;
    const float u = ((float)sx - ox) / VP_HS;
    const float s = (((float)sy - oy) + rz * VP_ES) / VP_VS;
    const float rx = (u + s) * 0.5f;
    const float ry = (s - u) * 0.5f;
    const float c = cosf(ext->rot), sn = sinf(ext->rot);
    *wx = (rx * c + ry * sn) / ext->zoom;
    *wy = (-rx * sn + ry * c) / ext->zoom;
}
