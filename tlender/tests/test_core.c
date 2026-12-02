// Core tests: primitives, extrusion, deletion, topology and .tlend round trip.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "denoise.h"
#include "edit.h"
#include "fileio.h"
#include "gpu_render.h"
#include "image.h"
#include "render.h"
#include "mesh.h"
#include "mesh_select.h"
#include "platform.h"
#include "scene.h"
#include "scene_eval.h"
#include "console_log.h"
#include "cli.h"
#include "health.h"
#include "platform_files.h"
#include "py_syntax.h"
#include "recovery.h"
#include <time.h>
#include "script.h"
#include "text_doc.h"
#include "view3d.h"

#include <float.h>
#include <math.h>

static int g_failed = 0, g_checks = 0;

#define CHECK(cond, ...)                                     \
    do {                                                     \
        g_checks++;                                          \
        if (!(cond)) {                                       \
            g_failed++;                                      \
            printf("  FALHOU (%s:%d): ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                             \
            printf("\n");                                    \
        }                                                    \
    } while (0)

// Closed, consistently oriented mesh: every directed edge appears exactly once
// and its reverse appears exactly once.
static bool closed_and_consistent(const Mesh* m) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            int same = 0, reverse = 0;
            for (uint32_t g = 0; g < m->face_count; g++) {
                uint32_t gs = m->face_start[g], gn = m->face_size[g];
                for (uint32_t j = 0; j < gn; j++) {
                    uint32_t c = m->loops[gs + j], d = m->loops[gs + (j + 1) % gn];
                    if (c == a && d == b) same++;
                    if (c == b && d == a) reverse++;
                }
            }
            if (same != 1 || reverse != 1) return false;
        }
    }
    return true;
}

static Mesh* add(Scene* s, PrimitiveType t) {
    int i = scene_add_primitive(s, t, v3(0, 0, 0));
    return &s->meshes[s->objects[i].mesh];
}

static void select_where_z_above(Mesh* m, float z) {
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = m->co[i].z > z;
}

static void test_primitives(void) {
    printf("primitivas\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* cube = add(&s, PRIM_CUBE);
    CHECK(cube->vert_count == 8 && cube->edge_count == 12 && cube->face_count == 6 && cube->tri_count == 12,
          "cubo %u/%u/%u/%u", cube->vert_count, cube->edge_count, cube->face_count, cube->tri_count);
    CHECK(closed_and_consistent(cube), "cubo fechado e com orientação consistente");
    Mesh* ico = add(&s, PRIM_ICO_SPHERE);
    CHECK(ico->vert_count == 42 && ico->face_count == 80 && ico->edge_count == 120, "icoesfera %u/%u/%u", ico->vert_count,
          ico->face_count, ico->edge_count);
    CHECK(closed_and_consistent(ico), "icoesfera fechada");
    Mesh* uv = add(&s, PRIM_UV_SPHERE);
    CHECK(uv->vert_count == 482 && uv->face_count == 512, "esfera UV %u/%u", uv->vert_count, uv->face_count);
    CHECK(closed_and_consistent(uv), "esfera UV fechada");
    Mesh* cyl = add(&s, PRIM_CYLINDER);
    CHECK(cyl->vert_count == 64 && cyl->face_count == 34 && closed_and_consistent(cyl), "cilindro %u/%u", cyl->vert_count,
          cyl->face_count);
    Mesh* cone = add(&s, PRIM_CONE);
    CHECK(cone->vert_count == 33 && cone->face_count == 33 && closed_and_consistent(cone), "cone %u/%u", cone->vert_count,
          cone->face_count);
    Mesh* torus = add(&s, PRIM_TORUS);
    CHECK(torus->vert_count == 576 && torus->face_count == 576 && closed_and_consistent(torus), "toro %u/%u",
          torus->vert_count, torus->face_count);
    scene_clear(&s);
}

static void test_extrude_region(void) {
    printf("extrusão de região (face de cima do cubo)\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* m = add(&s, PRIM_CUBE);
    select_where_z_above(m, 0.5f);
    CHECK(mesh_selected_face_count(m) == 1, "uma face selecionada");
    vec3 n;
    ExtrudeResult r = mesh_extrude(m, &n);
    CHECK(r == EXTRUDE_REGION, "resultado = região");
    CHECK(fabsf(n.z - 1.0f) < 1e-5f, "normal (0,0,1), obtida (%.3f,%.3f,%.3f)", n.x, n.y, n.z);
    CHECK(m->vert_count == 12 && m->face_count == 10 && m->edge_count == 20, "contagens %u/%u/%u", m->vert_count,
          m->face_count, m->edge_count);
    CHECK(mesh_selected_vert_count(m) == 4 && mesh_selected_face_count(m) == 1, "seleção = face extrudada");
    CHECK(closed_and_consistent(m), "malha continua fechada e consistente");
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (m->vsel[i]) m->co[i].z += 1.0f;
    mesh_rebuild(m);
    CHECK(fabsf(m->bmax.z - 2.0f) < 1e-5f, "altura após mover = 2");

    printf("extrusão de duas faces vizinhas\n");
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = m->co[i].x > 0.5f; // face +X lateral inteira
    uint32_t faces_before = m->face_count;
    uint32_t sel_faces = mesh_selected_face_count(m);
    r = mesh_extrude(m, &n);
    CHECK(r == EXTRUDE_REGION && closed_and_consistent(m), "região com %u faces continua fechada", sel_faces);
    CHECK(m->face_count > faces_before, "novas faces laterais criadas");

    printf("extrusão do cubo inteiro (sem borda)\n");
    Mesh* c2 = add(&s, PRIM_CUBE);
    r = mesh_extrude(c2, &n);
    // as Blender 5.1 (measured): no selected edge has an unselected face, so the originals stay (flipped) beside the
    // copy that moves
    CHECK(r == EXTRUDE_REGION && c2->vert_count == 16 && c2->face_count == 12 && closed_and_consistent(c2),
          "sem borda: a cópia e a original invertida, como no Blender (%u/%u)", c2->vert_count, c2->face_count);
    scene_clear(&s);
}

static void test_extrude_edges(void) {
    printf("extrusão de aresta (plano)\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* m = add(&s, PRIM_PLANE);
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = m->co[i].x > 0.5f;
    CHECK(mesh_selected_edge_count(m) == 1 && mesh_selected_face_count(m) == 0, "uma aresta, nenhuma face");
    vec3 n;
    ExtrudeResult r = mesh_extrude(m, &n);
    CHECK(r == EXTRUDE_EDGES, "resultado = arestas");
    CHECK(m->vert_count == 6 && m->face_count == 2 && m->edge_count == 7, "contagens %u/%u/%u", m->vert_count,
          m->face_count, m->edge_count);
    // The new quad must traverse the shared edge opposite to the original face.
    int shared_opposite = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], fn = m->face_size[f];
        for (uint32_t i = 0; i < fn; i++) {
            uint32_t a = m->loops[s0 + i], b = m->loops[s0 + (i + 1) % fn];
            for (uint32_t g = 0; g < m->face_count; g++) {
                if (g == f) continue;
                uint32_t gs = m->face_start[g], gn = m->face_size[g];
                for (uint32_t j = 0; j < gn; j++)
                    if (m->loops[gs + j] == b && m->loops[gs + (j + 1) % gn] == a) shared_opposite++;
            }
        }
    }
    CHECK(shared_opposite == 2, "orientação consistente na aresta compartilhada");
    CHECK(mesh_extrude(&(Mesh){ 0 }, &n) == EXTRUDE_NONE, "malha vazia não extruda");
    scene_clear(&s);
}

static void test_delete(void) {
    printf("exclusão\n");
    static Scene s;
    scene_init_empty(&s);
    Mesh* m = add(&s, PRIM_CUBE);
    select_where_z_above(m, 0.5f);
    uint32_t removed = mesh_delete(m, SELECT_FACE);
    CHECK(removed == 1 && m->face_count == 5 && m->vert_count == 8 && m->edge_count == 12, "face: %u removida, %u/%u/%u",
          removed, m->vert_count, m->edge_count, m->face_count);

    Mesh* c2 = add(&s, PRIM_CUBE);
    mesh_select_all(c2, false);
    c2->vsel[0] = true;
    removed = mesh_delete(c2, SELECT_VERTEX);
    CHECK(removed == 3 && c2->face_count == 3 && c2->vert_count == 7, "vértice: %u faces removidas, %u vértices", removed,
          c2->vert_count);

    Mesh* c3 = add(&s, PRIM_CUBE);
    mesh_select_all(c3, false);
    c3->vsel[0] = c3->vsel[1] = true; // edge on the bottom front
    removed = mesh_delete(c3, SELECT_EDGE);
    CHECK(removed == 2 && c3->face_count == 4, "aresta: %u faces removidas", removed);

    Mesh* c4 = add(&s, PRIM_CUBE);
    removed = mesh_delete(c4, SELECT_VERTEX);
    CHECK(c4->vert_count == 0 && c4->face_count == 0 && c4->edge_count == 0 && c4->tri_count == 0, "tudo excluído");
    scene_clear(&s);
}

static void test_file_roundtrip(void) {
    printf("salvar/abrir .tlend\n");
    static Scene a, b;
    scene_init_default(&a);
    Mesh* m = &a.meshes[a.objects[0].mesh];
    select_where_z_above(m, 0.5f);
    vec3 n;
    mesh_extrude(m, &n);
    for (uint32_t i = 0; i < m->vert_count; i++)
        if (m->vsel[i]) m->co[i].z += 0.75f;
    mesh_rebuild(m);
    snprintf(a.objects[0].name, TL_NAME_LEN, "Cubo com espaço e acentuação");
    a.objects[1].loc = v3(1.5f, -2.25f, 3.125f);
    scene_add_primitive(&a, PRIM_TORUS, v3(4, 0, 0));
    View3D v;
    view3d_init(&v);
    v.dist = 9.5f;
    v.ortho = true;

    const char* path = "tlender_test_roundtrip.tlend";
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    View3D v2;
    view3d_init(&v2);
    CHECK(scene_load_file(&b, &v2, path, err, sizeof err), "abrir: %s", err);
    CHECK(b.object_count == a.object_count && b.active == a.active, "objetos %d/%d", b.object_count, a.object_count);
    CHECK(strcmp(b.objects[0].name, a.objects[0].name) == 0, "nome preservado: '%s'", b.objects[0].name);
    CHECK(fabsf(b.objects[1].loc.y + 2.25f) < 1e-6f, "localização preservada");
    CHECK(fabsf(v2.dist - 9.5f) < 1e-6f && v2.ortho, "vista preservada");
    for (int i = 0; i < a.object_count; i++) {
        if (a.objects[i].type != OBJ_MESH) continue;
        Mesh* ma = &a.meshes[a.objects[i].mesh];
        Mesh* mb = &b.meshes[b.objects[i].mesh];
        CHECK(ma->vert_count == mb->vert_count && ma->face_count == mb->face_count && ma->edge_count == mb->edge_count,
              "malha %d: %u/%u vs %u/%u", i, ma->vert_count, ma->face_count, mb->vert_count, mb->face_count);
        bool same = ma->vert_count == mb->vert_count;
        for (uint32_t k = 0; same && k < ma->vert_count; k++)
            same = v3_len(v3_sub(ma->co[k], mb->co[k])) < 1e-6f && ma->vsel[k] == mb->vsel[k];
        CHECK(same, "posições e seleção da malha %d preservadas", i);
    }

    // Corrupt files are rejected without crashing.
    FILE* f = tl_fopen("tlender_test_bad.tlend", "wb");
    fprintf(f, "TLENDER 1\nview 0 0 0 10 0 0 0.7 0 1\nmeshes 1\nmesh 3 1\nv 0 0 0 1\nv 1 0 0 1\nv 0 1 0 1\nf 3 0 1 7\n");
    fclose(f);
    static Scene c;
    CHECK(!scene_load_file(&c, NULL, "tlender_test_bad.tlend", err, sizeof err), "índice inválido rejeitado");
    printf("  (erro esperado: %s)\n", err);
    CHECK(!scene_load_file(&c, NULL, "nao_existe.tlend", err, sizeof err), "arquivo inexistente rejeitado");
    tl_remove_file(path);
    tl_remove_file("tlender_test_bad.tlend");
    scene_clear(&a);
    scene_clear(&b);
}

static void test_picking(void) {
    printf("seleção por clique (raio da tela)\n");
    static Scene s;
    scene_init_default(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 2200, 1300, 1, 1);
    view3d_update(&v);
    Object* cube = &s.objects[0];
    Mesh* m = &s.meshes[cube->mesh];
    float sx, sy;
    CHECK(view3d_project(&v, v3(0, 0, 1), &sx, &sy), "centro da face de cima visível");
    vec3 ro, rd;
    view3d_ray(&v, sx, sy, &ro, &rd);
    vec3 to_target = v3_norm(v3_sub(v3(0, 0, 1), ro));
    CHECK(v3_dot(to_target, rd) > 0.9999f, "raio passa pelo ponto projetado (dot %.6f)", v3_dot(to_target, rd));
    float t = object_ray_hit(&s, cube, ro, rd, NULL);
    CHECK(t > 0.0f, "raio acerta o cubo (t = %.4f)", t);
    int face = edit_pick(&v, cube, m, SELECT_FACE, sx, sy);
    CHECK(face == 1, "face de cima escolhida (obtida %d)", face);
    int vert = edit_pick(&v, cube, m, SELECT_VERTEX, sx, sy);
    CHECK(vert < 0, "nenhum vértice no centro da face (obtido %d)", vert);
    CHECK(view3d_project(&v, v3(1, 1, 1), &sx, &sy) && edit_pick(&v, cube, m, SELECT_VERTEX, sx, sy) == 6,
          "vértice (1,1,1) escolhido");
    CHECK(view3d_project(&v, v3(-1, 1, -1), &sx, &sy) && edit_pick(&v, cube, m, SELECT_VERTEX, sx, sy) < 0,
          "vértice escondido atrás do cubo não é escolhido");
    CHECK(view3d_pick(&v, &s, sx, sy) == 0, "modo objeto: cubo escolhido");
    scene_clear(&s);
}

static void wait_render(RenderJob* job, RenderStatus* st) {
    for (;;) {
        render_get_status(job, st);
        if (st->finished) return;
        double t = tl_time_seconds();
        while (tl_time_seconds() - t < 0.01) tl_yield();
    }
}

// Camera at `pos` looking straight down (-Z) or along `rot`, with a long lens to sample a tiny area.
static void add_camera(Scene* s, vec3 pos, vec3 rot, float lens) {
    int ci = scene_add_camera(s, pos, rot);
    s->objects[ci].cam_lens_mm = lens;
}

static void test_render_direct_light(void) {
    printf("render: luz direta analítica (plano sob luz pontual)\n");
    static Scene s;
    scene_init_empty(&s);
    int pi = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pi].scale = v3(50, 50, 1);
    float a = 0.6f;
    s.objects[pi].color[0] = s.objects[pi].color[1] = s.objects[pi].color[2] = a;
    float h = 3.0f, power = 500.0f;
    int li = scene_add_light(&s, v3(0, 0, h));
    s.objects[li].light_power_w = power;
    s.objects[li].light_radius = 0.0f;
    add_camera(&s, v3(0.001f, 0, 1.0f), v3(0, 0, 0), 2000.0f); // rot 0 looks down -Z
    s.render.res_x = 16;
    s.render.res_y = 16;
    s.render.res_percent = 100;
    s.render.samples = 8;
    s.render.max_bounces = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    char err[192] = "";
    RenderJob* job = render_start(&s, 4, err, sizeof err);
    CHECK(job != NULL, "render iniciou: %s", err);
    if (!job) return;
    RenderStatus st;
    wait_render(job, &st);
    CHECK(st.samples_done == 8 && !st.cancelled, "todas as amostras (%d)", st.samples_done);
    float avg[3];
    render_average(job, avg);
    float expected = a / TL_PI * (power / (4.0f * TL_PI)) / (h * h);
    CHECK(fabsf(avg[0] - expected) / expected < 0.01f, "radiância %.5f, esperada %.5f", avg[0], expected);
    render_free(job);
    scene_clear(&s);
}

static void test_render_furnace(void) {
    printf("render: teste do forno (esfera convexa, albedo 0.5, mundo = 1)\n");
    static Scene s;
    scene_init_empty(&s);
    int si = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 0, 0));
    s.objects[si].color[0] = s.objects[si].color[1] = s.objects[si].color[2] = 0.5f;
    add_camera(&s, v3(0, -6, 0), v3(TL_DEG2RAD(90.0f), 0, 0), 600.0f); // looks along +Y at the sphere
    s.render.res_x = 24;
    s.render.res_y = 24;
    s.render.res_percent = 100;
    s.render.samples = 256;
    s.render.max_bounces = 8;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    char err[192] = "";
    RenderJob* job = render_start(&s, 0, err, sizeof err);
    CHECK(job != NULL, "render iniciou: %s", err);
    if (!job) return;
    RenderStatus st;
    wait_render(job, &st);
    float avg[3];
    render_average(job, avg);
    CHECK(fabsf(avg[0] - 0.5f) < 0.01f && fabsf(avg[1] - 0.5f) < 0.01f, "radiância %.4f (esperado 0.5)", avg[0]);
    printf("  %d x %d, %d amostras, %d threads: %.2f s\n", st.width, st.height, st.samples_total, st.threads, st.elapsed);
    render_free(job);
    scene_clear(&s);
}

static void test_render_default_scene(void) {
    printf("render: cena padrão + cancelamento\n");
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10; // 192 x 108
    s.render.samples = 4;
    char err[192] = "";
    RenderJob* job = render_start(&s, 0, err, sizeof err);
    CHECK(job != NULL, "render iniciou: %s", err);
    if (!job) return;
    RenderStatus st;
    wait_render(job, &st);
    CHECK(st.width == 192 && st.height == 108 && st.samples_done == 4, "%dx%d, %d amostras", st.width, st.height,
          st.samples_done);
    float avg[3];
    render_average(job, avg);
    CHECK(avg[0] > 0.02f && avg[0] < 1.0f, "brilho médio plausível (%.4f)", avg[0]);
    uint8_t* rgba = malloc((size_t)st.width * st.height * 4);
    ColorView cv = render_color_view(&s.render);
    render_resolve(job, &cv, rgba);
    // The cube is in the middle of the frame: brighter than the dark World around it.
    uint8_t center = rgba[((size_t)(st.height / 2) * st.width + st.width / 2) * 4];
    uint8_t corner = rgba[0];
    CHECK(center > corner + 40, "cubo visível no centro (centro %u, canto %u)", center, corner);
    CHECK(png_write_rgba("tlender_test_render.png", rgba, st.width, st.height), "PNG gravado");
    FILE* f = tl_fopen("tlender_test_render.png", "rb");
    uint8_t sig[8] = { 0 };
    if (f) {
        fread(sig, 1, 8, f);
        fclose(f);
    }
    CHECK(sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G', "assinatura PNG");
    free(rgba);
    render_free(job);

    s.render.res_percent = 100;
    s.render.samples = 100000;
    job = render_start(&s, 0, err, sizeof err);
    double t0 = tl_time_seconds();
    while (tl_time_seconds() - t0 < 0.2) tl_yield();
    render_cancel(job);
    wait_render(job, &st);
    CHECK(st.cancelled && st.finished && st.samples_done < 100000, "cancelado após %d amostras", st.samples_done);
    render_free(job);

    scene_clear(&s);
    scene_init_empty(&s);
    CHECK(render_start(&s, 0, err, sizeof err) == NULL, "sem câmera: erro '%s'", err);
}

static void test_tonemap_and_v2_file(void) {
    printf("tonemap e arquivo v2\n");
    CHECK(render_tonemap(0.0f, 0.0f, VIEW_STANDARD) == 0.0f, "preto");
    CHECK(fabsf(render_tonemap(1.0f, 0.0f, VIEW_STANDARD) - 1.0f) < 1e-6f, "branco padrão");
    CHECK(fabsf(render_tonemap(0.5f, 1.0f, VIEW_STANDARD) - 1.0f) < 1e-6f, "+1 stop dobra");
    float prev = 0.0f;
    bool monotonic = true;
    for (float x = 0.001f; x < 100.0f; x *= 1.3f) {
        float y = render_tonemap(x, 0.0f, VIEW_FILMIC);
        if (y < prev) monotonic = false;
        prev = y;
    }
    CHECK(monotonic && prev < 1.0001f, "filmic monotônico e limitado");
    { // the viewport's table-based tonemap stays within one 8-bit level of the exact one
        enum { N = 4096 };
        static float c[N * 3];
        static uint8_t fast[N * 4], exact[N * 4];
        for (int i = 0; i < N * 3; i++) c[i] = powf(10.0f, -5.0f + 6.0f * (float)i / (N * 3)); // 1e-5 .. 10
        int worst = 0;
        for (int vt = 0; vt < 2; vt++) {
            render_tonemap_image_fast(c, N, 1, 0.7f, vt, fast, N);
            render_tonemap_image(c, N, 1, 0.7f, vt, exact);
            for (int i = 0; i < N * 4; i++) worst = abs(fast[i] - exact[i]) > worst ? abs(fast[i] - exact[i]) : worst;
        }
        CHECK(worst <= 1, "tonemap por tabela: diferença máxima %d nível", worst);
    }

    static Scene a, b;
    scene_init_default(&a);
    a.render.samples = 333;
    a.render.res_percent = 75;
    a.render.view_transform = VIEW_STANDARD;
    a.render.world_strength = 2.5f;
    a.objects[2].light_radius = 0.37f;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, "tlender_test_v2.tlend", err, sizeof err), "salvar v2: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_v2.tlend", err, sizeof err), "abrir v2: %s", err);
    CHECK(b.render.samples == 333 && b.render.res_percent == 75 && b.render.view_transform == VIEW_STANDARD &&
              fabsf(b.render.world_strength - 2.5f) < 1e-6f,
          "configurações de render preservadas");
    CHECK(fabsf(b.objects[2].light_radius - 0.37f) < 1e-6f && strcmp(b.objects[2].name, "Light") == 0,
          "raio da luz e nome preservados ('%s')", b.objects[2].name);
    tl_remove_file("tlender_test_v2.tlend");

    // A version 1 file (phase 2) still opens with default render settings.
    FILE* f = tl_fopen("tlender_test_v1.tlend", "wb");
    fprintf(f, "TLENDER 1\nview 0 0 0 10 0 0 0.7 0 1\nmeshes 1\nmesh 3 1\nv 0 0 0 1\nv 1 0 0 1\nv 0 1 0 1\nf 3 0 1 2\n"
               "objects 1 active 0\no 0 0 0 0 0 0 0 0 1 1 1 0.8 0.8 0.8 1 1 50 1000 1 1 1 Tri Antigo\nend\n");
    fclose(f);
    static Scene c;
    CHECK(scene_load_file(&c, NULL, "tlender_test_v1.tlend", err, sizeof err), "abrir v1: %s", err);
    CHECK(c.object_count == 1 && strcmp(c.objects[0].name, "Tri Antigo") == 0 && c.render.samples == 64,
          "v1 com padrões ('%s')", c.objects[0].name);
    tl_remove_file("tlender_test_v1.tlend");
    scene_clear(&a);
    scene_clear(&b);
    scene_clear(&c);
}

static void test_camera_view(void) {
    printf("vista pela câmera (Numpad 0)\n");
    static Scene s;
    scene_init_default(&s);
    const Object* cam = &s.objects[render_find_camera(&s)];
    mat4 m = object_matrix(cam);
    vec3 fwd = v3_scale(v3_norm(v3(m.m[8], m.m[9], m.m[10])), -1.0f);
    float hfov, vfov;
    render_camera_fov(cam->cam_lens_mm, 16.0f / 9.0f, &hfov, &vfov);
    CHECK(fabsf(TL_RAD2DEG(hfov) - 39.6f) < 0.1f, "lente 50 mm = 39,6° horizontais (%.2f°)", TL_RAD2DEG(hfov));
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1600, 900, 1, 1);
    view3d_enter_camera(&v, cam->loc, fwd, tanf(hfov * 0.5f), tanf(vfov * 0.5f));
    view3d_update(&v);
    CHECK(v3_len(v3_sub(v.eye, cam->loc)) < 1e-3f, "olho na posição da câmera");
    float sx, sy;
    view3d_project(&v, v3_add(cam->loc, v3_scale(fwd, 5.0f)), &sx, &sy);
    CHECK(fabsf(sx - 800.0f) < 0.5f && fabsf(sy - 450.0f) < 0.5f, "frente da câmera no centro (%.1f, %.1f)", sx, sy);
    CHECK(v.frame_w > 1400.0f && v.frame_w < 1600.0f && fabsf(v.frame_w / v.frame_h - 16.0f / 9.0f) < 1e-3f,
          "moldura 16:9 cabe na vista (%.0f x %.0f)", v.frame_w, v.frame_h);
    view3d_orbit(&v, 10, 0);
    CHECK(!v.camera_view && fabsf(v.fov - TL_DEG2RAD(40.0f)) < 1e-5f, "orbitar sai da vista da câmera");
    scene_clear(&s);
}

// --- GPU (ray query) and denoiser ------------------------------------------------------

static GpuDevice g_gpu;
static bool g_gpu_ok;

// The tests' GPU device. Compiled pipelines are kept in the current folder (a variant with node programs and
// volumes takes the driver ~2 min the first time), so later runs start at once.
static bool test_gpu_device(char* err, size_t err_cap) {
    if (getenv("TLENDER_TESTS_NO_GPU")) { // the CPU parts only (the GPU busy with another job: a release's suite, a bench)
        snprintf(err, err_cap, "TLENDER_TESTS_NO_GPU");
        return false;
    }
    if (!gpu_device_create_headless(&g_gpu, err, err_cap)) return false;
    gpu_device_set_pipeline_cache(&g_gpu, "tlender_tests_pipelines.bin");
    return true;
}

static float gpu_mean(GpuRenderJob* job, int w, int h, int channel) {
    float* c = malloc(sizeof(float) * 3 * (size_t)w * h);
    gpu_render_read(job, c, NULL, NULL);
    double s = 0;
    for (int i = 0; i < w * h; i++) s += c[i * 3 + channel];
    free(c);
    return (float)(s / (w * h));
}

static void test_gpu(void) {
    printf("GPU: dispositivo com ray query\n");
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("  (pulado: %s)\n", err);
        return;
    }
    printf("  %s\n", g_gpu.name);

    printf("GPU: luz direta analítica\n");
    static Scene s;
    scene_init_empty(&s);
    int pi = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pi].scale = v3(50, 50, 1);
    s.objects[pi].color[0] = s.objects[pi].color[1] = s.objects[pi].color[2] = 0.6f;
    int li = scene_add_light(&s, v3(0, 0, 3));
    s.objects[li].light_power_w = 500.0f;
    s.objects[li].light_radius = 0.0f;
    add_camera(&s, v3(0.001f, 0, 1.0f), v3(0, 0, 0), 2000.0f);
    s.render.res_x = s.render.res_y = 16;
    s.render.res_percent = 100;
    s.render.samples = 8;
    s.render.max_bounces = 0;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.0f;
    GpuRenderJob* job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    CHECK(job != NULL, "GPU iniciou: %s", err);
    if (job) {
        gpu_render_wait(job);
        float expected = 0.6f / TL_PI * (500.0f / (4.0f * TL_PI)) / 9.0f;
        float got = gpu_mean(job, 16, 16, 0);
        CHECK(fabsf(got - expected) / expected < 0.01f, "radiância %.5f, esperada %.5f", got, expected);
        gpu_render_free(job);
    }
    scene_clear(&s);

    printf("GPU: teste do forno\n");
    scene_init_empty(&s);
    int si = scene_add_primitive(&s, PRIM_ICO_SPHERE, v3(0, 0, 0));
    s.objects[si].color[0] = s.objects[si].color[1] = s.objects[si].color[2] = 0.5f;
    add_camera(&s, v3(0, -6, 0), v3(TL_DEG2RAD(90.0f), 0, 0), 600.0f);
    s.render.res_x = s.render.res_y = 64;
    s.render.res_percent = 100;
    s.render.samples = 512;
    s.render.max_bounces = 8;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    CHECK(job != NULL, "GPU iniciou: %s", err);
    if (job) {
        gpu_render_wait(job);
        float got = gpu_mean(job, 64, 64, 1);
        CHECK(fabsf(got - 0.5f) < 0.005f, "radiância %.4f (esperado 0.5)", got);
        gpu_render_free(job);
    }
    scene_clear(&s);

    printf("GPU x CPU: mesma imagem na cena padrão\n");
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 512;
    job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    RenderJob* cpu = render_start(&s, 0, err, sizeof err);
    if (job && cpu) {
        gpu_render_wait(job);
        RenderStatus st;
        wait_render(cpu, &st);
        size_t n = (size_t)st.width * st.height;
        float* a = malloc(sizeof(float) * 3 * n);
        float* b = malloc(sizeof(float) * 3 * n);
        gpu_render_read(job, a, NULL, NULL);
        render_read(cpu, b, NULL, NULL);
        double sa = 0, sb = 0;
        for (size_t i = 0; i < n * 3; i++) {
            sa += a[i];
            sb += b[i];
        }
        CHECK(fabs(sa - sb) / sb < 0.01, "brilho médio GPU %.5f x CPU %.5f", sa / (n * 3), sb / (n * 3));
        free(a);
        free(b);
    }
    gpu_render_free(job);
    render_free(cpu);

    // Rendered viewport: a new view reuses the job (scene and acceleration structures) and must give the same
    // image as a fresh job, even with a batch of the old view still in flight.
    printf("GPU: reinício com outra câmera (viewport)\n");
    RenderCamera ca, cb;
    render_camera_from_scene(&s, render_find_camera(&s), 96, 54, &ca);
    cb = ca;
    cb.pos = v3_add(ca.pos, v3(0.4f, -0.3f, 0.2f));
    cb.width = 48;
    cb.height = 27;
    GpuRenderJob* reused = gpu_render_create(&g_gpu, &s, &ca, 64, err, sizeof err);
    GpuRenderJob* fresh = gpu_render_start_ex(&g_gpu, &s, &cb, 64, err, sizeof err);
    if (reused && fresh) {
        gpu_render_step(reused); // a batch of the old camera in flight
        RenderCamera big = ca;
        big.width = 200;
        CHECK(!gpu_render_restart(reused, &big, 64), "reinício maior que o job é recusado");
        CHECK(gpu_render_restart(reused, &cb, 64), "reinício com a nova câmera");
        gpu_render_wait(reused);
        gpu_render_wait(fresh);
        RenderStatus st;
        gpu_render_get_status(reused, &st);
        CHECK(st.width == 48 && st.height == 27 && st.samples_done == 64, "reiniciado: %dx%d, %d amostras", st.width,
              st.height, st.samples_done);
        size_t n = 48 * 27 * 3;
        float* a = malloc(sizeof(float) * n);
        float* b = malloc(sizeof(float) * n);
        gpu_render_read(reused, a, NULL, NULL);
        gpu_render_read(fresh, b, NULL, NULL);
        double diff = 0, sum = 0;
        for (size_t i = 0; i < n; i++) {
            diff += fabs(a[i] - b[i]);
            sum += b[i];
        }
        CHECK(sum > 0 && diff / sum < 1e-4, "mesma imagem que um job novo (diferença %.2e)", diff / sum);
        CHECK(gpu_render_sample_seconds(reused) > 0.0 || g_gpu.timestamp_ns == 0.0f, "tempo de GPU por amostra medido");
        free(a);
        free(b);
    }
    gpu_render_free(reused);
    gpu_render_free(fresh);

    printf("GPU: cancelamento\n");
    s.render.res_percent = 100;
    s.render.samples = 1000000;
    job = gpu_render_start(&g_gpu, &s, err, sizeof err);
    if (job) {
        for (int i = 0; i < 5; i++) {
            double t = tl_time_seconds();
            while (tl_time_seconds() - t < 0.02) tl_yield();
            gpu_render_step(job);
        }
        gpu_render_cancel(job);
        gpu_render_wait(job);
        RenderStatus st;
        gpu_render_get_status(job, &st);
        CHECK(st.finished && st.cancelled && st.samples_done > 0 && st.samples_done < 1000000, "parou com %d amostras",
              st.samples_done);
        gpu_render_free(job);
    }
    scene_clear(&s);
}

static double rmse(const float* a, const float* b, size_t n) {
    double s = 0;
    for (size_t i = 0; i < n; i++) {
        // compare in display space, where noise is visible
        double d = render_tonemap(a[i], 0.0f, VIEW_FILMIC) - render_tonemap(b[i], 0.0f, VIEW_FILMIC);
        s += d * d;
    }
    return sqrt(s / (double)n);
}

static void test_denoise(void) {
    printf("denoiser (OIDN): erro em relação à referência\n");
    if (!g_gpu_ok) {
        printf("  (pulado: sem GPU)\n");
        return;
    }
    // A noisy scene: ground plane, big soft light and bright World (lots of indirect light).
    static Scene s;
    scene_init_default(&s);
    int plane = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -1));
    s.objects[plane].scale = v3(20, 20, 1);
    s.objects[2].light_radius = 1.5f;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.3f;
    s.render.res_percent = 25; // 480 x 270
    s.render.samples = 4096;
    char err[256] = "";
    GpuRenderJob* ref = gpu_render_start(&g_gpu, &s, err, sizeof err);
    s.render.samples = 4;
    GpuRenderJob* noisy = gpu_render_start(&g_gpu, &s, err, sizeof err);
    if (!ref || !noisy) {
        CHECK(false, "renders iniciaram: %s", err);
        return;
    }
    gpu_render_wait(ref);
    gpu_render_wait(noisy);
    size_t n = 480 * 270 * 3;
    float* r = malloc(sizeof(float) * n);
    float* c = malloc(sizeof(float) * n);
    float* al = malloc(sizeof(float) * n);
    float* nm = malloc(sizeof(float) * n);
    float* out = malloc(sizeof(float) * n);
    gpu_render_read(ref, r, NULL, NULL);
    gpu_render_read(noisy, c, al, nm);
    double t = tl_time_seconds();
    bool ok = denoise_image(c, al, nm, out, 480, 270, err, sizeof err);
    double first = tl_time_seconds() - t;
    t = tl_time_seconds();
    ok = ok && denoise_image(c, al, nm, out, 480, 270, err, sizeof err);
    double second = tl_time_seconds() - t;
    CHECK(ok, "OIDN executou: %s", err);
    double e_noisy = rmse(c, r, n), e_den = rmse(out, r, n);
    printf("  dispositivo OIDN: %s, 1ª chamada %.2f s, 2ª %.3f s\n", denoise_device_name(), first, second);
    printf("  RMSE 4 amostras: %.4f   com denoiser: %.4f\n", e_noisy, e_den);
    CHECK(e_noisy > 0.01, "a cena de teste é ruidosa (%.4f)", e_noisy); // Sobol sampling: less noise than white noise
    CHECK(e_den < e_noisy * 0.5, "denoiser reduz o erro pela metade ou mais");
    // Images for a visual check: noisy, denoised, reference.
    uint8_t* rgba = malloc(480 * 270 * 4);
    render_tonemap_image(c, 480, 270, 0.0f, VIEW_FILMIC, rgba);
    png_write_rgba("denoise_a_ruidosa.png", rgba, 480, 270);
    render_tonemap_image(out, 480, 270, 0.0f, VIEW_FILMIC, rgba);
    png_write_rgba("denoise_b_limpa.png", rgba, 480, 270);
    render_tonemap_image(r, 480, 270, 0.0f, VIEW_FILMIC, rgba);
    png_write_rgba("denoise_c_referencia.png", rgba, 480, 270);
    free(rgba);
    free(r);
    free(c);
    free(al);
    free(nm);
    free(out);
    gpu_render_free(ref);
    gpu_render_free(noisy);
    scene_clear(&s);
}

// --- Animation ---------------------------------------------------------------------------

static float loc_x_at(Scene* s, int o, float frame) {
    anim_evaluate_object(s, o, frame);
    return s->objects[o].loc.x;
}

static FCurve* loc_x_curve(Scene* s, int o) {
    Action* a = anim_object_action(s, o, 0, false);
    return a ? action_find_curve(a, "", CH_LOC_X, NULL) : NULL;
}

static void key_x(Scene* s, int o, float frame, float x, int interp) {
    s->objects[o].loc.x = x;
    anim_key_object(s, o, frame, KEY_LOC, 0, 0);
    FCurve* c = loc_x_curve(s, o);
    c->keys[fcurve_find_key(c, frame)].interp = (uint8_t)interp;
}

static void test_animation(void) {
    printf("animação: interpolação\n");
    static Scene s;
    scene_init_default(&s);
    int o = 0;
    key_x(&s, o, 1, 0.0f, INTERP_LINEAR);
    key_x(&s, o, 11, 10.0f, INTERP_LINEAR);
    FCurve* c = loc_x_curve(&s, o);
    CHECK(c && c->count == 2, "duas chaves");
    CHECK(fabsf(loc_x_at(&s, o, 6) - 5.0f) < 1e-5f, "linear no meio = 5 (%.4f)", s.objects[o].loc.x);
    CHECK(fabsf(loc_x_at(&s, o, 0) - 0.0f) < 1e-6f && fabsf(loc_x_at(&s, o, 50) - 10.0f) < 1e-6f, "extrapolação constante");
    c->keys[0].interp = INTERP_CONSTANT;
    CHECK(fabsf(loc_x_at(&s, o, 10.9f) - 0.0f) < 1e-6f && fabsf(loc_x_at(&s, o, 11) - 10.0f) < 1e-6f, "constante segura o valor");
    c->keys[0].interp = INTERP_BEZIER;
    CHECK(fabsf(loc_x_at(&s, o, 6) - 5.0f) < 1e-4f, "Bézier simétrica no meio = 5 (%.4f)", s.objects[o].loc.x);
    float early = loc_x_at(&s, o, 2); // linear would be 1.0 here
    CHECK(early > 0.0f && early < 0.5f, "Bézier sai devagar (ease-in): %.4f", early);

    // Monotonic keys never overshoot; extremes get flat handles.
    key_x(&s, o, 21, 12.0f, INTERP_BEZIER);
    bool inside = true;
    float prev = -1.0f;
    for (float f = 1; f <= 21; f += 0.25f) {
        float x = loc_x_at(&s, o, f);
        if (x < -1e-4f || x > 12.0f + 1e-4f || x < prev - 1e-4f) inside = false;
        prev = x;
    }
    CHECK(inside, "Bézier monotônica sem ultrapassar (0 → 10 → 12)");
    key_x(&s, o, 21, 0.0f, INTERP_BEZIER); // replace: now 0 → 10 → 0
    c = loc_x_curve(&s, o);
    CHECK(c->count == 3, "inserir no mesmo quadro substitui (%d chaves)", c->count);
    float peak = -1.0f;
    for (float f = 1; f <= 21; f += 0.25f) peak = fmaxf(peak, loc_x_at(&s, o, f));
    CHECK(fabsf(peak - 10.0f) < 1e-4f, "pico exatamente no keyframe (máximo %.4f)", peak);

    printf("animação: canais, mover e excluir chaves\n");
    s.objects[o].rot.z = 1.234f;
    anim_evaluate_object(&s, o, 5);
    CHECK(fabsf(s.objects[o].rot.z - 1.234f) < 1e-6f, "rotação sem keyframe não muda");
    CHECK(anim_target_channels(&s, o, 0, "", 0, false) == KEY_LOC, "apenas localização animada");
    AnimFilter all = { false, -1, true, -1 };
    float f;
    CHECK(anim_adjacent_key(&s, &all, 11, 1, &f) && f == 21.0f, "próxima chave = 21");
    CHECK(anim_adjacent_key(&s, &all, 11, -1, &f) && f == 1.0f, "chave anterior = 1");
    CHECK(!anim_adjacent_key(&s, &all, 21, 1, &f), "nenhuma depois da última");
    anim_keys_select_at(&s, &all, 11, false);
    anim_keys_move_selected(&s, &all, 5);
    c = loc_x_curve(&s, o);
    CHECK(c->count == 3 && fcurve_find_key(c, 16) >= 0 && fcurve_find_key(c, 11) < 0, "chave movida para 16");
    // a drag passing over a key keeps it (relatório #103: dragged over frame 21 and on to 26, the key of 21 went)
    float v21 = c->keys[2].value;
    anim_keys_move_selected(&s, &all, 5); // on frame 21 for a moment...
    anim_keys_move_selected(&s, &all, 5); // ...and on to 26
    anim_keys_merge_doubles(&s, &all);    // the drag ends
    c = loc_x_curve(&s, o);
    CHECK(c->count == 3 && fcurve_find_key(c, 21) >= 0 && fabsf(c->keys[1].value - v21) < 1e-6f && fcurve_find_key(c, 26) >= 0,
          "arrastar por cima de outra chave e seguir: ela fica (%d chaves)", c->count);
    anim_keys_move_selected(&s, &all, -5); // back onto 21, where the drag ends: it replaces that key
    anim_keys_merge_doubles(&s, &all);
    c = loc_x_curve(&s, o);
    CHECK(c->count == 2 && fabsf(c->keys[1].value - 10.0f) < 1e-6f, "soltar sobre outra chave substitui (%d)", c->count);
    anim_keys_select_at(&s, &all, 1, false);
    CHECK(anim_keys_delete_selected(&s, &all) == 3, "excluir chave selecionada (x, y e z)");
    c = loc_x_curve(&s, o);
    CHECK(c && c->count == 1, "uma chave sobra");
    CHECK(anim_unkey_object(&s, o, 21, 0) == 3 && !loc_x_curve(&s, o), "remover chaves no quadro (curvas vazias somem)");

    printf("animação: arquivo v11\n");
    s.objects[o].loc = v3(1, 2, 3);
    anim_key_object(&s, o, 1, KEY_ALL, 0, 0);
    s.objects[o].loc = v3(4, 5, 6);
    s.objects[o].rot = v3(0.1f, 0.2f, 0.3f);
    anim_key_object(&s, o, 48, KEY_ALL, 0, 0);
    c = loc_x_curve(&s, o);
    c->keys[1].interp = INTERP_LINEAR;
    c->keys[1].type = KEYTYPE_BREAKDOWN;
    c->post = EXTRAP_CYCLE;
    s.frame_start = 1;
    s.frame_end = 96;
    s.frame_current = 24;
    s.fps = 30.0f;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    static Scene b;
    CHECK(scene_save_file(&s, &v, "tlender_test_anim.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_anim.tlend", err, sizeof err), "abrir: %s", err);
    CHECK(b.frame_end == 96 && b.frame_current == 24 && b.fps == 30.0f, "intervalo e FPS preservados");
    FCurve* bc = loc_x_curve(&b, o);
    const Action* ba = anim_object_action(&b, o, 0, false);
    const FCurve* brz = ba ? action_find_curve_c(ba, "", CH_ROT_Z, NULL) : NULL;
    CHECK(bc && bc->count == 2 && bc->keys[1].interp == INTERP_LINEAR && bc->keys[1].type == KEYTYPE_BREAKDOWN &&
              bc->post == EXTRAP_CYCLE && brz && fabsf(brz->keys[1].value - 0.3f) < 1e-6f,
          "curvas preservadas (%d)", bc ? bc->count : -1);
    // Loading evaluates the animation at the current frame (24, between 1 and 48).
    anim_evaluate_object(&s, o, 24);
    CHECK(v3_len(v3_sub(b.objects[o].loc, s.objects[o].loc)) < 1e-5f, "objeto avaliado no quadro atual ao abrir");
    tl_remove_file("tlender_test_anim.tlend");
    scene_clear(&s);
    scene_clear(&b);
}

// `tlender_tests bench`: default scene, 960x540, 64 samples, 4 bounces (same as the Cycles comparison).
static int bench(void) {
    static Scene s;
    scene_init_default(&s);
    for (int run = 1; run <= 2; run++) {
        char err[192] = "";
        RenderJob* job = render_start(&s, 0, err, sizeof err);
        if (!job) { printf("erro: %s\n", err); return 1; }
        RenderStatus st;
        wait_render(job, &st);
        printf("BENCH Tlender run %d: %.2f s (%dx%d, %d amostras, %d threads)\n", run, st.elapsed, st.width, st.height,
               st.samples_total, st.threads);
        render_free(job);
    }
    scene_clear(&s);
    return 0;
}

// Heavy benchmark scene. bench_cycles_heavy.py builds the identical scene in Blender.
static float frac(float x) { return x - floorf(x); }

static void build_heavy_scene(Scene* s) {
    scene_init_empty(s);
    int plane = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[plane].scale = v3(40, 40, 1);
    for (int i = 0; i < 20; i++)
        for (int j = 0; j < 20; j++) {
            int o = scene_add_uv_sphere(s, 64, 32, 1.0f, v3((i - 9.5f) * 2.6f, (j - 9.5f) * 2.6f, 1.0f));
            float* c = s->objects[o].color;
            c[0] = 0.25f + 0.6f * frac(i * 0.37f + 0.1f);
            c[1] = 0.25f + 0.6f * frac(j * 0.53f + 0.2f);
            c[2] = 0.25f + 0.6f * frac((i + j) * 0.29f + 0.3f);
        }
    struct { vec3 p; float w, r, c[3]; } L[3] = { { { 0, 0, 14 }, 6000, 1.0f, { 1, 1, 1 } },
                                                 { { -20, -14, 7 }, 3000, 0.5f, { 1, 0.85f, 0.7f } },
                                                 { { 18, 16, 9 }, 2500, 0.5f, { 0.7f, 0.8f, 1 } } };
    for (int i = 0; i < 3; i++) {
        int li = scene_add_light(s, L[i].p);
        s->objects[li].light_power_w = L[i].w;
        s->objects[li].light_radius = L[i].r;
        memcpy(s->objects[li].light_color, L[i].c, sizeof L[i].c);
    }
    int ci = scene_add_camera(s, v3(0, -38, 22), v3(atan2f(38.0f, 22.0f), 0, 0));
    s->objects[ci].cam_lens_mm = 35.0f;
    s->render.res_x = 1920;
    s->render.res_y = 1080;
    s->render.res_percent = 100;
    s->render.max_bounces = 4;
    s->render.view_transform = VIEW_STANDARD;
}

static void save_png(const float* color, int w, int h, const char* path) {
    uint8_t* rgba = malloc((size_t)w * h * 4);
    render_tonemap_image(color, w, h, 0.0f, VIEW_STANDARD, rgba);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
}

// `tlender_tests bench-heavy [cpu]`: GPU 256 spp, GPU 32 spp + OIDN, and (with "cpu") CPU 64 spp.
static int bench_heavy(bool with_cpu) {
    static Scene s;
    double t0 = tl_time_seconds();
    build_heavy_scene(&s);
    if (getenv("TLENDER_BENCH_BOX")) s.render.filter_type = PIXEL_FILTER_BOX, s.render.filter_width = 1.0f; // the filter before v60
    SceneStats st0 = scene_stats(&s);
    printf("cena: %d objetos, %u triângulos (construída em %.2f s)\n", st0.objects, st0.tris, tl_time_seconds() - t0);
    char err[256] = "";
    GpuDevice dev;
    if (!gpu_device_create_headless(&dev, err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    size_t px = 1920 * 1080;
    float* color = malloc(px * 12);
    float* albedo = malloc(px * 12);
    float* normal = malloc(px * 12);
    float* out = malloc(px * 12);
    int spp[2] = { 256, 32 };
    for (int k = 0; k < 2; k++) {
        s.render.samples = spp[k];
        for (int run = 1; run <= 2; run++) {
            GpuRenderJob* job = gpu_render_start(&dev, &s, err, sizeof err);
            if (!job) { printf("erro: %s\n", err); return 1; }
            gpu_render_wait(job);
            RenderStatus st;
            gpu_render_get_status(job, &st);
            gpu_render_read(job, color, albedo, normal);
            double td = 0.0;
            if (spp[k] == 32) {
                double t = tl_time_seconds();
                denoise_image(color, albedo, normal, out, 1920, 1080, err, sizeof err);
                td = tl_time_seconds() - t;
            }
            printf("BENCH Tlender GPU %3d spp run %d: render %.2f s%s", spp[k], run, st.elapsed, td > 0 ? "" : "\n");
            if (td > 0) printf(" + OIDN %.2f s = %.2f s\n", td, st.elapsed + td);
            if (run == 2) save_png(spp[k] == 32 ? out : color, 1920, 1080,
                                   spp[k] == 32 ? "tlender_gpu_32spp_oidn.png" : "tlender_gpu_256spp.png");
            gpu_render_free(job);
        }
    }
    if (with_cpu) {
        s.render.samples = 64;
        RenderJob* job = render_start(&s, 0, err, sizeof err);
        RenderStatus st;
        wait_render(job, &st);
        printf("BENCH Tlender CPU  64 spp run 1: render %.2f s (%d threads)\n", st.elapsed, st.threads);
        render_read(job, color, NULL, NULL);
        save_png(color, 1920, 1080, "tlender_cpu_64spp.png");
        render_free(job);
    }
    free(color);
    free(albedo);
    free(normal);
    free(out);
    gpu_device_destroy(&dev);
    denoise_shutdown();
    scene_clear(&s);
    return 0;
}

#include "test_shading.c"
#include "test_prefs.c"
#include "test_i18n.c"
#include "test_renderx.c"
#include "test_tasks.c"
#include "test_armature.c"
#include "test_usability.c"
#include "test_facilidade.c"
#include "test_pick.c"
#include "test_bbone.c"
#include "test_xform.c"
#include "test_overlays.c"
#include "test_uv.c"
#include "test_viewtex.c"
#include "test_imagelib.c"
#include "test_extdata.c"
#include "test_imgformats.c"
#include "test_viewsolid.c"
#include "test_anim.c"
#include "test_rig.c"
#include "test_animprop.c"
#include "test_docs.c"
#include "test_mirror.c"
#include "test_bone_shapes.c"
#include "test_rigperf.c"
#include "test_perfscene.c" // perf-scene <file> [objects]: many separate meshes + a character with long stacks over an armature
#include "test_evalfile.c" // eval-file <file> [frames]: a user's scene played, saved and copied for undo, measured
#include "test_fingercheck.c"
#include "test_feetcheck.c"
#include "test_hipscheck.c" // hips-check <file> [source] [target] [refazer]: the flicks of the pelvis in a retargeted take // feet-check <file> [source] [target] [refazer]: how much the feet slide in a retargeted take // finger-check <file> [source] [target]: the fingers of a retargeted take, frame by frame
#include "test_rigphys.c"
#include "test_bonesim.c"
#include "test_bonecol_probe.c" // bonecol-probe <file> [frames]: simulated bones colliding, measured
#include "test_rig_inspect.c" // rig-inspect <file>: what the Retarget finds in a character (read only)
#include "test_autorig.c"
#include "test_rigging.c"
#include "test_blend_import.c"
#include "test_blend_materials.c"
#include "test_blend_export.c"
#include "test_blend_roundtrip.c"
#include "test_blend_resto.c" // the .blend one to one: properties of every kind, Edge Split...
#include "test_io_common.c"
#include "test_io_fbx.c"
#include "test_io_gltf.c"
#include "test_io_rasset.c"
#include "test_tlend_engine.c"
#include "test_rigreport.c"
#include "test_vrm.c"
#include "test_io_usd.c"
#include "test_io_abc.c"
#include "test_io_obj.c"
#include "test_smooth.c"
#include "test_modeling.c"
#include "test_anim_editors.c"
#include "test_f1_anim.c"
#include "test_f2_nla.c"
#include "test_animtl.c"
#include "test_anim_ui.c"
#include "test_an_espacos.c"
#include "test_an_visual.c"
#include "test_nodes.c"
#include "test_interface.c"
#include "test_modeling_icons.c" // MR-A: the two-tone modeling icons and their review sheet
#include "test_interaction.c"
#include "test_contas.c"
#include "test_limites.c"
#include "test_themes.c"
#include "test_ui_profile.c"
#include "test_maya2.c" // F2-11 part A: the Maya mode (MI7 icons per profile, MI7a, MI13, MI18, MI19)
#include "test_object_ops.c"
#include "test_cli.c"
#include "test_shots.c" // P4: shots, the queue of an episode, accumulation, the final movie
#include "test_camcut.c" // camera markers (Ctrl+B in the timeline): the cut of the timeline
#include "test_scenes.c" // Scenes and View Layers: several scenes, the scene inside another, the round trips
#include "test_blend_camera.c" // cameras and camera cuts of the .blend one to one (every version)
#include "test_takes.c" // I37: the Take System
#include "test_episode.c" // I49: the episode panel's data
#include "test_text3d.c" // I28: 3D text, Loft, Spline Wrap
#include "test_geonodes.c" // M2: Geometry Nodes
#include "test_f4_modelagem.c" // F4-8: I26, I27, I30, I31, I43, I44
#include "test_health.c"
#include "test_kernel_cache.c"
#include "test_script.c"
#include "extension.h"
#include "zip_read.h"
#include "test_extension.c"
#include "test_text.c"
#include "test_udim.c"
#include "test_video.c"
#include "test_tracking.c"
#include "test_realscan.c" // RealScan camera tracking import (tlender_tests realscan <tracking.json>)
#include "test_realscan_compare.c" // B0: the same take through the RealScan and the Tlender (tlender_tests realscan-compare <tomada>)
#include "test_artake.c" // B4: the ARCore take (tlender_tests artake [take folder])
#include "test_roto.c"
#include "test_key.c" // the key: pins -> trimap -> matting (after test_roto.c)
#include "test_key_a2.c" // the key A2: foreground color, screen, steadiness, export (after test_key.c)
#include "test_keyplane.c" // the key's image plane in front of the tracking camera, its areas (after test_key.c)
#include "test_roto_speed.c" // the automatic roto's job thread, the two passes, the early stop (after test_key.c)
#include "test_key_pbr.c" // the key's PBR maps and the plane lit by the scene with them (after test_keyplane.c)
#include "test_mocap_nn.c"
#include "test_mocap_metrics.c" // MC4: the mocap bench (takes rendered with a known truth) and its metrics
#include "test_mocap_body.c" // MC5: the body in several cameras (calibration, triangulation, the skeleton solver)
#include "test_mocap_face.c" // MC7: the face of the video mocap (tracker, solver onto shape keys / face bones / controls)
#include "test_mocap_hands.c" // MC8: the mocap's hands and fingers (solver, bench of gestures, the hand network)
#include "test_mocap_mono.c" // MC6: the body from one camera, measured on the MC4 bench
#include "test_mocap_tab.c" // MC11: the Mocap tab (the QR code, the six steps on the bench, Aplicar)
#include "test_mocap_video.c" // the Mocap tab's steps on a real video (mocap-video <file> [dir])
#include "test_mocap_engine.c"  // RG: RGB MoCap's code as the engine (mocap-engine)
#include "test_mocap_people.c"  // RG4: Find person and several people on the Mocap tab (mocap-people)
#include "test_mocap_engine_fit.c" // RG4: "Ajustar à imagem" and the camera preview (mocap-engine-fit)
#include "test_mocap_engine_body.c" // RG: the "Boneco 3D" of the mocap result (mocap-engine-body)
#include "test_mocap_rotate.c" // the Mocap tab: turning the video, the progress bar (mocap-rotate, mocap-progress)
#include "test_mocap_videos.c" // several videos on the Mocap tab: the list, the angles fused (mocap-videos)
#include "test_mocap_manager.c" // RG3: Preferences > AI > Mocap, the model manager (mocap-manager)
#include "test_mocap_rg4.c" // RG4: the Mocap tab's contacts timeline, face and export (mocap-rg4 [real])
#include "test_mocap_clean.c" // MC9: the mocap's cleanup (impacts kept, contacts held, light physics, quality, redo, layer)
#include "test_ik.c"
#include "test_blend_rigs.c"
#include "test_blend_drivers.c" // drivers of a .blend against Blender, import and export
#include "test_colormgmt.c"
#include "test_imageout.c"
#include "test_editperf.c"
#include "test_mesh_attr.c"
#include "test_pipeline.c"
#include "test_compositor.c"
#include "test_simnodes_tree.c"
#include "test_clipboard.c"
#include "test_assets.c"
#include "test_merge.c"
#include "test_shapekeys.c"
#include "test_curve.c"
#include "test_hs.c"
#include "test_mrchanfro.c" // MR-D: Quad Chamfer, Unbevel, Rebevel, falloffs, click action center
#include "test_meshtools.c"
#include "test_mrcorte.c"
#include "test_modifiers.c"
#include "test_vpaint.c"
#include "test_mod_f2.c"
#include "test_deformers.c"
#include "test_mode_ops.c"
#include "test_sculpt.c"
#include "test_hair.c"
#include "test_hairshade.c"
#include "test_simnodes.c"
#include "test_shpreview.c"
#include "test_matux.c" // the materials experience (2026-11-14)
#include "test_motion.c"
#include "test_world.c"
#include "test_sky.c"
#include "test_particles.c"
#include "test_collections.c"
#include "test_sim.c"
#include "test_liquid.c"
#include "test_rigid.c"
#include "test_granular.c"
#include "test_destruction.c"
#include "test_grass.c"
#include "test_voxel.c"
#include "test_crowd.c"
#include "test_vdb.c"
#include "test_smoke.c"
#include "test_cloth.c"
#include "../src/sim_bake.h"
#include "../src/simcache.h"
#include "test_f1_simcache.c"
#include "../src/sdf_gpu.h"
#include "../src/sim_sdf.h"
#include "test_f2_sdfcol.c" // S2: colliders as signed distance grids made on the GPU from the skinning
#include "../src/sim_brush.h"
#include "test_f2_simdir.c" // S29: directed simulation (shape target, hold the frame, velocity brush)
#include "../src/cloth_tear.h"
#include "test_f2_clothprod.c" // S20: production cloth (tearing, cutting, internal springs)
#include "../src/crowd_hazard.h"
#include "test_f2_crowdflee.c" // S28a: the crowd runs from fire and water
#include "test_surface_fx.c"
#include "test_meshmaps.c"
#include "test_texgen.c"
#include "test_retopo.c"
#include "test_texturing.c"
#include "test_realtime.c"
#include "test_rt_churn.c" // auditoria de crashes, correção 3: importar e apagar na vista em tempo real
#include "test_rt_heavy.c"
#include "test_dlss.c"
#include "test_rt_temporal.c"
#include "test_rt_final.c" // 0.11: the final renders stage by stage
#include "test_denoise_temporal.c" // Ctrl+F12: the path tracers' temporal denoise
#include "test_lighting.c"
#include "test_thinfilm.c" // A4: the Principled's thin film against Cycles
#include "test_cryptomatte.c" // M5b: Cryptomatte passes, mattes and the EXR
#include "test_deep_exr.c" // P5: deep EXR samples and file
#include "test_volaov.c" // S36: the Volume pass
#include "test_simfix.c"
#include "test_crash.c"
#include "test_undo_guard.c" // undo: a state whole or none without memory, the memory limit
#include "test_appupdate.c" // P1: version, notes, icon, updater, uploads
#include "test_usage.c"     // anonymous usage statistics: UUID, consent, ping, heartbeat
#include "test_mcp.c"       // the MCP server for AI clients and the API reference
#include "test_mcp_mesh.c"
#include "test_mcp_meshop.c"
#include "test_mcp_uv.c"
#include "test_mcp_view.c"
#include "test_mcp_world.c"
#include "test_mcp_anim.c"
#include "test_mcp_rig.c"
#include "test_mcp_rigctl.c"
#include "test_mcp_conrest.c"
#include "test_mcp_sculpt.c"
#include "test_mcp_paint.c"
#include "test_mcp_nodes.c"
#include "test_mcp_object.c"
#include "test_mcp_wnormal.c"
#include "test_mcp_nodegroup.c"
#include "test_mcp_all.c"
#include "test_mcp_camera.c"
#include "test_pointiness.c" // the Geometry node's Pointiness
#include "test_shgroup.c"    // shader node groups
#include "test_viewport.c"
#include "test_fluidez.c"
#include "test_rain.c" // wave 0.10: the rain while things move, the wetness mask, the running drops
#include "test_rain2.c" // wave 0.11: the moving objects under the rain, the Wet and Snow nodes, snow, force fields
#include "test_multiedit.c"
#include "test_gesture.c" // one gesture, one undo step (app_gesture.c; uses test_multiedit.c's undo_push)
#include "test_audio.c"
#include "test_vse.c" // 0.13: the video editor (the sequencer's picture strips)
#include "test_camera.c"
#include "test_varredura.c"
#include "test_simperf.c"
#include "test_shading_s1.c"
#include "test_shading_motor.c" // 2026-11-14: Toon, Metallic, Refraction, dispersion, Layer Shader (after test_shading_s1.c)
#include "test_geonodes2.c" // P2, M2d, M2e (after test_shading_s1.c: the kernel's noise)
#include "test_fur.c"
#include "test_psys_hair.c"
#include "test_curves_hair.c"
#include "test_volumetrics.c"
#include "test_f2_mbsim.c" // S35: motion blur of volumes, particles, hair and instances
#include "test_f2_shaping.c" // S9: Disturbance, Shredding and the look after the simulation
#include "../src/fire_light.h"
#include "../src/rt_vol.h"
#include "test_f2_firelight.c" // S11: fire as a light source, volumes lit by several lights in the viewport
#include "test_f2_stylized.c" // S31: the toon volume, the magic trail, divine light
#include "test_f2_whitewater.c" // S16: the liquid's whitewater on the GPU, the foam shader
#include "../src/ocean.h"
#include "test_f2_ocean.c" // S15: the FFT ocean, its LOD, the boat's wake, the FLIP tank in it
#include "../src/vfx_recipes.h"
#include "test_f2_recipes.c" // S32: the one-click VFX recipes
#include "test_skyfog.c" // 0.10: the sky presets in every engine, the World's volumetric fog
#include "test_storm.c"  // 0.11: storm clouds, lightning, the wind, the weather presets
#include "test_estabilidade.c"
#include "test_am.c" // the plan's "Pose e movimento" block (AM33: the regression of the conventional animation)
#include "test_playcache.c" // I9: cached playback (the rig graph's memo)
#include "test_skinlayers.c" // I19: skin weights in layers, transfer, locks, Geodesic Voxel Bind
#include "test_poseinterp.c" // I22: correctives by pose (Pose Interpolator by RBF, corrective made in the pose)
#include "test_lipsync.c"    // I16: lip sync in Portuguese
#include "test_am2.c" // the same block, second part: AM4 the full-body solver, AM5, AM6, AM31, AM30
#include "test_am3.c" // the same block, stage 2: AM10, AM7, AM11, AM13, AM14, AM8, AM29, AM9
#include "test_history.c" // F2-11 part B (Maya mode, data): MI31 pivots apart from the origin, MI29 construction history
#include "test_livecap.c" // I15: live capture by the VMC protocol, the take into keys
#include "test_mocap_take.c" // MC1: the mocap take, its sources (webcam, phone over the network) and the .tlmocap
#include "test_vcam.c"       // the phone as a virtual camera: the math, the cuts, the take, the link
#include "test_mocap_sync.c" // MC2: mocap by video, the sources' clocks (sound, brightness, movement, marks)
#include "test_mocap_retarget.c" // MC10: the mocap on characters (ready skeleton, retarget, faces, take, live, .rasset)
#include "test_f4_usd.c" // F4-4: USD, materials and caches (P6 USD in layers and MaterialX...)
#include "test_f4_tex.c" // F4-4, second part: S12 flipbooks for games, I33 texture graph, I34 texture transfer
#include "test_f4_arquivos.c" // F4-6: files and video (M6a .blend 2.7x, M6b, M6d, M6e, A8, M5d)
#include "test_desempenho.c" // a user's animated scene in the viewport: evaluation by stage in playback and scrub
#include "test_f6_pipeline.c" // F6: the round trip with Blender (FBX, USD, Alembic, glTF)
#include "test_gpencil.c" // F7: Grease Pencil
#include "test_gpencil_bench.c" // its costs without a window (not in the suite)

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0); // progress shows even when the output goes to a file
    argv = tl_utf8_argv(argc, argv); // file paths with accents
    if (argc > 0 && argv[0] && argv[0][0]) g_dlss_tests_exe = argv[0]; // (test_dlss_validation runs it as a child)
    if (argc > 1 && strcmp(argv[1], "bench") == 0) return bench();
    if (argc > 2 && strcmp(argv[1], "despike-test") == 0) return despike_project(argv[2], argc > 3 ? argv[3] : "corrected_initial");
    if (argc > 1 && strcmp(argv[1], "despike-test") == 0) return despike_test(); // mocap_rig_motion_despike
    if (argc > 2 && strcmp(argv[1], "hips-check") == 0) return hips_check(argv[2], argc > 3 && strcmp(argv[3], "-") ? argv[3] : NULL, argc > 4 && strcmp(argv[4], "-") ? argv[4] : NULL, argc > 5 && strcmp(argv[5], "refazer") == 0);
    if (argc > 2 && strcmp(argv[1], "feet-check") == 0) return feet_check(argv[2], argc > 3 && strcmp(argv[3], "-") ? argv[3] : NULL, argc > 4 && strcmp(argv[4], "-") ? argv[4] : NULL, argc > 5 && strcmp(argv[5], "refazer") == 0);
    if (argc > 2 && strcmp(argv[1], "finger-check") == 0) return finger_check(argv[2], argc > 3 && strcmp(argv[3], "-") ? argv[3] : NULL, argc > 4 && strcmp(argv[4], "-") ? argv[4] : NULL, argc > 5 && strcmp(argv[5], "refazer") == 0);
    if (argc > 2 && strcmp(argv[1], "eval-file") == 0) return eval_file(argv[2], argc > 3 ? atoi(argv[3]) : 60, argc > 4 ? argv[4] : NULL);
    if (argc > 1 && strcmp(argv[1], "bench-heavy") == 0) return bench_heavy(argc > 2 && strcmp(argv[2], "cpu") == 0);
    if (argc > 1 && strcmp(argv[1], "bench-rt") == 0) return bench_rt(argc > 2 ? atoi(argv[2]) : 200);
    if (argc > 1 && strcmp(argv[1], "bench-rt-heavy") == 0) return bench_rt_heavy(argc > 2 ? atoi(argv[2]) : 200);
    if (argc > 2 && strcmp(argv[1], "rt-heavy-scene") == 0) return rt_heavy_scene_file(argv[2], argc > 3 ? atoi(argv[3]) : 1);
    if (argc > 1 && strcmp(argv[1], "rtlod") == 0) { // only the Nanite, the quick F12 and the view modes
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_rt_heavy_all();
        if (g_gpu_ok) { rt_device_release(&g_gpu); gpu_device_destroy(&g_gpu); }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "rt-png") == 0) return rt_png(argv[2], argc > 3 ? atoi(argv[3]) : 64);
    if (argc > 2 && strcmp(argv[1], "rt-scene") == 0) return rt_scene_file(argv[2]);
    if (argc > 2 && strcmp(argv[1], "dlss-scene") == 0) return dlss_scene_file(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-dlss") == 0) return bench_dlss(argc > 2 ? atoi(argv[2]) : 1920, argc > 3 ? atoi(argv[3]) : 1080);
    if (argc > 1 && strcmp(argv[1], "dlss-vuid") == 0) { // only the validation layer over the `dlss` mode (a child)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) {
            dlss_init(g_gpu.instance, g_gpu.gpu, g_gpu.device, "tlender_tests_ngx");
            test_dlss_validation();
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "dlss") == 0) { // only DLSS
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_dlss_all();
        if (g_gpu_ok) {
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "fur") == 0) {
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_fur_all();
        if (g_gpu_ok) {
            rt_device_release(&g_gpu);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "fur-unedited") == 0) {
        test_fur_unedited();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "psys-hair") == 0) {
        test_psys_hair_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "curves-hair") == 0) {
        test_curves_hair_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "curves-hair-cmp") == 0) return curves_hair_cmp_cli(argv[2], argv[3]);
    if (argc > 3 && strcmp(argv[1], "psys-hair-cmp") == 0) return psys_hair_cmp_cli(argv[2], argv[3]);
    if (argc > 3 && strcmp(argv[1], "psys-hair-export") == 0) return psys_hair_export_cli(argv[2], argv[3], argc > 4 ? atoi(argv[4]) : 0);
    if (argc > 3 && strcmp(argv[1], "blend-struct") == 0) return blend_struct_dump(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-fur") == 0) return bench_fur(argc, argv);
    if (argc > 2 && strcmp(argv[1], "fur-scene") == 0) return fur_scene_file(argv[2], argc > 3 ? atof(argv[3]) : 1.0, argc > 4 && atoi(argv[4]) != 0);
    if (argc > 2 && strcmp(argv[1], "bench-rt-near") == 0)
        return bench_rt_near(argv[2], argc > 3 ? atoi(argv[3]) : 1400, argc > 4 ? atoi(argv[4]) : 1150);
    if (argc > 1 && strcmp(argv[1], "bench-rt-hot") == 0) return bench_rt_hot(argc > 2 ? atoi(argv[2]) : 960, argc > 3 ? atoi(argv[3]) : 540);
    if (argc > 1 && strcmp(argv[1], "bench-rt-final") == 0)
        return bench_rt_final(argc > 2 ? argv[2] : "demo", argc > 3 ? atoi(argv[3]) : 8, !(argc > 4 && strcmp(argv[4], "rapido") == 0));
    if (argc > 2 && strcmp(argv[1], "bench-rt-anim") == 0) return bench_rt_anim(argv[2], argc > 3 ? atoi(argv[3]) : 120);
    if (argc > 3 && strcmp(argv[1], "rt-dyn-scene") == 0) return rt_dyn_scene(argv[2], argv[3], argc > 4 ? atoi(argv[4]) : 48);
    if (argc > 1 && strcmp(argv[1], "rtchurn") == 0) { // the Real-Time view: an OBJ imported and deleted again and again
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) {
            rt_test_device();
            rt_wait_modules();
            test_rt_churn();
            rt_device_release(&g_gpu);
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        } else
            printf("  (sem GPU com ray tracing: pulado)\n");
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "realtime") == 0) { // only the Real-Time engine
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_realtime_all();
        test_rt_heavy_all();
        test_rt_temporal_all();
        test_rt_final_all();
        if (g_gpu_ok) {
            rt_device_release(&g_gpu);
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "denoise-temporal") == 0) { // the path tracers' temporal denoise of an animation
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_denoise_temporal_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rtfinal") == 0) { // only the quick final renders and DLSS's hot pixels (0.11)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_rt_final_all();
        if (g_gpu_ok) {
            rt_device_release(&g_gpu);
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rttemporal") == 0) { // only the upscalers and the temporal accumulation
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_rt_temporal_all();
        if (g_gpu_ok) {
            rt_device_release(&g_gpu);
            dlss_shutdown(g_gpu.device);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-x") == 0) return bench_x(argc > 2 && strcmp(argv[2], "sweep") == 0);
    if (argc > 1 && strcmp(argv[1], "bench-adaptive") == 0) return bench_adaptive(); // the Ray Tracing's Noise Threshold
    if (argc > 1 && strcmp(argv[1], "bench-bluenoise") == 0) return bench_bluenoise(); // blue noise across the screen
    if (argc > 1 && strcmp(argv[1], "bench-lights") == 0) return bench_lights(argc > 2 ? atoi(argv[2]) : 16); // light tree
    if (argc > 1 && strcmp(argv[1], "bench-nodes") == 0) return bench_nodes(argc > 2 && strcmp(argv[2], "vol") == 0);
    if (argc > 1 && strcmp(argv[1], "pipelines") == 0) { // time of each path tracer pipeline (driver compile)
        char err[256] = "";
        if (!gpu_device_create_headless(&g_gpu, err, sizeof err)) return 1;
        if (argc > 3 && strcmp(argv[3], "-") != 0) gpu_device_set_pipeline_cache(&g_gpu, argv[3]); // pipelines <variant> <cache|-> [groups]
        unsigned groups = argc > 4 ? (unsigned)strtoul(argv[4], NULL, 0) : SVMG_ALL; // the node groups (SVMG_*)
        for (int v = 0; v < (argc > 2 ? 512 : 32); v++) { // 64: the hair / extended module, 128 light extras, 256 subsurface
            if (argc > 2 && atoi(argv[2]) != v) continue;
            double t0 = tl_time_seconds();
            bool ok = gpu_device_prepare_pipeline_groups(&g_gpu, v, groups);
            printf("grupos 0x%04x, variante %3d (sss %d extras %d estendido %d suave %d rx %d luzes %d nodes %d volumes %d): %s %.2f s\n", groups, v, v >> 8 & 1, v >> 7 & 1, v >> 6 & 1,
                   v >> 4 & 1, v >> 3 & 1, v >> 2 & 1, v >> 1 & 1, v & 1, ok ? "ok" : "FALHOU", tl_time_seconds() - t0);
        }
        gpu_device_destroy(&g_gpu);
        return 0;
    }
    if (argc > 2 && strcmp(argv[1], "pipeline-file") == 0) { // compile time of a module from a SPIR-V file (no cache)
        char err[256] = "";
        if (!gpu_device_create_headless(&g_gpu, err, sizeof err)) return 1;
        int consts[6] = { 1, 0, 1, 0, 0, 0xFFFF }; // lamps, Render X, smooth, spheres, hair, node groups
        bool fast = strcmp(argv[argc - 1], "fast") == 0; // VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT
        for (int k = 0; k < 6 && 3 + k < argc - (fast ? 1 : 0); k++) consts[k] = (int)strtoul(argv[3 + k], NULL, 0);
        double t = gpu_device_compile_spirv_file(&g_gpu, argv[2], consts, fast);
        printf("%s: %s %.2f s\n", argv[2], t >= 0 ? "ok" : "FALHOU", t);
        gpu_device_destroy(&g_gpu);
        return t >= 0 ? 0 : 1;
    }
    if (argc > 1 && strcmp(argv[1], "volume") == 0) { // only the node-driven volume tests
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_volume_node_density();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "armature") == 0) { // only parenting, armatures and Weight Paint
        test_armature_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-weights") == 0) return bench_weights();
    if (argc > 1 && strcmp(argv[1], "clipboard") == 0) { // only Shift+D and the copy / paste buffers
        test_clipboard_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "clipboard-bench") == 0) return bench_clipboard();
    if (argc > 1 && strcmp(argv[1], "assets") == 0) { // only the asset libraries (packs, index, search, types, thumbnails)
        test_assets_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-assets") == 0) return bench_assets(argc > 2 ? atoi(argv[2]) : 100000);
    if (argc > 2 && strcmp(argv[1], "assets-library") == 0) return assets_library_scene(argv[2], argc > 3 ? atoi(argv[3]) : 50000);
    if (argc > 1 && strcmp(argv[1], "bbone") == 0) { // only the Bendy Bones
        test_bbone_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "overlays") == 0) { // only the viewport shading, overlays and gizmos
        test_overlays_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "multiedit-scene") == 0) return make_multiedit_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-multiedit") == 0) return bench_multiedit(argc > 2 ? atoi(argv[2]) : 1000);
    if (argc > 1 && strcmp(argv[1], "multiedit") == 0) { // multi-object Edit Mode, On Cage, hiding, Local View, slide
        test_multiedit_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "xform") == 0) { // only the pivot points and transform orientations
        test_xform_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-bbone") == 0) return bench_bbone();
    if (argc > 2 && strcmp(argv[1], "bbone-demo") == 0) return make_bbone_demo(argv[2]);
    if (argc > 2 && strcmp(argv[1], "weights-scene") == 0) return make_weights_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "constraints-scene") == 0) return make_constraints_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "icons-modeling") == 0) return test_modeling_icons_sheet(argv[2]) ? 0 : 1; // MR-A sheet
    if (argc > 2 && strcmp(argv[1], "icons-animation") == 0) return test_anim_icons_sheet(argv[2]) ? 0 : 1; // MR-A sheet
    if (argc > 1 && strcmp(argv[1], "anim-icons") == 0) { // MR-A: the two-tone animation icons
        test_anim_icons_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "modeling-icons") == 0) { // MR-A: the two-tone modeling icons
        test_modeling_icons_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "icons-png") == 0) { // the icons from [first] on into a PNG (16, 24, 48 px)
        test_icons_png(argv[2], argc > 3 ? atoi(argv[3]) : ICON_PRIM_PLANE);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "limites") == 0) { // 0.11: soft and hard ranges of the number fields
        test_limites_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "contas") == 0) { // U1: math in fields, typed G / R / S values, wrap, Outliner range
        test_contas_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "objectops") == 0) { // Object Mode operators: Apply, Set Origin, Select Random / Mirror
        test_object_ops_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "script") == 0) { // scripts in Python (M1b); TLENDER_PYTHON=none: the program without it
        test_script_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "extensions") == 0) { // F4: extension packages and the script examples that ship
        test_extension_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "text") == 0) { // the Text Editor and the Console without a window (M1c)
        test_text_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "kernel-cache") == 0) return kernel_cache_main(); // kernels by the node programs' hash (N2d)
    if (argc > 1 && strcmp(argv[1], "kernel-cache-scene") == 0) return kernel_cache_scene_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "simcache") == 0) { // the simulations' one disk cache and the bake queue (S3, S6)
        test_f1_simcache_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-sdfcol") == 0) return bench_sdfcol(); // S2's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-simdir") == 0) return bench_simdir(); // S29's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-crowdflee") == 0) return bench_crowdflee(); // S28a's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "crowdflee") == 0) { // the crowd runs from fire and water (S28a)
        test_f2_crowdflee_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "clothprod") == 0) { // production cloth (S20)
        test_f2_clothprod_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-mbsim") == 0) return bench_mbsim(); // S35's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-stylized") == 0) return bench_stylized(); // S31's toon fire (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "stylized") == 0) { // the toon volume, the magic trail, divine light (S31)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_stylized_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-flipbook") == 0) return bench_flipbook(); // S12's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-firelight") == 0) return bench_firelight(); // S11's reference scene (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "firelight") == 0) { // fire as a light source (S11)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_firelight_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-shaping") == 0) return bench_shaping(argc, argv); // S9's reference explosion (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-ww") == 0) return bench_ww(argc, argv); // S16: the whitewater on the GPU (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "bench-ocean") == 0) return bench_ocean(argc, argv); // S15: the ocean in real time (health: k_vfx)
    if (argc > 1 && strcmp(argv[1], "recipes") == 0) { // the one-click VFX recipes (S32)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_recipes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "ocean") == 0) { // the FFT ocean, the wake, the tank (S15)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_ocean_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "whitewater") == 0) { // the whitewater on the GPU and the foam shader (S16)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_whitewater_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "shaping") == 0) { // Disturbance, Shredding, the look after the simulation (S9)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_shaping_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mbsim") == 0) { // motion blur of volumes, particles, hair and instances (S35)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_f2_mbsim_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "simdir") == 0) { // directed simulation (S29)
        test_f2_simdir_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "sdfcol") == 0) { // colliders as signed distance grids made on the GPU (S2)
        test_f2_sdfcol_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "cli") == 0) { // Tlender without a window: --render, --queue, --export (I48)
        test_cli_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "geonodes") == 0) { // M2: Geometry Nodes (groups, modifier, geometry, fields)
        test_geonodes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i26") == 0) { // I26: the stack with a selection, the instanced modifier
        test_i26_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i27") == 0) { // I27: Smart Bevel after a boolean
        test_i27_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i30") == 0) { // I30: sculpt layers
        test_i30_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i31") == 0) { // I31: Polypaint and Selection Sets
        test_i31_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i43") == 0) { // I43: Lookdev
        test_i43_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i44") == 0) { // I44: tension of the mesh
        test_i44_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i38") == 0) { // I38: sound driving the animation
        test_i38_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i40") == 0) { // I40: After Effects and OpenTimelineIO
        test_i40_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "f4modelagem") == 0) { // F4-8: every item of the block
        test_f4_modelagem_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "text3d") == 0) { // I28: 3D text, Loft and Spline Wrap
        test_text3d_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "episode") == 0) { // I49: the episode panel's data (the series' folders, read only)
        test_episode_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "takes") == 0) { // I37: the Take System (takes with cameras and materials, --take / --takes)
        test_takes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "blend-reexport") == 0) return test_blend_reexport(argv[2], argv[3], argc > 4 ? atoi(argv[4]) : 0);
    if (argc > 3 && strcmp(argv[1], "blend-camera-frames") == 0) return test_blend_camera_frames(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "blend-camera") == 0) { // cameras and cuts of the .blend (projections, every version)
        test_blend_camera_all(argc > 2 ? argv[2] : NULL);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "cenas") == 0) { // Scenes and View Layers (scene_set.h, scene_embed.h, render_layers.h)
        test_scenes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "camcut") == 0) { // camera markers (Ctrl+B): the switch, unbinding, .tlend and .blend
        test_camcut_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "shots") == 0) { // P4: the cut list and the render queue of an episode (--shots, --accum, --video)
        test_shots_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "health") == 0) return health_main(argc, argv); // the health report of this build (P9)
    if (argc > 1 && strcmp(argv[1], "health-test") == 0) { // the report's comparison alone
        test_health_logic();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "profiles-export") == 0) { // writes blender/perfil.json again from the code (MI44)
        return profile_export_blender() ? 0 : 1;
    }
    if (argc > 2 && strcmp(argv[1], "maya2-folha") == 0) return test_maya2_sheet(argv[2]) ? 0 : 1; // the Maya pack on one image
    if (argc > 1 && strcmp(argv[1], "maya2") == 0) { // F2-11 part A: the Maya mode (MI7, MI7a, MI13, MI18, MI19)
        test_maya2_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "profiles") == 0) { // interface profiles as data (ui_profile.h)
        test_ui_profile_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "themes") == 0) { // themes, interface presets, keymaps of other programs
        test_themes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "interaction") == 0) { // Shift precision, 2D navigation, menu search, Outliner box
        test_interaction_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "interface") == 0) { // only the interface (area corners, menus, favorites)
        test_interface_all();
        test_modeling_icons_all();
        test_anim_icons_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "facilidade") == 0) { // F2: the beginner traps (easy_flow.h)
        test_facilidade_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "usability") == 0) { // only the usability features (picking, groups, cursor...)
        test_usability_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "boneshapes") == 0) { // only custom bone shapes and bone colors
        test_bone_shapes_all();
        test_blend_rigify_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "pick-scene") == 0) return pick_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "pick") == 0) { // only picking: meshes, the bone overlays, cameras and lights
        test_pick_all();
        test_gizmo_picking();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-pick") == 0) return bench_pick();
    if (argc > 1 && strcmp(argv[1], "uv") == 0) { // only the UV tests
        test_uv_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "uv-bench") == 0) return bench_uv();
    if (argc > 1 && strcmp(argv[1], "uv-png") == 0) return dump_uv_pngs();
    if (argc > 1 && strcmp(argv[1], "viewtex") == 0) { // only the texture display tests
        test_viewtex_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "viewtex-png") == 0) return dump_viewtex_png();
    if (argc > 1 && strcmp(argv[1], "nodes") == 0) { // only the Shader Editor tools (Color Ramp, Node Wrangler, search)
        test_nodes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-tracking") == 0) return bench_tracking();
    if (argc > 3 && strcmp(argv[1], "tracking-scene") == 0) return tracking_scene(argv[2], argv[3]);
    if (argc > 3 && strcmp(argv[1], "tracking-auto") == 0) return tracking_auto(argv[2], argv[3]);
    if (argc > 2 && strcmp(argv[1], "realscan") == 0) return realscan_check(argv[2]);
    if (argc > 2 && strcmp(argv[1], "realscan-compare") == 0) return realscan_compare(argv[2]);
    if (argc > 1 && strcmp(argv[1], "artake") == 0) return artake_test(argc > 2 ? argv[2] : NULL);
    if (argc > 1 && strcmp(argv[1], "tracking") == 0) { // only the motion tracking (clips, trackers, solver, reconstruction)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_tracking_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-video") == 0) return bench_video();
    if (argc > 1 && strcmp(argv[1], "bench-roto") == 0) return bench_roto();
    if (argc > 2 && strcmp(argv[1], "roto-scene") == 0) return make_roto_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "roto-sam-ref") == 0) return make_sam_ref(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-mocap-nn") == 0) return bench_mocap_nn();
    if (argc > 1 && strcmp(argv[1], "mocap-device") == 0) return mocap_device();
    if (argc > 3 && strcmp(argv[1], "mocap-download") == 0) return mocap_download(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "mocap-nn") == 0) { // the mocap's networks against the Python references
        test_mocap_nn_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "roto-speed") == 0) { // the automatic roto's speed: the job, the two passes
        test_roto_speed_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "roto-speed-fix") == 0) return roto_speed_fix(argc > 2 ? atoi(argv[2]) : 0);
    if (argc > 2 && strcmp(argv[1], "roto-speed-video") == 0) return roto_speed_video(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 1 && strcmp(argv[1], "roto") == 0) { // only the rotoscoping: masks, tracking, automatic roto
        test_roto_all();
        test_roto_speed_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "key") == 0) { // the key: 16-bit mattes, trimap, ViTMatte, the synthetic mattes
        test_key_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "keyplane") == 0) { // the key's image plane and its areas (keyplane.h)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_keyplane_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "keyplane-video") == 0) return keyplane_video(argv[2]);
    if (argc > 1 && strcmp(argv[1], "key-pbr") == 0) { // the key's PBR maps (key_pbr.h) and the PBR plane
        test_key_pbr_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "key-pbr-video") == 0) return key_pbr_video(argv[2]);
    if (argc > 2 && strcmp(argv[1], "key-pbr-ref") == 0) return key_pbr_ref(argv[2]);
    if (argc > 2 && strcmp(argv[1], "key-ref") == 0) return make_key_ref(argv[2]);
    if (argc > 2 && strcmp(argv[1], "key-video") == 0) return key_video(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 2 && strcmp(argv[1], "key-cutout") == 0) return key_cutout_video(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 1 && strcmp(argv[1], "bench-key") == 0) return bench_key(argc > 2 ? atoi(argv[2]) : 0);
    if (argc > 2 && strcmp(argv[1], "video-scene") == 0) return make_video_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "video-read") == 0) { // reading a movie's frames in order: the time per frame
        const VideoInfo* vi = video_info(argv[2], VIDEO_MOVIE);
        int n = argc > 3 ? atoi(argv[3]) : 120, fw = 0, fh = 0;
        if (vi && n > vi->frame_count) n = vi->frame_count;
        double t0 = tl_time_seconds();
        for (int k = 0; vi && k < n; k++) free(video_in_read_rgba(argv[2], VIDEO_MOVIE, k + 1, &fw, &fh));
        double dt = tl_time_seconds() - t0;
        printf("%s: %dx%d, %d quadros em %.2f s (%.1f ms cada)\n", vi ? vi->backend : "?", fw, fh, n, dt, n ? 1000 * dt / n : 0);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "video") == 0) { // only the movies, sequences and reference images
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_video_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "udim-scene") == 0) return make_udim_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "udim") == 0) { // only the UDIM tests (render included)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_udim_all();
        test_udim_render();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "hair") == 0) return test_hair_main(); // only the hair objects (GPU included)
    if (argc > 1 && strcmp(argv[1], "hairshade") == 0) return test_hairshade_main(); // hair shading, CPU and GPU
    if (argc > 2 && strcmp(argv[1], "hairshade-view") == 0) return hairshade_view_file(argv[2]); // a file's hair colors in the views
    if (argc > 1 && strcmp(argv[1], "simnodes") == 0) return test_simnodes_main(); // the simulation materials' nodes
    if (argc > 2 && strcmp(argv[1], "shading-s1-scene") == 0) return shading_s1_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "shading-s1") == 0) return test_shading_s1_main(); // subsurface, Noise 4D, fire
    if (argc > 1 && strcmp(argv[1], "matux") == 0) return test_matux_main(); // material layers, presets, parameters, instances
    if (argc > 1 && strcmp(argv[1], "shading-motor") == 0) return test_shading_motor_main(); // the shading engine wave
    if (argc > 1 && strcmp(argv[1], "shpreview") == 0) return test_shpreview_main(); // node previews, multiple links, Material Preview
    if (argc > 2 && strcmp(argv[1], "shpreview-scene") == 0) return shpreview_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "viewsolid-scene") == 0) return viewsolid_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-imgformats") == 0) return bench_imgformats(argc > 2 ? atoi(argv[2]) : 2048);
    if (argc > 2 && strcmp(argv[1], "mblur-scene") == 0) return mblur_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-mblur") == 0) return bench_mblur(argc > 2 && strcmp(argv[2], "cpu") == 0);
    if (argc > 2 && strcmp(argv[1], "camera-scene") == 0) return camera_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "lights-scene") == 0) { // the many-lights scene for TLENDER_SMOKE=pathview
        static Scene ls;
        build_lights_scene(&ls, 1280, 720, 8);
        View3D lv;
        view3d_init(&lv);
        char lerr[256] = "";
        bool ok = scene_save_file(&ls, &lv, argv[2], lerr, sizeof lerr);
        printf("%s: %s\n", argv[2], ok ? "gravado" : lerr);
        scene_clear(&ls);
        return ok ? 0 : 1;
    }
    if (argc > 1 && strcmp(argv[1], "volumetrics") == 0) { // only the volumetrics (fog, light volumes, the Real-Time engine's volumes, DOF, motion blur)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_volumetrics_all();
        if (g_gpu_ok) {
            rt_device_release(&g_gpu);
            gpu_device_destroy(&g_gpu);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-volumetrics") == 0)
        return bench_volumetrics(argc > 2 ? atoi(argv[2]) : 1280, argc > 3 ? atoi(argv[3]) : 720);
    if (argc > 2 && strcmp(argv[1], "volumetrics-scene") == 0) return volumetrics_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "camera") == 0) { // only the camera (lens, panoramas, DOF, sharpness) against Cycles
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_camera_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "shading") == 0) { // only the shading tests (nodes, volumes, lamps, images, .tlend v5/v6)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_shading();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mblur") == 0) { // only the motion blur and the Vector pass
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_motion_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "world") == 0) return test_world_main(); // the World as nodes, HDR images
    if (argc > 2 && strcmp(argv[1], "world-scene") == 0) return world_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "sky") == 0) return test_sky_main(); // the sky and the rain (R3)
    if (argc > 1 && strcmp(argv[1], "skyfog") == 0) return test_skyfog_main(); // the sky presets in every engine, the World's fog
    if (argc > 1 && strcmp(argv[1], "skyfog-png") == 0) return skyfog_png(argc > 2 ? atoi(argv[2]) : 320, argc > 3 ? atoi(argv[3]) : 180);
    if (argc > 1 && strcmp(argv[1], "storm") == 0) return test_storm_main(); // storm clouds, lightning, the wind (0.11)
    if (argc > 1 && strcmp(argv[1], "storm-slice") == 0) return storm_slice(argc > 2 ? atoi(argv[2]) : SKY_PRESET_SUPERCELL);
    if (argc > 1 && strcmp(argv[1], "storm-png") == 0)
        return storm_png(argc > 2 ? atoi(argv[2]) : 320, argc > 3 ? atoi(argv[3]) : 180, argc > 4 ? argv[4] : NULL);
    if (argc > 1 && strcmp(argv[1], "bench-sky") == 0) return bench_sky();
    if (argc > 2 && strcmp(argv[1], "sky-scene") == 0) return sky_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "simnodes-png") == 0) return simnodes_png(argc > 2 ? atoi(argv[2]) : 64);
    if (argc > 2 && strcmp(argv[1], "simnodes-scene") == 0) return simnodes_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "hair-scene") == 0) return make_hair_scene(argv[2], argc > 3 && atoi(argv[3]) != 0);
    if (argc > 1 && strcmp(argv[1], "hair-png") == 0) return hair_png(argc > 2 ? atoi(argv[2]) : 64);
    if (argc > 1 && strcmp(argv[1], "bench-hair") == 0) return bench_hair(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-hair-play") == 0) return bench_hair_play(argc, argv);
    if (argc > 1 && strcmp(argv[1], "curve") == 0) return test_curve_main(); // only the curve objects
    if (argc > 1 && strcmp(argv[1], "bench-curve") == 0) return bench_curve(argc > 2 ? atoi(argv[2]) : 2000);
    if (argc > 1 && strcmp(argv[1], "colormgmt-pixel") == 0) return cm_debug_pixel(argc, argv);
    if (argc > 2 && strcmp(argv[1], "imageout-export") == 0) return imageout_export(argv[2]);
    if (argc > 1 && strcmp(argv[1], "imageout") == 0) { // only the image writers, output paths, video, .tlend v27
        test_imageout_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "colormgmt") == 0) { // only the view transforms and the render output
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_colormgmt_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "viewsolid") == 0) { // only the Solid view: DOF, channels, options
        test_viewsolid_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "imgformats") == 0) { // only the image file readers
        test_imgformats_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "imagelib") == 0) { // only the image list tests
        test_imagelib_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "extdata") == 0) { // external data: relative paths, pack / unpack, missing files
        test_extdata_all(argc > 2 && strcmp(argv[2], "keep") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "anim") == 0) { // only the animation tests (curves, layers, AnimGraph, rigging)
        test_animation();
        test_anim_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "an-visual") == 0) { // only the animator's visualization and physics help (AN-D)
        test_an_visual_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "animtl") == 0) { // only the Animation Timeline's tools (animtools.h, posethumb.h)
        test_animtl_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "anim-ui") == 0) { // only the animator's tools by stage (subchat AN-B: layout, pie key)
        test_anim_ui_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "an-espacos") == 0) { // only the spaces and world-transform tools (anim_space.h)
        test_an_espacos_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "anim-editors") == 0) { // only the animation editors (Normalize, channels, timeline)
        test_anim_editors_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "f1-anim") == 0) { // only the plan's F1 animation items (I11, I12, I10)
        test_f1_anim_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "f2-nla") == 0) { // only the plan's F2 non-linear animation items (M4a, I13)
        test_f2_nla_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mirror") == 0) { // only the X-axis symmetry (armatures, poses, actions)
        test_mirror_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "docs") == 0) { // only the manual (parser, the three languages, search)
        test_docs_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "i18n") == 0) { // only the translations (prints every missing one as a C literal)
        test_i18n();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "rigging-scene") == 0) return make_rigging_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "rigging") == 0) { // only the rig panel, the face modules and the face tools
        test_rigging_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "autorig") == 0) { // only the auto-rig (meta-rigs, Generate, snapping, spaces)
        test_autorig_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "blend-import") == 0) { // only the .blend importer (every Blender version)
        test_blend_import_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "blend-materials") == 0) { // only the materials of .blend files (render vs Cycles)
        char gerr[256] = "";
        g_gpu_ok = test_gpu_device(gerr, sizeof gerr);
        if (!g_gpu_ok) printf("  (sem GPU: %s)\n", gerr);
        if (argc > 2) bm_test_file(argv[2], "pasta"); // one folder (a materials.blend + .json)
        else test_blend_materials_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "blend-legacy") == 0) { // M6a: .blend files of Blender 2.7x (the ones on this machine)
        test_blend_legacy(argc - 2, argv + 2);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "blend-links-solo") == 0) { // M6b: material / action linked alone, override without armature parent
        test_blend_links_solo();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "import-cancel") == 0) { // M6d: cancelled imports and opening, the export's bar
        test_import_cancel();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "golden") == 0) { // M6e: golden files through .blend and the interchange formats
        test_golden(argc > 2 ? argv[2] : NULL);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "vse-meta") == 0) { // M5d: meta and scene strips (.blend, .tlend, Make Meta)
        test_vse_meta();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "blend-a8") == 0) { // A8: heavy .blend files faster, the same scene
        test_blend_a8(argc - 2, argv + 2);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "bench-blend") == 0) return bench_blend_import(argv[2]);
    if (argc > 2 && strcmp(argv[1], "blend-audit") == 0) return blend_audit(argv[2]);
    if (argc > 1 && strcmp(argv[1], "blend-resto") == 0) {
        test_blend_resto(argc > 2 ? argv[2] : NULL);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "blend-resto-rt") == 0) return blend_resto_rt(argv[2], argv[3]);
    if (argc > 3 && strcmp(argv[1], "blend-compare") == 0) return test_blend_compare(argv[2], argv[3]);
    if (argc > 2 && strcmp(argv[1], "blend-survey") == 0) return test_blend_survey(argv[2]);
    if (argc > 3 && strcmp(argv[1], "blend-render") == 0) return test_blend_render(argc, argv);
    if (argc > 2 && strcmp(argv[1], "ltree-probe") == 0) return test_ltree_probe(argv[2]); // the light tree of a file
    if (argc > 3 && strcmp(argv[1], "blend-shapes") == 0) return test_blend_shapes(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "blend-drivers") == 0) { // drivers of a .blend against Blender (argv[2]: keep the exports)
        test_blend_drivers_all(argc > 2 ? argv[2] : NULL);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "animprop") == 0) { // only the animatable properties (keys and drivers on any value)
        test_animprop_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rig") == 0) { // only the rig primitives (constraints, drivers, graph, Spline IK)
        test_rig_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rigperf") == 0) { // only the rig performance tests (GPU skinning, evaluation)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) test_rigperf_gpu(&g_gpu);
        else printf("sem GPU: %s\n", err);
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        test_rigperf_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rigphys") == 0) { // only the rig physics (bone dynamics, Muscles & Fat)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (g_gpu_ok) test_rigphys_gpu(&g_gpu);
        else printf("sem GPU: %s\n", err);
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        test_rigphys_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bonesim") == 0) { // only the Bone Simulation tab (rigphys_bonesim.c)
        test_bonesim_all();
        test_vrm_all(); // the VRM spring bones become it
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "bonesim-scene") == 0) return make_bonesim_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "fur-probe") == 0) return fur_probe(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 2 && strcmp(argv[1], "bonecol-probe") == 0) return bonecol_probe(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 2 && strcmp(argv[1], "rig-inspect") == 0) return rig_inspect(argv[2]); // a character's rig and face, printed
    if (argc > 1 && strcmp(argv[1], "vrm") == 0) { // only the VRM spring bones (io_gltf_vrm.c)
        test_vrm_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-rigphys") == 0)
        return bench_rigphys(argc > 2 ? atoi(argv[2]) : 64, argc > 3 ? atoi(argv[3]) : 8, argc > 4 ? atoi(argv[4]) : 400);
    if (argc > 2 && strcmp(argv[1], "rigphys-scene") == 0) return make_rigphys_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-rig") == 0) return bench_rig();
    if (argc > 2 && strcmp(argv[1], "bench-cena") == 0) return bench_cena(argv[2], argc > 3 ? atoi(argv[3]) : 0);
    if (argc > 1 && strcmp(argv[1], "perf") == 0) { // 21/11: the stacks' positions paths, the normals, the stack index, culling
        test_perf_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "desempenho") == 0) { // the modifier stacks: linked duplicates, the pool, Solidify
        test_desempenho_all();
        test_desempenho_images();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-anim-rig") == 0) return bench_anim_rig(argc > 2 && strcmp(argv[2], "cpu") == 0);
    if (argc > 2 && strcmp(argv[1], "rigperf-scene") == 0) return make_rigperf_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "perf-scene") == 0) return make_perf_scene(argv[2], argc > 3 ? atoi(argv[3]) : 2000);
    if (argc > 1 && strcmp(argv[1], "bench-rig-par") == 0) return bench_rig_parallel(argc > 2 ? atoi(argv[2]) : 8);
    if (argc > 1 && strcmp(argv[1], "bench-autorig") == 0) return bench_autorig();
    if (argc > 1 && strcmp(argv[1], "blend-export") == 0) { // only the .blend export (with a folder: the files + JSON)
        if (argc > 2) return blend_export_files(argv[2]);
        test_blend_export_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-blend-export") == 0) return bench_blend_export();
    if (argc > 1 && strcmp(argv[1], "blend-roundtrip") == 0) { // export every test scene for every target, import back
        test_blend_roundtrip_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && (strcmp(argv[1], "f6") == 0 || strcmp(argv[1], "f6-dump") == 0)) return test_f6_main(argc, argv);
    // Interchange formats: every mode starting with the prefix goes to the format's own main ("fbx", "fbx-bench"...)
    if (argc > 1 && strcmp(argv[1], "io") == 0) { // only the shared code (axes, merge, materials <-> PBR, paths)
        test_io_common_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strncmp(argv[1], "fbx", 3) == 0) return test_io_fbx_main(argc, argv);
    if (argc > 1 && strncmp(argv[1], "gltf", 4) == 0) return test_io_gltf_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "rasset") == 0) return test_io_rasset_main();
    if (argc > 1 && strcmp(argv[1], "tlend-engine") == 0) return test_tlend_engine_main();
    if (argc > 1 && strcmp(argv[1], "rigreport") == 0) return test_rigreport_main(argc, argv);
    if (argc > 1 && strncmp(argv[1], "usd", 3) == 0) return test_io_usd_main(argc, argv);
    if (argc > 1 && strncmp(argv[1], "abc", 3) == 0) return test_io_abc_main(argc, argv);
    if (argc > 1 && (strncmp(argv[1], "obj", 3) == 0 || strncmp(argv[1], "ply", 3) == 0 || strncmp(argv[1], "stl", 3) == 0))
        return test_io_obj_main(argc, argv);
    if (argc > 2 && strcmp(argv[1], "autorig-demo") == 0) return make_autorig_demo(argv[2]);
    if (argc > 1 && strncmp(argv[1], "ik", 2) == 0) return test_ik_main(argc, argv);
    if (argc > 1 && (strncmp(argv[1], "blend-rig", 9) == 0 || strcmp(argv[1], "bench-blend-rig") == 0)) return test_blend_rigs_main(argc, argv);
    if (argc > 1 && strncmp(argv[1], "mods", 4) == 0) return test_modifiers_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "meshmaps") == 0 || strcmp(argv[1], "bench-bake") == 0)) return test_meshmaps_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "texgen") == 0 || strcmp(argv[1], "bench-texgen") == 0 || strcmp(argv[1], "tg-prof") == 0)) return test_texgen_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "sculpt") == 0 || strcmp(argv[1], "bench-sculpt") == 0 || strcmp(argv[1], "sculpt-scene") == 0))
        return test_sculpt_main(argc, argv);
    if (argc > 2 && strcmp(argv[1], "rig-demo") == 0) return make_rig_demo(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-anim") == 0) return bench_anim();
    if (argc > 2 && strcmp(argv[1], "anim-demo") == 0) return make_anim_demo(argv[2]);
    if (argc > 1 && (strcmp(argv[1], "modeling") == 0 || strcmp(argv[1], "wnormal") == 0 || strcmp(argv[1], "loopsel") == 0 ||
                     strcmp(argv[1], "uvmap") == 0 || strcmp(argv[1], "modeling-blend") == 0 ||
                     strcmp(argv[1], "modeling-scene") == 0 || strcmp(argv[1], "bench-wnormal") == 0))
        return test_modeling_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "simulation") == 0 || strcmp(argv[1], "bench-simnodes") == 0 ||
                     strcmp(argv[1], "simulation-scene") == 0))
        return test_simtree_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "compositor") == 0 || strcmp(argv[1], "bench-compositor") == 0 ||
                     strcmp(argv[1], "compositor-scene") == 0))
        return test_compositor_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "pipeline") == 0 || strcmp(argv[1], "bench-pipeline") == 0)) { // links between files
        if (strcmp(argv[1], "pipeline") == 0) test_pipeline_all();
        else {
            snprintf(g_pd, sizeof g_pd, "tlender_pipeline_bench");
            io_make_dir(g_pd);
            test_pipeline_bench();
            tl_remove_tree(g_pd);
        }
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "vpaint-scene") == 0) return vpaint_scene(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "modeops") == 0) { // plan item M7c: the Weights menu's and Sculpt Curves' operations
        test_mode_ops_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "liveunwrap") == 0) { // plan item M7d: Live Unwrap and the UV Editor's keys
        test_live_unwrap();
        printf("%c%d verificações, %d falha(s)%c", 10, g_checks, g_failed, 10);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "modf2") == 0) { // plan item M7b: Decimate, Remesh, Shrinkwrap, Lattice against Blender
        test_mod_f2_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "deformers") == 0) { // plan item I21: the studio deformers
        test_deformers_all();
        printf("%c%d verificações, %d falha(s)%c", 10, g_checks, g_failed, 10);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "vpaint") == 0) { // Vertex Paint, color attributes, Mask / Surface / Mesh Deform
        test_vpaint_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "meshattr") == 0) { // only the named mesh attributes (mesh_attr.h)
        test_mesh_attr_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && (strcmp(argv[1], "editperf") == 0 || strcmp(argv[1], "bench-edit") == 0 || strcmp(argv[1], "edit-scene") == 0))
        return test_editperf_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "merge") == 0 || strncmp(argv[1], "merge-", 6) == 0 || strcmp(argv[1], "bench-merge") == 0))
        return test_merge_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "shapekeys") == 0 || strcmp(argv[1], "bench-shapekeys") == 0 ||
                     strcmp(argv[1], "shapekeys-scene") == 0 || strcmp(argv[1], "shapekeys-blend-export") == 0))
        return test_shapekeys_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "meshtools") == 0 || strcmp(argv[1], "bench-meshtools") == 0))
        return test_meshtools_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "mrcorte") == 0 || strcmp(argv[1], "bench-mrcorte") == 0))
        return test_mrcorte_main(argc, argv); // MR-C: the cut and topology tools
    if (argc > 1 && (strncmp(argv[1], "liquid", 6) == 0 || strncmp(argv[1], "bench-liquid", 12) == 0))
        return test_liquid_main(argc, argv); // the liquids (liquid...)
    if (argc > 1 && (strncmp(argv[1], "rigid", 5) == 0 || strcmp(argv[1], "bench-rigid") == 0 || strcmp(argv[1], "bench-collide") == 0))
        return test_rigid_main(argc, argv);
    if (argc > 2 && strcmp(argv[1], "vse-scene") == 0) return make_vse_scene(argv[2]); // the UI tests' edit
    if (argc > 1 && strcmp(argv[1], "vse") == 0) { // only the video editor
        test_vse_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && (strcmp(argv[1], "audio") == 0 || strcmp(argv[1], "bench-audio") == 0)) return test_audio_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "burn") == 0 || strcmp(argv[1], "burn-scene") == 0 ||
                     strcmp(argv[1], "bench-burn") == 0)) return test_surface_fx_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "voxel") == 0 || strcmp(argv[1], "bench-voxel") == 0)) return test_voxel_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "grass") == 0 || strcmp(argv[1], "bench-grass") == 0 || strcmp(argv[1], "grass-scene") == 0 || strcmp(argv[1], "grass-old-scene") == 0)) return test_grass_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "crowd") == 0 || strcmp(argv[1], "bench-crowd") == 0 || strcmp(argv[1], "crowd-scene") == 0 ||
                     strcmp(argv[1], "crowd-big") == 0))
        return test_crowd_main(argc, argv); // crowds (crowd.h, wave 0.10)
    if (argc > 1 && (strcmp(argv[1], "granular") == 0 || strncmp(argv[1], "granular-", 9) == 0 || strcmp(argv[1], "bench-granular") == 0))
        return test_granular_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "destruction") == 0 || strcmp(argv[1], "bench-fracture") == 0 ||
                     strcmp(argv[1], "foliage") == 0 || strncmp(argv[1], "destruction-", 12) == 0 ||
                     strcmp(argv[1], "bench-foliage") == 0))
        return test_destruction_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "smoke") == 0 || strncmp(argv[1], "bench-smoke", 11) == 0 || strncmp(argv[1], "smoke-", 6) == 0))
        return test_smoke_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "vdb") == 0 || strcmp(argv[1], "vdb-export") == 0)) return test_vdb_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "cloth") == 0 || strncmp(argv[1], "cloth-", 6) == 0 || strcmp(argv[1], "bench-cloth") == 0))
        return test_cloth_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "simfix") == 0) return test_simfix_main(argc, argv); // the simulations fixes (session C)
#ifdef _WIN32
    if (argc > 3 && strcmp(argv[1], "crash-child") == 0) return crash_child_main(argv[2], argv[3]); // crashes on purpose
#endif
    if (argc > 1 && strcmp(argv[1], "appupdate") == 0) { // the app services of P1 (updater, uploads, notes, icon)
        test_appupdate_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "usage") == 0) { // anonymous usage statistics (usage.h)
        test_usage_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "pointiness") == 0) return test_pointiness_main(); // the Geometry node's Pointiness
    if (argc > 1 && strcmp(argv[1], "shgroup") == 0) return test_shgroup_main(); // shader node groups
    if (argc > 1 && strcmp(argv[1], "mcp-nodegroup") == 0) { // shader node groups through the MCP (G4)
        test_mcp_nodegroup_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-mesh") == 0) {
        test_mcp_mesh_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-meshop") == 0) {
        test_mcp_meshop_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-uv") == 0) {
        test_mcp_uv_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-view") == 0) {
        test_mcp_view_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-world") == 0) {
        test_mcp_world_all();
        test_mcp_hdri_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-anim") == 0) {
        test_mcp_anim_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-rig") == 0) {
        test_mcp_rig_all();
        test_mcp_rigctl_all();
        test_mcp_conrest_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-sculpt") == 0) {
        test_mcp_sculpt_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-object") == 0) {
        test_mcp_object_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-paint") == 0) {
        test_mcp_paint_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp-render") == 0) { // camera, lights, render settings and render_image
        test_mcp_camera_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mcp") == 0) { // the MCP server for AI clients and the API reference (mcp.h, api_ref.h)
        test_mcp_all();
        test_mcp_nodes_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "branding") == 0) return test_branding_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "travada") == 0) { // the main thread's watchdog: a simulated hang, pumping, modal
        test_watchdog_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "undo") == 0) { // the undo history without memory and its memory limit (undo_guard.h)
        test_undo_guard_all();
        test_gesture_all(); // one gesture, one step: Criar projeto 2D (app_gesture.c)
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "crash-test") == 0) { // only the crash and bug reports
        test_crash_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && (strcmp(argv[1], "simperf") == 0 || strcmp(argv[1], "bench-house") == 0 || strcmp(argv[1], "house-scene") == 0))
        return test_simperf_main(argc, argv); // the simulations in heavy scenes (wave 0.08, S3)
    if (argc > 1 && strcmp(argv[1], "viewport") == 0) return test_viewport_main(argc, argv); // the Rendered viewport (wave 0.07, B)
    if (argc > 1 && strcmp(argv[1], "fluidez") == 0) { // fluidity: patches, resizing, the rules (wave 0.08, U2)
        char e_[256];
        g_gpu_ok = test_gpu_device(e_, sizeof e_);
        test_fluidez_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "bench-fluidez") == 0) return test_fluidez_bench(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-rain") == 0) return bench_rain(argc > 2 && strcmp(argv[2], "heavy") == 0);
    if (argc > 1 && strcmp(argv[1], "rain") == 0) return test_rain_main(); // the rain while things move, the wetness mask, the drops
    if (argc > 2 && strcmp(argv[1], "rain-scene") == 0) return rain_scene(argc, argv);
    if (argc > 2 && strcmp(argv[1], "rain-move") == 0) return rain_move_file(argc, argv);
    if (argc > 2 && strcmp(argv[1], "rain-char") == 0) return rain_char_file(argc, argv); // rain + a rigged, animated character
    if (argc > 1 && strcmp(argv[1], "rain2") == 0) return test_rain2_main(); // only the wave 0.11's rain and snow
    if (argc > 1 && strcmp(argv[1], "fluidez-scene") == 0) return test_fluidez_scene(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-warm") == 0) return test_fluidez_bench_warm(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-open-render") == 0) return test_fluidez_bench_open_render(argc, argv);
    if (argc > 1 && strcmp(argv[1], "estabilidade") == 0) { // stability: importers fuzz, GPU without memory (Z1, wave 0.08)
        test_estabilidade_main(argc, argv);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "varredura") == 0) { // the sweep for bugs and crashes (session J, wave 0.07)
        test_varredura_main(argc, argv);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "sim") == 0) { // only the physics wave contract
        test_sim_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "collections") == 0) { // only the collections
        test_collections_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && (strcmp(argv[1], "particles") == 0 || strcmp(argv[1], "bench-particles") == 0 ||
                     strcmp(argv[1], "particles-scene") == 0 || strcmp(argv[1], "collections-scene") == 0))
        return test_particles_main(argc, argv);
    if (argc > 1 && (strncmp(argv[1], "retopo", 6) == 0 || strcmp(argv[1], "bench-retopo") == 0))
        return test_retopo_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "texturing") == 0 || strcmp(argv[1], "bench-texturing") == 0 ||
                     strcmp(argv[1], "texturing-scene") == 0 || strcmp(argv[1], "texthumbs-sheet") == 0 ||
                     strcmp(argv[1], "texturing-x1") == 0))
        return test_texturing_main(argc, argv);
    if (argc > 1 && (strcmp(argv[1], "hs") == 0 || strncmp(argv[1], "hs-", 3) == 0 || strcmp(argv[1], "bench-hs") == 0))
        return test_hs_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "mrchanfro") == 0) return test_mrchanfro_main(argc, argv);
    if (argc > 2 && strcmp(argv[1], "lighting-scene") == 0) return lighting_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "thinfilm") == 0) { // only the thin film against Cycles (A4)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
        test_thinfilm_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "cryptomatte-exr") == 0) return cryptomatte_exr(argv[2], argv[3]);
    if (argc > 3 && strcmp(argv[1], "deep-exr") == 0) return deep_exr_file(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "volaov") == 0) { // only the Volume pass (S36)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_volaov_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "deep") == 0) { // only the deep EXR (P5)
        test_deep_exr_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "cryptomatte") == 0) { // only Cryptomatte (M5b)
        test_cryptomatte_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "lighting") == 0) { // only the Lighting session's tests
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
        test_lighting_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "smooth-scene") == 0) return make_smooth_scene(argv[2]);
    if (argc > 2 && strcmp(argv[1], "smooth-blend-info") == 0) return smooth_blend_info(argv[2]);
    if (argc > 1 && (strcmp(argv[1], "smooth") == 0 || strcmp(argv[1], "smooth-png") == 0)) { // only the smooth shading
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        if (strcmp(argv[1], "smooth") == 0) test_smooth_all();
        else {
            test_smooth_render(true);
            sm_hires_pngs();
        }
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "tasks") == 0) { // only the progress bars (registry, busy steps, kernels, prepass)
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_tasks_all();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "renderx") == 0) { // only the Render X tests
        char err[256] = "";
        g_gpu_ok = test_gpu_device(err, sizeof err);
        test_renderx();
        if (g_gpu_ok) gpu_device_destroy(&g_gpu);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "lipsync") == 0) { // I16: lip sync in Portuguese (text to phonemes, alignment, keys)
        test_lipsync_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "poseinterp") == 0) { // I22: correctives by pose (the Pose Interpolator, the corrective made in the pose)
        test_poseinterp_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "skinlayers") == 0) { // I19: skin weights in layers and the Geodesic Voxel Bind
        test_skinlayers_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "playcache") == 0) { // Cached Playback (I9): the rig graph's memo
        test_playcache_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "am") == 0) { // the plan's "Pose e movimento" items (AM1, AM2, AM3) and the regression of AM33
        test_am_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "am2") == 0) { // the second part of "Pose e movimento": AM4 (the full-body solver), AM5, AM6, AM31, AM30
        test_am2_all_items();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "am3") == 0) { // stage 2 of "Pose e movimento": the rig mapper, the retarget and the tools of time
        test_am3_all_items();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rg-retarget") == 0) { // RG7: the retarget of the RGB MoCap ported, measured against it
        posemotion_set_enabled(true);
        test_rg7_all();
        test_rg3_chars_all(); // RG3: the user's characters as synthetic rigs
        test_rt_autorigs_all(); // retarget universal: every auto-rig recognized
        test_rgikfk_all();    // IK and FK of the hands and feet, the studio rig with only IK, "Configurar rig" in the profile
        posemotion_set_enabled(false);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rt-autorigs") == 0) { // retarget universal: the analyzer on every auto-rig and a studio's own rig
        test_rt_autorigs_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "rg-ik") == 0) // RG3: a character's legs in IK, frame by frame (files from outside, or autorig / rigify)
        return test_rg_ik(argv[2], argc > 3 && strcmp(argv[3], "-") != 0 ? argv[3] : NULL, argc > 4 && strcmp(argv[4], "fk") == 0);
    if (argc > 1 && strcmp(argv[1], "rg-ikfk-testes") == 0) { // IK and FK of the hands and feet, "Configurar rig": the regressions
        posemotion_set_enabled(true);
        test_rgikfk_all();
        posemotion_set_enabled(false);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "rg-ikfk") == 0) // IK and FK of the hands and feet on a character (files from outside, or autorig / rigify)
        return test_rg_ikfk(argv[2], argc > 3 && strcmp(argv[3], "-") != 0 ? argv[3] : NULL, argc > 4 ? argv[4] : NULL);
    if (argc > 2 && strcmp(argv[1], "rg-personagens") == 0) // RG3: the retarget onto a real character, measured (files from outside)
        return test_rg_chars(argv[2], argc > 3 && strcmp(argv[3], "-") != 0 ? argv[3] : NULL, argc > 4 ? atoi(argv[4]) : 0);
    if (argc > 2 && strcmp(argv[1], "rg-rosto-arquivo") == 0) // onda RG 3: the face on a real character (files from outside) [mocap project]
        return test_rg_face_file(argv[2], argc > 3 ? argv[3] : NULL);
    if (argc > 1 && strcmp(argv[1], "rg-rosto") == 0) { // onda RG 3: the face in the Retarget window (shape keys, bones, controls) and the profiles
        posemotion_set_enabled(false);
        test_rg_face_profile_all();
        test_rg_face_modular_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rg-rosto-modular") == 0) { // the modular face: own expressions, many to many, Portuguese keys, a face panel
        posemotion_set_enabled(false);
        test_rg_face_modular_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "rg-window") == 0) { // RG7: the Retarget window without the window (retarget_job.c); the switch stays off
        posemotion_set_enabled(false);
        test_rg7_window_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-take") == 0) { // MC1: the mocap take and its sources
        test_mocap_take_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "vcam") == 0) { // the phone as a virtual camera (vcam.h, vcam_scene.h, the link)
        test_vcam_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-webcam") == 0) { // MC1: the PC's real webcam recorded (needs a camera)
        test_mocap_webcam_real();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-retarget") == 0) { // MC10: the mocap on characters
        test_mocap_retarget_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 3 && strcmp(argv[1], "mocap-face-probe") == 0) { // what each face control of a rig does
        test_mocap_face_probe(argv[2], argv[3]);
        return 0;
    }
    if (argc > 2 && strcmp(argv[1], "mocap-tongue") == 0) { // the tongue's measures of a video
        test_mocap_tongue_video(argv[2]);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-video") == 0) { // the Mocap tab's steps on a real video; alone: the presence
        if (argc > 2) test_mocap_video(argv[2], argc > 3 ? argv[3] : "mocap_video");
        else test_mocap_presence(), test_mocap_claude_offline();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-manager") == 0) { // RG3: the installation, the model manager ("instalador": the installer)
        test_mocap_manager(argc > 2 && strcmp(argv[2], "instalador") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-people") == 0) { // RG4: Find person, several people (TLENDER_MOCAP_PEOPLE_VIDEO: the real thing)
        test_mocap_people();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-rg4") == 0) { // RG4: contacts, face, export ("real [<project>]": the real project too)
        test_mocap_rg4(argc, argv);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-rotate") == 0) { // the Mocap tab: turning the video (TLENDER_MOCAP_ROTATE_VIDEO: the real thing)
        test_mocap_rotate();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-preview") == 0) { // the Mocap tab's preview in real time (a measure; not in the suite)
        test_mocap_preview();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-progress") == 0) { // the Mocap tab: the progress bar, the time left
        test_mocap_progress();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-videos") == 0) { // several videos: the list, the sync and the fusion of angles
        test_mocap_videos();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-engine-fit") == 0) { // RG4: the fit to the picture, the camera preview
        test_mocap_engine_fit();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-engine-body") == 0) { // RG: the boneco (TLENDER_MOCAP_PROJECT: the real result too)
        test_mocap_engine_body();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-engine") == 0) { // RG1/RG2: the engine (an RGB MoCap installation: the real one too)
        test_mocap_engine();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-tab") == 0) { // MC11: the Mocap tab ("rapido": no bench)
        test_mocap_tab_all(argc > 2 && strcmp(argv[2], "rapido") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-sync") == 0) { // MC2: mocap by video, the sources' clocks
        test_mocap_sync_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-face") == 0) { // MC7: the face of the video mocap
        if (argc > 2 && strcmp(argv[2], "olhar") == 0) return mocap_face_look();
        test_mocap_face_all(argc > 2 ? argv[2] : "");
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-mono") == 0) { // MC6: the body from one camera on the mocap bench
        test_mocap_mono_all(argc > 2 && strcmp(argv[2], "solver") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-clean") == 0) { // MC9: the mocap's cleanup, measured on the MC4 bench
        test_mocap_clean_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-metrics") == 0) { // MC4: the mocap bench and its metrics
        if (argc > 2 && strcmp(argv[2], "completo") == 0) return mocap_bench_full(argc > 3 ? argv[3] : "mocap_bench/completo", argc > 4 ? atoi(argv[4]) : -1);
        if (argc > 4 && strcmp(argv[2], "medir") == 0) return mocap_measure_cli(argv[3], argv[4]);
        if (argc > 2 && strcmp(argv[2], "contas") == 0) test_mocap_metrics_sums();
        else test_mocap_metrics_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-body") == 0) { // MC5: the body in several cameras, measured on the bench
        int st = mocap_body_main(argc, argv);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : st;
    }
    if (argc > 1 && strcmp(argv[1], "mocap-hands") == 0) { // MC8: the mocap's hands and fingers
        if (argc > 2 && strcmp(argv[2], "banco") == 0) test_mocap_hands_bench_only();
        else test_mocap_hands_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "livecap") == 0) { // I15: live capture (VMC), the delay, a take into keys
        test_livecap_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strncmp(argv[1], "f4tex", 5) == 0) return test_f4_tex_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-texgraph") == 0) return test_f4_tex_main(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-texgraph-live") == 0) return test_f4_tex_main(argc, argv); // F4-4 part 2 (S12, I33, I34)
    if (argc > 1 && strcmp(argv[1], "bench-texgraph-gpu") == 0) return test_f4_tex_main(argc, argv); // the same on the GPU
    if (argc > 1 && strncmp(argv[1], "f4usd", 5) == 0) return test_f4_usd_main(argc, argv); // F4-4 (USD, materials, caches)
    if (argc > 1 && strcmp(argv[1], "history") == 0) { // MI31 pivots, MI29 construction history (the Maya mode's data)
        test_history_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "gpencil-bench") == 0) return test_gpencil_bench_main();
    if (argc > 1 && strncmp(argv[1], "gpencil", 7) == 0) { // F7: Grease Pencil (test_gpencil.c)
        int gp = test_gpencil_main(argv[1]);
        if (gp >= 0) return gp;
        printf("modo desconhecido: %s\n", argv[1]);
        return 1;
    }
    if (argc > 1 && strcmp(argv[1], "am-regress") == 0) { // the regression of the conventional animation (plan item AM33, rule 15.0)
        if (argc > 2 && strcmp(argv[2], "gravar") == 0) test_am_regress_record();
        else test_am_regress(argc > 2 && strcmp(argv[2], "regravar-arquivos") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    test_animation();
    test_camera_view();
    test_tonemap_and_v2_file();
    test_render_direct_light();
    test_render_furnace();
    test_render_default_scene();
    test_gpu();
    test_denoise();
    test_shading();
    test_renderx();
    test_tasks_all();
    test_smooth_render(false); // the rest of test_smooth_all runs with the other mesh tests (no GPU needed)
    test_blend_materials_all(); // render against Cycles, CPU and GPU
    test_udim_render();
    test_video_all(); // movies and sequences: decoding, the timeline, render CPU and GPU, references
    test_tracking_all(); // motion tracking: trackers, solver, reconstruction, light, render layers, composite
    test_roto_all();  // rotoscoping: masks, the Mask node, planar tracking, automatic roto (IoU)
    test_roto_speed_all(); // the automatic roto on its thread: the same mattes, cancel, the cache, the early stop
    test_key_all();   // the key: pins, trimap, matting against true mattes (ViTMatte skipped without it)
    test_keyplane_all(); // the key's image plane: alignment, alpha, areas, shadows, CPU x GPU, the file
    test_key_pbr_all(); // the key's PBR maps against a rendered truth, relighting, the bake, the file (networks if there)
    test_mocap_nn_all(); // the mocap's networks (skipped without external/mocap)
    if (g_gpu_ok) test_rigperf_gpu(&g_gpu);
    if (g_gpu_ok) test_rigphys_gpu(&g_gpu);
    if (g_gpu_ok) test_shapekeys_gpu(&g_gpu);
    if (g_gpu_ok) test_hair_gpu(&g_gpu);
    if (g_gpu_ok) test_hair_physics_gpu(&g_gpu);
    test_hairshade_gpu(); // hair shading: CPU and, with a GPU, GPU
    test_simnodes_gpu(); // the simulation materials' nodes: Cycles, CPU and GPU
    test_world_gpu(); // the World against Cycles, importance sampling
    test_sky_gpu(); // the sky and the rain in the renderers
    if (g_gpu_ok) test_particles_gpu(&g_gpu);
    if (g_gpu_ok) test_granular_gpu(&g_gpu);
    test_grass_gpu(); // grass in the render: CPU and, with a GPU, GPU
    test_layers_render(); // the burnt and wet layers in the render (S4)
    if (g_gpu_ok) test_smoke_gpu(&g_gpu);
    if (g_gpu_ok) test_tex_gpu(&g_gpu);
    test_colormgmt_all();
    test_realtime_all(); // the Real-Time engine against the path tracer
    test_volumetrics_all(); // fog, light volumes, the Real-Time engine's volumes, DOF and motion blur
    test_skyfog_all(); // the sky presets in every engine, the World's volumetric fog
    test_storm_all(); // storm clouds, lightning, the wind, the weather presets (0.11)
    test_rt_heavy_all(); // its LOD hierarchy, quick final renders and view modes
    test_dlss_all(); // DLSS: the inputs built on the GPU, the passthrough, Ray Reconstruction when available
    test_rt_temporal_all(); // the Real-Time engine's TSR and DLSS, its ghosting with a moving camera
    test_rt_final_all(); // 0.11: the Real-Time final renders restarted and time-limited, DLSS RR without fireflies
    test_denoise_temporal_all(); // Ctrl+F12: the path tracers' temporal denoise
    if (g_gpu_ok) dlss_shutdown(g_gpu.device);
    if (g_gpu_ok) rt_device_release(&g_gpu);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    g_gpu_ok = false;
    denoise_shutdown();
    test_picking();
    test_primitives();
    test_extrude_region();
    test_extrude_edges();
    test_delete();
    test_file_roundtrip();
    test_keymap();
    test_prefs_file();
    test_gizmo_picking();
    test_manipulators();
    test_screen();
    test_armature_all();
    test_usability_all();
    test_facilidade_all();
    test_extension_all();
    test_pick_all();
    test_bbone_all();
    test_xform_all();
    test_overlays_all();
    test_uv_all();
    test_viewtex_all();
    test_imagelib_all();
    test_extdata_all(false);
    test_imgformats_all();
    test_viewsolid_all();
    test_nodes_all();
    test_udim_all();
    test_anim_all();
    test_anim_editors_all();
    test_f1_anim_all();
    test_f2_nla_all();
    test_animtl_all();
    test_anim_ui_all();
    test_an_espacos_all();
    test_an_visual_all();
    test_mirror_all();
    test_bone_shapes_all();
    test_rig_all();
    test_animprop_all();
    test_rigperf_all();
    test_desempenho_all();
    test_perf_all();
    test_desempenho_images();
    test_rigphys_all();
    test_bonesim_all();
    test_autorig_all();
    test_rigging_all();
    test_blend_import_all();
    test_blend_legacy(0, NULL);
    test_blend_links_solo();
    test_import_cancel();
    test_golden(NULL);
    test_blend_a8(0, NULL);
    test_vse_meta();
    test_ik_all();
    test_blend_rigs_all();
    test_blend_drivers_all(NULL);
    test_clipboard_all();
    test_assets_all();
    test_blend_export_all();
    test_blend_roundtrip_all();
    test_io_common_all();
    test_io_fbx_all();
    test_io_gltf_all();
    test_io_rasset_all();
    test_tlend_engine_all();
    test_vrm_all();
    test_io_usd_all();
    test_io_abc_all();
    test_f6_pipeline_all();
    test_gpencil_all();
    test_io_obj_all();
    test_smooth_normals();
    test_smooth_ops();
    test_smooth_file();
    test_smooth_blend();
    test_modeling_all();
    test_merge_all();
    test_shapekeys_all();
    test_hs_all();
    test_mrchanfro_all();
    test_meshtools_all();
    test_mrcorte_all();
    test_modifiers_all();
    test_sculpt_all();
    test_particles_all();
    test_collections_all();
    test_sim_all();
    test_liquid_all();
    test_rigid_all();
    test_granular_all();
    test_destruction_all();
    test_grass_all();
    test_voxel_all(); // liquids and gases in blocks, Minecraft style
    test_surface_fx_all(); // burning, the wet layer, the terrain's splashes (S4)
    test_audio_all();
    test_vse_all();
    test_vdb_all();
    test_smoke_all();
    test_cloth_all();
    test_simfix_all();
    test_crash_all();
    test_watchdog_all();
    test_undo_guard_all();
    test_gesture_all();
    test_varredura_all();
    test_simperf_all();
    test_estabilidade_all();
    test_retopo_all();
    test_texturing_all();
    test_lighting_all();
    test_thinfilm_all();
    test_cryptomatte_all();
    test_deep_exr_all();
    test_volaov_all();
    test_interface_all();
    test_modeling_icons_all(); // MR-A: the two-tone modeling icons
    test_anim_icons_all();     // MR-A: the two-tone animation icons
    test_interaction_all();
    test_contas_all();
    test_limites_all();
    test_themes_all();
    test_ui_profile_all();
    test_cli_all();
    test_f1_simcache_all();
    test_f2_sdfcol_all();
    test_f2_simdir_all();
    test_f2_clothprod_all();
    test_f2_crowdflee_all();
    test_f2_mbsim_all();
    test_f2_shaping_all();
    test_f2_firelight_all();
    test_f2_stylized_all();
    test_f2_whitewater_all();
    test_f2_ocean_all();
    test_f2_recipes_all();
    test_kernel_cache_hash();
    test_health_logic();
    test_object_ops_all();
    test_imageout_all();
    test_editperf_all();
    test_mesh_attr_all();
    test_vpaint_all();
    test_mod_f2_all();
    test_mode_ops_all();
    test_deformers_all();
    test_pipeline_all();
    test_compositor_all();
    test_simtree_all(); // the Simulation workspace's nodes (simnodes.h)
    test_crowd_all();   // the crowds (crowd.h, wave 0.10)
    test_crowd_render();
    test_curve_all();
    test_hair_all();
    test_fur_all(); // fur: import from .blend, animated in the Real-Time engine
    test_hairshade_all();
    test_simnodes_all();
    test_shading_s1_all(); // subsurface, Noise 4D and fire (wave 0.08, S1)
    test_matux_all(); // the materials experience: layers, presets, parameters and instances, dropped textures, tips
    test_shading_motor_all(); // Toon, Metallic, Refraction, dispersion, Layer Shader (2026-11-14)
    test_shpreview_all(); // node previews, one output into many inputs, Material Preview against the render
    test_motion_all();
    test_world_all();
    test_sky_all();
    test_meshmaps_all();
    test_texgen_all();
    test_viewport_all(); // the Rendered viewport: stable hashes, the job refines to the end (GPU)
    test_fluidez_all(); // fluidity: lights and materials patch the job, areas resize it (U2)
    test_rain_all(); // the rain while things move, the wetness mask, the running drops (wave 0.10)
    test_multiedit_all();
    test_docs_all();
    test_appupdate_all(); // P1: updater (local server), uploads, release notes, icon
    test_usage_all();     // anonymous usage statistics (UUID, consent, ping, heartbeat)
    test_mcp_all();       // the MCP server for AI clients and the API reference
    test_mcp_nodes_all();
    test_mcp_hdri_all();
    test_mcp_camera_all();
    test_am_all(); // the "Pose e movimento" items (AM1...) and AM33, the regression of the conventional animation (tests/data/am)
    test_playcache_all();
    test_skinlayers_all();
    test_poseinterp_all();
    test_lipsync_all();
    test_shots_all();
    test_camcut_all();
    test_scenes_all();
    test_blend_camera_all(NULL);
    test_takes_all();
    test_episode_all();
    test_text3d_all();
    test_geonodes_all();
    test_f4_modelagem_all(); // F4-8
    test_am2_all_items(); // AM4 the full-body solver, AM5, AM6, AM31, AM30
    test_am3_all_items(); // AM10, AM7, AM11, AM13, AM14, AM8, AM29, AM9
    test_history_all();   // MI31, MI29
    test_livecap_all();   // I15
    test_mocap_take_all(); // MC1
    test_vcam_all();       // the phone as a virtual camera
    test_mocap_sync_all(); // MC2
    test_mocap_retarget_all(); // MC10
    test_mocap_tab_all(true); // MC11 (the QR, the tab, the span tools; the bench part with `mocap-tab`)
    test_mocap_presence();    // the parts out of the frame (mocap-video)
    test_mocap_engine();      // RG: the engine (mocap-engine)
    test_mocap_people();      // RG4: Find person and several people (mocap-people)
    test_mocap_rg4(0, NULL);  // RG4: contacts, face, export (mocap-rg4)
    test_mocap_engine_fit();  // RG4: "Ajustar à imagem", the camera preview (mocap-engine-fit)
    test_mocap_engine_body(); // RG: the "Boneco 3D" (mocap-engine-body)
    test_mocap_rotate();      // the Mocap tab: turning the video (mocap-rotate)
    test_mocap_progress();    // the Mocap tab: the progress bar (mocap-progress)
    test_mocap_videos();      // several videos: the list, the angles fused (mocap-videos)
    test_mocap_manager_offline(); // RG3: the preferences, the catalog (mocap-manager: with downloads)
    test_mocap_claude_offline(); // Claude's check: the request and the answer, offline
    test_mocap_metrics_all(); // MC4 (~80 s: renders the small mocap bench)
    test_mocap_face_all(""); // MC7 (the solver on the bench head; the networks' part skipped without external/mocap)
    test_mocap_hands_all(); // MC8 (the network part skipped without external/mocap)
    test_mocap_clean_all(); // MC9 (seconds; the one camera part only with the rendered bench)
    test_f4_usd_all();    // F4-4: P6...
    test_f4_tex_all();    // F4-4: S12...
    test_maya2_all();     // F2-11 part A: the Maya mode
    test_i18n();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
