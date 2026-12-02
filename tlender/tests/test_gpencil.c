// Grease Pencil (notas-dev/grease-pencil.md). Modes: gpencil (data), and one per slice.
#include "gpencil.h"
#include "gpencil_material.h"
#include "gpencil_draw.h"
#include "gpencil_undo.h"
#include "gpencil_edit.h"
#include "clipboard.h"
#include "blend_export.h"
#include "io_abc.h"
#include "io_common.h"
#include "io_fbx.h"
#include "io_gltf.h"
#include "io_obj.h"
#include "io_usd.h"
#include "viewport_hash.h"

// A stroke of n points along X from x0, step dx, at height z
static int gpt_line(GpDrawing* d, int n, float x0, float dx, float z, int mat) {
    GpPoint p[64];
    for (int i = 0; i < n && i < 64; i++) {
        p[i].co = v3(x0 + dx * (float)i, 0.0f, z);
        p[i].radius = 0.05f;
        p[i].opacity = 1.0f;
    }
    return gp_drawing_add_stroke(d, p, n < 64 ? n : 64, mat, false);
}

// Stroke k of a drawing (the test knows it exists) and one of its points
static const GpStroke* gpt_s(const GpDrawing* d, int k) { return gp_drawing_stroke(d, k, NULL); }
static GpPoint gpt_p(const GpDrawing* d, int k, int i) {
    const GpPoint* pts = NULL;
    gp_drawing_stroke(d, k, &pts);
    return pts[i];
}

// The area of stroke k's fill; *count: its triangles (-1 on failure)
static float gpt_tri_area(GpDrawing* d, int k, int* count) {
    int local, b = gp_drawing_block_of(d, k, &local);
    const uint32_t* tris = NULL;
    int n = b >= 0 ? gp_block_fill(d->blocks[b], local, &tris) : -1;
    if (count) *count = n;
    float a = 0;
    for (int t = 0; t < n; t++) {
        const GpPoint* pts = d->blocks[b]->points;
        vec3 p0 = pts[tris[3 * t]].co, p1 = pts[tris[3 * t + 1]].co, p2 = pts[tris[3 * t + 2]].co;
        a += v3_len(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0))) * 0.5f;
    }
    return a;
}

// The blocks keep the limits, the prefix sums and the totals
static bool gpt_blocks_ok(const GpDrawing* d) {
    int strokes = 0, points = 0;
    for (int b = 0; b < d->block_count; b++) {
        const GpBlock* bk = d->blocks[b];
        if (bk->stroke_count < 1 || d->block_first[b] != strokes) return false;
        int at = 0;
        for (int k = 0; k < bk->stroke_count; k++) {
            if (bk->strokes[k].first != at) return false;
            at += bk->strokes[k].count;
        }
        if (at != bk->point_count || bk->point_count > bk->point_cap) return false;
        strokes += bk->stroke_count, points += bk->point_count;
    }
    return strokes == d->stroke_count && points == d->point_count &&
           (!d->block_count || d->block_first[d->block_count] == strokes);
}

// A stroke of n points whose first point's x is tag
static int gpt_tagged(GpDrawing* d, int n, float tag) {
    static GpPoint p[5000];
    for (int i = 0; i < n; i++) p[i] = (GpPoint){ v3(tag + (float)i * 1e-3f, 0, 0), 0.01f, 1.0f };
    return gp_drawing_add_stroke(d, p, n, 0, false);
}

// Onda 1: the blocks (sizes, sharing, copy on write of one block only, replace and remove, the memory counters)
static void test_gpencil_blocks(void) {
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    size_t mem0 = gp_block_memory();
    int64_t cap0 = gp_debug_point_cap();
    GpDrawing* d = gp_drawing_new();
    for (int k = 0; k < 100; k++) gpt_tagged(d, 100, (float)k);
    CHECK(gpt_blocks_ok(d) && d->block_count == 5 && d->blocks[0]->stroke_count == 20 && d->stroke_count == 100,
          "blocos de 2048 pontos: %d", d->block_count);
    CHECK(gp_debug_point_cap() - cap0 <= 5 * GP_BLOCK_POINTS, "sem folga além do bloco: %lld",
          (long long)(gp_debug_point_cap() - cap0));
    CHECK(gpt_tagged(d, 5000, 100.0f) == 100 && gpt_tagged(d, 3, 101.0f) == 101 && d->block_count == 7 &&
              d->blocks[5]->point_count == 5000,
          "um traço longo ganha um bloco só dele (%d blocos)", d->block_count);
    for (int k = 0; k < 130; k++) gpt_tagged(d, 1, 200.0f);
    CHECK(gpt_blocks_ok(d) && d->blocks[6]->stroke_count == GP_BLOCK_STROKES && d->block_count == 8,
          "no máximo 128 traços: %d", d->blocks[6]->stroke_count);
    int local = -1;
    CHECK(gp_drawing_block_of(d, 0, &local) == 0 && local == 0 && gp_drawing_block_of(d, 21, &local) == 1 && local == 1 &&
              gp_drawing_block_of(d, d->stroke_count, &local) == -1 && !gp_drawing_stroke(d, -1, NULL),
          "block_of");
    CHECK(gpt_p(d, 21, 0).co.x == 21.0f, "o traço 21");

    // the clone shares every block: no point copied
    int blocks = gp_debug_live_blocks();
    int64_t cap = gp_debug_point_cap();
    GpDrawing* c = gp_drawing_clone(d);
    CHECK(c && gp_debug_live_blocks() == blocks && gp_debug_point_cap() == cap && c->blocks[0] == d->blocks[0] &&
              d->blocks[0]->refcount == 2 && c->revision != d->revision && gpt_blocks_ok(c),
          "clone compartilha os blocos");
    // a new stroke clones only the last block (to its size plus the stroke)
    uint64_t rev0 = d->blocks[0]->revision, rev_last = d->blocks[d->block_count - 1]->revision;
    int last_points = d->blocks[d->block_count - 1]->point_count;
    CHECK(gpt_tagged(c, 100, 300.0f) >= 0 && gp_debug_live_blocks() == blocks + 1 &&
              gp_debug_point_cap() == cap + last_points + 100 && c->blocks[0] == d->blocks[0] &&
              c->blocks[c->block_count - 1] != d->blocks[d->block_count - 1] && d->blocks[0]->revision == rev0 &&
              d->blocks[d->block_count - 1]->revision == rev_last && d->stroke_count + 1 == c->stroke_count,
          "traço novo: só o último bloco é copiado (%lld pontos)", (long long)(gp_debug_point_cap() - cap));
    // writing a stroke's settings clones its block only
    GpStroke* st = gp_drawing_stroke_mut(c, 25, NULL);
    CHECK(st != NULL, "stroke_mut");
    if (st) st->softness = 0.5f;
    CHECK(c->blocks[1] != d->blocks[1] && c->blocks[2] == d->blocks[2] && gpt_s(d, 25)->softness == 0.0f &&
              gpt_s(c, 25)->softness == 0.5f,
          "stroke_mut copia um bloco");
    // replace: the pieces in place, the other strokes in order; 0 pieces removes
    GpPoint pcs[5];
    for (int i = 0; i < 5; i++) pcs[i] = (GpPoint){ v3(500.0f + (float)i, 0, 0), 0.01f, 1.0f };
    static const int counts[2] = { 2, 3 };
    int sc = c->stroke_count, pc = c->point_count;
    GpBlock* untouched = c->blocks[3];
    CHECK(gp_drawing_replace_stroke(c, 45, pcs, counts, 2) == 2 && gpt_blocks_ok(c) && c->stroke_count == sc + 1 &&
              c->point_count == pc - 95 && gpt_p(c, 44, 0).co.x == 44.0f && gpt_p(c, 45, 0).co.x == 500.0f &&
              gpt_p(c, 46, 0).co.x == 502.0f && gpt_s(c, 46)->count == 3 && gpt_p(c, 47, 0).co.x == 46.0f &&
              c->blocks[3] == untouched && gpt_p(d, 45, 0).co.x == 45.0f,
          "replace_stroke");
    CHECK(gp_drawing_replace_stroke(c, 45, NULL, NULL, 0) == 0 && c->stroke_count == sc && gpt_p(c, 45, 0).co.x == 502.0f,
          "replace por nada remove");
    // a block left empty goes
    int bc = c->block_count, long_at = -1;
    for (int k = 0; k < c->stroke_count; k++)
        if (gpt_s(c, k)->count == 5000) long_at = k;
    gp_drawing_remove_stroke(c, long_at);
    CHECK(c->block_count == bc - 1 && gpt_blocks_ok(c), "bloco vazio sai");
    while (c->stroke_count) gp_drawing_remove_stroke(c, c->stroke_count - 1);
    CHECK(!c->block_count && !c->point_count, "todos removidos");
    gp_drawing_release(c);
    gp_drawing_release(d);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0 && gp_block_memory() == mem0 &&
              gp_debug_point_cap() == cap0,
          "blocos vivos %d, bytes %zu", gp_debug_live_blocks() - blocks0, gp_block_memory() - mem0);

    // the fill's cost cap: a figure eight of 2000 points (uneven lobes: the plane stays the drawing's), O(n^3) before
    enum { N8 = 2000 };
    static GpPoint eight[N8];
    for (int i = 0; i < N8; i++) {
        float a = 6.2831853f * (float)i / (float)N8, lobe = a < 3.14159265f ? 1.0f : 0.6f;
        eight[i] = (GpPoint){ v3(sinf(a), 0, lobe * sinf(a) * cosf(a)), 0.01f, 1.0f };
    }
    double best = 1e9;
    for (int r = 0; r < 3; r++) {
        GpDrawing* e = gp_drawing_new();
        gp_drawing_add_stroke(e, eight, N8, 0, true);
        const uint32_t* tris = NULL;
        double t0 = tl_time_seconds();
        int n = gp_block_fill(e->blocks[0], 0, &tris);
        double ms = (tl_time_seconds() - t0) * 1e3;
        best = ms < best ? ms : best;
        bool inside = n == N8 - 2;
        for (int i = 0; inside && i < 3 * n; i++) inside = tris[i] < (uint32_t)N8;
        CHECK(inside && e->blocks[0]->fill_state[0] != GP_FILL_NONE, "o 8: %d triângulos", n);
        if (r == 0) printf("    o 8 de %d pontos: %s\n", N8, e->blocks[0]->fill_state[0] == GP_FILL_CAPPED ? "leque" : "inteiro");
        gp_drawing_release(e);
    }
    printf("    o 8 preenchido em %.2f ms\n", best);
    CHECK(best < 20.0, "o 8 de 2000 pontos em %.2f ms", best);
    // a scribble crossing itself everywhere passes the cap and still gives n - 2 triangles, fast
    {
        uint32_t rng = 0x12345678u;
        for (int i = 0; i < N8; i++) {
            float c[2];
            for (int k = 0; k < 2; k++) {
                rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
                c[k] = (float)(rng >> 8) * (1.0f / 16777216.0f);
            }
            float a = 6.2831853f * 7.0f * (float)i / (float)N8; // seven turns with noise
            eight[i].co = v3((1.0f + 0.4f * c[0]) * cosf(a), 0, (1.0f + 0.4f * c[1]) * sinf(a));
        }
        GpDrawing* e = gp_drawing_new();
        gp_drawing_add_stroke(e, eight, N8, 0, true);
        const uint32_t* tris = NULL;
        double t0 = tl_time_seconds();
        int n = gp_block_fill(e->blocks[0], 0, &tris);
        double ms = (tl_time_seconds() - t0) * 1e3;
        bool inside = n == N8 - 2;
        for (int i = 0; inside && i < 3 * n; i++) inside = tris[i] < (uint32_t)N8;
        printf("    rabisco de %d pontos: %s, %.2f ms\n", N8,
               e->blocks[0]->fill_state[0] == GP_FILL_CAPPED ? "leque" : "inteiro", ms);
        CHECK(inside && e->blocks[0]->fill_state[0] == GP_FILL_CAPPED && ms < 100.0, "rabisco: o teto de custo (%d, %.1f ms)", n, ms);
        gp_drawing_release(e);
    }
    CHECK(gp_debug_live_blocks() == blocks0 && gp_block_memory() == mem0, "preenchimento sem vazamento");
}

static void test_gpencil_data(void) {
    printf("grease pencil: dados\n");
    test_gpencil_blocks();
    int live0 = gp_debug_live_drawings();
    GpData g;
    CHECK(gp_data_init(&g), "init");
    CHECK(g.used && g.layer_count == 1 && g.layer_active == 0 && strcmp(g.layers[0].name, "Layer") == 0 && g.uid,
          "uma camada \"Layer\"");
    CHECK(g.layers[0].opacity == 1.0f && g.layers[0].use_onion && !g.layers[0].frame_count, "camada padrão");
    CHECK(g.onion.mode == GP_ONION_KEYFRAMES && g.onion.before == 1 && g.onion.after == 1 && g.onion.opacity == 0.5f &&
              g.onion.use_fade && g.onion.use_colors && g.onion.key_filter == 31 && g.depth_order == GP_DEPTH_2D,
          "onion padrão");

    // layers: unique names, order, active
    int b = gp_layer_add(&g, "Layer");
    CHECK(b == 1 && g.layer_active == 1 && strcmp(g.layers[1].name, "Layer.001") == 0, "nome único: %s", g.layers[1].name);
    int c = gp_layer_add(&g, NULL);
    CHECK(c == 2 && strcmp(g.layers[2].name, "Layer.002") == 0, "terceira: %s", g.layers[c].name);
    uint32_t rev = g.settings_rev;
    CHECK(gp_layer_move(&g, 2, -1) && g.layer_active == 1 && strcmp(g.layers[1].name, "Layer.002") == 0, "mover");
    CHECK(!gp_layer_move(&g, 0, -1) && !gp_layer_move(&g, 2, 1), "mover na ponta");
    CHECK(g.settings_rev != rev, "mover muda settings_rev");
    gp_layer_rename(&g, 0, "Layer.002");
    CHECK(strcmp(g.layers[0].name, "Layer.001") && strcmp(g.layers[0].name, "Layer.002"), "renomear: %s", g.layers[0].name);
    gp_layer_remove(&g, 1);
    CHECK(g.layer_count == 2 && g.layer_active == 0, "remover a ativa desce: %d", g.layer_active);

    // keyframes: sorted, unique, frame_at
    GpLayer* l = &g.layers[0];
    CHECK(gp_layer_frame_at(l, 10) == -1, "sem chaves");
    CHECK(gp_layer_frame_insert(l, 10, GP_KEY_KEYFRAME, NULL) == 0, "chave 10");
    CHECK(gp_layer_frame_insert(l, 1, GP_KEY_EXTREME, NULL) == 0, "chave 1");
    CHECK(gp_layer_frame_insert(l, 20, GP_KEY_KEYFRAME, NULL) == 2, "chave 20");
    CHECK(gp_layer_frame_insert(l, 10, GP_KEY_JITTER, NULL) == 1 && l->frame_count == 3 && l->frames[1].key_type == 0,
          "a existente fica");
    CHECK(gp_layer_frame_at(l, 0) == -1 && gp_layer_frame_at(l, 1) == 0 && gp_layer_frame_at(l, 9) == 0 &&
              gp_layer_frame_at(l, 10) == 1 && gp_layer_frame_at(l, 99) == 2,
          "frame_at");
    CHECK(gp_layer_frame_find(l, 10) == 1 && gp_layer_frame_find(l, 11) == -1, "find");

    // copy on write
    GpDrawing* d = gp_frame_drawing_mutable(&l->frames[0]);
    CHECK(d && gpt_line(d, 4, 0, 1, 0, 0) == 0 && d->point_count == 4, "traço");
    CHECK(gp_layer_frame_insert(l, 5, GP_KEY_KEYFRAME, d) == 1 && l->frames[1].drawing == d && d->refcount == 2,
          "duplicar compartilha");
    GpData copy;
    CHECK(gp_data_copy(&copy, &g) && d->refcount == 4 && copy.uid == g.uid, "cópia compartilha (%d)", d->refcount);
    uint64_t r0 = d->revision;
    GpDrawing* m = gp_frame_drawing_mutable(&l->frames[0]);
    CHECK(m && m != d && m->refcount == 1 && d->refcount == 3 && m->revision != r0 && d->revision == r0, "COW");
    gpt_line(m, 2, 0, 1, 1, 0);
    CHECK(m->stroke_count == 2 && d->stroke_count == 1 && copy.layers[0].frames[0].drawing->stroke_count == 1,
          "a compartilhada não mudou");
    uint64_t r1 = m->revision;
    CHECK(gp_frame_drawing_mutable(&l->frames[0]) == m && m->revision != r1, "exclusiva: mesma, revisão nova");
    gp_drawing_remove_stroke(m, 0);
    CHECK(m->stroke_count == 1 && m->point_count == 2 && gpt_s(m, 0)->first == 0 && gpt_p(m, 0, 0).co.z == 1.0f,
          "remover traço compacta");

    // move / delete selected: a moved keyframe replaces the unselected one it lands on
    for (int i = 0; i < l->frame_count; i++) l->frames[i].select = l->frames[i].frame == 1 || l->frames[i].frame == 5;
    CHECK(gp_layer_frames_move_selected(l, 5) == 2, "mover 2");
    CHECK(l->frame_count == 3 && l->frames[0].frame == 6 && l->frames[1].frame == 10 && l->frames[2].frame == 20,
          "6, 10 (a movida), 20: %d %d %d", l->frame_count, l->frames[0].frame, l->frames[1].frame);
    CHECK(l->frames[1].select, "a que ficou no 10 é a movida");
    CHECK(gp_layer_frames_delete_selected(l) == 2 && l->frame_count == 1 && l->frames[0].frame == 20, "apagar 2");
    gp_data_free(&copy);

    // frame for drawing (Blender's rules)
    bool ins = false;
    g.layer_active = 0;
    int at = gp_frame_for_drawing(&g, 5, false, false, &ins);
    CHECK(at == 0 && ins && l->frames[0].frame == 5, "antes da primeira: chave em branco");
    at = gp_frame_for_drawing(&g, 8, false, false, &ins);
    CHECK(at == 0 && !ins, "sem auto key: a mostrada");
    gpt_line(gp_frame_drawing_mutable(&l->frames[0]), 3, 0, 1, 0, 0);
    at = gp_frame_for_drawing(&g, 8, true, false, &ins);
    CHECK(at == 1 && ins && l->frames[1].drawing->stroke_count == 0, "auto key: em branco");
    gpt_line(gp_frame_drawing_mutable(&l->frames[1]), 3, 0, 1, 0, 0);
    at = gp_frame_for_drawing(&g, 12, true, true, &ins);
    CHECK(at == 2 && ins && l->frames[2].drawing == l->frames[1].drawing, "auto key aditivo: compartilha");
    l->lock = true;
    CHECK(gp_frame_for_drawing(&g, 30, true, false, &ins) == -1 && !ins, "travada recusa");
    l->lock = false, l->hide = true;
    CHECK(gp_frame_for_drawing(&g, 30, true, false, &ins) == -1, "oculta recusa");
    l->hide = false;

    // onion: keys 5, 8, 12 (+ 20 blank)
    GpGhost gh[8];
    int n = gp_onion_ghosts(&g, 0, 9, gh, 8);
    CHECK(n == 2 && gh[0].side == -1 && gh[0].frame_index == 0 && gh[1].side == 1 && gh[1].frame_index == 2 &&
              gh[0].rank == 1 && fabsf(gh[0].alpha - 0.5f) < 1e-6f,
          "keyframes 1/1: %d", n);
    g.onion.after = 2;
    n = gp_onion_ghosts(&g, 0, 9, gh, 8);
    CHECK(n == 3 && fabsf(gh[2].alpha - 0.25f) < 1e-6f && gh[2].rank == 2, "fade: %d %g", n, n > 2 ? gh[2].alpha : 0);
    g.onion.use_fade = false;
    n = gp_onion_ghosts(&g, 0, 9, gh, 8);
    CHECK(n == 3 && fabsf(gh[2].alpha - 0.5f) < 1e-6f, "sem fade");
    n = gp_onion_ghosts(&g, 0, 2, gh, 8);
    CHECK(n == 2 && gh[0].side == 1 && gh[0].frame_index == 0, "antes da primeira: só as de depois");
    g.onion.mode = GP_ONION_FRAMES, g.onion.before = 3, g.onion.after = 3;
    n = gp_onion_ghosts(&g, 0, 9, gh, 8);
    CHECK(n == 1 && gh[0].side == 1 && gh[0].rank == 3, "modo Frames: %d", n); // 5 is 4 frames back, 12 is 3 ahead
    g.onion.mode = GP_ONION_SELECTED;
    l->frames[3].select = true;
    n = gp_onion_ghosts(&g, 0, 9, gh, 8);
    CHECK(n == 1 && gh[0].frame_index == 3, "modo Selected");
    l->frames[3].select = false;
    l->use_onion = false;
    CHECK(gp_onion_ghosts(&g, 0, 9, gh, 8) == 0, "onion desligado na camada");

    // fill: a concave L (area 3), both windings
    for (int w = 0; w < 2; w++) {
        static const float L[6][2] = { { 0, 0 }, { 2, 0 }, { 2, 1 }, { 1, 1 }, { 1, 2 }, { 0, 2 } };
        GpDrawing* fd = gp_drawing_new();
        GpPoint p[6];
        for (int i = 0; i < 6; i++) {
            const float* q = L[w ? 5 - i : i];
            p[i].co = v3(q[0], 0, q[1]);
            p[i].radius = 0.01f, p[i].opacity = 1;
        }
        gp_drawing_add_stroke(fd, p, 2, 0, false); // 2 points: no fill
        gp_drawing_add_stroke(fd, p, 6, 0, true);
        CHECK(gp_drawing_fill(fd) && fd->blocks[0]->fill_first[2] == 4 && fd->blocks[0]->fill_first[1] == 0,
              "triângulos do L: %d", fd->blocks[0]->fill_first[2]);
        int tris = 0;
        float area = gpt_tri_area(fd, 1, &tris);
        CHECK(tris == 4 && fabsf(area - 3.0f) < 1e-4f, "área do L: %g (%d)", area, tris);
        gp_drawing_release(fd);
    }
    // a collinear stroke and a self-intersecting one end (n - 2 triangles each)
    GpDrawing* bad = gp_drawing_new();
    gpt_line(bad, 5, 0, 1, 0, 0);
    GpPoint bow[4] = { { { 0, 0, 0 }, 1, 1 }, { { 1, 0, 1 }, 1, 1 }, { { 1, 0, 0 }, 1, 1 }, { { 0, 0, 1 }, 1, 1 } };
    gp_drawing_add_stroke(bad, bow, 4, 0, true);
    CHECK(gp_drawing_fill(bad) && bad->blocks[0]->fill_first[bad->blocks[0]->stroke_count] == 5, "degenerados");
    gp_drawing_release(bad);

    // bounds and counts: what shows at the frame, grown by the radius
    vec3 lo, hi;
    CHECK(!gp_data_bounds(&g, 0, &lo, &hi), "nada antes da primeira");
    CHECK(gp_data_bounds(&g, 5, &lo, &hi) && fabsf(lo.x + 0.05f) < 1e-6f && fabsf(hi.x - 2.05f) < 1e-6f, "limites");
    CHECK(gp_data_point_count(&g, 8) == 3, "pontos");
    gp_data_free(&g);
    CHECK(!g.used && gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);

    // scene slots and materials
    static Scene s;
    scene_init_empty(&s);
    int a0 = scene_alloc_gpencil(&s), a1 = scene_alloc_gpencil(&s);
    CHECK(a0 == 0 && a1 == 1 && s.gpencils[1].uid != s.gpencils[0].uid, "slots");
    gp_data_free(&s.gpencils[0]);
    CHECK(scene_alloc_gpencil(&s) == 0, "slot reaproveitado");
    float black[4] = { 0, 0, 0, 1 }, red[4] = { 1, 0, 0, 1 };
    int mi = scene_add_gp_material(&s, "Black", black, NULL), mj = scene_add_gp_material(&s, "Black", red, red);
    CHECK(mi >= 0 && s.materials[mi].is_gpencil && s.materials[mi].gp.show_stroke && !s.materials[mi].gp.show_fill &&
              fabsf(s.materials[mi].gp.fill_rgba[0] - 0.8f) < 1e-6f,
          "material de traço");
    CHECK(mj >= 0 && s.materials[mj].gp.show_fill && s.materials[mj].gp.stroke_rgba[0] == 1 &&
              strcmp(s.materials[mj].name, "Black.001") == 0,
          "material com preenchimento");
    CHECK(scene_find_gp_material(&s, "Black") == mi && scene_find_gp_material(&s, "x") == -1, "procurar");
    int cp = scene_copy_material(&s, mj);
    CHECK(cp >= 0 && s.materials[cp].is_gpencil && s.materials[cp].gp.show_fill, "cópia leva o estilo");
    scene_clear(&s);
    CHECK(!s.gpencils && !s.gpencil_cap && gp_debug_live_drawings() == live0, "scene_clear libera");
}

// A scene with a Grease Pencil object: a blank object whose layer has a stroke along X at frame 1 (z = 0)
static int gpt_object(Scene* s) {
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    if (o < 0) return -1;
    GpData* g = object_gpencil(s, &s->objects[o]);
    int k = gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[k].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    s->frame_current = 1;
    return o;
}

static bool gpt_file_has(const char* path, const char* what) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    bool found = false;
    size_t len = strlen(what);
    if (b && fread(b, 1, (size_t)n, f) == (size_t)n)
        for (long i = 0; i + (long)len <= n && !found; i++) found = memcmp(b + i, what, len) == 0;
    free(b);
    fclose(f);
    return found;
}

static void gpt_front_view(View3D* v) {
    view3d_init(v);
    view3d_set_rect(v, 0, 0, 800, 600, 1, 1);
    view3d_axis_view(v, 1, false); // front: looking along +Y, X right, Z up
    v->target = v3(0, 0, 0);
    v->dist = 10.0f;
    view3d_update(v);
}

static void test_gpencil_object(void) {
    printf("grease pencil: objeto\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int o = gpt_object(&s);
    CHECK(o == 0 && s.objects[o].type == OBJ_GPENCIL && s.objects[o].gpencil == 0 && s.gpencils[0].refcount == 1 &&
              s.active == o && s.objects[o].selected && strcmp(s.objects[o].name, "GPencil") == 0,
          "Adicionar > Grease Pencil > Em branco");
    int m = object_material(&s.objects[o], 0);
    CHECK(m >= 0 && s.materials[m].is_gpencil && strcmp(s.materials[m].name, "Black") == 0 &&
              object_has_material_slots(&s.objects[o]),
          "material Black");
    int mats = s.material_count;
    int o2 = scene_add_gpencil(&s, v3(3, 0, 0));
    CHECK(o2 == 1 && s.material_count == mats && object_material(&s.objects[o2], 0) == m, "Black reaproveitado");

    vec3 lo, hi;
    object_world_bounds(&s, &s.objects[o], &lo, &hi);
    CHECK(fabsf(lo.x + 1.05f) < 1e-5f && fabsf(hi.x - 1.05f) < 1e-5f, "limites %g %g", lo.x, hi.x);

    // click: on the stroke, far from it; box
    View3D v;
    gpt_front_view(&v);
    float sx, sy;
    view3d_project(&v, v3(0.7f, 0, 0), &sx, &sy);
    CHECK(gp_pick_px(&s, &s.objects[o], &v, 1, sx, sy, 12) == 0.0f, "no traço");
    CHECK(gp_pick_px(&s, &s.objects[o], &v, 1, sx, sy + 100, 12) < 0.0f, "longe");
    CHECK(gp_pick_px(&s, &s.objects[o], &v, 0, sx, sy, 12) < 0.0f, "antes da primeira chave nada aparece");
    scene_deselect_all(&s);
    CHECK(view3d_pick(&v, &s, sx, sy) == o, "clique seleciona: %d", view3d_pick(&v, &s, sx, sy));
    int found[4];
    CHECK(view3d_pick_all(&v, &s, sx, sy, 12, found, 4) == 1 && found[0] == o, "pick_all");
    object_box_select(&v, &s, sx - 5, sy - 5, sx + 40, sy + 5, SELOP_SET);
    CHECK(s.objects[o].selected && !s.objects[o2].selected, "caixa sobre um ponto");

    // the Rendered view's key ignores it: drawing doesn't restart the render
    uint64_t h0 = vp_scene_hash(&s, false, true, NULL);
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 4, 0, 1, 1, 0);
    s.objects[o].loc.x = 0.5f;
    scene_update_world(&s);
    CHECK(vp_scene_hash(&s, false, true, NULL) == h0, "fora da chave do Rendered");
    s.objects[o].loc.x = 0.0f;
    scene_update_world(&s);

    // Shift+D copies (independent), Alt+D shares, delete frees
    scene_select_only(&s, o);
    CHECK(scene_duplicate_selected(&s) == 1, "Shift+D");
    int d = s.active;
    g = object_gpencil(&s, &s.objects[o]);
    GpData* gd = object_gpencil(&s, &s.objects[d]);
    CHECK(gd && gd != g && gd->uid != g->uid && gd->refcount == 1 && g->refcount == 1, "cópia com dados próprios");
    gpt_line(gp_frame_drawing_mutable(&gd->layers[0].frames[0]), 3, 0, 1, 2, 0);
    CHECK(gd->layers[0].frames[0].drawing->stroke_count == 3 && g->layers[0].frames[0].drawing->stroke_count == 2,
          "desenhar na cópia não muda o original");
    CHECK(scene_duplicate_selected_ex(&s, true) == 1, "Alt+D");
    int a = s.active;
    gd = object_gpencil(&s, &s.objects[d]);
    CHECK(object_gpencil(&s, &s.objects[a]) == gd && gd->refcount == 2, "Alt+D compartilha");

    // copy / paste into another scene keeps the data (a copy)
    static Scene buf, dst;
    scene_init_empty(&buf);
    scene_init_empty(&dst);
    bool mask[8] = { false };
    mask[o] = true;
    CHECK(scene_extract_objects(&s, mask, &buf) && buf.object_count == 1 && object_gpencil(&buf, &buf.objects[0]) &&
              object_gpencil(&buf, &buf.objects[0])->refcount == 1,
          "copiar objeto");
    CHECK(scene_add_gpencil(&dst, v3(0, 0, 0)) == 0 && io_scene_merge(&dst, &buf, NULL) && dst.object_count == 2,
          "colar em outra cena");
    GpData* pg = dst.object_count == 2 ? object_gpencil(&dst, &dst.objects[1]) : NULL;
    CHECK(pg && pg != object_gpencil(&dst, &dst.objects[0]) && pg->layers[0].frame_count == 1 &&
              pg->layers[0].frames[0].drawing->stroke_count == 2 && pg->refcount >= 1,
          "dados colados");
    scene_clear(&buf);
    scene_clear(&dst);

    // delete: the shared slot goes with its last object
    int slot = s.objects[a].gpencil;
    scene_select_only(&s, a);
    scene_delete_selected(&s, NULL, 0);
    CHECK(s.gpencils[slot].used && s.gpencils[slot].refcount == 1, "um dos dois apagado");
    scene_select_only(&s, d);
    scene_delete_selected(&s, NULL, 0);
    CHECK(!s.gpencils[slot].used, "o último libera");

    // the exporters skip it (a cube next to it goes) and don't break
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 2));
    CHECK(cube >= 0 && scene_set_parent(&s, cube, o, PARENT_OBJECT, NULL, PARENT_SET_OBJECT), "cubo filho do GP");
    IoExportOptions eo;
    io_export_options_default(&eo);
    eo.animation = false; // one file per format
    bool* em = io_export_object_mask(&s, &eo);
    CHECK(em && !em[o] && em[cube], "máscara sem o Grease Pencil");
    free(em);
    typedef bool (*GptExport)(Scene*, const char*, const IoExportOptions*, IoReport*, char*, size_t);
    static const struct { GptExport fn; const char* path; bool text; } ex[] = {
        { obj_export_file, "gpencil_tmp.obj", true },   { fbx_export_file, "gpencil_tmp.fbx", false },
        { gltf_export_file, "gpencil_tmp.glb", false }, { usd_export_file, "gpencil_tmp.usda", true },
        { abc_export_file, "gpencil_tmp.abc", false },  { ply_export_file, "gpencil_tmp.ply", false },
        { stl_export_file, "gpencil_tmp.stl", false },
    };
    for (int i = 0; i < (int)(sizeof ex / sizeof ex[0]); i++) {
        char err[256] = "";
        static IoReport rep;
        memset(&rep, 0, sizeof rep);
        CHECK(ex[i].fn(&s, ex[i].path, &eo, &rep, err, sizeof err), "exportar %s: %s", ex[i].path, err);
        if (ex[i].text) CHECK(!gpt_file_has(ex[i].path, "GPencil"), "%s sem o Grease Pencil", ex[i].path);
        remove(ex[i].path);
        remove("gpencil_tmp.usdc"); // the USD binary beside it
    }
    {
        BlendExportOptions bo;
        blend_export_options_default(&bo);
        static BlendExportReport rep;
        char err[256] = "";
        CHECK(blend_export_file(&s, "gpencil_tmp.blend", &bo, &rep, err, sizeof err), "exportar .blend: %s", err);
        remove("gpencil_tmp.blend");
    }
    CHECK(s.objects[o].type == OBJ_GPENCIL && s.objects[cube].parent == o, "a cena fica como estava");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

static View3D* gpt_view(void) {
    static View3D v;
    gpt_front_view(&v);
    return &v;
}

static bool gpt_same_data(const GpData* a, const GpData* b) {
    if (a->layer_count != b->layer_count || a->layer_active != b->layer_active || a->depth_order != b->depth_order ||
        a->onion.mode != b->onion.mode || a->onion.before != b->onion.before || a->onion.after != b->onion.after ||
        a->onion.opacity != b->onion.opacity || a->onion.use_fade != b->onion.use_fade ||
        a->onion.use_colors != b->onion.use_colors || a->onion.key_filter != b->onion.key_filter ||
        memcmp(a->onion.color_before, b->onion.color_before, 12) || memcmp(a->onion.color_after, b->onion.color_after, 12))
        return false;
    for (int i = 0; i < a->layer_count; i++) {
        const GpLayer *x = &a->layers[i], *y = &b->layers[i];
        if (strcmp(x->name, y->name) || x->hide != y->hide || x->lock != y->lock || x->use_onion != y->use_onion ||
            x->opacity != y->opacity || memcmp(x->tint, y->tint, sizeof x->tint) || x->frame_count != y->frame_count)
            return false;
        for (int k = 0; k < x->frame_count; k++) {
            const GpDrawing *d = x->frames[k].drawing, *e = y->frames[k].drawing;
            if (x->frames[k].frame != y->frames[k].frame || x->frames[k].key_type != y->frames[k].key_type ||
                d->stroke_count != e->stroke_count || d->point_count != e->point_count)
                return false;
            for (int t = 0; t < d->stroke_count; t++) { // the blocks may be cut elsewhere: stroke by stroke
                const GpPoint *a0 = NULL, *a1 = NULL;
                const GpStroke *p0 = gp_drawing_stroke(d, t, &a0), *p1 = gp_drawing_stroke(e, t, &a1);
                if (p0->count != p1->count || p0->mat != p1->mat || p0->cyclic != p1->cyclic ||
                    p0->cap_start != p1->cap_start || p0->cap_end != p1->cap_end || p0->softness != p1->softness ||
                    p0->fill_opacity != p1->fill_opacity || memcmp(a0, a1, sizeof *a0 * (size_t)p0->count))
                    return false;
            }
        }
    }
    return true;
}

// A scene with everything the file keeps of Grease Pencil: layers, keys, strokes with odd values, material, tool
static int gpt_rich_scene(Scene* s) {
    scene_init_empty(s);
    int o = gpt_object(s);
    GpData* g = object_gpencil(s, &s->objects[o]);
    int l = gp_layer_add(g, "Camada com espaço ão");
    g->layers[l].hide = true, g->layers[l].lock = true, g->layers[l].use_onion = false;
    g->layers[l].opacity = 0.3f;
    g->layers[l].tint[0] = 0.1f, g->layers[l].tint[3] = 1.0f / 3.0f;
    gp_layer_frame_insert(&g->layers[l], -5, GP_KEY_BREAKDOWN, NULL); // a blank key on a negative frame
    int k = gp_layer_frame_insert(&g->layers[l], 7, GP_KEY_EXTREME, NULL);
    GpDrawing* d = g->layers[l].frames[k].drawing;
    GpPoint p[3] = { { { 0.1f, 1.0f / 7.0f, -3e-7f }, 0.0123456789f, 0.7f }, { { 1e5f, 2, 3 }, 0.5f, 0 }, { { 4, 5, 6 }, 1, 1 } };
    gp_drawing_add_stroke(d, p, 3, 1, true);
    GpStroke* st = gp_drawing_stroke_mut(d, 0, NULL);
    st->cap_start = GP_CAP_FLAT, st->softness = 0.25f, st->fill_opacity = 0.5f;
    gp_drawing_add_stroke(d, p, 1, 0, false);
    // several blocks and a block erased from the middle: the file keeps the strokes, not the blocks
    for (int i = 0; i < 70; i++) gpt_tagged(d, 90, (float)i);
    gpt_tagged(d, 3000, 80.0f);
    for (int i = 0; i < 10; i++) gp_drawing_remove_stroke(d, 5);
    gp_layer_frame_insert(&g->layers[0], 9, GP_KEY_KEYFRAME, g->layers[0].frames[0].drawing); // shared drawing
    g->layer_active = 1;
    g->onion.mode = GP_ONION_FRAMES, g->onion.before = 4, g->onion.after = 0, g->onion.opacity = 0.35f;
    g->onion.use_fade = false, g->onion.use_colors = false, g->onion.key_filter = 5;
    g->onion.color_before[1] = 0.9f;
    float red[4] = { 0.8f, 0.1f, 0.05f, 0.9f }, fill[4] = { 0.2f, 0.3f, 0.4f, 0.5f };
    int m = scene_add_gp_material(s, "Vermelho", red, fill);
    s->objects[o].slot_count = 2;
    s->objects[o].mat_slots[1] = m;
    GpToolSettings* t = scene_gp_tool(s);
    t->tool = GP_TOOL_ERASE, t->radius_px = 33.5f, t->strength = 0.25f, t->pressure_radius = false;
    t->pressure_strength = false, t->erase_radius_px = 12, t->erase_mode = GP_ERASE_STROKE, t->placement = GP_PLACE_CURSOR;
    t->plane = GP_PLANE_TOP, t->additive = true, t->spacing_px = 2.5f;
    t->use_stabilizer = true, t->stabilizer_radius_px = 123.0f, t->stabilizer_factor = 0.55f, t->active_smooth = 0.75f;
    t->use_postprocess = false, t->post_smooth = 1.5f, t->post_smooth_steps = 3, t->simplify_px = 2.25f;
    t->erase_active_only = true;
    t->fill = (GpFillSettings){ 2.5f, -3, 7.5f, 12.0f, GP_FILL_RADIUS, true, true, GP_FILL_LAYERS_ALL_BELOW, 4 };
    // a second object sharing the data
    scene_select_only(s, o);
    scene_duplicate_selected_ex(s, true);
    return o;
}

// The same text, but the World's "storm" line (an empty scene's has no cell yet; the loader gives it one: not ours)
static bool gpt_files_equal(const char* a, const char* b) {
    FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
    bool same = x && y;
    static char l[1 << 16], m[1 << 16];
    while (same) {
        char *c = fgets(l, sizeof l, x), *e = fgets(m, sizeof m, y);
        if (!c || !e) {
            same = !c && !e;
            break;
        }
        same = strcmp(l, m) == 0 || (strncmp(l, "storm ", 6) == 0 && strncmp(m, "storm ", 6) == 0);
        if (!same) printf("    difere: %.200s    de:     %.200s", m, l);
    }
    if (x) fclose(x);
    if (y) fclose(y);
    return same;
}

// A copy of `from` with its header's version replaced
static bool gpt_set_version(const char* from, const char* to, int version) {
    FILE *x = fopen(from, "rb"), *y = fopen(to, "wb");
    if (!x || !y) return false;
    char first[128];
    if (!fgets(first, sizeof first, x)) return false;
    char magic[16];
    sscanf(first, "%15s", magic);
    fprintf(y, "%s %d\n", magic, version);
    for (int c; (c = fgetc(x)) != EOF;) fputc(c, y);
    fclose(x), fclose(y);
    return true;
}

static void test_gpencil_file(void) {
    printf("grease pencil: arquivo .tlend v106\n");
    int live0 = gp_debug_live_drawings();
    static Scene s, r, r2;
    int o = gpt_rich_scene(&s);
    char err[256] = "";
    CHECK(scene_save_file(&s, gpt_view(), "gpencil_tmp.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(gpt_file_has("gpencil_tmp.tlend", "gpencils 1\n") && gpt_file_has("gpencil_tmp.tlend", "gpmat 1 1 0 ") &&
              gpt_file_has("gpencil_tmp.tlend", "gptool 1 33.5 "),
          "blocos no arquivo");
    scene_init_empty(&r);
    CHECK(scene_load_file(&r, NULL, "gpencil_tmp.tlend", err, sizeof err), "abrir: %s", err);
    const GpData* a = object_gpencil(&s, &s.objects[o]);
    const GpData* b = r.object_count == 2 ? object_gpencil(&r, &r.objects[o]) : NULL;
    CHECK(b && gpt_same_data(a, b), "ida e volta bit a bit");
    CHECK(b && b->refcount == 2 && object_gpencil(&r, &r.objects[1]) == b, "Alt+D continua compartilhado");
    if (b) {
        int m = object_material(&r.objects[o], 1);
        const Material* mt = m >= 0 ? &r.materials[m] : NULL;
        CHECK(mt && mt->is_gpencil && mt->gp.show_fill && mt->gp.show_stroke && mt->gp.stroke_rgba[0] == 0.8f &&
                  mt->gp.stroke_rgba[3] == 0.9f && mt->gp.fill_rgba[3] == 0.5f,
              "material GP");
        CHECK(r.gp_tool && memcmp(&r.gp_tool->radius_px, &s.gp_tool->radius_px, 4) == 0 && r.gp_tool->tool == GP_TOOL_ERASE &&
                  r.gp_tool->plane == GP_PLANE_TOP && r.gp_tool->additive && !r.gp_tool->pressure_radius &&
                  r.gp_tool->spacing_px == 2.5f,
              "gptool");
        CHECK(r.gp_tool && r.gp_tool->use_stabilizer && r.gp_tool->stabilizer_radius_px == 123.0f &&
                  r.gp_tool->stabilizer_factor == 0.55f && r.gp_tool->active_smooth == 0.75f && !r.gp_tool->use_postprocess &&
                  r.gp_tool->post_smooth == 1.5f && r.gp_tool->post_smooth_steps == 3 && r.gp_tool->simplify_px == 2.25f,
              "gptool: os 8 campos da onda 2");
        CHECK(r.gp_tool && r.gp_tool->erase_active_only, "gptool: Active Layer da borracha");
        const GpFillSettings* fs = r.gp_tool ? &r.gp_tool->fill : NULL;
        CHECK(fs && fs->precision == 2.5f && fs->dilate_px == -3 && fs->thickness_px == 7.5f && fs->gap_px == 12.0f &&
                  fs->gap_mode == GP_FILL_RADIUS && fs->collide && fs->show_aids && fs->layers == GP_FILL_LAYERS_ALL_BELOW &&
                  fs->simplify == 4,
              "gptool: os 9 campos do balde");
        CHECK(scene_save_file(&r, gpt_view(), "gpencil_tmp2.tlend", err, sizeof err) &&
                  gpt_files_equal("gpencil_tmp.tlend", "gpencil_tmp2.tlend"),
              "salvar de novo dá o mesmo arquivo");
    }
    // a "gptool" line saved before Onda 2 (11 fields) keeps the new defaults; a value out of range keeps its default
    static const char* lines[2] = { "gptool 1 33.5 0.25 0 0 12 1 1 3 1 2.5\n",
                                    "gptool 1 33.5 0.25 0 0 12 1 1 3 1 2.5 1 5000 0.2 7 0 -1 9 99\n" };
    for (int k = 0; k < 2; k++) {
        FILE *x = fopen("gpencil_tmp.tlend", "rb"), *y = fopen("gpencil_tmp2.tlend", "wb");
        static char line[1 << 16];
        while (x && y && fgets(line, sizeof line, x)) fputs(strncmp(line, "gptool ", 7) == 0 ? lines[k] : line, y);
        if (x) fclose(x);
        if (y) fclose(y);
        scene_init_empty(&r2);
        GpToolSettings d;
        gp_tool_settings_default(&d);
        bool open = scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err);
        const GpToolSettings* g2 = r2.gp_tool;
        CHECK(open && g2 && g2->radius_px == 33.5f && g2->spacing_px == 2.5f && g2->use_stabilizer == (k == 1) &&
                  g2->stabilizer_radius_px == d.stabilizer_radius_px && g2->stabilizer_factor == d.stabilizer_factor &&
                  g2->active_smooth == d.active_smooth && g2->use_postprocess == (k == 0) && g2->post_smooth == d.post_smooth &&
                  g2->post_smooth_steps == d.post_smooth_steps && g2->simplify_px == d.simplify_px && !g2->erase_active_only,
              "gptool %s: %s", k ? "fora das faixas" : "com 11 campos", err);
        scene_clear(&r2);
    }
    // a line with the 20 fields saved before the Fill tool keeps its defaults; the 9 out of range keep each default
    static const char* fills[2] = { "gptool 2 33.5 0.25 0 0 12 1 1 3 1 2.5 1 50 0.7 0.5 0 1.5 2 3 1\n",
                                    "gptool 2 33.5 0.25 0 0 12 1 1 3 1 2.5 1 50 0.7 0.5 0 1.5 2 3 1 90 41 0 -1 7 0 0 6 11\n" };
    for (int k = 0; k < 2; k++) {
        FILE *x = fopen("gpencil_tmp.tlend", "rb"), *y = fopen("gpencil_tmp2.tlend", "wb");
        static char line[1 << 16];
        while (x && y && fgets(line, sizeof line, x)) fputs(strncmp(line, "gptool ", 7) == 0 ? fills[k] : line, y);
        if (x) fclose(x);
        if (y) fclose(y);
        scene_init_empty(&r2);
        GpToolSettings d;
        gp_tool_settings_default(&d);
        bool open = scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err);
        const GpToolSettings* g2 = r2.gp_tool;
        CHECK(open && g2 && g2->tool == GP_TOOL_FILL && g2->erase_active_only && g2->simplify_px == 3.0f &&
                  g2->fill.precision == d.fill.precision && g2->fill.dilate_px == d.fill.dilate_px &&
                  g2->fill.thickness_px == d.fill.thickness_px && g2->fill.gap_px == d.fill.gap_px &&
                  g2->fill.gap_mode == d.fill.gap_mode && g2->fill.layers == d.fill.layers &&
                  g2->fill.simplify == d.fill.simplify && !g2->fill.collide && !g2->fill.show_aids,
              "gptool %s: %s", k ? "balde fora das faixas" : "sem os campos do balde", err);
        scene_clear(&r2);
    }
    // the tools are saved; unknown values read as Draw
    static const int tools[9][2] = { { GP_TOOL_BOX, GP_TOOL_BOX }, { GP_TOOL_CIRCLE, GP_TOOL_CIRCLE },
        { GP_TOOL_LINE, GP_TOOL_LINE }, { 6, GP_TOOL_POLYLINE }, { 7, GP_TOOL_ARC }, { 8, GP_TOOL_CURVE },
        { 2, GP_TOOL_FILL }, { 9, GP_TOOL_INTERPOLATE }, { 99, GP_TOOL_DRAW } };
    for (int k = 0; k < 9; k++) {
        FILE *x = fopen("gpencil_tmp.tlend", "rb"), *y = fopen("gpencil_tmp2.tlend", "wb");
        static char line[1 << 16];
        while (x && y && fgets(line, sizeof line, x)) {
            if (strncmp(line, "gptool ", 7) == 0) fprintf(y, "gptool %d 33.5 0.25 0 0 12 1 1 3 1 2.5\n", tools[k][0]);
            else fputs(line, y);
        }
        if (x) fclose(x);
        if (y) fclose(y);
        scene_init_empty(&r2);
        bool open = scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err);
        CHECK(open && r2.gp_tool && r2.gp_tool->tool == tools[k][1], "gptool: ferramenta %d: %s", tools[k][0], err);
        scene_clear(&r2);
    }
    // the object type 8 below v106 is invalid
    CHECK(gpt_set_version("gpencil_tmp.tlend", "gpencil_tmp2.tlend", 105), "v105");
    scene_init_empty(&r2);
    CHECK(!scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err), "Grease Pencil num v105 é recusado");
    // a broken block fails cleanly (the files are removed at the end)
    {
        FILE *x = fopen("gpencil_tmp.tlend", "rb"), *y = fopen("gpencil_tmp2.tlend", "wb");
        char line[4096];
        while (x && y && fgets(line, sizeof line, x))
            if (strncmp(line, "gps ", 4) == 0) fputs("gps 99999999 0 0 0 0 0 1\n", y);
            else fputs(line, y);
        if (x) fclose(x);
        if (y) fclose(y);
        CHECK(!scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err), "contagem quebrada é recusada");
    }
    scene_clear(&r2);
    // an old file (v105: no Grease Pencil) opens as before: no data, no tool settings, materials not GP
    static Scene old;
    scene_init_default(&old);
    CHECK(scene_save_file(&old, gpt_view(), "gpencil_tmp2.tlend", err, sizeof err) &&
              gpt_set_version("gpencil_tmp2.tlend", "gpencil_tmp.tlend", 105),
          "cena sem GP como v105");
    CHECK(!gpt_file_has("gpencil_tmp.tlend", "gpencil") && !gpt_file_has("gpencil_tmp.tlend", "gpmat"),
          "sem GP não há blocos novos");
    CHECK(scene_load_file(&r2, NULL, "gpencil_tmp.tlend", err, sizeof err) && r2.object_count == old.object_count &&
              !r2.gpencils && !r2.gp_tool && !r2.materials[0].is_gpencil,
          "v105 abre: %s", err);
    // the old files kept in the repository
    static const char* olds[] = { "tlender_test_v8.tlend", "tlender_test_v15.tlend", "rt_final_v87.tlend" };
    for (int i = 0; i < 3; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", TLENDER_SOURCE_DIR, olds[i]);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        fclose(f);
        CHECK(scene_load_file(&r2, NULL, path, err, sizeof err), "%s: %s", olds[i], err);
    }
    remove("gpencil_tmp.tlend");
    remove("gpencil_tmp2.tlend");
    scene_clear(&old);
    scene_clear(&r2);
    scene_clear(&r);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

// Undo as app.c does it (gpencil_undo.h): 100 strokes, a step each, undone and redone
static void test_gpencil_undo(void) {
    printf("grease pencil: desfazer\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int o = gpt_object(&s);
    enum { N = 100 };
    static GpUndo steps[N + 1];
    static uint64_t rev[N + 1];
    CHECK(gp_undo_capture(&steps[0], &s), "original");
    rev[0] = object_gpencil(&s, &s.objects[o])->layers[0].frames[0].drawing->revision;
    for (int i = 1; i <= N; i++) {
        GpData* g = object_gpencil(&s, &s.objects[o]);
        if (i == 50) gp_layer_frame_insert(&g->layers[0], 10, GP_KEY_KEYFRAME, NULL); // a second keyframe halfway
        GpFrame* f = &g->layers[0].frames[g->layers[0].frame_count - 1];
        gpt_line(gp_frame_drawing_mutable(f), 4, 0, 1, (float)i, 0);
        rev[i] = f->drawing->revision;
        CHECK(gp_undo_capture(&steps[i], &s), "passo %d", i);
    }
    GpData* g = object_gpencil(&s, &s.objects[o]);
    GpDrawing* first = g->layers[0].frames[0].drawing;
    // frame 1 stopped changing at the 50th stroke: the later steps share its drawing (scene + steps 49..100)
    CHECK(first->stroke_count == 50 && first->refcount == 1 + 52, "os passos compartilham o desenho (%d)", first->refcount);
    CHECK(gp_debug_live_drawings() - live0 == 101 + 0, "um desenho por traço, não por passo x quadro: %d",
          gp_debug_live_drawings() - live0);
    uint32_t uid = g->uid;
    for (int i = N - 1; i >= 0; i--) {
        CHECK(gp_undo_restore(&steps[i], &s), "desfazer %d", i);
        g = object_gpencil(&s, &s.objects[o]);
        const GpFrame* f = &g->layers[0].frames[g->layers[0].frame_count - 1];
        int want = i >= 50 ? i - 49 : 1 + i;
        CHECK(g->uid == uid && f->drawing->stroke_count == want && f->drawing->revision == rev[i], "passo %d: %d traços", i,
              f->drawing->stroke_count);
    }
    CHECK(gp_undo_restore(&steps[N], &s), "refazer tudo");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[0].frame_count == 2 && g->layers[0].frames[1].drawing->stroke_count == 51, "refeito");
    // drawing after an undo never changes what a step holds
    CHECK(gp_undo_restore(&steps[30], &s), "voltar ao 30");
    g = object_gpencil(&s, &s.objects[o]);
    gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 4, 0, 1, 500, 0);
    CHECK(steps[30].data[0].layers[0].frames[0].drawing->stroke_count == 31, "o passo não muda");
    // a step without Grease Pencil frees the slots, one with them brings them back
    static Scene empty;
    scene_init_empty(&empty);
    static GpUndo none;
    CHECK(gp_undo_capture(&none, &empty) && none.count == 0 && gp_undo_restore(&none, &s) && !s.gpencils[0].used,
          "passo vazio");
    CHECK(gp_undo_restore(&steps[N], &s) && s.gpencils[0].used, "volta");
    for (int i = 0; i <= N; i++) gp_undo_free(&steps[i]);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

// Onda 1: 32 steps, a stroke each, on a drawing of 100 000 points. A step costs the block the stroke went to, not the
// drawing (before: 33 x P); gp_undo_bytes counts what only the steps hold.
static void test_gpencil_undo_memory(void) {
    int blocks0 = gp_debug_live_blocks();
    int64_t cap0 = gp_debug_point_cap();
    static Scene s;
    scene_init_empty(&s);
    int o = gpt_object(&s);
    GpData* g = object_gpencil(&s, &s.objects[o]);
    GpFrame* f = &g->layers[0].frames[0];
    for (int i = 0; i < 1000; i++) gpt_tagged(f->drawing, 100, (float)i);
    CHECK(gp_undo_bytes(&s) == 0, "sem passos: nada preso");
    enum { STEPS = 32 };
    static GpUndo ring[STEPS];
    CHECK(gp_undo_capture(&ring[0], &s) && gp_undo_bytes(&s) == 0, "o passo compartilha tudo");
    for (int i = 1; i < STEPS; i++) {
        gpt_tagged(gp_frame_drawing_mutable(f), 100, 2000.0f + (float)i);
        CHECK(gp_undo_capture(&ring[i], &s), "passo %d", i);
    }
    double ratio = (double)(gp_debug_point_cap() - cap0) / (double)f->drawing->point_count;
    printf("    undo de %d passos: %.3f x P, %.2f MiB presos\n", STEPS, ratio, (double)gp_undo_bytes(&s) / 1048576.0);
    CHECK(ratio <= 1.5, "pontos reservados / P: %.2f", ratio);
    size_t held = gp_undo_bytes(&s);
    CHECK(held > 0 && held <= (size_t)STEPS * (GP_BLOCK_POINTS * sizeof(GpPoint) + GP_BLOCK_STROKES * sizeof(GpStroke) +
                                               sizeof(GpBlock)),
          "bytes presos só pelos passos: %zu", held);
    CHECK(gp_undo_bytes(&s) == held, "contar de novo dá o mesmo");
    for (int i = 0; i < STEPS; i++) gp_undo_free(&ring[i]);
    CHECK(gp_undo_bytes(&s) == 0, "sem passos de novo");
    scene_clear(&s);
    CHECK(gp_debug_live_blocks() == blocks0, "blocos vivos: %d", gp_debug_live_blocks() - blocks0);
}

#include "test_gpencil_gpu.c"
#include "test_gpencil_render.c"
#include "test_gpencil_draw.c"
#include "test_gpencil_timeline.c"
#include "test_gpencil_input.c"
#include "test_gpencil_stroke.c"
#include "test_gpencil_ux.c"
#include "test_gpencil_shape.c"
#include "test_gpencil_fill.c"
#include "test_gpencil_edit.c"
#include "test_gpencil_interp.c"

static void test_gpencil_all(void) {
    test_gpencil_edit();
    test_gpencil_interp();
    test_gpencil_ux();
    test_gpencil_shapes();
    test_gpencil_fill();
    test_gpencil_input();
    test_gpencil_stroke_filters();
    test_gpencil_timeline();
    test_gpencil_timeline_clipboard();
    test_gpencil_drawing();
    test_gpencil_feed();
    test_gpencil_sweep();
    test_gpencil_box_erase();
    test_gpencil_pick_boxes();
    test_gpencil_defaults();
    test_gpencil_render();
    test_gpencil_parity();
    test_gpencil_gpu();
    test_gpencil_undo();
    test_gpencil_undo_memory();
    test_gpencil_data();
    test_gpencil_object();
    test_gpencil_file();
}

// v108: the join of v106 (Grease Pencil) and v107 (shader node groups), two branches never published
// (notas-dev/tlend-versao-108.md). A file with both makes the round trip bit for bit; the files each branch wrote (a real
// 106 and a real 107 in tests/data/tlend_juncao, the am-regress's curves before the join) and the 106 / 107 headers of
// the GP and the groups open.
static void test_gpencil_file_join(void) {
    printf("grease pencil + grupos de nós: arquivo .tlend v108\n");
    int live0 = gp_debug_live_drawings();
    static Scene s, r, r2;
    static NodeTree grouped, flat;
    int o = gpt_rich_scene(&s);
    ShGroup* surf = sg_surface_group(&s, "NG_juncao");
    int m = scene_add_material(&s, "Com grupo");
    sg_pair(&s, surf, &grouped, &flat, false, 0.3f, 0.6f);
    *s.materials[m].tree = grouped;
    char err[256] = "";
    CHECK(scene_save_file(&s, gpt_view(), "gpencil_tmp.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(gpt_file_has("gpencil_tmp.tlend", "TLENDER 108\n") && gpt_file_has("gpencil_tmp.tlend", "gpencils 1\n") &&
              gpt_file_has("gpencil_tmp.tlend", "shgroups 1\n") && gpt_file_has("gpencil_tmp.tlend", "gpmat "),
          "v108 com os blocos dos dois lados");
    scene_init_empty(&r);
    CHECK(scene_load_file(&r, NULL, "gpencil_tmp.tlend", err, sizeof err), "abrir: %s", err);
    const GpData* a = object_gpencil(&s, &s.objects[o]);
    const GpData* b = r.object_count == s.object_count ? object_gpencil(&r, &r.objects[o]) : NULL;
    CHECK(b && gpt_same_data(a, b), "GP: ida e volta bit a bit");
    CHECK(shgroup_count(&r) == 1 && shgroup_find(&r, "NG_juncao") == 0 && r.material_count == s.material_count,
          "grupo e materiais de volta");
    CHECK(scene_save_file(&r, gpt_view(), "gpencil_tmp2.tlend", err, sizeof err) &&
              gpt_files_equal("gpencil_tmp.tlend", "gpencil_tmp2.tlend"),
          "salvar de novo dá o mesmo arquivo");
    scene_clear(&r);
    // the 106 and 107 headers: each branch's reader took its blocks by label, the join reads both
    for (int version = 106; version <= 107; version++) {
        CHECK(gpt_set_version("gpencil_tmp.tlend", "gpencil_tmp2.tlend", version), "v%d", version);
        scene_init_empty(&r2);
        bool open = scene_load_file(&r2, NULL, "gpencil_tmp2.tlend", err, sizeof err);
        const GpData* c = open && r2.object_count == s.object_count ? object_gpencil(&r2, &r2.objects[o]) : NULL;
        CHECK(c && gpt_same_data(a, c) && shgroup_count(&r2) == 1, "cabeçalho v%d abre igual: %s", version, err);
        scene_clear(&r2);
    }
    // the real files of before the join: the 106 of the grease-pencil branch and the 107 of mcp-modelagem
    static const char* reals[2] = { "curvas_v106.tlend", "curvas_v107.tlend" };
    for (int k = 0; k < 2; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/tests/data/tlend_juncao/%s", TLENDER_SOURCE_DIR, reals[k]);
        scene_init_empty(&r2);
        bool open = scene_load_file(&r2, NULL, path, err, sizeof err);
        CHECK(open, "%s abre: %s", reals[k], err);
        CHECK(open && scene_save_file(&r2, gpt_view(), k ? "gpencil_tmp2.tlend" : "gpencil_tmp.tlend", err, sizeof err),
              "%s: salvar como v108", reals[k]);
        scene_clear(&r2);
    }
    CHECK(gpt_files_equal("gpencil_tmp.tlend", "gpencil_tmp2.tlend"), "o 106 e o 107 abrem como a mesma cena");
    remove("gpencil_tmp.tlend");
    remove("gpencil_tmp2.tlend");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

// The modes of the command line ("gpencil", "gpencil-<slice>"); -1: not one of them
static int test_gpencil_main(const char* mode) {
    if (strcmp(mode, "gpencil") == 0) test_gpencil_data();
    else if (strcmp(mode, "gpencil-objeto") == 0) test_gpencil_object();
    else if (strcmp(mode, "gpencil-arquivo") == 0) test_gpencil_file(), test_gpencil_file_join();
    else if (strcmp(mode, "gpencil-undo") == 0) test_gpencil_undo(), test_gpencil_undo_memory();
    else if (strcmp(mode, "gpencil-desenho") == 0)
        test_gpencil_drawing(), test_gpencil_feed(), test_gpencil_sweep(), test_gpencil_box_erase(), test_gpencil_pick_boxes();
    else if (strcmp(mode, "gpencil-timeline") == 0) test_gpencil_timeline(), test_gpencil_timeline_clipboard();
    else if (strcmp(mode, "gpencil-padroes") == 0) test_gpencil_defaults();
    else if (strcmp(mode, "gpencil-entrada") == 0) test_gpencil_input();
    else if (strcmp(mode, "gpencil-traco") == 0) test_gpencil_stroke_filters();
    else if (strcmp(mode, "gpencil-uso") == 0) test_gpencil_ux();
    else if (strcmp(mode, "gpencil-formas") == 0) test_gpencil_shapes();
    else if (strcmp(mode, "gpencil-balde") == 0) test_gpencil_fill();
    else if (strcmp(mode, "gpencil-edicao") == 0) test_gpencil_edit();
    else if (strcmp(mode, "gpencil-interp") == 0) test_gpencil_interp();
    else if (strcmp(mode, "gpencil-gpu") == 0) test_gpencil_gpu();
    else if (strcmp(mode, "gpencil-render") == 0) test_gpencil_render();
    else if (strcmp(mode, "gpencil-paridade") == 0) test_gpencil_parity();
    else return -1;
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
