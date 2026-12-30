/**
 * @file src/preview_sw.h
 * @brief Wool's software preview path: z-buffered raster of the extracted
 *        scene + effect layers into a field Frame (0xRRGGBBAA), plus the
 *        blast-mesh builder. Used by --headless (PPM capture) and as the
 *        windowed fallback when the Vulkan path is unavailable
 *        (WOOL_MESH_SW=1 forces it).
 *
 * The lighting model is loom's (Lambert + Blinn-Phong PBR-lite, unshadowed
 * point lights with loom's attenuation), minus the shadow map (documented in
 * loom's README as the software path's known difference). The camera rows
 * come from src/geom.h, shared with the GPU UBO — the two paths agree by
 * construction.
 *
 * Effect overlay order (all into the same NG frame, after the opaque world):
 *   blast core mesh (opaque, emissive material 7) -> sparks (additive
 *   billboards, depth-tested) -> smoke (effects-local raymarch with soft
 *   depth fade, src-over).
 */
#pragma once

#include "field/field.h"
#include "geom.h"
#include "effect.h"
#include "smoke.h"
#include "wfield.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/** @brief Build the blast-core mesh: a UV sphere deformed by the noise volume,
 *         centred at origin, scaled by radius (z stretched by `stretch`).
 *         Small (16x10 sphere = 320 tris) — rebuilt per frame while the
 *         blast plays; cost is negligiblenext to the smoke tile. */
static inline void blast_build(WMesh* restrict m, const float origin[3], float radius,
                        float stretch, float noise_amp, uint32_t seed,
                        const NoiseVol* restrict nv) {
    m->vert_count = 0;
    m->tri_count = 0;
    m->empty = true;
    if (radius <= 1e-4f) { ++m->revision; return; }
    const int SEG = 16, RING = 10;
    /* base sphere positions on the unit sphere */
    const int nv_ = (RING + 1) * (SEG + 1);
    float* bp = (float*)malloc((size_t)nv_ * 3 * sizeof(float));
    for (int r = 0; r <= RING; ++r) {
        const float ph = (float)r / (float)RING * 3.14159265f;   /* 0..pi */
        const float sp = sinf(ph), cp = cosf(ph);
        for (int s = 0; s <= SEG; ++s) {
            const float th = (float)s / (float)SEG * 6.2831853f;
            const int i = r * (SEG + 1) + s;
            bp[i * 3 + 0] = sp * cosf(th);
            bp[i * 3 + 1] = sp * sinf(th);
            bp[i * 3 + 2] = cp;
        }
    }
    for (int r = 0; r < RING; ++r)
        for (int s = 0; s < SEG; ++s) {
            const int a = r * (SEG + 1) + s;
            const int b = a + 1;
            const int c = a + SEG + 1;
            const int d = c + 1;
            const int idx[6] = { a, c, b, b, c, d };
            WVertex q[6];
            for (int k = 0; k < 6; ++k) {
                const int i = idx[k];
                float dx = bp[i * 3], dy = bp[i * 3 + 1], dz = bp[i * 3 + 2];
                /* noise displacement along the sphere normal */
                float disp = 0.0f;
                if (nv && noise_amp > 0.0f) {
                    const float nx = dx * 2.0f, ny = dy * 2.0f, nz = dz * 2.0f;
                    const float n = wf_fbm3d(seed, nx + 7.3f, ny + 3.1f, nz + 5.7f, 3);
                    disp = (n - 0.5f) * 2.0f * noise_amp;
                }
                const float rr = radius + disp;
                WVertex* v = &q[k];
                v->px = origin[0] + dx * rr;
                v->py = origin[1] + dy * rr;
                v->pz = origin[2] + dz * rr * stretch;
                v->nx = dx; v->ny = dy; v->nz = dz;
                v->mat = 7;    /* emissive slot */
                v->nblend = 0;
                memset(v->bid, 0, sizeof v->bid);
                memset(v->bw, 0, sizeof v->bw);
            }
            WVertex* t = wmesh_reserve(m, 6);
            memcpy(t, q, 6 * sizeof(WVertex));
            m->vert_count += 6;
            m->tri_count += 2;
            m->empty = false;
        }
    free(bp);
    ++m->revision;
}

/** @brief Material id -> 0xRRGGBBAA (from the WoolMaterial table). */
static inline uint32_t wool_mat_color(const WoolMaterial mats[WOOL_MAT_MAX], uint8_t mat) {
    const WoolMaterial* m = &mats[mat < WOOL_MAT_MAX ? mat : 0];
    const uint32_t r = (uint32_t)(fminf(fmaxf(m->r, 0.0f), 1.0f) * 255.0f + 0.5f);
    const uint32_t g = (uint32_t)(fminf(fmaxf(m->g, 0.0f), 1.0f) * 255.0f + 0.5f);
    const uint32_t b = (uint32_t)(fminf(fmaxf(m->b, 0.0f), 1.0f) * 255.0f + 0.5f);
    return 0xFFu | (b << 8) | (g << 16) | (r << 24);
}

/**
 * @brief Z-buffered software raster of the scene meshes (world + blast)
 *        into @p layer, clamped to @p vb. Lighting: loom's Lambert sun +
 *        ambient + unshadowed point lights (att = I / (1 + 0.02*(d/r)^2), r=1
 *        reduces to loom's formula); emissive materials (emis > 0) are added
 *        unlit. No shadow map on this path (documented loom limitation).
 */
static inline void wool_sw_raster(const WoolCam* restrict cam, const WoolLight* restrict light,
                           const WoolPointLight* restrict points, uint32_t point_count,
                           const WoolMaterial mats[WOOL_MAT_MAX],
                           const WMesh* const* restrict meshes, uint32_t mesh_count,
                           Frame* restrict layer, const ltrb32u* restrict vb,
                           float* restrict zbuf, bool clear_z) {
    const uint32_t fw = layer->width, fh = layer->height;
    const int32_t cl = vb ? (int32_t)vb->l : 0;
    const int32_t cr = vb ? (int32_t)vb->r : (int32_t)fw - 1;
    const int32_t ct = vb ? (int32_t)vb->t : 0;
    const int32_t cb2 = vb ? (int32_t)vb->b : (int32_t)fh - 1;
    if (clear_z)
        for (uint32_t i = 0; i < fw * fh; ++i) zbuf[i] = -1e30f;
    const float amb = light->ambient;
    const float lx = light->dx, ly = light->dy, lz = light->dz;

    for (uint32_t mi = 0; mi < mesh_count; ++mi) {
        const WMesh* m = meshes[mi];
        for (uint32_t i = 0; i + 2 < m->vert_count; i += 3) {
            float sx[3], sy[3], t[3];
            wool_cam_project(cam, m->v[i].px,     m->v[i].py,     m->v[i].pz,     &sx[0], &sy[0], &t[0]);
            wool_cam_project(cam, m->v[i + 1].px, m->v[i + 1].py, m->v[i + 1].pz, &sx[1], &sy[1], &t[1]);
            wool_cam_project(cam, m->v[i + 2].px, m->v[i + 2].py, m->v[i + 2].pz, &sx[2], &sy[2], &t[2]);
            int x0 = (int)ceilf(fminf(sx[0], fminf(sx[1], sx[2])));
            int x1 = (int)floorf(fmaxf(sx[0], fmaxf(sx[1], sx[2])));
            int y0 = (int)ceilf(fminf(sy[0], fminf(sy[1], sy[2])));
            int y1 = (int)floorf(fmaxf(sy[0], fmaxf(sy[1], sy[2])));
            if (x0 < cl) x0 = cl;
            if (y0 < ct) y0 = ct;
            if (x1 > cr) x1 = cr;
            if (y1 > cb2) y1 = cb2;
            if (x1 >= (int)fw) x1 = (int)fw - 1;
            if (y1 >= (int)fh) y1 = (int)fh - 1;
            if (x0 > x1 || y0 > y1) continue;
            const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (fabsf(area) < 1e-9f) continue;
            const float inv_area = -1.0f / area;
            const WVertex* nv = &m->v[i];
            const float ndl = fmaxf(0.0f, nv->nx * lx + nv->ny * ly + nv->nz * lz);
            const float sun = fminf(1.0f, amb + (1.0f - amb) * ndl * light->intensity);
            const uint8_t mat = (uint8_t)(nv->mat < WOOL_MAT_MAX ? nv->mat : 0);
            const WoolMaterial* mp = &mats[mat];
            uint32_t base = wool_mat_color(mats, mat);
            float r = ((base >> 24) & 0xFF) * sun;
            float g = ((base >> 16) & 0xFF) * sun;
            float b = ((base >> 8) & 0xFF) * sun;
            for (uint32_t pi = 0; pi < point_count && pi < WOOL_MAX_POINT_LIGHTS; ++pi) {
                const WoolPointLight* pl = &points[pi];
                const float tx = pl->x - nv->px, ty = pl->y - nv->py, tz = pl->z - nv->pz;
                const float d = sqrtf(tx * tx + ty * ty + tz * tz);
                /* radius r scales the attenuation: I / (1 + 0.02*(d/r)^2);
                 * r = 1 is exactly loom's formula */
                const float rad = pl->radius > 1e-3f ? pl->radius : 1.0f;
                const float att = pl->intensity / (1.0f + 0.02f * d * d / (rad * rad));
                const float pd = fmaxf(0.0f, (nv->nx * tx + nv->ny * ty + nv->nz * tz) / fmaxf(d, 1e-4f));
                r += ((base >> 24) & 0xFF) * pl->r * pd * att;
                g += ((base >> 16) & 0xFF) * pl->g * pd * att;
                b += ((base >> 8) & 0xFF) * pl->b * pd * att;
            }
            /* emissive materials are added unlit (blast core) */
            if (mp->emis > 0.0f) {
                r += mp->r * 255.0f * mp->emis;
                g += mp->g * 255.0f * mp->emis;
                b += mp->b * 255.0f * mp->emis;
            }
            if (r > 255.0f) r = 255.0f;
            if (g > 255.0f) g = 255.0f;
            if (b > 255.0f) b = 255.0f;
            const uint32_t col = 0xFFu | ((uint32_t)b << 8) | ((uint32_t)g << 16) | ((uint32_t)r << 24);

            for (int32_t y = y0; y <= y1; ++y) {
                float* restrict zrow = zbuf + (size_t)y * fw;
                uint32_t* restrict prow = layer->data + (size_t)y * fw;
                for (int32_t x = x0; x <= x1; ++x) {
                    const float w0 = ((float)x - sx[1]) * (sy[2] - sy[1]) - (sx[2] - sx[1]) * ((float)y - sy[1]);
                    const float w1 = ((float)x - sx[2]) * (sy[0] - sy[2]) - (sx[0] - sx[2]) * ((float)y - sy[2]);
                    const float w2 = ((float)x - sx[0]) * (sy[1] - sy[0]) - (sx[1] - sx[0]) * ((float)y - sy[0]);
                    const float b0 = w0 * inv_area, b1 = w1 * inv_area, b2 = w2 * inv_area;
                    if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f) continue;
                    const float depth = b0 * t[0] + b1 * t[1] + b2 * t[2];
                    if (depth <= zrow[x]) continue;
                    zrow[x] = depth;
                    prow[x] = col;
                }
            }
        }
    }
    field_frame_mark(layer, 0, 0, (int32_t)fw - 1, (int32_t)fh - 1);
}

/** @brief Draw the spark layer (additive soft billboards, depth-tested)
 *         into the frame. Spark positions are computed here with the SAME
 *         formula as the GPU vertex shader (p += v*t, -0.5*g*t^2 on z). */
static inline void wool_sw_sparks(const WoolCam* restrict cam, const Effect* restrict fx,
                           const EffectPlay* restrict play, const WSpark* restrict sparks,
                           Frame* restrict layer, const ltrb32u* restrict vb,
                           const float* restrict zbuf) {
    if (!fx->sparks.enabled || !play->active || play->t > fx->sparks.lifetime) return;
    const uint32_t fw = layer->width, fh = layer->height;
    const int32_t cl = vb ? (int32_t)vb->l : 0, cr = vb ? (int32_t)vb->r : (int32_t)fw - 1;
    const int32_t ct = vb ? (int32_t)vb->t : 0, cb = vb ? (int32_t)vb->b : (int32_t)fh - 1;
    const float fade = fmaxf(0.0f, 1.0f - play->t / fx->sparks.lifetime);
    for (uint32_t i = 0; i < fx->sparks.count; ++i) {
        float p[3];
        effect_spark_pos_at(fx, &sparks[i], play->t, p);
        float sx, sy, st;
        wool_cam_project(cam, p[0], p[1], p[2], &sx, &sy, &st);
        const int ix = (int)sx, iy = (int)sy;
        if (ix < cl || ix > cr || iy < ct || iy > cb) continue;
        if (ix < 0 || iy < 0 || (uint32_t)ix >= fw || (uint32_t)iy >= fh) continue;
        /* depth test against the opaque z-buffer */
        if (st <= zbuf[(size_t)iy * fw + (uint32_t)ix]) continue;
        /* billboard radius in pixels: world size * zoom * HS (approx) */
        const float pr = sparks[i].size * fade * cam->wz * VP_HS;
        const int rad = (int)ceilf(pr);
        if (rad < 1) continue;
        const float sr = fx->sparks.r * 255.0f * fade;
        const float sg = fx->sparks.g * 255.0f * fade;
        const float sb = fx->sparks.b * 255.0f * fade;
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                const float rr = sqrtf((float)(dx * dx + dy * dy)) / pr;
                if (rr > 1.0f) continue;
                const float fall = 1.0f - rr * rr;      /* soft round falloff */
                const int px = ix + dx, py = iy + dy;
                if (px < cl || px > cr || py < ct || py > cb) continue;
                if (px < 0 || py < 0 || (uint32_t)px >= fw || (uint32_t)py >= fh) continue;
                const uint32_t pi = (uint32_t)py * fw + (uint32_t)px;
                const uint32_t c0 = layer->data[pi];
                float r = (float)((c0 >> 24) & 0xFF) + sr * fall;
                float g = (float)((c0 >> 16) & 0xFF) + sg * fall;
                float b = (float)((c0 >> 8) & 0xFF) + sb * fall;
                if (r > 255.0f) r = 255.0f;
                if (g > 255.0f) g = 255.0f;
                if (b > 255.0f) b = 255.0f;
                layer->data[pi] = 0xFFu | ((uint32_t)b << 8) | ((uint32_t)g << 16) | ((uint32_t)r << 24);
            }
    }
    field_frame_mark(layer, cl, ct, cr, cb);
}
