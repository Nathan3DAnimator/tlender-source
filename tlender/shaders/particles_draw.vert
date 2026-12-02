#version 450
// Particles in the viewport, straight from the simulation's buffers (no vertex buffer except for instanced objects):
// MODE 0 dots, 1 spheres (camera-facing discs shaded as spheres), 2 circles, 3 crosses, 4 axes (the particle's
// rotation), 5 an instanced mesh (one instance per particle). Particles not shown (unborn, dead) collapse off screen;
// with a display percentage below 100 every stride-th particle is drawn.
layout(constant_id = 0) const int MODE = 0;

layout(std430, set = 0, binding = 2) readonly buffer Pos { vec4 g_pos[]; };
layout(std430, set = 0, binding = 3) readonly buffer Vel { vec4 g_vel[]; };
layout(std430, set = 0, binding = 4) readonly buffer Rot { vec4 g_rot[]; };
layout(std430, set = 0, binding = 6) readonly buffer Disp { float d[]; }; // display settings (renderer_particles.c)

#ifdef INSTANCED // the instanced mesh's vertices (built apart: the other modes have no vertex input)
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;
layout(std430, set = 0, binding = 7) readonly buffer Pick { uint g_pick[]; }; // particles grouped by the object they show
#endif

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 right; // camera axes (world), w: point size in pixels
    vec4 up;
    vec4 fwd;
    vec4 light; // xyz key light (world)
} pc;

layout(location = 0) out vec4 v_col;
layout(location = 1) out vec2 v_uv;
layout(location = 2) out vec3 v_nrm;

#define D_FRAME 0
#define D_START 1
#define D_SPAN 2
#define D_COUNT 3
#define D_STRIDE 4
#define D_COLOR_MODE 5
#define D_COLOR 6
#define D_UNBORN 9
#define D_DEAD 10
#define D_SIZE 12      // display size (circle, cross, axis)
#define D_SIZE_LIFE 14 // on, start, end
#define D_COLOR_LIFE 17 // on, start rgb, end rgb
#define D_VEL_SCALE 24
#define D_INST_SIZE 36
#define D_HAS_ROT 37
#define D_OBJ 48       // per instanced object: the rows of a 3x4 (16 floats each)

vec3 qrot(vec4 q, vec3 v) {
    vec3 t = 2.0 * cross(q.yzw, v);
    return v + q.x * t + cross(q.yzw, t);
}

void main() {
    int per = MODE == 0 ? 1 : (MODE == 1 ? 6 : (MODE == 2 ? 24 : 6));
    int i = MODE == 5 ? gl_InstanceIndex : gl_VertexIndex / per;
    int k = MODE == 5 ? 0 : gl_VertexIndex - i * per;
    int p = int(float(i) * d[D_STRIDE]);
#ifdef INSTANCED
    // per draw: up.w the stride, fwd.w the first item of the object's pick group (-1: every particle), light.w the object
    float pick_first = pc.fwd.w;
    p = pick_first >= 0.0 ? int(g_pick[int(pick_first) + int(float(i) * pc.up.w)]) : int(float(i) * pc.up.w);
#endif
    vec4 P = g_pos[p], V = g_vel[p];
    float frame = d[D_FRAME];
    float birth = d[D_START] + d[D_SPAN] * (float(p) / d[D_COUNT]);
    bool shown = birth <= frame ? (P.w > frame || d[D_DEAD] != 0.0) : d[D_UNBORN] != 0.0;
    v_uv = vec2(0.0);
    v_nrm = vec3(0.0, 0.0, 1.0);
    if (!shown) {
        gl_Position = vec4(0.0, 0.0, -2.0, 1.0); // clipped
        gl_PointSize = 1.0;
        v_col = vec4(0.0);
        return;
    }
    float life = P.w - birth;
    float age = clamp(life > 0.0 ? (frame - birth) / life : 0.0, 0.0, 1.0);
    float size = V.w;
    if (d[D_SIZE_LIFE] != 0.0) size *= mix(d[D_SIZE_LIFE + 1], d[D_SIZE_LIFE + 2], age);
    vec3 col = vec3(d[D_COLOR], d[D_COLOR + 1], d[D_COLOR + 2]);
    int cm = int(d[D_COLOR_MODE]);
    if (cm == 1) {
        float v = min(length(V.xyz) * d[D_VEL_SCALE], 1.0);
        col = vec3(v, 0.3 + 0.4 * (1.0 - abs(v - 0.5) * 2.0), 1.0 - v);
    } else if (cm == 2) {
        col = vec3(1.0 - age * 0.8, 0.9 - age * 0.6, 0.2 + age * 0.6);
    }
    if (d[D_COLOR_LIFE] != 0.0)
        col = mix(vec3(d[D_COLOR_LIFE + 1], d[D_COLOR_LIFE + 2], d[D_COLOR_LIFE + 3]),
                  vec3(d[D_COLOR_LIFE + 4], d[D_COLOR_LIFE + 5], d[D_COLOR_LIFE + 6]), age);
    v_col = vec4(col, 1.0);
    vec3 w = P.xyz;
    if (MODE == 0) {
        gl_PointSize = pc.right.w;
    } else if (MODE == 1) {
        int c = k < 3 ? k : (k == 3 ? 0 : k - 2);  // two triangles: 0 1 2, 0 2 3
        vec2 q = c == 0 ? vec2(-1.0, -1.0) : (c == 1 ? vec2(1.0, -1.0) : (c == 2 ? vec2(1.0, 1.0) : vec2(-1.0, 1.0)));
        v_uv = q;
        w += (pc.right.xyz * q.x + pc.up.xyz * q.y) * size;
    } else if (MODE == 2) {
        float a = float(k / 2 + (k & 1)) * (6.2831853 / 12.0);
        w += (pc.right.xyz * cos(a) + pc.up.xyz * sin(a)) * d[D_SIZE];
    } else if (MODE == 3 || MODE == 4) {
        vec3 ax = k < 2 ? vec3(1.0, 0.0, 0.0) : (k < 4 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0));
        float sgn = MODE == 3 ? ((k & 1) == 0 ? -1.0 : 1.0) : float(k & 1);
        if (MODE == 4) {
            v_col = vec4(ax, 1.0);
            if (d[D_HAS_ROT] != 0.0) ax = qrot(g_rot[p], ax);
        }
        w += ax * sgn * d[D_SIZE];
    } else {
#ifdef INSTANCED
        int ob = D_OBJ + 16 * int(pc.light.w);
        vec4 r0 = vec4(d[ob], d[ob + 1], d[ob + 2], d[ob + 3]), r1 = vec4(d[ob + 4], d[ob + 5], d[ob + 6], d[ob + 7]);
        vec4 r2 = vec4(d[ob + 8], d[ob + 9], d[ob + 10], d[ob + 11]);
        vec3 lp = vec3(dot(r0.xyz, in_pos) + r0.w, dot(r1.xyz, in_pos) + r1.w, dot(r2.xyz, in_pos) + r2.w);
        vec3 ln = vec3(dot(r0.xyz, in_nrm), dot(r1.xyz, in_nrm), dot(r2.xyz, in_nrm));
        lp *= size * d[D_INST_SIZE]; // the particle size scales the object and its place in a whole collection
        if (d[D_HAS_ROT] != 0.0) {
            lp = qrot(g_rot[p], lp);
            ln = qrot(g_rot[p], ln);
        }
        w += lp;
        v_nrm = ln;
#endif
    }
    gl_Position = pc.viewproj * vec4(w, 1.0);
}
