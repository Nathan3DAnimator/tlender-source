// Rotoscoping (T2, 2026-10-27): masks (mask.h) rasterized against the exact areas and the falloffs, the layers'
// blending, the point keys, the .tlend v81 block and the mattes' sidecar, the export to PNG / EXR, the compositor's
// Mask node, the planar tracker on a synthetic plane with known homographies (corner error in pixels), the optical flow
// on a known shift and the automatic rotoscoping on a synthetic video against its true matte (IoU per frame), and the
// mattes turned into an animated shape. Included by test_core.c.
#include "compositor.h"
#include "mask.h"
#include "roto_auto.h"
#include "roto_matte.h"
#include "roto_sam.h"
#include "roto_track.h"

static Mask* roto_new_mask(MaskSet* set, int w, int h) {
    mask_set_init(set);
    int i = mask_set_add(set, "Mask");
    Mask* m = &set->masks[i];
    m->width = w, m->height = h;
    return m;
}

// A spline of n points (normalized), with handle type and feather (pixels of the larger side).
static int roto_add_poly(Mask* m, int layer, const float (*pts)[2], int n, int handle, float feather_px, bool cyclic) {
    MaskLayer* l = &m->layers[layer];
    int si = mask_layer_add_spline(l, MASK_SPLINE_BEZIER);
    MaskSpline* sp = &l->splines[si];
    sp->cyclic = cyclic;
    for (int i = 0; i < n; i++) {
        MaskPointValue v;
        memset(&v, 0, sizeof v);
        v.co[0] = pts[i][0], v.co[1] = pts[i][1];
        memcpy(v.h1, v.co, sizeof v.co), memcpy(v.h2, v.co, sizeof v.co);
        v.feather = feather_px / mask_feather_scale(m);
        mask_spline_add_point(sp, -1, &v, handle);
    }
    mask_spline_calc_handles(sp);
    return si;
}

// A circle of radius r pixels around (cx, cy) pixels: 4 Bézier points with the 0.5523 handles.
static int roto_add_circle(Mask* m, int layer, float cx, float cy, float r, float feather_px) {
    MaskLayer* l = &m->layers[layer];
    int si = mask_layer_add_spline(l, MASK_SPLINE_BEZIER);
    MaskSpline* sp = &l->splines[si];
    sp->cyclic = true;
    const float k = 0.5522847f;
    for (int i = 0; i < 4; i++) {
        float a = (float)i * 1.5707963f, c = cosf(a), s = sinf(a);
        float px = cx + r * c, py = cy + r * s, tx = -s * r * k, ty = c * r * k;
        MaskPointValue v;
        mask_from_pixels(m, px, py, &v.co[0], &v.co[1]);
        mask_from_pixels(m, px - tx, py - ty, &v.h1[0], &v.h1[1]);
        mask_from_pixels(m, px + tx, py + ty, &v.h2[0], &v.h2[1]);
        v.feather = feather_px / mask_feather_scale(m);
        mask_spline_add_point(sp, -1, &v, MASK_HANDLE_ALIGNED);
    }
    return si;
}

static double roto_sum(const float* v, int n) {
    double s = 0;
    for (int i = 0; i < n; i++) s += v[i];
    return s;
}

// Exact area of polygon p (n points, pixels) inside the pixel square [px, px+1] x [py, py+1]: Sutherland-Hodgman clip
// against the 4 sides, then the shoelace area.
static double roto_pixel_cover(const double (*p)[2], int n, int px, int py) {
    double a[16][2], b[16][2];
    int na = n;
    for (int i = 0; i < n; i++) a[i][0] = p[i][0], a[i][1] = p[i][1];
    for (int side = 0; side < 4; side++) {
        int ax = side & 1, nb = 0;                                  // 0: x >= px, 1: y >= py, 2: x <= px+1, 3: y <= py+1
        double lim = side < 2 ? (ax ? py : px) : (ax ? py + 1 : px + 1), sg = side < 2 ? 1 : -1;
        for (int i = 0; i < na; i++) {
            const double* s = a[i];
            const double* e = a[(i + 1) % na];
            bool sin = (s[ax] - lim) * sg >= 0, ein = (e[ax] - lim) * sg >= 0;
            if (sin) b[nb][0] = s[0], b[nb][1] = s[1], nb++;
            if (sin != ein) {
                double t = (lim - s[ax]) / (e[ax] - s[ax]);
                b[nb][0] = s[0] + (e[0] - s[0]) * t, b[nb][1] = s[1] + (e[1] - s[1]) * t, nb++;
            }
        }
        na = nb;
        memcpy(a, b, sizeof(double) * 2 * nb);
    }
    double s = 0;
    for (int i = 0; i < na; i++) s += a[i][0] * a[(i + 1) % na][1] - a[(i + 1) % na][0] * a[i][1];
    return fabs(s) * 0.5;
}

// Regression (A4 builder, 2026-11-25): an edge leaving the frame through the left or right side gave the border column
// the wrong coverage (acc_line clamped x into the box without splitting the edge: 0.317 instead of 0.180).
static void test_roto_raster_offframe(void) {
    MaskSet set;
    const int W = 100, H = 50;
    Mask* m = roto_new_mask(&set, W, H);
    const double px[4][2] = { { -20, 30 }, { 50, 2.3 }, { 121.5, 30.6 }, { 50, 47.8 } }; // leaves by the left and the right
    float pts[4][2];
    for (int i = 0; i < 4; i++) pts[i][0] = (float)(px[i][0] / W), pts[i][1] = (float)(px[i][1] / H);
    roto_add_poly(m, 0, (const float(*)[2])pts, 4, MASK_HANDLE_VECTOR, 0, true);
    float* buf = malloc(sizeof(float) * W * H);
    MaskRasterOptions o;
    mask_raster_options_default(&o, W, H, 1);
    bool ok = mask_rasterize(m, &o, buf);
    double worst = 0, got = 0, want = 0;
    int wy = -1, wx = -1;
    for (int y = 0; y < H; y++)
        for (int c = 0; c < 2; c++) {
            int x = c ? W - 1 : 0;
            double e = roto_pixel_cover(px, 4, x, y), g = buf[y * W + x], d = fabs(g - e);
            if (d > worst) worst = d, got = g, want = e, wy = y, wx = x;
        }
    CHECK(ok && worst < 2e-4, "roto: aresta saindo do quadro pela lateral, cobertura exata na coluna da borda (pior erro %.5f "
          "em x=%d y=%d: %.4f, esperado %.4f)", worst, wx, wy, got, want);
    free(buf);
    mask_set_free(&set);
}

static void test_roto_raster(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, 200, 100);
    // a rectangle at fractional coordinates: its area exactly (the coverage is exact)
    float rect[4][2] = { { 20.25f / 200, 10.5f / 100 }, { 120.75f / 200, 10.5f / 100 }, { 120.75f / 200, 70.25f / 100 },
                         { 20.25f / 200, 70.25f / 100 } };
    roto_add_poly(m, 0, (const float(*)[2])rect, 4, MASK_HANDLE_VECTOR, 0, true);
    float* buf = malloc(sizeof(float) * 200 * 100);
    MaskRasterOptions o;
    mask_raster_options_default(&o, 200, 100, 1);
    bool ok = mask_rasterize(m, &o, buf);
    double area = roto_sum(buf, 200 * 100), want = (120.75 - 20.25) * (70.25 - 10.5);
    CHECK(ok && fabs(area - want) < 1e-2, "roto: retângulo com área exata (%.4f, esperado %.4f)", area, want);
    CHECK(fabsf(buf[10 * 200 + 50] - 0.5f) < 1e-4f && fabsf(buf[30 * 200 + 20] - 0.75f) < 1e-4f &&
              fabsf(buf[30 * 200 + 120] - 0.75f) < 1e-4f && buf[30 * 200 + 60] == 1.0f && buf[5 * 200 + 60] == 0.0f,
          "roto: cobertura parcial das bordas (%.4f %.4f %.4f)", buf[10 * 200 + 50], buf[30 * 200 + 20], buf[30 * 200 + 120]);
    // the same at another size: stretched with the normalized space
    float* big = malloc(sizeof(float) * 400 * 200);
    mask_raster_options_default(&o, 400, 200, 1);
    mask_rasterize(m, &o, big);
    CHECK(fabs(roto_sum(big, 400 * 200) - want * 4) < 0.05, "roto: em outro tamanho a área escala (%.3f)", roto_sum(big, 400 * 200) / 4);
    free(big);
    mask_set_free(&set);

    // a circle: the Bézier approximation's area (pi r^2 within its 0.03% radius error)
    m = roto_new_mask(&set, 200, 200);
    roto_add_circle(m, 0, 100.3f, 97.6f, 60, 0);
    buf = realloc(buf, sizeof(float) * 200 * 200);
    mask_raster_options_default(&o, 200, 200, 1);
    mask_rasterize(m, &o, buf);
    area = roto_sum(buf, 200 * 200);
    double circ = 3.14159265 * 60 * 60;
    CHECK(fabs(area / circ - 1) < 0.002, "roto: círculo Bézier com a área de pi r² (%.5f)", area / circ);
    // the feather outwards: linear falloff, half at half the feather
    m->layers[0].falloff = MASK_FALLOFF_LINEAR;
    for (int i = 0; i < 4; i++) m->layers[0].splines[0].points[i].v.feather = 20.0f / mask_feather_scale(m);
    mask_rasterize(m, &o, buf);
    float at0 = buf[98 * 200 + 100 + 59], at_mid = buf[98 * 200 + 100 + 70], at_out = buf[98 * 200 + 100 + 82];
    CHECK(at0 > 0.97f && fabsf(at_mid - 0.5f) < 0.06f && at_out == 0.0f, "roto: pluma linear para fora (%.3f %.3f %.3f)", at0,
          at_mid, at_out);
    bool mono = true;
    for (int x = 160; x < 199; x++) mono &= buf[98 * 200 + x + 1] <= buf[98 * 200 + x] + 1e-5f;
    CHECK(mono, "roto: a pluma cai sem subir");
    // smooth falloff: smoothstep at the middle is 0.5 too, steeper near the ends
    m->layers[0].falloff = MASK_FALLOFF_SMOOTH;
    mask_rasterize(m, &o, buf);
    float sm = buf[98 * 200 + 100 + 64];
    CHECK(sm > 0.75f && sm < 0.95f, "roto: decaimento suave (%.3f)", sm);
    // inwards: negative feather, the curve itself at 0
    for (int i = 0; i < 4; i++) m->layers[0].splines[0].points[i].v.feather = -10.0f / mask_feather_scale(m);
    m->layers[0].falloff = MASK_FALLOFF_LINEAR;
    mask_rasterize(m, &o, buf);
    float in_edge = buf[98 * 200 + 100 + 59], in_mid = buf[98 * 200 + 100 + 55], in_core = buf[98 * 200 + 100 + 40];
    CHECK(in_edge < 0.2f && fabsf(in_mid - 0.5f) < 0.12f && in_core == 1.0f, "roto: pluma para dentro (%.3f %.3f %.3f)", in_edge,
          in_mid, in_core);
    // variable feather: a point with a wide one, its opposite none
    for (int i = 0; i < 4; i++) m->layers[0].splines[0].points[i].v.feather = 0;
    m->layers[0].splines[0].points[0].v.feather = 30.0f / mask_feather_scale(m);
    mask_rasterize(m, &o, buf);
    CHECK(buf[98 * 200 + 100 + 75] > 0.3f && buf[98 * 200 + 100 - 75] == 0.0f, "roto: pluma variável por ponto (%.3f %.3f)",
          buf[98 * 200 + 175], buf[98 * 200 + 25]);
    m->layers[0].splines[0].points[0].v.feather = 0;
    // the feather off (the Mask node's Feather)
    m->layers[0].splines[0].points[0].v.feather = 30.0f / mask_feather_scale(m);
    o.feather = false;
    mask_rasterize(m, &o, buf);
    CHECK(fabs(roto_sum(buf, 200 * 200) / circ - 1) < 0.002, "roto: sem pluma, a área da forma");
    o.feather = true;
    m->layers[0].splines[0].points[0].v.feather = 0;
    // holes: an inner circle in the same layer cuts a hole
    roto_add_circle(m, 0, 100.3f, 97.6f, 25, 0);
    m->layers[0].holes = true;
    mask_rasterize(m, &o, buf);
    double ring = 3.14159265 * (60.0 * 60 - 25.0 * 25);
    CHECK(fabs(roto_sum(buf, 200 * 200) / ring - 1) < 0.003 && buf[98 * 200 + 100] < 0.01f, "roto: furos (anel %.4f)",
          roto_sum(buf, 200 * 200) / ring);
    m->layers[0].holes = false;
    mask_rasterize(m, &o, buf);
    CHECK(fabs(roto_sum(buf, 200 * 200) / circ - 1) < 0.002, "roto: união (sem furos)");
    // invert and alpha
    m->layers[0].invert = true;
    m->layers[0].alpha = 0.5f;
    mask_rasterize(m, &o, buf);
    CHECK(fabsf(buf[2 * 200 + 2] - 0.5f) < 1e-5f && buf[98 * 200 + 100] < 1e-5f, "roto: inverter e opacidade (%.3f)", buf[2 * 200 + 2]);
    m->layers[0].invert = false;
    m->layers[0].alpha = 1.0f;
    mask_set_free(&set);

    // blend modes: a full layer of 0.6 alpha under a square layer
    m = roto_new_mask(&set, 64, 64);
    float full[4][2] = { { -0.1f, -0.1f }, { 1.1f, -0.1f }, { 1.1f, 1.1f }, { -0.1f, 1.1f } };
    float sq[4][2] = { { 0.25f, 0.25f }, { 0.75f, 0.25f }, { 0.75f, 0.75f }, { 0.25f, 0.75f } };
    roto_add_poly(m, 0, (const float(*)[2])full, 4, MASK_HANDLE_VECTOR, 0, true);
    m->layers[0].alpha = 0.6f;
    int l2 = mask_add_layer(m, "B", MASK_LAYER_SPLINES);
    roto_add_poly(m, l2, (const float(*)[2])sq, 4, MASK_HANDLE_VECTOR, 0, true);
    m->layers[l2].alpha = 0.5f;
    buf = realloc(buf, sizeof(float) * 64 * 64);
    mask_raster_options_default(&o, 64, 64, 1);
    struct {
        int blend;
        float want;
    } cases[] = { { MASK_BLEND_MERGE_ADD, 0.6f + 0.5f * 0.4f }, { MASK_BLEND_MERGE_SUBTRACT, 0.6f - 0.5f * 0.6f },
                  { MASK_BLEND_ADD, 1.0f },                     { MASK_BLEND_SUBTRACT, 0.1f },
                  { MASK_BLEND_LIGHTEN, 0.6f },                 { MASK_BLEND_DARKEN, 0.5f },
                  { MASK_BLEND_MUL, 0.3f },                     { MASK_BLEND_REPLACE, 0.6f * 0.5f + 1.0f * 0.5f },
                  { MASK_BLEND_DIFFERENCE, 0.1f } };
    bool blends = true;
    for (int k = 0; k < (int)(sizeof cases / sizeof cases[0]); k++) {
        m->layers[l2].blend = cases[k].blend;
        mask_rasterize(m, &o, buf);
        float c = buf[32 * 64 + 32], outv = buf[4 * 64 + 4];
        if (fabsf(c - cases[k].want) > 1e-4f || fabsf(outv - 0.6f) > 1e-4f && cases[k].blend != MASK_BLEND_MUL &&
            cases[k].blend != MASK_BLEND_DARKEN && cases[k].blend != MASK_BLEND_REPLACE) {
            blends = false;
            printf("    modo %d: %.4f (esperado %.4f), fora %.4f\n", cases[k].blend, c, cases[k].want, outv);
        }
    }
    CHECK(blends, "roto: os modos de mistura das camadas como os do Blender");
    // an open spline: a stroke
    mask_set_free(&set);
    m = roto_new_mask(&set, 100, 100);
    float line[2][2] = { { 0.1f, 0.5f }, { 0.9f, 0.5f } };
    int si = roto_add_poly(m, 0, (const float(*)[2])line, 2, MASK_HANDLE_VECTOR, 0, false);
    m->layers[0].splines[si].stroke = 3.0f / 100.0f;
    buf = realloc(buf, sizeof(float) * 100 * 100);
    mask_raster_options_default(&o, 100, 100, 1);
    mask_rasterize(m, &o, buf);
    CHECK(buf[50 * 100 + 50] == 1.0f && buf[45 * 100 + 50] < 0.5f && buf[40 * 100 + 50] == 0.0f && buf[50 * 100 + 5] == 0.0f,
          "roto: forma aberta vira um traço (%.2f %.2f)", buf[50 * 100 + 50], buf[46 * 100 + 50]);
    mask_set_free(&set);

    // motion blur: a square keyed moving 20 px in one frame, shutter 1: its value spreads along the motion
    m = roto_new_mask(&set, 100, 100);
    float s0[4][2] = { { 0.2f, 0.4f }, { 0.4f, 0.4f }, { 0.4f, 0.6f }, { 0.2f, 0.6f } };
    roto_add_poly(m, 0, (const float(*)[2])s0, 4, MASK_HANDLE_VECTOR, 0, true);
    MaskSpline* sp = &m->layers[0].splines[0];
    mask_layer_key(&m->layers[0], 1, false, MASK_INTERP_LINEAR);
    for (int i = 0; i < 4; i++) {
        MaskPointValue v = sp->points[i].v;
        v.co[0] += 0.2f, v.h1[0] += 0.2f, v.h2[0] += 0.2f;
        sp->points[i].v = v;
        mask_point_key(&sp->points[i], 2, MASK_INTERP_LINEAR);
    }
    mask_raster_options_default(&o, 100, 100, 1.5f);
    o.motion_blur = true, o.samples = 32, o.shutter = 1.0f;
    mask_rasterize(m, &o, buf);
    double mb = roto_sum(buf, 100 * 100);
    CHECK(fabs(mb - 400.0) < 2.0 && buf[50 * 100 + 21] < 0.3f && buf[50 * 100 + 39] > 0.95f && buf[50 * 100 + 57] < 0.3f,
          "roto: desfoque de movimento conserva a área e espalha (%.2f; %.2f %.2f %.2f)", mb, buf[50 * 100 + 21],
          buf[50 * 100 + 39], buf[50 * 100 + 57]);
    free(buf);
    mask_set_free(&set);
}

static void test_roto_keys(void) {
    MaskPoint p;
    memset(&p, 0, sizeof p);
    p.v.co[0] = 0, p.v.co[1] = 0;
    mask_point_key(&p, 1, MASK_INTERP_LINEAR);
    p.v.co[0] = 1.0f;
    mask_point_key(&p, 11, MASK_INTERP_LINEAR);
    MaskPointValue v;
    mask_point_eval(&p, 6, &v);
    CHECK(fabsf(v.co[0] - 0.5f) < 1e-6f, "roto: key linear no meio (%.4f)", v.co[0]);
    mask_point_eval(&p, -5, &v);
    float before = v.co[0];
    mask_point_eval(&p, 50, &v);
    CHECK(before == 0.0f && v.co[0] == 1.0f, "roto: antes e depois das keys, as pontas");
    p.keys[0].interp = MASK_INTERP_CONSTANT;
    mask_point_eval(&p, 10, &v);
    CHECK(v.co[0] == 0.0f, "roto: key constante segura o valor");
    // smooth through three keys: passes through each one, no overshoot between equal neighbors
    p.keys[0].interp = MASK_INTERP_SMOOTH;
    p.v.co[0] = 1.0f;
    mask_point_key(&p, 21, MASK_INTERP_SMOOTH);
    p.keys[1].interp = MASK_INTERP_SMOOTH;
    bool through = true, flat = true;
    for (int k = 0; k < p.key_count; k++) {
        mask_point_eval(&p, (float)p.keys[k].frame, &v);
        through &= fabsf(v.co[0] - p.keys[k].v.co[0]) < 1e-6f;
    }
    for (int f = 11; f <= 21; f++) {
        mask_point_eval(&p, (float)f, &v);
        flat &= fabsf(v.co[0] - 1.0f) < 0.15f;
    }
    CHECK(through && flat, "roto: key suave passa pelas keys");
    CHECK(mask_point_has_key(&p, 11) && mask_point_unkey(&p, 11) && !mask_point_has_key(&p, 11) && p.key_count == 2,
          "roto: apagar uma key");
    free(p.keys);

    // the shape key and the points key on a layer
    MaskSet set;
    Mask* m = roto_new_mask(&set, 100, 100);
    float sq[4][2] = { { 0.2f, 0.2f }, { 0.4f, 0.2f }, { 0.4f, 0.4f }, { 0.2f, 0.4f } };
    roto_add_poly(m, 0, (const float(*)[2])sq, 4, MASK_HANDLE_VECTOR, 0, true);
    MaskLayer* l = &m->layers[0];
    CHECK(mask_layer_key(l, 1, false, MASK_INTERP_LINEAR) == 4, "roto: keyframe da forma keya os 4 pontos");
    l->splines[0].points[2].select = MASK_SEL_POINT;
    MaskPointValue nv = l->splines[0].points[2].v;
    nv.co[0] = 0.8f;
    mask_point_set(&l->splines[0].points[2], 21, &nv); // an animated point: the edit keys it
    CHECK(l->splines[0].points[2].key_count == 2 && l->splines[0].points[0].key_count == 1,
          "roto: editar um ponto animado grava a key só nele");
    int frames[8];
    CHECK(mask_layer_key_frames(l, frames, 8) == 2 && frames[0] == 1 && frames[1] == 21, "roto: quadros com keys da camada");
    CHECK(mask_layer_key(l, 11, true, MASK_INTERP_LINEAR) == 1 && l->splines[0].points[2].key_count == 3 &&
              l->splines[0].points[1].key_count == 1,
          "roto: keyframe só dos pontos selecionados");
    // a point inserted into an animated spline gets the neighbors' key frames
    MaskPointValue ins;
    memset(&ins, 0, sizeof ins);
    ins.co[0] = 0.3f, ins.co[1] = 0.2f;
    int at = mask_spline_add_point(&l->splines[0], 1, &ins, MASK_HANDLE_VECTOR);
    CHECK(at == 1 && l->splines[0].points[1].key_count == l->splines[0].points[0].key_count, "roto: ponto novo herda as keys");
    mask_set_free(&set);
}

static bool roto_mask_equal(const Mask* a, const Mask* b) {
    if (a->layer_count != b->layer_count || strcmp(a->name, b->name) || strcmp(a->clip, b->clip)) return false;
    for (int f = -3; f <= 30; f += 3)
        if (mask_hash(a, (float)f) != mask_hash(b, (float)f)) return false;
    for (int li = 0; li < a->layer_count; li++) {
        const MaskLayer *x = &a->layers[li], *y = &b->layers[li];
        if (strcmp(x->name, y->name) || x->matte.seed_count != y->matte.seed_count || x->track.ref_frame != y->track.ref_frame)
            return false;
        for (int s = 0; s < x->matte.seed_count; s++)
            if (x->matte.seeds[s].count != y->matte.seeds[s].count || x->matte.seeds[s].frame != y->matte.seeds[s].frame)
                return false;
    }
    return true;
}

static void test_roto_files(void) {
    Scene s;
    scene_init_empty(&s);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Roto da cena");
    Mask* m = &set->masks[mi];
    m->width = 64, m->height = 48, m->frame_start = 1, m->frame_end = 24;
    snprintf(m->clip, sizeof m->clip, "C:/clipes/plano 01.mp4");
    float sq[4][2] = { { 0.2f, 0.2f }, { 0.6f, 0.25f }, { 0.55f, 0.7f }, { 0.15f, 0.6f } };
    roto_add_poly(m, 0, (const float(*)[2])sq, 4, MASK_HANDLE_AUTO, 3.5f, true);
    MaskLayer* l = &m->layers[0];
    l->blend = MASK_BLEND_DIFFERENCE, l->falloff = MASK_FALLOFF_ROOT, l->alpha = 0.75f, l->invert = true, l->holes = true;
    snprintf(l->name, sizeof l->name, "Camada com espaço");
    mask_layer_key(l, 1, false, MASK_INTERP_SMOOTH);
    l->splines[0].points[1].v.co[0] = 0.9f;
    mask_point_key(&l->splines[0].points[1], 12, MASK_INTERP_LINEAR);
    float H[9] = { 1.01f, 0.02f, 3.0f, -0.01f, 0.99f, -2.0f, 0.0001f, 0, 1 };
    l->track.enabled = true, l->track.ref_frame = 1;
    float I[9];
    mat3_identity(I);
    mask_track_set(&l->track, 1, I);
    mask_track_set(&l->track, 5, H);
    int ml = mask_add_layer(m, "Automática", MASK_LAYER_MATTE);
    MaskLayer* al = &m->layers[ml];
    uint8_t* a = malloc(64 * 48);
    for (int i = 0; i < 64 * 48; i++) a[i] = (uint8_t)((i % 64) * 4);
    mask_matte_set(al, 3, a, 64, 48);
    mask_matte_set(al, 7, a, 64, 48);
    MaskSeed sd = { 3, { 0.1f, 0.1f, 0.8f, 0.9f }, 2, NULL };
    float pts[2][3] = { { 0.5f, 0.5f, 1 }, { 0.05f, 0.05f, 0 } };
    sd.pts = pts;
    mask_seed_set(al, &sd);
    int m2 = mask_set_add(set, "Outra");
    (void)m2;
    set->active = 0;
    // the compositor's Mask node keeps the mask's name in the file
    s.comp_tree = malloc(sizeof *s.comp_tree);
    comp_tree_default(s.comp_tree);
    s.use_compositing = true;
    int mkn = nodetree_add_node(s.comp_tree, CMP_NODE_MASK, -300, 200);
    snprintf(s.comp_tree->nodes[mkn].image, sizeof s.comp_tree->nodes[mkn].image, "Roto da cena");
    char path[1100], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/tlender_roto_test.tlend", TLENDER_SOURCE_DIR);
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    CHECK(saved, "roto: salvar .tlend v81 (%s)", err);
    Scene r;
    scene_init_empty(&r);
    bool loaded = scene_load_file(&r, &view, path, err, sizeof err);
    CHECK(loaded && r.masks && r.masks->count == 2 && r.masks->active == 0, "roto: ler .tlend v81 (%s)", err);
    bool node_ok = false;
    for (int i = 0; loaded && r.comp_tree && i < r.comp_tree->node_count; i++)
        if (r.comp_tree->nodes[i].type == CMP_NODE_MASK) node_ok = strcmp(r.comp_tree->nodes[i].image, "Roto da cena") == 0;
    CHECK(node_ok, "roto: o node Máscara guarda o nome da máscara no arquivo");
    if (loaded && r.masks && r.masks->count == 2) {
        Mask* q = &r.masks->masks[0];
        CHECK(roto_mask_equal(m, q), "roto: máscara igual depois de salvar (camadas, keys, rastreio, sementes)");
        int w = 0, h = 0;
        uint8_t* b = mask_matte_get(&q->layers[1], 7, &w, &h);
        CHECK(b && w == 64 && h == 48 && memcmp(a, b, 64 * 48) == 0 && mask_matte_frames(&q->layers[1]) == 2,
              "roto: máscaras automáticas no .tlroto ao lado");
        free(b);
    }
    // undo: a copy shares the mattes and frees cleanly
    MaskSet cp;
    CHECK(mask_set_copy(&cp, set) && roto_mask_equal(&cp.masks[0], m) &&
              cp.masks[0].layers[1].matte.frames[0] == m->layers[1].matte.frames[0],
          "roto: cópia do desfazer compartilha as máscaras automáticas");
    mask_set_free(&cp);
    // without masks: the sidecar goes
    scene_masks_free(&s);
    scene_save_file(&s, &view, path, err, sizeof err);
    char side[1200];
    snprintf(side, sizeof side, "%s.tlroto", path);
    FILE* f = tl_fopen(side, "rb");
    CHECK(!f, "roto: sem máscaras o .tlroto é apagado");
    if (f) fclose(f);
    tl_remove_file(path);
    free(a);
    scene_clear(&s);
    scene_clear(&r);
}

static void test_roto_export(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, 80, 60);
    roto_add_circle(m, 0, 40, 30, 20, 6);
    m->frame_start = 1, m->frame_end = 2;
    char dir[1100], path[1200], err[256] = "";
    snprintf(dir, sizeof dir, "%s/tests/data/roto_export", TLENDER_SOURCE_DIR);
    MaskRasterOptions o;
    mask_raster_options_default(&o, 80, 60, 1);
    float* ref = malloc(sizeof(float) * 80 * 60);
    mask_rasterize(m, &o, ref);
    for (int fmt = 0; fmt < 3; fmt++) {
        snprintf(path, sizeof path, "%s/mask_%s_####", dir, fmt == 0 ? "png8" : fmt == 1 ? "png16" : "exr");
        int n = mask_export_images(m, &o, 1, 2, path, fmt == 2 ? IMF_OPEN_EXR : IMF_PNG, fmt == 0 ? 8 : (fmt == 1 ? 16 : 32),
                                   err, sizeof err);
        CHECK(n == 2, "roto: exportar %d quadros (%s)", n, err);
        char file[1300];
        snprintf(file, sizeof file, "%s/mask_%s_0002.%s", dir, fmt == 0 ? "png8" : fmt == 1 ? "png16" : "exr", fmt == 2 ? "exr" : "png");
        TlImage im;
        memset(&im, 0, sizeof im);
        bool ok = image_load_file(&im, file) && im.width == 80 && im.height == 60;
        double maxd = 0;
        for (int y = 0; ok && y < 60; y++)
            for (int x = 0; x < 80; x++) {
                float v;
                if (im.hdr) v = im.hdr[((size_t)y * 80 + x) * 4];
                else v = (float)(im.texels[(size_t)y * 80 + x] & 255) / 255.0f;
                double d = fabs(v - ref[(size_t)y * 80 + x]);
                if (d > maxd) maxd = d;
            }
        CHECK(ok && maxd < (fmt == 2 ? 1e-5 : 0.5 / 255.0 + 1e-6), "roto: %s relido igual à máscara (diferença %.6f)",
              fmt == 0 ? "PNG 8 bits" : fmt == 1 ? "PNG 16 bits" : "EXR", maxd);
        image_data_free(&im);
        for (int fr = 1; fr <= 2; fr++) {
            snprintf(file, sizeof file, "%s/mask_%s_%04d.%s", dir, fmt == 0 ? "png8" : fmt == 1 ? "png16" : "exr", fr, fmt == 2 ? "exr" : "png");
            tl_remove_file(file);
        }
    }
    free(ref);
    mask_set_free(&set);
}

static MaskSet* g_roto_comp_set;
static const struct Mask* roto_comp_mask(void* user, const char* name) {
    (void)user;
    int i = mask_set_find(g_roto_comp_set, name);
    return i >= 0 ? &g_roto_comp_set->masks[i] : NULL;
}

static void test_roto_compositor(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, 96, 64);
    roto_add_circle(m, 0, 40, 30, 18, 5);
    g_roto_comp_set = &set;
    static NodeTree t;
    nodetree_init(&t);
    int mk = nodetree_add_node(&t, CMP_NODE_MASK, 0, 0);
    snprintf(t.nodes[mk].image, sizeof t.nodes[mk].image, "Mask");
    int go = nodetree_add_node(&t, CMP_NODE_GROUP_OUTPUT, 300, 0);
    CHECK(mk >= 0 && go >= 0 && nodetree_link(&t, mk, 0, go, 0), "roto: node Máscara ligado à saída");
    CompInput in;
    memset(&in, 0, sizeof in);
    in.render_w = 96, in.render_h = 64, in.frame = 1;
    in.mask = roto_comp_mask;
    Compositor* comp = comp_create();
    CompImage res = { 0 };
    char err[160] = "";
    bool ok = comp_evaluate(comp, &t, &in, &res, NULL, err, sizeof err) && res.rgba && res.width == 96 && res.height == 64;
    float* ref = malloc(sizeof(float) * 96 * 64);
    MaskRasterOptions o;
    mask_raster_options_default(&o, 96, 64, 1);
    o.render = true;
    mask_rasterize(m, &o, ref);
    double maxd = 0;
    for (int i = 0; ok && i < 96 * 64; i++) maxd = fmax(maxd, fabs(res.rgba[i * 4] - ref[i]));
    CHECK(ok && maxd < 1e-5, "roto: node Máscara = a máscara rasterizada (%s, diferença %.2e)", err, maxd);
    // a change in the mask reaches the cached tree
    free(res.rgba);
    res.rgba = NULL;
    m->layers[0].invert = true;
    ok = comp_evaluate(comp, &t, &in, &res, NULL, err, sizeof err) && res.rgba;
    CHECK(ok && fabsf(res.rgba[0] - 1.0f) < 1e-5f, "roto: mudar a máscara refaz o node (cache)");
    free(res.rgba);
    // fixed size and motion blur inputs
    t.nodes[mk].in[0][0] = CMP_MASK_SIZE_FIXED;
    t.nodes[mk].in[1][0] = 32, t.nodes[mk].in[2][0] = 32;
    res.rgba = NULL;
    ok = comp_evaluate(comp, &t, &in, &res, NULL, err, sizeof err) && res.rgba && res.width == 96;
    CHECK(ok, "roto: tamanho fixo realizado no tamanho do render");
    free(res.rgba);
    comp_free(comp);
    free(ref);
    mask_set_free(&set);
}

// --- Synthetic clips -------------------------------------------------------------------------------------------------

static float roto_hash(int x, int y, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

// Smooth value noise (cells of `cell` pixels).
static float roto_noise(float x, float y, float cell, int seed) {
    x /= cell, y /= cell;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    float a = roto_hash(x0, y0, seed), b = roto_hash(x0 + 1, y0, seed), c = roto_hash(x0, y0 + 1, seed), d = roto_hash(x0 + 1, y0 + 1, seed);
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

static float roto_texture(float x, float y, int seed) {
    return 0.55f * roto_noise(x, y, 9.0f, seed) + 0.3f * roto_noise(x, y, 4.0f, seed + 1) + 0.15f * roto_noise(x, y, 2.0f, seed + 2);
}

// The planar track's clip: a textured plane (seed 1) seen through H_f over a different texture (seed 7).
#define RT_W 320
#define RT_H 240
static void roto_plane_h(int f, float H[9]) {
    float t = (float)(f - 1);
    float ang = 0.025f * t, s = 1.0f + 0.012f * t, c = cosf(ang) * s, sn = sinf(ang) * s;
    float cx = 160, cy = 120;
    // rotate and scale around the center, translate, a little perspective
    float A[9] = { c, -sn, cx - c * cx + sn * cy + 2.7f * t, sn, c, cy - sn * cx - c * cy + 1.3f * t, 0.00004f * t, -0.00003f * t, 1 };
    memcpy(H, A, sizeof A);
}

static bool roto_plane_frame(void* user, int frame, RotoGray* out) {
    (void)user;
    out->w = RT_W, out->h = RT_H;
    out->p = malloc(sizeof(float) * RT_W * RT_H);
    if (!out->p) return false;
    float H[9], Hi[9];
    roto_plane_h(frame, H);
    mat3_inverse(H, Hi);
    for (int y = 0; y < RT_H; y++)
        for (int x = 0; x < RT_W; x++) {
            float u, v;
            mat3_apply(Hi, (float)x, (float)y, &u, &v);
            bool on = u > 60 && u < 260 && v > 50 && v < 190;
            out->p[y * RT_W + x] = on ? roto_texture(u, v, 1) : 0.6f * roto_texture((float)x, (float)y, 7) + 0.2f;
        }
    return true;
}

// The same clip with something passing in front of the plane from frame 6 on (screen space, its own texture): a disc
// of radius occ[0] crossing the region, or (occ[0] < 0) a wall covering almost all of it.
static bool roto_plane_occl_frame(void* user, int frame, RotoGray* out) {
    if (!roto_plane_frame(NULL, frame, out)) return false;
    const float* occ = user;
    if (frame < 6) return true;
    float t = (float)(frame - 6);
    for (int y = 0; y < RT_H; y++)
        for (int x = 0; x < RT_W; x++) {
            bool in;
            if (occ[0] > 0) {
                float cx = 70 + 9 * t, cy = 125;
                in = (x - cx) * (x - cx) + (y - cy) * (y - cy) < occ[0] * occ[0];
            } else {
                in = x > 40 && x < 300 && y > 40 && y < 210;
            }
            if (in) out->p[y * RT_W + x] = 0.9f + 0.1f * roto_texture((float)x, (float)y, 13);
        }
    return true;
}

// The worst corner distance of a track to the true plane motion, frames 2..last.
static double roto_track_worst(const Mask* m, const float quad[4][2], int last) {
    double worst = 0;
    for (int f = 2; f <= last; f++) {
        float Hf[9], H1[9], H1i[9], T[9], Ht[9];
        roto_plane_h(f, Hf);
        roto_plane_h(1, H1);
        mat3_inverse(H1, H1i);
        mat3_mul(Hf, H1i, T);
        mask_track_eval(&m->layers[0].track, (float)f, Ht);
        for (int k = 0; k < 4; k++) {
            float px = quad[k][0] * RT_W, py = quad[k][1] * RT_H, ax, ay, bx, by;
            mat3_apply(T, px, py, &ax, &ay);
            mat3_apply(Ht, px, py, &bx, &by);
            double d = hypot(ax - bx, ay - by);
            if (d > worst) worst = d;
            if (getenv("ROTO_PROF") && k == 3) printf("      quadro %d: canto 3 a %.3f px\n", f, d);
        }
    }
    return worst;
}

static void test_roto_track_occlusion(void) {
    float quad[4][2] = { { 90.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 160.0f / RT_H },
                         { 90.0f / RT_W, 160.0f / RT_H } };
    RotoTrackOptions o;
    roto_track_options_default(&o);
    char err[256] = "";
    // a disc covering up to a quarter of the region: the robust weights ignore it
    MaskSet set;
    Mask* m = roto_new_mask(&set, RT_W, RT_H);
    roto_add_poly(m, 0, (const float(*)[2])quad, 4, MASK_HANDLE_VECTOR, 0, true);
    float disc[1] = { 34.0f };
    int n = roto_track_layer(m, 0, 1, 16, roto_plane_occl_frame, disc, &o, err, sizeof err);
    double worst = roto_track_worst(m, (const float(*)[2])quad, n + 1);
    CHECK(n == 15 && worst < 0.5, "roto: rastreio com oclusão parcial (%d quadros, pior canto %.3f px, %s)", n, worst, err);
    mask_set_free(&set);
    // a wall covering almost all of it: the track stops there with a message, the frames before stay good
    m = roto_new_mask(&set, RT_W, RT_H);
    roto_add_poly(m, 0, (const float(*)[2])quad, 4, MASK_HANDLE_VECTOR, 0, true);
    float wall[1] = { -1.0f };
    err[0] = 0;
    n = roto_track_layer(m, 0, 1, 16, roto_plane_occl_frame, wall, &o, err, sizeof err);
    worst = roto_track_worst(m, (const float(*)[2])quad, n + 1);
    CHECK(n == 4 && err[0] && worst < 0.35, "roto: rastreio coberto para no quadro 6 com aviso (%d quadros, pior canto %.3f px: %s)",
          n, worst, err);
    mask_set_free(&set);
}

static void test_roto_track(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, RT_W, RT_H);
    float quad[4][2] = { { 90.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 160.0f / RT_H },
                         { 90.0f / RT_W, 160.0f / RT_H } };
    roto_add_poly(m, 0, (const float(*)[2])quad, 4, MASK_HANDLE_VECTOR, 0, true);
    RotoTrackOptions o;
    roto_track_options_default(&o);
    char err[256] = "";
    double t0 = tl_time_seconds();
    int n = roto_track_layer(m, 0, 1, 16, roto_plane_frame, NULL, &o, err, sizeof err);
    double dt = tl_time_seconds() - t0;
    CHECK(n == 15, "roto: rastrear 15 quadros (%d, %s)", n, err);
    // the corners against the true homography: H_f * H_1^-1 maps the quad
    double worst = 0;
    for (int f = 2; f <= 16; f++) {
        float Hf[9], H1[9], H1i[9], T[9], Ht[9];
        roto_plane_h(f, Hf);
        roto_plane_h(1, H1);
        mat3_inverse(H1, H1i);
        mat3_mul(Hf, H1i, T);
        mask_track_eval(&m->layers[0].track, (float)f, Ht);
        for (int k = 0; k < 4; k++) {
            float px = quad[k][0] * RT_W, py = quad[k][1] * RT_H, ax, ay, bx, by;
            mat3_apply(T, px, py, &ax, &ay);
            mat3_apply(Ht, px, py, &bx, &by);
            double d = hypot(ax - bx, ay - by);
            if (d > worst) worst = d;
        }
    }
    CHECK(worst < 0.35, "roto: cantos rastreados a %.3f px da homografia verdadeira (%.1f ms/quadro)", worst, dt * 1000 / (n > 0 ? n : 1));
    printf("    rastreio planar 320x240: %.2f ms/quadro, pior canto %.3f px\n", dt * 1000 / (n > 0 ? n : 1), worst);
    // the shape follows: its evaluated points sit on the moved plane
    int np;
    MaskPointValue* pv = mask_spline_eval(m, &m->layers[0], &m->layers[0].splines[0], 16, &np);
    float Hf[9], H1[9], H1i[9], T[9];
    roto_plane_h(16, Hf), roto_plane_h(1, H1);
    mat3_inverse(H1, H1i), mat3_mul(Hf, H1i, T);
    float ex, ey;
    mat3_apply(T, 90, 80, &ex, &ey);
    CHECK(pv && hypotf(pv[0].co[0] - ex, pv[0].co[1] - ey) < 0.4f, "roto: a forma acompanha o rastreio");
    free(pv);
    // rebase: the reference at frame 9 keeps the shapes in place on screen
    MaskPointValue before;
    pv = mask_spline_eval(m, &m->layers[0], &m->layers[0].splines[0], 12, &np);
    before = pv[2];
    free(pv);
    roto_track_rebase(m, 0, 9);
    pv = mask_spline_eval(m, &m->layers[0], &m->layers[0].splines[0], 12, &np);
    CHECK(pv && hypotf(pv[2].co[0] - before.co[0], pv[2].co[1] - before.co[1]) < 1e-2f && m->layers[0].track.ref_frame == 9,
          "roto: referência em outro quadro sem mover as formas");
    free(pv);
    mask_set_free(&set);
}

static void test_roto_flow(void) {
    RotoGray a = { 160, 120, malloc(sizeof(float) * 160 * 120) }, b = { 160, 120, malloc(sizeof(float) * 160 * 120) };
    for (int y = 0; y < 120; y++)
        for (int x = 0; x < 160; x++) {
            a.p[y * 160 + x] = roto_texture((float)x, (float)y, 3);
            b.p[y * 160 + x] = roto_texture((float)x - 3.5f, (float)y + 2.25f, 3); // b(x) = a(x - d): b was at x - d in a
        }
    float* fx = malloc(sizeof(float) * 160 * 120);
    float* fy = malloc(sizeof(float) * 160 * 120);
    bool ok = roto_flow(&a, &b, fx, fy);
    double err = 0;
    int n = 0;
    for (int y = 12; y < 108; y++)
        for (int x = 12; x < 148; x++, n++) err += hypot(fx[y * 160 + x] - (-3.5), fy[y * 160 + x] - 2.25);
    err /= n;
    CHECK(ok && err < 0.25, "roto: fluxo óptico de um deslocamento conhecido (erro médio %.3f px)", err);
    free(a.p), free(b.p), free(fx), free(fy);
}

// The automatic roto's clip: a textured orange blob that moves and changes shape over a textured blue background, and
// its true matte (anti-aliased by 4x4 supersampling).
#define RA_W 256
#define RA_H 160
static float roto_blob_inside(int f, float x, float y) {
    float t = (float)(f - 1);
    float cx = 80 + 5.0f * t, cy = 80 + 1.5f * t * sinf(t * 0.3f);
    float rx = 38 + 3 * sinf(t * 0.25f), ry = 28 + 2 * cosf(t * 0.2f);
    float dx = (x - cx) / rx, dy = (y - cy) / ry;
    float ang = atan2f(dy, dx);
    float r = 1.0f + 0.12f * sinf(3 * ang + t * 0.2f); // a wobbly outline
    return dx * dx + dy * dy - r * r;
}

static bool roto_blob_frame(void* user, int frame, RotoRGB* out) {
    (void)user;
    out->w = RA_W, out->h = RA_H;
    out->p = malloc(sizeof(float) * 3 * RA_W * RA_H);
    if (!out->p) return false;
    for (int y = 0; y < RA_H; y++)
        for (int x = 0; x < RA_W; x++) {
            float* c = out->p + ((size_t)y * RA_W + x) * 3;
            float a = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) a += roto_blob_inside(frame, x + (sx + 0.5f) / 4, y + (sy + 0.5f) / 4) < 0;
            a /= 16;
            float tf = roto_texture((float)x - 5.0f * (frame - 1), (float)y, 11), tb = roto_texture((float)x, (float)y, 21);
            float fg[3] = { 0.75f + 0.25f * tf, 0.35f + 0.3f * tf, 0.1f + 0.1f * tf };
            float bg[3] = { 0.15f + 0.35f * tb, 0.25f + 0.3f * tb, 0.45f + 0.35f * tb };
            for (int k = 0; k < 3; k++) c[k] = fg[k] * a + bg[k] * (1 - a);
        }
    return true;
}

static void roto_blob_truth(int f, uint8_t* a) {
    for (int y = 0; y < RA_H; y++)
        for (int x = 0; x < RA_W; x++) {
            float s = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) s += roto_blob_inside(f, x + (sx + 0.5f) / 4, y + (sy + 0.5f) / 4) < 0;
            a[y * RA_W + x] = (uint8_t)lrintf(s / 16 * 255);
        }
}

static void test_roto_auto(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    int li = mask_add_layer(m, "Automática", MASK_LAYER_MATTE);
    MaskSeed sd = { 1, { 30.0f / RA_W, 40.0f / RA_H, 132.0f / RA_W, 122.0f / RA_H }, 0, NULL };
    mask_seed_set(&m->layers[li], &sd);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_OWN; // this test is the own path's (test_roto_sam: SAM 2)
    char err[256] = "";
    const int frames = 16;
    double t0 = tl_time_seconds();
    int n = roto_auto_run(m, li, 1, frames, false, roto_blob_frame, NULL, &p, err, sizeof err);
    double dt = tl_time_seconds() - t0;
    CHECK(n == frames, "roto: automática em %d quadros (%d, %s)", frames, n, err);
    uint8_t* truth = malloc(RA_W * RA_H);
    double worst = 1, sum = 0, edge = 0;
    int cnt = 0;
    for (int f = 1; f <= frames; f++) {
        int w, h;
        uint8_t* a = mask_matte_get(&m->layers[li], f, &w, &h);
        if (!a) continue;
        roto_blob_truth(f, truth);
        double iou = roto_iou(a, truth, w, h);
        double e = 0;
        int ne = 0;
        for (int i = 0; i < w * h; i++)
            if (truth[i] > 0 && truth[i] < 255) e += fabs(a[i] - truth[i]) / 255.0, ne++; // the soft edge
        edge += ne ? e / ne : 0;
        if (iou < worst) worst = iou;
        sum += iou;
        cnt++;
        free(a);
    }
    double mean = cnt ? sum / cnt : 0;
    CHECK(cnt == frames && worst > 0.95 && mean > 0.97, "roto: IoU contra a máscara verdadeira (média %.4f, pior %.4f)", mean, worst);
    printf("    automática 256x160: %.1f ms/quadro, IoU média %.4f, pior %.4f, erro da borda suave %.3f\n",
           dt * 1000 / (n > 0 ? n : 1), mean, worst, cnt ? edge / cnt : 0);
    // from clicks only (one on the object, one on the background)
    int l2 = mask_add_layer(m, "Cliques", MASK_LAYER_MATTE);
    float pts[2][3] = { { 80.0f / RA_W, 80.0f / RA_H, 1 }, { 200.0f / RA_W, 30.0f / RA_H, 0 } };
    MaskSeed sc = { 1, { 1, 0, 0, 0 }, 2, pts };
    mask_seed_set(&m->layers[l2], &sc);
    n = roto_auto_run(m, l2, 1, 1, false, roto_blob_frame, NULL, &p, err, sizeof err);
    int w, h;
    uint8_t* a = mask_matte_get(&m->layers[l2], 1, &w, &h);
    roto_blob_truth(1, truth);
    double ic = a ? roto_iou(a, truth, w, h) : 0;
    CHECK(n == 1 && ic > 0.93, "roto: automática só com cliques (IoU %.4f)", ic);
    free(a);
    // the mattes to an animated shape: its raster against each matte
    int target = roto_auto_to_spline(m, li, 1, frames, -1, 48, err, sizeof err);
    CHECK(target >= 0 && m->layers[target].spline_count == 1 && m->layers[target].splines[0].point_count == 48 &&
              m->layers[target].splines[0].points[0].key_count == frames,
          "roto: máscaras viram uma forma animada (%s)", err);
    if (target >= 0) {
        float* v = malloc(sizeof(float) * RA_W * RA_H);
        uint8_t* va = malloc(RA_W * RA_H);
        double wi = 1;
        for (int f = 1; f <= frames; f += 3) {
            MaskRasterOptions o;
            mask_raster_options_default(&o, RA_W, RA_H, (float)f);
            o.only_layer = target;
            mask_rasterize(m, &o, v);
            for (int i = 0; i < RA_W * RA_H; i++) va[i] = (uint8_t)lrintf(v[i] * 255);
            roto_blob_truth(f, truth);
            double iou = roto_iou(va, truth, RA_W, RA_H);
            if (iou < wi) wi = iou;
        }
        CHECK(wi > 0.95, "roto: a forma animada cobre o objeto (pior IoU %.4f)", wi);
        free(v), free(va);
    }
    free(truth);
    mask_set_free(&set);
}

// SAM 2 (when its files are installed): the same synthetic video, against the truth and against the own path.
static double roto_matte_iou(const MaskLayer* l, int frames, double* worst) {
    uint8_t* truth = malloc(RA_W * RA_H);
    double sum = 0;
    int cnt = 0;
    *worst = 1;
    for (int f = 1; f <= frames; f++) {
        int w, h;
        uint8_t* a = mask_matte_get(l, f, &w, &h);
        if (!a) continue;
        roto_blob_truth(f, truth);
        double iou = roto_iou(a, truth, w, h);
        if (iou < *worst) *worst = iou;
        sum += iou, cnt++;
        free(a);
    }
    free(truth);
    return cnt == frames ? sum / cnt : 0;
}

static void test_roto_sam(void) {
    char why[512] = "";
    if (!roto_sam_available(why, sizeof why)) {
        printf("    SAM 2 pulado: %s\n", why);
        return;
    }
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    m->frame_start = 1, m->frame_end = 16;
    const int frames = 16;
    double res[2][2] = { { 0 } }, ms[2] = { 0 };
    for (int e = 0; e < 2; e++) {
        int li = mask_add_layer(m, e ? "Própria" : "SAM", MASK_LAYER_MATTE);
        MaskSeed sd = { 1, { 30.0f / RA_W, 40.0f / RA_H, 132.0f / RA_W, 122.0f / RA_H }, 0, NULL };
        mask_seed_set(&m->layers[li], &sd);
        RotoAutoParams p;
        roto_auto_params_default(&p);
        p.engine = e ? ROTO_ENGINE_OWN : ROTO_ENGINE_SAM;
        char err[512] = "";
        double t0 = tl_time_seconds();
        int n = roto_auto_run(m, li, 1, frames, false, roto_blob_frame, NULL, &p, err, sizeof err);
        ms[e] = (tl_time_seconds() - t0) * 1000.0 / (n > 0 ? n : 1);
        if (e == 0) {
            const RotoAutoReport* r = roto_auto_last_report();
            CHECK(n == frames && r->sam, "roto: SAM 2 em %d quadros (%d, %s)", frames, n, err);
            printf("    SAM 2 (%s): codificador %.0f ms, atenção %.0f ms, decodificador %.0f ms, memória %.0f ms, preparo %.0f ms no total\n",
                   r->device, r->times[0] * 1000, r->times[1] * 1000, r->times[2] * 1000, r->times[3] * 1000, r->times[4] * 1000);
        }
        res[e][0] = roto_matte_iou(&m->layers[li], frames, &res[e][1]);
    }
    CHECK(res[0][0] > 0.95 && res[0][1] > 0.9, "roto: SAM 2 contra a máscara verdadeira (média %.4f, pior %.4f)", res[0][0], res[0][1]);
    printf("    SAM 2: IoU média %.4f, pior %.4f, %.0f ms/quadro; próprio: %.4f, %.4f, %.0f ms/quadro\n", res[0][0], res[0][1], ms[0],
           res[1][0], res[1][1], ms[1]);
    // only clicks
    int l2 = mask_add_layer(m, "Cliques", MASK_LAYER_MATTE);
    float pts[2][3] = { { 80.0f / RA_W, 80.0f / RA_H, 1 }, { 200.0f / RA_W, 30.0f / RA_H, 0 } };
    MaskSeed sc = { 1, { 1, 0, 0, 0 }, 2, pts };
    mask_seed_set(&m->layers[l2], &sc);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_SAM;
    char err[512] = "";
    int n = roto_auto_run(m, l2, 1, 1, false, roto_blob_frame, NULL, &p, err, sizeof err);
    int w, h;
    uint8_t* a = mask_matte_get(&m->layers[l2], 1, &w, &h);
    uint8_t* truth = malloc(RA_W * RA_H);
    roto_blob_truth(1, truth);
    double ic = a ? roto_iou(a, truth, w, h) : 0;
    CHECK(n == 1 && ic > 0.9, "roto: SAM 2 só com cliques (IoU %.4f, %s)", ic, err);
    free(a), free(truth);
    mask_set_free(&set);
}

static void test_roto_keymap(void) {
    Keymap km;
    keymap_default(&km);
    bool free_of_conflicts = true;
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        if (keymap_action_context((KmAction)a) != KMC_ROTO) continue;
        for (int slot = 0; slot < KM_SLOTS; slot++) {
            int c = keymap_conflict(&km, (KmAction)a, slot, NULL);
            if (c >= 0) {
                free_of_conflicts = false;
                printf("    conflito: %s com %s\n", keymap_action_id((KmAction)a), keymap_action_id((KmAction)c));
            }
        }
    }
    CHECK(free_of_conflicts, "roto: atalhos do editor sem conflito");
}

static void test_roto_sam_ref(void); // at the end (it uses the roto-sam-ref clip)

static void test_roto_all(void) {
    test_roto_keymap();
    test_roto_raster();
    test_roto_raster_offframe();
    test_roto_keys();
    test_roto_files();
    test_roto_export();
    test_roto_compositor();
    test_roto_track();
    test_roto_track_occlusion();
    test_roto_flow();
    test_roto_auto();
    test_roto_sam();
    test_roto_sam_ref();
}

// Speed of the parts at a production size (tlender_tests bench-roto).
static bool bench_gray(void* user, int frame, RotoGray* out) {
    RotoGray* g = user;
    if (frame < 1 || frame > 12) return false;
    out->w = g[frame].w, out->h = g[frame].h;
    out->p = malloc(sizeof(float) * out->w * out->h);
    memcpy(out->p, g[frame].p, sizeof(float) * out->w * out->h);
    return true;
}
static bool bench_color(void* user, int frame, RotoRGB* out) {
    RotoRGB* c = user;
    if (frame < 1 || frame > 12) return false;
    out->w = c[frame].w, out->h = c[frame].h;
    out->p = malloc(sizeof(float) * 3 * out->w * out->h);
    memcpy(out->p, c[frame].p, sizeof(float) * 3 * out->w * out->h);
    return true;
}

static int bench_roto(void) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, 1920, 1080);
    for (int k = 0; k < 8; k++) roto_add_circle(m, 0, 300.0f + 180 * k, 540, 160, 12.0f + k * 3);
    float* buf = malloc(sizeof(float) * 1920 * 1080);
    MaskRasterOptions o;
    mask_raster_options_default(&o, 1920, 1080, 1);
    double t0 = tl_time_seconds();
    for (int i = 0; i < 20; i++) mask_rasterize(m, &o, buf);
    printf("rasterizar 1920x1080, 8 formas com pluma: %.2f ms\n", (tl_time_seconds() - t0) * 1000 / 20);
    o.motion_blur = true, o.samples = 16;
    t0 = tl_time_seconds();
    mask_rasterize(m, &o, buf);
    printf("com desfoque de movimento (16 amostras): %.2f ms\n", (tl_time_seconds() - t0) * 1000);
    free(buf);
    mask_set_free(&set);
    // planar tracking and the automatic roto at 1920x1080: the frames made before (only the work is timed)
    enum { BF = 12 };
    static RotoGray gray[BF + 1];
    static RotoRGB col[BF + 1];
    int W = 1920, H = 1080;
    float sx = (float)RT_W / W, sy = (float)RT_H / H, bx = (float)RA_W / W, by = (float)RA_H / H;
    for (int f = 1; f <= BF; f++) {
        gray[f].w = col[f].w = W, gray[f].h = col[f].h = H;
        gray[f].p = malloc(sizeof(float) * W * H);
        col[f].p = malloc(sizeof(float) * 3 * W * H);
        float Hm[9], Hi[9];
        roto_plane_h(f, Hm);
        mat3_inverse(Hm, Hi);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                float u, v;
                mat3_apply(Hi, x * sx, y * sy, &u, &v);
                bool on = u > 60 && u < 260 && v > 50 && v < 190;
                gray[f].p[(size_t)y * W + x] = on ? roto_texture(u / sx, v / sy, 1) : 0.6f * roto_texture((float)x, (float)y, 7) + 0.2f;
                float a = roto_blob_inside(f, x * bx, y * by) < 0 ? 1.0f : 0.0f;
                float tf = roto_texture((float)x - 5.0f * (f - 1) / bx, (float)y, 11), tb = roto_texture((float)x, (float)y, 21);
                float* c = col[f].p + ((size_t)y * W + x) * 3;
                c[0] = (0.75f + 0.25f * tf) * a + (0.15f + 0.35f * tb) * (1 - a);
                c[1] = (0.35f + 0.3f * tf) * a + (0.25f + 0.3f * tb) * (1 - a);
                c[2] = (0.1f + 0.1f * tf) * a + (0.45f + 0.35f * tb) * (1 - a);
            }
    }
    printf("quadros de teste 1920x1080 prontos\n");
    {
        MaskSet ts;
        Mask* tm = roto_new_mask(&ts, W, H);
        float quad[4][2] = { { 90.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 80.0f / RT_H }, { 230.0f / RT_W, 160.0f / RT_H },
                             { 90.0f / RT_W, 160.0f / RT_H } };
        roto_add_poly(tm, 0, (const float(*)[2])quad, 4, MASK_HANDLE_VECTOR, 0, true);
        char err[256];
        double t1 = tl_time_seconds();
        int n = roto_track_layer(tm, 0, 1, BF, bench_gray, gray, NULL, err, sizeof err);
        printf("rastreio planar 1920x1080 (região de 840x540): %.1f ms/quadro (%d quadros)\n", (tl_time_seconds() - t1) * 1000 / (n > 0 ? n : 1), n);
        mask_set_free(&ts);
    }
    for (int e = 0; e < 2; e++) { // the own path, then SAM 2 (when installed: the model loaded before the timing)
        char why[512];
        if (e == 1 && !(roto_sam_available(why, sizeof why) && roto_sam_get(why, sizeof why))) {
            printf("SAM 2: %s\n", why);
            break;
        }
        MaskSet as;
        Mask* am = roto_new_mask(&as, W, H);
        am->frame_start = 1, am->frame_end = BF;
        int li = mask_add_layer(am, "Auto", MASK_LAYER_MATTE);
        MaskSeed sd = { 1, { 30.0f / RA_W, 40.0f / RA_H, 132.0f / RA_W, 122.0f / RA_H }, 0, NULL };
        mask_seed_set(&am->layers[li], &sd);
        RotoAutoParams p;
        roto_auto_params_default(&p);
        p.engine = e ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN;
        char err[512];
        double t1 = tl_time_seconds();
        int n = roto_auto_run(am, li, 1, 1, false, bench_color, col, &p, err, sizeof err);
        double seg = tl_time_seconds() - t1;
        t1 = tl_time_seconds();
        n = roto_auto_run(am, li, 1, BF, true, bench_color, col, &p, err, sizeof err);
        double all = tl_time_seconds() - t1;
        const RotoAutoReport* r = roto_auto_last_report();
        printf("automática 1920x1080 (%s): segmentar o quadro-chave %.0f ms, a corrida de %d quadros %.0f ms/quadro\n",
               e ? "SAM 2" : "própria", seg * 1000, n, all * 1000 / (n > 0 ? n : 1));
        if (e)
            printf("  SAM 2 (%s) por quadro: codificador %.1f ms, atenção %.1f ms, decodificador %.1f ms, memória %.1f ms, preparo %.1f ms\n",
                   r->device, r->times[0] * 1000 / n, r->times[1] * 1000 / (n > 1 ? n - 1 : 1), r->times[2] * 1000 / n,
                   r->times[3] * 1000 / n, r->times[4] * 1000 / n);
        mask_set_free(&as);
    }
    for (int f = 1; f <= BF; f++) free(gray[f].p), free(col[f].p);
    return 0;
}

// A scene for the UI test (tlender_tests roto-scene <folder>): a 640x360 clip (Motion JPEG AVI, 48 frames) with an
// orange blob crossing a textured background and a textured card turning in perspective; a mask over it with a shape
// on the card (to track) and the compositor reading the clip through the Mask node.
static void roto_scene_frame(int f, uint8_t* px, int w, int h) {
    float H[9], Hi[9];
    float t = (float)(f - 1);
    float ang = 0.02f * t, c = cosf(ang) * (1 + 0.01f * t), sn = sinf(ang) * (1 + 0.01f * t);
    float A[9] = { c, -sn, 470 - c * 470 + sn * 200 - 2.0f * t, sn, c, 200 - sn * 470 - c * 200 + 0.8f * t, 0.0002f * t, 0, 1 };
    memcpy(H, A, sizeof A);
    mat3_inverse(H, Hi);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float yy = (float)(h - 1 - y); // the rows top first, the math y up
            float bx = (x - 60 - 6.0f * t) * 0.5f + 80, by = (yy - 60) * 0.5f + 80; // the blob in the test's units
            float a = 0;
            for (int s = 0; s < 4; s++) a += roto_blob_inside(1, bx + (s & 1) * 0.25f, by + (s >> 1) * 0.25f) < 0;
            a /= 4;
            float u, v;
            mat3_apply(Hi, (float)x, yy, &u, &v);
            bool card = u > 400 && u < 560 && v > 120 && v < 280;
            float tb = roto_texture((float)x, yy, 21), tc = roto_texture(u, v, 31), tf = roto_texture(bx - 5.0f * t, by, 11);
            float bg[3] = { 0.15f + 0.35f * tb, 0.25f + 0.3f * tb, 0.45f + 0.35f * tb };
            if (card) bg[0] = 0.2f + 0.7f * tc, bg[1] = 0.8f * tc, bg[2] = 0.3f + 0.4f * (1 - tc);
            float fg[3] = { 0.75f + 0.25f * tf, 0.35f + 0.3f * tf, 0.1f + 0.1f * tf };
            uint8_t* p = px + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 3; k++) p[k] = (uint8_t)lrintf(fminf(1, fg[k] * a + bg[k] * (1 - a)) * 255);
            p[3] = 255;
        }
}

static int make_roto_scene(const char* dir) {
    io_make_dir(dir);
    char movie[512], file[512], err[256] = "";
    snprintf(movie, sizeof movie, "%s/roto_clip.avi", dir);
    snprintf(file, sizeof file, "%s/roto_scene.tlend", dir);
    const int W = 640, Hh = 360, N = 48;
    OutputSettings o;
    output_settings_default(&o);
    o.video_container = VID_AVI, o.video_codec = VCODEC_MJPEG, o.video_quality = VQ_HIGH;
    VideoWriter* vw = video_open(movie, &o, W, Hh, 24.0, err, sizeof err);
    if (!vw) {
        printf("erro: %s\n", err);
        return 1;
    }
    uint8_t* px = malloc((size_t)W * Hh * 4);
    for (int f = 1; f <= N; f++) {
        roto_scene_frame(f, px, W, Hh);
        video_write_frame(vw, px, err, sizeof err);
    }
    free(px);
    video_close(vw, err, sizeof err);
    static Scene s;
    scene_init_default(&s);
    s.frame_start = 1, s.frame_end = N;
    s.render.res_x = W, s.render.res_y = Hh, s.render.res_percent = 100;
    int img = imagelib_open_media(&s, movie, 0);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Roto");
    Mask* m = &set->masks[mi];
    snprintf(m->clip, sizeof m->clip, "%s", img >= 0 ? s.images[img].path : movie);
    m->width = W, m->height = Hh, m->frame_start = 1, m->frame_end = N;
    snprintf(m->layers[0].name, sizeof m->layers[0].name, "Placa");
    float quad[4][2] = { { 420.0f / W, 140.0f / Hh }, { 540.0f / W, 140.0f / Hh }, { 540.0f / W, 260.0f / Hh }, { 420.0f / W, 260.0f / Hh } };
    roto_add_poly(m, 0, (const float(*)[2])quad, 4, MASK_HANDLE_VECTOR, 4, true);
    s.comp_tree = malloc(sizeof *s.comp_tree);
    comp_tree_default(s.comp_tree);
    s.use_compositing = true;
    NodeTree* t = s.comp_tree;
    int in = nodetree_add_node(t, CMP_NODE_IMAGE, -500, 0);
    snprintf(t->nodes[in].image, sizeof t->nodes[in].image, "%s", movie);
    int mk = nodetree_add_node(t, CMP_NODE_MASK, -500, 260);
    snprintf(t->nodes[mk].image, sizeof t->nodes[mk].image, "Roto");
    int sa = nodetree_add_node(t, CMP_NODE_SET_ALPHA, -150, 100);
    nodetree_link(t, in, 0, sa, 0);
    nodetree_link(t, mk, 0, sa, 1);
    int vi = comp_active_viewer(t);
    if (vi >= 0) nodetree_link(t, sa, 0, vi, 0);
    imagelib_sync(&s);
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, file, err, sizeof err);
    printf("%s %s %s\n", ok ? "gravado" : "erro", file, err);
    scene_clear(&s);
    video_in_shutdown();
    return ok ? 0 : 1;
}

// The clip for the comparison with the official SAM 2 (tlender_tests roto-sam-ref <folder>): the UI test's scene,
// every other frame (24 frames, 640x360), as JPEG files 00000.jpg... (what the official video predictor reads) and the
// boxes of the two objects at the first frame (the card that goes behind the orange blob and comes back, the blob),
// pixels with y from the top. tools/sam2_ref.py runs the official predictor on them.
#define SAMREF_W 640
#define SAMREF_H 360
#define SAMREF_N 24
static const float k_samref_box[2][4] = { { 396, 76, 564, 244 }, { 0, 214, 168, 360 } };
static const char* const k_samref_name[2] = { "card", "blob" };

static int make_sam_ref(const char* dir) {
    io_make_dir(dir);
    uint8_t* px = malloc(SAMREF_W * SAMREF_H * 4);
    uint8_t* rgb = malloc(SAMREF_W * SAMREF_H * 3);
    for (int i = 0; i < SAMREF_N && px && rgb; i++) {
        roto_scene_frame(1 + 2 * i, px, SAMREF_W, SAMREF_H);
        for (int p = 0; p < SAMREF_W * SAMREF_H; p++) rgb[p * 3] = px[p * 4], rgb[p * 3 + 1] = px[p * 4 + 1], rgb[p * 3 + 2] = px[p * 4 + 2];
        size_t len = 0;
        uint8_t* j = jpeg_encode(rgb, SAMREF_W, SAMREF_H, 3, 90, &len);
        char path[600];
        snprintf(path, sizeof path, "%s/%05d.jpg", dir, i);
        FILE* f = fopen(path, "wb");
        if (f && j) fwrite(j, 1, len, f);
        if (f) fclose(f);
        free(j);
    }
    char path[600];
    snprintf(path, sizeof path, "%s/prompts.txt", dir);
    FILE* f = fopen(path, "w");
    for (int k = 0; f && k < 2; k++)
        fprintf(f, "%s %g %g %g %g\n", k_samref_name[k], k_samref_box[k][0], k_samref_box[k][1], k_samref_box[k][2], k_samref_box[k][3]);
    if (f) fclose(f);
    free(px), free(rgb);
    printf("gravado %s (%d quadros)\n", dir, SAMREF_N);
    return 0;
}
// Against the official SAM 2 (tests/data/sam2: the frames of `roto-sam-ref` and the official video predictor's masks
// from tools/sam2_ref.py): each object tracked from the same box, frame by frame. The card goes behind the blob and
// comes back: the frames the official finds it absent must be empty here too.
typedef struct SamRefClip {
    RotoRGB fr[SAMREF_N];
    int n;
} SamRefClip;

static bool samref_frame(void* user, int frame, RotoRGB* out) {
    SamRefClip* c = user;
    if (frame < 1 || frame > c->n || !c->fr[frame - 1].p) return false;
    const RotoRGB* s = &c->fr[frame - 1];
    out->w = s->w, out->h = s->h;
    out->p = malloc(sizeof(float) * 3 * (size_t)s->w * s->h);
    if (!out->p) return false;
    memcpy(out->p, s->p, sizeof(float) * 3 * (size_t)s->w * s->h);
    return true;
}

static void test_roto_sam_ref(void) {
    char why[512] = "";
    if (!roto_sam_available(why, sizeof why)) return; // the message is test_roto_sam's
    SamRefClip clip = { 0 };
    clip.n = SAMREF_N;
    bool ok = true;
    for (int i = 0; i < SAMREF_N && ok; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/tests/data/sam2/%05d.jpg", TLENDER_SOURCE_DIR, i);
        FILE* f = fopen(path, "rb");
        ok = f != NULL;
        if (!f) break;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t* data = malloc((size_t)len);
        ok = data && fread(data, 1, (size_t)len, f) == (size_t)len;
        fclose(f);
        int w = 0, h = 0;
        char err[128];
        uint8_t* rgba = ok ? jpeg_decode_rgba(data, (size_t)len, &w, &h, err, sizeof err) : NULL;
        ok = rgba && roto_rgb_from_rgba(&clip.fr[i], rgba, w, h);
        free(data), free(rgba);
    }
    CHECK(ok, "roto: quadros do vídeo de referência do SAM 2 (tests/data/sam2)");
    for (int k = 0; ok && k < 2; k++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/tests/data/sam2/ref_%s.bin", TLENDER_SOURCE_DIR, k_samref_name[k]);
        FILE* f = fopen(path, "rb");
        char tag[8];
        int32_t hd[3] = { 0 };
        bool rok = f && fread(tag, 1, 8, f) == 8 && memcmp(tag, "TLSAMRF2", 8) == 0 && fread(hd, 4, 3, f) == 3 &&
                   hd[0] == SAMREF_N && hd[1] == SAMREF_W && hd[2] == SAMREF_H;
        uint8_t* ref = rok ? malloc((size_t)SAMREF_N * SAMREF_W * SAMREF_H) : NULL;
        rok = rok && ref;
        for (int fr = 0; rok && fr < SAMREF_N; fr++) { // runs alternating 0 and 1, from 0
            int32_t nr = 0;
            rok = fread(&nr, 4, 1, f) == 1 && nr > 0;
            size_t at = 0, end = (size_t)SAMREF_W * SAMREF_H;
            for (int r = 0; rok && r < nr; r++) {
                uint32_t len = 0;
                rok = fread(&len, 4, 1, f) == 1 && at + len <= end;
                if (rok) memset(ref + (size_t)fr * end + at, r & 1, len), at += len;
            }
            rok = rok && at == end;
        }
        if (f) fclose(f);
        CHECK(rok, "roto: máscaras do SAM 2 oficial (%s)", k_samref_name[k]);
        if (!rok) {
            free(ref);
            continue;
        }
        MaskSet set;
        Mask* m = roto_new_mask(&set, SAMREF_W, SAMREF_H);
        m->frame_start = 1, m->frame_end = SAMREF_N;
        int li = mask_add_layer(m, "SAM", MASK_LAYER_MATTE);
        const float* b = k_samref_box[k]; // pixels from the top -> normalized, y up
        MaskSeed sd = { 1, { b[0] / SAMREF_W, 1 - b[3] / SAMREF_H, b[2] / SAMREF_W, 1 - b[1] / SAMREF_H }, 0, NULL };
        mask_seed_set(&m->layers[li], &sd);
        RotoAutoParams p;
        roto_auto_params_default(&p);
        p.engine = ROTO_ENGINE_SAM;
        p.matting_radius = 0; // the binary masks, like the official's
        p.matting = ROTO_MATTING_EDGE; // (no key matting after SAM: its masks are what is compared)
        char err[512] = "";
        int n = roto_auto_run(m, li, 1, SAMREF_N, false, samref_frame, &clip, &p, err, sizeof err);
        CHECK(n == SAMREF_N, "roto: SAM 2 no vídeo de referência (%s: %d quadros, %s)", k_samref_name[k], n, err);
        double worst = 1, sum = 0;
        int cnt = 0, absent = 0, absent_ok = 0;
        uint8_t* mine = malloc(SAMREF_W * SAMREF_H);
        uint8_t* theirs = malloc(SAMREF_W * SAMREF_H);
        for (int fr = 0; fr < SAMREF_N && mine && theirs; fr++) {
            int w, h;
            uint8_t* a = mask_matte_get(&m->layers[li], fr + 1, &w, &h);
            if (!a) continue;
            long rn = 0, an = 0;
            for (int y = 0; y < SAMREF_H; y++) // the reference's rows from the top, the matte's from the bottom
                for (int x = 0; x < SAMREF_W; x++) {
                    theirs[(SAMREF_H - 1 - y) * SAMREF_W + x] = ref[((size_t)fr * SAMREF_H + y) * SAMREF_W + x] ? 255 : 0;
                    rn += ref[((size_t)fr * SAMREF_H + y) * SAMREF_W + x] != 0;
                }
            for (int i = 0; i < SAMREF_W * SAMREF_H; i++) an += a[i] >= 128;
            if (rn < 50) { // absent for the official: empty here too
                absent++;
                absent_ok += an < 50;
            } else {
                double iou = roto_iou(a, theirs, w, h);
                if (getenv("TLENDER_SAM_VERBOSE")) printf("      %s quadro %d: IoU %.4f (%ld x %ld pixels)\n", k_samref_name[k], fr, iou, an, rn);
                if (iou < worst) worst = iou;
                sum += iou, cnt++;
            }
            free(a);
        }
        double mean = cnt ? sum / cnt : 0;
        CHECK(cnt + absent == SAMREF_N && absent_ok == absent && mean > 0.97 && worst > 0.9,
              "roto: SAM 2 igual ao oficial (%s: IoU média %.4f, pior %.4f; ausente em %d quadros, vazio aqui em %d)",
              k_samref_name[k], mean, worst, absent, absent_ok);
        printf("    SAM 2 x oficial (%s): IoU média %.4f, pior %.4f, %d quadros com o objeto, %d sem\n", k_samref_name[k], mean, worst, cnt, absent);
        free(mine), free(theirs), free(ref);
        mask_set_free(&set);
    }
    for (int i = 0; i < SAMREF_N; i++) roto_rgb_free(&clip.fr[i]);
}
