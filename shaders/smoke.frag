#version 450
/* smoke.frag — effects-local raymarch of the smoke density tile, composited
 * over the resolved opaque mesh image. SANCTIONED CARVE-OUT (wool AGENTS.md):
 * raymarching is allowed for this overlay pass only; the world stays
 * extracted dual-grid meshes.
 *
 * Per pixel: build the ortho view ray from the camera rows, march the smoke
 * AABB with a BOUNDED step count (ubo.box.w), sample the density 3D
 * texture, light each sample ANALYTICALLY (ambient + sun + point lights with
 * distance falloff — NO shadow-map lookups, by design), accumulate
 * absorption/emission, and soft-fade against the opaque depth (sampled from
 * the mesh pass's MSAA depth, sample 0).
 *
 * Cost: steps x pixels x (1 trilinear fetch + light math) — measured in
 * wool-debug.log [perf], not guessed.
 */

layout(set = 0, binding = 0) uniform UBO {
    vec4 camU;        /* ux uy uz ox  (screen-x row + origin) */
    vec4 camV;        /* vx vy vz oy */
    vec4 camW;        /* wx wy wz zr  (depth row + half-range) */
    vec4 boxMin;      /* xyz: smoke AABB min, w: sigma (extinction) */
    vec4 boxMax;      /* xyz: smoke AABB max, w: steps (bounded) */
    vec4 tint;        /* rgb: smoke tint, w: envelope alpha in [0,1] (fades to 0) */
    vec4 params;      /* x: ambient, y: sun intensity, z: width, w: height */
    vec4 sun;         /* xyz: dir toward the sun, w: intensity */
    vec4 points[4];    /* point lights: xyz pos, w intensity */
    vec4 pcols[4];    /* point lights: rgb + w: radius */
} ubo;

layout(set = 0, binding = 1) uniform sampler3D densityTex;   /* R8 density volume */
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
        /* density sample in box-local [0,1]^3 */
        vec3 lp = (wpos - ubo.boxMin.xyz) / max(ubo.boxMax.xyz - ubo.boxMin.xyz, vec3(1e-6));
        float dens = texture(densityTex, lp).r;
        if (dens <= 1e-5) continue;
        /* analytic light per sample: ambient + sun + point lights (no shadows) */
        vec3 li = vec3(amb + 0.5 * ubo.params.y * ubo.sun.w);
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
        acc += T * seg * li * ubo.tint.rgb;
        T *= exp(-seg);
    }
    if (T >= 0.999) { outColor = vec4(0.0); return; }
    /* premultiplied OVER layer: out = (inscatter, 1-T); the pipeline blends
     * ONE, ONE_MINUS_SRC_ALPHA, so the result over the mesh/GUI beneath is
     * beneath*T + inscatter — the correct absorption composite. */
    outColor = vec4(clamp(acc, 0.0, 1.0), 1.0 - T);
}
