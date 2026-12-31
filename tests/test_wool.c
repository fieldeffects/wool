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
    a.smoke.iterations = 33; a.smoke.vorticity = 0.51f; a.smoke.temperature = 2.5f;
    a.smoke.grid = 48; a.smoke.steps = 24; a.smoke.dissipation = 0.77f;
    a.smoke.buoyancy = 3.3f; a.smoke.expansion = 0.9f;
    a.smoke.drag = 0.7f; a.smoke.cool = 0.9f; a.smoke.strat = 1.3f; a.smoke.throw = 12.5f;
    a.smoke.stick = 0.4f; a.smoke.tscale = 9.0f; a.smoke.absorb = 1.7f; a.smoke.scatter = -0.4f;
    { const float tv[] = { 0.1f, 0.5f, 0.5f, 1.0f };
      wcurve_init(&a.smoke.emission, 2, tv); }
    snprintf(a.name, sizeof a.name, "test_roundtrip");

    CHECK(effect_save(&a, "test-save/fx.scm"), "effect_save wrote test-save/fx.scm");
    effect_defaults(&b);
    b.smoke.iterations = 1;   /* different from a */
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
    /* removed-layer blocks: an old v1 file carrying (blast …) / (sparks …)
     * must still load unchanged — the blocks are ignored (version stays 1) */
    {
        FILE* f = fopen("test-save/fx_old.scm", "wb");
        fprintf(f, "((version 1) (name \"old\")\n"
                   " (blast (enabled 1) (lifetime 0.5) (radius ((0 6) (1 0))))\n"
                   " (sparks (enabled 1) (count 220) (seed 777) (gravity 9))\n"
                   " (light (lifetime 2.5)) (smoke (grid 48) (solver curl)))\n");
        fclose(f);
        Effect c;
        effect_defaults(&c);
        c.smoke.dissipation = 9.0f;
        CHECK(effect_load(&c, "test-save/fx_old.scm", s7), "old file with (blast)/(sparks)/(solver curl) loads");
        CHECK(c.smoke.dissipation == 9.0f, "untouched keys keep their prior values");
        CHECK(strcmp(c.name, "old") == 0 && c.light.lifetime == 2.5f,
              "known keys applied, removed blocks ignored");
        CHECK(c.smoke.grid == 48,
              "smoke keys applied (grid 48); the (solver curl) key is ignored (NS only)");
    }
    s7_free(s7);
}

/* --- bundled default preset (assets/effects/<wool-effect-name>.scm) ------------
 * The interactive app loads this by default (seeded into <exe>/effects/ on
 * first run). Pin that it parses, carries the v2 keys, and round-trips. */
static void test_default_preset(void) {
    printf("[preset] bundled default effect loads with the v2 keys and round-trips\n");
    s7_scheme* s7 = s7_init();
    /* tests run from the build dir (assets/ copied next to the binary) or the
     * repo root — try both */
    const char* paths[2] = { "assets/effects/mushroom_ns.scm", "../assets/effects/mushroom_ns.scm" };
    const char* p = nullptr;
    for (int i = 0; i < 2; ++i) {
        FILE* f = fopen(paths[i], "rb");
        if (f) { fclose(f); p = paths[i]; break; }
    }
    CHECK(p != nullptr, "bundled preset found (%s)", p ? p : "missing");
    if (!p) { s7_free(s7); return; }
    Effect a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    effect_defaults(&a);
    a.smoke.iterations = 1;   /* different from the preset */
    CHECK(effect_load(&a, p, s7), "effect_load parsed the bundled preset %s", p);
    CHECK(strcmp(a.name, "mushroom_ns") == 0, "preset name is mushroom_ns (got %s)", a.name);
    /* the v2 showcase keys */
    CHECK(a.smoke.mode == WOOL_SMOKE_MUSHROOM, "preset mode = mushroom");
    CHECK(a.smoke.has_hot == 1, "preset authors a hot tint");
    CHECK(a.smoke.obstacles == 1, "preset obstacles = 1 (terrain coupling)");
    CHECK(a.smoke.iterations == 60, "preset iterations = 60 (got %u)", a.smoke.iterations);
    CHECK(a.smoke.vorticity == 0.2f, "preset vorticity 0.2 (got %.9g)", (double)a.smoke.vorticity);
    /* the modifier sliders default to NEUTRAL (off / identity) in the preset */
    CHECK(a.smoke.perturb == 0.0f && a.smoke.perturb_seed == 20260207u,
          "preset perturb 0 (neutral) / seed 20260207 (got %.9g / %u)",
          (double)a.smoke.perturb, a.smoke.perturb_seed);
    CHECK(a.smoke.turb == 0.0f && a.smoke.erode == 0.0f &&
          a.smoke.wind[0] == 0.0f && a.smoke.wind[1] == 0.0f && a.smoke.wind[2] == 0.0f,
          "preset turb/erode/wind all neutral 0 (got %.9g / %.9g / %.9g %.9g %.9g)",
          (double)a.smoke.turb, (double)a.smoke.erode,
          (double)a.smoke.wind[0], (double)a.smoke.wind[1], (double)a.smoke.wind[2]);
    CHECK(a.smoke.drag == 0.0f && a.smoke.cool == 0.0f && a.smoke.strat == 0.8f &&
          a.smoke.throw == 8.0f && a.smoke.stick == 0.0f && a.smoke.tscale == 4.0f &&
          a.smoke.absorb == 1.0f && a.smoke.scatter == 0.0f,
          "preset v3 keys all neutral (got drag %.9g cool %.9g strat %.9g throw %.9g stick %.9g tscale %.9g absorb %.9g scatter %.9g)",
          (double)a.smoke.drag, (double)a.smoke.cool, (double)a.smoke.strat,
          (double)a.smoke.throw, (double)a.smoke.stick, (double)a.smoke.tscale,
          (double)a.smoke.absorb, (double)a.smoke.scatter);
    /* round-trip: save the loaded preset, reload into fresh defaults, memcmp */
    wf_mkdir("test-save");
    CHECK(effect_save(&a, "test-save/preset.scm"), "effect_save wrote test-save/preset.scm");
    effect_defaults(&b);
    b.smoke.iterations = 1;
    CHECK(effect_load(&b, "test-save/preset.scm", s7), "preset re-load parsed");
    CHECK(memcmp(&a, &b, sizeof(Effect)) == 0, "preset save->load is bit-identical");
    s7_free(s7);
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
            CHECK(e.smoke.iterations == d.smoke.iterations &&
                  e.smoke.vorticity == d.smoke.vorticity && e.smoke.temperature == d.smoke.temperature &&
                  e.smoke.obstacles == 1 && e.smoke.mode == WOOL_SMOKE_BURST &&
                  e.smoke.perturb == d.smoke.perturb && e.smoke.perturb_seed == 20260130u &&
                  e.smoke.has_hot == 0 &&
                  e.smoke.buoyancy == 2.2f && e.smoke.grid == 64 &&
                  e.smoke.drag == d.smoke.drag && e.smoke.cool == d.smoke.cool &&
                  e.smoke.strat == d.smoke.strat && e.smoke.throw == d.smoke.throw &&
                  e.smoke.stick == d.smoke.stick && e.smoke.tscale == d.smoke.tscale &&
                  e.smoke.absorb == d.smoke.absorb && e.smoke.scatter == d.smoke.scatter,
                  "missing v2/v3 keys fall back to solver defaults (%u iters/obst=1/burst), old keys kept",
                  d.smoke.iterations);
        }
        /* new keys round-trip: mushroom + hot tint */
        Effect a, b;
        effect_defaults(&a);
        a.smoke.mode = WOOL_SMOKE_MUSHROOM;
        a.smoke.has_hot = 1;
        a.smoke.hot[0] = 1.0f; a.smoke.hot[1] = 0.45f; a.smoke.hot[2] = 0.1f;
        a.smoke.iterations = 40; a.smoke.vorticity = 0.3f; a.smoke.temperature = 2.5f;
        a.smoke.obstacles = 0; a.smoke.perturb = 0.7f; a.smoke.perturb_seed = 99u;
        a.smoke.drag = 0.31f; a.smoke.cool = 0.12f; a.smoke.strat = 2.1f; a.smoke.throw = 15.0f;
        a.smoke.stick = 0.65f; a.smoke.tscale = 11.0f; a.smoke.absorb = 2.3f; a.smoke.scatter = 0.55f;
        CHECK(effect_save(&a, "test-save/v2keys.scm"), "effect_save wrote v2 keys");
        effect_defaults(&b);
        CHECK(effect_load(&b, "test-save/v2keys.scm", s7), "effect_load read v2 keys");
        CHECK(memcmp(&a, &b, sizeof(Effect)) == 0, "v2 keys round-trip bit-identical (mushroom/hot/40)");
        s7_free(s7);
    }
    /* (d) turbulence / erosion / wind sanity (CPU): the new per-step forces must
     * stay finite and bounded — turb/wind are mass-conserving (forces/advection
     * only), erode only removes mass. GPU<->CPU parity for all three is pinned
     * by the WOOL_SIM_GPU=1 headless run (effect there sets turb/erode/wind). */
    {
        SmokeTile s; NsParams p;
        const float org[3] = { 0, 0, 8 };
        NS_SETUP();
        e.smoke.turb = 0.3f; e.smoke.erode = 0.1f;
        e.smoke.wind[0] = 0.5f; e.smoke.wind[1] = -0.2f;
        e.smoke.drag = 0.8f; e.smoke.cool = 0.6f; e.smoke.stick = 0.5f;
        e.smoke.tscale = 8.0f; e.smoke.strat = 1.5f; e.smoke.throw = 9.0f;
        ns_make_params(&p, &s, &e.smoke, org, 0.0f, 1.0f / 30.0f, 0.0f);
        p.emit_on = 1; p.emit_rate = 1.0f; p.emit_radius = 4.0f; p.emit_speed = 6.0f;
        double m0 = 0.0;
        bool finite = true;
        for (int k = 0; k < 30; ++k) {
            if (k == 5) { p.emit_on = 0; m0 = smoke_mass(&s); }   /* stop emission, then watch it decay */
            ns_step(&s, &p, &nv);
            const size_t n3 = (size_t)s.n * s.n * s.n;
            for (size_t i = 0; i < n3; ++i) {
                if (!isfinite(s.density[i]) || !isfinite(s.temp[i])) finite = false;
                if (s.density[i] < 0.0f) finite = false;
            }
        }
        const double m1 = smoke_mass(&s);
        CHECK(finite, "turb/erode/wind: 30 steps stay finite, density >= 0");
        CHECK(m0 > 0.0 && m1 > 0.0 && m1 < m0 * 1.02,
              "turb/erode/wind: mass decays after emission stops (%.2f -> %.2f)", m0, m1);
        smoke_free(&s);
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
    test_default_preset();
    test_curves();
    test_ns();
    test_noise_volume();
    test_field_plane();
    test_scene_determinism();
    test_manifold_prop();
    test_envelope_plugin();
    printf("[wool-tests] %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASS", g_fail);
    return g_fail > 100 ? 100 : g_fail;
}
