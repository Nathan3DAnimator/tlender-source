// The GPU colliders' buffer (src/sdf_gpu.h) sampled in a shader: define SDF_F(i) as the float i of the buffer before
// including this. The same math as sdf_buffer_sample (sdf_gpu.c).
#ifndef SDF_SAMPLE_GLSL
#define SDF_SAMPLE_GLSL

#define SDF_HDR 16
#define SDF_COL_STRIDE 48
#define SDF_MAX_COLLIDERS 8

int sdf_count() { return min(floatBitsToInt(SDF_F(0)), SDF_MAX_COLLIDERS); }

#define SDF_KIND_COLLIDER 0
#define SDF_KIND_TARGET 1

// The smallest distance over the grids of a kind whose grid holds p (world), the surface's velocity there, the unit
// gradient (pointing out) and the collider's friction; false outside every grid (dist is then large).
bool sdf_sample_kind(int kind, vec3 p, out float dist, out vec3 vel, out vec3 nrm, out float friction) {
    dist = 1e30;
    vel = vec3(0.0);
    nrm = vec3(0.0, 0.0, 1.0);
    friction = 0.0;
    bool found = false;
    int n = sdf_count();
    for (int c = 0; c < n; c++) {
        int h = SDF_HDR + c * SDF_COL_STRIDE;
        if (floatBitsToInt(SDF_F(h + 12)) != kind) continue;
        ivec3 dim = ivec3(floatBitsToInt(SDF_F(h + 4)), floatBitsToInt(SDF_F(h + 5)), floatBitsToInt(SDF_F(h + 6)));
        int off = floatBitsToInt(SDF_F(h + 7));
        vec3 g = (p - vec3(SDF_F(h), SDF_F(h + 1), SDF_F(h + 2))) / SDF_F(h + 3);
        if (any(lessThan(g, vec3(0.0))) || any(greaterThan(g, vec3(dim - 1)))) continue;
        ivec3 i = min(ivec3(g), dim - 2);
        if (any(lessThan(i, ivec3(0)))) continue;
        vec3 f = g - vec3(i);
        vec4 q[8];
        for (int k = 0; k < 8; k++) {
            int at = off + 4 * ((i.x + (k & 1)) + dim.x * ((i.y + ((k >> 1) & 1)) + dim.y * (i.z + (k >> 2))));
            q[k] = vec4(SDF_F(at), SDF_F(at + 1), SDF_F(at + 2), SDF_F(at + 3));
        }
        float d = 0.0;
        vec3 v = vec3(0.0), gr = vec3(0.0);
        for (int k = 0; k < 8; k++) {
            vec3 w3 = vec3((k & 1) != 0 ? f.x : 1.0 - f.x, (k & 2) != 0 ? f.y : 1.0 - f.y, (k & 4) != 0 ? f.z : 1.0 - f.z);
            vec3 s3 = vec3((k & 1) != 0 ? 1.0 : -1.0, (k & 2) != 0 ? 1.0 : -1.0, (k & 4) != 0 ? 1.0 : -1.0);
            d += w3.x * w3.y * w3.z * q[k].w;
            v += w3.x * w3.y * w3.z * q[k].xyz;
            gr += s3 * vec3(w3.y * w3.z, w3.x * w3.z, w3.x * w3.y) * q[k].w;
        }
        if (d >= dist) continue;
        dist = d;
        vel = v;
        float len = length(gr);
        nrm = len > 1e-12 ? gr / len : vec3(0.0, 0.0, 1.0);
        friction = SDF_F(h + 9);
        found = true;
    }
    return found;
}

// The colliders.
bool sdf_sample(vec3 p, out float dist, out vec3 vel, out vec3 nrm, out float friction) {
    return sdf_sample_kind(SDF_KIND_COLLIDER, p, dist, vel, nrm, friction);
}

// Only the colliders' distance (cheaper: no velocity, no gradient).
float sdf_distance(vec3 p) {
    float dist = 1e30;
    int n = sdf_count();
    for (int c = 0; c < n; c++) {
        int h = SDF_HDR + c * SDF_COL_STRIDE;
        if (floatBitsToInt(SDF_F(h + 12)) != SDF_KIND_COLLIDER) continue;
        ivec3 dim = ivec3(floatBitsToInt(SDF_F(h + 4)), floatBitsToInt(SDF_F(h + 5)), floatBitsToInt(SDF_F(h + 6)));
        int off = floatBitsToInt(SDF_F(h + 7));
        vec3 g = (p - vec3(SDF_F(h), SDF_F(h + 1), SDF_F(h + 2))) / SDF_F(h + 3);
        if (any(lessThan(g, vec3(0.0))) || any(greaterThan(g, vec3(dim - 1)))) continue;
        ivec3 i = min(ivec3(g), dim - 2);
        if (any(lessThan(i, ivec3(0)))) continue;
        vec3 f = g - vec3(i);
        float d = 0.0;
        for (int k = 0; k < 8; k++) {
            int at = off + 4 * ((i.x + (k & 1)) + dim.x * ((i.y + ((k >> 1) & 1)) + dim.y * (i.z + (k >> 2))));
            d += ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k & 2) != 0 ? f.y : 1.0 - f.y) * ((k & 4) != 0 ? f.z : 1.0 - f.z) * SDF_F(at + 3);
        }
        dist = min(dist, d);
    }
    return dist;
}
#endif
