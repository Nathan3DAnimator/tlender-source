#version 460
// Real-time engine: the visibility buffer (rt_engine.c). Vertex pulling: one instance per visible cluster (the GPU
// culling's list), 3 x RT_CLUSTER_TRIS vertices each; a vertex past the cluster's triangles collapses (no area).
#extension GL_GOOGLE_include_directive : require
#include "rt_common.glsl"

layout(std430, set = 0, binding = B_VERTS) readonly buffer Verts { float g_verts[]; };
layout(std430, set = 0, binding = B_CLUSTERS) readonly buffer Clusters { uint g_clusters[]; }; // 8 per cluster
layout(std430, set = 0, binding = B_CULL) readonly buffer Cull { uint g_cull[]; };

layout(location = 0) flat out uint v_tri;

#define CULL_LIST 16 // after the two draw commands and the counters (rt_cull.comp)

void main() {
    uint cluster = g_cull[CULL_LIST + uint(PC.a.x) + uint(gl_InstanceIndex)];
    uint first = g_clusters[cluster * 8u + 6u], count = g_clusters[cluster * 8u + 7u];
    uint local = uint(gl_VertexIndex) / 3u;
    if (local >= count) {
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        v_tri = 0u;
        return;
    }
    uint tri = first + local;
    uint b = tri * 9u + uint(gl_VertexIndex % 3) * 3u;
    vec3 p = vec3(g_verts[b], g_verts[b + 1u], g_verts[b + 2u]);
    gl_Position = F.vp * vec4(p, 1.0);
    v_tri = tri + 1u;
}
