/**
 * @file src/wool.h
 * @brief wool — standalone effect-authoring tool for loom (fieldeffects/loom).
 *
 * One window: a fixed orthographic isometric viewport (identical projection
 * math to loom) showing a small generated test scene (loom-style fractal
 * value noise terrain, switchable), plus the effect rack
 * (s7-declared panels) on the left. TRIGGER (or a click in the viewport)
 * plays the authored effect at the picked surface point.
 *
 * Header-only, single-translation-unit style: src/wool_app.h (run loop +
 * headless) includes this header, which includes the rest of the src headers.
 * See src/wool_app.h for modes and debug hooks.
 */
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL3/SDL.h>
#if defined(WOOL_RENDERER_VULKAN)
    #include <SDL3/SDL_vulkan.h>
#endif

#include "prof.h"
#include "field/field.h"
#include "field/field_s7.h"
#include "field/backend/renderer_window.h"
#if defined(WOOL_RENDERER_VULKAN)
    #include "field/backend/vulkan_backend.h"
#elif defined(WOOL_RENDERER_OPENGL)
    #include "field/backend/opengl_backend.h"
#endif

#include "geom.h"
#include "wmesh.h"
#include "wfield.h"
#include "effect.h"
#include "smoke.h"
#include "viewport.h"
#include "field/plugins/envelope.h"   /* ST_ENVELOPE curve widget (field plugin) */
#include "svg_icon.h"                 /* SVG icon rasterizer (nanosvg) for the sidebar toggles */

/** @brief Host-side binding between one envelope widget and one Effect curve.
 *         The field plugin owns the points (normalised) and the drag; the host
 *         maps v fractions affinely onto [vmin, vmax] when writing back. */
typedef struct WoolEnvBind {
    Entity* e;        ///< the ST_ENVELOPE entity (null until init.scm read-back)
    WCurve* c;        ///< the Effect curve being edited
    float   vmin, vmax; ///< value range for the v-fraction mapping
} WoolEnvBind;

/** @brief Sector type id of the envelope plugin (field_plugin_envelope_register). */
static uint32_t wool_env_type = FIELD_SECTOR_INVALID;
/* Host-side renderer layer slots (same map as loom's editor.h). Defined before
 * preview_gpu.h, which uses R_LAYER_SN for the SN-stencil clip textures. */
enum { R_LAYER_BG = 0, R_LAYER_NG, R_LAYER_FG, R_LAYER_TL, R_LAYER_ST, R_LAYER_SN };

#include "preview_sw.h"
#if defined(WOOL_RENDERER_VULKAN)
    #include "preview_gpu.h"
#endif

#define WOOL_WIDTH  1280
#define WOOL_HEIGHT 1080   /* grew with the v2 NS solver rows in the SMOKE panel */

/* --- #embed'ed s7 layout scripts --------------------------------------------- */
static const char wool_common_scm[] = {
    #embed "common.scm"
    , 0
};
static const char wool_tuning_scm[] = {
    #embed "tuning.scm"
    , 0
};
static const char wool_palette_scm[] = {
    #embed "palette.scm"
    , 0
};
static const char wool_viewport_scm[] = {
    #embed "viewport.scm"
    , 0
};
static const char wool_sidebar_scm[] = {
    #embed "sidebar.scm"
    , 0
};
static const char wool_stats_scm[] = {
    #embed "stats.scm"
    , 0
};
static const char wool_scene_scm[] = {
    #embed "scene.scm"
    , 0
};
static const char wool_fxlight_scm[] = {
    #embed "fxlight.scm"
    , 0
};
static const char wool_fxblast_scm[] = {
    #embed "fxblast.scm"
    , 0
};
static const char wool_fxsparks_scm[] = {
    #embed "fxsparks.scm"
    , 0
};
static const char wool_fxsmoke_scm[] = {
    #embed "fxsmoke.scm"
    , 0
};
static const char wool_placeholder_scm[] = {
    #embed "placeholder.scm"
    , 0
};
static const char wool_init_scm[] = {
    #embed "init.scm"
    , 0
};

/* Sidebar toggle icons: the SVG sources from assets/UI/icons are #embed'ed,
 * so the icons render even with no asset files on disk (the .svg files remain
 * the source of truth — re-exporting an icon is a recompile). The host looks
 * them up by basename ("mountain", "graph", …); see wool_icons_svg.
 * mountain.svg + graph.svg are taken from loom's assets/ui/icons. */
static const char wool_icon_mountain_svg[] = {
    #embed "../assets/UI/icons/mountain.svg"
    , 0
};
static const char wool_icon_light_svg[] = {
    #embed "../assets/UI/icons/light.svg"
    , 0
};
static const char wool_icon_blast_svg[] = {
    #embed "../assets/UI/icons/blast.svg"
    , 0
};
static const char wool_icon_sparks_svg[] = {
    #embed "../assets/UI/icons/sparks.svg"
    , 0
};
static const char wool_icon_smoke_svg[] = {
    #embed "../assets/UI/icons/smoke.svg"
    , 0
};
static const char wool_icon_graph_svg[] = {
    #embed "../assets/UI/icons/graph.svg"
    , 0
};
static const struct { const char* name; const char* data; } wool_icons_svg[] = {
    { "mountain", wool_icon_mountain_svg },   /* SCENE toggle */
    { "light",    wool_icon_light_svg    },
    { "blast",    wool_icon_blast_svg    },
    { "sparks",   wool_icon_sparks_svg   },
    { "smoke",    wool_icon_smoke_svg    },
    { "graph",    wool_icon_graph_svg    },   /* STATS toggle */
};

/* --- the app ------------------------------------------------------------------ */

typedef struct {
    SDL_Window* window;
    Field* field;
    s7_scheme* s7;
    RendererContext renderer;
    bool quit;
    bool input_dirty;
    uint32_t pending_w, pending_h;

    /* nodes + entities read back from init.scm */
    Node* viewport_node;
    Node* sidebar_node;
    Node* stats_node, *scene_node, *light_node, *blast_node, *sparks_node, *smoke_node, *placeholder_node;
    Entity* viewport;
    Entity* fps_box;
    Entity* stats_box;
    Entity* sb[6];                 /* sidebar toggles: scene, light, blast, sparks, smoke, stats */
    Entity* sc_seed, *sc_regen, *sc_trig, *sc_save, *sc_load, *sc_terrain, *sc_name, *sc_retrig;
    Entity* sc_play, *sc_loop, *sc_time;   /* timeline: PLAY/PAUSE, LOOP, T scrub */
    Entity* lt_en, *lt_r, *lt_g, *lt_b, *lt_int_curve, *lt_radius, *lt_ox, *lt_oy, *lt_oz, *lt_life;
    Entity* lt_cr_curve, *lt_cg_curve, *lt_cb_curve;   /* light colour ramp */
    Entity* bl_en, *bl_rad_curve, *bl_rise_curve, *bl_noise, *bl_seed, *bl_stretch, *bl_r, *bl_g, *bl_b, *bl_life;
    Entity* sp_en, *sp_count, *sp_life, *sp_spd_curve, *sp_grav, *sp_size, *sp_seed, *sp_r, *sp_g, *sp_b;
    Entity* sm_en, *sm_life, *sm_emi_curve, *sm_buoy, *sm_diss, *sm_exp, *sm_scale, *sm_grid, *sm_steps, *sm_seed, *sm_r, *sm_g, *sm_b;
    Entity* sm_solver, *sm_iter, *sm_vort, *sm_temp, *sm_obst, *sm_mode, *sm_pert, *sm_pseed, *sm_hoten, *sm_hotr, *sm_hotg, *sm_hotb;
    bool trig_was, regen_was, save_was, load_was, play_was;
    float tl_last, tl_pushed;     /* timeline scrub bookkeeping (T slider) */

    /* envelope widgets (field plugin owns the drag; host only maps values) */
    WoolEnvBind env[8];            /* light.intensity/cr/cg/cb, blast.radius/rise,
                                    * sparks.speed, smoke.emission */

    /* scene */
    WField world;
    WMesh  world_mesh;
    WoolAabb world_aabb;
    WFTerrainParams tg;
    bool   terrain_on;          /* TERRAIN toggle (scene panel); default OFF */
    NoiseVol noise;
    char   noise_path[512];
    uint32_t noise_seed, noise_res;
    WoolLight light;
    WoolPointLight points[WOOL_MAX_POINT_LIGHTS];
    uint32_t point_count;
    WoolMaterial mats[WOOL_MAT_MAX];
    uint64_t scene_rev;

    /* effect */
    Effect fx;
    EffectPlay play;
    bool retrig;        /* RETRIGGER toggle: ON (default) = a new trigger replaces the
                         * playing effect; OFF = a click while one is playing is ignored
                         * (single-instance build — the old effect keeps playing) */
    SmokeTile smoke;
    bool smoke_inited;
    uint64_t smoke_solids_rev;  /* scene_rev the solid mask was built for */
    float sim_acc;              /* fixed-step accumulator (perf pass: 30 Hz) */
    bool sim_on_gpu;            /* the NS sim is being stepped on GPU compute this
                                 * session (else the CPU tile holds the state) */
    double gpu_mass;            /* cached GPU stats read — refreshed once per frame
                                 * right AFTER renderer_begin_frame's fence wait, so
                                 * the read is reliable; reading the host-visible
                                 * stats buffer mid-frame races the compute writes
                                 * and returned 0 on some frames, which made
                                 * smoke_alive (and so the smoke pass) flap */
    bool smoke_alive;           /* density > fade threshold: render + keep stepping
                                 * (the fade-out after the emission lifetime) */
    float smoke_alpha;          /* envelope-driven opacity in [0,1]; the smoke pass
                                 * scales extinction/emission by it, so the envelope
                                 * end point (default 0) fades the smoke to alpha==0 */
    WSpark* sparks;
    uint32_t spark_cap;
    WMesh blast_mesh;
    char  effects_dir[1024];
    char  effect_name[64];

    /* software path scratch */
    float* zbuf;

#if defined(WOOL_RENDERER_VULKAN)
    PreviewGpu gpu;
    bool use_gpu;
#endif
} Wool;

static Wool* g_sw_wool = nullptr;   /* the sw overlay hook's app pointer */

/* --- small helpers ------------------------------------------------------------ */

static inline double wool_now(void) {
    return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

/** @brief Directory of the running executable (trailing slash kept). */
static inline void wool_exe_dir(char* restrict buf, size_t cap) {
    buf[0] = '\0';
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(nullptr, buf, (DWORD)cap);
    size_t len = (n > 0 && n < cap) ? (size_t)n : 0;
    while (len > 0 && buf[len - 1] != '\\' && buf[len - 1] != '/') --len;
    buf[len] = '\0';
#else
    const ssize_t r = readlink("/proc/self/exe", buf, cap - 1);
    if (r > 0) {
        buf[r] = '\0';
        size_t len = (size_t)r;
        while (len > 0 && buf[len - 1] != '/') --len;
        buf[len] = '\0';
    }
#endif
}

[[nodiscard]] static uint32_t wool_s7_uid(const Wool* restrict ed, const char* name) {
    s7_pointer v = s7_name_to_value(ed->s7, name);
    return s7_is_integer(v) ? (uint32_t)s7_integer(v) : 0;
}
[[nodiscard]] static float wool_s7_float(s7_scheme* s7, const char* name, float def) {
    s7_pointer v = s7_name_to_value(s7, name);
    return (s7_is_real(v) || s7_is_integer(v)) ? (float)s7_real(v) : def;
}
[[nodiscard]] static uint32_t wool_s7_color(s7_scheme* s7, const char* name, uint32_t def) {
    s7_pointer v = s7_name_to_value(s7, name);
    return s7_is_integer(v) ? (uint32_t)s7_integer(v) : def;
}
[[nodiscard]] static long wool_s7_int(s7_scheme* s7, const char* name, long def) {
    s7_pointer v = s7_name_to_value(s7, name);
    if (s7_is_integer(v)) return s7_integer(v);
    if (s7_is_real(v)) return (long)s7_real(v);
    return def;
}
[[nodiscard]] static const char* wool_s7_str(s7_scheme* s7, const char* name, const char* def) {
    s7_pointer v = s7_name_to_value(s7, name);
    return s7_is_string(v) ? s7_string(v) : def;
}

static inline void wool_read_tuning(Wool* restrict ed) {
    s7_scheme* s7 = ed->s7;
    s7_pointer sun = s7_name_to_value(s7, "wool-sun");
    if (s7_is_list(s7, sun) && s7_list_length(s7, sun) >= 3) {
        ed->light.dx = (float)s7_real(s7_list_ref(s7, sun, 0));
        ed->light.dy = (float)s7_real(s7_list_ref(s7, sun, 1));
        ed->light.dz = (float)s7_real(s7_list_ref(s7, sun, 2));
        const float l = sqrtf(ed->light.dx * ed->light.dx + ed->light.dy * ed->light.dy +
                              ed->light.dz * ed->light.dz);
        if (l > 1e-6f) { ed->light.dx /= l; ed->light.dy /= l; ed->light.dz /= l; }
    }
    ed->light.ambient = wool_s7_float(s7, "wool-ambient", ed->light.ambient);
    ed->light.intensity = wool_s7_float(s7, "wool-sun-intensity", ed->light.intensity);
    /* scene point light (slot 0): (x y z r g b intensity) */
    s7_pointer pt = s7_name_to_value(s7, "wool-point");
    if (s7_is_list(s7, pt) && s7_list_length(s7, pt) >= 7) {
        WoolPointLight* p = &ed->points[0];
        p->x = (float)s7_real(s7_list_ref(s7, pt, 0));
        p->y = (float)s7_real(s7_list_ref(s7, pt, 1));
        p->z = (float)s7_real(s7_list_ref(s7, pt, 2));
        p->r = (float)s7_real(s7_list_ref(s7, pt, 3));
        p->g = (float)s7_real(s7_list_ref(s7, pt, 4));
        p->b = (float)s7_real(s7_list_ref(s7, pt, 5));
        p->intensity = (float)s7_real(s7_list_ref(s7, pt, 6));
        p->radius = 1.0f;
        ed->point_count = 1;
    }
    /* materials table */
    wool_materials_default(ed->mats);
    s7_pointer mt = s7_name_to_value(s7, "wool-materials");
    if (s7_is_list(s7, mt)) {
        const s7_int n = s7_list_length(s7, mt);
        for (s7_int i = 0; i < n && i < WOOL_MAT_MAX; ++i) {
            s7_pointer row = s7_list_ref(s7, mt, i);
            if (!s7_is_list(s7, row) || s7_list_length(s7, row) < 7) continue;
            const int id = (int)s7_integer(s7_list_ref(s7, row, 0));
            if (id < 0 || id >= WOOL_MAT_MAX) continue;
            WoolMaterial* m = &ed->mats[id];
            m->r = (float)s7_real(s7_list_ref(s7, row, 1));
            m->g = (float)s7_real(s7_list_ref(s7, row, 2));
            m->b = (float)s7_real(s7_list_ref(s7, row, 3));
            m->rough = (float)s7_real(s7_list_ref(s7, row, 4));
            m->metal = (float)s7_real(s7_list_ref(s7, row, 5));
            m->emis = (float)s7_real(s7_list_ref(s7, row, 6));
        }
    }
    /* scene params */
    ed->tg.size_x = (uint32_t)wool_s7_int(s7, "wool-scene-size-x", 96);
    ed->tg.size_y = (uint32_t)wool_s7_int(s7, "wool-scene-size-y", 96);
    ed->tg.max_height = wool_s7_float(s7, "wool-scene-maxh", 14);
    ed->tg.feature = wool_s7_float(s7, "wool-scene-feature", 18);
    ed->tg.seed = (uint32_t)wool_s7_int(s7, "wool-scene-seed", 20260101);
    ed->tg.rocks = (uint32_t)wool_s7_int(s7, "wool-scene-rocks", 8);
    ed->tg.material = 1;
    ed->terrain_on = wool_s7_float(s7, "wool-terrain-on", 0) != 0.0f;
    ed->retrig = wool_s7_float(s7, "wool-retrig", 1) != 0.0f;   /* RETRIGGER default ON */
    ed->noise_seed = (uint32_t)wool_s7_int(s7, "wool-noise-seed", 4242);
    ed->noise_res = (uint32_t)wool_s7_float(s7, "wool-noise-res", 64u);
    snprintf(ed->noise_path, sizeof ed->noise_path, "%s", wool_s7_str(s7, "wool-noise-path", "assets/noise3d"));
    snprintf(ed->effect_name, sizeof ed->effect_name, "%s", wool_s7_str(s7, "wool-effect-name", "explosion_corrosive"));
    const char* env_name = getenv("WOOL_EFFECT");
    if (env_name && env_name[0]) snprintf(ed->effect_name, sizeof ed->effect_name, "%s", env_name);
    char exedir[1024];
    wool_exe_dir(exedir, sizeof exedir);
    snprintf(ed->effects_dir, sizeof ed->effects_dir, "%seffects", exedir);
}

static inline void wool_read_palette(Wool* restrict ed) {
    s7_scheme* s7 = ed->s7;
    wool_viewport_set_palette(
        wool_s7_color(s7, "pal-wool-bg", vp_col_background),
        wool_s7_color(s7, "pal-grid",  vp_col_grid),
        wool_s7_color(s7, "pal-green",  vp_col_highlight),
        wool_s7_color(s7, "pal-accent", vp_col_marker));
    /* envelope widget colours: line AND points are pal-envelope (546E7A),
     * the border is pal-border — set through the plugin's colour API */
    const uint32_t col_env = wool_s7_color(s7, "pal-envelope", 0x546E7AFF);
    const uint32_t col_frame = wool_s7_color(s7, "pal-border", 0x2A373EFF);
    for (uint32_t n = 1; n < ed->field->nodes; ++n) {
        Node* node = &ed->field->node[n];
        for (uint32_t i = 0; i < node->entities; ++i) {
            Entity* e = &node->at[i];
            if (e->type != wool_env_type) continue;
            field_env_set_colours(e, col_env, col_env, col_frame);
        }
    }
}

/* --- envelope widget <-> Effect curve sync -------------------------------------- */

/** @brief Push one Effect curve into its envelope widget as normalised points. */
static inline void wool_env_push(Wool* restrict ed, int i) {
    if (i < 0 || i >= 8) return;
    WoolEnvBind* b = &ed->env[i];
    if (!b->e || !b->c) return;
    const WCurve* c = b->c;
    float tv[FIELD_ENV_MAX_POINTS * 2];
    const uint32_t n = c->n > 0 ? (uint32_t)c->n : 1;
    for (uint32_t k = 0; k < n && k < FIELD_ENV_MAX_POINTS; ++k) {
        tv[2 * k]     = c->p[k].t;
        tv[2 * k + 1] = b->vmax > b->vmin
                        ? fminf(fmaxf((c->p[k].v - b->vmin) / (b->vmax - b->vmin), 0.0f), 1.0f)
                        : 0.0f;
    }
    field_env_set_points(b->e, tv, n > FIELD_ENV_MAX_POINTS ? FIELD_ENV_MAX_POINTS : n);
}

static inline void wool_env_push_all(Wool* restrict ed) {
    for (int i = 0; i < 8; ++i) wool_env_push(ed, i);
}

/** @brief Plugin change hook: a control point was dragged — write the normalised
 *         points back into the Effect curve (affine v mapping) and bump the fx
 *         revision so the preview re-evaluates. */
static inline void wool_env_changed(Entity* restrict e, void* user) {
    WoolEnvBind* b = (WoolEnvBind*)user;
    if (!b || !b->c || !e) return;
    float tv[FIELD_ENV_MAX_POINTS * 2];
    uint32_t n = 0;
    field_env_get_points(e, tv, &n);
    if (n > WOOL_CURVE_MAX) n = WOOL_CURVE_MAX;
    for (uint32_t k = 0; k < n; ++k) {
        b->c->p[k].t = tv[2 * k];
        b->c->p[k].v = b->vmin + tv[2 * k + 1] * (b->vmax - b->vmin);
    }
    b->c->n = (int)n;
    ++wool_viewport_fx_gen;
}

/* --- sidebar toggle icons ------------------------------------------------------- */

static Sprite g_sb_spr[6];       ///< one 2-frame sprite per sidebar toggle
static bool   g_sb_spr_ok[6];
static bool   g_sb_spr_icon[6];

/** @brief Build one 2-frame side×side sprite for a sidebar toggle: widget
 *  bg + border in both frames, plus the glyph. Glyph = the icon's SVG
 *  (wool_icons_svg, #embed'ed; the on-disk assets/UI/icons/<name>.svg next to
 *  the exe is the fallback), rasterized at exactly side×side so it fills the
 *  frame with the icon's own proportions (the sprite is 2 px smaller than the
 *  button and drawn centred in it). The glyph is tinted per frame — OFF with
 *  tint_off (pal-icon-dim), ON with tint_on (pal-gray): the icons are
 *  single-colour on transparent, so RGB is replaced by the tint, alpha kept —
 *  blitted into BOTH frames. Last fallback: procedural filled circle in the
 *  on-frame. */
static void wool_sidebar_build_sprite(Sprite* restrict spr, bool* restrict icon_used,
                                      const char* restrict icon_name, uint32_t side,
                                      uint32_t tint_off, uint32_t tint_on) {
    spr->data = (Frame*)calloc(2, sizeof(Frame));
    spr->width = side;
    spr->height = side;
    spr->nframes = 2;
    for (uint32_t f = 0; f < 2; ++f) {
        Frame* fr = &spr->data[f];
        field_frame_init(fr, side, side);
        field_draw_ltrb_f(fr, &(ltrb32u){ 0, 0, side, side }, BUTTONS);
        field_draw_ltrb_o(fr, &(ltrb32u){ 0, 0, side, side }, BORDER);
    }
    /* 1) embedded SVG (#embed'ed at compile time — works with no assets on disk) */
    uint8_t* glyph = nullptr;
    char used[256] = { 0 };
    for (size_t i = 0; i < sizeof(wool_icons_svg) / sizeof(wool_icons_svg[0]); ++i)
        if (strcmp(wool_icons_svg[i].name, icon_name) == 0) {
            glyph = svg_icon_parse_rgba(wool_icons_svg[i].data, side);
            if (glyph) snprintf(used, sizeof used, "embedded:%s.svg", icon_name);
            break;
        }
    /* 2) on-disk SVG next to the executable (assets/ is copied there at build) */
    if (!glyph) {
        char exedir[1024];
        wool_exe_dir(exedir, sizeof exedir);
        char path[1200];
        snprintf(path, sizeof path, "%sassets/UI/icons/%s.svg", exedir, icon_name);
        glyph = svg_icon_load_rgba(path, side);
        if (glyph) snprintf(used, sizeof used, "%s", path);
    }
    if (glyph) {
        for (uint32_t f = 0; f < 2; ++f) {
            const uint32_t tint = (f == 0 ? tint_off : tint_on) >> 8;   /* 0xRRGGBBAA -> rgb */
            const uint32_t tr = (tint >> 16) & 0xFF, tg = (tint >> 8) & 0xFF, tb = tint & 0xFF;
            for (uint32_t gy = 0; gy < side; ++gy)
                for (uint32_t gx = 0; gx < side; ++gx) {
                    const uint8_t* p = glyph + ((size_t)gy * side + gx) * 4;
                    if (p[3])   /* tint: replace the icon's black rgb, keep its alpha */
                        field_frame_set(&spr->data[f], gx, gy,
                            (uint32_t)p[3] |
                            ((uint32_t)tb << 8) |
                            ((uint32_t)tg << 16) |
                            ((uint32_t)tr << 24));
                }
        }
        *icon_used = true;
        WOOL_ERR("[wool] sidebar: icon %s -> %ux%u sprite, off tint %06x / on tint %06x\n",
                 used[0] ? used : "?", side, side, tint_off >> 8, tint_on >> 8);
        free(glyph);
    } else {
        const int32_t c = (int32_t)side / 2, r = (int32_t)side / 2 - 2;
        for (int32_t dy = -r; dy <= r; ++dy)
            for (int32_t dx = -r; dx <= r; ++dx)
                if (dx * dx + dy * dy <= r * r)
                    field_frame_set(&spr->data[1],
                                    (uint32_t)(c + dx), (uint32_t)(c + dy), ACCENT);
    }
}

/** @brief Attach one icon sprite per sidebar toggle (scene, light, blast,
 *         sparks, smoke, stats). Call once after the init.scm handles are
 *         read back and BEFORE the first frame is drawn — ST_SPRITE_CHECKBOX
 *         dereferences the sprite in its draw handler, so it must never be
 *         null once the entity exists. */
static void wool_sidebar_attach_sprite(Wool* restrict ed) {
    if (g_sb_spr_ok[0] || !ed->sb[0]) return;
    const uint32_t sbw = wool_s7_uid(ed, "sidebar-width");
    const uint32_t btn = sbw >= 4 ? sbw - 4 : 0;      /* the checkbox (button) side */
    uint32_t side = btn >= 18 ? btn - 2 : btn;         /* icon = button - 2 px, centred on draw */
    if (side < 8) side = 8;                          /* never leave the sprite null */
    /* tints from the palette: ON = pal-gray (field enum GRAY), OFF (dimmed) =
     * pal-icon-dim — read back from palette.scm */
    const uint32_t tint_off = wool_s7_color(ed->s7, "pal-icon-dim", 0x3A4E58FFu);
    const uint32_t tint_on = (uint32_t)GRAY;
    /* one sprite per toggle, icon by name */
    const struct { Entity* box; const char* icon; } icons[6] = {
        { ed->sb[0], "mountain" },   /* SCENE */
        { ed->sb[1], "light"    },
        { ed->sb[2], "blast"    },
        { ed->sb[3], "sparks"   },
        { ed->sb[4], "smoke"    },
        { ed->sb[5], "graph"    },   /* STATS */
    };
    for (int i = 0; i < 6; ++i) {
        if (!icons[i].box) continue;
        wool_sidebar_build_sprite(&g_sb_spr[i], &g_sb_spr_icon[i],
                                  icons[i].icon, side, tint_off, tint_on);
        ((Checkbox*)icons[i].box->extension)->sprite = &g_sb_spr[i];
        icons[i].box->repaint = true;
        g_sb_spr_ok[i] = true;
    }
}

static void wool_sidebar_free_sprite(void) {
    for (int i = 0; i < 6; ++i) {
        if (!g_sb_spr_ok[i]) continue;
        for (uint32_t f = 0; f < g_sb_spr[i].nframes; ++f)
            field_frame_flush(&g_sb_spr[i].data[f]);
        free(g_sb_spr[i].data);
        g_sb_spr[i].data = nullptr;
        g_sb_spr_ok[i] = false;
        g_sb_spr_icon[i] = false;
    }
}


/* --- UI build ------------------------------------------------------------------ */

static inline void wool_build_ui(Wool* restrict ed, uint32_t w, uint32_t h) {
    WOOL_ERR("[wool] build_ui: field\n");
    Field* f = fieldCreateField(0, 0, w, h, 16, ROOT);
    ed->field = f;
    const uint32_t vp_type = wool_viewport_register(f);
    wool_env_type = field_plugin_envelope_register(f);

    WOOL_ERR("[wool] build_ui: s7\n");
    s7_scheme* s7 = s7_init();
    ed->s7 = s7;
    field_s7_bind(s7, f);
    field_plugin_envelope_s7_bind(s7);   /* defines ST_ENVELOPE */
    s7_define_variable(s7, "ST_VIEWPORT", s7_make_integer(s7, (s7_int)vp_type));
    s7_define_variable(s7, "*wool-width*", s7_make_integer(s7, (s7_int)w));
    s7_define_variable(s7, "*wool-height*", s7_make_integer(s7, (s7_int)h));

    static const struct { const char* name; const char* src; s7_int bytes; } scm_files[] = {
        { "src/common.scm",      wool_common_scm,       (s7_int)(sizeof(wool_common_scm) - 1)       },
        { "src/tuning.scm",      wool_tuning_scm,       (s7_int)(sizeof(wool_tuning_scm) - 1)       },
        { "src/palette.scm",     wool_palette_scm,      (s7_int)(sizeof(wool_palette_scm) - 1)      },
        { "src/viewport.scm",    wool_viewport_scm,      (s7_int)(sizeof(wool_viewport_scm) - 1)      },
        { "src/sidebar.scm",   wool_sidebar_scm,       (s7_int)(sizeof(wool_sidebar_scm) - 1)      },
        { "src/stats.scm",      wool_stats_scm,        (s7_int)(sizeof(wool_stats_scm) - 1)       },
        { "src/scene.scm",      wool_scene_scm,         (s7_int)(sizeof(wool_scene_scm) - 1)       },
        { "src/fxlight.scm",    wool_fxlight_scm,       (s7_int)(sizeof(wool_fxlight_scm) - 1)     },
        { "src/fxblast.scm",    wool_fxblast_scm,       (s7_int)(sizeof(wool_fxblast_scm) - 1)     },
        { "src/fxsparks.scm",   wool_fxsparks_scm,      (s7_int)(sizeof(wool_fxsparks_scm) - 1)     },
        { "src/fxsmoke.scm",    wool_fxsmoke_scm,       (s7_int)(sizeof(wool_fxsmoke_scm) - 1)     },
        { "src/placeholder.scm", wool_placeholder_scm, (s7_int)(sizeof(wool_placeholder_scm) - 1) },
        { "src/init.scm",       wool_init_scm,          (s7_int)(sizeof(wool_init_scm) - 1)       },
    };
    for (size_t i = 0; i < sizeof(scm_files) / sizeof(scm_files[0]); ++i) {
        WOOL_ERR("[wool] loading %s (%lld bytes)\n", scm_files[i].name, (long long)scm_files[i].bytes);
        s7_load_c_string(s7, scm_files[i].src, scm_files[i].bytes);
    }
    wool_read_tuning(ed);
    wool_read_palette(ed);

    /* read back the published handles */
    s7_pointer vn = s7_name_to_value(s7, "wool-viewport-node");
    ed->viewport_node = s7_is_c_pointer(vn) ? (Node*)s7_c_pointer(vn) : nullptr;
    #define WOOL_NODE(var, name) do { \
        s7_pointer p_ = s7_name_to_value(s7, name); \
        var = s7_is_c_pointer(p_) ? (Node*)s7_c_pointer(p_) : nullptr; } while (0)
    WOOL_NODE(ed->sidebar_node, "wool-sidebar-node");
    WOOL_NODE(ed->stats_node, "wool-stats-node");
    WOOL_NODE(ed->scene_node, "wool-scene-node");
    WOOL_NODE(ed->light_node, "wool-light-node");
    WOOL_NODE(ed->blast_node, "wool-blast-node");
    WOOL_NODE(ed->sparks_node, "wool-sparks-node");
    WOOL_NODE(ed->smoke_node, "wool-smoke-node");
    WOOL_NODE(ed->placeholder_node, "wool-placeholder-node");
    #undef WOOL_NODE
    #define WOOL_ENT(var, name) do { \
        var = field_find_entity_by_id(f, wool_s7_uid(ed, name)); } while (0)
    WOOL_ENT(ed->viewport, "wool-viewport-uid");
    WOOL_ENT(ed->fps_box, "wool-fps-uid");
    WOOL_ENT(ed->stats_box, "wool-stats-uid");
    WOOL_ENT(ed->sb[0], "wool-sb-scene-uid");
    WOOL_ENT(ed->sb[1], "wool-sb-light-uid");
    WOOL_ENT(ed->sb[2], "wool-sb-blast-uid");
    WOOL_ENT(ed->sb[3], "wool-sb-sparks-uid");
    WOOL_ENT(ed->sb[4], "wool-sb-smoke-uid");
    WOOL_ENT(ed->sb[5], "wool-sb-stats-uid");
    WOOL_ENT(ed->sc_seed, "wool-sc-seed-uid");
    WOOL_ENT(ed->sc_regen, "wool-sc-regen-uid");
    WOOL_ENT(ed->sc_trig, "wool-sc-trig-uid");
    WOOL_ENT(ed->sc_save, "wool-sc-save-uid");
    WOOL_ENT(ed->sc_load, "wool-sc-load-uid");
    WOOL_ENT(ed->sc_terrain, "wool-sc-terrain-uid");
    WOOL_ENT(ed->sc_retrig, "wool-sc-retrig-uid");
    WOOL_ENT(ed->sc_name, "wool-sc-name-uid");
    WOOL_ENT(ed->sc_play, "wool-sc-play-uid");
    WOOL_ENT(ed->sc_loop, "wool-sc-loop-uid");
    WOOL_ENT(ed->sc_time, "wool-sc-time-uid");
    WOOL_ENT(ed->lt_en, "wool-lt-en-uid");
    WOOL_ENT(ed->lt_r, "wool-lt-r-uid");
    WOOL_ENT(ed->lt_g, "wool-lt-g-uid");
    WOOL_ENT(ed->lt_b, "wool-lt-b-uid");
    WOOL_ENT(ed->lt_int_curve, "wool-lt-int-curve-uid");
    WOOL_ENT(ed->lt_radius, "wool-lt-radius-uid");
    WOOL_ENT(ed->lt_ox, "wool-lt-ox-uid");
    WOOL_ENT(ed->lt_oy, "wool-lt-oy-uid");
    WOOL_ENT(ed->lt_oz, "wool-lt-oz-uid");
    WOOL_ENT(ed->lt_life, "wool-lt-life-uid");
    WOOL_ENT(ed->lt_cr_curve, "wool-lt-cr-curve-uid");
    WOOL_ENT(ed->lt_cg_curve, "wool-lt-cg-curve-uid");
    WOOL_ENT(ed->lt_cb_curve, "wool-lt-cb-curve-uid");
    WOOL_ENT(ed->bl_en, "wool-bl-en-uid");
    WOOL_ENT(ed->bl_rad_curve, "wool-bl-rad-curve-uid");
    WOOL_ENT(ed->bl_rise_curve, "wool-bl-rise-curve-uid");
    WOOL_ENT(ed->bl_noise, "wool-bl-noise-uid");
    WOOL_ENT(ed->bl_seed, "wool-bl-seed-uid");
    WOOL_ENT(ed->bl_stretch, "wool-bl-stretch-uid");
    WOOL_ENT(ed->bl_r, "wool-bl-r-uid");
    WOOL_ENT(ed->bl_g, "wool-bl-g-uid");
    WOOL_ENT(ed->bl_b, "wool-bl-b-uid");
    WOOL_ENT(ed->bl_life, "wool-bl-life-uid");
    WOOL_ENT(ed->sp_en, "wool-sp-en-uid");
    WOOL_ENT(ed->sp_count, "wool-sp-count-uid");
    WOOL_ENT(ed->sp_life, "wool-sp-life-uid");
    WOOL_ENT(ed->sp_spd_curve, "wool-sp-spd-curve-uid");
    WOOL_ENT(ed->sp_grav, "wool-sp-grav-uid");
    WOOL_ENT(ed->sp_size, "wool-sp-size-uid");
    WOOL_ENT(ed->sp_seed, "wool-sp-seed-uid");
    WOOL_ENT(ed->sp_r, "wool-sp-r-uid");
    WOOL_ENT(ed->sp_g, "wool-sp-g-uid");
    WOOL_ENT(ed->sp_b, "wool-sp-b-uid");
    WOOL_ENT(ed->sm_en, "wool-sm-en-uid");
    WOOL_ENT(ed->sm_life, "wool-sm-life-uid");
    WOOL_ENT(ed->sm_emi_curve, "wool-sm-emi-curve-uid");
    WOOL_ENT(ed->sm_buoy, "wool-sm-buoy-uid");
    WOOL_ENT(ed->sm_diss, "wool-sm-diss-uid");
    WOOL_ENT(ed->sm_exp, "wool-sm-exp-uid");
    WOOL_ENT(ed->sm_scale, "wool-sm-scale-uid");
    WOOL_ENT(ed->sm_grid, "wool-sm-grid-uid");
    WOOL_ENT(ed->sm_steps, "wool-sm-steps-uid");
    WOOL_ENT(ed->sm_seed, "wool-sm-seed-uid");
    WOOL_ENT(ed->sm_r, "wool-sm-r-uid");
    WOOL_ENT(ed->sm_g, "wool-sm-g-uid");
    WOOL_ENT(ed->sm_b, "wool-sm-b-uid");
    WOOL_ENT(ed->sm_solver, "wool-sm-solver-uid");
    WOOL_ENT(ed->sm_iter, "wool-sm-iter-uid");
    WOOL_ENT(ed->sm_vort, "wool-sm-vort-uid");
    WOOL_ENT(ed->sm_temp, "wool-sm-temp-uid");
    WOOL_ENT(ed->sm_obst, "wool-sm-obst-uid");
    WOOL_ENT(ed->sm_mode, "wool-sm-mode-uid");
    WOOL_ENT(ed->sm_pert, "wool-sm-pert-uid");
    WOOL_ENT(ed->sm_pseed, "wool-sm-pseed-uid");
    WOOL_ENT(ed->sm_hoten, "wool-sm-hoten-uid");
    WOOL_ENT(ed->sm_hotr, "wool-sm-hotr-uid");
    WOOL_ENT(ed->sm_hotg, "wool-sm-hotg-uid");
    WOOL_ENT(ed->sm_hotb, "wool-sm-hotb-uid");
    #undef WOOL_ENT

    /* wire the envelope widgets to the effect's curves + value ranges; the
     * field plugin owns the points and the drag, the host writes back through
     * wool_env_changed and pushes curve -> widget via wool_env_push_all */
    const WoolEnvBind binds[8] = {
        { ed->lt_int_curve,  &ed->fx.light.intensity, 0.0f, 16.0f },
        { ed->lt_cr_curve,   &ed->fx.light.cr,        0.0f,  2.0f },
        { ed->lt_cg_curve,   &ed->fx.light.cg,        0.0f,  2.0f },
        { ed->lt_cb_curve,   &ed->fx.light.cb,        0.0f,  2.0f },
        { ed->bl_rad_curve,  &ed->fx.blast.radius,    0.0f, 12.0f },
        { ed->bl_rise_curve, &ed->fx.blast.rise,     -5.0f, 40.0f },
        { ed->sp_spd_curve,  &ed->fx.sparks.speed,     0.0f, 24.0f },
        { ed->sm_emi_curve,  &ed->fx.smoke.emission,  0.0f,  2.0f },
    };
    for (size_t i = 0; i < 8; ++i) {
        ed->env[i] = binds[i];
        if (!ed->env[i].e) continue;
        field_env_set_changed(ed->env[i].e, wool_env_changed, &ed->env[i]);
    }
    wool_env_push_all(ed);

    if (!ed->viewport_node || !ed->sidebar_node || !ed->stats_node || !ed->scene_node ||
        !ed->light_node || !ed->blast_node || !ed->sparks_node || !ed->smoke_node ||
        !ed->placeholder_node || !ed->viewport || !ed->fps_box || !ed->stats_box ||
        !ed->sc_seed || !ed->sc_regen || !ed->sc_trig || !ed->sc_save || !ed->sc_load ||
        !ed->lt_en || !ed->lt_int_curve || !ed->bl_rad_curve || !ed->sp_spd_curve || !ed->sm_emi_curve)
        WOOL_ERR("[wool] init.scm did not publish the expected handles\n");

    /* slider defaults folded + viewport centring */
    for (uint32_t n = 0; n < f->nodes; ++n) {
        Node* node = &f->node[n];
        for (uint32_t i = 0; i < node->entities; ++i) {
            Entity* e = &node->at[i];
            if (e->type != ST_SLIDER) continue;
            Slider* sl =e->extension;
            float v = e->value[CP_COARSE] + e->value[CP_FINE];
            if (sl) {
                if (v < sl->range[0]) v = sl->range[0];
                if (v > sl->range[1]) v = sl->range[1];
            }
            e->value[CP_COARSE] = v;
            e->value[CP_FINE] = 0.0f;
        }
    }
    if (ed->viewport) {
        const uint32_t colw = wool_s7_uid(ed, "sidebar-width") + wool_s7_uid(ed, "stats-width");
        WoolViewport* vext =ed->viewport->extension;
        vext->reserved_left = (float)colw;
        vext->pan_x = (float)colw * 0.5f;
        wool_viewport_set_size(ed->viewport, w, h);
    }

    /* attach the icon sprites to the sidebar toggles (before the first draw) */
    wool_sidebar_attach_sprite(ed);
}

/* --- scene build ---------------------------------------------------------------- */

static inline void wool_scene_build(Wool* restrict ed) {
    WOOL_ZONE("scene_build");
    WField* f = &ed->world;
    const int32_t hx = (int32_t)ed->tg.size_x / 2, hy = (int32_t)ed->tg.size_y / 2;
    const int32_t sz = (int32_t)wool_s7_float(ed->s7, "wool-scene-size-z", 32);
    if (f->sdf) wf_free(f);
    wf_init(f, -hx, -hy, 0, ed->tg.size_x, ed->tg.size_y, (uint32_t)sz);
    ed->tg.seed = (uint32_t)(ed->sc_seed ? (uint32_t)(ed->sc_seed->value[CP_COARSE] + ed->sc_seed->value[CP_FINE]) : ed->tg.seed);
    if (ed->terrain_on)
        wfield_scene_terrain(f, ed->tg);
    /* no prop: the preview scene is the (optional) terrain block only */
    wfield_compute_sdf(f);
    wmesh_free(&ed->world_mesh);
    wfield_extract_sn_crystal(f, &ed->world_mesh);   /* faceted "crystal" shading */
    wool_mesh_aabb(&ed->world_mesh, &ed->world_aabb);
    if (ed->viewport) {
        WoolViewport* vext =ed->viewport->extension;
        vext->bx0 = f->x0; vext->by0 = f->y0; vext->bz0 = f->z0;
        vext->bx1 = f->x0 + (int32_t)f->sx; vext->by1 = f->y0 + (int32_t)f->sy;
        vext->bz1 = f->z0 + (int32_t)f->sz;
        const float z = wool_viewport_fit_grid(ed->viewport);
        WOOL_LOG("[wool] scene built: %ux%ux%u cells, %u tris, fit zoom %.3f (seed %u, terrain %s)\n",
                 f->sx, f->sy, f->sz, ed->world_mesh.tri_count, z, ed->tg.seed,
                 ed->terrain_on ? "on" : "off");
    }
    ++ed->scene_rev;
    ++wool_viewport_scene_rev;
    WOOL_ZONE_END();
}

/** @brief Load (or generate+save) the smoke noise volume as a .plane stack. */
static inline void wool_noise_load(Wool* restrict ed) {
    char exedir[1024];
    wool_exe_dir(exedir, sizeof exedir);
    char path[1200];
    snprintf(path, sizeof path, "%s%s", exedir, ed->noise_path);
    const uint32_t n = ed->noise_res < 32 ? 32 : (ed->noise_res > 96 ? 96 : ed->noise_res);
    if (noisevol_load(&ed->noise, path, n)) {
        WOOL_LOG("[wool] noise volume loaded: %s (%u^3)\n", path, n);
        return;
    }
    noisevol_generate(&ed->noise, n, ed->noise_seed);
    if (noisevol_save(&ed->noise, path))
        WOOL_LOG("[wool] noise volume generated + saved: %s (%u^3, seed %u)\n", path, n, ed->noise_seed);
    else
        WOOL_LOG("[wool] noise volume generated in memory (save failed): %s\n", path);
}

/* --- effect trigger + step ------------------------------------------------------- */

/** @brief Sum of the enabled layer lifetimes — the effect's total duration. */
static inline float wool_fx_maxlife(const Wool* restrict ed) {
    float maxlife = 0.0f;
    if (ed->fx.light.enabled)  maxlife = fmaxf(maxlife, ed->fx.light.lifetime);
    if (ed->fx.blast.enabled)  maxlife = fmaxf(maxlife, ed->fx.blast.lifetime);
    if (ed->fx.sparks.enabled) maxlife = fmaxf(maxlife, ed->fx.sparks.lifetime);
    if (ed->fx.smoke.enabled)  maxlife = fmaxf(maxlife, ed->fx.smoke.lifetime);
    return maxlife;
}

static inline void wool_trigger(Wool* restrict ed, float x, float y, float z) {
    /* RETRIGGER off + one already playing: keep the old effect playing
     * (single-instance build — a multi-instance engine is out of scope here) */
    if (!ed->retrig && ed->play.active) {
        WOOL_LOG("[wool] TRIGGER ignored (retrig off, effect playing)\n");
        return;
    }
    ed->play.active = true;
    ed->play.t = 0.0f;
    ed->tl_last = 0.0f; ed->tl_pushed = -1.0f;   /* force the T slider back to 0 */
    ed->play.ox = x; ed->play.oy = y; ed->play.oz = z;
    ed->play.has_origin = true;
    ed->sim_acc = 0.0f;
    /* sparks spawn buffer (seeded from the blast noise seed) */
    const uint32_t n = ed->fx.sparks.count;
    if (ed->spark_cap < n) {
        free(ed->sparks);
        ed->sparks = (WSpark*)malloc((size_t)(n ? n : 1) * sizeof(WSpark));
        ed->spark_cap = n;
    }
    if (n) effect_sparks_spawn(&ed->fx, &ed->play, ed->sparks);
    /* (re)init the smoke tile if the grid resolution changed or it never ran */
    const uint32_t gn = ed->fx.smoke.grid < 32 ? 32 : (ed->fx.smoke.grid > 96 ? 96 : ed->fx.smoke.grid);
    /* tile half-extent: base 16 (was 8 — the effect read as a tiny dot on the
     * 96-wide stage) + expansion*lifetime so a bigger/longer smoke still fits.
     * SIZE scales the whole cloud: the tile box grows with it, so the
     * tile-relative sim below scales the visible cloud proportionally */
    const float sc = ed->fx.smoke.scale > 1e-6f ? ed->fx.smoke.scale : 1.0f;
    const float half = (16.0f + ed->fx.smoke.expansion * ed->fx.smoke.lifetime + 4.0f) * sc;
    const float bmin[3] = { x - half, y - half, z - half * 0.6f };
    const float bmax[3] = { x + half, y + half, z + half * 1.6f };
    if (!ed->smoke_inited || ed->smoke.n != gn) {
        if (ed->smoke_inited) smoke_free(&ed->smoke);
        smoke_init(&ed->smoke, gn, bmin, bmax, ed->fx.smoke.seed);
        ed->smoke_inited = true;
    } else {
        for (int a = 0; a < 3; ++a) {
            const float e = ed->smoke.bmax[a] - ed->smoke.bmin[a];
            ed->smoke.bmin[a] = bmin[a];
            ed->smoke.bmax[a] = bmin[a] + e;
        }
        ed->smoke.cell = gn > 0 ? (bmax[0] - bmin[0]) / (float)gn : 1.0f;
    }
    /* reset the tile per solver: v2 NS -> ambient temp + zeroed MAC faces +
     * pressure; curl -> zeroed density/vel (v1). Then rebuild the solid mask
     * from the world SDF when terrain coupling is on (one n^3-sample pass). */
    {
        NsParams p0;
        const float org[3] = { x, y, z };
        ns_make_params(&p0, &ed->smoke, &ed->fx.smoke, org, 0.0f, 1.0f / 30.0f, 0.0f);
        if (ed->fx.smoke.solver == WOOL_SOLVER_NS) {
            ns_reset(&ed->smoke, &p0);
            if (ed->fx.smoke.obstacles) {
                ns_build_solids(&ed->smoke, &ed->world);
                ed->smoke_solids_rev = ed->scene_rev;
                ed->smoke.solids_rev = ed->scene_rev;
            } else {
                /* obstacles off: clear the mask but keep closed tile walls */
                const uint32_t nn = ed->smoke.n;
                memset(ed->smoke.solid, 0, (size_t)nn * nn * nn);
                ns_build_solids(&ed->smoke, nullptr);
                ed->smoke_solids_rev = ed->scene_rev;
                ed->smoke.solids_rev = ed->scene_rev;
            }
        } else {
            const size_t n3 = (size_t)ed->smoke.n * ed->smoke.n * ed->smoke.n;
            memset(ed->smoke.density, 0, n3 * sizeof(float));
            memset(ed->smoke.vel, 0, n3 * 3 * sizeof(float));
            /* temp back to the ambient gradient so a stale hot tint from a
             * previous NS effect cannot colour the v1 (curl) render */
            for (uint32_t k = 0; k < ed->smoke.n; ++k) {
                const float t = ns_tamb(&p0, k);
                for (uint32_t j = 0; j < ed->smoke.n; ++j)
                    for (uint32_t i = 0; i < ed->smoke.n; ++i)
                        ed->smoke.temp[smoke_idx(&ed->smoke, i, j, k)] = t;
            }
        }
#if defined(WOOL_RENDERER_VULKAN)
        /* mirror the tile reset on the GPU sim (no-op until the sim buffers
         * are allocated; preview_gpu_sim_step queues a reset on alloc too) */
        if (ed->use_gpu && ed->fx.smoke.solver == WOOL_SOLVER_NS)
            preview_gpu_sim_reset(&ed->gpu, &ed->smoke, &p0);
#endif
    }
    if (ed->viewport) wool_viewport_set_origin(ed->viewport, true, x, y, z);
    ++wool_viewport_fx_gen;
    WOOL_LOG("[wool] TRIGGER at (%.2f %.2f %.2f) solver=%s mode=%d\n", x, y, z,
             ed->fx.smoke.solver == WOOL_SOLVER_NS ? "ns" : "curl", ed->fx.smoke.mode);
}

/** @brief Dissipation multiplier applied once emission has ended — the smoke
 *         FADES OUT over ~1-2 s instead of being cut at the lifetime edge. */
constexpr float WOOL_SMOKE_FADE_BOOST = 4.0f;
/** @brief Density-mass below which the smoke tile is considered gone. */
constexpr double WOOL_SMOKE_FADE_MASS = 1.0;
/** @brief Fixed simulation step (perf pass): the smoke solver runs at a fixed
 *         30 Hz regardless of the frame rate — v2's GPU<->CPU parity contract
 *         requires a fixed step, and the budget is stated per 30 Hz step. */
constexpr float WOOL_SIM_DT = 1.0f / 30.0f;

/** @brief One FIXED smoke-sim step (30 Hz) for the active solver: emission
 *         (mode-aware for ns) + step. Rebuilds the solid mask first when the
 *         scene changed (terrain toggle / regen / prop). On the GPU path the
 *         step is dispatched to compute (nsgpu); otherwise it runs on the CPU
 *         tile. */
static inline void wool_smoke_fixed_step(Wool* restrict ed, float dt) {
    if (!ed->smoke_inited || !ed->fx.smoke.enabled) return;
    if (ed->fx.smoke.solver == WOOL_SOLVER_NS && ed->fx.smoke.obstacles &&
        ed->smoke_solids_rev != ed->scene_rev) {
        ns_build_solids(&ed->smoke, &ed->world);   /* one n^3 SDF-sample pass */
        ed->smoke_solids_rev = ed->scene_rev;
        ed->smoke.solids_rev = ed->scene_rev;
        WOOL_LOG("[wool] smoke solid mask rebuilt for scene rev %llu\n",
                 (unsigned long long)ed->scene_rev);
    }
    const bool emitting = ed->play.active && ed->play.t <= ed->fx.smoke.lifetime;
    const float rate = emitting ? effect_smoke_emission_at(&ed->fx, &ed->play) : 0.0f;
    const float br = effect_blast_radius_at(&ed->fx, &ed->play);
    const float org[3] = { ed->play.ox, ed->play.oy, ed->play.oz + 0.5f };
    float diss = ed->fx.smoke.dissipation;
    if (!emitting) diss *= WOOL_SMOKE_FADE_BOOST;   /* fade-out after the lifetime */
    if (ed->fx.smoke.solver == WOOL_SOLVER_NS) {
        NsParams p;
        const float phase = ed->fx.smoke.lifetime > 1e-6f
                            ? ed->play.t / ed->fx.smoke.lifetime : 1.0f;
        ns_make_params(&p, &ed->smoke, &ed->fx.smoke, org, rate, dt, phase);
        /* emission coupled to the blast radius so the smoke ball is a visible
         * fraction of the stage (was 1 + br/2, emit_speed 6); SIZE scales the
         * injection sphere with the tile (which wool_trigger already grew) */
        const float sc = ed->fx.smoke.scale > 1e-6f ? ed->fx.smoke.scale : 1.0f;
        p.emit_radius = (3.0f + br) * sc;
        p.emit_speed = 8.0f;
        p.dissipation = diss;
#if defined(WOOL_RENDERER_VULKAN)
        if (ed->use_gpu && preview_gpu_sim_step(&ed->gpu, &ed->renderer, &ed->smoke, &p, &ed->noise)) {
            ed->sim_on_gpu = true;
            /* use the CACHED (post-fence) mass, not a live nsgpu_mass() read —
             * reading the stats buffer here races the just-queued compute and
             * intermittently returned 0, flapping smoke_alive -> blink */
            ed->smoke_alive = ed->gpu_mass > WOOL_SMOKE_FADE_MASS;
            return;
        }
#endif
        ed->sim_on_gpu = false;
        { WOOL_ZONE("smoke_step_ns");
        ns_step(&ed->smoke, &p, &ed->noise);
        WOOL_ZONE_END(); }
    } else {
        /* (solver curl): the v1 fake — kept as loom's far-field LOD impostor */
        ed->sim_on_gpu = false;   /* the CPU tile is the live state */
        const float sc = ed->fx.smoke.scale > 1e-6f ? ed->fx.smoke.scale : 1.0f;
        const float er = (1.0f + br * 0.5f) * sc;
        if (rate > 0.0f)
            smoke_inject(&ed->smoke, org, er, rate * sc * sc * sc, dt, 6.0f);
        FxSmoke fxs = ed->fx.smoke;
        fxs.dissipation = diss;
        { WOOL_ZONE("smoke_step_curl");
        smoke_step(&ed->smoke, &fxs, dt, &ed->noise);
        WOOL_ZONE_END(); }
    }
    ed->smoke_alive = smoke_mass(&ed->smoke) > WOOL_SMOKE_FADE_MASS;
}

/** @brief Current smoke mass — CPU tile, or the GPU sim's readback when the
 *         sim runs on compute (the CPU tile is not stepped on that path). */
/** @brief Current smoke mass. The GPU readback is used ONLY when the NS sim
 *         actually runs on the GPU this session — on the GPU path with
 *         (solver curl) the CPU tile is the one being stepped, and
 *         preview_gpu_sim_mass() would return 0 there, which made
 *         smoke_alive flap on every non-stepped frame (the smoke pass was
 *         skipped at 30 Hz -> visible blinking). */
static inline double wool_smoke_mass(const Wool* restrict ed) {
#if defined(WOOL_RENDERER_VULKAN)
    if (ed->use_gpu && ed->sim_on_gpu) return ed->gpu_mass;   /* cached, post-fence */
#endif
    return ed->smoke_inited ? smoke_mass(&ed->smoke) : 0.0;
}

/** @brief Advance the effect by dt and refresh the derived per-frame state
 *         (point light slot 1, blast mesh, smoke tile).
 *  @details Smoke outlives the trigger: after the emission lifetime the tile
 *           keeps stepping with WOOL_SMOKE_FADE_BOOST dissipation until its
 *           mass drops below WOOL_SMOKE_FADE_MASS, and smoke_alive keeps the
 *           render mask on during that fade (wool_app/wool_sw_overlay).
 *           The smoke SIM runs on a fixed 30 Hz accumulator (perf pass), so
 *           frame rate never changes the simulation cadence. */
static inline void wool_effect_step(Wool* restrict ed, float dt) {
    const bool was_active = ed->play.active;
    ed->smoke_alpha = (ed->smoke_inited && ed->fx.smoke.enabled)
                      ? effect_smoke_alpha_at(&ed->fx, &ed->play) : 0.0f;
    /* timeline: PAUSE freezes t (the sim accumulator below keeps running but
     * emission rate evaluates at the frozen t, so nothing is injected); LOOP
     * wraps the whole timeline and replays from the last trigger point */
    if (ed->play.active && !ed->play.paused) ed->play.t += dt;
    const float maxlife = wool_fx_maxlife(ed);
    if (ed->play.active && ed->play.loop && ed->play.t > maxlife + 0.05f) {
        const float ox = ed->play.ox, oy = ed->play.oy, oz = ed->play.oz;
        const bool retrig = ed->retrig;
        ed->retrig = true;               /* the wrap replays exactly one explosion */
        wool_trigger(ed, ox, oy, oz);
        ed->retrig = retrig;
    }
    /* fixed 30 Hz sim accumulator (perf pass); guard against spiral of death */
    ed->sim_acc += dt;
    int guard = 0;
    bool stepped = false;
    const bool want_sim = ed->smoke_inited && ed->fx.smoke.enabled &&
                          (ed->play.active || wool_smoke_mass(ed) > WOOL_SMOKE_FADE_MASS);
    while (want_sim && ed->sim_acc >= WOOL_SIM_DT && guard < 4) {
        wool_smoke_fixed_step(ed, WOOL_SIM_DT);
        ed->sim_acc -= WOOL_SIM_DT;
        ++guard;
        stepped = true;
    }
    if (guard == 4) ed->sim_acc = 0.0f;   /* drop backlog, never spiral */
    if (!stepped && ed->smoke_inited && ed->fx.smoke.enabled)
        ed->smoke_alive = wool_smoke_mass(ed) > WOOL_SMOKE_FADE_MASS;
    if (!ed->play.active) {
        ed->point_count = 1;   /* scene light only */
        return;
    }
    WoolPointLight pl;
    if (effect_light_at(&ed->fx, &ed->play, &pl)) {
        pl.radius = ed->fx.light.radius;
        ed->points[1] = pl;
        ed->point_count = 2;
    } else {
        ed->point_count = 1;
    }
    const float br = effect_blast_radius_at(&ed->fx, &ed->play);
    if (br > 0.0f) {
        WOOL_ZONE("blast_build");
        const float rise = effect_blast_rise_at(&ed->fx, &ed->play);
        blast_build(&ed->blast_mesh,
                    (const float[3]){ ed->play.ox, ed->play.oy, ed->play.oz + rise },
                    br, ed->fx.blast.stretch, ed->fx.blast.noise_amp,
                    ed->fx.blast.noise_seed, &ed->noise);
        WOOL_ZONE_END();
    }
    if (ed->play.t > maxlife + 0.05f) {
        ed->play.active = false;
        ed->point_count = 1;
        /* the origin marker lives only while the effect plays */
        if (ed->viewport) wool_viewport_set_origin(ed->viewport, false, 0.0f, 0.0f, 0.0f);
    }
    ++wool_viewport_fx_gen;
    /* the viewport redraws on fx_gen change, but field_draw_scene only visits
     * entities with repaint set — mark the viewport every active frame (and
     * once more when the effect expires, to restore the clean scene) */
    if (ed->play.active || was_active || ed->smoke_alive) {
        if (ed->viewport) ed->viewport->repaint = true;
        if (ed->field) ed->field->repaint = true;
    }
}

/* --- software overlay hook (viewport plugin -> scene + effects) ----------------- */

static inline void wool_sw_overlay(Frame* restrict layer, const ltrb32u* restrict bounds,
                            const ViewTrig* restrict vt) {
    Wool* ed = g_sw_wool;
    if (!ed || !ed->viewport) return;
    WoolCam cam;
    wool_cam_from_trig(&cam, vt, layer->width, layer->height);
    if (!ed->zbuf)
        ed->zbuf = (float*)malloc((size_t)layer->width * layer->height * sizeof(float));
    const WMesh* meshes[2];
    uint32_t nm = 0;
    meshes[nm++] = &ed->world_mesh;
    const float br = effect_blast_radius_at(&ed->fx, &ed->play);
    if (br > 0.0f && !ed->blast_mesh.empty) meshes[nm++] = &ed->blast_mesh;
    { WOOL_ZONE("sw_raster");
    wool_sw_raster(&cam, &ed->light, ed->points, ed->point_count, ed->mats,
                   meshes, nm, layer, bounds, ed->zbuf);
    WOOL_ZONE_END(); }
    { WOOL_ZONE("sw_sparks");
    wool_sw_sparks(&cam, &ed->fx, &ed->play, ed->sparks, layer, bounds, ed->zbuf);
    WOOL_ZONE_END(); }
    if (ed->smoke_inited && ed->fx.smoke.enabled && ed->smoke_alive && ed->smoke_alpha > 0.0f) {
        { WOOL_ZONE("sw_smoke_raymarch");
#if defined(WOOL_PERF)
        const double rm0 = ns_now_ms();
#endif
        smoke_raymarch_sw(&ed->smoke, &cam, &ed->fx.smoke, ed->fx.smoke.steps,
                         &ed->light, ed->points, ed->point_count, ed->light.ambient,
                         ed->smoke_alpha,
                         layer, bounds, ed->zbuf);
        WOOL_ZONE_END();
#if defined(WOOL_PERF)
        WOOL_PERF_LOG("[perf] sw_smoke_raymarch n=%u steps=%u layer=%ux%u: %.3f ms",
                      ed->smoke.n, ed->fx.smoke.steps,
                      bounds ? bounds->r - bounds->l + 1 : 0,
                      bounds ? bounds->b - bounds->t + 1 : 0,
                      ns_now_ms() - rm0);
#endif
        }
    }
}

/* --- picking ---------------------------------------------------------------------- */

static inline bool wool_pick_at(Wool* restrict ed, int sx, int sy, WoolHit* restrict out) {
    WoolCam cam;
    ViewTrig vt;
    wool_viewport_trig(ed->viewport, &vt);
    wool_cam_from_trig(&cam, &vt, ed->field->width, ed->field->height);
    WoolRay ray;
    wool_cam_ray(&cam, (float)sx, (float)sy, &ray);
    const WMesh* meshes[2] = { &ed->world_mesh, &ed->blast_mesh };
    WoolAabb aabbs[2] = { ed->world_aabb, {0} };
    wool_mesh_aabb(&ed->blast_mesh, &aabbs[1]);
    const uint32_t nm = (effect_blast_radius_at(&ed->fx, &ed->play) > 0.0f && !ed->blast_mesh.empty) ? 2 : 1;
    return wool_pick(&ray, meshes, nm, aabbs, out);
}

/** @brief Timeline scrub: jump the effect to time t. The analytic layers
 *         (light/blast/sparks) evaluate at any t directly; the smoke tile is
 *         forward-only, so seeking = reset + fast-forward at the FIXED 30 Hz
 *         step (same cadence as the live loop, so the NS state matches).
 *         Keeps the paused state — scrubbing never starts playback by itself. */
static inline void wool_seek(Wool* restrict ed, float t) {
    const float maxlife = wool_fx_maxlife(ed);
    if (t < 0.0f) t = 0.0f;
    if (t > maxlife) t = maxlife;
    if (!ed->play.has_origin) {
        /* scrubbing before any TRIGGER: preview at the viewport centre, like TRIGGER */
        const int cx = (int)(ed->viewport->bounds.l + ed->viewport->bounds.r) / 2;
        const int cy = (int)(ed->viewport->bounds.t + ed->viewport->bounds.b) / 2;
        WoolHit hit;
        if (wool_pick_at(ed, cx, cy, &hit)) wool_trigger(ed, hit.px, hit.py, hit.pz);
        else wool_trigger(ed, 0.0f, 0.0f, 6.0f);
    } else {
        /* force a tile reset at the current origin (bypass the retrig gate) */
        const bool retrig = ed->retrig;
        ed->retrig = true;
        wool_trigger(ed, ed->play.ox, ed->play.oy, ed->play.oz);
        ed->retrig = retrig;
    }
    ed->play.active = true;
    /* fast-forward the smoke tile to t at the fixed step */
    if (ed->smoke_inited && ed->fx.smoke.enabled) {
        const int steps = (int)(t / WOOL_SIM_DT);
        for (int i = 0; i < steps; ++i) {
            ed->play.t = (float)(i + 1) * WOOL_SIM_DT;
            wool_smoke_fixed_step(ed, WOOL_SIM_DT);
        }
    }
    ed->play.t = t;
    ed->tl_last = t;
    ed->tl_pushed = t;
    ++wool_viewport_fx_gen;
    if (ed->viewport) ed->viewport->repaint = true;
    if (ed->field) ed->field->repaint = true;
}

/* --- save / load ------------------------------------------------------------------- */

static inline bool wool_file_exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) { fclose(f); return true; }
    return false;
}

static inline bool wool_copy_file(const char* src, const char* dst) {
    FILE* a = fopen(src, "rb");
    if (!a) return false;
    FILE* b = fopen(dst, "wb");
    if (!b) { fclose(a); return false; }
    uint8_t buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, a)) > 0)
        if (fwrite(buf, 1, n, b) != n) { ok = false; break; }
    fclose(a);
    fclose(b);
    return ok;
}

static inline void wool_fx_save(Wool* restrict ed) {
    wf_mkdir(ed->effects_dir);
    char path[1200];
    snprintf(path, sizeof path, "%s/%s.scm", ed->effects_dir, ed->effect_name);
    snprintf(ed->fx.name, sizeof ed->fx.name, "%s", ed->effect_name);
    if (effect_save(&ed->fx, path)) {
        WOOL_ERR("[wool] saved effect -> %s\n", path);
        WOOL_LOG("[wool] saved effect -> %s\n", path);
    } else {
        WOOL_ERR("[wool] SAVE failed: %s\n", path);
    }
}

static inline void wool_fx_load(Wool* restrict ed, const char* path) {
    if (!effect_load(&ed->fx, path, ed->s7)) {
        WOOL_ERR("[wool] LOAD failed (not a version-1 effect table): %s\n", path);
        return;
    }
    snprintf(ed->effect_name, sizeof ed->effect_name, "%s", ed->fx.name);
    WOOL_ERR("[wool] loaded effect <- %s (name %s)\n", path, ed->fx.name);
    /* clamp into the widget's declared range so a loaded key can never push
     * the grip outside the slider track (e.g. perturb-seed > old range max) */
    #define WOOL_SET(e, v) do { if (e) { \
        float wv_ = (v); \
        if ((e)->type == ST_SLIDER && (e)->extension) { \
            const Slider* wsl_ = (const Slider*)(e)->extension; \
            if (wv_ < wsl_->range[0]) wv_ = wsl_->range[0]; \
            if (wv_ > wsl_->range[1]) wv_ = wsl_->range[1]; \
        } \
        (e)->value[CP_COARSE] = wv_; (e)->value[CP_FINE] = 0.0f; (e)->repaint = true; } } while (0)
    WOOL_SET(ed->lt_en, ed->fx.light.enabled ? 1.0f : 0.0f);
    WOOL_SET(ed->lt_r, ed->fx.light.r);
    WOOL_SET(ed->lt_g, ed->fx.light.g);
    WOOL_SET(ed->lt_b, ed->fx.light.b);
    WOOL_SET(ed->lt_radius, ed->fx.light.radius);
    WOOL_SET(ed->lt_ox, ed->fx.light.ox);
    WOOL_SET(ed->lt_oy, ed->fx.light.oy);
    WOOL_SET(ed->lt_oz, ed->fx.light.oz);
    WOOL_SET(ed->lt_life, ed->fx.light.lifetime);
    WOOL_SET(ed->bl_en, ed->fx.blast.enabled ? 1.0f : 0.0f);
    WOOL_SET(ed->bl_noise, ed->fx.blast.noise_amp);
    WOOL_SET(ed->bl_seed, (float)ed->fx.blast.noise_seed);
    WOOL_SET(ed->bl_stretch, ed->fx.blast.stretch);
    WOOL_SET(ed->bl_life, ed->fx.blast.lifetime);
    WOOL_SET(ed->bl_r, ed->fx.blast.r);
    WOOL_SET(ed->bl_g, ed->fx.blast.g);
    WOOL_SET(ed->bl_b, ed->fx.blast.b);
    WOOL_SET(ed->sp_en, ed->fx.sparks.enabled ? 1.0f : 0.0f);
    WOOL_SET(ed->sp_count, (float)ed->fx.sparks.count);
    WOOL_SET(ed->sp_life, ed->fx.sparks.lifetime);
    WOOL_SET(ed->sp_grav, ed->fx.sparks.gravity);
    WOOL_SET(ed->sp_size, ed->fx.sparks.size);
    WOOL_SET(ed->sp_seed, (float)ed->fx.sparks.seed);
    WOOL_SET(ed->sp_r, ed->fx.sparks.r);
    WOOL_SET(ed->sp_g, ed->fx.sparks.g);
    WOOL_SET(ed->sp_b, ed->fx.sparks.b);
    WOOL_SET(ed->sm_en, ed->fx.smoke.enabled ? 1.0f : 0.0f);
    WOOL_SET(ed->sm_life, ed->fx.smoke.lifetime);
    WOOL_SET(ed->sm_buoy, ed->fx.smoke.buoyancy);
    WOOL_SET(ed->sm_diss, ed->fx.smoke.dissipation);
    WOOL_SET(ed->sm_exp, ed->fx.smoke.expansion);
    WOOL_SET(ed->sm_scale, ed->fx.smoke.scale);
    WOOL_SET(ed->sm_grid, (float)ed->fx.smoke.grid);
    WOOL_SET(ed->sm_steps, (float)ed->fx.smoke.steps);
    WOOL_SET(ed->sm_seed, (float)ed->fx.smoke.seed);
    WOOL_SET(ed->sm_r, ed->fx.smoke.r);
    WOOL_SET(ed->sm_g, ed->fx.smoke.g);
    WOOL_SET(ed->sm_b, ed->fx.smoke.b);
    WOOL_SET(ed->sm_solver, (float)ed->fx.smoke.solver);
    WOOL_SET(ed->sm_iter, (float)ed->fx.smoke.iterations);
    WOOL_SET(ed->sm_vort, ed->fx.smoke.vorticity);
    WOOL_SET(ed->sm_temp, ed->fx.smoke.temperature);
    WOOL_SET(ed->sm_obst, ed->fx.smoke.obstacles ? 1.0f : 0.0f);
    WOOL_SET(ed->sm_mode, (float)ed->fx.smoke.mode);
    WOOL_SET(ed->sm_pert, ed->fx.smoke.perturb);
    WOOL_SET(ed->sm_pseed, (float)ed->fx.smoke.perturb_seed);
    WOOL_SET(ed->sm_hoten, ed->fx.smoke.has_hot ? 1.0f : 0.0f);
    WOOL_SET(ed->sm_hotr, ed->fx.smoke.hot[0]);
    WOOL_SET(ed->sm_hotg, ed->fx.smoke.hot[1]);
    WOOL_SET(ed->sm_hotb, ed->fx.smoke.hot[2]);
    #undef WOOL_SET
    wool_env_push_all(ed);   /* loaded curves -> envelope widgets */
    if (ed->field) ed->field->repaint = true;
    ++wool_viewport_fx_gen;
}

/* --- rack polling ------------------------------------------------------------------ */

[[nodiscard]] static inline float wool_slider_val(const Entity* restrict e) {
    return e ? e->value[CP_COARSE] + e->value[CP_FINE] : 0.0f;
}

static inline void wool_poll_sidebar(Wool* restrict ed) {
    if (ed->sb[0] && ed->scene_node) field_set_node_visible(ed->field, ed->scene_node, ed->sb[0]->value[CP_COARSE] > 0.5f);
    if (ed->sb[1] && ed->light_node) field_set_node_visible(ed->field, ed->light_node, ed->sb[1]->value[CP_COARSE] > 0.5f);
    if (ed->sb[2] && ed->blast_node) field_set_node_visible(ed->field, ed->blast_node, ed->sb[2]->value[CP_COARSE] > 0.5f);
    if (ed->sb[3] && ed->sparks_node) field_set_node_visible(ed->field, ed->sparks_node, ed->sb[3]->value[CP_COARSE] > 0.5f);
    if (ed->sb[4] && ed->smoke_node) field_set_node_visible(ed->field, ed->smoke_node, ed->sb[4]->value[CP_COARSE] > 0.5f);
    if (ed->sb[5] && ed->stats_node) field_set_node_visible(ed->field, ed->stats_node, ed->sb[5]->value[CP_COARSE] > 0.5f);
}

/** @brief Copy the rack controls into the Effect (sliders -> fx params). */
static inline void wool_poll_rack(Wool* restrict ed) {
    Effect* fx = &ed->fx;
    if (ed->sc_seed) ed->tg.seed = (uint32_t)wool_slider_val(ed->sc_seed);
    if (ed->sc_regen) {
        const bool down = ed->sc_regen->value[CP_COARSE] > 0.5f;
        if (down && !ed->regen_was) wool_scene_build(ed);
        ed->regen_was = down;
    }
    if (ed->sc_terrain) {
        const bool on = ed->sc_terrain->value[CP_COARSE] > 0.5f;
        if (on != ed->terrain_on) {   /* TERRAIN toggled: rebuild the scene */
            ed->terrain_on = on;
            WOOL_LOG("[wool] terrain %s -> rebuilding scene\n", on ? "ON" : "OFF");
            wool_scene_build(ed);
        }
    }
    if (ed->sc_trig) {
        const bool down = ed->sc_trig->value[CP_COARSE] > 0.5f;
        if (down && !ed->trig_was) {
            const int cx = (int)(ed->viewport->bounds.l + ed->viewport->bounds.r) / 2;
            const int cy = (int)(ed->viewport->bounds.t + ed->viewport->bounds.b) / 2;
            WoolHit hit;
            float x = 0.0f, y = 0.0f, z = 6.0f;
            if (wool_pick_at(ed, cx, cy, &hit)) { x = hit.px; y = hit.py; z = hit.pz; }
            wool_trigger(ed, x, y, z);
        }
        ed->trig_was = down;
    }
    if (ed->sc_save) {
        const bool down = ed->sc_save->value[CP_COARSE] > 0.5f;
        if (down && !ed->save_was) wool_fx_save(ed);
        ed->save_was = down;
    }
    if (ed->sc_load) {
        const bool down = ed->sc_load->value[CP_COARSE] > 0.5f;
        if (down && !ed->load_was) {
            char path[1200];
            const char* env = getenv("WOOL_LOAD");
            if (env && env[0]) snprintf(path, sizeof path, "%s", env);
            else snprintf(path, sizeof path, "%s/%s.scm", ed->effects_dir, ed->effect_name);
            wool_fx_load(ed, path);
        }
        ed->load_was = down;
    }
    if (ed->sc_retrig)   /* RETRIGGER toggle: off = an old effect keeps playing */
        ed->retrig = ed->sc_retrig->value[CP_COARSE] > 0.5f;
    /* timeline: PLAY/PAUSE, LOOP, T scrub */
    if (ed->sc_play) {
        const bool down = ed->sc_play->value[CP_COARSE] > 0.5f;
        if (down && !ed->play_was) {
            if (!ed->play.active) {
                /* PLAY before any TRIGGER: start at the viewport centre */
                const int cx = (int)(ed->viewport->bounds.l + ed->viewport->bounds.r) / 2;
                const int cy = (int)(ed->viewport->bounds.t + ed->viewport->bounds.b) / 2;
                WoolHit hit;
                float x = 0.0f, y = 0.0f, z = 6.0f;
                if (wool_pick_at(ed, cx, cy, &hit)) { x = hit.px; y = hit.py; z = hit.pz; }
                wool_trigger(ed, x, y, z);
            } else {
                ed->play.paused = !ed->play.paused;
            }
        }
        ed->play_was = down;
    }
    if (ed->sc_loop) ed->play.loop = ed->sc_loop->value[CP_COARSE] > 0.5f;
    if (ed->sc_time) {
        const float v = wool_slider_val(ed->sc_time);
        /* seek only on USER drags (field->pressed owns the slider); host
         * pushes just update the bookkeeping */
        const bool user = ed->field && ed->field->pressed == ed->sc_time;
        if (user && fabsf(v - ed->tl_last) > 1e-6f) wool_seek(ed, v);
        ed->tl_last = v;
    }
    if (ed->lt_en) fx->light.enabled = ed->lt_en->value[CP_COARSE] > 0.5f;
    if (ed->lt_r) fx->light.r = wool_slider_val(ed->lt_r);
    if (ed->lt_g) fx->light.g = wool_slider_val(ed->lt_g);
    if (ed->lt_b) fx->light.b = wool_slider_val(ed->lt_b);
    if (ed->lt_radius) fx->light.radius = wool_slider_val(ed->lt_radius);
    if (ed->lt_ox) fx->light.ox = wool_slider_val(ed->lt_ox);
    if (ed->lt_oy) fx->light.oy = wool_slider_val(ed->lt_oy);
    if (ed->lt_oz) fx->light.oz = wool_slider_val(ed->lt_oz);
    if (ed->lt_life) fx->light.lifetime = fmaxf(0.05f, wool_slider_val(ed->lt_life));
    if (ed->bl_en) fx->blast.enabled = ed->bl_en->value[CP_COARSE] > 0.5f;
    if (ed->bl_noise) fx->blast.noise_amp = wool_slider_val(ed->bl_noise);
    if (ed->bl_seed) fx->blast.noise_seed = (uint32_t)wool_slider_val(ed->bl_seed);
    if (ed->bl_stretch) fx->blast.stretch = wool_slider_val(ed->bl_stretch);
    if (ed->bl_life) fx->blast.lifetime = fmaxf(0.05f, wool_slider_val(ed->bl_life));
    if (ed->bl_r) fx->blast.r = wool_slider_val(ed->bl_r);
    if (ed->bl_g) fx->blast.g = wool_slider_val(ed->bl_g);
    if (ed->bl_b) fx->blast.b = wool_slider_val(ed->bl_b);
    if (ed->sp_en) fx->sparks.enabled = ed->sp_en->value[CP_COARSE] > 0.5f;
    if (ed->sp_count) fx->sparks.count = (uint32_t)wool_slider_val(ed->sp_count);
    if (ed->sp_life) fx->sparks.lifetime = fmaxf(0.05f, wool_slider_val(ed->sp_life));
    if (ed->sp_grav) fx->sparks.gravity = wool_slider_val(ed->sp_grav);
    if (ed->sp_size) fx->sparks.size = wool_slider_val(ed->sp_size);
    if (ed->sp_seed) fx->sparks.seed = (uint32_t)wool_slider_val(ed->sp_seed);
    if (ed->sp_r) fx->sparks.r = wool_slider_val(ed->sp_r);
    if (ed->sp_g) fx->sparks.g = wool_slider_val(ed->sp_g);
    if (ed->sp_b) fx->sparks.b = wool_slider_val(ed->sp_b);
    if (ed->sm_en) fx->smoke.enabled = ed->sm_en->value[CP_COARSE] > 0.5f;
    if (ed->sm_life) fx->smoke.lifetime = fmaxf(0.05f, wool_slider_val(ed->sm_life));
    if (ed->sm_buoy) fx->smoke.buoyancy = wool_slider_val(ed->sm_buoy);
    if (ed->sm_diss) fx->smoke.dissipation = wool_slider_val(ed->sm_diss);
    if (ed->sm_exp) fx->smoke.expansion = wool_slider_val(ed->sm_exp);
    if (ed->sm_scale) fx->smoke.scale = fmaxf(0.05f, wool_slider_val(ed->sm_scale));
    if (ed->sm_grid) fx->smoke.grid = (uint32_t)wool_slider_val(ed->sm_grid);
    if (ed->sm_steps) fx->smoke.steps = (uint32_t)wool_slider_val(ed->sm_steps);
    if (ed->sm_seed) fx->smoke.seed = (uint32_t)wool_slider_val(ed->sm_seed);
    if (ed->sm_r) fx->smoke.r = wool_slider_val(ed->sm_r);
    if (ed->sm_g) fx->smoke.g = wool_slider_val(ed->sm_g);
    if (ed->sm_b) fx->smoke.b = wool_slider_val(ed->sm_b);
    if (ed->sm_solver) {
        const int sv = (int)wool_slider_val(ed->sm_solver);
        fx->smoke.solver = sv > 0 ? WOOL_SOLVER_NS : WOOL_SOLVER_CURL;
    }
    if (ed->sm_iter) fx->smoke.iterations = (uint32_t)wool_slider_val(ed->sm_iter);
    if (ed->sm_vort) fx->smoke.vorticity = wool_slider_val(ed->sm_vort);
    if (ed->sm_temp) fx->smoke.temperature = wool_slider_val(ed->sm_temp);
    if (ed->sm_obst) fx->smoke.obstacles = ed->sm_obst->value[CP_COARSE] > 0.5f ? 1 : 0;
    if (ed->sm_mode) fx->smoke.mode = (int)wool_slider_val(ed->sm_mode);
    if (ed->sm_pert) fx->smoke.perturb = wool_slider_val(ed->sm_pert);
    if (ed->sm_pseed) fx->smoke.perturb_seed = (uint32_t)wool_slider_val(ed->sm_pseed);
    if (ed->sm_hoten) fx->smoke.has_hot = ed->sm_hoten->value[CP_COARSE] > 0.5f ? 1 : 0;
    if (ed->sm_hotr) fx->smoke.hot[0] = wool_slider_val(ed->sm_hotr);
    if (ed->sm_hotg) fx->smoke.hot[1] = wool_slider_val(ed->sm_hotg);
    if (ed->sm_hotb) fx->smoke.hot[2] = wool_slider_val(ed->sm_hotb);
    /* push the timeline position into the T slider while playing (never while
     * the user is dragging it) */
    if (ed->sc_time && ed->field && ed->field->pressed != ed->sc_time) {
        const float v = ed->play.active ? ed->play.t : 0.0f;
        if (fabsf(v - ed->tl_pushed) > 0.05f) {
            ed->sc_time->value[CP_COARSE] = v;
            ed->sc_time->value[CP_FINE] = 0.0f;
            ed->sc_time->repaint = true;
            ed->tl_pushed = v;
        }
    }
}

static inline Entity* wool_find_readout(Entity* restrict slider) {
    if (!slider || slider->type != ST_SLIDER || !slider->parent) return nullptr;
    Entity* best = nullptr;
    const Node* node = slider->parent;
    for (uint32_t i = 0; i < node->entities; ++i) {
        Entity* e = &node->at[i];
        if (e == slider || e->type != ST_TEXTBOX) continue;
        if (e->bounds.t != slider->bounds.t || e->bounds.l <= slider->bounds.l) continue;
        if (!best || e->bounds.l < best->bounds.l) best = e;
    }
    return best;
}

static inline void wool_sync_readouts(Wool* restrict ed) {
    Field* f = ed->field;
    for (uint32_t n = 0; n < f->nodes; ++n) {
        Node* node = &f->node[n];
        for (uint32_t i = 0; i < node->entities; ++i) {
            Entity* e = &node->at[i];
            if (e->type != ST_SLIDER) continue;
            if (e->value[CP_FINE] != 0.0f) {
                e->value[CP_COARSE] += e->value[CP_FINE];
                e->value[CP_FINE] = 0.0f;
            }
            Entity* ro = wool_find_readout(e);
            if (!ro) continue;
            const float v = e->value[CP_COARSE];
            const Slider* sl =e->extension;
            char buf[24];
            if (sl && sl->step[CP_FINE] == 0.0f) snprintf(buf, sizeof buf, "%.0f", (double)v);
            else snprintf(buf, sizeof buf, "%.2f", (double)v);
            Textbox* tb =ro->extension;
            if (tb && strcmp(tb->text, buf) != 0) field_set_text_data(ro, buf);
        }
    }
}

/* --- event handling ---------------------------------------------------------------- */

static inline void wool_window_to_field(const Wool* restrict ed, SDL_Window* window,
                                        double x, double y, int* restrict fx, int* restrict fy) {
    int ww = 1, wh = 1;
    SDL_GetWindowSize(window, &ww, &wh);
    const double sx = ww > 0 ? (double)ed->field->width / (double)ww : 1.0;
    const double sy = wh > 0 ? (double)ed->field->height / (double)wh : 1.0;
    *fx = (int)(x * sx);
    *fy = (int)(y * sy);
}

static inline void wool_press(Wool* restrict ed, int x, int y, uint32_t bm) {
    Field* f = ed->field;
    field_hit_test_down(f, x, y, bm);
    /* ST_ENVELOPE press/drag/release are owned by the field plugin itself */
    if (f->pressed == ed->viewport && bm == LMB) {
        WoolHit hit;
        if (wool_pick_at(ed, x, y, &hit)) {
            wool_trigger(ed, hit.px, hit.py, hit.pz);
        } else {
            float wx, wy;
            wool_viewport_pick_plane(ed->viewport, x, y, 6, &wx, &wy);
            wool_trigger(ed, wx, wy, 6.0f);
        }
    }
}

static inline void wool_release(Wool* restrict ed, int x, int y, uint32_t bm) {
    (void)x; (void)y;
    field_hit_test_up(ed->field, x, y, bm);
}

static inline void wool_cursor_at(Wool* restrict ed, int fx, int fy) {
    Field* f = ed->field;
    if (f->drag || f->pressed) field_hit_test_drag(f, fx, fy);
    else field_hit_test(f, fx, fy);
    if (ed->viewport && f->pressed != ed->viewport) {
        WoolHit hit;
        if (wool_pick_at(ed, fx, fy, &hit))
            wool_viewport_set_hover(ed->viewport, true, hit.px, hit.py, hit.pz);
        else
            wool_viewport_set_hover(ed->viewport, false, 0, 0, 0);
    }
}

static inline void wool_handle_event(Wool* restrict ed, const SDL_Event* restrict e) {
    switch (e->type) {
        case SDL_EVENT_QUIT:
            /* WOOL_IGNORE_QUIT=1 (debug hook, e.g. headless X servers that push a
             * quit right after map): keep running so WOOL_TEST_QUIT_AT governs */
            if (!getenv("WOOL_IGNORE_QUIT")) ed->quit = true;
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESIZED: {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(ed->window, &w, &h);
            if (w > 0 && h > 0) { ed->pending_w = (uint32_t)w; ed->pending_h = (uint32_t)h; }
            break;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            if (!ed->field) break;
            int fx, fy;
            wool_window_to_field(ed, ed->window, e->motion.x, e->motion.y, &fx, &fy);
            wool_cursor_at(ed, fx, fy);
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (!ed->field) break;
            ed->input_dirty = true;
            int fx, fy;
            wool_window_to_field(ed, ed->window, e->button.x, e->button.y, &fx, &fy);
            const uint32_t bm = e->button.button == SDL_BUTTON_LEFT  ? LMB :
                                e->button.button == SDL_BUTTON_RIGHT ? RMB : MMB;
            if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) wool_press(ed, fx, fy, bm);
            else wool_release(ed, fx, fy, bm);
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            if (!ed->field) break;
            ed->input_dirty = true;
            int fx, fy;
            wool_window_to_field(ed, ed->window, e->wheel.mouse_x, e->wheel.mouse_y, &fx, &fy);
            field_scroll(ed->field, fx, fy, (int)e->wheel.x, (int)e->wheel.y);
            break;
        }
        case SDL_EVENT_KEY_DOWN:
            ed->input_dirty = true;
            if (e->key.key == SDLK_ESCAPE) ed->quit = true;
            break;
        default:
            break;
    }
}

static inline void wool_pump_events(Wool* restrict ed, int wait_ms) {
    SDL_Event e;
    if (wait_ms > 0) {
        if (!SDL_WaitEventTimeout(&e, wait_ms)) return;
        wool_handle_event(ed, &e);
    }
    while (SDL_PollEvent(&e))
        wool_handle_event(ed, &e);
}

/* --- uploads / resize ---------------------------------------------------------------- */

static inline void wool_upload_all(Wool* restrict ed) {
    renderer_upload_layer(&ed->renderer, R_LAYER_BG, ed->field->layer[BG]->data, ed->field->layer[BG]->width, ed->field->layer[BG]->height);
    renderer_upload_layer(&ed->renderer, R_LAYER_NG, ed->field->layer[NG]->data, ed->field->layer[NG]->width, ed->field->layer[NG]->height);
    renderer_upload_layer(&ed->renderer, R_LAYER_FG, ed->field->layer[FG]->data, ed->field->layer[FG]->width, ed->field->layer[FG]->height);
    renderer_upload_layer(&ed->renderer, R_LAYER_TL, ed->field->layer[TL]->data, ed->field->layer[TL]->width, ed->field->layer[TL]->height);
    renderer_upload_layer(&ed->renderer, R_LAYER_ST, ed->field->layer[ST]->data, ed->field->layer[ST]->width, ed->field->layer[ST]->height);
    renderer_upload_layer(&ed->renderer, R_LAYER_SN, ed->field->layer[SN]->data, ed->field->layer[SN]->width, ed->field->layer[SN]->height);
}

static inline void wool_upload_dirty(Wool* restrict ed) {
    static const int map[][2] = {
        { R_LAYER_BG, BG }, { R_LAYER_NG, NG }, { R_LAYER_FG, FG },
        { R_LAYER_TL, TL }, { R_LAYER_ST, ST }, { R_LAYER_SN, SN },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        Frame* fr = ed->field->layer[map[i][1]];
        if (!fr->is_dirty) continue;
        renderer_update_layer_rect(&ed->renderer, map[i][0], fr->data, fr->width, fr->height,
                                   fr->dirty.l, fr->dirty.t,
                                   fr->dirty.r - fr->dirty.l + 1,
                                   fr->dirty.b - fr->dirty.t + 1);
        fr->is_dirty = false;
    }
}

static inline void wool_stencils_after_resize(Wool* restrict ed) {
    Node* vn = ed->viewport_node;
    if (!vn || !ed->viewport) return;
    const ltrb32u local = { 0, 0, vn->width - 1, vn->height - 1 };
    field_draw_ltrb_f(&vn->buffer, &local, ed->viewport->index);
    field_rebuild_stencils(ed->field);
}

static inline void wool_apply_pending_resize(Wool* restrict ed) {
    if (!ed->pending_w) return;
    const uint32_t w = ed->pending_w, h = ed->pending_h;
    ed->pending_w = 0;
    field_resize_field(ed->field, w, h);
    Node* vn = ed->viewport_node;
    Entity* frame = &vn->at[0];
    ed->viewport->bounds.l = frame->bounds.l;
    ed->viewport->bounds.t = frame->bounds.t;
    wool_viewport_set_size(ed->viewport, vn->width, vn->height);
    wool_stencils_after_resize(ed);
    if (renderer_resize(&ed->renderer, RENDERER_WINDOW_SDL3(ed->window), w, h))
        wool_upload_all(ed);
#if defined(WOOL_RENDERER_VULKAN)
    if (ed->use_gpu) preview_gpu_resize(&ed->gpu, &ed->renderer, w, h);
#endif
    ed->field->repaint = true;
}
