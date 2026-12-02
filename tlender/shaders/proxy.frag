#version 450
// mesh.frag's lighting with the face normal from the screen-space derivatives (facing the viewer, as mesh.frag's
// two-sided normal does).

layout(location = 0) in vec3 v_pos;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(cross(dFdy(v_pos), dFdx(v_pos)));
    vec3 key = normalize(vec3(pc.n0.w, pc.n1.w, pc.n2.w));
    float diffuse = max(dot(n, key), 0.0);
    float fill = max(dot(n, -key), 0.0);
    float shade = 0.42 + 0.58 * diffuse + 0.10 * fill;
    out_color = vec4(pc.color.rgb * shade, 1.0);
}
