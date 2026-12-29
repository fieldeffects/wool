#version 450
/* smoke.vert — fullscreen triangle for the smoke overlay pass (sanctioned
 * effects carve-out: this pass never touches the world mesh path). No
 * vertex buffer: 3 verts from gl_VertexIndex. */

layout(location = 0) out vec2 vNdc;

void main() {
    /* fullscreen triangle */
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vNdc = p * 2.0 - 1.0;
    gl_Position = vec4(vNdc, 0.0, 1.0);
}
