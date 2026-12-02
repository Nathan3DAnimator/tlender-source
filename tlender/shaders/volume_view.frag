#version 450
// Volume objects in the viewport: emission-absorption ray marching of the 3D texture (density, temperature, fuel,
// flame), with self-shadowing toward one light, the scene's depth ending the ray at the meshes inside the volume.
// A mesh's volume material in Material Preview (mode.x): the texture holds its albedo and extinction, vol_emit its
// emission, baked over the object's box.
// Written premultiplied (color, coverage) over what is drawn.
#include "volume_view.glsl"

layout(set = 1, binding = 0) uniform sampler3D vol;     // r density, g temperature, b fuel, a flame
layout(set = 1, binding = 1) uniform sampler2D ramp;    // the fire's color by flame (256 x 1, linear)
layout(set = 1, binding = 2) uniform sampler3D vol_emit; // a material's volume (mode.x): its emission
layout(set = 0, binding = 1) uniform sampler2D depth_tex; // the view's depth (the geometry prepass), when dim.w

layout(location = 0) out vec4 out_color;

float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }

// The optical depth from p toward a light (texture space direction) through a few growing steps (texels: 1, 2, 4...).
float light_depth(vec3 p, vec3 ldir, bool mat, int shadow_steps) {
    float lscale = length(mat3(u.tex_to_world) * ldir);
    float od = 0.0, s = 0.0, ls = 1.0 / max(max(abs(ldir.x) * u.dim.x, abs(ldir.y) * u.dim.y), abs(ldir.z) * u.dim.z);
    for (int k = 0; k < shadow_steps; k++) {
        float len = ls * float(1 << k);
        s += len;
        vec3 q = p + ldir * (s - 0.5 * len);
        if (any(lessThan(q, vec3(0.0))) || any(greaterThan(q, vec3(1.0)))) break;
        vec4 sq = texture(vol, q);
        od += max(mat ? sq.a : sq.r, 0.0) * len * lscale;
    }
    return od;
}

void main() {
    vec2 px = gl_FragCoord.xy - u.viewport.xy;
    vec2 ndc = px / u.viewport.zw * 2.0 - 1.0;
    vec4 a = u.clip_to_tex * vec4(ndc, 0.0, 1.0), b = u.clip_to_tex * vec4(ndc, 1.0, 1.0);
    vec3 o = a.xyz / a.w, d = b.xyz / b.w - o; // the ray from the near to the far plane (param 0 .. 1)
    // the box [0, 1]^3
    vec3 inv = 1.0 / d;
    vec3 t0 = (vec3(0.0) - o) * inv, t1 = (vec3(1.0) - o) * inv;
    vec3 tmin = min(t0, t1), tmax = max(t0, t1);
    float ta = max(max(max(tmin.x, tmin.y), tmin.z), 0.0), tb = min(min(min(tmax.x, tmax.y), tmax.z), 1.0);
    // only the box's exit face draws (both faces are rasterized: no winding to trust, and the camera may be inside)
    // (the face the fragment is on: its coordinate nearest 0 or 1; it is the exit when the ray leaves the box through it)
    vec4 fp = u.clip_to_tex * vec4(ndc, gl_FragCoord.z, 1.0);
    vec3 q = fp.xyz / fp.w;
    vec3 e0 = abs(q), e1 = abs(q - 1.0);
    vec3 ed = min(e0, e1);
    int ax = ed.x < ed.y ? (ed.x < ed.z ? 0 : 2) : (ed.y < ed.z ? 1 : 2);
    bool high = e1[ax] < e0[ax];
    if ((high && d[ax] < 0.0) || (!high && d[ax] > 0.0)) discard;
    if (u.dim.w > 0.5) { // the meshes in front end the ray
        float z = texelFetch(depth_tex, ivec2(px), 0).r;
        if (z < 1.0) {
            vec4 s = u.clip_to_tex * vec4(ndc, z, 1.0);
            vec3 p = s.xyz / s.w - o;
            tb = min(tb, dot(p, d) / dot(d, d));
        }
    }
    if (tb <= ta) discard;
    // a step of about one texel (ambient.w per texel)
    vec3 dt = abs(d) * u.dim.xyz;
    float texels = max(max(dt.x, dt.y), dt.z) * (tb - ta);
    int steps = int(clamp(texels * u.ambient.w, 1.0, u.flame.z));
    float h = (tb - ta) / float(steps);
    float world_step = length(mat3(u.tex_to_world) * (d * h));
    vec3 ldir = u.light_dir.xyz;
    int shadow_steps = int(u.flame.w);
    float T = 1.0;
    vec3 L = vec3(0.0), E = vec3(0.0); // scattered (premultiplied) and emitted light
    float t = ta + h * hash(gl_FragCoord.xy);
    float sigma_scale = u.smoke.w;
    for (int i = 0; i < steps; i++, t += h) {
        vec3 p = o + d * t;
        vec4 v = texture(vol, p);
        bool mat = u.mode.x > 0.5;
        if (u.mode.z > 1.5 && !mat) { // S31, the toon look: the smoke and the flame in flat bands (smoke_toon_density / _unit)
            float nb = u.mode.z;
            float dn = max(v.r, 0.0), fq = max(v.a, 0.0);
            v.r = dn > 1e-4 ? -log(1.0 - (ceil((1.0 - exp(-dn)) * nb) - 0.5) / nb) : 0.0;
            v.a = fq > 1e-4 ? (ceil(min(fq, 1.0) * nb) - 0.5) / nb : 0.0;
        }
        float sigma = max(mat ? v.a : v.r, 0.0) * sigma_scale;
        float fl = mat ? 0.0 : max(v.a, 0.0);
        vec3 mat_emit = mat ? texture(vol_emit, p).rgb : vec3(0.0);
        if (sigma < 1e-4 && fl < 1e-4 && dot(mat_emit, vec3(1.0)) < 1e-5) continue;
        float ext = exp(-sigma * world_step);
        vec3 inscatter = u.ambient.rgb;
        if (u.light_dir.w > 0.5 && sigma > 1e-4) {
            // the light's transmittance through the volume
            inscatter += u.light_color.rgb * exp(-light_depth(p, ldir, mat, shadow_steps) * sigma_scale * u.light_color.w);
            // S11: the scene's other lights, each with its own shadow (two steps fewer)
            int more = int(u.mode.y);
            for (int li = 0; li < more; li++)
                inscatter += u.more_color[li].rgb *
                             exp(-light_depth(p, u.more_dir[li].xyz, mat, max(shadow_steps - 2, 2)) * sigma_scale * u.light_color.w);
        }
        vec3 emit = vec3(0.0);
        fl = min(fl, 1.0); // saturated, as the render's Fire node
        if (fl > 1e-4) emit = texture(ramp, vec2(fl, u.flame.y)).rgb * (u.flame.x * fl * fl);
        if (mat) emit = mat_emit;
        // integrated over the step (constant coefficients): scattering by the smoke's albedo, emission by the flame
        vec3 Ls = (mat ? v.rgb : u.smoke.rgb) * inscatter;
        float w = 1.0 - ext;
        L += T * Ls * w;
        E += T * emit * (sigma > 1e-4 ? w / max(sigma, 1e-4) : world_step);
        T *= ext;
        if (T < 0.004) {
            T = 0.0;
            break;
        }
    }
    float alpha = 1.0 - T;
    if (alpha < 1e-4 && dot(E, vec3(1.0)) < 1e-4) discard;
    // display values: the smoke's color over what is behind (premultiplied), the glow added; a soft shoulder, then the
    // sRGB-ish curve of the viewport
    vec3 c = pow(vec3(1.0) - exp(-L / max(alpha, 1e-3)), vec3(1.0 / 2.2)) * alpha;
    vec3 e = pow(vec3(1.0) - exp(-E), vec3(1.0 / 2.2));
    out_color = vec4(c + e * (1.0 - c), alpha);
}
