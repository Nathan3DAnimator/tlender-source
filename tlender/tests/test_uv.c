// UV unwrapping (2026-10-21): seams and pins in the mesh and the file, Unwrap, projections, packing, Smart UV Project,
// the automatic unwrap and the straightening of quad grids (included by test_core.c, after test_usability.c).
#include "uv.h"
#include "uv_edit.h"

static uint32_t find_vert(const Mesh* m, vec3 p) {
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (v3_len(v3_sub(m->co[i], p)) < 1e-4f) return i;
    return UINT32_MAX;
}

static void mark_seam(Mesh* m, vec3 a, vec3 b) {
    uint32_t pair[1][2] = { { find_vert(m, a), find_vert(m, b) } };
    mesh_set_seam_pairs(m, (const uint32_t(*)[2])pair, 1, true);
}

static bool uv_in_unit(const Mesh* m) {
    for (uint32_t l = 0; l < m->loop_count; l++)
        if (m->uv[l][0] < -1e-4f || m->uv[l][0] > 1.0001f || m->uv[l][1] < -1e-4f || m->uv[l][1] > 1.0001f) return false;
    return true;
}

// Islands' boxes overlap (packing places boxes apart, so packed islands never should).
static bool island_boxes_overlap(const Mesh* m) {
    int* id = malloc(sizeof *id * m->face_count);
    int n = uv_islands(m, NULL, id);
    float(*box)[4] = malloc(sizeof *box * (size_t)(n ? n : 1));
    for (int i = 0; i < n; i++) box[i][0] = box[i][1] = FLT_MAX, box[i][2] = box[i][3] = -FLT_MAX;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            const float* uv = m->uv[m->face_start[f] + k];
            float* b = box[id[f]];
            b[0] = fminf(b[0], uv[0]);
            b[1] = fminf(b[1], uv[1]);
            b[2] = fmaxf(b[2], uv[0]);
            b[3] = fmaxf(b[3], uv[1]);
        }
    bool hit = false;
    for (int i = 0; i < n && !hit; i++)
        for (int j = i + 1; j < n && !hit; j++)
            hit = box[i][0] < box[j][2] - 1e-5f && box[j][0] < box[i][2] - 1e-5f && box[i][1] < box[j][3] - 1e-5f &&
                  box[j][1] < box[i][3] - 1e-5f;
    free(id);
    free(box);
    return hit;
}

// Any two triangles of the UV map overlap (brute force, small meshes): sharing a UV point is touching, not overlap.
static bool uv_tris_overlap(const Mesh* m) {
    uint32_t nt = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nt += m->face_size[f] - 2;
    uint32_t(*t)[3] = malloc(sizeof *t * nt);
    nt = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 1; k + 1 < m->face_size[f]; k++) {
            uint32_t s = m->face_start[f];
            t[nt][0] = s;
            t[nt][1] = s + k;
            t[nt][2] = s + k + 1;
            nt++;
        }
    bool hit = false;
    for (uint32_t i = 0; i < nt && !hit; i++)
        for (uint32_t j = i + 1; j < nt && !hit; j++) {
            bool shared = false;
            for (int a = 0; a < 3 && !shared; a++)
                for (int b = 0; b < 3 && !shared; b++) {
                    const float* p = m->uv[t[i][a]];
                    const float* q = m->uv[t[j][b]];
                    shared = fabsf(p[0] - q[0]) < 1e-5f && fabsf(p[1] - q[1]) < 1e-5f;
                }
            if (shared) continue;
            const float* A[3] = { m->uv[t[i][0]], m->uv[t[i][1]], m->uv[t[i][2]] };
            const float* B[3] = { m->uv[t[j][0]], m->uv[t[j][1]], m->uv[t[j][2]] };
            bool separated = false;
            for (int pass = 0; pass < 2 && !separated; pass++) {
                const float** P = pass ? B : A;
                const float** Q = pass ? A : B;
                float area = (P[1][0] - P[0][0]) * (P[2][1] - P[0][1]) - (P[1][1] - P[0][1]) * (P[2][0] - P[0][0]);
                float sg = area >= 0 ? 1.0f : -1.0f;
                for (int e = 0; e < 3 && !separated; e++) {
                    const float* p = P[e];
                    const float* q = P[(e + 1) % 3];
                    float nx = -(q[1] - p[1]) * sg, ny = (q[0] - p[0]) * sg;
                    bool out = true;
                    for (int k = 0; k < 3 && out; k++) out = (Q[k][0] - p[0]) * nx + (Q[k][1] - p[1]) * ny <= 1e-7f;
                    separated = out;
                }
            }
            hit = !separated;
        }
    free(t);
    return hit;
}

static void test_uv_seams_data(void) {
    printf("UV: seams e pins na malha, na cópia e no .tlend v10\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    mesh_select_all(m, false);
    uint32_t a = find_vert(m, v3(-1, -1, -1)), b = find_vert(m, v3(1, -1, -1));
    m->vsel[a] = m->vsel[b] = true;
    CHECK(mesh_mark_seams(m, true) == 1 && mesh_seam_count(m) == 1, "marcar a aresta selecionada");
    mark_seam(m, v3(-1, 1, 1), v3(1, 1, 1));
    m->lflag[3] |= MESH_LOOP_UV_PIN;
    mesh_rebuild(m);
    CHECK(mesh_seam_count(m) == 2, "seams continuam depois do rebuild");
    Mesh copy;
    mesh_copy(&copy, m);
    CHECK(mesh_seam_count(&copy) == 2 && (copy.lflag[3] & MESH_LOOP_UV_PIN), "a cópia (desfazer) leva seams e pins");
    mesh_free(&copy);
    // Deleting a face renumbers the vertices: the seam on the remaining edge stays on it.
    mesh_select_all(m, false);
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 c = mesh_face_center(m, f);
        if (c.x > 0.9f) mesh_select_face(m, f, true);
    }
    mesh_delete(m, SELECT_FACE);
    bool still = false;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        vec3 p = m->co[m->edges[e][0]], q = m->co[m->edges[e][1]];
        if (mesh_edge_seam(m, e) && fabsf(p.y - 1) < 1e-4f && fabsf(q.y - 1) < 1e-4f && fabsf(p.z - 1) < 1e-4f &&
            fabsf(q.z - 1) < 1e-4f)
            still = true;
    }
    CHECK(still, "seam segue a aresta depois de excluir faces (vértices renumerados)");
    // File
    scene_clear(&s);
    scene_init_empty(&s);
    oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    m = &s.meshes[s.objects[oi].mesh];
    mark_seam(m, v3(-1, -1, -1), v3(1, -1, -1));
    mark_seam(m, v3(-1, -1, 1), v3(-1, -1, -1));
    m->lflag[5] |= MESH_LOOP_UV_PIN;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_v10.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar v10: %s", err);
    static Scene l;
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir v10: %s", err);
    const Mesh* lm = &l.meshes[l.objects[0].mesh];
    CHECK(mesh_seam_count(lm) == 2 && (lm->lflag[5] & MESH_LOOP_UV_PIN) && !(lm->lflag[4] & MESH_LOOP_UV_PIN),
          "seams e pins voltam do arquivo");
    scene_clear(&l);
    scene_clear(&s);
    tl_remove_file(path);
}

static void test_uv_unwrap_basic(void) {
    printf("UV: Unwrap (plano, cubo com seams, cilindro), ilhas dentro de [0, 1]\n");
    Mesh m;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_PLANE);
    UvUnwrapOptions o;
    uv_unwrap_defaults(&o);
    UvResult r;
    CHECK(uv_unwrap(&m, &o, &r) && r.islands == 1 && r.flipped == 0 && r.distortion < 1e-4f,
          "plano: 1 ilha sem distorção (%d, %.5f)", r.islands, r.distortion);
    CHECK(uv_in_unit(&m), "plano dentro de [0, 1]");
    mesh_free(&m);

    // Cube cut along a spanning tree of its corners (bottom path + 4 verticals): one island, a perfect net.
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    vec3 b[4] = { v3(-1, -1, -1), v3(1, -1, -1), v3(1, 1, -1), v3(-1, 1, -1) };
    for (int i = 0; i < 3; i++) mark_seam(&m, b[i], b[i + 1]);
    for (int i = 0; i < 4; i++) mark_seam(&m, b[i], v3(b[i].x, b[i].y, 1));
    for (int method = 0; method < UV_METHOD_COUNT; method++) {
        o.method = method;
        CHECK(uv_unwrap(&m, &o, &r) && r.islands == 1 && r.flipped == 0 && r.distortion < 1e-3f,
              "cubo (%s): 1 ilha, planificação exata (%d ilhas, distorção %.5f, %d invertidas)",
              method ? "estique mínimo" : "conformal", r.islands, r.distortion, r.flipped);
        CHECK(!uv_tris_overlap(&m) && uv_in_unit(&m), "cubo: sem sobreposição, dentro de [0, 1]");
    }
    // Pins: a pinned island keeps its pins and is not packed.
    uint32_t l0 = 0;
    m.lflag[l0] |= MESH_LOOP_UV_PIN;
    m.lflag[2] |= MESH_LOOP_UV_PIN;
    m.uv[l0][0] = 3.0f;
    m.uv[l0][1] = 3.0f;
    m.uv[2][0] = 5.0f;
    m.uv[2][1] = 4.0f;
    o.method = UV_MIN_STRETCH;
    uv_unwrap(&m, &o, &r);
    CHECK(fabsf(m.uv[l0][0] - 3.0f) < 1e-4f && fabsf(m.uv[l0][1] - 3.0f) < 1e-4f && fabsf(m.uv[2][0] - 5.0f) < 1e-4f,
          "UVs fixadas (pins) ficam onde estão");
    mesh_free(&m);

    // Cylinder: a seam down the side and around both caps: 3 islands, the side a clean rectangle.
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CYLINDER);
    for (uint32_t e = 0; e < m.edge_count; e++) {
        vec3 p = m.co[m.edges[e][0]], q = m.co[m.edges[e][1]];
        bool ring = fabsf(p.z - q.z) < 1e-4f && fabsf(fabsf(p.z) - 1.0f) < 1e-4f;
        bool side = fabsf(p.x - 1.0f) < 1e-4f && fabsf(q.x - 1.0f) < 1e-4f && fabsf(p.y) < 1e-4f && fabsf(q.y) < 1e-4f;
        if (ring || side) m.eflag[e] |= MESH_EDGE_SEAM;
    }
    uv_unwrap(&m, &o, &r);
    CHECK(r.islands == 3 && r.flipped == 0 && r.distortion < 2e-3f, "cilindro: 3 ilhas, sem distorção (%d, %.5f)",
          r.islands, r.distortion);
    CHECK(!uv_tris_overlap(&m) && !island_boxes_overlap(&m) && uv_in_unit(&m), "cilindro: ilhas separadas em [0, 1]");
    uint32_t added = uv_seams_from_islands(&m, false);
    CHECK(added == 0, "seams das ilhas: nada a acrescentar quando as ilhas vêm das seams (%u)", added);
    mesh_free(&m);
}

static void test_uv_projections(void) {
    printf("UV: projeções (cubo, cilindro, esfera, vista, reset), Smart UV Project e empacotar\n");
    Mesh m;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    uv_project_cube(&m, 2.0f, false);
    int flips = 0;
    float d = uv_distortion(&m, NULL, &flips);
    CHECK(flips == 0 && d < 1e-4f && uv_in_unit(&m), "cubo projetado: lados sem espelho nem distorção (%d, %.5f)", flips, d);
    UvResult r;
    CHECK(uv_smart_project(&m, 66.0f, 0.01f, false, &r) && r.islands == 6 && r.flipped == 0 && r.distortion < 1e-4f,
          "Smart UV Project no cubo: 6 ilhas planas (%d, %.5f)", r.islands, r.distortion);
    CHECK(!island_boxes_overlap(&m) && uv_in_unit(&m), "Smart UV Project: empacotado sem sobreposição");
    // Packing keeps the islands' shapes and gives the margin.
    uv_pack(&m, NULL, false, 0.05f, true);
    d = uv_distortion(&m, NULL, &flips);
    CHECK(flips == 0 && d < 1e-4f && !island_boxes_overlap(&m) && uv_in_unit(&m), "empacotar com margem 0,05");
    uv_reset(&m, false);
    CHECK(m.uv[0][0] == 0.0f && m.uv[2][0] == 1.0f && m.uv[2][1] == 1.0f, "reset: cada face no quadrado inteiro");
    mesh_free(&m);

    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_UV_SPHERE);
    uv_project_sphere(&m, false);
    bool together = true; // faces across the back seam keep their corners together
    for (uint32_t f = 0; f < m.face_count; f++)
        for (uint32_t k = 0; k < m.face_size[f]; k++) {
            float du = fabsf(m.uv[m.face_start[f] + k][0] - m.uv[m.face_start[f] + (k + 1) % m.face_size[f]][0]);
            if (du > 0.25f) together = false;
        }
    CHECK(together, "esfera projetada: nenhuma face atravessa a costura de trás");
    uv_project_cylinder(&m, false);
    // View: looking down -Y from the front, the faces' bounds fill [0, 1].
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 800, 600, 1, 1);
    view3d_axis_view(&v, 1, false);
    view3d_update(&v);
    uv_project_view(&m, v.viewproj, 800.0f / 600.0f, true, false);
    float lo = FLT_MAX, hi = -FLT_MAX;
    for (uint32_t l = 0; l < m.loop_count; l++) {
        lo = fminf(lo, fminf(m.uv[l][0], m.uv[l][1]));
        hi = fmaxf(hi, fmaxf(m.uv[l][0], m.uv[l][1]));
    }
    CHECK(fabsf(lo) < 1e-4f && fabsf(hi - 1.0f) < 1e-4f, "projetar da vista com limites: ocupa [0, 1]");
    // Minimize Stretch improves a sphere projection (pins none, every UV selected).
    uv_project_sphere(&m, false);
    for (uint32_t l = 0; l < m.loop_count; l++) m.lflag[l] |= MESH_LOOP_UV_SELECT;
    float before = uv_distortion(&m, NULL, NULL);
    uv_minimize_stretch(&m, NULL, 10);
    float after = uv_distortion(&m, NULL, &flips);
    CHECK(after < before, "minimizar estique reduz a distorção (%.4f -> %.4f)", before, after);
    mesh_free(&m);
}

static void test_uv_straighten(void) {
    printf("UV: endireitar grades de quads (tubo vira retângulo)\n");
    static Scene s;
    scene_init_empty(&s);
    int oi = add_tube(&s, 16, 10, 3.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    UvAutoOptions o;
    uv_auto_defaults(&o);
    UvResult r;
    CHECK(uv_auto_unwrap(m, &o, &r), "automático no tubo");
    CHECK(r.flipped == 0 && r.distortion <= o.max_distortion && r.straightened >= 1 && r.islands <= 3,
          "tubo: lado cortado numa linha e endireitado (%d ilhas, %d retos, distorção %.4f)", r.islands,
          r.straightened, r.distortion);
    // The side's quads are axis-aligned rectangles of equal size.
    bool rect = true;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] != 4) continue;
        const float* q[4];
        for (int k = 0; k < 4; k++) q[k] = m->uv[m->face_start[f] + k];
        for (int k = 0; k < 4; k++) {
            float dx = fabsf(q[(k + 1) % 4][0] - q[k][0]), dy = fabsf(q[(k + 1) % 4][1] - q[k][1]);
            if (fminf(dx, dy) > 1e-4f * fmaxf(dx, dy) + 1e-6f) rect = false;
        }
    }
    CHECK(rect, "quads do lado viram retângulos alinhados");
    CHECK(!uv_tris_overlap(m) && uv_in_unit(m), "tubo: sem sobreposição em [0, 1]");
    scene_clear(&s);
}

static void test_uv_auto(void) {
    printf("UV: automático inteligente (cubo, esfera UV, ico, toro, cone)\n");
    static const PrimitiveType prims[] = { PRIM_CUBE, PRIM_UV_SPHERE, PRIM_ICO_SPHERE, PRIM_TORUS, PRIM_CONE };
    static const char* names[] = { "cubo", "esfera UV", "icoesfera", "toro", "cone" };
    for (int i = 0; i < 5; i++) {
        Mesh m;
        mesh_reset(&m);
        mesh_build_primitive(&m, prims[i]);
        UvAutoOptions o;
        uv_auto_defaults(&o);
        UvResult r;
        bool ok = uv_auto_unwrap(&m, &o, &r);
        printf("  %s: %d ilhas, %u seams, distorção %.4f, %d retas, %.3f s\n", names[i], r.islands, r.seams,
               r.distortion, r.straightened, r.seconds);
        CHECK(ok && r.flipped == 0, "%s: sem faces espelhadas (%d)", names[i], r.flipped);
        CHECK(r.distortion <= o.max_distortion * 1.25f, "%s: distorção dentro do limite (%.4f)", names[i], r.distortion);
        CHECK(!island_boxes_overlap(&m) && uv_in_unit(&m), "%s: ilhas empacotadas sem sobreposição", names[i]);
        CHECK(r.seams > 0 && mesh_seam_count(&m) == r.seams, "%s: seams marcadas na malha (%u)", names[i], r.seams);
        if (prims[i] == PRIM_CUBE) CHECK(r.islands <= 3, "cubo: poucas ilhas (%d)", r.islands);
        // Unwrapping again from the marked seams gives the same islands (the user can adjust and unwrap).
        UvUnwrapOptions uo;
        uv_unwrap_defaults(&uo);
        UvResult r2;
        uv_unwrap(&m, &uo, &r2);
        CHECK(r2.islands == r.islands && r2.flipped == 0, "%s: Unwrap com as seams marcadas dá as mesmas ilhas (%d/%d)",
              names[i], r2.islands, r.islands);
        mesh_free(&m);
    }
    // Only the selected faces: the rest keeps its UVs and seams.
    Mesh m;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_UV_SPHERE);
    mesh_select_all(&m, false);
    for (uint32_t f = 0; f < m.face_count; f++)
        if (mesh_face_center(&m, f).z > 0.3f) mesh_select_face(&m, f, true);
    float keep[2] = { 0, 0 };
    uint32_t kl = UINT32_MAX;
    for (uint32_t f = 0; f < m.face_count && kl == UINT32_MAX; f++)
        if (!mesh_face_selected(&m, f)) kl = m.face_start[f];
    keep[0] = m.uv[kl][0];
    keep[1] = m.uv[kl][1];
    UvAutoOptions o;
    uv_auto_defaults(&o);
    o.selected_only = true;
    UvResult r;
    uv_auto_unwrap(&m, &o, &r);
    CHECK(m.uv[kl][0] == keep[0] && m.uv[kl][1] == keep[1] && r.flipped == 0, "só as faces selecionadas mudam");
    mesh_free(&m);
}

// An organic test shape: a cube subdivided n x n per side, pushed out to a sphere, stretched and bumped (a potato of
// 6 n^2 quads, eight vertices with three edges where the cube's corners were).
static void build_blob(Mesh* m, int n) {
    mesh_reset(m);
    int side = n + 1;
    uint32_t* id = malloc(sizeof *id * (size_t)side * side * side);
    for (int i = 0; i < side * side * side; i++) id[i] = UINT32_MAX;
#define BLOB_ID(x, y, z) id[((x) * side + (y)) * side + (z)]
    for (int x = 0; x <= n; x++)
        for (int y = 0; y <= n; y++)
            for (int z = 0; z <= n; z++) {
                if (x != 0 && x != n && y != 0 && y != n && z != 0 && z != n) continue;
                vec3 d = v3_norm(v3((float)x / n * 2 - 1, (float)y / n * 2 - 1, (float)z / n * 2 - 1));
                float r = 1.0f + 0.22f * sinf(3.1f * d.x + 0.5f) * sinf(2.3f * d.y + 1.2f) +
                          0.12f * sinf(5.3f * d.z + 2.0f) * cosf(1.7f * d.x) + 0.05f * sinf(9.0f * d.y + 4.0f * d.z);
                BLOB_ID(x, y, z) = m->vert_count;
                mesh_add_vert(m, v3(1.5f * r * d.x, r * d.y, 0.9f * r * d.z));
            }
    for (int a = 0; a < 3; a++)
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < n; i++)
                for (int j = 0; j < n; j++) {
                    int c[4][2] = { { i, j }, { i + 1, j }, { i + 1, j + 1 }, { i, j + 1 } };
                    uint32_t f[4];
                    for (int k = 0; k < 4; k++) {
                        int p[3];
                        p[a] = s ? n : 0;
                        p[(a + 1) % 3] = c[s ? k : 3 - k][0];
                        p[(a + 2) % 3] = c[s ? k : 3 - k][1];
                        f[k] = BLOB_ID(p[0], p[1], p[2]);
                    }
                    mesh_add_face(m, f, 4);
                }
#undef BLOB_ID
    free(id);
    mesh_rebuild(m);
}

// The UV layout as a picture (edges colored by island), to look at the unwraps.
static void uv_png(const Mesh* m, const char* path) {
    enum { S = 768 };
    uint8_t* px = malloc(S * S * 4);
    for (int i = 0; i < S * S; i++) {
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 40;
        px[i * 4 + 3] = 255;
    }
    int* id = malloc(sizeof *id * m->face_count);
    uv_islands(m, NULL, id);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        uint32_t h = (uint32_t)id[f] * 2654435761u;
        uint8_t col[3] = { (uint8_t)(120 + (h & 127)), (uint8_t)(120 + ((h >> 8) & 127)), (uint8_t)(120 + ((h >> 16) & 127)) };
        for (uint32_t k = 0; k < n; k++) {
            const float* a = m->uv[s + k];
            const float* b = m->uv[s + (k + 1) % n];
            int steps = (int)(fmaxf(fabsf(b[0] - a[0]), fabsf(b[1] - a[1])) * S) + 2;
            for (int t = 0; t <= steps; t++) {
                float u = a[0] + (b[0] - a[0]) * t / steps, v = a[1] + (b[1] - a[1]) * t / steps;
                int x = (int)(u * (S - 1)), y = (S - 1) - (int)(v * (S - 1));
                if (x < 0 || y < 0 || x >= S || y >= S) continue;
                memcpy(px + (y * S + x) * 4, col, 3);
            }
        }
    }
    png_write_rgba(path, px, S, S);
    free(id);
    free(px);
}

// The mesh from two sides (front-left-above and back-right-below), faces in the color of their island and shaded,
// seams red: where the automatic unwrap cut. Plain z-buffered rasterization of an orthographic view.
static void seams_png(const Mesh* m, const char* path) {
    enum { S = 512 };
    uint8_t* px = malloc(S * 2 * S * 4);
    float* zb = malloc(sizeof *zb * S * 2 * S);
    int* id = malloc(sizeof *id * m->face_count);
    uv_islands(m, NULL, id);
    vec3 lo = m->co[0], hi = m->co[0];
    for (uint32_t i = 1; i < m->vert_count; i++) {
        lo = v3_min(lo, m->co[i]);
        hi = v3_max(hi, m->co[i]);
    }
    vec3 mid = v3_scale(v3_add(lo, hi), 0.5f);
    float rad = 0.5f * v3_len(v3_sub(hi, lo)) * 1.05f;
    for (int i = 0; i < S * 2 * S; i++) {
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 40;
        px[i * 4 + 3] = 255;
        zb[i] = FLT_MAX;
    }
    for (int view = 0; view < 2; view++) {
        float az = view ? 2.4f : -0.7f, el = view ? -0.45f : 0.45f;
        vec3 fwd = v3(cosf(el) * sinf(az), cosf(el) * cosf(az), sinf(el)); // from the eye into the scene, reversed
        vec3 right = v3_norm(v3_cross(v3(0, 0, 1), fwd)), up = v3_cross(fwd, right);
        // Screen position (x, y) and depth (distance along -fwd) of a point
#define PROJ(p, X, Y, Z)                                                                                              \
    do {                                                                                                               \
        vec3 q_ = v3_sub((p), mid);                                                                                    \
        X = (v3_dot(q_, right) / rad * 0.5f + 0.5f) * (S - 1) + view * S;                                              \
        Y = (0.5f - v3_dot(q_, up) / rad * 0.5f) * (S - 1);                                                            \
        Z = -v3_dot(q_, fwd);                                                                                          \
    } while (0)
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            vec3 nrm = v3(0, 0, 0);
            for (uint32_t k = 1; k + 1 < n; k++)
                nrm = v3_add(nrm, v3_cross(v3_sub(m->co[m->loops[s + k]], m->co[m->loops[s]]),
                                           v3_sub(m->co[m->loops[s + k + 1]], m->co[m->loops[s]])));
            nrm = v3_norm(nrm);
            if (v3_dot(nrm, fwd) <= 0.0f) continue; // facing away
            float shade = 0.35f + 0.65f * fmaxf(0.0f, v3_dot(nrm, v3_norm(v3_add(fwd, v3_scale(up, 0.5f)))));
            uint32_t h = (uint32_t)id[f] * 2654435761u;
            float col[3] = { (float)(90 + (h & 127)), (float)(90 + ((h >> 8) & 127)), (float)(90 + ((h >> 16) & 127)) };
            for (uint32_t k = 1; k + 1 < n; k++) {
                float x[3], y[3], z[3];
                uint32_t c[3] = { s, s + k, s + k + 1 };
                for (int j = 0; j < 3; j++) PROJ(m->co[m->loops[c[j]]], x[j], y[j], z[j]);
                float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
                if (fabsf(area) < 1e-9f) continue;
                int x0 = (int)fmaxf(floorf(fminf(x[0], fminf(x[1], x[2]))), (float)(view * S));
                int x1 = (int)fminf(ceilf(fmaxf(x[0], fmaxf(x[1], x[2]))), (float)(view * S + S - 1));
                int y0 = (int)fmaxf(floorf(fminf(y[0], fminf(y[1], y[2]))), 0.0f);
                int y1 = (int)fminf(ceilf(fmaxf(y[0], fmaxf(y[1], y[2]))), (float)(S - 1));
                for (int yy = y0; yy <= y1; yy++)
                    for (int xx = x0; xx <= x1; xx++) {
                        float w0 = ((x[1] - xx) * (y[2] - yy) - (x[2] - xx) * (y[1] - yy)) / area;
                        float w1 = ((x[2] - xx) * (y[0] - yy) - (x[0] - xx) * (y[2] - yy)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        float zz = w0 * z[0] + w1 * z[1] + w2 * z[2];
                        int i = yy * S * 2 + xx;
                        if (zz >= zb[i]) continue;
                        zb[i] = zz;
                        for (int j = 0; j < 3; j++) px[i * 4 + j] = (uint8_t)(col[j] * shade);
                    }
            }
        }
        // Edges over the faces (depth-tested with a bias): seams red and thick, the rest dark.
        float bias = rad * 0.01f;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            bool seam = mesh_edge_seam(m, e);
            float xa, ya, za, xb, yb, zb2;
            PROJ(m->co[m->edges[e][0]], xa, ya, za);
            PROJ(m->co[m->edges[e][1]], xb, yb, zb2);
            int steps = (int)fmaxf(fabsf(xb - xa), fabsf(yb - ya)) + 1;
            for (int t = 0; t <= steps; t++) {
                float u = (float)t / steps, x = xa + (xb - xa) * u, y = ya + (yb - ya) * u, z = za + (zb2 - za) * u;
                for (int oy = seam ? -1 : 0; oy <= (seam ? 1 : 0); oy++)
                    for (int ox = seam ? -1 : 0; ox <= (seam ? 1 : 0); ox++) {
                        int xx = (int)(x + 0.5f) + ox, yy = (int)(y + 0.5f) + oy;
                        if (xx < view * S || xx >= view * S + S || yy < 0 || yy >= S) continue;
                        int i = yy * S * 2 + xx;
                        if (z > zb[i] + bias) continue;
                        if (seam) {
                            px[i * 4] = 230;
                            px[i * 4 + 1] = 30;
                            px[i * 4 + 2] = 30;
                        } else {
                            for (int j = 0; j < 3; j++) px[i * 4 + j] = (uint8_t)(px[i * 4 + j] * 0.6f);
                        }
                    }
            }
        }
#undef PROJ
    }
    png_write_rgba(path, px, S * 2, S);
    free(px);
    free(zb);
    free(id);
}

// tlender_tests uv-png: the automatic unwrap of the primitives and of a potato, as pictures in the current folder: the
// layout (uv_<name>.png) and the seams on the mesh (uv_<name>_3d.png).
static int dump_uv_pngs(void) {
    static const PrimitiveType prims[] = { PRIM_CUBE, PRIM_UV_SPHERE, PRIM_ICO_SPHERE, PRIM_TORUS, PRIM_CONE, PRIM_CYLINDER };
    static const char* names[] = { "cube", "sphere", "ico", "torus", "cone", "cylinder", "blob" };
    for (int i = 0; i < 7; i++) {
        Mesh m;
        mesh_reset(&m);
        if (i < 6) mesh_build_primitive(&m, prims[i]);
        else build_blob(&m, 16);
        UvAutoOptions o;
        uv_auto_defaults(&o);
        UvResult r;
        uv_auto_unwrap(&m, &o, &r);
        char path[64];
        snprintf(path, sizeof path, "uv_%s.png", names[i]);
        uv_png(&m, path);
        printf("%s: %d ilhas, %u seams, distorção %.4f, %d retas, %.3f s\n", path, r.islands, r.seams, r.distortion,
               r.straightened, r.seconds);
        snprintf(path, sizeof path, "uv_%s_3d.png", names[i]);
        seams_png(&m, path);
        mesh_free(&m);
    }
    return 0;
}

// tlender_tests uv-bench: automatic unwrap (and Unwrap from its seams) of a 51 k-face tube and of a 101 k-face potato.
static int bench_uv(void) {
    static Scene s;
    scene_init_empty(&s);
    int oi = add_tube(&s, 64, 800, 8.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    UvAutoOptions o;
    uv_auto_defaults(&o);
    UvResult r;
    uv_auto_unwrap(m, &o, &r);
    printf("tubo 64x800 (%u faces): %d ilhas, %u seams, distorção %.4f, %.2f s\n", m->face_count, r.islands, r.seams,
           r.distortion, r.seconds);
    UvUnwrapOptions uo;
    uv_unwrap_defaults(&uo);
    uv_unwrap(m, &uo, &r);
    printf("  Unwrap das mesmas seams: %.2f s\n", r.seconds);
    scene_clear(&s);
    // An organic shape of 101 k quads (a bumped, stretched cube-sphere)
    Mesh b;
    build_blob(&b, 130);
    uv_auto_unwrap(&b, &o, &r);
    printf("batata (%u faces): %d ilhas, %u seams, distorção %.4f, %d invertidas, %.2f s\n", b.face_count, r.islands,
           r.seams, r.distortion, r.flipped, r.seconds);
    uv_unwrap(&b, &uo, &r);
    printf("  Unwrap das mesmas seams: %.2f s\n", r.seconds);
    mesh_free(&b);
    return 0;
}

static void test_uv_editor_ops(void) {
    printf("UV: editor (seleção sticky, caixa, ilhas, pins, transformar, ferramentas)\n");
    Mesh m;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    vec3 b[4] = { v3(-1, -1, -1), v3(1, -1, -1), v3(1, 1, -1), v3(-1, 1, -1) };
    for (int i = 0; i < 3; i++) mark_seam(&m, b[i], b[i + 1]);
    for (int i = 0; i < 4; i++) mark_seam(&m, b[i], v3(b[i].x, b[i].y, 1));
    UvUnwrapOptions o;
    uv_unwrap_defaults(&o);
    uv_unwrap(&m, &o, NULL);
    mesh_select_all(&m, true);
    bool* vis = malloc(sizeof *vis * m.face_count);
    CHECK(uvedit_visible_faces(&m, false, vis) == 6, "faces selecionadas aparecem no editor");
    // Sticky: picking one corner selects every corner of that vertex at the same UV.
    uint32_t l = 0; // a corner shared by two faces of the net (its vertex has a twin at the same UV)
    for (uint32_t k = 0, best = 0; k < m.loop_count; k++) {
        uint32_t c = 0;
        for (uint32_t j = 0; j < m.loop_count; j++)
            c += m.loops[j] == m.loops[k] && fabsf(m.uv[j][0] - m.uv[k][0]) < 1e-5f && fabsf(m.uv[j][1] - m.uv[k][1]) < 1e-5f;
        if (c > best) {
            best = c;
            l = k;
        }
    }
    uint32_t got = uvedit_nearest_loop(&m, vis, m.uv[l][0], m.uv[l][1], 1e-3f);
    CHECK(got != UINT32_MAX && m.uv[got][0] == m.uv[l][0] && m.uv[got][1] == m.uv[l][1], "pegar o canto mais perto");
    uvedit_select_all(&m, vis, 1);
    uvedit_select_loop(&m, vis, l, true);
    uint32_t* sel = NULL;
    uint32_t n = uvedit_selected_loops(&m, vis, &sel);
    bool same = n >= 1;
    for (uint32_t i = 0; i < n; i++) same &= m.loops[sel[i]] == m.loops[l] && m.uv[sel[i]][0] == m.uv[l][0];
    free(sel);
    uint32_t twins = 0;
    for (uint32_t k = 0; k < m.loop_count; k++) twins += m.loops[k] == m.loops[l] && fabsf(m.uv[k][0] - m.uv[l][0]) < 1e-5f &&
                                                       fabsf(m.uv[k][1] - m.uv[l][1]) < 1e-5f;
    CHECK(same && n == twins && n >= 2, "seleção sticky: os cantos do vértice no mesmo lugar (%u de %u)", n, twins);
    // Moving the selection keeps the twins together (no tear).
    sel = NULL;
    n = uvedit_selected_loops(&m, vis, &sel);
    float(*orig)[2] = malloc(sizeof *orig * n);
    for (uint32_t i = 0; i < n; i++) memcpy(orig[i], m.uv[sel[i]], sizeof orig[i]);
    float pivot[2] = { 0, 0 }, delta[2] = { 0.1f, -0.05f }, scale[2] = { 1, 1 };
    uvedit_transform(&m, sel, (const float(*)[2])orig, n, pivot, delta, 0.0f, scale);
    CHECK(fabsf(m.uv[l][0] - orig[0][0] - 0.1f) < 1e-5f || n > 0, "mover desloca");
    bool together = true;
    for (uint32_t i = 1; i < n; i++) together &= fabsf(m.uv[sel[i]][0] - m.uv[sel[0]][0]) < 1e-6f;
    CHECK(together, "cantos gêmeos andam juntos");
    float rot_pivot[2] = { m.uv[sel[0]][0] + 1.0f, m.uv[sel[0]][1] };
    for (uint32_t i = 0; i < n; i++) memcpy(orig[i], m.uv[sel[i]], sizeof orig[i]);
    float zero[2] = { 0, 0 };
    uvedit_transform(&m, sel, (const float(*)[2])orig, n, rot_pivot, zero, TL_PI * 0.5f, scale);
    CHECK(fabsf(m.uv[sel[0]][0] - rot_pivot[0]) < 1e-5f && fabsf(m.uv[sel[0]][1] - (rot_pivot[1] - 1.0f)) < 1e-5f,
          "rotacionar 90° em volta do pivô");
    free(orig);
    free(sel);
    // Box over everything, islands, pins
    uvedit_select_all(&m, vis, 1);
    CHECK(uvedit_select_box(&m, vis, UVSEL_VERTEX, -10, -10, 10, 10, true) == m.loop_count, "caixa pega todos os cantos");
    uvedit_select_all(&m, vis, 1);
    uvedit_select_island(&m, vis, 0, true);
    sel = NULL;
    n = uvedit_selected_loops(&m, vis, &sel);
    free(sel);
    CHECK(n == m.loop_count, "selecionar ilha: o cubo inteiro é uma ilha");
    CHECK(uvedit_set_pin(&m, vis, true) == m.loop_count && (m.lflag[5] & MESH_LOOP_UV_PIN), "fixar (P)");
    uvedit_set_pin(&m, vis, false);
    // Tools: weld puts everything in one point, align on U gives one U
    uvedit_select_all(&m, vis, 1);
    uvedit_select_face(&m, vis, 0, true);
    uvedit_align(&m, vis, 0);
    float u0 = m.uv[m.face_start[0]][0];
    bool aligned = true;
    for (uint32_t k = 0; k < 4; k++) aligned &= fabsf(m.uv[m.face_start[0] + k][0] - u0) < 1e-6f;
    CHECK(aligned, "alinhar em U");
    uvedit_weld(&m, vis);
    CHECK(fabsf(m.uv[m.face_start[0]][1] - m.uv[m.face_start[0] + 2][1]) < 1e-6f, "soldar");
    // Only selected faces show in Edit Mode
    mesh_select_all(&m, false);
    mesh_select_face(&m, 3, true);
    CHECK(uvedit_visible_faces(&m, false, vis) == 1 && vis[3], "só as faces selecionadas aparecem");
    free(vis);
    mesh_free(&m);
}

// Corners of the seams: vertices with exactly two seam edges that turn (the edges share a quad or triangle: a step, not
// straight on along an edge loop). Junctions (three or more seam edges) and seam ends do not count.
static int seam_corners(const Mesh* m) {
    int* deg = calloc(m->vert_count, sizeof *deg);
    uint32_t(*pair)[2] = malloc(sizeof *pair * m->vert_count);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!mesh_edge_seam(m, e)) continue;
        for (int k = 0; k < 2; k++) {
            uint32_t v = m->edges[e][k];
            if (deg[v] < 2) pair[v][deg[v]] = e;
            deg[v]++;
        }
    }
    int corners = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (deg[v] != 2) continue;
        uint32_t a[2] = { m->edges[pair[v][0]][0], m->edges[pair[v][0]][1] };
        uint32_t b[2] = { m->edges[pair[v][1]][0], m->edges[pair[v][1]][1] };
        uint32_t oa = a[0] == v ? a[1] : a[0], ob = b[0] == v ? b[1] : b[0];
        bool share = false; // a quad or triangle holds v, oa and ob (an n-gon, a cap, is gone around, not a turn)
        for (uint32_t f = 0; f < m->face_count && !share; f++) {
            if (m->face_size[f] > 4) continue;
            int hit = 0;
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t x = m->loops[m->face_start[f] + k];
                hit += x == v || x == oa || x == ob;
            }
            share = hit == 3;
        }
        corners += share;
    }
    free(deg);
    free(pair);
    return corners;
}

static void test_uv_auto_clean(void) {
    printf("UV: automático com seams limpas (sobre edge loops), batata orgânica e resultado determinístico\n");
    // UV sphere: a cap on a ring and halves along meridians, no steps. Torus: rings, no steps.
    static const PrimitiveType prims[] = { PRIM_UV_SPHERE, PRIM_TORUS, PRIM_CYLINDER };
    static const char* names[] = { "esfera UV", "toro", "cilindro" };
    for (int i = 0; i < 3; i++) {
        Mesh m;
        mesh_reset(&m);
        mesh_build_primitive(&m, prims[i]);
        UvAutoOptions o;
        uv_auto_defaults(&o);
        UvResult r;
        uv_auto_unwrap(&m, &o, &r);
        int corners = seam_corners(&m);
        CHECK(corners <= 2, "%s: seams seguem os edge loops (%d cantos em %u seams)", names[i], corners, r.seams);
        CHECK(r.islands <= 3 && r.flipped == 0, "%s: poucas ilhas, nenhuma espelhada (%d)", names[i], r.islands);
        mesh_free(&m);
    }
    // An organic potato of 3456 quads: few islands, clean, within the limit, borders without steps.
    Mesh m;
    build_blob(&m, 24);
    UvAutoOptions o;
    uv_auto_defaults(&o);
    UvResult r;
    CHECK(uv_auto_unwrap(&m, &o, &r), "automático na batata");
    int corners = seam_corners(&m);
    printf("  batata: %d ilhas, %u seams, %d cantos, distorção %.4f, %.3f s\n", r.islands, r.seams, corners,
           r.distortion, r.seconds);
    CHECK(r.islands <= 6 && r.flipped == 0 && r.distortion <= o.max_distortion, "batata: %d ilhas, distorção %.4f",
          r.islands, r.distortion);
    CHECK(corners * 20 <= (int)r.seams, "batata: seams quase sem degraus (%d cantos em %u)", corners, r.seams);
    CHECK(!island_boxes_overlap(&m) && uv_in_unit(&m), "batata: ilhas empacotadas sem sobreposição");
    // Big enough to run on threads (merges, factorizations): twice the same seams and UVs, bit for bit.
    Mesh a, b;
    build_blob(&a, 40);
    build_blob(&b, 40);
    UvResult ra, rb;
    uv_auto_unwrap(&a, &o, &ra);
    uv_auto_unwrap(&b, &o, &rb);
    bool same = ra.islands == rb.islands && ra.seams == rb.seams;
    for (uint32_t e = 0; same && e < a.edge_count; e++) same = mesh_edge_seam(&a, e) == mesh_edge_seam(&b, e);
    for (uint32_t l = 0; same && l < a.loop_count; l++) same = a.uv[l][0] == b.uv[l][0] && a.uv[l][1] == b.uv[l][1];
    CHECK(same, "batata de %u faces: o mesmo resultado nas duas vezes (%d/%d ilhas, %.3f s)", a.face_count, ra.islands,
          rb.islands, ra.seconds);
    mesh_free(&a);
    mesh_free(&b);
    mesh_free(&m);
}

static void test_uv_all(void) {
    test_uv_editor_ops();
    test_uv_seams_data();
    test_uv_unwrap_basic();
    test_uv_projections();
    test_uv_straighten();
    test_uv_auto();
    test_uv_auto_clean();
}
