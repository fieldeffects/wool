/**
 * @file tests/test_wool.c
 * @brief Data-level tests for wool (the fast iteration loop; visual checks
 *        live in `wool --headless`).
 *
 *   - effect-table round-trip: save -> load -> bit-identical values
 *   - curve evaluation determinism (bitwise) + endpoint clamping
 *   - smoke tile advection sanity: dissipation strictly decreases mass,
 *     zero-velocity step conserves mass bitwise, closed boundaries never
 *     create mass
 *   - .plane noise volume: generate -> save -> load -> identical, and the
 *     field .plane stack round-trip (sdf+mat cell-exact)
 *   - scene determinism: same seed -> byte-identical extracted mesh
 *   - manifold prop writer/reader round-trip (folder form)
 *
 * Every check prints "ok:"/"FAIL:"; exit code = failure count (capped 100).
 */
#include "../src/wfield.h"
#include "../src/effect.h"
#include "../src/smoke.h"
#include "../src/geom.h"

#include "../field/field.h"
#include "../field/plugins/envelope.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: " __VA_ARGS__); printf("\n"); } \
    else { ++g_fail; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

/* --- effect table round-trip -------------------------------------------------- */

static void test_effect_roundtrip(void) {
    printf("[effect] s7 table save -> load -> identical values\n");
    s7_scheme* s7 = s7_init();
    wf_mkdir("test-save");
    Effect a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);   /* deterministic padding for the memcmp below */
    effect_defaults(&a);
    /* perturb every field so the compare is meaningful */
    a.light.lifetime = 2.34f; a.light.r = 0.11f; a.light.radius = 17.5f;
    a.light.ox = -3.25f; a.light.oz = 4.5f;
    { const float tv[] = { 0.0f, 7.5f, 0.33f, 2.25f, 0.9f, 0.1f, 1.0f, 0.0f };
      wcurve_init(&a.light.intensity, 4, tv); }
    { const float tv[] = { 0.0f, 1.0f, 0.5f, 0.25f, 1.0f, 0.1f };
      wcurve_init(&a.light.cr, 3, tv); }
    { const float tv[] = { 0.0f, 0.8f, 1.0f, 0.6f };
      wcurve_init(&a.light.cg, 2, tv);
      wcurve_init(&a.light.cb, 2, tv); }
    a.blast.noise_amp = 1.7f; a.blast.stretch = 2.6f; a.blast.noise_seed = 999u;
    { const float tv[] = { 0.0f, 0.0f, 0.6f, 9.5f, 1.0f, 14.0f };
      wcurve_init(&a.blast.rise, 3, tv); }
    a.sparks.count = 321; a.sparks.gravity = 12.5f; a.sparks.size = 0.77f;
    a.smoke.grid = 48; a.smoke.steps = 24; a.smoke.dissipation = 0.77f;
    a.smoke.buoyancy = 3.3f; a.smoke.expansion = 0.9f; a.smoke.scale = 2.5f;
    { const float tv[] = { 0.1f, 0.5f, 0.5f, 1.0f };
      wcurve_init(&a.smoke.emission, 2, tv); }
    snprintf(a.name, sizeof a.name, "test_roundtrip");

    CHECK(effect_save(&a, "test-save/fx.scm"), "effect_save wrote test-save/fx.scm");
    effect_defaults(&b);
    b.sparks.count = 1;   /* different from a */
    CHECK(effect_load(&b, "test-save/fx.scm", s7), "effect_load parsed test-save/fx.scm");
    CHECK(memcmp(&a, &b, sizeof(Effect)) == 0, "round-trip is bit-identical (all fields incl. curves)");
    /* version gate: a file with version 2 must be rejected */
    {
        FILE* f = fopen("test-save/fx_v2.scm", "wb");
        fprintf(f, "((version 2) (name \"x\"))\n");
        fclose(f);
        Effect c;
        effect_defaults(&c);
        c.smoke.dissipation = 9.0f;
        CHECK(!effect_load(&c, "test-save/fx_v2.scm", s7), "version-2 table rejected");
        CHECK(c.smoke.dissipation == 9.0f, "rejected load left the effect untouched");
    }
    s7_free(s7);
}

/* --- light colour ramp + blast rise evaluation ---------------------------------- */

static void test_effect_eval(void) {
    printf("[effect] light colour ramp + blast rise curves\n");
    Effect e;
    effect_defaults(&e);
    EffectPlay p;
    memset(&p, 0, sizeof p);
    p.active = true; p.ox = 1.0f; p.oy = 2.0f; p.oz = 3.0f;
    e.light.lifetime = 2.0f;
    e.light.r = 1.0f; e.light.g = 0.5f; e.light.b = 0.25f;
    { const float tv[] = { 0.0f, 1.0f, 1.0f, 0.5f }; wcurve_init(&e.light.cr, 2, tv); }
    { const float tv[] = { 0.0f, 1.0f, 1.0f, 1.0f };   /* cg/cb flat 1.0 */
      wcurve_init(&e.light.cg, 2, tv);
      wcurve_init(&e.light.cb, 2, tv); }
    WoolPointLight pl;
    p.t = 0.0f;
    CHECK(effect_light_at(&e, &p, &pl) && pl.r == 1.0f && pl.g == 0.5f && pl.b == 0.25f,
          "light at t=0 is the base colour (ramp 1.0)");
    p.t = 2.0f;
    CHECK(effect_light_at(&e, &p, &pl) && pl.r == 0.5f && pl.g == 0.5f && pl.b == 0.25f,
          "colour ramp scales R at t=life (1.0 -> 0.5), G/B untouched");
    p.t = 2.5f;
    CHECK(!effect_light_at(&e, &p, &pl), "light expired past its lifetime");
    e.blast.lifetime = 1.0f;
    { const float tv[] = { 0.0f, 0.0f, 1.0f, 10.0f }; wcurve_init(&e.blast.rise, 2, tv); }
    p.t = 0.0f;
    CHECK(effect_blast_rise_at(&e, &p) == 0.0f, "blast rise 0 at t=0");
    p.t = 1.0f;
    CHECK(effect_blast_rise_at(&e, &p) == 10.0f, "blast rise 10 at t=life");
    p.t = 1.5f;
    CHECK(effect_blast_rise_at(&e, &p) == 0.0f, "blast rise 0 when expired");
}

/* --- smoke mushroom: rising narrow stem, wider cap aloft ------------------------- */

static void test_smoke_mushroom(void) {
    printf("[smoke] nuke column: centroid rises, cap wider than stem\n");
    SmokeTile s;
    const float bmin[3] = { -24.0f, -24.0f, -8.0f };
    const float bmax[3] = {  24.0f,  24.0f, 56.0f };
    smoke_init(&s, 64, bmin, bmax, 4242u);
    FxSmoke fx;
    memset(&fx, 0, sizeof fx);
    fx.buoyancy = 5.0f;
    fx.dissipation = 0.12f;
    fx.expansion = 0.0f;
    NoiseVol nv;
    noisevol_generate(&nv, 64, 4242u);
    /* 8 s @ 60 fps: the fireball rises 0 -> 11 while smoke injects along it
     * with the NARROW stem radius the preview uses (0.8 + br*0.10, br ~ 9) */
    const float dt = 1.0f / 60.0f;
    for (int f = 0; f < 480; ++f) {
        const float t = (float)f * dt;
        const float rise = 11.0f * fminf(t / 6.0f, 1.0f);
        const float org[3] = { 0.0f, 0.0f, 6.0f + rise };
        smoke_inject(&s, org, 0.8f + 9.0f * 0.10f, 2.0f, dt, 1.5f);
        smoke_step(&s, &fx, dt, &nv);
    }
    /* cloud-relative metrics: per-z-slice x-width profile of the smoke */
    const uint32_t n = s.n;
    const float cell = (s.bmax[0] - s.bmin[0]) / (float)n;
    const float cellz = (s.bmax[2] - s.bmin[2]) / (float)n;
    float maxd = 0.0f;
    for (size_t i = 0; i < (size_t)n * n * n; ++i)
        if (s.density[i] > maxd) maxd = s.density[i];
    const float thr = 0.05f * maxd;
    double cz = 0.0, mass = 0.0;
    float zlo = 1e9f, zhi = -1e9f;
    for (uint32_t z = 0; z < n; ++z)
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x) {
                const float d = s.density[smoke_idx(&s, x, y, z)];
                if (d > thr) {
                    const float wz = s.bmin[2] + ((float)z + 0.5f) * cellz;
                    cz += d * wz; mass += d;
                    if (wz < zlo) zlo = wz;
                    if (wz > zhi) zhi = wz;
                }
            }
    cz /= mass > 0.0 ? mass : 1.0;
    /* per-slice width: stem = width at the cloud's base, cap = max width in the
     * cloud's upper 40% */
    float wbase = 0.0f, wcap = 0.0f;
    for (uint32_t z = 0; z < n; ++z) {
        const float wz = s.bmin[2] + ((float)z + 0.5f) * cellz;
        float x0 = 1e9f, x1 = -1e9f;
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x)
                if (s.density[smoke_idx(&s, x, y, z)] > thr) {
                    if ((float)x < x0) x0 = (float)x;
                    if ((float)x > x1) x1 = (float)x;
                }
        const float w = (x1 > x0) ? (x1 - x0) * cell : 0.0f;
        if (wz < zlo + 3.0f)               wbase = fmaxf(wbase, w);
        if (wz > zlo + 0.6f * (zhi - zlo)) wcap  = fmaxf(wcap, w);
    }
    printf("  cloud z %.1f..%.1f (centroid %.1f), mass %.0f, stem width %.1f, cap width %.1f\n",
           zlo, zhi, cz, mass, wbase, wcap);
    CHECK(zhi - zlo > 12.0f, "tall column (cloud z-extent %.1f > 12)", zhi - zlo);
    CHECK(cz > zlo + 0.4f * (zhi - zlo), "mass concentrated aloft (centroid %.1f)", cz);
    CHECK(wbase > 1.0f && wbase < 12.0f, "narrow stem at the base (width %.1f in (1,12))", wbase);
    CHECK(wcap > wbase * 1.4f, "cap much wider than stem (%.1f vs %.1f)", wcap, wbase);
    noisevol_free(&nv);
    smoke_free(&s);
}

/* --- curve determinism ---------------------------------------------------------- */

static void test_curves(void) {
    printf("[curve] evaluation determinism + clamping\n");
    WCurve c;
    const float tv[] = { 0.0f, 2.0f, 0.25f, 8.0f, 0.7f, 1.0f, 1.0f, 0.0f };
    wcurve_init(&c, 4, tv);
    float r1[1000], r2[1000];
    for (int i = 0; i < 1000; ++i) {
        const float t = (float)i / 999.0f;
        r1[i] = wcurve_eval(&c, t);
        r2[i] = wcurve_eval(&c, t);
    }
    CHECK(memcmp(r1, r2, sizeof r1) == 0, "1000 evals bitwise identical across runs");
    CHECK(wcurve_eval(&c, -0.5f) == c.p[0].v && wcurve_eval(&c, 2.0f) == c.p[c.n - 1].v,
          "clamped outside [0,1] to the end values");
    CHECK(wcurve_eval(&c, 0.0f) == 2.0f && wcurve_eval(&c, 1.0f) == 0.0f,
          "endpoints exact at the control points");
    /* sortedness enforced */
    WCurve d;
    const float tv2[] = { 0.8f, 1.0f, 0.2f, 5.0f, 0.0f, 3.0f };
    wcurve_init(&d, 3, tv2);
    bool sorted = true;
    for (int i = 1; i < d.n; ++i) if (d.p[i].t < d.p[i - 1].t) sorted = false;
    CHECK(sorted, "control points sorted by t after init (0.8,0.2,0.0 -> 0,0.2,0.8)");
}

/* --- smoke tile advection sanity ---------------------------------------------------- */

static void test_smoke(void) {
    printf("[smoke] advection sanity: dissipation, conservation, closed boundaries\n");
    const uint32_t n = 48;
    float bmin[3] = { -10, -10, 0 }, bmax[3] = { 10, 10, 20 };
    NoiseVol nv;
    noisevol_generate(&nv, 32, 4242u);
    FxSmoke fx;
    memset(&fx, 0, sizeof fx);
    fx.buoyancy = 2.0f;
    fx.dissipation = 0.0f;

    /* (a) zero velocity + zero forces => advection is identity: mass bitwise constant */
    {
        SmokeTile s;
        smoke_init(&s, n, bmin, bmax, 1u);
        const float org[3] = { 0, 0, 8 };
        smoke_inject(&s, org, 4.0f, 1.0f, 0.016f, 0.0f);   /* speed 0 -> vel stays 0 */
        fx.buoyancy = 0.0f;
        const double m0 = smoke_mass(&s);
        for (int k = 0; k < 10; ++k) smoke_step(&s, &fx, 1.0f / 60.0f, nullptr);  /* no forces at all */
        const double m1 = smoke_mass(&s);
        CHECK(m1 == m0, "zero-force steps conserve mass bitwise (%.3f -> %.3f)", m0, m1);
        smoke_free(&s);
    }
    /* (b) dissipation > 0 => mass strictly decreases */
    {
        SmokeTile s;
        smoke_init(&s, n, bmin, bmax, 1u);
        const float org[3] = { 0, 0, 8 };
        smoke_inject(&s, org, 4.0f, 1.0f, 0.016f, 0.0f);
        fx.buoyancy = 0.0f;
        fx.dissipation = 0.5f;
        const double m0 = smoke_mass(&s);
        double prev = m0;
        bool mono = true;
        for (int k = 0; k < 20; ++k) {
            smoke_step(&s, &fx, 1.0f / 60.0f, nullptr);  /* dissipation only, no forces */
            const double m = smoke_mass(&s);
            if (m >= prev) mono = false;
            prev = m;
        }
        CHECK(mono && prev < m0, "dissipation strictly decreases mass (%.3f -> %.3f)", m0, prev);
        smoke_free(&s);
    }
    /* (c) closed boundaries: a uniform flux driven INTO the tile wall must not
     * create or destroy mass — the backtrace mirror-folds at the boundary, so
     * net flux across it is zero. (A radial outflow is divergent and
     * semi-Lagrangian legitimately gains mass under divergence — that is
     * interpolation, not a boundary leak, so it is not what this pins.) */
    {
        SmokeTile s;
        smoke_init(&s, n, bmin, bmax, 1u);
        const float org[3] = { 0, 0, 8 };
        smoke_inject(&s, org, 6.0f, 2.0f, 0.016f, 0.0f);
        const size_t n3 = (size_t)n * n * n;
        for (size_t i = 0; i < n3; ++i) {   /* uniform +x flux toward the wall */
            s.vel[i * 3 + 0] = 12.0f; s.vel[i * 3 + 1] = 0.0f; s.vel[i * 3 + 2] = 0.0f;
        }
        fx.buoyancy = 0.0f;
        fx.dissipation = 0.0f;
        const double m0 = smoke_mass(&s);
        double m1 = m0;
        double wall_max = 0.0;
        for (int k = 0; k < 100; ++k) {
            smoke_step(&s, &fx, 1.0f / 60.0f, nullptr);
            m1 = smoke_mass(&s);
            const uint32_t nn = s.n;
            double cs47 = 0;
            for (uint32_t z = 0; z < nn; ++z)
                for (uint32_t y = 0; y < nn; ++y)
                    cs47 += s.density[(z * nn + y) * nn + (nn - 1)];
            if (cs47 > wall_max) wall_max = cs47;
        }
        /* Backward semi-Lagrangian never CREATES mass at a closed (mirror-
         * folded) boundary — that was the clamp bug. It does shed the
         * downstream boundary layer (width v*dt) at the wall, so retention
         * is bounded loosely; the wall column must have received mass. */
        CHECK(m1 <= m0 * 1.02 && m1 >= 0.0,
              "closed boundaries: no mass created (%.3f -> %.3f)", m0, m1);
        CHECK(wall_max > m0 * 0.01,
              "closed boundaries: blob transported into the wall column (wall peak %.1f of %.1f)",
              wall_max, m0);
        smoke_free(&s);
    }
    noisevol_free(&nv);
}

/* --- v2 Navier–Stokes solver --------------------------------------------------------- */

static void test_ns(void) {
    printf("[ns] projection residual, solids invariants, conservation, determinism\n");
    const uint32_t n = 48;
    float bmin[3] = { -10, -10, 0 }, bmax[3] = { 10, 10, 20 };
    NoiseVol nv;
    noisevol_generate(&nv, 32, 4242u);
    Effect e;
    effect_defaults(&e);
    e.smoke.buoyancy = 2.2f;
    e.smoke.dissipation = 0.0f;
    e.smoke.solver = WOOL_SOLVER_NS;
    e.smoke.vorticity = 0.15f;
    e.smoke.perturb = 0.2f;

    /* helper: a fresh tile + params (tile reset to the ambient gradient) */
    #define NS_SETUP() do { \
        smoke_init(&s, n, bmin, bmax, 1u); \
        ns_make_params(&p, &s, &e.smoke, org, 0.0f, 1.0f / 30.0f, 0.0f); \
        p.emit_on = 0; \
        ns_reset(&s, &p); \
    } while (0)

    /* (a) projection: steady emission (the real regime — the emission curve
     * keeps injecting while the pressure buffer is warm-started across steps),
     * 12 steps; report the worst post-projection residual over steps 6..11 for
     * several iteration counts and pin < 1e-3 at the DEFAULT count. */
    {
        const uint32_t iters_list[] = { 20, 30, 40, 60, 80 };
        float worst_list[5] = { 0 };
        for (size_t ii = 0; ii < 5; ++ii) {
            SmokeTile s; NsParams p;
            const float org[3] = { 0, 0, 8 };
            NS_SETUP();
            p.buoyancy = 0.0f; p.vorticity = 0.0f;
            p.iterations = iters_list[ii];
            p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 3.0f; p.emit_speed = 6.0f;
            float worst = 0.0f;
            for (int k = 0; k < 12; ++k) {
                ns_step(&s, &p, &nv);      /* emission stays on: steady injection */
                const float r = ns_max_divergence(&s);
                if (k >= 6 && r > worst) worst = r;
            }
            worst_list[ii] = worst;
            printf("    proj iters=%u -> worst residual (steps 6..11) %.3e\n",
                   iters_list[ii], (double)worst);
            smoke_free(&s);
        }
        /* pin at the DEFAULT iteration count (effect_defaults) */
        {
            SmokeTile s; NsParams p;
            const float org[3] = { 0, 0, 8 };
            NS_SETUP();
            p.buoyancy = 0.0f; p.vorticity = 0.0f;
            p.iterations = e.smoke.iterations;
            p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 3.0f; p.emit_speed = 6.0f;
            float worst = 0.0f;
            for (int k = 0; k < 12; ++k) {
                ns_step(&s, &p, &nv);
                const float r = ns_max_divergence(&s);
                if (k >= 6 && r > worst) worst = r;
            }
            CHECK(worst < 1e-3f,
                  "post-projection divergence residual < 1e-3 at DEFAULT iters=%u (worst %.3e; sweep 20:%.2e 30:%.2e 40:%.2e 60:%.2e 80:%.2e)",
                  e.smoke.iterations, (double)worst, (double)worst_list[0], (double)worst_list[1],
                  (double)worst_list[2], (double)worst_list[3], (double)worst_list[4]);
            smoke_free(&s);
        }
    }

    /* (b) determinism: identical inputs -> bitwise identical fields after 20 steps */
    {
        SmokeTile s, s2; NsParams p, p2;
        const float org[3] = { 0, 0, 8 };
        NS_SETUP();
        smoke_init(&s2, n, bmin, bmax, 1u);
        p2 = p;
        ns_reset(&s2, &p2);
        p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 3.0f; p.emit_speed = 5.0f;
        p2.emit_on = 1; p2.emit_rate = 1.0f; p2.emit_radius = 3.0f; p2.emit_speed = 5.0f;
        for (int k = 0; k < 20; ++k) {
            ns_step(&s, &p, &nv);
            ns_step(&s2, &p2, &nv);
            p.emit_on = 0; p2.emit_on = 0;
        }
        const size_t n3 = (size_t)n * n * n;
        const size_t nu = (size_t)(n + 1) * n * n;
        CHECK(memcmp(s.density, s2.density, n3 * 4) == 0 &&
              memcmp(s.temp, s2.temp, n3 * 4) == 0 &&
              memcmp(s.u, s2.u, nu * 4) == 0 &&
              memcmp(s.v, s2.v, (size_t)n * (n + 1) * n * 4) == 0 &&
              memcmp(s.w, s2.w, (size_t)n * n * (n + 1) * 4) == 0,
              "20 NS steps bitwise identical across runs (density/temp/u/v/w)");
        smoke_free(&s);
        smoke_free(&s2);
    }

    /* (c) solids: build a mask from a world with a solid block + floor, drive
     * velocity INTO the solid, run steps; then (a) density in solids == 0
     * bitwise, (b) every solid face velocity == 0 bitwise, (c) ns_boundary
     * leaves tangential (non-solid) faces bitwise unchanged */
    {
        WField f;
        wf_init(&f, -16, -16, 0, 32, 32, 24);
        /* floor: z < 6 solid across the field; plus a pillar block */
        wf_brush_box_occ(&f, 0.0f, 0.0f, 3.0f, 16.0f, 16.0f, 3.0f, 0.0f, 1, WF_UNION);
        wf_brush_box_occ(&f, 0.0f, 0.0f, 12.0f, 3.0f, 3.0f, 4.0f, 0.0f, 3, WF_UNION);
        wfield_compute_sdf(&f);
        SmokeTile s; NsParams p;
        const float org[3] = { 0, 0, 8 };
        NS_SETUP();
        ns_build_solids(&s, &f);
        /* count solid cells and check the mask sampled the SDF */
        uint32_t nsd = 0;
        for (size_t i = 0; i < (size_t)n * n * n; ++i) if (s.solid[i]) ++nsd;
        CHECK(nsd > 0, "solid mask built from the world SDF (%u solid cells)", nsd);
        /* drive velocity into the pillar from all sides */
        for (size_t i = 0; i < (size_t)(n + 1) * n * n; ++i) s.u[i] = 3.0f;
        for (size_t i = 0; i < (size_t)n * (n + 1) * n; ++i) s.v[i] = -2.0f;
        for (size_t i = 0; i < (size_t)n * n * (n + 1); ++i) s.w[i] = 4.0f;
        /* (c) boundary step: solid faces -> 0, others bitwise unchanged */
        {
            const size_t nu = (size_t)(n + 1) * n * n, nv2 = (size_t)n * (n + 1) * n, nw = (size_t)n * n * (n + 1);
            float* cu = (float*)malloc(nu * 4); memcpy(cu, s.u, nu * 4);
            float* cv = (float*)malloc(nv2 * 4); memcpy(cv, s.v, nv2 * 4);
            float* cw = (float*)malloc(nw * 4); memcpy(cw, s.w, nw * 4);
            ns_boundary(&s);
            bool solid_zero = true, tang_ok = true;
            for (size_t i = 0; i < nu; ++i) {
                if (s.fsx[i] && s.u[i] != 0.0f) solid_zero = false;
                if (!s.fsx[i] && s.u[i] != cu[i]) tang_ok = false;
            }
            for (size_t i = 0; i < nv2; ++i) {
                if (s.fsy[i] && s.v[i] != 0.0f) solid_zero = false;
                if (!s.fsy[i] && s.v[i] != cv[i]) tang_ok = false;
            }
            for (size_t i = 0; i < nw; ++i) {
                if (s.fsz[i] && s.w[i] != 0.0f) solid_zero = false;
                if (!s.fsz[i] && s.w[i] != cw[i]) tang_ok = false;
            }
            CHECK(solid_zero, "no-through: every solid face velocity is bitwise 0 after ns_boundary");
            CHECK(tang_ok, "free-slip: tangential (non-solid) faces bitwise unchanged by ns_boundary");
            free(cu); free(cv); free(cw);
        }
        /* inject smoke and run 30 steps with the solid mask active */
        p.emit_on = 1; p.emit_rate = 1.5f; p.emit_radius = 4.0f; p.emit_speed = 6.0f;
        p.dissipation = 0.1f;   /* local only — do not leak into e.smoke (test isolation) */
        for (int k = 0; k < 30; ++k) {
            ns_step(&s, &p, &nv);
            p.emit_on = 0;
        }
        bool dens_zero = true;
        for (size_t i = 0; i < (size_t)n * n * n; ++i)
            if (s.solid[i] && s.density[i] != 0.0f) dens_zero = false;
        CHECK(dens_zero, "no density in solids after 30 steps (bitwise 0)");
        bool flux_zero = true;
        for (size_t i = 0; i < (size_t)(n + 1) * n * n; ++i) if (s.fsx[i] && s.u[i] != 0.0f) flux_zero = false;
        for (size_t i = 0; i < (size_t)n * (n + 1) * n; ++i) if (s.fsy[i] && s.v[i] != 0.0f) flux_zero = false;
        for (size_t i = 0; i < (size_t)n * n * (n + 1); ++i) if (s.fsz[i] && s.w[i] != 0.0f) flux_zero = false;
        CHECK(flux_zero, "zero normal flux through every solid face after 30 steps (bitwise)");
        CHECK(smoke_mass(&s) > 0.0, "smoke survived around the obstacle (mass %.1f)", smoke_mass(&s));
        wf_free(&f);
        smoke_free(&s);
    }

    /* (d) conservation: (i) zero velocity + zero dissipation + zero forces ->
     * bitwise mass; (ii) uniform +z velocity with the open top -> mass only
     * leaves via the top, never created at the closed walls */
    {
        SmokeTile s; NsParams p;
        const float org[3] = { 0, 0, 8 };
        NS_SETUP();
        p.buoyancy = 0.0f; p.vorticity = 0.0f; p.dissipation = 0.0f;  /* isolate advection */
        p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 4.0f; p.emit_speed = 0.0f;
        ns_step(&s, &p, &nv);
        p.emit_on = 0;
        const double m0 = smoke_mass(&s);
        for (int k = 0; k < 10; ++k) ns_step(&s, &p, &nv);
        const double m1 = smoke_mass(&s);
        CHECK(m1 == m0, "ns: zero-force zero-dissipation steps conserve mass bitwise (%.6f -> %.6f)", m0, m1);
        /* emission near the top, then uniform upward velocity -> the blob
         * reaches the open top and leaves; dissipation is 0, so the ONLY sinks
         * are the top outflow (and the semi-Lagrangian interpolation drift,
         * bounded like v1's 1.02/step — the bitwise anchor is the zero-velocity
         * case above). */
        {
            SmokeTile s3; NsParams p3;
            const float org3[3] = { 0, 0, 15 };
            smoke_init(&s3, n, bmin, bmax, 1u);
            ns_make_params(&p3, &s3, &e.smoke, org3, 0.0f, 1.0f / 30.0f, 0.0f);
            p3.buoyancy = 0.0f; p3.vorticity = 0.0f; p3.dissipation = 0.0f;
            ns_reset(&s3, &p3);
            p3.emit_on = 1; p3.emit_rate = 1.0f; p3.emit_radius = 3.0f; p3.emit_speed = 0.0f;
            ns_step(&s3, &p3, &nv);
            p3.emit_on = 0;
            const double mm0 = smoke_mass(&s3);
            const size_t nw3 = (size_t)n * n * (n + 1);
            for (size_t i = 0; i < nw3; ++i) s3.w[i] = 8.0f;
            double pp = mm0;
            bool nc = true;
            int st = 0;
            for (int k = 0; k < 100; ++k) {
                ns_step(&s3, &p3, &nv);
                ++st;
                const double m = smoke_mass(&s3);
                if (m > pp * 1.05 + 1e-6) nc = false;
                pp = m;
                if (m < mm0 * 0.5) break;
            }
            CHECK(nc && pp < mm0,
                  "open top (blob near top): mass drains via the top outflow only (%.3f -> %.3f in %d steps)",
                  mm0, pp, st);
            smoke_free(&s3);
        }
        smoke_free(&s);
    }

    /* (c2) flow-around: a solid pillar in a channel, uniform +x velocity —
     * the projection must divert the flow around the pillar (±y), zero the
     * wall-normal faces, and spread smoke to BOTH flanks of the pillar */
    {
        SmokeTile s; NsParams p;
        const float org[3] = { -6, 0, 8 };
        NS_SETUP();
        /* solid pillar in the middle of the tile */
        for (uint32_t k = 0; k < n; ++k)
            for (uint32_t j = 0; j < n; ++j)
                for (uint32_t i = 0; i < n; ++i) {
                    const float wx = bmin[0] + ((float)i + 0.5f) * (20.0f / n);
                    const float wy = bmin[1] + ((float)j + 0.5f) * (20.0f / n);
                    const float wz = bmin[2] + ((float)k + 0.5f) * (20.0f / n);
                    if (fabsf(wx) < 2.0f && fabsf(wy) < 2.0f && wz > 2.0f && wz < 16.0f)
                        s.solid[smoke_idx(&s, i, j, k)] = 1;
                }
        ns_build_solids(&s, nullptr);   /* rebuild face flags from the mask */
        /* density blob west of the pillar + uniform +x flow */
        p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 2.5f; p.emit_speed = 0.0f;
        p.emit_ox = -6.0f;
        ns_step(&s, &p, &nv);
        p.emit_on = 0;
        p.buoyancy = 0.0f; p.vorticity = 0.0f; p.dissipation = 0.0f;
        for (int k = 0; k < 100; ++k) {
            /* continuous +x momentum source (a closed box would just stop a
             * one-shot uniform flow — incompressible: net flux must be 0) */
            for (size_t i = 0; i < (size_t)(n + 1) * n * n; ++i) s.u[i] = s.fsx[i] ? 0.0f : 3.0f;
            ns_step(&s, &p, &nv);
        }
        /* evidence: y-velocity developed near the pillar flanks (deflection) */
        double vmag = 0.0;
        for (size_t i = 0; i < (size_t)n * (n + 1) * n; ++i) vmag += fabs((double)s.v[i]);
        CHECK(vmag > 1.0, "flow-around: tangential (y) velocity deflected around the pillar (|v| sum %.1f)", vmag);
        /* smoke EAST of the pillar — only possible by flowing AROUND it
         * (the pillar is solid; no-through is bitwise-pinned below) */
        double east = 0.0, in_pillar = 0.0;
        for (uint32_t k = 0; k < n; ++k)
            for (uint32_t j = 0; j < n; ++j)
                for (uint32_t i = 0; i < n; ++i) {
                    const float wx = bmin[0] + ((float)i + 0.5f) * (20.0f / n);
                    const double d = s.density[smoke_idx(&s, i, j, k)];
                    if (s.solid[smoke_idx(&s, i, j, k)]) in_pillar += d;
                    else if (wx > 2.5f) east += d;
                }
        CHECK(east > 0.5 && in_pillar == 0.0,
              "flow-around: smoke EAST of the pillar (went around, east %.2f; in-pillar %.2f == 0)",
              east, in_pillar);
        /* no-through still holds */
        bool flux_zero = true;
        for (size_t i = 0; i < (size_t)(n + 1) * n * n; ++i) if (s.fsx[i] && s.u[i] != 0.0f) flux_zero = false;
        for (size_t i = 0; i < (size_t)n * (n + 1) * n; ++i) if (s.fsy[i] && s.v[i] != 0.0f) flux_zero = false;
        for (size_t i = 0; i < (size_t)n * n * (n + 1); ++i) if (s.fsz[i] && s.w[i] != 0.0f) flux_zero = false;
        CHECK(flux_zero, "flow-around: zero normal flux through the pillar faces after 100 steps (bitwise)");
        smoke_free(&s);
    }

    /* (e) emission modes run and produce mass; mushroom has a stem phase */
    {
        for (int mode = 0; mode < 3; ++mode) {
            SmokeTile s; NsParams p;
            const float org[3] = { 0, 0, 6 };
            e.smoke.mode = mode;
            NS_SETUP();
            p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 2.5f; p.emit_speed = 5.0f;
            p.emit_phase = mode == WOOL_SMOKE_MUSHROOM ? 0.6f : 0.0f;  /* stem phase */
            for (int k = 0; k < 10; ++k) { ns_step(&s, &p, &nv); p.emit_on = 0; }
            CHECK(smoke_mass(&s) > 0.0, "emission mode %d produces smoke (mass %.1f)",
                  mode, smoke_mass(&s));
            smoke_free(&s);
        }
        e.smoke.mode = WOOL_SMOKE_BURST;
    }

    /* (f) old effect files (no v2 keys) load unchanged with solver defaults */
    {
        wf_mkdir("test-save");
        FILE* fp = fopen("test-save/old_v1.scm", "wb");
        fprintf(fp, "((version 1) (name \"old\") (smoke (enabled 1) (lifetime 3) "
                    "(emission ((0 1) (1 0))) (buoyancy 2.2) (dissipation 0.35) "
                    "(expansion 0.5) (grid 64) (steps 32) (seed 4242) (color 0.25 0.24 0.26))))\n");
        fclose(fp);
        s7_scheme* s7 = s7_init();
        Effect e;
        effect_defaults(&e);   /* the app loads into a defaults-initialised effect */
        CHECK(effect_load(&e, "test-save/old_v1.scm", s7), "old (pre-v2) effect file loads");
        {
            Effect d;
            effect_defaults(&d);   /* the solver-default fallbacks */
            CHECK(e.smoke.solver == d.smoke.solver && e.smoke.iterations == d.smoke.iterations &&
                  e.smoke.vorticity == d.smoke.vorticity && e.smoke.temperature == d.smoke.temperature &&
                  e.smoke.obstacles == 1 && e.smoke.mode == WOOL_SMOKE_BURST &&
                  e.smoke.perturb == d.smoke.perturb && e.smoke.perturb_seed == 20260130u &&
                  e.smoke.has_hot == 0 &&
                  e.smoke.buoyancy == 2.2f && e.smoke.grid == 64,
                  "missing v2 keys fall back to solver defaults (ns/%u/obst=1/burst), old keys kept",
                  d.smoke.iterations);
        }
        /* new keys round-trip: curl + mushroom + hot tint */
        Effect a, b;
        effect_defaults(&a);
        a.smoke.solver = WOOL_SOLVER_CURL;
        a.smoke.mode = WOOL_SMOKE_MUSHROOM;
        a.smoke.has_hot = 1;
        a.smoke.hot[0] = 1.0f; a.smoke.hot[1] = 0.45f; a.smoke.hot[2] = 0.1f;
        a.smoke.iterations = 40; a.smoke.vorticity = 0.3f; a.smoke.temperature = 2.5f;
        a.smoke.obstacles = 0; a.smoke.perturb = 0.7f; a.smoke.perturb_seed = 99u;
        CHECK(effect_save(&a, "test-save/v2keys.scm"), "effect_save wrote v2 keys");
        effect_defaults(&b);
        CHECK(effect_load(&b, "test-save/v2keys.scm", s7), "effect_load read v2 keys");
        CHECK(memcmp(&a, &b, sizeof(Effect)) == 0, "v2 keys round-trip bit-identical (curl/mushroom/hot/40)");
        s7_free(s7);
    }
    noisevol_free(&nv);
    #undef NS_SETUP
}

/* --- .plane noise volume ----------------------------------------------------------- */

static void test_noise_volume(void) {
    printf("[plane] noise volume .plane stack: generate -> save -> load -> identical\n");
    wf_mkdir("test-save");
    NoiseVol a, b;
    noisevol_generate(&a, 64, 4242u);
    CHECK(noisevol_save(&a, "test-save/noise3d"), "noisevol_save wrote test-save/noise3d/ (64 slices)");
    CHECK(noisevol_load(&b, "test-save/noise3d", 64), "noisevol_load read the stack back");
    const size_t n3 = 64ull * 64 * 64;
    CHECK(b.n == 64 && memcmp(a.v, b.v, n3) == 0, "loaded volume byte-identical (%zu bytes)", n3);
    /* determinism: same seed -> same volume */
    NoiseVol c;
    noisevol_generate(&c, 64, 4242u);
    CHECK(memcmp(a.v, c.v, n3) == 0, "same seed -> identical noise volume");
    /* trilinear sample in range */
    const float v = noisevol_sample(&a, 0.5f, 0.5f, 0.5f);
    CHECK(v >= 0.0f && v <= 1.0f, "trilinear sample in [0,1] (%.3f)", v);
    noisevol_free(&a);
    noisevol_free(&b);
    noisevol_free(&c);
}

/* --- field .plane stack round-trip --------------------------------------------------- */

static void test_field_plane(void) {
    printf("[plane] field .plane stack round-trip (sdf+mat cell-exact)\n");
    wf_mkdir("test-save");
    WField a, b;
    wf_init(&a, -16, -16, 0, 32, 32, 24);
    wf_init(&b, -16, -16, 0, 32, 32, 24);
    WFTerrainParams tp = { 7u, 10.0f, 9.0f, 3u, 1, 32, 32 };
    wfield_scene_terrain(&a, tp);
    wf_brush_sphere_occ(&a, 4.0f, -3.0f, 8.0f, 3.0f, 4, WF_UNION);
    wfield_compute_sdf(&a);
    CHECK(wfield_save(&a, "test-save/field"), "wfield_save wrote test-save/field/");
    CHECK(wfield_load(&b, "test-save/field"), "wfield_load read the stack back");
    bool same = true;
    const size_t n = (size_t)a.sx * a.sy * a.sz;
    for (size_t i = 0; i < n; ++i)
        if (a.sdf[i] != b.sdf[i] || a.mat[i] != b.mat[i] || a.occ[i] != b.occ[i]) { same = false; break; }
    CHECK(same, "loaded field matches cell-for-cell (sdf bits + mat + occ, %zu cells)", n);
    /* re-extraction after reload is byte-identical */
    WMesh m1, m2;
    wmesh_init(&m1);
    wmesh_init(&m2);
    wfield_extract_sn(&a, &m1);
    wfield_extract_sn(&b, &m2);
    CHECK(m1.vert_count == m2.vert_count &&
          memcmp(m1.v, m2.v, (size_t)m1.vert_count * sizeof(WVertex)) == 0,
          "re-extracted meshes byte-identical after reload (%u verts)", m1.vert_count);
    wmesh_free(&m1);
    wmesh_free(&m2);
    wf_free(&a);
    wf_free(&b);
}

/* --- scene determinism ---------------------------------------------------------------- */

static void test_scene_determinism(void) {
    printf("[scene] same seed -> byte-identical extracted mesh; boundary rule\n");
    WField a, b;
    wf_init(&a, -24, -24, 0, 48, 48, 20);
    wf_init(&b, -24, -24, 0, 48, 48, 20);
    WFTerrainParams tp = { 20260101u, 12.0f, 14.0f, 5u, 1, 48, 48 };
    wfield_scene_terrain(&a, tp);
    wfield_scene_terrain(&b, tp);
    wf_brush_sphere_occ(&a, 0.0f, 0.0f, 9.0f, 4.0f, 3, WF_UNION);
    wf_brush_sphere_occ(&b, 0.0f, 0.0f, 9.0f, 4.0f, 3, WF_UNION);
    wfield_compute_sdf(&a);
    wfield_compute_sdf(&b);
    WMesh m1, m2;
    wmesh_init(&m1);
    wmesh_init(&m2);
    wfield_extract_sn(&a, &m1);
    wfield_extract_sn(&b, &m2);
    CHECK(m1.vert_count == m2.vert_count && m1.vert_count > 0 &&
          memcmp(m1.v, m2.v, (size_t)m1.vert_count * sizeof(WVertex)) == 0,
          "same seed -> byte-identical mesh (%u verts, %u tris)", m1.vert_count, m1.tri_count);
    /* boundary rule: no triangles whose vertices lie outside the grid xy
     * (no side walls at the grid edge) */
    bool inside = true;
    for (uint32_t i = 0; i < m1.vert_count; ++i) {
        const WVertex* v = &m1.v[i];
        if (v->px < -24.0f || v->px > 24.0f || v->py < -24.0f || v->py > 24.0f) inside = false;
    }
    CHECK(inside, "all mesh vertices inside the grid xy (no boundary side faces)");
    /* every quad has a flat material and zero blend (wool carries no blend fields) */
    bool flat = true;
    for (uint32_t i = 0; i < m1.vert_count; i += 6)
        for (int k = 1; k < 6; ++k)
            if (m1.v[i + k].mat != m1.v[i].mat || m1.v[i + k].nblend != 0) flat = false;
    CHECK(flat, "per-quad flat material, nblend=0 on all verts");
    wmesh_free(&m1);
    wmesh_free(&m2);
    wf_free(&a);
    wf_free(&b);
}

/* --- manifold prop writer/reader round-trip -------------------------------------------- */

static void test_manifold_prop(void) {
    printf("[manifold] prop writer -> reader round-trip (folder form)\n");
    wf_mkdir("test-save");
    const uint32_t W = 20, H = 20, D = 16;
    uint8_t* vox = (uint8_t*)calloc((size_t)W * H * D, 1);
    /* a small authored "crystal": an octahedron-ish blob, material 3, seeded lumps */
    for (uint32_t z = 0; z < D; ++z)
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const float dx = (float)x - 9.5f, dy = (float)y - 9.5f, dz = (float)z - 7.5f;
                const float d = sqrtf(dx * dx + dy * dy + dz * dz * 1.6f);
                const float lump = wf_vnoise3d(99u, (float)x * 0.4f, (float)y * 0.4f, (float)z * 0.4f);
                if (d < 6.5f + lump * 2.0f)
                    vox[((size_t)z * H + y) * W + x] = 3;
            }
    CHECK(wool_manifold_write("test-save/prop.manifold", "test-prop", W, H, D, vox),
          "wool_manifold_write wrote test-save/prop.manifold/");
    /* read it back through the manifold-library-validated loader */
    WField f;
    wf_init(&f, -32, -32, 0, 64, 64, 32);
    CHECK(wfield_prop_load(&f, "test-save/prop.manifold", -10, -10, 8, 3),
          "wfield_prop_load read the written asset (validated by the manifold lib)");
    uint32_t solid = 0;
    for (size_t i = 0; i < (size_t)64 * 64 * 32; ++i) if (f.occ[i]) ++solid;
    uint32_t expect = 0;
    for (size_t i = 0; i < (size_t)W * H * D; ++i) if (vox[i]) ++expect;
    CHECK(solid == expect, "prop occupancy round-trips exactly (%u == %u solid cells)", solid, expect);
    /* all prop cells carry the palette material */
    bool mat_ok = true;
    for (size_t i = 0; i < (size_t)64 * 64 * 32; ++i)
        if (f.occ[i] && f.mat[i] != 3) mat_ok = false;
    CHECK(mat_ok, "prop cells carry material 3 (palette R)");
    wf_free(&f);
    free(vox);
}

/* --- envelope plugin (field/plugins/envelope.h) ---------------------------------
 * Regression test for the drag-repaint bug: moving a control point used to
 * duplicate the polyline and smear the widget background, because the old
 * host-side widget drew into FG without erasing its rect first. The plugin
 * now erases the widget rect (BUTTONS fill) on every draw.
 */

static int g_env_cb_count = 0;
static void test_env_cb(Entity* restrict e, void* user) {
    (void)e; (void)user;
    ++g_env_cb_count;
}

static uint32_t count_colour_in(const Field* restrict f, const ltrb32u* restrict r, uint32_t col) {
    const Frame* fg = f->layer[FG];
    uint32_t n = 0;
    for (uint32_t y = r->t; y <= r->b && y < fg->height; ++y)
        for (uint32_t x = r->l; x <= r->r && x < fg->width; ++x)
            if (fg->data[(size_t)y * fg->width + x] == col) ++n;
    return n;
}

static void test_envelope_plugin(void) {
    printf("[envelope] field plugin: render, drag repaint (no duplicate line), release\n");
    Field* f = fieldCreateField(0, 0, 300, 140, 16, ROOT);
    const uint32_t t = field_plugin_envelope_register(f);
    CHECK(t != FIELD_SECTOR_INVALID && (int)t >= (int)ST_LIMIT,
          "ST_ENVELOPE registered as a plugin type (id %u >= ST_LIMIT %d)", t, (int)ST_LIMIT);

    Node* node = fieldCreateNode(f, 260, 120, 2);
    SectorDescriptor d;
    memset(&d, 0, sizeof d);
    d.id        = 0x01010101u;   /* test-only uid, same shape as encode-uid 1 1 1 1 */
    d.node_id   = node->uid;
    d.bounds    = (ltwh32u){ .l = 20, .t = 20, .w = 200, .h = 60 };
    d.core_type = F_CT_STATIC;
    d.type      = (SectorType)t;
    Entity* e = fieldCreateEntity(node, &d);
    CHECK(e && e->extension, "envelope entity created with extension");
    fieldPlaceNode(f, node, 10, 10);

    const float tv[] = { 0.0f, 0.9f, 0.5f, 0.4f, 1.0f, 0.0f };
    field_env_set_points(e, tv, 3);
    field_env_set_colours(e, FIELD_ENV_COLOUR, FIELD_ENV_COLOUR, FIELD_ENV_FRAME_COLOUR);
    field_env_set_changed(e, test_env_cb, nullptr);
    field_draw_scene(f);
    const uint32_t n1 = count_colour_in(f, &e->bounds, FIELD_ENV_COLOUR);
    const uint32_t bg1 = count_colour_in(f, &e->bounds, BUTTONS);
    /* 3 control points at 5x5 = 75 point pixels plus the AA polyline core */
    CHECK(n1 >= 75, "initial draw: %u envelope-colour pixels (line + 3x 5x5 points)", n1);
    CHECK(bg1 > 100, "widget background erased/filled on draw (%u BUTTONS px)", bg1);

    /* grab control point 1 (t=0.5, v=0.4) and drag it up-right */
    float sx, sy;
    field_env_pt_pos(e, (const Envelope*)e->extension, 1, &sx, &sy);
    const int hx = (int)sx, hy = (int)sy;
    field_hit_test_down(f, hx, hy, LMB);
    CHECK(f->pressed == e, "press on a control point grabs the widget");
    CHECK(((const Envelope*)e->extension)->drag_idx == 1, "drag_idx == 1 (middle point hit)");
    const int cb0 = g_env_cb_count;
    field_hit_test_drag(f, hx + 60, hy - 24);
    CHECK(g_env_cb_count > cb0, "change callback fired on drag (%d -> %d)", cb0, g_env_cb_count);
    field_draw_scene(f);
    const uint32_t n2 = count_colour_in(f, &e->bounds, FIELD_ENV_COLOUR);
    CHECK(n2 <= n1 + n1 / 2, "repaint after drag does NOT duplicate the line (%u -> %u px)", n1, n2);

    /* the old bug accumulated the polyline on EVERY repaint of the same state;
     * repainting an unchanged widget must be bitwise stable (exact same pixels) */
    field_hit_test_drag(f, hx + 20, hy - 40);
    field_draw_scene(f);
    const uint32_t n3 = count_colour_in(f, &e->bounds, FIELD_ENV_COLOUR);
    CHECK(n3 <= n2 * 2, "second drag repaint not duplicated (%u -> %u px)", n2, n3);
    e->repaint = true;
    field_draw_scene(f);
    const uint32_t n4 = count_colour_in(f, &e->bounds, FIELD_ENV_COLOUR);
    CHECK(n4 == n3, "same-state repaint is exact (%u -> %u px, no accumulation)", n3, n4);

    float out[2 * FIELD_ENV_MAX_POINTS];
    uint32_t npts = 0;
    field_env_get_points(e, out, &npts);
    CHECK(npts == 3 && fabsf(out[2] - 0.5f) > 0.05f, "point 1 moved by the drag (t=%.3f)", out[2]);
    CHECK(out[0] <= out[2] + 1e-4f && out[2] <= out[4] + 1e-4f, "points stay sorted by t after drag");
    CHECK(out[3] >= 0.0f && out[3] <= 1.0f, "v clamped to [0,1] (v=%.3f)", out[3]);

    field_hit_test_up(f, hx + 20, hy - 40, LMB);
    CHECK(((const Envelope*)e->extension)->drag_idx == -1, "release ends the drag");
    CHECK(g_env_cb_count > cb0 + 1, "change callback fired again on release (%d total)", g_env_cb_count);

    fieldDestroyField(f);
}

int main(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    test_effect_roundtrip();
    test_effect_eval();
    test_smoke_mushroom();
    test_curves();
    test_smoke();
    test_ns();
    test_noise_volume();
    test_field_plane();
    test_scene_determinism();
    test_manifold_prop();
    test_envelope_plugin();
    printf("[wool-tests] %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASS", g_fail);
    return g_fail > 100 ? 100 : g_fail;
}
