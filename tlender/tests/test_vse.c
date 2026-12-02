// The video editor (seq_render.h, the sequencer's picture strips): `tlender_tests vse`. Against Blender 5.3's sequencer
// render (tools/vse_ref.py -> tests/data/vse/*.png: the same cases, by name), the strips' editing (effects following
// their inputs, deleting and duplicating with effects) and the .tlend v88 round trip.
#include "seq_render.h"
#include "sequencer.h"

static char g_vse_dir[1024];

static void vse_scene(Scene* s) {
    scene_init_default(s);
    s->render.res_x = 160;
    s->render.res_y = 90;
    s->render.res_percent = 100;
    s->fps = 24.0f;
    scene_sequencer(s);
}

static void vse_clear(Scene* s) {
    Sequencer* q = scene_sequencer(s);
    while (q->strip_count) seq_strip_remove(q, q->strip_count - 1);
}

static int vse_color(Scene* s, int ch, float r, float g, float b) {
    int i = seq_strip_add_visual(scene_sequencer(s), SEQ_TYPE_COLOR, ch, 1.0, 10.0, "c");
    if (i >= 0) {
        SeqVisual* v = &s->seq->strips[i].vis;
        v->color[0] = r, v->color[1] = g, v->color[2] = b;
    }
    return i;
}

static int vse_image(Scene* s, int ch, int fit) {
    char path[1100], err[160];
    snprintf(path, sizeof path, "%s/grad.png", g_vse_dir);
    int i = seq_add_image(s, path, ch, 1.0, false, fit, err, sizeof err);
    if (i >= 0) s->seq->strips[i].len = 10.0;
    return i;
}

// The frame against Blender's (premultiplied, both over nothing): mean and largest difference of the channels
static bool vse_compare(Scene* s, const char* name, double frame, float mean_tol) {
    char path[1100], err[160];
    snprintf(path, sizeof path, "%s/%s.png", g_vse_dir, name);
    int bw = 0, bh = 0;
    uint8_t* ref = png_read_rgba(path, &bw, &bh, err, sizeof err);
    if (!ref) {
        printf("  (sem a referência %s: rode tools/vse_ref.py)\n", name);
        return true;
    }
    float* px = malloc(sizeof(float) * 160 * 90 * 4);
    SeqRenderOptions o = { 160, 90, 1.0f, true };
    seq_render_frame(s, frame, &o, px);
    double sum = 0.0, worst = 0.0;
    for (int i = 0; bw == 160 && bh == 90 && i < 160 * 90; i++) {
        float a = ref[i * 4 + 3] / 255.0f;
        for (int c = 0; c < 4; c++) {
            float r = c < 3 ? ref[i * 4 + c] / 255.0f * a : a;
            float d = fabsf(fminf(fmaxf(px[i * 4 + c], 0.0f), 1.0f) - r);
            sum += d;
            if (d > worst) worst = d;
        }
    }
    double mean = sum / (160.0 * 90.0 * 4.0);
    bool ok = bw == 160 && bh == 90 && mean < mean_tol;
    CHECK(ok, "VSE %s contra o Blender: diferença média %.4f, maior %.3f (%dx%d)", name, mean, worst, bw, bh);
    if (!ok && bw == 160 && bh == 90) { // a few pixels of both (premultiplied), to see where they part
        static const int at[][2] = { { 80, 45 }, { 20, 20 }, { 140, 70 }, { 60, 40 } };
        for (int k = 0; k < 4; k++) {
            int i = at[k][1] * 160 + at[k][0];
            float ra = ref[i * 4 + 3] / 255.0f;
            printf("    (%d,%d) Blender %.3f %.3f %.3f %.3f  Tlender %.3f %.3f %.3f %.3f\n", at[k][0], at[k][1],
                   ref[i * 4] / 255.0f * ra, ref[i * 4 + 1] / 255.0f * ra, ref[i * 4 + 2] / 255.0f * ra, ra, px[i * 4],
                   px[i * 4 + 1], px[i * 4 + 2], px[i * 4 + 3]);
        }
    }
    if (!ok || getenv("TLENDER_VSE_KEEP")) { // the picture next to the reference, to look at
        uint8_t* mine = malloc(160 * 90 * 4);
        seq_frame_flatten(px, 160, 90, mine, NULL);
        snprintf(path, sizeof path, "vse_%s.png", name);
        png_write_rgba(path, mine, 160, 90);
        free(mine);
    }
    free(px);
    free(ref);
    return ok;
}

static void test_vse_blender(void) {
    static Scene s;
    vse_scene(&s);
    int a, b;
    vse_color(&s, 1, 0.9f, 0.2f, 0.1f);
    vse_compare(&s, "color", 1, 0.004f);
    vse_clear(&s);
    vse_color(&s, 1, 0.1f, 0.3f, 0.9f);
    b = vse_color(&s, 2, 0.2f, 0.9f, 0.3f);
    s.seq->strips[b].vis.opacity = 0.5f;
    vse_compare(&s, "alpha_over_half", 1, 0.004f);
    s.seq->strips[b].vis.blend = SEQ_BLEND_REPLACE;
    vse_compare(&s, "replace_half", 1, 0.004f);
    // the test image: fits, transforms, crop, mirror, color settings
    vse_clear(&s);
    a = vse_image(&s, 1, SEQ_FIT_ORIGINAL);
    vse_compare(&s, "image_original", 1, 0.004f);
    vse_clear(&s);
    vse_image(&s, 1, SEQ_FIT_FIT);
    vse_compare(&s, "image_fit", 1, 0.006f);
    vse_clear(&s);
    vse_image(&s, 1, SEQ_FIT_FILL);
    vse_compare(&s, "image_fill", 1, 0.006f);
    vse_clear(&s);
    vse_image(&s, 1, SEQ_FIT_STRETCH);
    vse_compare(&s, "image_stretch", 1, 0.006f);
    SeqVisual* v;
    vse_clear(&s);
    a = vse_image(&s, 1, SEQ_FIT_ORIGINAL);
    v = &s.seq->strips[a].vis;
    v->offset[0] = 20.0f, v->offset[1] = -10.0f, v->scale[0] = 0.5f, v->scale[1] = 0.75f;
    vse_compare(&s, "image_move_scale", 1, 0.006f);
    v->offset[0] = v->offset[1] = 0.0f, v->scale[0] = v->scale[1] = 1.0f, v->rotation = 30.0f;
    vse_compare(&s, "image_rotate", 1, 0.008f);
    v->origin[0] = v->origin[1] = 0.0f, v->rotation = -20.0f, v->scale[0] = v->scale[1] = 0.6f;
    vse_compare(&s, "image_origin", 1, 0.008f);
    v->origin[0] = v->origin[1] = 0.5f, v->rotation = 0.0f, v->scale[0] = v->scale[1] = 1.0f;
    v->crop[0] = 8, v->crop[1] = 4, v->crop[3] = 6, v->crop[2] = 10; // Blender's min_y is the bottom
    vse_compare(&s, "image_crop", 1, 0.004f);
    memset(v->crop, 0, sizeof v->crop);
    v->flip_x = v->flip_y = true;
    vse_compare(&s, "image_flip", 1, 0.004f);
    v->flip_y = false;
    vse_compare(&s, "image_flip_x", 1, 0.004f);
    v->rotation = 15.0f;
    vse_compare(&s, "image_flip_x_rot", 1, 0.008f);
    v->offset[0] = -12.0f, v->offset[1] = 6.0f, v->scale[0] = 1.2f, v->scale[1] = 0.9f;
    v->crop[0] = 4, v->crop[2] = 5; // Blender's min_x and max_y (the top)
    vse_compare(&s, "image_all", 1, 0.008f);
    memset(v->crop, 0, sizeof v->crop);
    v->offset[0] = v->offset[1] = 0.0f, v->scale[0] = v->scale[1] = 1.0f, v->rotation = 0.0f;
    v->flip_x = v->flip_y = false;
    v->saturation = 0.3f, v->multiply = 0.7f;
    vse_compare(&s, "image_color", 1, 0.006f);
    // every blend mode of a color over the image
    static const struct { int mode; const char* name; } modes[] = {
        { SEQ_BLEND_DARKEN, "blend_darken" }, { SEQ_BLEND_MULTIPLY, "blend_multiply" }, { SEQ_BLEND_BURN, "blend_burn" },
        { SEQ_BLEND_LINEAR_BURN, "blend_linear_burn" }, { SEQ_BLEND_LIGHTEN, "blend_lighten" },
        { SEQ_BLEND_SCREEN, "blend_screen" }, { SEQ_BLEND_DODGE, "blend_dodge" }, { SEQ_BLEND_ADD, "blend_add" },
        { SEQ_BLEND_OVERLAY, "blend_overlay" }, { SEQ_BLEND_SOFT_LIGHT, "blend_soft_light" },
        { SEQ_BLEND_HARD_LIGHT, "blend_hard_light" }, { SEQ_BLEND_VIVID_LIGHT, "blend_vivid_light" },
        { SEQ_BLEND_LINEAR_LIGHT, "blend_linear_light" }, { SEQ_BLEND_PIN_LIGHT, "blend_pin_light" },
        { SEQ_BLEND_DIFFERENCE, "blend_difference" }, { SEQ_BLEND_EXCLUSION, "blend_exclusion" },
        { SEQ_BLEND_SUBTRACT, "blend_subtract" }, { SEQ_BLEND_HUE, "blend_hue" },
        { SEQ_BLEND_SATURATION, "blend_saturation" }, { SEQ_BLEND_COLOR, "blend_color" }, { SEQ_BLEND_VALUE, "blend_value" },
        { SEQ_BLEND_ALPHA_UNDER, "blend_alpha_under" }, { SEQ_BLEND_GAMMA_CROSS, "blend_gamma_cross" },
        { SEQ_BLEND_CROSS, "blend_cross" },
    };
    for (size_t m = 0; m < sizeof modes / sizeof modes[0]; m++) {
        vse_clear(&s);
        vse_image(&s, 1, SEQ_FIT_ORIGINAL);
        b = vse_color(&s, 2, 0.8f, 0.3f, 0.6f);
        s.seq->strips[b].vis.blend = modes[m].mode;
        s.seq->strips[b].vis.opacity = 0.7f;
        vse_compare(&s, modes[m].name, 1, 0.01f);
    }
    // the effects of the image and a color at a fixed factor 0.4
    static const struct { int type; const char* name; } fx[] = {
        { SEQ_TYPE_CROSS, "effect_cross" }, { SEQ_TYPE_GAMMA_CROSS, "effect_gamma_cross" }, { SEQ_TYPE_ADD, "effect_add" },
        { SEQ_TYPE_SUBTRACT, "effect_subtract" }, { SEQ_TYPE_MULTIPLY, "effect_multiply" },
        { SEQ_TYPE_ALPHA_OVER, "effect_alpha_over" }, { SEQ_TYPE_ALPHA_UNDER, "effect_alpha_under" },
    };
    for (size_t k = 0; k < sizeof fx / sizeof fx[0]; k++) {
        vse_clear(&s);
        a = vse_image(&s, 1, SEQ_FIT_ORIGINAL);
        b = vse_color(&s, 2, 0.8f, 0.3f, 0.6f);
        int e = seq_effect_add(s.seq, fx[k].type, a, b);
        CHECK(e >= 0 && s.seq->strips[e].channel == 3, "efeito %s no canal 3", fx[k].name);
        if (e < 0) continue;
        s.seq->strips[e].vis.default_fade = false;
        s.seq->strips[e].vis.effect_fac = 0.4f;
        vse_compare(&s, fx[k].name, 1, 0.01f);
    }
    static const struct { int type; const char* name; } wipes[] = {
        { SEQ_WIPE_SINGLE, "wipe_single" }, { SEQ_WIPE_DOUBLE, "wipe_double" }, { SEQ_WIPE_IRIS, "wipe_iris" },
        { SEQ_WIPE_CLOCK, "wipe_clock" },
    };
    for (size_t k = 0; k < sizeof wipes / sizeof wipes[0]; k++) {
        vse_clear(&s);
        a = vse_color(&s, 1, 0.1f, 0.3f, 0.9f);
        b = vse_color(&s, 2, 0.9f, 0.8f, 0.1f);
        int e = seq_effect_add(s.seq, SEQ_TYPE_WIPE, a, b);
        if (e < 0) continue;
        SeqVisual* w = &s.seq->strips[e].vis;
        w->default_fade = false, w->effect_fac = 0.5f, w->wipe_type = wipes[k].type, w->wipe_blur = 0.0f;
        vse_compare(&s, wipes[k].name, 1, 0.03f);
    }
    vse_clear(&s);
    a = vse_color(&s, 1, 0.1f, 0.3f, 0.9f);
    b = vse_color(&s, 2, 0.9f, 0.8f, 0.1f);
    seq_effect_add(s.seq, SEQ_TYPE_CROSS, a, b);
    vse_compare(&s, "cross_fade_frame4", 4, 0.004f); // the default fade: (4 - 1) / 10
    scene_clear(&s);
}

// Effects follow their inputs, lose a deleted one, are copied with them; split, the text, the file
static void test_vse_editing(void) {
    static Scene s;
    vse_scene(&s);
    Sequencer* q = s.seq;
    int a = vse_color(&s, 1, 1, 0, 0), b = vse_color(&s, 2, 0, 1, 0);
    q->strips[b].start = 5.0; // overlap 5..11
    int e = seq_effect_add(q, SEQ_TYPE_CROSS, a, b);
    CHECK(e >= 0 && q->strips[e].start == 5.0 && q->strips[e].len == 6.0, "o efeito cobre a sobreposição: %g + %g",
          e >= 0 ? q->strips[e].start : -1.0, e >= 0 ? q->strips[e].len : -1.0);
    // moving the second input moves the effect
    seq_select_all(q, 1);
    q->strips[b].select = true;
    SeqXform x;
    if (seq_transform_begin(q, &x, SEQX_MOVE, 1.0, 1, 250)) {
        seq_transform_apply(q, &x, 2.0, 0, 0.0, true);
        seq_transform_end(q, &x, true);
    }
    CHECK(q->strips[e].start == 7.0 && q->strips[e].len == 4.0, "o efeito segue a entrada: %g + %g", q->strips[e].start,
          q->strips[e].len);
    // duplicating both inputs and the effect: the copy's inputs are the copies
    seq_select_all(q, 0);
    int before = q->strip_count;
    seq_duplicate_selected(q);
    int ce = -1;
    for (int i = before; i < q->strip_count; i++)
        if (q->strips[i].type == SEQ_TYPE_CROSS) ce = i;
    CHECK(ce >= 0 && q->strips[ce].vis.input1 >= before && q->strips[ce].vis.input2 >= before,
          "duplicar o efeito com as entradas: as entradas da cópia são as cópias (%d %d)", ce >= 0 ? q->strips[ce].vis.input1 : -9,
          ce >= 0 ? q->strips[ce].vis.input2 : -9);
    // deleting an input: the effect loses it, the indices after it move down
    seq_strip_remove(q, a);
    CHECK(q->strips[e - 1].vis.input1 == -1 && q->strips[e - 1].vis.input2 == b - 1, "excluir uma entrada: %d %d",
          q->strips[e - 1].vis.input1, q->strips[e - 1].vis.input2);
    // the text draws something
    int tw = 0, th = 0;
    float* mask = seq_text_mask("Tlender", 40.0f, 0.0f, &tw, &th);
    double cov = 0.0;
    for (int i = 0; mask && i < tw * th; i++) cov += mask[i];
    CHECK(mask && tw > 60 && th >= 40 && cov > 200.0, "texto: %dx%d, cobertura %.0f", tw, th, cov);
    free(mask);
    float* wrap = seq_text_mask("um texto que quebra em linhas", 30.0f, 120.0f, &tw, &th);
    CHECK(wrap && tw <= 124 && th > 60, "texto com quebra: %dx%d", tw, th);
    free(wrap);
    // a text strip in the frame: white pixels where the text is, the box behind it
    vse_clear(&s);
    int t = seq_strip_add_visual(q, SEQ_TYPE_TEXT, 1, 1.0, 10.0, NULL);
    snprintf(q->strips[t].vis.text, sizeof q->strips[t].vis.text, "Tlender");
    q->strips[t].vis.font_size = 30.0f;
    q->strips[t].vis.box = true;
    float* px = malloc(sizeof(float) * 160 * 90 * 4);
    SeqRenderOptions o = { 160, 90, 1.0f, true };
    seq_render_frame(&s, 1, &o, px);
    int white = 0, boxed = 0;
    for (int i = 0; i < 160 * 90; i++) {
        white += px[i * 4] > 0.9f && px[i * 4 + 3] > 0.9f;
        boxed += px[i * 4 + 3] > 0.9f;
    }
    CHECK(white > 50 && boxed > white && px[(45 * 160 + 2) * 4 + 3] == 0.0f, "strip de texto: %d pixels do texto, %d com a caixa",
          white, boxed);
    // a split visual strip renders the same on both sides
    vse_clear(&s);
    int c = vse_color(&s, 1, 0.3f, 0.6f, 0.9f);
    q->strips[c].vis.opacity = 0.8f;
    int r = seq_split_strip(q, c, 5.0, false);
    CHECK(r >= 0 && q->strips[r].type == SEQ_TYPE_COLOR && q->strips[r].vis.opacity == 0.8f, "cortar uma strip de cor");
    seq_render_frame(&s, 7, &o, px);
    CHECK(fabsf(px[0] - 0.3f * 0.8f) < 1e-4f, "depois do corte: %.3f", px[0]);
    // the .tlend round trip (v88): every kind of strip and its settings
    vse_clear(&s);
    a = vse_image(&s, 1, SEQ_FIT_FIT);
    b = vse_color(&s, 2, 0.5f, 0.25f, 0.125f);
    q->strips[a].vis.rotation = 12.5f;
    q->strips[a].vis.crop[2] = 3;
    q->strips[a].vis.flip_x = true;
    q->strips[b].vis.blend = SEQ_BLEND_SCREEN;
    seq_strip_key(&q->strips[b], 2, 3.0);
    e = seq_effect_add(q, SEQ_TYPE_WIPE, a, b);
    q->strips[e].vis.wipe_type = SEQ_WIPE_CLOCK;
    t = seq_strip_add_visual(q, SEQ_TYPE_TEXT, 5, 1.0, 10.0, NULL);
    snprintf(q->strips[t].vis.text, sizeof q->strips[t].vis.text, "linha 1\nlinha \\2");
    s.use_sequencer = false;
    static View3D view;
    char err[256] = "";
    bool saved = scene_save_file(&s, &view, "vse_ida_volta.tlend", err, sizeof err);
    static Scene l;
    bool loaded = saved && scene_load_file(&l, &view, "vse_ida_volta.tlend", err, sizeof err);
    CHECK(saved && loaded, ".tlend v88 com o editor de vídeo: %s", err);
    if (loaded && l.seq && l.seq->strip_count == q->strip_count) {
        const Sequencer* p = l.seq;
        CHECK(p->strips[a].type == SEQ_TYPE_IMAGE && strcmp(p->strips[a].vis.path, q->strips[a].vis.path) == 0 &&
                  p->strips[a].vis.rotation == 12.5f && p->strips[a].vis.crop[2] == 3 && p->strips[a].vis.flip_x &&
                  p->strips[a].vis.scale[0] == q->strips[a].vis.scale[0],
              "ida e volta: a imagem (%s)", p->strips[a].vis.path);
        CHECK(p->strips[b].vis.blend == SEQ_BLEND_SCREEN && p->strips[b].vis.color[1] == 0.25f &&
                  p->strips[b].vis.opacity_curve.count == 1,
              "ida e volta: a cor, o modo e a key da opacidade");
        CHECK(p->strips[e].type == SEQ_TYPE_WIPE && p->strips[e].vis.input1 == a && p->strips[e].vis.input2 == b &&
                  p->strips[e].vis.wipe_type == SEQ_WIPE_CLOCK,
              "ida e volta: o wipe e as entradas");
        CHECK(strcmp(p->strips[t].vis.text, "linha 1\nlinha \\2") == 0, "ida e volta: o texto com quebra e barra");
        CHECK(!l.use_sequencer, "ida e volta: Pós-processamento > Sequenciador desligado");
    } else {
        CHECK(false, "ida e volta: %d strips", loaded && l.seq ? l.seq->strip_count : -1);
    }
    if (loaded) scene_clear(&l);
    free(px);
    scene_clear(&s);
}

// Blender's own project (tools/vse_ref.py: vse_project.blend) imported and rendered at frames 5 and 15 against its render
static void test_vse_import(void) {
    static Scene s;
    char path[1100], err[256] = "";
    snprintf(path, sizeof path, "%s/vse_project.blend", g_vse_dir);
    scene_init_default(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    BlendImport imp;
    memset(&imp, 0, sizeof imp);
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    CHECK(ok, "importar o projeto do VSE do Blender: %s", err);
    if (!ok) return;
    const Sequencer* q = s.seq;
    int types[SEQ_TYPE_COUNT] = { 0 };
    for (int i = 0; q && i < q->strip_count; i++) types[q->strips[i].type]++;
    CHECK(q && q->strip_count == 5 && types[SEQ_TYPE_COLOR] == 2 && types[SEQ_TYPE_IMAGE] == 1 && types[SEQ_TYPE_TEXT] == 1 &&
              types[SEQ_TYPE_GAMMA_CROSS] == 1 && imp.picture_strips == 5 && s.use_sequencer,
          "o projeto importado: %d strips (%d de imagem), sequenciador %d", q ? q->strip_count : 0, imp.picture_strips,
          s.use_sequencer);
    for (int i = 0; q && i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (t->type == SEQ_TYPE_IMAGE)
            CHECK(t->vis.blend == SEQ_BLEND_SCREEN && fabsf(t->vis.opacity - 0.8f) < 1e-4f && t->vis.flip_x && !t->vis.flip_y && // blend %d
                      fabsf(t->vis.rotation - 15.0f) < 1e-3f && t->vis.offset[0] == -12.0f && t->vis.crop[0] == 4 &&
                      t->vis.crop[2] == 5,
                  "a imagem: modo %d (Tela %d) %.2f, espelho %d/%d, rotação %.4f, posição %g, corte %d %d %d %d", t->vis.blend, SEQ_BLEND_SCREEN, t->vis.opacity,
                  t->vis.flip_x, t->vis.flip_y, t->vis.rotation, t->vis.offset[0], t->vis.crop[0], t->vis.crop[1],
                  t->vis.crop[2], t->vis.crop[3]);
        if (t->type == SEQ_TYPE_TEXT)
            CHECK(strcmp(t->vis.text, "Tlender") == 0 && t->vis.font_size == 20.0f && fabsf(t->vis.location[1] - 0.2f) < 1e-5f,
                  "o texto: \"%s\" %g px em %.2f", t->vis.text, t->vis.font_size, t->vis.location[1]);
        if (t->type == SEQ_TYPE_GAMMA_CROSS)
            CHECK(t->vis.input1 >= 0 && t->vis.input2 >= 0 && q->strips[t->vis.input1].type == SEQ_TYPE_COLOR &&
                      t->start == 11.0 && t->len == 10.0,
                  "o efeito: entradas %d %d, %g + %g", t->vis.input1, t->vis.input2, t->start, t->len);
    }
    // the text's font is not Blender's: a little more difference where it is
    vse_compare(&s, "project_f5", 5, 0.012f);
    vse_compare(&s, "project_f15", 15, 0.012f);
    blend_import_free(&imp);
    scene_clear(&s);
}

// tlender_tests vse-scene <folder>: an edit for the UI tests (vse_scene.tlend): a 640 x 360 MP4 (96 frames) fitted over a
// color, a title, the test image turned and moved from frame 49, and a cross from the movie into a color at the end;
// Post Processing > Sequencer on, the output an MP4 in the folder.
static int make_vse_scene(const char* dir) {
    io_make_dir(dir);
    char movie[600], file[600], err[256] = "";
    snprintf(movie, sizeof movie, "%s/filme.mp4", dir);
    snprintf(file, sizeof file, "%s/vse_scene.tlend", dir);
    if (!video_write_test(movie, VID_MPEG4, VCODEC_H264, VQ_HIGH, 96, 640, 360, 24.0)) return 1;
    static Scene s;
    scene_init_default(&s);
    s.frame_end = 96;
    s.render.res_x = 1280, s.render.res_y = 720, s.render.res_percent = 100;
    Sequencer* q = scene_sequencer(&s);
    int bg = seq_strip_add_visual(q, SEQ_TYPE_COLOR, 1, 1.0, 96.0, "Fundo");
    q->strips[bg].vis.color[0] = 0.08f, q->strips[bg].vis.color[1] = 0.1f, q->strips[bg].vis.color[2] = 0.2f;
    int mv = seq_add_movie(&s, movie, 2, 1.0, false, SEQ_FIT_FIT, err, sizeof err);
    if (mv < 0) {
        printf("filme: %s\n", err);
        return 1;
    }
    q->strips[mv].vis.scale[0] *= 0.8f, q->strips[mv].vis.scale[1] *= 0.8f;
    int t = seq_strip_add_visual(q, SEQ_TYPE_TEXT, 3, 1.0, 96.0, "Titulo");
    snprintf(q->strips[t].vis.text, sizeof q->strips[t].vis.text, "Tlender: editor de vídeo");
    q->strips[t].vis.location[1] = 0.1f, q->strips[t].vis.font_size = 48.0f, q->strips[t].vis.shadow = true;
    snprintf(g_vse_dir, sizeof g_vse_dir, "%s/tests/data/vse", TLENDER_SOURCE_DIR);
    int im = vse_image(&s, 4, SEQ_FIT_ORIGINAL);
    if (im >= 0) {
        q->strips[im].start = 49.0, q->strips[im].len = 48.0;
        q->strips[im].vis.offset[0] = 380.0f, q->strips[im].vis.offset[1] = 200.0f, q->strips[im].vis.rotation = 20.0f;
        q->strips[im].vis.scale[0] = q->strips[im].vis.scale[1] = 3.0f;
        q->strips[im].fade_in = 12.0f;
    }
    int end = seq_strip_add_visual(q, SEQ_TYPE_COLOR, 5, 72.0, 25.0, "Fim");
    q->strips[end].vis.color[0] = 0.9f, q->strips[end].vis.color[1] = 0.4f, q->strips[end].vis.color[2] = 0.1f;
    seq_effect_add(q, SEQ_TYPE_CROSS, mv, end);
    s.render.out.file_format = IMF_FFMPEG;
    snprintf(s.render.out.filepath, sizeof s.render.out.filepath, "%s/saida_", dir);
    static View3D view;
    bool ok = scene_save_file(&s, &view, file, err, sizeof err);
    printf("%s: %s (%d strips)\n", file, ok ? "gravado" : err, q->strip_count);
    // frames 60 (the movie, the title, the image) and 80 (the cross into the color) as PNGs next to it, to look at
    float* px = malloc(sizeof(float) * 1280 * 720 * 4);
    uint8_t* rgba = malloc(1280 * 720 * 4);
    if (px && rgba) {
        SeqRenderOptions o = { 1280, 720, 1.0f, true };
        for (int f = 60; f <= 80; f += 20) {
            seq_render_frame(&s, f, &o, px);
            seq_frame_flatten(px, 1280, 720, rgba, NULL);
            snprintf(file, sizeof file, "%s/quadro_%d.png", dir, f);
            png_write_rgba(file, rgba, 1280, 720);
        }
    }
    free(px);
    free(rgba);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_vse_all(void) {
    snprintf(g_vse_dir, sizeof g_vse_dir, "%s/tests/data/vse", TLENDER_SOURCE_DIR);
    test_vse_blender();
    test_vse_editing();
    test_vse_import();
}
