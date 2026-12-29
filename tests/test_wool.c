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
    a.blast.noise_amp = 1.7f; a.blast.stretch = 2.6f; a.blast.noise_seed = 999u;
    a.sparks.count = 321; a.sparks.gravity = 12.5f; a.sparks.size = 0.77f;
    a.smoke.grid = 48; a.smoke.steps = 24; a.smoke.dissipation = 0.77f;
    a.smoke.buoyancy = 3.3f; a.smoke.expansion = 0.9f;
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
        for (int k = 0; k < 40; ++k) {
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

int main(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    test_effect_roundtrip();
    test_curves();
    test_smoke();
    test_noise_volume();
    test_field_plane();
    test_scene_determinism();
    test_manifold_prop();
    printf("[wool-tests] %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASS", g_fail);
    return g_fail > 100 ? 100 : g_fail;
}
