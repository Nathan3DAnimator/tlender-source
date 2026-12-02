// The 3D view's shading data (renderer_overlay.c: ViewUbo, one block per view and frame), set 0, and the lighting of
// Solid (Studio / MatCap / Flat) and Material Preview (a rasterized PBR lit by the world HDRI of studiolight.h).
// Included by the shade pipelines' fragment shaders (shade.frag, tex.frag, tex_udim.frag) and the full-screen passes.

layout(std140, set = 0, binding = 0) uniform ViewData {
    mat4 view;          // world -> view (x right, y up, z toward the viewer)
    mat4 inv_viewproj;  // clip -> world
    mat4 shadow_mat;    // world -> the shadow map's clip space
    vec4 rect;          // the view in framebuffer pixels: x, y, w, h
    vec4 eye;           // world position of the eye, w: 1 orthographic
    vec4 fwd;           // world view direction, w: unused
    ivec4 mode;         // x lighting (0 studio, 1 MatCap, 2 flat, 3 Material Preview), y MatCap layer, z VF_* flags, w lobes
    vec4 params;        // x X-ray alpha, y shadow intensity, z world strength, w world background blur
    vec4 studio_dir[4]; // view space, w: smooth (wrap)
    vec4 studio_diff[4];
    vec4 studio_spec[4];
    vec4 ambient;
    vec4 sky, horizon, ground; // the HDRI gradient; sky.w: the world's opacity behind the objects
    vec4 lobe_dir[8];   // world, w: sharpness
    vec4 lobe_col[8];   // amplitude
    vec4 outline_active, outline_selected; // the selection outline's colors
    vec4 outline;       // x width (px), y alpha of the occluded parts, z: unused
    vec4 shade_outline; // the objects' outline color (rgb), a: opacity
    vec4 cavity;        // x ridge, y valley (World: occlusion), z ridge, w valley (Screen: curvature)
    vec4 cavity2;       // x type bits (1 world, 2 screen), y the occlusion distance (pixels), z: unused
    vec4 shadow_dir;    // world direction toward the shadows' light, w: the normal offset (world units)
    vec4 bg;            // background color
    vec4 fog_a;         // Material Preview's height fog (renderer_overlay.c): x density (1/m), y height, z falloff, w start
    vec4 fog_b;         // x distance, y anisotropy, z on (1) / off (0)
    vec4 fog_c;         // albedo
    vec4 fog_d;         // emission (per unit of extinction)
} vd;

layout(set = 0, binding = 1) uniform sampler2DArray matcaps;
layout(set = 0, binding = 2) uniform sampler2DShadow shadow_map;
layout(set = 0, binding = 3) uniform sampler2D world_map; // the Scene World itself (world_preview_sky_map), VF_WORLD_MAP

#define VF_MATCAP_FLIP 1
#define VF_SPECULAR 2
#define VF_FACE_ORIENT 4
#define VF_WORLD_MAP 8 // Material Preview's Scene World has its map: the background and sharp reflections read it

// MeshPush (mesh.vert): n0.w metallic, n1.w roughness, n2.w per-draw flags, color.a the mirror sign.
#define DF_SIMPLE 1 // the overlays' look (bones, shapes): the key light only, whatever the view's lighting
#define DF_ALPHA_CLIP 2   // tex.frag: the texels under the cutoff (bits 8-15, / 255) are not drawn (Blender's Workbench)
#define DF_ALPHA_DITHER 4 // tex.frag: the alpha as dithered coverage (Material Preview's transparency)

// The textured pipelines' alpha (Solid > Texture): discards the fragment the image's alpha leaves out.
void texture_alpha_test(float a, int flags, bool front) {
    if ((flags & DF_ALPHA_CLIP) != 0 && a < float((flags >> 8) & 255) / 255.0) discard;
    if ((flags & DF_ALPHA_DITHER) != 0 && a < 1.0) {
        float d = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))); // Jimenez' noise
        if (fract(d + (front ? 0.0 : 0.618034)) >= a) discard;
    }
}

vec3 frag_world_pos() {
    vec2 ndc = (gl_FragCoord.xy - vd.rect.xy) / vd.rect.zw * 2.0 - 1.0;
    vec4 p = vd.inv_viewproj * vec4(ndc, gl_FragCoord.z, 1.0);
    return p.xyz / p.w;
}

vec3 view_dir_world(vec3 wpos) { // toward the eye
    return vd.eye.w > 0.5 ? -vd.fwd.xyz : normalize(vd.eye.xyz - wpos);
}

float sat(float x) { return clamp(x, 0.0, 1.0); }

// --- World HDRI (studiolight.c: studio_hdri_eval / studio_hdri_irradiance) ---

vec3 hdri_gradient(float z, float blur) {
    float t = z / (0.15 + 0.85 * sat(blur));
    return t >= 0.0 ? mix(vd.horizon.rgb, vd.sky.rgb, smoothstep(0.0, 1.0, t))
                    : mix(vd.horizon.rgb, vd.ground.rgb, smoothstep(0.0, 1.0, -t));
}

// The Scene World's map along d (equirectangular like the kernel's: u = 0.5 - atan2(y, x) / 2 pi, row 0 at -Z).
vec3 world_map_at(vec3 d) {
    float u = 0.5 - atan(d.y, d.x) * 0.15915494, v = asin(clamp(d.z, -1.0, 1.0)) * 0.31830989 + 0.5;
    return texture(world_map, vec2(u, v)).rgb;
}

vec3 hdri_eval(vec3 d, float blur) {
    vec3 c = hdri_gradient(d.z, blur);
    float b = max(blur, 0.01), lb = 2.0 / (b * b);
    for (int i = 0; i < vd.mode.w; i++) {
        float l = vd.lobe_dir[i].w, l2 = l * lb / (l + lb), scale = lb / (l + lb);
        c += vd.lobe_col[i].rgb * exp(l2 * (dot(vd.lobe_dir[i].xyz, d) - 1.0)) * scale;
    }
    // the World itself where it is sharp (the background, mirrors): the fit above has no clouds, no sun disc
    if ((vd.mode.z & VF_WORLD_MAP) != 0) c = mix(world_map_at(d), c, smoothstep(0.0, 0.25, blur));
    return c;
}

float sg_inner(vec3 m1, float l1, vec3 m2, float l2) {
    float dm = length(m1 * l1 + m2 * l2);
    if (dm < 1e-4) return 12.566371 * exp(-l1 - l2);
    return 6.2831853 * (exp(dm - l1 - l2) - exp(-dm - l1 - l2)) / dm;
}

vec3 hdri_irradiance(vec3 n) {
    vec3 c = hdri_gradient(n.z * 0.75, 1.0);
    for (int i = 0; i < vd.mode.w; i++)
        c += vd.lobe_col[i].rgb * (1.17 * sg_inner(vd.lobe_dir[i].xyz, vd.lobe_dir[i].w, n, 2.133) / 3.1415927);
    return c;
}

vec2 env_brdf(float roughness, float nv) { // Karis' analytic fit of the split-sum
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022), c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

vec3 tonemap_display(vec3 x) { // a filmic shoulder (Narkowicz's ACES fit), then the sRGB curve
    x = max(x, vec3(0.0));
    vec3 t = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    return mix(12.92 * t, 1.055 * pow(t, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), t));
}

vec3 view_fog_at(vec3 L, vec3 wpos); // below

vec3 shade_pbr(vec3 base, vec3 n, vec3 wpos, float metallic, float roughness) {
    vec3 v = view_dir_world(wpos);
    float nv = max(dot(n, v), 1e-3);
    float rough = clamp(roughness, 0.03, 1.0), a = rough * rough;
    vec3 f0 = mix(vec3(0.04), base, metallic);
    vec2 ab = env_brdf(rough, nv);
    vec3 r = reflect(-v, n);
    vec3 spec = hdri_eval(r, a) * (f0 * ab.x + ab.y);
    vec3 diff = base * (1.0 - metallic) * hdri_irradiance(n);
    return tonemap_display(view_fog_at((diff + spec) * vd.params.z, wpos));
}

// --- Solid ---

vec3 shade_studio(vec3 base, vec3 nv, float metallic, float roughness) {
    vec3 diffuse = vd.ambient.rgb, specular = vec3(0.0);
    float shininess = exp2(10.0 * (1.0 - sat(roughness)) + 1.0), norm = shininess * 0.125 + 1.0;
    bool spec_on = (vd.mode.z & VF_SPECULAR) != 0;
    for (int i = 0; i < 4; i++) {
        vec3 L = vd.studio_dir[i].xyz;
        float w = vd.studio_dir[i].w, nl = dot(nv, L);
        diffuse += vd.studio_diff[i].rgb * sat((nl + w) / ((1.0 + w) * (1.0 + w)));
        if (spec_on) {
            vec3 h = normalize(L + vec3(0.0, 0.0, 1.0));
            specular += vd.studio_spec[i].rgb * pow(sat(dot(nv, h)), shininess) * sat(nl) * norm;
        }
    }
    vec3 spec_col = mix(vec3(0.05), base, metallic);
    return base * (1.0 - metallic) * diffuse + spec_col * specular;
}

vec3 shade_matcap(vec3 base, vec3 nv) {
    vec2 uv = vec2(0.5 + 0.5 * nv.x, 0.5 - 0.5 * nv.y);
    if ((vd.mode.z & VF_MATCAP_FLIP) != 0) uv.x = 1.0 - uv.x;
    return base * texture(matcaps, vec3(uv, float(vd.mode.y))).rgb;
}

// The overlays' simple look (mesh.frag's): a camera-relative key light and a weak fill.
vec3 shade_simple(vec3 base, vec3 nv) {
    vec3 key = normalize(vec3(-0.35, 0.55, 0.75));
    float shade = 0.42 + 0.58 * max(dot(nv, key), 0.0) + 0.10 * max(dot(nv, -key), 0.0);
    return base * shade;
}

// n: world normal already facing the viewer (two-sided), base: linear color.
vec3 shade_surface(vec3 base, vec3 n, float metallic, float roughness, int draw_flags) {
    vec3 nv = normalize(mat3(vd.view) * n);
    if ((draw_flags & DF_SIMPLE) != 0) return shade_simple(base, nv);
    int light = vd.mode.x;
    if (light == 3) return shade_pbr(base, n, frag_world_pos(), metallic, roughness);
    if (light == 2) return base;
    if (light == 1) return shade_matcap(base, nv);
    return shade_studio(base, nv, metallic, roughness);
}

// Face Orientation overlay (Blender 4.2+: the front faces as shaded, the back faces red).
vec3 face_orientation(vec3 c, bool front) {
    if ((vd.mode.z & VF_FACE_ORIENT) == 0 || front) return c;
    return mix(vec3(1.0, 0.0, 0.0), c, 0.15);
}

// --- Material Preview's height fog (the scene's Volumetric Fog, or the World's homogeneous Volume as one) ---
// kernel_fog.h's medium seen from the eye: the exact optical depth of the exponential profile along the ray, lit
// without shadows by the world's mean radiance and its bright lobes (the sun) through the phase function. Cheap: no
// froxels, a few instructions per pixel.

float view_fog_tau(vec3 o, vec3 d, float t0, float t1) {
    if (t1 <= t0) return 0.0;
    float D = vd.fog_a.x, H = vd.fog_a.y, F = vd.fog_a.z;
    float k = F * d.z, len = t1 - t0;
    float base = D * exp(-F * (o.z + d.z * t0 - H));
    if (abs(k * len) < 1e-4) return base * len;
    return base * (1.0 - exp(-k * len)) / k;
}

float view_fog_phase(float c, float g) { // Henyey-Greenstein
    float d = 1.0 + g * g - 2.0 * g * c;
    return (1.0 - g * g) / (12.566371 * d * sqrt(max(d, 1e-6)));
}

// L: the radiance at distance dist along d from the eye (scene linear, already times the world strength).
vec3 view_fog_apply(vec3 L, vec3 d, float dist) {
    if (vd.fog_b.z < 0.5) return L;
    vec3 o = vd.eye.xyz;
    float t0 = max(vd.fog_a.w, 0.0), t1 = min(dist, vd.fog_b.x);
    float tau = view_fog_tau(o, d, t0, t1);
    if (!(tau > 0.0)) return L;
    float T = exp(-min(tau, 80.0));
    vec3 amb = 0.5 * (hdri_irradiance(vec3(0.0, 0.0, 1.0)) + hdri_irradiance(vec3(0.0, 0.0, -1.0))) * 12.566371;
    vec3 Li = amb * view_fog_phase(0.0, 0.0);
    for (int i = 0; i < vd.mode.w; i++) { // a lobe of energy col * 2 pi / lambda, as a light from its direction
        float lam = max(vd.lobe_dir[i].w, 1e-3);
        Li += vd.lobe_col[i].rgb * (6.2831853 / lam) * view_fog_phase(dot(d, vd.lobe_dir[i].xyz), vd.fog_b.y);
    }
    vec3 S = vd.fog_c.rgb * Li * vd.params.z + vd.fog_d.rgb;
    return L * T + S * (1.0 - T);
}

vec3 view_fog_at(vec3 L, vec3 wpos) {
    vec3 v = wpos - vd.eye.xyz;
    float dist = length(v);
    return dist > 1e-6 ? view_fog_apply(L, v / dist, dist) : L;
}
