#version 460
#extension GL_GOOGLE_include_directive : require
// Material Preview (renderer_matpreview.c): what the material's output makes, as the render does. The fragment's shading
// point runs the material's node program (the shared kernel, src/kernel/: the same closure as the path tracer, with
// mixes, procedural and image textures, normal maps and bump), then src/matpreview_kernel.h lights its lobes with
// the view's world HDRI (view.glsl): diffuse lobes by its irradiance, glossy and glass lobes by its pre-filtered
// radiance around their mirror and refraction directions. Emission adds; transparency is dithered (Blender 4.2's
// default blend mode for Material Preview).

layout(location = 0) in vec3 v_wpos;
layout(location = 1) in vec3 v_nrm;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec4 v_attr0; // the Attribute / Color Attribute nodes' values (matpreview.h ids 0 and 1)
layout(location = 4) in vec4 v_attr1;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 m0, m1, m2;
    ivec4 info; // material, object, flags (1: mirrored), unused
} pc;

#include "view.glsl"

layout(std430, set = 1, binding = 0) readonly buffer KFloats { float g_kfloats[]; }; // matpreview.h's block
layout(std430, set = 1, binding = 1) readonly buffer Tex { uint g_tex[]; };          // its images' texels

// The node groups the scene's materials use (kernel_svm_types.h): the driver drops the interpreter's other cases.
layout(constant_id = 0) const uint kfeature_nodes = 0x4FFFFu; // SVMG_OPS
#define KERNEL_NODE_GROUPS kfeature_nodes

#define KERNEL_FEATURE_LAMPS 0
#define KERNEL_FEATURE_RENDERX 0
#define KERNEL_FEATURE_SMOOTH 1
#define KERNEL_FEATURE_SPHERES 0
#define KERNEL_FEATURE_LIGHT_EXTRA 0
#define KERNEL_FEATURE_VOLUME 0
#define KERNEL_FEATURE_SVM 1
#if defined(KERNEL_HAIR_MODULE) && KERNEL_HAIR_MODULE != 0
#define KERNEL_FEATURE_HAIR 1 // hair closures and the simulation textures (the extended module)
#else
#define KERNEL_FEATURE_HAIR 0
#endif

#define KERNEL_ATTR_VARYING(id) ((id) == 0 ? v_attr0 : (id) == 1 ? v_attr1 : vec4(0.0, 0.0, 0.0, 1.0))
#define KERNEL_GLSL
#include "kernel/kernel_types.h"

float kfetch(int kg, int i) { return g_kfloats[i]; }
uint ktex_fetch(int kg, int i) { return g_tex[i]; }
KTriangle fetch_triangle(int kg, int prim) { // the Attribute node only, which reads the varyings here
    KTriangle t;
    t.p0 = t.p1 = t.p2 = t.n0 = t.n1 = t.n2 = vec3(0.0);
    t.uv0 = t.uv1 = t.uv2 = vec2(0.0);
    t.mat = t.object = t.light = t.info = 0;
    t.kind = KPRIM_MESH;
    return t;
}
float ktime(int kg) { return 0.5; }
void kset_time(int kg, float t) {}

#include "kernel/kernel_svm.h"

vec3 preview_env_diffuse(int kg, vec3 n) { return hdri_irradiance(n); }
vec3 preview_env_specular(int kg, vec3 r, float rough) { return hdri_eval(r, rough * rough); }

#include "matpreview_kernel.h"

layout(location = 0) out vec4 out_color;

// Interleaved gradient noise (Jimenez): the dithered transparency's threshold per pixel.
float dither(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

void main() {
    vec3 P = v_wpos;
    vec3 dpx = dFdx(P), dpy = dFdy(P);
    vec2 duvx = dFdx(v_uv), duvy = dFdy(v_uv);
    bool front = gl_FrontFacing == ((pc.info.z & 1) == 0);
    vec3 wo = view_dir_world(P);
    float footprint = max(length(dpx), length(dpy));
    ShadingData sd = preview_shading_data(0, P, v_nrm, dpx, dpy, v_uv, duvx, duvy, front, wo, pc.info.x, pc.info.y,
                                          footprint, length(vd.eye.xyz - P));
    Closure c = shader_eval_surface(0, sd, true); // one call: the interpreter is inlined at each
    if ((pc.info.z & 2) != 0) { // Solid > Texture's channel view: the value (the emission of its program), lit like Solid
        vec3 x = c.emission * intBitsToFloat(pc.info.w);
        int disp = (pc.info.z >> 2) & 3; // matchannel.h: 0 color (to the display), 1 data (as it is), 2 a world normal
        vec3 base = disp == 0 ? mix(12.92 * x, 1.055 * pow(max(x, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), x))
                  : disp == 2 ? x * 0.5 + 0.5 : x;
        if (any(isnan(base)) || any(isinf(base))) base = vec3(1.0, 0.0, 1.0);
        vec3 n = normalize(v_nrm);
        if (!front) n = -n;
        out_color = vec4(face_orientation(shade_surface(clamp(base, 0.0, 1.0), n, 0.0, 0.5, 0), front), 1.0);
        return;
    }
    float alpha = preview_closure_alpha(c);
    // the back faces take another threshold: through a transparent surface its far side shows (two layers, as the render)
    if (alpha < 1.0 && fract(dither(gl_FragCoord.xy) + (front ? 0.0 : 0.618034)) >= alpha) discard;
    // the lobes and the emission carry the opacity in their weights: a pixel that is drawn shows them undivided
    vec3 L = view_fog_at((preview_closure_light(0, c, sd) * vd.params.z + c.emission) / max(alpha, 1e-3), P); // the height fog
    if (any(isnan(L)) || any(isinf(L))) L = vec3(1.0, 0.0, 1.0);
    out_color = vec4(face_orientation(tonemap_display(L), front), 1.0);
}
