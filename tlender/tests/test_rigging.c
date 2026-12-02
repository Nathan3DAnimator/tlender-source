// Rigging tests (included by test_core.c after test_autorig.c; `tlender_tests rigging` runs only these): the rig panel's
// layout of bone collections (order, rows, side by side, rename, solo, select, the generated rig's layout, kept through a
// regenerate, .tlend v73 and the .blend's rigify_ui_row), the auto-rig's face modules (blink along the eye's sphere, the
// lips following the jaw, zip and sticky lips, skin chains, lids following the eye), the face markers fitting the
// guides, the ARKit shape keys with drivers, correctives, face weights split at the mouth and the lids, Mirror Vertex
// Groups, the face controls board and the Rigging workspace.
#include "blend_export.h"
#include "blend_import.h"
#include "face_rig.h"
#include "rig_panel.h"
#include "workspace.h"

static Armature* rg_arm(Scene* s, int obj) { return object_armature(s, &s->objects[obj]); }

static vec3 rg_head(const Armature* a, const char* name) {
    int b = armature_find_bone(a, name);
    return b >= 0 ? v3(a->bones[b].pose.m[12], a->bones[b].pose.m[13], a->bones[b].pose.m[14]) : v3(1e9f, 1e9f, 1e9f);
}

static int rg_coll(const Armature* a, const char* name) {
    for (int i = 0; i < a->collection_count; i++)
        if (strcmp(a->collections[i].name, name) == 0) return i;
    return -1;
}

// The reading order as names ("A B | C"), for the checks.
static void rg_layout_text(const Armature* a, char* out, size_t cap) {
    RigPanelLayout L;
    rig_panel_layout(a, &L);
    out[0] = '\0';
    for (int r = 0; r < L.rows; r++) {
        if (r) strncat(out, " | ", cap - strlen(out) - 1);
        for (int k = L.row_start[r]; k < L.row_start[r + 1]; k++) {
            if (k > L.row_start[r]) strncat(out, " ", cap - strlen(out) - 1);
            strncat(out, a->collections[L.items[k]].name, cap - strlen(out) - 1);
        }
    }
}

static void test_rig_panel_layout(void) {
    printf("rigging: painel de rig\n");
    Armature a;
    armature_init(&a);
    const char* names[5] = { "A", "B", "C", "D", "E" };
    for (int i = 0; i < 5; i++) armature_collection_add(&a, names[i]);
    for (int i = 0; i < 4; i++) armature_add_bone(&a, "b", v3(0, 0, (float)i), v3(0, 0, (float)i + 1));
    a.bones[0].collections = 1u << 0; // b in A
    a.bones[1].collections = 1u << 2; // in C
    a.bones[2].collections = (1u << 2) | (1u << 4);
    char t[256];
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "A | B | C | D | E") == 0, "uma linha por coleção nova (%s)", t);
    CHECK(rig_panel_set_beside(&a, rg_coll(&a, "B"), true), "B ao lado de A");
    CHECK(rig_panel_set_beside(&a, rg_coll(&a, "D"), true), "D ao lado de C");
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "A B | C D | E") == 0, "lado a lado (%s)", t);
    CHECK(rig_panel_is_beside(&a, rg_coll(&a, "B")) && !rig_panel_is_beside(&a, rg_coll(&a, "C")), "ao lado: a 2ª da linha");
    rig_panel_move(&a, rg_coll(&a, "D"), 1); // D and E trade places across rows
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "A B | C E | D") == 0, "mover para a frente entre linhas (%s)", t);
    rig_panel_move(&a, rg_coll(&a, "B"), -1);
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "B A | C E | D") == 0, "mover para trás na linha (%s)", t);
    rig_panel_move_row(&a, rg_coll(&a, "D"), -1);
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "B A | D | C E") == 0, "a linha para cima (%s)", t);
    rig_panel_set_beside(&a, rg_coll(&a, "E"), false);
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "B A | D | C | E") == 0, "começar uma linha (%s)", t);
    rig_panel_set_shown(&a, rg_coll(&a, "D"), false);
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "B A | C | E") == 0, "fora do painel (%s)", t);
    rig_panel_set_shown(&a, rg_coll(&a, "D"), true);
    rg_layout_text(&a, t, sizeof t);
    CHECK(strcmp(t, "B A | C | E | D") == 0, "de volta no fim (%s)", t);
    // the bones' bits followed every permutation
    int cA = rg_coll(&a, "A"), cC = rg_coll(&a, "C"), cE = rg_coll(&a, "E");
    CHECK(a.bones[0].collections == (1u << cA) && a.bones[1].collections == (1u << cC) &&
              a.bones[2].collections == ((1u << cC) | (1u << cE)),
          "os ossos seguem as coleções (%x %x %x)", a.bones[0].collections, a.bones[1].collections, a.bones[2].collections);
    // rename, solo, select
    CHECK(armature_collection_rename(&a, cA, "C") && strcmp(a.collections[cA].name, "C.001") == 0, "renomear com nome único");
    CHECK(!armature_collection_rename(&a, cA, "  "), "nome vazio recusado");
    rig_panel_solo(&a, cC);
    int vis = 0;
    for (int i = 0; i < a.collection_count; i++) vis += a.collections[i].visible;
    CHECK(vis == 1 && a.collections[cC].visible, "isolar: só uma visível");
    rig_panel_solo(&a, cC);
    vis = 0;
    for (int i = 0; i < a.collection_count; i++) vis += a.collections[i].visible;
    CHECK(vis == 5, "isolar de novo: todas visíveis");
    int sel = rig_panel_select(&a, cC, false);
    CHECK(sel == 2 && a.bones[1].select && a.bones[2].select && !a.bones[0].select, "selecionar os ossos da coleção (%d)", sel);
    armature_free(&a);
}

static void test_rig_panel_generated(void) {
    printf("rigging: painel de rig do rig gerado\n");
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN, &meta, &rep);
    CHECK(rig >= 0, "gerar o humano");
    if (rig < 0) return;
    Armature* a = rg_arm(&s, rig);
    int def = rg_coll(a, "DEF"), mch = rg_coll(a, "MCH");
    CHECK(def >= 0 && !a->collections[def].panel_show && mch >= 0 && !a->collections[mch].panel_show,
          "DEF e MCH fora do painel");
    int armL = -1, armR = -1;
    for (int i = 0; i < a->collection_count; i++) {
        if (strstr(a->collections[i].name, ".L (IK)")) armL = i;
        (void)0;
    }
    if (armL >= 0) { // its twin
        char tw[TL_BONE_NAME_LEN];
        snprintf(tw, sizeof tw, "%s", a->collections[armL].name);
        char* p = strstr(tw, ".L (IK)");
        if (p) p[1] = 'R';
        armR = rg_coll(a, tw);
    }
    int rl = -1, rr = -2, pl = -1, pr = -1;
    if (armL >= 0) rig_panel_find(a, armL, &rl, &pl);
    if (armR >= 0) rig_panel_find(a, armR, &rr, &pr);
    if (!(rl == rr)) {
        char dbg[2048];
        rg_layout_text(a, dbg, sizeof dbg);
        printf("    layout: %s\n", dbg);
    }
    CHECK(armL >= 0 && armR >= 0 && rl == rr && pl + 1 == pr, "o .L ao lado do .R na mesma linha (%d %d)", rl, rr);
    RigPanelLayout L;
    rig_panel_layout(a, &L);
    bool root_last = false;
    for (int k = L.row_start[L.rows - 1]; k < L.count; k++)
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].rig_kind == RK_ROOT && (a->bones[b].collections & (1u << L.items[k]))) root_last = true;
    CHECK(root_last, "a raiz na última linha");
    // the rigger's layout survives a regenerate (with a module changed)
    rig_panel_move_row(a, L.items[L.row_start[L.rows - 1]], -1);
    char before[1024], after[1024];
    rg_layout_text(a, before, sizeof before);
    Armature* ma = rg_arm(&s, meta);
    ma->bones[armature_find_bone(ma, "f_index.01.L")].rigmod.flags ^= RMF_IK;
    autorig_generate(&s, meta, &rep);
    a = rg_arm(&s, rig);
    rg_layout_text(a, after, sizeof after);
    CHECK(strcmp(before, after) == 0, "regenerar mantém o layout do painel");
    // .tlend v73
    const char* path = "tlender_test_rigpanel.tlend";
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    static Scene l;
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir: %s", err);
    rg_layout_text(rg_arm(&l, rig), after, sizeof after);
    CHECK(strcmp(before, after) == 0, ".tlend v73: o layout volta (%s)", after);
    scene_clear(&l);
    // a file without the bcp lines (before v73): every collection shown, one row each
    FILE* f = fopen(path, "rb");
    char* text = NULL;
    long size = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)size + 1);
        if (text) text[fread(text, 1, (size_t)size, f)] = '\0';
        fclose(f);
    }
    if (text) {
        FILE* o = fopen(path, "wb");
        for (char* line = text; o && *line;) {
            char* nl = strchr(line, '\n');
            size_t n = nl ? (size_t)(nl - line + 1) : strlen(line);
            if (strncmp(line, "bcp ", 4) != 0) fwrite(line, 1, n, o);
            line += n;
        }
        if (o) fclose(o);
        free(text);
        CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir sem as linhas bcp: %s", err);
        Armature* la = rg_arm(&l, rig);
        int shown = 0;
        for (int i = 0; i < la->collection_count; i++) shown += la->collections[i].panel_show;
        RigPanelLayout L2;
        rig_panel_layout(la, &L2);
        CHECK(shown == la->collection_count && L2.rows == la->collection_count, "sem as linhas: todas, uma por linha");
        scene_clear(&l);
    }
    tl_remove_file(path);
    // .blend: Rigify's rigify_ui_row
    for (int vi = 0; vi < 2; vi++) {
        int version = vi ? 501 : 400;
        char bpath[64];
        snprintf(bpath, sizeof bpath, "tlender_test_rigpanel_%d.blend", version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = version;
        BlendExportReport brep;
        bool ok = blend_export_file(&s, bpath, &eo, &brep, err, sizeof err);
        CHECK(ok, ".blend %d: exportar: %s", version, err);
        if (!ok) continue;
        scene_init_empty(&l);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        ok = blend_import_file(&l, bpath, &io, &imp, err, sizeof err);
        CHECK(ok, ".blend %d: importar: %s", version, err);
        tl_remove_file(bpath);
        if (!ok) continue;
        blend_import_free(&imp);
        int ri = -1;
        for (int i = 0; i < l.object_count; i++)
            if (strcmp(l.objects[i].name, s.objects[rig].name) == 0) ri = i;
        if (ri >= 0) {
            rg_layout_text(rg_arm(&l, ri), after, sizeof after);
            CHECK(strcmp(before, after) == 0, ".blend %d: rigify_ui_row ida e volta", version);
        } else {
            CHECK(false, ".blend %d: o rig sumiu", version);
        }
        scene_clear(&l);
    }
    scene_clear(&s);
}

// An armature-space offset as the bone's local location (its parents at rest).
static vec3 rg_to_local(const Bone* b, vec3 d) {
    const float* r = b->rest.m;
    return v3(r[0] * d.x + r[1] * d.y + r[2] * d.z, r[4] * d.x + r[5] * d.y + r[6] * d.z, r[8] * d.x + r[9] * d.y + r[10] * d.z);
}

static float rg_dist(vec3 a, vec3 b) { return v3_len(v3_sub(a, b)); }

static void rg_eval(Scene* s) {
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void rg_prop(Scene* s, int obj, const char* bone, const char* prop, float v) {
    int p = rig_prop_find(s, obj, bone, prop);
    CHECK(p >= 0, "propriedade %s > %s", bone, prop);
    if (p >= 0) s->rig.props[p].value = v;
}

static void rg_rot_world(Armature* a, const char* bone, vec3 axis, float angle) {
    int b = armature_find_bone(a, bone);
    if (b < 0) return;
    Bone* x = &a->bones[b];
    float q[4], ql[4];
    quat_from_axis_angle(v3_norm(axis), angle, q);
    mat4 R = x->rest;
    R.m[12] = R.m[13] = R.m[14] = 0.0f;
    mat4 Rt = R;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) Rt.m[i * 4 + j] = R.m[j * 4 + i];
    quat_from_mat4(mat4_mul(Rt, mat4_mul(mat4_from_quat(q), R)), ql);
    memcpy(x->quat, ql, sizeof ql);
}

static void test_face_modules(void) {
    printf("rigging: módulos do rosto\n");
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN_FACE, &meta, &rep);
    CHECK(rig >= 0, "gerar o humano com rosto (%s)", rep.error);
    if (rig < 0) return;
    printf("  humano com rosto: %d ossos (%d controles, %d DEF, %d MCH), %d drivers, %.1f ms\n", rep.bones, rep.ctrl, rep.def,
           rep.mch, rep.drivers, rep.ms);
    if (getenv("TLENDER_FACE_PROFILE")) { // how long the rig takes to evaluate, serial and parallel
        for (int mode = 1; mode <= 2; mode++) {
            rig_set_parallel(&s, mode);
            for (int k = 0; k < 3; k++) {
                rig_mark_dirty(&s);
                double t0 = tl_time_seconds();
                scene_update_world(&s);
                printf("    avaliar o rig (%s): %.2f ms\n", mode == 1 ? "serial" : "paralelo", (tl_time_seconds() - t0) * 1000.0);
            }
        }
        rig_set_parallel(&s, RIG_PARALLEL_AUTO);
    }
    Armature* a = rg_arm(&s, rig);
    const char* must[] = { "jaw", "DEF-jaw", "lips", "lip.T", "lip.B", "lip_corner.L", "lip_corner.R", "lid.T.L", "lid.B.R",
                           "brow_master.L", "brow_master.R", "cheek_master.L", "nose_tip", "tongue", "DEF-lip.T.001.R",
                           "DEF-lid.B.003.L", "MCH-lid_follow.R", "lid_in.R", "lid_out.L" };
    int miss = 0;
    for (int i = 0; i < (int)(sizeof must / sizeof must[0]); i++)
        if (armature_find_bone(a, must[i]) < 0) {
            miss++;
            printf("    falta %s\n", must[i]);
        }
    CHECK(miss == 0, "os ossos do rosto existem (%d faltando)", miss);
    rg_eval(&s);
    vec3 E = rg_head(a, "DEF-eye.L");
    vec3 t0 = rg_head(a, "lid.T_tweak.002.L"), b0 = rg_head(a, "lid.B_tweak.002.L");
    float rt = rg_dist(t0, E), gap0 = rg_dist(t0, b0);
    // blink: the lids meet, each point stays on its sphere
    rg_prop(&s, rig, "lid.T.L", "Blink", 1.0f);
    rg_eval(&s);
    vec3 t1 = rg_head(a, "lid.T_tweak.002.L"), b1 = rg_head(a, "lid.B_tweak.002.L");
    CHECK(rg_dist(t1, b1) < 0.25f * gap0, "piscar: as pálpebras se encontram (%.4f de %.4f)", rg_dist(t1, b1), gap0);
    CHECK(fabsf(rg_dist(t1, E) - rt) < 1e-4f, "piscar: a pálpebra fica na esfera do olho (%.6f)", rg_dist(t1, E) - rt);
    CHECK(t1.z < t0.z, "piscar: a de cima desce");
    rg_prop(&s, rig, "lid.T.L", "Blink", 0.0f);
    rg_prop(&s, rig, "lid.T.R", "Blink", 1.0f); // the right one (mirrored drivers)
    rg_eval(&s);
    vec3 tr = rg_head(a, "lid.T_tweak.002.R"), br = rg_head(a, "lid.B_tweak.002.R");
    CHECK(rg_dist(tr, br) < 0.25f * gap0 && rg_dist(rg_head(a, "lid.T_tweak.002.L"), t0) < 1e-5f, "piscar o direito: só ele");
    rg_prop(&s, rig, "lid.T.R", "Blink", 0.0f);
    // the jaw opens the lower lip; the corners follow half way; the upper lip stays
    vec3 lt0 = rg_head(a, "lip.T"), lb0 = rg_head(a, "lip.B"), lc0 = rg_head(a, "lip_corner.L");
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.35f);
    rg_eval(&s);
    vec3 lt1 = rg_head(a, "lip.T"), lb1 = rg_head(a, "lip.B"), lc1 = rg_head(a, "lip_corner.L");
    float down_b = lb0.z - lb1.z, down_c = lc0.z - lc1.z;
    CHECK(rg_dist(lt0, lt1) < 1e-5f && down_b > 0.01f, "mandíbula: o lábio de baixo desce, o de cima fica (%.4f)", down_b);
    CHECK(down_c > 0.3f * down_b && down_c < 0.7f * down_b, "mandíbula: os cantos seguem a metade (%.2f)", down_c / down_b);
    // zip seals the middle points (jaw open)
    vec3 zt0 = rg_head(a, "lip.T.001.L"), zb0 = rg_head(a, "lip.B.001.L");
    rg_prop(&s, rig, "lip_corner.L", "Zip", 1.0f);
    rg_eval(&s);
    vec3 zt1 = rg_head(a, "lip.T.001.L"), zb1 = rg_head(a, "lip.B.001.L");
    CHECK(rg_dist(zt1, zb1) < 0.2f * rg_dist(zt0, zb0), "zíper: os lábios se fecham (%.4f de %.4f)", rg_dist(zt1, zb1),
          rg_dist(zt0, zb0));
    CHECK(rg_dist(rg_head(a, "lip.T.001.R"), rg_head(a, "lip.B.001.R")) > 0.5f * rg_dist(zt0, zb0), "zíper: só o lado esquerdo");
    rg_prop(&s, rig, "lip_corner.L", "Zip", 0.0f);
    // sticky: sealed with the jaw a little open, released when it opens wide
    rg_prop(&s, rig, "lips", "Sticky", 1.0f);
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.03f);
    rg_eval(&s);
    float near_sealed = rg_dist(rg_head(a, "lip.T.001.L"), rg_head(a, "lip.B.001.L"));
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.6f);
    rg_eval(&s);
    float wide = rg_dist(rg_head(a, "lip.T.001.L"), rg_head(a, "lip.B.001.L"));
    CHECK(near_sealed < 0.004f && wide > 0.01f, "lábios grudentos: grudam e soltam (%.4f, %.4f)", near_sealed, wide);
    rg_prop(&s, rig, "lips", "Sticky", 0.0f);
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.0f);
    // the brow master moves its tweaks (the far ends less)
    int bm = armature_find_bone(a, "brow_master.L");
    vec3 bi0 = rg_head(a, "brow.L"), bmid0 = rg_head(a, "brow.001.L");
    if (bm >= 0) {
        a->bones[bm].loc = v3(0, 0, 0);
        a->bones[bm].loc = rg_to_local(&a->bones[bm], v3(0, 0, 0.01f));
    }
    rg_eval(&s);
    float dmid = rg_head(a, "brow.001.L").z - bmid0.z, dend = rg_head(a, "brow.L").z - bi0.z;
    CHECK(dmid > 0.009f && dend > 0.002f && dend < dmid, "sobrancelha: o mestre leva os ajustes (%.4f, %.4f)", dmid, dend);
    if (bm >= 0) a->bones[bm].loc = v3(0, 0, 0);
    // the lids follow the eye (Follow 1): the eye target up, the upper lid up
    rg_prop(&s, rig, "lid.T.L", "Follow", 1.0f);
    int et = armature_find_bone(a, "eye_target.L");
    vec3 lid0 = rg_head(a, "lid.T.L");
    if (et >= 0) a->bones[et].loc = rg_to_local(&a->bones[et], v3(0, 0, 0.1f));
    rg_eval(&s);
    CHECK(rg_head(a, "lid.T.L").z > lid0.z + 1e-4f, "as pálpebras seguem o olho");
    if (et >= 0) a->bones[et].loc = v3(0, 0, 0);
    rg_prop(&s, rig, "lid.T.L", "Follow", 0.25f);
    scene_clear(&s);
}

// The template's markers moved by a known similarity: the fitted guides are the template's moved the same way.
static void test_face_landmarks(void) {
    printf("rigging: marcadores do rosto\n");
    static Scene s;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_FACE, v3(0, 0, 0));
    Armature* a = rg_arm(&s, meta);
    vec3 lm[FL_COUNT];
    CHECK(face_landmarks_from_guides(a, lm), "os marcadores das guias");
    Armature orig;
    armature_init(&orig);
    armature_copy(&orig, a);
    float k = 1.15f;
    vec3 shift = v3(0.0f, 0.03f, -0.12f);
    vec3 moved[FL_COUNT];
    for (int i = 0; i < FL_COUNT; i++) moved[i] = v3_add(v3_scale(lm[i], k), shift);
    int n = face_fit_guides(a, moved);
    CHECK(n > 20, "ajustar as guias (%d ossos)", n);
    float worst = 0.0f;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* x = &a->bones[b];
        int o = armature_find_bone(&orig, x->name);
        if (o < 0 || strcmp(x->name, "head") == 0) continue;
        if (strncmp(x->name, "lid", 3) && strncmp(x->name, "lip", 3) && strncmp(x->name, "brow", 4) &&
            strncmp(x->name, "nose", 4) && strncmp(x->name, "cheek", 5) && strncmp(x->name, "jaw", 3))
            continue;
        vec3 want = v3_add(v3_scale(orig.bones[o].head, k), shift);
        worst = fmaxf(worst, rg_dist(x->head, want));
    }
    CHECK(worst < 1e-3f, "as guias seguem os marcadores (pior %.5f m)", worst);
    // a marker alone moves its guides (the warp is exact there) and the right side mirrors
    moved[FL_CHIN] = v3_add(moved[FL_CHIN], v3(0, 0, -0.01f));
    moved[FL_MOUTH_CORNER] = v3_add(moved[FL_MOUTH_CORNER], v3(0.004f, 0, 0));
    face_fit_guides(a, moved);
    vec3 got[FL_COUNT];
    face_landmarks_from_guides(a, got);
    CHECK(rg_dist(got[FL_CHIN], moved[FL_CHIN]) < 1e-4f && rg_dist(got[FL_MOUTH_CORNER], moved[FL_MOUTH_CORNER]) < 1e-4f,
          "exato nos marcadores (%.6f, %.6f)", rg_dist(got[FL_CHIN], moved[FL_CHIN]),
          rg_dist(got[FL_MOUTH_CORNER], moved[FL_MOUTH_CORNER]));
    int l = armature_find_bone(a, "lip.T.001.L"), r = armature_find_bone(a, "lip.T.001.R");
    CHECK(l >= 0 && r >= 0 && rg_dist(a->bones[r].head, v3(-a->bones[l].head.x, a->bones[l].head.y, a->bones[l].head.z)) < 1e-6f,
          "o lado direito é o espelho");
    // the eye's center from a click on the lid
    vec3 c = face_eye_center_from_surface(v3(0.03f, -0.088f, 1.70f), v3(0, 1, 0), v3(0.02f, -0.08f, 1.70f), v3(0.045f, -0.08f, 1.70f));
    CHECK(fabsf(c.y - (-0.088f + 0.5f * 0.025f * 0.95f)) < 1e-5f, "centro do olho atrás do clique");
    // the generated rig still rests (no movement)
    AutoRigReport rep;
    int rig = autorig_generate(&s, meta, &rep);
    CHECK(rig >= 0 && rep.warnings == 0, "gerar depois de ajustar (%d avisos)", rep.warnings);
    armature_free(&orig);
    // snap: a sphere under the lips pulls the skin joints onto it
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    mesh_build_primitive(m, PRIM_UV_SPHERE);
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = v3_add(v3_scale(m->co[v], 0.12f), v3(0, 0.0f, 1.66f * k - 0.12f));
    mesh_rebuild(m);
    a = rg_arm(&s, meta);
    int snapped = face_snap_guides(a, mat4_identity(), m, mat4_identity(), 0.05f);
    CHECK(snapped > 0, "grudar as guias na superfície (%d)", snapped);
    scene_clear(&s);
}

// A face of points: a grid in front of the rig's face, weighted to the head; returns the mesh object.
static int rg_face_mesh(Scene* s, int rig, int nx, int nz) {
    Armature* a = rg_arm(s, rig);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    float x0 = -0.08f, x1 = 0.08f, z0 = 1.58f, z1 = 1.76f;
    for (int iz = 0; iz < nz; iz++)
        for (int ix = 0; ix < nx; ix++) {
            float x = x0 + (x1 - x0) * (float)ix / (float)(nx - 1), z = z0 + (z1 - z0) * (float)iz / (float)(nz - 1);
            mesh_add_vert(m, v3(x, -0.1f + 0.4f * x * x, z));
        }
    for (int iz = 0; iz + 1 < nz; iz++)
        for (int ix = 0; ix + 1 < nx; ix++) {
            uint32_t q[4] = { (uint32_t)(iz * nx + ix), (uint32_t)(iz * nx + ix + 1), (uint32_t)((iz + 1) * nx + ix + 1),
                              (uint32_t)((iz + 1) * nx + ix) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    m->refcount = 1;
    int head = -1;
    for (int b = 0; b < a->bone_count; b++)
        if (strcmp(a->bones[b].name, "DEF-head") == 0) head = b;
    int g = mesh_vgroup_add(m, head >= 0 ? a->bones[head].name : "DEF-head");
    for (uint32_t v = 0; v < m->vert_count; v++) m->vgroups[g].w[v] = 1.0f;
    m->weight_revision++;
    Object* o = scene_new_object(s, OBJ_MESH, "Face", v3(0, 0, 0));
    o->mesh = mi;
    o->deform_modifier = true;
    o->deform_armature = rig;
    return s->object_count - 1;
}

static void test_face_weights_keys(void) {
    printf("rigging: pesos do rosto, shape keys ARKit, corretivas\n");
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN_FACE, &meta, &rep);
    if (rig < 0) return;
    int face = rg_face_mesh(&s, rig, 81, 91);
    Mesh* m = &s.meshes[s.objects[face].mesh];
    Armature* a = rg_arm(&s, rig);
    FaceWeightReport wr;
    int nb = face_weights(a, mat4_identity(), m, &wr);
    CHECK(nb > 20 && wr.verts > 100, "pesos do rosto (%d ossos, %u vértices)", nb, wr.verts);
    CHECK(wr.split_lips > 0 && wr.split_lids > 0, "a costura separa lábios e pálpebras (%u, %u)", wr.split_lips, wr.split_lids);
    // above the mouth's seam: no lower lip / jaw weight; below: no upper lip; every weight sums to 1
    vec3 lt = rg_head(a, "lip.T"), lb = rg_head(a, "lip.B");
    float seam_z = 0.5f * (lt.z + lb.z);
    int bad = 0, sums = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        float total = 0.0f;
        for (int g = 0; g < m->vgroup_count; g++) total += m->vgroups[g].w[v];
        if (fabsf(total - 1.0f) > 1e-3f) sums++;
        if (fabsf(p.x) > 0.012f || fabsf(p.z - seam_z) > 0.012f) continue;
        for (int g = 0; g < m->vgroup_count; g++) {
            const char* gn = m->vgroups[g].name;
            float w = m->vgroups[g].w[v];
            if (w <= 0.0f) continue;
            bool lower = strncmp(gn, "DEF-lip.B", 9) == 0 || strcmp(gn, "DEF-jaw") == 0;
            bool upper = strncmp(gn, "DEF-lip.T", 9) == 0;
            if (p.z > seam_z + 0.0015f && lower) bad++;
            if (p.z < seam_z - 0.0015f && upper) bad++;
        }
    }
    CHECK(bad == 0, "nenhum peso do outro lábio do outro lado da costura (%d)", bad);
    CHECK(sums == 0, "os pesos somam 1 (%d vértices não)", sums);
    // Mirror Vertex Groups: the right side takes the left's
    int gl = mesh_vgroup_find(m, "DEF-lip.T.001.L"), gr = mesh_vgroup_find(m, "DEF-lip.T.001.R");
    for (uint32_t v = 0; gr >= 0 && v < m->vert_count; v++) m->vgroups[gr].w[v] = 0.0f;
    uint32_t mirrored = mesh_vgroups_mirror(m, true, 1e-4f);
    int mismatch = 0;
    for (uint32_t v = 0; gl >= 0 && gr >= 0 && v < m->vert_count; v++) {
        if (m->co[v].x <= 1e-4f) continue;
        vec3 q = v3(-m->co[v].x, m->co[v].y, m->co[v].z);
        for (uint32_t u = 0; u < m->vert_count; u++)
            if (rg_dist(m->co[u], q) < 1e-5f && fabsf(m->vgroups[gr].w[u] - m->vgroups[gl].w[v]) > 1e-6f) mismatch++;
    }
    CHECK(mirrored > 1000 && mismatch == 0, "espelhar grupos de vértices (%u, %d diferentes)", mirrored, mismatch);
    // ARKit keys
    FaceBakeReport br;
    int keys = face_bake_arkit(&s, face, rig, true, &br);
    m = &s.meshes[s.objects[face].mesh];
    CHECK(keys == FACE_ARKIT_COUNT && br.skipped == 0, "as 52 shape keys ARKit (%d, %d sem controles)", keys, br.skipped);
    int moving = 0;
    for (int i = 0; i < FACE_ARKIT_COUNT; i++) {
        int k = shapekey_find(m, face_arkit_name(i));
        if (k >= 0 && m->sk->keys[k].n > 0 && m->sk->keys[k].value == 0.0f) moving++;
    }
    CHECK(moving >= 48, "as shape keys movem a malha e começam em 0 (%d)", moving);
    // eyeBlinkLeft moves the left eye only
    int kb = shapekey_find(m, "eyeBlinkLeft");
    int left = 0, right = 0;
    for (uint32_t i = 0; kb >= 0 && i < m->sk->keys[kb].n; i++) {
        vec3 p = m->co[m->sk->keys[kb].vi[i]];
        if (v3_len(m->sk->keys[kb].d[i]) < 1e-5f) continue;
        if (p.x > 0) left++;
        else right++;
    }
    CHECK(left > 0 && right == 0, "eyeBlinkLeft: só o olho esquerdo (%d, %d)", left, right);
    // the driver: the property at 1 gives the key's shape
    rg_prop(&s, face, "", "jawOpen", 1.0f);
    // the rig at rest, so only the key moves the mesh
    rg_eval(&s);
    int kj = shapekey_find(m, "jawOpen");
    CHECK(kj >= 0 && fabsf(m->sk->keys[kj].value - 1.0f) < 1e-6f, "driver: a propriedade dirige a shape key");
    rg_prop(&s, face, "", "jawOpen", 0.0f);
    // a corrective driven by the jaw
    // the jaw opens about the world X: its local X may point the other way
    int jb = armature_find_bone(a, "jaw");
    float jsign = jb >= 0 && a->bones[jb].rest.m[0] < 0.0f ? -1.0f : 1.0f;
    int kc = face_corrective_add(&s, face, rig, "jaw", 0, 0.35f * jsign);
    CHECK(kc >= 0, "corretiva da mandíbula");
    a = rg_arm(&s, rig);
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.35f);
    rg_eval(&s);
    m = &s.meshes[s.objects[face].mesh];
    float cv = kc >= 0 ? m->sk->keys[kc].value : -1.0f;
    rg_rot_world(a, "jaw", v3(1, 0, 0), 0.0f);
    rg_eval(&s);
    float c0 = kc >= 0 ? m->sk->keys[kc].value : -1.0f;
    CHECK(fabsf(fabsf(cv) - 1.0f) < 0.05f && fabsf(c0) < 1e-4f, "corretiva: 0 em repouso, 1 no ângulo (%.3f, %.3f)", c0, cv);
    // the face controls board
    FaceGuiItem items[32];
    int n = face_gui_build(a, items, 32);
    CHECK(n >= 16, "o quadro de controles faciais (%d itens)", n);
    int round_bad = 0;
    for (int i = 0; i < n; i++) {
        float x = items[i].kind == FGUI_SLIDER ? 0.6f : 0.5f, y = items[i].kind == FGUI_SLIDER ? 0.0f : -0.3f, gx, gy;
        face_gui_set(&s, rig, &items[i], x, y);
        face_gui_get(&s, rig, &items[i], &gx, &gy);
        if (fabsf(gx - x) > 2e-3f || fabsf(gy - y) > 2e-3f) {
            round_bad++;
            printf("    %s: %.3f %.3f -> %.3f %.3f\n", items[i].label, x, y, gx, gy);
        }
    }
    CHECK(round_bad == 0, "quadro: o controle volta onde foi posto (%d)", round_bad);
    face_pose_reset(&s, rig);
    rg_eval(&s);
    vec3 lb0 = rg_head(a, "lip.B");
    for (int i = 0; i < n; i++)
        if (items[i].mode == FGM_JAW) face_gui_set(&s, rig, &items[i], 0.0f, -1.0f);
    rg_eval(&s);
    CHECK(rg_head(a, "lip.B").z < lb0.z - 0.005f, "quadro: a mandíbula abre a boca");
    face_pose_reset(&s, rig);
    scene_clear(&s);
}

static void test_rigging_workspace(void) {
    printf("rigging: aba Rigging\n");
    const WorkspaceTemplate* t = workspace_template_find(WS_RIGGING);
    CHECK(t && strcmp(t->code, "RIGGING") == 0 && t->default_tab, "a aba Rigging entre as de fábrica");
    if (!t) return;
    Screen sc;
    t->init(&sc, 9000);
    CHECK(screen_first_editor(&sc, ED_FACECTRL) >= 0 && screen_first_editor(&sc, ED_VIEW3D) >= 0 &&
              screen_first_editor(&sc, ED_PROPERTIES) >= 0,
          "a aba tem a vista 3D, os controles faciais e as propriedades");
    CHECK(editor_type_from_code("FACE_CONTROLS") == ED_FACECTRL, "código do editor");
    // meta-rig: add the face to a human
    static Scene s;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    Armature* a = rg_arm(&s, meta);
    CHECK(!metarig_has_face(a), "o humano começa sem rosto");
    int added = metarig_add_face(a);
    CHECK(added > 20 && metarig_has_face(a) && armature_find_bone(a, "lid.T.R") >= 0, "adicionar o rosto (%d ossos)", added);
    AutorigIssue is[16];
    int ni = autorig_validate(a, is, 16);
    CHECK(ni == 0, "o rosto adicionado não tem avisos (%d: %s)", ni, ni ? is[0].text : "");
    CHECK(metarig_add_face(a) == 0, "não adiciona duas vezes");
    scene_clear(&s);
}

// The rigger's face board of an imported rig (relatório #87: "no way to put my rig's face controls on the Face Control"):
// a head control with face controls under it (shown) and a helper (hidden) and a deforming bone; Detect, Add Selected,
// the layout seen from the front, moving by hand, Remove, the board of face_gui_build and the .tlend v89 round trip.
static void test_face_board(void) {
    printf("rigging: o quadro do rosto de um rig importado (detectar, adicionar, remover, arquivo)\n");
    static Scene s, r;
    scene_init_empty(&s);
    int ai = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ai]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "c_head.x");
    a->bones[0].head = v3(0, 0, 1.6f), a->bones[0].tail = v3(0, 0, 1.8f);
    a->bones[0].deform = false;
    static const struct { const char* name; float x, z; bool deform, hidden; } k[] = {
        { "c_eyebrow.l", 0.03f, 1.72f, false, false }, { "c_eyebrow.r", -0.03f, 1.72f, false, false },
        { "c_lips_top.x", 0.0f, 1.64f, false, false }, { "c_jawbone.x", 0.0f, 1.60f, false, false },
        { "mch_eye.l", 0.03f, 1.70f, false, true }, { "jawbone.x", 0.0f, 1.60f, true, false },
    };
    for (int i = 0; i < 6; i++) {
        int b = armature_add_bone(a, k[i].name, v3(k[i].x, -0.08f, k[i].z), v3(k[i].x, -0.1f, k[i].z));
        armature_set_bone_parent(a, b, 0, false);
        a->bones[b].deform = k[i].deform;
    }
    int coll = armature_collection_add(a, "MCH");
    a->collections[coll].visible = false;
    a->bones[armature_find_bone(a, "mch_eye.l")].collections = 1u << coll;
    // a generated-rig-less armature: no board yet
    FaceGuiItem items[TL_FACE_BOARD_MAX];
    CHECK(face_gui_build(a, items, TL_FACE_BOARD_MAX) == 0, "rig importado sem quadro");
    int n = face_board_detect(a);
    CHECK(n == 4 && a->face_board_count == 4, "detectar: os 4 controles visíveis que não deformam sob a cabeça (%d)", n);
    int ib = -1, jb = -1, ir = -1, il = -1;
    for (int i = 0; i < a->face_board_count; i++) {
        const char* bn = a->face_board[i].bone;
        if (!strcmp(bn, "c_lips_top.x")) ib = i;
        if (!strcmp(bn, "c_jawbone.x")) jb = i;
        if (!strcmp(bn, "c_eyebrow.r")) ir = i;
        if (!strcmp(bn, "c_eyebrow.l")) il = i;
    }
    CHECK(ib >= 0 && jb >= 0 && ir >= 0 && il >= 0 && a->face_board[jb].mode == FGM_JAW && !strcmp(a->face_board[ib].label, "lips_top.x"),
          "a mandíbula gira, os rótulos sem o c_");
    CHECK(il >= 0 && ir >= 0 && a->face_board[il].x > a->face_board[ir].x && a->face_board[ir].y < a->face_board[ib].y &&
              a->face_board[ib].y < a->face_board[jb].y,
          "vistos de frente: a sobrancelha .l à direita, as sobrancelhas acima dos lábios, a mandíbula embaixo");
    CHECK(face_board_detect(a) == 0, "detectar de novo não repete");
    // Add Selected: the hidden helper too (the rigger chose it)
    armature_select_all(a, 1, false);
    a->bones[armature_find_bone(a, "mch_eye.l")].select = true;
    CHECK(face_board_add_selected(a) == 1 && a->face_board_count == 5, "adicionar selecionados");
    n = face_gui_build(a, items, TL_FACE_BOARD_MAX);
    CHECK(n == 5 && items[0].kind == FGUI_JOYSTICK && items[0].range > 0.0f, "o quadro vem do rigger (%d itens)", n);
    // moved by hand: the layout keeps it
    a->face_board[ib].x = 0.01f, a->face_board[ib].placed = true;
    face_board_layout(a);
    CHECK(a->face_board[ib].x == 0.01f, "um item movido à mão fica onde está");
    // the file keeps the board
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "face_board_v89.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&r, &v, path, err, sizeof err);
    const Armature* ra = ok ? object_armature_c(&r, &r.objects[ai]) : NULL;
    CHECK(ra && ra->face_board_count == 5 && !strcmp(ra->face_board[ib].bone, "c_lips_top.x") && ra->face_board[ib].placed &&
              ra->face_board[jb].mode == FGM_JAW && fabsf(ra->face_board[ib].x - 0.01f) < 1e-6f,
          "o arquivo v89 guarda o quadro (%s)", err);
    scene_clear(&r);
    tl_remove_file(path);
    // Remove
    for (int i = 0; i < a->face_board_count; i++) a->face_board[i].select = i == jb;
    CHECK(face_board_remove_selected(a) == 1 && a->face_board_count == 4, "remover os selecionados");
    scene_clear(&s);
}

static void test_rigging_all(void) {
    test_face_board();
    test_rig_panel_layout();
    test_rig_panel_generated();
    test_face_modules();
    test_face_landmarks();
    test_face_weights_keys();
    test_rigging_workspace();
}

// tlender_tests rigging-scene <file>: the Human with Face rig generated, a face mask bound to it with the face weights,
// a camera and a light (for the Rigging tab in the app).
static int make_rigging_scene(const char* path) {
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN_FACE, &meta, &rep);
    if (rig < 0) return 1;
    int face = rg_face_mesh(&s, rig, 81, 91);
    Mesh* m = &s.meshes[s.objects[face].mesh];
    mesh_set_smooth(m, true);
    FaceWeightReport wr;
    face_weights(rg_arm(&s, rig), mat4_identity(), m, &wr);
    scene_add_camera(&s, v3(0.0f, -1.2f, 1.67f), v3(1.5708f, 0.0f, 0.0f));
    scene_add_light(&s, v3(0.6f, -1.5f, 2.2f));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s (%d ossos, %u vértices)\n", path, ok ? "ok" : err, rg_arm(&s, rig)->bone_count, m->vert_count);
    scene_clear(&s);
    return ok ? 0 : 1;
}
