/**
 * @file src/curveview.h
 * @brief The curve editor widget — a field plugin sector (ST_CURVE).
 *
 * One widget per curve parameter in the effect rack: draws the curve
 * (cubic-interpolated polyline) plus draggable control points into FG,
 * clipped to the entity bounds. The HOST owns the drag interaction (it sees
 * field->pressed == the curve entity on mouse-down and receives the motion
 * events); this plugin only renders and hit-tests:
 *
 *     int hit = wool_curve_hit(entity, mx, my);   (control point index or -1)
 *
 * Value mapping: the widget works in normalised space (t, v in [0,1]); the
 * extension carries the value range [vmin, vmax] so the host can map the
 * stored curve value <-> widget fraction. Dragging clamps t between its
 * neighbours (end points clamp to [0,1]) and v to [0,1] fraction.
 */
#pragma once

#include "../field/field.h"
#include "effect.h"    /* WCurve, wcurve_eval */
#include "prof.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct WoolCurveView {
    WCurve* curve;        ///< edited curve (owned by the Effect; set by host)
    float   vmin, vmax;   ///< value range for display mapping
    uint32_t col_line;    ///< curve polyline colour (palette)
    uint32_t col_pt;      ///< control point colour
    uint32_t col_frame;   ///< widget frame colour
    bool    dragging;     ///< a control point is being dragged (host-set)
    int     drag_idx;      ///< index of the dragged point
} WoolCurveView;

static uint32_t wool_curve_type = FIELD_SECTOR_INVALID;

static inline void* wool_curve_create(Entity* restrict entity, const SectorDescriptor* d) {
    (void)d;
    WoolCurveView* ext =calloc(1, sizeof(WoolCurveView));
    ext->vmin = 0.0f;
    ext->vmax = 1.0f;
    ext->col_line = 0xC3E88DFF;
    ext->col_pt = 0xFFCB6BFF;
    ext->col_frame = 0x2A373EFF;
    (void)entity;
    return ext;
}

static inline void wool_curve_free(Entity* restrict entity) {
    (void)entity;   /* extension freed by fieldDestroyField */
}

static inline void wool_curve_init(Entity* restrict entity) {
    (void)entity;
}

/* point-in-rect helper (field pixel coords are absolute; entity bounds too) */
static inline void wool_curve_pt_pos(const Entity* restrict e, const WoolCurveView* restrict ext,
                                     int i, float* restrict sx, float* restrict sy) {
    const float w = (float)e->bounds.r - (float)e->bounds.l + 1.0f;
    const float h = (float)e->bounds.b - (float)e->bounds.t + 1.0f;
    const WCurve* c = ext->curve;
    const float tf = c->p[i].t;
    float vf = 0.0f;
    if (ext->vmax > ext->vmin)
        vf = (c->p[i].v - ext->vmin) / (ext->vmax - ext->vmin);
    vf = fminf(fmaxf(vf, 0.0f), 1.0f);
    *sx = (float)e->bounds.l + 1.0f + tf * (w - 2.0f);
    *sy = (float)e->bounds.b - 1.0f - vf * (h - 2.0f);
}

/** @brief Hit-test a control point: returns its index or -1. */
static inline int wool_curve_hit(const Entity* restrict e, int mx, int my) {
    const WoolCurveView* ext =e->extension;
    if (!ext->curve) return -1;
    const float grab = 5.0f;
    for (int i = 0; i < ext->curve->n; ++i) {
        float sx, sy;
        wool_curve_pt_pos(e, ext, i, &sx, &sy);
        if (fabsf((float)mx - sx) <= grab && fabsf((float)my - sy) <= grab)
            return i;
    }
    return -1;
}

/** @brief Move control point i to widget coords (mx,my), clamped. */
static inline void wool_curve_move(Entity* restrict e, int i, int mx, int my) {
    WoolCurveView* ext =e->extension;
    WCurve* c = ext->curve;
    if (!c || i < 0 || i >= c->n) return;
    const float w = (float)e->bounds.r - (float)e->bounds.l + 1.0f;
    const float h = (float)e->bounds.b - (float)e->bounds.t + 1.0f;
    float tf = ((float)mx - (float)e->bounds.l - 1.0f) / (w - 2.0f);
    float vf = ((float)e->bounds.b - 1.0f - (float)my) / (h - 2.0f);
    tf = fminf(fmaxf(tf, 0.0f), 1.0f);
    vf = fminf(fmaxf(vf, 0.0f), 1.0f);
    /* interior points keep t strictly between neighbours (sorted) */
    if (i > 0 && tf <= c->p[i - 1].t) tf = c->p[i - 1].t + 1e-4f;
    if (i < c->n - 1 && tf >= c->p[i + 1].t) tf = c->p[i + 1].t - 1e-4f;
    tf = fminf(fmaxf(tf, 0.0f), 1.0f);
    c->p[i].t = tf;
    c->p[i].v = ext->vmin + vf * (ext->vmax - ext->vmin);
    e->repaint = true;
    e->parent->parent->repaint = true;
}

static inline void wool_curve_draw(Entity* restrict entity) {
    Field* field = entity->parent->parent;
    WoolCurveView* ext =entity->extension;
    Frame* layer = field->layer[FG];
    const ltrb32u* b = &entity->bounds;
    const int32_t l = b->l, t = b->t, r = b->r, bb = b->b;
    const uint32_t w = layer->width;
    if (r < l || bb < t) { entity->repaint = false; return; }
    /* frame */
    field_frame_mark(layer, l, t, r, bb);
    for (int32_t x = l; x <= r; ++x) {
        if ((uint32_t)x < layer->width) {
            if ((uint32_t)t < layer->height) layer->data[(uint32_t)t * w + (uint32_t)x] = ext->col_frame;
            if ((uint32_t)bb < layer->height) layer->data[(uint32_t)bb * w + (uint32_t)x] = ext->col_frame;
        }
    }
    for (int32_t y = t; y <= bb; ++y) {
        if ((uint32_t)y < layer->height) {
            layer->data[(uint32_t)y * w + (uint32_t)l] = ext->col_frame;
            if ((uint32_t)r < layer->width) layer->data[(uint32_t)y * w + (uint32_t)r] = ext->col_frame;
        }
    }
    if (!ext->curve || ext->curve->n < 1) { entity->repaint = false; return; }
    /* curve polyline: sample across the inner width */
    const int iw = (int)(r - l) - 1;
    if (iw > 1) {
        float px = 0.0f, py = 0.0f;
        for (int k = 0; k <= iw; ++k) {
            const float tf = (float)k / (float)iw;
            float v = wcurve_eval(ext->curve, tf);
            float vf = ext->vmax > ext->vmin ? (v - ext->vmin) / (ext->vmax - ext->vmin) : 0.0f;
            vf = fminf(fmaxf(vf, 0.0f), 1.0f);
            const float cx = (float)l + 1.0f + tf * (float)(iw);
            const float cy = (float)bb - 1.0f - vf * (float)(bb - t - 1);
            if (k > 0) {
                /* DDA segment */
                const float dx = cx - px, dy = cy - py;
                const int steps = (int)ceilf(fmaxf(fabsf(dx), fabsf(dy))) + 1;
                for (int s2 = 0; s2 <= steps; ++s2) {
                    const int ix = (int)floorf(px + dx * ((float)s2 / (float)steps));
                    const int iy = (int)floorf(py + dy * ((float)s2 / (float)steps));
                    if (ix >= l + 1 && ix <= r - 1 && iy >= t + 1 && iy <= bb - 1 &&
                        (uint32_t)ix < layer->width && (uint32_t)iy < layer->height)
                        layer->data[(uint32_t)iy * w + (uint32_t)ix] = ext->col_line;
                }
            }
            px = cx; py = cy;
        }
    }
    /* control points: 3x3 squares */
    for (int i = 0; i < ext->curve->n; ++i) {
        float sx, sy;
        wool_curve_pt_pos(entity, ext, i, &sx, &sy);
        const uint32_t col = (ext->dragging && ext->drag_idx == i) ? ext->col_frame : ext->col_pt;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int ix = (int)sx + dx, iy = (int)sy + dy;
                if (ix >= l + 1 && ix <= r - 1 && iy >= t + 1 && iy <= bb - 1 &&
                    (uint32_t)ix < layer->width && (uint32_t)iy < layer->height)
                    layer->data[(uint32_t)iy * w + (uint32_t)ix] = col;
            }
    }
    entity->repaint = false;
}

static inline uint32_t wool_curve_register(Field* field) {
    (void)field;
    if (wool_curve_type != FIELD_SECTOR_INVALID) return wool_curve_type;
    const SectorHandlers h = {
        .create = wool_curve_create,
        .free   = wool_curve_free,
        .init   = wool_curve_init,
        .set    = nullptr,
        .draw   = wool_curve_draw,
        .scroll = nullptr,
    };
    wool_curve_type = field_register_sector(&h);
    return wool_curve_type;
}
