#version 460
// Real-time engine: the visibility buffer writes the triangle (+1; 0 is the sky). The overdraw view (RT_VIEW_OVERDRAW,
// rt_debug.comp) counts the fragments that pass the depth test (early: the count of what the raster shades).
#extension GL_GOOGLE_include_directive : require
#include "rt_common.glsl"
layout(early_fragment_tests) in;
layout(location = 0) flat in uint v_tri;
layout(location = 0) out uint o_vis;
layout(set = 0, binding = B_OVER, r32ui) uniform uimage2D g_over;
void main() {
    o_vis = v_tri;
    if (F.view.x == RT_VIEW_OVERDRAW) imageAtomicAdd(g_over, ivec2(gl_FragCoord.xy), 1u);
}
