/**
 * @file src/effect.h
 * @brief Wool's effect model — a time-parameterized composition of four
 *        layers (light / blast / sparks / smoke), each driven by curves and
 *        sliders. Stage 1 is a RACK, not a node editor.
 *
 * Export format (the loom connection): one s7 file per effect — an
 * association list with (version 1) first, then named parameter blocks per
 * layer: (light …) (blast …) (sparks …) (smoke …). Curves are stored as
 * control-point arrays ((t v) …) with t normalised to [0,1] over the layer's
 * lifetime. Human-editable, hot-reloadable: the file is parsed with the real
 * s7 reader (effect_load), never with ad-hoc text scanning. Loom's loader
 * (separate PR) reads the same table and evaluates the curves in C —
 * per-frame evaluation in C, parameters in s7, the standard loom split.
 *
 * Floats are written with %.9g (FLT_DECIMAL_DIG) so a save→load round-trip
 * is bit-exact for float32 — pinned by wool-tests.
 */
#pragma once

#include "geom.h"     /* WoolPointLight */
#include "wfield.h"   /* wf_hash3d (deterministic spawn seeds) */
#include "s7/s7.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WOOL_CURVE_MAX 8
#define WOOL_EFFECT_VERSION 1

/** @brief One curve control point: t in [0,1] (normalised layer lifetime),
 *         v = value. Points are kept sorted by t. */
typedef struct { float t, v; } WCurvePt;

typedef struct {
    WCurvePt p[WOOL_CURVE_MAX];
    int n;               ///< number of control points (>= 1)
} WCurve;

static inline void wcurve_init(WCurve* c, int n, const float* tv) {
    if (n < 1) n = 1;
    if (n > WOOL_CURVE_MAX) n = WOOL_CURVE_MAX;
    c->n = n;
    for (int i = 0; i < n; ++i) { c->p[i].t = tv[2 * i]; c->p[i].v = tv[2 * i + 1]; }
    /* sort by t (insertion, tiny n) */
    for (int i = 1; i < n; ++i) {
        WCurvePt k = c->p[i];
        int j = i - 1;
        while (j >= 0 && c->p[j].t > k.t) { c->p[j + 1] = c->p[j]; --j; }
        c->p[j + 1] = k;
    }
}

/**
 * @brief Evaluate the curve at t in [0,1]: clamped outside, Catmull-Rom cubic
 *        Hermite between control points (tangents from the neighbouring
 *        points, clamped at the ends). Deterministic: identical inputs give
 *        bitwise-identical floats on every run (pinned by wool-tests).
 */
static inline float wcurve_eval(const WCurve* restrict c, float t) {
    const int n = c->n;
    if (n <= 1 || t <= c->p[0].t) return c->p[0].v;
    if (t >= c->p[n - 1].t) return c->p[n - 1].v;
    int i = 0;
    while (i < n - 2 && t > c->p[i + 1].t) ++i;
    const float t0 = c->p[i].t, t1 = c->p[i + 1].t;
    const float v0 = c->p[i].v, v1 = c->p[i + 1].v;
    const float v_m = i > 0 ? c->p[i - 1].v : v0;
    const float v_p = i + 2 < n ? c->p[i + 2].v : v1;
    const float t_m = i > 0 ? c->p[i - 1].t : 2.0f * t0 - t1;
    const float t_p = i + 2 < n ? c->p[i + 2].t : 2.0f * t1 - t0;
    const float h = t1 - t0;
    const float s = (t - t0) / (h > 1e-12f ? h : 1e-12f);
    /* Catmull-Rom tangents (scaled by segment length) */
    const float m0 = (v1 - v_m) / (t1 - t_m > 1e-12f ? (t1 - t_m) : 1e-12f) * h;
    const float m1 = (v_p - v0) / (t_p - t0 > 1e-12f ? (t_p - t0) : 1e-12f) * h;
    const float s2 = s * s, s3 = s2 * s;
    return (2.0f * s3 - 3.0f * s2 + 1.0f) * v0 + (s3 - 2.0f * s2 + s) * m0
         + (-2.0f * s3 + 3.0f * s2) * v1 + (s3 - s2) * m1;
}

/** @brief Peak of the curve over [0,1] (65 samples — deterministic; the
 *         Catmull-Rom spline can overshoot between control points, so the
 *         peak is sampled, not taken from the points). */
static inline float wcurve_peak(const WCurve* restrict c) {
    float m = 0.0f;
    for (int i = 0; i <= 64; ++i) {
        const float v = wcurve_eval(c, (float)i / 64.0f);
        if (v > m) m = v;
    }
    return m;
}

/* --- the four layers ---------------------------------------------------------- */

/** @brief LIGHT — one transient point light driving the preview's point-light
 *         path (loom's unshadowed, distance-attenuated Lambert). The radius
 *         param scales the attenuation: att = I / (1 + 0.02*(d/r)^2), which
 *         reduces exactly to loom's att = I / (1 + 0.02*d^2) at r = 1. */
typedef struct {
    bool   enabled;
    float  lifetime;      ///< seconds
    float  r, g, b;       ///< base colour
    WCurve cr, cg, cb;     ///< colour ramp: per-channel multiplier over normalised
                           ///< lifetime (default flat 1.0 = base colour; a flash
                           ///< ramps white -> orange -> dark red)
    WCurve intensity;     ///< over normalised lifetime (absolute intensity)
    float  radius;        ///< attenuation radius (world units)
    float  ox, oy, oz;    ///< position offset from the hit point
} FxLight;

/** @brief BLAST core — a small dynamic mesh (analytic sphere deformed by the
 *         noise volume) scaled along the radius curve, emissive material. */
typedef struct {
    bool     enabled;
    float    lifetime;
    WCurve   radius;       ///< world radius over normalised lifetime
    WCurve   rise;         ///< world z-offset over normalised lifetime (fireball /
                           ///< mushroom stem rises; default flat 0)
    float    noise_amp;   ///< displacement amplitude (cells)
    uint32_t noise_seed;
    float    stretch;     ///< vertical (z) stretch
    float    r, g, b;    ///< emissive colour
} FxBlast;

/** @brief SPARKS — GPU-analytic particles: spawn state seeded from the blast
 *         noise seed; p += v*t and v.z -= g*t^2 are computed in the SHADER from
 *         spawn state (zero per-frame CPU update on the GPU path; the CPU
 *         path evaluates the identical formula for the headless capture). */
typedef struct {
    bool     enabled;
    float    lifetime;
    uint32_t count;       ///< particle count (a rack amount)
    WCurve   speed;       ///< initial speed scale over normalised lifetime
    float    gravity;     ///< downward acceleration (world z)
    float    size;        ///< billboard size (world units)
    uint32_t seed;
    float    r, g, b;
} FxSparks;

/* --- smoke solver / emission enums (exported as s7 symbols) --------------- */
#define WOOL_SOLVER_CURL 0   ///< v1 fake (semi-Lagrangian + buoyancy + curl noise)
#define WOOL_SOLVER_NS   1   ///< v2: incompressible Navier–Stokes on the MAC grid
#define WOOL_SMOKE_BURST    0
#define WOOL_SMOKE_PLUME    1
#define WOOL_SMOKE_MUSHROOM 2

/** @brief SMOKE — the volumetric layer (the sanctioned effects-overlay
 *         carve-out, see AGENTS.md): a coarse 3D grid raymarched per pixel
 *         with analytic lighting in a separate effects pass.
 *         v2 (solver = ns) runs Stam-style stable fluids on a staggered MAC
 *         grid coupled to the voxel terrain (see src/smoke.h); (solver curl)
 *         keeps the v1 model alive — in loom that is the far-field LOD
 *         impostor while near effects run full NS (the loom loader PR needs
 *         the same knob). All v2 keys are OPTIONAL in the s7 table: old
 *         effect files load unchanged and get these solver-default fallbacks. */
typedef struct {
    bool     enabled;
    float    lifetime;
    WCurve   emission;    ///< density injection rate over normalised lifetime
    float    buoyancy;    ///< upward acceleration per unit density (curl) / buoyancy gain (ns)
    float    dissipation; ///< per-second fractional mass loss
    float    expansion;   ///< grid growth factor per second
    float    scale;       ///< whole-cloud size multiplier (tile size + injection radius)
    uint32_t grid;        ///< density grid resolution (n^3), 32..96
    uint32_t steps;       ///< raymarch step count (bounded)
    uint32_t seed;        ///< noise volume seed
    float    r, g, b;     ///< tint (cool tint for the ns temperature lerp)
    /* --- v2 keys (additive; version stays 1) --- */
    int      solver;       ///< WOOL_SOLVER_*: ns | curl
    uint32_t iterations;   ///< Jacobi pressure iterations (default 30)
    float    vorticity;    ///< vorticity confinement strength ε (default 0.15)
    float    temperature;  ///< temperature scale driving buoyancy (default 1.0)
    float    hot[3];       ///< optional hot tint (ns temp lerp: cool=color -> hot)
    int      has_hot;      ///< 1 when hot[] is authored
    int      obstacles;    ///< terrain coupling on/off (default 1)
    int      mode;         ///< WOOL_SMOKE_*: burst | plume | mushroom
    float    perturb;      ///< injection noise amplitude (RT rollup seeding)
    uint32_t perturb_seed; ///< perturbation noise seed
} FxSmoke;

/** @brief The whole effect: version first, then the four named blocks. */
typedef struct {
    int      version;
    char     name[64];
    FxLight  light;
    FxBlast  blast;
    FxSparks sparks;
    FxSmoke  smoke;
} Effect;

/** @brief Live playback state (one trigger). paused/loop/has_origin are
 *         host-side preview instruments (timeline), never exported. */
typedef struct {
    bool  active;
    bool  paused;         ///< timeline PLAY/PAUSE
    bool  loop;           ///< timeline LOOP: wrap t to 0 at the end
    bool  has_origin;     ///< ox/oy/oz hold a real trigger point
    float t;              ///< seconds since trigger
    float ox, oy, oz;   ///< world origin (the picked surface point)
} EffectPlay;

static inline void effect_defaults(Effect* e) {
    memset(e, 0, sizeof *e);
    e->version = WOOL_EFFECT_VERSION;
    snprintf(e->name, sizeof e->name, "explosion_corrosive");
    /* light */
    e->light.enabled = true;
    e->light.lifetime = 1.2f;
    e->light.r = 1.0f; e->light.g = 0.55f; e->light.b = 0.2f;
    { const float tv[] = { 0.0f, 1.0f, 1.0f, 1.0f };   /* flat ramp = base colour */
      wcurve_init(&e->light.cr, 2, tv); wcurve_init(&e->light.cg, 2, tv);
      wcurve_init(&e->light.cb, 2, tv); }
    { const float tv[] = { 0.0f, 9.0f, 0.15f, 4.0f, 1.0f, 0.0f };
      wcurve_init(&e->light.intensity, 3, tv); }
    e->light.radius = 10.0f;
    e->light.ox = 0.0f; e->light.oy = 0.0f; e->light.oz = 1.5f;
    /* blast */
    e->blast.enabled = true;
    e->blast.lifetime = 0.8f;
    { const float tv[] = { 0.0f, 0.5f, 0.12f, 9.0f, 0.5f, 2.5f, 1.0f, 0.0f };
      wcurve_init(&e->blast.radius, 4, tv); }
    { const float tv[] = { 0.0f, 0.0f, 1.0f, 0.0f };   /* flat rise = no z-offset */
      wcurve_init(&e->blast.rise, 2, tv); }
    e->blast.noise_amp = 0.6f;
    e->blast.noise_seed = 20260101u;
    e->blast.stretch = 1.8f;
    e->blast.r = 1.0f; e->blast.g = 0.8f; e->blast.b = 0.4f;
    /* sparks */
    e->sparks.enabled = true;
    e->sparks.lifetime = 1.5f;
    e->sparks.count = 220;
    { const float tv[] = { 0.0f, 14.0f, 1.0f, 6.0f };
      wcurve_init(&e->sparks.speed, 2, tv); }
    e->sparks.gravity = 9.0f;
    e->sparks.size = 0.35f;
    e->sparks.seed = 777u;
    e->sparks.r = 1.0f; e->sparks.g = 0.7f; e->sparks.b = 0.3f;
    /* smoke */
    e->smoke.enabled = true;
    e->smoke.lifetime = 3.0f;
    { const float tv[] = { 0.0f, 1.0f, 0.3f, 0.6f, 1.0f, 0.0f };
      wcurve_init(&e->smoke.emission, 3, tv); }
    e->smoke.buoyancy = 2.8f;      /* stronger plume: reads bigger on the 96-wide stage */
    e->smoke.dissipation = 0.25f;  /* lower: smoke persists long enough to be seen */
    e->smoke.expansion = 0.8f;
    e->smoke.scale = 1.0f;         /* whole-cloud size multiplier (SIZE slider) */
    e->smoke.grid = 64;
    e->smoke.steps = 40;
    e->smoke.seed = 4242u;
    e->smoke.r = 0.25f; e->smoke.g = 0.24f; e->smoke.b = 0.26f;
    /* v2 solver defaults (solver-default fallbacks for old effect files) */
    e->smoke.solver = WOOL_SOLVER_NS;
    /* Default 60, not 30: wool-tests measures the post-projection divergence
     * residual vs iteration count (steady emission, warm-started Jacobi):
     * 20 -> 6.8e-2, 30 -> 1.4e-2, 40 -> 1.6e-3, 60 -> 2.8e-4, 80 -> 1.7e-4.
     * The acceptance pins residual < 1e-3 at the default count, so the default
     * is 60 (GPU cost delta measured in docs/perf-v2.md). */
    e->smoke.iterations = 60;
    e->smoke.vorticity = 0.15f;
    e->smoke.temperature = 1.0f;
    e->smoke.hot[0] = 1.0f; e->smoke.hot[1] = 0.9f; e->smoke.hot[2] = 0.8f;
    e->smoke.has_hot = 0;      /* default: no hot tint — cool = color */
    e->smoke.obstacles = 1;
    e->smoke.mode = WOOL_SMOKE_BURST;
    e->smoke.perturb = 0.2f;
    e->smoke.perturb_seed = 20260130u;
}

/* --- s7 export / import --------------------------------------------------------
 * The exported file is ONE datum (an alist). effect_save writes it as text;
 * effect_load parses it back with s7_eval_c_string and walks the alist with
 * s7_assoc — so hand edits and hot reload go through the real Scheme reader. */

static inline void fx_write_curve(FILE* f, const char* key, const WCurve* c) {
    fprintf(f, " (%s (", key);
    for (int i = 0; i < c->n; ++i)
        fprintf(f, "(%.9g %.9g)%s", (double)c->p[i].t, (double)c->p[i].v,
                i + 1 < c->n ? " " : "");
    fprintf(f, "))");
}

static inline bool effect_save(const Effect* e, const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "((version %d)\n (name \"%s\")\n", e->version, e->name);
    fprintf(f, " (light (enabled %d) (lifetime %.9g) (color %.9g %.9g %.9g)",
            e->light.enabled ? 1 : 0, (double)e->light.lifetime,
            (double)e->light.r, (double)e->light.g, (double)e->light.b);
    fx_write_curve(f, "cr", &e->light.cr);
    fx_write_curve(f, "cg", &e->light.cg);
    fx_write_curve(f, "cb", &e->light.cb);
    fx_write_curve(f, "intensity", &e->light.intensity);
    fprintf(f, " (radius %.9g) (offset %.9g %.9g %.9g))\n",
            (double)e->light.radius, (double)e->light.ox, (double)e->light.oy, (double)e->light.oz);
    fprintf(f, " (blast (enabled %d) (lifetime %.9g)",
            e->blast.enabled ? 1 : 0, (double)e->blast.lifetime);
    fx_write_curve(f, "radius", &e->blast.radius);
    fx_write_curve(f, "rise", &e->blast.rise);
    fprintf(f, " (noise %.9g) (seed %u) (stretch %.9g) (color %.9g %.9g %.9g))\n",
            (double)e->blast.noise_amp, e->blast.noise_seed, (double)e->blast.stretch,
            (double)e->blast.r, (double)e->blast.g, (double)e->blast.b);
    fprintf(f, " (sparks (enabled %d) (lifetime %.9g) (count %u)",
            e->sparks.enabled ? 1 : 0, (double)e->sparks.lifetime, e->sparks.count);
    fx_write_curve(f, "speed", &e->sparks.speed);
    fprintf(f, " (gravity %.9g) (size %.9g) (seed %u) (color %.9g %.9g %.9g))\n",
            (double)e->sparks.gravity, (double)e->sparks.size, e->sparks.seed,
            (double)e->sparks.r, (double)e->sparks.g, (double)e->sparks.b);
    fprintf(f, " (smoke (enabled %d) (lifetime %.9g)",
            e->smoke.enabled ? 1 : 0, (double)e->smoke.lifetime);
    fx_write_curve(f, "emission", &e->smoke.emission);
    fprintf(f, " (buoyancy %.9g) (dissipation %.9g) (expansion %.9g) (scale %.9g) (grid %u) (steps %u) (seed %u) (color %.9g %.9g %.9g)",
            (double)e->smoke.buoyancy, (double)e->smoke.dissipation, (double)e->smoke.expansion,
            (double)e->smoke.scale,
            e->smoke.grid, e->smoke.steps, e->smoke.seed,
            (double)e->smoke.r, (double)e->smoke.g, (double)e->smoke.b);
    /* v2 keys (additive, version stays 1). (solver curl) keeps the v1 model
     * alive — in loom it is the far-field LOD impostor while near effects
     * run full NS; the loom loader PR needs the same knob. */
    fprintf(f, " (solver %s) (iterations %u) (vorticity %.9g) (temperature %.9g)",
            e->smoke.solver == WOOL_SOLVER_NS ? "ns" : "curl",
            e->smoke.iterations, (double)e->smoke.vorticity, (double)e->smoke.temperature);
    if (e->smoke.has_hot)
        fprintf(f, " (hot %.9g %.9g %.9g)", (double)e->smoke.hot[0],
                (double)e->smoke.hot[1], (double)e->smoke.hot[2]);
    fprintf(f, " (obstacles %d) (mode %s) (perturb %.9g) (perturb-seed %u)))\n",
            e->smoke.obstacles ? 1 : 0,
            e->smoke.mode == WOOL_SMOKE_PLUME ? "plume" :
            e->smoke.mode == WOOL_SMOKE_MUSHROOM ? "mushroom" : "burst",
            (double)e->smoke.perturb, e->smoke.perturb_seed);
    fclose(f);
    return true;
}

/* --- reader helpers (s7 alist walking) --------------------------------------- */

static inline s7_pointer fx_assoc(s7_scheme* s7, s7_pointer alist, const char* key) {
    return s7_assoc(s7, s7_make_symbol(s7, key), alist);
}
static inline s7_pointer fx_val(s7_scheme* s7, s7_pointer alist, const char* key) {
    s7_pointer p = fx_assoc(s7, alist, key);
    return (p && s7_is_list(s7, p)) ? s7_cadr(p) : s7_undefined(s7);
}
/* Block form: the file stores (light (enabled 1) (lifetime ...) ...) — the
 * block's pair is (light (enabled 1) ...), so the inner alist is the CDR of
 * the pair, not the cadr. Scalars ((name "x")) use fx_val (cadr). */
static inline s7_pointer fx_block(s7_scheme* s7, s7_pointer alist, const char* key) {
    s7_pointer p = fx_assoc(s7, alist, key);
    return (p && s7_is_list(s7, p)) ? s7_cdr(p) : s7_undefined(s7);
}
static inline float fx_real(s7_scheme* s7, s7_pointer alist, const char* key, float def) {
    s7_pointer v = fx_val(s7, alist, key);
    return (s7_is_real(v) || s7_is_integer(v)) ? (float)s7_real(v) : def;
}
static inline long fx_int(s7_scheme* s7, s7_pointer alist, const char* key, long def) {
    s7_pointer v = fx_val(s7, alist, key);
    return (s7_is_integer(v) || s7_is_real(v)) ? (long)s7_real(v) : def;
}
static inline bool fx_bool(s7_scheme* s7, s7_pointer alist, const char* key, bool def) {
    s7_pointer v = fx_val(s7, alist, key);
    return (s7_is_integer(v) || s7_is_real(v)) ? (s7_real(v) != 0.0) : def;
}
/** @brief Symbol-valued enum key, e.g. (solver ns) | (mode mushroom).
 *         Returns: -1 = key missing (keep def), 0/1/2 = match against
 *         name0/name1/name2, -2 = some other symbol (keep def, forward-
 *         compatible). Integers map 0/1/2 directly. */
static inline int fx_enum3(s7_scheme* s7, s7_pointer alist, const char* key,
                           const char* name0, const char* name1, const char* name2) {
    s7_pointer v = fx_val(s7, alist, key);
    if (s7_is_symbol(v)) {
        const char* s = s7_symbol_name(v);
        if (s && strcmp(s, name0) == 0) return 0;
        if (s && strcmp(s, name1) == 0) return 1;
        if (s && strcmp(s, name2) == 0) return 2;
        return -2;
    }
    if (s7_is_integer(v) || s7_is_real(v)) {
        const long i = (long)s7_real(v);
        return (i >= 0 && i <= 2) ? (int)i : -2;
    }
    return -1;
}
static inline void fx_color(s7_scheme* s7, s7_pointer alist, const char* key,
                     float* r, float* g, float* b) {
    s7_pointer v = fx_block(s7, alist, key);   /* (color r g b) — flat block */
    if (s7_is_list(s7, v) && s7_list_length(s7, v) >= 3) {
        *r = (float)s7_real(s7_list_ref(s7, v, 0));
        *g = (float)s7_real(s7_list_ref(s7, v, 1));
        *b = (float)s7_real(s7_list_ref(s7, v, 2));
    }
}
static inline void fx_vec3(s7_scheme* s7, s7_pointer alist, const char* key,
                    float* x, float* y, float* z) {
    s7_pointer v = fx_block(s7, alist, key);   /* (offset x y z) — flat block */
    if (s7_is_list(s7, v) && s7_list_length(s7, v) >= 3) {
        *x = (float)s7_real(s7_list_ref(s7, v, 0));
        *y = (float)s7_real(s7_list_ref(s7, v, 1));
        *z = (float)s7_real(s7_list_ref(s7, v, 2));
    }
}
static inline void fx_curve(s7_scheme* s7, s7_pointer alist, const char* key, WCurve* c) {
    s7_pointer v = fx_val(s7, alist, key);
    if (!s7_is_list(s7, v)) return;
    const s7_int n = s7_list_length(s7, v);
    if (n < 1 || n > WOOL_CURVE_MAX) return;
    float tv[WOOL_CURVE_MAX * 2];
    for (s7_int i = 0; i < n; ++i) {
        s7_pointer pt = s7_list_ref(s7, v, i);
        if (!s7_is_list(s7, pt) || s7_list_length(s7, pt) < 2) return;
        tv[2 * i]     = (float)s7_real(s7_list_ref(s7, pt, 0));
        tv[2 * i + 1] = (float)s7_real(s7_list_ref(s7, pt, 1));
    }
    wcurve_init(c, (int)n, tv);
}

/**
 * @brief Load an effect table (s7 alist, version 1) from a file. Missing keys
 *         keep the current (default) values, so partial files are legal.
 *         Unknown keys are ignored (forward-compatible, like manifold).
 * @return true when the file parsed and had (version 1).
 */
static inline bool effect_load(Effect* e, const char* path, s7_scheme* s7) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    const long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char* buf = (char*)malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) { free(buf); fclose(fp); return false; }
    fclose(fp);
    buf[n] = '\0';
    /* The file is a bare association list — ((version 1) (name ...) ...) — i.e.
     * DATA, not code: (version 1) would eval as a call to an unbound `version`.
     * Quote-wrap the file text so eval returns the alist itself (human-editable
     * plain s7 data, exactly the export format). */
    char* q = (char*)malloc((size_t)n + 16);
    if (!q) { free(buf); return false; }
    memcpy(q, "(quote ", 7);
    memcpy(q + 7, buf, (size_t)n);
    memcpy(q + 7 + n, ")", 2);
    s7_pointer alist = s7_eval_c_string(s7, q);
    free(q);
    free(buf);
    if (!s7_is_list(s7, alist)) return false;
    s7_pointer ver = fx_val(s7, alist, "version");
    if (!s7_is_integer(ver) || s7_integer(ver) != WOOL_EFFECT_VERSION) return false;
    s7_pointer nm = fx_val(s7, alist, "name");
    if (s7_is_string(nm)) {
        const char* s = s7_string(nm);
        snprintf(e->name, sizeof e->name, "%s", s);
    }
    s7_pointer L = fx_block(s7, alist, "light");
    if (s7_is_list(s7, L)) {
        e->light.enabled   = fx_bool(s7, L, "enabled", e->light.enabled);
        e->light.lifetime  = fx_real(s7, L, "lifetime", e->light.lifetime);
        fx_color(s7, L, "color", &e->light.r, &e->light.g, &e->light.b);
        fx_curve(s7, L, "cr", &e->light.cr);
        fx_curve(s7, L, "cg", &e->light.cg);
        fx_curve(s7, L, "cb", &e->light.cb);
        fx_curve(s7, L, "intensity", &e->light.intensity);
        e->light.radius    = fx_real(s7, L, "radius", e->light.radius);
        fx_vec3(s7, L, "offset", &e->light.ox, &e->light.oy, &e->light.oz);
    }
    s7_pointer B = fx_block(s7, alist, "blast");
    if (s7_is_list(s7, B)) {
        e->blast.enabled   = fx_bool(s7, B, "enabled", e->blast.enabled);
        e->blast.lifetime  = fx_real(s7, B, "lifetime", e->blast.lifetime);
        fx_curve(s7, B, "radius", &e->blast.radius);
        fx_curve(s7, B, "rise", &e->blast.rise);
        e->blast.noise_amp = fx_real(s7, B, "noise", e->blast.noise_amp);
        e->blast.noise_seed = (uint32_t)fx_int(s7, B, "seed", e->blast.noise_seed);
        e->blast.stretch   = fx_real(s7, B, "stretch", e->blast.stretch);
        fx_color(s7, B, "color", &e->blast.r, &e->blast.g, &e->blast.b);
    }
    s7_pointer S = fx_block(s7, alist, "sparks");
    if (s7_is_list(s7, S)) {
        e->sparks.enabled   = fx_bool(s7, S, "enabled", e->sparks.enabled);
        e->sparks.lifetime  = fx_real(s7, S, "lifetime", e->sparks.lifetime);
        e->sparks.count     = (uint32_t)fx_int(s7, S, "count", e->sparks.count);
        fx_curve(s7, S, "speed", &e->sparks.speed);
        e->sparks.gravity   = fx_real(s7, S, "gravity", e->sparks.gravity);
        e->sparks.size      = fx_real(s7, S, "size", e->sparks.size);
        e->sparks.seed      = (uint32_t)fx_int(s7, S, "seed", e->sparks.seed);
        fx_color(s7, S, "color", &e->sparks.r, &e->sparks.g, &e->sparks.b);
    }
    s7_pointer K = fx_block(s7, alist, "smoke");
    if (s7_is_list(s7, K)) {
        e->smoke.enabled   = fx_bool(s7, K, "enabled", e->smoke.enabled);
        e->smoke.lifetime  = fx_real(s7, K, "lifetime", e->smoke.lifetime);
        fx_curve(s7, K, "emission", &e->smoke.emission);
        e->smoke.buoyancy    = fx_real(s7, K, "buoyancy", e->smoke.buoyancy);
        e->smoke.dissipation = fx_real(s7, K, "dissipation", e->smoke.dissipation);
        e->smoke.expansion   = fx_real(s7, K, "expansion", e->smoke.expansion);
        e->smoke.scale       = fx_real(s7, K, "scale", e->smoke.scale);
        e->smoke.grid        = (uint32_t)fx_int(s7, K, "grid", e->smoke.grid);
        e->smoke.steps       = (uint32_t)fx_int(s7, K, "steps", e->smoke.steps);
        e->smoke.seed        = (uint32_t)fx_int(s7, K, "seed", e->smoke.seed);
        fx_color(s7, K, "color", &e->smoke.r, &e->smoke.g, &e->smoke.b);
        /* v2 keys — all optional; missing keys keep the solver defaults */
        {
            const int sv = fx_enum3(s7, K, "solver", "curl", "ns", "ns");
            if (sv == 0) e->smoke.solver = WOOL_SOLVER_CURL;
            else if (sv == 1) e->smoke.solver = WOOL_SOLVER_NS;
        }
        e->smoke.iterations  = (uint32_t)fx_int(s7, K, "iterations", e->smoke.iterations);
        e->smoke.vorticity   = fx_real(s7, K, "vorticity", e->smoke.vorticity);
        e->smoke.temperature = fx_real(s7, K, "temperature", e->smoke.temperature);
        if (fx_assoc(s7, K, "hot") && s7_is_list(s7, fx_assoc(s7, K, "hot"))) {
            fx_color(s7, K, "hot", &e->smoke.hot[0], &e->smoke.hot[1], &e->smoke.hot[2]);
            e->smoke.has_hot = 1;
        }
        e->smoke.obstacles   = fx_bool(s7, K, "obstacles", e->smoke.obstacles != 0) ? 1 : 0;
        {
            const int m = fx_enum3(s7, K, "mode", "burst", "plume", "mushroom");
            if (m >= 0) e->smoke.mode = m;
        }
        e->smoke.perturb      = fx_real(s7, K, "perturb", e->smoke.perturb);
        e->smoke.perturb_seed = (uint32_t)fx_int(s7, K, "perturb-seed", e->smoke.perturb_seed);
    }
    return true;
}

/* --- per-frame derivation (called by the preview every frame) ---------------- */

/** @brief The light layer's point light at time t (valid when returned true). */
static inline bool effect_light_at(const Effect* e, const EffectPlay* p, WoolPointLight* out) {
    if (!e->light.enabled || !p->active || p->t > e->light.lifetime) return false;
    const float lt = e->light.lifetime > 1e-6f ? p->t / e->light.lifetime : 1.0f;
    out->x = p->ox + e->light.ox;
    out->y = p->oy + e->light.oy;
    out->z = p->oz + e->light.oz;
    /* base colour x per-channel ramp (cr/cg/cb over normalised lifetime) */
    out->r = e->light.r * wcurve_eval(&e->light.cr, lt);
    out->g = e->light.g * wcurve_eval(&e->light.cg, lt);
    out->b = e->light.b * wcurve_eval(&e->light.cb, lt);
    out->intensity = wcurve_eval(&e->light.intensity, lt);
    return true;
}

/** @brief The blast layer's radius/stretch at time t (0 when expired). */
static inline float effect_blast_radius_at(const Effect* e, const EffectPlay* p) {
    if (!e->blast.enabled || !p->active || p->t > e->blast.lifetime) return 0.0f;
    const float lt = e->blast.lifetime > 1e-6f ? p->t / e->blast.lifetime : 1.0f;
    return wcurve_eval(&e->blast.radius, lt);
}

/** @brief The blast layer's z-rise at time t (0 when expired) — the fireball /
 *         mushroom stem lifts off over its lifetime. */
static inline float effect_blast_rise_at(const Effect* e, const EffectPlay* p) {
    if (!e->blast.enabled || !p->active || p->t > e->blast.lifetime) return 0.0f;
    const float lt = e->blast.lifetime > 1e-6f ? p->t / e->blast.lifetime : 1.0f;
    return wcurve_eval(&e->blast.rise, lt);
}

/** @brief The smoke layer's emission rate at time t (0 when expired). */
static inline float effect_smoke_emission_at(const Effect* e, const EffectPlay* p) {
    if (!e->smoke.enabled || !p->active || p->t > e->smoke.lifetime) return 0.0f;
    const float lt = e->smoke.lifetime > 1e-6f ? p->t / e->smoke.lifetime : 1.0f;
    return wcurve_eval(&e->smoke.emission, lt);
}

/** @brief Smoke opacity alpha in [0,1] driven by the emission ENVELOPE:
 *         s = t/lifetime clamped to [0,1], alpha = clamp01(curve(s)/peak).
 *         The envelope's shape IS the fade — its end point (default v = 0)
 *         drives alpha to exactly 0.0 at the end of the smoke lifetime.
 *         (Not gated on p->active: after expiry s clamps to 1 -> curve end.) */
static inline float effect_smoke_alpha_at(const Effect* restrict e, const EffectPlay* restrict p) {
    const float life = e->smoke.lifetime;
    const float s = life > 1e-6f ? fminf(fmaxf(p->t / life, 0.0f), 1.0f) : 1.0f;
    const float v = wcurve_eval(&e->smoke.emission, s);
    const float peak = wcurve_peak(&e->smoke.emission);
    return peak > 1e-6f ? fminf(fmaxf(v / peak, 0.0f), 1.0f) : 0.0f;
}

/** @brief Spark spawn record (shared by the GPU vertex buffer and the CPU
 *         path): p(t) = pos + dir*speed*t, with p.z -= 0.5*g*t^2 — computed in
 *         the shader from this state (zero per-frame CPU update on the GPU
 *         path). */
typedef struct {
    float pos[3];
    float dir[3];
    float speed;
    float size;
    uint32_t seed;
} WSpark;

/** @brief Spawn the spark set deterministically from the sparks layer's seed
 *         (blast noise seed mixed in), on a sphere around the origin. */
static inline void effect_sparks_spawn(const Effect* e, const EffectPlay* p, WSpark* out) {
    const uint32_t n = e->sparks.count;
    const float r0 = 0.5f + 0.5f * fabsf(effect_blast_radius_at(e, p));
    const float sp0 = wcurve_eval(&e->sparks.speed, 0.0f);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t h1 = wf_hash3d((int32_t)i, 1, 0, e->sparks.seed ^ e->blast.noise_seed);
        const uint32_t h2 = wf_hash3d((int32_t)i, 2, 0, e->sparks.seed ^ e->blast.noise_seed);
        const uint32_t h3 = wf_hash3d((int32_t)i, 3, 0, e->sparks.seed ^ e->blast.noise_seed);
        /* uniform-ish direction on the sphere from 3 hashes */
        const float z  = ((float)(h1 >> 8) / 16777216.0f) * 2.0f - 1.0f;
        const float ph = ((float)(h2 >> 8) / 16777216.0f) * 6.2831853f;
        const float rr = sqrtf(fmaxf(0.0f, 1.0f - z * z));
        WSpark* s = &out[i];
        s->dir[0] = rr * cosf(ph);
        s->dir[1] = rr * sinf(ph);
        s->dir[2] = z;
        s->pos[0] = p->ox + s->dir[0] * r0;
        s->pos[1] = p->oy + s->dir[1] * r0;
        s->pos[2] = p->oz + s->dir[2] * r0;
        const float vary = 0.5f + ((float)(h3 >> 8) / 16777216.0f);
        s->speed = sp0 * vary;
        s->size = e->sparks.size * (0.6f + 0.4f * vary);
        s->seed = h1;
    }
}

/** @brief CPU-side spark position at time t (identical formula to the spark
 *         vertex shader: p += v*t; v.z -= g*t^2 integrated as -0.5*g*t^2). */
static inline void effect_spark_pos_at(const Effect* e, const WSpark* s, float t, float out[3]) {
    out[0] = s->pos[0] + s->dir[0] * s->speed * t;
    out[1] = s->pos[1] + s->dir[1] * s->speed * t;
    out[2] = s->pos[2] + s->dir[2] * s->speed * t - 0.5f * e->sparks.gravity * t * t;
}
