#version 450
#extension GL_GOOGLE_include_directive : require
// Full-screen passes over a 3D view, from its targets (renderer_overlay.c): the selection outline (visible parts,
// then the occluded ones faded), Solid's cavity and shadow (multiplied over the color: the blend doubles, so 0.5 is
// neutral) and the objects' outline. Each writes the depth of the surface it marks, so the depth test hides it
// behind what is in front, like the rest of the scene.

#include "view.glsl"

layout(set = 1, binding = 0) uniform usampler2D sel_id;
layout(set = 1, binding = 1) uniform sampler2D sel_depth;
layout(set = 1, binding = 2) uniform usampler2D geom_id;
layout(set = 1, binding = 3) uniform sampler2D geom_nrm;
layout(set = 1, binding = 4) uniform sampler2D geom_depth;

layout(push_constant) uniform PC {
    vec4 mode; // x: 0 outline visible, 1 outline occluded, 2 cavity/shadow, 3 the objects' outline
} pc;

layout(location = 0) out vec4 out_color;

const ivec2 DIRS[8] = ivec2[8](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1), ivec2(1, 1), ivec2(-1, 1),
                               ivec2(1, -1), ivec2(-1, -1));

int rank(uint id) { return id == 0u ? 0 : ((id & 1u) != 0u ? 2 : 1); }

// overlay_outline_detect (overlay.c), with the depth of the side that has the object.
void selection_outline(ivec2 p, bool occluded) {
    ivec2 size = textureSize(sel_id, 0);
    uint self = texelFetch(sel_id, p, 0).r, best = self;
    float d = self != 0u ? texelFetch(sel_depth, p, 0).r : 1.0;
    bool edge = false;
    int w = max(int(vd.outline.x + 0.5), 1);
    for (int i = 0; i < 8; i++)
        for (int k = 1; k <= w; k++) {
            ivec2 q = p + DIRS[i] * k;
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) break;
            uint n = texelFetch(sel_id, q, 0).r;
            if (n == self) continue;
            edge = true;
            if (rank(n) > rank(best) || (rank(n) == rank(best) && n > best)) best = n;
            if (self == 0u && n != 0u) d = min(d, texelFetch(sel_depth, q, 0).r);
        }
    if (!edge || best == 0u) discard;
    vec4 c = (best & 1u) != 0u ? vd.outline_active : vd.outline_selected;
    if (occluded) c.a *= vd.outline.y;
    if (c.a <= 0.002) discard;
    out_color = c;
    // pulled toward the eye by 0.2% of its distance (as the lines): the same surface in the main pass, rasterized by
    // another pipeline, may land a hair in front
    gl_FragDepth = vd.eye.w > 0.5 ? d - 0.00002 : d - 0.002 * (1.0 - d);
}

vec3 view_normal(ivec2 q) { return mat3(vd.view) * texelFetch(geom_nrm, q, 0).xyz; }

vec3 world_at(ivec2 q, float depth) {
    vec2 ndc = (vec2(q) + 0.5) / vd.rect.zw * 2.0 - 1.0;
    vec4 p = vd.inv_viewproj * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}

void effects(ivec2 p) {
    ivec2 size = textureSize(geom_id, 0);
    uint id = texelFetch(geom_id, p, 0).r;
    float d = texelFetch(geom_depth, p, 0).r;
    if (id == 0u || d >= 1.0) discard;
    vec3 n = texelFetch(geom_nrm, p, 0).xyz;
    float f = 1.0;
    int type = int(vd.cavity2.x + 0.5);
    if ((type & 2) != 0) { // Screen: the curvature of the normals (ridges lighter, valleys darker)
        ivec2 xl = clamp(p - ivec2(1, 0), ivec2(0), size - 1), xr = clamp(p + ivec2(1, 0), ivec2(0), size - 1);
        ivec2 yu = clamp(p - ivec2(0, 1), ivec2(0), size - 1), yd = clamp(p + ivec2(0, 1), ivec2(0), size - 1);
        float curv = 0.0;
        if (texelFetch(geom_id, xl, 0).r == id && texelFetch(geom_id, xr, 0).r == id)
            curv += view_normal(xr).x - view_normal(xl).x;
        if (texelFetch(geom_id, yu, 0).r == id && texelFetch(geom_id, yd, 0).r == id)
            curv += view_normal(yu).y - view_normal(yd).y;
        curv *= 0.5;
        f *= 1.0 + clamp(curv, 0.0, 1.0) * vd.cavity.z - clamp(-curv, 0.0, 1.0) * vd.cavity.w;
    }
    if ((type & 1) != 0) { // World: occlusion by the surroundings in a disk of a few pixels (signed: convex lighter)
        // Each sample's height over the pixel's tangent plane, relative to the disk's size in world units: above it
        // (a wall nearby) occludes, below it (falling away) is a ridge. A dead zone takes the depth buffer's rounding on
        // flat faces; a fixed spiral (no per-pixel noise: there is no accumulation over frames to smooth it).
        vec3 wp = world_at(p, d);
        float radius = max(vd.cavity2.y, 2.0), occ = 0.0, weight = 0.0;
        float pixel = vd.eye.w > 0.5 ? length(world_at(p + ivec2(1, 0), d) - wp) // the size of a pixel there
                                     : length(wp - vd.eye.xyz) * 2.0 / max(vd.rect.w, 1.0);
        float scale = pixel * radius + 1e-6;
        for (int i = 0; i < 16; i++) {
            float a = float(i) * 2.3999632, r = radius * sqrt((float(i) + 0.5) / 16.0);
            ivec2 q = clamp(p + ivec2(round(cos(a) * r), round(sin(a) * r)), ivec2(0), size - 1);
            float dq = texelFetch(geom_depth, q, 0).r;
            if (dq >= 1.0 || texelFetch(geom_id, q, 0).r == 0u) continue;
            vec3 dv = world_at(q, dq) - wp;
            float len = length(dv), h = dot(n, dv);
            weight += 1.0;
            if (abs(h) < pixel * 0.35) continue; // flat: the depth's rounding
            occ += clamp(h / scale, -1.0, 1.0) * (1.0 - smoothstep(scale * 1.5, scale * 4.0, len));
        }
        if (weight > 0.0) {
            occ /= weight;
            f *= 1.0 + clamp(-occ, 0.0, 1.0) * vd.cavity.x * 0.8 - clamp(occ, 0.0, 1.0) * vd.cavity.y * 1.4;
        }
    }
    if (vd.params.y > 0.0) { // shadow: the shadow map (3 x 3 PCF), and the faces turned away from the light
        vec3 wp = world_at(p, d) + n * vd.shadow_dir.w; // offset along the normal by about a texel: no acne
        vec4 sp = vd.shadow_mat * vec4(wp, 1.0);
        vec3 s = sp.xyz / sp.w;
        float lit = 1.0;
        if (all(lessThan(abs(s.xy), vec2(1.0))) && s.z > 0.0 && s.z < 1.0) {
            vec2 uv = s.xy * 0.5 + 0.5, texel = 1.0 / vec2(textureSize(shadow_map, 0));
            lit = 0.0;
            for (int y = -1; y <= 1; y++)
                for (int x = -1; x <= 1; x++) lit += texture(shadow_map, vec3(uv + vec2(x, y) * texel, s.z - 0.0005));
            lit /= 9.0;
        }
        lit *= smoothstep(-0.02, 0.12, dot(n, vd.shadow_dir.xyz));
        f *= mix(1.0 - vd.params.y, 1.0, lit);
    }
    out_color = vec4(vec3(clamp(f, 0.0, 2.0) * 0.5), 1.0);
    gl_FragDepth = d;
}

void objects_outline(ivec2 p) {
    ivec2 size = textureSize(geom_id, 0);
    uint self = texelFetch(geom_id, p, 0).r;
    float d = self != 0u ? texelFetch(geom_depth, p, 0).r : 1.0;
    bool edge = false;
    for (int i = 0; i < 4; i++) {
        ivec2 q = p + DIRS[i];
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
        uint n = texelFetch(geom_id, q, 0).r;
        if (n == self) continue;
        edge = true;
        if (n != 0u) d = min(d, texelFetch(geom_depth, q, 0).r);
    }
    if (!edge || d >= 1.0) discard;
    out_color = vd.shade_outline;
    gl_FragDepth = d;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy - vd.rect.xy);
    if (any(lessThan(p, ivec2(0)))) discard;
    int mode = int(pc.mode.x + 0.5);
    if (mode <= 1) {
        if (any(greaterThanEqual(p, textureSize(sel_id, 0)))) discard;
        selection_outline(p, mode == 1);
    } else {
        if (any(greaterThanEqual(p, textureSize(geom_id, 0)))) discard;
        if (mode == 2) effects(p);
        else objects_outline(p);
    }
}
