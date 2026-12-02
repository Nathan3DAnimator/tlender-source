// Shared by volume_view.vert / .frag: the per-draw block (renderer_volume.c's VolUbo, std140).
layout(set = 0, binding = 0) uniform VolUbo {
    mat4 tex_to_clip;   // texture space [0, 1]^3 -> clip
    mat4 clip_to_tex;   // its inverse
    mat4 tex_to_world;  // the world lengths of the steps
    vec4 viewport;      // the view's rectangle in framebuffer pixels (x, y, w, h)
    vec4 dim;           // texels (x, y, z), .w: 1 when the scene's depth is bound
    vec4 light_dir;     // toward the light, texture space (normalized there), .w: 1 for a light
    vec4 light_color;   // .w: the shadow's density scale
    vec4 ambient;       // .w: steps per texel
    vec4 smoke;         // smoke color (rgb), .w: density multiplier
    vec4 flame;         // brightness, the ramp row (v), max steps, shadow steps
    vec4 mode;          // x: 1 a material's volume (vol: albedo rgb + extinction; vol_emit: emission rgb); y: more lights;
                        // z: the toon look's bands (S31; 0: off)
    vec4 more_dir[3];   // S11: the scene's next lights (toward each, texture space), mode.y of them
    vec4 more_color[3]; // their colors, by their irradiance at the volume against the first light's
} u;
