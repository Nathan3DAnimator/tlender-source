// Scenes and View Layers (`tlender_tests cenas`): several scenes in a file (scene_set.h), the scene that is not shown
// costing nothing, Linked and Full Copies, the .tlend round trip, the view layers' collections, and a scene inside
// another (scene_embed.h): its matrices, the render scene with it (CPU x GPU, the three engines) and the layers
// (Background, Overlay). Measures the switch and the memory of a heavy scene. Included by test_core.c.
#include "render_layers.h"
#include "scene_embed.h"
#include "scene_layers.h"
#include "scene_set.h"
#include "rt_engine.h"
#include "blend_export.h"
#include "blend_import.h"

static double proc_private_mb(void) { return tl_process_memory_mb(); }

static int sc_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// A: a gray ground, a sun, a camera looking at the origin. B: a red cube at its origin (and its own camera).
static void sc_make_a(Scene* s) {
    scene_init_empty(s);
    scene_colls_default(s);
    int g = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[g].scale = v3(20, 20, 1);
    s->objects[g].color[0] = s->objects[g].color[1] = s->objects[g].color[2] = 0.5f;
    scene_rename_object(s, g, "Ground");
    int sun = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN);
    s->objects[sun].rot = v3(0.3f, 0.2f, 0.0f);
    s->objects[sun].light_power_w = 3.0f;
    int cam = scene_add_camera(s, v3(0, -8, 3), v3(TL_DEG2RAD(72.0f), 0, 0));
    s->objects[cam].cam_lens_mm = 35.0f;
    s->render.res_x = 64;
    s->render.res_y = 48;
    s->render.res_percent = 100;
    s->render.samples = 24;
    s->render.denoise = 0;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.05f;
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void sc_make_b(Scene* s) {
    scene_init_empty(s);
    scene_colls_default(s);
    int c = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    s->objects[c].color[0] = 0.9f, s->objects[c].color[1] = 0.08f, s->objects[c].color[2] = 0.05f;
    scene_rename_object(s, c, "RedCube");
    int sun = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN); // B's own light (its layers are lit by B)
    s->objects[sun].rot = v3(0.4f, 0.3f, 0.0f);
    s->objects[sun].light_power_w = 3.0f;
    int cam = scene_add_camera(s, v3(0, -8, 3), v3(TL_DEG2RAD(72.0f), 0, 0));
    s->objects[cam].cam_lens_mm = 35.0f;
    s->render.world_color[0] = 0.0f, s->render.world_color[1] = 0.0f, s->render.world_color[2] = 0.3f; // B's own sky: blue
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// The live scene a with b added as a parked slot named "B" (b's data moves into the set)
static int sc_add_parked(Scene* a, Scene* b, const char* name) {
    SceneSet* set = scene_set_ensure(a);
    int k = scene_set_new(a, SCENE_NEW_EMPTY, name);
    if (k < 0) return -1;
    Scene* p = set->slots[k].parked;
    scene_clear(p);
    *p = *b; // takes b's data
    scene_init_empty(b);
    scene_runtime_drop(p);
    return k;
}

static void test_scenes_set(void) {
    printf("Cenas: criar, renomear, trocar, cópia ligada e cópia inteira\n");
    static Scene s;
    scene_init_default(&s);
    world_ensure_tree(&s.world, &s.render);
    CHECK(scene_set_count(&s) == 1 && strcmp(scene_set_active_name(&s), "Scene") == 0 && !s.scenes,
          "um arquivo novo tem uma cena (sem lista: grava como antes)");
    int cube = sc_find(&s, "Cube");
    s.render.res_x = 1280;
    int e = scene_set_new(&s, SCENE_NEW_EMPTY, NULL);
    int st = scene_set_new(&s, SCENE_NEW_SETTINGS, "Look");
    int lk = scene_set_new(&s, SCENE_NEW_LINKED, NULL);
    int fu = scene_set_new(&s, SCENE_NEW_FULL, "Cópia");
    SceneSet* set = s.scenes;
    CHECK(set && set->count == 5 && e == 1 && st == 2 && lk == 3 && fu == 4, "quatro cenas novas (%d)", set ? set->count : 0);
    CHECK(set && strcmp(set->slots[e].name, "Scene.001") == 0 && strcmp(set->slots[lk].name, "Scene.002") == 0 &&
              strcmp(set->slots[st].name, "Look") == 0,
          "nomes únicos como no Blender (%s, %s)", set ? set->slots[e].name : "", set ? set->slots[lk].name : "");
    CHECK(set && set->slots[lk].share == set->slots[0].uid && !set->slots[fu].share, "a cópia ligada compartilha os objetos da Scene");
    const Scene* pe = set->slots[e].parked;
    const Scene* pf = set->slots[fu].parked;
    CHECK(pe && pe->object_count == 0 && pe->render.res_x == 1280, "Nova: vazia, com a resolução (%d objetos, %d px)",
          pe ? pe->object_count : -1, pe ? pe->render.res_x : 0);
    CHECK(pf && pf->object_count == s.object_count && pf->material_count == s.material_count && pf->render.res_x == 1280,
          "Cópia inteira: os mesmos objetos e materiais (%d / %d)", pf ? pf->object_count : -1, s.object_count);
    CHECK(pf && pf->meshes != s.meshes && pf->objects[sc_find(pf, "Cube")].mesh >= 0, "a cópia inteira tem as malhas dela");
    CHECK(pe && !pe->gpu_skinning && !pe->embed_rt && !pe->scenes, "estacionada: sem GPU, sem runtime, sem lista");
    scene_set_rename(&s, st, "Look");
    scene_set_rename(&s, e, "Look");
    CHECK(strcmp(set->slots[e].name, "Look.001") == 0, "renomear para um nome usado: .001 (%s)", set->slots[e].name);

    // the Full Copy is independent
    CHECK(scene_set_switch(&s, fu) && set->active == fu && s.scenes == set, "trocar para a cópia inteira");
    int cc = sc_find(&s, "Cube");
    s.objects[cc].loc = v3(5, 0, 0);
    s.render.res_x = 640;
    CHECK(scene_set_switch(&s, 0) && s.objects[cube].loc.x == 0.0f && s.render.res_x == 1280,
          "voltar: a original não mudou (x %.1f, %d px)", s.objects[cube].loc.x, s.render.res_x);
    CHECK(set->slots[fu].parked && set->slots[fu].parked->objects[cc].loc.x == 5.0f && set->slots[fu].parked->render.res_x == 640,
          "a cópia guardou o que mudou nela");

    // the Linked Copy shares the objects, not the settings
    CHECK(scene_set_switch(&s, lk) && s.object_count == set->slots[fu].parked->object_count, "trocar para a cópia ligada");
    CHECK(set->slots[0].parked && set->slots[0].parked->object_count == 0, "a Scene estacionada guarda só as configurações dela");
    s.objects[cube].loc = v3(0, 3, 0);
    s.render.res_x = 300;
    s.frame_current = 77;
    CHECK(scene_set_switch(&s, 0) && s.objects[cube].loc.y == 3.0f && s.render.res_x == 1280 && s.frame_current != 77,
          "de volta à Scene: o objeto movido na cópia ligada mudou nas duas, a resolução e o quadro não (y %.1f, %d px, quadro %d)",
          s.objects[cube].loc.y, s.render.res_x, s.frame_current);
    CHECK(set->slots[lk].parked && set->slots[lk].parked->render.res_x == 300, "a cópia ligada guarda a resolução dela");

    // a switch from a Linked Copy to an unrelated scene and back
    CHECK(scene_set_switch(&s, lk) && scene_set_switch(&s, fu) && set->slots[0].parked && set->slots[0].parked->object_count > 0,
          "da cópia ligada para outra cena: o conteúdo volta para a Scene");
    CHECK(set->slots[0].parked && set->slots[0].parked->objects[cube].loc.y == 3.0f && set->slots[lk].parked &&
              set->slots[lk].parked->object_count == 0 && set->slots[lk].parked->render.res_x == 300,
          "o conteúdo com as configurações da Scene; a cópia ligada só com as dela");
    CHECK(scene_set_switch(&s, lk) && s.render.res_x == 300 && s.objects[cube].loc.y == 3.0f,
          "entrar na cópia ligada de uma cena estacionada: os objetos dela, as configurações da cópia");

    // removing the owner of a Linked Copy: the copy takes the objects
    CHECK(scene_set_switch(&s, fu), "para a cópia inteira");
    int n0 = set->count;
    CHECK(scene_set_remove(&s, 0) && set->count == n0 - 1, "excluir a Scene (dona da cópia ligada)");
    int lk2 = scene_set_find(set, "Scene.002");
    CHECK(lk2 >= 0 && !set->slots[lk2].share && set->slots[lk2].parked && set->slots[lk2].parked->object_count > 0 &&
              set->slots[lk2].parked->render.res_x == 300,
          "a cópia ligada virou a dona dos objetos, com as configurações dela");
    CHECK(!scene_set_remove(&s, set->active), "a cena à vista não pode ser excluída");
    scene_clear(&s);
}

static void test_scenes_tlend(void) {
    printf("Cenas: ida e volta no .tlend (várias cenas, cópia ligada, cenas incorporadas, camadas)\n");
    static Scene s, back;
    sc_make_a(&s);
    static Scene b;
    sc_make_b(&b);
    int kb = sc_add_parked(&s, &b, "Cenário");
    int kl = scene_set_new(&s, SCENE_NEW_LINKED, "Plano B");
    CHECK(kb == 1 && kl == 2, "duas cenas além da principal");
    s.scenes->slots[kl].parked->render.res_x = 99;
    int ei = scene_embed_add(&s, kb, EMBED_INSTANCE);
    CHECK(ei == 0 && s.embeds->items[0].scene_uid == s.scenes->slots[kb].uid, "incorporar a cena Cenário como instância");
    s.embeds->items[0].loc = v3(1, 2, 0.5f);
    s.embeds->items[0].rot = v3(0, 0, 0.5f);
    s.embeds->items[0].frame_offset = 7;
    snprintf(s.embeds->items[0].follow, sizeof s.embeds->items[0].follow, "Ground");
    CHECK(scene_embed_add(&s, kl, EMBED_INSTANCE) < 0, "a própria cena (cópia ligada) não pode ser incorporada");
    // view layers: two, the second excluding "Collection"
    ViewLayers* vl = view_layers_ensure(&s);
    int l2 = view_layer_add(vl, "Sem objetos", VL_MODE_ALL);
    view_layer_set_active(&s, l2);
    int coll = scene_coll_find(&s, "Collection");
    s.colls.items[coll].exclude = true;
    view_layers_store_colls(&s);
    view_layer_set_coll_flags(&vl->layers[l2], "Collection", (uint8_t)(view_layer_coll_flags(&vl->layers[l2], "Collection") | VLC_HOLDOUT));
    view_layer_set_active(&s, 0);
    CHECK(!s.colls.items[coll].exclude, "a camada 1 mostra a coleção que a camada 2 exclui");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, "cenas.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&back, NULL, "cenas.tlend", err, sizeof err), "abrir: %s", err);
    const SceneSet* bs = back.scenes;
    CHECK(bs && bs->count == 3 && bs->active == 0 && strcmp(bs->slots[1].name, "Cenário") == 0 && strcmp(bs->slots[2].name, "Plano B") == 0,
          "três cenas, os nomes e a ativa (%d)", bs ? bs->count : 0);
    CHECK(bs && bs->slots[2].share == bs->slots[0].uid && bs->slots[1].parked && bs->slots[1].parked->object_count == 3 &&
              bs->slots[2].parked && bs->slots[2].parked->object_count == 0 && bs->slots[2].parked->render.res_x == 99,
          "a cópia ligada e a cena estacionada voltaram");
    CHECK(back.object_count == s.object_count, "a cena ativa com os objetos dela (%d)", back.object_count);
    const SceneEmbed* be = back.embeds && back.embeds->count == 1 ? &back.embeds->items[0] : NULL;
    CHECK(be && be->mode == EMBED_INSTANCE && be->scene_uid == bs->slots[1].uid && be->loc.y == 2.0f && fabsf(be->rot.z - 0.5f) < 1e-6f &&
              be->frame_offset == 7 && strcmp(be->follow, "Ground") == 0 && strcmp(be->scene_name, "Cenário") == 0,
          "a cena incorporada voltou igual");
    CHECK(scene_embed_source(&back, be) == bs->slots[1].parked, "e acha a cena dela");
    const ViewLayers* bvl = back.view_layers;
    CHECK(bvl && bvl->count == 2 && (view_layer_coll_flags(&bvl->layers[1], "Collection") & (VLC_EXCLUDE | VLC_HOLDOUT)) == (VLC_EXCLUDE | VLC_HOLDOUT),
          "as camadas e as coleções delas (exclude + holdout)");
    view_layer_set_active(&back, 1);
    int bcoll = scene_coll_find(&back, "Collection");
    CHECK(bcoll >= 0 && back.colls.items[bcoll].exclude && !back.objects[sc_find(&back, "Ground")].visible,
          "ativar a camada 2 exclui a coleção (os objetos dela somem)");
    // a 0.27 file with a portal (the mode was removed): it opens, the portal embed is dropped with a warning
    {
        FILE* in = tl_fopen("cenas.tlend", "rb");
        FILE* out = tl_fopen("cenas_portal.tlend", "wb");
        char ln[1024];
        bool done = false;
        while (in && out && fgets(ln, sizeof ln, in)) {
            if (!done && strncmp(ln, "sceneembeds ", 12) == 0) {
                fprintf(out, "sceneembeds 2 1\n");
                fprintf(out, "sembed %u 4 0 15 0 0 0 0 0 0 0 1 1 1 1\nsembedo 4 1 1\nsembedn Portal\nsembeds Cenário\n"
                             "sembedp Cube\nsembedx RedCube\n", bs->slots[1].uid);
                done = true;
                continue;
            }
            fputs(ln, out);
        }
        if (in) fclose(in);
        if (out) fclose(out);
        static Scene pt;
        err[0] = '\0';
        CHECK(done && scene_load_file(&pt, NULL, "cenas_portal.tlend", err, sizeof err), "abrir um .tlend v97 com portal: %s", err);
        const SceneEmbed* pe = pt.embeds && pt.embeds->count == 1 ? &pt.embeds->items[0] : NULL;
        CHECK(pe && pe->mode == EMBED_INSTANCE && pe->frame_offset == 7 && strcmp(pe->follow, "Ground") == 0 && pt.embeds->active == 0,
              "o portal some, a instância fica (%d)", pt.embeds ? pt.embeds->count : -1);
        CHECK(strstr(err, "portais") || strstr(err, "portals") || strstr(err, "portales"), "com um aviso (%s)", err);
        CHECK(pt.object_count == s.object_count && sc_find(&pt, "Ground") >= 0, "as superfícies ficam como objetos comuns");
        scene_clear(&pt);
    }
    // a file of one scene keeps its old form
    static Scene one;
    sc_make_a(&one);
    CHECK(scene_save_file(&one, &v, "cenas_uma.tlend", err, sizeof err), "salvar uma cena: %s", err);
    FILE* f = tl_fopen("cenas_uma.tlend", "rb");
    char line[512];
    bool has_set = false;
    while (f && fgets(line, sizeof line, f)) has_set |= strncmp(line, "tlscenes", 8) == 0 || strncmp(line, "sceneembeds", 11) == 0;
    if (f) fclose(f);
    CHECK(f && !has_set, "um arquivo de uma cena não ganha as linhas novas");
    // switching the loaded file's scenes
    CHECK(scene_set_switch(&back, 1) && back.object_count == 3 && sc_find(&back, "RedCube") >= 0, "trocar para a cena Cenário do arquivo");
    scene_clear(&one);
    scene_clear(&back);
    scene_clear(&s);
    scene_clear(&b);
}

static void test_scenes_parked_idle(void) {
    printf("Cenas: a estacionada não pesa (avaliação, troca, memória) numa cena pesada\n");
    static Scene s, heavy;
    sc_make_a(&s);
    scene_init_empty(&heavy);
    scene_colls_default(&heavy);
    double m0 = proc_private_mb();
    int n = 48;
    for (int i = 0; i < n; i++) {
        int k = scene_add_uv_sphere(&heavy, 256, 128, 0.5f, v3((float)(i % 8), (float)(i / 8), 0));
        if (k < 0) break;
    }
    // an armature deforming every sphere would be heavier still; the mesh data is what a parked scene keeps
    scene_update_world(&heavy);
    scene_evaluate(&heavy, -1);
    double m1 = proc_private_mb();
    uint32_t verts = 0;
    for (int i = 0; i < heavy.mesh_cap; i++) verts += heavy.meshes[i].used ? heavy.meshes[i].vert_count : 0;
    int kh = sc_add_parked(&s, &heavy, "Pesada");
    CHECK(kh == 1, "a cena pesada estacionada (%d esferas, %u vértices, ~%.0f MB)", n, verts, m1 - m0);
    // the live scene evaluates as if alone
    double t0 = tl_time_seconds();
    for (int f = 1; f <= 30; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        scene_evaluate(&s, -1);
    }
    double t_eval = (tl_time_seconds() - t0) * 1000.0 / 30.0;
    const Scene* ph = s.scenes->slots[kh].parked;
    CHECK(ph && ph->frame_current == 1, "30 quadros da cena à vista: a estacionada nem mudou de quadro (%d)", ph ? ph->frame_current : -1);
    printf("  avaliar a cena à vista: %.3f ms por quadro com a pesada estacionada\n", t_eval);
    // switching in and out
    double best_in = 1e9, best_out = 1e9;
    for (int r = 0; r < 5; r++) {
        double a = tl_time_seconds();
        bool ok = scene_set_switch(&s, kh);
        double b = tl_time_seconds();
        ok = ok && scene_set_switch(&s, 0);
        double c = tl_time_seconds();
        if (!ok) break;
        if ((b - a) * 1000.0 < best_in) best_in = (b - a) * 1000.0;
        if ((c - b) * 1000.0 < best_out) best_out = (c - b) * 1000.0;
    }
    CHECK(best_in < 20.0 && best_out < 20.0, "trocar para a pesada e voltar: %.3f ms e %.3f ms (só move a cena)", best_in, best_out);
    printf("  trocar para a pesada: %.3f ms, voltar: %.3f ms (o melhor de 5)\n", best_in, best_out);
    double m2 = proc_private_mb();
    CHECK(s.scenes->switch_ms >= 0.0, "medida da troca");
    printf("  memória do processo: %.0f MB antes da pesada, %.0f MB com ela, %.0f MB depois de 10 trocas\n", m0, m1, m2);
    CHECK(m2 - m1 < 64.0, "as trocas não aumentam a memória (%.0f MB a mais)", m2 - m1);
    // the evaluation of the heavy one, live, for comparison
    scene_set_switch(&s, kh);
    t0 = tl_time_seconds();
    scene_evaluate(&s, -1);
    double t_heavy = (tl_time_seconds() - t0) * 1000.0;
    scene_set_switch(&s, 0);
    printf("  avaliar a pesada à vista: %.3f ms (a estacionada: 0)\n", t_heavy);
    scene_clear(&s);
    scene_clear(&heavy);
}

static void test_scenes_embed_model(void) {
    printf("Cena dentro de cena: matrizes, cena de render, ciclos, modos\n");
    static Scene a, b;
    sc_make_a(&a);
    sc_make_b(&b);
    int kb = sc_add_parked(&a, &b, "B");
    CHECK(scene_embed_allowed(&a, kb) && !scene_embed_allowed(&a, a.scenes->active), "B pode ir dentro de A; A não");
    int ei = scene_embed_add(&a, kb, EMBED_INSTANCE);
    SceneEmbed* e = &a.embeds->items[ei];
    e->loc = v3(2, 1, 0.5f);
    e->rot = v3(0, 0, TL_PI * 0.5f);
    mat4 m;
    scene_embed_matrix(&a, e, &m);
    vec3 p = mat4_mul_point(m, v3(1, 0, 0));
    CHECK(fabsf(p.x - 2.0f) < 1e-4f && fabsf(p.y - 2.0f) < 1e-4f && fabsf(p.z - 0.5f) < 1e-4f, "a transformação (%.3f %.3f %.3f)", p.x, p.y, p.z);
    // B can't embed A back (a cycle)
    Scene* pb = a.scenes->slots[kb].parked;
    pb->embeds = calloc(1, sizeof *pb->embeds);
    pb->embeds->count = 1;
    scene_embed_default(&pb->embeds->items[0], EMBED_INSTANCE);
    pb->embeds->items[0].scene_uid = a.scenes->slots[0].uid;
    int kc = scene_set_new(&a, SCENE_NEW_EMPTY, "C");
    Scene* pc = a.scenes->slots[kc].parked;
    pc->embeds = calloc(1, sizeof *pc->embeds);
    pc->embeds->count = 1;
    scene_embed_default(&pc->embeds->items[0], EMBED_INSTANCE);
    pc->embeds->items[0].scene_uid = a.scenes->slots[0].uid;
    CHECK(!scene_embed_allowed(&a, kc), "uma cena que mostra esta não pode ser incorporada (ciclo)");
    // the render scene: B's cube and B's camera? only what renders (meshes, lights)
    int n0 = a.object_count, m0 = a.mesh_cap, mat0 = a.material_count;
    Object* objs = a.objects;
    scene_embed_update(&a);
    EmbedStats st;
    scene_embed_stats(&a, &st);
    CHECK(st.embeds_shown == 1 && st.objects == 2 && st.meshes == 1 && st.tris == 12, "a vista de B: o cubo e o sol, 12 triângulos (%d, %u)", st.objects, st.tris);
    CHECK(scene_embed_begin_render(&a, true) && a.object_count == n0 + 2 && a.mesh_cap == m0 + 1, "na cena de render: o cubo e o sol de B entram");
    const Object* rc = &a.objects[n0];
    vec3 w = object_world_pos(rc);
    CHECK(fabsf(w.x - 2.0f) < 1e-4f && fabsf(w.y - 1.0f) < 1e-4f && fabsf(w.z - 0.5f) < 1e-4f && rc->mesh == m0 && object_renders(rc),
          "no lugar da instância (%.2f %.2f %.2f)", w.x, w.y, w.z);
    const Mesh* rm = object_eval_mesh(&a, rc);
    CHECK(rm && rm->vert_count == 8 && rm->co == pb->meshes[pb->objects[sc_find(pb, "RedCube")].mesh].co, "a malha é a de B (sem cópia)");
    scene_embed_end_render(&a);
    CHECK(a.object_count == n0 && a.mesh_cap == m0 && a.material_count == mat0 && a.objects == objs, "depois do build: A como era");
    // modes: Overlay and Background are layers in a final render, a preview in place in the view
    scene_embed_set_mode(e, EMBED_OVERLAY);
    CHECK(e->space == EMBED_SPACE_CAMERA, "Sobreposição: presa à câmera");
    CHECK(!scene_embed_begin_render(&a, true), "Sobreposição no render final: não entra na cena (é uma camada)");
    bool prev = scene_embed_begin_render(&a, false);
    CHECK(prev && a.object_count == n0 + 2, "na vista: no lugar (prévia)");
    if (prev) scene_embed_end_render(&a);
    int layers[TL_MAX_EMBEDS];
    CHECK(scene_embed_layers(&a, layers, TL_MAX_EMBEDS) == 1 && !scene_layers_wanted_alpha(&a), "uma camada; sem fundo, A não precisa de alfa");
    scene_embed_set_mode(e, EMBED_BACKGROUND);
    CHECK(scene_layers_wanted_alpha(&a) && e->space == EMBED_SPACE_WORLD, "Fundo: A renderiza com alfa, no mundo");
    // camera space: B seen from A's camera as B's camera sees it
    e->space = EMBED_SPACE_CAMERA;
    e->loc = v3(0, 0, 0), e->rot = v3(0, 0, 0);
    int ca = render_find_camera(&a), cb = render_find_camera(pb);
    a.objects[ca].loc = v3(3, -9, 2);
    scene_update_world(&a);
    scene_embed_matrix(&a, e, &m);
    mat4 want = mat4_mul(object_matrix(&a.objects[ca]), mat4_identity());
    mat4 invb;
    mat4_inverse(object_matrix(&pb->objects[cb]), &invb);
    want = mat4_mul(want, invb);
    float d = 0;
    for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(want.m[k] - m.m[k]));
    CHECK(d < 1e-4f, "presa à câmera: câmera de A x inversa da câmera de B (%.2g)", d);
    RenderCamera lc;
    scene_embed_layer_camera(&a, ei, 32, 24, &lc);
    vec3 cbp = object_world_pos(&pb->objects[cb]);
    CHECK(v3_len(v3_sub(lc.pos, cbp)) < 1e-3f, "a câmera da camada é a de B (%.3f)", v3_len(v3_sub(lc.pos, cbp)));
    // shadow catcher: B's objects catch
    scene_embed_set_mode(e, EMBED_SHADOW);
    e->space = EMBED_SPACE_WORLD;
    CHECK(scene_embed_begin_render(&a, true) && a.objects[n0].is_shadow_catcher, "Shadow catcher: o cubo de B vira catcher");
    scene_embed_end_render(&a);
    // a removed source: nothing shown, nothing crashes
    scene_set_remove(&a, kb);
    scene_embed_update(&a);
    scene_embed_stats(&a, &st);
    CHECK(st.objects == 0 && !scene_embed_begin_render(&a, true), "a cena incorporada excluída: nada aparece");
    scene_clear(&a);
    scene_clear(&b);
}

// Mean of the pixels where B's red cube shows (red over green) and of the whole image
static void sc_red(const float* rgb, int w, int h, double* red_frac, double* mean) {
    int red = 0;
    double sum = 0;
    for (int i = 0; i < w * h; i++) {
        const float* p = rgb + i * 3;
        sum += p[0] + p[1] + p[2];
        if (p[0] > 0.05f && p[0] > 2.0f * p[1] && p[0] > 2.0f * p[2]) red++;
    }
    *red_frac = (double)red / (w * h);
    *mean = sum / (3.0 * w * h);
}

static bool sc_render(Scene* s, bool gpu, float* rgba) {
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    render_camera_from_scene(s, render_find_camera(s), s->render.res_x, s->render.res_y, &cam);
    char err[256] = "";
    int keep = s->render.device;
    s->render.device = gpu ? RENDER_GPU : RENDER_CPU;
    bool emb = scene_embed_begin_render(s, true);
    bool ok = scene_render_rgba(s, &cam, gpu ? &g_gpu : NULL, s->render.samples, rgba, err, sizeof err);
    if (emb) scene_embed_end_render(s);
    s->render.device = keep;
    CHECK(ok, "render (%s): %s", gpu ? "GPU" : "CPU", err);
    return ok;
}

static void test_scenes_embed_render(void) {
    printf("Cena dentro de cena: render com a instância e as camadas (CPU x GPU, Ray Tracing, Render X, Tempo real)\n");
    static Scene a, b;
    sc_make_a(&a);
    sc_make_b(&b);
    int kb = sc_add_parked(&a, &b, "B");
    int w = a.render.res_x, h = a.render.res_y;
    float* img = malloc(sizeof(float) * 4 * (size_t)w * h);
    float* ref = malloc(sizeof(float) * 4 * (size_t)w * h);
    float* rgb = malloc(sizeof(float) * 3 * (size_t)w * h);
    float* rgb2 = malloc(sizeof(float) * 3 * (size_t)w * h);
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    double frac_none, mean_none;
    sc_render(&a, false, img);
    for (int i = 0; i < w * h; i++) memcpy(rgb + i * 3, img + i * 4, 12);
    sc_red(rgb, w, h, &frac_none, &mean_none);
    int ei = scene_embed_add(&a, kb, EMBED_INSTANCE);
    a.embeds->items[ei].loc = v3(0, 0, 1.0f);
    static const char* const engines[2] = { "Ray Tracing", "Render X" };
    for (int eng = 0; eng < 2; eng++) {
        a.render.engine = eng == 0 ? RENDER_ENGINE_RT : RENDER_ENGINE_X;
        double fc, mc, fg = 0, mg = 0;
        if (!sc_render(&a, false, img)) break;
        for (int i = 0; i < w * h; i++) memcpy(rgb + i * 3, img + i * 4, 12);
        sc_red(rgb, w, h, &fc, &mc);
        CHECK(fc > 0.03 && frac_none < 0.001, "%s CPU: o cubo vermelho de B aparece em A (%.1f%% dos pixels, sem a cena: %.1f%%)", engines[eng],
              fc * 100.0, frac_none * 100.0);
        if (g_gpu_ok && sc_render(&a, true, ref)) {
            for (int i = 0; i < w * h; i++) memcpy(rgb2 + i * 3, ref + i * 4, 12);
            sc_red(rgb2, w, h, &fg, &mg);
            CHECK(fabs(fg - fc) < 0.01 && fabs(mg - mc) / (mc > 1e-6 ? mc : 1e-6) < 0.05,
                  "%s: paridade CPU x GPU com a cena incorporada (vermelho %.2f%% x %.2f%%, média %.4f x %.4f)", engines[eng], fc * 100.0,
                  fg * 100.0, mc, mg);
        }
    }
    a.render.engine = RENDER_ENGINE_RT;
    // the Real-Time engine (GPU only)
    if (g_gpu_ok) {
        a.render.engine = RENDER_ENGINE_REALTIME;
        a.render.rt.final_time = 0.0f;
        double fr, mr;
        if (sc_render(&a, true, img)) {
            for (int i = 0; i < w * h; i++) memcpy(rgb + i * 3, img + i * 4, 12);
            sc_red(rgb, w, h, &fr, &mr);
            CHECK(fr > 0.03, "Tempo real: o cubo de B aparece (%.1f%% dos pixels)", fr * 100.0);
        }
        a.render.engine = RENDER_ENGINE_RT;
    } else {
        printf("  (Tempo real e GPU pulados: %s)\n", err);
    }
    // Overlay: B through its own camera over A, with B's World (blue sky behind the cube, A's ground under it)
    scene_embed_set_mode(&a.embeds->items[ei], EMBED_OVERLAY);
    a.embeds->items[ei].loc = v3(0, 0, 0);
    a.embeds->items[ei].opacity = 1.0f;
    for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++) {
        a.render.device = dev ? RENDER_GPU : RENDER_CPU;
        if (!sc_render(&a, dev == 1, img)) break; // A alone (the overlay is a layer)
        float* alpha = malloc(sizeof(float) * (size_t)w * h);
        for (int i = 0; i < w * h; i++) memcpy(rgb + i * 3, img + i * 4, 12), alpha[i] = img[i * 4 + 3];
        double fa, ma;
        sc_red(rgb, w, h, &fa, &ma);
        int n = scene_layers_apply(&a, dev ? &g_gpu : NULL, w, h, a.render.samples, rgb, alpha, err, sizeof err);
        double fo, mo;
        sc_red(rgb, w, h, &fo, &mo);
        CHECK(n == 1 && fa < 0.001 && fo > 0.03, "Sobreposição (%s): a camada de B por cima (%.1f%% vermelho; antes %.1f%%)", dev ? "GPU" : "CPU",
              fo * 100.0, fa * 100.0);
        if (dev == 0) memcpy(rgb2, rgb, sizeof(float) * 3 * (size_t)w * h);
        else {
            double f0, m0, f1, m1;
            sc_red(rgb2, w, h, &f0, &m0);
            sc_red(rgb, w, h, &f1, &m1);
            CHECK(fabs(f0 - f1) < 0.01 && fabs(m0 - m1) / (m0 > 1e-6 ? m0 : 1e-6) < 0.05,
                  "Sobreposição: paridade CPU x GPU (vermelho %.2f%% x %.2f%%, média %.4f x %.4f)", f0 * 100, f1 * 100, m0, m1);
        }
        free(alpha);
    }
    a.render.device = RENDER_CPU;
    // Background: A over B (A's film transparent): where A has nothing, B's blue sky
    scene_embed_set_mode(&a.embeds->items[ei], EMBED_BACKGROUND);
    a.render.film_transparent = true;
    int g = sc_find(&a, "Ground");
    a.objects[g].hide_render = true; // A: only what is in front (nothing but the sun): B shows everywhere
    if (sc_render(&a, false, img)) {
        float* alpha = malloc(sizeof(float) * (size_t)w * h);
        for (int i = 0; i < w * h; i++) memcpy(rgb + i * 3, img + i * 4, 12), alpha[i] = img[i * 4 + 3];
        int n = scene_layers_apply(&a, NULL, w, h, a.render.samples, rgb, alpha, err, sizeof err);
        double blue = 0;
        for (int i = 0; i < w * h; i++) blue += rgb[i * 3 + 2] > rgb[i * 3] ? 1 : 0;
        double fb, mb;
        sc_red(rgb, w, h, &fb, &mb);
        CHECK(n == 1 && blue / (w * h) > 0.5 && fb > 0.03, "Fundo: o céu azul e o cubo de B atrás de A (%.0f%% azul, %.1f%% vermelho)",
              blue * 100.0 / (w * h), fb * 100.0);
        free(alpha);
    }
    free(img);
    free(ref);
    free(rgb);
    free(rgb2);
    scene_clear(&a);
    scene_clear(&b);
}

static void test_scenes_blend(void) {
    printf("Cenas: ida e volta no .blend (Scene e ViewLayer, cópia ligada, cada versão do Blender)\n");
    static Scene s, b;
    sc_make_a(&s);
    sc_make_b(&b);
    int kb = sc_add_parked(&s, &b, "Cenário");
    int kl = scene_set_new(&s, SCENE_NEW_LINKED, "Plano B");
    snprintf(s.scenes->slots[0].name, sizeof s.scenes->slots[0].name, "Principal");
    s.scenes->slots[kl].parked->render.res_x = 99;
    ViewLayers* vl = view_layers_ensure(&s);
    int l2 = view_layer_add(vl, "Fundo", VL_MODE_ALL);
    vl->layers[l2].use = false;
    view_layer_set_coll_flags(&vl->layers[l2], "Collection", VLC_EXCLUDE | VLC_HOLDOUT);
    view_layer_set_coll_flags(&vl->layers[0], "Collection", VLC_INDIRECT);
    const char* tdir = getenv("TEMP");
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false; // the file opened as a file: its scenes and view layers
    char err[256] = "";
    for (int ti = 0; ti < blend_export_target_count(); ti++) {
        const BlendTarget* t = blend_export_target(ti);
        char bpath[1100];
        snprintf(bpath, sizeof bpath, "%s/tlender_cenas_%d.blend", tdir && tdir[0] ? tdir : ".", t->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = t->version;
        BlendExportReport rep;
        bool ok = blend_export_file(&s, bpath, &eo, &rep, err, sizeof err);
        CHECK(ok, ".blend %d exportado (%s)", t->version, err);
        if (!ok) continue;
        BlendFileInfo info;
        if (blend_probe(bpath, &info, err, sizeof err))
            CHECK(info.scenes == 3 && strcmp(info.scene_name, "Principal") == 0, ".blend %d: três Scenes, a ativa é a Principal (%d, %s)", t->version,
                  info.scenes, info.scene_name);
        static Scene r;
        scene_init_empty(&r);
        BlendImport imp;
        bool rd = blend_import_file(&r, bpath, &io, &imp, err, sizeof err);
        CHECK(rd, ".blend %d lido de volta (%s)", t->version, err);
        if (rd) {
            blend_import_free(&imp);
            const SceneSet* rs = r.scenes;
            int rb = rs ? scene_set_find(rs, "Cenário") : -1, rl = rs ? scene_set_find(rs, "Plano B") : -1;
            CHECK(rs && rs->count == 3 && rs->active == 0 && strcmp(rs->slots[0].name, "Principal") == 0 && rb > 0 && rl > 0,
                  ".blend %d: as três cenas (%d)", t->version, rs ? rs->count : 0);
            if (rs && rb > 0 && rl > 0) {
                const Scene* pb = rs->slots[rb].parked;
                CHECK(pb && sc_find(pb, "RedCube") >= 0 && sc_find(pb, "Ground") < 0 && r.object_count == s.object_count && sc_find(&r, "RedCube") < 0,
                      ".blend %d: cada cena com os objetos dela (%d na Principal)", t->version, r.object_count);
                CHECK(rs->slots[rl].share == rs->slots[0].uid && rs->slots[rl].parked && rs->slots[rl].parked->object_count == 0 &&
                          rs->slots[rl].parked->render.res_x == 99,
                      ".blend %d: a cópia ligada voltou ligada, com a resolução dela", t->version);
            }
            const ViewLayers* rv = r.view_layers;
            CHECK(rv && rv->count == 2 && strcmp(rv->layers[1].name, "Fundo") == 0 && !rv->layers[1].use &&
                      view_layer_coll_flags(&rv->layers[1], "Collection") == (VLC_EXCLUDE | VLC_HOLDOUT) &&
                      (view_layer_coll_flags(&rv->layers[0], "Collection") & VLC_INDIRECT),
                  ".blend %d: as View Layers e as coleções delas (exclude, holdout, indirect only)", t->version);
            if (ti == 0) { // the .blend's scenes into another file as new scenes (File > Import > as new scenes)
                static Scene live;
                sc_make_b(&live);
                Scene* other = malloc(sizeof *other);
                *other = r;
                scene_init_empty(&r);
                int n = scene_set_adopt(&live, other, "Principal");
                const SceneSet* ls = live.scenes;
                int lp = ls ? scene_set_find(ls, "Principal") : -1, lb = ls ? scene_set_find(ls, "Plano B") : -1;
                CHECK(n == 3 && ls && ls->count == 4 && lp > 0 && lb > 0 && ls->slots[lb].share == ls->slots[lp].uid && ls->slots[lp].parked &&
                          ls->slots[lp].parked->object_count == s.object_count,
                      "as cenas do .blend como cenas novas de outro arquivo (%d; a cópia ligada segue a dona)", n);
                CHECK(lp > 0 && scene_set_switch(&live, lp) && live.object_count == s.object_count && scene_set_switch(&live, lb) &&
                          live.render.res_x == 99,
                      "e trocam como as outras");
                scene_clear(&live);
            }
        }
        scene_clear(&r);
        if (!getenv("TLENDER_CENAS_KEEP")) remove(bpath); // kept: opened in Blender (tools/blend_cenas_check.py)
    }
    scene_clear(&s);
    scene_clear(&b);
}

static void test_scenes_all(void) {
    test_scenes_set();
    test_scenes_tlend();
    test_scenes_blend();
    test_scenes_parked_idle();
    test_scenes_embed_model();
    test_scenes_embed_render();
}
