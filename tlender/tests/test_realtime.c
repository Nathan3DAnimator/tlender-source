// The Real-Time engine (rt_engine.h): its image against the path tracer (the same scene, mean and blocks), the color
// management of its display image against colormgmt.c, determinism, scene changes without stalls, culling, and the
// `bench-rt` benchmark. Included by test_core.c (shares CHECK, g_gpu, the heavy and the room scenes).

#include "rt_engine.h"

static bool g_rt_cache_set = false;

static void rt_test_device(void) {
    if (g_rt_cache_set) return;
    rt_device_set_pipeline_cache(&g_gpu, "tlender_tests_rt_pipelines.bin");
    g_rt_cache_set = true;
}

// The shading module the scene needs, compiled before timing anything (the app warms it at start).
static void rt_wait_modules(void) {
    rt_device_warm(&g_gpu);
    while (rt_device_compiling(&g_gpu)) tl_sleep_seconds(0.01);
}

static double rt_mean(const float* c, size_t px) {
    double s = 0.0;
    for (size_t i = 0; i < px * 3; i++) s += c[i];
    return s / (double)(px * 3);
}

// Mean of the relative difference of 8x8 block averages (blocks darker than `floor` count against it).
static double rt_block_error(const float* a, const float* b, int w, int h, int bs, double floor) {
    double sum = 0.0;
    int n = 0;
    for (int by = 0; by + bs <= h; by += bs)
        for (int bx = 0; bx + bs <= w; bx += bs) {
            double sa = 0.0, sb = 0.0;
            for (int y = by; y < by + bs; y++)
                for (int x = bx; x < bx + bs; x++)
                    for (int k = 0; k < 3; k++) {
                        sa += a[((size_t)y * w + x) * 3 + k];
                        sb += b[((size_t)y * w + x) * 3 + k];
                    }
            sa /= bs * bs * 3;
            sb /= bs * bs * 3;
            sum += fabs(sa - sb) / (sb > floor ? sb : floor);
            n++;
        }
    return n ? sum / n : 0.0;
}

// A final render of the engine; color receives the image (w x h x 3).
static bool rt_render_final(Scene* s, float* color, double* seconds) {
    char err[256] = "";
    rt_test_device();
    RtJob* j = rt_job_start(&g_gpu, s, NULL, err, sizeof err);
    if (!j) {
        printf("  rt_job_start: %s\n", err);
        return false;
    }
    while (rt_job_step(j)) {
    }
    RenderStatus st;
    rt_job_status(j, &st);
    if (seconds) *seconds = st.elapsed;
    rt_job_read(j, color, NULL, NULL);
    rt_job_free(j);
    return true;
}

static void rt_save_png(const char* path, const float* c, int w, int h) {
    uint8_t* rgba = malloc((size_t)w * h * 4);
    render_tonemap_image(c, w, h, 0.0f, VIEW_STANDARD, rgba);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
}

// A small studio: floor, a cube, a sphere, a red wall, a point and a sun.
static void rt_build_studio(Scene* s, int w, int h) {
    scene_init_empty(s);
    int floor_o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[floor_o].scale = v3(6, 6, 1);
    int wall = scene_add_primitive(s, PRIM_PLANE, v3(0, 3, 2));
    s->objects[wall].rot = v3(TL_PI * 0.5f, 0, 0);
    s->objects[wall].scale = v3(6, 2, 1);
    s->objects[wall].color[0] = 0.8f, s->objects[wall].color[1] = 0.15f, s->objects[wall].color[2] = 0.1f;
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(-1.0f, 0.5f, 0.75f));
    s->objects[cube].scale = v3(0.75f, 0.75f, 0.75f);
    s->objects[cube].rot = v3(0, 0, 0.4f);
    int sph = scene_add_uv_sphere(s, 48, 24, 0.8f, v3(1.2f, -0.2f, 0.8f));
    s->objects[sph].color[0] = 0.3f, s->objects[sph].color[1] = 0.5f, s->objects[sph].color[2] = 0.9f;
    int li = scene_add_light(s, v3(0.5f, -1.5f, 3.5f));
    s->objects[li].light_power_w = 600.0f;
    s->objects[li].light_radius = 0.3f;
    add_camera(s, v3(0, -6.5f, 3.0f), v3(TL_DEG2RAD(70.0f), 0, 0), 35.0f);
    s->render.res_x = w;
    s->render.res_y = h;
    s->render.res_percent = 100;
    s->render.world_color[0] = 0.05f, s->render.world_color[1] = 0.06f, s->render.world_color[2] = 0.08f;
    s->render.world_strength = 1.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.rt.bloom = 0;
    s->render.engine = RENDER_ENGINE_REALTIME;
}

// The engine against the GPU path tracer on the same scene.
static void test_rt_vs_path_tracer(const char* name, Scene* s, int spp, double tol_mean, double tol_block) {
    const char* only = getenv("TLENDER_RT_ONLY"); // one comparison (debugging)
    if (only && strcmp(only, name) != 0) return;
    int w = s->render.res_x, h = s->render.res_y;
    size_t px = (size_t)w * h;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    double trt = 0.0, tpt = 0.0;
    bool ok = rt_render_final(s, a, &trt);
    CHECK(ok, "rt: %s: render", name);
    s->render.samples = spp;
    s->render.engine = RENDER_ENGINE_RT;
    char err[256] = "";
    GpuRenderJob* job = gpu_render_start(&g_gpu, s, err, sizeof err);
    CHECK(job != NULL, "rt: %s: path tracer (%s)", name, err);
    if (ok && job) {
        gpu_render_wait(job);
        RenderStatus st;
        gpu_render_get_status(job, &st);
        tpt = st.elapsed;
        gpu_render_read(job, b, NULL, NULL);
        double ma = rt_mean(a, px), mb = rt_mean(b, px);
        double rel = fabs(ma - mb) / (mb > 1e-6 ? mb : 1e-6);
        double be = rt_block_error(a, b, w, h, 8, 0.02);
        printf("  %s: tempo real %.3f s (%d quadros), path tracer %.3f s (%d spp); média %.4f x %.4f (%.1f%%), blocos %.1f%%\n",
               name, trt, s->render.rt.final_frames, tpt, spp, ma, mb, rel * 100.0, be * 100.0);
        CHECK(rel < tol_mean, "rt: %s: mean within %.0f%% of the path tracer (%.1f%%)", name, tol_mean * 100.0, rel * 100.0);
        CHECK(be < tol_block, "rt: %s: 8x8 blocks within %.0f%% (%.1f%%)", name, tol_block * 100.0, be * 100.0);
        if (getenv("TLENDER_RT_PNG")) {
            char p1[128], p2[128];
            snprintf(p1, sizeof p1, "rt_%s_realtime.png", name);
            snprintf(p2, sizeof p2, "rt_%s_pathtracer.png", name);
            rt_save_png(p1, a, w, h);
            rt_save_png(p2, b, w, h);
        }
    }
    if (job) gpu_render_free(job);
    s->render.engine = RENDER_ENGINE_REALTIME;
    free(a);
    free(b);
}

// Two renders from scratch give the same image.
static void test_rt_determinism(void) {
    static Scene s;
    rt_build_studio(&s, 160, 90);
    s.render.rt.final_frames = 8;
    size_t px = 160 * 90;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    // A final render waits for the module of its materials but not for the MegaLights one (rt_engine.c, shade_for: it
    // lights by sampled lights meanwhile). With the kernels cold the first render came before that module and the
    // second after it: two valid images with different noise. A render first, to ask for the modules, then the wait.
    bool ok = rt_render_final(&s, a, NULL);
    rt_wait_modules();
    ok = ok && rt_render_final(&s, a, NULL) && rt_render_final(&s, b, NULL);
    double md = 0.0;
    for (size_t i = 0; ok && i < px * 3; i++) md = fmax(md, fabs(a[i] - b[i]));
    CHECK(ok && md < 1e-3, "rt: two renders of the same scene match (max difference %g)", md);
    free(a);
    free(b);
    scene_clear(&s);
}

// The display image is Blender's view of the HDR image (the LUT within a couple of 8-bit levels of colormgmt.c).
static void test_rt_color_management(void) {
    static Scene s;
    rt_build_studio(&s, 128, 72);
    s.render.view_transform = VIEW_AGX;
    s.render.look = LOOK_PUNCHY;
    s.render.exposure = 0.5f;
    char err[256] = "";
    rt_test_device();
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    CHECK(v != NULL, "rt: view (%s)", err);
    if (!v) return;
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 128, 72, &cam);
    bool ok = rt_view_set_scene(v, &s, &cam, err, sizeof err);
    CHECK(ok, "rt: scene (%s)", err);
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    for (int i = 0; ok && i < 4; i++) ok = rt_view_frame(v, &fp);
    float* hdr = malloc(128 * 72 * 12);
    uint8_t* ldr = malloc(128 * 72 * 4);
    uint8_t* ref = malloc(128 * 72 * 4);
    rt_view_read_hdr(v, hdr);
    rt_view_read_ldr(v, ldr);
    cm_display_image_u8(&fp.view, hdr, 128, 72, ref, 128, false);
    int worst = 0;
    double sum = 0.0;
    for (int i = 0; i < 128 * 72; i++)
        for (int k = 0; k < 3; k++) {
            int dd = abs((int)ldr[i * 4 + k] - (int)ref[i * 4 + k]);
            worst = dd > worst ? dd : worst;
            sum += dd;
        }
    CHECK(ok && sum / (128 * 72 * 3) < 1.0 && worst <= 6, "rt: AgX Punchy display LUT vs colormgmt (mean %.2f, worst %d levels)",
          sum / (128 * 72 * 3), worst);
    free(hdr);
    free(ldr);
    free(ref);
    rt_view_free(v);
    scene_clear(&s);
}

// A still view of a scene for `frames` frames: its HDR image.
static bool rt_view_render_still(RtView* v, RtFrameParams* fp, int frames, float* out) {
    bool ok = true;
    for (int i = 0; ok && i < frames; i++) ok = rt_view_frame(v, fp);
    if (ok) rt_view_read_hdr(v, out);
    return ok;
}

// A moved object: the transforms alone move its triangles on the GPU (no conversion, nothing waits for long), the
// image follows and matches the scene converted again at the end; a change of something else converts it again.
static void test_rt_scene_change(void) {
    static Scene s;
    rt_build_studio(&s, 192, 108);
    char err[256] = "";
    rt_test_device();
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    RtView* w = rt_view_create(&g_gpu, err, sizeof err);
    if (!v || !w) return;
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 192, 108, &cam);
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    size_t n = 192 * 108 * 3;
    float* a = malloc(n * 4);
    float* b = malloc(n * 4);
    float* c = malloc(n * 4);
    bool ok = rt_view_set_scene(v, &s, &cam, err, sizeof err) && rt_view_render_still(v, &fp, 8, a);
    double worst_frame = 0.0, worst_update = 0.0;
    int cube = 2, fast = 0;
    for (int k = 0; ok && k < 20; k++) {
        s.objects[cube].loc.x += 0.05f;
        s.objects[cube].rot.z += 0.03f;
        scene_update_world(&s);
        double t0 = tl_time_seconds();
        RtSyncInfo si;
        ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        bool moved = ok && !si.rebuilt && si.moved == 1;
        double t1 = tl_time_seconds();
        ok = ok && rt_view_frame(v, &fp);
        double t2 = tl_time_seconds();
        fast += moved;
        worst_update = fmax(worst_update, t1 - t0);
        worst_frame = fmax(worst_frame, t2 - t1);
    }
    ok = ok && rt_view_render_still(v, &fp, 24, b);
    // the same scene converted from scratch
    ok = ok && rt_view_set_scene(w, &s, &cam, err, sizeof err) && rt_view_render_still(w, &fp, 32, c);
    double diff = 0.0;
    for (size_t i = 0; i < n; i++) diff += fabs(a[i] - b[i]);
    double be = rt_block_error(b, c, 192, 108, 8, 0.02);
    printf("  mudança de cena: %d de 20 só moveram (pior %.2f ms), pior quadro %.1f ms; contra a cena convertida de novo: "
           "blocos %.1f%%\n", fast, worst_update * 1000.0, worst_frame * 1000.0, be * 100.0);
    CHECK(ok, "rt: 20 moves rendered (%s)", err);
    CHECK(fast == 20, "rt: a moved object only moves its triangles (%d of 20)", fast);
    CHECK(worst_update < 0.01, "rt: a move costs no conversion (%.2f ms)", worst_update * 1000.0);
    CHECK(worst_frame < 0.25, "rt: a frame after a move does not stall (%.1f ms)", worst_frame * 1000.0);
    CHECK(diff > 1.0, "rt: the moved cube shows (difference %.1f)", diff);
    CHECK(be < 0.04, "rt: the moved scene matches the scene converted again (blocks %.1f%%)", be * 100.0);
    // a light moved: its record is written again, nothing converted
    s.objects[4].loc.z += 0.5f;
    scene_update_world(&s);
    RtSyncInfo si;
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.lights == 1, "rt: a moved light only writes its record (rebuilt %d, lights %d)", si.rebuilt,
          si.lights);
    free(a);
    free(b);
    free(c);
    rt_view_free(v);
    rt_view_free(w);
    scene_clear(&s);
}

// --- The dynamic scene (rt_dynamic.c): animation, lights, objects added and removed, without converting ------------

static int rt_sock(int type, const char* name);
static void rt_slot(Scene* s, int obj, int mat);

static RtView* rt_test_view(Scene* s, RenderCamera* cam, int w, int h, RtFrameParams* fp) {
    char err[256] = "";
    rt_test_device();
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    int ci = render_find_camera(s);
    if (ci >= 0) render_camera_from_scene(s, ci, w, h, cam);
    memset(fp, 0, sizeof *fp);
    fp->cam = *cam;
    fp->set = s->render.rt;
    fp->view = render_color_view(&s->render);
    if (v && !rt_view_set_scene(v, s, cam, err, sizeof err)) {
        printf("  set_scene: %s\n", err);
        rt_view_free(v);
        return NULL;
    }
    return v;
}

// The view's image after `frames` more frames, against the scene converted from scratch (blocks of 8x8).
static double rt_vs_fresh(RtView* v, Scene* s, RenderCamera* cam, RtFrameParams* fp, int frames, const char* png) {
    int w = cam->width, h = cam->height;
    size_t n = (size_t)w * h * 3;
    float* a = malloc(n * 4);
    float* b = malloc(n * 4);
    RtFrameParams f2 = *fp;
    RtView* fresh = rt_test_view(s, cam, w, h, &f2);
    f2 = *fp;
    bool ok = a && b && fresh && rt_view_render_still(v, fp, frames, a) && rt_view_render_still(fresh, &f2, frames + 8, b);
    double be = ok ? rt_block_error(a, b, w, h, 8, 0.02) : 1.0;
    if (png && getenv("TLENDER_RT_PNG")) {
        char p1[160], p2[160];
        snprintf(p1, sizeof p1, "rt_%s_dynamic.png", png);
        snprintf(p2, sizeof p2, "rt_%s_fresh.png", png);
        rt_save_png(p1, a, w, h);
        rt_save_png(p2, b, w, h);
    }
    if (fresh) rt_view_free(fresh);
    free(a);
    free(b);
    return be;
}

// A character: the rig of bench-rig deforming a tube (205 k vertices in the bench; smaller here), its animation played.
// Every frame updates in place (the GPU skinning of the engine, or the CPU's corners), nothing is converted, and the
// last frame matches the scene converted again.
static void test_rt_animation(bool cpu_deform) {
    static Scene s;
    scene_init_empty(&s);
    int mo = -1;
    rp_heavy_scene(&s, 32, 240, 4, &mo);
    int li = scene_add_light(&s, v3(4.0f, -6.0f, 9.0f));
    s.objects[li].light_power_w = 4000.0f;
    add_camera(&s, v3(0, -16.0f, 4.0f), v3(TL_DEG2RAD(80.0f), 0, 0), 30.0f);
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.bloom = 0;
    s.render.view_transform = VIEW_STANDARD;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.1f;
    if (cpu_deform) _putenv("TLENDER_RT_CPU_DEFORM=1");
    anim_evaluate_scene(&s, 1.0f);
    scene_evaluate(&s, -1);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 240, 160, &fp);
    CHECK(v != NULL, "rt: animation: scene");
    if (!v) {
        _putenv("TLENDER_RT_CPU_DEFORM=");
        scene_clear(&s);
        return;
    }
    for (int i = 0; i < 4; i++) rt_view_frame(v, &fp);
    char err[256] = "";
    int rebuilds = 0, deformed = 0;
    double worst = 0.0, sum = 0.0;
    for (int f = 2; f <= 25; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        RtSyncInfo si;
        double t0 = tl_time_seconds();
        bool ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        ok = ok && rt_view_frame(v, &fp);
        double t = tl_time_seconds() - t0;
        worst = fmax(worst, t);
        sum += t;
        rebuilds += si.rebuilt;
        deformed += si.deformed > 0;
        if (!ok) break;
    }
    double be = rt_vs_fresh(v, &s, &cam, &fp, 24, cpu_deform ? "anim_cpu" : "anim_gpu");
    RtStats st;
    rt_view_stats(v, &st);
    printf("  animação (%s): 24 quadros, %d reconstruções, %d com deformação, %.2f ms/quadro de CPU (pior %.1f), contra a cena "
           "convertida de novo: blocos %.1f%%\n",
           cpu_deform ? "cantos da CPU" : "skinning na GPU", rebuilds, deformed, sum / 24.0 * 1e3, worst * 1e3, be * 100.0);
    CHECK(rebuilds == 0, "rt: animation (%s): nothing converted (%d)", cpu_deform ? "CPU" : "GPU", rebuilds);
    CHECK(deformed == 24, "rt: animation (%s): every frame deformed in place (%d of 24)", cpu_deform ? "CPU" : "GPU", deformed);
    CHECK(be < 0.03, "rt: animation (%s): matches the scene converted again (blocks %.1f%%)", cpu_deform ? "CPU" : "GPU", be * 100.0);
    _putenv("TLENDER_RT_CPU_DEFORM=");
    rt_view_free(v);
    scene_clear(&s);
}

// A mesh edited vertex by vertex (no armature): its corners from the CPU, its level made from them, no conversion.
static void test_rt_mesh_edit(void) {
    static Scene s;
    rt_build_studio(&s, 192, 108);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 192, 108, &fp);
    if (!v) return;
    for (int i = 0; i < 4; i++) rt_view_frame(v, &fp);
    Mesh* m = &s.meshes[s.objects[3].mesh]; // the sphere
    int rebuilds = 0, deformed = 0;
    char err[256] = "";
    for (int k = 0; k < 6; k++) {
        for (uint32_t i = 0; i < m->vert_count; i++)
            if (m->co[i].z > 0.0f) m->co[i].z += 0.04f; // stretch its upper half
        mesh_update_positions(m);
        scene_evaluate(&s, -1);
        RtSyncInfo si;
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        rebuilds += si.rebuilt;
        deformed += si.deformed;
        rt_view_frame(v, &fp);
    }
    double be = rt_vs_fresh(v, &s, &cam, &fp, 24, "edit");
    printf("  malha editada: %d reconstruções, %d deformações, blocos %.1f%%\n", rebuilds, deformed, be * 100.0);
    CHECK(rebuilds == 0 && deformed == 6, "rt: an edited mesh updates in place (%d conversions, %d deformations)", rebuilds,
          deformed);
    CHECK(be < 0.03, "rt: the edited mesh matches the scene converted again (blocks %.1f%%)", be * 100.0);
    rt_view_free(v);
    scene_clear(&s);
}

// Objects and lights added, deleted and hidden without a conversion; each state matches the scene converted again.
static void test_rt_add_remove(void) {
    static Scene s;
    rt_build_studio(&s, 192, 108);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 192, 108, &fp);
    if (!v) return;
    for (int i = 0; i < 4; i++) rt_view_frame(v, &fp);
    char err[256] = "";
    RtSyncInfo si;
    // a new cube (no material: its default one) and a new torus with the scene's first material
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0.4f, -1.6f, 0.5f));
    s.objects[cube].scale = v3(0.4f, 0.4f, 0.4f);
    s.objects[cube].color[0] = 0.9f, s.objects[cube].color[1] = 0.8f, s.objects[cube].color[2] = 0.1f;
    scene_evaluate(&s, -1);
    bool ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.added == 1, "rt: an added object goes in place (rebuilt %d, added %d)", si.rebuilt, si.added);
    double be = rt_vs_fresh(v, &s, &cam, &fp, 24, "add");
    CHECK(be < 0.04, "rt: the added object matches the scene converted again (blocks %.1f%%)", be * 100.0);
    // the sphere deleted
    scene_select_only(&s, 3);
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    scene_evaluate(&s, -1);
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.removed == 1, "rt: a deleted object goes off in place (rebuilt %d, removed %d)", si.rebuilt,
          si.removed);
    double be2 = rt_vs_fresh(v, &s, &cam, &fp, 24, "delete");
    CHECK(be2 < 0.04, "rt: without the deleted object, as converted again (blocks %.1f%%)", be2 * 100.0);
    // the wall hidden, then shown again
    object_set_hidden(&s, 1, true);
    scene_evaluate(&s, -1);
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.removed == 1, "rt: a hidden object goes off in place (rebuilt %d)", si.rebuilt);
    double be3 = rt_vs_fresh(v, &s, &cam, &fp, 24, "hide");
    object_set_hidden(&s, 1, false);
    scene_evaluate(&s, -1);
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.added == 1, "rt: shown again in place (rebuilt %d)", si.rebuilt);
    // a new light and the old one deleted
    int li = scene_add_light(&s, v3(-2.0f, -2.0f, 3.0f));
    s.objects[li].light_power_w = 500.0f;
    s.objects[li].light_color[0] = 1.0f, s.objects[li].light_color[1] = 0.4f, s.objects[li].light_color[2] = 0.2f;
    scene_evaluate(&s, -1);
    ok = rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(ok && !si.rebuilt && si.lights == 1, "rt: a new light takes a free slot (rebuilt %d)", si.rebuilt);
    double be4 = rt_vs_fresh(v, &s, &cam, &fp, 24, "light");
    printf("  adicionar/remover: cubo novo blocos %.1f%%, esfera apagada %.1f%%, parede oculta %.1f%%, luz nova %.1f%%\n", be * 100.0,
           be2 * 100.0, be3 * 100.0, be4 * 100.0);
    CHECK(be3 < 0.04 && be4 < 0.04, "rt: hidden wall and new light as converted again (%.1f%%, %.1f%%)", be3 * 100.0, be4 * 100.0);
    RtStats st;
    rt_view_stats(v, &st);
    CHECK(st.conversions == 0, "rt: no conversion in all of it (%d)", st.conversions);
    rt_view_free(v);
    scene_clear(&s);
}

// Lights that move and change color and power: their records only. 64 lights through MegaLights cost about what 4 do.
static void rt_light_grid_scene(Scene* s, int lights, int w, int h) {
    rt_build_studio(s, w, h);
    s->objects[4].light_power_w = 150.0f; // the studio's light
    for (int k = 1; k < lights; k++) {
        float a = (float)k * 2.39996f, r = 0.6f + 2.4f * sqrtf((float)k / (float)lights);
        int li = scene_add_light(s, v3(r * cosf(a), r * sinf(a) * 0.8f, 0.4f + 0.3f * (float)(k % 5)));
        s->objects[li].light_power_w = 600.0f / (float)lights * 4.0f;
        s->objects[li].light_radius = 0.05f;
        s->objects[li].light_color[0] = 0.5f + 0.5f * sinf(a), s->objects[li].light_color[1] = 0.5f + 0.5f * sinf(a + 2.1f);
        s->objects[li].light_color[2] = 0.5f + 0.5f * sinf(a + 4.2f);
    }
    scene_evaluate(s, -1);
}

static int rt_cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

// GPU time of a frame: the 25th percentile of `frames` (the GPU is shared with other work, which only adds time).
static double rt_gpu_ms(RtView* v, RtFrameParams* fp, int frames) {
    double t[256];
    int n = 0;
    for (int i = 0; i < frames; i++) {
        fp->cam.pos.x += (i & 1) ? 0.001f : -0.001f; // a moving camera (the viewport's short histories)
        rt_view_frame(v, fp);
        RtStats st;
        rt_view_stats(v, &st);
        if (i >= 4 && st.gpu_ms > 0.0 && n < 256) t[n++] = st.gpu_ms;
    }
    rt_view_wait(v);
    if (!n) return 0.0;
    qsort(t, (size_t)n, sizeof t[0], rt_cmp_double);
    return t[n / 4];
}

// The same measured `rounds` times, the median of the rounds: one round alone is at the mercy of whatever else the GPU
// is finishing when the whole suite runs (pipelines still compiling, the test before freeing its memory), which gave a
// timing failure now and then in tests that pass alone. Every round starts with the GPU idle (rt_view_wait).
static double rt_gpu_ms_median(RtView* v, RtFrameParams* fp, int frames, int rounds) {
    double r[16];
    if (rounds > 16) rounds = 16;
    int n = 0;
    for (int i = 0; i < rounds; i++) {
        rt_view_wait(v);
        double ms = rt_gpu_ms(v, fp, frames);
        if (ms > 0.0) r[n++] = ms;
    }
    if (!n) return 0.0;
    qsort(r, (size_t)n, sizeof r[0], rt_cmp_double);
    return r[n / 2];
}

static void test_rt_lights(void) {
    static Scene s;
    rt_light_grid_scene(&s, 64, 480, 270);
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 480, 270, &fp);
    if (!v) return;
    char err[256] = "";
    int rebuilds = 0, changes = 0;
    for (int k = 0; k < 12; k++) { // every light moves and changes
        for (int i = 0; i < s.object_count; i++) {
            Object* o = &s.objects[i];
            if (o->type != OBJ_LIGHT) continue;
            o->loc = v3(o->loc.x * cosf(0.1f) - o->loc.y * sinf(0.1f), o->loc.x * sinf(0.1f) + o->loc.y * cosf(0.1f), o->loc.z);
            o->light_power_w *= 1.01f;
        }
        scene_evaluate(&s, -1);
        RtSyncInfo si;
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        rebuilds += si.rebuilt;
        changes += si.lights;
        rt_view_frame(v, &fp);
    }
    CHECK(rebuilds == 0 && changes == 12, "rt: lights moving every frame: no conversion (%d), %d updates", rebuilds, changes);
    double be = rt_vs_fresh(v, &s, &cam, &fp, 96, "lights");
    CHECK(be < 0.06, "rt: 64 moved lights match the scene converted again (blocks %.1f%%)", be * 100.0);
    RtStats st;
    rt_view_stats(v, &st);
    CHECK(st.megalights && st.active_lamps == 64, "rt: 64 lights go through MegaLights (%d lamps, %s)", st.active_lamps,
          st.megalights ? "on" : "off");
    // cost: 64 lights (MegaLights) against 4 (every light every frame), the same view
    double ms64 = rt_gpu_ms_median(v, &fp, 60, 5);
    rt_view_free(v);
    scene_clear(&s);
    rt_light_grid_scene(&s, 4, 480, 270);
    v = rt_test_view(&s, &cam, 480, 270, &fp);
    double ms4 = v ? rt_gpu_ms_median(v, &fp, 60, 5) : 0.0;
    if (v) rt_view_free(v);
    printf("  luzes: 64 luzes (MegaLights) %.2f ms de GPU por quadro, 4 luzes %.2f ms (%.2fx); blocos contra a conversão %.1f%%\n",
           ms64, ms4, ms4 > 0.0 ? ms64 / ms4 : 0.0, be * 100.0);
    CHECK(ms4 > 0.0 && ms64 < 2.0 * ms4, "rt: 64 lights cost less than twice 4 lights (%.2f x %.2f ms)", ms64, ms4);
    scene_clear(&s);
    // the path tracer: 64 lights by MegaLights, the final render
    rt_light_grid_scene(&s, 64, 256, 144);
    s.render.rt.final_frames = 96;
    // (the path tracer picking by power, as when the tolerance was set: with 64 lights its indirect samples hit the clamp
    // of 10 and it came out 10% dark, about as dark as the Real-Time engine's own clamp; the light tree loses 3.5% to the
    // clamp, and without the clamp both pickings agree to 0.03%: render wave of 2026-11-13, path tracers' note)
    s.render.light_tree = 0;
    test_rt_vs_path_tracer("lights64", &s, 1024, 0.05, 0.08);
    scene_clear(&s);
}

// Ghosting: a bright cube crossing the view while the camera stays. After it moved for a while, the viewport's image
// against a converged render of that moment; with the objects' own motion vectors (the engine now) and with the camera's
// only (the engine before: the history of what was behind the cube stays in its trail).
static double rt_ghost_error(bool object_motion, double* trail) {
    *trail = 1.0;
    static Scene s;
    rt_build_studio(&s, 256, 144);
    int cube = 2;
    int m = scene_add_material(&s, "Brilho");
    NodeTree* t = s.materials[m].tree;
    int out = nodetree_surface_principled(t);
    if (out >= 0) {
        Node* n = &t->nodes[out];
        int k = rt_sock(n->type, "Emission Color");
        int st = rt_sock(n->type, "Emission Strength");
        if (k >= 0) n->in[k][0] = 1.0f, n->in[k][1] = 0.9f, n->in[k][2] = 0.6f;
        if (st >= 0) n->in[st][0] = 6.0f;
    }
    rt_slot(&s, cube, m);
    s.objects[cube].loc = v3(-2.5f, -0.5f, 0.75f);
    scene_evaluate(&s, -1);
    if (!object_motion) _putenv("TLENDER_RT_NO_OBJECT_MOTION=1");
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 256, 144, &fp);
    double err = 1.0;
    if (v) {
        for (int i = 0; i < 8; i++) rt_view_frame(v, &fp);
        char e[256] = "";
        for (int k = 0; k < 30; k++) {
            s.objects[cube].loc.x += 0.15f;
            scene_evaluate(&s, -1);
            RtSyncInfo si;
            rt_view_sync(v, &s, &cam, &si, e, sizeof e);
            rt_view_frame(v, &fp);
        }
        size_t n = 256 * 144 * 3;
        float* a = malloc(n * 4);
        float* b = malloc(n * 4);
        rt_view_read_hdr(v, a);
        rt_view_free(v);
        _putenv("TLENDER_RT_NO_OBJECT_MOTION=");
        s.render.rt.final_frames = 64;
        rt_render_final(&s, b, NULL);
        double sum = 0.0, ref = 0.0;
        for (size_t i = 0; i < n; i++) {
            sum += fabs(a[i] - b[i]);
            ref += b[i];
        }
        err = ref > 0.0 ? sum / ref : 1.0;
        int ghost = 0; // the trail: pixels clearly brighter than the converged moment (the cube where it was)
        for (size_t p = 0; p < n / 3; p++) {
            double la = 0.2126 * a[p * 3] + 0.7152 * a[p * 3 + 1] + 0.0722 * a[p * 3 + 2];
            double lb = 0.2126 * b[p * 3] + 0.7152 * b[p * 3 + 1] + 0.0722 * b[p * 3 + 2];
            ghost += la - lb > 0.3 + 0.3 * lb;
        }
        *trail = (double)ghost / (double)(n / 3);
        if (getenv("TLENDER_RT_PNG")) {
            rt_save_png(object_motion ? "rt_ghost_motion.png" : "rt_ghost_camera.png", a, 256, 144);
            rt_save_png("rt_ghost_ref.png", b, 256, 144);
        }
        free(a);
        free(b);
    }
    _putenv("TLENDER_RT_NO_OBJECT_MOTION=");
    scene_clear(&s);
    return err;
}

static void test_rt_ghosting(void) {
    double tw, to;
    double with = rt_ghost_error(true, &tw), without = rt_ghost_error(false, &to);
    printf("  ghosting: cubo emissivo em movimento contra o render convergido: rastro em %.2f%% dos pixels (erro médio %.1f%%) com "
           "os vetores de movimento dos objetos, %.2f%% (%.1f%%) só com os da câmera\n",
           tw * 100.0, with * 100.0, to * 100.0, without * 100.0);
    CHECK(tw < to * 0.8 || tw < 0.001, "rt: object motion vectors leave less trail (%.2f%% x %.2f%%)", tw * 100.0, to * 100.0);
    CHECK(tw < 0.01, "rt: a moving object leaves little trail (%.2f%% of the pixels)", tw * 100.0);
}

// Virtual textures: a 2048 x 2048 image (16 MB) through a pool of 4 MB gives the image of the plain texels.
static void test_rt_virtual_textures(void) {
    const int N = 2048;
    uint8_t* px = malloc((size_t)N * N * 4);
    if (!px) return;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            uint8_t* p = px + ((size_t)y * N + x) * 4;
            bool check = ((x >> 6) ^ (y >> 6)) & 1;
            p[0] = (uint8_t)(check ? 230 : (x * 255 / N));
            p[1] = (uint8_t)((y * 255) / N);
            p[2] = (uint8_t)(((x + y) >> 3) & 255);
            p[3] = 255;
        }
    const char* path = "tlender_test_vt.png";
    bool wrote = png_write_rgba(path, px, N, N);
    free(px);
    CHECK(wrote, "rt: VT: a 2048 x 2048 PNG");
    image_cache_reload(path);
    static Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(2, 2, 1);
    int m = scene_add_material(&s, "Imagem grande");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t), im = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 0);
    if (p >= 0 && im >= 0) { // the image as the emission of the material's Principled (black base: no light needed)
        Node* n = &t->nodes[p];
        int bc = rt_sock(n->type, "Base Color"), es = rt_sock(n->type, "Emission Strength");
        n->in[bc][0] = n->in[bc][1] = n->in[bc][2] = 0.0f;
        n->in[es][0] = 1.0f;
        snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", path);
        nodetree_link(t, im, 0, p, rt_sock(n->type, "Emission Color"));
    }
    rt_slot(&s, pl, m);
    add_camera(&s, v3(0.3f, -0.2f, 2.2f), v3(0, 0, 0), 50.0f); // looks down at part of the plane
    s.render.res_x = 320, s.render.res_y = 240, s.render.res_percent = 100;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.view_transform = VIEW_STANDARD;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 16;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    scene_evaluate(&s, -1);
    size_t n = 320 * 240 * 3;
    float* a = malloc(n * 4);
    float* b = malloc(n * 4);
    s.render.rt.vt = 1;
    s.render.rt.vt_pool_mb = 4;
    RenderCamera cam;
    RtFrameParams fp;
    RtView* v = rt_test_view(&s, &cam, 320, 240, &fp);
    RtVtStats vs;
    memset(&vs, 0, sizeof vs);
    if (v) {
        for (int i = 0; i < 40; i++) rt_view_frame(v, &fp); // the tiles stream in
        rt_view_wait(v);
        rt_view_vt_stats(v, &vs);
        rt_view_free(v);
    }
    bool ok = rt_render_final(&s, a, NULL);
    s.render.rt.vt = 0;
    ok = ok && rt_render_final(&s, b, NULL);
    double md = 0.0, sum = 0.0;
    for (size_t i = 0; ok && i < n; i++) {
        md = fmax(md, fabs(a[i] - b[i]));
        sum += fabs(a[i] - b[i]);
    }
    printf("  texturas virtuais: imagem de %.0f MB num pool de %.0f MB (%u de %u tiles na GPU, %u enviados); contra os texels "
           "inteiros: média %.5f, máx. %.4f\n",
           (double)vs.full_bytes / 1048576.0, (double)vs.pool_bytes / 1048576.0, vs.resident, vs.tiles, vs.uploads,
           ok ? sum / (double)n : 1.0, md);
    CHECK(vs.images == 1 && vs.pool_bytes < vs.full_bytes / 3, "rt: VT: the image is virtual, the pool a fraction of it (%.0f of %.0f MB)",
          (double)vs.pool_bytes / 1048576.0, (double)vs.full_bytes / 1048576.0);
    CHECK(vs.resident > 0 && vs.resident < vs.tiles, "rt: VT: only the tiles the camera sees are on the GPU (%u of %u)",
          vs.resident, vs.tiles);
    CHECK(ok && sum / (double)n < 2e-3 && md < 0.05, "rt: VT: the same image as the plain texels (mean %.5f, max %.4f)",
          ok ? sum / (double)n : 1.0, md);
    if (getenv("TLENDER_RT_PNG")) {
        rt_save_png("rt_vt.png", a, 320, 240);
        rt_save_png("rt_vt_plain.png", b, 320, 240);
    }
    free(a);
    free(b);
    tl_remove_file(path);
    scene_clear(&s);
}

// The final render's view (rt_view_set_plain, 22/11/2026: "a renderização deve ser sempre feita na melhor qualidade"):
// the same scene that a viewport converts with a virtual image and a mesh with cluster levels converts there with the
// whole image and every triangle; syncing it again converts nothing; a job lent from it renders the image of the scene
// with both switched off, and gives the scene back as it was.
static void test_rt_plain_final(void) {
    printf("render final na qualidade máxima (sem texturas virtuais nem níveis de clusters)\n");
    const int N = 2048;
    uint8_t* px = malloc((size_t)N * N * 4);
    if (!px) return;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            uint8_t* p = px + ((size_t)y * N + x) * 4;
            bool check = ((x >> 5) ^ (y >> 5)) & 1;
            p[0] = (uint8_t)(check ? 220 : 30), p[1] = (uint8_t)(y * 255 / N), p[2] = (uint8_t)(x * 255 / N), p[3] = 255;
        }
    const char* path = "tlender_test_plain.png";
    bool wrote = png_write_rgba(path, px, N, N);
    free(px);
    CHECK(wrote, "rt: plain: a 2048 x 2048 PNG");
    image_cache_reload(path);
    static Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(2, 2, 1);
    int m = scene_add_material(&s, "Imagem grande");
    NodeTree* t = s.materials[m].tree;
    int p = nodetree_surface_principled(t), im = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 0);
    if (p >= 0 && im >= 0) {
        Node* n = &t->nodes[p];
        int bc = rt_sock(n->type, "Base Color"), es = rt_sock(n->type, "Emission Strength");
        n->in[bc][0] = n->in[bc][1] = n->in[bc][2] = 0.0f;
        n->in[es][0] = 1.0f;
        snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", path);
        nodetree_link(t, im, 0, p, rt_sock(n->type, "Emission Color"));
    }
    rt_slot(&s, pl, m);
    int sph = scene_add_uv_sphere(&s, 128, 64, 0.35f, v3(0.4f, 0.2f, 0.35f)); // 16 k triangles: cluster levels in a viewport
    if (sph >= 0) mesh_set_smooth(&s.meshes[s.objects[sph].mesh], true); // (flat: a seam on every edge, nothing simplifies)
    add_camera(&s, v3(0.3f, -0.2f, 2.2f), v3(0, 0, 0), 50.0f);
    s.render.res_x = 320, s.render.res_y = 240, s.render.res_percent = 100;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.view_transform = VIEW_STANDARD;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 16;
    s.render.rt.vt = 1, s.render.rt.vt_pool_mb = 4, s.render.rt.nanite = 1;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    scene_evaluate(&s, -1);
    RenderCamera cam;
    RtFrameParams fp;
    RtStats st;
    RtView* vp = rt_test_view(&s, &cam, 320, 240, &fp); // the viewport's conversion
    memset(&st, 0, sizeof st);
    if (vp) rt_view_stats(vp, &st), rt_view_free(vp);
    CHECK(st.vt.images == 1 && st.lod_objects >= 1, "rt: plain: a viewport converts the image as virtual (%d) and the sphere with levels (%d)",
          st.vt.images, st.lod_objects);
    char err[256] = "";
    RtView* keep = rt_view_create(&g_gpu, err, sizeof err);
    bool set = false, again = false;
    RtSyncInfo si;
    memset(&si, 0, sizeof si);
    memset(&st, 0, sizeof st);
    if (keep) {
        rt_view_set_plain(keep, true);
        set = rt_view_set_scene(keep, &s, &cam, err, sizeof err);
        again = set && rt_view_sync(keep, &s, &cam, &si, err, sizeof err);
        rt_view_stats(keep, &st);
    }
    CHECK(set && st.vt.images == 0 && st.lod_objects == 0, "rt: plain: the final render's view converts the whole image and every triangle (%d, %d)",
          st.vt.images, st.lod_objects);
    CHECK(again && !si.rebuilt, "rt: plain: syncing it again converts nothing (its structure as it converts it)");
    size_t n = 320 * 240 * 3;
    float* a = malloc(n * 4);
    float* b = malloc(n * 4);
    bool ok = keep && a && b;
    RtJob* j = ok ? rt_job_start_lent(&g_gpu, &s, NULL, keep, err, sizeof err) : NULL;
    ok = ok && j;
    if (j) {
        while (rt_job_step(j)) {
        }
        rt_job_read(j, a, NULL, NULL);
        rt_job_free(j);
    }
    memset(&st, 0, sizeof st);
    if (keep) rt_view_stats(keep, &st);
    CHECK(ok && rt_view_has_scene(keep) && st.vt.images == 0 && st.lod_objects == 0, "rt: plain: the job gives the scene back as it was");
    s.render.rt.vt = 0, s.render.rt.nanite = 0; // the reference: the scene with both off, rendered cold
    ok = ok && rt_render_final(&s, b, NULL);
    double sum = 0.0, md = 0.0;
    for (size_t i = 0; ok && i < n; i++) sum += fabs(a[i] - b[i]), md = fmax(md, fabs(a[i] - b[i]));
    printf("  render final pela vista do render contra a cena sem texturas virtuais nem níveis: média %.5f, máx. %.4f\n",
           ok ? sum / (double)n : 1.0, md);
    CHECK(ok && sum / (double)n < 4e-3, "rt: plain: the same image as the scene with virtual textures and levels off (mean %.5f)",
          ok ? sum / (double)n : 1.0);
    if (keep) rt_view_free(keep);
    free(a);
    free(b);
    tl_remove_file(path);
    scene_clear(&s);
}

// Nothing compiled for node programs yet: the frame still renders (the module without them stands in).
static void test_rt_materials(void) {
    static Scene s;
    rt_build_studio(&s, 160, 90);
    // a node material on the sphere: a Principled BSDF with a noise texture in its base color
    int m = scene_add_material(&s, "RtNodes");
    NodeTree* t = s.materials[m].tree;
    int bsdf = nodetree_surface_principled(t);
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -400.0f, 0.0f);
    if (bsdf >= 0 && noise >= 0) nodetree_link(t, noise, 1, bsdf, 0);
    int sph = 3;
    s.objects[sph].slot_count = 1;
    s.objects[sph].mat_slots[0] = m;
    test_rt_vs_path_tracer("nodes", &s, 512, 0.04, 0.05);
    scene_clear(&s);
}

// The shading module with only the scene's node groups (rt_engine.c, shade_slot: the constant frozen before the
// driver) renders what the module with every group renders: a final render with each, the same image.
static void test_rt_masked_module(void) {
    static Scene s;
    rt_build_studio(&s, 160, 90);
    s.render.rt.final_frames = 8;
    int m = scene_add_material(&s, "RtMasked"); // Principled, Noise, Voronoi and Math: four groups of the nineteen
    NodeTree* t = s.materials[m].tree;
    int bsdf = nodetree_surface_principled(t);
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -600.0f, 0.0f);
    int vor = nodetree_add_node(t, NODE_TEX_VORONOI, -600.0f, -300.0f);
    int math = nodetree_add_node(t, NODE_MATH, -300.0f, -300.0f);
    if (bsdf >= 0 && noise >= 0) nodetree_link(t, noise, 1, bsdf, 0);
    if (vor >= 0 && math >= 0) nodetree_link(t, vor, 0, math, 0);
    if (math >= 0 && bsdf >= 0) nodetree_link(t, math, 0, bsdf, 2);
    for (int o = 0; o < s.object_count; o++)
        if (s.objects[o].type == OBJ_MESH) {
            s.objects[o].slot_count = 1;
            s.objects[o].mat_slots[0] = m;
        }
    size_t px = 160 * 90;
    float* full = malloc(px * 12);
    float* masked = malloc(px * 12);
    _putenv("TLENDER_SPIRV_SPEC_OFF=1"); // the module with every group (rt_wait_modules compiled it)
    bool ok = rt_render_final(&s, full, NULL);
    _putenv("TLENDER_SPIRV_SPEC_OFF=");
    int before = rt_device_masked_ready(&g_gpu);
    ok = ok && rt_render_final(&s, masked, NULL); // asks for the scene's module (the full one renders meanwhile)
    while (rt_device_compiling(&g_gpu)) tl_sleep_seconds(0.01);
    ok = ok && rt_render_final(&s, masked, NULL);
    int after = rt_device_masked_ready(&g_gpu);
    double md = 0.0;
    for (size_t i = 0; ok && i < px * 3; i++) md = fmax(md, fabs(full[i] - masked[i]));
    // (the warm-up may have it already: <rt cache>.recent keeps the scene modules used lately)
    CHECK(ok && after > 0 && after >= before, "rt: o módulo com só os grupos da cena está pronto (%d -> %d)", before, after);
    CHECK(ok && md < 1e-3, "rt: módulo com os grupos da cena = módulo com todos (diferença máxima %g)", md);
    // the render's speed with each, alternated (the GPU may be shared): the smaller module must not be slower
    double tf = 0.0, tm = 0.0, secs = 0.0;
    s.render.rt.final_frames = 64;
    for (int k = 0; ok && k < 3; k++) {
        _putenv("TLENDER_SPIRV_SPEC_OFF=1");
        ok = rt_render_final(&s, full, &secs);
        tf += secs;
        _putenv("TLENDER_SPIRV_SPEC_OFF=");
        ok = ok && rt_render_final(&s, masked, &secs);
        tm += secs;
    }
    printf("  módulo com todos os grupos %.3f s, com os da cena %.3f s (64 quadros, 3 vezes cada)\n", tf / 3.0, tm / 3.0);
    free(full);
    free(masked);
    scene_clear(&s);
}

// .tlend v58: the engine and its settings go and come back; a file without the line keeps the defaults.
static void test_rt_file(void) {
    static Scene s, b;
    rt_build_studio(&s, 64, 36);
    RtSettings* t = &s.render.rt;
    t->gi = 0, t->shadows = 0, t->denoise = 0, t->indirect_full = 1, t->bloom = 1, t->bloom_intensity = 0.25f;
    t->auto_exposure = 1, t->exposure_speed = 0.3f, t->screen_percentage = 67, t->final_frames = 200;
    t->spec_bounces = 7, t->trace_roughness = 0.55f, t->cache_cell = 24.0f;
    t->megalights = 2, t->ml_candidates = 16, t->screen_traces = 0, t->vt = 0, t->vt_pool_mb = 128; // v69
    char err[256] = "";
    View3D view;
    view3d_init(&view);
    bool ok = scene_save_file(&s, &view, "tlender_test_realtime.tlend", err, sizeof err) &&
              scene_load_file(&b, NULL, "tlender_test_realtime.tlend", err, sizeof err);
    CHECK(ok, "rt: .tlend v58 saved and opened (%s)", err);
    CHECK(ok && b.render.engine == RENDER_ENGINE_REALTIME, "rt: the engine comes back");
    CHECK(ok && memcmp(&b.render.rt, t, sizeof *t) == 0, "rt: every Real-Time setting comes back");
    // without the line (an older file): the defaults
    FILE* f = ok ? fopen("tlender_test_realtime.tlend", "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* text = malloc((size_t)n + 1);
        size_t got = fread(text, 1, (size_t)n, f);
        fclose(f);
        text[got] = 0;
        const char* keys[2] = { "\nrealtime ", "\nrealtime2 " };
        for (int k = 0; k < 2; k++) {
            char* line = strstr(text, keys[k]);
            if (line) {
                char* end = strchr(line + 1, '\n');
                memmove(line, end, strlen(end) + 1);
            }
        }
        f = fopen("tlender_test_realtime_old.tlend", "wb");
        fwrite(text, 1, strlen(text), f);
        fclose(f);
        free(text);
        scene_clear(&b);
        RtSettings def;
        rt_settings_default(&def);
        ok = scene_load_file(&b, NULL, "tlender_test_realtime_old.tlend", err, sizeof err);
        CHECK(ok && memcmp(&b.render.rt, &def, sizeof def) == 0, "rt: a file without the line keeps the defaults (%s)", err);
    }
    scene_clear(&s);
    scene_clear(&b);
}

// Light and shadow linking (A5): a key light that lights only the cube (receivers: Include) and a fill light the
// sphere casts no shadow of (blockers: Exclude), on the three engines.
static void rt_build_linking(Scene* s, int w, int h, bool linked) {
    scene_init_empty(s);
    scene_colls_default(s);
    int floor_o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[floor_o].scale = v3(6, 6, 1);
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(-1.0f, 0.5f, 0.75f));
    s->objects[cube].scale = v3(0.75f, 0.75f, 0.75f);
    s->objects[cube].rot = v3(0, 0, 0.4f);
    int sph = scene_add_uv_sphere(s, 48, 24, 0.8f, v3(1.2f, -0.2f, 0.8f));
    s->objects[sph].color[0] = 0.3f, s->objects[sph].color[1] = 0.5f, s->objects[sph].color[2] = 0.9f;
    int key = scene_add_light(s, v3(0.5f, -1.5f, 3.5f));
    s->objects[key].light_power_w = 600.0f;
    s->objects[key].light_radius = 0.3f;
    int fill = scene_add_light(s, v3(3.5f, -2.0f, 3.0f));
    s->objects[fill].light_power_w = 400.0f;
    s->objects[fill].light_radius = 0.2f;
    if (linked) {
        int rc = scene_coll_new(s, 0, "Receivers");
        scene_coll_move_object(s, cube, rc);
        s->objects[key].lx.receivers = rc + 1;
        int bc = scene_coll_new(s, 0, "Blockers");
        scene_coll_move_object(s, sph, bc);
        s->objects[fill].lx.blockers = bc + 1;
        s->objects[fill].lx.blockers_exclude = true;
    }
    add_camera(s, v3(0, -6.5f, 3.0f), v3(TL_DEG2RAD(70.0f), 0, 0), 35.0f);
    s->render.res_x = w;
    s->render.res_y = h;
    s->render.res_percent = 100;
    s->render.world_color[0] = 0.05f, s->render.world_color[1] = 0.06f, s->render.world_color[2] = 0.08f;
    s->render.world_strength = 1.0f;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.rt.bloom = 0;
    s->render.rt.final_frames = 64;
    s->render.engine = RENDER_ENGINE_REALTIME;
}

static void test_rt_linking(void) {
    printf("  -- light e shadow linking nos tres motores (A5)\n");
    static Scene s;
    int w = 320, h = 180;
    size_t px = (size_t)w * h;
    float* off = malloc(px * 12);
    float* on = malloc(px * 12);
    float* b = malloc(px * 12);
    // without linking, the Real-Time engine alone: what the linked image must differ from
    rt_build_linking(&s, w, h, false);
    bool ok = rt_render_final(&s, off, NULL);
    scene_clear(&s);
    rt_build_linking(&s, w, h, true);
    ok = ok && rt_render_final(&s, on, NULL);
    CHECK(ok, "rt: linking: render");
    if (ok) {
        double m0 = rt_mean(off, px), m1 = rt_mean(on, px);
        printf("  linking: tempo real sem linking %.4f, com linking %.4f (%.1f%%)\n", m0, m1, (m1 / m0 - 1.0) * 100.0);
        CHECK(m1 < m0 * 0.9, "rt: linking: the linked image is darker (the key lights only the cube): %.4f x %.4f", m1, m0);
    }
    test_rt_vs_path_tracer("linking", &s, 1024, 0.04, 0.05);
    // Render X against the path tracer on the same scene
    char err[256] = "";
    for (int e = 0; e < 2 && ok; e++) {
        s.render.samples = 1024;
        s.render.engine = e == 0 ? RENDER_ENGINE_RT : RENDER_ENGINE_X;
        GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
        CHECK(job != NULL, "rt: linking: %s (%s)", e == 0 ? "path tracer" : "Render X", err);
        if (!job) {
            ok = false;
            break;
        }
        gpu_render_wait(job);
        gpu_render_read(job, e == 0 ? b : off, NULL, NULL);
        gpu_render_free(job);
    }
    if (ok) {
        double mp = rt_mean(b, px), mx = rt_mean(off, px), mr = rt_mean(on, px);
        double be = rt_block_error(off, b, w, h, 8, 0.02);
        printf("  linking: path tracer %.4f, Render X %.4f (%.1f%%, blocos %.1f%%), tempo real %.4f (%.1f%%)\n", mp, mx,
               (mx / mp - 1.0) * 100.0, be * 100.0, mr, (mr / mp - 1.0) * 100.0);
        CHECK(fabs(mx - mp) < 0.04 * mp, "rt: linking: Render X mean within 4%% of the path tracer (%.1f%%)", (mx / mp - 1.0) * 100.0);
        CHECK(be < 0.05, "rt: linking: Render X 8x8 blocks within 5%% (%.1f%%)", be * 100.0);
    }
    s.render.engine = RENDER_ENGINE_REALTIME;
    scene_clear(&s);
    free(off);
    free(on);
    free(b);
}

static void test_rt_glass_shell(void);
static void test_rt_churn(void); // test_rt_churn.c

static void test_realtime_all(void) {
    printf("== Motor em tempo real ==\n");
    test_rt_file();
    if (!g_gpu_ok) {
        printf("  (sem GPU com ray tracing: pulado)\n");
        return;
    }
    rt_test_device();
    rt_wait_modules();
    const char* dyn = getenv("TLENDER_RT_DYN"); // one of the dynamic-scene tests alone (debugging)
    if (dyn) {
        if (strstr(dyn, "anim")) test_rt_animation(false), test_rt_animation(true);
        if (strstr(dyn, "edit")) test_rt_mesh_edit();
        if (strstr(dyn, "add")) test_rt_add_remove();
        if (strstr(dyn, "lights")) test_rt_lights();
        if (strstr(dyn, "linking")) test_rt_linking();
        if (strstr(dyn, "ghost")) test_rt_ghosting();
        if (strstr(dyn, "vt")) test_rt_virtual_textures();
        if (strstr(dyn, "plain")) test_rt_plain_final();
        if (strstr(dyn, "change")) test_rt_scene_change();
        if (strstr(dyn, "eye")) test_rt_glass_shell();
        if (strstr(dyn, "masked")) test_rt_masked_module();
        if (strstr(dyn, "churn")) test_rt_churn();
        if (strstr(dyn, "determinism")) // (repeated: TLENDER_RT_REPEAT times)
            for (int k = 0; k < (getenv("TLENDER_RT_REPEAT") ? atoi(getenv("TLENDER_RT_REPEAT")) : 1); k++) test_rt_determinism();
        if (strstr(dyn, "room")) {
            static Scene r;
            build_room_scene(&r, 256, 160);
            r.render.engine = RENDER_ENGINE_REALTIME;
            r.render.rt.bloom = 0;
            r.render.rt.final_frames = 96;
            r.render.max_bounces = r.render.diffuse_bounces = r.render.glossy_bounces = 12;
            test_rt_vs_path_tracer("room", &r, 2048, 0.04, 0.06);
            scene_clear(&r);
        }
        return;
    }
    static Scene s;
    rt_build_studio(&s, 320, 180);
    s.render.rt.final_frames = 64;
    test_rt_vs_path_tracer("studio", &s, 1024, 0.04, 0.05);
    scene_clear(&s);
    scene_init_empty(&s); // the World seen directly (an HDRI: hue by azimuth, a sun)
    scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, -40));
    add_camera(&s, v3(0, 0, 0), v3(TL_DEG2RAD(110.0f), 0, 0.6f), 18.0f);
    s.render.res_x = 256, s.render.res_y = 144, s.render.res_percent = 100;
    s.render.view_transform = VIEW_STANDARD;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 16;
    s.render.world_strength = 1.0f;
    world_env_path_init();
    world_env(&s, ENV_EQUIRECTANGULAR);
    test_rt_vs_path_tracer("sky", &s, 64, 0.02, 0.03);
    scene_clear(&s);
    rt_build_studio(&s, 320, 180); // lit by an HDRI World (its node program, and its light with MIS)
    world_env_path_init();
    world_env(&s, ENV_EQUIRECTANGULAR);
    s.render.rt.final_frames = 64;
    test_rt_vs_path_tracer("world", &s, 1024, 0.04, 0.06);
    scene_clear(&s);
    build_room_scene(&s, 256, 160);
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 96;
    s.render.max_bounces = s.render.diffuse_bounces = s.render.glossy_bounces = getenv("TLENDER_RT_BOUNCES") ? atoi(getenv("TLENDER_RT_BOUNCES")) : 12;
    test_rt_vs_path_tracer("room", &s, 2048, 0.04, 0.06);
    scene_clear(&s);
    test_rt_materials();
    test_rt_masked_module();
    test_rt_glass_shell();
    test_rt_determinism();
    test_rt_color_management();
    test_rt_scene_change();
    test_rt_animation(false);
    test_rt_animation(true);
    test_rt_mesh_edit();
    test_rt_add_remove();
    test_rt_churn();
    test_rt_lights();
    test_rt_linking();
    test_rt_ghosting();
    test_rt_virtual_textures();
    test_rt_plain_final();
}

// `tlender_tests bench-rt [frames]`: the heavy scene (1.59 M triangles) at 1080p, as the viewport (a camera that
// orbits, then still) and as a final render, and its image against the path tracer's 256 spp.
static int bench_rt(int frames) {
    static Scene s;
    build_heavy_scene(&s);
    s.render.engine = RENDER_ENGINE_REALTIME;
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    rt_test_device();
    rt_wait_modules();
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 1920, 1080, &cam);
    double t0 = tl_time_seconds();
    if (!v || !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    RtStats st;
    rt_view_stats(v, &st);
    printf("cena: %u triângulos, %u clusters, convertida e enviada em %.0f ms (render_scene_build %.0f, materiais %.0f, "
           "GPU %.0f)\n",
           st.triangles, st.clusters, st.scene_ms, st.scene_build_ms, st.scene_mat_ms, st.scene_gpu_ms);
    (void)t0;
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    for (int pass = 0; pass < 3; pass++) {
        // pass 0: orbiting (100% internal resolution), 1: orbiting at 67%, 2: still
        fp.internal_w = pass == 1 ? 1280 : 0;
        fp.internal_h = pass == 1 ? 720 : 0;
        for (int i = 0; i < 10; i++) rt_view_frame(v, &fp);
        rt_view_wait(v);
        double gsum = 0.0, psum[5] = { 0 };
        int gn = 0;
        double ts = tl_time_seconds();
        for (int i = 0; i < frames; i++) {
            if (pass < 2) {
                float a = 0.004f * (float)i;
                vec3 off = v3_sub(cam.pos, v3(0, 0, 0));
                fp.cam.pos = v3(off.x * cosf(a) - off.y * sinf(a), off.x * sinf(a) + off.y * cosf(a), off.z);
                fp.cam.fwd = v3_norm(v3_neg(fp.cam.pos));
                fp.cam.right = v3_norm(v3_cross(fp.cam.fwd, v3(0, 0, 1)));
                fp.cam.up = v3_cross(fp.cam.right, fp.cam.fwd);
            } else fp.cam = cam;
            rt_view_frame(v, &fp);
            rt_view_stats(v, &st);
            if (i >= 2 && st.gpu_ms > 0.0) {
                gsum += st.gpu_ms;
                for (int k = 0; k < 5; k++) psum[k] += st.pass_ms[k];
                gn++;
            }
        }
        rt_view_wait(v);
        double el = tl_time_seconds() - ts;
        const char* names[3] = { "câmera em órbita, 1920x1080", "câmera em órbita, interna 1280x720 + TSR", "câmera parada" };
        printf("BENCH tempo real %s: %.2f ms/quadro de GPU, %.1f FPS (%d quadros em %.2f s)\n", names[pass],
               gn ? gsum / gn : 0.0, frames / el, frames, el);
        if (gn)
            printf("      visibilidade %.2f, shading %.2f, cache + denoiser %.2f, TSR %.2f, pós %.2f ms\n", psum[0] / gn,
                   psum[1] / gn, psum[2] / gn, psum[3] / gn, psum[4] / gn);
    }
    rt_view_free(v);
    // final render against the path tracer
    s.render.rt.final_frames = 64;
    size_t px = 1920 * 1080;
    float* a = malloc(px * 12);
    float* b = malloc(px * 12);
    double trt = 0.0;
    rt_render_final(&s, a, &trt);
    s.render.engine = RENDER_ENGINE_RT;
    s.render.samples = 256;
    GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    if (job) {
        gpu_render_wait(job);
        RenderStatus pst;
        gpu_render_get_status(job, &pst);
        gpu_render_read(job, b, NULL, NULL);
        double ma = rt_mean(a, px), mb = rt_mean(b, px);
        printf("BENCH final 64 quadros: %.2f s; path tracer 256 spp: %.2f s; média %.4f x %.4f (%.1f%%), blocos 8x8 %.1f%%\n",
               trt, pst.elapsed, ma, mb, fabs(ma - mb) / mb * 100.0, rt_block_error(a, b, 1920, 1080, 8, 0.02) * 100.0);
        rt_save_png("rt_heavy_realtime.png", a, 1920, 1080);
        rt_save_png("rt_heavy_pathtracer.png", b, 1920, 1080);
        gpu_render_free(job);
    }
    free(a);
    free(b);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return 0;
}

// `tlender_tests bench-rt-anim <arquivo.tlend> [quadros]`: plays a file's animation (rigperf-scene, autorig-demo,
// anim-demo) as the Rendered viewport does with the Real-Time engine: each frame the animation, the evaluation, the
// engine's update of the scene (moves, deformations, lights; or a conversion) and a frame. A light circles the scene.
static int bench_rt_anim(const char* path, int frames) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    s.render.engine = RENDER_ENGINE_REALTIME;
    int light = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_LIGHT) light = i;
    if (light < 0) {
        light = scene_add_light(&s, v3(3, -3, 5));
        s.objects[light].light_power_w = 1500.0f;
    }
    rt_test_device();
    rt_wait_modules();
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    RenderCamera cam;
    int ci = render_find_camera(&s);
    if (ci >= 0) render_camera_from_scene(&s, ci, 1280, 720, &cam);
    else {
        memset(&cam, 0, sizeof cam);
        cam.width = 1280, cam.height = 720;
        cam.pos = v3(0, -9, 3);
        cam.fwd = v3_norm(v3(0, 9, -1.5f));
        cam.right = v3_norm(v3_cross(cam.fwd, v3(0, 0, 1)));
        cam.up = v3_cross(cam.right, cam.fwd);
        cam.half_h = tanf(0.4f);
        cam.half_w = cam.half_h * 1280.0f / 720.0f;
    }
    anim_evaluate_scene(&s, (float)s.frame_start);
    scene_evaluate(&s, -1);
    if (!v || !rt_view_set_scene(v, &s, &cam, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = s.render.rt;
    fp.view = render_color_view(&s.render);
    for (int i = 0; i < 8; i++) rt_view_frame(v, &fp);
    rt_view_wait(v);
    double t_eval = 0.0, t_sync = 0.0, t_frame = 0.0, worst = 0.0, gpu = 0.0, first = 0.0, psum[5] = { 0 };
    int rebuilds = 0, gn = 0;
    vec3 l0 = s.objects[light].loc;
    double t_start = tl_time_seconds();
    for (int k = 0; k < frames; k++) {
        int f = s.frame_start + k % (s.frame_end - s.frame_start + 1);
        double t0 = tl_time_seconds();
        anim_evaluate_scene(&s, (float)f);
        float a = 0.15f * (float)k;
        s.objects[light].loc = v3(l0.x * cosf(a) - l0.y * sinf(a), l0.x * sinf(a) + l0.y * cosf(a), l0.z);
        scene_evaluate(&s, -1);
        double t1 = tl_time_seconds();
        RtSyncInfo si;
        if (!rt_view_sync(v, &s, &cam, &si, err, sizeof err)) {
            printf("erro: %s\n", err);
            break;
        }
        rebuilds += si.rebuilt;
        double t2 = tl_time_seconds();
        rt_view_frame(v, &fp);
        double t3 = tl_time_seconds();
        RtStats st;
        rt_view_stats(v, &st);
        if (k >= 2 && st.gpu_ms > 0.0) {
            gpu += st.gpu_ms, gn++;
            for (int q = 0; q < 5; q++) psum[q] += st.pass_ms[q];
        }
        if (k == 0) { // the first: the skinning tables and the corners of the deformed meshes, once
            first = t3 - t1;
            t_start = tl_time_seconds();
            continue;
        }
        t_eval += t1 - t0;
        t_sync += t2 - t1;
        t_frame += t3 - t2;
        worst = fmax(worst, t3 - t1);
    }
    rt_view_wait(v);
    double el = tl_time_seconds() - t_start;
    RtStats st;
    rt_view_stats(v, &st);
    printf("BENCH tempo real animado (%s): %d quadros, %u triângulos; %.1f FPS no total; por quadro: animação + avaliação "
           "%.2f ms, atualização do motor %.2f ms, quadro (CPU) %.2f ms, GPU %.2f ms; pior quadro do motor %.1f ms (o 1º, que "
           "monta o skinning: %.1f ms); %d reconstruções\n",
           path, frames, st.triangles, (frames - 1) / el, t_eval / (frames - 1) * 1e3, t_sync / (frames - 1) * 1e3,
           t_frame / (frames - 1) * 1e3, gn ? gpu / gn : 0.0, worst * 1e3, first * 1e3, rebuilds);
    if (gn)
        printf("      GPU: cena e visibilidade %.2f, shading %.2f, cache + denoiser %.2f, TSR %.2f, pós %.2f ms\n", psum[0] / gn,
               psum[1] / gn, psum[2] / gn, psum[3] / gn, psum[4] / gn);
    rt_view_free(v);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return 0;
}

// `tlender_tests rt-dyn-scene <entrada.tlend> <saída.tlend> [luzes]`: a scene to try the moving scene in the app (an
// animated file, e.g. anim-demo's, with the Real-Time engine and `lights` colored point lights around it: MegaLights).
static int rt_dyn_scene(const char* in, const char* out, int lights) {
    static Scene s;
    static View3D v;
    char err[256] = "";
    if (!scene_load_file(&s, &v, in, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    s.render.engine = RENDER_ENGINE_REALTIME;
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < s.object_count; i++) {
        vec3 p = s.objects[i].loc;
        lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
        hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
    }
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    float r = fmaxf(2.0f, 0.6f * v3_len(v3_sub(hi, lo)));
    for (int k = 0; k < lights; k++) {
        float a = (float)k * 2.39996f, d = r * (0.5f + 0.5f * sqrtf((float)k / (float)(lights > 1 ? lights : 1)));
        int li = scene_add_light(&s, v3(c.x + d * cosf(a), c.y + d * sinf(a), c.z + 0.3f + 0.25f * (float)(k % 6)));
        s.objects[li].light_power_w = 80.0f;
        s.objects[li].light_radius = 0.05f;
        s.objects[li].light_color[0] = 0.5f + 0.5f * sinf(a), s.objects[li].light_color[1] = 0.5f + 0.5f * sinf(a + 2.1f);
        s.objects[li].light_color[2] = 0.5f + 0.5f * sinf(a + 4.2f);
    }
    scene_update_world(&s);
    bool ok = scene_save_file(&s, &v, out, err, sizeof err);
    printf(ok ? "cena gravada: %s (%d luzes)\n" : "erro: %s\n", ok ? out : err, lights);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// The input of a node by its Blender name, -1 when the type has none.
static int rt_sock(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

// A Principled material with these values.
static int rt_principled(Scene* s, const char* name, float r, float g, float b, float metallic, float rough, float trans) {
    int m = scene_add_material(s, name);
    NodeTree* t = s->materials[m].tree;
    int p = nodetree_surface_principled(t);
    if (p < 0) return m;
    Node* n = &t->nodes[p];
    int k = rt_sock(n->type, "Base Color");
    n->in[k][0] = r, n->in[k][1] = g, n->in[k][2] = b;
    n->in[rt_sock(n->type, "Metallic")][0] = metallic;
    n->in[rt_sock(n->type, "Roughness")][0] = rough;
    n->in[rt_sock(n->type, "Transmission Weight")][0] = trans;
    return m;
}

static void rt_slot(Scene* s, int obj, int mat) {
    s->objects[obj].slot_count = 1;
    s->objects[obj].mat_slots[0] = mat;
}

// An eye (the Foxy.tlend of 13/11): a diffuse iris under a cornea of slightly rough glass, lit by an HDRI World. What
// lights the iris comes through the glass: the radiance cache can't see it (0.25: the iris came out black in the
// Real-Time engine, amber in the path tracers). TLENDER_RT_DEBUG=11 renders it the 0.25 way, to compare.
static void test_rt_glass_shell(void) {
    static Scene s;
    scene_init_empty(&s);
    int iris = scene_add_uv_sphere(&s, 64, 32, 0.55f, v3(0, 0, 0));
    int cornea = scene_add_uv_sphere(&s, 64, 32, 0.8f, v3(0, 0, 0));
    rt_slot(&s, iris, rt_principled(&s, "Iris", 0.8f, 0.45f, 0.05f, 0.0f, 0.5f, 0.0f));
    int glass = rt_principled(&s, "Cornea", 1.0f, 1.0f, 1.0f, 0.0f, 0.08f, 1.0f);
    NodeTree* t = s.materials[glass].tree;
    for (int n = 0; n < t->node_count; n++)
        if (t->nodes[n].type == NODE_BSDF_PRINCIPLED) t->nodes[n].in[rt_sock(NODE_BSDF_PRINCIPLED, "IOR")][0] = 1.376f;
    rt_slot(&s, cornea, glass);
    mesh_set_smooth(&s.meshes[s.objects[iris].mesh], true);
    mesh_set_smooth(&s.meshes[s.objects[cornea].mesh], true);
    add_camera(&s, v3(0, -3.2f, 0.4f), v3(TL_DEG2RAD(83.0f), 0, 0), 50.0f);
    s.render.res_x = 160, s.render.res_y = 120, s.render.res_percent = 100;
    s.render.view_transform = VIEW_STANDARD;
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.rt.bloom = 0;
    s.render.rt.final_frames = 128;
    s.render.world_strength = 1.0f;
    s.render.max_bounces = s.render.transmission_bounces = s.render.glossy_bounces = s.render.diffuse_bounces = 12;
    world_env_path_init();
    world_env(&s, ENV_EQUIRECTANGULAR);
    scene_evaluate(&s, -1);
    test_rt_vs_path_tracer("eye", &s, 2048, 0.06, 0.10);
    scene_clear(&s);
}

// `tlender_tests rt-scene <arquivo.tlend>`: a scene to try the engine in the app (Rendered viewport with Real-Time
// selected): brick wall and cobblestones (node materials), gold, glass, a lava sphere, an area light and a sun.
static int rt_scene_file(const char* path) {
    static Scene s;
    rt_build_studio(&s, 1280, 720);
    s.render.view_transform = VIEW_AGX;
    s.render.rt.bloom = 1;
    rt_slot(&s, 0, scene_add_material_preset(&s, MATPRESET_COBBLESTONE));
    rt_slot(&s, 1, scene_add_material_preset(&s, MATPRESET_BRICK_WALL));
    rt_slot(&s, 2, rt_principled(&s, "Ouro", 1.0f, 0.78f, 0.34f, 1.0f, 0.22f, 0.0f));
    rt_slot(&s, 3, rt_principled(&s, "Vidro", 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f));
    mesh_set_smooth(&s.meshes[s.objects[3].mesh], true); // the studio sphere is faceted on purpose
    int lava = scene_add_uv_sphere(&s, 48, 24, 0.45f, v3(-0.2f, -1.6f, 0.45f));
    rt_slot(&s, lava, scene_add_material_preset(&s, MATPRESET_LAVA));
    int mirror = scene_add_uv_sphere(&s, 48, 24, 0.5f, v3(2.6f, 1.4f, 0.5f));
    rt_slot(&s, mirror, rt_principled(&s, "Cromo", 0.95f, 0.95f, 0.95f, 1.0f, 0.03f, 0.0f));
    mesh_set_smooth(&s.meshes[s.objects[lava].mesh], true);
    mesh_set_smooth(&s.meshes[s.objects[mirror].mesh], true);
    int area = scene_add_light(&s, v3(-2.5f, -1.0f, 3.0f));
    s.objects[area].light_type = LIGHT_AREA;
    s.objects[area].light_power_w = 300.0f;
    s.objects[area].light_size = 1.5f;
    s.objects[area].rot = v3(0.4f, -0.6f, 0.0f);
    int sun = scene_add_light(&s, v3(3, -3, 6));
    s.objects[sun].light_type = LIGHT_SUN;
    s.objects[sun].light_power_w = 2.5f;
    s.objects[sun].rot = v3(0.7f, 0.3f, 0.6f);
    s.render.world_color[0] = 0.25f, s.render.world_color[1] = 0.32f, s.render.world_color[2] = 0.45f;
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada: %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests rt-png <arquivo.tlend> [quadros]`: a final render of a file's scene with the engine, to look at.
static int rt_png(const char* path, int frames) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) return 1;
    rt_test_device();
    s.render.rt.final_frames = frames;
    if (getenv("TLENDER_RT_TRACE_ROUGH")) s.render.rt.trace_roughness = (float)atof(getenv("TLENDER_RT_TRACE_ROUGH"));
    if (getenv("TLENDER_RT_SPEC_BOUNCES")) s.render.rt.spec_bounces = atoi(getenv("TLENDER_RT_SPEC_BOUNCES"));
    if (getenv("TLENDER_RT_PNG_PCT")) s.render.res_percent = atoi(getenv("TLENDER_RT_PNG_PCT"));
    int w = s.render.res_x * s.render.res_percent / 100, h = s.render.res_y * s.render.res_percent / 100;
    float* c = malloc((size_t)w * h * 12);
    double t = 0.0;
    if (rt_render_final(&s, c, &t)) {
        uint8_t* rgba = malloc((size_t)w * h * 4);
        ColorView view = render_color_view(&s.render);
        cm_display_image_u8(&view, c, w, h, rgba, w, false);
        png_write_rgba("rt_scene.png", rgba, w, h);
        if (getenv("TLENDER_RT_PNG_PT")) { // the same scene by the path tracer (256 spp), to compare
            s.render.engine = RENDER_ENGINE_RT;
            s.render.samples = 256;
            GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
            if (!job) printf("path tracer: %s\n", err);
            if (job) {
                gpu_render_wait(job);
                gpu_render_read(job, c, NULL, NULL);
                gpu_render_free(job);
                cm_display_image_u8(&view, c, w, h, rgba, w, false);
                png_write_rgba("rt_scene_pt.png", rgba, w, h);
            }
        }
        free(rgba);
        printf("rt_scene.png: %dx%d, %d quadros em %.2f s\n", w, h, frames, t);
    }
    free(c);
    rt_device_release(&g_gpu);
    gpu_device_destroy(&g_gpu);
    return 0;
}
