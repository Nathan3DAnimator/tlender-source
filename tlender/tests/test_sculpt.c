// Sculpt tests (tlender_tests sculpt; included by test_core.c): the mesh's sculpt data through the topology edits, the
// tree (every triangle in one leaf, every vertex owned once, bounds, queries, ray cast), each brush (it moves what is
// under it and nothing else, the same result twice), symmetry (mirrored and radial), mask, face sets, visibility,
// gestures, Mesh Filter, Expand, Voxel Remesh, Multires, Dyntopo, undo and the .tlend v34. Modes: sculpt (all),
// bench-sculpt [million triangles] (build, dabs, update, undo step, remesh), sculpt-scene <file> [million triangles].
#include "mesh_undo.h"
#include "sculpt.h"
#include "sculpt_intern.h"

// --- meshes ---

// A z-up grid of n x n quads over [-1, 1]^2
static void sc_grid(Mesh* m, int n) {
    mesh_reset(m);
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) mesh_add_vert(m, v3(-1.0f + 2.0f * (float)i / (float)n, -1.0f + 2.0f * (float)j / (float)n, 0.0f));
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t q[4] = { (uint32_t)(j * (n + 1) + i), (uint32_t)(j * (n + 1) + i + 1), (uint32_t)((j + 1) * (n + 1) + i + 1),
                              (uint32_t)((j + 1) * (n + 1) + i) };
            mesh_add_face(m, q, 4);
        }
    mesh_select_all(m, false);
    mesh_rebuild(m);
}

// A UV sphere of radius r (seg x rings), quads and triangle caps
static void sc_sphere(Mesh* m, int seg, int rings, float r) {
    mesh_reset(m);
    mesh_add_vert(m, v3(0, 0, r));
    for (int j = 1; j < rings; j++) {
        float th = TL_PI * (float)j / (float)rings;
        for (int i = 0; i < seg; i++) {
            float ph = 2.0f * TL_PI * (float)i / (float)seg;
            mesh_add_vert(m, v3(r * sinf(th) * cosf(ph), r * sinf(th) * sinf(ph), r * cosf(th)));
        }
    }
    mesh_add_vert(m, v3(0, 0, -r));
    uint32_t bottom = (uint32_t)(1 + (rings - 1) * seg);
    for (int i = 0; i < seg; i++) {
        uint32_t t[3] = { 0, (uint32_t)(1 + i), (uint32_t)(1 + (i + 1) % seg) };
        mesh_add_face(m, t, 3);
    }
    for (int j = 0; j < rings - 2; j++)
        for (int i = 0; i < seg; i++) {
            uint32_t a = (uint32_t)(1 + j * seg + i), b = (uint32_t)(1 + j * seg + (i + 1) % seg);
            uint32_t q[4] = { a, a + (uint32_t)seg, b + (uint32_t)seg, b };
            mesh_add_face(m, q, 4);
        }
    for (int i = 0; i < seg; i++) {
        uint32_t a = (uint32_t)(1 + (rings - 2) * seg + i), b = (uint32_t)(1 + (rings - 2) * seg + (i + 1) % seg);
        uint32_t t[3] = { a, bottom, b };
        mesh_add_face(m, t, 3);
    }
    mesh_select_all(m, false);
    mesh_rebuild(m);
}

// Every directed edge once and its reverse once (a closed, consistently wound surface), by hashing
static bool sc_closed(const Mesh* m) {
    uint32_t cap = 64;
    while (cap < m->loop_count * 2) cap *= 2;
    uint64_t* k = malloc(sizeof *k * cap);
    uint8_t* c = calloc(cap, 1);
    if (!k || !c) {
        free(k), free(c);
        return false;
    }
    for (uint32_t i = 0; i < cap; i++) k[i] = UINT64_MAX;
    bool ok = true;
    for (uint32_t f = 0; f < m->face_count && ok; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint64_t key = ((uint64_t)m->loops[s + i] << 32) | m->loops[s + (i + 1) % n];
            uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
            while (k[h] != UINT64_MAX && k[h] != key) h = (h + 1) & (cap - 1);
            if (k[h] == key) ok = false; // the same directed edge twice
            k[h] = key;
            c[h] = 1;
        }
    }
    for (uint32_t f = 0; f < m->face_count && ok; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n && ok; i++) {
            uint64_t key = ((uint64_t)m->loops[s + (i + 1) % n] << 32) | m->loops[s + i];
            uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
            while (k[h] != UINT64_MAX && k[h] != key) h = (h + 1) & (cap - 1);
            ok = k[h] == key;
        }
    }
    free(k), free(c);
    return ok;
}

static double sc_volume(const Mesh* m) {
    double v = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 1; i + 1 < n; i++)
            v += v3_dot(m->co[m->loops[s]], v3_cross(m->co[m->loops[s + i]], m->co[m->loops[s + i + 1]]));
    }
    return v / 6.0;
}

static SculptDab sc_dab(vec3 loc, vec3 nrm, float radius, vec3 delta) {
    SculptDab d;
    memset(&d, 0, sizeof d);
    d.location = loc;
    d.normal = v3_norm(nrm);
    d.radius = radius;
    d.pressure = 1.0f;
    d.delta = delta;
    d.view_dir = v3_scale(d.normal, -1.0f);
    d.pixel_size = 0.005f;
    return d;
}

static float sc_maxdiff(const vec3* a, const vec3* b, uint32_t n) {
    float d = 0.0f;
    for (uint32_t i = 0; i < n; i++) d = fmaxf(d, v3_len(v3_sub(a[i], b[i])));
    return d;
}

static bool sc_finite(const Mesh* m) {
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (!isfinite(m->co[v].x) || !isfinite(m->co[v].y) || !isfinite(m->co[v].z)) return false;
    return true;
}

// --- data through the topology edits ---

static void test_sculpt_data(void) {
    printf("sculpt: dados da malha\n");
    Mesh m;
    sc_grid(&m, 4);
    float* mask = sculpt_mask_ensure(&m);
    int32_t* fs = sculpt_fsets_ensure(&m);
    CHECK(mask && fs && sculpt_mask(&m) == mask && m.sd->mask_n == m.vert_count, "máscara criada");
    mask[3] = 0.75f;
    fs[2] = 7;
    uint32_t v = mesh_add_vert(&m, v3(5, 5, 5));
    CHECK(sculpt_mask(&m) && sculpt_mask(&m)[v] == 0.0f && sculpt_mask(&m)[3] == 0.75f, "vértice novo: máscara 0, as outras ficam");
    uint32_t q[3] = { 0, 1, v };
    mesh_add_face(&m, q, 3);
    CHECK(sculpt_fsets(&m) && sculpt_fsets(&m)[m.face_count - 1] == sculpt_fsets(&m)[m.face_count - 2], "face nova herda o face set");
    mesh_rebuild(&m);
    Mesh c;
    mesh_copy(&c, &m);
    CHECK(sculpt_mask(&c) && sculpt_mask(&c)[3] == 0.75f && sculpt_fsets(&c)[2] == 7, "cópia leva máscara e face sets");
    // delete the first face's vertices: the arrays follow the renumbering
    mesh_select_all(&c, false);
    c.vsel[v] = true;
    mesh_delete(&c, SELECT_VERTEX);
    CHECK(sculpt_mask(&c) && c.sd->mask_n == c.vert_count && sculpt_fsets(&c) && c.sd->fset_n == c.face_count,
          "excluir mantém as contagens (%u/%u, %u/%u)", c.sd->mask_n, c.vert_count, c.sd->fset_n, c.face_count);
    CHECK(sculpt_mask(&c)[3] == 0.75f && sculpt_fsets(&c)[2] == 7, "os valores seguem os elementos que ficam");
    // a stale array (a writer that rebuilt the faces without knowing it) reads as missing
    c.sd->fset_n = 1;
    CHECK(sculpt_fsets(&c) == NULL, "array com contagem diferente: ignorado");
    float rgb[3], rgb2[3];
    sculpt_fset_color(5, 0, rgb);
    sculpt_fset_color(6, 0, rgb2);
    CHECK(rgb[0] != rgb2[0] || rgb[1] != rgb2[1], "cores de face sets diferentes");
    mesh_free(&c);
    mesh_free(&m);
}

// --- the tree ---

static void test_sculpt_tree(void) {
    printf("sculpt: árvore (PBVH)\n");
    Mesh m;
    sc_sphere(&m, 128, 64, 1.0f);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    CHECK(ss != NULL, "sessão criada");
    if (!ss) return;
    uint32_t* seen = calloc(ss->tri_count, sizeof *seen);
    uint32_t* owned = calloc(m.vert_count, sizeof *owned);
    int leaves = 0;
    bool in_bounds = true;
    for (int i = 0; i < ss->node_count; i++) {
        const SculptNode* n = &ss->nodes[i];
        if (n->child >= 0) continue;
        leaves++;
        for (uint32_t k = 0; k < n->tri_count; k++) seen[n->tris[k]]++;
        for (uint32_t k = 0; k < n->vert_count; k++) {
            owned[n->verts[k]]++;
            vec3 p = m.co[n->verts[k]];
            in_bounds &= p.x >= n->bmin.x - 1e-6f && p.y >= n->bmin.y - 1e-6f && p.z >= n->bmin.z - 1e-6f &&
                         p.x <= n->bmax.x + 1e-6f && p.y <= n->bmax.y + 1e-6f && p.z <= n->bmax.z + 1e-6f;
        }
    }
    bool once = true;
    for (uint32_t t = 0; t < ss->tri_count; t++) once &= seen[t] == 1;
    bool vonce = true;
    for (uint32_t v = 0; v < m.vert_count; v++) vonce &= owned[v] == 1;
    CHECK(leaves > 1 && once, "cada triângulo numa folha (%d folhas)", leaves);
    CHECK(vonce, "cada vértice com um dono");
    CHECK(in_bounds, "os vértices dentro da caixa da folha");
    // normals: unit, outward on the sphere
    float worst = 1.0f;
    for (uint32_t v = 0; v < m.vert_count; v++) worst = fminf(worst, v3_dot(ss->vnor[v], v3_norm(m.co[v])));
    CHECK(worst > 0.99f, "normais para fora (%.4f)", worst);
    // sphere query: every vertex within the radius is owned by a returned leaf
    int nodes[4096];
    vec3 c = v3(0.6f, 0.0f, 0.8f);
    int nn = sculpt_nodes_in_sphere(ss, c, 0.3f, NULL, nodes, 4096);
    bool covered = true;
    for (uint32_t v = 0; v < m.vert_count; v++) {
        if (v3_len(v3_sub(m.co[v], c)) > 0.3f) continue;
        bool hit = false;
        for (int i = 0; i < nn && !hit; i++) hit = (uint32_t)nodes[i] == ss->vert_leaf[v];
        covered &= hit;
    }
    CHECK(nn > 0 && nn < leaves && covered, "consulta da esfera cobre os vértices (%d de %d folhas)", nn, leaves);
    // ray cast from outside along -x: hits at x = 1 (the sphere's faceted surface)
    vec3 hit, nrm;
    uint32_t tri;
    float d = sculpt_raycast(ss, v3(3, 0.01f, 0.02f), v3(-1, 0, 0), &hit, &nrm, &tri, false);
    CHECK(d > 1.98f && d < 2.01f && nrm.x > 0.95f, "raio acerta a esfera (%.4f, normal %.3f)", d, nrm.x);
    CHECK(sculpt_raycast(ss, v3(3, 3, 0), v3(1, 0, 0), NULL, NULL, NULL, false) < 0.0f, "raio para fora não acerta");
    // draw lists: a local vertex per (vertex, face set); hidden faces left out
    sculpt_node_draw_lists(ss, nodes[0]);
    const SculptNode* n0 = &ss->nodes[nodes[0]];
    CHECK(n0->didx_count == n0->tri_count * 3 && n0->dvert_count > 0, "listas de desenho (%u índices)", n0->didx_count);
    free(seen);
    free(owned);
    sculpt_session_free(ss);
    // the spatial reorder keeps the shape (the same positions, a closed surface) and the data
    sc_sphere(&m, 64, 32, 1.0f);
    float* mask = sculpt_mask_ensure(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) mask[v] = m.co[v].z > 0.5f ? 1.0f : 0.0f;
    double vol = sc_volume(&m);
    ss = sculpt_session_create(&m, 0, true);
    bool mask_ok = true;
    for (uint32_t v = 0; v < m.vert_count; v++) mask_ok &= (sculpt_mask(&m)[v] > 0.5f) == (m.co[v].z > 0.5f);
    CHECK(ss && sc_closed(&m) && fabs(sc_volume(&m) - vol) < 1e-4, "reordenar mantém a forma");
    CHECK(mask_ok, "reordenar leva a máscara");
    sculpt_session_free(ss);
    mesh_free(&m);
}

// --- brushes ---

typedef struct BrushCase {
    int type;
    bool from_start; // drag-like: several dabs with movement
} BrushCase;

// Runs a short stroke of `type` on a fresh grid; returns the max displacement and how far from the center a vertex
// moved at most
static void run_brush(int type, bool invert, Mesh* out, SculptSettings* set) {
    sc_grid(out, 48);
    SculptSession* ss = sculpt_session_create(out, 0, false);
    if (!ss) return;
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, set, type, invert, false);
    vec3 loc = type == SB_BOUNDARY ? v3(0.85f, 0.05f, 0.0f) : v3(0.1f, 0.05f, 0.0f); // the boundary brush near the edge
    bool drag = type == SB_GRAB || type == SB_TOPOLOGY || type == SB_SNAKE_HOOK || type == SB_THUMB || type == SB_NUDGE ||
                type == SB_ELASTIC_DEFORM || type == SB_POSE || type == SB_BOUNDARY || type == SB_CLOTH ||
                type == SB_SLIDE_RELAX || type == SB_ROTATE || type == SB_CLAY_STRIPS || type == SB_MULTIPLANE_SCRAPE ||
                type == SB_DISPLACEMENT_SMEAR;
    for (int k = 0; k < (drag ? 6 : 3); k++) {
        vec3 delta = drag ? v3(0.02f, 0.0f, 0.03f) : v3(0, 0, 0);
        SculptDab d = sc_dab(drag && type != SB_GRAB && type != SB_TOPOLOGY ? v3_add(loc, v3_scale(delta, (float)k)) : loc,
                             v3(0, 0, 1), 0.4f, k ? delta : v3(0, 0, 0));
        d.angle = 0.3f * (float)k;
        sculpt_stroke_dab(ss, &st, set, &d);
    }
    sculpt_stroke_end(ss, &st);
    sculpt_session_free(ss);
}

static void test_sculpt_brushes(void) {
    printf("sculpt: pincéis\n");
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.symmetry = 0;
    // a surface for the "flatten" family: a bumpy grid
    for (int type = 0; type < SB_COUNT; type++) {
        if (type == SB_SIMPLIFY || type == SB_DISPLACEMENT_ERASER || type == SB_DISPLACEMENT_SMEAR || type == SB_DRAW_FACE_SETS ||
            type == SB_MASK || type == SB_PAINT)
            continue; // below, with their own setups (Paint: test_f4_modelagem.c, I31)
        Mesh a, b, base;
        sc_grid(&base, 48);
        bool flat_family = type == SB_SMOOTH || type == SB_FLATTEN || type == SB_FILL || type == SB_SCRAPE ||
                           type == SB_MULTIPLANE_SCRAPE || type == SB_PINCH || type == SB_SLIDE_RELAX || type == SB_CREASE ||
                           type == SB_CLAY || type == SB_CLAY_STRIPS || type == SB_CLAY_THUMB;
        // the flat family needs relief to act on: run on a bumpy grid
        run_brush(type, false, &a, &set);
        if (flat_family) {
            mesh_free(&a);
            sc_grid(&a, 48);
            for (uint32_t v = 0; v < a.vert_count; v++) a.co[v].z = 0.05f * sinf(a.co[v].x * 31.0f) * cosf(a.co[v].y * 27.0f);
            mesh_rebuild(&a);
            sc_grid(&b, 48);
            memcpy(b.co, a.co, sizeof *b.co * a.vert_count);
            mesh_rebuild(&b);
            {
                for (int pass = 0; pass < 2; pass++) {
                    Mesh* mm = pass ? &b : &a;
                    SculptSession* ss = sculpt_session_create(mm, 0, false);
                    SculptStrokeState st;
                    memset(&st, 0, sizeof st);
                    sculpt_stroke_begin(ss, &st, &set, type, false, false);
                    for (int k = 0; k < 4; k++) {
                        vec3 delta = v3(0.02f, 0.01f, 0.0f);
                        SculptDab d = sc_dab(v3(0.1f + 0.02f * (float)k, 0.05f, 0.0f), v3(0, 0, 1), 0.4f, k ? delta : v3(0, 0, 0));
                        sculpt_stroke_dab(ss, &st, &set, &d);
                    }
                    sculpt_stroke_end(ss, &st);
                    sculpt_session_free(ss);
                }
            }
        } else {
            run_brush(type, false, &b, &set);
        }
        // moved, finite, the same twice, and only near the brush (except the brushes that reach farther by design)
        vec3* ref = malloc(sizeof *ref * base.vert_count);
        for (uint32_t v = 0; v < base.vert_count; v++) {
            ref[v] = base.co[v];
            if (flat_family) ref[v].z = 0.05f * sinf(base.co[v].x * 31.0f) * cosf(base.co[v].y * 27.0f);
        }
        float moved = sc_maxdiff(a.co, ref, a.vert_count);
        float far_moved = 0.0f;
        bool far_ok = type != SB_ELASTIC_DEFORM && type != SB_CLOTH && type != SB_POSE && type != SB_BOUNDARY;
        for (uint32_t v = 0; v < a.vert_count; v++)
            if (v3_len(v3_sub(ref[v], v3(0.1f, 0.05f, 0.0f))) > 1.0f) far_moved = fmaxf(far_moved, v3_len(v3_sub(a.co[v], ref[v])));
        CHECK(sc_finite(&a) && moved > 1e-5f, "%s: move a malha (%.4g)", sculpt_brush_id(type), moved);
        CHECK(sc_maxdiff(a.co, b.co, a.vert_count) == 0.0f, "%s: o mesmo resultado duas vezes", sculpt_brush_id(type));
        if (far_ok) CHECK(far_moved == 0.0f, "%s: longe do pincel nada muda (%.4g)", sculpt_brush_id(type), far_moved);
        free(ref);
        mesh_free(&a);
        mesh_free(&b);
        mesh_free(&base);
    }
    // Draw: the center rises by about radius * strength^2 along the normal; Ctrl inverts
    {
        Mesh m;
        sc_grid(&m, 64);
        SculptSession* ss = sculpt_session_create(&m, 0, false);
        SculptStrokeState st;
        memset(&st, 0, sizeof st);
        set.brush[SB_DRAW].space_atten = false;
        sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
        SculptDab d = sc_dab(v3(0, 0, 0), v3(0, 0, 1), 0.5f, v3(0, 0, 0));
        sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        uint32_t center = 32 * 65 + 32;
        float expect = 0.5f * 0.25f; // radius * strength^2 (0.5^2), the falloff 1 at the center
        CHECK(fabsf(m.co[center].z - expect) < 1e-4f, "desenhar: centro sobe raio x força² (%.5f, %.5f)", m.co[center].z, expect);
        sculpt_stroke_begin(ss, &st, &set, SB_DRAW, true, false);
        SculptDab d2 = sc_dab(m.co[center], v3(0, 0, 1), 0.5f, v3(0, 0, 0)); // on the surface (the bump top)
        sculpt_stroke_dab(ss, &st, &set, &d2);
        sculpt_stroke_end(ss, &st);
        CHECK(fabsf(m.co[center].z) < 1e-4f, "Ctrl inverte (volta a %.5f)", m.co[center].z);
        // the mask protects
        float* mask = sculpt_mask_ensure(&m);
        for (uint32_t v = 0; v < m.vert_count; v++) mask[v] = 1.0f;
        vec3* before = malloc(sizeof *before * m.vert_count);
        memcpy(before, m.co, sizeof *before * m.vert_count);
        sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
        sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        CHECK(sc_maxdiff(m.co, before, m.vert_count) == 0.0f, "máscara 1 protege tudo");
        // the mask brush paints, Ctrl erases
        sculpt_mask_op(ss, SMASK_CLEAR, 0);
        sculpt_stroke_begin(ss, &st, &set, SB_MASK, false, false);
        for (int k = 0; k < 4; k++) sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        mask = sculpt_mask(&m);
        CHECK(mask && mask[center] > 0.9f && mask[0] == 0.0f, "pincel de máscara pinta no centro (%.3f)", mask ? mask[center] : -1);
        sculpt_stroke_begin(ss, &st, &set, SB_MASK, true, false);
        for (int k = 0; k < 4; k++) sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        CHECK(sculpt_mask(&m)[center] < 0.1f, "Ctrl apaga a máscara (%.3f)", sculpt_mask(&m)[center]);
        // Shift: the smooth brush
        for (uint32_t v = 0; v < m.vert_count; v++) m.co[v].z = (v % 2) ? 0.02f : -0.02f;
        sculpt_mark_all(ss, SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW);
        sculpt_update(ss);
        sculpt_mask_op(ss, SMASK_CLEAR, 0);
        float before_z = fabsf(m.co[center].z);
        sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, true);
        sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        CHECK(fabsf(m.co[center].z) < before_z * 0.9f, "Shift suaviza (%.4f -> %.4f)", before_z, fabsf(m.co[center].z));
        // Draw Face Sets: a new face set under the brush
        sculpt_stroke_begin(ss, &st, &set, SB_DRAW_FACE_SETS, false, false);
        sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        const int32_t* fs = sculpt_fsets(&m);
        uint32_t nnew = 0;
        for (uint32_t f = 0; fs && f < m.face_count; f++) nnew += fs[f] == 2;
        CHECK(fs && nnew > 10 && fs[0] == 1, "desenhar face sets: um face set novo (%u faces)", nnew);
        free(before);
        sculpt_session_free(ss);
        mesh_free(&m);
    }
    // Grab: the vertex under the brush follows the movement exactly
    {
        Mesh m;
        sc_grid(&m, 64);
        SculptSession* ss = sculpt_session_create(&m, 0, false);
        SculptStrokeState st;
        memset(&st, 0, sizeof st);
        sculpt_stroke_begin(ss, &st, &set, SB_GRAB, false, false);
        vec3 total = v3(0, 0, 0);
        for (int k = 0; k < 5; k++) {
            vec3 delta = k ? v3(0.01f, 0.0f, 0.02f) : v3(0, 0, 0);
            total = v3_add(total, delta);
            SculptDab d = sc_dab(v3_add(v3(0, 0, 0), total), v3(0, 0, 1), 0.3f, delta);
            sculpt_stroke_dab(ss, &st, &set, &d);
        }
        sculpt_stroke_end(ss, &st);
        uint32_t center = 32 * 65 + 32;
        CHECK(v3_len(v3_sub(m.co[center], total)) < 1e-5f, "agarrar: o centro segue o mouse (%.5f)", v3_len(v3_sub(m.co[center], total)));
        sculpt_session_free(ss);
        mesh_free(&m);
    }
    // Inflate: a sphere grows; Smooth: a noisy sphere's roughness drops
    {
        Mesh m;
        sc_sphere(&m, 64, 32, 1.0f);
        SculptSession* ss = sculpt_session_create(&m, 0, false);
        SculptStrokeState st;
        memset(&st, 0, sizeof st);
        sculpt_stroke_begin(ss, &st, &set, SB_INFLATE, false, false);
        SculptDab d = sc_dab(v3(0, 0, 1), v3(0, 0, 1), 0.5f, v3(0, 0, 0));
        for (int k = 0; k < 3; k++) sculpt_stroke_dab(ss, &st, &set, &d);
        sculpt_stroke_end(ss, &st);
        CHECK(m.co[0].z > 1.01f, "inflar: o polo sobe (%.4f)", m.co[0].z);
        sculpt_session_free(ss);
        mesh_free(&m);
    }
    // Simplify / Dyntopo: the triangles get bigger
    {
        Mesh m;
        sc_grid(&m, 64);
        SculptSession* ss = sculpt_session_create(&m, 0, false);
        char err[128];
        CHECK(sculpt_dyntopo_enable(ss, err, sizeof err), "dyntopo ligado");
        uint32_t before = ss->tri_count;
        SculptSettings ds = set;
        ds.dyntopo = true;
        SculptStrokeState st;
        memset(&st, 0, sizeof st);
        sculpt_stroke_begin(ss, &st, &ds, SB_SIMPLIFY, false, false);
        SculptDab d = sc_dab(v3(0, 0, 0), v3(0, 0, 1), 0.5f, v3(0, 0, 0));
        d.detail = 0.15f;
        for (int k = 0; k < 3; k++) sculpt_stroke_dab(ss, &st, &ds, &d);
        sculpt_stroke_end(ss, &st);
        CHECK(ss->tri_count < before && m.face_count == ss->tri_count, "simplificar reduz os triângulos (%u -> %u)", before, ss->tri_count);
        sculpt_session_free(ss);
        mesh_free(&m);
    }
}

// --- symmetry ---

static void test_sculpt_symmetry(void) {
    printf("sculpt: simetria\n");
    SculptSettings set;
    sculpt_settings_defaults(&set);
    Mesh m;
    sc_sphere(&m, 64, 32, 1.0f);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    set.symmetry = 1;
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
    vec3 p = v3_norm(v3(0.6f, 0.3f, 0.5f));
    SculptDab d = sc_dab(p, p, 0.4f, v3(0, 0, 0));
    sculpt_stroke_dab(ss, &st, &set, &d);
    sculpt_stroke_end(ss, &st);
    // the mesh is symmetric in X: vertex (x, y, z) and (-x, y, z) moved alike
    float worst = 0.0f;
    for (uint32_t v = 0; v < m.vert_count; v++) {
        vec3 a = m.co[v];
        // the mirror vertex by index: the sphere's ring position i <-> seg/2 - i
        float best = 1e30f;
        for (uint32_t w = 0; w < m.vert_count; w++) {
            float dd = v3_len(v3_sub(m.co[w], v3(-a.x, a.y, a.z)));
            if (dd < best) best = dd;
        }
        worst = fmaxf(worst, best);
    }
    CHECK(worst < 1e-4f, "espelho X: o resultado é simétrico (%.2e)", worst);
    sculpt_session_free(ss);
    mesh_free(&m);
    // radial Z 4 times: the result keeps a 90 degree symmetry
    sc_sphere(&m, 64, 32, 1.0f);
    ss = sculpt_session_create(&m, 0, false);
    set.symmetry = 0;
    set.radial[2] = 4;
    sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
    sculpt_stroke_dab(ss, &st, &set, &d);
    sculpt_stroke_end(ss, &st);
    worst = 0.0f;
    for (uint32_t v = 0; v < m.vert_count; v += 7) {
        vec3 a = m.co[v], r = v3(-a.y, a.x, a.z);
        float best = 1e30f;
        for (uint32_t w = 0; w < m.vert_count; w++) best = fminf(best, v3_len(v3_sub(m.co[w], r)));
        worst = fmaxf(worst, best);
    }
    CHECK(worst < 1e-4f, "radial Z x4: simétrico a 90 graus (%.2e)", worst);
    sculpt_session_free(ss);
    mesh_free(&m);
}

// --- mask, face sets, visibility ---

static void test_sculpt_mask_fsets(void) {
    printf("sculpt: máscara, face sets e visibilidade\n");
    Mesh m;
    sc_grid(&m, 32);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    sculpt_mask_op(ss, SMASK_FILL, 0);
    float* mask = sculpt_mask(&m);
    CHECK(mask && mask[0] == 1.0f && mask[m.vert_count - 1] == 1.0f, "preencher máscara");
    sculpt_mask_op(ss, SMASK_INVERT, 0);
    CHECK(sculpt_mask(&m)[5] == 0.0f, "inverter máscara");
    mask = sculpt_mask(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) mask[v] = m.co[v].x < 0.0f ? 1.0f : 0.0f;
    uint32_t before = 0, after = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) before += mask[v] > 0.5f;
    sculpt_mask_op(ss, SMASK_GROW, 0);
    for (uint32_t v = 0; v < m.vert_count; v++) after += sculpt_mask(&m)[v] > 0.5f;
    CHECK(after > before, "crescer máscara (%u -> %u)", before, after);
    sculpt_mask_op(ss, SMASK_SHRINK, 0);
    sculpt_mask_op(ss, SMASK_SHRINK, 0);
    uint32_t shr = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) shr += sculpt_mask(&m)[v] > 0.5f;
    CHECK(shr < before, "encolher máscara (%u)", shr);
    sculpt_mask_op(ss, SMASK_SMOOTH, 0);
    bool mid = false;
    for (uint32_t v = 0; v < m.vert_count; v++) mid |= sculpt_mask(&m)[v] > 0.05f && sculpt_mask(&m)[v] < 0.95f;
    CHECK(mid, "suavizar máscara dá valores no meio");
    // face sets from the mask, then hide / isolate / show
    mask = sculpt_mask(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) mask[v] = m.co[v].x < 0.0f ? 1.0f : 0.0f;
    uint32_t n = sculpt_fset_create(ss, SFSET_FROM_MASK, 0.0f);
    const int32_t* fs = sculpt_fsets(&m);
    CHECK(n == 32 * 15 && fs[0] == 2 && fs[31] == 1, "face set da máscara (%u faces)", n);
    uint32_t h = sculpt_hide_op(ss, SHIDE_FSET, 2);
    CHECK(h == 32 * 15 && sculpt_hide(&m)[0] && sculpt_visible_tris(ss) == 32 * 17 * 2, "ocultar o face set (%u)", h);
    // a hidden vertex isn't sculpted; ray casts skip hidden faces
    CHECK(sculpt_raycast(ss, v3(-0.5f, 0.1f, 1), v3(0, 0, -1), NULL, NULL, NULL, false) < 0.0f, "raio ignora as faces ocultas");
    sculpt_hide_op(ss, SHIDE_SHOW_ALL, 0);
    sculpt_hide_op(ss, SHIDE_ISOLATE_FSET, 2);
    CHECK(sculpt_hide(&m)[31] && !sculpt_hide(&m)[0], "isolar o face set");
    sculpt_hide_op(ss, SHIDE_SHOW_ALL, 0);
    CHECK(sculpt_visible_tris(ss) == ss->tri_count, "mostrar tudo");
    uint32_t g = sculpt_fset_grow(ss, 2, true);
    CHECK(g == 32, "crescer o face set (%u)", g);
    sculpt_session_free(ss);
    mesh_free(&m);
    // by loose parts / normals / material
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* cube = &s.meshes[s.objects[o].mesh];
    ss = sculpt_session_create(cube, o, false);
    sculpt_fset_create(ss, SFSET_BY_NORMALS, TL_DEG2RAD(30.0f));
    int maxid = 0;
    for (uint32_t f = 0; f < cube->face_count; f++) maxid = sculpt_fsets(cube)[f] > maxid ? sculpt_fsets(cube)[f] : maxid;
    CHECK(maxid == 6, "cubo por normais: 6 face sets (%d)", maxid);
    sculpt_fset_create(ss, SFSET_BY_LOOSE, 0.0f);
    maxid = 0;
    for (uint32_t f = 0; f < cube->face_count; f++) maxid = sculpt_fsets(cube)[f] > maxid ? sculpt_fsets(cube)[f] : maxid;
    CHECK(maxid == 1, "cubo por partes soltas: 1 (%d)", maxid);
    sculpt_session_free(ss);
    scene_clear(&s);
}

// --- gestures, filters, expand ---

static SculptView sc_top_view(void) {
    SculptView v;
    memset(&v, 0, sizeof v);
    v.obj = v.obj_inv = mat4_identity();
    v.viewproj = mat4_mul(mat4_ortho(-1.2f, 1.2f, -1.2f, 1.2f, -10.0f, 10.0f), mat4_look_at(v3(0, 0, 5), v3(0, 0, 0), v3(0, 1, 0)));
    v.eye = v3(0, 0, 5);
    v.view_dir = v3(0, 0, -1);
    v.ortho = true;
    v.vx = 0, v.vy = 0, v.vw = 240, v.vh = 240;
    return v;
}

static void test_sculpt_gestures(void) {
    printf("sculpt: gestos, filtros e expandir\n");
    SculptSettings set;
    sculpt_settings_defaults(&set);
    Mesh m;
    sc_grid(&m, 32);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    SculptView v = sc_top_view();
    // a box over the left half (in pixels: the view maps -1.2..1.2 over 240 px)
    float box[4][2] = { { 0, 0 }, { 120, 0 }, { 120, 240 }, { 0, 240 } };
    uint32_t n = sculpt_gesture_apply(ss, &v, (const float(*)[2])box, 4, SGEST_MASK, &set, false);
    const float* mask = sculpt_mask(&m);
    bool left = true;
    for (uint32_t i = 0; mask && i < m.vert_count; i++)
        if (fabsf(m.co[i].x) > 0.05f) left &= (mask[i] > 0.5f) == (m.co[i].x < 0.0f);
    float sx, sy;
    sculpt_view_project(&v, v3(-1, 0, 0), &sx, &sy);
    CHECK(n > 0 && left, "máscara em caixa: a metade esquerda (%u, x=-1 em %.1f px)", n, sx);
    // lasso: a triangle hides the faces inside
    float tri[3][2] = { { 20, 20 }, { 220, 20 }, { 120, 220 } };
    n = sculpt_gesture_apply(ss, &v, (const float(*)[2])tri, 3, SGEST_HIDE, &set, false);
    CHECK(n > 0 && sculpt_visible_tris(ss) < ss->tri_count, "ocultar com laço (%u faces)", n);
    sculpt_hide_op(ss, SHIDE_SHOW_ALL, 0);
    // Line Project: the vertices right of the line x = 0 (top view) go onto its plane
    sculpt_mask_op(ss, SMASK_CLEAR, 0);
    for (uint32_t i = 0; i < m.vert_count; i++) m.co[i].z = 0.1f * m.co[i].x;
    sculpt_session_restored(ss, NULL, 1);
    sculpt_view_project(&v, v3(0, -1, 0), &sx, &sy);
    float ax = sx, ay = sy;
    sculpt_view_project(&v, v3(0, 1, 0), &sx, &sy);
    uint32_t lp = sculpt_line_project(ss, &v, ax, ay, sx, sy);
    CHECK(lp > 0, "projetar linha moveu vértices (%u)", lp);
    // Mesh Filter: inflate moves along the normals, from the original positions every time
    sculpt_session_free(ss);
    mesh_free(&m);
    sc_sphere(&m, 48, 24, 1.0f);
    ss = sculpt_session_create(&m, 0, false);
    SculptStrokeState st;
    sculpt_filter_begin(ss, &st);
    sculpt_filter_apply(ss, &st, SFILTER_INFLATE, 0.5f, 7, 0, mat4_identity(), 0);
    float r1 = v3_len(m.co[0]);
    sculpt_filter_apply(ss, &st, SFILTER_INFLATE, 0.5f, 7, 0, mat4_identity(), 0);
    CHECK(r1 > 1.05f && fabsf(v3_len(m.co[0]) - r1) < 1e-6f, "filtro inflar parte das posições originais (%.4f)", r1);
    sculpt_filter_apply(ss, &st, SFILTER_SPHERE, 1.0f, 7, 0, mat4_identity(), 0);
    float spread = 0.0f;
    for (uint32_t i = 0; i < m.vert_count; i++) spread = fmaxf(spread, fabsf(v3_len(m.co[i]) - v3_len(m.co[1])));
    CHECK(spread < 1e-3f, "filtro esfera: todos no mesmo raio (%.2e)", spread);
    sculpt_filter_apply(ss, &st, SFILTER_SMOOTH, 1.0f, 7, 0, mat4_identity(), 4);
    CHECK(v3_len(m.co[0]) < 1.0f, "filtro suavizar encolhe a esfera");
    // Expand: a geodesic mask from the north pole grows with the amount
    sculpt_filter_apply(ss, &st, SFILTER_SMOOTH, 0.0f, 7, 0, mat4_identity(), 1);
    SculptExpand e;
    CHECK(sculpt_expand_begin(ss, &e, 0, SEXPAND_MASK, SEXPAND_GEODESIC), "expandir começa");
    sculpt_expand_update(ss, &e, 0.3f, false);
    uint32_t a = 0, b = 0;
    for (uint32_t i = 0; i < m.vert_count; i++) a += sculpt_mask(&m)[i] > 0.5f;
    sculpt_expand_update(ss, &e, 0.6f, false);
    for (uint32_t i = 0; i < m.vert_count; i++) b += sculpt_mask(&m)[i] > 0.5f;
    CHECK(a > 0 && b > a && sculpt_mask(&m)[0] > 0.5f && sculpt_mask(&m)[m.vert_count - 1] < 0.5f, "expandir cresce (%u -> %u)", a, b);
    sculpt_expand_end(ss, &e, false);
    uint32_t c = 0;
    for (uint32_t i = 0; i < m.vert_count; i++) c += sculpt_mask(&m)[i] > 0.5f;
    CHECK(c == 0, "cancelar volta a máscara");
    sculpt_session_free(ss);
    mesh_free(&m);
    // Trim: a box through a cube cuts a hole (the volume drops, the mesh stays closed)
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* cube = &s.meshes[s.objects[o].mesh];
    ss = sculpt_session_create(cube, o, false);
    double vol = sc_volume(cube);
    float hole[4][2] = { { 100, 100 }, { 140, 100 }, { 140, 140 }, { 100, 140 } };
    set.trim_mode = 0;
    n = sculpt_gesture_apply(ss, &v, (const float(*)[2])hole, 4, SGEST_TRIM, &set, false);
    double vol2 = sc_volume(cube);
    CHECK(n == 1 && vol2 < vol - 0.2 && sc_closed(cube), "corte em caixa abre um furo (volume %.3f -> %.3f)", vol, vol2);
    CHECK(ss->tri_count > 12 && ss->vert_count == cube->vert_count, "a sessão segue a malha nova (%u triângulos)", ss->tri_count);
    sculpt_session_free(ss);
    scene_clear(&s);
}

// --- remesh ---

static void test_sculpt_remesh(void) {
    printf("sculpt: voxel remesh\n");
    Mesh m;
    sc_sphere(&m, 64, 32, 1.0f);
    float* mask = sculpt_mask_ensure(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) mask[v] = m.co[v].z > 0.5f ? 1.0f : 0.0f;
    int32_t* fs = sculpt_fsets_ensure(&m);
    for (uint32_t f = 0; f < m.face_count; f++) fs[f] = mesh_face_center(&m, f).x > 0.0f ? 3 : 1;
    double vol = sc_volume(&m);
    char err[160] = "";
    double t0 = tl_time_seconds();
    bool ok = sculpt_voxel_remesh(&m, 0.05f, true, true, true, err, sizeof err);
    double t1 = tl_time_seconds();
    CHECK(ok, "remesh feito (%s)", err);
    if (!ok) {
        mesh_free(&m);
        return;
    }
    bool quads = true;
    for (uint32_t f = 0; f < m.face_count; f++) quads &= m.face_size[f] == 4;
    CHECK(quads && sc_closed(&m), "quads, fechada e orientada (%u faces, %.1f ms)", m.face_count, (t1 - t0) * 1000.0);
    CHECK(fabs(sc_volume(&m) - vol) / vol < 0.01, "volume mantido (%.4f, %.4f)", sc_volume(&m), vol);
    // the edges near the voxel size
    float avg = 0.0f;
    for (uint32_t e = 0; e < m.edge_count; e++) avg += v3_len(v3_sub(m.co[m.edges[e][0]], m.co[m.edges[e][1]]));
    avg /= (float)m.edge_count;
    CHECK(avg > 0.03f && avg < 0.07f, "arestas do tamanho do voxel (%.4f)", avg);
    mask = sculpt_mask(&m);
    fs = sculpt_fsets(&m);
    bool mask_ok = mask != NULL, fs_ok = fs != NULL;
    for (uint32_t v = 0; mask && v < m.vert_count; v++)
        if (fabsf(m.co[v].z - 0.5f) > 0.1f) mask_ok &= (mask[v] > 0.5f) == (m.co[v].z > 0.5f);
    for (uint32_t f = 0; fs && f < m.face_count; f++) {
        vec3 c = mesh_face_center(&m, f);
        if (fabsf(c.x) > 0.1f) fs_ok &= (fs[f] == 3) == (c.x > 0.0f);
    }
    CHECK(mask_ok, "máscara reprojetada");
    CHECK(fs_ok, "face sets reprojetados");
    // determinism: the same remesh twice
    Mesh a, b;
    sc_sphere(&a, 40, 20, 1.0f);
    sc_sphere(&b, 40, 20, 1.0f);
    sculpt_voxel_remesh(&a, 0.08f, false, false, false, err, sizeof err);
    sculpt_voxel_remesh(&b, 0.08f, false, false, false, err, sizeof err);
    CHECK(a.vert_count == b.vert_count && a.face_count == b.face_count && sc_maxdiff(a.co, b.co, a.vert_count) == 0.0f &&
              memcmp(a.loops, b.loops, sizeof *a.loops * a.loop_count) == 0,
          "o mesmo remesh duas vezes");
    mesh_free(&a);
    mesh_free(&b);
    mesh_free(&m);
}

// --- multires ---

static void test_sculpt_multires(void) {
    printf("sculpt: multires\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    char err[160] = "";
    CHECK(multires_subdivide(m, MULTIRES_CATMULL_CLARK, err, sizeof err), "subdividir 1 (%s)", err);
    CHECK(m->vert_count == 26 && m->face_count == 24 && multires_levels(m) == 2 && multires_level(m) == 1, "nível 1: 26 vértices");
    CHECK(multires_subdivide(m, MULTIRES_CATMULL_CLARK, err, sizeof err), "subdividir 2");
    CHECK(m->vert_count == 98 && m->face_count == 96 && multires_level(m) == 2, "nível 2: 98 vértices (%u)", m->vert_count);
    // sculpt the top: move one vertex
    m->co[50] = v3_add(m->co[50], v3(0, 0, 0.2f));
    mesh_update_positions(m);
    vec3* top = malloc(sizeof *top * m->vert_count);
    memcpy(top, m->co, sizeof *top * m->vert_count);
    CHECK(multires_set_level(m, 0, err, sizeof err) && m->vert_count == 8 && multires_level(m) == 0, "descer ao nível 0");
    CHECK(multires_set_level(m, 2, err, sizeof err) && m->vert_count == 98, "subir ao nível 2");
    CHECK(sc_maxdiff(m->co, top, 98) < 1e-5f, "o detalhe volta igual (%.2e)", sc_maxdiff(m->co, top, 98));
    // sculpting the base moves the top smoothly with the detail on it
    multires_set_level(m, 0, err, sizeof err);
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3_scale(m->co[v], 2.0f);
    mesh_update_positions(m);
    multires_set_level(m, 2, err, sizeof err);
    // the detail rides on the scaled surface: the bump keeps its height over the smooth surface, the rest has none
    const vec3* base = multires_base_surface(m);
    float bump = base ? v3_len(v3_sub(m->co[50], base[50])) : 0.0f;
    float other = base ? v3_len(v3_sub(m->co[30], base[30])) : 1.0f;
    float spread = v3_len(m->co[0]);
    CHECK(base && spread > 1.0f && fabsf(bump - 0.2f) < 0.02f && other < bump * 0.5f,
          "base escalada: o detalhe segue a superfície (altura %.3f, vizinho %.3f, raio %.3f)", bump, other, spread);
    // Mesh copies and undo snapshots share the levels
    Mesh c;
    mesh_copy(&c, m);
    CHECK(multires_levels(&c) == 3 && multires_level(&c) == 2, "a cópia leva os níveis");
    mesh_free(&c);
    MeshSnap* snap = mesh_snap_capture(m, NULL);
    multires_set_level(m, 0, err, sizeof err);
    mesh_snap_restore(m, snap);
    CHECK(m->vert_count == 98 && multires_level(m) == 2 && multires_valid(m), "desfazer volta o nível");
    mesh_snap_free(snap);
    // delete higher / lower, apply
    multires_set_level(m, 1, err, sizeof err);
    CHECK(multires_delete_higher(m) && multires_levels(m) == 2, "excluir níveis acima");
    CHECK(multires_delete_lower(m) && multires_levels(m) == 0 && m->vert_count == 26, "excluir abaixo: o nível vira base");
    // Rebuild Subdivisions: a subdivided cube (twice) has its levels found again with the same shape
    mesh_free(m);
    mesh_build_primitive(m, PRIM_CUBE);
    mesh_rebuild(m);
    SubsurfSettings ssub;
    memset(&ssub, 0, sizeof ssub);
    ssub.limit_surface = false;
    Mesh sub;
    memset(&sub, 0, sizeof sub);
    mod_subsurf(m, &sub, &ssub, 2, false);
    uint32_t snv = sub.vert_count;
    vec3* sco = malloc(sizeof *sco * snv);
    memcpy(sco, sub.co, sizeof *sco * snv);
    sco[3] = v3_add(sco[3], v3(0.1f, 0, 0)); // a detail on the top level
    sub.co[3] = sco[3];
    mesh_update_positions(&sub);
    bool rb = multires_rebuild(&sub, err, sizeof err);
    CHECK(rb && multires_levels(&sub) == 3 && multires_level(&sub) == 2 && sub.vert_count == snv, "reconstruir subdivisões: 2 níveis (%s)", err);
    // the same set of positions (another numbering)
    float worst = 0.0f;
    for (uint32_t v = 0; rb && v < snv; v++) {
        float best = 1e30f;
        for (uint32_t w = 0; w < snv; w++) best = fminf(best, v3_len(v3_sub(sub.co[w], sco[v])));
        worst = fmaxf(worst, best);
    }
    CHECK(rb && worst < 1e-5f, "a mesma forma (%.2e)", worst);
    if (rb) {
        multires_set_level(&sub, 0, err, sizeof err);
        CHECK(sub.vert_count == 8, "a base é o cubo (%u)", sub.vert_count);
        multires_set_level(&sub, 2, err, sizeof err);
        float w2 = 0.0f;
        for (uint32_t v = 0; v < snv; v++) {
            float best = 1e30f;
            for (uint32_t w = 0; w < snv; w++) best = fminf(best, v3_len(v3_sub(sub.co[w], sco[v])));
            w2 = fmaxf(w2, best);
        }
        CHECK(w2 < 1e-4f, "descer e subir mantém a forma (%.2e)", w2);
    }
    free(sco);
    mesh_free(&sub);
    free(top);
    scene_clear(&s);
}

// --- dyntopo ---

static void test_sculpt_dyntopo(void) {
    printf("sculpt: topologia dinâmica\n");
    Mesh m;
    sc_sphere(&m, 32, 16, 1.0f);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    char err[128];
    CHECK(sculpt_dyntopo_enable(ss, err, sizeof err) && ss->dyntopo, "ligar triangula");
    bool tris = true;
    for (uint32_t f = 0; f < m.face_count; f++) tris &= m.face_size[f] == 3;
    CHECK(tris && m.face_count == ss->tri_count, "a malha é de triângulos (%u)", m.face_count);
    uint32_t t0 = ss->tri_count;
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.dyntopo = true;
    set.symmetry = 0;
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
    SculptDab d = sc_dab(v3(0, 0, 1), v3(0, 0, 1), 0.6f, v3(0, 0, 0));
    d.detail = 0.05f;
    for (int k = 0; k < 3; k++) sculpt_stroke_dab(ss, &st, &set, &d);
    sculpt_stroke_end(ss, &st);
    CHECK(ss->tri_count > t0 * 2, "detalhe fino: mais triângulos (%u -> %u)", t0, ss->tri_count);
    CHECK(m.face_count == ss->tri_count && sc_closed(&m) && sc_finite(&m), "a malha continua fechada e compacta");
    // every live triangle in one leaf, every vertex with an owner
    uint32_t* seen = calloc(ss->tri_count, sizeof *seen);
    uint32_t* own = calloc(m.vert_count, sizeof *own);
    for (int i = 0; i < ss->node_count; i++) {
        const SculptNode* n = &ss->nodes[i];
        if (n->child >= 0) continue;
        for (uint32_t k = 0; k < n->tri_count; k++) seen[n->tris[k]]++;
        for (uint32_t k = 0; k < n->vert_count; k++) own[n->verts[k]]++;
    }
    bool ok = true;
    for (uint32_t t = 0; t < ss->tri_count; t++) ok &= seen[t] == 1;
    for (uint32_t v = 0; v < m.vert_count; v++) ok &= own[v] == 1;
    CHECK(ok, "folhas e donos consistentes depois do dyntopo");
    free(seen);
    free(own);
    // coarse detail: collapses
    uint32_t t1 = ss->tri_count;
    uint32_t c = sculpt_dyntopo_flood(ss, 0.5f, SREFINE_COLLAPSE);
    sculpt_session_sync_mesh(ss);
    CHECK(c > 0 && ss->tri_count < t1 && sc_closed(&m), "inundar com detalhe grosso colapsa (%u -> %u)", t1, ss->tri_count);
    sculpt_dyntopo_disable(ss);
    CHECK(!ss->dyntopo && ss->vt_start, "desligar volta à adjacência estática");
    sculpt_session_free(ss);
    mesh_free(&m);
}

// --- undo ---

static void test_sculpt_undo(void) {
    printf("sculpt: desfazer\n");
    Mesh m;
    sc_grid(&m, 384);
    SculptSession* ss = sculpt_session_create(&m, 0, true);
    MeshSnap* s0 = mesh_snap_capture(&m, NULL);
    vec3* before = malloc(sizeof *before * m.vert_count);
    memcpy(before, m.co, sizeof *before * m.vert_count);
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.symmetry = 0;
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
    SculptDab d = sc_dab(v3(0.5f, 0.5f, 0), v3(0, 0, 1), 0.1f, v3(0, 0, 0));
    sculpt_stroke_dab(ss, &st, &set, &d);
    sculpt_stroke_end(ss, &st);
    MeshSnap* s1a = mesh_snap_capture(&m, s0);
    size_t own = mesh_snap_own_bytes(s1a);
    mesh_snap_free(s1a);
    sculpt_mask_op(ss, SMASK_FILL, 0);
    MeshSnap* s1 = mesh_snap_capture(&m, s0);
    CHECK(own < sizeof(vec3) * m.vert_count / 4, "o passo guarda só os blocos mudados (%zu bytes)", own);
    uint8_t* blocks = NULL;
    uint32_t per = 0;
    int ch = mesh_snap_restore_ex(&m, s0, &blocks, &per);
    CHECK(ch > 0 && sc_maxdiff(m.co, before, m.vert_count) == 0.0f && !sculpt_mask(&m), "desfazer: posições e máscara voltam");
    sculpt_session_restored(ss, blocks, per);
    vec3 hit;
    float t = sculpt_raycast(ss, v3(0.5f, 0.5f, 1), v3(0, 0, -1), &hit, NULL, NULL, false);
    CHECK(fabsf(t - 1.0f) < 1e-5f, "a árvore segue o desfazer (%.6f)", t);
    free(blocks);
    mesh_snap_restore(&m, s1);
    CHECK(sculpt_mask(&m) && sculpt_mask(&m)[0] == 1.0f, "refazer: a máscara volta");
    mesh_snap_free(s0);
    mesh_snap_free(s1);
    free(before);
    sculpt_session_free(ss);
    mesh_free(&m);
}

// --- files ---

static void test_sculpt_file(void) {
    printf("sculpt: .tlend v34\n");
    static Scene s, l;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    float* mask = sculpt_mask_ensure(m);
    for (uint32_t v = 0; v < m->vert_count; v++) mask[v] = v % 3 ? 0.0f : 0.5f;
    int32_t* fs = sculpt_fsets_ensure(m);
    for (uint32_t f = 0; f < m->face_count; f++) fs[f] = f < 100 ? 4 : 1;
    uint8_t* h = sculpt_hide_ensure(m);
    h[7] = 1;
    m->sd->voxel_size = 0.02f;
    m->sd->fset_seed = 9;
    SculptSettings* set = sculpt_settings_get(&s);
    set->tool = SB_CLAY_STRIPS;
    set->symmetry = 3;
    set->radial[2] = 5;
    set->brush[SB_CLAY_STRIPS].radius = 77.0f;
    set->brush[SB_CLAY_STRIPS].curve = SCURVE_CUSTOM;
    set->brush[SB_CLAY_STRIPS].curve_n = 3;
    snprintf(set->brush[SB_DRAW].tex_path, sizeof set->brush[SB_DRAW].tex_path, "C:/tex/alpha 1.png");
    char err[256] = "";
    // a multires cube too
    int o2 = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    Mesh* cm = &s.meshes[s.objects[o2].mesh];
    multires_subdivide(cm, MULTIRES_CATMULL_CLARK, err, sizeof err);
    multires_subdivide(cm, MULTIRES_CATMULL_CLARK, err, sizeof err);
    cm->co[40] = v3_add(cm->co[40], v3(0, 0.3f, 0));
    mesh_update_positions(cm);
    multires_set_level(cm, 1, err, sizeof err);
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, "sculpt_v34.tlend", err, sizeof err);
    CHECK(saved, "salvar (%s)", err);
    bool loaded = saved && scene_load_file(&l, &view, "sculpt_v34.tlend", err, sizeof err);
    CHECK(loaded, "abrir (%s)", err);
    if (loaded) {
        Mesh* lm = &l.meshes[l.objects[o].mesh];
        bool mok = sculpt_mask(lm) != NULL;
        for (uint32_t v = 0; mok && v < lm->vert_count; v++) mok = fabsf(sculpt_mask(lm)[v] - (v % 3 ? 0.0f : 0.5f)) < 1e-4f;
        CHECK(mok, "máscara volta");
        CHECK(sculpt_fsets(lm) && sculpt_fsets(lm)[0] == 4 && sculpt_fsets(lm)[150] == 1, "face sets voltam");
        CHECK(sculpt_hide(lm) && sculpt_hide(lm)[7] && !sculpt_hide(lm)[8], "faces ocultas voltam");
        CHECK(lm->sd->voxel_size == 0.02f && lm->sd->fset_seed == 9, "ajustes do remesh e das cores");
        SculptSettings* ls = l.sculpt;
        CHECK(ls && ls->tool == SB_CLAY_STRIPS && ls->symmetry == 3 && ls->radial[2] == 5 &&
                  ls->brush[SB_CLAY_STRIPS].radius == 77.0f && ls->brush[SB_CLAY_STRIPS].curve == SCURVE_CUSTOM &&
                  strcmp(ls->brush[SB_DRAW].tex_path, "C:/tex/alpha 1.png") == 0,
              "ajustes do sculpt e pincéis voltam");
        Mesh* lc = &l.meshes[l.objects[o2].mesh];
        CHECK(multires_levels(lc) == 3 && multires_level(lc) == 1 && multires_valid(lc), "multires volta (nível 1)");
        multires_set_level(lc, 2, err, sizeof err);
        multires_set_level(cm, 2, err, sizeof err);
        CHECK(lc->vert_count == cm->vert_count && sc_maxdiff(lc->co, cm->co, cm->vert_count) < 1e-5f, "o detalhe do topo volta");
        scene_clear(&l);
    }
    tl_remove_file("sculpt_v34.tlend");
    scene_clear(&s);
}

// --- bench ---

static void sc_bench_grid(Mesh* m, int n) {
    // a wavy grid: n x n quads
    sc_grid(m, n);
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].z = 0.02f * sinf(m->co[v].x * 9.0f) * cosf(m->co[v].y * 7.0f);
    mesh_update_positions(m);
}

static int bench_sculpt(int argc, char** argv) {
    double mtris = argc > 2 ? atof(argv[2]) : 2.0;
    int n = (int)sqrt(mtris * 1e6 / 2.0);
    if (n < 16) n = 16;
    Mesh m;
    double t0 = tl_time_seconds();
    sc_bench_grid(&m, n);
    double t1 = tl_time_seconds();
    printf("grade %dx%d: %u vértices, %u triângulos (%.0f ms para montar)\n", n, n, m.vert_count, m.tri_count, (t1 - t0) * 1e3);
    t0 = tl_time_seconds();
    SculptSession* ss = sculpt_session_create(&m, 0, true);
    t1 = tl_time_seconds();
    printf("  entrar (reordenar + árvore): %.1f ms (árvore %.1f ms, %d nós, folhas de até %u)\n", (t1 - t0) * 1e3, ss->build_ms,
           ss->node_count, ss->leaf_limit);
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.symmetry = 1;
    float radii[3] = { 0.02f, 0.06f, 0.15f };
    for (int r = 0; r < 3; r++) {
        int types[4] = { SB_DRAW, SB_CLAY_STRIPS, SB_SMOOTH, SB_GRAB };
        for (int ti = 0; ti < 4; ti++) {
            SculptStrokeState st;
            memset(&st, 0, sizeof st);
            sculpt_stroke_begin(ss, &st, &set, types[ti], false, false);
            int dabs = 40;
            t0 = tl_time_seconds();
            for (int k = 0; k < dabs; k++) {
                float x = -0.5f + (float)k / (float)dabs;
                SculptDab d = sc_dab(v3(x, 0.1f, 0), v3(0, 0, 1), radii[r], k ? v3(0.01f, 0, 0.002f) : v3(0, 0, 0));
                sculpt_stroke_dab(ss, &st, &set, &d);
            }
            t1 = tl_time_seconds();
            double t2 = tl_time_seconds();
            sculpt_stroke_end(ss, &st);
            double t3 = tl_time_seconds();
            uint32_t verts_in = (uint32_t)(TL_PI * radii[r] * radii[r] / 4.0f * (float)m.vert_count) * 2;
            printf("  %-12s raio %.2f (~%u vértices x2 simetria): %.3f ms por dab, fim do traço %.1f ms\n", sculpt_brush_id(types[ti]),
                   radii[r], verts_in, (t1 - t0) * 1e3 / dabs, (t3 - t2) * 1e3);
        }
    }
    t0 = tl_time_seconds();
    MeshSnap* s0 = mesh_snap_capture(&m, NULL);
    t1 = tl_time_seconds();
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, SB_DRAW, false, false);
    SculptDab d = sc_dab(v3(0.2f, 0.2f, 0), v3(0, 0, 1), 0.05f, v3(0, 0, 0));
    sculpt_stroke_dab(ss, &st, &set, &d);
    sculpt_stroke_end(ss, &st);
    double t2 = tl_time_seconds();
    MeshSnap* s1 = mesh_snap_capture(&m, s0);
    double t3 = tl_time_seconds();
    uint8_t* blocks = NULL;
    uint32_t per = 0;
    mesh_snap_restore_ex(&m, s0, &blocks, &per);
    sculpt_session_restored(ss, blocks, per);
    double t4 = tl_time_seconds();
    free(blocks);
    printf("  desfazer: 1º passo %.1f ms, passo depois de um traço %.1f ms (%zu KB próprios), desfazer %.1f ms\n",
           (t1 - t0) * 1e3, (t3 - t2) * 1e3, mesh_snap_own_bytes(s1) / 1024, (t4 - t3) * 1e3);
    mesh_snap_free(s0);
    mesh_snap_free(s1);
    t0 = tl_time_seconds();
    sculpt_session_free(ss);
    t1 = tl_time_seconds();
    printf("  sair: %.1f ms\n", (t1 - t0) * 1e3);
    // dyntopo on a smaller part: dabs with detail
    mesh_free(&m);
    if (argc > 3 && strcmp(argv[3], "remesh") == 0) {
        Mesh sp;
        sc_sphere(&sp, 1024, 512, 1.0f);
        char err[128];
        float vs[2] = { 0.01f, 0.004f };
        for (int k = 0; k < 2; k++) {
            Mesh r;
            mesh_copy(&r, &sp);
            t0 = tl_time_seconds();
            bool ok = sculpt_voxel_remesh(&r, vs[k], true, true, true, err, sizeof err);
            t1 = tl_time_seconds();
            printf("  voxel remesh %.3f de uma esfera de %u faces: %s %u faces em %.0f ms\n", vs[k], sp.face_count, ok ? "" : err,
                   r.face_count, (t1 - t0) * 1e3);
            mesh_free(&r);
        }
        mesh_free(&sp);
        // a coarse remesh of a dense mesh (the cost follows the input triangles)
        sc_sphere(&sp, 1414, 707, 1.0f);
        t0 = tl_time_seconds();
        bool ok = sculpt_voxel_remesh(&sp, 0.1f, true, true, true, err, sizeof err);
        t1 = tl_time_seconds();
        printf("  voxel remesh 0.1 de uma esfera de 2 M triângulos: %s %u faces em %.0f ms\n", ok ? "" : err, sp.face_count,
               (t1 - t0) * 1e3);
        mesh_free(&sp);
    }
    return 0;
}

// A scene with a dense sphere to sculpt in the app
static int make_sculpt_scene(int argc, char** argv) {
    double mtris = argc > 3 ? atof(argv[3]) : 1.0;
    static Scene s;
    scene_init_default(&s);
    // the default cube replaced by a dense sphere
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) {
            Mesh* m = &s.meshes[s.objects[i].mesh];
            mesh_free(m);
            int seg = (int)sqrt(mtris * 1e6);
            if (seg < 32) seg = 32;
            sc_sphere(m, seg, seg / 2, 1.0f);
            mesh_set_smooth(m, true);
            s.objects[i].name[0] = '\0';
            snprintf(s.objects[i].name, sizeof s.objects[i].name, "Esfera");
            break;
        }
    View3D v;
    view3d_init(&v);
    char err[256];
    if (!scene_save_file(&s, &v, argv[2], err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("cena gravada em %s\n", argv[2]);
    scene_clear(&s);
    return 0;
}

// The heights across (x = 0) and along (y = 0) a stroke of 12 dabs from x = -0.3 to 0.25, radius 0.3, on a flat 96x96
// grid of 2 m: what tools/clay_strips_ref.py measures in Blender 5.1
static void sc_stroke_profile(int type, bool invert, float across[17], float along[25], float* mean_out) {
    SculptSettings set;
    sculpt_settings_defaults(&set);
    set.symmetry = 0;
    Mesh m;
    memset(&m, 0, sizeof m);
    sc_grid(&m, 96);
    SculptSession* ss = sculpt_session_create(&m, 0, false);
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, type, invert, false);
    for (int k = 0; k < 12; k++) {
        SculptDab d = sc_dab(v3(-0.3f + 0.05f * (float)k, 0.0f, 0.0f), v3(0, 0, 1), 0.3f, k ? v3(0.05f, 0, 0) : v3(0, 0, 0));
        sculpt_stroke_dab(ss, &st, &set, &d);
    }
    sculpt_stroke_end(ss, &st);
    sculpt_session_free(ss);
    for (int k = 0; k < 17; k++) {
        int i = 48, j = (int)lroundf((-0.4f + 0.05f * (float)k + 1.0f) * 48.0f);
        across[k] = m.co[j * 97 + i].z;
    }
    for (int k = 0; k < 25; k++) {
        int i = (int)lroundf((-0.6f + 0.05f * (float)k + 1.0f) * 48.0f), j = 48;
        along[k] = m.co[j * 97 + i].z;
    }
    double s = 0;
    int n = 0;
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (fabsf(m.co[v].z) > 1e-6f) s += m.co[v].z, n++;
    *mean_out = n ? (float)(s / n) : 0.0f;
    mesh_free(&m);
}

// The mean displacement along the surface normal of the vertices a stroke moved (+: the surface grew)
static float sc_stroke_growth(Mesh* m, int type, bool invert, bool sphere, vec3 view_tilt) {
    SculptSettings set;
    sculpt_settings_defaults(&set); // the app's: X symmetry on
    vec3* before = malloc(sizeof *before * m->vert_count);
    memcpy(before, m->co, sizeof *before * m->vert_count);
    SculptSession* ss = sculpt_session_create(m, 0, false);
    SculptStrokeState st;
    memset(&st, 0, sizeof st);
    sculpt_stroke_begin(ss, &st, &set, type, invert, false);
    for (int k = 0; k < 12; k++) {
        float x = -0.3f + 0.05f * (float)k;
        vec3 loc = sphere ? v3_norm(v3(x, 0.05f, 1.0f)) : v3(x, 0.05f, 0.0f);
        vec3 nrm = sphere ? loc : v3(0, 0, 1);
        SculptDab d = sc_dab(loc, nrm, 0.15f, k ? v3(0.05f, 0, 0) : v3(0, 0, 0));
        d.view_dir = v3_norm(v3_add(v3_scale(nrm, -1.0f), view_tilt));
        sculpt_stroke_dab(ss, &st, &set, &d);
    }
    sculpt_stroke_end(ss, &st);
    sculpt_session_free(ss);
    double sum = 0.0;
    int n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 dv = v3_sub(m->co[v], before[v]);
        if (v3_len(dv) < 1e-6f) continue;
        vec3 nn = sphere ? v3_norm(before[v]) : v3(0, 0, 1);
        sum += v3_dot(dv, nn);
        n++;
    }
    free(before);
    return n ? (float)(sum / n) : 0.0f;
}

// The direction of the plane brushes against Blender 5.1 (tools/clay_strips_ref.py: a stroke on a flat grid, Clay
// Strips +0.159 / inverted -0.159, Clay +0.173 / -0.173, Draw +1.33 / -1.33): Add raises the surface, inverted digs.
static void test_sculpt_direction(void) {
    printf("sculpt: sentido dos pincéis (Tiras de argila)\n");
    int types[] = { SB_CLAY_STRIPS, SB_CLAY, SB_DRAW, SB_CLAY_THUMB };
    const char* names[] = { "Tiras de argila", "Argila", "Desenhar", "Polegar de argila" };
    vec3 tilts[] = { v3(0, 0, 0), v3(0.5f, 0.3f, 0) };
    for (int t = 0; t < 4; t++)
        for (int surf = 0; surf < 2; surf++)
            for (int tilt = 0; tilt < 2; tilt++)
                for (int inv = 0; inv < 2; inv++) {
                    if (types[t] == SB_CLAY_THUMB && inv) continue; // Blender's thumb pushes and piles up: no clear sign
                    Mesh m;
                    memset(&m, 0, sizeof m);
                    if (surf) sc_sphere(&m, 96, 48, 1.0f);
                    else sc_grid(&m, 96);
                    float g = sc_stroke_growth(&m, types[t], inv != 0, surf != 0, tilts[tilt]);
                    if (types[t] == SB_CLAY_THUMB) {
                        CHECK(isfinite(g), "%s: finito (%.4f)", names[t], g);
                    } else {
                        CHECK(inv ? g < -1e-4f : g > 1e-4f, "%s %s em %s%s: média %.4f", names[t], inv ? "invertido" : "normal",
                              surf ? "esfera" : "grade", tilt ? ", vista inclinada" : "", g);
                    }
                    mesh_free(&m);
                }
    // the profile of the stroke against Blender 5.1 (tools/clay_strips_ref.py: radius 0.3, 12 dabs along X)
    static const float bl_across[17] = { 0.0000f, 0.0047f, 0.0115f, 0.0157f, 0.0192f, 0.0242f, 0.0263f, 0.0263f, 0.0263f,
                                         0.0263f, 0.0263f, 0.0243f, 0.0192f, 0.0154f, 0.0117f, 0.0050f, 0.0000f };
    static const float bl_along[25] = { 0.0028f, 0.0060f, 0.0084f, 0.0105f, 0.0135f, 0.0157f, 0.0183f, 0.0203f, 0.0223f,
                                        0.0245f, 0.0263f, 0.0263f, 0.0263f, 0.0263f, 0.0263f, 0.0248f, 0.0230f, 0.0210f,
                                        0.0191f, 0.0166f, 0.0144f, 0.0117f, 0.0092f, 0.0064f, 0.0031f };
    for (int inv = 0; inv < 2; inv++) {
        float ac[17], al[25], mean;
        sc_stroke_profile(SB_CLAY_STRIPS, inv != 0, ac, al, &mean);
        float sgn = inv ? -1.0f : 1.0f, peak = 0.0f, err = 0.0f;
        for (int k = 0; k < 17; k++) peak = fmaxf(peak, sgn * ac[k]), err += fabsf(sgn * ac[k] - bl_across[k]);
        for (int k = 0; k < 25; k++) err += fabsf(sgn * al[k] - bl_along[k]);
        err /= 42.0f;
        CHECK(fabsf(peak - 0.0263f) < 0.004f && err < 0.005f,
              "Tiras de argila %s contra o Blender 5.1: pico %.4f (0.0263), diferença média %.4f m",
              inv ? "invertido" : "normal", sgn * peak, err);
    }
    // a plate (two sheets 0.4 m apart, 2.7 brush radii): a stroke on the front leaves the back where it was (Blender's
    // depth limit: closer than 1.95 radii the back is pulled to the plane, in Blender too)
    {
        Mesh m;
        memset(&m, 0, sizeof m);
        sc_grid(&m, 96);
        uint32_t front = m.vert_count;
        for (uint32_t v = 0; v < front; v++) mesh_add_vert(&m, v3(m.co[v].x, m.co[v].y, -0.4f));
        for (int j = 0; j < 96; j++)
            for (int i = 0; i < 96; i++) {
                uint32_t a = front + (uint32_t)(j * 97 + i);
                uint32_t q[4] = { a, a + 97, a + 98, a + 1 }; // reversed: facing -Z
                mesh_add_face(&m, q, 4);
            }
        mesh_rebuild(&m);
        float g = sc_stroke_growth(&m, SB_CLAY_STRIPS, false, false, v3(0, 0, 0));
        float back = 0.0f;
        for (uint32_t v = front; v < m.vert_count; v++) back = fmaxf(back, fabsf(m.co[v].z + 0.4f));
        CHECK(g > 1e-4f && back < 1e-6f, "placa: a frente sobe (%.4f), o verso fica no lugar (%.6f)", g, back);
        mesh_free(&m);
    }
}

static void test_sculpt_all(void) {
    test_sculpt_data();
    test_sculpt_tree();
    test_sculpt_brushes();
    test_sculpt_direction();
    test_sculpt_symmetry();
    test_sculpt_mask_fsets();
    test_sculpt_gestures();
    test_sculpt_remesh();
    test_sculpt_multires();
    test_sculpt_dyntopo();
    test_sculpt_undo();
    test_sculpt_file();
}

static int test_sculpt_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-sculpt") == 0) return bench_sculpt(argc, argv);
    if (strcmp(argv[1], "sculpt-scene") == 0 && argc > 2) return make_sculpt_scene(argc, argv);
    if (argc > 2 && strcmp(argv[2], "profile") == 0) {
        int types[3] = { SB_CLAY_STRIPS, SB_CLAY, SB_DRAW };
        for (int t = 0; t < 3; t++) {
            float ac[17], al[25], mean;
            sc_stroke_profile(types[t], false, ac, al, &mean);
            printf("tipo %d média %.5f\n  across", types[t], mean);
            for (int k = 0; k < 17; k++) printf(" %.4f", ac[k]);
            printf("\n  along ");
            for (int k = 0; k < 25; k++) printf(" %.4f", al[k]);
            printf("\n");
        }
        return 0;
    }
    if (argc > 2 && strcmp(argv[2], "direction") == 0) {
        test_sculpt_direction();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    test_sculpt_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
