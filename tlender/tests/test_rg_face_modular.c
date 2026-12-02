// Tests of the modular face of the Retarget window (20/11/2026): the character's own expressions (made, renamed, in
// groups, removed), what feeds them from the source (routes, many to many, with weights and curves), the studio
// characters' Portuguese shape keys (the automatic map and the preset), and a face panel beside the head whose sliders
// drive the shape keys by drivers (the face goes by the sliders: the drivers read backwards, Limit Location as the
// travel). Synthetic characters only (the studio files are private: tlender_tests rg-rosto-arquivo reads them from
// outside). Included by test_am3.c after test_rg_face_profile.c (its rgf_* helpers); tlender_tests rg-rosto-modular
// runs it alone and rg-rosto with the rest. The profiles' library is a folder in %TEMP%.

#include "rig_euler.h"
#include "pose_limits.h"

static const char* const k_studio_keys[] = { "Sorrindo",    "Bochecha",   "DenteMove",  "DenteAbre",  "BocaAbre",   "BocaTriste",
                                             "BocaSurpreso", "OlhoFecha", "OlhoFecha.L", "OlhoFecha.R", "OlhoFeliz", "OlhoTriste",
                                             "SobranCima",  "SobranLado", "SobranGira", "SobranBaixo", "Braço" };
#define RGM_STUDIO_KEYS ((int)(sizeof k_studio_keys / sizeof k_studio_keys[0]))

static int rgm_entries_on(RtFace* f, int expr, int kind, const char* target, float* amount) {
    int n = 0;
    for (int i = 0; i < f->prof->map_count; i++) {
        const MrtMapEntry* e = &f->prof->map[i];
        if (e->src != expr || e->kind != kind || strcmp(e->target, target) != 0) continue;
        if (amount) *amount = e->amount;
        n++;
    }
    return n;
}

static float rgm_pt_weight(const char* name, const char* arkit) {
    int a[8];
    float w[8];
    int n = mrt_face_pt_of_name(name, a, w, 8);
    for (int i = 0; i < n; i++)
        if (a[i] == face_arkit_find(arkit)) return w[i];
    return 0.0f;
}

// --- Names: Portuguese, the map's new lines -------------------------------------------------------------------------------
static void test_rgm_names(void) {
    printf("Rosto modular: nomes em português e as linhas novas do mapa\n");
    CHECK(fabsf(rgm_pt_weight("Sorrindo", "mouthSmileLeft") - 0.5f) < 1e-6f && fabsf(rgm_pt_weight("Sorrindo", "mouthSmileRight") - 0.5f) < 1e-6f,
          "Sorrindo: o sorriso dos dois lados, metade cada");
    CHECK(rgm_pt_weight("BocaAbre", "jawOpen") == 1.0f && rgm_pt_weight("DenteAbre", "jawOpen") == 1.0f && rgm_pt_weight("Boca_Aberta", "jawOpen") == 1.0f,
          "BocaAbre, DenteAbre, Boca_Aberta: a mandíbula abre");
    CHECK(rgm_pt_weight("OlhoFecha.L", "eyeBlinkLeft") == 1.0f && rgm_pt_weight("OlhoFecha.L", "eyeBlinkRight") == 0.0f &&
              rgm_pt_weight("OlhoFecha_D", "eyeBlinkRight") == 1.0f && fabsf(rgm_pt_weight("OlhoFecha", "eyeBlinkLeft") - 0.5f) < 1e-6f,
          "OlhoFecha.L só o esquerdo, _D o direito, sem lado os dois pela metade");
    CHECK(rgm_pt_weight("BocaTriste", "mouthFrownLeft") > 0.0f && rgm_pt_weight("BocaSurpreso", "mouthFunnel") == 1.0f &&
              rgm_pt_weight("OlhoFeliz", "eyeSquintRight") > 0.0f && rgm_pt_weight("SobranBaixo", "browDownLeft") > 0.0f &&
              rgm_pt_weight("Bochecha", "cheekSquintLeft") > 0.0f && rgm_pt_weight("Língua", "tongueOut") == 1.0f &&
              rgm_pt_weight("SobrancelhaCima_E", "browOuterUpLeft") > 0.0f,
          "triste, surpreso, feliz, sobrancelha baixa e para cima, bochecha, língua (com acento)");
    int a[8];
    float w[8];
    CHECK(mrt_face_pt_of_name("Braço", a, w, 8) == 0 && mrt_face_pt_of_name("DenteMove", a, w, 8) == 0 && mrt_face_pt_of_name("Basis", a, w, 8) == 0,
          "Braço, DenteMove e Basis não são expressões");
    CHECK(mrt_face_preset_count() >= 1 && mrt_face_preset_name(0)[0], "a predefinição dos personagens de estúdio existe");
    // an own expression's record and a route as map lines, and back
    MrtMapEntry e, back;
    memset(&e, 0, sizeof e);
    e.src = MRT_EXPR_ARKIT + 3, e.kind = MRT_FT_EXPR, e.on = true, e.sure = true;
    mrt_curve_identity(e.curve);
    snprintf(e.target, sizeof e.target, "%s", "Orelhas/Orelha Levanta.L");
    char path[1100];
    snprintf(path, sizeof path, "%s/tlender_rgm_line.txt", getenv("TEMP") ? getenv("TEMP") : ".");
    FILE* fp = tl_fopen(path, "wb");
    MrtMapEntry r = e;
    r.kind = MRT_FT_ROUTE, r.amount = 0.6f, r.from = 0.1f, r.curve[2] = 0.4f;
    snprintf(r.target, sizeof r.target, "%s", "browInnerUp");
    if (fp) mrt_map_write_line(fp, &e), mrt_map_write_line(fp, &r), fclose(fp);
    char l1[512] = "", l2[512] = "";
    fp = tl_fopen(path, "rb");
    if (fp) {
        if (!fgets(l1, sizeof l1, fp)) l1[0] = 0;
        if (!fgets(l2, sizeof l2, fp)) l2[0] = 0;
        fclose(fp);
    }
    tl_remove_file(path);
    CHECK(strncmp(l1, "map @3 ", 7) == 0, "a expressão própria grava como @3");
    CHECK(mrt_map_parse_line(l1, &back) && back.src == MRT_EXPR_ARKIT + 3 && back.kind == MRT_FT_EXPR && strcmp(back.target, "Orelhas/Orelha Levanta.L") == 0,
          "expressão própria de volta (grupo/nome com espaço)");
    CHECK(mrt_map_parse_line(l2, &back) && back.kind == MRT_FT_ROUTE && back.src == MRT_EXPR_ARKIT + 3 && fabsf(back.amount - 0.6f) < 1e-6f &&
              fabsf(back.from - 0.1f) < 1e-6f && fabsf(back.curve[2] - 0.4f) < 1e-6f && strcmp(back.target, "browInnerUp") == 0,
          "rota de volta (peso, de, curva, a expressão da origem)");
    CHECK(!mrt_map_parse_line("map jawOpen 4 0 1 0 0.25 0.5 0.75 1 1 0 0 1\tnaoExiste", &back), "rota de uma expressão que a origem não tem recusada");
    CHECK(!mrt_map_parse_line("map @99 3 0 1 0 0.25 0.5 0.75 1 1 0 0 1\tX", &back), "expressão própria fora do limite recusada");
}

// --- The studio characters' Portuguese keys (no drivers) ------------------------------------------------------------------
static void test_rgm_studio_keys(void) {
    printf("Rosto modular: shape keys em português dos personagens de estúdio\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int mesh = -1;
    int arm = rgf_character(&s, "Estudio", 0.0f, k_studio_keys, RGM_STUDIO_KEYS, NULL, 0, &mesh);
    CHECK(arm >= 0 && mesh >= 0, "personagem com as shape keys do estúdio");
    if (arm < 0 || mesh < 0) return;
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    CHECK(rtface_set_target(f, &s, arm, false), "rosto achado");
    int jaw = face_arkit_find("jawOpen"), bl = face_arkit_find("eyeBlinkLeft"), sl = face_arkit_find("mouthSmileLeft");
    int sr = face_arkit_find("mouthSmileRight"), fl = face_arkit_find("mouthFrownLeft"), fun = face_arkit_find("mouthFunnel");
    int bi = face_arkit_find("browInnerUp"), bdl = face_arkit_find("browDownLeft");
    CHECK(rtface_expr_state(f, &s, jaw) == RTF_EXPR_SUGGESTED && rgm_entries_on(f, jaw, MRT_FT_KEY, "BocaAbre", NULL) == 1 &&
              rgm_entries_on(f, jaw, MRT_FT_KEY, "DenteAbre", NULL) == 1,
          "mapa automático: abrir a mandíbula > BocaAbre e DenteAbre (sugerido)");
    CHECK(rgm_entries_on(f, bl, MRT_FT_KEY, "OlhoFecha.L", NULL) == 1 && rgm_entries_on(f, bl, MRT_FT_KEY, "OlhoFecha", NULL) == 0,
          "piscar E > OlhoFecha.L (o OlhoFecha sem lado fica fora: fecharia duas vezes)");
    float w = 0.0f;
    CHECK(rgm_entries_on(f, sl, MRT_FT_KEY, "Sorrindo", &w) == 1 && fabsf(w - 0.5f) < 1e-6f && rgm_entries_on(f, sr, MRT_FT_KEY, "Sorrindo", NULL) == 1,
          "sorriso E e D > Sorrindo, metade cada");
    CHECK(rgm_entries_on(f, fl, MRT_FT_KEY, "BocaTriste", NULL) == 1 && rgm_entries_on(f, fun, MRT_FT_KEY, "BocaSurpreso", NULL) == 1 &&
              rgm_entries_on(f, bi, MRT_FT_KEY, "SobranCima", NULL) == 1 && rgm_entries_on(f, bdl, MRT_FT_KEY, "SobranBaixo", NULL) == 1,
          "BocaTriste, BocaSurpreso, SobranCima, SobranBaixo ligadas");
    bool loose = true;
    for (int i = 0; i < f->prof->map_count; i++) {
        const char* t = f->prof->map[i].target;
        if (strcmp(t, "DenteMove") == 0 || strcmp(t, "SobranGira") == 0 || strcmp(t, "Braço") == 0) loose = false;
    }
    CHECK(loose, "DenteMove, SobranGira e Braço sem ligação (não têm par no ARKit)");
    // on the character: the source's values
    float v[FACEANIM_CHANNELS] = { 0 };
    v[sl] = 1.0f, v[sr] = 1.0f, v[bl] = 1.0f, v[jaw] = 0.6f;
    CHECK(rtface_apply(f, &s, v), "rosto aplicado");
    CHECK(fabsf(rgf_key(&s, mesh, "Sorrindo") - 1.0f) < 1e-4f && fabsf(rgf_key(&s, mesh, "OlhoFecha.L") - 1.0f) < 1e-4f &&
              fabsf(rgf_key(&s, mesh, "OlhoFecha")) < 1e-6f && fabsf(rgf_key(&s, mesh, "BocaAbre") - 0.6f) < 1e-4f && fabsf(rgf_key(&s, mesh, "OlhoFecha.R")) < 1e-6f,
          "sorriso 1 (E + D), olho E fechado, o sem lado parado, boca 0,6");
    v[sr] = 0.0f;
    rtface_apply(f, &s, v);
    CHECK(fabsf(rgf_key(&s, mesh, "Sorrindo") - 0.5f) < 1e-4f, "só o sorriso E: Sorrindo 0,5");
    rtface_restore(f, &s);
    // the preset: the same links, green (the near ones yellow)
    int n = rtface_apply_preset(f, &s, 0);
    CHECK(n > 15 && rtface_expr_state(f, &s, jaw) == RTF_EXPR_OK && rtface_expr_state(f, &s, bl) == RTF_EXPR_OK && rtface_expr_state(f, &s, sl) == RTF_EXPR_OK,
          "predefinição aplicada: mandíbula, piscar e sorriso ligados (verde)");
    bool sad_eye_yellow = false;
    for (int i = 0; i < f->prof->map_count; i++)
        if (strcmp(f->prof->map[i].target, "OlhoTriste") == 0) sad_eye_yellow = !f->prof->map[i].sure;
    CHECK(sad_eye_yellow && rgm_entries_on(f, bl, MRT_FT_KEY, "OlhoFecha", NULL) == 0, "OlhoTriste fica sugerido; OlhoFecha sem lado fora");
    // a key with the same name in another spelling of side
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- A face panel beside the head: sliders that drive the shape keys ------------------------------------------------------
static const RgfBone k_panel_bones[] = {
    { "FacialPanel", { 0.30f, 0, 0 }, { 0.30f, 0, 0.05f } },     { "Mouth", { 0.30f, 0, -0.10f }, { 0.30f, 0, -0.08f } },
    { "Lips", { 0.30f, 0, -0.14f }, { 0.30f, 0, -0.12f } },      { "MouthMood.001", { 0.40f, 0, -0.10f }, { 0.40f, 0, -0.08f } },
    { "EyeBlink.MAIN", { 0.30f, 0, 0.10f }, { 0.30f, 0, 0.12f } }, { "EyeBlink.L", { 0.36f, 0, 0.10f }, { 0.36f, 0, 0.12f } },
    { "EyeBlink.R", { 0.24f, 0, 0.10f }, { 0.24f, 0, 0.12f } },   { "Eyebrows", { 0.30f, 0, 0.18f }, { 0.30f, 0, 0.20f } },
};
static const char* const k_panel_keys[] = { "BocaAbre", "DenteAbre", "BocaSurpreso", "Sorrindo", "BocaTriste", "OlhoFecha.L", "OlhoFecha.R", "SobranGira" };

static void rgm_limit(Armature* a, const char* bone, int axis, float lo, float hi) {
    int b = armature_find_bone(a, bone);
    if (b < 0) return;
    int c = -1;
    for (int k = 0; k < a->bones[b].con_count && c < 0; k++)
        if (a->bones[b].cons[k].type == CON_LIMIT_LOCATION) c = k;
    if (c < 0) c = bone_constraint_add(&a->bones[b], CON_LIMIT_LOCATION);
    if (c < 0) return;
    a->bones[b].cons[c].axis[axis] = true;
    a->bones[b].cons[c].min[axis] = lo, a->bones[b].cons[c].max[axis] = hi;
}

// A driver on a key: an expression of bone channels (each var: name, bone, channel or "rotation_euler[i]")
typedef struct RgmVar { const char* name; const char* bone; int channel; const char* prop; } RgmVar;
static void rgm_driver(Scene* s, int mesh, int arm, const char* key, int type, const char* expr, const RgmVar* vars, int nv) {
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    int d = rig_driver_add(s, mesh, "", CH_PROP, path);
    if (d < 0) return;
    s->rig.drivers[d].var_count = 0; // its default "var" out: only the studio's variables
    s->rig.drivers[d].type = type;
    snprintf(s->rig.drivers[d].expr, sizeof s->rig.drivers[d].expr, "%s", expr ? expr : "");
    for (int i = 0; i < nv; i++) {
        int v = rig_driver_var_add(s, d, DVAR_SINGLE_PROP);
        if (v < 0) continue;
        DriverVar* dv = &s->rig.drivers[d].vars[v];
        snprintf(dv->name, sizeof dv->name, "%s", vars[i].name);
        dv->t[0].object = arm;
        snprintf(dv->t[0].bone, sizeof dv->t[0].bone, "%s", vars[i].bone);
        dv->t[0].channel = vars[i].channel;
        snprintf(dv->t[0].prop, sizeof dv->t[0].prop, "%s", vars[i].prop ? vars[i].prop : "");
    }
    rig_touch(s);
}

static float rgm_bone_loc(Scene* s, int arm, const char* bone, int axis) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int b = a ? armature_find_bone(a, bone) : -1;
    if (b < 0) return -99.0f;
    return axis == 0 ? a->bones[b].loc.x : axis == 1 ? a->bones[b].loc.y : a->bones[b].loc.z;
}

static int rgm_panel_character(Scene* s, const char* name, float x, int* mesh) {
    int arm = rgf_character(s, name, x, k_panel_keys, (int)(sizeof k_panel_keys / sizeof k_panel_keys[0]), k_panel_bones,
                            (int)(sizeof k_panel_bones / sizeof k_panel_bones[0]), mesh);
    if (arm < 0) return -1;
    Armature* a = object_armature(s, &s->objects[arm]);
    int mm = armature_find_bone(a, "MouthMood"); // a new bone loses its ".001": the studio's name back
    if (mm >= 0) snprintf(a->bones[mm].name, sizeof a->bones[mm].name, "%s", "MouthMood.001");
    // the sliders' travel (Limit Location, the bone's own space), as the studio's panel has it
    rgm_limit(a, "Mouth", 0, -0.5f, 0.0f), rgm_limit(a, "Mouth", 1, -0.5f, 0.0f);
    rgm_limit(a, "Lips", 1, -0.5f, 0.0f);
    rgm_limit(a, "MouthMood.001", 0, 0.0f, 0.0f), rgm_limit(a, "MouthMood.001", 1, -0.25f, 0.25f), rgm_limit(a, "MouthMood.001", 2, 0.0f, 0.0f);
    rgm_limit(a, "EyeBlink.MAIN", 1, -0.5f, 0.0f), rgm_limit(a, "EyeBlink.L", 1, -0.5f, 0.0f), rgm_limit(a, "EyeBlink.R", 1, -0.5f, 0.0f);
    int eb = armature_find_bone(a, "Eyebrows");
    if (eb >= 0) a->bones[eb].rot_order = ROT_ORDER_XYZ; // an Euler bone (its rotation_euler drives a key)
    // the drivers (the studio's expressions)
    const RgmVar mouth_y = { "location", "Mouth", CH_LOC_Y, NULL }, mouth_x = { "locationFade", "Mouth", CH_LOC_X, NULL };
    const RgmVar lips_y = { "lips", "Lips", CH_LOC_Y, NULL };
    RgmVar abre[3] = { mouth_y, mouth_x, lips_y };
    rgm_driver(s, *mesh, arm, "BocaAbre", DRIVER_EXPR, "((-location + locationFade) * 2) + (-lips * 2)", abre, 3);
    rgm_driver(s, *mesh, arm, "DenteAbre", DRIVER_EXPR, "-location * 2", &mouth_y, 1);
    RgmVar sur = { "location", "Mouth", CH_LOC_X, NULL };
    rgm_driver(s, *mesh, arm, "BocaSurpreso", DRIVER_EXPR, "-location * 2", &sur, 1);
    RgmVar mood = { "location", "MouthMood.001", CH_LOC_Y, NULL };
    rgm_driver(s, *mesh, arm, "Sorrindo", DRIVER_EXPR, "location * 4", &mood, 1);
    rgm_driver(s, *mesh, arm, "BocaTriste", DRIVER_EXPR, "(-location * 4) + 0.35", &mood, 1);
    for (int sd = 0; sd < 2; sd++) {
        RgmVar bv[2] = { { "location", "EyeBlink.MAIN", CH_LOC_Y, NULL }, { "locationSingle", sd ? "EyeBlink.R" : "EyeBlink.L", CH_LOC_Y, NULL } };
        rgm_driver(s, *mesh, arm, sd ? "OlhoFecha.R" : "OlhoFecha.L", DRIVER_EXPR, "((-location * 2) - (locationSingle * 2)) + (location * 2)", bv, 2);
    }
    RgmVar gira = { "rotation_euler", "Eyebrows", CH_PROP, "rotation_euler[2]" };
    rgm_driver(s, *mesh, arm, "SobranGira", DRIVER_AVERAGE, "", &gira, 1);
    scene_update_world(s);
    return arm;
}

static void test_rgm_panel(void) {
    printf("Rosto modular: painel de sliders ao lado da cabeça (drivers nas shape keys)\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int mesh = -1;
    int arm = rgm_panel_character(&s, "Painel", 0.0f, &mesh);
    CHECK(arm >= 0 && mesh >= 0 && s.rig.driver_count == 8, "personagem com painel e 8 drivers");
    if (arm < 0 || mesh < 0) return;
    // the drivers work: a slider moved by hand moves its key
    Armature* a = object_armature(&s, &s.objects[arm]);
    int mb = armature_find_bone(a, "Mouth");
    a->bones[mb].loc.y = -0.25f;
    scene_update_world(&s);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAbre") - 0.5f) < 1e-3f && fabsf(rgf_key(&s, mesh, "DenteAbre") - 0.5f) < 1e-3f, "o driver move a shape key (slider na metade)");
    a->bones[mb].loc.y = 0.0f;
    scene_update_world(&s);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaTriste") - 0.35f) < 1e-3f, "BocaTriste já em 0,35 no repouso (o driver soma 0,35)");
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    CHECK(rtface_set_target(f, &s, arm, false), "rosto achado");
    // each key read backwards
    MrtKeyDrive d;
    CHECK(rtface_key_drive(f, &s, "BocaAbre", &d) && strcmp(d.bone, "Mouth") == 0 && d.kind == MRT_FT_BONE_LOC && d.axis == 1 && d.local &&
              fabsf(d.amount + 0.5f) < 0.01f && fabsf(d.curve[2] - 0.5f) < 0.01f,
          "BocaAbre: Mouth Y -0,5 (a primeira das três variáveis que abrem)");
    CHECK(rtface_key_drive(f, &s, "BocaSurpreso", &d) && strcmp(d.bone, "Mouth") == 0 && d.axis == 0 && fabsf(d.amount + 0.5f) < 0.01f, "BocaSurpreso: Mouth X -0,5");
    CHECK(rtface_key_drive(f, &s, "Sorrindo", &d) && strcmp(d.bone, "MouthMood.001") == 0 && fabsf(d.amount - 0.25f) < 0.01f, "Sorrindo: MouthMood Y +0,25 (o limite)");
    CHECK(rtface_key_drive(f, &s, "BocaTriste", &d) && strcmp(d.bone, "MouthMood.001") == 0 && fabsf(d.amount + 0.1625f) < 0.001f &&
              fabsf(d.rest_value - 0.35f) < 0.01f && fabsf(d.top_value - 1.0f) < 0.01f,
          "BocaTriste: MouthMood Y -0,1625 (de 0,35 a 1)");
    CHECK(rtface_key_drive(f, &s, "OlhoFecha.L", &d) && strcmp(d.bone, "EyeBlink.L") == 0 && fabsf(d.amount + 0.5f) < 0.01f,
          "OlhoFecha.L: EyeBlink.L (o MAIN se anula na expressão)");
    CHECK(rtface_key_drive(f, &s, "SobranGira", &d) && strcmp(d.bone, "Eyebrows") == 0 && d.kind == MRT_FT_BONE_ROT && d.axis == 2 &&
              fabsf(d.amount - 57.2958f) < 0.05f,
          "SobranGira: Eyebrows gira em Z 57° (1 radiano, sem limite)");
    if (getenv("TLENDER_RGM_DEBUG")) {
        static const char* const ks[] = { "BocaAbre", "Sorrindo", "BocaTriste", "SobranGira" };
        for (int i = 0; i < 4; i++) {
            bool got = rtface_key_drive(f, &s, ks[i], &d);
            printf("  %s: %d %s kind %d axis %d local %d amount %.4f rest %.3f top %.3f\n", ks[i], got, d.bone, d.kind, d.axis, d.local, (double)d.amount,
                   (double)d.rest_value, (double)d.top_value);
        }
        for (int i = 0; i < f->prof->map_count; i++)
            printf("    %s > %d %s %d %.4f\n", rtface_expr_name(f, f->prof->map[i].src), f->prof->map[i].kind, f->prof->map[i].target, f->prof->map[i].axis,
                   (double)f->prof->map[i].amount);
    }
    // the automatic map goes by the sliders
    int jaw = face_arkit_find("jawOpen"), sl = face_arkit_find("mouthSmileLeft"), sr = face_arkit_find("mouthSmileRight");
    int fl = face_arkit_find("mouthFrownLeft"), fr = face_arkit_find("mouthFrownRight"), bl = face_arkit_find("eyeBlinkLeft"), fun = face_arkit_find("mouthFunnel");
    float amt = 0.0f;
    bool keys_left = false;
    for (int i = 0; i < f->prof->map_count; i++) keys_left |= f->prof->map[i].kind == MRT_FT_KEY;
    CHECK(!keys_left, "nenhuma ligação na shape key (os drivers escreveriam por cima)");
    CHECK(rgm_entries_on(f, jaw, MRT_FT_BONE_LOC, "Mouth", &amt) == 1 && fabsf(amt + 0.5f) < 0.01f,
          "abrir a mandíbula: Mouth Y -0,5 uma vez só (BocaAbre e DenteAbre são o mesmo slider)");
    CHECK(rgm_entries_on(f, sl, MRT_FT_BONE_LOC, "MouthMood.001", &amt) == 1 && fabsf(amt - 0.125f) < 0.005f, "sorriso E: MouthMood +0,125 (metade)");
    CHECK(rgm_entries_on(f, fl, MRT_FT_BONE_LOC, "MouthMood.001", &amt) == 1 && fabsf(amt + 0.08125f) < 0.004f, "triste E: MouthMood -0,081");
    CHECK(rgm_entries_on(f, bl, MRT_FT_BONE_LOC, "EyeBlink.L", &amt) == 1 && rgm_entries_on(f, fun, MRT_FT_BONE_LOC, "Mouth", NULL) == 1,
          "piscar E no EyeBlink.L, o funil no Mouth X");
    // the test: the slider moves, the driver the key
    CHECK(rtface_test(f, &s, jaw, 1.0f), "testar abrir a mandíbula");
    CHECK(fabsf(rgm_bone_loc(&s, arm, "Mouth", 1) + 0.5f) < 1e-3f && fabsf(rgf_key(&s, mesh, "BocaAbre") - 1.0f) < 0.01f &&
              fabsf(rgf_key(&s, mesh, "DenteAbre") - 1.0f) < 0.01f,
          "Mouth Y -0,5 e BocaAbre e DenteAbre em 1");
    rtface_test(f, &s, jaw, 0.5f);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaAbre") - 0.5f) < 0.01f, "teste em 0,5: BocaAbre 0,5");
    float v[FACEANIM_CHANNELS] = { 0 };
    v[sl] = v[sr] = 1.0f;
    rtface_apply(f, &s, v);
    CHECK(fabsf(rgf_key(&s, mesh, "Sorrindo") - 1.0f) < 0.01f && fabsf(rgf_key(&s, mesh, "BocaTriste")) < 0.01f, "sorriso dos dois lados: Sorrindo 1, BocaTriste 0");
    memset(v, 0, sizeof v);
    v[fl] = v[fr] = 1.0f;
    rtface_apply(f, &s, v);
    CHECK(fabsf(rgf_key(&s, mesh, "BocaTriste") - 1.0f) < 0.02f && fabsf(rgf_key(&s, mesh, "Sorrindo")) < 0.01f, "triste dos dois lados: BocaTriste 1");
    rtface_restore(f, &s);
    CHECK(fabsf(rgm_bone_loc(&s, arm, "MouthMood.001", 1)) < 1e-6f && fabsf(rgf_key(&s, mesh, "BocaTriste") - 0.35f) < 0.01f, "devolver: o slider no repouso");
    // a link by hand onto a driven key goes to its slider
    int ss = face_arkit_find("mouthShrugUpper");
    int e = rtface_add_key(f, &s, ss, "BocaSurpreso");
    CHECK(e >= 0 && f->prof->map[e].kind == MRT_FT_BONE_LOC && strcmp(f->prof->map[e].target, "Mouth") == 0 && f->prof->map[e].axis == 0 && f->prof->map[e].local,
          "ligar à mão uma shape key com driver: vai para o slider (Mouth X)");
    // the bake: keys on the sliders, none on the keys
    FaceAnim fa;
    CHECK(rgf_face_txt(&fa, 21) && rtface_set_source_anim(f, &fa, 30.0f, RTF_SRC_FILE, "teste_face.txt"), "origem: o arquivo de rosto");
    f->on = true;
    RetargetJob j;
    rtjob_init(&j);
    j.frame_start = 1, j.frame_end = 21;
    j.face = f;
    int frames = rtjob_bake(&j, &s, NULL, 0, 0, NULL, NULL, NULL);
    const RtfBakeReport* br = rtjob_last_face_bake();
    CHECK(frames == 21 && br->keys > 0 && br->meshes == 0 && s.objects[arm].layer_action[0] >= 0, "assado: keys nos ossos do painel, nenhuma ação nova na malha");
    anim_evaluate_scene(&s, 11.0f);
    scene_update_world(&s);
    CHECK(fabsf(rgm_bone_loc(&s, arm, "Mouth", 1) + 0.25f) < 0.01f && fabsf(rgf_key(&s, mesh, "BocaAbre") - 0.5f) < 0.02f,
          "quadro 11: Mouth Y -0,25 pela key, BocaAbre 0,5 pelo driver");
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- Own expressions and many to many -------------------------------------------------------------------------------------
static void test_rgm_own(void) {
    printf("Rosto modular: expressões próprias e muitos para muitos\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    static const char* const keys[] = { "OrelhaLevanta", "Focinho", "BocaAbre", "Orelha.L", "Orelha.R", "Cauda" };
    int mesh = -1;
    int arm = rgf_character(&s, "Bicho", 0.0f, keys, 6, NULL, 0, &mesh);
    CHECK(arm >= 0 && mesh >= 0, "personagem não humano (orelhas, focinho)");
    if (arm < 0 || mesh < 0) return;
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, arm, false);
    int jaw = face_arkit_find("jawOpen"), bi = face_arkit_find("browInnerUp"), bol = face_arkit_find("browOuterUpLeft");
    int ear = rtface_expr_add(f, "Orelhas", "Orelha levanta");
    int snout = rtface_expr_add(f, "", "Focinho");
    CHECK(ear == MRT_EXPR_ARKIT && snout == MRT_EXPR_ARKIT + 1 && rtface_expr_count(f) == MRT_EXPR_ARKIT + 2, "duas expressões próprias (52 e 53)");
    CHECK(rtface_expr_add(f, "Outro", "Focinho") < 0 && rtface_expr_add(f, "", "jawOpen") < 0 && rtface_expr_add(f, "", "a/b") < 0,
          "nome repetido, de uma ARKit ou com '/' recusado");
    char g[48];
    CHECK(rtface_expr_list_group(f, ear, g, sizeof g) < 0 && strcmp(g, "Orelhas") == 0 && rtface_expr_list_group(f, snout, g, sizeof g) < 0 && !g[0],
          "grupos: Orelhas (próprio) e nenhum (Próprias)");
    CHECK(rtface_expr_set_group(f, snout, "Boca") && rtface_expr_list_group(f, snout, NULL, 0) == RTF_G_MOUTH, "o focinho no grupo Boca (o das ARKit)");
    CHECK(strcmp(rtface_expr_name(f, ear), "Orelha levanta") == 0 && rtface_expr_find(f, "Focinho") == snout, "nome e busca");
    CHECK(rtface_expr_state(f, &s, ear) == RTF_EXPR_NONE, "sem ligação: cinza");
    CHECK(rtface_add_key(f, &s, ear, "OrelhaLevanta") >= 0 && rtface_add_key(f, &s, snout, "Focinho") >= 0 && rtface_expr_state(f, &s, ear) == RTF_EXPR_OK,
          "ligadas às shape keys (verde)");
    // what feeds them: the brows lift the ear (two values summed), the jaw opens the snout too (one value, two expressions)
    CHECK(rtface_route_add(f, ear, bi, 1.0f) >= 0 && rtface_route_add(f, ear, bol, 0.5f) >= 0 && rtface_routes(f, ear, NULL, 0) == 2, "orelha <- sobrancelha (1) + externa E (0,5)");
    CHECK(rtface_route_add(f, ear, bi, 0.7f) >= 0 && rtface_routes(f, ear, NULL, 0) == 2, "a mesma origem duas vezes é uma rota só");
    CHECK(rtface_route_add(f, snout, jaw, 0.5f) >= 0 && rtface_routes_from(f, jaw, NULL, 0) == 1 && !rtface_expr_routed(f, jaw), "focinho <- mandíbula 0,5");
    CHECK(rtface_add_key(f, &s, jaw, "BocaAbre") >= 0, "mandíbula > BocaAbre");
    // a built-in expression fed by another value too keeps its own
    int sm = face_arkit_find("mouthSmileLeft"), cs = face_arkit_find("cheekSquintLeft");
    CHECK(rtface_route_add(f, sm, cs, 0.4f) >= 0 && rtface_routes(f, sm, NULL, 0) == 2, "sorriso E <- bochecha E: o próprio sorriso entra também");
    float ev[MRT_EXPR_TOTAL], v[FACEANIM_CHANNELS] = { 0 };
    v[bi] = 0.4f, v[bol] = 0.4f, v[jaw] = 0.8f, v[cs] = 1.0f;
    rtface_expr_values(f, v, ev);
    CHECK(fabsf(ev[ear] - 0.6f) < 1e-4f && fabsf(ev[snout] - 0.4f) < 1e-4f && fabsf(ev[jaw] - 0.8f) < 1e-4f && fabsf(ev[sm] - 0.4f) < 1e-4f,
          "valores: orelha 0,4 + 0,2, focinho 0,4, mandíbula 0,8, sorriso 0 + 0,4");
    v[bol] = 1.0f, v[bi] = 1.0f;
    rtface_expr_values(f, v, ev);
    CHECK(fabsf(ev[ear] - 1.0f) < 1e-6f, "a soma passa de 1: fica em 1");
    CHECK(rtface_apply(f, &s, v), "aplicado no personagem");
    CHECK(fabsf(rgf_key(&s, mesh, "OrelhaLevanta") - 1.0f) < 1e-4f && fabsf(rgf_key(&s, mesh, "Focinho") - 0.4f) < 1e-4f && fabsf(rgf_key(&s, mesh, "BocaAbre") - 0.8f) < 1e-4f,
          "shape keys: orelha 1, focinho 0,4, boca 0,8");
    // the test: the character's expression alone
    rtface_test(f, &s, snout, 1.0f);
    CHECK(fabsf(rgf_key(&s, mesh, "Focinho") - 1.0f) < 1e-4f && fabsf(rgf_key(&s, mesh, "OrelhaLevanta")) < 1e-6f && fabsf(rgf_key(&s, mesh, "BocaAbre")) < 1e-6f,
          "testar o focinho mexe só ele");
    rtface_restore(f, &s);
    // a curve on a route, a weight that takes away
    int ri[4];
    rtface_routes(f, ear, ri, 4);
    f->prof->map[ri[1]].amount = -0.5f; // the outer brow takes the ear down
    memset(v, 0, sizeof v);
    v[bi] = 1.0f, v[bol] = 1.0f;
    rtface_expr_values(f, v, ev);
    CHECK(fabsf(ev[ear] - 0.5f) < 1e-4f, "peso negativo tira (1 - 0,5)");
    // mirrored own ones
    int el = rtface_expr_add(f, "Orelhas", "Orelha.L"), er = rtface_expr_add(f, "Orelhas", "Orelha.R");
    rtface_add_key(f, &s, el, "Orelha.L");
    rtface_route_add(f, el, bol, 1.0f);
    CHECK(rtface_mirror_expr_of(f, el) == er && rtface_mirror(f, &s, el) == 2, "espelhar uma própria: Orelha.L > Orelha.R");
    int ei[4];
    CHECK(rtface_entries(f, er, ei, 4) == 1 && strcmp(f->prof->map[ei[0]].target, "Orelha.R") == 0 && rtface_routes(f, er, ri, 4) == 1 &&
              strcmp(f->prof->map[ri[0]].target, "browOuterUpRight") == 0,
          "o espelho: Orelha.R pela externa D");
    // "Map automatically" keeps the own ones; renaming; "Clear all" keeps the expressions
    int before = rtface_expr_count(f);
    rtface_auto_map(f, &s);
    CHECK(rtface_expr_count(f) == before && rtface_entries(f, ear, NULL, 0) == 1 && rtface_routes(f, ear, NULL, 0) == 2 && rtface_routes(f, sm, NULL, 0) == 2,
          "mapear automático mantém as próprias, as ligações delas e as rotas");
    CHECK(rtface_expr_rename(f, ear, "Orelha sobe") && rtface_expr_find(f, "Orelha sobe") == ear && !rtface_expr_rename(f, ear, "Focinho"), "renomear (e nome repetido recusado)");
    // remove the first own one: the others move down with their links and routes
    CHECK(rtface_expr_remove(f, ear) && rtface_expr_count(f) == before - 1 && rtface_expr_find(f, "Focinho") == MRT_EXPR_ARKIT &&
              rtface_entries(f, MRT_EXPR_ARKIT, NULL, 0) == 1 && rtface_routes(f, MRT_EXPR_ARKIT, NULL, 0) == 1 && !rtface_expr_remove(f, jaw),
          "apagar uma própria: as de depois descem com ligações e rotas (uma ARKit não se apaga)");
    snout = MRT_EXPR_ARKIT;
    memset(v, 0, sizeof v);
    v[jaw] = 1.0f;
    rtface_apply(f, &s, v);
    CHECK(fabsf(rgf_key(&s, mesh, "Focinho") - 0.5f) < 1e-4f && fabsf(rgf_key(&s, mesh, "OrelhaLevanta")) < 1e-6f, "depois de apagar: focinho 0,5, a orelha sem nada");
    rtface_restore(f, &s);
    CHECK(rtface_routes_reset(f, sm) == 2 && !rtface_expr_routed(f, sm), "voltar ao padrão: o sorriso volta a vir só do sorriso");
    int n = rtface_clear_all(f);
    CHECK(n > 0 && rtface_expr_count(f) == before - 1 && rtface_entries(f, snout, NULL, 0) == 0 && rtface_routes(f, snout, NULL, 0) == 0,
          "limpar tudo tira ligações e rotas, as expressões ficam");
    rtface_free(f);
    free(f);
    scene_clear(&s);
}

// --- The profile: there and back, and on a second character of the same rig -------------------------------------------
static void test_rgm_profile(void) {
    printf("Rosto modular: perfil com expressões próprias e painel, ida e volta e no segundo personagem\n");
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/tlender_rg_perfis_modular", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_make_dirs(dir);
    RtProfInfo old[16];
    int nold = rtprof_list(dir, NULL, -1, old, 16);
    for (int i = 0; i < nold; i++) rtprof_delete(old[i].path);
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int ma = -1, mb = -1;
    int A = rgm_panel_character(&s, "Zomba A", 0.0f, &ma);
    int B = rgm_panel_character(&s, "Zomba B", 3.0f, &mb);
    CHECK(A >= 0 && B >= 0, "dois personagens com o mesmo painel");
    if (A < 0 || B < 0) return;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_target(&j, &s, A);
    RtFace* f = calloc(1, sizeof *f);
    rtface_init(f);
    rtface_set_target(f, &s, A, false);
    // an own expression on the panel's eyebrows' turn (no ARKit counterpart), fed by two source values
    int gira = rtface_expr_add(f, "Sobrancelhas", "Sobrancelha gira");
    int bdl = face_arkit_find("browDownLeft"), bdr = face_arkit_find("browDownRight"), jaw = face_arkit_find("jawOpen");
    int e = rtface_add_key(f, &s, gira, "SobranGira");
    CHECK(gira >= 0 && e >= 0 && f->prof->map[e].kind == MRT_FT_BONE_ROT && strcmp(f->prof->map[e].target, "Eyebrows") == 0, "própria ligada ao giro do slider");
    rtface_route_add(f, gira, bdl, 0.5f);
    rtface_route_add(f, gira, bdr, 0.5f);
    int sn = rtface_route_add(f, jaw, face_arkit_find("mouthFunnel"), 0.3f); // the funnel opens the jaw a little too
    CHECK(sn >= 0, "a mandíbula também vem do funil (0,3)");
    f->on = true;
    int face_n = f->prof->map_count;
    RtProfile p;
    rtprof_init(&p);
    CHECK(rtprof_capture(&p, "Painel do estudio", &s, &j, f), "perfil capturado");
    char path[1200], err[256] = "";
    rtprof_path(dir, p.name, path, sizeof path);
    CHECK(rtprof_save(&p, path, err, sizeof err), "perfil gravado");
    RtProfile q;
    rtprof_init(&q);
    CHECK(rtprof_load(&q, path, err, sizeof err) && q.face_count == face_n, "perfil lido: o mesmo número de linhas do rosto");
    int own = 0, routes = 0;
    for (int i = 0; i < q.face_count; i++) own += q.face_map[i].kind == MRT_FT_EXPR, routes += q.face_map[i].kind == MRT_FT_ROUTE;
    CHECK(own == 1 && routes == 4, "a própria e as rotas de volta (2 da própria, 2 da mandíbula)");
    float score = rtprof_match(&q, &s, B);
    CHECK(score >= 0.75f, "o perfil serve no segundo personagem (as linhas novas não contam como alvos)");
    printf("  nota no segundo personagem: %.2f\n", (double)score);
    RtFace* g = calloc(1, sizeof *g);
    rtface_init(g);
    rtface_set_target(g, &s, B, false);
    rtprof_apply(&q, &s, B, NULL, g);
    int gira_b = rtface_expr_find(g, "Sobrancelha gira");
    CHECK(gira_b == gira && rtface_routes(g, gira_b, NULL, 0) == 2 && rtface_routes(g, jaw, NULL, 0) == 2, "no segundo: a própria e as rotas");
    float v[FACEANIM_CHANNELS] = { 0 };
    v[bdl] = v[bdr] = 1.0f;
    rtface_apply(g, &s, v);
    CHECK(fabsf(rgf_key(&s, mb, "SobranGira") - 1.0f) < 0.02f && fabsf(rgf_key(&s, ma, "SobranGira")) < 1e-6f, "sobrancelhas para baixo giram as do segundo (pelo slider)");
    memset(v, 0, sizeof v);
    v[face_arkit_find("mouthFunnel")] = 1.0f;
    rtface_apply(g, &s, v);
    CHECK(fabsf(rgf_key(&s, mb, "DenteAbre") - 0.3f) < 0.02f, "o funil abre os dentes 0,3 no segundo (muitos para muitos pelo painel)");
    rtface_restore(g, &s);
    // the MC10 profile (.tlmrt) keeps them too
    char tp[1200];
    snprintf(tp, sizeof tp, "%s/modular.tlmrt", dir);
    MrtProfile* mp = calloc(1, sizeof *mp);
    MrtProfile* mq = calloc(1, sizeof *mq);
    *mp = *f->prof;
    CHECK(mrt_profile_save(mp, tp, err, sizeof err) && mrt_profile_load(mq, tp, err, sizeof err) && mq->map_count == mp->map_count &&
              mq->map[0].src == mp->map[0].src,
          ".tlmrt com as linhas novas, ida e volta");
    tl_remove_file(tp);
    free(mp), free(mq);
    rtprof_free(&p), rtprof_free(&q);
    tl_remove_file(path);
    tl_remove_empty_dir(dir);
    rtface_free(f), rtface_free(g);
    free(f), free(g);
    scene_clear(&s);
}

// --- A face with only some parts (as the user's Foxy: jaw, eyes and lids in bones; iris shapes) -----------------------------
// Positions from Foxy.fbx (head at the origin of the list): the lids hinge at the eye's center, a bone named "Eye.R"
// sits beside the snout while the right eye is "Eye.R.001", the eyes aim at trackers in front, the meshes' shape keys
// only change the iris and the pupil.
static const RgfBone k_partial_bones[] = {
    { "Jaw", { 0, -0.011f, -0.013f }, { 0, -0.476f, -0.123f } },
    { "Eye.L", { 0.084f, -0.118f, 0.177f }, { 0.084f, -0.173f, 0.177f } },
    { "Eye.R", { -0.094f, -0.180f, 0.235f }, { -0.113f, -0.221f, 0.235f } }, // not the eye
    { "OlhoReal", { -0.084f, -0.118f, 0.177f }, { -0.084f, -0.173f, 0.177f } }, // renamed "Eye.R.001" below
    { "EyeGlow.R", { -0.084f, -0.152f, 0.177f }, { -0.084f, -0.162f, 0.177f } },
    { "UpperEyelid.L", { 0.084f, -0.118f, 0.177f }, { 0.084f, -0.161f, 0.211f } },
    { "LowerEyelid.L", { 0.084f, -0.118f, 0.177f }, { 0.084f, -0.155f, 0.138f } },
    { "UpperEyelid.R", { -0.084f, -0.118f, 0.177f }, { -0.084f, -0.161f, 0.211f } },
    { "LowerEyelid.R", { -0.084f, -0.118f, 0.177f }, { -0.084f, -0.155f, 0.138f } },
    { "EyeTracker.L", { 0.084f, -0.573f, 0.177f }, { 0.084f, -0.648f, 0.177f } },
    { "EyeTracker.R", { -0.084f, -0.573f, 0.177f }, { -0.084f, -0.648f, 0.177f } },
};
static const char* const k_partial_keys[] = { "Grow Iris", "Size Pupil", "Cat Pupil" };

static float rgm_lid_angle(Scene* s, int arm, const char* bone) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int b = a ? armature_find_bone(a, bone) : -1;
    if (b < 0) return -999.0f;
    vec3 d = v3_sub(bone_pose_tail(&a->bones[b]), bone_pose_head(&a->bones[b]));
    return TL_RAD2DEG(atan2f(d.z, -d.y));
}

static void test_rgm_partial(void) {
    printf("Rosto com partes: mandíbula, olhos e pálpebras em ossos (o Foxy), sem lábios\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f, s.frame_start = 1, s.frame_end = 30;
    int mesh = -1;
    int arm = rgf_character(&s, "Foxy", 0.0f, k_partial_keys, 3, k_partial_bones, (int)(sizeof k_partial_bones / sizeof k_partial_bones[0]), &mesh);
    CHECK(arm >= 0, "personagem com partes montado");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    Armature* a = object_armature(&s, &s.objects[arm]);
    int real = armature_find_bone(a, "OlhoReal");
    if (real >= 0) snprintf(a->bones[real].name, sizeof a->bones[real].name, "%s", "Eye.R.001");
    MrtFaceInfo fi;
    CHECK(mrt_face_detect(&s, arm, &fi), "rosto detectado");
    char sum[256];
    mrt_face_summary(&fi, sum, sizeof sum);
    printf("    %s\n", sum);
    CHECK(fi.kind == MRT_FACE_BONES, "ossos do rosto (as shape keys de íris não são expressão)");
    CHECK(fi.fx_keys == 3 && fi.other_keys == 0, "3 shape keys de íris/pupila fora da conta");
    CHECK(strcmp(fi.eye_bone[0], "Eye.L") == 0 && strcmp(fi.eye_bone[1], "Eye.R.001") == 0, "olho direito pelo espelho do esquerdo (não o Eye.R do focinho)");
    CHECK(fi.lids && strcmp(fi.lid_bone[0][0], "UpperEyelid.L") == 0 && strcmp(fi.lid_bone[0][1], "LowerEyelid.L") == 0 &&
          strcmp(fi.lid_bone[1][0], "UpperEyelid.R") == 0 && strcmp(fi.lid_bone[1][1], "LowerEyelid.R") == 0, "as 4 pálpebras");
    printf("    pálpebra de cima fecha %.1f°, a de baixo %.1f°\n", fi.lid_close[0][0], fi.lid_close[0][1]);
    CHECK(fi.lid_close[0][0] > 40.0f && fi.lid_close[0][0] < 60.0f && fi.lid_close[0][1] < -25.0f && fi.lid_close[0][1] > -45.0f,
          "giro que fecha medido no rig (cima desce mais que a de baixo sobe)");
    CHECK(mrt_face_mode_for(&fi, true) == MRT_FMODE_MAP, "pelo mapa mesmo com os pontos do rosto");
    MrtProfile p;
    mrt_profile_default(&p);
    mrt_face_auto_map(&s, &fi, &p);
    float am = 0, jaw = 0, close = 0;
    int nb = 0, nj = 0, nc = 0, nr = 0;
    for (int i = 0; i < p.map_count; i++) {
        const MrtMapEntry* e = &p.map[i];
        if (e->src == face_arkit_find("eyeBlinkLeft") && strcmp(e->target, "UpperEyelid.L") == 0) nb++, am = e->amount;
        if (e->src == face_arkit_find("jawOpen") && strcmp(e->target, "Jaw") == 0) nj++, jaw = e->amount;
        if (e->src == face_arkit_find("mouthClose") && strcmp(e->target, "Jaw") == 0) nc++, close = e->amount;
        if (e->src == face_arkit_find("eyeLookOutRight") && strcmp(e->target, "Eye.R.001") == 0) nr++;
        CHECK(strcmp(e->target, "Eye.R") != 0, "nada no Eye.R do focinho");
    }
    CHECK(nb == 1 && fabsf(am - fi.lid_close[0][0]) < 1e-4f, "piscar na pálpebra de cima");
    CHECK(nr == 1, "olhar do olho direito no Eye.R.001");
    CHECK(nj == 1 && nc == 1 && fabsf(close + 0.9f * jaw) < 1e-4f, "sem lábios: mouthClose fecha de volta a mandíbula");
    // applied: a blink makes the lids meet, mouthClose with the jaw open keeps the mouth shut
    char err[128];
    p.face_mode = MRT_FMODE_MAP;
    MrtFace* f = mrt_face_new(&s, &fi, &p, err, sizeof err);
    CHECK(f != NULL, "rosto criado");
    if (f) {
        static MfFrame fr;
        memset(&fr, 0, sizeof fr);
        fr.ok = true;
        fr.arkit[face_arkit_find("eyeBlinkLeft")] = 1.0f;
        float u0 = rgm_lid_angle(&s, arm, "UpperEyelid.L"), l0 = rgm_lid_angle(&s, arm, "LowerEyelid.L");
        mrt_face_frame(f, &fr, NULL);
        float u1 = rgm_lid_angle(&s, arm, "UpperEyelid.L"), l1 = rgm_lid_angle(&s, arm, "LowerEyelid.L");
        float ur = rgm_lid_angle(&s, arm, "UpperEyelid.R");
        printf("    piscar o esquerdo: cima %.1f° > %.1f°, baixo %.1f° > %.1f° (o direito fica em %.1f°)\n", u0, u1, l0, l1, ur);
        CHECK(fabsf(u1 - l1) < 2.0f && u1 < u0 && l1 > l0, "as pálpebras se encontram");
        CHECK(fabsf(ur - u0) < 0.5f, "o outro olho fica aberto");
        memset(fr.arkit, 0, sizeof fr.arkit);
        fr.arkit[face_arkit_find("jawOpen")] = 0.6f;
        fr.arkit[face_arkit_find("mouthClose")] = 0.6f;
        float j0 = rgm_lid_angle(&s, arm, "Jaw");
        mrt_face_frame(f, &fr, NULL);
        float j1 = rgm_lid_angle(&s, arm, "Jaw");
        fr.arkit[face_arkit_find("mouthClose")] = 0.0f;
        mrt_face_frame(f, &fr, NULL);
        float j2 = rgm_lid_angle(&s, arm, "Jaw");
        printf("    mandíbula: repouso %.1f°, aberta %.1f°, aberta com os lábios fechados %.1f°\n", j0, j2, j1);
        CHECK(j0 - j2 > 12.0f && fabsf(j1 - j0) < 3.0f, "boca fechada com a mandíbula aberta: o Foxy fica de boca fechada");
        mrt_face_free(f);
    }
    // a character with lips keeps its own: no route onto the jaw
    MrtProfile q;
    mrt_profile_default(&q);
    q.map_count = 2;
    memset(q.map, 0, 2 * sizeof q.map[0]);
    q.map[0].src = face_arkit_find("jawOpen"), q.map[0].kind = MRT_FT_BONE_ROT, q.map[0].amount = 25.0f, q.map[0].on = true;
    snprintf(q.map[0].target, sizeof q.map[0].target, "%s", "Jaw");
    q.map[1].src = face_arkit_find("mouthClose"), q.map[1].kind = MRT_FT_KEY, q.map[1].amount = 1.0f, q.map[1].on = true;
    snprintf(q.map[1].target, sizeof q.map[1].target, "%s", "LabiosFecha");
    CHECK(mrt_face_fill_missing(&q) == 0 && q.map_count == 2, "com lábios nada é redistribuído para a mandíbula");
    scene_clear(&s);
}

// --- The rig's own limits (pose_limits.h): a bone kept inside its Limit Rotation / Location, the one under it making
// up for it, and the face map clamped on a jaw that opens only so far ------------------------------------------------------
static void test_rgm_limits(void) {
    printf("Limites do rig (Limit Rotation / Location) respeitados no retarget\n");
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    int o = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
    CHECK(a != NULL, "armature");
    if (!a) {
        scene_clear(&s);
        return;
    }
    a->bone_count = 0;
    int b0 = armature_add_bone(a, "Pai", v3(0, 0, 0), v3(0, 0, 1));
    int b1 = armature_add_bone(a, "Filho", v3(0, 0, 1), v3(0, 0, 2));
    armature_set_bone_parent(a, b1, b0, true);
    int c = bone_constraint_add(&a->bones[b0], CON_LIMIT_ROTATION);
    a->bones[b0].cons[c].axis[0] = true, a->bones[b0].cons[c].min[0] = TL_DEG2RAD(-10.0f), a->bones[b0].cons[c].max[0] = TL_DEG2RAD(10.0f);
    int l = bone_constraint_add(&a->bones[b1], CON_LIMIT_LOCATION);
    a->bones[b1].cons[l].axis[2] = true, a->bones[b1].cons[l].min[2] = -0.05f, a->bones[b1].cons[l].max[2] = 0.05f;
    armature_update(a);
    // the parent asked for 40 degrees about X, the child for its own 20 more: the parent stops at 10, the child turns
    // 50 (its orientation in the armature stays 60); the child's location past its limit comes back to 0.05
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(40.0f), a->bones[b0].quat);
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(20.0f), a->bones[b1].quat);
    a->bones[b1].loc = v3(0, 0, 0.3f);
    armature_update_fk(a, NULL);
    vec3 want = v3_norm(v3_sub(bone_pose_tail(&a->bones[b1]), bone_pose_head(&a->bones[b1])));
    CHECK(pose_limit_has(a, b0) && pose_limit_has(a, b1), "os dois ossos com limite local");
    int n = pose_limits_apply(a);
    float qa = TL_RAD2DEG(2.0f * acosf(fminf(1.0f, fabsf(a->bones[b0].quat[0]))));
    vec3 got = v3_norm(v3_sub(bone_pose_tail(&a->bones[b1]), bone_pose_head(&a->bones[b1])));
    float off = TL_RAD2DEG(acosf(fminf(1.0f, v3_dot(want, got))));
    printf("    %d ossos cortados; pai %.1f°, filho fora da direção pedida %.2f°, posição do filho %.3f\n", n, qa, off, a->bones[b1].loc.z);
    CHECK(n == 2 && fabsf(qa - 10.0f) < 0.05f, "o pai para no limite (10°)");
    CHECK(off < 0.05f, "o filho compensa: aponta para onde o retarget pediu");
    CHECK(fabsf(a->bones[b1].loc.z - 0.05f) < 1e-5f, "a posição do filho volta ao limite");
    // inside the limits nothing changes
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(5.0f), a->bones[b0].quat);
    a->bones[b1].loc = v3(0, 0, 0.01f);
    CHECK(pose_limits_apply(a) == 0, "dentro dos limites nada é cortado");
    // influence 0.5: half of the way
    a->bones[b0].cons[c].influence = 0.5f;
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(30.0f), a->bones[b0].quat);
    pose_limit_bone(a, b0);
    qa = TL_RAD2DEG(2.0f * acosf(fminf(1.0f, fabsf(a->bones[b0].quat[0]))));
    CHECK(fabsf(qa - 20.0f) < 0.05f, "influência 0,5: metade do caminho (%.1f°)", qa);
    scene_clear(&s);
    // the face: the Foxy's jaw with a Limit Rotation of 10 degrees opens no more than that
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    int mesh = -1;
    int arm = rgf_character(&s, "FoxyLim", 0.0f, k_partial_keys, 3, k_partial_bones, (int)(sizeof k_partial_bones / sizeof k_partial_bones[0]), &mesh);
    a = arm >= 0 ? object_armature(&s, &s.objects[arm]) : NULL;
    int jb = a ? armature_find_bone(a, "Jaw") : -1;
    CHECK(jb >= 0, "Foxy sintético com mandíbula");
    if (jb >= 0) {
        int k = bone_constraint_add(&a->bones[jb], CON_LIMIT_ROTATION);
        a->bones[jb].cons[k].axis[0] = true, a->bones[jb].cons[k].min[0] = TL_DEG2RAD(-10.0f), a->bones[jb].cons[k].max[0] = TL_DEG2RAD(10.0f);
        MrtFaceInfo fi;
        mrt_face_detect(&s, arm, &fi);
        MrtProfile p;
        mrt_profile_default(&p);
        mrt_face_auto_map(&s, &fi, &p);
        p.face_mode = MRT_FMODE_MAP;
        char err[128];
        MrtFace* f = mrt_face_new(&s, &fi, &p, err, sizeof err);
        if (f) {
            static MfFrame fr;
            memset(&fr, 0, sizeof fr);
            fr.ok = true;
            fr.arkit[face_arkit_find("jawOpen")] = 1.0f;
            mrt_face_frame(f, &fr, NULL);
            float ja = TL_RAD2DEG(2.0f * acosf(fminf(1.0f, fabsf(a->bones[jb].quat[0]))));
            printf("    mandíbula com jawOpen 1 (25° no mapa, limite 10°): %.1f°\n", ja);
            CHECK(fabsf(ja - 10.0f) < 0.1f, "o mapa do rosto respeita o Limit Rotation da mandíbula");
            mrt_face_free(f);
        } else CHECK(false, "rosto criado: %s", err);
    }
    scene_clear(&s);
}

static void test_rg_face_modular_all(void) {
    test_rgm_limits();
    test_rgm_partial();
    test_rgm_names();
    test_rgm_studio_keys();
    test_rgm_panel();
    test_rgm_own();
    test_rgm_profile();
}
