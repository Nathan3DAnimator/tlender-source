// Tests of onda RG 3's face and profiles in the Retarget window (retarget_face.c, retarget_profile.c): faces of every
// kind on synthetic characters (shape keys with names that are not ARKit's, Auto-Rig Pro's face controls, plain face
// bones), the map made by itself and by hand (from / to, the bone's own axes, the curve), the test of one expression,
// mirroring, the preview that gives the face back, the bake with and without the body, and the profiles: saved, read,
// recognized by the rig's names and applied on a second character with the same rig (and not on another rig).
// Included by test_am3.c after test_rg3_chars.c; tlender_tests rg-rosto runs it alone. The library is a folder in
// %TEMP% (nothing is written to the user's settings).
#include "mocap_face_capture.h"
#include "platform_files.h"
#include "retarget_face.h"
#include "retarget_profile.h"

// A character: a Mixamo body `height` tall at x, a mesh skinned to it with the shape keys `keys`, and bones under the
// head (name, head and tail as offsets from the head bone's head; parented to the head). Returns the armature object.
typedef struct RgfBone { const char* name; vec3 head, tail; } RgfBone;
static int rgf_character(Scene* s, const char* name, float x, const char* const* keys, int nkeys, const RgfBone* bones, int nbones, int* mesh_out) {
    int o = scene_add_armature(s, v3(x, 0, 0));
    Armature* a = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
    if (!a || !skellib_build(SKL_MIXAMO, a, 1.8f)) return -1;
    snprintf(s->objects[o].name, sizeof s->objects[o].name, "%s", name);
    int hb = armature_find_bone(a, "Head");
    vec3 h = hb >= 0 ? a->bones[hb].head : v3(0, 0, 1.6f);
    for (int i = 0; i < nbones; i++) {
        int b = armature_add_bone(a, bones[i].name, v3_add(h, bones[i].head), v3_add(h, bones[i].tail));
        a = object_armature(s, &s->objects[o]);
        if (b >= 0 && hb >= 0) armature_set_bone_parent(a, b, hb, false);
    }
    armature_update(a);
    int m = scene_add_primitive(s, PRIM_CUBE, v3(x, 0, 1.6f));
    if (m < 0) return -1;
    s->objects[m].deform_armature = o;
    s->objects[m].deform_modifier = true;
    char mn[64];
    snprintf(mn, sizeof mn, "%s_cabeca", name);
    snprintf(s->objects[m].name, sizeof s->objects[m].name, "%s", mn);
    Mesh* me = &s->meshes[s->objects[m].mesh];
    if (nkeys > 0) {
        shapekey_add(me, "Basis", false);
        for (int i = 0; i < nkeys; i++) shapekey_set_value(me, shapekey_add(me, keys[i], false), 0.0f); // at rest, as a sculptor leaves them
    }
    if (mesh_out) *mesh_out = m;
    rtjob_map_armature(s, o, NULL);
    return o;
}

static float rgf_key(Scene* s, int mesh, const char* key) {
    Mesh* m = &s->meshes[s->objects[mesh].mesh];
    int k = shapekey_find(m, key);
    return k > 0 ? m->sk->keys[k].value : -99.0f;
}

static vec3 rgf_bone_head(Scene* s, int arm, const char* bone) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int b = a ? armature_find_bone(a, bone) : -1;
    return b >= 0 ? bone_pose_head(&a->bones[b]) : v3(0, 0, 0);
}

// A face file in the RGB MoCap's .txt: `frames` rows, jawOpen going 0 -> 1, eyeBlinkLeft 1 on the middle row, the
// first row "reference" and one row "missing"
static bool rgf_face_txt(FaceAnim* fa, int frames) {
    size_t cap = 64 * 1024;
    char* t = malloc(cap);
    if (!t) return false;
    size_t n = (size_t)snprintf(t, cap, "# rgbmocap_face_v1\n# fps=30.000000000\nexport_frame\texport_seconds\tstate");
    for (int c = 0; c < FACE_ARKIT_COUNT; c++) n += (size_t)snprintf(t + n, cap - n, "\t%s", face_arkit_name(c));
    n += (size_t)snprintf(t + n, cap - n, "\n");
    int jaw = face_arkit_find("jawOpen"), blink = face_arkit_find("eyeBlinkLeft");
    for (int f = 0; f < frames; f++) {
        const char* st = f == 0 ? "reference" : f == 3 ? "missing" : "tracked";
        n += (size_t)snprintf(t + n, cap - n, "%d\t%.4f\t%s", f, f / 30.0, st);
        for (int c = 0; c < FACE_ARKIT_COUNT; c++) {
            float v = 0.0f;
            if (c == jaw) v = (float)f / (float)(frames - 1);
            if (c == blink && f == frames / 2) v = 1.0f;
            if (f == 3) n += (size_t)snprintf(t + n, cap - n, "\t");
            else n += (size_t)snprintf(t + n, cap - n, "\t%.4f", f == 0 ? 0.0 : v);
        }
        n += (size_t)snprintf(t + n, cap - n, "\n");
    }
    char err[256] = "";
    bool ok = faceanim_parse(t, n, fa, err, sizeof err);
    if (!ok) printf("  rosto: %s\n", err);
    free(t);
    return ok;
}

// --- Names, the map's lines ------------------------------------------------------------------------------------------------
static void test_rgf_names(void) {
    printf("Rosto no Retarget: nomes espelhados e linhas do mapa\n");
    static const char* const pairs[][2] = { { "c_eyelid_top.l", "c_eyelid_top.r" }, { "Eye_L", "Eye_R" },       { "eyeBlinkLeft", "eyeBlinkRight" },
                                            { "LeftEye", "RightEye" },             { "Sorriso_E", "Sorriso_D" }, { "lid.L.001", "lid.R.001" },
                                            { "DEF-lid.T.L", "DEF-lid.T.R" },       { "brow_left_in", "brow_right_in" } };
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        char out[64] = "";
        bool ok = rtface_mirror_name(pairs[i][0], out, sizeof out) && strcmp(out, pairs[i][1]) == 0;
        if (!ok) printf("  %s -> %s (esperado %s)\n", pairs[i][0], out, pairs[i][1]);
        CHECK(ok, "nome espelhado");
    }
    char out[64];
    CHECK(!rtface_mirror_name("jaw", out, sizeof out) && !rtface_mirror_name("c_jawbone.x", out, sizeof out), "nome do centro sem lado");
    CHECK(rtface_mirror_expr(face_arkit_find("mouthSmileLeft")) == face_arkit_find("mouthSmileRight") && rtface_mirror_expr(face_arkit_find("jawOpen")) < 0,
          "expressão espelhada (e a do centro não tem)");
    CHECK(rtface_expr_group(face_arkit_find("eyeWideRight")) == RTF_G_EYES && rtface_expr_group(face_arkit_find("browInnerUp")) == RTF_G_BROWS &&
              rtface_expr_group(face_arkit_find("jawLeft")) == RTF_G_JAW && rtface_expr_group(face_arkit_find("mouthClose")) == RTF_G_MOUTH &&
              rtface_expr_group(face_arkit_find("cheekPuff")) == RTF_G_CHEEKS && rtface_expr_group(face_arkit_find("noseSneerLeft")) == RTF_G_NOSE &&
              rtface_expr_group(face_arkit_find("tongueOut")) == RTF_G_TONGUE,
          "grupos das expressões");
    int count[RTF_G_COUNT] = { 0 };
    for (int e = 0; e < FACE_ARKIT_COUNT; e++) count[rtface_expr_group(e)]++;
    CHECK(count[RTF_G_EYES] == 14 && count[RTF_G_BROWS] == 5 && count[RTF_G_JAW] == 4 && count[RTF_G_CHEEKS] == 3 && count[RTF_G_NOSE] == 2 &&
              count[RTF_G_TONGUE] == 1 && count[RTF_G_MOUTH] == 23,
          "as 52 nos grupos (14 olhos, 5 sobrancelhas, 23 boca, 4 mandíbula, 3 bochechas, 2 nariz, 1 língua)");
    // a map line with the window's fields, and an older one (10 fields: what it had was the user's)
    MrtMapEntry e, back;
    memset(&e, 0, sizeof e);
    e.src = face_arkit_find("browInnerUp"), e.kind = MRT_FT_BONE_LOC, e.axis = 2, e.amount = 0.012f, e.from = -0.002f, e.local = true, e.on = true;
    mrt_curve_identity(e.curve);
    e.curve[2] = 0.3f;
    snprintf(e.target, sizeof e.target, "%s", "brow ctrl.L"); // a space in the name
    char path[1100];
    snprintf(path, sizeof path, "%s/tlender_rgf_line.txt", getenv("TEMP") ? getenv("TEMP") : ".");
    FILE* f = tl_fopen(path, "wb");
    if (f) mrt_map_write_line(f, &e), fclose(f);
    char line[512] = "";
    f = tl_fopen(path, "rb");
    if (f) {
        if (!fgets(line, sizeof line, f)) line[0] = 0;
        fclose(f);
    }
    tl_remove_file(path);
    CHECK(mrt_map_parse_line(line, &back) && back.src == e.src && back.kind == e.kind && back.axis == 2 && fabsf(back.amount - 0.012f) < 1e-6f &&
              fabsf(back.from + 0.002f) < 1e-6f && back.local && !back.sure && back.on && fabsf(back.curve[2] - 0.3f) < 1e-6f &&
              strcmp(back.target, "brow ctrl.L") == 0,
          "linha do mapa de volta igual (de, eixo do osso, sugerida, curva, nome com espaço)");
    CHECK(mrt_map_parse_line("map jawOpen 0 0 1 0 0.25 0.5 0.75 1 1\tBocaAberta", &back) && back.sure && back.from == 0.0f && !back.local &&
              strcmp(back.target, "BocaAberta") == 0,
          "linha antiga (10 campos) vira ligação confirmada");
    CHECK(!mrt_map_parse_line("map semNome 0 0 1 0 0.25 0.5 0.75 1 1\tX", &back), "expressão que não é ARKit recusada");
    MrtMapEntry k;
    memset(&k, 0, sizeof k);
    mrt_curve_identity(k.curve);
    k.from = 0.2f, k.amount = 0.8f;
    CHECK(fabsf(mrt_entry_eval(&k, 0.0f) - 0.2f) < 1e-6f && fabsf(mrt_entry_eval(&k, 0.5f) - 0.5f) < 1e-6f && fabsf(mrt_entry_eval(&k, 1.0f) - 0.8f) < 1e-6f,
          "de / até: 0 > 0,2, 0,5 > 0,5, 1 > 0,8");
}

// --- A face of shape keys with other names ------------------------------------------------------------------------------
static void test_rgf_keys(void) {
    printf("Rosto no Retarget: shape keys com nomes que não são ARKit\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 40;
    static const char* const keys[] = { "BocaAberta", "Sorriso_E", "Sorriso_D", "blink_L", "blink_R", "Bravo" };
    int mesh = -1;
    int arm = rgf_character(&s, "Rosto", 0.0f, keys, 6, NULL, 0, &mesh);
    CHECK(arm >= 0 && mesh >= 0, "personagem com malha de shape keys");
    if (arm < 0 || mesh < 0) return;
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    CHECK(rtface_set_target(f, &s, arm, false), "rosto achado no destino");
    int jaw = face_arkit_find("jawOpen"), bl = face_arkit_find("eyeBlinkLeft"), br = face_arkit_find("eyeBlinkRight");
    int sl = face_arkit_find("mouthSmileLeft"), sr = face_arkit_find("mouthSmileRight"), bd = face_arkit_find("browDownLeft");
    // "blink_L" is VRM's alias: suggested; "BocaAberta" and "Sorriso_E" read in Portuguese (the modular face): suggested
    CHECK(rtface_expr_state(f, &s, bl) == RTF_EXPR_SUGGESTED && rtface_expr_state(f, &s, br) == RTF_EXPR_SUGGESTED, "piscar pelo apelido: sugerido");
    CHECK(rtface_expr_state(f, &s, jaw) == RTF_EXPR_SUGGESTED && rtface_expr_state(f, &s, sl) == RTF_EXPR_SUGGESTED, "nomes em português: sugeridos até confirmar");
    int counts[RTF_EXPR_STATE_COUNT];
    rtface_counts(f, &s, counts);
    CHECK(counts[RTF_EXPR_OK] + counts[RTF_EXPR_SUGGESTED] + counts[RTF_EXPR_NONE] == 52, "contagem das 52");
    const char* names[16];
    CHECK(rtface_target_keys(f, &s, names, 16) == 6, "lista das shape keys do destino");
    // the user links them, one at a time
    int ej = rtface_add_key(f, &s, jaw, "BocaAberta");
    CHECK(ej >= 0 && rtface_expr_state(f, &s, jaw) == RTF_EXPR_OK, "abrir a boca ligada (verde)");
    CHECK(rtface_add_key(f, &s, jaw, "NaoExiste") < 0, "shape key que o personagem não tem recusada");
    CHECK(rtface_add_key(f, &s, jaw, "BocaAberta") == ej, "a mesma ligação duas vezes é uma só");
    f->prof->map[ej].from = 0.1f, f->prof->map[ej].amount = 0.8f; // from / to
    CHECK(rtface_add_key(f, &s, sl, "Sorriso_E") >= 0, "sorriso E ligado");
    CHECK(rtface_mirror(f, &s, sl) == 1 && rtface_expr_state(f, &s, sr) == RTF_EXPR_OK, "espelhar o sorriso E > D");
    int e2[4];
    CHECK(rtface_entries(f, sr, e2, 4) == 1 && strcmp(f->prof->map[e2[0]].target, "Sorriso_D") == 0, "o espelho achou Sorriso_D");
    CHECK(rtface_add_key(f, &s, bd, "Bravo") >= 0, "outra expressão numa shape key própria");
    rtface_confirm_expr(f, bl);
    CHECK(rtface_expr_state(f, &s, bl) == RTF_EXPR_OK, "confirmar a sugestão");
    // the test: one expression alone
    float before = rgf_key(&s, mesh, "Bravo");
    CHECK(rtface_test(f, &s, jaw, 1.0f), "testar abrir a boca");
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta") - 0.8f) < 1e-4f && fabsf(rgf_key(&s, mesh, "Bravo") - 0.0f) < 1e-4f && fabsf(rgf_key(&s, mesh, "Sorriso_E")) < 1e-4f,
          "o teste mexe só aquela expressão (até 0,8)");
    rtface_test(f, &s, jaw, 0.5f);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta") - 0.45f) < 1e-4f, "teste em 0,5: 0,1 + 0,5 x 0,7 = 0,45");
    rtface_restore(f, &s);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta")) < 1e-6f && rgf_key(&s, mesh, "Bravo") == before, "parar o teste devolve as shape keys");
    // the source: the RGB MoCap's .txt
    FaceAnim fa;
    CHECK(rgf_face_txt(&fa, 21), "arquivo de rosto lido");
    CHECK(rtface_set_source_anim(f, &fa, 30.0f, RTF_SRC_FILE, "teste_face.txt"), "origem do rosto: o arquivo");
    f->on = true;
    float v[FACEANIM_CHANNELS];
    int a = 0, b = 0;
    CHECK(rtface_source_range(f, &s, &a, &b) && a == 1 && b == 21, "quadros 1 a 21 (o do arquivo + 1)");
    CHECK(!rtface_sample(f, &s, 0, v), "antes do primeiro quadro não há rosto");
    CHECK(rtface_sample(f, &s, 1, v) && v[jaw] == 0.0f, "quadro de referência: repouso");
    CHECK(rtface_sample(f, &s, 4, v) && fabsf(v[jaw] - 0.1f) < 1e-3f, "quadro sem rosto mantém o anterior");
    CHECK(rtface_sample(f, &s, 11, v) && fabsf(v[jaw] - 0.5f) < 1e-3f && v[bl] == 1.0f, "quadro do meio: boca 0,5 e piscar");
    CHECK(rtface_sample(f, &s, 60, v) && fabsf(v[jaw] - 1.0f) < 1e-3f, "depois do fim mantém o último");
    CHECK(rtface_ready(f, &s), "rosto pronto (origem e destino)");
    // the preview's face and back
    CHECK(rtface_pose_frame(f, &s, 11), "prévia no quadro 11");
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta") - 0.45f) < 1e-4f && fabsf(rgf_key(&s, mesh, "blink_L") - 1.0f) < 1e-4f, "prévia: boca 0,45, piscar 1");
    rtface_restore(f, &s);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta")) < 1e-6f && fabsf(rgf_key(&s, mesh, "blink_L")) < 1e-6f, "desligar a prévia devolve o rosto");
    // the bake of a face alone: a new action on the mesh
    RetargetJob j;
    rtjob_init(&j);
    j.frame_start = 1, j.frame_end = 21;
    j.face = f;
    int acts = 0;
    for (int i = 0; i < s.action_cap; i++) acts += s.actions[i].used;
    int frames = rtjob_bake(&j, &s, NULL, 0, 0, NULL, NULL, NULL);
    const RtfBakeReport* fr = rtjob_last_face_bake();
    CHECK(frames == 21 && fr->frames == 21 && fr->keys > 0 && fr->meshes == 1 && s.objects[mesh].layer_action[0] >= 0 && acts >= 0, "assar só o rosto: 21 quadros numa ação nova da malha");
    anim_evaluate_scene(&s, 11.0f);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta") - 0.45f) < 1e-3f, "a key do quadro 11 tem a boca 0,45");
    anim_evaluate_scene(&s, 21.0f);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAberta") - 0.8f) < 1e-3f && fabsf(rgf_key(&s, mesh, "blink_L")) < 1e-3f, "quadro 21: boca 0,8, olho aberto");
    // on a new layer
    j.bake_to = RTJ_BAKE_NEW_LAYER;
    int layers = s.layer_count;
    frames = rtjob_bake(&j, &s, NULL, 0, 0, NULL, NULL, NULL);
    CHECK(frames == 21 && s.layer_count == layers + 1 && s.objects[mesh].layer_action[layers] >= 0, "assar só o rosto numa camada nova");
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- Auto-Rig Pro's face controls and plain face bones --------------------------------------------------------------------
static const RgfBone k_arp_bones[] = {
    { "c_jawbone.x", { 0, -0.02f, -0.05f }, { 0, -0.08f, -0.06f } },     { "c_eyelid_top.l", { 0.03f, -0.09f, 0.07f }, { 0.03f, -0.10f, 0.07f } },
    { "c_eyelid_top.r", { -0.03f, -0.09f, 0.07f }, { -0.03f, -0.10f, 0.07f } }, { "c_eyelid_bot.l", { 0.03f, -0.09f, 0.05f }, { 0.03f, -0.10f, 0.05f } },
    { "c_eyelid_bot.r", { -0.03f, -0.09f, 0.05f }, { -0.03f, -0.10f, 0.05f } }, { "c_lips_smile.l", { 0.025f, -0.1f, -0.02f }, { 0.025f, -0.11f, -0.02f } },
    { "c_lips_smile.r", { -0.025f, -0.1f, -0.02f }, { -0.025f, -0.11f, -0.02f } }, { "c_lips_top.x", { 0, -0.11f, -0.01f }, { 0, -0.12f, -0.01f } },
    { "c_lips_bot.x", { 0, -0.11f, -0.03f }, { 0, -0.12f, -0.03f } },        { "c_eye.l", { 0.03f, -0.08f, 0.06f }, { 0.03f, -0.10f, 0.06f } },
    { "c_eye.r", { -0.03f, -0.08f, 0.06f }, { -0.03f, -0.10f, 0.06f } },       { "c_eyebrow_full.l", { 0.03f, -0.1f, 0.09f }, { 0.03f, -0.11f, 0.09f } },
    { "c_eyebrow_full.r", { -0.03f, -0.1f, 0.09f }, { -0.03f, -0.11f, 0.09f } },
};

static void test_rgf_arp(void) {
    printf("Rosto no Retarget: controles do Auto-Rig Pro\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int arm = rgf_character(&s, "ARP", 0.0f, NULL, 0, k_arp_bones, (int)(sizeof k_arp_bones / sizeof k_arp_bones[0]), NULL);
    CHECK(arm >= 0, "personagem com o rosto do Auto-Rig Pro");
    if (arm < 0) return;
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, arm, false);
    CHECK(f->fi.arp, "rosto do Auto-Rig Pro reconhecido");
    int jaw = face_arkit_find("jawOpen"), bl = face_arkit_find("eyeBlinkLeft"), br = face_arkit_find("eyeBlinkRight");
    int idx[16];
    int n = rtface_entries(f, jaw, idx, 16);
    bool on_jaw = n > 0 && strcmp(f->prof->map[idx[0]].target, "c_jawbone.x") == 0 && f->prof->map[idx[0]].kind == MRT_FT_BONE_LOC;
    CHECK(on_jaw && rtface_expr_state(f, &s, jaw) == RTF_EXPR_SUGGESTED, "abrir a boca no controle c_jawbone.x (sugerido)");
    CHECK(rtface_expr_state(f, &s, bl) != RTF_EXPR_NONE && rtface_expr_state(f, &s, br) != RTF_EXPR_NONE, "piscar nos controles das pálpebras");
    vec3 j0 = rgf_bone_head(&s, arm, "c_jawbone.x");
    float v[FACEANIM_CHANNELS] = { 0 };
    v[jaw] = 1.0f;
    CHECK(rtface_apply(f, &s, v), "rosto aplicado");
    vec3 j1 = rgf_bone_head(&s, arm, "c_jawbone.x");
    float want = -0.028f * (f->fi.head_len / 0.1985f);
    printf("  maxila desceu %.4f m (esperado %.4f)\n", (double)(j1.z - j0.z), (double)want);
    CHECK(fabsf((j1.z - j0.z) - want) < 1e-3f && fabsf(j1.x - j0.x) < 1e-4f, "o controle da maxila desce pelo mapa do ARP");
    rtface_restore(f, &s);
    vec3 j2 = rgf_bone_head(&s, arm, "c_jawbone.x");
    CHECK(v3_len(v3_sub(j2, j0)) < 1e-5f, "parar devolve o controle ao lugar");
    // the user moves the left lid's link onto the other side by mirroring, after clearing the right one
    rtface_clear_expr(f, br);
    CHECK(rtface_expr_state(f, &s, br) == RTF_EXPR_NONE, "piscar D limpo");
    CHECK(rtface_mirror_side(f, &s, 1) > 0, "espelhar E > D");
    n = rtface_entries(f, br, idx, 16);
    bool right = n > 0;
    for (int i = 0; i < n; i++) right &= strstr(f->prof->map[idx[i]].target, ".r") != NULL;
    CHECK(right, "piscar D volta com os controles .r");
    // a mouth smile's move along X flips its sign on the mirror
    int sl = face_arkit_find("mouthSmileLeft"), sr = face_arkit_find("mouthSmileRight");
    float xl = 0.0f, xr = 0.0f;
    n = rtface_entries(f, sl, idx, 16);
    for (int i = 0; i < n; i++)
        if (f->prof->map[idx[i]].axis == 0) xl = f->prof->map[idx[i]].amount;
    n = rtface_entries(f, sr, idx, 16);
    for (int i = 0; i < n; i++)
        if (f->prof->map[idx[i]].axis == 0) xr = f->prof->map[idx[i]].amount;
    CHECK(xl != 0.0f && fabsf(xl + xr) < 1e-6f, "o sorriso para fora em X: sinal trocado no lado D");
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

static const RgfBone k_plain_bones[] = {
    { "jaw", { 0, -0.02f, -0.04f }, { 0, -0.09f, -0.07f } },     { "eye.L", { 0.03f, -0.08f, 0.06f }, { 0.03f, -0.10f, 0.06f } },
    { "eye.R", { -0.03f, -0.08f, 0.06f }, { -0.03f, -0.10f, 0.06f } }, { "brow.L", { 0.03f, -0.1f, 0.09f }, { 0.05f, -0.1f, 0.09f } },
    { "brow.R", { -0.03f, -0.1f, 0.09f }, { -0.05f, -0.1f, 0.09f } },
};

// The source walking (SOMA30) and a character with a body and face bones: the body and the face baked together
static void test_rgf_bones(void) {
    printf("Rosto no Retarget: ossos do rosto, com o corpo\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int arm = rgf_character(&s, "Ossos", 0.0f, NULL, 0, k_plain_bones, (int)(sizeof k_plain_bones / sizeof k_plain_bones[0]), NULL);
    int src = rgw_skeleton(&s, SKL_SOMA30, 1.6f, 2.0f);
    CHECK(arm >= 0 && src >= 0, "personagem com ossos do rosto e a origem");
    if (arm < 0 || src < 0) return;
    rgw_key_walk(&s, src, SKL_SOMA30, 21, 0.0f);
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, arm, false);
    int jaw = face_arkit_find("jawOpen"), bi = face_arkit_find("browInnerUp");
    CHECK(rtface_expr_state(f, &s, jaw) == RTF_EXPR_SUGGESTED, "mandíbula pelo osso jaw (sugerida)");
    // the brows: a move up along the bone's own Z (its local axes), by hand
    int eb = rtface_add_bone(f, &s, bi, "brow.L", MRT_FT_BONE_LOC, 2, 0.01f);
    CHECK(eb >= 0 && rtface_add_bone(f, &s, bi, "brow.R", MRT_FT_BONE_LOC, 2, 0.01f) >= 0, "sobrancelhas ligadas aos ossos");
    CHECK(rtface_add_bone(f, &s, bi, "naoExiste", MRT_FT_BONE_LOC, 2, 0.01f) < 0, "osso que não existe recusado");
    f->prof->map[eb].local = true;
    vec3 b0 = rgf_bone_head(&s, arm, "brow.L");
    float v[FACEANIM_CHANNELS] = { 0 };
    v[bi] = 1.0f;
    rtface_apply(f, &s, v);
    vec3 b1 = rgf_bone_head(&s, arm, "brow.L");
    Armature* a = object_armature(&s, &s.objects[arm]);
    int bb = armature_find_bone(a, "brow.L");
    mat4 R = bone_rest_matrix(a->bones[bb].head, a->bones[bb].tail, a->bones[bb].roll);
    vec3 want = mat4_mul_dir(R, v3(0, 0, 0.01f));
    printf("  sobrancelha andou (%.4f %.4f %.4f), esperado (%.4f %.4f %.4f)\n", (double)(b1.x - b0.x), (double)(b1.y - b0.y), (double)(b1.z - b0.z), (double)want.x,
           (double)want.y, (double)want.z);
    CHECK(v3_len(v3_sub(v3_sub(b1, b0), want)) < 1e-4f, "eixo do próprio osso: 1 cm no Z dele");
    // the jaw's turn about X opens the chin down
    vec3 t0 = bone_pose_tail(&a->bones[armature_find_bone(a, "jaw")]);
    v[bi] = 0.0f, v[jaw] = 1.0f;
    rtface_apply(f, &s, v);
    vec3 t1 = bone_pose_tail(&a->bones[armature_find_bone(a, "jaw")]);
    CHECK(v3_len(v3_sub(t1, t0)) > 0.01f, "a mandíbula gira com abrir a boca");
    rtface_restore(f, &s);
    // the source of the face: a mesh with ARKit keys, animated (the Mocap tab's way)
    static const char* const ak[] = { "jawOpen", "browInnerUp" };
    int sm = scene_add_primitive(&s, PRIM_CUBE, v3(4, 0, 0));
    Mesh* me = &s.meshes[s.objects[sm].mesh];
    shapekey_add(me, "Basis", false);
    for (int i = 0; i < 2; i++) shapekey_add(me, ak[i], false);
    for (int fr = 1; fr <= 21; fr++) {
        char path[TL_CURVE_PROP_LEN];
        shapekey_value_path("jawOpen", path, sizeof path);
        anim_key_prop(&s, sm, "", path, (float)(fr - 1) / 20.0f, (float)fr, 0);
    }
    CHECK(rtface_mesh_arkit_keys(&s, sm) == 2 && rtface_set_source_mesh(f, &s, sm), "origem: malha com shape keys ARKit animadas");
    f->on = true;
    int lo = 0, hi = 0;
    CHECK(rtface_source_range(f, &s, &lo, &hi) && lo == 1 && hi == 21, "quadros da malha de origem");
    // body and face baked together into a new action of the target
    RetargetJob j;
    rtjob_init(&j);
    CHECK(rtjob_set_source(&j, &s, src) && rtjob_set_target(&j, &s, arm), "origem e destino do corpo");
    j.frame_start = 1, j.frame_end = 21;
    j.face = f;
    RetargetReport rep;
    int action = -1;
    int frames = rtjob_bake(&j, &s, NULL, 0, 0, &rep, NULL, &action);
    const RtfBakeReport* fr = rtjob_last_face_bake();
    CHECK(frames == 21 && fr->frames == 21 && fr->keys > 0 && fr->meshes == 0, "corpo e rosto assados (rosto em 21 quadros)");
    const Action* act = action >= 0 ? &s.actions[action] : NULL;
    bool jaw_curve = false, hips_curve = false;
    for (int c = 0; act && c < act->curve_count; c++) {
        jaw_curve |= strcmp(act->curves[c].bone, "jaw") == 0;
        hips_curve |= strcmp(act->curves[c].bone, "Hips") == 0;
    }
    CHECK(jaw_curve && hips_curve, "a ação nova tem o quadril e a mandíbula");
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    vec3 c1 = bone_pose_tail(&a->bones[armature_find_bone(a, "jaw")]);
    anim_evaluate_scene(&s, 21.0f);
    scene_update_world(&s);
    vec3 c21 = bone_pose_tail(&a->bones[armature_find_bone(a, "jaw")]);
    // the chin, against the head: open at 21, closed at 1
    float q1[4], q21[4];
    anim_evaluate_scene(&s, 1.0f);
    memcpy(q1, a->bones[armature_find_bone(a, "jaw")].quat, sizeof q1);
    anim_evaluate_scene(&s, 21.0f);
    memcpy(q21, a->bones[armature_find_bone(a, "jaw")].quat, sizeof q21);
    float ang = rgw_quat_angle(q1, q21);
    printf("  mandíbula entre os quadros 1 e 21: %.1f° (esperado 25°)\n", (double)ang);
    CHECK(fabsf(ang - 25.0f) < 0.5f, "a mandíbula abre 25° ao longo do clipe");
    (void)c1;
    (void)c21;
    // the batch leaves the face out (one take for every clip)
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- Profiles -------------------------------------------------------------------------------------------------------------
static void test_rgf_profiles(void) {
    printf("Perfis de retarget: salvar, ler, reconhecer pelo rig e aplicar em outro personagem\n");
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/tlender_rg_perfis", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_make_dirs(dir);
    // the folder emptied of an earlier run
    RtProfInfo old[64];
    int nold = rtprof_list(dir, NULL, -1, old, 64);
    for (int i = 0; i < nold; i++) rtprof_delete(old[i].path);
    CHECK(rtprof_list(dir, NULL, -1, old, 64) == 0, "biblioteca de teste vazia");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    static const char* const keys[] = { "BocaAberta", "Sorriso_E", "Sorriso_D" };
    int ma = -1, mb = -1, mc = -1;
    int A = rgf_character(&s, "Meu Rig", 0.0f, keys, 3, k_plain_bones, 5, &ma);
    int B = rgf_character(&s, "Outro personagem", 3.0f, keys, 3, k_plain_bones, 5, &mb);
    int C = rgw_skeleton(&s, SKL_CMU, 1.7f, -3.0f); // another rig
    int src = rgw_skeleton(&s, SKL_SOMA30, 1.6f, 6.0f);
    CHECK(A >= 0 && B >= 0 && C >= 0 && src >= 0, "dois personagens no mesmo rig, outro rig e a origem");
    if (A < 0 || B < 0 || C < 0 || src < 0) return;
    rtjob_map_armature(&s, C, NULL);
    rgw_key_walk(&s, src, SKL_SOMA30, 11, 0.0f);
    // the user ties the mocap to A: an arm moved by hand in the map, options, an adjustment, the face
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, &s, src);
    rtjob_set_target(&j, &s, A);
    Armature* aa = object_armature(&s, &s.objects[A]);
    int spine1 = armature_find_bone(aa, "Spine1");
    CHECK(spine1 >= 0 && charmap_assign(aa->charmap, aa, CR_CHEST, spine1), "peito trocado à mão para Spine1");
    j.params.in_place = true, j.params.hands = RTH_REACH, j.params.fingers = false, j.params.scale = 1.25f;
    rtjob_set_offset(&j, CR_UPPER_ARM_L, 0, 0, 12.0f);
    j.rig_to_fk = true, j.bake_to = RTJ_BAKE_NEW_LAYER;
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, A, false);
    int jaw = face_arkit_find("jawOpen"), sl = face_arkit_find("mouthSmileLeft"), bi = face_arkit_find("browInnerUp");
    rtface_add_key(f, &s, jaw, "BocaAberta");
    rtface_add_key(f, &s, sl, "Sorriso_E");
    rtface_mirror(f, &s, sl);
    int eb = rtface_add_bone(f, &s, bi, "brow.L", MRT_FT_BONE_LOC, 2, 0.01f);
    if (eb >= 0) f->prof->map[eb].local = true, f->prof->map[eb].from = 0.001f;
    f->prof->face_gain = 1.2f;
    f->on = true;
    int face_n = f->prof->map_count;
    RtProfile p;
    rtprof_init(&p);
    CHECK(rtprof_capture(&p, "Meu Rig", &s, &j, f), "perfil capturado");
    char path[1200], err[256] = "";
    rtprof_path(dir, p.name, path, sizeof path);
    CHECK(rtprof_save(&p, path, err, sizeof err), "perfil gravado na biblioteca");
    RtProfile q;
    rtprof_init(&q);
    CHECK(rtprof_load(&q, path, err, sizeof err), "perfil lido de volta");
    CHECK(strcmp(q.name, "Meu Rig") == 0 && q.bone_count == p.bone_count && q.key_count == 3 && q.map && q.has_face && q.face_count == face_n,
          "nome, assinatura (ossos e shape keys), mapa e rosto");
    CHECK(q.params.in_place && q.params.hands == RTH_REACH && !q.params.fingers && fabsf(q.params.scale - 1.25f) < 1e-6f && q.rig_to_fk &&
              q.bake_to == RTJ_BAKE_NEW_LAYER && fabsf(q.params.role_offset[CR_UPPER_ARM_L][2] - 12.0f) < 1e-5f,
          "opções e ajuste por osso de volta");
    CHECK(q.map && strcmp(q.map->roles[CR_CHEST].bone, "Spine1") == 0, "o papel mudado à mão de volta");
    bool face_same = q.face_count == f->prof->map_count && fabsf(q.face_gain - 1.2f) < 1e-6f && q.face_on;
    for (int i = 0; face_same && i < q.face_count; i++)
        face_same = q.face_map[i].src == f->prof->map[i].src && q.face_map[i].kind == f->prof->map[i].kind && strcmp(q.face_map[i].target, f->prof->map[i].target) == 0 &&
                    q.face_map[i].local == f->prof->map[i].local && fabsf(q.face_map[i].from - f->prof->map[i].from) < 1e-6f;
    CHECK(face_same, "mapa do rosto de volta igual");
    // recognized by the rig's names: B (the same rig, another name and place) yes, C (CMU) no
    float sa = rtprof_match(&q, &s, A), sb = rtprof_match(&q, &s, B), sc = rtprof_match(&q, &s, C), sm = rtprof_match(&q, &s, mb);
    printf("  serve: A %.2f, B %.2f, malha de B %.2f, outro rig %.2f\n", (double)sa, (double)sb, (double)sm, (double)sc);
    CHECK(sa >= RTPROF_MATCH && sb >= RTPROF_MATCH && sm >= RTPROF_MATCH && sc < RTPROF_MATCH, "reconhecido pelo rig (B sim, outro rig não)");
    RtProfInfo found;
    CHECK(rtprof_find(dir, &s, B, &found) && strcmp(found.name, "Meu Rig") == 0, "a biblioteca acha o perfil para B");
    CHECK(!rtprof_find(dir, &s, C, &found), "e nenhum para o outro rig");
    // applied onto B: the map (with the role moved by hand), the options, the face
    RetargetJob jb;
    rtjob_init(&jb);
    rtjob_set_source(&jb, &s, src);
    rtjob_set_target(&jb, &s, B);
    jb.params.source_rest_neutral = true; // the source's, kept
    RtFace* fb = calloc(1, sizeof *fb);
    rtface_init(fb);
    rtface_set_target(fb, &s, B, false);
    int roles = rtprof_apply(&q, &s, B, &jb, fb);
    Armature* ab = object_armature(&s, &s.objects[B]);
    CHECK(roles > 10 && ab->charmap && strcmp(ab->charmap->roles[CR_CHEST].bone, "Spine1") == 0, "mapa do corpo aplicado em B");
    CHECK(jb.params.in_place && jb.params.hands == RTH_REACH && jb.params.source_rest_neutral && jb.bake_to == RTJ_BAKE_NEW_LAYER &&
              fabsf(jb.params.role_offset[CR_UPPER_ARM_L][2] - 12.0f) < 1e-5f,
          "opções aplicadas (o repouso da origem fica o da origem)");
    CHECK(fb->prof->map_count == face_n && fb->on && rtface_expr_state(fb, &s, jaw) == RTF_EXPR_OK && rtface_expr_state(fb, &s, face_arkit_find("mouthSmileRight")) == RTF_EXPR_OK,
          "mapa do rosto aplicado em B");
    float v[FACEANIM_CHANNELS] = { 0 };
    v[jaw] = 1.0f;
    rtface_apply(fb, &s, v);
    CHECK(fabsf(rgf_key(&s, mb, "BocaAberta") - 1.0f) < 1e-4f && fabsf(rgf_key(&s, ma, "BocaAberta")) < 1e-6f, "o rosto de B mexe (o de A não)");
    rtface_restore(fb, &s);
    // the bake with the profile's options works on B
    rtjob_set_source(&jb, &s, src);
    jb.frame_start = 1, jb.frame_end = 11;
    RetargetReport rep;
    int layer = -1;
    CHECK(rtjob_bake(&jb, &s, NULL, 0, 0, &rep, &layer, NULL) == 11 && layer >= 0, "assar B com o perfil (camada nova, do perfil)");
    // export / import: another file, read back the same
    char exp[1200];
    snprintf(exp, sizeof exp, "%s/exportado.%s", getenv("TEMP") ? getenv("TEMP") : ".", RTPROF_EXT);
    RtProfile r;
    rtprof_init(&r);
    CHECK(rtprof_save(&q, exp, err, sizeof err) && rtprof_load(&r, exp, err, sizeof err) && r.face_count == q.face_count && r.bone_count == q.bone_count &&
              rtprof_match(&r, &s, B) >= RTPROF_MATCH,
          "exportar e importar o perfil");
    tl_remove_file(exp);
    CHECK(!rtprof_load(&r, exp, err, sizeof err), "arquivo que não existe recusado");
    // a face alone (a mesh without an armature): its keys are the signature
    int lone = scene_add_primitive(&s, PRIM_CUBE, v3(9, 0, 0));
    Mesh* lm = &s.meshes[s.objects[lone].mesh];
    shapekey_add(lm, "Basis", false);
    for (int i = 0; i < 3; i++) shapekey_add(lm, keys[i], false);
    RtFace* fl = calloc(1, sizeof *fl);
    rtface_init(fl);
    rtface_set_target(fl, &s, lone, false);
    rtface_add_key(fl, &s, jaw, "BocaAberta");
    RtProfile pl;
    rtprof_init(&pl);
    CHECK(rtprof_capture(&pl, "So rosto", &s, NULL, fl) && pl.bone_count == 0 && pl.key_count == 3 && !pl.map, "perfil de um rosto sem armature");
    CHECK(rtprof_match(&pl, &s, lone) >= RTPROF_MATCH && rtprof_match(&pl, &s, A) < RTPROF_MATCH, "reconhecido pelas shape keys");
    rtprof_free(&pl);
    rtface_free(fl);
    free(fl);
    rtprof_free(&p);
    rtprof_free(&q);
    rtprof_free(&r);
    rtface_free(f);
    rtface_free(fb);
    free(f);
    free(fb);
    nold = rtprof_list(dir, NULL, -1, old, 64);
    for (int i = 0; i < nold; i++) rtprof_delete(old[i].path);
    tl_remove_empty_dir(dir);
    scene_clear(&s);
}

// Eyes aimed by a constraint at one look-at control (Auto-Rig Pro's c_eye_target, a game rig's): turning them does
// nothing, so the looks move the control (half each: both eyes share it)
static void test_rgf_eye_target(void) {
    printf("Rosto no Retarget: olhos que seguem um alvo\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    static const RgfBone bones[] = { { "eye.L", { 0.03f, -0.08f, 0.06f }, { 0.03f, -0.10f, 0.06f } },
                                     { "eye.R", { -0.03f, -0.08f, 0.06f }, { -0.03f, -0.10f, 0.06f } },
                                     { "olhar_alvo", { 0, -0.48f, 0.06f }, { 0, -0.50f, 0.06f } } };
    int arm = rgf_character(&s, "Olhar", 0.0f, NULL, 0, bones, 3, NULL);
    Armature* a = arm >= 0 ? object_armature(&s, &s.objects[arm]) : NULL;
    CHECK(a != NULL, "personagem com olhos e alvo");
    if (!a) return;
    for (int e = 0; e < 2; e++) {
        Bone* b = &a->bones[armature_find_bone(a, e ? "eye.R" : "eye.L")];
        memset(&b->cons[0], 0, sizeof b->cons[0]);
        b->cons[0].type = CON_DAMPED_TRACK, b->cons[0].enabled = true, b->cons[0].influence = 1.0f, b->cons[0].track = 1;
        snprintf(b->cons[0].target, sizeof b->cons[0].target, "%s", "olhar_alvo");
        b->con_count = 1;
    }
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, arm, false);
    int out_l = face_arkit_find("eyeLookOutLeft"), up_r = face_arkit_find("eyeLookUpRight");
    int idx[8];
    int n = rtface_entries(f, out_l, idx, 8);
    const MrtMapEntry* e = n > 0 ? &f->prof->map[idx[0]] : NULL;
    float d = v3_len(v3_sub(a->bones[armature_find_bone(a, "olhar_alvo")].head, a->bones[armature_find_bone(a, "eye.L")].head));
    float want = 0.5f * d * tanf(TL_DEG2RAD(30.0f));
    if (e) printf("  olhar para fora E: %s %s %c %.4f m (esperado %.4f)\n", e->target, e->kind == MRT_FT_BONE_LOC ? "pos." : "rot.", "XYZ"[e->axis], (double)e->amount, (double)want);
    CHECK(e && strcmp(e->target, "olhar_alvo") == 0 && e->kind == MRT_FT_BONE_LOC && e->axis == 0 && fabsf(e->amount - want) < 1e-4f,
          "olhar para fora move o alvo em X (metade para cada olho)");
    n = rtface_entries(f, up_r, idx, 8);
    e = n > 0 ? &f->prof->map[idx[0]] : NULL;
    CHECK(e && strcmp(e->target, "olhar_alvo") == 0 && e->axis == 2 && e->amount > 0.0f, "olhar para cima sobe o alvo");
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- A real character (tlender_tests rg-rosto-arquivo <.fbx|.tlend|.blend> [mocap project]) ------------------------------
// What the Face part finds and does on the user's characters: the face's kind, the map made by itself, each group's
// expressions tested one at a time (how far its targets move), the mocap's tracked face (the motor's project) baked
// with the body, and a profile saved and recognized on the same file opened again. Files from outside: nothing goes
// into the repository; the library is a %TEMP% folder.
static float rgf_moved(Scene* s, RtFace* f, float* key_sum) {
    // how far the face's bones moved (sum of their heads' moves, m) and how much its keys changed
    Armature* a = f->fi.arm >= 0 ? object_armature(s, &s->objects[f->fi.arm]) : NULL;
    float moved = 0.0f;
    *key_sum = 0.0f;
    for (int i = 0; a && i < f->snap_bone_count; i++) {
        int b = f->snap_bones[i].bone;
        vec3 now = bone_pose_head(&a->bones[b]), nowt = bone_pose_tail(&a->bones[b]), was, wast;
        // the snapshot's pose, put back for a moment to read the head where it was
        vec3 l = a->bones[b].loc;
        float q[4];
        memcpy(q, a->bones[b].quat, sizeof q);
        a->bones[b].loc = f->snap_bones[i].loc;
        memcpy(a->bones[b].quat, f->snap_bones[i].quat, sizeof q);
        armature_update(a);
        was = bone_pose_head(&a->bones[b]), wast = bone_pose_tail(&a->bones[b]);
        a->bones[b].loc = l;
        memcpy(a->bones[b].quat, q, sizeof q);
        armature_update(a);
        moved += v3_len(v3_sub(now, was)) + v3_len(v3_sub(nowt, wast)); // a turn moves the tail
    }
    for (int i = 0; i < f->snap_count; i++) {
        const struct RtfSnapKey* k = &f->snap_keys[i];
        const Mesh* m = &s->meshes[s->objects[k->obj].mesh];
        *key_sum += fabsf(m->sk->keys[k->key].value - k->value);
    }
    return moved;
}

static int test_rg_face_file(const char* character, const char* project) {
    printf("Rosto no Retarget num personagem de verdade: %s\n", character);
    Scene* s = calloc(1, sizeof *s);
    int dst = -1;
    bool ok;
    if (strstr(character, ".blend") && !strstr(character, ".tlend")) {
        scene_init_empty(s);
        BlendImport imp;
        ok = bi_import(s, character, false, &imp);
        if (ok) blend_import_free(&imp);
    } else ok = rgi_open(s, character, &dst);
    if (!ok) {
        printf("  não abriu\n");
        free(s);
        return 1;
    }
    if (dst < 0) dst = rtjob_suggest_target(s, -1);
    RetargetJob j;
    rtjob_init(&j);
    if (dst < 0 || !rtjob_set_target(&j, s, dst)) {
        printf("  nenhum personagem com armature\n");
        scene_clear(s);
        free(s);
        return 1;
    }
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    double t0 = tl_time_seconds();
    bool face = rtface_set_target(f, s, j.dst, false);
    double t1 = tl_time_seconds();
    char sum[256];
    mrt_face_summary(&f->fi, sum, sizeof sum);
    int c[RTF_EXPR_STATE_COUNT];
    rtface_counts(f, s, c);
    printf("  destino %s (%s): %s%s\n", s->objects[j.dst].name, face ? "com rosto" : "sem rosto", sum, f->fi.arp ? " [Auto-Rig Pro]" : "");
    printf("  mapa automático: %d ligações; %d expressões ligadas, %d sugeridas, %d sem alvo (%.0f ms)\n", f->prof->map_count, c[RTF_EXPR_OK], c[RTF_EXPR_SUGGESTED],
           c[RTF_EXPR_NONE], (t1 - t0) * 1000.0);
    {
        const char* names[512];
        int nk = rtface_target_keys(f, s, names, 512);
        char list[1024] = "";
        int free_keys = 0;
        for (int k = 0; k < nk && k < 512; k++) {
            bool used = false;
            for (int i = 0; i < f->prof->map_count && !used; i++) used = f->prof->map[i].kind == MRT_FT_KEY && strcmp(f->prof->map[i].target, names[k]) == 0;
            if (used) continue;
            free_keys++;
            if (strlen(list) + strlen(names[k]) + 4 < sizeof list) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", names[k]);
        }
        if (nk) printf("  shape keys sem expressão: %d de %d:%s\n", free_keys, nk, list);
        // the modular face: the keys a face panel's sliders drive, read backwards
        int driven = 0;
        for (int k = 0; k < nk && k < 512; k++) {
            MrtKeyDrive d;
            if (!rtface_key_driven(f, s, names[k])) continue;
            driven++;
            if (rtface_key_drive(f, s, names[k], &d))
                printf("    %s: osso %s, %s %c %+.4f%s (a key de %.2f a %.2f)\n", names[k], d.bone, d.kind == MRT_FT_BONE_ROT ? "rot." : "pos.", "XYZ"[d.axis],
                       (double)d.amount, d.kind == MRT_FT_BONE_ROT ? "°" : "", (double)d.rest_value, (double)d.top_value);
            else printf("    %s: driver sem osso que a mova\n", names[k]);
        }
        if (driven) printf("  %d shape keys com driver (ligadas pelos ossos)\n", driven);
        for (int i = 0; i < f->prof->map_count; i++) {
            const MrtMapEntry* e = &f->prof->map[i];
            if (e->kind == MRT_FT_KEY || !mrt_entry_moves(e)) continue;
            printf("    %s > %s %s %c %+.4f%s\n", rtface_expr_name(f, e->src), e->target, e->kind == MRT_FT_BONE_ROT ? "rot." : "pos.", "XYZ"[e->axis],
                   (double)e->amount, e->sure ? "" : " (sugerida)");
        }
    }
    for (int g = 0; g < RTF_G_COUNT; g++) {
        int n = 0, moving = 0;
        char list[512] = "";
        for (int e = 0; e < FACE_ARKIT_COUNT; e++) {
            if (rtface_expr_group(e) != g || rtface_expr_state(f, s, e) == RTF_EXPR_NONE) continue;
            n++;
            rtface_test(f, s, e, 1.0f);
            float ks = 0.0f, mv = rgf_moved(s, f, &ks);
            if (mv > 1e-4f || ks > 1e-3f) moving++;
            else if (strlen(list) + 40 < sizeof list) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", face_arkit_name(e));
            rtface_restore(f, s);
        }
        printf("    %s: %d com alvo, %d mexem%s%s\n", TR(rtface_group_name(g)), n, moving, list[0] ? "; não mexem:" : "", list);
    }
    // the motor's tracked face, baked with its body
    if (project && project[0]) {
        char root[1100], err[256] = "";
        MocapFaceCapture fc;
        memset(&fc, 0, sizeof fc);
        FaceAnim fa;
        if (mfc_root_for(project, root, sizeof root, err, sizeof err) && mfc_load(root, &fc, err, sizeof err) &&
            mfc_to_faceanim(&fc, project, true, 1, &fa, err, sizeof err)) {
            rtface_set_source_anim(f, &fa, s->fps > 0 ? s->fps : 30.0f, RTF_SRC_MOCAP, "face_capture.npz");
            faceanim_free(&fa);
            f->on = true;
            int src = rgc_load_source(s, project);
            if (src >= 0) rtjob_set_source(&j, s, src);
            int a = 0, b = 0;
            rtface_source_range(f, s, &a, &b);
            if (src < 0) j.frame_start = a, j.frame_end = b;
            j.face = f;
            printf("  rosto do mocap: %d quadros com rosto (%d a %d); corpo: %s\n", f->ns, a, b, src >= 0 ? s->objects[src].name : "(não leu)");
            double b0 = tl_time_seconds();
            RetargetReport rep;
            int frames = rtjob_bake(&j, s, NULL, 0, 0, &rep, NULL, NULL);
            const RtfBakeReport* fr = rtjob_last_face_bake();
            printf("  assado: %d quadros do corpo (%d ossos), rosto %d quadros, %d keys, %d malhas em ações novas (%.1f s)\n", frames, rep.bones_keyed, fr->frames,
                   fr->keys, fr->meshes, tl_time_seconds() - b0);
            CHECK(fr->frames > 0 && fr->keys > 0, "rosto do mocap assado no personagem");
        } else printf("  rosto do mocap: %s\n", err);
        mfc_free(&fc);
    }
    // a profile of this character: saved, and recognized on the same file opened again
    char dir[1100], path[1200], err[256] = "";
    snprintf(dir, sizeof dir, "%s/tlender_rg_perfis_arquivo", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_make_dirs(dir);
    RtProfile p;
    rtprof_init(&p);
    rtprof_capture(&p, "Personagem", s, &j, f);
    rtprof_path(dir, p.name, path, sizeof path);
    CHECK(rtprof_save(&p, path, err, sizeof err), "perfil do personagem gravado");
    Scene* s2 = calloc(1, sizeof *s2);
    int dst2 = -1;
    bool ok2;
    if (strstr(character, ".blend") && !strstr(character, ".tlend")) {
        scene_init_empty(s2);
        BlendImport imp;
        ok2 = bi_import(s2, character, false, &imp);
        if (ok2) blend_import_free(&imp);
    } else ok2 = rgi_open(s2, character, &dst2);
    if (ok2) {
        if (dst2 < 0) dst2 = rtjob_suggest_target(s2, -1);
        RetargetJob j2;
        rtjob_init(&j2);
        rtjob_set_target(&j2, s2, dst2);
        RtProfInfo found;
        bool hit = rtprof_find(dir, s2, j2.dst, &found);
        printf("  perfil reconhecido no arquivo aberto de novo: %s (%.2f; %d ossos e %d shape keys na assinatura)\n", hit ? "sim" : "não", (double)found.score, p.bone_count,
               p.key_count);
        CHECK(hit, "perfil reconhecido pelo rig");
        scene_clear(s2);
    }
    free(s2);
    tl_remove_file(path);
    tl_remove_empty_dir(dir);
    rtprof_free(&p);
    rtface_free(f);
    free(f);
    scene_clear(s);
    free(s);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

static void test_rg_face_profile_all(void) {
    test_rgf_names();
    test_rgf_keys();
    test_rgf_arp();
    test_rgf_bones();
    test_rgf_eye_target();
    test_rgf_profiles();
}
