// What a solved clip does to the scene: camera and objects, orientation, 2D stabilization (track_scene.h).
#include "track_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "i18n.h"
#include "imagelib.h"
#include "scene.h"
#include "video_in.h"

// --- Matrices --------------------------------------------------------------------------------------------------------

static mat4 default_orient(void) {
    mat4 m = mat4_identity();
    // recon (x right, y down, z forward of the first keyframe) -> world (x, -z, y)
    m.m[0] = 1, m.m[1] = 0, m.m[2] = 0;
    m.m[4] = 0, m.m[5] = 0, m.m[6] = -1;
    m.m[8] = 0, m.m[9] = 1, m.m[10] = 0;
    return m;
}

static float orient_scale(const mat4* o) { return sqrtf(o->m[0] * o->m[0] + o->m[1] * o->m[1] + o->m[2] * o->m[2]); }

static vec3 orient_point(const mat4* o, vec3 p) { return mat4_mul_point(*o, p); }

static vec3 orient_dir(const mat4* o, vec3 d) { // rotation only
    float s = orient_scale(o);
    vec3 r = mat4_mul_dir(*o, d);
    return s > 1e-12f ? v3_scale(r, 1.0f / s) : r;
}

static mat4 matrix_of_camera(const mat4* orient, const float* R, vec3 t) {
    // C = -R^T t; camera axes are the rows of R (OpenCV: right, down, forward)
    vec3 C = v3(-(R[0] * t.x + R[3] * t.y + R[6] * t.z), -(R[1] * t.x + R[4] * t.y + R[7] * t.z),
                -(R[2] * t.x + R[5] * t.y + R[8] * t.z));
    vec3 right = orient_dir(orient, v3(R[0], R[1], R[2]));
    vec3 up = v3_scale(orient_dir(orient, v3(R[3], R[4], R[5])), -1);
    vec3 back = v3_scale(orient_dir(orient, v3(R[6], R[7], R[8])), -1);
    vec3 p = orient_point(orient, C);
    mat4 m = mat4_identity();
    m.m[0] = right.x, m.m[1] = right.y, m.m[2] = right.z;
    m.m[4] = up.x, m.m[5] = up.y, m.m[6] = up.z;
    m.m[8] = back.x, m.m[9] = back.y, m.m[10] = back.z;
    m.m[12] = p.x, m.m[13] = p.y, m.m[14] = p.z;
    return m;
}

bool track_camera_world(const MovieClip* c, float clip_frame, mat4* out) {
    const TrackObject* o = &c->objects[0];
    float R[9];
    vec3 t;
    if (!clip_object_camera_at(o, clip_frame, R, &t)) return false;
    *out = matrix_of_camera(&o->orient, R, t);
    return true;
}

bool track_object_world(const MovieClip* c, int object, float clip_frame, mat4* out) {
    if (object <= 0 || object >= TL_TRACK_OBJECTS || !c->objects[object].used) return false;
    const TrackObject* o = &c->objects[object];
    float R[9];
    vec3 t;
    if (!clip_object_camera_at(o, clip_frame, R, &t)) return false;
    mat4 W;
    if (!track_camera_world(c, clip_frame, &W)) { // a static camera: where the default puts the first keyframe
        float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        W = matrix_of_camera(&c->objects[0].orient, I, v3(0, 0, 0));
    }
    // p_world = W D (R_o Y + scale t_o), D = diag(1, -1, -1) (OpenCV camera frame -> Tlender's)
    float s = o->scale > 0 ? o->scale : 1.0f;
    mat4 M = mat4_identity();
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) M.m[k * 4 + r] = (r == 0 ? 1.0f : -1.0f) * R[r * 3 + k];
    M.m[12] = s * t.x, M.m[13] = -s * t.y, M.m[14] = -s * t.z;
    *out = mat4_mul(W, M);
    return true;
}

vec3 track_bundle_world(const MovieClip* c, const MovieTrack* t, float clip_frame) {
    if (t->object == 0) return orient_point(&c->objects[0].orient, t->bundle);
    mat4 M;
    float s = c->objects[t->object].scale > 0 ? c->objects[t->object].scale : 1.0f;
    if (!track_object_world(c, t->object, clip_frame, &M)) return v3_scale(t->bundle, s);
    return mat4_mul_point(M, v3_scale(t->bundle, s));
}

// --- Orientation ----------------------------------------------------------------------------------------------------

void track_orient_reset(MovieClip* c, int object) {
    if (object < 0 || object >= TL_TRACK_OBJECTS) return;
    c->objects[object].orient = object == 0 ? default_orient() : mat4_identity();
    if (object > 0) c->objects[object].scale = 1.0f;
    c->revision++;
}

static int world_bundles(const MovieClip* c, const int* tracks, int n, vec3* out) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (tracks[i] < 0 || tracks[i] >= c->track_count) continue;
        const MovieTrack* t = &c->tracks[tracks[i]];
        if (!(t->flags & TRACK_HAS_BUNDLE) || t->object != 0) continue;
        out[m++] = orient_point(&c->objects[0].orient, t->bundle);
    }
    return m;
}

// The mean camera center in the world (camera object)
static bool mean_camera(const MovieClip* c, vec3* out) {
    const TrackObject* o = &c->objects[0];
    if (!o->cam_count) return false;
    vec3 s = v3(0, 0, 0);
    for (int i = 0; i < o->cam_count; i++) {
        mat4 m = matrix_of_camera(&o->orient, o->cams[i].R, o->cams[i].t);
        s = v3_add(s, v3(m.m[12], m.m[13], m.m[14]));
    }
    *out = v3_scale(s, 1.0f / (float)o->cam_count);
    return true;
}

// Least squares plane: centroid and normal (smallest eigenvector of the covariance; power iteration on the shifted
// matrix).
static bool fit_plane(const vec3* p, int n, vec3* centroid, vec3* normal) {
    if (n < 3) return false;
    double cx = 0, cy = 0, cz = 0;
    for (int i = 0; i < n; i++) cx += p[i].x, cy += p[i].y, cz += p[i].z;
    cx /= n, cy /= n, cz /= n;
    double C[9] = { 0 };
    for (int i = 0; i < n; i++) {
        double d[3] = { p[i].x - cx, p[i].y - cy, p[i].z - cz };
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) C[a * 3 + b] += d[a] * d[b];
    }
    // smallest eigenvector via cross products of rows (robust for 3x3): the eigenvector of the smallest eigenvalue of C
    // is the largest eigenvector of (tr I - C)
    double tr = C[0] + C[4] + C[8];
    double M[9];
    for (int k = 0; k < 9; k++) M[k] = -C[k];
    M[0] += tr, M[4] += tr, M[8] += tr;
    double v[3] = { 0.31, 0.57, 0.76 };
    for (int it = 0; it < 200; it++) {
        double w[3] = { M[0] * v[0] + M[1] * v[1] + M[2] * v[2], M[3] * v[0] + M[4] * v[1] + M[5] * v[2],
                        M[6] * v[0] + M[7] * v[1] + M[8] * v[2] };
        double l = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        if (l < 1e-300) return false;
        v[0] = w[0] / l, v[1] = w[1] / l, v[2] = w[2] / l;
    }
    *centroid = v3((float)cx, (float)cy, (float)cz);
    *normal = v3_norm(v3((float)v[0], (float)v[1], (float)v[2]));
    return true;
}

// Rotation (column-major) taking unit vector a to unit vector b
static mat4 rotation_between(vec3 a, vec3 b) {
    float q[4];
    quat_between(a, b, q);
    return mat4_from_quat(q);
}

// Applies a world transform after the orientation: orient' = T * orient
static void premultiply(MovieClip* c, int object, mat4 T) {
    c->objects[object].orient = mat4_mul(T, c->objects[object].orient);
    c->revision++;
}

bool track_set_floor(MovieClip* c, const int* tracks, int n) {
    vec3* p = malloc(sizeof(vec3) * (size_t)(n + 1));
    if (!p) return false;
    int m = world_bundles(c, tracks, n, p);
    vec3 cen, nrm;
    bool ok = m >= 3 && fit_plane(p, m, &cen, &nrm);
    free(p);
    if (!ok) return false;
    vec3 cam;
    if (mean_camera(c, &cam) && v3_dot(v3_sub(cam, cen), nrm) < 0) nrm = v3_scale(nrm, -1);
    else if (!mean_camera(c, &cam) && nrm.z < 0) nrm = v3_scale(nrm, -1);
    mat4 R = rotation_between(nrm, v3(0, 0, 1));
    mat4 T = mat4_mul(R, mat4_translate(v3_scale(cen, -1)));
    premultiply(c, 0, T);
    return true;
}

bool track_set_origin(MovieClip* c, const int* tracks, int n) {
    vec3* p = malloc(sizeof(vec3) * (size_t)(n + 1));
    if (!p) return false;
    int m = world_bundles(c, tracks, n, p);
    vec3 s = v3(0, 0, 0);
    for (int i = 0; i < m; i++) s = v3_add(s, p[i]);
    free(p);
    if (m == 0) return false;
    premultiply(c, 0, mat4_translate(v3_scale(s, -1.0f / (float)m)));
    return true;
}

bool track_set_axis(MovieClip* c, int track, int axis) {
    vec3 p;
    if (world_bundles(c, &track, 1, &p) != 1) return false;
    vec3 d = v3(p.x, p.y, 0);
    if (v3_len(d) < 1e-6f) return false;
    d = v3_norm(d);
    float ang = atan2f(d.y, d.x);
    float target = axis == 1 ? (float)M_PI * 0.5f : 0.0f;
    premultiply(c, 0, mat4_rot_z(target - ang));
    return true;
}

bool track_set_scale(MovieClip* c, int a, int b, float distance) {
    if (a < 0 || b < 0 || a >= c->track_count || b >= c->track_count || distance <= 0) return false;
    const MovieTrack *ta = &c->tracks[a], *tb = &c->tracks[b];
    if (!(ta->flags & TRACK_HAS_BUNDLE) || !(tb->flags & TRACK_HAS_BUNDLE)) return false;
    float d = v3_len(v3_sub(ta->bundle, tb->bundle));
    if (d < 1e-9f) return false;
    if (ta->object > 0 && ta->object == tb->object) { // a moving object: its own scale
        c->objects[ta->object].scale = distance / d;
        c->revision++;
        return true;
    }
    float cur = orient_scale(&c->objects[0].orient) * d;
    premultiply(c, 0, mat4_scale(v3(distance / cur, distance / cur, distance / cur)));
    return true;
}

static uint32_t xs(uint32_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

// The largest (or, smallest: the largest of tr I - C) eigenvector of a symmetric 3x3 by power iteration from start:
// where two eigenvalues tie, the result stays the start's part in their plane.
static vec3 eigvec_power(const double* C, vec3 start, bool smallest) {
    double M[9];
    double tr = C[0] + C[4] + C[8];
    for (int k = 0; k < 9; k++) M[k] = smallest ? -C[k] : C[k];
    if (smallest) M[0] += tr, M[4] += tr, M[8] += tr;
    double v[3] = { start.x, start.y, start.z };
    for (int it = 0; it < 300; it++) {
        double w[3] = { M[0] * v[0] + M[1] * v[1] + M[2] * v[2], M[3] * v[0] + M[4] * v[1] + M[5] * v[2],
                        M[6] * v[0] + M[7] * v[1] + M[8] * v[2] };
        double l = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        if (l < 1e-300) return v3_norm(start);
        v[0] = w[0] / l, v[1] = w[1] / l, v[2] = w[2] / l;
    }
    return v3_norm(v3((float)v[0], (float)v[1], (float)v[2]));
}

bool track_orient_auto(MovieClip* c, float camera_height) {
    TrackObject* o = &c->objects[0];
    if (!o->cam_count) return false;
    o->orient = default_orient();
    int n = 0;
    vec3* p = malloc(sizeof(vec3) * (size_t)(c->track_count + 1));
    if (!p) return false;
    for (int i = 0; i < c->track_count; i++)
        if (c->tracks[i].object == 0 && (c->tracks[i].flags & TRACK_HAS_BUNDLE))
            p[n++] = orient_point(&o->orient, c->tracks[i].bundle);
    // The up axis (world, default orientation) from what is horizontal in nearly every shot: the cameras' right
    // vectors (whoever holds the camera rarely rolls it) and, when the camera travels and not steeply, its path (a walk,
    // a dolly). The direction most perpendicular to them, started from the first camera's up so that what they leave
    // free (a camera that only tilts) stays as the first camera has it: the shot starts level, looking ahead. (0.10: the
    // cameras' mean up and a plane of the walls taken for the floor left a walk that tilts up to the sky looking down.)
    vec3 up, cam = v3(0, 0, 0), up0;
    {
        mat4 m0 = matrix_of_camera(&o->orient, o->cams[0].R, o->cams[0].t);
        up0 = v3_norm(v3(m0.m[4], m0.m[5], m0.m[6]));
    }
    double H[9] = { 0 }, P[9] = { 0 };
    for (int i = 0; i < o->cam_count; i++) {
        mat4 m = matrix_of_camera(&o->orient, o->cams[i].R, o->cams[i].t);
        cam = v3_add(cam, v3(m.m[12], m.m[13], m.m[14]));
        double r[3] = { m.m[0], m.m[1], m.m[2] };
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) H[a * 3 + b] += r[a] * r[b] / o->cam_count;
    }
    cam = v3_scale(cam, 1.0f / (float)o->cam_count);
    for (int i = 0; i < o->cam_count; i++) {
        mat4 m = matrix_of_camera(&o->orient, o->cams[i].R, o->cams[i].t);
        double d[3] = { m.m[12] - cam.x, m.m[13] - cam.y, m.m[14] - cam.z };
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) P[a * 3 + b] += d[a] * d[b];
    }
    vec3 path = eigvec_power(P, v3(1, 0.3f, 0.2f), false);
    float span = 0;
    {
        float lo = 1e30f, hi = -1e30f;
        for (int i = 0; i < o->cam_count; i++) {
            mat4 m = matrix_of_camera(&o->orient, o->cams[i].R, o->cams[i].t);
            float s = v3_dot(v3(m.m[12], m.m[13], m.m[14]), path);
            lo = fminf(lo, s), hi = fmaxf(hi, s);
        }
        span = hi - lo;
    }
    // the scene's size: median distance of the bundles to their median
    float extent = 0;
    if (n > 0) {
        float* d = malloc(sizeof(float) * (size_t)n);
        vec3 med = v3(0, 0, 0);
        for (int i = 0; i < n; i++) med = v3_add(med, p[i]);
        med = v3_scale(med, 1.0f / (float)n);
        for (int i = 0; d && i < n; i++) d[i] = v3_len(v3_sub(p[i], med));
        if (d) {
            for (int i = 1; i < n; i++) { // insertion sort is fine for a few hundred
                float v = d[i];
                int k = i - 1;
                while (k >= 0 && d[k] > v) d[k + 1] = d[k], k--;
                d[k + 1] = v;
            }
            extent = d[n / 2];
            free(d);
        }
    }
    // the path counts once it is a tenth of the scene's size and less steep than 45 degrees from the first camera's up
    bool path_up = span > 0.1f * extent && fabsf(v3_dot(path, up0)) < 0.7f;
    if (path_up) {
        double d[3] = { path.x, path.y, path.z };
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) H[a * 3 + b] += 2.0 * d[a] * d[b];
    }
    up = eigvec_power(H, up0, true);
    if (v3_dot(up, up0) < 0) up = v3_scale(up, -1);
    // RANSAC planes near the up found above with the cameras over them: the floor is the lowest one held by a tenth of
    // the points (a street between walls has few on its floor) spread both ways (a row of windows at one height, a
    // line, fits any plane through it: 0.10 took one for the floor and the scene came out huge, the camera on it)
    int best = 0;
    float best_h = -1e30f;
    vec3 bn = up, bc = v3(0, 0, 0);
    struct PlaneCand {
        int cnt;
        float h;
        vec3 n, p;
    }* cand = malloc(sizeof *cand * 800);
    int ncand = 0;
    float thr = extent * 0.03f;
    int need = n / 10 > 10 ? n / 10 : 10;
    uint32_t seed = 0x2545F491u;
    for (int it = 0; cand && n >= 6 && it < 800; it++) {
        int a = (int)(xs(&seed) % (uint32_t)n), b = (int)(xs(&seed) % (uint32_t)n), cc = (int)(xs(&seed) % (uint32_t)n);
        if (a == b || b == cc || a == cc) continue;
        vec3 nn = v3_cross(v3_sub(p[b], p[a]), v3_sub(p[cc], p[a]));
        if (v3_len(nn) < 1e-12f) continue;
        nn = v3_norm(nn);
        if (v3_dot(nn, up) < 0) nn = v3_scale(nn, -1);
        if (v3_dot(nn, up) < (path_up ? 0.985f : 0.94f)) continue; // within 10 degrees, 20 when the up is weaker
        float h = v3_dot(v3_sub(cam, p[a]), nn);
        if (h <= 0) continue; // the cameras above it
        int cnt = 0;
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        vec3 ax = v3_norm(v3_cross(nn, fabsf(nn.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0))), ay = v3_cross(nn, ax);
        for (int i = 0; i < n; i++) {
            vec3 d = v3_sub(p[i], p[a]);
            if (fabsf(v3_dot(d, nn)) >= thr) continue;
            double u = v3_dot(d, ax), v = v3_dot(d, ay);
            sx += u, sy += v, sxx += u * u, syy += v * v, sxy += u * v;
            cnt++;
        }
        if (cnt < need) continue;
        double cu = sxx / cnt - (sx / cnt) * (sx / cnt), cv = syy / cnt - (sy / cnt) * (sy / cnt);
        double cuv = sxy / cnt - (sx / cnt) * (sy / cnt);
        double tr = cu + cv, det = cu * cv - cuv * cuv;
        double disc = sqrt(fmax(0.0, tr * tr * 0.25 - det));
        double l1 = tr * 0.5 + disc, l2 = tr * 0.5 - disc;
        if (l1 <= 0 || l2 < 0.02 * l1) continue; // a line, not a floor
        // kept for the pick below: the best supported, and of those within 90% of it the lowest (a table, a row of
        // planters above the floor lose; a few noisy far points under it don't make a floor)
        if (ncand < 800) cand[ncand].cnt = cnt, cand[ncand].h = h, cand[ncand].n = nn, cand[ncand].p = p[a], ncand++;
    }
    int top = 0;
    for (int i = 0; i < ncand; i++) top = cand[i].cnt > top ? cand[i].cnt : top;
    for (int i = 0; i < ncand; i++) {
        if (cand[i].cnt * 10 < top * 9) continue;
        float h = cand[i].h;
        if (h > best_h + thr || (h > best_h - thr && cand[i].cnt > best))
            best = cand[i].cnt, best_h = h, bn = cand[i].n, bc = cand[i].p;
    }
    free(cand);
    bool floor_found = best >= need;
    if (getenv("TLENDER_TRACK_DEBUG"))
        printf("  [track] chão: %d de %d pontos no melhor plano (normal %.2f do cima)\n", best, n, v3_dot(bn, up));
    if (!floor_found) bn = up; // the best plane that wasn't enough must not tilt the scene
    vec3 cen = bc;
    if (floor_found) {
        vec3* in = malloc(sizeof(vec3) * (size_t)best);
        int m = 0;
        for (int i = 0; in && i < n; i++)
            if (fabsf(v3_dot(v3_sub(p[i], bc), bn)) < thr) in[m++] = p[i];
        vec3 nn;
        if (in && fit_plane(in, m, &cen, &nn)) {
            if (v3_dot(nn, bn) < 0) nn = v3_scale(nn, -1);
            // a well held floor (a fifth of the points) gives the up exactly (it was found within 10-20 degrees of it)
            bn = best >= n / 5 ? nn : up;
        }
        free(in);
    } else {
        // no floor: the first camera level, the origin under the mean camera at the bundles' lowest twentieth (a few
        // points under the floor, the noise of the far ones, don't push it down)
        cen = cam;
        if (n > 0) {
            float* hz = malloc(sizeof(float) * (size_t)n);
            float lo = 1e30f;
            for (int i = 0; i < n; i++) {
                float z = v3_dot(p[i], up);
                lo = fminf(lo, z);
                if (hz) hz[i] = z;
            }
            if (hz && n >= 20) {
                for (int i = 1; i < n; i++) { // insertion sort: a few hundred bundles
                    float v = hz[i];
                    int k = i - 1;
                    while (k >= 0 && hz[k] > v) hz[k + 1] = hz[k], k--;
                    hz[k + 1] = v;
                }
                lo = hz[n / 20];
            }
            free(hz);
            cen = v3_sub(cam, v3_scale(up, v3_dot(cam, up) - lo));
        }
    }
    free(p);
    mat4 R = rotation_between(bn, v3(0, 0, 1));
    // X along the first camera's right, on the floor
    mat4 m0 = matrix_of_camera(&o->orient, o->cams[0].R, o->cams[0].t);
    vec3 right = mat4_mul_dir(R, v3(m0.m[0], m0.m[1], m0.m[2]));
    float ang = atan2f(right.y, right.x);
    mat4 Rz = mat4_rot_z(-ang);
    mat4 T = mat4_mul(Rz, mat4_mul(R, mat4_translate(v3_scale(cen, -1))));
    o->orient = mat4_mul(T, o->orient);
    if (camera_height > 0) {
        vec3 cw = mat4_mul_point(T, cam);
        if (cw.z > 1e-6f) {
            float k = camera_height / cw.z;
            o->orient = mat4_mul(mat4_scale(v3(k, k, k)), o->orient);
        }
    }
    c->revision++;
    return floor_found;
}

// --- The scene ------------------------------------------------------------------------------------------------------

void track_setup_defaults(TrackSetupOptions* o) {
    o->set_render = true;
    o->background = true;
    o->keys = true;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; name && name[0] && i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// Replaces an object's location / rotation curves by keys from a matrix function on every solved frame.
static void bake_keys(Scene* s, int obj, const MovieClip* c, int object) {
    Action* a = anim_object_action(s, obj, 0, true);
    if (!a) return;
    for (int ch = CH_LOC_X; ch <= CH_ROT_Z; ch++) {
        int idx = action_curve_index(a, "", ch, NULL);
        if (idx >= 0) action_remove_curve(a, idx);
    }
    const TrackObject* to = &c->objects[object];
    FCurve* fc[6];
    for (int ch = 0; ch < 6; ch++) fc[ch] = action_ensure_curve(a, "", CH_LOC_X + ch, NULL);
    vec3 prev_rot = s->objects[obj].rot;
    bool have_prev = false;
    for (int i = 0; i < to->cam_count; i++) {
        int cf = to->cams[i].frame;
        mat4 m;
        bool ok = object == 0 ? track_camera_world(c, (float)cf, &m) : track_object_world(c, object, (float)cf, &m);
        if (!ok) continue;
        vec3 loc, scale;
        mat4 rot;
        mat4_decompose(m, &loc, &rot, &scale);
        vec3 e = have_prev ? mat4_to_euler_compat(rot, prev_rot) : mat4_to_euler_xyz(rot);
        prev_rot = e;
        have_prev = true;
        float sf = (float)clip_clip_to_scene_frame(c, cf);
        float v[6] = { loc.x, loc.y, loc.z, e.x, e.y, e.z };
        for (int ch = 0; ch < 6; ch++)
            if (fc[ch]) fcurve_insert_ex(fc[ch], sf, v[ch], INTERP_LINEAR, KEYTYPE_GENERATED);
    }
    for (int ch = 0; ch < 6; ch++)
        if (fc[ch]) fcurve_handles_recalc(fc[ch]);
    action_touch(a);
    if (object > 0 && to->cam_count) { // the object's scale (meters per unit of its reconstruction)
        mat4 m;
        if (track_object_world(c, object, (float)to->cams[0].frame, &m)) {
            vec3 loc, scale;
            mat4 rot;
            mat4_decompose(m, &loc, &rot, &scale);
            s->objects[obj].scale = scale;
        }
    }
}

bool track_update_keys(Scene* s, int clip_index) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return false;
    MovieClip* c = &td->clips[clip_index];
    bool any = false;
    for (int o = 0; o < TL_TRACK_OBJECTS; o++) {
        TrackObject* to = &c->objects[o];
        if (!to->used || !to->cam_count) continue;
        int obj = find_object(s, to->scene_object_name);
        if (obj < 0) continue;
        to->scene_object = obj;
        bake_keys(s, obj, c, o);
        any = true;
    }
    return any;
}

int track_setup_scene(Scene* s, int clip_index, const TrackSetupOptions* opt, char* err, size_t err_cap) {
    TrackSetupOptions o;
    if (opt) o = *opt;
    else track_setup_defaults(&o);
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) {
        if (err) snprintf(err, err_cap, "%s", TR("Nenhum clipe."));
        return -1;
    }
    MovieClip* c = &td->clips[clip_index];
    TrackObject* cam_obj = &c->objects[0];
    if (!cam_obj->cam_count) {
        if (err) snprintf(err, err_cap, "%s", TR("Resolva a câmera antes de montar a cena."));
        return -1;
    }
    if (o.set_render) {
        s->render.res_x = c->width;
        s->render.res_y = c->height;
        s->render.res_percent = 100;
        if (c->fps > 0) s->fps = c->fps;
        // the footage's rolling shutter (R5): the render reads each line at the moment the sensor did
        s->render.rolling_readout = c->camera.rolling_s > 0.0f && c->fps > 0 ? c->camera.rolling_s * c->fps : 0.0f;
        s->render.rolling_axis = c->camera.rolling_axis;
        s->frame_start = c->frame_start;
        s->frame_end = c->frame_start + c->frames - 1;
    }
    int ci = find_object(s, cam_obj->scene_object_name);
    if (ci < 0 || s->objects[ci].type != OBJ_CAMERA) {
        ci = scene_add_camera(s, v3(0, 0, 0), v3(0, 0, 0));
        if (ci < 0) {
            if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
            return -1;
        }
        scene_rename_object(s, ci, TR("Câmera do tracking"));
    }
    snprintf(cam_obj->scene_object_name, sizeof cam_obj->scene_object_name, "%s", s->objects[ci].name);
    cam_obj->scene_object = ci;
    Object* cam = &s->objects[ci];
    // The lens: sensor width as the clip's, horizontal fit, the optical center as shift
    cam->cam.sensor_w = c->camera.sensor_mm > 0 ? c->camera.sensor_mm : 36.0f;
    cam->cam.sensor_h = cam->cam.sensor_w * (float)c->height / (float)(c->width > 0 ? c->width : 1);
    cam->cam.sensor_fit = CAM_FIT_HORIZONTAL;
    cam->cam_lens_mm = c->camera.focal_mm > 0 ? c->camera.focal_mm : 35.0f;
    float cx, cy;
    clip_principal(c, &cx, &cy);
    // the shift is in units of the FITTED side (camera_view_params, Blender's viewfac): the width with the horizontal fit
    // used here (the larger side was right only for landscape clips; a portrait clip with the optical center off the
    // middle came out shifted, found by the RealScan import test in portrait)
    float fitdim = (float)(c->width > 0 ? c->width : 1);
    cam->cam.shift_x = (0.5f * (float)c->width - cx) / fitdim;
    cam->cam.shift_y = (cy - 0.5f * (float)c->height) / fitdim;
    s->active = ci;
    if (o.background) {
        RefImage* r = &cam->ref[0];
        refimage_default_camera(r);
        snprintf(r->path, sizeof r->path, "%s", c->path);
        const VideoInfo* in = video_info(c->path, c->source);
        if (in) image_user_for_video(&r->user, in);
        r->user.start = c->frame_start - c->frame_offset;
        r->alpha = 1.0f;
        r->frame_method = REF_FRAME_STRETCH;
        // the footage as the scene camera sees it (without the lens distortion: the CG is a pinhole), also behind the
        // Rendered view where only the shadow catchers are (Blender: Render Undistorted, a transparent film)
        r->flags |= REF_SHOW | REF_USED | REF_UNDISTORT | REF_RENDERED;
        cam->show_ref_images = true; // the camera's Background Images switch (0.10 left it off: no footage shown)
        if (imagelib_find(s, c->path) < 0) imagelib_open_media(s, c->path, 0);
    }
    // Moving objects: an empty each (made when missing)
    for (int k = 1; k < TL_TRACK_OBJECTS; k++) {
        TrackObject* to = &c->objects[k];
        if (!to->used || !to->cam_count) continue;
        int oi = find_object(s, to->scene_object_name);
        if (oi < 0) {
            Object* e = scene_new_object(s, OBJ_EMPTY, to->name, v3(0, 0, 0));
            if (!e) continue;
            oi = (int)(e - s->objects);
        }
        snprintf(to->scene_object_name, sizeof to->scene_object_name, "%s", s->objects[oi].name);
        to->scene_object = oi;
    }
    if (o.keys) track_update_keys(s, clip_index);
    return ci;
}

// --- 2D stabilization ---------------------------------------------------------------------------------------------

typedef struct StabSample {
    float ax, ay; // anchor frame position (pixels)
    float x, y;   // this frame's
} StabSample;

static int stab_samples(const MovieClip* c, int frame, uint32_t flag, StabSample* out, int cap) {
    int n = 0;
    for (int i = 0; i < c->track_count && n < cap; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!(t->flags & flag)) continue;
        const TrackMarker* a = clip_track_marker_at(t, c->stab.anchor_frame);
        const TrackMarker* m = clip_track_marker_at(t, frame);
        if (!a || !m) continue;
        clip_norm_to_px(c, a->pos, &out[n].ax, &out[n].ay);
        clip_norm_to_px(c, m->pos, &out[n].x, &out[n].y);
        n++;
    }
    return n;
}

static void stab_raw(const MovieClip* c, int frame, float* tx, float* ty, float* ang, float* sc) {
    StabSample smp[256];
    *tx = *ty = *ang = 0;
    *sc = 1;
    int n = stab_samples(c, frame, TRACK_STAB_LOC, smp, 256);
    float pivx = 0.5f * (float)c->width, pivy = 0.5f * (float)c->height;
    float fx = pivx, fy = pivy;
    if (n > 0) {
        float mx = 0, my = 0, ax = 0, ay = 0;
        for (int i = 0; i < n; i++) mx += smp[i].x, my += smp[i].y, ax += smp[i].ax, ay += smp[i].ay;
        mx /= n, my /= n, ax /= n, ay /= n;
        *tx = (ax - mx) * c->stab.influence_loc;
        *ty = (ay - my) * c->stab.influence_loc;
        fx = mx, fy = my;
    }
    if (c->stab.use_rotation || c->stab.use_scale) {
        int m = stab_samples(c, frame, TRACK_STAB_ROT, smp, 256);
        double sa = 0, ss = 0;
        int cnt = 0;
        for (int i = 0; i < m; i++) {
            float vx = smp[i].x - fx, vy = smp[i].y - fy;
            float avx = smp[i].ax - (fx + *tx / (c->stab.influence_loc > 0 ? c->stab.influence_loc : 1)),
                  avy = smp[i].ay - (fy + *ty / (c->stab.influence_loc > 0 ? c->stab.influence_loc : 1));
            float l0 = hypotf(avx, avy), l1 = hypotf(vx, vy);
            if (l0 < 1 || l1 < 1) continue;
            float d = atan2f(avy, avx) - atan2f(vy, vx);
            while (d > (float)M_PI) d -= 2.0f * (float)M_PI;
            while (d < -(float)M_PI) d += 2.0f * (float)M_PI;
            sa += d;
            ss += log(l0 / l1);
            cnt++;
        }
        if (cnt) {
            if (c->stab.use_rotation) *ang = (float)(sa / cnt) * c->stab.influence_rot;
            if (c->stab.use_scale) *sc = expf((float)(ss / cnt) * c->stab.influence_scale);
        }
    }
    (void)pivx, (void)pivy;
}

bool clip_stabilization(const MovieClip* c, int frame, float* tx, float* ty, float* angle, float* scale) {
    *tx = *ty = *angle = 0;
    *scale = 1;
    if (!c->stab.enabled || c->width <= 0) return false;
    bool any = false;
    for (int i = 0; i < c->track_count; i++) any |= (c->tracks[i].flags & (TRACK_STAB_LOC | TRACK_STAB_ROT)) != 0;
    if (!any) return false;
    stab_raw(c, frame, tx, ty, angle, scale);
    *tx += c->stab.target_pos[0];
    *ty += c->stab.target_pos[1];
    *angle += c->stab.target_rot;
    *scale *= c->stab.target_scale > 0 ? c->stab.target_scale : 1.0f;
    if (c->stab.autoscale) {
        // the scale that keeps the frame covered: the transformed frame must contain every corner of the output
        float w = (float)c->width, h = (float)c->height;
        float need = 1.0f;
        float ca = cosf(*angle), sa = sinf(*angle);
        float corners[4][2] = { { -w / 2, -h / 2 }, { w / 2, -h / 2 }, { w / 2, h / 2 }, { -w / 2, h / 2 } };
        for (int k = 0; k < 4; k++) {
            // the output corner, back through translation and rotation, must lie inside the scaled frame
            float px = corners[k][0] - *tx, py = corners[k][1] - *ty;
            float qx = ca * px + sa * py, qy = -sa * px + ca * py;
            float sx = fabsf(qx) / (w / 2), sy = fabsf(qy) / (h / 2);
            if (sx > need) need = sx;
            if (sy > need) need = sy;
        }
        float maxs = c->stab.max_scale > 0 ? c->stab.max_scale : 2.0f;
        if (need > maxs) need = maxs;
        *scale *= need;
    }
    return true;
}
