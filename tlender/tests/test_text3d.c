// Plan item I28 (`tlender_tests text3d`): 3D text (text3d.h), Loft (loft.h) and the Spline Wrap modifier. A text in
// the system's font with extrusion and bevel becomes a closed solid; a loft through 3 curves passes through them; the
// object bent along a curve follows it; the text, the loft and the modifier go through the .tlend and back. Included
// by test_core.c after test_episode.c.
#include "app_text3d.h"
#include "loft.h"
#include "text3d.h"

// Boundary edges (used by one face only) of a mesh, after joining the vertices at the same place (a curve's caps and
// sides are separate surfaces, as in Blender: what Merge by Distance joins): 0 for a closed solid
typedef struct T3Key {
    int64_t x, y, z;
    uint32_t v;
} T3Key;
static int t3_key_cmp(const void* a, const void* b) {
    const T3Key* p = a;
    const T3Key* q = b;
    if (p->x != q->x) return p->x < q->x ? -1 : 1;
    if (p->y != q->y) return p->y < q->y ? -1 : 1;
    if (p->z != q->z) return p->z < q->z ? -1 : 1;
    return 0;
}
static int t3_u64_cmp(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}
static uint32_t t3_open_edges(const Mesh* m) {
    uint32_t nv = m->vert_count;
    T3Key* k = malloc(sizeof *k * (nv ? nv : 1));
    uint32_t* canon = malloc(sizeof *canon * (nv ? nv : 1));
    uint64_t* e = malloc(sizeof *e * (m->loop_count ? m->loop_count : 1));
    if (!k || !canon || !e) {
        free(k), free(canon), free(e);
        return UINT32_MAX;
    }
    for (uint32_t v = 0; v < nv; v++)
        k[v].x = llroundf(m->co[v].x * 1e5f), k[v].y = llroundf(m->co[v].y * 1e5f), k[v].z = llroundf(m->co[v].z * 1e5f), k[v].v = v;
    qsort(k, nv, sizeof *k, t3_key_cmp);
    for (uint32_t i = 0; i < nv; i++) canon[k[i].v] = i > 0 && t3_key_cmp(&k[i], &k[i - 1]) == 0 ? canon[k[i - 1].v] : k[i].v;
    uint32_t ne = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], c = m->face_size[f];
        for (uint32_t j = 0; j < c; j++) {
            uint64_t a = canon[m->loops[s + j]], b = canon[m->loops[s + (j + 1) % c]];
            if (a == b) continue;
            e[ne++] = a < b ? (a << 32) | b : (b << 32) | a;
        }
    }
    qsort(e, ne, sizeof *e, t3_u64_cmp);
    uint32_t open = 0;
    for (uint32_t i = 0; i < ne;) {
        uint32_t j = i;
        while (j < ne && e[j] == e[i]) j++;
        open += j - i == 1;
        i = j;
    }
    free(k), free(canon), free(e);
    return open;
}

static void test_text3d_text(void) {
    printf("I28: texto 3D com a fonte do sistema, extrusão e bevel\n");
    const char* font = text3d_default_font();
    CHECK(font[0] != 0, "a fonte do sistema foi achada (%s)", font);
    if (!font[0]) return;
    static Scene s;
    scene_init_empty(&s);
    int ci = scene_alloc_curve(&s);
    TextData td;
    text3d_defaults(&td);
    snprintf(td.text, sizeof td.text, "Tlender 3D");
    char err[160] = "";
    bool ok = text3d_set(&s.curves[ci], &td, err, sizeof err);
    Curve* cu = &s.curves[ci];
    float w = 0, h = 0;
    text3d_bounds(cu, &w, &h);
    // T l e n d e r 3 D: the outlines (e, d, 3, D have holes)
    CHECK(ok && cu->text && cu->spline_count >= 12 && !cu->is_3d && cu->fill == (CURVE_FILL_BACK | CURVE_FILL_FRONT) && w > 3.0f && w < 7.0f && h > 0.5f && h < 1.2f,
          "\"Tlender 3D\": %d contornos, %.2f x %.2f m com fonte de 1 m%s%s", cu->spline_count, w, h, err[0] ? ": " : "", err);
    // the outlines are closed Bezier splines
    int open = 0;
    for (int i = 0; i < cu->spline_count; i++) open += !cu->splines[i].cyclic || cu->splines[i].type != CURVE_BEZIER;
    CHECK(open == 0, "todos os contornos são splines Bezier fechadas (%d abertas)", open);
    // depth and bevel: a closed solid
    cu->extrude = 0.05f;
    cu->bevel_depth = 0.01f;
    cu->bevel_res = 2;
    curve_changed(cu);
    Mesh m;
    memset(&m, 0, sizeof m);
    bool built = curve_to_mesh(cu, NULL, false, &m);
    float zmin = 1e30f, zmax = -1e30f;
    for (uint32_t v = 0; built && v < m.vert_count; v++) zmin = fminf(zmin, m.co[v].z), zmax = fmaxf(zmax, m.co[v].z);
    uint32_t holes = built ? t3_open_edges(&m) : UINT32_MAX;
    printf("  medida: \"Tlender 3D\" com extrusão 0,05 e bevel 0,01: %u vértices, %u faces, espessura %.3f m, %u arestas abertas\n", m.vert_count, m.face_count, zmax - zmin, holes);
    CHECK(built && m.face_count > 200 && fabsf((zmax - zmin) - 0.12f) < 0.01f, "extrusão e bevel dão espessura de %.3f m (0,1 + 2 x 0,01)", zmax - zmin);
    CHECK(holes == 0, "a malha do texto é um sólido fechado (%u arestas abertas)", holes);
    mesh_free(&m);
    // alignment, a second line, sizes
    td.align = TEXT_ALIGN_CENTER;
    snprintf(td.text, sizeof td.text, "Ab\nCd");
    td.size = 2.0f;
    text3d_set(cu, &td, err, sizeof err);
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (int i = 0; i < cu->spline_count; i++)
        for (int k = 0; k < cu->splines[i].count; k++) {
            vec3 c = cu->splines[i].pts[k].co;
            x0 = fminf(x0, c.x), x1 = fmaxf(x1, c.x), y0 = fminf(y0, c.y), y1 = fmaxf(y1, c.y);
        }
    CHECK(fabsf(x0 + x1) < 0.4f && y0 < -1.5f && y1 > 1.0f, "centralizado e em duas linhas, fonte de 2 m (x de %.2f a %.2f, y de %.2f a %.2f)", x0, x1, y0, y1);
    TextData bad = td;
    snprintf(bad.font, sizeof bad.font, "Z:/nao/existe.ttf");
    int before = cu->spline_count;
    CHECK(!text3d_set(cu, &bad, err, sizeof err) && cu->spline_count == before && strcmp(cu->text->font, "") == 0, "fonte que não existe: recusada e o texto fica como estava");
    // file
    int obj = (int)(scene_new_curve_object(&s, ci, "Text", v3(0, 0, 0)) - s.objects);
    (void)obj;
    View3D v;
    view3d_init(&v);
    static Scene back;
    const char* path = "test_text3d.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    const Curve* bc = NULL;
    for (int i = 0; loaded && i < back.curve_cap; i++)
        if (back.curves[i].used && back.curves[i].text) bc = &back.curves[i];
    CHECK(loaded && bc && strcmp(bc->text->text, "Ab\nCd") == 0 && bc->text->align == TEXT_ALIGN_CENTER && fabsf(bc->text->size - 2.0f) < 1e-6f && bc->spline_count == cu->spline_count,
          "salvar e abrir: o texto (com a quebra de linha), o alinhamento, o tamanho e os contornos voltam%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    remove(path);
    scene_clear(&s);
}

static int t3_circle_curve(Scene* s, float radius, float z, float squash) {
    int o = scene_add_curve(s, CURVE_PRIM_CIRCLE, v3(0, 0, z));
    if (o < 0) return -1;
    Curve* cu = object_curve(s, &s->objects[o]);
    for (int i = 0; i < cu->splines[0].count; i++) {
        CurvePoint* p = &cu->splines[0].pts[i];
        p->co.x *= radius, p->co.y *= radius * squash;
        p->h1.x *= radius, p->h1.y *= radius * squash;
        p->h2.x *= radius, p->h2.y *= radius * squash;
    }
    curve_changed(cu);
    return o;
}

static void test_text3d_loft(void) {
    printf("I28: loft por 3 curvas\n");
    static Scene s;
    scene_init_empty(&s);
    int c[3];
    c[0] = t3_circle_curve(&s, 1.0f, 0.0f, 1.0f);
    c[1] = t3_circle_curve(&s, 0.4f, 1.0f, 1.0f);
    c[2] = t3_circle_curve(&s, 1.2f, 2.0f, 0.5f);
    LoftSettings ls;
    loft_defaults(&ls);
    int o = c[0] >= 0 && c[1] >= 0 && c[2] >= 0 ? scene_loft_curves(&s, c, 3, &ls) : -1;
    const Mesh* m = o >= 0 ? &s.meshes[s.objects[o].mesh] : NULL;
    CHECK(m && m->vert_count == 32u * (2u * 5u + 1u) && m->face_count == 32u * 10u + 2u, "loft por 3 círculos: %u vértices, %u faces (32 por linha, 4 linhas entre seções, 2 tampas)",
          m ? m->vert_count : 0, m ? m->face_count : 0);
    // the surface passes through each section: the rows of the sections are at their heights and radii
    // (measured against each section's own evaluated curve, moved into the first section's space)
    float err0 = 0.0f;
    for (int i = 0; m && i < 3; i++) {
        const Curve* sc = object_curve_c(&s, &s.objects[c[i]]);
        const CurveSpline* sp = &sc->splines[0];
        int np = spline_eval_points(sp, sp->resolu, NULL, 0, NULL);
        vec3* pts = malloc(sizeof *pts * (size_t)(np > 0 ? np : 1));
        bool cyc = false;
        spline_eval_points(sp, sp->resolu, pts, np, &cyc);
        vec3 off = v3_sub(s.objects[c[i]].loc, s.objects[c[0]].loc);
        int row = i * 5;
        for (int k = 0; k < 32; k++) {
            vec3 p = v3_sub(m->co[row * 32 + k], off);
            float best = 1e30f;
            for (int j = 0; j < np; j++) {
                vec3 a = pts[j], b = pts[(j + 1) % np], d = v3_sub(b, a);
                float dd = v3_dot(d, d), t = dd > 0.0f ? v3_dot(v3_sub(p, a), d) / dd : 0.0f;
                t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                best = fminf(best, v3_len(v3_sub(p, v3_add(a, v3_scale(d, t)))));
            }
            err0 = fmaxf(err0, best);
        }
        free(pts);
    }
    printf("  medida: loft de 3 seções: maior distância entre a linha de cada seção e a curva dela %.4f m\n", err0);
    CHECK(m && err0 < 0.02f, "a superfície passa pelas 3 curvas (maior desvio %.4f m)", err0);
    uint32_t holes = m ? t3_open_edges(m) : UINT32_MAX;
    CHECK(holes == 0, "com as tampas o loft é fechado (%u arestas abertas)", holes);
    // between sections it is smooth: the middle row of the first span is between the two radii, not on a straight line kink
    float mid = m ? v3_len(v3(m->co[(2) * 32].x, m->co[(2) * 32].y, 0)) : 0.0f;
    CHECK(m && mid > 0.4f && mid < 1.0f, "entre as seções a superfície passa suave (raio %.3f a meia altura)", mid);
    ls.smooth = false, ls.caps = false, ls.v_subdiv = 0;
    int o2 = scene_loft_curves(&s, c, 3, &ls);
    const Mesh* m2 = o2 >= 0 ? &s.meshes[s.objects[o2].mesh] : NULL;
    CHECK(m2 && m2->vert_count == 96 && m2->face_count == 64 && t3_open_edges(m2) == 64, "sem suavizar, sem linhas a mais e sem tampas: %u vértices, %u faces", m2 ? m2->vert_count : 0,
          m2 ? m2->face_count : 0);
    CHECK(scene_loft_curves(&s, c, 1, &ls) < 0, "uma seção só: recusado");
    scene_clear(&s);
}

static void test_text3d_wrap(void) {
    printf("I28: Spline Wrap\n");
    static Scene s, back;
    scene_init_empty(&s);
    // a long bar along X (subdivided), and a quarter circle of radius 2 in the XY plane
    int bar = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* bm = &s.meshes[s.objects[bar].mesh];
    for (uint32_t v = 0; v < bm->vert_count; v++) bm->co[v] = v3(bm->co[v].x * 1.5707963f + 1.5707963f, bm->co[v].y * 0.1f, bm->co[v].z * 0.1f);
    mesh_rebuild(bm);
    int cv = scene_add_curve(&s, CURVE_PRIM_BEZIER, v3(0, 0, 0));
    Curve* cu = object_curve(&s, &s.objects[cv]);
    while (cu->spline_count) curve_remove_spline(cu, 0);
    CurveSpline* sp = curve_add_spline(cu, CURVE_POLY);
    for (int i = 0; i <= 64; i++) {
        CurvePoint* p = spline_add_point(sp);
        curve_point_default(p);
        float a = 1.5707963f * (float)i / 64.0f;
        p->co = v3(2.0f * cosf(a), 2.0f * sinf(a), 0.0f);
    }
    curve_changed(cu);
    int mi = mods_add(&s, bar, MOD_SPLINE_WRAP);
    s.mods.items[mi].splinewrap.object = cv;
    s.mods.items[mi].splinewrap.keep_length = true;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[bar]);
    float worst = 0.0f;
    for (uint32_t v = 0; d && v < d->vert_count; v++) {
        float r = sqrtf(d->co[v].x * d->co[v].x + d->co[v].y * d->co[v].y);
        worst = fmaxf(worst, fabsf(r - 2.0f) - 0.1f * 1.4143f);
    }
    printf("  medida: barra de pi metros dobrada num quarto de círculo de raio 2: maior desvio do raio além da espessura %.4f m\n", worst);
    CHECK(d && d->vert_count == bm->vert_count && worst < 0.02f, "a barra dobrada segue o quarto de círculo (desvio %.4f m)", worst);
    // the ends land at the curve's ends: the bar's -X end near (2, 0), its +X end near (0, 2)
    float best_a = 1e9f, best_b = 1e9f;
    for (uint32_t v = 0; d && v < d->vert_count; v++) {
        best_a = fminf(best_a, v3_len(v3_sub(d->co[v], v3(2, 0, 0))));
        best_b = fminf(best_b, v3_len(v3_sub(d->co[v], v3(0, 2, 0))));
    }
    CHECK(best_a < 0.2f && best_b < 0.2f, "as pontas da barra caem nas pontas da curva (%.3f, %.3f)", best_a, best_b);
    View3D v;
    view3d_init(&v);
    char err[160] = "";
    const char* path = "test_splinewrap.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    int found = -1;
    for (int i = 0; loaded && i < back.mods.count; i++)
        if (back.mods.items[i].type == MOD_SPLINE_WRAP) found = i;
    CHECK(found >= 0 && back.mods.items[found].splinewrap.keep_length && back.mods.items[found].splinewrap.object >= 0 &&
              back.objects[back.mods.items[found].splinewrap.object].type == OBJ_CURVE,
          "salvar e abrir: o Spline Wrap volta com a curva e os ajustes%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    remove(path);
    scene_clear(&s);
}

static void test_text3d_all(void) {
    test_text3d_text();
    test_text3d_loft();
    test_text3d_wrap();
}
