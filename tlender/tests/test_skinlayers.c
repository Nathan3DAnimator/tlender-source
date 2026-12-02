// Plan item I19 (`tlender_tests skinlayers`): skin weights in layers (skin_layers.h). The layers' result, editing a
// layer with the weight tools that already exist (Mirror), transfer between meshes, locked groups, copying a vertex,
// undo, the .tlend round trip, and the Geodesic Voxel Bind on a pair of legs (no weight leaking from one leg's bone
// to the other leg). Included by test_core.c after test_mode_ops.c.
#include "mesh_undo.h"
#include "skin_layers.h"

static float skl_sum(const Mesh* m, uint32_t v) {
    float s = 0.0f;
    for (int g = 0; g < m->vgroup_count; g++) s += m->vgroups[g].w[v];
    return s;
}

static void test_skinlayers_compose(void) {
    printf("I19: camadas de pesos (resultado, opacidade, máscara, desligar, achatar)\n");
    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[sph].mesh];
    int ga = mesh_vgroup_add(m, "A"), gb = mesh_vgroup_add(m, "B");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, ga, v, 1.0f);
    mesh_weights_changed(m);
    CHECK(!skin_layers_on(m) && m->skl == NULL, "malha sem camadas: nada é criado");
    bool on = skin_layers_enable(m);
    skin_layers_compose(m);
    uint32_t bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) bad += m->vgroups[ga].w[v] != 1.0f || m->vgroups[gb].w[v] != 0.0f;
    CHECK(on && skin_layers_on(m) && m->skl->count == 1 && bad == 0, "ligar as camadas: a camada base é o que os grupos tinham (%u vértices diferentes)", bad);
    // a layer above with B = 1 where x > 0
    int l1 = skin_layer_add(m, "Braço");
    uint32_t side = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].x > 0.01f) skin_layer_set_weight(m, l1, gb, v, 1.0f), side++;
    skin_layers_compose(m);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bool in = m->co[v].x > 0.01f;
        bad += fabsf(m->vgroups[gb].w[v] - (in ? 1.0f : 0.0f)) > 1e-6f || fabsf(m->vgroups[ga].w[v] - (in ? 0.0f : 1.0f)) > 1e-6f;
    }
    CHECK(l1 == 1 && side > 0 && bad == 0, "camada de cima com peso 1 em %u vértices: neles o grupo dela cobre a base, fora deles a base fica (%u errados)", side, bad);
    skin_layer_set_opacity(m, l1, 0.25f);
    bad = 0;
    float worst = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bool in = m->co[v].x > 0.01f;
        bad += fabsf(m->vgroups[gb].w[v] - (in ? 0.25f : 0.0f)) > 1e-6f || fabsf(m->vgroups[ga].w[v] - (in ? 0.75f : 1.0f)) > 1e-6f;
        worst = fmaxf(worst, fabsf(skl_sum(m, v) - 1.0f));
    }
    CHECK(bad == 0 && worst < 1e-6f, "opacidade 0,25: 0,25 da camada e 0,75 da base (%u errados; a soma por vértice foge de 1 em %.1e)", bad, worst);
    // a partial weight in the layer leaves the rest to the base
    skin_layer_set_opacity(m, l1, 1.0f);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].x > 0.01f) skin_layer_set_weight(m, l1, gb, v, 0.4f);
    skin_layers_compose(m);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bool in = m->co[v].x > 0.01f;
        bad += fabsf(m->vgroups[gb].w[v] - (in ? 0.4f : 0.0f)) > 1e-6f || fabsf(m->vgroups[ga].w[v] - (in ? 0.6f : 1.0f)) > 1e-6f;
    }
    CHECK(bad == 0, "peso 0,4 na camada de cima: a base aparece nos 0,6 que sobram (%u errados)", bad);
    // mask: only z > 0
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0.0f;
    skin_layer_mask_from_selection(m, l1);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bool in = m->co[v].x > 0.01f && m->co[v].z > 0.0f;
        bad += fabsf(m->vgroups[gb].w[v] - (in ? 0.4f : 0.0f)) > 1e-6f;
    }
    CHECK(bad == 0 && m->skl->layers[l1].mask != NULL, "máscara pela seleção: a camada só age nos vértices da máscara (%u errados)", bad);
    skin_layer_mask_clear(m, l1);
    skin_layer_set_enabled(m, l1, false);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) bad += m->vgroups[ga].w[v] != 1.0f || m->vgroups[gb].w[v] != 0.0f;
    CHECK(bad == 0, "camada desligada: os grupos voltam a ser a base, bit a bit (%u diferentes)", bad);
    skin_layer_set_enabled(m, l1, true);
    // order: the base moved above the layer covers it everywhere (it has weight 1 on every vertex)
    bool moved = skin_layer_move(m, l1, -1);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) bad += m->vgroups[ga].w[v] != 1.0f || m->vgroups[gb].w[v] != 0.0f;
    CHECK(moved && bad == 0 && strcmp(m->skl->layers[0].name, "Braço") == 0, "ordem: a base posta por cima cobre a outra camada (%u errados)", bad);
    skin_layer_move(m, 0, +1);
    // duplicate and remove
    int dup = skin_layer_duplicate(m, 1);
    CHECK(dup == 2 && m->skl->count == 3 && strcmp(m->skl->layers[2].name, "Braço.001") == 0 && skin_layer_weight(m, 2, gb, 0) == skin_layer_weight(m, 1, gb, 0),
          "duplicar: a cópia fica por cima com outro nome (%s)", m->skl->count == 3 ? m->skl->layers[2].name : "?");
    bool rem = skin_layer_remove(m, 2);
    CHECK(rem && m->skl->count == 2 && !skin_layer_remove(m, 5), "remover a cópia: 2 camadas de novo");
    // groups added, renamed and removed: the layers follow by name
    int gc = mesh_vgroup_add(m, "C");
    skin_layer_set_weight(m, 1, gc, 3, 0.5f);
    mesh_vgroup_rename(m, gb, "B2");
    float before = skin_layer_weight(m, 1, gb, 0);
    skin_sync(m);
    float w_renamed = skin_layer_weight(m, 1, mesh_vgroup_find(m, "B2"), 0);
    mesh_vgroup_remove(m, ga);
    bool kept = skin_sync(m);
    int gc2 = mesh_vgroup_find(m, "C"), gb2 = mesh_vgroup_find(m, "B2");
    CHECK(kept && m->skl->group_count == 2 && fabsf(skin_layer_weight(m, 1, gc2, 3) - 0.5f) < 1e-6f && w_renamed == before &&
              skin_layer_weight(m, 1, gb2, 0) == before,
          "grupo criado, renomeado e removido: as camadas acompanham pelo nome (peso do grupo novo %.2f)", skin_layer_weight(m, 1, gc2, 3));
    // flatten
    skin_layers_compose(m);
    float* snap = malloc(sizeof *snap * m->vert_count * 2);
    for (uint32_t v = 0; v < m->vert_count; v++) snap[v * 2] = m->vgroups[0].w[v], snap[v * 2 + 1] = m->vgroups[1].w[v];
    skin_layers_flatten(m);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) bad += snap[v * 2] != m->vgroups[0].w[v] || snap[v * 2 + 1] != m->vgroups[1].w[v];
    CHECK(!skin_layers_on(m) && m->skl == NULL && bad == 0, "achatar: as camadas somem e os grupos ficam com o resultado (%u diferentes)", bad);
    free(snap);
    // vertex count changed: one base layer made of the groups
    skin_layers_enable(m);
    skin_layer_add(m, "Extra");
    mesh_add_vert(m, v3(3, 0, 0));
    bool same = skin_sync(m);
    CHECK(!same && m->skl->count == 1 && m->skl->vert_count == m->vert_count, "número de vértices mudou: fica uma camada base feita dos grupos");
    scene_clear(&s);
}

static void test_skinlayers_edit(void) {
    printf("I19: editar a camada ativa com as ferramentas de peso (espelhar), travas, copiar, desfazer\n");
    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[sph].mesh];
    int gs = mesh_vgroup_add(m, "spine"), gl = mesh_vgroup_add(m, "braço.L");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, gs, v, 1.0f);
    mesh_weights_changed(m);
    skin_layers_enable(m);
    int l1 = skin_layer_add(m, "Braços");
    // paint braço.L on the left side into the layer, through the groups (as the brush does)
    skin_edit_begin(m);
    uint32_t zero = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) zero += m->vgroups[gs].w[v] != 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, gl, v, clampf(m->co[v].x, 0.0f, 1.0f) * 0.8f);
    mesh_weights_changed(m);
    skin_edit_end(m);
    CHECK(zero == 0, "ao editar, os grupos mostram só a camada ativa (camada nova: tudo zero; %u vértices com peso da base)", zero);
    uint32_t bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = clampf(m->co[v].x, 0.0f, 1.0f) * 0.8f;
        bad += fabsf(m->vgroups[gl].w[v] - w) > 1e-6f || fabsf(m->vgroups[gs].w[v] - (1.0f - w)) > 1e-6f || skin_layer_weight(m, 0, gs, v) != 1.0f;
    }
    CHECK(bad == 0, "ao terminar, a camada guarda o que foi pintado, a base não muda e os grupos são o resultado (%u errados)", bad);
    // Mirror (the existing tool) on the layer: braço.R appears in the layer, mirrored; the base is untouched
    skin_edit_begin(m);
    int other = -1;
    uint32_t lost = 0, n = weights_mirror(m, gl, true, 1e-4f, &other, &lost);
    skin_edit_end(m);
    int gr = mesh_vgroup_find(m, "braço.R");
    bad = 0;
    uint32_t mirrored = 0;
    float worst = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float want = clampf(-m->co[v].x, 0.0f, 1.0f) * 0.8f;
        float got = gr >= 0 ? skin_layer_weight(m, l1, gr, v) : -1.0f;
        worst = fmaxf(worst, fabsf(got - want));
        mirrored += want > 0.0f ? 1 : 0;
        bad += skin_layer_weight(m, 0, gs, v) != 1.0f || (gr >= 0 && skin_layer_weight(m, 0, gr, v) != 0.0f);
    }
    CHECK(n > 0 && gr >= 0 && other == gr && worst < 1e-5f && bad == 0,
          "espelhar na camada: braço.R nasce nela com os pesos do outro lado (%u vértices, maior erro %.1e, %u sem par); a base fica igual (%u diferentes)",
          mirrored, worst, lost, bad);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float want = clampf(-m->co[v].x, 0.0f, 1.0f) * 0.8f;
        bad += fabsf(m->vgroups[gr].w[v] - want) > 1e-5f;
    }
    CHECK(bad == 0, "o resultado nos grupos tem o lado espelhado (%u errados)", bad);

    // undo: a snapshot before a change brings the layers back
    uint32_t far_r = 0; // a vertex well into the mirrored side
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].x < m->co[far_r].x) far_r = v;
    MeshSnap* s0 = mesh_snap_capture(m, NULL);
    uint64_t rev0 = m->skl->revision;
    skin_layer_set_opacity(m, l1, 0.3f);
    MeshSnap* s1 = mesh_snap_capture(m, s0);
    float after = m->vgroups[gr].w[far_r];
    int ch = mesh_snap_restore(m, s0);
    bad = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) bad += fabsf(m->vgroups[gr].w[v] - clampf(-m->co[v].x, 0.0f, 1.0f) * 0.8f) > 1e-5f;
    bool back = m->skl && m->skl->count == 2 && m->skl->layers[l1].opacity == 1.0f && m->skl->revision == rev0;
    mesh_snap_restore(m, s1);
    CHECK(ch != 0 && back && bad == 0 && m->skl->layers[l1].opacity == 0.3f && m->vgroups[gr].w[far_r] == after && after < 0.3f,
          "desfazer e refazer: as camadas e a opacidade voltam com os grupos (%u errados)", bad);
    mesh_snap_restore(m, s0);
    mesh_snap_free(s1);
    mesh_snap_free(s0);

    // locked group: Smooth on every group leaves it as it was
    skin_layers_flatten(m);
    gs = mesh_vgroup_find(m, "spine"), gl = mesh_vgroup_find(m, "braço.L");
    skin_group_set_locked(m, gl, true);
    float* keep = malloc(sizeof *keep * m->vert_count);
    memcpy(keep, m->vgroups[gl].w, sizeof *keep * m->vert_count);
    SkinLockGuard guard;
    skin_lock_begin(&guard, m);
    uint32_t changed = weights_smooth(m, gl, 1.0f, 3) + weights_smooth(m, gs, 1.0f, 3);
    skin_lock_end(&guard, m, true);
    bad = 0;
    worst = 0.0f;
    uint32_t moved = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bad += m->vgroups[gl].w[v] != keep[v];
        float other_sum = skl_sum(m, v) - m->vgroups[gl].w[v];
        if (other_sum > 0.0f) worst = fmaxf(worst, fabsf(skl_sum(m, v) - 1.0f)), moved++;
    }
    CHECK(skin_locked_count(m) == 1 && changed > 0 && bad == 0 && worst < 1e-5f,
          "grupo travado: Suavizar mexe em %u pesos e o travado fica bit a bit igual (%u diferentes); os outros enchem o que sobra de 1 (erro %.1e)", changed,
          bad, worst);
    free(keep);
    skin_group_set_locked(m, gl, false);
    CHECK(skin_locked_count(m) == 0, "destravar: nenhum grupo travado");

    // copy a vertex's weights to the selected ones, a locked group aside
    uint32_t from = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].x > m->co[from].x) from = v;
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].x < -0.5f;
    skin_group_set_locked(m, gs, true);
    float spine_before = m->vgroups[gs].w[0];
    uint32_t copied = skin_copy_vertex_weights(m, from);
    bad = 0;
    uint32_t sel = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (!m->vsel[v]) continue;
        sel++;
        bad += m->vgroups[gl].w[v] != m->vgroups[gl].w[from];
    }
    CHECK(copied > 0 && sel > 0 && bad == 0 && m->vgroups[gs].w[0] == spine_before, "copiar os pesos de um vértice para %u selecionados (%u mudaram; grupo travado fica)", sel,
          copied);
    scene_clear(&s);
}

static void test_skinlayers_transfer(void) {
    printf("I19: transferir pesos entre malhas (ponto mais próximo da superfície), para dentro de uma camada\n");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_uv_sphere(&s, 32, 16, 1.0f, v3(0, 0, 0));
    int b = scene_add_uv_sphere(&s, 48, 24, 1.02f, v3(5, 0, 0)); // another topology, a little larger, somewhere else
    Mesh* src = &s.meshes[s.objects[a].mesh];
    Mesh* dst = &s.meshes[s.objects[b].mesh];
    int g0 = mesh_vgroup_add(src, "upper"), g1 = mesh_vgroup_add(src, "lower");
    for (uint32_t v = 0; v < src->vert_count; v++) {
        float t = clampf(src->co[v].z * 0.5f + 0.5f, 0.0f, 1.0f);
        mesh_set_weight(src, g0, v, t);
        mesh_set_weight(src, g1, v, 1.0f - t);
    }
    mesh_weights_changed(src);
    int old = mesh_vgroup_add(dst, "old");
    for (uint32_t v = 0; v < dst->vert_count; v++) mesh_set_weight(dst, old, v, 1.0f);
    mesh_weights_changed(dst);
    skin_layers_enable(dst);
    int l1 = skin_layer_add(dst, "Transferido");
    // src's object space to dst's: both spheres are at their objects' origins, so the vertices line up as they are
    skin_edit_begin(dst);
    double t0 = tl_time_seconds();
    uint32_t n = skin_transfer_weights(src, mat4_identity(), dst, false, 0.0f);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    skin_edit_end(dst);
    int d0 = mesh_vgroup_find(dst, "upper"), d1 = mesh_vgroup_find(dst, "lower");
    float worst = 0.0f, mean = 0.0f, sumw = 0.0f;
    uint32_t bad_base = 0;
    for (uint32_t v = 0; d0 >= 0 && d1 >= 0 && v < dst->vert_count; v++) {
        float t = clampf(dst->co[v].z / 1.02f * 0.5f + 0.5f, 0.0f, 1.0f);
        float e = fabsf(skin_layer_weight(dst, l1, d0, v) - t);
        worst = fmaxf(worst, e), mean += e;
        sumw = fmaxf(sumw, fabsf(skin_layer_weight(dst, l1, d0, v) + skin_layer_weight(dst, l1, d1, v) - 1.0f));
        bad_base += skin_layer_weight(dst, 0, old, v) != 1.0f;
    }
    mean /= (float)(dst->vert_count ? dst->vert_count : 1);
    printf("  medida: transferir de %u para %u vértices: erro médio %.4f, maior %.4f, %.2f ms\n", src->vert_count, dst->vert_count, mean, worst, ms);
    CHECK(n == dst->vert_count && d0 >= 0 && d1 >= 0 && worst < 0.02f && sumw < 1e-4f && bad_base == 0,
          "esfera de %u vértices para outra de %u: erro médio %.4f, maior %.4f contra a função dos pesos; a soma segue 1 (erro %.1e); a base do destino não muda; %.2f ms",
          src->vert_count, dst->vert_count, mean, worst, sumw, ms);
    uint32_t bad = 0;
    for (uint32_t v = 0; d0 >= 0 && v < dst->vert_count; v++) bad += fabsf(dst->vgroups[d0].w[v] - skin_layer_weight(dst, l1, d0, v)) > 1e-5f || dst->vgroups[old].w[v] > 1e-5f;
    CHECK(bad == 0, "a camada transferida, cheia, cobre a base no resultado (%u errados)", bad);
    // max distance and selected only
    Mesh* far = &s.meshes[s.objects[scene_add_uv_sphere(&s, 16, 8, 3.0f, v3(0, 0, 0))].mesh];
    uint32_t n_far = skin_transfer_weights(src, mat4_identity(), far, false, 0.5f);
    for (uint32_t v = 0; v < far->vert_count; v++) far->vsel[v] = v < 10;
    uint32_t n_sel = skin_transfer_weights(src, mat4_identity(), far, true, 0.0f);
    CHECK(n_far == 0 && n_sel == 10, "distância máxima 0,5 m numa esfera a 2 m: %u vértices; só os selecionados: %u de 10", n_far, n_sel);
    // a moved source: the matrix brings it over the destination
    uint32_t n_off = skin_transfer_weights(src, mat4_translate(v3(100, 0, 0)), far, false, 5.0f);
    CHECK(n_off == 0, "origem levada para longe pela matriz: nada dentro da distância (%u)", n_off);
    scene_clear(&s);
}

static void test_skinlayers_file(void) {
    printf("I19: camadas e travas no .tlend\n");
    static Scene s, back;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[sph].mesh];
    int ga = mesh_vgroup_add(m, "A"), gb = mesh_vgroup_add(m, "B");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, ga, v, 1.0f);
    mesh_weights_changed(m);
    View3D v3d;
    view3d_init(&v3d);
    char err[256] = "";
    const char* p0 = "test_skinlayers_plain.tlend";
    const char* p1 = "test_skinlayers.tlend";
    bool s0 = scene_save_file(&s, &v3d, p0, err, sizeof err);
    FILE* f = fopen(p0, "rb");
    bool has = false;
    char line[512];
    while (f && fgets(line, sizeof line, f)) has = has || strncmp(line, "skin ", 5) == 0;
    if (f) fclose(f);
    CHECK(s0 && !has, "cena sem camadas nem travas: o arquivo não ganha nenhuma linha nova");
    skin_layers_enable(m);
    int l1 = skin_layer_add(m, "Camada de cima");
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->co[v].z > 0.2f) skin_layer_set_weight(m, l1, gb, v, 0.7f);
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].x > 0.0f;
    skin_layer_mask_from_selection(m, l1);
    skin_layer_set_opacity(m, l1, 0.6f);
    skin_group_set_locked(m, gb, true);
    skin_layers_compose(m);
    bool s1 = scene_save_file(&s, &v3d, p1, err, sizeof err), ld = s1 && scene_load_file(&back, NULL, p1, err, sizeof err);
    const Mesh* r = ld ? &back.meshes[back.objects[sph].mesh] : NULL;
    uint32_t bad = 0;
    bool shape = r && r->skl && r->skl->count == 2 && r->skl->active == l1 && strcmp(r->skl->layers[1].name, "Camada de cima") == 0 &&
                 fabsf(r->skl->layers[1].opacity - 0.6f) < 1e-6f && r->skl->layers[1].mask && skin_group_locked(r, gb) && !skin_group_locked(r, ga);
    for (uint32_t v = 0; shape && v < m->vert_count; v++) {
        bad += skin_layer_weight(r, 1, gb, v) != skin_layer_weight(m, 1, gb, v) || skin_layer_weight(r, 0, ga, v) != skin_layer_weight(m, 0, ga, v) ||
               r->skl->layers[1].mask[v] != m->skl->layers[1].mask[v] || r->vgroups[ga].w[v] != m->vgroups[ga].w[v] || r->vgroups[gb].w[v] != m->vgroups[gb].w[v];
    }
    CHECK(ld && shape && bad == 0, "salvar e abrir: 2 camadas, nome, opacidade, máscara, camada ativa, trava e pesos iguais (%u diferentes)%s%s", bad, err[0] ? ": " : "", err);
    if (ld) scene_clear(&back);
    scene_clear(&s);
    remove(p0);
    remove(p1);
}

// A pair of legs under a pelvis, as closed shells in one mesh: two tubes of radius `radius` centred at x = +-cx, from
// z = 0 to 0.8, and a box over their tops.
static void skl_tube(Mesh* m, float cx, float radius, int seg, int rings) {
    uint32_t base = m->vert_count;
    for (int r = 0; r <= rings; r++)
        for (int k = 0; k < seg; k++) {
            float a = (float)k / (float)seg * 6.2831853f;
            mesh_add_vert(m, v3(cx + cosf(a) * radius, sinf(a) * radius, 0.8f * (float)r / (float)rings));
        }
    for (int r = 0; r < rings; r++)
        for (int k = 0; k < seg; k++) {
            uint32_t q[4] = { base + (uint32_t)(r * seg + k), base + (uint32_t)(r * seg + (k + 1) % seg), base + (uint32_t)((r + 1) * seg + (k + 1) % seg),
                              base + (uint32_t)((r + 1) * seg + k) };
            mesh_add_face(m, q, 4);
        }
    uint32_t lo = mesh_add_vert(m, v3(cx, 0, 0)), hi = mesh_add_vert(m, v3(cx, 0, 0.8f));
    for (int k = 0; k < seg; k++) {
        uint32_t t0[3] = { lo, base + (uint32_t)((k + 1) % seg), base + (uint32_t)k };
        uint32_t t1[3] = { hi, base + (uint32_t)(rings * seg + k), base + (uint32_t)(rings * seg + (k + 1) % seg) };
        mesh_add_face(m, t0, 3);
        mesh_add_face(m, t1, 3);
    }
}

static void skl_box(Mesh* m, vec3 lo, vec3 hi) {
    uint32_t v[8];
    for (int i = 0; i < 8; i++) v[i] = mesh_add_vert(m, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
    static const int q[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int f = 0; f < 6; f++) {
        uint32_t idx[4] = { v[q[f][0]], v[q[f][1]], v[q[f][2]], v[q[f][3]] };
        mesh_add_face(m, idx, 4);
    }
}

static float skl_seg_dist(vec3 p, vec3 a, vec3 b) {
    vec3 d = v3_sub(b, a);
    float t = clampf(v3_dot(v3_sub(p, a), d) / v3_dot(d, d), 0.0f, 1.0f);
    return v3_len(v3_sub(p, v3_add(a, v3_scale(d, t))));
}

static void test_skinlayers_voxel(void) {
    printf("I19: Geodesic Voxel Bind num par de pernas (sem vazamento de uma perna para a outra)\n");
    const float cx = 0.14f, radius = 0.10f; // 8 cm between the legs
    static Mesh m;
    memset(&m, 0, sizeof m);
    m.used = true;
    skl_tube(&m, +cx, radius, 24, 16);
    skl_tube(&m, -cx, radius, 24, 16);
    skl_box(&m, v3(-0.26f, -0.12f, 0.7f), v3(0.26f, 0.12f, 1.0f));
    mesh_rebuild(&m);
    static Armature a;
    armature_init(&a);
    // thigh, shin and foot per leg, and the pelvis
    enum { NB = 7 };
    int bone[NB];
    bone[0] = armature_add_bone(&a, "coxa.L", v3(+cx, 0, 0.75f), v3(+cx, 0, 0.42f));
    bone[1] = armature_add_bone(&a, "canela.L", v3(+cx, 0, 0.42f), v3(+cx, 0, 0.08f));
    bone[2] = armature_add_bone(&a, "pe.L", v3(+cx, 0, 0.08f), v3(+cx, -0.07f, 0.02f));
    bone[3] = armature_add_bone(&a, "coxa.R", v3(-cx, 0, 0.75f), v3(-cx, 0, 0.42f));
    bone[4] = armature_add_bone(&a, "canela.R", v3(-cx, 0, 0.42f), v3(-cx, 0, 0.08f));
    bone[5] = armature_add_bone(&a, "pe.R", v3(-cx, 0, 0.08f), v3(-cx, -0.07f, 0.02f));
    bone[6] = armature_add_bone(&a, "pelve", v3(0, 0, 0.75f), v3(0, 0, 0.95f));
    for (int k = 0; k < NB; k++) a.bones[bone[k]].deform = true;
    const float falloff = 0.2f;
    const int max_infl = 4;
    const int res_list[2] = { 64, 128 };
    for (int ri = 0; ri < 2; ri++) {
        while (m.vgroup_count) mesh_vgroup_remove(&m, 0);
        SkinVoxelStats st;
        int n = skin_voxel_bind(&a, mat4_identity(), &m, res_list[ri], falloff, max_infl, &st);
        int grp[NB];
        for (int k = 0; k < NB; k++) grp[k] = mesh_vgroup_find(&m, a.bones[bone[k]].name);
        // The left leg: how much of the right leg's bones it got, by the voxels and by distances in a straight line with
        // the same falloff and the same number of bones kept. From the knee down (z < 0.4) and on the thigh (0.4 to 0.6).
        float leak_low = 0.0f, leak_up = 0.0f, line_low = 0.0f, line_up = 0.0f, worst_sum = 0.0f, own_min = 1.0f;
        uint32_t low = 0, up = 0, leak_low_n = 0, line_low_n = 0;
        for (uint32_t v = 0; n == NB && v < m.vert_count; v++) {
            worst_sum = fmaxf(worst_sum, fabsf(skl_sum(&m, v) - 1.0f));
            vec3 p = m.co[v];
            if (p.x < 0.0f || p.z > 0.6f) continue;
            bool lower = p.z < 0.4f;
            float w = m.vgroups[grp[3]].w[v] + m.vgroups[grp[4]].w[v] + m.vgroups[grp[5]].w[v];
            float own = m.vgroups[grp[0]].w[v] + m.vgroups[grp[1]].w[v] + m.vgroups[grp[2]].w[v];
            own_min = fminf(own_min, own);
            float ws[NB], sum = 0.0f, other = 0.0f;
            for (int k = 0; k < NB; k++) {
                float x = skl_seg_dist(p, a.bones[bone[k]].head, a.bones[bone[k]].tail) / 1.0f; // the mesh's longest side is 1 m
                float den = (1.0f - falloff) * x + falloff * x * x;
                ws[k] = 1.0f / (den * den);
            }
            for (int q = 0; q < max_infl; q++) {
                int best = 0;
                for (int k = 1; k < NB; k++)
                    if (ws[k] > ws[best]) best = k;
                sum += ws[best];
                other += best >= 3 && best <= 5 ? ws[best] : 0.0f;
                ws[best] = -1.0f;
            }
            float line = other / sum;
            if (lower) low++, leak_low = fmaxf(leak_low, w), line_low = fmaxf(line_low, line), leak_low_n += w > 0.0f, line_low_n += line > 0.01f;
            else up++, leak_up = fmaxf(leak_up, w), line_up = fmaxf(line_up, line);
        }
        printf("  medida: resolução %d, grade %d x %d x %d, %u voxels sólidos, %.0f ms; joelho para baixo (%u vértices): outra perna %.4f pelos voxels, %.3f em linha reta (%u "
               "vértices acima de 1%%); coxa (%u vértices): %.3f pelos voxels, %.3f em linha reta; própria perna no mínimo %.3f\n",
               res_list[ri], st.res[0], st.res[1], st.res[2], st.solid, st.seconds * 1000.0, low, leak_low, line_low, line_low_n, up, leak_up, line_up, own_min);
        CHECK(n == NB && low > 0 && leak_low == 0.0f && leak_low_n == 0 && own_min > 0.5f && worst_sum < 1e-3f && st.unreached == 0,
              "resolução %d (grade %d x %d x %d, %u voxels sólidos, %.0f ms): do joelho para baixo (%u vértices da perna esquerda) os ossos da outra perna pesam %.4f "
              "(%u vértices com algum peso); em linha reta, com a mesma queda, pesariam até %.3f (%u vértices acima de 1%%); os ossos da própria perna pesam no mínimo %.3f",
              res_list[ri], st.res[0], st.res[1], st.res[2], st.solid, st.seconds * 1000.0, low, leak_low, leak_low_n, line_low, line_low_n, own_min);
        CHECK(line_low > 0.1f && up > 0 && leak_up < line_up,
              "o mesmo teste em linha reta vaza (%.3f): a diferença vem das distâncias por dentro da malha; na coxa (%u vértices, perto da pelve) a outra perna chega a "
              "%.3f pelos voxels, por dentro da pelve, contra %.3f em linha reta",
              line_low, up, leak_up, line_up);
    }
    // the weights follow the armature: turning the left thigh moves the left leg only
    vec3* out = malloc(sizeof *out * m.vert_count);
    quat_from_axis_angle(v3(1, 0, 0), 0.6f, a.bones[bone[0]].quat);
    armature_update(&a);
    armature_deform(&a, mat4_identity(), &m, out);
    float moved_l = 0.0f, moved_r = 0.0f;
    for (uint32_t v = 0; v < m.vert_count; v++) {
        if (m.co[v].z > 0.4f) continue;
        float d = v3_len(v3_sub(out[v], m.co[v]));
        if (m.co[v].x > 0.0f) moved_l = fmaxf(moved_l, d);
        else moved_r = fmaxf(moved_r, d);
    }
    printf("  medida: coxa esquerda girada 0,6 rad: perna esquerda anda até %.3f m, direita %.1e m (do joelho para baixo)\n", moved_l, moved_r);
    CHECK(moved_l > 0.05f && moved_r < 1e-5f, "girar a coxa esquerda 0,6 rad: do joelho para baixo a perna esquerda anda até %.3f m e a direita %.1e m", moved_l, moved_r);
    free(out);
    // locked group: a new bind leaves it alone
    int gp = mesh_vgroup_find(&m, "pelve");
    for (uint32_t v = 0; v < m.vert_count; v++) m.vgroups[gp].w[v] = 0.123f;
    skin_group_set_locked(&m, gp, true);
    skin_voxel_bind(&a, mat4_identity(), &m, 32, falloff, max_infl, NULL);
    uint32_t bad = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) bad += m.vgroups[gp].w[v] != 0.123f;
    CHECK(bad == 0, "grupo travado: o voxel bind não mexe nele (%u diferentes)", bad);
    armature_free(&a);
    mesh_free(&m);
}

static void test_skinlayers_all(void) {
    test_skinlayers_compose();
    test_skinlayers_edit();
    test_skinlayers_transfer();
    test_skinlayers_file();
    test_skinlayers_voxel();
}
