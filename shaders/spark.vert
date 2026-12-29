#version 450
/* spark.vert — wool's spark layer: GPU-ANALYTIC particles. Spawn state
 * (pos, dir, speed, size, seed) is uploaded once per trigger; the per-frame
 * position p += v*t with v.z -= g*t^2 is computed HERE from the spawn state
 * and the UBO time — zero per-frame CPU update. Rendered as small emissive
 * billboards (quad expanded in view space by camRight/camUp).
 *
 * Per-instance attributes (location 0..4) come from the spawn buffer; the
 * per-vertex quad corner (location 5, vec2 in [-1,1]) comes from a 6-vert
 * quad buffer drawn instanced. */

layout(location = 0) in vec3 iPos;
layout(location = 1) in vec3 iDir;
layout(location = 2) in vec2 iSpeedSize;   /* x: speed, y: size */
layout(location = 3) in uint iSeed;
layout(location = 5) in vec2 aCorner;       /* quad corner [-1,1] */

layout(set = 0, binding = 0) uniform UBO {
    mat4  vp;
    vec4  time;       /* x: effect time t (seconds), y: lifetime, z: gravity, w: unused */
    vec4  col;        /* rgb spark colour, w: unused */
    vec4  camRight;   /* world-space screen-right (for the billboard) */
    vec4  camUp;      /* world-space screen-up */
} ubo;

layout(location = 0) out vec2 vCorner;    /* quad corner in [-1,1] */
layout(location = 1) out float vFall;     /* lifetime fade */

void main() {
    float t = ubo.time.x;
    float life = max(ubo.time.y, 1e-3);
    float fade = clamp(1.0 - t / life, 0.0, 1.0);
    /* p += v*t ; v.z -= g*t^2  (integrated: -0.5*g*t^2) — same formula as the
     * CPU path (effect_spark_pos_at), so GPU and headless agree */
    vec3 p = iPos + iDir * iSpeedSize.x * t;
    p.z -= 0.5 * ubo.time.z * t * t;
    float shrink = 0.4 + 0.6 * fade;
    vec3 world = p + (ubo.camRight.xyz * aCorner.x + ubo.camUp.xyz * aCorner.y)
                   * (iSpeedSize.y * shrink);
    vCorner = aCorner;
    vFall = fade;
    gl_Position = ubo.vp * vec4(world, 1.0);
}
