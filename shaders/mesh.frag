#version 450
/* mesh.frag — wool's preview fragment stage: loom's PBR-lite lighting model
 * (Lambert + ambient + Blinn-Phong specular scaled by (1-roughness), 3x3 PCF
 * directional shadow, unshadowed distance-attenuated point lights), plus
 * wool's emissive extension (ubo.emis: albedo added unlit — the blast core).
 * Point-light attenuation: att = I / (1 + 0.02*(d/r)^2) with r = pcols[i].w;
 * r = 1 is exactly loom's att = I / (1 + 0.02*d^2).
 *
 * The UBO block MUST match mesh.vert's declaration member-for-member. */

layout(set = 0, binding = 0) uniform UBO {
    mat4  vp;
    mat4  light_vp;
    vec4  sun;
    vec4  view;
    vec4  params;     /* x ambient, y mode, z time, w point-light count */
    vec4  mats[8];
    vec4  points[4];
    vec4  pcols[4];   /* rgb colour, w: attenuation radius */
    vec4  emis[8];
} ubo;

layout(set = 0, binding = 1) uniform sampler2D shadowTex;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) flat in uint vMat;
layout(location = 3) in vec4 vLightClip;

layout(push_constant) uniform PC {
    vec4 flash;
} pc;

layout(location = 0) out vec4 outColor;

float shadow_pcf(vec3 ndc) {
    vec3 proj = vec3(ndc.xy * 0.5 + 0.5, ndc.z);
    if (proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0 ||
        proj.z < 0.0 || proj.z > 1.0)
        return 1.0;
    float slope = 1.0 - clamp(dot(normalize(vNormal), normalize(ubo.sun.xyz)), 0.0, 1.0);
    float bias = clamp(0.0008 + 0.004 * slope, 0.0008, 0.005);
    float s = 0.0;
    const vec2 sz = vec2(textureSize(shadowTex, 0));
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            float d = texture(shadowTex, proj.xy + vec2(dx, dy) / sz).r;
            s += (proj.z - bias <= d) ? 1.0 : 0.0;
        }
    return s / 9.0;
}

void main() {
    uint mode = uint(ubo.params.y + 0.5);
    if (mode == 2u) {   /* normals debug */
        outColor = vec4(normalize(vNormal) * 0.5 + 0.5, 1.0);
        return;
    }
    if (mode == 3u) {   /* material ids debug */
        float h = fract(float(vMat) * 0.6180339887);
        outColor = vec4(h, fract(h * 7.13), fract(h * 3.71), 1.0);
        return;
    }

    vec4 m = ubo.mats[min(vMat, 7u)];
    vec3 albedo = m.rgb;
    float rough = clamp(m.a, 0.0, 1.0);
    vec3 n = normalize(vNormal);
    float ndl = max(dot(n, normalize(ubo.sun.xyz)), 0.0);
    float shadow = shadow_pcf(vLightClip.xyz / max(vLightClip.w, 1e-6));

    float amb = ubo.params.x;
    vec3 diffuse = albedo * (amb + ndl * ubo.sun.w * shadow);

    /* point lights: unshadowed, distance-attenuated Lambert with radius */
    uint pcount = uint(ubo.params.w + 0.5);
    for (uint i = 0u; i < pcount && i < 4u; ++i) {
        vec3 toL = ubo.points[i].xyz - vWorld;
        float d = length(toL);
        float r = ubo.pcols[i].w > 1e-3 ? ubo.pcols[i].w : 1.0;
        float att = ubo.points[i].w / (1.0 + 0.02 * d * d / (r * r));
        diffuse += albedo * ubo.pcols[i].rgb * max(dot(n, toL / max(d, 1e-4)), 0.0) * att;
    }

    /* Blinn-Phong specular: roughness 0 -> sharp, 1 -> diffuse-only */
    vec3 v = normalize(ubo.view.xyz);
    vec3 h = normalize(normalize(ubo.sun.xyz) + v);
    float spec_pow = mix(64.0, 2.0, rough);
    float spec = pow(max(dot(n, h), 0.0), spec_pow) * (1.0 - rough) * ndl * shadow;

    vec3 col = diffuse + spec * mix(vec3(0.05), albedo, 0.5);

    /* emissive materials (blast core): add albedo unlit */
    vec4 e = ubo.emis[min(vMat, 7u)];
    col += e.rgb * e.a;

    outColor = vec4(col, 1.0);
}
