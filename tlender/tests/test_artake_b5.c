// B5: the planes, the depth and the light of an ARCore take on the PC (artake_scene.h), with a synthetic take whose
// truth is known (included by test_artake.c; tlender_tests artake):
//   - a room in ARCore's world (meters, Y up): the floor, three walls and a 0.6 m box on the floor; a camera walking
//     and looking down at 30 degrees; ARCore's poses with 3 mm / 0.1 degree of noise;
//   - the depth maps (160 x 90) ray cast from the true cameras, the noise of ARCore's depth (sigma 2 mm + 6 mm z^2,
//     the RealScan's model) and the millimeter of the u16;
//   - planos.json: the floor in two pieces (4 mm and 0.1 degree off), the walls, the box's top as a table;
//   - luz.bin: an invalid estimate, a valid one with an 8 x 8 HDR cubemap (brighter up) and a later one without;
//   - the clip "solved": the true video cameras through a similarity (twice: the identity, as with the poses as priors,
//     and an arbitrary one, as a solve without them) with 1 mm / 0.03 degree of noise.
// Measured: the alignment, the floor (height and slope of the true floor in the world: < 1 cm and 0.5 degree), the
// meters, the walls' and table's meshes against the true planes, the mesh from the depth against the true surfaces
// (mean, median and 95th percentile, cm), the sun against the true light and the HDRI's up and down.
#include "artake_scene.h"
#include "image_hdr.h"
#include "track_recon.h"
#include "world.h"

#define B5_N 90
#define B5_SW 1920
#define B5_SH 1080
#define B5_DW 160
#define B5_DH 90

typedef struct B5Rng {
    uint32_t s;
} B5Rng;
static double b5_uniform(B5Rng* r) {
    r->s ^= r->s << 13, r->s ^= r->s >> 17, r->s ^= r->s << 5;
    return (r->s + 0.5) / 4294967296.0;
}
static double b5_gauss(B5Rng* r) { return sqrt(-2 * log(b5_uniform(r))) * cos(2 * 3.14159265358979 * b5_uniform(r)); }

static void b5_mul(const double* A, const double* B, double* C) {
    double r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = A[i * 3] * B[j] + A[i * 3 + 1] * B[3 + j] + A[i * 3 + 2] * B[6 + j];
    memcpy(C, r, sizeof r);
}
static void b5_axis_angle(double ax, double ay, double az, double ang, double* R) {
    double l = sqrt(ax * ax + ay * ay + az * az);
    ax /= l, ay /= l, az /= l;
    double c = cos(ang), s = sin(ang), t = 1 - c;
    double M[9] = { t * ax * ax + c,      t * ax * ay - s * az, t * ax * az + s * ay, t * ax * ay + s * az, t * ay * ay + c,
                    t * ay * az - s * ax, t * ax * az - s * ay, t * ay * az + s * ax, t * az * az + c };
    memcpy(R, M, sizeof M);
}

// The true sensor camera of frame i: world -> OpenCV camera (R row-major, C center)
static void b5_camera(int i, double R[9], double C[3]) {
    double u = (double)i / (B5_N - 1);
    C[0] = -0.8 + 1.6 * u, C[1] = 1.45 + 0.03 * sin(i * 0.3), C[2] = 0.6 - 0.4 * u;
    double yaw = 0.35 * sin(2 * 3.14159265358979 * u), pitch = -30 * 3.14159265358979 / 180;
    double Ry[9], Rx[9], Rcw[9];
    b5_axis_angle(0, 1, 0, yaw, Ry);
    b5_axis_angle(1, 0, 0, pitch, Rx);
    b5_mul(Ry, Rx, Rcw); // the GL camera (looks down -Z) -> world
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) R[r * 3 + c] = (r == 0 ? 1 : -1) * Rcw[c * 3 + r]; // F Rcw^T, F = diag(1, -1, -1)
}

static void b5_view(const double R[9], const double C[3], float view[16]) {
    memset(view, 0, sizeof(float) * 16);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) view[c * 4 + r] = (float)R[r * 3 + c];
        view[12 + r] = (float)-(R[r * 3] * C[0] + R[r * 3 + 1] * C[1] + R[r * 3 + 2] * C[2]);
    }
    view[15] = 1;
}

// The room: axis-aligned rectangles (axis, value, the other two axes' bounds in order) and the box
typedef struct B5Rect {
    int axis;
    double v, lo[2], hi[2];
} B5Rect;
static const B5Rect B5_RECTS[] = {
    { 1, 0.0, { -2.5, -3.0 }, { 2.5, 1.5 } },  // the floor y = 0 (x, z)
    { 2, -3.0, { -2.5, 0.0 }, { 2.5, 2.6 } },  // the back wall z = -3 (x, y)
    { 0, -2.5, { 0.0, -3.0 }, { 2.6, 1.5 } },  // the left wall x = -2.5 (y, z)
    { 0, 2.5, { 0.0, -3.0 }, { 2.6, 1.5 } },   // the right wall
};
#define B5_NRECT 4
static const double B5_BOX_LO[3] = { 0.2, 0.0, -2.0 }, B5_BOX_HI[3] = { 0.8, 0.6, -1.4 };

static void b5_other(int axis, int* a, int* b) { *a = axis == 0 ? 1 : 0, *b = axis == 2 ? 1 : 2; }

static double b5_cast(const double o[3], const double d[3]) {
    double best = 1e30;
    for (int k = 0; k < B5_NRECT; k++) {
        const B5Rect* q = &B5_RECTS[k];
        if (fabs(d[q->axis]) < 1e-12) continue;
        double t = (q->v - o[q->axis]) / d[q->axis];
        if (t <= 1e-6 || t >= best) continue;
        int a, b;
        b5_other(q->axis, &a, &b);
        double pa = o[a] + t * d[a], pb = o[b] + t * d[b];
        if (pa >= q->lo[0] && pa <= q->hi[0] && pb >= q->lo[1] && pb <= q->hi[1]) best = t;
    }
    double t0 = -1e30, t1 = 1e30;
    for (int a = 0; a < 3; a++) {
        if (fabs(d[a]) < 1e-12) {
            if (o[a] < B5_BOX_LO[a] || o[a] > B5_BOX_HI[a]) t0 = 1e30;
            continue;
        }
        double ta = (B5_BOX_LO[a] - o[a]) / d[a], tb = (B5_BOX_HI[a] - o[a]) / d[a];
        if (ta > tb) {
            double s = ta;
            ta = tb, tb = s;
        }
        t0 = fmax(t0, ta), t1 = fmin(t1, tb);
    }
    if (t0 <= t1 && t0 > 1e-6 && t0 < best) best = t0;
    return best;
}

// The distance of a point to the nearest true surface
static double b5_surface_dist(const double X[3]) {
    double best = 1e30;
    for (int k = 0; k < B5_NRECT; k++) {
        const B5Rect* q = &B5_RECTS[k];
        int a, b;
        b5_other(q->axis, &a, &b);
        double dp = X[q->axis] - q->v;
        double da = X[a] < q->lo[0] ? q->lo[0] - X[a] : X[a] > q->hi[0] ? X[a] - q->hi[0] : 0;
        double db = X[b] < q->lo[1] ? q->lo[1] - X[b] : X[b] > q->hi[1] ? X[b] - q->hi[1] : 0;
        best = fmin(best, sqrt(dp * dp + da * da + db * db));
    }
    double out2 = 0, in = 1e30;
    bool inside = true;
    for (int a = 0; a < 3; a++) {
        double e = X[a] < B5_BOX_LO[a] ? B5_BOX_LO[a] - X[a] : X[a] > B5_BOX_HI[a] ? X[a] - B5_BOX_HI[a] : 0;
        if (e > 0) inside = false;
        out2 += e * e;
        in = fmin(in, fmin(X[a] - B5_BOX_LO[a], B5_BOX_HI[a] - X[a]));
    }
    return fmin(best, inside ? in : sqrt(out2));
}

// The true light: the cubemap's radiance (brighter up), the main light, the harmonics
static void b5_cube_truth(const double d[3], float out[3]) {
    double l = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    double f = 0.5 + 0.5 * d[1] / l;
    out[0] = (float)f, out[1] = (float)(0.9 * f), out[2] = (float)(0.8 * f);
}
static uint16_t b5_half(float f) { // normal range and zero only
    if (f <= 0) return 0;
    uint32_t b;
    memcpy(&b, &f, sizeof b);
    int e = (int)((b >> 23) & 0xff) - 127 + 15;
    if (e <= 0) return 0;
    if (e >= 31) return 0x7bff;
    return (uint16_t)((e << 10) | ((b >> 13) & 0x3ff));
}

typedef struct B5Sim {
    double s, Q[9], T[3]; // the true ARCore -> reconstruction similarity
} B5Sim;

static void b5_sim_point(const B5Sim* S, const double Xa[3], double Xr[3]) {
    for (int r = 0; r < 3; r++) Xr[r] = S->s * (S->Q[r * 3] * Xa[0] + S->Q[r * 3 + 1] * Xa[1] + S->Q[r * 3 + 2] * Xa[2]) + S->T[r];
}
// The world (the clip's orientation) back to ARCore's true world
static void b5_world_to_arcore(const MovieClip* c, const B5Sim* S, vec3 w, double Xa[3]) {
    mat4 inv;
    mat4_inverse(c->objects[0].orient, &inv);
    vec3 r = mat4_mul_point(inv, w);
    double d[3] = { (r.x - S->T[0]) / S->s, (r.y - S->T[1]) / S->s, (r.z - S->T[2]) / S->s };
    for (int k = 0; k < 3; k++) Xa[k] = S->Q[k] * d[0] + S->Q[3 + k] * d[1] + S->Q[6 + k] * d[2]; // Q^T d
}

static void b5_write_take(const char* dir) {
    tl_make_dirs(dir);
    ArTakeInfo in;
    artake_info_default(&in);
    snprintf(in.name, sizeof in.name, "sala_b5");
    snprintf(in.app, sizeof in.app, "Tlender Mobile");
    in.sensor_w = B5_SW, in.sensor_h = B5_SH, in.rotation = 90;
    artake_rot_size(in.rotation, B5_SW, B5_SH, &in.width, &in.height);
    in.fps = 30, in.frames = B5_N, in.duration = B5_N / 30.0, in.depth = 1, in.depth_maps = B5_N / 2, in.planes = 5;
    artake_write_info(dir, &in);
    B5Rng rng = { 12345u };
    char p[512];
    // quadros.bin: ARCore's poses (3 mm, 0.1 degree of noise)
    snprintf(p, sizeof p, "%s/quadros.bin", dir);
    FILE* f = tl_fopen(p, "wb");
    ArTakeFrame* fr = calloc(B5_N, sizeof *fr);
    for (int i = 0; f && fr && i < B5_N; i++) {
        double R[9], C[3], E[9], Rn[9];
        b5_camera(i, R, C);
        b5_axis_angle(b5_gauss(&rng), b5_gauss(&rng), b5_gauss(&rng), 0.1 * 3.14159265358979 / 180 * b5_gauss(&rng), E);
        b5_mul(E, R, Rn);
        double Cn[3] = { C[0] + 0.003 * b5_gauss(&rng), C[1] + 0.003 * b5_gauss(&rng), C[2] + 0.003 * b5_gauss(&rng) };
        ArTakeFrame* q = &fr[i];
        q->index = (uint32_t)i;
        q->flags = ARTAKE_TRACKING | ARTAKE_EXPOSURE | (i % 2 == 0 ? ARTAKE_DEPTH : 0);
        q->timestamp_ns = 1000000000LL + (int64_t)i * 33333333LL;
        q->pts_us = (int64_t)i * 33333;
        b5_view(Rn, Cn, q->view);
        q->fx = 1450, q->fy = 1450, q->cx = 960, q->cy = 540;
        q->rs_skew_ns = 16000000;
    }
    if (f && fr) fwrite(fr, sizeof *fr, B5_N, f);
    if (f) fclose(f);
    // profundidade.bin: every second frame, ray cast from the true camera; the map's pose is ARCore's (noisy) one
    snprintf(p, sizeof p, "%s/profundidade.bin", dir);
    f = tl_fopen(p, "wb");
    uint16_t* mm = malloc(sizeof(uint16_t) * B5_DW * B5_DH);
    uint8_t* cf = malloc(B5_DW * B5_DH);
    for (int i = 0; f && fr && mm && cf && i < B5_N; i += 2) {
        ArTakeDepth d;
        memset(&d, 0, sizeof d);
        d.t_ns = fr[i].timestamp_ns, d.frame = (uint32_t)i, d.w = B5_DW, d.h = B5_DH;
        d.fx = 1450.0f * B5_DW / B5_SW, d.fy = 1450.0f * B5_DH / B5_SH, d.cx = B5_DW * 0.5f, d.cy = B5_DH * 0.5f;
        memcpy(d.view, fr[i].view, sizeof d.view);
        d.has_conf = 1;
        double R[9], C[3];
        b5_camera(i, R, C);
        for (int y = 0; y < B5_DH; y++)
            for (int x = 0; x < B5_DW; x++) {
                double dc[3] = { (x + 0.5 - d.cx) / d.fx, (y + 0.5 - d.cy) / d.fy, 1 }, dw[3];
                for (int k = 0; k < 3; k++) dw[k] = R[k] * dc[0] + R[3 + k] * dc[1] + R[6 + k] * dc[2]; // R^T
                double z = b5_cast(C, dw); // along dc, z = 1: the parameter is the depth
                size_t k = (size_t)y * B5_DW + x;
                if (z > 8) {
                    mm[k] = 0, cf[k] = 0;
                    continue;
                }
                double sig = 0.002 + 0.006 * z * z;
                double zn = z + sig * b5_gauss(&rng);
                mm[k] = (uint16_t)(zn > 0 ? zn * 1000 + 0.5 : 0);
                cf[k] = (uint8_t)(255 * fmax(0.1, 1 - sig / 0.06));
            }
        fwrite(&d, sizeof d, 1, f);
        fwrite(mm, 2, B5_DW * B5_DH, f);
        fwrite(cf, 1, B5_DW * B5_DH, f);
    }
    free(mm), free(cf);
    if (f) fclose(f);
    free(fr);
    // planos.json: the floor in two pieces (one 4 mm high and tilted 0.1 degree), the walls, the box's top
    snprintf(p, sizeof p, "%s/planos.json", dir);
    f = tl_fopen(p, "wb");
    if (f) {
        double t = 0.1 * 3.14159265358979 / 180, ct = cos(t), st = sin(t);
        fprintf(f, "{\"planos\": [\n");
        // tilted about x: X = (1,0,0), Y = (0,ct,st), Z = (0,-st,ct)
        fprintf(f, "  {\"tipo\": \"chao\", \"pose\": [1,0,0,0, 0,%.9f,%.9f,0, 0,%.9f,%.9f,0, 0,0.004,-0.8,1], \"extensao\": [4, 3.2], "
                   "\"poligono\": [-2,-1.2, -1,-1.6, 1.5,-1.6, 2,0, 1.5,1.5, -1.8,1.5]},\n",
                ct, st, -st, ct);
        fprintf(f, "  {\"tipo\": \"chao\", \"pose\": [1,0,0,0, 0,1,0,0, 0,0,1,0, 1.6,0.002,1.0,1], \"extensao\": [0.8, 0.8], \"poligono\": []},\n");
        fprintf(f, "  {\"tipo\": \"parede\", \"pose\": [1,0,0,0, 0,0,1,0, 0,-1,0,0, 0,1.2,-2.996,1], \"extensao\": [4.5, 2.2], "
                   "\"poligono\": [-2.2,-1.0, 2.2,-1.0, 2.2,1.1, -2.2,1.1]},\n");
        fprintf(f, "  {\"tipo\": \"parede\", \"pose\": [0,0,1,0, 1,0,0,0, 0,1,0,0, -2.497,1.2,-1,1], \"extensao\": [3, 2], \"poligono\": []},\n");
        fprintf(f, "  {\"tipo\": \"mesa\", \"pose\": [1,0,0,0, 0,1,0,0, 0,0,1,0, 0.5,0.601,-1.7,1], \"extensao\": [0.55, 0.55], \"poligono\": []}\n]}\n");
        fclose(f);
    }
    // luz.bin: an invalid estimate, a valid one with an 8 x 8 cubemap, a later valid one without
    snprintf(p, sizeof p, "%s/luz.bin", dir);
    f = tl_fopen(p, "wb");
    if (f) {
        ArTakeLight L;
        memset(&L, 0, sizeof L);
        L.frame = 5;
        fwrite(&L, sizeof L, 1, f);
        double md[3] = { 0.3, 0.8, 0.5 }, ml = sqrt(0.09 + 0.64 + 0.25);
        L.frame = 30, L.valid = 1, L.cube_size = 8;
        for (int k = 0; k < 3; k++) L.main_dir[k] = (float)(md[k] / ml);
        L.main_rgb[0] = 2.0f, L.main_rgb[1] = 1.8f, L.main_rgb[2] = 1.5f;
        L.sh[0] = 1.0f, L.sh[1] = 1.1f, L.sh[2] = 1.2f; // the constant term (RGB)
        L.sh[3 * 1 + 0] = -0.3f;                       // y (ARCore's basis: -0.4886 y): brighter up
        L.pixel_intensity = 0.5f;
        fwrite(&L, sizeof L, 1, f);
        const int n = 8;
        uint16_t* cube = malloc(sizeof(uint16_t) * 4 * 6 * n * n);
        for (int face = 0; cube && face < 6; face++)
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++) {
                    double sc = (x + 0.5) / n * 2 - 1, tc = (y + 0.5) / n * 2 - 1, d[3];
                    switch (face) { // OpenGL's faces (artake_cube_radiance inverted)
                    case 0: d[0] = 1, d[1] = -tc, d[2] = -sc; break;
                    case 1: d[0] = -1, d[1] = -tc, d[2] = sc; break;
                    case 2: d[0] = sc, d[1] = 1, d[2] = tc; break;
                    case 3: d[0] = sc, d[1] = -1, d[2] = -tc; break;
                    case 4: d[0] = sc, d[1] = -tc, d[2] = 1; break;
                    default: d[0] = -sc, d[1] = -tc, d[2] = -1; break;
                    }
                    float rgb[3];
                    b5_cube_truth(d, rgb);
                    uint16_t* o = cube + ((size_t)face * n * n + (size_t)y * n + x) * 4;
                    o[0] = b5_half(rgb[0]), o[1] = b5_half(rgb[1]), o[2] = b5_half(rgb[2]), o[3] = b5_half(1);
                }
        if (cube) fwrite(cube, 8, (size_t)6 * n * n, f);
        free(cube);
        L.frame = 60, L.cube_size = 0, L.main_rgb[0] = 9; // later, without a cubemap: not the one taken
        fwrite(&L, sizeof L, 1, f);
        fclose(f);
    }
}

// A scene with the take's clip "solved" through the similarity S
static MovieClip* b5_scene(Scene* sc, const char* dir, const B5Sim* S, B5Rng* rng) {
    memset(sc, 0, sizeof *sc);
    scene_init_empty(sc);
    sc->tracking = tracking_ensure(sc);
    if (!sc->tracking) return NULL;
    sc->tracking->clips = calloc(1, sizeof(MovieClip));
    if (!sc->tracking->clips) return NULL;
    MovieClip* c = &sc->tracking->clips[0];
    clip_init(c, "sala_b5");
    snprintf(c->path, sizeof c->path, "%s/video.mp4", dir);
    c->width = B5_SH, c->height = B5_SW, c->frames = B5_N, c->fps = 30;
    c->artake = true;
    sc->tracking->clip_count = sc->tracking->clip_cap = 1;
    double M[9];
    artake_rot_cam(90, M);
    for (int i = 0; i < B5_N; i++) {
        double R[9], C[3], Rv[9], E[9], Rn[9];
        b5_camera(i, R, C);
        b5_mul(M, R, Rv); // the video camera
        b5_axis_angle(b5_gauss(rng), b5_gauss(rng), b5_gauss(rng), 0.03 * 3.14159265358979 / 180 * b5_gauss(rng), E);
        b5_mul(E, Rv, Rn);
        double Cn[3] = { C[0] + 0.001 * b5_gauss(rng), C[1] + 0.001 * b5_gauss(rng), C[2] + 0.001 * b5_gauss(rng) };
        // into the reconstruction: R_r = R_a Q^T, C_r = s Q C_a + T
        double Rr[9], Cr[3];
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++)
                Rr[r * 3 + k] = Rn[r * 3] * S->Q[k * 3] + Rn[r * 3 + 1] * S->Q[k * 3 + 1] + Rn[r * 3 + 2] * S->Q[k * 3 + 2];
        b5_sim_point(S, Cn, Cr);
        ReconCamera rc;
        memset(&rc, 0, sizeof rc);
        rc.frame = i + 1;
        for (int k = 0; k < 9; k++) rc.R[k] = (float)Rr[k];
        rc.t = v3((float)-(Rr[0] * Cr[0] + Rr[1] * Cr[1] + Rr[2] * Cr[2]), (float)-(Rr[3] * Cr[0] + Rr[4] * Cr[1] + Rr[5] * Cr[2]),
                  (float)-(Rr[6] * Cr[0] + Rr[7] * Cr[1] + Rr[8] * Cr[2]));
        rc.error = 0.2f;
        clip_object_set_camera(&c->objects[0], &rc);
    }
    c->objects[0].error = 0.2f;
    return c;
}

static int b5_cmpd(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static void atk_b5_case(const char* dir, int k) {
    B5Sim S;
    memset(&S, 0, sizeof S);
    if (k == 0) S.s = 1, S.Q[0] = S.Q[4] = S.Q[8] = 1; // the solve in ARCore's world (the poses as priors)
    else {
        S.s = 0.37;
        b5_axis_angle(1, 2, 0.5, 40 * 3.14159265358979 / 180, S.Q);
        S.T[0] = 0.3, S.T[1] = -1.2, S.T[2] = 2.0;
    }
    printf("  %s\n", k == 0 ? "solve no mundo do ARCore (as poses como priors):" : "solve sem as poses (escala 0,37, girado 40°, deslocado):");
    static Scene sc;
    B5Rng rng = { 777u + (uint32_t)k };
    MovieClip* c = b5_scene(&sc, dir, &S, &rng);
    CHECK(c != NULL, "cena com o clipe");
    if (!c) return;
    // the alignment
    ArTake t;
    bool rd = artake_of_clip(c, &t);
    CHECK(rd && t.light_count == 3 && t.depth_count == B5_N / 2 && t.plane_count == 5, "tomada do clipe (luz %d, mapas %d, planos %d)",
          rd ? t.light_count : -1, rd ? t.depth_count : -1, rd ? t.plane_count : -1);
    ArTakeAlign al;
    bool aok = rd && artake_align(&t, c, &al);
    double qerr = 0;
    if (aok) {
        double tr = 0;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) tr += al.Q[i * 3 + j] * S.Q[i * 3 + j];
        qerr = acos(fmin(1.0, fmax(-1.0, (tr - 1) / 2))) * 180 / 3.14159265358979;
    }
    printf("    alinhamento: %d quadros, escala %.5f (verdade %.5f), rotação %.4f°, resíduo %.2f mm\n", aok ? al.frames : 0,
           aok ? al.s : 0, S.s, qerr, aok ? al.rms / S.s * 1000 : 0);
    CHECK(aok && fabs(al.s / S.s - 1) < 0.002 && qerr < 0.05 && al.scale_known, "alinhamento ARCore -> solve (escala %.5f, %.4f°)",
          aok ? al.s : 0, qerr);
    if (rd) artake_free(&t);
    // the scene: the floor, the planes, the light
    ArSceneReport rep;
    bool did = artake_setup_scene(&sc, 0, ARSCENE_ALL, ATK_DIR, &rep);
    printf("    %s\n", rep.message);
    CHECK(did && rep.oriented && rep.objects == 3 && rep.planes == 5 && rep.light && rep.hdri,
          "cena do ARCore: orientada %d, %d objetos (chão, paredes, mesa), %d planos, luz %d, HDRI %d", rep.oriented, rep.objects,
          rep.planes, rep.light, rep.hdri);
    // the true floor in the world: height and slope
    double zs = 0, zmax = 0;
    int nz = 0;
    for (int i = 0; i <= 10; i++)
        for (int j = 0; j <= 10; j++) {
            double Xa[3] = { -2.0 + 4.0 * i / 10, 0, -2.8 + 4.0 * j / 10 }, Xr[3];
            b5_sim_point(&S, Xa, Xr);
            vec3 w = mat4_mul_point(c->objects[0].orient, v3((float)Xr[0], (float)Xr[1], (float)Xr[2]));
            zs += fabs(w.z), zmax = fmax(zmax, fabs(w.z)), nz++;
        }
    double up_a[3] = { 0, 1, 0 }, up_r[3];
    double o_a[3] = { 0, 0, 0 }, o_r[3];
    b5_sim_point(&S, o_a, o_r);
    b5_sim_point(&S, up_a, up_r);
    vec3 w0 = mat4_mul_point(c->objects[0].orient, v3((float)o_r[0], (float)o_r[1], (float)o_r[2]));
    vec3 w1 = mat4_mul_point(c->objects[0].orient, v3((float)up_r[0], (float)up_r[1], (float)up_r[2]));
    vec3 up = v3_sub(w1, w0);
    double meters = v3_len(up); // 1 m of ARCore in the world
    double slope = acos(fmin(1.0, up.z / (meters > 0 ? meters : 1))) * 180 / 3.14159265358979;
    // the camera's height (the true 1.45 m + the wobble) in the world
    double hmax = 0;
    for (int i = 0; i < B5_N; i += 9) {
        mat4 cm;
        double R[9], C[3];
        b5_camera(i, R, C);
        if (track_camera_world(c, (float)(i + 1), &cm)) hmax = fmax(hmax, fabs(cm.m[14] - C[1]));
    }
    printf("    chão verdadeiro no mundo: altura média %.2f mm, pior %.2f mm, inclinação %.4f°; 1 m = %.5f; altura da câmera, pior %.2f mm\n",
           zs / nz * 1000, zmax * 1000, slope, meters, hmax * 1000);
    CHECK(zmax < 0.01 && slope < 0.5, "chão: erro de plano %.2f mm (pior) e %.4f° (meta < 1 cm e 0,5°)", zmax * 1000, slope);
    CHECK(fabs(meters - 1) < 0.005 && hmax < 0.01, "escala métrica pelo chão (1 m = %.4f) e a altura da câmera (%.2f mm)", meters,
          hmax * 1000);
    // the planes' meshes: the walls and the table against the true planes
    double wsum = 0, wmax = 0;
    int nw = 0, floor_faces = 0, catchers = 0;
    for (int i = 0; i < sc.object_count; i++) {
        const Object* o = &sc.objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        catchers += o->is_shadow_catcher;
        const Mesh* m = &sc.meshes[o->mesh];
        bool floor = strcmp(o->name, TR("Chão do ARCore")) == 0;
        if (floor) floor_faces = (int)m->face_count;
        if (strcmp(o->name, TR("Paredes do ARCore")) != 0 && strcmp(o->name, TR("Mesas do ARCore")) != 0) continue;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            double Xa[3];
            b5_world_to_arcore(c, &S, m->co[v], Xa);
            // the nearest true plane (walls x = +-2.5, z = -3; the table y = 0.6)
            double d = fmin(fmin(fabs(Xa[0] + 2.5), fabs(Xa[0] - 2.5)), fmin(fabs(Xa[2] + 3.0), fabs(Xa[1] - 0.6)));
            wsum += d, wmax = fmax(wmax, d), nw++;
        }
    }
    printf("    planos: chão %d faces, paredes e mesa %d vértices a %.2f mm (pior %.2f mm) dos planos verdadeiros\n", floor_faces, nw,
           nw ? wsum / nw * 1000 : 0, wmax * 1000);
    CHECK(floor_faces == 256 && nw > 0 && wmax < 0.01 && catchers == 3, "chão, paredes e mesa (shadow catchers %d) no lugar (pior %.2f mm)",
          catchers, wmax * 1000);
    // the mesh from the depth
    ReconSettings rs;
    recon_settings_default(&rs);
    Mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh_reset(&mesh);
    ReconReport rr;
    double t0 = tl_time_seconds();
    bool made = track_reconstruct(c, &rs, &mesh, NULL, &rr);
    double secs = tl_time_seconds() - t0;
    CHECK(made && rr.arcore && rr.depth_maps == B5_N / 2, "malha pela profundidade do ARCore (%d mapas, %d faces): %s", rr.depth_maps,
          rr.faces, rr.message);
    if (made) {
        double* e = malloc(sizeof(double) * mesh.vert_count);
        double sum = 0;
        for (uint32_t v = 0; e && v < mesh.vert_count; v++) {
            double Xa[3];
            b5_world_to_arcore(c, &S, mesh.co[v], Xa);
            e[v] = b5_surface_dist(Xa);
            sum += e[v];
        }
        if (e) qsort(e, mesh.vert_count, sizeof(double), b5_cmpd);
        double mean = mesh.vert_count ? sum / mesh.vert_count : 1, med = e ? e[mesh.vert_count / 2] : 1,
               p95 = e ? e[(size_t)(mesh.vert_count * 0.95)] : 1;
        // coverage: the true surfaces the cameras see (the depth maps' own pixels, noise free) within 3 cm of the mesh
        int seen = 0, near = 0;
        for (int i = 0; i < B5_N; i += 10) {
            double R[9], C[3];
            b5_camera(i, R, C);
            for (int y = 2; y < B5_DH; y += 8)
                for (int x = 2; x < B5_DW; x += 8) {
                    double fx = 1450.0 * B5_DW / B5_SW, fy = 1450.0 * B5_DH / B5_SH;
                    double dc[3] = { (x + 0.5 - B5_DW * 0.5) / fx, (y + 0.5 - B5_DH * 0.5) / fy, 1 }, dw[3];
                    for (int q = 0; q < 3; q++) dw[q] = R[q] * dc[0] + R[3 + q] * dc[1] + R[6 + q] * dc[2];
                    double z = b5_cast(C, dw);
                    if (z > 4.0) continue;
                    double X[3] = { C[0] + z * dw[0], C[1] + z * dw[1], C[2] + z * dw[2] }, Xr[3];
                    b5_sim_point(&S, X, Xr);
                    vec3 w = mat4_mul_point(c->objects[0].orient, v3((float)Xr[0], (float)Xr[1], (float)Xr[2]));
                    seen++;
                    for (uint32_t v = 0; v < mesh.vert_count; v++)
                        if (v3_len(v3_sub(mesh.co[v], w)) < 0.03f) {
                            near++;
                            break;
                        }
                }
        }
        double cover = seen ? (double)near / seen : 0;
        printf("    malha × superfícies verdadeiras: %u vértices, erro médio %.2f cm, mediana %.2f cm, 95%% abaixo de %.2f cm; "
               "cobertura %.1f%% (a 3 cm); %.2f s\n",
               mesh.vert_count, mean * 100, med * 100, p95 * 100, cover * 100, secs);
        CHECK(mean < 0.015 && p95 < 0.04 && cover > 0.9, "malha métrica: erro médio %.2f cm (meta < 1,5 cm), 95%% < %.2f cm, cobertura %.1f%%",
              mean * 100, p95 * 100, cover * 100);
        free(e);
    }
    mesh_free(&mesh);
    // the light: the sun towards the true main light, its strength and color; the HDRI up and down
    {
        double md[3] = { 0.3, 0.8, 0.5 }, ml = sqrt(0.98), Xr0[3], Xr1[3];
        double a0[3] = { 0, 0, 0 }, a1[3] = { md[0] / ml, md[1] / ml, md[2] / ml };
        b5_sim_point(&S, a0, Xr0);
        b5_sim_point(&S, a1, Xr1);
        vec3 p0 = mat4_mul_point(c->objects[0].orient, v3((float)Xr0[0], (float)Xr0[1], (float)Xr0[2]));
        vec3 p1 = mat4_mul_point(c->objects[0].orient, v3((float)Xr1[0], (float)Xr1[1], (float)Xr1[2]));
        vec3 truth = v3_norm(v3_sub(p1, p0));
        double ang = acos(fmin(1.0, v3_dot(truth, v3_norm(rep.sun.dir)))) * 180 / 3.14159265358979;
        int sun = -1;
        for (int i = 0; i < sc.object_count; i++)
            if (sc.objects[i].type == OBJ_LIGHT && strcmp(sc.objects[i].name, TR("Sol do ARCore")) == 0) sun = i;
        vec3 sdir = v3(0, 0, 0);
        if (sun >= 0) { // a sun shines along its -Z: towards it is its +Z
            mat4 R = mat4_euler_xyz(sc.objects[sun].rot);
            sdir = v3_norm(mat4_mul_dir(R, v3(0, 0, 1)));
        }
        double ang_obj = acos(fmin(1.0, v3_dot(truth, sdir))) * 180 / 3.14159265358979;
        const Object* so = sun >= 0 ? &sc.objects[sun] : NULL;
        printf("    sol: %.4f° da luz verdadeira (o objeto %.4f°), força %.2f, cor (%.3f, %.3f, %.3f)\n", ang, ang_obj,
               so ? so->light_power_w : 0, so ? so->light_color[0] : 0, so ? so->light_color[1] : 0, so ? so->light_color[2] : 0);
        CHECK(so && ang < 0.1 && ang_obj < 0.5 && fabsf(so->light_power_w - 2.0f) < 1e-4f && fabsf(so->light_color[1] - 0.9f) < 1e-4f &&
                  fabsf(so->light_color[2] - 0.75f) < 1e-4f,
              "sol do ARCore na direção da luz (%.4f°), força 2 e cor (1, 0,9, 0,75): a estimativa com cubemap", ang_obj);
        // the World: an environment texture with the HDRI; its texel towards the true up and down
        int env = -1;
        const NodeTree* nt = sc.world.tree;
        for (int i = 0; nt && i < nt->node_count; i++)
            if (nt->nodes[i].type == NODE_TEX_ENVIRONMENT && strcmp(nt->nodes[i].image, rep.hdri_path) == 0) env = i;
        int W = 0, H = 0;
        char err[128] = "";
        float* img = rep.hdri ? hdr_read_rgba(rep.hdri_path, &W, &H, err, sizeof err) : NULL;
        float upv[3] = { 0, 0, 0 }, dnv[3] = { 1, 1, 1 }, sidev[3] = { 0, 0, 0 };
        if (img && W > 0 && H > 0) {
            vec3 dirs[3] = { v3_norm(up), v3_scale(v3_norm(up), -1), v3(0, 0, 0) };
            // a level direction: ARCore's +X
            double ax[3] = { 1, 0, 0 }, axr[3];
            b5_sim_point(&S, ax, axr);
            dirs[2] = v3_norm(v3_sub(mat4_mul_point(c->objects[0].orient, v3((float)axr[0], (float)axr[1], (float)axr[2])), w0));
            float* outs[3] = { upv, dnv, sidev };
            for (int q = 0; q < 3; q++) {
                vec3 d = dirs[q];
                float u = -atan2f(d.y, d.x) / (2.0f * 3.14159265f) + 0.5f, v = atan2f(d.z, hypotf(d.x, d.y)) / 3.14159265f + 0.5f;
                int ix = (int)(u * W) % W, iy = (int)((1 - v) * H);
                iy = iy < 0 ? 0 : iy >= H ? H - 1 : iy;
                for (int ch = 0; ch < 3; ch++) outs[q][ch] = img[((size_t)iy * W + ix) * 4 + ch];
            }
        }
        free(img);
        printf("    HDRI %dx%d: para cima (%.3f, %.3f, %.3f), para baixo (%.3f, %.3f, %.3f), no horizonte (%.3f, %.3f, %.3f)\n", W, H,
               upv[0], upv[1], upv[2], dnv[0], dnv[1], dnv[2], sidev[0], sidev[1], sidev[2]);
        CHECK(env >= 0 && fabsf(upv[0] - 1) < 0.06f && fabsf(upv[1] - 0.9f) < 0.06f && fabsf(upv[2] - 0.8f) < 0.06f && dnv[0] < 0.06f &&
                  fabsf(sidev[0] - 0.5f) < 0.1f,
              "mundo com o HDRI do cubemap: em cima (1, 0,9, 0,8), embaixo 0, no horizonte 0,5 (%.3f, %.3f, %.3f)", upv[0], dnv[0], sidev[0]);
    }
    scene_clear(&sc);
}

static void atk_b5(void) {
    printf("artake B5: planos, profundidade e luz de uma tomada sintética (sala com chão, paredes e uma caixa)\n");
    char dir[256];
    snprintf(dir, sizeof dir, "%s/sala_b5", ATK_DIR);
    b5_write_take(dir);
    // the readers
    ArTakePlane* pl = NULL;
    int np = artake_read_planes(dir, &pl);
    double n[3], p[3];
    bool fl = np == 5 && artake_floor(pl, np, n, p);
    CHECK(fl && pl[0].kind == ARTAKE_PLANE_FLOOR && pl[0].poly_n == 6 && pl[2].kind == ARTAKE_PLANE_WALL && pl[4].kind == ARTAKE_PLANE_TABLE &&
              p[1] > 0.001 && p[1] < 0.006 && n[1] > 0.99999,
          "planos.json: %d planos, o chão a %.2f mm com a normal (%.5f, %.5f, %.5f)", np, fl ? p[1] * 1000 : 0, n[0], n[1], n[2]);
    artake_planes_free(pl, np);
    ArTakeDepthMap* dm = NULL;
    int nd = artake_read_depths(dir, 10, &dm);
    CHECK(nd == 10 && dm[0].h.w == B5_DW && dm[0].conf && dm[9].h.frame == 82 && dm[0].z[B5_DW * 45 + 80] > 0.5f,
          "profundidade.bin: %d mapas de 45 espalhados (o último do quadro %d), em metros e com a confiança", nd, nd ? (int)dm[nd - 1].h.frame : -1);
    artake_depths_free(dm, nd);
    ArTakeLight L;
    uint16_t* cube = NULL;
    bool lt = artake_read_light(dir, &L, &cube);
    CHECK(lt && L.frame == 30 && L.cube_size == 8 && cube && artake_light_count(dir) == 3,
          "luz.bin: 3 estimativas, a escolhida é a válida com cubemap (quadro %d, cubo %u)", lt ? (int)L.frame : -1, lt ? L.cube_size : 0);
    // ARCore's harmonics: the constant term alone is 0.2821 x it everywhere; -0.3 on the y term (-0.4886 y) brightens up
    if (lt) {
        double dup[3] = { 0, 1, 0 }, ddn[3] = { 0, -1, 0 };
        float a[3], b[3];
        artake_sh_radiance(L.sh, dup, a);
        artake_sh_radiance(L.sh, ddn, b);
        CHECK(fabsf(a[0] - (0.282095f + 0.488603f * 0.3f)) < 1e-4f && fabsf(b[0] - (0.282095f - 0.488603f * 0.3f)) < 1e-4f &&
                  fabsf(a[2] - 0.282095f * 1.2f) < 1e-4f,
              "harmônicos do ARCore: para cima %.4f, para baixo %.4f (base do HelloAR)", a[0], b[0]);
    }
    free(cube);
    for (int k = 0; k < 2; k++) atk_b5_case(dir, k);
}
