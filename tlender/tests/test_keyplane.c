// The key's image plane (Key inteligente A4, keyplane.h): a synthetic tracking scene (a camera with a shifted lens over a
// floor), a mask with a known matte over a footage image written here, and the plane built from them. Checks:
// - alignment: the plane's corners and a marker of the footage land on their pixels (< 0.5 px), in the render too;
// - alpha: the render's alpha (Film > Transparent) is the matte's;
// - areas: a curve on the floor (one partly behind the camera too) rasterized against its exact projection (rays to the
//   floor, supersampled);
// - shadows: a sphere's shadow on the plane (lit, footage colors with and without receive), the footage's own colors kept
//   without the light counting twice; CPU x GPU parity;
// - the material's emission is no light; the .tlend round trip; the distance from the floor under the matte's foot.
//   tlender_tests keyplane                 these checks (and the reference video's when TLENDER_KEY_VIDEO is set)
//   tlender_tests keyplane-video <png>     the proof render: the video's person in front of a lit 3D sphere

#define KP_W 160
#define KP_H 120

static int kp_int(const float* k, int at) {
    int v;
    memcpy(&v, &k[at], sizeof v);
    return v;
}
static float kp_srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

// The test camera: 6 m behind the origin, 1.6 m high, looking along +Y a little down, a shifted 30 mm lens.
static int kp_camera(Scene* s) {
    int ci = scene_add_camera(s, v3(0.2f, -6.0f, 1.6f), v3(TL_PI * 0.5f - 0.12f, 0, 0.05f));
    Object* c = &s->objects[ci];
    c->cam_lens_mm = 30.0f;
    c->cam.sensor_w = 36.0f;
    c->cam.sensor_fit = CAM_FIT_HORIZONTAL;
    c->cam.shift_x = 0.04f;
    c->cam.shift_y = -0.03f;
    c->cam.clip_start = 0.1f;
    s->render.res_x = KP_W, s->render.res_y = KP_H, s->render.res_percent = 100;
    return ci;
}

// The footage (KP_W x KP_H PNG, top row first): gray `bg` with a white blob at (mx, my) (pixels, y down) when sigma > 0.
static bool kp_footage(const char* path, float bg, float mx, float my, float sigma) {
    uint8_t* px = malloc((size_t)KP_W * KP_H * 4);
    if (!px) return false;
    for (int y = 0; y < KP_H; y++)
        for (int x = 0; x < KP_W; x++) {
            float v = bg;
            if (sigma > 0) {
                float dx = (float)x + 0.5f - mx, dy = (float)y + 0.5f - my;
                v += (1.0f - bg) * expf(-(dx * dx + dy * dy) / (2 * sigma * sigma));
            }
            uint8_t b = (uint8_t)(v * 255.0f + 0.5f);
            uint8_t* p = &px[((size_t)y * KP_W + x) * 4];
            p[0] = p[1] = p[2] = b, p[3] = 255;
        }
    bool ok = png_write_rgba(path, px, KP_W, KP_H);
    free(px);
    return ok;
}

// A mask over the footage with a matte layer at the scene's frame: alpha (KP_W x KP_H floats, row 0 at the bottom).
static int kp_mask(Scene* s, const char* clip, const float* alpha, int* layer) {
    MaskSet* set = scene_masks(s);
    int mi = mask_set_add(set, "Pessoa");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", clip);
    m->width = KP_W, m->height = KP_H;
    m->frame_start = m->frame_end = s->frame_current;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    uint16_t* a = malloc(sizeof(uint16_t) * KP_W * KP_H);
    for (int i = 0; a && i < KP_W * KP_H; i++) {
        float v = alpha[i] < 0 ? 0 : (alpha[i] > 1 ? 1 : alpha[i]);
        a[i] = (uint16_t)(v * 65535.0f + 0.5f);
    }
    if (a) mask_matte_set16(&m->layers[li], s->frame_current, a, KP_W, KP_H);
    free(a);
    if (imagelib_find(s, clip) < 0) imagelib_open_media(s, clip, 0);
    *layer = li;
    return mi;
}

static float* kp_render(Scene* s, int spp, bool gpu, float* alpha) {
    RenderCamera rc;
    render_camera_from_scene(s, render_find_camera(s), KP_W, KP_H, &rc);
    if (gpu) {
        if (!g_gpu_ok) return NULL;
        char err[256] = "";
        GpuRenderJob* job = gpu_render_start_ex(&g_gpu, s, &rc, spp, err, sizeof err);
        CHECK(job != NULL, "keyplane: render GPU iniciou (%s)", err);
        if (!job) return NULL;
        gpu_render_wait(job);
        float* img = malloc(sizeof(float) * 3 * KP_W * KP_H);
        gpu_render_read(job, img, NULL, NULL);
        gpu_render_free(job);
        return img;
    }
    char err[256] = "";
    RenderJob* job = render_start_ex(s, &rc, spp, 0, err, sizeof err);
    CHECK(job != NULL, "keyplane: render CPU iniciou (%s)", err);
    if (!job) return NULL;
    RenderStatus st;
    wait_render(job, &st);
    float* img = malloc(sizeof(float) * 3 * KP_W * KP_H);
    render_read(job, img, NULL, NULL);
    if (alpha) render_read_alpha(job, alpha);
    render_free(job);
    return img;
}

// Mean of the image's luminance-ish (channel average) in a box of half size r around (x, y) (pixels, y down: the
// renders' rows are read top first, see kp_row).
static int g_kp_flip = -1; // the renders' row order: 0 top row first, 1 bottom row first (found by the marker test)
static int kp_row(int y) { return g_kp_flip == 1 ? KP_H - 1 - y : y; }
static float kp_box(const float* img, float cx, float cy, int r) {
    double sum = 0;
    int n = 0;
    for (int y = (int)cy - r; y <= (int)cy + r; y++)
        for (int x = (int)cx - r; x <= (int)cx + r; x++) {
            if (x < 0 || y < 0 || x >= KP_W || y >= KP_H) continue;
            const float* p = &img[((size_t)kp_row(y) * KP_W + x) * 3];
            sum += (p[0] + p[1] + p[2]) / 3.0, n++;
        }
    return n ? (float)(sum / n) : 0.0f;
}

static void kp_scene_base(Scene* s) {
    scene_init_empty(s);
    s->render.samples = 16;
    s->render.max_bounces = 2;
    s->render.view_transform = VIEW_STANDARD;
    s->render.filter_type = PIXEL_FILTER_BOX;
    s->render.filter_width = 1.0f;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    s->frame_current = 1;
}

// --- Alignment -----------------------------------------------------------------------------------------------------

static void test_keyplane_alignment(void) {
    printf("keyplane: o plano alinha à câmera (cantos e marcador, < 0,5 px)\n");
    static Scene s;
    kp_scene_base(&s);
    int cam = kp_camera(&s);
    const char* foot = "keyplane_marker.png";
    const float MX = 61.3f, MY = 47.7f;
    CHECK(kp_footage(foot, 0.0f, MX, MY, 2.0f), "keyplane: gravou a filmagem do marcador");
    float* a = malloc(sizeof(float) * KP_W * KP_H);
    for (int i = 0; i < KP_W * KP_H; i++) a[i] = 1.0f;
    int layer;
    int mi = kp_mask(&s, foot, a, &layer);
    free(a);
    char err[256] = "";
    scene_update_world(&s);
    int pl = keyplane_from_mask(&s, mi, layer, cam, err, sizeof err);
    CHECK(pl >= 0, "keyplane: Recorte -> plano na câmera (%s)", err);
    if (pl < 0) {
        scene_clear(&s);
        return;
    }
    Object* o = &s.objects[pl];
    o->keyplane.shading = KP_SHADE_FOOTAGE; // emission: the footage's own values reach the render
    o->keyplane.distance = 4.0f;
    keyplane_fit(&s, pl);
    keyplane_build_material(&s, pl);
    scene_update_world(&s);
    CHECK(s.objects[pl].parent == cam && keyplane_camera(&s, pl) == cam, "keyplane: plano filho da câmera");

    // the evaluated plane's corners (the mesh through the parented world matrix) against their pixels
    KeyPlaneProj p;
    CHECK(keyplane_projection(&s, cam, object_matrix(&s.objects[cam]), &p), "keyplane: projeção da câmera");
    mat4 pw = object_matrix(&s.objects[pl]);
    static const float corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    float worst = 0, worst_depth = 0;
    for (int k = 0; k < 4; k++) {
        vec3 wp = mat4_mul_point(pw, v3(corner[k][0], corner[k][1], 0));
        float nx, ny, dep;
        keyplane_project(&p, wp, &nx, &ny, &dep);
        float ex = (corner[k][0] + 1) * 0.5f, ey = (corner[k][1] + 1) * 0.5f;
        float e = hypotf((nx - ex) * KP_W, (ny - ey) * KP_H);
        if (e > worst) worst = e;
        if (fabsf(dep - 4.0f) > worst_depth) worst_depth = fabsf(dep - 4.0f);
    }
    printf("    cantos: erro %.5f px, distância %.6f m\n", worst, worst_depth);
    CHECK(worst < 0.5f && worst_depth < 1e-3f, "keyplane: cantos do plano no enquadramento: erro %.5f px, distância %.5f m",
          worst, worst_depth);
    // the renderer's own camera rays: the camera's projection matrix of the render (RenderCamera) on the corners
    vec3 c4[4];
    keyplane_corners(&s, &s.objects[pl], object_matrix(&s.objects[cam]), c4);
    float wc = 0;
    for (int k = 0; k < 4; k++) {
        vec3 wp = mat4_mul_point(pw, v3(corner[k][0], corner[k][1], 0));
        float d = v3_len(v3_sub(wp, c4[k]));
        if (d > wc) wc = d;
    }
    CHECK(wc < 1e-4f, "keyplane: keyplane_corners = a malha avaliada (%.6f m)", wc);

    // the render: the marker's centroid where the footage has it
    float* img = kp_render(&s, 16, false, NULL);
    if (img) {
        double sx[2] = { 0, 0 }, sy[2] = { 0, 0 }, sw = 0;
        for (int y = 0; y < KP_H; y++)
            for (int x = 0; x < KP_W; x++) {
                const float* q = &img[((size_t)y * KP_W + x) * 3];
                double v = (q[0] + q[1] + q[2]) / 3.0;
                sx[0] += v * (x + 0.5), sy[0] += v * (y + 0.5), sy[1] += v * (KP_H - y - 0.5), sw += v;
            }
        float cx = (float)(sx[0] / sw), cyt = (float)(sy[0] / sw), cyb = (float)(sy[1] / sw);
        g_kp_flip = fabsf(cyb - MY) < fabsf(cyt - MY) ? 1 : 0;
        float cy = g_kp_flip ? cyb : cyt;
        float e = hypotf(cx - MX, cy - MY);
        printf("    marcador no render CPU: (%.3f, %.3f), esperado (%.2f, %.2f): erro %.3f px (linhas %s)\n", cx, cy, MX, MY, e,
               g_kp_flip ? "de baixo" : "de cima");
        CHECK(e < 0.5f, "keyplane: marcador no render em (%.2f, %.2f), esperado (%.2f, %.2f): erro %.3f px", cx, cy, MX, MY, e);
        // the footage's own value on the plane (emission, no lights): the blob's top
        float peak = kp_box(img, MX, MY, 0), far_ = kp_box(img, 140, 100, 3);
        CHECK(peak > 0.5f && far_ < 0.01f, "keyplane: filmagem no plano (pico %.3f, fundo %.4f)", peak, far_);
        free(img);
    }
    scene_clear(&s);
    keyplane_reset();
}

// --- Alpha ---------------------------------------------------------------------------------------------------------

static void kp_soft_matte(float* a) { // a soft disc and a half-transparent square (row 0 at the bottom)
    for (int y = 0; y < KP_H; y++)
        for (int x = 0; x < KP_W; x++) {
            float dx = (float)x + 0.5f - 70.0f, dy = (float)y + 0.5f - 60.0f;
            float r = sqrtf(dx * dx + dy * dy);
            float v = r < 22 ? 1.0f : (r < 34 ? 1.0f - (r - 22) / 12.0f : 0.0f);
            if (x >= 115 && x < 145 && y >= 20 && y < 50) v = 0.5f;
            a[(size_t)y * KP_W + x] = v;
        }
}

// The matte as a render of the plane sees it: bilinear between texel centers (clamped), averaged over the pixel.
static float kp_matte_pixel(const float* a, int x, int y_top) {
    double s = 0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            float fx = (float)x + (i + 0.5f) / 4.0f - 0.5f, fy = (float)y_top + (j + 0.5f) / 4.0f - 0.5f;
            if (fx < 0) fx = 0;
            if (fy < 0) fy = 0;
            if (fx > KP_W - 1) fx = KP_W - 1;
            if (fy > KP_H - 1) fy = KP_H - 1;
            int x0 = (int)fx, y0 = (int)fy, x1 = x0 + 1 < KP_W ? x0 + 1 : x0, y1 = y0 + 1 < KP_H ? y0 + 1 : y0;
            float ax = fx - x0, ay = fy - y0;
#define KPA(xx, yy) a[(size_t)(KP_H - 1 - (yy)) * KP_W + (xx)]
            float u = KPA(x0, y0) * (1 - ax) + KPA(x1, y0) * ax, v = KPA(x0, y1) * (1 - ax) + KPA(x1, y1) * ax;
#undef KPA
            s += u + (v - u) * ay;
        }
    return (float)(s / 16.0);
}

static void test_keyplane_alpha(void) {
    printf("keyplane: o alfa do render bate com o matte\n");
    for (int mode = 0; mode < 2; mode++) {
        static Scene s;
        kp_scene_base(&s);
        s.render.film_transparent = true;
        int cam = kp_camera(&s);
        const char* foot = "keyplane_gray.png";
        kp_footage(foot, 0.5f, 0, 0, 0);
        float* a = malloc(sizeof(float) * KP_W * KP_H);
        kp_soft_matte(a);
        int layer;
        int mi = kp_mask(&s, foot, a, &layer);
        char err[256] = "";
        scene_update_world(&s);
        int pl = keyplane_from_mask(&s, mi, layer, cam, err, sizeof err);
        CHECK(pl >= 0, "keyplane: plano (%s)", err);
        if (pl >= 0) {
            s.objects[pl].keyplane.shading = mode ? KP_SHADE_LIT : KP_SHADE_FOOTAGE;
            keyplane_build_material(&s, pl);
            scene_update_world(&s);
            float* al = malloc(sizeof(float) * KP_W * KP_H);
            float* img = kp_render(&s, 16, false, al);
            if (img) {
                double sad = 0;
                float worst = 0;
                for (int y = 0; y < KP_H; y++)
                    for (int x = 0; x < KP_W; x++) {
                        float want = kp_matte_pixel(a, x, y); // the matte (bottom row first) as sampled
                        float got = al[(size_t)kp_row(y) * KP_W + x];
                        float d = fabsf(got - want);
                        sad += d;
                        if (d > worst) worst = d;
                    }
                float mean = (float)(sad / (KP_W * KP_H));
                printf("    alfa (%s): erro médio %.4f, pior %.4f\n", mode ? "iluminado" : "cor da filmagem", mean, worst);
                // the footage mode's alpha is a Mix shader (exact); the Principled's alpha is stochastic (its noise at 16
                // samples): there the mean says the bias
                CHECK(mean < 0.005f && worst < (mode ? 0.12f : 0.04f), "keyplane: alfa do render = matte (%s): erro médio %.4f, pior %.3f",
                      mode ? "iluminado" : "cor da filmagem", mean, worst);
                free(img);
            }
            free(al);
        }
        free(a);
        scene_clear(&s);
        keyplane_reset();
    }
}

// --- Areas ---------------------------------------------------------------------------------------------------------

static bool kp_in_poly(const vec3* q, int n, float x, float y) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((q[i].y > y) != (q[j].y > y) && x < (q[j].x - q[i].x) * (y - q[i].y) / (q[j].y - q[i].y) + q[i].x) in = !in;
    return in;
}

static int kp_area(Scene* s, int plane, const vec3* q, int n) {
    char err[128];
    int ai = keyplane_add_area(s, plane, err, sizeof err);
    if (ai < 0) return -1;
    Curve* cu = object_curve(s, &s->objects[ai]);
    CurveSpline* sp = &cu->splines[0];
    sp->count = 0;
    for (int k = 0; k < n; k++) {
        CurvePoint* cp = spline_add_point(sp);
        cp->co = cp->h1 = cp->h2 = q[k];
    }
    curve_changed(cu);
    return ai;
}

static void test_keyplane_areas(void) {
    printf("keyplane: áreas 3D projetadas = projeção analítica (raios até o chão)\n");
    static Scene s;
    kp_scene_base(&s);
    int cam = kp_camera(&s);
    const char* foot = "keyplane_gray.png";
    kp_footage(foot, 0.5f, 0, 0, 0);
    float* a = calloc(KP_W * KP_H, sizeof(float)); // no subject: only the areas
    int layer;
    int mi = kp_mask(&s, foot, a, &layer);
    char err[256] = "";
    scene_update_world(&s);
    int pl = keyplane_from_mask(&s, mi, layer, cam, err, sizeof err);
    CHECK(pl >= 0, "keyplane: plano (%s)", err);
    if (pl < 0) {
        free(a);
        scene_clear(&s);
        return;
    }
    // a floor patch in view and one that goes behind the camera (clipped at its near plane)
    vec3 q1[4] = { v3(-1.5f, 0.0f, 0), v3(1.8f, -0.4f, 0), v3(1.6f, 3.0f, 0), v3(-1.2f, 2.6f, 0) };
    vec3 q2[4] = { v3(-3.0f, -9.0f, 0), v3(-1.6f, -9.0f, 0), v3(-1.6f, -1.0f, 0), v3(-3.0f, -1.0f, 0) };
    int a1 = kp_area(&s, pl, q1, 4), a2 = kp_area(&s, pl, q2, 4);
    CHECK(a1 >= 0 && a2 >= 0 && keyplane_area_owner(&s, &s.objects[a1]) == pl && s.objects[a1].hide_render,
          "keyplane: áreas criadas, presas ao plano e fora do render");
    scene_update_world(&s);
    KeyPlaneProj p;
    keyplane_projection(&s, cam, object_matrix(&s.objects[cam]), &p);
    float* r = malloc(sizeof(float) * KP_W * KP_H);
    bool ok = keyplane_areas_raster(&s, pl, &p, 1.0f, KP_W, KP_H, r);
    // the truth: 16 x 16 rays per pixel to the floor, inside a patch (in front of the camera)
    mat4 inv;
    mat4_inverse(p.view, &inv);
    vec3 o = mat4_mul_point(inv, v3(0, 0, 0));
    double sad = 0, cover = 0;
    float worst = 0, wwant = 0, wgot = 0;
    int wx = -1, wy = -1;
    for (int y = 0; y < KP_H; y++)
        for (int x = 0; x < KP_W; x++) {
            int in = 0;
            for (int j = 0; j < 16; j++)
                for (int i = 0; i < 16; i++) {
                    float nx = ((float)x + (i + 0.5f) / 16.0f) / KP_W, ny = ((float)y + (j + 0.5f) / 16.0f) / KP_H;
                    vec3 dc = v3(p.off_x + (2 * nx - 1) * p.half_w, p.off_y + (2 * ny - 1) * p.half_h, -1.0f);
                    vec3 d = mat4_mul_dir(inv, dc);
                    if (d.z >= 0) continue;
                    float t = -o.z / d.z;
                    vec3 h = v3_add(o, v3_scale(d, t));
                    in += kp_in_poly(q1, 4, h.x, h.y) || kp_in_poly(q2, 4, h.x, h.y);
                }
            float want = in / 256.0f, got = r[(size_t)y * KP_W + x]; // both bottom row first
            float d = fabsf(got - want);
            sad += d, cover += want;
            if (d > worst) worst = d, wx = x, wy = y, wwant = want, wgot = got;
        }
    float mean = (float)(sad / (KP_W * KP_H));
    printf("    áreas: pior pixel (%d, %d de baixo): raster %.3f, analítico %.3f\n", wx, wy, wgot, wwant);
    CHECK(ok && cover > 500 && mean < 0.003f && worst < 0.08f,
          "keyplane: áreas = projeção analítica: cobertura %.0f px, erro médio %.5f, pior %.3f", cover, mean, worst);
    // the areas add to the plane's alpha (the max with the matte)
    uint16_t* img = NULL;
    int w = 0, h = 0;
    keyplane_frame_rgba16(&s, pl, 1, object_matrix(&s.objects[cam]), &img, &w, &h, err, sizeof err);
    double diff = 0;
    for (int y = 0; img && y < KP_H; y++)
        for (int x = 0; x < KP_W; x++)
            diff += fabsf(img[((size_t)y * KP_W + x) * 4 + 3] / 65535.0f - r[(size_t)(KP_H - 1 - y) * KP_W + x]);
    CHECK(img && w == KP_W && h == KP_H && diff / (KP_W * KP_H) < 1e-3, "keyplane: alfa do plano = áreas (sem matte): %.5f",
          diff / (KP_W * KP_H));
    free(img);
    // snapping to the floor
    Curve* cu = object_curve(&s, &s.objects[a1]);
    cu->splines[0].pts[2].co.z = 0.7f;
    int moved = keyplane_area_snap_floor(&s, a1);
    CHECK(moved == 1 && fabsf(cu->splines[0].pts[2].co.z) < 1e-6f, "keyplane: encaixar a área no chão (%d ponto)", moved);
    free(r);
    free(a);
    scene_clear(&s);
    keyplane_reset();
}

// --- Shadows and parity ---------------------------------------------------------------------------------------------

typedef struct KpShadow {
    float lit, shadow, sphere; // region means
    float* img;
} KpShadow;

// The plane (4.5 m) with white-ish footage and an opaque matte, a sphere between it and a sun shining from behind the
// camera; the regions: the sphere's shadow on the plane, a lit part of the plane.
static bool kp_shadow_scene(Scene* s, int shading, bool receive, int* plane, float shadow_px[2], float sphere_px[2]) {
    kp_scene_base(s);
    s->render.samples = 32;
    int cam = kp_camera(s);
    const char* foot = "keyplane_light.png";
    kp_footage(foot, 0.6f, 0, 0, 0);
    float* a = malloc(sizeof(float) * KP_W * KP_H);
    for (int i = 0; i < KP_W * KP_H; i++) a[i] = 1.0f;
    int layer;
    int mi = kp_mask(s, foot, a, &layer);
    free(a);
    char err[256] = "";
    scene_update_world(s);
    int pl = keyplane_from_mask(s, mi, layer, cam, err, sizeof err);
    if (pl < 0) return false;
    s->objects[pl].keyplane.shading = (uint8_t)shading;
    s->objects[pl].keyplane.receive_shadow = receive;
    s->objects[pl].keyplane.distance = 4.5f;
    keyplane_fit(s, pl);
    keyplane_build_material(s, pl);
    scene_update_world(s);
    mat4 cw = object_matrix(&s->objects[cam]);
    // the sphere at (0.55, 0.25, -2.5) in the camera's frame, the sun travelling along L (camera frame)
    vec3 sc = mat4_mul_point(cw, v3(0.55f, 0.25f, -2.5f));
    int sp = scene_add_uv_sphere(s, 24, 12, 0.35f, sc);
    s->objects[sp].color[0] = s->objects[sp].color[1] = s->objects[sp].color[2] = 0.8f;
    vec3 Lc = v3_norm(v3(-0.30f, -0.18f, -1.0f));
    vec3 L = v3_norm(mat4_mul_dir(cw, Lc));
    int li = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
    Object* lo = &s->objects[li];
    lo->light_power_w = 3.0f;
    lo->light_angle = 0.005f;
    vec3 z = v3_scale(L, -1.0f), up = fabsf(z.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 x = v3_norm(v3_cross(up, z)), y = v3_cross(z, x);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    m.m[12] = 0, m.m[13] = 0, m.m[14] = 5;
    object_set_world_matrix(lo, m);
    // a small medium far to the side of the camera (never seen, in no shadow ray's way): the scene then has a volume,
    // and the GPU path tracer runs its state-machine loop (node programs and volumes) against the CPU's straight one
    int vc = scene_add_primitive(s, PRIM_CUBE, mat4_mul_point(cw, v3(-8.0f, 0.0f, 3.0f)));
    s->objects[vc].scale = v3(0.2f, 0.2f, 0.2f);
    int vm = scene_add_material(s, "Volume");
    NodeTree* vt = s->materials[vm].tree;
    nodetree_init(vt);
    int vo = nodetree_add_node(vt, NODE_OUTPUT_MATERIAL, 300, 0), pv = nodetree_add_node(vt, NODE_PRINCIPLED_VOLUME, 0, 0);
    nodetree_link(vt, pv, 0, vo, 1);
    object_set_material(&s->objects[vc], vm);
    scene_update_world(s);
    scene_evaluate(s, -1);
    // where the shadow falls: the sphere's center along L to the plane (z = -4.5 in the camera's frame)
    vec3 c0 = v3(0.55f, 0.25f, -2.5f);
    float t = (-4.5f - c0.z) / Lc.z;
    vec3 hit_c = v3_add(c0, v3_scale(Lc, t));
    KeyPlaneProj p;
    keyplane_projection(s, cam, cw, &p);
    float nx, ny;
    keyplane_project(&p, mat4_mul_point(cw, hit_c), &nx, &ny, NULL);
    shadow_px[0] = nx * KP_W, shadow_px[1] = (1 - ny) * KP_H; // y down
    keyplane_project(&p, sc, &nx, &ny, NULL);
    sphere_px[0] = nx * KP_W, sphere_px[1] = (1 - ny) * KP_H;
    *plane = pl;
    return true;
}

static KpShadow kp_shadow_render(int shading, bool receive, bool gpu) {
    KpShadow r = { 0, 0, 0, NULL };
    static Scene s;
    int pl;
    float shp[2], spp[2];
    if (!kp_shadow_scene(&s, shading, receive, &pl, shp, spp)) {
        CHECK(false, "keyplane: cena da sombra");
        return r;
    }
    r.img = kp_render(&s, 32, gpu, NULL);
    if (r.img) {
        r.shadow = kp_box(r.img, shp[0], shp[1], 2);
        r.sphere = kp_box(r.img, spp[0], spp[1], 2);
        // a lit part of the plane: left of the frame, away from the sphere and its shadow
        r.lit = kp_box(r.img, 20, 60, 3);
    }
    scene_clear(&s);
    keyplane_reset();
    return r;
}

static void test_keyplane_shadows(void) {
    printf("keyplane: sombra de um objeto 3D no plano; a cor da filmagem sem luz em dobro; CPU x GPU\n");
    const float foot = kp_srgb_to_linear(153.0f / 255.0f); // the footage's gray (0.6 -> 153)
    KpShadow lit = kp_shadow_render(KP_SHADE_LIT, true, false);
    printf("    iluminado: plano %.4f, sombra %.4f, esfera %.4f\n", lit.lit, lit.shadow, lit.sphere);
    CHECK(lit.img && lit.lit > 0.05f && lit.shadow < 0.35f * lit.lit,
          "keyplane: iluminado: sombra da esfera no plano (%.4f contra %.4f iluminado)", lit.shadow, lit.lit);
    KpShadow fo = kp_shadow_render(KP_SHADE_FOOTAGE, true, false);
    printf("    cor da filmagem: plano %.4f (filmagem %.4f), sombra %.4f\n", fo.lit, foot, fo.shadow);
    CHECK(fo.img && fabsf(fo.lit - foot) < 0.03f * foot && fo.shadow < 0.15f * fo.lit,
          "keyplane: cor da filmagem: %.4f = filmagem %.4f (a luz não conta em dobro), sombra %.4f", fo.lit, foot, fo.shadow);
    KpShadow nr = kp_shadow_render(KP_SHADE_FOOTAGE, false, false);
    printf("    sem receber sombra: plano %.4f, onde seria a sombra %.4f\n", nr.lit, nr.shadow);
    CHECK(nr.img && fabsf(nr.lit - foot) < 0.03f * foot && fabsf(nr.shadow - foot) < 0.05f * foot,
          "keyplane: sem receber sombra: %.4f / %.4f = filmagem %.4f", nr.lit, nr.shadow, foot);
    if (!g_gpu_ok) {
        printf("    AVISO: sem GPU: paridade CPU x GPU pulada\n");
    } else {
        for (int k = 0; k < 2; k++) {
            KpShadow c = k ? fo : lit;
            KpShadow g = kp_shadow_render(k ? KP_SHADE_FOOTAGE : KP_SHADE_LIT, true, true);
            double diff = 0, mean = 0;
            for (int i = 0; c.img && g.img && i < KP_W * KP_H * 3; i++) diff += fabsf(c.img[i] - g.img[i]), mean += c.img[i];
            diff /= KP_W * KP_H * 3, mean /= KP_W * KP_H * 3;
            printf("    paridade (%s): CPU %.4f / %.4f, GPU %.4f / %.4f (plano / sombra), diferença média %.5f\n",
                   k ? "cor da filmagem" : "iluminado", c.lit, c.shadow, g.lit, g.shadow, diff);
            CHECK(g.img && fabsf(g.lit - c.lit) < 0.04f * c.lit + 0.002f && fabsf(g.shadow - c.shadow) < 0.04f * c.lit + 0.002f &&
                      diff < 0.06 * mean + 0.002,
                  "keyplane: paridade CPU x GPU (%s): iluminado %.4f / %.4f, sombra %.4f / %.4f, diferença média %.4f (média %.4f)",
                  k ? "cor da filmagem" : "iluminado", c.lit, g.lit, c.shadow, g.shadow, diff, mean);
            free(g.img);
        }
    }
    free(lit.img), free(fo.img), free(nr.img);
}

// --- Material, file, distance ---------------------------------------------------------------------------------------

static void test_keyplane_material_and_file(void) {
    printf("keyplane: o material (emissão não é luz), o .tlend v104 e a distância pelo chão\n");
    static Scene s;
    kp_scene_base(&s);
    int cam = kp_camera(&s);
    const char* foot = "keyplane_gray.png";
    kp_footage(foot, 0.5f, 0, 0, 0);
    // a "person" standing on the floor at a known point: its matte's bottom edge on that point's projection
    scene_update_world(&s);
    KeyPlaneProj p;
    keyplane_projection(&s, cam, object_matrix(&s.objects[cam]), &p);
    vec3 foot_w = v3(0.4f, 3.0f, 0.0f);
    float fx, fy, depth;
    keyplane_project(&p, foot_w, &fx, &fy, &depth);
    float* a = calloc(KP_W * KP_H, sizeof(float));
    int x0 = (int)(fx * KP_W) - 6, x1 = (int)(fx * KP_W) + 6, yb = (int)floorf(fy * KP_H + 0.5f);
    for (int y = yb; y < yb + 40 && y < KP_H; y++)
        for (int x = x0; x <= x1; x++)
            if (x >= 0 && x < KP_W && y >= 0) a[(size_t)y * KP_W + x] = 1.0f;
    int layer;
    int mi = kp_mask(&s, foot, a, &layer);
    free(a);
    char err[256] = "";
    int pl = keyplane_from_mask(&s, mi, layer, cam, err, sizeof err);
    CHECK(pl >= 0, "keyplane: plano (%s)", err);
    if (pl < 0) {
        scene_clear(&s);
        return;
    }
    float d = s.objects[pl].keyplane.distance;
    printf("    distância pelo chão: %.4f m (verdadeira %.4f m)\n", d, depth);
    CHECK(fabsf(d - depth) < 0.06f * depth, "keyplane: distância pelo pé no chão %.3f m (verdadeira %.3f m)", d, depth);
    // the material: footage colors with shadows -> seen, shadowed, no light
    s.objects[pl].keyplane.shading = KP_SHADE_FOOTAGE;
    int mat = keyplane_build_material(&s, pl);
    SvmCompiled c;
    svm_compile_material(s.materials[mat].tree, &c, false);
    int fl = kp_int(c.kmat, KMAT_FLAGS);
    CHECK((fl & KMAT_FLAG_EMIT_SHADOWED) && !(fl & KMAT_FLAG_EMISSIVE) && c.kmat[KMAT_EMISSION_ESTIMATE] == 0.0f,
          "keyplane: emissão da filmagem com sombra e sem ser luz (flags 0x%x)", fl);
    svm_compiled_free(&c);
    s.objects[pl].keyplane.receive_shadow = false;
    keyplane_build_material(&s, pl);
    svm_compile_material(s.materials[mat].tree, &c, false);
    fl = kp_int(c.kmat, KMAT_FLAGS);
    CHECK(!(fl & KMAT_FLAG_EMIT_SHADOWED) && !(fl & KMAT_FLAG_EMISSIVE), "keyplane: sem receber sombra: só aparece (0x%x)", fl);
    svm_compiled_free(&c);
    s.objects[pl].keyplane.cast_shadow = false;
    s.objects[pl].keyplane.layer = layer;
    s.objects[pl].keyplane.distance = 2.75f;
    vec3 q[4] = { v3(-1, 0, 0), v3(1, 0, 0), v3(1, 2, 0), v3(-1, 2, 0) };
    int ar = kp_area(&s, pl, q, 4);
    // the file
    const char* path = "keyplane_test.tlend";
    View3D sview;
    view3d_init(&sview);
    CHECK(scene_save_file(&s, &sview, path, err, sizeof err), "keyplane: salvar .tlend (%s)", err);
    static Scene r;
    scene_init_empty(&r);
    View3D view;
    view3d_init(&view);
    bool loaded = scene_load_file(&r, &view, path, err, sizeof err);
    CHECK(loaded, "keyplane: ler .tlend (%s)", err);
    if (loaded) {
        int rp = -1, ra = -1;
        for (int i = 0; i < r.object_count; i++) {
            if (strcmp(r.objects[i].name, s.objects[pl].name) == 0) rp = i;
            if (ar >= 0 && strcmp(r.objects[i].name, s.objects[ar].name) == 0) ra = i;
        }
        const KeyPlane* k = rp >= 0 ? &r.objects[rp].keyplane : NULL;
        CHECK(k && k->on && k->shading == KP_SHADE_FOOTAGE && !k->cast_shadow && !k->receive_shadow &&
                  fabsf(k->distance - 2.75f) < 1e-5f && k->layer == layer && strcmp(k->mask, "Pessoa") == 0 &&
                  r.objects[rp].parent >= 0 && r.objects[r.objects[rp].parent].type == OBJ_CAMERA,
              "keyplane: .tlend guarda o plano (modo, sombras, distância, camada, máscara, câmera)");
        CHECK(ra >= 0 && strcmp(r.objects[ra].keyplane_area, s.objects[pl].name) == 0 && r.objects[ra].hide_render,
              "keyplane: .tlend guarda a área");
        int ro = 0;
        for (int i = 0; i < r.object_count; i++) ro += r.objects[i].keyplane.on;
        CHECK(ro == 1, "keyplane: os outros objetos não viram plano (%d)", ro);
        scene_clear(&r);
    }
    remove(path);
    scene_clear(&s);
    keyplane_reset();
}

static void test_keyplane_all(void) {
    test_keyplane_alignment();
    test_keyplane_alpha();
    test_keyplane_areas();
    test_keyplane_shadows();
    test_keyplane_material_and_file();
}

// --- The proof render: the reference video's person in front of a lit 3D sphere --------------------------------------

static int keyplane_video(const char* out_png) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    if (!path || !path[0]) {
        printf("AVISO: TLENDER_KEY_VIDEO não definida: o render de prova foi pulado\n");
        return 0;
    }
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    if (!vi || vi->kind != VIDEO_MOVIE) {
        printf("keyplane-video: não consegui ler o vídeo\n");
        return 1;
    }
    char err[512] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    static Scene s;
    scene_init_empty(&s);
    s.frame_current = 1;
    int W = vi->width, H = vi->height;
    // the footage as a scene image and a clip-sized mask whose matte comes from the key (pins on the first frame)
    imagelib_open_media(&s, path, 0);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Pessoa");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", path);
    m->width = W, m->height = H;
    m->frame_start = m->frame_end = 1;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    float pts[16][3], rad[16];
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = key_video_pins(pts, rad, 16), sd.pts = pts, sd.radius = rad;
    mask_seed_set(&m->layers[li], &sd);
    char why[256];
    KeyVideo kv = { path, W, H };
    RotoAutoReport rep;
    double ms = key_video_run(m, li, &kv, 1, roto_sam_available(why, sizeof why) ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN,
                              ROTO_MATTING_AUTO, &rep);
    printf("keyplane-video: key do quadro 1 em %.0f ms (%s, %s)\n", ms, rep.sam ? "SAM 2" : "próprio",
           rep.matting == ROTO_MATTING_VITMATTE ? "ViTMatte" : "recorte próprio");
    // the camera (the reference video is on a tripod: a still camera 1.5 m high looking at the room), a floor that takes
    // shadows, a sphere beside and in front of the person, a sun and a warm area light
    int cam = scene_add_camera(&s, v3(0, -3.2f, 1.25f), v3(TL_PI * 0.5f, 0, 0));
    s.objects[cam].cam_lens_mm = 26.0f;
    s.objects[cam].cam.sensor_w = 36.0f;
    s.objects[cam].cam.sensor_fit = CAM_FIT_AUTO;
    int rw = W / 2, rh = H / 2;
    s.render.res_x = rw, s.render.res_y = rh, s.render.res_percent = 100;
    s.render.samples = 64;
    s.render.max_bounces = 4;
    s.render.view_transform = VIEW_STANDARD;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    s.render.film_transparent = true; // the footage goes behind the render (as Mesclar com o clipe)
    scene_update_world(&s);
    int pl = keyplane_from_mask(&s, mi, li, cam, err, sizeof err);
    if (pl < 0) {
        printf("keyplane-video: %s\n", err);
        return 1;
    }
    s.objects[pl].keyplane.distance = 3.0f;
    s.objects[pl].keyplane.shading = KP_SHADE_FOOTAGE;
    s.objects[pl].keyplane.receive_shadow = true;
    keyplane_fit(&s, pl);
    keyplane_build_material(&s, pl);
    scene_update_world(&s);
    mat4 cw = object_matrix(&s.objects[cam]);
    // the sphere: in front of the plane (2.2 m), to the side of the person and low, so it covers part of the frame
    vec3 sc = mat4_mul_point(cw, v3(-0.42f, -0.55f, -2.2f));
    int sp = scene_add_uv_sphere(&s, 48, 24, 0.28f, sc);
    int sm = scene_add_material(&s, "Esfera");
    Node* pn = &s.materials[sm].tree->nodes[nodetree_surface_principled(s.materials[sm].tree)];
    pn->in[0][0] = 0.85f, pn->in[0][1] = 0.25f, pn->in[0][2] = 0.12f;
    pn->in[2][0] = 0.25f;
    object_set_material(&s.objects[sp], sm);
    // a second sphere behind the plane (5 m), half behind the person: the person passes in front of it
    vec3 sc2 = mat4_mul_point(cw, v3(1.0f, 0.55f, -5.0f));
    int sp2 = scene_add_uv_sphere(&s, 48, 24, 0.5f, sc2);
    int sm2 = scene_add_material(&s, "Esfera atrás");
    Node* pn2 = &s.materials[sm2].tree->nodes[nodetree_surface_principled(s.materials[sm2].tree)];
    pn2->in[0][0] = 0.15f, pn2->in[0][1] = 0.45f, pn2->in[0][2] = 0.9f;
    pn2->in[1][0] = 0.0f, pn2->in[2][0] = 0.15f;
    object_set_material(&s.objects[sp2], sm2);
    // the light: a key from the upper left in front, so the front sphere's shadow falls on the plane
    int li2 = scene_add_light_type(&s, mat4_mul_point(cw, v3(-2.2f, 1.6f, 0.6f)), LIGHT_POINT);
    s.objects[li2].light_power_w = 900.0f;
    s.objects[li2].light_radius = 0.08f;
    s.objects[li2].light_color[0] = 1.0f, s.objects[li2].light_color[1] = 0.93f, s.objects[li2].light_color[2] = 0.82f;
    int spheres[2] = { sp, sp2 };
    for (int k = 0; k < 2; k++) { // smooth shading
        Mesh* me = &s.meshes[s.objects[spheres[k]].mesh];
        if (!me->fflag) me->fflag = calloc(me->face_cap > me->face_count ? me->face_cap : me->face_count, 1);
        for (uint32_t f = 0; me->fflag && f < me->face_count; f++) me->fflag[f] |= MESH_FACE_SMOOTH;
        mesh_rebuild(me);
    }
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    RenderCamera rc;
    render_camera_from_scene(&s, cam, rw, rh, &rc);
    float* img = NULL;
    float* alpha = malloc(sizeof(float) * (size_t)rw * rh);
    double t0 = tl_time_seconds();
    if (g_gpu_ok) {
        GpuRenderJob* job = gpu_render_start_ex(&g_gpu, &s, &rc, 64, err, sizeof err);
        if (job) {
            gpu_render_wait(job);
            img = malloc(sizeof(float) * 3 * (size_t)rw * rh);
            gpu_render_read(job, img, NULL, NULL);
            gpu_render_read_alpha(job, alpha);
            gpu_render_free(job);
        }
    }
    if (!img) {
        RenderJob* job = render_start_ex(&s, &rc, 64, 0, err, sizeof err);
        if (job) {
            RenderStatus st;
            wait_render(job, &st);
            img = malloc(sizeof(float) * 3 * (size_t)rw * rh);
            render_read(job, img, NULL, NULL);
            render_read_alpha(job, alpha);
            render_free(job);
        }
    }
    // the footage of the frame behind the render (premultiplied color over the clip, linear)
    int fw = 0, fh = 0;
    uint8_t* fr = video_in_read_rgba(path, VIDEO_MOVIE, 1, &fw, &fh);
    for (int y = 0; img && fr && y < rh; y++)
        for (int x = 0; x < rw; x++) {
            int sx = (int)((x + 0.5f) * fw / rw), sy = (int)((y + 0.5f) * fh / rh);
            const uint8_t* q = &fr[((size_t)sy * fw + sx) * 4];
            float a = alpha[(size_t)y * rw + x];
            for (int k = 0; k < 3; k++)
                img[((size_t)y * rw + x) * 3 + k] += (1.0f - a) * kp_srgb_to_linear(q[k] / 255.0f);
        }
    free(fr);
    free(alpha);
    if (!img) {
        printf("keyplane-video: o render falhou (%s)\n", err);
        return 1;
    }
    uint8_t* rgba = malloc((size_t)rw * rh * 4);
    render_tonemap_image(img, rw, rh, 0.0f, VIEW_STANDARD, rgba);
    bool ok = png_write_rgba(out_png, rgba, rw, rh);
    printf("keyplane-video: %s (%dx%d, %s, %.1f s)\n", ok ? out_png : "falhou ao gravar", rw, rh, g_gpu_ok ? "GPU" : "CPU",
           tl_time_seconds() - t0);
    free(rgba), free(img);
    scene_clear(&s);
    keyplane_reset();
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    return ok ? 0 : 1;
}
