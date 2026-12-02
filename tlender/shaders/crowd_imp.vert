#version 450
// Crowd impostors (crowd_gpu.c, crowd_impostor.c): a far agent as a card turned to the eye about the up axis, showing
// the atlas tile of the nearest of the 16 angles around the agent and of its pose's main clip frame (the record's row).
layout(std430, set = 1, binding = 1) readonly buffer Inst { vec4 g_inst[]; }; // the agents' records (crowd.vert's)

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 eye;    // xyz the eye, w 1; an orthographic view: w 0, xyz toward the eye
    uvec4 atlas; // tile width, tile height, the atlas' width (pixels), angles
    vec4 card;   // half width, height, bottom (agent space at scale 1)
} pc;

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out uvec2 v_tile;  // column, row
layout(location = 2) out vec3 v_wpos;
layout(location = 3) flat out uint v_agent;
layout(location = 4) flat out vec2 v_frame; // heading of the tile's view (radians), the agent's heading

void main() {
    uint base = uint(gl_InstanceIndex) * 9u;
    vec4 a = g_inst[base];      // position, heading
    vec4 b = g_inst[base + 1u]; // tilt x, tilt y, scale, value
    vec4 c = g_inst[base + 2u]; // hue turn, IK, row (uint bits)
    vec3 to_eye = pc.eye.w > 0.5 ? pc.eye.xyz - a.xyz : pc.eye.xyz;
    float n = float(pc.atlas.w);
    float yaw = atan(to_eye.y, to_eye.x) - a.w; // the eye's angle in the agent's frame
    float k = floor(yaw / 6.2831853 * n + 0.5);
    uint col = uint(mod(k, n));
    float th = a.w + float(col) / n * 6.2831853; // the tile's eye direction, in the world
    vec3 right = vec3(-sin(th), cos(th), 0.0);
    int vi = gl_VertexIndex;
    vec2 q = vec2(vi == 1 || vi == 2 || vi == 4 ? 1.0 : 0.0, vi == 2 || vi == 4 || vi == 5 ? 1.0 : 0.0);
    float s = b.z;
    vec3 wp = a.xyz + right * ((q.x * 2.0 - 1.0) * pc.card.x * s) + vec3(0.0, 0.0, (pc.card.z + q.y * pc.card.y) * s);
    gl_Position = pc.viewproj * vec4(wp, 1.0);
    v_uv = vec2(q.x, 1.0 - q.y);
    v_tile = uvec2(col, floatBitsToUint(c.z));
    v_wpos = wp;
    v_agent = uint(gl_InstanceIndex);
    v_frame = vec2(th, a.w);
}
