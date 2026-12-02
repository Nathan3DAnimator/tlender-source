// Grease Pencil in the final render (gpencil_render.c) and its parity with the viewport. Included by test_gpencil.c.
#include "cli.h"
#include "gpencil_internal.h"
#include "gpencil_render.h"
#include "image_read.h"

static float gpt_to_srgb(float c) {
    c = c < 0 ? 0 : c > 1 ? 1 : c;
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

// The render camera of a test view (the same eye, axes and half angles)
static void gpt_view_camera(const View3D* v, int w, int h, RenderCamera* c) {
    memset(c, 0, sizeof *c);
    c->pos = v->eye;
    c->fwd = v->forward;
    c->right = v->right;
    c->up = v->up;
    c->ortho = v->ortho;
    float half = tanf(v->fov * 0.5f);
    c->half_h = v->ortho ? v->dist * half : half;
    c->half_w = c->half_h * (float)w / (float)h;
    c->width = w;
    c->height = h;
}

// A line along X (z = 0, radius 0.1) in a new object
static int gpt_render_scene(Scene* s) {
    scene_init_empty(s);
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    GpData* g = object_gpencil(s, &s->objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    GpPoint* line = NULL;
    gp_drawing_stroke_mut(g->layers[0].frames[0].drawing, 0, &line);
    for (int i = 0; i < 5; i++) line[i].radius = 0.1f;
    int m = object_material(&s->objects[o], 0);
    s->materials[m].gp.stroke_rgba[0] = 0.5f;
    s->frame_current = 1;
    scene_update_world(s);
    return o;
}

static void gpt_fill_rgba(float* rgba, int n, float v, float a) {
    for (int i = 0; i < n; i++) rgba[4 * i] = rgba[4 * i + 1] = rgba[4 * i + 2] = v, rgba[4 * i + 3] = a;
}

static const float* gpt_at(const float* rgba, const View3D* v, vec3 p) {
    float x = 0, y = 0;
    view3d_project(v, p, &x, &y);
    return rgba + 4 * ((int)y * GPT_W + (int)x);
}

static void test_gpencil_composite(void) {
    static Scene s;
    int o = gpt_render_scene(&s);
    View3D v;
    gpt_small_view(&v);
    RenderCamera cam;
    gpt_view_camera(&v, GPT_W, GPT_H, &cam);
    static float rgba[GPT_W * GPT_H * 4];
    GpData* g = object_gpencil(&s, &s.objects[o]);

    gpt_fill_rgba(rgba, GPT_W * GPT_H, 0.2f, 1.0f);
    GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
    CHECK(snap != NULL, "snapshot");
    // the snapshot owns its arrays: the scene may change while the render runs
    gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 3, 0, 1, 1.0f, 0);
    CHECK(gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL) == 1, "um traço");
    const float* p = gpt_at(rgba, &v, v3(0.25f, 0, 0));
    CHECK(fabsf(p[0] - 0.5f) < 1e-5f && p[1] == 0.0f && p[3] == 1.0f, "a cor do traço, em linear: %g %g", p[0], p[1]);
    p = gpt_at(rgba, &v, v3(0.25f, 0, 0.3f));
    CHECK(p[0] == 0.2f && p[1] == 0.2f, "fora dele o render fica");
    CHECK(gpt_at(rgba, &v, v3(0, 0, 1.0f))[0] == 0.2f, "o traço feito depois não entra");
    // coverage: the height of the line in pixels is 2 radius, and its length ends with round caps
    float px = 1.0f / view3d_pixel_size(&v, v3(0, 0, 0)), cov = 0, covx = 0;
    float cx, cy;
    view3d_project(&v, v3(0.25f, 0, 0), &cx, &cy);
    for (int y = 0; y < GPT_H; y++) cov += (0.2f - rgba[4 * (y * GPT_W + (int)cx) + 1]) / 0.2f;
    for (int x = 0; x < GPT_W; x++) covx += (0.2f - rgba[4 * ((int)cy * GPT_W + x) + 1]) / 0.2f;
    CHECK(fabsf(cov - 0.2f * px) < 1.5f, "largura %g px (esperado %g)", cov, 0.2f * px);
    CHECK(fabsf(covx - 2.2f * px) < 2.0f, "comprimento com as pontas %g px (esperado %g)", covx, 2.2f * px);
    gp_render_snapshot_free(snap);
    gp_drawing_remove_stroke(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 1);

    // layer opacity, and a translucent stroke over itself at the joins doesn't blend twice
    g->layers[0].opacity = 0.5f;
    gp_settings_changed(g);
    gpt_fill_rgba(rgba, GPT_W * GPT_H, 0.2f, 1.0f);
    snap = gp_render_snapshot(&s, 1, NULL);
    gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL);
    gp_render_snapshot_free(snap);
    float lo = 1, hi = 0;
    for (int k = 0; k <= 40; k++) {
        const float* q = gpt_at(rgba, &v, v3(-0.9f + 0.045f * (float)k, 0, 0.01f));
        lo = q[1] < lo ? q[1] : lo, hi = q[1] > hi ? q[1] : hi;
    }
    CHECK(fabsf(lo - 0.1f) < 1e-4f && fabsf(hi - 0.1f) < 1e-4f, "opacidade 0,5 sem dobrar nas juntas: %g %g", lo, hi);

    // film transparent: the alpha takes the stroke's
    gpt_fill_rgba(rgba, GPT_W * GPT_H, 0.0f, 0.0f);
    snap = gp_render_snapshot(&s, 1, NULL);
    gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL);
    p = gpt_at(rgba, &v, v3(0.25f, 0, 0));
    CHECK(fabsf(p[3] - 0.5f) < 1e-4f && fabsf(p[0] - 0.25f) < 1e-4f && gpt_at(rgba, &v, v3(0, 0, 0.5f))[3] == 0.0f,
          "filme transparente: %g %g", p[3], p[0]);
    // a panoramic camera composites nothing
    RenderCamera pano = cam;
    pano.pano = 1;
    CHECK(gp_render_composite(snap, &pano, rgba, GPT_W, GPT_H, NULL) == -1, "panorâmica");
    gp_render_snapshot_free(snap);

    // hidden layer, hide_render, a frame before the first key: nothing to composite
    g->layers[0].hide = true;
    CHECK(gp_render_snapshot(&s, 1, NULL) == NULL, "camada oculta");
    g->layers[0].hide = false;
    s.objects[o].hide_render = true;
    CHECK(gp_render_snapshot(&s, 1, NULL) == NULL, "hide_render");
    s.objects[o].hide_render = false;
    CHECK(gp_render_snapshot(&s, 0, NULL) == NULL, "antes da primeira chave");
    // onion skins never go into the render
    gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[1].drawing, 5, -1.0f, 0.5f, -0.8f, 0);
    gpt_fill_rgba(rgba, GPT_W * GPT_H, 0.2f, 1.0f);
    snap = gp_render_snapshot(&s, 5, NULL);
    CHECK(gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL) == 1 && gpt_at(rgba, &v, v3(0.25f, 0, 0))[1] == 0.2f,
          "sem fantasmas no render");
    gp_render_snapshot_free(snap);
    scene_clear(&s);
}

// The old composite, written again as a plain reference (one stroke at a time over the image, its coverage the largest
// alpha of its triangles over the whole image, every vertex expanded per triangle): what the layer must give
static int gpt_reference(Scene* s, int object, const RenderCamera* cam, const View3D* v, float* rgba) {
    GpBuild b;
    GpSpan* spans = NULL;
    int span_count = 0, strokes = 0, last = -1;
    float* cover = calloc((size_t)GPT_W * GPT_H, 4 * sizeof *cover);
    if (!cover || !gp_build_object_spans(s, object, 1, false, &b, &spans, &span_count)) {
        free(cover);
        return -1;
    }
    GpPush pc;
    memset(&pc, 0, sizeof pc);
    mat4 model = object_matrix(&s->objects[object]);
    mat4 mvp = mat4_mul(v->viewproj, model); // the test view's matrix is the camera's (y down, as Vulkan)
    memcpy(pc.mvp, mvp.m, sizeof pc.mvp);
    vec3 eye = cam->ortho ? v3_scale(cam->fwd, -1.0f) : cam->pos;
    pc.eye[0] = eye.x, pc.eye[1] = eye.y, pc.eye[2] = eye.z, pc.eye[3] = cam->ortho ? 0.0f : 1.0f;
    pc.viewport[0] = GPT_W, pc.viewport[1] = GPT_H, pc.min_px = 0.5f;
    for (int k = 0; k < span_count; k++) {
        const GpSpan* sp = &spans[k];
        const GpDrawRange* r = &b.ranges[sp->range];
        int x0 = GPT_W, y0 = GPT_H, x1 = -1, y1 = -1;
        for (uint32_t t = sp->first_index; t + 3 <= sp->first_index + sp->index_count; t += 3) {
            GpVertexOut o[3];
            float x[3], y[3], iw[3];
            const GpGpuPoint* p[3];
            bool ok = true;
            for (int c = 0; c < 3; c++) {
                gp_expand_vertex(b.pts, b.pt_count, b.idx[t + c], &pc, &o[c]);
                p[c] = &b.pts[b.idx[t + c] >> 2];
                ok = ok && o[c].clip[3] > 1e-5f;
                if (!ok) break;
                iw[c] = 1.0f / o[c].clip[3];
                x[c] = (o[c].clip[0] * iw[c] * 0.5f + 0.5f) * GPT_W;
                y[c] = (o[c].clip[1] * iw[c] * 0.5f + 0.5f) * GPT_H;
            }
#define GPT_EDGE(a, b_, px, py) ((x[b_] - x[a]) * ((py) - y[a]) - (y[b_] - y[a]) * ((px) - x[a]))
            float area = ok ? GPT_EDGE(0, 1, x[2], y[2]) : 0.0f;
            if (!(fabsf(area) > 1e-8f)) continue;
            int ax = (int)floorf(fminf(x[0], fminf(x[1], x[2]))), bx = (int)ceilf(fmaxf(x[0], fmaxf(x[1], x[2])));
            int ay = (int)floorf(fminf(y[0], fminf(y[1], y[2]))), by = (int)ceilf(fmaxf(y[0], fmaxf(y[1], y[2])));
            for (int yy = ay < 0 ? 0 : ay; yy <= by && yy < GPT_H; yy++)
                for (int xx = ax < 0 ? 0 : ax; xx <= bx && xx < GPT_W; xx++) {
                    float px = (float)xx + 0.5f, py = (float)yy + 0.5f;
                    float b0 = GPT_EDGE(1, 2, px, py) / area, b1 = GPT_EDGE(2, 0, px, py) / area, b2 = 1.0f - b0 - b1;
                    if (b0 < -1e-5f || b1 < -1e-5f || b2 < -1e-5f) continue;
                    float w0 = b0 * iw[0], w1 = b1 * iw[1], w2 = b2 * iw[2], sum = w0 + w1 + w2;
                    w0 /= sum, w1 /= sum, w2 /= sum;
                    float cov = 1.0f, fade = 1.0f;
                    if (!(p[0]->flags & GPGPU_FILL)) {
                        fade = w0 * o[0].fade + w1 * o[1].fade + w2 * o[2].fade;
                        cov = gp_fragment_coverage(w0 * o[0].across + w1 * o[1].across + w2 * o[2].across,
                                                   w0 * o[0].along + w1 * o[1].along + w2 * o[2].along,
                                                   w0 * o[0].half_px + w1 * o[1].half_px + w2 * o[2].half_px,
                                                   p[0]->softness, true);
                    }
                    float a = (w0 * p[0]->color[3] + w1 * p[1]->color[3] + w2 * p[2]->color[3]) * r->opacity * fade * cov;
                    a = a > 1.0f ? 1.0f : a;
                    float* d = cover + 4 * (yy * GPT_W + xx);
                    if (!(a > d[3])) continue;
                    d[3] = a;
                    for (int c = 0; c < 3; c++) {
                        float col = w0 * p[0]->color[c] + w1 * p[1]->color[c] + w2 * p[2]->color[c];
                        d[c] = col + (r->tint[c] - col) * r->tint[3];
                    }
                    x0 = xx < x0 ? xx : x0, x1 = xx > x1 ? xx : x1, y0 = yy < y0 ? yy : y0, y1 = yy > y1 ? yy : y1;
                }
#undef GPT_EDGE
        }
        if (x1 < x0) continue;
        if (sp->stroke != last) strokes++;
        last = sp->stroke;
        for (int yy = y0; yy <= y1; yy++)
            for (int xx = x0; xx <= x1; xx++) {
                float* c = cover + 4 * (yy * GPT_W + xx);
                float a = c[3], *d = rgba + 4 * (yy * GPT_W + xx);
                if (a <= 0.0f) continue;
                for (int q = 0; q < 3; q++) d[q] = c[q] * a + d[q] * (1.0f - a);
                d[3] = a + d[3] * (1.0f - a);
                c[3] = 0.0f;
            }
    }
    gp_build_free(&b);
    free(spans);
    free(cover);
    return strokes;
}

// The layer: the same bytes with any number of bands, equal to the stroke by stroke reference, the planes as the
// interleaved over, cancel, the background task
static void test_gpencil_layer(void) {
    static Scene s;
    int o = gpt_render_scene(&s);
    float blue[4] = { 0.05f, 0.1f, 0.8f, 0.7f }, yellow[4] = { 0.9f, 0.7f, 0.05f, 0.6f };
    int m = scene_add_gp_material(&s, "Cheio", blue, yellow);
    s.objects[o].slot_count = 2;
    s.objects[o].mat_slots[1] = m;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    // more than one batch of vertices (1 500 strokes of 100 points), and a stroke bigger than a batch by itself
    GpPoint p[100];
    for (int k = 0; k < 1500; k++) {
        float cx = -1.6f + 3.2f * (float)((k * 37) % 101) / 100.0f, cz = -1.1f + 2.2f * (float)((k * 53) % 97) / 96.0f;
        for (int i = 0; i < 100; i++)
            p[i] = (GpPoint){ v3(cx + 0.003f * (float)i, 0, cz + 0.08f * sinf((float)(i + k) * 0.21f)), 0.006f, 0.8f };
        gp_drawing_add_stroke(d, p, 100, k % 5 == 0, k % 7 == 0);
    }
    const int giant = 140000;
    GpPoint* big = malloc(sizeof *big * (size_t)giant);
    CHECK(big != NULL, "memória do teste");
    if (!big) return;
    for (int i = 0; i < giant; i++) {
        float t = (float)i / (float)giant;
        big[i] = (GpPoint){ v3(-1.5f + 3.0f * t, 0, 0.9f * sinf(t * 40.0f)), 0.004f, 0.5f };
    }
    gp_drawing_add_stroke(d, big, giant, 1, false);
    free(big);
    for (int ortho = 0; ortho < 2; ortho++) {
        View3D v;
        gpt_small_view(&v);
        v.ortho = ortho != 0;
        if (!ortho) v.yaw += 0.4f, v.pitch += 0.2f;
        view3d_update(&v);
        RenderCamera cam;
        gpt_view_camera(&v, GPT_W, GPT_H, &cam);
        GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
        CHECK(snap != NULL, "snapshot");
        GpRenderLayer one, many;
        bool ok = gp_render_layer(snap, &cam, GPT_W, GPT_H, NULL, 1, NULL, &one);
        ok = gp_render_layer(snap, &cam, GPT_W, GPT_H, NULL, 16, NULL, &many) && ok;
        CHECK(ok && one.rgba && many.rgba && one.strokes == many.strokes && one.y0 == many.y0 && one.y1 == many.y1 &&
                  !memcmp(one.rgba, many.rgba, sizeof(float) * 4 * GPT_W * GPT_H),
              "1 e 16 faixas: os mesmos bytes (%d e %d traços)", one.strokes, many.strokes);
        static float a[GPT_W * GPT_H * 4], b[GPT_W * GPT_H * 4];
        gpt_fill_rgba(a, GPT_W * GPT_H, 0.2f, 0.5f);
        gpt_fill_rgba(b, GPT_W * GPT_H, 0.2f, 0.5f);
        gp_render_layer_over(&one, a);
        int ref = gpt_reference(&s, o, &cam, &v, b);
        float worst = 0.0f;
        int off = 0;
        double sum = 0.0;
        for (int i = 0; i < GPT_W * GPT_H * 4; i++) {
            float e = fabsf(a[i] - b[i]);
            worst = e > worst ? e : worst;
            sum += e;
            off += e > 2e-3f;
        }
        // the reference's matrix is the view's, not rebuilt from the camera: a few edge pixels differ by rounding
        CHECK(ref == one.strokes && sum / (GPT_W * GPT_H * 4) < 1e-4 && off < GPT_W * GPT_H / 200,
              "camada + over = composição traço a traço: %d e %d traços, média %g, pior %g, %d fora", one.strokes, ref,
              sum / (GPT_W * GPT_H * 4), worst, off);
        // the app's planes give the same pixels
        static float rgb[GPT_W * GPT_H * 3], alpha[GPT_W * GPT_H], rgb_in[GPT_W * GPT_H * 3], alpha_in[GPT_W * GPT_H];
        for (int i = 0; i < GPT_W * GPT_H; i++) {
            rgb_in[3 * i] = rgb_in[3 * i + 1] = rgb_in[3 * i + 2] = 0.2f;
            alpha_in[i] = 0.5f;
        }
        gp_render_layer_over_planes(&one, rgb_in, alpha_in, rgb, alpha);
        bool same = true;
        for (int i = 0; same && i < GPT_W * GPT_H; i++)
            same = !memcmp(rgb + 3 * i, a + 4 * i, 12) && alpha[i] == a[4 * i + 3];
        CHECK(same && rgb_in[0] == 0.2f, "planos = intercalado");
        gp_render_layer_over_planes(&one, rgb_in, alpha_in, rgb_in, alpha_in);
        CHECK(!memcmp(rgb_in, rgb, sizeof rgb) && !memcmp(alpha_in, alpha, sizeof alpha), "planos no lugar");
        gp_render_layer_free(&many);
        // cancel: false and nothing left
        volatile int32_t stop = 1;
        CHECK(!gp_render_layer(snap, &cam, GPT_W, GPT_H, NULL, 4, &stop, &many) && !many.rgba && !many.w, "cancelado");
        // the task: it takes the snapshot; its layer is made once
        GpRenderTask* t = gp_render_task_start(snap, &cam, GPT_W, GPT_H);
        CHECK(t != NULL, "tarefa");
        if (!t) gp_render_snapshot_free(snap);
        bool failed = true;
        const GpRenderLayer* l1 = gp_render_task_layer(t, true, &failed);
        const GpRenderLayer* l2 = gp_render_task_layer(t, false, NULL);
        CHECK(l1 && l1 == l2 && !failed && l1->rgba &&
                  !memcmp(l1->rgba, one.rgba, sizeof(float) * 4 * GPT_W * GPT_H),
              "a camada da tarefa, a mesma nas duas vezes");
        gp_render_task_free(t);
        gp_render_layer_free(&one);
        // freed while running: cancelled and joined
        for (int i = 0; i < 4; i++) {
            snap = gp_render_snapshot(&s, 1, NULL);
            t = gp_render_task_start(snap, &cam, 1920, 1080);
            CHECK(t != NULL, "tarefa %d", i);
            gp_render_task_free(t);
        }
    }
    scene_clear(&s);
}

// The four engines through the command line's render (--render): the stroke over each one's image, at its place
static void test_gpencil_engines(void) {
    static Scene s;
    gpt_render_scene(&s);
    scene_add_camera(&s, v3(0, -6, 0), v3(TL_DEG2RAD(90.0f), 0, 0));
    s.render.res_x = 160, s.render.res_y = 120, s.render.res_percent = 100;
    s.render.samples = 2;
    s.render.denoise = false;
    s.render.film_transparent = true;
    s.render.view_transform = 0;
    s.render.out.file_format = IMF_PNG;
    s.render.out.use_file_extension = true;
    s.frame_start = s.frame_end = 1;
    int engines[4] = { RENDER_ENGINE_RT, RENDER_ENGINE_RT, RENDER_ENGINE_X, RENDER_ENGINE_REALTIME };
    static const char* names[4] = { "Ray Tracing CPU", "Ray Tracing GPU", "Render X", "Tempo real" };
    GpuDevice dev;
    char err[400] = "";
    bool rt = gpu_device_create_headless(&dev, err, sizeof err); // needs ray queries
    if (rt) gpu_device_destroy(&dev);
    for (int e = 0; e < 4; e++) {
        bool needs_gpu = e == 1 || e == 3;
        if (needs_gpu && !rt) {
            printf("    %s: sem GPU com ray tracing\n", names[e]);
            continue;
        }
        s.render.engine = engines[e];
        s.render.device = e == 0 ? RENDER_CPU : RENDER_GPU;
        View3D view;
        gpt_front_view(&view);
        CHECK(scene_save_file(&s, &view, "gpencil_tmp_render.tlend", err, sizeof err), "salvar: %s", err);
        remove("gpencil_tmp_render_0001.png");
        CliJob j;
        cli_job_default(&j);
        snprintf(j.scene, sizeof j.scene, "gpencil_tmp_render.tlend");
        snprintf(j.output, sizeof j.output, "gpencil_tmp_render_####");
        j.frames_given = true;
        j.frame_start = j.frame_end = 1;
        j.overwrite = 1;
        j.device = e == 0 ? 0 : 1;
        CliStats st;
        memset(&st, 0, sizeof st);
        int res = cli_render_job(&j, NULL, 0, &st);
        CHECK(res == CLI_OK, "%s: render (%d)", names[e], res);
        ImageDecoded im;
        memset(&im, 0, sizeof im);
        bool ok = image_read_file("gpencil_tmp_render_0001.png", &im, err, sizeof err);
        ok = ok && im.rgba8;
        CHECK(ok && im.w == 160 && im.h == 120, "%s: imagem: %s", names[e], err);
        if (ok) { // the middle is on the line (the camera looks along +Y at it); above it the film is transparent
            const uint8_t* mid = im.rgba8 + 4 * (60 * 160 + 80);
            const uint8_t* top = im.rgba8 + 4 * (10 * 160 + 80);
            CHECK(mid[3] == 255 && mid[0] > 175 && mid[0] < 200 && mid[1] < 3 && top[3] == 0,
                  "%s: o traço (%d %d %d %d), fora transparente (%d)", names[e], mid[0], mid[1], mid[2], mid[3], top[3]);
            image_decoded_free(&im);
        }
        remove("gpencil_tmp_render_0001.png");
    }
    remove("gpencil_tmp_render.tlend");
    scene_clear(&s);
}

// A zigzag in the view's plane: five points whose turns change the direction by 150 degrees, radius 10 px. xy gets the
// points in pixels (from the view's top-left).
#define GPT_ZIG_N 5
#define GPT_ZIG_R 10.0f
static int gpt_zigzag(Scene* s, const View3D* v, float xy[GPT_ZIG_N][2]) {
    scene_init_empty(s);
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    GpData* g = object_gpencil(s, &s->objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    float ps = view3d_pixel_size(v, v3(0, 0, 0));
    GpPoint p[GPT_ZIG_N];
    for (int i = 0; i < GPT_ZIG_N; i++) { // 100 px segments at +75 and -75 degrees
        float dx = -51.76f + 25.882f * (float)i, dy = i & 1 ? 48.3f : -48.3f;
        p[i] = (GpPoint){ v3_add(v3_scale(v->right, dx * ps), v3_scale(v->up, dy * ps)), GPT_ZIG_R * ps, 1.0f };
        view3d_project(v, p[i].co, &xy[i][0], &xy[i][1]);
    }
    gp_drawing_add_stroke(g->layers[0].frames[0].drawing, p, GPT_ZIG_N, 0, false);
    s->frame_current = 1;
    scene_update_world(s);
    return o;
}

static float gpt_seg_dist(float x, float y, const float a[2], const float b[2]) {
    float dx = b[0] - a[0], dy = b[1] - a[1], t = ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float ex = x - a[0] - dx * t, ey = y - a[1] - dy * t;
    return sqrtf(ex * ex + ey * ey);
}

// Slice D (Onda 2): sharp turns are beveled: no spike beyond 1.5 radius + 1 px, no pinch below 0.9 radius at the turn
static void test_gpencil_bevel(void) {
    static Scene s;
    View3D v;
    gpt_small_view(&v);
    float xy[GPT_ZIG_N][2];
    gpt_zigzag(&s, &v, xy);
    RenderCamera cam;
    gpt_view_camera(&v, GPT_W, GPT_H, &cam);
    GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
    GpRenderLayer layer;
    bool ok = snap && gp_render_layer(snap, &cam, GPT_W, GPT_H, NULL, 4, NULL, &layer) && layer.rgba;
    CHECK(ok, "camada do zigue-zague");
    if (ok) {
        float farthest = 0.0f;
        for (int y = 0; y < GPT_H; y++)
            for (int x = 0; x < GPT_W; x++) {
                if (!(layer.rgba[4 * (y * GPT_W + x) + 3] > 0.02f)) continue;
                float best = 1e9f;
                for (int i = 0; i + 1 < GPT_ZIG_N; i++) {
                    float d = gpt_seg_dist((float)x + 0.5f, (float)y + 0.5f, xy[i], xy[i + 1]);
                    best = d < best ? d : best;
                }
                farthest = best > farthest ? best : farthest;
            }
        CHECK(farthest <= 1.5f * GPT_ZIG_R + 1.0f, "sem espinho: o mais longe a %.2f px do traço", farthest);
        // across each of the two segments of every turn, from the turn on: covered up to 0.9 radius on both sides
        int holes = 0, samples = 0;
        for (int i = 1; i + 1 < GPT_ZIG_N; i++)
            for (int e = -1; e <= 1; e += 2) {
                float dx = xy[i + e][0] - xy[i][0], dy = xy[i + e][1] - xy[i][1], len = sqrtf(dx * dx + dy * dy);
                dx /= len, dy /= len;
                for (int t = 1; t <= 30; t++)
                    for (int side = -1; side <= 1; side += 2) {
                        float off = (0.9f * GPT_ZIG_R - 0.75f) * (float)side;
                        int x = (int)(xy[i][0] + dx * (float)t - dy * off), y = (int)(xy[i][1] + dy * (float)t + dx * off);
                        samples++;
                        holes += x < 0 || y < 0 || x >= GPT_W || y >= GPT_H || layer.rgba[4 * (y * GPT_W + x) + 3] < 0.5f;
                    }
            }
        CHECK(holes == 0, "sem afinar na virada: %d de %d amostras sem cobertura", holes, samples);
        gp_render_layer_free(&layer);
    }
    gp_render_snapshot_free(snap);
    scene_clear(&s);
}

static void test_gpencil_render(void) {
    printf("grease pencil: render final\n");
    int live0 = gp_debug_live_drawings();
    test_gpencil_composite();
    test_gpencil_bevel();
    test_gpencil_layer();
    test_gpencil_engines();
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

// The viewport's layer (premultiplied linear) against the F12's layer of the same camera: the whole picture, the joins
// (pixels near the inner points of the lines) and the covered pixels
static void gpt_layer_parity(GpView* gv, const GpRenderSnap* snap, const RenderCamera* cam, Scene* s, const View3D* v,
                             bool ortho) {
    static float mine[GPT_W * GPT_H * 4], z[GPT_W * GPT_H];
    static uint8_t joins[GPT_W * GPT_H];
    GpRenderLayer f12;
    bool ok = gp_view_layer_read(gv, &G.ctx, 0, mine, z, GPT_W, GPT_H) &&
              gp_render_layer(snap, cam, GPT_W, GPT_H, NULL, 4, NULL, &f12) && f12.rgba;
    CHECK(ok, "as duas camadas");
    if (!ok) return;
    memset(joins, 0, sizeof joins);
    for (int o = 0; o < s->object_count; o++) {
        const GpData* g = object_gpencil_c(s, &s->objects[o]);
        for (int l = 0; g && l < g->layer_count; l++) {
            int at = gp_layer_frame_at(&g->layers[l], s->frame_current);
            const GpDrawing* d = at >= 0 ? g->layers[l].frames[at].drawing : NULL;
            for (int k = 0; d && k < d->stroke_count; k++) {
                const GpPoint* pts = NULL;
                const GpStroke* st = gp_drawing_stroke(d, k, &pts);
                for (int i = 0; i < st->count; i++) {
                    if (!st->cyclic && (i == 0 || i == st->count - 1)) continue;
                    float x, y;
                    if (!view3d_project(v, pts[i].co, &x, &y)) continue;
                    float rad = pts[i].radius / view3d_pixel_size(v, pts[i].co) + 2.0f;
                    for (int yy = (int)(y - rad); yy <= (int)(y + rad); yy++)
                        for (int xx = (int)(x - rad); xx <= (int)(x + rad); xx++)
                            if (xx >= 0 && yy >= 0 && xx < GPT_W && yy < GPT_H &&
                                hypotf((float)xx + 0.5f - x, (float)yy + 0.5f - y) <= rad)
                                joins[yy * GPT_W + xx] = 1;
                }
            }
        }
    }
    double all = 0, near_joins = 0;
    int jn = 0, both = 0, either = 0;
    for (int i = 0; i < GPT_W * GPT_H; i++) {
        double e = 0;
        for (int c = 0; c < 4; c++) e += fabsf(mine[4 * i + c] - f12.rgba[4 * i + c]) * 255.0 / 4.0;
        all += e;
        bool a = mine[4 * i + 3] > 0.25f, b = f12.rgba[4 * i + 3] > 0.25f;
        both += a && b;
        either += a || b;
        if (joins[i] && (mine[4 * i + 3] > 0.0f || f12.rgba[4 * i + 3] > 0.0f)) near_joins += e, jn++;
    }
    all /= GPT_W * GPT_H;
    near_joins /= jn ? jn : 1;
    double iou = either ? (double)both / either : 0.0;
    printf("    camada x F12, %s: erro médio %.3f/255, nas juntas %.3f/255 (%d pixels), IoU %.5f\n",
           ortho ? "ortográfica" : "perspectiva", all, near_joins, jn, iou);
    CHECK(all < 1.0 && jn > 500 && near_joins < 2.0 && iou >= 0.999, "camada x F12: %.3f, juntas %.3f, IoU %.5f", all,
          near_joins, iou);
    gp_render_layer_free(&f12);
}

// Slice E: color parity of the final picture. Where Grease Pencil lies over opaque Grease Pencil the strokes blend in
// linear like the F12 (the layer): at most 2/255 apart (straight into the window, the direct path, they are far apart).
// Over the SCENE the viewport lays the layer in display space (the window is UNORM, as every translucent thing in the
// viewport): the documented limit, locked here with its numbers.
static void gpt_color_parity(GpView* gv) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    float red[4] = { 0.8f, 0.05f, 0.03f, 1.0f }, green[4] = { 0.03f, 0.6f, 0.1f, 0.5f }, black[4] = { 0, 0, 0, 0.5f };
    int mr = scene_add_gp_material(&s, "Fundo", red, red), mg = scene_add_gp_material(&s, "Verde", green, green);
    int mk = scene_add_gp_material(&s, "Preto", black, black);
    s.materials[mr].gp.show_fill = true, s.materials[mr].gp.show_stroke = false;
    s.materials[mg].gp.show_fill = false, s.materials[mk].gp.show_fill = false;
    s.objects[o].slot_count = 3;
    s.objects[o].mat_slots[0] = mr, s.objects[o].mat_slots[1] = mg, s.objects[o].mat_slots[2] = mk;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    GpPoint square[4] = { { { -1.0f, 0, -0.6f }, 0.01f, 1 }, { { 0.4f, 0, -0.6f }, 0.01f, 1 }, { { 0.4f, 0, 0.6f }, 0.01f, 1 },
                          { { -1.0f, 0, 0.6f }, 0.01f, 1 } };
    GpPoint over[2] = { { { -0.9f, 0, 0.0f }, 0.1f, 1 }, { { 0.3f, 0, 0.0f }, 0.1f, 1 } };
    GpPoint bare[2] = { { { 0.7f, 0, 0.5f }, 0.1f, 1 }, { { 1.2f, 0, 0.5f }, 0.1f, 1 } };
    gp_drawing_add_stroke(d, square, 4, 0, true);
    gp_drawing_add_stroke(d, over, 2, 1, false);
    gp_drawing_add_stroke(d, bare, 2, 2, false);
    s.frame_current = 1;
    scene_update_world(&s);
    View3D v;
    gpt_small_view(&v);
    static uint8_t img[GPT_W * GPT_H * 4];
    static float rgba[GPT_W * GPT_H * 4];
    RenderCamera cam;
    gpt_view_camera(&v, GPT_W, GPT_H, &cam);
    float bgs = 128.0f / 255.0f, bg = powf((bgs + 0.055f) / 1.055f, 2.4f);
    gpt_fill_rgba(rgba, GPT_W * GPT_H, bg, 1.0f);
    GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
    gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL);
    gp_render_snapshot_free(snap);
    const float* want = gpt_at(rgba, &v, v3(-0.3f, 0, 0));
    int worst[2] = { 0, 0 };
    for (int direct = 1; direct >= 0; direct--) {
        G.direct = direct != 0;
        gpt_frame(gv, &s, &v, NULL, false, img);
        const uint8_t* got = gpt_pixel(img, &v, v3(-0.3f, 0, 0));
        for (int k = 0; k < 3; k++) {
            int e = abs((int)(gpt_to_srgb(want[k]) * 255.0f + 0.5f) - (int)got[k]);
            worst[direct] = e > worst[direct] ? e : worst[direct];
        }
    }
    printf("    verde a 0,5 sobre preenchimento opaco, viewport x F12: direto %d/255 -> camada %d/255\n", worst[1], worst[0]);
    CHECK(worst[0] <= 2 && worst[1] > 20, "mistura em linear sobre GP opaco: %d (direto %d)", worst[0], worst[1]);
    // the limit: half black straight over the gray background
    int view = gpt_pixel(img, &v, v3(0.95f, 0, 0.5f))[0];
    int f12 = (int)(gpt_to_srgb(gpt_at(rgba, &v, v3(0.95f, 0, 0.5f))[0]) * 255.0f + 0.5f);
    printf("    preto a 0,5 sobre o fundo 128 (limite do alvo UNORM): viewport %d, F12 %d\n", view, f12);
    CHECK(abs(view - 64) <= 2 && abs(f12 - 92) <= 2, "o over sobre a cena em espaço de tela: %d e %d", view, f12);
    scene_clear(&s);
}

// The F12 raster against the viewport read back from the same camera, in perspective and orthographic: fills, thick and
// thin lines, a dot, translucency and a layer's opacity
static void test_gpencil_parity(void) {
    printf("grease pencil: paridade viewport x F12\n");
    if (!gpt_gpu_init()) {
        printf("    (sem placa com fila gráfica: paridade não medida)\n");
        gpt_gpu_shutdown();
        return;
    }
    GpView* gv = gp_view_create(NULL, &G.ctx, G.pass);
    static Scene s;
    int o = gpt_render_scene(&s);
    float blue[4] = { 0.05f, 0.1f, 0.8f, 0.7f }, yellow[4] = { 0.9f, 0.7f, 0.05f, 1.0f };
    int m = scene_add_gp_material(&s, "Cheio", blue, yellow);
    s.objects[o].slot_count = 2;
    s.objects[o].mat_slots[1] = m;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    int l = gp_layer_add(g, NULL) >= 0 ? g->layer_active : 0;
    g->layers[l].opacity = 0.6f;
    gp_layer_frame_insert(&g->layers[l], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[l].frames[0].drawing;
    GpPoint far_dot = { { 60.0f, 0, 60.0f }, 0.01f, 1.0f }; // out of the view: they fill the first block
    for (int k = 0; k < GP_BLOCK_STROKES; k++) gp_drawing_add_stroke(d, &far_dot, 1, 0, false);
    GpPoint wave[40];
    for (int i = 0; i < 40; i++)
        wave[i] = (GpPoint){ v3(-1.2f + 0.062f * (float)i, 0.2f * sinf((float)i * 0.3f), 0.6f + 0.3f * sinf((float)i * 0.25f)),
                             0.02f + 0.002f * (float)(i % 20), 1.0f };
    gp_drawing_add_stroke(d, wave, 40, 1, false);
    GpPoint tri[3] = { { { -1.0f, 0, -0.9f }, 0.03f, 1 }, { { 0.2f, 0, -0.8f }, 0.03f, 1 }, { { -0.4f, 0, -0.15f }, 0.03f, 1 } };
    gp_drawing_add_stroke(d, tri, 3, 1, true);
    GpPoint dot = { { 0.8f, 0, -0.6f }, 0.2f, 1.0f }, thin[2] = { { { -1.3f, 0, 1.1f }, 0.001f, 1 }, { { 1.3f, 0, 1.2f }, 0.001f, 1 } };
    gp_drawing_add_stroke(d, &dot, 1, 0, false);
    gp_drawing_add_stroke(d, thin, 2, 0, false);
    static uint8_t img[GPT_W * GPT_H * 4];
    static float rgba[GPT_W * GPT_H * 4];
    // Two passes. "color": the scene as it is (translucent, colored), compared byte by byte. The viewport blends in the
    // window's sRGB values and the render in linear, so the half covered pixels differ by value, not by coverage:
    // "coverage" paints everything opaque white and measures the covered fraction of each pixel in each one's space.
    for (int run = 0; run < 4 && gv; run++) {
        int ortho = run & 1, coverage = run >> 1;
        if (run == 2) {
            for (int k = 0; k < s.material_count; k++)
                if (s.materials[k].is_gpencil)
                    for (int c = 0; c < 4; c++) s.materials[k].gp.stroke_rgba[c] = s.materials[k].gp.fill_rgba[c] = 1.0f;
            g->layers[l].opacity = 1.0f;
            gp_settings_changed(g);
        }
        View3D v;
        gpt_small_view(&v);
        v.ortho = ortho != 0;
        if (!ortho) v.yaw += 0.5f, v.pitch += 0.25f;
        view3d_update(&v);
        gpt_frame(gv, &s, &v, NULL, false, img);
        RenderCamera cam;
        gpt_view_camera(&v, GPT_W, GPT_H, &cam);
        float bgs = 128.0f / 255.0f, bg = powf((bgs + 0.055f) / 1.055f, 2.4f);
        gpt_fill_rgba(rgba, GPT_W * GPT_H, bg, 1.0f);
        GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
        gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL);
        if (!coverage) gpt_layer_parity(gv, snap, &cam, &s, &v, ortho != 0);
        gp_render_snapshot_free(snap);
        double err = 0;
        int both = 0, either = 0;
        for (int i = 0; i < GPT_W * GPT_H; i++) {
            if (coverage) {
                float cc = (rgba[4 * i] - bg) / (1.0f - bg), cg = ((float)img[4 * i] / 255.0f - bgs) / (1.0f - bgs);
                err += fabsf(cc - cg) * 255.0f;
                both += cc > 0.5f && cg > 0.5f;
                either += cc > 0.5f || cg > 0.5f;
            } else {
                for (int k = 0; k < 3; k++)
                    err += abs((int)(gpt_to_srgb(rgba[4 * i + k]) * 255.0f + 0.5f) - (int)img[4 * i + k]) / 3.0;
            }
        }
        err /= GPT_W * GPT_H;
        double iou = either ? (double)both / either : 0.0;
        if (coverage) {
            printf("    cobertura, %s: erro médio %.3f/255, IoU %.4f (%d pixels cobertos)\n",
                   ortho ? "ortográfica" : "perspectiva", err, iou, either);
            CHECK(either > 3000 && err < 2.0 && iou > 0.98, "paridade da cobertura: erro %.3f, IoU %.4f", err, iou);
        } else {
            printf("    cor, %s: erro médio %.3f/255\n", ortho ? "ortográfica" : "perspectiva", err);
            CHECK(err < 2.0, "paridade da cor: erro %.3f", err);
        }
    }
    scene_clear(&s);
    if (gv) gpt_color_parity(gv);
    // slice D: the beveled zigzag is the same shape in both
    for (int ortho = 0; ortho < 2 && gv; ortho++) {
        View3D v;
        gpt_small_view(&v);
        v.ortho = ortho != 0;
        if (!ortho) v.yaw += 0.5f, v.pitch += 0.25f;
        view3d_update(&v);
        float xy[GPT_ZIG_N][2];
        int zo = gpt_zigzag(&s, &v, xy);
        int zm = object_material(&s.objects[zo], 0);
        for (int c = 0; c < 4; c++) s.materials[zm].gp.stroke_rgba[c] = 1.0f;
        for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++)
            gpt_frame(gv, &s, &v, NULL, false, i + 1 == TL_FRAMES_IN_FLIGHT ? img : NULL);
        RenderCamera cam;
        gpt_view_camera(&v, GPT_W, GPT_H, &cam);
        float bgs = 128.0f / 255.0f, bg = powf((bgs + 0.055f) / 1.055f, 2.4f);
        gpt_fill_rgba(rgba, GPT_W * GPT_H, bg, 1.0f);
        GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
        gp_render_composite(snap, &cam, rgba, GPT_W, GPT_H, NULL);
        gp_render_snapshot_free(snap);
        int both = 0, either = 0;
        for (int i = 0; i < GPT_W * GPT_H; i++) {
            float cc = (rgba[4 * i] - bg) / (1.0f - bg), cg = ((float)img[4 * i] / 255.0f - bgs) / (1.0f - bgs);
            both += cc > 0.5f && cg > 0.5f;
            either += cc > 0.5f || cg > 0.5f;
        }
        double iou = either ? (double)both / either : 0.0;
        printf("    zigue-zague, %s: IoU %.5f (%d pixels)\n", ortho ? "ortográfica" : "perspectiva", iou, either);
        CHECK(either > 3000 && iou >= 0.999, "paridade do bevel: IoU %.5f", iou);
        scene_clear(&s);
    }
    if (gv) {
        vkDeviceWaitIdle(G.ctx.device);
        gp_view_destroy(gv, &G.ctx);
    }
    gpt_gpu_shutdown();
    CHECK(G.errors == 0, "erros de validação: %d", G.errors);
}
