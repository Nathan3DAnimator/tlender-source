// Plan item M7c (`tlender_tests modeops`): the operations behind the Weights menu of Weight Paint and the Select menu
// of Sculpt Curves (mode_ops.h), by the functions and by their operators' names. Included by test_core.c.
#include "hair.h"
#include "mode_ops.h"
#include "op_registry.h"
#include "keymap.h"
#include "uv.h"
#include "uv_edit.h"

static void mo_undo(void* app, const char* label) {
    (void)label;
    (*(int*)app)++;
}

static float mo_max(const Mesh* m, int g) {
    float top = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) top = fmaxf(top, mesh_weight(m, g, v));
    return top;
}

static void test_mode_ops_weights(void) {
    printf("M7c: menu Pesos (normalizar, inverter, limpar, quantizar, níveis, suavizar, espelhar, definir)\n");
    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[sph].mesh];
    int g = mesh_vgroup_add(m, "braço.L");
    // the left side (x > 0) weighted by x, up to 0.8
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, clampf(m->co[v].x, 0.0f, 1.0f) * 0.8f);
    mesh_weights_changed(m);
    float top0 = mo_max(m, g);
    uint32_t n = weights_normalize_group(m, g);
    CHECK(fabsf(top0 - 0.8f) < 1e-4f && n > 0 && fabsf(mo_max(m, g) - 1.0f) < 1e-6f && weights_normalize_group(m, g) == 0,
          "Normalizar: o maior peso vai de %.2f a 1 (%u vértices); de novo não muda nada", top0, n);
    // Mirror with the names flipped: braço.R is made and gets the weights of the other side of X
    int other = -1;
    uint32_t lost = 99;
    n = weights_mirror(m, g, true, 1e-4f, &other, &lost);
    bool mirrored = other >= 0 && other != g && strcmp(m->vgroups[other].name, "braço.R") == 0 && m->vgroup_active == g && lost == 0;
    float merr = 0.0f, lsum = 0.0f;
    for (uint32_t v = 0; mirrored && v < m->vert_count; v++) {
        float want = clampf(-m->co[v].x, 0.0f, 1.0f) / 1.0f; // the right side by -x, normalized like the left
        merr = fmaxf(merr, fabsf(mesh_weight(m, other, v) - want));
        lsum += mesh_weight(m, g, v); // the left group took the (empty) right one's weights
    }
    CHECK(mirrored && n > 0 && merr < 1e-4f && lsum == 0.0f, "Espelhar: braço.R criado com os pesos do outro lado de X (erro %.5f, %u sem par)",
          merr, lost);
    // back: mirroring again swaps them back
    weights_mirror(m, g, true, 1e-4f, NULL, NULL);
    float back = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) back = fmaxf(back, fabsf(mesh_weight(m, g, v) - clampf(m->co[v].x, 0.0f, 1.0f)));
    CHECK(back < 1e-4f && mo_max(m, other) == 0.0f, "Espelhar de novo devolve os pesos ao grupo de origem (erro %.5f)", back);
    // Quantize, Levels, Clean, Invert, Smooth, Set
    n = weights_quantize(m, g, 4);
    bool steps = true;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = mesh_weight(m, g, v) * 4.0f;
        steps = steps && fabsf(w - roundf(w)) < 1e-5f;
    }
    CHECK(n > 0 && steps, "Quantizar em 4 passos: todos os pesos em 0, 0,25, 0,5, 0,75 ou 1 (%u mudaram)", n);
    n = weights_levels(m, g, -0.25f, 2.0f);
    bool lv = true;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = mesh_weight(m, g, v) * 2.0f; // (q - 0.25) * 2 of q in quarters: halves
        lv = lv && fabsf(w - roundf(w)) < 1e-5f;
    }
    CHECK(n > 0 && lv && fabsf(mo_max(m, g) - 1.0f) < 1e-6f, "Níveis (deslocamento -0,25, ganho 2): pesos em 0, 0,5 ou 1 (%u mudaram)", n);
    uint32_t in_group = mesh_vgroup_vert_count(m, g);
    n = weights_clean(m, g, 0.5f);
    CHECK(n > 0 && mesh_vgroup_vert_count(m, g) == in_group - n && mo_max(m, g) == 1.0f, "Limpar até 0,5: %u vértices saem do grupo, os de peso 1 ficam", n);
    uint32_t ones = mesh_vgroup_vert_count(m, g);
    n = weights_invert(m, g);
    CHECK(n == m->vert_count && mesh_vgroup_vert_count(m, g) == m->vert_count - ones, "Inverter: quem tinha 1 sai, quem não tinha peso fica com 1 (%u no grupo)",
          mesh_vgroup_vert_count(m, g));
    double mean0 = 0, var0 = 0, mean1 = 0, var1 = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) mean0 += mesh_weight(m, g, v) / m->vert_count;
    for (uint32_t v = 0; v < m->vert_count; v++) var0 += pow(mesh_weight(m, g, v) - mean0, 2) / m->vert_count;
    n = weights_smooth(m, g, 0.5f, 3);
    for (uint32_t v = 0; v < m->vert_count; v++) mean1 += mesh_weight(m, g, v) / m->vert_count;
    for (uint32_t v = 0; v < m->vert_count; v++) var1 += pow(mesh_weight(m, g, v) - mean1, 2) / m->vert_count;
    CHECK(n > 0 && var1 < var0 * 0.98 && fabs(mean1 - mean0) < 0.05, "Suavizar: a variação cai (%.4f -> %.4f) e a média fica (%.3f -> %.3f)", var0, var1,
          mean0, mean1);
    n = weights_fill(m, g, 0.35f);
    bool filled = true;
    for (uint32_t v = 0; v < m->vert_count; v++) filled = filled && mesh_weight(m, g, v) == 0.35f;
    CHECK(n > 0 && filled && weights_fill(m, g, 0.35f) == 0, "Definir peso: todos os vértices com 0,35");
    // a group without a side mirrors inside itself
    int c = mesh_vgroup_add(m, "centro");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, c, v, m->co[v].x > 0.3f ? 1.0f : 0.0f);
    weights_mirror(m, c, true, 1e-4f, &other, NULL);
    bool swapped = other == c;
    for (uint32_t v = 0; v < m->vert_count; v++) swapped = swapped && (mesh_weight(m, c, v) == 1.0f) == (m->co[v].x < -0.3f);
    CHECK(swapped, "Espelhar um grupo sem lado no nome: os pesos trocam de lado dentro do grupo");
    CHECK(weights_normalize_group(m, 99) == 0 && weights_invert(m, -1) == 0 && weights_clean(NULL, 0, 0.1f) == 0, "grupo inválido: nada acontece");

    // by the operators' names (the command line, the profiles' menus): one undo step when something changed
    int undos = 0;
    OpContext ctx = { &s, &undos, NULL, NULL, mo_undo, "" };
    char err[240] = "";
    scene_select_only(&s, sph);
    m->vgroup_active = g;
    int r1 = op_call(&ctx, "paint.weight_set", "weight=0.5", err, sizeof err);
    int r2 = op_call(&ctx, "paint.weight_levels", "offset=0.25 gain=1", err, sizeof err);
    int r3 = op_call(&ctx, "paint.weight_normalize", "", err, sizeof err);
    int r4 = op_call(&ctx, "paint.weight_normalize", "", err, sizeof err); // nothing left to do
    CHECK(r1 == OP_DONE && r2 == OP_DONE && r3 == OP_DONE && r4 == OP_NOTHING && undos == 3 && fabsf(mo_max(m, g) - 1.0f) < 1e-6f,
          "operadores paint.weight_set, _levels e _normalize: 3 passos de desfazer, o que não muda nada não gera passo (%d %d %d %d, %d)", r1, r2,
          r3, r4, undos);
    static const char* const ids[] = { "paint.weight_normalize_all", "paint.weight_normalize", "paint.weight_mirror", "paint.weight_invert",
                                       "paint.weight_clean", "paint.weight_quantize", "paint.weight_levels", "paint.weight_smooth",
                                       "paint.weight_limit_total", "paint.weight_set" };
    bool all = true;
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) all = all && op_find(ids[i]) != NULL && op_can_run(&ctx, ids[i]);
    CHECK(all, "os dez operadores do menu Pesos estão no registro e podem rodar com um grupo ativo");
    m->vgroup_active = -1;
    CHECK(!op_can_run(&ctx, "paint.weight_invert") && op_call(&ctx, "paint.weight_invert", "", err, sizeof err) == OP_REFUSED,
          "sem grupo ativo os operadores de peso são recusados");
    scene_clear(&s);
}

static void test_mode_ops_curves(void) {
    printf("M7c: Sculpt de curvas > Selecionar (tudo, nada, inverter, aleatório)\n");
    static Scene s;
    scene_init_empty(&s);
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    int ho = scene_add_hair(&s, ground, HAIR_PRESET_FUR);
    Hair* h = ho >= 0 ? hair_active(&s) : NULL;
    CHECK(h != NULL, "hair ativo depois de adicionar");
    if (!h) {
        scene_clear(&s);
        return;
    }
    const Mesh* rest = hair_rest_mesh(&s, h, NULL, NULL);
    if (rest && h->guides.count < 200) hair_grow_guides(h, rest, 200, 0.1f, 6, -1.0f, 0.3f, 7u);
    uint32_t total = h->guides.count;
    CHECK(total >= 200 && hair_selected_count(h) == total, "%u guias, todas selecionadas ao nascer", total);
    uint32_t n1 = hair_select_all(h, 1);
    CHECK(n1 == total && hair_selected_count(h) == 0 && hair_select_all(h, 1) == 0, "Nada: nenhuma selecionada; de novo não muda");
    uint32_t n2 = hair_select_random(h, 0.5f, 3u);
    uint32_t half = hair_selected_count(h);
    CHECK(n2 == half && half > total / 4 && half < total * 3 / 4, "Aleatório 0,5: %u de %u", half, total);
    float* keep = malloc(sizeof *keep * total);
    memcpy(keep, h->guides.sel, sizeof *keep * total);
    hair_select_all(h, 1);
    hair_select_random(h, 0.5f, 3u);
    bool same = memcmp(keep, h->guides.sel, sizeof *keep * total) == 0;
    hair_select_random(h, 0.5f, 4u);
    bool other = memcmp(keep, h->guides.sel, sizeof *keep * total) != 0;
    CHECK(same && other, "a mesma semente dá as mesmas guias; outra semente, outras");
    memcpy(h->guides.sel, keep, sizeof *keep * total);
    free(keep);
    uint32_t n3 = hair_select_all(h, 2);
    CHECK(n3 == total && hair_selected_count(h) == total - half, "Inverter: %u selecionadas", hair_selected_count(h));
    CHECK(hair_select_all(h, 0) == half && hair_selected_count(h) == total, "Tudo: todas de novo");
    int undos = 0;
    OpContext ctx = { &s, &undos, NULL, NULL, mo_undo, "" };
    char err[240] = "";
    int r1 = op_call(&ctx, "curves.select_all", "action=deselect", err, sizeof err);
    int r2 = op_call(&ctx, "curves.select_random", "ratio=0.25 seed=9", err, sizeof err);
    uint32_t quarter = hair_selected_count(hair_active(&s));
    int r3 = op_call(&ctx, "curves.select_all", "action=errado", err, sizeof err);
    CHECK(r1 == OP_DONE && r2 == OP_DONE && r3 == OP_REFUSED && undos == 2 && quarter > 0 && quarter < total / 2,
          "operadores curves.select_all e curves.select_random (%u selecionadas, %d passos de desfazer)", quarter, undos);
    scene_select_only(&s, ground);
    CHECK(!op_can_run(&ctx, "curves.select_all"), "sem hair ativo o operador não pode rodar");
    scene_clear(&s);
}

// --- M7d: Live Unwrap (`tlender_tests liveunwrap`) --------------------------------------------------------------

// Two flat grids of n x n quads side by side (two islands with no seam between: they share no edge), in the XY plane.
static void lu_two_grids(Mesh* m, int n, uint32_t first_vert[2]) {
    mesh_reset(m);
    for (int g = 0; g < 2; g++) {
        first_vert[g] = m->vert_count;
        for (int j = 0; j <= n; j++)
            for (int i = 0; i <= n; i++) mesh_add_vert(m, v3((float)g * 3.0f + (float)i / (float)n, (float)j / (float)n * 1.5f, 0.0f));
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                uint32_t a = first_vert[g] + (uint32_t)(i + j * (n + 1));
                uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
                mesh_add_face(m, q, 4);
            }
    }
    mesh_rebuild(m);
}

// Every corner (loop) of a vertex pinned at (u, v).
static uint32_t lu_pin(Mesh* m, uint32_t vert, float u, float v) {
    uint32_t first = UINT32_MAX;
    for (uint32_t l = 0; l < m->loop_count; l++) {
        if (m->loops[l] != vert) continue;
        m->lflag[l] |= MESH_LOOP_UV_PIN;
        m->uv[l][0] = u, m->uv[l][1] = v;
        if (first == UINT32_MAX) first = l;
    }
    return first;
}

static float lu_diff(const Mesh* a, const float (*uv)[2], uint32_t l0, uint32_t l1) {
    float d = 0.0f;
    for (uint32_t l = l0; l < l1; l++) d = fmaxf(d, fmaxf(fabsf(a->uv[l][0] - uv[l][0]), fabsf(a->uv[l][1] - uv[l][1])));
    return d;
}

static void test_live_unwrap(void) {
    printf("M7d: Live Unwrap (as ilhas com pino movido são desembrulhadas de novo, com os pinos onde estão)\n");
    static Mesh m;
    uint32_t fv[2];
    const int n = 6;
    lu_two_grids(&m, n, fv);
    uint32_t half = m.loop_count / 2; // the first grid's corners come first
    UvUnwrapOptions o;
    uv_unwrap_defaults(&o);
    o.pack = false;
    UvResult r;
    CHECK(uv_unwrap(&m, &o, &r) && r.islands == 2, "duas grades: 2 ilhas desembrulhadas");
    // island A: two pins at opposite corners of the first grid
    uint32_t va = fv[0], vb = fv[0] + (uint32_t)((n + 1) * (n + 1) - 1);
    uint32_t la = lu_pin(&m, va, 0.10f, 0.10f), lb = lu_pin(&m, vb, 0.60f, 0.85f);
    float (*before)[2] = malloc(sizeof *before * m.loop_count);
    memcpy(before, m.uv, sizeof *before * m.loop_count);
    // nothing pinned was moved in the list: nothing happens
    uint32_t free_loop = la + 1;
    CHECK(uv_live_unwrap(&m, NULL, &free_loop, 1, UV_CONFORMAL, 10) == 0 && lu_diff(&m, before, 0, m.loop_count) == 0.0f,
          "um UV sem pino na lista dos movidos: nenhuma ilha refeita");
    // the pin moves: island A is flattened again, island B is not touched
    m.uv[lb][0] = 0.90f, m.uv[lb][1] = 0.40f;
    memcpy(before, m.uv, sizeof *before * m.loop_count);
    int redone = uv_live_unwrap(&m, NULL, &lb, 1, UV_CONFORMAL, 10);
    bool pins = fabsf(m.uv[la][0] - 0.10f) < 1e-5f && fabsf(m.uv[la][1] - 0.10f) < 1e-5f && fabsf(m.uv[lb][0] - 0.90f) < 1e-5f &&
                fabsf(m.uv[lb][1] - 0.40f) < 1e-5f;
    CHECK(redone == 1 && pins && lu_diff(&m, before, 0, half) > 0.05f && lu_diff(&m, before, half, m.loop_count) == 0.0f,
          "mover um pino: 1 ilha refeita, os pinos ficam (erro < 1e-5), os outros UVs da ilha mudam (%.3f) e a outra ilha não (%g)",
          lu_diff(&m, before, 0, half), lu_diff(&m, before, half, m.loop_count));
    // a flat grid with two pins is a similarity of its 3D shape: every UV where that similarity puts it
    vec3 pa = m.co[va], pb = m.co[vb];
    float dx = pb.x - pa.x, dy = pb.y - pa.y, du = 0.90f - 0.10f, dv = 0.40f - 0.10f, len2 = dx * dx + dy * dy;
    float ca = (du * dx + dv * dy) / len2, sa = (dv * dx - du * dy) / len2; // scale * cos, scale * sin
    float sim = 0.0f;
    for (uint32_t l = 0; l < half; l++) {
        vec3 p = m.co[m.loops[l]];
        float x = p.x - pa.x, y = p.y - pa.y;
        sim = fmaxf(sim, fmaxf(fabsf(m.uv[l][0] - (0.10f + ca * x - sa * y)), fabsf(m.uv[l][1] - (0.10f + sa * x + ca * y))));
    }
    int flipped = 0;
    float dist = uv_distortion(&m, NULL, &flipped);
    CHECK(sim < 2e-4f && flipped == 0, "a ilha refeita é a grade girada e escalada pelos dois pinos (erro %.6f, distorção %.5f, %d invertidas)", sim,
          dist, flipped);
    // the same as the Unwrap operator with those pins (no packing)
    static Mesh ref;
    mesh_copy(&ref, &m);
    uv_unwrap(&ref, &o, &r);
    CHECK(lu_diff(&ref, (const float(*)[2])m.uv, 0, half) < 1e-5f, "igual ao U > Desembrulhar com os mesmos pinos (diferença %.6f)",
          lu_diff(&ref, (const float(*)[2])m.uv, 0, half));
    mesh_free(&ref);
    // island B gets a pin too: with the list only A is redone; without a list, every island with a pin
    uint32_t lc = lu_pin(&m, fv[1], 2.0f, 2.0f);
    m.uv[lb][0] = 0.70f;
    memcpy(before, m.uv, sizeof *before * m.loop_count);
    redone = uv_live_unwrap(&m, NULL, &lb, 1, UV_CONFORMAL, 10);
    CHECK(redone == 1 && lu_diff(&m, before, half, m.loop_count) == 0.0f, "a ilha com pino que não foi movido fica como estava");
    redone = uv_live_unwrap(&m, NULL, NULL, 0, UV_CONFORMAL, 10);
    CHECK(redone == 2 && fabsf(m.uv[lc][0] - 2.0f) < 1e-5f && fabsf(m.uv[lc][1] - 2.0f) < 1e-5f, "sem lista: as duas ilhas com pino são refeitas");
    // only the masked faces: island A out of the mask is left alone
    bool* mask = calloc(m.face_count, sizeof *mask);
    for (uint32_t f = m.face_count / 2; f < m.face_count; f++) mask[f] = true;
    m.uv[lb][0] = 0.95f;
    memcpy(before, m.uv, sizeof *before * m.loop_count);
    redone = uv_live_unwrap(&m, mask, &lb, 1, UV_CONFORMAL, 10);
    CHECK(redone == 0 && lu_diff(&m, before, 0, m.loop_count) == 0.0f, "faces fora da máscara (as que o editor não mostra) não entram");
    free(mask);
    // Minimum Stretch keeps the pins too
    m.uv[lb][0] = 0.80f, m.uv[lb][1] = 0.50f;
    redone = uv_live_unwrap(&m, NULL, &lb, 1, UV_MIN_STRETCH, 10);
    CHECK(redone == 1 && fabsf(m.uv[lb][0] - 0.80f) < 1e-4f && fabsf(m.uv[lb][1] - 0.50f) < 1e-4f && fabsf(m.uv[la][0] - 0.10f) < 1e-4f,
          "Estique mínimo: os pinos também ficam");
    // Select Pinned
    bool* all_faces = malloc(sizeof *all_faces * m.face_count);
    for (uint32_t f = 0; f < m.face_count; f++) all_faces[f] = true;
    uvedit_select_all(&m, all_faces, 1);
    uint32_t np = uvedit_select_pinned(&m, all_faces);
    free(all_faces);
    uint32_t nsel = 0;
    for (uint32_t l = 0; l < m.loop_count; l++) nsel += uvedit_loop_selected(&m, l);
    CHECK(np == 3 && nsel == 3 && uvedit_loop_selected(&m, la) && uvedit_loop_selected(&m, lb) && uvedit_loop_selected(&m, lc),
          "Selecionar fixados (Shift+P): os %u UVs com pino ficam selecionados", np);
    free(before);
    mesh_free(&m);
    // the keys of Blender's UV Editor (its default keymap, read from Blender 5.3) that the editor has
    static const struct { int action; const char* key; } keys[] = {
        { KM_UVE_SELECT_ALL, "A" }, { KM_UVE_DESELECT_ALL, "Alt+A" }, { KM_UVE_SELECT_INVERT, "Ctrl+I" }, { KM_UVE_SELECT_LINKED_PICK, "L" },
        { KM_UVE_DESELECT_LINKED_PICK, "Shift+L" }, { KM_UVE_SELECT_LINKED, "Ctrl+L" }, { KM_UVE_SELECT_PINNED, "Shift+P" },
        { KM_UVE_GRAB, "G" }, { KM_UVE_ROTATE, "R" }, { KM_UVE_SCALE, "S" }, { KM_UVE_PIN, "P" }, { KM_UVE_UNPIN, "Alt+P" },
        { KM_UVE_MARK_SEAM, "Ctrl+E" }, { KM_UVE_COPY, "Ctrl+C" }, { KM_UVE_PASTE, "Ctrl+V" }, { KM_UVE_UNWRAP_MENU, "U" },
        { KM_UVE_MODE_VERTEX, "1" }, { KM_UVE_MODE_EDGE, "2" }, { KM_UVE_MODE_FACE, "3" }, { KM_UVE_MODE_ISLAND, "4" },
        { KM_UVE_MERGE_MENU, "M" }, { KM_UVE_ALIGN_MENU, "Shift+W" }, { KM_UVE_MIRROR_MENU, "Ctrl+M" },
    };
    int wrong = 0;
    static Keymap defaults;
    keymap_default(&defaults);
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        char def[64] = "";
        keymap_format_chord(defaults.chord[keys[i].action][0], def, sizeof def);
        if (strcmp(def, keys[i].key) != 0) {
            wrong++;
            printf("    atalho de %s: \"%s\" (Blender: \"%s\")\n", keymap_action_id((KmAction)keys[i].action), def, keys[i].key);
        }
    }
    CHECK(wrong == 0, "os %d atalhos do editor UV que existem aqui são os do keymap padrão do Blender 5.3 (%d diferentes)",
          (int)(sizeof keys / sizeof keys[0]), wrong);
}

static void test_mode_ops_all(void) {
    test_mode_ops_weights();
    test_mode_ops_curves();
    test_live_unwrap();
}
