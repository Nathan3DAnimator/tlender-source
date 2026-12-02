// Object Mode and Edit Mode of huge meshes (1-5 M triangles): bench-edit measures what each interaction costs on
// the CPU (and the GPU render job), edit-scene writes a scene for the app. Included by test_core.c.

#include "edit.h"
#include "mesh_undo.h"
#include "io_obj_internal.h"

// --- meshes ---

static uint32_t ep_rand(uint32_t* s) {
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

// A wavy grid of n x n quads with UVs (2 n^2 triangles), flat shaded.
static void ep_grid(Mesh* m, int n) {
    uint32_t nv = (uint32_t)((n + 1) * (n + 1)), nf = (uint32_t)(n * n);
    iom_mesh_alloc(m, nv, nf, nf * 4);
    float size = 20.0f;
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) {
            float u = (float)x / (float)n, v = (float)y / (float)n;
            m->co[y * (n + 1) + x] = v3((u - 0.5f) * size, (v - 0.5f) * size, 0.3f * sinf(u * 17.0f) * cosf(v * 13.0f));
        }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t f = (uint32_t)(y * n + x), a = (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)(n + 1), a + (uint32_t)(n + 1) };
            m->face_start[f] = f * 4;
            m->face_size[f] = 4;
            for (int k = 0; k < 4; k++) {
                m->loops[f * 4 + k] = q[k];
                uint32_t vx = q[k] % (uint32_t)(n + 1), vy = q[k] / (uint32_t)(n + 1);
                m->uv[f * 4 + k][0] = (float)vx / (float)n;
                m->uv[f * 4 + k][1] = (float)vy / (float)n;
            }
        }
    memset(m->vsel, 0, nv);
    mesh_rebuild(m);
}

// A sphere of rings x 2 rings faces (4 rings^2 triangles). tris: quads split in two, noisy radius and the vertex
// and face order shuffled (a scan: triangles only, poor memory locality), otherwise quads with triangle fans at the
// poles. Smooth shaded.
static void ep_sphere(Mesh* m, int rings, bool scan) {
    int segs = rings * 2;
    uint32_t nv = (uint32_t)(segs * (rings - 1) + 2);
    uint32_t quads = (uint32_t)(segs * (rings - 2)), fans = (uint32_t)(2 * segs);
    uint32_t nf = scan ? quads * 2 + fans : quads + fans, nl = scan ? (quads * 2 + fans) * 3 : quads * 4 + fans * 3;
    iom_mesh_alloc(m, nv, nf, nl);
    uint32_t* perm = malloc(sizeof *perm * nv);
    for (uint32_t i = 0; i < nv; i++) perm[i] = i;
    uint32_t seed = 12345u;
    if (scan)
        for (uint32_t i = nv - 1; i > 0; i--) {
            uint32_t j = ep_rand(&seed) % (i + 1), t = perm[i];
            perm[i] = perm[j];
            perm[j] = t;
        }
    for (int r = 1; r < rings; r++)
        for (int s = 0; s < segs; s++) {
            float th = TL_PI * (float)r / (float)rings, ph = 2.0f * TL_PI * (float)s / (float)segs;
            float rad = 5.0f;
            if (scan) rad *= 1.0f + 0.04f * sinf(7.0f * th) * sinf(5.0f * ph) + 0.002f * (float)(ep_rand(&seed) % 1000) / 1000.0f;
            m->co[perm[(r - 1) * segs + s]] = v3(rad * sinf(th) * cosf(ph), rad * sinf(th) * sinf(ph), rad * cosf(th));
        }
    uint32_t top = perm[nv - 2], bot = perm[nv - 1];
    m->co[top] = v3(0, 0, 5.0f);
    m->co[bot] = v3(0, 0, -5.0f);
    uint32_t f = 0, l = 0;
#define EP_V(r, s) perm[((r) - 1) * segs + ((s) % segs)]
#define EP_FACE(n)                                                                                                     \
    do {                                                                                                               \
        m->face_start[f] = l;                                                                                          \
        m->face_size[f++] = (n);                                                                                       \
    } while (0)
    for (int s = 0; s < segs; s++) {
        EP_FACE(3);
        m->loops[l++] = top, m->loops[l++] = EP_V(1, s), m->loops[l++] = EP_V(1, s + 1);
        EP_FACE(3);
        m->loops[l++] = bot, m->loops[l++] = EP_V(rings - 1, s + 1), m->loops[l++] = EP_V(rings - 1, s);
    }
    for (int r = 1; r < rings - 1; r++)
        for (int s = 0; s < segs; s++) {
            uint32_t a = EP_V(r, s), b = EP_V(r + 1, s), c = EP_V(r + 1, s + 1), d = EP_V(r, s + 1);
            if (scan) {
                EP_FACE(3);
                m->loops[l++] = a, m->loops[l++] = b, m->loops[l++] = c;
                EP_FACE(3);
                m->loops[l++] = a, m->loops[l++] = c, m->loops[l++] = d;
            } else {
                EP_FACE(4);
                m->loops[l++] = a, m->loops[l++] = b, m->loops[l++] = c, m->loops[l++] = d;
            }
        }
#undef EP_V
#undef EP_FACE
    if (scan) { // shuffled face order (loops stay grouped per face)
        uint32_t* fs = malloc(sizeof *fs * nf);
        uint32_t* lo = malloc(sizeof *lo * nl);
        uint32_t* order = malloc(sizeof *order * nf);
        for (uint32_t i = 0; i < nf; i++) order[i] = i;
        for (uint32_t i = nf - 1; i > 0; i--) {
            uint32_t j = ep_rand(&seed) % (i + 1), t = order[i];
            order[i] = order[j];
            order[j] = t;
        }
        uint32_t k = 0;
        for (uint32_t i = 0; i < nf; i++) {
            uint32_t of = order[i], n = m->face_size[of];
            memcpy(lo + k, m->loops + m->face_start[of], sizeof *lo * n);
            fs[i] = n;
            k += n;
        }
        k = 0;
        for (uint32_t i = 0; i < nf; i++) {
            m->face_start[i] = k;
            m->face_size[i] = fs[i];
            k += fs[i];
        }
        memcpy(m->loops, lo, sizeof *lo * nl);
        free(fs), free(lo), free(order);
    }
    free(perm);
    memset(m->vsel, 0, nv);
    memset(m->fflag, MESH_FACE_SMOOTH, nf);
    mesh_rebuild(m);
}

typedef enum EpShape { EP_GRID = 0, EP_SPHERE, EP_SCAN } EpShape;
static const char* const EP_SHAPE_NAMES[3] = { "grade", "esfera", "escaneado" };

// One mesh object of about mtris million triangles.
static int ep_scene(Scene* s, EpShape shape, float mtris) {
    scene_init_empty(s);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    double tris = mtris * 1e6;
    if (shape == EP_GRID) ep_grid(m, (int)(sqrt(tris / 2.0) + 0.5));
    else ep_sphere(m, (int)(sqrt(tris / 4.0) + 0.5), shape == EP_SCAN);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, EP_SHAPE_NAMES[shape], v3(0, 0, 0));
    o->mesh = mi;
    s->active = s->object_count - 1;
    o->selected = true;
    return s->object_count - 1;
}

// --- measuring ---

static double ep_ms(double t0) { return (tl_time_seconds() - t0) * 1000.0; }

// Bytes of a mesh's arrays (what a full copy holds).
static double ep_mesh_mb(const Mesh* m) {
    double b = 0;
    b += (double)m->vert_count * (sizeof(vec3) + 1 + sizeof(float) * (double)m->vgroup_count);
    b += (double)m->loop_count * (4 + 8 + 1);
    b += (double)m->face_count * (4 + 4 + 2 + 2 + 1);
    b += (double)m->edge_count * (8 + 1);
    b += (double)m->rvert_count * sizeof(MeshVertex) + (double)m->rindex_count * 4 + (double)m->tri_count * 4;
    if (m->corner_fan) b += (double)m->loop_count * 4 * 3 + (double)m->fan_count * 4 + (double)m->fan_pair_count * 8;
    return b / (1024.0 * 1024.0);
}

// The CPU part of the renderer's Edit Mode overlay as it was (sync_overlay before 2026-10-22): line vertices of every
// edge, of every vertex (vertex mode), of the selected triangles and of the face dots (face mode), then the copy
// into a host-visible buffer (modeled by a memcpy). Returns its sum, so nothing is optimized away.
typedef struct EpLv { float p[3], c[4]; } EpLv;
static double ep_overlay_old(const Mesh* m, SelectMode mode) {
    static const float sel[4] = { 1, 0.6f, 0, 1 }, uns[4] = { 0, 0, 0, 1 };
    uint32_t n = m->edge_count * 2;
    EpLv* buf = malloc(sizeof *buf * (n ? n : 1));
    EpLv* dst = malloc(sizeof *dst * (n ? n : 1));
    double sum = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        const float* c = mesh_edge_selected(m, e) ? sel : uns;
        for (int k = 0; k < 2; k++) {
            vec3 p = m->co[m->edges[e][k]];
            EpLv v = { { p.x, p.y, p.z }, { c[0], c[1], c[2], c[3] } };
            buf[e * 2 + k] = v;
        }
    }
    memcpy(dst, buf, sizeof *buf * n);
    sum += dst[n / 2].p[0];
    (void)mesh_seam_count(m);
    if (mode == SELECT_VERTEX) {
        for (uint32_t i = 0; i < m->vert_count && i < n; i++) {
            vec3 p = m->co[i];
            EpLv v = { { p.x, p.y, p.z }, { m->vsel[i] ? 1.0f : 0.0f, 0, 0, 1 } };
            buf[i] = v;
        }
        memcpy(dst, buf, sizeof *buf * (m->vert_count < n ? m->vert_count : n));
    }
    uint32_t tris = 0;
    for (uint32_t t = 0; t < m->tri_count; t++) tris += mesh_face_selected(m, m->tri_face[t]) ? 1 : 0;
    if (tris) {
        EpLv* tb = malloc(sizeof *tb * tris * 3);
        uint32_t k = 0;
        for (uint32_t t = 0; t < m->tri_count; t++) {
            if (!mesh_face_selected(m, m->tri_face[t])) continue;
            for (int j = 0; j < 3; j++) {
                const float* p = m->rverts[m->rindices[t * 3 + j]].pos;
                EpLv v = { { p[0], p[1], p[2] }, { 1, 1, 1, 0.2f } };
                tb[k++] = v;
            }
        }
        EpLv* td = malloc(sizeof *td * k);
        memcpy(td, tb, sizeof *tb * k);
        sum += td[k / 2].p[1];
        free(tb), free(td);
    }
    if (mode == SELECT_FACE)
        for (uint32_t f = 0; f < m->face_count; f++) sum += mesh_face_center(m, f).x;
    free(buf), free(dst);
    return sum;
}

// The renderer's vertex/index upload of a whole mesh (sync_mesh: new host-visible buffers, modeled by a memcpy).
static double ep_upload_old(const Mesh* m) {
    size_t vb = sizeof(MeshVertex) * m->rvert_count, ib = sizeof(uint32_t) * m->rindex_count;
    void* a = malloc(vb ? vb : 1);
    memcpy(a, m->rverts, vb);
    double r = ((const float*)a)[0];
    free(a);
    (void)ib;
    return r;
}

static void ep_print(const char* what, double ms) { printf("  %-52s %10.2f ms\n", what, ms); }

// Selects the vertices with x below the given fraction of the bounds (a band: about that fraction of the mesh).
static void ep_select_band(Mesh* m, float fraction) {
    float x1 = m->bmin.x + (m->bmax.x - m->bmin.x) * fraction;
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = m->co[i].x <= x1;
    m->overlay_dirty = true;
}

// G (or R) of the selection over `frames` modal updates, as app_transform_update does; returns ms per update.
static double g_ep_new_ms, g_ep_new_mb;

// What the renderer copies now after a partial update (renderer_prepare: the marked ranges of the vertex buffer and of the
// overlay's positions, modeled by memcpy into a staging buffer); clears the marks.
static double ep_upload_new(Mesh* m, double* mb) {
    static uint32_t r[4096][2];
    double bytes = 0, sum = 0;
    if (m->gpu_dirty && !m->gpu_partial_dirty) {
        bytes = sizeof(MeshVertex) * (double)m->rvert_count + sizeof(vec3) * (double)m->vert_count;
        sum = ep_upload_old(m);
    } else if (m->gpu_partial_dirty && m->dirty) {
        uint32_t n = mesh_dirty_ranges(m->dirty->loops, m->dirty->nloops, 64, r, 4096);
        for (uint32_t i = 0; i < n && i < 4096; i++) bytes += sizeof(MeshVertex) * (double)(r[i][1] - r[i][0]);
        n = mesh_dirty_ranges(m->dirty->verts, m->dirty->nverts, 256, r, 4096);
        for (uint32_t i = 0; i < n && i < 4096; i++) bytes += sizeof(vec3) * (double)(r[i][1] - r[i][0]);
        uint8_t* stage = malloc((size_t)bytes + 1);
        memset(stage, 1, (size_t)bytes + 1);
        sum = stage[0];
        free(stage);
    }
    m->gpu_dirty = false;
    mesh_dirty_clear(m);
    *mb += bytes / (1024.0 * 1024.0);
    return sum;
}

static double ep_transform(Scene* s, View3D* v, int obj, ModalMode mode, int frames, double* begin_ms, double* draw_ms) {
    XformCtx c = { s, MODE_EDIT, obj, SELECT_VERTEX, v, XF_ACTIVE_NONE, 0 };
    Xform x;
    memset(&x, 0, sizeof x);
    double t0 = tl_time_seconds();
    if (!xform_begin(&x, &c, mode)) return -1;
    float mx = v->x + v->w * 0.5f, my = v->y + v->h * 0.5f;
    view3d_modal_begin(v, mode, x.center, mx, my);
    *begin_ms = ep_ms(t0);
    Mesh* m = &s->meshes[s->objects[obj].mesh];
    double apply = 0, draw = 0, sink = 0, new_ms = 0, new_mb = 0;
    m->gpu_dirty = false;
    mesh_dirty_clear(m);
    for (int f = 0; f < frames; f++) {
        view3d_modal_compute(v, mx + 3.0f * (float)(f + 1), my + 2.0f * (float)(f + 1), false);
        double t1 = tl_time_seconds();
        xform_apply(&x, &c, v);
        apply += ep_ms(t1);
        // What the frame then draws (the renderer, before: the whole vertex buffer and the overlay again)
        double t2 = tl_time_seconds();
        sink += ep_upload_old(m) + ep_overlay_old(m, SELECT_VERTEX);
        draw += ep_ms(t2);
        double t3 = tl_time_seconds();
        sink += ep_upload_new(m, &new_mb);
        new_ms += ep_ms(t3);
    }
    view3d_modal_finish(v);
    xform_free(&x);
    if (sink == 12345.678) printf(" ");
    *draw_ms = draw / frames;
    g_ep_new_ms = new_ms / frames;
    g_ep_new_mb = new_mb / frames;
    return apply / frames;
}

static void ep_bench_one(EpShape shape, float mtris, bool slow_ok) {
    static Scene s;
    double t0 = tl_time_seconds();
    int obj = ep_scene(&s, shape, mtris);
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    printf("\n%s de %.1f M triângulos (%u vértices, %u faces, %u arestas; montada em %.0f ms), %.0f MB por cópia\n",
           EP_SHAPE_NAMES[shape], m->tri_count / 1e6, m->vert_count, m->face_count, m->edge_count, ep_ms(t0), ep_mesh_mb(m));
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1600, 900, 1, 1);
    view3d_frame_bounds(&v, m->bmin, m->bmax);
    view3d_update(&v);

    double best = 1e30;
    for (int i = 0; i < 2; i++) {
        t0 = tl_time_seconds();
        mesh_rebuild(m);
        double ms = ep_ms(t0);
        best = ms < best ? ms : best;
    }
    ep_print("mesh_rebuild", best);
    best = 1e30;
    for (int i = 0; i < 3; i++) {
        t0 = tl_time_seconds();
        mesh_update_positions(m);
        double ms = ep_ms(t0);
        best = ms < best ? ms : best;
    }
    ep_print("mesh_update_positions", best);

    // Undo as it was: a full copy of the mesh per step (push) and back (undo)
    static Mesh copy;
    t0 = tl_time_seconds();
    mesh_copy(&copy, m);
    ep_print("cópia completa da malha (passo de desfazer antigo)", ep_ms(t0));
    mesh_free(&copy);
    t0 = tl_time_seconds();
    MeshSnap* snap = mesh_snap_capture(m, NULL);
    ep_print("instantâneo novo (primeiro passo, tudo copiado)", ep_ms(t0));
    t0 = tl_time_seconds();
    MeshSnap* same = mesh_snap_capture(m, snap);
    char what0[96];
    snprintf(what0, sizeof what0, "passo sem mudanças (%.2f MB próprios)", mesh_snap_own_bytes(same) / 1048576.0);
    ep_print(what0, ep_ms(t0));
    mesh_snap_free(same);

    // Enter Edit Mode: the overlay of every vertex and edge
    double sink = 0;
    t0 = tl_time_seconds();
    sink += ep_overlay_old(m, SELECT_VERTEX);
    ep_print("overlay do Modo Edição (antigo, vértices)", ep_ms(t0));
    t0 = tl_time_seconds();
    sink += ep_upload_old(m);
    ep_print("upload do VBO inteiro (antigo)", ep_ms(t0));

    // Selection
    t0 = tl_time_seconds();
    mesh_select_all(m, true);
    ep_print("A (selecionar tudo)", ep_ms(t0));
    mesh_select_all(m, false);
    float cx = v.x + v.w * 0.5f, cy = v.y + v.h * 0.5f;
    const Object* o = &s.objects[obj];
    static const SelectMode modes[3] = { SELECT_VERTEX, SELECT_EDGE, SELECT_FACE };
    static const char* mode_names[3] = { "clique (vértice)", "clique (aresta)", "clique (face)" };
    for (int k = 0; k < 3; k++) {
        t0 = tl_time_seconds();
        edit_click_select(&v, o, m, modes[k], cx + 7.0f, cy + 5.0f, false);
        ep_print(mode_names[k], ep_ms(t0));
    }
    t0 = tl_time_seconds();
    mesh_select_linked(m, true);
    ep_print("Ctrl+L (selecionar ligados)", ep_ms(t0));
    mesh_select_all(m, false);
    // Box: a small one (measured) and the whole view (measured when fast enough, else estimated from the small one)
    uint32_t in_view = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) {
        float sx, sy;
        if (view3d_project(&v, m->co[i], &sx, &sy) && view3d_contains(&v, sx, sy)) in_view++;
    }
    t0 = tl_time_seconds();
    edit_box_select(&v, o, m, SELECT_VERTEX, cx - 8, cy - 8, cx + 8, cy + 8, SELOP_SET);
    double small_ms = ep_ms(t0);
    uint32_t small_n = mesh_selected_vert_count(m);
    ep_print("caixa de 16 px (vértices)", small_ms);
    if (slow_ok) {
        t0 = tl_time_seconds();
        edit_box_select(&v, o, m, SELECT_VERTEX, v.x, v.y, v.x + v.w, v.y + v.h, SELOP_SET);
        ep_print("caixa na vista inteira (vértices)", ep_ms(t0));
        t0 = tl_time_seconds();
        edit_box_select(&v, o, m, SELECT_FACE, v.x, v.y, v.x + v.w * 0.5f, v.y + v.h, SELOP_SET);
        ep_print("caixa em meia vista (faces)", ep_ms(t0));
    } else if (small_n) {
        printf("  %-52s %10.0f s (estimada: %u na caixa, %u na vista)\n", "caixa na vista inteira (vértices)",
               small_ms * in_view / small_n / 1000.0, small_n, in_view);
    }

    // G / R of 10% and 100% of the vertices
    static const float fracs[2] = { 0.1f, 1.01f };
    for (int k = 0; k < 2; k++) {
        ep_select_band(m, fracs[k]);
        double begin_ms, draw_ms;
        double ms = ep_transform(&s, &v, obj, MODAL_GRAB, 3, &begin_ms, &draw_ms);
        char what[96];
        snprintf(what, sizeof what, "G de %d%%: início", k ? 100 : 10);
        ep_print(what, begin_ms);
        snprintf(what, sizeof what, "G de %d%%: por quadro (xform_apply)", k ? 100 : 10);
        ep_print(what, ms);
        snprintf(what, sizeof what, "G de %d%%: por quadro (upload + overlay antigos)", k ? 100 : 10);
        ep_print(what, draw_ms);
        snprintf(what, sizeof what, "G de %d%%: por quadro (upload novo, %.1f MB)", k ? 100 : 10, g_ep_new_mb);
        ep_print(what, g_ep_new_ms);
        // The undo step of the move (blocks shared with the step before) and undoing it
        t0 = tl_time_seconds();
        MeshSnap* after = mesh_snap_capture(m, snap);
        double cap_ms = ep_ms(t0);
        snprintf(what, sizeof what, "G de %d%%: passo de desfazer (%.1f MB)", k ? 100 : 10, mesh_snap_own_bytes(after) / 1048576.0);
        ep_print(what, cap_ms);
        t0 = tl_time_seconds();
        mesh_snap_restore(m, snap);
        snprintf(what, sizeof what, "G de %d%%: desfazer", k ? 100 : 10);
        ep_print(what, ep_ms(t0));
        mesh_snap_free(after);
        ep_select_band(m, fracs[k]);
        ms = ep_transform(&s, &v, obj, MODAL_ROTATE, 3, &begin_ms, &draw_ms);
        snprintf(what, sizeof what, "R de %d%%: por quadro (xform_apply)", k ? 100 : 10);
        ep_print(what, ms);
    }

    // Extrude 10% of the faces, delete 10% of the vertices
    ep_select_band(m, 0.1f);
    t0 = tl_time_seconds();
    vec3 nrm;
    mesh_extrude(m, &nrm);
    ep_print("extrudar 10% das faces", ep_ms(t0));
    {
        t0 = tl_time_seconds();
        MeshSnap* ex = mesh_snap_capture(m, snap);
        char w[96];
        snprintf(w, sizeof w, "extrudar: passo de desfazer (%.1f MB)", mesh_snap_own_bytes(ex) / 1048576.0);
        ep_print(w, ep_ms(t0));
        t0 = tl_time_seconds();
        mesh_snap_restore(m, snap);
        ep_print("extrudar: desfazer", ep_ms(t0));
        t0 = tl_time_seconds();
        mesh_snap_restore(m, ex);
        ep_print("extrudar: refazer", ep_ms(t0));
        mesh_snap_free(ex);
    }
    ep_select_band(m, 0.1f);
    t0 = tl_time_seconds();
    mesh_delete(m, SELECT_VERTEX);
    ep_print("apagar 10% dos vértices", ep_ms(t0));

    // Save / open .tlend
    char path[512];
    const char* tmp = getenv("TEMP");
    snprintf(path, sizeof path, "%s\\tlender_bench_edit.tlend", tmp ? tmp : ".");
    char err[256] = "";
    t0 = tl_time_seconds();
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    ep_print("salvar .tlend", ep_ms(t0));
    if (ok) {
        static Scene back;
        View3D bv;
        view3d_init(&bv);
        t0 = tl_time_seconds();
        ok = scene_load_file(&back, &bv, path, err, sizeof err);
        ep_print("abrir .tlend", ep_ms(t0));
        if (ok) scene_clear(&back);
        remove(path);
    }
    if (!ok) printf("  .tlend: %s\n", err);

    // Rendered viewport: a new job (scene, BVH) as each move of an object made it
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    cam.width = 960, cam.height = 540;
    cam.pos = v.eye, cam.fwd = v.forward, cam.right = v.right, cam.up = v.up;
    cam.half_h = tanf(v.fov * 0.5f), cam.half_w = cam.half_h * 960.0f / 540.0f;
    t0 = tl_time_seconds();
    RenderScene rs;
    memset(&rs, 0, sizeof rs);
    if (render_scene_build_ex(&s, &cam, 16, &rs, err, sizeof err)) {
        ep_print("viewport renderizada: render_scene_build", ep_ms(t0));
        render_scene_free(&rs);
    } else {
        printf("  render_scene_build: %s\n", err);
    }
    if (g_gpu_ok) {
        t0 = tl_time_seconds();
        GpuRenderJob* job = gpu_render_create(&g_gpu, &s, &cam, 16, err, sizeof err);
        ep_print("viewport renderizada: job novo na GPU", ep_ms(t0));
        if (job) gpu_render_free(job);
    }
    mesh_snap_free(snap);
    if (sink == 12345.678) printf(" ");
    scene_clear(&s);
}

// tlender_tests bench-edit [mtris...] [grade|esfera|escaneado] [rapido]: with no sizes, the grid of 1, 2 and 5 M
// triangles, the sphere of 2 M and the scan of 5 M. "rapido" skips the box selection over the whole view (it was
// minutes before the visibility buffer).
static int bench_edit(int argc, char** argv) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    float sizes[8];
    int ns = 0, shape = -1;
    bool slow_ok = true;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "rapido") == 0) slow_ok = false;
        else if (strcmp(argv[i], "grade") == 0) shape = EP_GRID;
        else if (strcmp(argv[i], "esfera") == 0) shape = EP_SPHERE;
        else if (strcmp(argv[i], "escaneado") == 0) shape = EP_SCAN;
        else if (ns < 8) sizes[ns++] = (float)atof(argv[i]);
    }
    printf("bench-edit (%d threads)\n", tl_cpu_count());
    if (ns == 0 && shape < 0) {
        ep_bench_one(EP_GRID, 1.0f, slow_ok);
        ep_bench_one(EP_GRID, 2.0f, slow_ok);
        ep_bench_one(EP_SPHERE, 2.0f, slow_ok);
        ep_bench_one(EP_GRID, 5.0f, slow_ok);
        ep_bench_one(EP_SCAN, 5.0f, slow_ok);
    } else {
        if (ns == 0) sizes[ns++] = 1.0f;
        for (int i = 0; i < ns; i++) ep_bench_one(shape < 0 ? EP_GRID : (EpShape)shape, sizes[i], slow_ok);
    }
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    return 0;
}

// tlender_tests edit-scene <file> [mtris] [grade|esfera|escaneado]: one mesh of mtris million triangles (5) for the app.
static int make_edit_scene(int argc, char** argv) {
    static Scene s;
    float mtris = argc > 3 ? (float)atof(argv[3]) : 5.0f;
    EpShape shape = EP_SCAN;
    if (argc > 4 && strcmp(argv[4], "grade") == 0) shape = EP_GRID;
    if (argc > 4 && strcmp(argv[4], "esfera") == 0) shape = EP_SPHERE;
    ep_scene(&s, shape, mtris > 0 ? mtris : 5.0f);
    View3D v;
    view3d_init(&v);
    Mesh* m = &s.meshes[s.objects[0].mesh];
    view3d_frame_bounds(&v, m->bmin, m->bmax);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s (%u triângulos)\n", argv[2], ok ? "ok" : err, m->tri_count);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// --- correctness ---

// Moves a scattered set of vertices (every `step`-th from `first`, plus a block) by a wave.
static uint32_t ep_move_some(Mesh* m, uint32_t step, uint32_t first, uint32_t* out) {
    uint32_t n = 0;
    for (uint32_t v = first; v < m->vert_count; v += step) out[n++] = v;
    for (uint32_t v = m->vert_count / 3; v < m->vert_count / 3 + m->vert_count / 50 && v < m->vert_count; v++) out[n++] = v;
    for (uint32_t k = 0; k < n; k++) {
        vec3* p = &m->co[out[k]];
        p->z += 0.05f * sinf(p->x * 3.0f) + 0.01f;
        p->x += 0.02f;
    }
    return n;
}

static bool ep_rverts_equal(const Mesh* a, const Mesh* b, float* worst) {
    *worst = 0.0f;
    if (a->rvert_count != b->rvert_count) return false;
    for (uint32_t i = 0; i < a->rvert_count; i++)
        for (int k = 0; k < 3; k++) {
            float d1 = fabsf(a->rverts[i].pos[k] - b->rverts[i].pos[k]), d2 = fabsf(a->rverts[i].nrm[k] - b->rverts[i].nrm[k]);
            if (d1 > *worst) *worst = d1;
            if (d2 > *worst) *worst = d2;
        }
    return *worst == 0.0f;
}

static void test_partial_case(const char* name, Mesh* m) {
    static Mesh full;
    mesh_copy(&full, m);
    MeshVertex* before = malloc(sizeof *before * m->rvert_count);
    memcpy(before, m->rverts, sizeof *before * m->rvert_count);
    uint32_t* moved = malloc(sizeof *moved * m->vert_count);
    uint32_t n = ep_move_some(m, 37, 5, moved);
    memcpy(full.co, m->co, sizeof *m->co * m->vert_count);
    mesh_dirty_clear(m);
    uint32_t rev = m->revision;
    mesh_update_positions_verts(m, moved, n);
    mesh_update_positions(&full);
    CHECK(m->gpu_partial_dirty && m->revision != rev, "%s: atualização parcial (%u de %u vértices)", name, n, m->vert_count);
    float worst;
    CHECK(ep_rverts_equal(m, &full, &worst), "%s: vértices de render iguais aos da atualização completa (diferença %g)", name,
          worst);
    CHECK(v3_len(v3_sub(m->bmin, full.bmin)) == 0.0f && v3_len(v3_sub(m->bmax, full.bmax)) == 0.0f, "%s: limites iguais", name);
    // Every render vertex that changed is marked, and every moved vertex
    uint32_t unmarked = 0, marked = 0;
    for (uint32_t i = 0; m->dirty && i < m->rvert_count; i++) {
        bool bit = (m->dirty->loops[i >> 6] >> (i & 63)) & 1;
        marked += bit;
        if (!bit && memcmp(&before[i], &m->rverts[i], sizeof before[i]) != 0) unmarked++;
    }
    uint32_t vmiss = 0;
    for (uint32_t k = 0; m->dirty && k < n; k++) vmiss += !((m->dirty->verts[moved[k] >> 6] >> (moved[k] & 63)) & 1);
    CHECK(m->dirty && unmarked == 0 && vmiss == 0 && marked < m->rvert_count,
          "%s: o que mudou está marcado para a GPU (%u de %u vértices de render)", name, marked, m->rvert_count);
    uint32_t ranges[64][2];
    uint32_t nr = m->dirty ? mesh_dirty_ranges(m->dirty->loops, m->dirty->nloops, 0, ranges, 64) : 0;
    uint32_t in_ranges = 0;
    for (uint32_t r = 0; r < nr && r < 64; r++) in_ranges += ranges[r][1] - ranges[r][0];
    CHECK(nr > 64 || in_ranges == marked, "%s: faixas cobrem os bits marcados", name);
    // A second partial update without moving: the same vertices
    mesh_update_positions_verts(m, moved, n);
    CHECK(ep_rverts_equal(m, &full, &worst), "%s: de novo, igual", name);
    free(before);
    free(moved);
    mesh_free(&full);
}

static void test_partial_updates(void) {
    printf("atualização parcial das posições\n");
    static Mesh m;
    mesh_reset(&m);
    ep_grid(&m, 120);
    test_partial_case("grade plana", &m);
    mesh_free(&m);
    mesh_reset(&m);
    ep_sphere(&m, 60, false);
    test_partial_case("esfera suave (domínio de vértice)", &m);
    // Mixed: some faces flat, a sharp edge loop (corner domain)
    for (uint32_t f = 0; f < m.face_count; f += 7) m.fflag[f] &= (uint8_t)~MESH_FACE_SMOOTH;
    for (uint32_t e = 0; e < m.edge_count; e += 11) m.eflag[e] |= MESH_EDGE_SHARP;
    mesh_shading_changed(&m);
    CHECK(m.normals_domain == MESH_NORMALS_CORNER, "esfera mista: domínio de canto");
    test_partial_case("esfera mista (domínio de canto)", &m);
    mesh_free(&m);
    mesh_reset(&m);
    ep_sphere(&m, 50, true);
    test_partial_case("escaneado (ordem embaralhada)", &m);
    mesh_free(&m);
    mesh_reset(&m);
    ep_sphere(&m, 300, true); // above a million corners: the full update sums the fans by corner shares
    test_partial_case("escaneado grande", &m);
    // Auto smooth falls back to the full update (the fans regroup by the angles)
    mesh_set_auto_smooth(&m, true, 0.5f);
    uint32_t v0 = 3;
    m.co[v0].z += 0.1f;
    mesh_dirty_clear(&m);
    mesh_update_positions_verts(&m, &v0, 1);
    CHECK(!m.gpu_partial_dirty && m.gpu_dirty, "suave automático: atualização completa");
    mesh_free(&m);

    // mesh_dirty_ranges
    uint64_t bits[4] = { 0 };
    bits[0] = 0xF0ull | (1ull << 63);
    bits[1] = 1ull | (1ull << 10);
    bits[3] = ~0ull;
    uint32_t r[8][2];
    uint32_t nr = mesh_dirty_ranges(bits, 256, 0, r, 8);
    CHECK(nr == 4 && r[0][0] == 4 && r[0][1] == 8 && r[1][0] == 63 && r[1][1] == 65 && r[2][0] == 74 && r[2][1] == 75 &&
              r[3][0] == 192 && r[3][1] == 256,
          "faixas dos bits (%u)", nr);
    nr = mesh_dirty_ranges(bits, 256, 16, r, 8);
    CHECK(nr == 3 && r[0][0] == 4 && r[0][1] == 8 && r[1][0] == 63 && r[1][1] == 75, "faixas juntas com folga de 16 (%u)", nr);
    CHECK(mesh_dirty_ranges(bits, 256, 0, r, 2) == 3, "faixas demais: cap + 1");
}

// The editable data and the render vertices of two meshes are the same.
static bool ep_mesh_same(const Mesh* a, const Mesh* b, const char** what) {
#define EP_SAME(cond, name)                                                                                            \
    if (!(cond)) {                                                                                                     \
        *what = name;                                                                                                  \
        return false;                                                                                                  \
    }
    EP_SAME(a->vert_count == b->vert_count && a->loop_count == b->loop_count && a->face_count == b->face_count &&
                a->edge_count == b->edge_count && a->tri_count == b->tri_count,
            "contagens");
    EP_SAME(memcmp(a->co, b->co, sizeof *a->co * a->vert_count) == 0, "posições");
    EP_SAME(memcmp(a->vsel, b->vsel, a->vert_count) == 0, "seleção");
    EP_SAME(memcmp(a->loops, b->loops, sizeof *a->loops * a->loop_count) == 0, "cantos");
    EP_SAME(memcmp(a->uv, b->uv, sizeof *a->uv * a->loop_count) == 0, "UVs");
    EP_SAME(memcmp(a->face_start, b->face_start, sizeof *a->face_start * a->face_count) == 0 &&
                memcmp(a->face_size, b->face_size, sizeof *a->face_size * a->face_count) == 0,
            "faces");
    EP_SAME(memcmp(a->fflag, b->fflag, a->face_count) == 0 && memcmp(a->face_mat, b->face_mat, 2 * a->face_count) == 0,
            "flags das faces");
    EP_SAME(memcmp(a->edges, b->edges, sizeof *a->edges * a->edge_count) == 0 && memcmp(a->eflag, b->eflag, a->edge_count) == 0,
            "arestas");
    EP_SAME(a->vgroup_count == b->vgroup_count, "grupos");
    for (int g = 0; g < a->vgroup_count; g++)
        EP_SAME(strcmp(a->vgroups[g].name, b->vgroups[g].name) == 0 &&
                    memcmp(a->vgroups[g].w, b->vgroups[g].w, sizeof(float) * a->vert_count) == 0,
                "pesos");
    EP_SAME(a->rvert_count == b->rvert_count && memcmp(a->rverts, b->rverts, sizeof *a->rverts * a->rvert_count) == 0,
            "vértices de render");
    // the faces of the triangles (how a concave face is split follows its shape at the last rebuild: mesh_face_triangles)
    EP_SAME(memcmp(a->tri_face, b->tri_face, sizeof *a->tri_face * a->tri_count) == 0, "triângulos");
#undef EP_SAME
    *what = "";
    return true;
}

static void test_undo_snapshots(void) {
    printf("desfazer por blocos compartilhados\n");
    size_t mem0 = mesh_snap_memory();
    static Mesh m, start, moved, extruded;
    mesh_reset(&m);
    ep_sphere(&m, 80, false);
    for (uint32_t f = 0; f < m.face_count; f += 5) m.fflag[f] &= (uint8_t)~MESH_FACE_SMOOTH; // mixed shading
    for (uint32_t e = 0; e < m.edge_count; e += 13) m.eflag[e] |= (uint8_t)(MESH_EDGE_SHARP | MESH_EDGE_SEAM);
    mesh_shading_changed(&m);
    int g = mesh_vgroup_add(&m, "Grupo");
    for (uint32_t v = 0; v < m.vert_count; v += 3) mesh_set_weight(&m, g, v, 0.25f + 0.5f * (float)(v % 7) / 7.0f);
    for (uint32_t l = 0; l < m.loop_count; l++) m.uv[l][0] = (float)l * 1e-5f, m.uv[l][1] = 0.5f;
    mesh_copy(&start, &m);
    MeshSnap* s0 = mesh_snap_capture(&m, NULL);
    CHECK(s0 != NULL, "captura");
    size_t full = mesh_snap_own_bytes(s0);
    // A tenth of the vertices moved: only their blocks are new
    ep_select_band(&m, 0.1f);
    uint32_t* sel = malloc(sizeof *sel * m.vert_count);
    uint32_t n = 0;
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (m.vsel[v]) {
            sel[n++] = v;
            m.co[v].z += 0.3f;
        }
    mesh_update_positions_verts(&m, sel, n);
    mesh_copy(&moved, &m);
    MeshSnap* s1 = mesh_snap_capture(&m, s0);
    size_t own1 = mesh_snap_own_bytes(s1);
    CHECK(s1 && own1 < full / 4, "mover 10%%: o passo guarda %.0f KB de %.0f KB", own1 / 1024.0, full / 1024.0);
    // Undo: back to the start, in place
    int r = mesh_snap_restore(&m, s0);
    const char* what;
    CHECK((r & MESH_SNAP_POSITIONS) && (r & MESH_SNAP_SELECTION) && !(r & MESH_SNAP_TOPOLOGY), "desfazer: posições e seleção (%d)", r);
    CHECK(ep_mesh_same(&m, &start, &what), "desfazer volta à malha do início (%s)", what);
    CHECK(mesh_snap_restore(&m, s0) == 0, "restaurar de novo não muda nada");
    r = mesh_snap_restore(&m, s1);
    CHECK(ep_mesh_same(&m, &moved, &what), "refazer volta à malha movida (%s)", what);
    // Topology: extrude (new vertices and faces), then undo / redo
    vec3 nrm;
    mesh_extrude(&m, &nrm);
    mesh_copy(&extruded, &m);
    MeshSnap* s2 = mesh_snap_capture(&m, s1);
    CHECK(s2 && m.face_count > moved.face_count, "extrudar: %u faces", m.face_count);
    r = mesh_snap_restore(&m, s1);
    CHECK((r & MESH_SNAP_TOPOLOGY) && ep_mesh_same(&m, &moved, &what), "desfazer a extrusão (%s)", what);
    r = mesh_snap_restore(&m, s2);
    CHECK(ep_mesh_same(&m, &extruded, &what), "refazer a extrusão (%s)", what);
    // Shading, weights and UVs alone
    mesh_snap_restore(&m, s1);
    m.fflag[1] ^= MESH_FACE_SMOOTH;
    mesh_shading_changed(&m);
    r = mesh_snap_restore(&m, s1);
    CHECK((r & MESH_SNAP_SHADING) && ep_mesh_same(&m, &moved, &what), "desfazer o sombreamento (%s)", what);
    mesh_set_weight(&m, g, 4, 0.9f);
    m.uv[7][0] = 3.0f;
    r = mesh_snap_restore(&m, s1);
    CHECK((r & MESH_SNAP_WEIGHTS) && (r & MESH_SNAP_UV) && ep_mesh_same(&m, &moved, &what), "desfazer pesos e UVs (%s)", what);
    // Into an empty mesh (a slot that the step brings back)
    static Mesh fresh;
    mesh_reset(&fresh);
    mesh_snap_restore(&fresh, s2);
    CHECK(ep_mesh_same(&fresh, &extruded, &what), "restaurar numa malha vazia (%s)", what);
    mesh_free(&fresh);
    // Memory: the blocks go with the last snapshot that holds them
    mesh_snap_free(s0);
    CHECK(mesh_snap_memory() > mem0, "os blocos compartilhados ficam com os passos seguintes");
    mesh_snap_free(s1);
    mesh_snap_free(s2);
    CHECK(mesh_snap_memory() == mem0, "memória devolvida (%zu bytes sobrando)", mesh_snap_memory() - mem0);
    free(sel);
    mesh_free(&m);
    mesh_free(&start);
    mesh_free(&moved);
    mesh_free(&extruded);
}

// The old visibility test: a ray against every triangle.
static bool ep_visible_ray(const View3D* v, const Mesh* m, mat4 model, vec3 p) {
    mat4 inv;
    mat4_inverse(model, &inv);
    vec3 w = mat4_mul_point(model, p);
    float sx, sy;
    if (!view3d_project(v, w, &sx, &sy)) return false;
    vec3 ro, rd;
    view3d_ray(v, sx, sy, &ro, &rd);
    float t_point = v3_dot(v3_sub(w, ro), rd);
    float t_hit = mesh_ray_hit(m, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), NULL);
    return t_hit < 0.0f || t_hit >= t_point - (0.001f * v->dist + 1e-5f);
}

static void test_selection(void) {
    printf("seleção pelo buffer de visibilidade e Selecionar Ligados\n");
    static Scene s;
    int obj = ep_scene(&s, EP_SPHERE, 0.02f); // ~20 k triangles
    Object* o = &s.objects[obj];
    o->loc = v3(0.3f, -0.2f, 0.1f);
    o->rot = v3(0.4f, 0.2f, 0.7f);
    Mesh* m = &s.meshes[o->mesh];
    mat4 model = object_matrix(o);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 800, 600, 1, 1);
    view3d_frame_bounds(&v, v3_add(m->bmin, o->loc), v3_add(m->bmax, o->loc));
    view3d_update(&v);
    for (int ortho = 0; ortho < 2; ortho++) {
        v.ortho = ortho == 1;
        view3d_update(&v);
        // Box over the whole view: the same vertices the rays see (but a few at the silhouette)
        edit_box_select(&v, o, m, SELECT_VERTEX, v.x, v.y, v.x + v.w, v.y + v.h, SELOP_SET);
        uint32_t both = 0, only_box = 0, only_ray = 0, deep = 0;
        mat4 inv;
        mat4_inverse(model, &inv);
        for (uint32_t i = 0; i < m->vert_count; i++) {
            bool ray = ep_visible_ray(&v, m, model, m->co[i]);
            if (ray && m->vsel[i]) both++;
            else if (m->vsel[i]) only_box++;
            else if (ray) only_ray++;
            if (m->vsel[i] && !ray) { // selected but hidden: only just behind the front surface (the silhouette)
                vec3 w = mat4_mul_point(model, m->co[i]), ro, rd;
                float sx, sy;
                view3d_project(&v, w, &sx, &sy);
                view3d_ray(&v, sx, sy, &ro, &rd);
                float th = mesh_ray_hit(m, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), NULL);
                if (v3_dot(v3_sub(w, ro), rd) - th > 0.5f) deep++;
            }
        }
        uint32_t total = both + only_box + only_ray;
        CHECK(deep == 0, "%s: nenhum vértice escondido de verdade na caixa (%u)", ortho ? "ortográfica" : "perspectiva", deep);
        CHECK(total && (only_box + only_ray) * 100 <= total * 3 && both > m->vert_count / 3,
              "%s: caixa = raios (%u iguais, %u só na caixa, %u só nos raios)", ortho ? "ortográfica" : "perspectiva", both,
              only_box, only_ray);
        // Clicks: the nearest visible vertex, as the old loop
        int same = 0, tries = 0;
        for (int k = 0; k < 24; k++) {
            float mx = v.x + v.w * (0.3f + 0.4f * (float)(k % 6) / 5.0f), my = v.y + v.h * (0.3f + 0.4f * (float)(k / 6) / 3.0f);
            int got = edit_pick(&v, o, m, SELECT_VERTEX, mx, my);
            int want = -1;
            float best = 14.0f * 14.0f;
            for (uint32_t i = 0; i < m->vert_count; i++) {
                float sx, sy;
                if (!view3d_project(&v, mat4_mul_point(model, m->co[i]), &sx, &sy)) continue;
                float d2 = (sx - mx) * (sx - mx) + (sy - my) * (sy - my);
                if (d2 < best && ep_visible_ray(&v, m, model, m->co[i])) best = d2, want = (int)i;
            }
            tries++;
            same += got == want;
            if (got != want && getenv("TLENDER_EP_VERBOSE")) {
                float gx = 0, gy = 0, wx = 0, wy = 0;
                if (got >= 0) view3d_project(&v, mat4_mul_point(model, m->co[got]), &gx, &gy);
                if (want >= 0) view3d_project(&v, mat4_mul_point(model, m->co[want]), &wx, &wy);
                printf("    clique %d: buffer %d (%.1f px, raio %d), raios %d (%.1f px)\n", k, got, sqrtf((gx - mx) * (gx - mx) + (gy - my) * (gy - my)),
                       got >= 0 ? (int)ep_visible_ray(&v, m, model, m->co[got]) : -1, want, sqrtf((wx - mx) * (wx - mx) + (wy - my) * (wy - my)));
            }
        }
        CHECK(same >= tries - 2, "%s: clique no vértice igual ao antigo (%d de %d)", ortho ? "ortográfica" : "perspectiva", same,
              tries);
    }
    v.ortho = false;
    view3d_update(&v);
    // X-ray: every vertex in the box
    v.xray = true;
    edit_box_select(&v, o, m, SELECT_VERTEX, v.x, v.y, v.x + v.w, v.y + v.h, SELOP_SET);
    CHECK(mesh_selected_vert_count(m) == m->vert_count, "raio X: a caixa pega todos (%u de %u)", mesh_selected_vert_count(m),
          m->vert_count);
    v.xray = false;
    uint32_t cv, ce, cf;
    mesh_selection_counts(m, &cv, &ce, &cf);
    CHECK(cv == mesh_selected_vert_count(m) && ce == mesh_selected_edge_count(m) && cf == mesh_selected_face_count(m),
          "contagens da seleção");
    mesh_select_all(m, false);
    mesh_selection_counts(m, &cv, &ce, &cf);
    CHECK(cv == 0 && ce == 0 && cf == 0, "contagens seguem a seleção");
    scene_clear(&s);

    // Select Linked: two pieces and a seam
    static Mesh g;
    mesh_reset(&g);
    ep_grid(&g, 10);
    uint32_t grid_verts = g.vert_count;
    Mesh cube;
    mesh_reset(&cube);
    mesh_build_primitive(&cube, PRIM_CUBE);
    mesh_append(&g, &cube, mat4_translate(v3(30, 0, 0)), 0);
    mesh_free(&cube);
    mesh_select_all(&g, false);
    g.vsel[3] = true;
    mesh_select_linked(&g, true);
    CHECK(mesh_selected_vert_count(&g) == grid_verts, "Ctrl+L: só a grade (%u)", mesh_selected_vert_count(&g));
    mesh_select_all(&g, false);
    mesh_select_linked_pick(&g, SELECT_FACE, g.face_count - 1, false, true);
    CHECK(mesh_selected_vert_count(&g) == 8, "L numa face do cubo: o cubo (%u)", mesh_selected_vert_count(&g));
    mesh_select_linked_pick(&g, SELECT_VERTEX, g.vert_count - 1, true, true);
    CHECK(mesh_selected_vert_count(&g) == 0, "Shift+L desmarca");
    // A seam across the grid: column 5 of vertices
    for (uint32_t e = 0; e < g.edge_count; e++) {
        uint32_t a = g.edges[e][0], b = g.edges[e][1];
        if (a < grid_verts && b < grid_verts && a % 11 == 5 && b % 11 == 5) g.eflag[e] |= MESH_EDGE_SEAM;
    }
    mesh_select_all(&g, false);
    mesh_select_linked_pick(&g, SELECT_FACE, 0, false, true);
    CHECK(mesh_selected_vert_count(&g) == 6 * 11, "L com seam: um lado da grade (%u)", mesh_selected_vert_count(&g));
    mesh_select_all(&g, false);
    mesh_select_linked_pick(&g, SELECT_FACE, 0, false, false);
    CHECK(mesh_selected_vert_count(&g) == grid_verts, "L sem delimitar: a grade inteira (%u)", mesh_selected_vert_count(&g));
    mesh_free(&g);
}

static void test_editperf_all(void) {
    test_partial_updates();
    test_undo_snapshots();
    test_selection();
}

static int test_editperf_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-edit") == 0) return bench_edit(argc, argv);
    if (strcmp(argv[1], "edit-scene") == 0 && argc > 2) return make_edit_scene(argc, argv);
    test_editperf_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
