#version 450
// Round, lit points (a sphere's normal from gl_PointCoord) for the liquid's particles and its whitewater.
layout(location = 0) in vec4 v_col;
layout(location = 0) out vec4 out_color;

void main() {
    vec2 uv = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(uv, uv);
    if (r2 > 1.0) discard;
    vec3 n = vec3(uv.x, -uv.y, sqrt(1.0 - r2));
    float shade = 0.45 + 0.55 * max(dot(n, normalize(vec3(-0.4, 0.5, 0.75))), 0.0);
    float spec = pow(max(dot(reflect(-normalize(vec3(-0.4, 0.5, 0.75)), n), vec3(0.0, 0.0, 1.0)), 0.0), 24.0) * 0.35;
    out_color = vec4(v_col.rgb * shade + spec, v_col.a);
}
