#version 450
/* spark.frag — soft round emissive billboard: alpha = (1 - r^2)^2 * fade.
 * No textures; palette colour from the UBO. */

layout(set = 0, binding = 0) uniform UBO {
    mat4  vp;
    vec4  time;
    vec4  col;
    vec4  camRight;
    vec4  camUp;
} ubo;

layout(location = 0) in vec2 vCorner;
layout(location = 1) in float vFall;
layout(location = 0) out vec4 outColor;

void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) discard;
    float fall = (1.0 - r2) * (1.0 - r2);     /* soft round falloff */
    float a = fall * vFall;
    outColor = vec4(ubo.col.rgb * a, a);
}
