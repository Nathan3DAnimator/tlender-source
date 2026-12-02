// Real-time engine (rt_engine.c): what every pass shares. One descriptor set layout for all the passes (binding numbers
// below, RT_B_* in rt_engine.c), two sets that swap the history images each frame; the frame block is written into the
// command buffer (vkCmdUpdateBuffer), so nothing on the host waits for the GPU.
#ifndef RT_COMMON_GLSL
#define RT_COMMON_GLSL

#define RT_HIZ_MIPS 13
#define RT_BLOOM_MIPS 6

#define B_TLAS 0
#define B_KFLOATS 1
#define B_VERTS 2
#define B_ATTR 3
#define B_TEX 4
#define B_FRAME 5
#define B_CLUSTERS 6
#define B_CULL 7
#define B_RTMAT 8
#define B_RCACHE 9
#define B_STATS 10
#define B_VIS 11
#define B_DEPTH 12
#define B_HIZ 13
#define B_GBN 14
#define B_GBZ 15
#define B_GBN_PREV 16
#define B_GBZ_PREV 17
#define B_ALBD 18
#define B_ALBS 19
#define B_DIRECT 20
#define B_INDD 21
#define B_INDS 22
#define B_RECD 23
#define B_RECS 24
#define B_HDIR 25
#define B_HDIR_PREV 26
#define B_HD 27
#define B_HD_PREV 28
#define B_HS 29
#define B_HS_PREV 30
#define B_MOM 31
#define B_MOM_PREV 32
#define B_TMP0 33
#define B_TMP1 34
#define B_TMP2 35
#define B_TMP3 36
#define B_COLOR 37
#define B_TSR 38
#define B_TSR_PREV 39
#define B_BLOOM 40
#define B_OUT_LDR 41
#define B_OUT_HDR 42
#define B_LUT 43
#define B_TSR_PREV_TEX 44
#define B_BLOOM_TEX 45 // the bloom chain and the TSR image, sampled (hardware bilinear)
#define B_TSR_TEX 46
#define B_VERTS0 47 // the triangles as converted, the base of the moves (rt_xform.comp)
#define B_ATTR0 48
#define B_XFORM 49  // per object: its move since the conversion
#define B_EMIT 50   // emission seen by the camera (and the world behind), apart from the light the denoiser filters
#define B_TMP4 51   // the direct light's wavelet steps
#define B_TMP5 52
#define B_GEOFIRST 53   // first triangle of each geometry of each instance (an instance's custom index: its first entry)
#define B_VPREV 54      // last frame's triangles (motion vectors of moving and deforming objects)
#define B_MOTION 55     // per pixel: UV now - UV last frame (unjittered), view depth last frame, 1 = valid
#define B_CORNERS 56    // object-space corners of deforming objects (MeshVertex: position, normal)
#define B_DYN 57        // per deforming triangle: its index and its three corners
#define B_RANGES 58     // the ranges of triangles and clusters a frame updates (rt_dynamic.c)
#define B_RESV 59       // MegaLights reservoirs: light, sample (unorm16 x 2), W, M
#define B_RESV_PREV 60
#define B_LGRID 61      // the light grid: per cell the count and the lights that light it the most
#define B_VT 62         // virtual textures: header, images, page tables (rt_vt.c)
#define B_VT_PHYS 63    // their pool of pages
#define B_VT_FB 64      // their feedback: tiles missed, pages read (two slots)
#define B_LOD 65        // per cluster: its LOD (rt_lod.c): own sphere and error, its parent's, level
#define B_OVER 66       // the overdraw view: fragments per pixel (rt_vis.frag)
#define B_HITD 67      // DLSS RR guides: the first indirect segment's length, diffuse channel (x)
#define B_HITS 68      // and specular channel (x)
#define B_TMP6 69      // DLSS RR: the direct light's a-trous ping-pong (tmp5 holds RR's specular albedo guide then)
#define B_COUNT 70

// RtFrame.view.x: the view modes (rt_engine.h RT_VIEW_*; rt_filter.comp the lighting ones, rt_debug.comp the rest)
#define RT_VIEW_LIT 0
#define RT_VIEW_LIGHTING_ONLY 1
#define RT_VIEW_DETAIL_LIGHTING 2
#define RT_VIEW_NANITE_CLUSTERS 3
#define RT_VIEW_NANITE_TRIANGLES 4
#define RT_VIEW_NANITE_LEVELS 5
#define RT_VIEW_LUMEN 6
#define RT_VIEW_LIGHT_COMPLEXITY 7
#define RT_VIEW_MEGALIGHTS 8
#define RT_VIEW_VT 9
#define RT_VIEW_OVERDRAW 10
#define RT_VIEW_NORMALS 11
#define RT_VIEW_ALBEDO 12

// RtFrame.frame.y
#define RTF_INDIRECT_FULL 1   // one indirect path per pixel (else one per 2x2 block, rotating)
#define RTF_GI 2              // indirect light (else only the world as ambient)
#define RTF_AUTO_EXPOSURE 4
#define RTF_BLOOM 8
#define RTF_RESET 16          // no history: the first frame, a new size
#define RTF_SHADOWS 32        // ray traced shadows (else lights are unshadowed)
#define RTF_REFLECTIONS 64    // traced reflections of glossy surfaces (else the irradiance stands in)
#define RTF_DENOISE 128
#define RTF_STATIC 256        // the camera did not move: the histories grow long (F12 accumulates)
#define RTF_WARMUP 512        // a final render filling its radiance cache before the frames that count
#define RTF_LIGHTS_CHANGED 1024 // a light changed this frame: the direct light's histories are short
#define RTF_MEGALIGHTS 2048   // direct light by ReSTIR (reservoirs, temporal and spatial reuse, the light grid)
#define RTF_SCREEN_TRACES 4096 // the first diffuse bounce reads last frame's image where its hit was on screen
#define RTF_VT 8192           // some images are virtual
#define RTF_ACCUM 16384       // a final render sampling the lens and the shutter: the TSR averages every frame
#define RTF_ACCUM_RESTART 65536 // RTF_ACCUM's mean starts over (an animation's next frame keeping the other histories)
#define RTF_FILM_TRANSPARENT 32768 // Film > Transparent: the sky is left out of the image (alpha 0 in the HDR output)
#define RTF_CAMERA_ONLY 262144 // only the camera moves: what does not depend on the view keeps its history
#define RTF_RR_GUIDES 1073741824 // DLSS RR takes the frame: the shading writes its guides (true albedos) into the filter's spare images

layout(std140, set = 0, binding = B_FRAME) uniform RtFrame {
    mat4 vp;          // jittered view-projection (reverse Z, infinite far)
    mat4 vp_nj;       // the same without jitter
    mat4 prev_vp_nj;  // last frame's
    vec4 cam_pos;     // xyz, w: orthographic
    vec4 cam_fwd;     // xyz, w: tangent of half the horizontal field (orthographic: half width, m)
    vec4 cam_right;   // xyz, w: half height
    vec4 cam_up;      // xyz, w: near plane
    vec4 prev_pos;    // last frame's camera: xyz, w: orthographic
    vec4 prev_fwd;
    ivec4 res;        // internal width, height (the shading resolution), output width, height
    ivec4 frame;      // frame index, RTF_* flags, history length limit, specular bounces
    vec4 jitter;      // this frame's sub-pixel offset (pixels), last frame's
    vec4 p0;          // cache cell (pixels), exposure (linear), bloom intensity, TSR minimum blend
    vec4 p1;          // max roughness traced as a reflection, exposure adaptation (0..1 per frame), sharpen, ambient
    ivec4 lights;     // active lamps, MegaLights candidates per pixel, spatial neighbors reused, light grid cells per axis
    vec4 grid;        // light grid origin xyz, cell size
    ivec4 vt;         // virtual textures: images, feedback words per slot, this frame's slot offset, frame
    vec4 p2;          // least history weight of moving pixels, disocclusion depth tolerance, screen trace thickness, 0
    ivec4 lights2;    // lamp slots in use (the loops over the lamps stop there), last frame's internal width, height, 0
    vec4 cam_off;     // the camera's shift: x, y (tangent units; orthographic: m), 0, 0
    vec4 fog_a;       // the volumetric fog (R2): density, height, falloff, start (density 0: none)
    vec4 fog_b;       // its distance, its center xyz (the scene camera)
    vec4 fog_c;       // its albedo rgb, anisotropy
    vec4 lod;         // cluster LOD (rt_cull.comp): pixels per unit of error at distance 1, threshold (pixels), 1 = on, 0
    ivec4 view;       // view mode (RT_VIEW_*, rt_debug.comp), first coarse triangle, clusters, end of the coarse triangles
} F;
#define PREV_RES (F.lights2.yz) // last frame's shading resolution: the *_prev images are in its pixels

layout(push_constant) uniform RtPush {
    ivec4 a; // pass-specific (mode, step, mip...)
    vec4 b;
} PC;

// Camera ray of a pixel position (pixels, the center of pixel x at x + 0.5) for the internal resolution, the jitter
// already applied by the caller. Its direction has unit length along cam_fwd (z_view = t).
void rt_camera_ray(vec2 pos, out vec3 o, out vec3 d) {
    float sx = pos.x / float(F.res.x) * 2.0 - 1.0;
    float sy = 1.0 - pos.y / float(F.res.y) * 2.0;
    vec3 r = F.cam_right.xyz * (sx * F.cam_fwd.w + F.cam_off.x), u = F.cam_up.xyz * (sy * F.cam_right.w + F.cam_off.y);
    if (F.cam_pos.w > 0.5) {
        o = F.cam_pos.xyz + r + u;
        d = F.cam_fwd.xyz;
    } else {
        o = F.cam_pos.xyz;
        d = F.cam_fwd.xyz + r + u;
    }
}

// World position of an internal pixel from its view depth (z along cam_fwd), without jitter.
vec3 rt_world_pos(ivec2 px, float z) {
    vec3 o, d;
    rt_camera_ray(vec2(px) + 0.5, o, d);
    return F.cam_pos.w > 0.5 ? o + d * z : o + d * z;
}

// Where world point P was on last frame's internal image (pixels), and its view depth then.
vec3 rt_prev_pixel(vec3 P) {
    vec4 c = F.prev_vp_nj * vec4(P, 1.0);
    vec2 ndc = c.xy / max(c.w, 1e-8);
    vec2 px = (ndc * 0.5 + 0.5) * vec2(F.res.xy);
    float z = dot(P - F.prev_pos.xyz, F.prev_fwd.xyz);
    return vec3(px, z);
}

float rt_luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

vec2 oct_wrap(vec2 v) { return (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }

#endif
