// Volumetrics (session R2): the fog and the light volumes of kernel_fog.h (their math, the path tracers against
// analytic integrals on the CPU and the GPU), the Real-Time engine's volumes, fog froxels, depth of field and motion blur
// against the path tracer, the settings and the .tlend v84. Included by test_core.c after test_camera.c (shares CHECK,
// g_gpu, the shading and Real-Time helpers). Modes: `volumetrics`, `bench-volumetrics [w] [h]`, `volumetrics-scene <file>`.

#include "volumetrics.h"
#include "render_fog.h"
#include "kernel/kernel_fog.h"

static double vt_hg(double c, double g) {
    double d = 1.0 + g * g - 2.0 * g * c;
    return (1.0 - g * g) / (4.0 * 3.14159265358979 * d * sqrt(d));
}

static RenderCamera vt_cam(vec3 pos, vec3 fwd, vec3 up, float half_w, int w, int h) {
    RenderCamera c;
    memset(&c, 0, sizeof c);
    c.pos = pos;
    c.fwd = v3_norm(fwd);
    c.right = v3_norm(v3_cross(c.fwd, up));
    c.up = v3_cross(c.right, c.fwd);
    c.half_w = half_w;
    c.half_h = half_w * (float)h / (float)w;
    c.width = w;
    c.height = h;
    return c;
}

static vec3 vt_pixel_dir(const RenderCamera* c, int x, int y) {
    float sx = ((float)x + 0.5f) / (float)c->width * 2.0f - 1.0f, sy = 1.0f - ((float)y + 0.5f) / (float)c->height * 2.0f;
    return v3_norm(v3_add(c->fwd, v3_add(v3_scale(c->right, sx * c->half_w), v3_scale(c->up, sy * c->half_h))));
}

// --- The medium's math ---------------------------------------------------------------------------------------------------

static void test_vol_fog_math(void) {
    printf("volumetria: névoa (profundidade óptica, amostragem livre, ratio tracking, região) e volumes de luz\n");
    KFog f = fog_empty();
    f.density = 0.3f;
    f.height = 1.0f;
    f.falloff = 0.4f;
    f.dist = 50.0f;
    f.center = v3(0, 0, 0);
    vec3 o = v3(0.0f, 0.0f, 0.5f), d = v3_norm(v3(0.6f, 0.3f, 0.4f));
    // optical depth against a fine numerical integral
    double num = 0.0;
    int N = 200000;
    float L = 20.0f;
    for (int i = 0; i < N; i++) {
        float t = ((float)i + 0.5f) / (float)N * L;
        num += fog_sigma(f, v3_madd(o, d, t)) * (L / N);
    }
    float tau = fog_tau(f, o, d, L);
    CHECK(fabs(tau - num) < 1e-4 * fmax(num, 1.0), "névoa: profundidade óptica analítica = integral (%.6f x %.6f)", tau, num);
    // free flights: the share that collides before L is 1 - T(L) (exponential majorant, no noise)
    int hits = 0, M = 200000;
    for (int i = 0; i < M; i++) {
        float u = ((float)i + 0.5f) / (float)M;
        if (fog_sample(f, o, d, L, u, hash_u32((kuint)i)) < L) hits++;
    }
    double share = (double)hits / M, expect = 1.0 - exp(-num);
    CHECK(fabs(share - expect) < 0.003, "névoa: colisões antes de L = 1 - T (%.4f x %.4f)", share, expect);
    // downward rays (the extinction grows along them) and the region's shell
    vec3 dd = v3_norm(v3(0.2f, 0.1f, -0.5f));
    hits = 0;
    for (int i = 0; i < M; i++)
        if (fog_sample(f, v3(0, 0, 4), dd, 6.0f, ((float)i + 0.5f) / (float)M, hash_u32((kuint)i * 7u)) < 6.0f) hits++;
    expect = 1.0 - exp(-fog_tau(f, v3(0, 0, 4), dd, 6.0f));
    CHECK(fabs((double)hits / M - expect) < 0.003, "névoa: raios para baixo (%.4f x %.4f)", (double)hits / M, expect);
    KFog sh = f;
    sh.falloff = 0.0f;
    sh.start = 2.0f;
    sh.dist = 5.0f;
    float tau_shell = fog_tau(sh, v3(0, 0, 0), v3(1, 0, 0), 100.0f);
    CHECK(fabsf(tau_shell - sh.density * 3.0f) < 1e-5f, "névoa: casca entre o início e a distância (%.5f)", tau_shell);
    float tau_cross = fog_tau(sh, v3(-10, 0, 0), v3(1, 0, 0), 100.0f); // through the hole: two pieces of 3 m
    CHECK(fabsf(tau_cross - sh.density * 6.0f) < 1e-4f, "névoa: atravessa o buraco em duas partes (%.5f)", tau_cross);
    // noise: delta tracking and ratio tracking are unbiased against the noisy density's integral
    KFog fn = f;
    fn.noise = 0.8f;
    fn.noise_scale = 0.7f;
    num = 0.0;
    for (int i = 0; i < N; i++) {
        float t = ((float)i + 0.5f) / (float)N * L;
        num += fog_sigma(fn, v3_madd(o, d, t)) * (L / N);
    }
    double tr = 0.0;
    hits = 0;
    for (int i = 0; i < M; i++) {
        tr += fog_transmittance(fn, o, d, L, hash_u32((kuint)i * 3u + 1u));
        if (fog_sample(fn, o, d, L, ((float)i + 0.5f) / (float)M, hash_u32((kuint)i * 5u + 2u)) < L) hits++;
    }
    tr /= M;
    CHECK(fabs(tr - exp(-num)) < 0.004, "névoa com ruído: ratio tracking = exp(-integral) (%.4f x %.4f)", tr, exp(-num));
    CHECK(fabs((double)hits / M - (1.0 - exp(-num))) < 0.004, "névoa com ruído: delta tracking (%.4f x %.4f)", (double)hits / M,
          1.0 - exp(-num));
    // equiangular sampling: its pdf integrates to 1 over the interval
    vec3 c = v3(1.0f, 2.0f, 0.3f);
    double ip = 0.0;
    for (int i = 0; i < 20000; i++) {
        float t = ((float)i + 0.5f) / 20000.0f * 9.0f + 1.0f;
        float u = 0.0f;
        // invert: find u with sample(u).t = t by the pdf at t
        float delta = v3_dot(v3_sub(c, o), d);
        float D = v3_len(v3_sub(v3_sub(c, o), v3_scale(d, delta)));
        float ta = atanf((1.0f - delta) / D), tb = atanf((10.0f - delta) / D);
        ip += D / ((tb - ta) * (D * D + (t - delta) * (t - delta))) * (9.0 / 20000.0);
        (void)u;
    }
    float2 es = equiangular_sample(o, d, c, 1.0f, 10.0f, 0.37f);
    CHECK(fabs(ip - 1.0) < 1e-3 && es.x >= 1.0f && es.x <= 10.0f && es.y > 0.0f, "volume de luz: pdf equiangular integra 1 (%.5f)", ip);
    // light volume shapes
    KLight l;
    memset(&l, 0, sizeof l);
    l.type = KLIGHT_SPOT;
    l.P = v3(0, 0, 0);
    l.dir = v3(0, 0, -1);
    l.cos_half = cosf(0.3f);
    KLightVol v = lvol_default();
    v.density = 1.0f;
    v.range = 10.0f;
    float2 iv = lvol_interval(l, v, v3(-5, 0, -4), v3(1, 0, 0), 100.0f);
    float half = 4.0f * tanf(0.3f);
    CHECK(fabsf(iv.x - (5.0f - half)) < 1e-3f && fabsf(iv.y - (5.0f + half)) < 1e-3f, "volume de luz: corda do cone (%.3f..%.3f)", iv.x, iv.y);
    CHECK(lvol_inside(l, v, v3(0, 0, -3)) && !lvol_inside(l, v, v3(3, 0, -3)) && !lvol_inside(l, v, v3(0, 0, 3)),
          "volume de luz: dentro do cone");
}

// --- The path tracers ----------------------------------------------------------------------------------------------------

// An empty scene seen through a camera: black World, the fog's settings off
static void vt_empty(Scene* s, int w, int h) {
    empty_scene(s);
    s->render.res_x = w;
    s->render.res_y = h;
    s->render.res_percent = 100;
    s->render.denoise = 0;
    s->render.view_transform = VIEW_STANDARD;
}

static void test_vol_pt_absorption(void) {
    printf("volumetria: path tracer, névoa que só absorve contra a transmitância analítica\n");
    static Scene s;
    vt_empty(&s, 32, 24);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    FogSettings* f = &s.render.fog;
    f->enabled = true;
    f->density = 0.1f;
    f->falloff = 0.0f;
    f->color[0] = f->color[1] = f->color[2] = 0.0f; // absorbs only
    f->distance = 5.0f;
    f->start = 1.0f;
    RenderCamera cam = vt_cam(v3(0, 0, 1), v3(0, 1, 0), v3(0, 0, 1), 0.5f, 32, 24);
    float expected = expf(-0.1f * 4.0f); // every ray crosses 4 m of the shell
    check_both(&s, &cam, 64, expected, 0.01f, "névoa: céu atrás da casca de 4 m");
    // with a height profile: the horizontal center ray at the base height + 1 m
    f->start = 0.0f;
    f->falloff = 0.5f;
    f->height = 0.0f;
    float* a = cpu_image(&s, &cam, 256);
    if (a) {
        KFog kf = fog_empty();
        kf.density = 0.1f;
        kf.falloff = 0.5f;
        kf.dist = 5.0f;
        kf.center = cam.pos;
        double err = 0.0, sum = 0.0;
        int cnt = 0;
        for (int y = 0; y < 24; y += 3)
            for (int x = 0; x < 32; x += 3) {
                double e = exp(-fog_tau(kf, cam.pos, vt_pixel_dir(&cam, x, y), 1e7f));
                double d = fabs(a[((size_t)y * 32 + x) * 3] - e);
                err = fmax(err, d);
                sum += d;
                cnt++;
            }
        CHECK(sum / cnt < 0.02 && err < 0.1, "névoa: perfil de altura por pixel (média %.4f, pior %.4f; 256 amostras)", sum / cnt, err);
        free(a);
    }
    scene_clear(&s);
}

// The light a point light scatters along a ray in a homogeneous fog (region: radius R around the ray's origin)
static double vt_single_scatter(vec3 o, vec3 d, vec3 lp, double I, double sigma, double albedo, double g, double R) {
    double delta = v3_dot(v3_sub(lp, o), d);
    double D = v3_len(v3_sub(v3_sub(lp, o), v3_scale(d, (float)delta)));
    if (D < 1e-6) D = 1e-6;
    double ta = atan((0.0 - delta) / D), tb = atan((R - delta) / D), sum = 0.0;
    int N = 20000;
    for (int i = 0; i < N; i++) {
        double th = ta + (tb - ta) * (i + 0.5) / N;
        double t = delta + D * tan(th);
        double dt = D / (cos(th) * cos(th)) * (tb - ta) / N;
        vec3 p = v3_madd(o, d, (float)t);
        vec3 to = v3_sub(lp, p);
        double r = v3_len(to);
        double c = v3_dot(d, v3_scale(to, (float)(1.0 / r)));
        sum += sigma * albedo * vt_hg(c, g) * I / (r * r) * exp(-sigma * (t + r)) * dt;
    }
    return sum;
}

static void test_vol_pt_single_scatter(void) {
    printf("volumetria: path tracer, espalhamento simples de uma luz pontual na névoa contra a integral\n");
    static Scene s;
    int w = 48, h = 32;
    vt_empty(&s, w, h);
    FogSettings* f = &s.render.fog;
    f->enabled = true;
    f->density = 0.06f;
    f->falloff = 0.0f;
    f->color[0] = f->color[1] = f->color[2] = 1.0f;
    f->anisotropy = 0.3f;
    f->distance = 30.0f;
    vec3 lp = v3(0.8f, 6.0f, 1.4f);
    int li = scene_add_light(&s, lp);
    s.objects[li].light_power_w = 1000.0f;
    s.objects[li].light_radius = 0.0f;
    RenderCamera cam = vt_cam(v3(0, 0, 1), v3(0, 1, 0), v3(0, 0, 1), 0.6f, w, h);
    double I = 1000.0 / (4.0 * 3.14159265358979);
    float* ref = malloc(sizeof(float) * 3 * (size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double L = vt_single_scatter(cam.pos, vt_pixel_dir(&cam, x, y), lp, I, 0.06, 1.0, 0.3, 30.0);
            for (int k = 0; k < 3; k++) ref[((size_t)y * w + x) * 3 + k] = (float)L;
        }
    float* a = cpu_image(&s, &cam, 512);
    float* b = gpu_image(&s, &cam, 512, NULL);
    if (a) {
        double rel = fabs(rt_mean(a, (size_t)w * h) - rt_mean(ref, (size_t)w * h)) / rt_mean(ref, (size_t)w * h);
        double be = rt_block_error(a, ref, w, h, 8, 0.01);
        printf("  CPU: média %.2f%%, blocos %.2f%%\n", rel * 100.0, be * 100.0);
        CHECK(rel < 0.02 && be < 0.05, "névoa: luz pontual na CPU (média %.2f%%, blocos %.2f%%)", rel * 100.0, be * 100.0);
    }
    if (b) {
        double rel = fabs(rt_mean(b, (size_t)w * h) - rt_mean(ref, (size_t)w * h)) / rt_mean(ref, (size_t)w * h);
        double be = rt_block_error(b, ref, w, h, 8, 0.01);
        printf("  GPU: média %.2f%%, blocos %.2f%%\n", rel * 100.0, be * 100.0);
        CHECK(rel < 0.02 && be < 0.05, "névoa: luz pontual na GPU (média %.2f%%, blocos %.2f%%)", rel * 100.0, be * 100.0);
    }
    // the lamp's scatter multiplier scales the fog's light (Unreal's volumetric scattering intensity)
    s.objects[li].lx.vol.scatter = 0.5f;
    float* c = cpu_image(&s, &cam, 256);
    if (a && c) {
        double ratio = rt_mean(c, (size_t)w * h) / rt_mean(a, (size_t)w * h);
        CHECK(fabs(ratio - 0.5) < 0.03, "névoa: a lâmpada com metade do espalhamento (%.3f)", ratio);
    }
    free(ref);
    free(a);
    free(b);
    free(c);
    scene_clear(&s);
}

// The light a point light's own volume scatters along a ray (no fog: nothing absorbs it)
static double vt_light_volume(vec3 o, vec3 d, vec3 lp, double I, double sigma, double range, double soft, double g) {
    double b = v3_dot(v3_sub(o, lp), d), c = v3_dot(v3_sub(o, lp), v3_sub(o, lp)) - range * range, disc = b * b - c;
    if (disc <= 0.0) return 0.0;
    double t0 = fmax(-b - sqrt(disc), 0.0), t1 = -b + sqrt(disc), sum = 0.0;
    int N = 40000;
    for (int i = 0; i < N; i++) {
        double t = t0 + (t1 - t0) * (i + 0.5) / N;
        vec3 p = v3_madd(o, d, (float)t);
        vec3 to = v3_sub(lp, p);
        double r = v3_len(to);
        double x = r / range, e0 = 1.0 - soft, e = x <= e0 ? 0.0 : x >= 1.0 ? 1.0 : (x - e0) / soft;
        double edge = 1.0 - e * e * (3.0 - 2.0 * e);
        sum += sigma * edge * vt_hg(v3_dot(d, v3_scale(to, (float)(1.0 / r))), g) * I / (r * r) * (t1 - t0) / N;
    }
    return sum;
}

static void test_vol_pt_light_volume(void) {
    printf("volumetria: path tracer, volume próprio de uma luz (Cinema 4D) contra a integral\n");
    static Scene s;
    int w = 48, h = 32;
    vt_empty(&s, w, h);
    vec3 lp = v3(0.4f, 5.0f, 1.0f);
    int li = scene_add_light(&s, lp);
    s.objects[li].light_power_w = 500.0f;
    s.objects[li].light_radius = 0.0f;
    LightVolumetric* v = &s.objects[li].lx.vol;
    v->enabled = true;
    v->density = 0.2f;
    v->range = 3.0f;
    v->soft = 0.4f;
    v->anisotropy = 0.2f;
    RenderCamera cam = vt_cam(v3(0, 0, 1), v3(0, 1, 0), v3(0, 0, 1), 0.7f, w, h);
    double I = 500.0 / (4.0 * 3.14159265358979);
    float* ref = malloc(sizeof(float) * 3 * (size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double L = vt_light_volume(cam.pos, vt_pixel_dir(&cam, x, y), lp, I, 0.2, 3.0, 0.4, 0.2);
            for (int k = 0; k < 3; k++) ref[((size_t)y * w + x) * 3 + k] = (float)L;
        }
    for (int dev = 0; dev < 2; dev++) {
        float* a = dev == 0 ? cpu_image(&s, &cam, 256) : gpu_image(&s, &cam, 256, NULL);
        if (!a) continue;
        double rel = fabs(rt_mean(a, (size_t)w * h) - rt_mean(ref, (size_t)w * h)) / rt_mean(ref, (size_t)w * h);
        double be = rt_block_error(a, ref, w, h, 8, 0.05);
        printf("  %s: média %.2f%%, blocos %.2f%%\n", dev ? "GPU" : "CPU", rel * 100.0, be * 100.0);
        CHECK(rel < 0.02 && be < 0.06, "volume de luz: %s (média %.2f%%, blocos %.2f%%)", dev ? "GPU" : "CPU", rel * 100.0, be * 100.0);
        free(a);
    }
    // shadows: a plane between the light and the ray cuts the beam; without volumetric shadows it doesn't
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0.4f, 5.0f, 0.3f));
    s.objects[pl].scale = v3(0.4f, 0.4f, 1);
    float* sh = cpu_image(&s, &cam, 128);
    v->shadows = false;
    float* ns = cpu_image(&s, &cam, 128);
    if (sh && ns) CHECK(rt_mean(sh, (size_t)w * h) < 0.97 * rt_mean(ns, (size_t)w * h), "volume de luz: sombras volumétricas cortam o feixe");
    free(sh);
    free(ns);
    free(ref);
    scene_clear(&s);
}

// --- The Real-Time engine against the path tracer ---------------------------------------------------------------------

static void vt_fog_studio(Scene* s, int w, int h) {
    rt_build_studio(s, w, h);
    FogSettings* f = &s->render.fog;
    f->enabled = true;
    f->density = 0.06f;
    f->falloff = 0.0f;
    f->color[0] = f->color[1] = f->color[2] = 0.9f;
    f->anisotropy = 0.2f;
    f->distance = 40.0f;
    s->render.rt.final_frames = 64;
}

static void vt_volume_studio(Scene* s, int w, int h) {
    rt_build_studio(s, w, h);
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0.3f, 0.6f, 1.2f));
    s->objects[cube].scale = v3(0.9f, 0.9f, 0.9f);
    int m = mat_new(s, "Névoa");
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), pv = nadd(t, NODE_PRINCIPLED_VOLUME);
    nset(t, pv, 0, 0.8f, 0.8f, 0.85f);
    t->nodes[pv].in[2][0] = 1.5f; // density
    nlink(t, pv, 0, o, 1);
    object_set_material(&s->objects[cube], m);
    s->render.rt.final_frames = 64;
}

static void test_vol_rt(void) {
    if (!g_gpu_ok) return;
    printf("volumetria: Tempo real (froxels, volumes, DOF, motion blur) contra o path tracer\n");
    static Scene s;
    vt_fog_studio(&s, 160, 90);
    test_rt_vs_path_tracer("fog", &s, 512, 0.07, 0.10); // the froxels scatter ~5% less than the path tracer (cells of 8 px)
    scene_clear(&s);
    // only absorbing: the camera's and the lights' transmittance
    vt_fog_studio(&s, 160, 90);
    s.render.fog.color[0] = s.render.fog.color[1] = s.render.fog.color[2] = 0.0f;
    test_rt_vs_path_tracer("fogabs", &s, 512, 0.03, 0.06);
    scene_clear(&s);
    // and only the direct light: the transmittance alone
    vt_fog_studio(&s, 160, 90);
    s.render.fog.color[0] = s.render.fog.color[1] = s.render.fog.color[2] = 0.0f;
    s.render.rt.gi = 0;
    s.render.diffuse_bounces = s.render.glossy_bounces = s.render.transmission_bounces = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    test_rt_vs_path_tracer("fogdirect", &s, 512, 0.03, 0.06);
    scene_clear(&s);
    // the single scattering along the camera rays (the froxels) with the direct light only
    vt_fog_studio(&s, 160, 90);
    s.render.rt.gi = 0;
    s.render.diffuse_bounces = s.render.glossy_bounces = s.render.transmission_bounces = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    test_rt_vs_path_tracer("fogsingle", &s, 512, 0.06, 0.10);
    scene_clear(&s);
    // a lamp's own light volume (froxels) and noise in the fog
    vt_fog_studio(&s, 160, 90);
    s.render.fog.density = 0.02f;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_LIGHT) {
            s.objects[i].lx.vol.enabled = true;
            s.objects[i].lx.vol.density = 0.15f;
            s.objects[i].lx.vol.range = 4.0f;
        }
    test_rt_vs_path_tracer("lightvolume", &s, 512, 0.09, 0.12);
    scene_clear(&s);
    vt_volume_studio(&s, 160, 90);
    test_rt_vs_path_tracer("volume", &s, 512, 0.06, 0.12);
    scene_clear(&s);
    // depth of field: the final render samples the lens (exact)
    rt_build_studio(&s, 160, 90);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) {
            s.objects[i].cam.use_dof = true;
            s.objects[i].cam.fstop = 1.0f;
            s.objects[i].cam.focus_distance = 6.0f;
        }
    s.render.rt.final_frames = 96;
    test_rt_vs_path_tracer("dof", &s, 512, 0.03, 0.06);
    scene_clear(&s);
    // motion blur: the final render samples the shutter (the scene at each frame's time)
    mb_cycles_scene(&s);
    s.render.motion_blur = true;
    s.render.mb_shutter = 1.0f;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.final_frames = 96;
    s.render.rt.bloom = 0;
    s.render.view_transform = VIEW_STANDARD;
    {
        int w = s.render.res_x, h = s.render.res_y;
        size_t px = (size_t)w * h;
        float* a = malloc(px * 12);
        float* b = mb_scene_image(&s, 512, true);
        char err[256] = "";
        rt_test_device();
        RtJob* j = rt_job_start(&g_gpu, &s, NULL, err, sizeof err);
        CHECK(j != NULL, "tempo real: motion blur: render (%s)", err);
        if (j && b) {
            rt_job_set_scene_motion(j, &s);
            while (rt_job_step(j)) {
            }
            rt_job_read(j, a, NULL, NULL);
            double rel = fabs(rt_mean(a, px) - rt_mean(b, px)) / rt_mean(b, px);
            double be = rt_block_error(a, b, w, h, 8, 0.05);
            printf("  motion blur: média %.2f%%, blocos %.2f%%\n", rel * 100.0, be * 100.0);
            CHECK(rel < 0.05 && be < 0.12, "tempo real: motion blur do F12 = path tracer (média %.2f%%, blocos %.2f%%)", rel * 100.0,
                  be * 100.0);
            float c0[3];
            region_mean(a, w, 0, 0, w, h, c0);
            if (getenv("TLENDER_RT_PNG")) {
                rt_save_png("rt_mblur_realtime.png", a, w, h);
                rt_save_png("rt_mblur_pathtracer.png", b, w, h);
            }
            // the scene is back at its frame
            CHECK(fabsf(s.objects[1].loc.x - 0.0f) < 1e-4f || s.objects[1].type != OBJ_MESH, "tempo real: a cena volta ao quadro depois do F12");
        }
        if (j) rt_job_free(j);
        free(a);
        free(b);
    }
    scene_clear(&s);
}

// The viewport's depth of field (gather) and motion blur (velocity tiles): close to the path tracer / change the image.
static void test_vol_rt_viewport(void) {
    if (!g_gpu_ok) return;
    printf("volumetria: Tempo real na viewport (DOF por gather, desfoque por tiles de velocidade, névoa sem converter)\n");
    static Scene s;
    rt_build_studio(&s, 160, 90);
    int ci = render_find_camera(&s);
    s.objects[ci].cam.use_dof = true;
    s.objects[ci].cam.fstop = 1.0f;
    s.objects[ci].cam.focus_distance = 6.0f;
    RenderCamera cam;
    render_camera_from_scene(&s, ci, 160, 90, &cam);
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 160, 90, &fp);
    if (!v) return;
    rt_wait_modules(); // alone (TLENDER_VOL_ONLY), the shading modules may still be compiling
    fp.scene = &s;
    size_t px = 160 * 90;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    float* c = malloc(px * 12);
    rt_view_render_still(v, &fp, 96, a); // gather
    int keep_engine = s.render.engine, keep_samples = s.render.samples;
    s.render.engine = RENDER_ENGINE_RT;
    s.render.samples = 512;
    char err[256] = "";
    GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    if (job) {
        gpu_render_wait(job);
        gpu_render_read(job, b, NULL, NULL);
        gpu_render_free(job);
        double be = rt_block_error(a, b, 160, 90, 8, 0.02);
        printf("  DOF da viewport (gather) contra o path tracer: blocos %.1f%%\n", be * 100.0);
        CHECK(be < 0.15, "tempo real: DOF da viewport perto do path tracer (blocos %.1f%%)", be * 100.0);
    }
    s.render.engine = keep_engine; // back: the render settings would convert the scene
    s.render.samples = keep_samples;
    fp.set.dof = 0;
    rt_view_render_still(v, &fp, 32, c);
    double diff = 0.0;
    for (size_t i = 0; i < px * 3; i++) diff += fabs(a[i] - c[i]);
    CHECK(diff / (px * 3) > 0.002, "tempo real: o DOF muda a imagem (%.4f)", diff / (px * 3));
    // the fog doesn't convert the scene again (it is read every frame)
    RtStats st0, st1;
    rt_view_stats(v, &st0);
    s.render.fog.enabled = true;
    s.render.fog.density = 0.05f;
    s.render.fog.falloff = 0.0f;
    RtSyncInfo si;
    rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    rt_view_render_still(v, &fp, 8, c);
    rt_view_stats(v, &st1);
    int nv = 0, nf = 0;
    bool fog = false, dof = false, mb = false;
    rt_view_vol_stats(v, &nv, &nf, &fog, &dof, &mb);
    CHECK(st1.conversions == st0.conversions && fog && nf > 0, "tempo real: ligar a névoa não converte a cena (%d froxels)", nf);
    rt_view_free(v);
    scene_clear(&s);
    // a volume in the viewport (the still view: TSR history, internal resolution) = the final render
    vt_volume_studio(&s, 160, 90);
    {
        float* f = malloc(px * 12);
        bool okf = rt_render_final(&s, f, NULL);
        ci = render_find_camera(&s);
        render_camera_from_scene(&s, ci, 160, 90, &cam);
        v = rt_test_view(&s, &cam, 160, 90, &fp);
        if (v && okf) {
            fp.scene = &s;
            rt_view_render_still(v, &fp, 96, a);
            double be = rt_block_error(a, f, 160, 90, 8, 0.02);
            double rel = fabs(rt_mean(a, px) - rt_mean(f, px)) / rt_mean(f, px);
            printf("  volume: viewport x render final: média %.1f%%, blocos %.1f%%\n", rel * 100.0, be * 100.0);
            CHECK(rel < 0.05 && be < 0.12, "tempo real: o volume na viewport = no render final (média %.1f%%, blocos %.1f%%)", rel * 100.0, be * 100.0);
            if (getenv("TLENDER_RT_PNG")) {
                rt_save_png("vol_volume_viewport.png", a, 160, 90);
                rt_save_png("vol_volume_final.png", f, 160, 90);
            }
        }
        if (v) rt_view_free(v);
        free(f);
    }
    scene_clear(&s);
    // motion blur in the viewport: a frame of the animation later with the blur on
    mb_cycles_scene(&s);
    s.render.motion_blur = true;
    s.render.mb_shutter = 1.0f;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.bloom = 0;
    ci = render_find_camera(&s);
    render_camera_from_scene(&s, ci, 96, 64, &cam);
    v = rt_test_view(&s, &cam, 96, 64, &fp);
    if (v) {
        fp.scene = &s;
        size_t p2 = 96 * 64;
        float* s0 = malloc(p2 * 12);
        float* s1 = malloc(p2 * 12);
        anim_evaluate_scene(&s, 1.5f);
        scene_evaluate(&s, -1);
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        rt_view_render_still(v, &fp, 4, s0);
        anim_evaluate_scene(&s, 2.0f);
        scene_evaluate(&s, -1);
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        fp.mb_update = 1;
        fp.mb_scale = 2.0f; // half a frame of motion, 1 shutter: a frame
        rt_view_frame(v, &fp);
        fp.mb_update = 0; // holds while the frame repeats
        rt_view_render_still(v, &fp, 3, s1);
        rt_view_vol_stats(v, &nv, &nf, &fog, &dof, &mb);
        // the moving plane's streak: more pixels lit a little along x
        int lit0 = 0, lit1 = 0;
        for (size_t i = 0; i < p2; i++) {
            lit0 += s0[i * 3] > 0.02f;
            lit1 += s1[i * 3] > 0.02f;
        }
        CHECK(mb && lit1 > lit0 + 20, "tempo real: desfoque da viewport estica o objeto que se move (%d -> %d pixels, ativo %d)", lit0, lit1, (int)mb);
        if (getenv("TLENDER_RT_PNG")) {
            rt_save_png("vol_mb_still.png", s0, 96, 64);
            rt_save_png("vol_mb_blur.png", s1, 96, 64);
        }
        fp.mb_update = 2;
        fp.mb_scale = 0.0f;
        rt_view_render_still(v, &fp, 2, s1);
        rt_view_vol_stats(v, &nv, &nf, &fog, &dof, &mb);
        CHECK(!mb, "tempo real: parado, sem desfoque");
        free(s0);
        free(s1);
        rt_view_free(v);
    }
    free(a);
    free(b);
    free(c);
    scene_clear(&s);
}

// --- Settings and files --------------------------------------------------------------------------------------------------

static void test_vol_files(void) {
    printf("volumetria: configurações e .tlend v84\n");
    FogSettings f, g;
    fog_settings_defaults(&f);
    f.enabled = true;
    f.density = 0.123f;
    f.height = -2.5f;
    f.color[1] = 0.25f;
    f.wind[2] = 3.0f;
    f.noise = 0.4f;
    char buf[1024];
    fog_settings_params(&f, buf, sizeof buf);
    fog_settings_defaults(&g);
    fog_settings_parse(&g, buf);
    CHECK(memcmp(&f, &g, sizeof f) == 0, "névoa: configurações ida e volta");
    fog_settings_parse(&g, "density=-5;noise=7;bogus=3");
    CHECK(g.density == 0.0f && g.noise == 1.0f, "névoa: valores fora da faixa presos");
    static Scene s;
    rt_build_studio(&s, 64, 48);
    s.render.fog = f;
    s.render.rt.dof_samples = 40;
    s.render.rt.fog_px = 4;
    s.render.rt.fog_range = 55.0f;
    s.render.rt.motion_blur = 0;
    int li = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_LIGHT) li = i;
    s.objects[li].lx.vol.enabled = true;
    s.objects[li].lx.vol.density = 0.33f;
    s.objects[li].lx.vol.scatter = 2.0f;
    s.objects[li].lx.vol.shadows = false;
    char path[] = "tlender_test_vol.tlend", err[256] = "";
    static View3D vw;
    view3d_init(&vw);
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err), "volumetria: salvar (%s)", err);
    static Scene t;
    scene_init_empty(&t);
    CHECK(scene_load_file(&t, &vw, path, err, sizeof err), "volumetria: abrir (%s)", err);
    int lj = -1;
    for (int i = 0; i < t.object_count; i++)
        if (t.objects[i].type == OBJ_LIGHT) lj = i;
    CHECK(memcmp(&t.render.fog, &f, sizeof f) == 0, "volumetria: .tlend v84 guarda a névoa");
    CHECK(t.render.rt.dof_samples == 40 && t.render.rt.fog_px == 4 && t.render.rt.fog_range == 55.0f && t.render.rt.motion_blur == 0,
          "volumetria: .tlend v84 guarda os ajustes do Tempo real");
    CHECK(lj >= 0 && t.objects[lj].lx.vol.enabled && t.objects[lj].lx.vol.density == 0.33f && t.objects[lj].lx.vol.scatter == 2.0f &&
              !t.objects[lj].lx.vol.shadows,
          "volumetria: .tlend v84 guarda a luz volumétrica");
    // a file without the lines: the defaults
    FILE* fp = tl_fopen(path, "rb");
    char* data = NULL;
    long n = 0;
    if (fp) {
        fseek(fp, 0, SEEK_END);
        n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        data = malloc((size_t)n + 1);
        if (data && fread(data, 1, (size_t)n, fp) != (size_t)n) n = 0;
        fclose(fp);
    }
    if (data && n > 0) {
        data[n] = 0;
        FILE* o = tl_fopen(path, "wb");
        for (char* line = data; line && *line;) {
            char* e = strchr(line, '\n');
            size_t len = e ? (size_t)(e - line + 1) : strlen(line);
            if (strncmp(line, "rtvol ", 6) != 0 && strncmp(line, "volfog ", 7) != 0 && strncmp(line, "plvol ", 6) != 0) fwrite(line, 1, len, o);
            line = e ? e + 1 : NULL;
        }
        fclose(o);
        scene_clear(&t);
        scene_init_empty(&t);
        CHECK(scene_load_file(&t, &vw, path, err, sizeof err), "volumetria: abrir sem as linhas (%s)", err);
        FogSettings d;
        fog_settings_defaults(&d);
        CHECK(memcmp(&t.render.fog, &d, sizeof d) == 0 && t.render.rt.fog_px == 8, "volumetria: sem as linhas, os padrões");
    }
    free(data);
    tl_remove_file(path);
    scene_clear(&t);
    scene_clear(&s);
}

static void test_volumetrics_all(void) {
    const char* only = getenv("TLENDER_VOL_ONLY"); // math, files, pt, rt, viewport
#define VOL_RUN(name, call) if (!only || strcmp(only, name) == 0) call
    VOL_RUN("math", test_vol_fog_math());
    VOL_RUN("files", test_vol_files());
    VOL_RUN("pt", test_vol_pt_absorption());
    VOL_RUN("pt", test_vol_pt_single_scatter());
    VOL_RUN("pt", test_vol_pt_light_volume());
    VOL_RUN("rt", test_vol_rt());
    VOL_RUN("viewport", test_vol_rt_viewport());
#undef VOL_RUN
}

// The cost of each part on the GPU (the Real-Time engine's frame with and without them)
static int bench_volumetrics(int w, int h) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    static Scene s;
    vt_volume_studio(&s, w, h);
    s.render.fog.enabled = true;
    s.render.fog.density = 0.04f;
    s.render.fog.falloff = 0.1f;
    int ci = render_find_camera(&s);
    s.objects[ci].cam.use_dof = true;
    s.objects[ci].cam.fstop = 2.0f;
    s.objects[ci].cam.focus_distance = 6.0f;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_LIGHT) {
            s.objects[i].lx.vol.enabled = true;
            s.objects[i].lx.vol.density = 0.1f;
        }
    RenderCamera cam;
    render_camera_from_scene(&s, ci, w, h, &cam);
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, w, h, &fp);
    if (!v) return 1;
    fp.scene = &s;
    struct {
        const char* name;
        int fog, vol, dof, mb;
    } cases[] = { { "nada", 0, 0, 0, 0 }, { "névoa (froxels)", 1, 0, 0, 0 }, { "volume", 0, 1, 0, 0 }, { "DOF", 0, 0, 1, 0 },
                  { "desfoque", 0, 0, 0, 1 }, { "tudo", 1, 1, 1, 1 } };
    for (int k = 0; k < 6; k++) {
        s.render.fog.enabled = cases[k].fog;
        for (int i = 0; i < s.object_count; i++)
            if (s.objects[i].type == OBJ_LIGHT) s.objects[i].lx.vol.enabled = cases[k].fog;
        fp.set.volumes = cases[k].vol;
        fp.set.dof = cases[k].dof;
        fp.set.motion_blur = cases[k].mb;
        fp.mb_scale = cases[k].mb ? 0.5f : 0.0f;
        fp.mb_update = cases[k].mb ? 1 : 2;
        double ms = rt_gpu_ms(v, &fp, 60);
        RtStats st;
        rt_view_stats(v, &st);
        printf("  %-18s %6.2f ms de GPU (visibilidade %.2f, shading %.2f, cache+denoiser+volumetria %.2f, TSR+desfoque %.2f, pós %.2f)\n",
               cases[k].name, ms, st.pass_ms[0], st.pass_ms[1], st.pass_ms[2], st.pass_ms[3], st.pass_ms[4]);
    }
    rt_view_free(v);
    scene_clear(&s);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    return 0;
}

// A scene to look at in the app: the studio in fog, a volume cube, a spot with a light volume, depth of field.
static int volumetrics_scene(const char* path) {
    static Scene s;
    vt_volume_studio(&s, 1280, 720);
    s.render.fog.enabled = true;
    s.render.fog.density = 0.03f;
    s.render.fog.falloff = 0.15f;
    s.render.fog.noise = 0.5f;
    s.render.fog.noise_scale = 2.0f;
    int sp = scene_add_light_type(&s, v3(-2.0f, -0.5f, 4.0f), LIGHT_SPOT);
    s.objects[sp].light_power_w = 3000.0f;
    s.objects[sp].rot = v3(0.35f, -0.4f, 0.0f);
    s.objects[sp].light_spot_size = TL_DEG2RAD(35.0f);
    s.objects[sp].lx.vol.enabled = true;
    s.objects[sp].lx.vol.density = 0.12f;
    s.objects[sp].lx.vol.range = 7.0f;
    s.objects[sp].light_color[0] = 1.0f, s.objects[sp].light_color[1] = 0.8f, s.objects[sp].light_color[2] = 0.5f;
    int ci = render_find_camera(&s);
    s.objects[ci].cam.use_dof = true;
    s.objects[ci].cam.fstop = 2.8f;
    s.objects[ci].cam.focus_distance = 6.5f;
    char err[256] = "";
    static View3D vw;
    view3d_init(&vw);
    bool ok = scene_save_file(&s, &vw, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
