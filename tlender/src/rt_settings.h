// Settings of the real-time engine (RenderSettings.rt, rt_engine.h): Render > Real-Time in the Properties, the .tlend's
// "realtime" line (v58). Plain data, no Vulkan, so that scene.h can hold it.
#pragma once

typedef struct RtSettings {
    int gi;               // indirect light (radiance cache + one traced bounce); off: the world as ambient
    int shadows;          // ray traced shadows of every light
    int denoise;          // temporal + spatial filtering of the noisy signals
    int indirect_full;    // the viewport traces one indirect path per pixel too (else one per 2x2 block)
    int bloom;
    float bloom_intensity; // mix of the bloom into the image (0..1)
    int auto_exposure;    // eye adaptation toward a middle grey
    float exposure_speed; // fraction of the way per frame (0..1)
    int screen_percentage; // internal resolution of the viewport, 0 = automatic (keeps 60 FPS)
    int final_frames;     // frames accumulated by a final render (F12, Ctrl+F12)
    int spec_bounces;     // glass and mirror bounces followed by a path
    float trace_roughness; // lobes rougher than this use the cache instead of a traced reflection
    float cache_cell;     // radiance cache cell size, in pixels at its distance
    // v69
    int megalights;       // direct light by ReSTIR (MegaLights): 0 off, 1 automatic (from 9 lights), 2 always
    int ml_candidates;    // light candidates per pixel (MegaLights)
    int screen_traces;    // the first indirect bounce reads the last frame where it hits something on screen (Lumen)
    int vt;               // virtual textures: large images stream their visible tiles into a pool
    int vt_pool_mb;       // the pool of the virtual textures on the GPU (MB)
    // v84 (session R2): volumetrics, depth of field and motion blur (rt_vol.c, shaders/rt_vol.comp, rt_dof.comp, rt_mb.comp)
    int volumes;          // volume objects (smoke, fire, VDB, Principled Volume) ray marched with their own shadows
    int vol_steps;        // samples of a ray through a volume object
    int vol_resolution;   // voxels on the longest axis of a volume's medium texture
    int fog_px;           // the fog's froxels: size in pixels (4, 8, 16)
    int fog_slices;       // depth slices of the froxel grid
    float fog_range;      // m: far end of the froxel grid (beyond it the analytic fog)
    int dof;              // the camera's depth of field
    int dof_samples;      // gather samples per pixel in the viewport (a final render samples the lens)
    int motion_blur;      // the scene's motion blur (Render > Motion Blur)
    int mb_samples;       // samples along the motion in the viewport (a final render samples the shutter)
    // v83
    int nanite;           // cluster LOD hierarchy of the big meshes (rt_lod.c): far clusters drawn coarser
    float nanite_error;   // the error a cluster may show, in pixels of the shading resolution
    int final_percent;    // a final render shades at this percentage of its resolution and the TSR rebuilds it (100: full)
    // v87 (0.11)
    float final_time;     // s: a final render (F12, each Ctrl+F12 frame) stops accumulating at this time (0: every frame, the
                          // default since v100: a render is made at the best quality; .tlend v87..v99 at the old 1 s open at 0)
} RtSettings;

static inline void rt_settings_default(RtSettings* s) {
    s->gi = 1;
    s->shadows = 1;
    s->denoise = 1;
    s->indirect_full = 0;
    s->bloom = 1;
    s->bloom_intensity = 0.04f;
    s->auto_exposure = 0;
    s->exposure_speed = 0.05f;
    s->screen_percentage = 0;
    s->final_frames = 64;
    s->spec_bounces = 4;
    s->trace_roughness = 0.4f;
    s->cache_cell = 16.0f;
    s->megalights = 1;
    s->ml_candidates = 8;
    s->screen_traces = 1;
    s->vt = 1;
    s->vt_pool_mb = 256;
    s->volumes = 1;
    s->vol_steps = 48;
    s->vol_resolution = 128;
    s->fog_px = 8;
    s->fog_slices = 64;
    s->fog_range = 100.0f;
    s->dof = 1;
    s->dof_samples = 24;
    s->motion_blur = 1;
    s->mb_samples = 12;
    s->nanite = 1;
    s->nanite_error = 1.0f;
    s->final_percent = 100;
    s->final_time = 0.0f;
}
