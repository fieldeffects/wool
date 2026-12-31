#version 450
/* smoke.frag — effects-local raymarch of the smoke density tile, composited
 * over the resolved opaque mesh image. SANCTIONED CARVE-OUT (wool AGENTS.md):
 * raymarching is allowed for this overlay pass only; the world stays
 * extracted dual-grid meshes.
 *
 * Per pixel: build the ortho view ray from the camera rows, march the smoke
 * AABB with a BOUNDED step count (ubo.box.w), sample the (density, temp) cell
 * SSBO with a MANUAL trilinear (v2: the sim writes a vec2 cell[] SSBO — the
 * GPU sim's buffer directly, or a per-frame CPU-tile mirror; temperature
 * rides in .y, so no second texture is needed — see docs/perf-v2.md), light
 * each sample ANALYTICALLY (ambient + sun + point lights with distance
 * falloff — NO shadow-map lookups, by design), accumulate absorption/
 * emission, and soft-fade against the opaque depth (sampled from the mesh
 * pass's MSAA depth, sample 0). The smoke tint lerps cool -> hot by the
 * sampled temperature when the effect authors a (hot ...) colour.
 *
 * Cost: steps x pixels x (1 manual trilinear + light math) — measured in
 * wool-debug.log [perf], not guessed.
 */

layout(set = 0, binding = 0) uniform UBO {
    vec4 camU;        /* ux uy uz ox  (screen-x row + origin) */
    vec4 camV;        /* vx vy vz oy */
    vec4 camW;        /* wx wy wz zr  (depth row + half-range) */
    vec4 boxMin;      /* xyz: smoke AABB min, w: sigma (extinction) */
    vec4 boxMax;      /* xyz: smoke AABB max, w: steps (bounded) */
    vec4 tint;        /* rgb: smoke tint (cool), w: envelope alpha in [0,1] */
    vec4 tint2;       /* rgb: HOT tint (v2), w: has_hot — lerp by sampled temp */
    vec4 grid;        /* x: grid resolution n (cell SSBO is n^3 vec2) */
    vec4 params;      /* x: ambient, y: sun intensity, z: width, w: height */
    vec4 sun;         /* xyz: dir toward the sun, w: intensity */
    vec4 points[4];    /* point lights: xyz pos, w intensity */
    vec4 pcols[4];    /* point lights: rgb + w: radius */
    vec4 extra;       /* x: scattering g (Henyey-Greenstein on the sun term) */
} ubo;

layout(set = 0, binding = 1) readonly buffer CellBuf { vec2 cell[]; }; /* n^3: (density, temp) */
layout(set = 0, binding = 2) uniform sampler2DMS depthTex; /* mesh-pass MSAA depth (soft fade) */
layout(set = 0, binding = 3) uniform sampler2D snTex;      /* SN node stencil (viewport clip) */

layout(push_constant) uniform PC {
    vec4 clip;        /* x: viewport node index, y: unused */
} pc;

layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 outColor;

/* world = ((sx-ox)/u2)*U + ((sy-oy)/v2)*V + (t/w2)*W  (inverse of the cam rows) */
vec3 unproject(vec2 s, float t) {
    float u = (s.x - ubo.camU.w) / dot(ubo.camU.xyz, ubo.camU.xyz);
    float v = (s.y - ubo.camV.w) / dot(ubo.camV.xyz, ubo.camV.xyz);
    float w = t / dot(ubo.camW.xyz, ubo.camW.xyz);
    return u * ubo.camU.xyz + v * ubo.camV.xyz + w * ubo.camW.xyz;
}

/* Manual trilinear over the cell SSBO — the IDENTICAL fixed op order as
 * ns_tri in src/smoke.h / smoke_sample_density (world->local [0,1] clamp,
 * then grid coords l*(n-1), x0=int(q), x1=min(x0+1,n-1), lerp x, y, z):
 * gp is already in grid coords. Returns (density, temp). */
vec2 tri_cell(vec3 gp, uint n) {
    float n1 = float(n - 1);
    vec3 q = clamp(gp, vec3(0.0), vec3(n1));
    int x0 = int(q.x), y0 = int(q.y), z0 = int(q.z);
    int x1 = x0 + 1 < int(n) ? x0 + 1 : x0;
    int y1 = y0 + 1 < int(n) ? y0 + 1 : y0;
    int z1 = z0 + 1 < int(n) ? z0 + 1 : z0;
    float ax = q.x - float(x0), ay = q.y - float(y0), az = q.z - float(z0);
    #define GC(X, Y, Z) (cell[(uint(Z) * n + uint(Y)) * n + uint(X)])
    vec2 c00 = GC(x0, y0, z0) + (GC(x1, y0, z0) - GC(x0, y0, z0)) * ax;
    vec2 c10 = GC(x0, y1, z0) + (GC(x1, y1, z0) - GC(x0, y1, z0)) * ax;
    vec2 c01 = GC(x0, y0, z1) + (GC(x1, y0, z1) - GC(x0, y0, z1)) * ax;
    vec2 c11 = GC(x0, y1, z1) + (GC(x1, y1, z1) - GC(x0, y1, z1)) * ax;
    vec2 c0 = c00 + (c10 - c00) * ay;
    vec2 c1 = c01 + (c11 - c01) * ay;
    #undef GC
    return c0 + (c1 - c0) * az;
}

void main() {
    /* Both the mesh pass and the backend pass use the same Y-flipped viewport
     * (negative height), so gl_FragCoord is already in y-down screen/layer
     * coordinates, 1:1 with the resolved mesh image and the SN stencil. */
    vec2 pix = gl_FragCoord.xy;
    ivec2 ipix = ivec2(gl_FragCoord.xy);
    const int sn = int(texelFetch(snTex, ipix, 0).r * 255.0 + 0.5);
    if (sn != int(pc.clip.x + 0.5)) {   /* keep smoke inside the viewport node */
        outColor = vec4(0.0);
        return;
    }
    /* ortho ray: origin on the near plane, dir = -W row normalized */
    float tn = ubo.camW.w;   /* t0 + zr with t0 = 0 */
    vec3 o = unproject(pix, tn);
    vec3 dir = -ubo.camW.xyz / length(ubo.camW.xyz);
    /* intersect the smoke AABB */
    float t0 = 0.0, t1 = 1e30;
    bool hit = true;
    for (int a = 0; a < 3; ++a) {
        if (abs(dir[a]) < 1e-9) {
            if (o[a] < ubo.boxMin[a] || o[a] > ubo.boxMax[a]) { hit = false; break; }
        } else {
            float u1 = (ubo.boxMin[a] - o[a]) / dir[a];
            float u2 = (ubo.boxMax[a] - o[a]) / dir[a];
            if (u1 > u2) { float tmp = u1; u1 = u2; u2 = tmp; }
            t0 = max(t0, u1);
            t1 = min(t1, u2);
            if (t0 > t1) { hit = false; break; }
        }
    }
    if (!hit) { outColor = vec4(0.0); return; }
    t0 = max(t0, 0.0);
    uint K = uint(ubo.boxMax.w) > 0u ? uint(ubo.boxMax.w) : 1u;
    float ds = (t1 - t0) / float(K);
    float sigma = ubo.boxMin.w;
    float T = 1.0;                       /* transmittance */
    vec3 acc = vec3(0.0);                 /* in-scattered light */
    float amb = ubo.params.x;
    for (uint k = 0u; k < K && T > 0.01; ++k) {
        float tt = t0 + (float(k) + 0.5) * ds;
        vec3 wpos = o + dir * tt;
        /* density+temp sample: box-local [0,1]^3 -> grid coords l*(n-1),
         * manual trilinear from the cell SSBO (same chain as the SW path) */
        vec3 lp = (wpos - ubo.boxMin.xyz) / max(ubo.boxMax.xyz - ubo.boxMin.xyz, vec3(1e-6));
        lp = clamp(lp, vec3(0.0), vec3(1.0));
        uint gn = uint(ubo.grid.x) > 0u ? uint(ubo.grid.x) : 1u;
        vec2 dt = tri_cell(lp * (float(gn) - 1.0), gn);
        float dens = dt.x;
        if (dens <= 1e-5) continue;
        /* v2 hot tint: lerp cool (tint.rgb) -> hot (tint2.rgb) by the sampled
         * temperature when the effect authored a (hot ...) colour */
        vec3 tintc = ubo.tint.rgb;
        if (ubo.tint2.w > 0.5) {
            float m = clamp(dt.y, 0.0, 1.0);
            tintc = ubo.tint.rgb + (ubo.tint2.rgb - ubo.tint.rgb) * m;
        }
        /* analytic light per sample: ambient + sun + point lights (no shadows).
         * SCATTERING: Henyey-Greenstein phase on the sun term, normalised so
         * g=0 -> phase exactly 1 (isotropic, the old behaviour). cos = dot(sunDir,
         * -rayDir): +1 looking toward the sun — g>0 brightens the sun-facing rim.
         * Mirrored 1:1 in smoke_raymarch_sw (src/smoke.h). */
        float gg = clamp(ubo.extra.x, -0.95, 0.95);
        float hgc = dot(normalize(ubo.sun.xyz), -dir);
        float hgp = (1.0 - gg * gg) / pow(max(1.0 + gg * gg - 2.0 * gg * hgc, 1e-4), 1.5);
        vec3 li = vec3(amb + 0.5 * ubo.params.y * ubo.sun.w * hgp);
        for (uint i = 0u; i < 4u; ++i) {
            float inten = ubo.points[i].w;
            if (inten <= 0.0) continue;
            vec3 toL = ubo.points[i].xyz - wpos;
            float d2 = dot(toL, toL);
            float r = ubo.pcols[i].w > 1e-3 ? ubo.pcols[i].w : 1.0;
            float att = inten / (1.0 + 0.02 * d2 / (r * r));
            li += ubo.pcols[i].rgb * att;
        }
        /* soft depth fade against the opaque surface: linearize the MSAA
         * depth (sample 0) to view depth and fade near it */
        float fade = 1.0;
        float dndc = texelFetch(depthTex, ipix, 0).r;
        if (dndc < 1.0) {
            /* vp maps view depth t to ndc z = 0.5 - t/(2*zr) (t0=0), larger t =
             * nearer. The ray param tt is a DISTANCE from the near plane
             * (tt=0 -> t=zr), so the sample's view depth is zr - tt*|w| —
             * convert to t-space before comparing with the surface depth,
             * exactly like the SW path (wool_cam_project) does. */
            float scene_t = (0.5 - dndc) * 2.0 * ubo.camW.w;
            float sample_t = ubo.camW.w - tt * length(ubo.camW.xyz);
            float diff = sample_t - scene_t;   /* >0: smoke in front of the surface */
            fade = clamp(diff / 2.0, 0.0, 1.0);
        }
        /* envelope-driven opacity: alpha scales extinction AND in-scatter,
         * so alpha==0 renders nothing (fade to alpha 0, controlled by the
         * emission envelope in the SMOKE panel) */
        float seg = sigma * dens * ds * fade * ubo.tint.w;
        acc += T * seg * li * tintc;
        T *= exp(-seg);
    }
    if (T >= 0.999) { outColor = vec4(0.0); return; }
    /* premultiplied OVER layer: out = (inscatter, 1-T); the pipeline blends
     * ONE, ONE_MINUS_SRC_ALPHA, so the result over the mesh/GUI beneath is
     * beneath*T + inscatter — the correct absorption composite. */
    outColor = vec4(clamp(acc, 0.0, 1.0), 1.0 - T);
}
