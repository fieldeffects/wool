#version 450
/* mesh.vert — wool's preview mesh vertex stage (src/preview_gpu.h).
 * One vertex layout for the extracted scene AND the blast-core mesh: world
 * position, gradient normal, flat material id (loom's 64-byte SNVertex
 * layout; the influence blend fields are zero in wool).
 *
 * The UBO block MUST match mesh.frag's declaration member-for-member. */

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in uint aMat;
layout(location = 3) in uint aNBlend;
layout(location = 4) in uvec4 aBid;
layout(location = 5) in vec4 aBw;

layout(set = 0, binding = 0) uniform UBO {
    mat4  vp;
    mat4  light_vp;
    vec4  sun;        /* xyz: unit dir toward the light, w: intensity */
    vec4  view;       /* xyz: camera forward (into the screen), w: unused */
    vec4  params;     /* x: ambient, y: debug mode (0 = lit), z: time, w: point-light count */
    vec4  mats[8];    /* per material: rgb albedo, a: roughness */
    vec4  points[4];  /* per point light: xyz world position, w intensity */
    vec4  pcols[4];   /* per point light: rgb colour, w: attenuation radius (1 = loom default) */
    vec4  emis[8];    /* per material: rgb emissive colour, a: emissive strength (wool extension) */
} ubo;

layout(push_constant) uniform PC {
    vec4 flash;      /* x: flash 0..1, y: mesh id, zw: unused */
} pc;

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) flat out uint vMat;
layout(location = 3) out vec4 vLightClip;

void main() {
    vWorld  = aPos;
    vNormal = aNormal;
    vMat    = aMat;
    vLightClip = ubo.light_vp * vec4(aPos, 1.0);
    gl_Position = ubo.vp * vec4(aPos, 1.0);
}
