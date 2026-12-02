// Camera tests: lens, sensor fit, shift, orthographic scale, clipping, the panoramas and depth of field against
// Cycles 5.1 (tools/cycles_camera.py: tests/data/camera/cycles_camera.json), the sharpness of the render (pixel
// filters, the denoiser's prefilter, the render window's display), the focus helpers of the viewport and the files.
// Included by test_core.c (shares CHECK, wait_render, the JSON reader, the GPU device and the shading helpers).
#include "camera.h"
#include "camera_view.h"

#define CAM_W 96
#define CAM_H 64

static void cam_quad(Scene* s, const char* name, const vec3 v[4], int mat) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i < 4; i++) mesh_add_vert(m, v[i]);
    uint32_t f[4] = { 0, 1, 2, 3 };
    static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    mesh_add_face_uv(m, f, uv, 4);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    o->mesh = mi;
    object_set_material(o, mat);
}

static int cam_checker_mat(Scene* s, const char* name, const float c1[3], const float c2[3], float scale) {
    int m = mat_new(s, name);
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), ck = nadd(t, NODE_TEX_CHECKER);
    t->nodes[em].in[1][0] = 1.0f;
    nset(t, ck, 1, c1[0], c1[1], c1[2]);
    nset(t, ck, 2, c2[0], c2[1], c2[2]);
    t->nodes[ck].in[3][0] = scale;
    nlink(t, ck, 0, em, 0);
    nlink(t, em, 0, o, 0);
    return m;
}

// The camera of every scene: at the origin, looking along +Y (Blender's rotation (90, 0, 0)).
static int cam_add_camera(Scene* s) {
    int ci = scene_add_camera(s, v3(0, 0, 0), v3(TL_PI * 0.5f, 0, 0));
    s->active = ci;
    return ci;
}

static void cam_base_scene(Scene* s) {
    empty_scene(s);
    s->render.res_x = CAM_W;
    s->render.res_y = CAM_H;
    s->render.res_percent = 100;
    s->render.denoise = 0;
    s->render.view_transform = VIEW_STANDARD;
    s->render.filter_type = PIXEL_FILTER_BLACKMAN_HARRIS;
    s->render.filter_width = 1.5f;
}

// tools/cycles_camera.py "edge": an emissive half plane at y = 5 whose edge passes through the center tilted 5 degrees.
static int cam_edge_scene(Scene* s) {
    cam_base_scene(s);
    float a = 5.0f * TL_PI / 180.0f;
    vec3 e = v3(sinf(a), 0, cosf(a)), n = v3(cosf(a), 0, -sinf(a));
    vec3 p[4];
    float ts[4][2] = { { -10, 0 }, { 10, 0 }, { 10, 10 }, { -10, 10 } };
    for (int i = 0; i < 4; i++) p[i] = v3_add(v3(0, 5, 0), v3_add(v3_scale(e, ts[i][0]), v3_scale(n, ts[i][1])));
    static const float white[3] = { 1, 1, 1 };
    cam_quad(s, "Edge", p, cam_checker_mat(s, "White", white, white, 1.0f));
    int ci = cam_add_camera(s);
    s->objects[ci].cam.type = CAM_ORTHO;
    s->objects[ci].cam.ortho_scale = 2.0f;
    return ci;
}

// tools/cycles_camera.py "tex": a diffuse plane with checker.png (Closest) at y = 4 lit by a sun, 50 mm camera.
static void cam_tex_scene(Scene* s) {
    cam_base_scene(s);
    int m = mat_new(s, "Tex");
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), b = nadd(t, NODE_BSDF_PRINCIPLED), im = nadd(t, NODE_TEX_IMAGE);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s/tests/data/camera/checker.png", TLENDER_SOURCE_DIR);
    t->nodes[im].prop[0] = IMAGE_INTERP_CLOSEST;
    t->nodes[b].in[2][0] = 1.0f; // Roughness
    nlink(t, im, 0, b, 0);
    nlink(t, b, 0, o, 0);
    vec3 p[4] = { v3(-1.5f, 4, -1), v3(1.5f, 4, -1), v3(1.5f, 4, 1), v3(-1.5f, 4, 1) };
    cam_quad(s, "Plane", p, m);
    int li = scene_add_light_type(s, v3(0, 0, 0), LIGHT_SUN);
    s->objects[li].light_power_w = 3.0f;
    s->objects[li].rot = v3(80.0f * TL_PI / 180.0f, 0, 20.0f * TL_PI / 180.0f);
    cam_add_camera(s);
}

// tools/cycles_camera.py "cam": a room of six emissive checker walls (+-15 m) and three checker cards at 2, 5, 12 m.
static int cam_room_scene(Scene* s) {
    cam_base_scene(s);
    static const float cols[6][3] = { { 0.9f, 0.3f, 0.2f }, { 0.2f, 0.8f, 0.3f }, { 0.25f, 0.35f, 0.9f },
                                      { 0.85f, 0.8f, 0.2f }, { 0.8f, 0.3f, 0.8f }, { 0.3f, 0.8f, 0.85f } };
    static const int axis[6] = { 1, 1, 0, 0, 2, 2 };
    static const float sign[6] = { 15, -15, 15, -15, 15, -15 };
    for (int i = 0; i < 6; i++) {
        float c2[3] = { cols[i][0] * 0.2f, cols[i][1] * 0.2f, cols[i][2] * 0.2f };
        char name[16];
        snprintf(name, sizeof name, "Wall%d", i);
        int mat = cam_checker_mat(s, name, cols[i], c2, 6.0f);
        float k = sign[i], q = 15.0f;
        vec3 v[4];
        if (axis[i] == 1) {
            v[0] = v3(-q, k, -q), v[1] = v3(q, k, -q), v[2] = v3(q, k, q), v[3] = v3(-q, k, q);
        } else if (axis[i] == 0) {
            v[0] = v3(k, -q, -q), v[1] = v3(k, q, -q), v[2] = v3(k, q, q), v[3] = v3(k, -q, q);
        } else {
            v[0] = v3(-q, -q, k), v[1] = v3(q, -q, k), v[2] = v3(q, q, k), v[3] = v3(-q, q, k);
        }
        cam_quad(s, name, v, mat);
    }
    static const struct { const char* name; float cx, y, cz, half, scale, c1[3], c2[3]; } cards[3] = {
        { "Near", -0.7f, 2.0f, 0.2f, 0.5f, 5.0f, { 1.0f, 0.9f, 0.2f }, { 0.1f, 0.05f, 0.0f } },
        { "Mid", 0.0f, 5.0f, 0.0f, 1.0f, 8.0f, { 0.9f, 0.9f, 0.9f }, { 0.05f, 0.05f, 0.05f } },
        { "Far", 2.0f, 12.0f, -1.0f, 2.0f, 8.0f, { 0.2f, 0.9f, 1.0f }, { 0.0f, 0.05f, 0.1f } },
    };
    for (int i = 0; i < 3; i++) {
        float x = cards[i].cx, y = cards[i].y, z = cards[i].cz, h = cards[i].half;
        vec3 v[4] = { v3(x - h, y, z - h), v3(x + h, y, z - h), v3(x + h, y, z + h), v3(x - h, y, z + h) };
        cam_quad(s, cards[i].name, v, cam_checker_mat(s, cards[i].name, cards[i].c1, cards[i].c2, cards[i].scale));
    }
    Object* f = scene_new_object(s, OBJ_EMPTY, "Focus", v3(1.0f, 12.0f, 0.5f));
    (void)f;
    return cam_add_camera(s);
}

// The camera settings of a reference configuration (its "cam" dict: Blender's RNA names and enum identifiers).
static void cam_settings_from_json(Object* o, const JV* p) {
    CameraSettings* c = &o->cam;
    const char* type = jstr(jget(p, "type"));
    c->type = strcmp(type, "ORTHO") == 0 ? CAM_ORTHO : strcmp(type, "PANO") == 0 ? CAM_PANO : CAM_PERSP;
    o->cam_lens_mm = (float)jnum(jget(p, "lens"), 50.0);
    c->sensor_w = (float)jnum(jget(p, "sensor_width"), 36.0);
    c->sensor_h = (float)jnum(jget(p, "sensor_height"), 24.0);
    const char* fit = jstr(jget(p, "sensor_fit"));
    c->sensor_fit = strcmp(fit, "HORIZONTAL") == 0 ? CAM_FIT_HORIZONTAL : strcmp(fit, "VERTICAL") == 0 ? CAM_FIT_VERTICAL : CAM_FIT_AUTO;
    c->shift_x = (float)jnum(jget(p, "shift_x"), 0.0);
    c->shift_y = (float)jnum(jget(p, "shift_y"), 0.0);
    c->ortho_scale = (float)jnum(jget(p, "ortho_scale"), 6.0);
    c->clip_start = (float)jnum(jget(p, "clip_start"), 0.1);
    c->clip_end = (float)jnum(jget(p, "clip_end"), 1000.0);
    const char* pano = jstr(jget(p, "panorama_type"));
    c->pano_type = strcmp(pano, "FISHEYE_EQUIDISTANT") == 0 ? CAM_PANO_FISHEYE_EQUIDISTANT
                   : strcmp(pano, "FISHEYE_EQUISOLID") == 0 ? CAM_PANO_FISHEYE_EQUISOLID
                   : strcmp(pano, "MIRRORBALL") == 0       ? CAM_PANO_MIRRORBALL
                                                          : CAM_PANO_EQUIRECT;
    c->fisheye_fov = (float)jnum(jget(p, "fisheye_fov"), TL_PI);
    c->fisheye_lens = (float)jnum(jget(p, "fisheye_lens"), 10.5);
    c->lat_min = (float)jnum(jget(p, "latitude_min"), -0.5 * TL_PI);
    c->lat_max = (float)jnum(jget(p, "latitude_max"), 0.5 * TL_PI);
    c->lon_min = (float)jnum(jget(p, "longitude_min"), -TL_PI);
    c->lon_max = (float)jnum(jget(p, "longitude_max"), TL_PI);
    c->use_dof = jnum(jget(p, "use_dof"), 0) != 0;
    c->focus_distance = (float)jnum(jget(p, "focus_distance"), 10.0);
    snprintf(c->focus_object, sizeof c->focus_object, "%s", jstr(jget(p, "focus_object")));
    c->fstop = (float)jnum(jget(p, "aperture_fstop"), 2.8);
    c->blades = (int)jnum(jget(p, "aperture_blades"), 0);
    c->blade_rotation = (float)jnum(jget(p, "aperture_rotation"), 0.0);
    c->aperture_ratio = (float)jnum(jget(p, "aperture_ratio"), 1.0);
}

static int cam_filter_of(const char* name) {
    return strcmp(name, "BOX") == 0 ? PIXEL_FILTER_BOX : strcmp(name, "GAUSSIAN") == 0 ? PIXEL_FILTER_GAUSSIAN : PIXEL_FILTER_BLACKMAN_HARRIS;
}

// Luminance of a render through the scene camera, rows from the top (as the reference).
static float* cam_render_lum(Scene* s, int spp, bool gpu, bool denoise) {
    char err[256] = "";
    int w = s->render.res_x, h = s->render.res_y, n = w * h;
    float* rgb = malloc(sizeof(float) * 3 * (size_t)n);
    float* alb = denoise ? malloc(sizeof(float) * 3 * (size_t)n) : NULL;
    float* nrm = denoise ? malloc(sizeof(float) * 3 * (size_t)n) : NULL;
    bool ok = false;
    if (!gpu) {
        RenderJob* job = render_start_ex(s, NULL, spp, 0, err, sizeof err);
        CHECK(job != NULL, "render CPU: %s", err);
        if (job) {
            RenderStatus st;
            wait_render(job, &st);
            render_read(job, rgb, alb, nrm);
            render_free(job);
            ok = true;
        }
    } else if (g_gpu_ok) {
        GpuRenderJob* job = gpu_render_start_ex(&g_gpu, s, NULL, spp, err, sizeof err);
        CHECK(job != NULL, "render GPU: %s", err);
        if (job) {
            gpu_render_wait(job);
            gpu_render_read(job, rgb, alb, nrm);
            gpu_render_free(job);
            ok = true;
        }
    }
    if (ok && denoise) {
        float* out = malloc(sizeof(float) * 3 * (size_t)n);
        if (denoise_image_ex(rgb, alb, nrm, out, w, h, s->render.denoise_prefilter, err, sizeof err))
            memcpy(rgb, out, sizeof(float) * 3 * (size_t)n);
        else CHECK(false, "denoiser: %s", err);
        free(out);
    }
    free(alb);
    free(nrm);
    if (!ok) return free(rgb), NULL;
    float* lum = malloc(sizeof(float) * (size_t)n);
    for (int i = 0; i < n; i++) lum[i] = 0.2126f * rgb[i * 3] + 0.7152f * rgb[i * 3 + 1] + 0.0722f * rgb[i * 3 + 2];
    free(rgb);
    return lum;
}

static float* cam_ref_lum(const JV* cfg, int n) {
    const JV* lum = jget(cfg, "lum");
    if (jlen(lum) != n) return NULL;
    float* out = malloc(sizeof(float) * (size_t)n);
    for (int i = 0; i < n; i++) out[i] = (float)jnum(jat(lum, i), 0.0);
    return out;
}

static float cam_mean(const float* l, int n) {
    double s = 0.0;
    for (int i = 0; i < n; i++) s += l[i];
    return n ? (float)(s / n) : 0.0f;
}

// The 10-90 % rise of the slanted edge (pixels): the edge spread function from every pixel's signed distance to the
// edge line (through the image center, tilted 5 degrees from vertical, lit to the right), in bins of 1/8 px.
static float cam_edge_rise(const float* lum, int w, int h) {
    enum { BINS = 96 };
    double sum[BINS] = { 0 }, cnt[BINS] = { 0 };
    float a = 5.0f * TL_PI / 180.0f, nx = cosf(a), ny = sinf(a);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float d = ((float)x + 0.5f - 0.5f * (float)w) * nx + ((float)y + 0.5f - 0.5f * (float)h) * ny;
            int b = (int)floorf(d * 8.0f) + BINS / 2;
            if (b < 0 || b >= BINS) continue;
            sum[b] += lum[y * w + x];
            cnt[b] += 1.0;
        }
    float esf[BINS];
    for (int b = 0; b < BINS; b++) esf[b] = cnt[b] > 0 ? (float)(sum[b] / cnt[b]) : (b < BINS / 2 ? 0.0f : 1.0f);
    float d10 = 0.0f, d90 = 0.0f;
    bool f10 = false, f90 = false;
    for (int b = 1; b < BINS; b++) {
        float v0 = esf[b - 1], v1 = esf[b];
        float x0 = ((float)(b - 1 - BINS / 2) + 0.5f) / 8.0f;
        if (!f10 && v0 < 0.1f && v1 >= 0.1f) {
            d10 = x0 + (0.1f - v0) / (v1 - v0) / 8.0f;
            f10 = true;
        }
        if (!f90 && v0 < 0.9f && v1 >= 0.9f) {
            d90 = x0 + (0.9f - v0) / (v1 - v0) / 8.0f;
            f90 = true;
        }
    }
    return f10 && f90 ? d90 - d10 : -1.0f;
}

// Sharpness of an image: the mean absolute difference between horizontal and vertical neighbors, over the mean.
static float cam_acutance(const float* lum, int w, int h) {
    double s = 0.0;
    int n = 0;
    for (int y = 0; y < h - 1; y++)
        for (int x = 0; x < w - 1; x++) {
            s += fabsf(lum[y * w + x + 1] - lum[y * w + x]) + fabsf(lum[(y + 1) * w + x] - lum[y * w + x]);
            n += 2;
        }
    float m = cam_mean(lum, w * h);
    return n && m > 0.0f ? (float)(s / n) / m : 0.0f;
}

// Side by side (Tlender left, Cycles right) as a PNG in the current folder, when TLENDER_CAMERA_PNG is set.
static void cam_write_pair(const char* name, const float* a, const float* b, int w, int h) {
    if (!getenv("TLENDER_CAMERA_PNG")) return;
    uint8_t* px = malloc((size_t)w * 2 * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < 2 * w; x++) {
            const float* src = x < w ? a : b;
            float v = src ? src[y * w + (x % w)] : 0.0f;
            v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(fminf(v, 1.0f), 1.0f / 2.4f) - 0.055f;
            uint8_t c = (uint8_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 255.0f + 0.5f);
            uint8_t* p = px + ((size_t)y * w * 2 + x) * 4;
            p[0] = p[1] = p[2] = c;
            p[3] = 255;
        }
    char path[300];
    snprintf(path, sizeof path, "camera_%s.png", name);
    png_write_rgba(path, px, w * 2, h);
    free(px);
}

static void test_camera_sharpness(const JV* ref) {
    printf("câmera: nitidez da borda inclinada contra o Cycles 5.1 (filtros de pixel, Ray Tracing e Render X)\n");
    static Scene s;
    cam_edge_scene(&s);
    int n = CAM_W * CAM_H;
    for (int c = 0; c < jlen(jget(ref, "configs")); c++) {
        const JV* cfg = jat(jget(ref, "configs"), c);
        if (strcmp(jstr(jget(cfg, "group")), "edge") != 0) continue;
        float* rl = cam_ref_lum(cfg, n);
        if (!rl) continue;
        s.render.filter_type = cam_filter_of(jstr(jget(cfg, "filter")));
        s.render.filter_width = (float)jnum(jget(cfg, "filter_width"), 1.5);
        float rr = cam_edge_rise(rl, CAM_W, CAM_H);
        for (int dev = 0; dev < 3; dev++) { // CPU, GPU, Render X (CPU)
            s.render.engine = dev == 2 ? RENDER_ENGINE_X : RENDER_ENGINE_RT;
            s.render.x_threshold = 0.0f;
            float* tl = cam_render_lum(&s, 256, dev == 1, false);
            if (!tl) continue;
            float tr = cam_edge_rise(tl, CAM_W, CAM_H);
            const char* dn = dev == 0 ? "CPU" : dev == 1 ? "GPU" : "Render X";
            printf("  %s %s: subida 10-90%% %.3f px (Cycles %.3f px)\n", dn, jstr(jget(cfg, "name")), tr, rr);
            CHECK(fabsf(tr - rr) < 0.05f * rr + 0.02f, "%s %s: borda como a do Cycles (%.3f x %.3f px)", dn,
                  jstr(jget(cfg, "name")), tr, rr);
            if (dev == 0) cam_write_pair(jstr(jget(cfg, "name")), tl, rl, CAM_W, CAM_H);
            free(tl);
        }
        free(rl);
    }
    s.render.engine = RENDER_ENGINE_RT;
    scene_clear(&s);
}

static void test_camera_denoise(const JV* ref) {
    printf("câmera: textura sem e com o denoiser (pré-filtro das guias) contra o Cycles 5.1\n");
    static Scene s;
    cam_tex_scene(&s);
    int n = CAM_W * CAM_H;
    for (int c = 0; c < jlen(jget(ref, "configs")); c++) {
        const JV* cfg = jat(jget(ref, "configs"), c);
        if (strcmp(jstr(jget(cfg, "group")), "tex") != 0) continue;
        float* rl = cam_ref_lum(cfg, n);
        if (!rl) continue;
        bool dn = jnum(jget(cfg, "denoise"), 0) != 0;
        const char* pf = jstr(jget(cfg, "prefilter"));
        s.render.denoise_prefilter = strcmp(pf, "FAST") == 0 ? DENOISE_PREFILTER_FAST
                                     : strcmp(pf, "NONE") == 0 ? DENOISE_PREFILTER_NONE
                                                               : DENOISE_PREFILTER_ACCURATE;
        float* tl = cam_render_lum(&s, 16, g_gpu_ok, dn);
        if (tl) {
            float ta = cam_acutance(tl, CAM_W, CAM_H), ra = cam_acutance(rl, CAM_W, CAM_H);
            float tm = cam_mean(tl, n), rm = cam_mean(rl, n);
            printf("  %s: acutância %.4f (Cycles %.4f), média %.4f (Cycles %.4f)\n", jstr(jget(cfg, "name")), ta, ra, tm, rm);
            CHECK(fabsf(tm - rm) < 0.05f * rm, "%s: brilho como o do Cycles", jstr(jget(cfg, "name")));
            if (dn) CHECK(ta > 0.92f * ra, "%s: a textura não fica mais borrada que no Cycles (%.4f x %.4f)", jstr(jget(cfg, "name")), ta, ra);
            cam_write_pair(jstr(jget(cfg, "name")), tl, rl, CAM_W, CAM_H);
            free(tl);
        }
        free(rl);
    }
    scene_clear(&s);
}

static void test_camera_cycles(const JV* ref) {
    printf("câmera: lente, sensor, deslocamento, ortográfica, recorte, panorâmicas e DOF contra o Cycles 5.1\n");
    static Scene s;
    int ci = cam_room_scene(&s);
    int n = CAM_W * CAM_H;
    for (int c = 0; c < jlen(jget(ref, "configs")); c++) {
        const JV* cfg = jat(jget(ref, "configs"), c);
        if (strcmp(jstr(jget(cfg, "group")), "cam") != 0) continue;
        float* rl = cam_ref_lum(cfg, n);
        if (!rl) continue;
        const char* name = jstr(jget(cfg, "name"));
        Object* co = &s.objects[ci];
        camera_settings_default(&co->cam);
        cam_settings_from_json(co, jget(cfg, "cam"));
        scene_evaluate(&s, -1);
        bool dof = co->cam.use_dof;
        double total = 0.0;
        for (int i = 0; i < n; i++) total += rl[i];
        for (int dev = 0; dev < 2; dev++) {
            float* tl = cam_render_lum(&s, dof ? 512 : 64, dev == 1, false);
            if (!tl) continue;
            double diff = 0.0, sum = 0.0;
            for (int i = 0; i < n; i++) {
                sum += tl[i];
                diff += fabs(tl[i] - rl[i]);
            }
            printf("  %s %s: energia %.1f (Cycles %.1f), diferença média %.2f%%\n", dev ? "GPU" : "CPU", name, sum, total,
                   100.0 * diff / total);
            CHECK(fabs(sum - total) < 0.03 * total, "%s %s: energia dentro de 3%% do Cycles", dev ? "GPU" : "CPU", name);
            CHECK(diff < 0.04 * total, "%s %s: imagem como a do Cycles (%.2f%%)", dev ? "GPU" : "CPU", name,
                  100.0 * diff / total);
            if (dev == 0) cam_write_pair(name, tl, rl, CAM_W, CAM_H);
            free(tl);
        }
        free(rl);
    }
    scene_clear(&s);
}

// camera.h's math against Blender's formulas.
static void test_camera_math(void) {
    printf("câmera: sensor, ajuste, deslocamento, janela, limites da profundidade de campo\n");
    CameraSettings c;
    camera_settings_default(&c);
    CameraView v;
    camera_view_params(&c, 50.0f, 1920, 1080, &v);
    CHECK(fabsf(v.half_w - 0.36f) < 1e-6f && fabsf(v.half_h - 0.36f * 1080.0f / 1920.0f) < 1e-6f, "50 mm, 36 mm: meia largura 0,36");
    camera_view_params(&c, 50.0f, 1080, 1920, &v);
    CHECK(fabsf(v.half_h - 0.36f) < 1e-6f, "Auto num quadro em pé: a altura usa a largura do sensor (Blender)");
    c.sensor_fit = CAM_FIT_VERTICAL;
    camera_view_params(&c, 50.0f, 1920, 1080, &v);
    CHECK(fabsf(v.half_h - 0.24f) < 1e-6f, "Vertical: a altura do sensor");
    c.sensor_fit = CAM_FIT_AUTO;
    c.shift_x = 0.25f;
    camera_view_params(&c, 50.0f, 1920, 1080, &v);
    CHECK(fabsf(v.off_x - 0.25f * 0.72f) < 1e-6f, "deslocamento X = fração da largura");
    float before = v.half_w, off = v.off_x;
    camera_view_window(&v, -1, -1, 1, 1);
    CHECK(v.half_w == before && v.off_x == off, "janela [-1, 1] não muda nada");
    camera_view_window(&v, 0, -1, 1, 1);
    CHECK(fabsf(v.half_w - before * 0.5f) < 1e-6f && fabsf(v.off_x - (off + before * 0.5f)) < 1e-6f, "janela da metade direita");
    c.shift_x = 0.0f;
    c.type = CAM_ORTHO;
    c.ortho_scale = 8.0f;
    camera_view_params(&c, 50.0f, 800, 400, &v);
    CHECK(fabsf(v.half_w - 4.0f) < 1e-6f && fabsf(v.half_h - 2.0f) < 1e-6f, "ortográfica: escala no lado ajustado");
    camera_settings_default(&c);
    c.use_dof = true;
    c.fstop = 2.0f;
    CHECK(fabsf(camera_aperture_radius(&c, 50.0f) - 0.0125f) < 1e-7f, "abertura = lente / (2 f-stop) (Cycles)");
    CHECK(fabsf(camera_coc_mm(&c) - 0.03f) < 0.001f, "círculo de confusão de 36 x 24 = 0,03 mm");
    float nr, fr;
    camera_dof_limits(&c, 50.0f, 5.0f, &nr, &fr);
    printf("  50 mm f/2 foco 5 m: de %.3f a %.3f m\n", nr, fr);
    CHECK(nr < 5.0f && fr > 5.0f && nr > 4.0f && fr < 6.5f, "limites em volta do foco");
    CHECK(fabsf(camera_blur_mm(&c, 50.0f, 5.0f, nr) - camera_coc_mm(&c)) < 0.002f &&
              fabsf(camera_blur_mm(&c, 50.0f, 5.0f, fr) - camera_coc_mm(&c)) < 0.002f,
          "o desfoque nos limites é o círculo aceitável");
    CHECK(camera_blur_mm(&c, 50.0f, 5.0f, 5.0f) < 1e-6f, "sem desfoque no foco");
    camera_dof_limits(&c, 50.0f, 100.0f, &nr, &fr);
    CHECK(isinf(fr), "além da hiperfocal o limite de longe é o infinito");
    CHECK(camera_preset_count() > 20 && camera_preset_find(36, 24) == 0 && camera_preset_find(23.6f, 15.6f) == 1,
          "predefinições de sensores (as do Blender)");
    // panoramic directions: the center of every projection looks forward
    camera_settings_default(&c);
    c.type = CAM_PANO;
    for (int p = 0; p < CAM_PANO_COUNT; p++) {
        c.pano_type = p;
        camera_view_params(&c, 50.0f, 200, 100, &v);
        vec3 d;
        bool ok = camera_pano_direction(&v, v.off_x, v.off_y, &d);
        CHECK(ok && d.z > 0.999f, "panorâmica %d: o centro olha para a frente", p);
    }
    char txt[1024];
    camera_settings_default(&c);
    c.type = CAM_PANO, c.pano_type = CAM_PANO_FISHEYE_EQUISOLID, c.shift_y = -0.3f, c.use_dof = true, c.blades = 7;
    c.guides = CAM_GUIDE_THIRDS | CAM_GUIDE_GOLDEN, c.aperture_ratio = 1.7f;
    camera_settings_write(&c, txt, sizeof txt);
    CameraSettings d;
    camera_settings_default(&d);
    camera_settings_parse(&d, txt);
    CHECK(memcmp(&c, &d, sizeof c) == 0, "texto das configurações ida e volta");
}

// The focus object, the focus plane and the view helpers (camera_view.h).
static void test_camera_scene(void) {
    printf("câmera: objeto de foco, plano de foco, conta-gotas, exibição da janela de render\n");
    static Scene s;
    empty_scene(&s);
    int ci = cam_add_camera(&s);
    Object* tgt = scene_new_object(&s, OBJ_EMPTY, "Alvo", v3(3.0f, 7.0f, 1.0f));
    (void)tgt;
    Object* co = &s.objects[ci];
    co->cam.focus_distance = 4.0f;
    CHECK(fabsf(scene_camera_focus(&s, co) - 4.0f) < 1e-6f, "sem objeto: a distância");
    snprintf(co->cam.focus_object, sizeof co->cam.focus_object, "Alvo");
    CHECK(fabsf(scene_camera_focus(&s, co) - 7.0f) < 1e-4f, "objeto de foco: a distância ao longo do eixo da câmera");
    scene_rename_object(&s, s.object_count - 1, "Alvo novo");
    CHECK(strcmp(co->cam.focus_object, "Alvo novo") == 0, "renomear o objeto leva o foco junto");
    scene_select_only(&s, s.object_count - 1);
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    co = &s.objects[ci];
    CHECK(co->cam.focus_object[0] == 0, "excluir o objeto volta para a distância");
    // focus plane corners: at the focus distance, the frame's size there
    co->cam.focus_distance = 5.0f;
    vec3 q[4];
    camera_plane_corners(&s, ci, 1920, 1080, 5.0f, q);
    CHECK(fabsf(q[0].y - 5.0f) < 1e-4f && fabsf(q[2].x - 0.36f * 5.0f) < 1e-3f, "plano de foco na distância, do tamanho do quadro");
    // render window: the image lands on whole pixels, the zoom keeps pixels square
    RenderDisplay rd = render_display_fit(1920, 1080, 1000.5f, 700.25f, 13.5f, 40.75f, 0.0f, 0.0f, 0.0f);
    CHECK(rd.x == floorf(rd.x) && rd.y == floorf(rd.y), "janela de render: a imagem começa num pixel inteiro");
    CHECK(rd.zoom <= 1000.5f / 1920.0f + 1e-6f, "janela de render: ajustada");
    rd = render_display_fit(400, 300, 1000, 800, 0, 0, 1.0f, 0.0f, 0.0f);
    CHECK(rd.zoom == 1.0f && rd.nearest && rd.w == 400.0f, "janela de render 1:1: filtro do pixel mais próximo");
    rd = render_display_fit(400, 300, 1000, 800, 0, 0, 0.0f, 0.0f, 0.0f);
    CHECK(rd.zoom == 2.0f && rd.nearest, "janela de render: ampliação inteira ao ajustar");
    rd = render_display_fit(4000, 3000, 1000, 800, 0, 0, 0.0f, 0.0f, 0.0f);
    CHECK(rd.zoom < 1.0f && !rd.nearest, "janela de render: redução filtrada (mipmaps)");
    CHECK(s.render.res_percent == 100, "resolução padrão a 100%% (como o Blender)");
    scene_clear(&s);
}

// The value of a key in a camera_blend_ref.py text file ("CamPersp dof ..."): the words after the key.
static bool cam_ref_line(const char* txt_path, const char* key, char* out, size_t cap) {
    FILE* f = fopen(txt_path, "r");
    if (!f) return false;
    char line[512];
    size_t kl = strlen(key);
    bool found = false;
    while (fgets(line, sizeof line, f))
        if (strncmp(line, key, kl) == 0 && line[kl] == ' ') {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, cap, "%s", line + kl + 1);
            found = true;
            break;
        }
    fclose(f);
    return found;
}

static int cam_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// The scene of tools/camera_blend_ref.py against its text file (what Blender's RNA shows).
static void cam_check_blend_scene(const Scene* s, const char* txt, const char* tag) {
    static const char* const types[3] = { "PERSP", "ORTHO", "PANO" }, *const fits[3] = { "AUTO", "HORIZONTAL", "VERTICAL" };
    static const char* const panos[4] = { "EQUIRECTANGULAR", "FISHEYE_EQUIDISTANT", "FISHEYE_EQUISOLID", "MIRRORBALL" };
    static const char* const names[3] = { "CamPersp", "CamOrtho", "CamFish" };
    for (int k = 0; k < 3; k++) {
        int ci = cam_obj(s, names[k]);
        CHECK(ci >= 0 && s->objects[ci].type == OBJ_CAMERA, "%s: câmera %s", tag, names[k]);
        if (ci < 0) continue;
        const Object* o = &s->objects[ci];
        const CameraSettings* c = &o->cam;
        char key[64], want[256], got[256];
        snprintf(key, sizeof key, "%s type", names[k]);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, types[c->type]) == 0, "%s %s: tipo %s", tag, names[k], want);
        snprintf(key, sizeof key, "%s lens", names[k]);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(fabsf((float)atof(want) - o->cam_lens_mm) < 1e-3f, "%s %s: lente", tag, names[k]);
        snprintf(key, sizeof key, "%s sensor", names[k]);
        snprintf(got, sizeof got, "%.4f %.4f %s", c->sensor_w, c->sensor_h, fits[c->sensor_fit]);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: sensor %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s shift", names[k]);
        snprintf(got, sizeof got, "%.4f %.4f", c->shift_x, c->shift_y);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: deslocamento %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s clip", names[k]);
        snprintf(got, sizeof got, "%.4f %.4f", c->clip_start, c->clip_end);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: recorte %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s ortho", names[k]);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(fabsf((float)atof(want) - c->ortho_scale) < 1e-3f, "%s %s: escala ortográfica", tag, names[k]);
        snprintf(key, sizeof key, "%s dof", names[k]);
        snprintf(got, sizeof got, "%d %.4f %.4f %d %.4f %.4f %s", c->use_dof ? 1 : 0, c->focus_distance, c->fstop, c->blades,
                 c->blade_rotation, c->aperture_ratio, c->focus_object[0] ? c->focus_object : "-");
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: DOF %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s display", names[k]);
        snprintf(got, sizeof got, "%.4f %d %d %d %d %.4f", c->display_size, (c->flags & CAM_SHOW_LIMITS) ? 1 : 0,
                 (c->flags & CAM_SHOW_NAME) ? 1 : 0, (c->flags & CAM_SHOW_PASSEPARTOUT) ? 1 : 0, (c->flags & CAM_SHOW_SAFE) ? 1 : 0,
                 c->passepartout_alpha);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: exibição %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s guides", names[k]);
        snprintf(got, sizeof got, "%d %d %d %d", (c->guides & CAM_GUIDE_THIRDS) ? 1 : 0, (c->guides & CAM_GUIDE_GOLDEN) ? 1 : 0,
                 (c->guides & CAM_GUIDE_CENTER) ? 1 : 0, (c->guides & CAM_GUIDE_HARMONY_TRI_A) ? 1 : 0);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: guias %s (%s)", tag, names[k], got, want);
        snprintf(key, sizeof key, "%s pano", names[k]);
        snprintf(got, sizeof got, "%s %.4f %.4f %.4f %.4f", panos[c->pano_type], c->fisheye_fov, c->fisheye_lens, c->lat_min, c->lon_max);
        if (cam_ref_line(txt, key, want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s %s: panorâmica %s (%s)", tag, names[k], got, want);
    }
}

static void cam_check_blend_render(const Scene* s, const RenderSettings* r, const char* txt, const char* tag) {
    static const char* const filters[3] = { "BOX", "GAUSSIAN", "BLACKMAN_HARRIS" }, *const pfs[3] = { "NONE", "FAST", "ACCURATE" };
    char want[256], got[256];
    snprintf(got, sizeof got, "%s %.4f", filters[r->filter_type], r->filter_width);
    if (cam_ref_line(txt, "filter", want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s: filtro de pixel %s (%s)", tag, got, want);
    snprintf(got, sizeof got, "%s", pfs[r->denoise_prefilter]);
    if (cam_ref_line(txt, "prefilter", want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s: pré-filtro %s (%s)", tag, got, want);
    const SafeAreas* sa = &s->safe_areas;
    snprintf(got, sizeof got, "%.4f %.4f %.4f %.4f", sa->title[0], sa->title[1], sa->action[0], sa->action[1]);
    if (cam_ref_line(txt, "safe", want, sizeof want)) CHECK(strcmp(want, got) == 0, "%s: áreas seguras %s (%s)", tag, got, want);
}

static void test_camera_files(void) {
    printf("câmera: .tlend v60, arquivos antigos a 50%%, .blend do Blender 4.0 e 5.1, exportar para as 6 versões\n");
    char err[256] = "";
    static Scene s, t;
    empty_scene(&s);
    int ci = cam_add_camera(&s);
    scene_new_object(&s, OBJ_EMPTY, "Alvo", v3(0, 4, 0));
    CameraSettings* c = &s.objects[ci].cam;
    c->type = CAM_PANO, c->pano_type = CAM_PANO_FISHEYE_EQUIDISTANT, c->sensor_fit = CAM_FIT_VERTICAL;
    c->shift_x = 0.2f, c->clip_start = 0.3f, c->clip_end = 77.0f, c->use_dof = true, c->fstop = 1.2f, c->blades = 5;
    c->aperture_ratio = 1.4f, c->guides = CAM_GUIDE_THIRDS, c->flags |= CAM_SHOW_SAFE;
    snprintf(c->focus_object, sizeof c->focus_object, "Alvo");
    s.render.filter_type = PIXEL_FILTER_GAUSSIAN, s.render.filter_width = 2.25f, s.render.denoise_prefilter = DENOISE_PREFILTER_FAST;
    s.safe_areas.title[0] = 0.2f;
    s.render.res_percent = 50;
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, "camera_v60.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&t, &v, "camera_v60.tlend", err, sizeof err), "abrir: %s", err);
    int ti = cam_obj(&t, "Camera");
    CHECK(ti >= 0 && memcmp(&t.objects[ti].cam, c, sizeof *c) == 0, ".tlend v60: a câmera ida e volta");
    CHECK(t.render.filter_type == PIXEL_FILTER_GAUSSIAN && t.render.filter_width == 2.25f &&
              t.render.denoise_prefilter == DENOISE_PREFILTER_FAST && t.safe_areas.title[0] == 0.2f,
          ".tlend v60: filtro de pixel, pré-filtro e áreas seguras");
    CHECK(t.render.res_percent == 50, ".tlend v60: 50%% escolhidos ficam");
    scene_clear(&t);
    // a v59 file at the old default 50% opens at 100%
    FILE* f = fopen("camera_v60.tlend", "rb");
    char* buf = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = malloc((size_t)n + 1);
        n = buf ? (long)fread(buf, 1, (size_t)n, f) : 0;
        fclose(f);
    }
    char* ver = buf ? strstr(buf, " 60\n") : NULL;
    if (ver) {
        ver[2] = '9', ver[1] = '5';
        f = fopen("camera_v59.tlend", "wb");
        if (f) fwrite(buf, 1, (size_t)n, f), fclose(f);
        CHECK(scene_load_file(&t, &v, "camera_v59.tlend", err, sizeof err) && t.render.res_percent == 100,
              "arquivo v59 com os 50%% antigos abre a 100%%: %s", err);
        scene_clear(&t);
    }
    free(buf);
    tl_remove_file("camera_v60.tlend");
    tl_remove_file("camera_v59.tlend");
    scene_clear(&s);

    static const char* const tags[2] = { "v400", "v510" };
    for (int k = 0; k < 2; k++) {
        char bp[512], tp[512];
        snprintf(bp, sizeof bp, "%s/tests/data/camera/camera_%s.blend", TLENDER_SOURCE_DIR, tags[k]);
        snprintf(tp, sizeof tp, "%s/tests/data/camera/camera_%s.txt", TLENDER_SOURCE_DIR, tags[k]);
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        bool ok = blend_import_file(&s, bp, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", tags[k], err);
        if (!ok) {
            scene_clear(&s);
            continue;
        }
        s.render = imp.render;
        blend_import_free(&imp);
        cam_check_blend_scene(&s, tp, tags[k]);
        cam_check_blend_render(&s, &s.render, tp, tags[k]);
        static const int targets[] = { 400, 402, 405, 500, 501, 503 };
        for (int tv = 0; k == 1 && tv < 6; tv++) {
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = targets[tv];
            BlendExportReport rep;
            char xp[64], tag[32];
            snprintf(xp, sizeof xp, "tlender_test_camera_%d.blend", targets[tv]);
            snprintf(tag, sizeof tag, "exportado %d", targets[tv]);
            bool ex = blend_export_file(&s, xp, &eo, &rep, err, sizeof err);
            CHECK(ex, "%s: %s", tag, err);
            scene_init_empty(&t);
            BlendImport ri;
            if (ex && blend_import_file(&t, xp, &opt, &ri, err, sizeof err)) {
                t.render = ri.render;
                cam_check_blend_scene(&t, tp, tag);
                cam_check_blend_render(&t, &t.render, tp, tag);
                blend_import_free(&ri);
            } else {
                CHECK(false, "%s: ler de volta: %s", tag, err);
            }
            scene_clear(&t);
            if (!getenv("TLENDER_CAMERA_KEEP")) remove(xp);
        }
        scene_clear(&s);
    }
}

// The panoramas added with the .blend one to one (Fisheye Lens Polynomial, Equiangular Cubemap Face, Central
// Cylindrical): the GPU kernel renders the room as the CPU does (the directions are checked against Cycles pixel by
// pixel in `blend-camera`).
static void test_camera_pano_parity(void) {
    printf("câmera: panorâmicas polinomial, cubemap e cilíndrica, CPU x GPU\n");
    if (!g_gpu_ok) return;
    static Scene s;
    int ci = cam_room_scene(&s);
    int n = CAM_W * CAM_H;
    static const int panos[3] = { CAM_PANO_FISHEYE_POLYNOMIAL, CAM_PANO_CUBEMAP_FACE, CAM_PANO_CENTRAL_CYLINDRICAL };
    static const char* const names[3] = { "polinomial", "cubemap", "cilíndrica" };
    for (int p = 0; p < 3; p++) {
        Object* co = &s.objects[ci];
        camera_settings_default(&co->cam);
        co->cam.type = CAM_PANO;
        co->cam.pano_type = panos[p];
        co->cam.shift_x = 0.03f;
        co->cam.cyl_radius = 1.5f;
        scene_evaluate(&s, -1);
        float* a = cam_render_lum(&s, 64, false, false);
        float* b = cam_render_lum(&s, 64, true, false);
        if (a && b) {
            double diff = 0.0, sum = 0.0;
            for (int i = 0; i < n; i++) sum += a[i], diff += fabs(a[i] - b[i]);
            CHECK(sum > 1.0 && diff < 0.03 * sum, "%s: GPU como a CPU (diferença média %.2f%%, energia %.1f)", names[p],
                  100.0 * diff / (sum > 0 ? sum : 1), sum);
        }
        free(a);
        free(b);
    }
    scene_clear(&s);
}

static void test_camera_all(void) {
    char path[600];
    test_camera_pano_parity();
    snprintf(path, sizeof path, "%s/tests/data/camera/cycles_camera.json", TLENDER_SOURCE_DIR);
    test_camera_math();
    test_camera_scene();
    test_camera_files();
    JV* ref = j_load(path);
    CHECK(ref != NULL, "referência do Cycles %s", path);
    if (!ref) return;
    test_camera_sharpness(ref);
    test_camera_denoise(ref);
    test_camera_cycles(ref);
    j_free(ref);
}

// camera-scene <file>: the room of the Cycles comparison with depth of field on the middle card (f/1.4, 5 m), the thirds
// and the safe areas, to look at the focus plane, the limits and the helpers in the app.
static int camera_scene(const char* path) {
    static Scene s;
    int ci = cam_room_scene(&s);
    s.render.res_x = 1280, s.render.res_y = 720;
    CameraSettings* c = &s.objects[ci].cam;
    c->use_dof = true, c->fstop = 1.4f, c->focus_distance = 5.0f, c->blades = 6;
    c->guides = CAM_GUIDE_THIRDS, c->flags |= CAM_SHOW_SAFE | CAM_SHOW_NAME;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "wrote %s\n" : "error: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
