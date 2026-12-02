#version 450
// The rain's streaks and splashes (rain.vert): soft across, fading towards the tail; a splash is a crown of droplets
// thrown up (a ring of soft dots over an arc), thrown forward to one side when the drop came slanted; a snow flake is a
// soft white star.
layout(std430, set = 0, binding = 2) readonly buffer Params { vec4 g_p[]; };

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_alpha;
layout(location = 2) flat in int v_kind;
layout(location = 3) in float v_slant;
layout(location = 0) out vec4 o_color;

void main() {
    vec3 col = g_p[4].xyz;
    float a;
    if (v_kind == 0) {
        float across = exp(-v_uv.x * v_uv.x * 3.0);
        float along = smoothstep(0.0, 0.15, v_uv.y) * (1.0 - v_uv.y * 0.6); // the head is the brightest
        a = across * along;
    } else if (v_kind == 1) {
        // the crown: droplets on an arc rising from the impact; slanted, most of them on the side it was going to
        vec2 q = vec2(v_uv.x - 0.35 * v_slant, v_uv.y * 1.2);
        float r = length(vec2(q.x * (1.0 - 0.3 * v_slant), max(q.y, 0.0) * 1.4));
        float ring = exp(-pow((r - 0.75) * 5.0, 2.0)) * step(0.0, q.y);
        float ang = atan(q.y, q.x);
        float dots = 0.55 + 0.45 * cos(ang * 9.0);
        float fwd = mix(1.0, smoothstep(-0.6, 0.6, cos(ang)), v_slant); // little thrown back up the slope
        float core = exp(-dot(q, q) * 9.0) * 0.6;
        a = max(ring * dots * fwd, core);
    } else {
        // a flake: a soft disc with six faint arms
        float r = length(v_uv);
        float ang = atan(v_uv.y, v_uv.x);
        float arms = 0.75 + 0.25 * pow(abs(cos(ang * 3.0)), 6.0);
        a = smoothstep(1.0, 0.35, r / arms);
        col = vec3(0.95, 0.96, 1.0);
    }
    a *= v_alpha;
    if (a < 0.003) discard;
    o_color = vec4(col, a);
}
