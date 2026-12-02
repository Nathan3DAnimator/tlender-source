// The FBX of the RGB MoCap and its face files (plan RG, item RG6; tlender_tests fbx-rgbmocap, and in the whole suite).
// Included by test_io_fbx.c (its fbx_import and the JSON reader of test_blend_import.c are used here).
//
// tests/data/fbx/rgbmocap/ was written by the RGB MoCap's own code (tools/rgbmocap_fbx/: its mocap/fbx_writer.py with
// the committed data of a real project, 8 frames, ExMR and FlowHMR, the rest poses "none" (the actor's), T and A, with
// and without the reference frame; a SOMA Native77 skeleton through the same writer; the face's .txt and Live Link CSV
// by its face_export.py). <source>_truth.json has what the RGB MoCap's data says: every joint's place and axes in the
// world (meters, Y up) per frame, and the bind pose of each rest.
#include "io_face_anim.h"
#include "pose_ref.h"
#include "retarget.h"
#include "skeleton_lib.h"

static const char* rgb_dir(void) {
    static char d[1100];
    if (!d[0]) snprintf(d, sizeof d, "%s/rgbmocap", fbx_data_dir());
    return d;
}

// Y up (the file) -> Tlender's Z up: (x, y, z) -> (x, -z, y)
static vec3 rgb_conv(const double p[3]) { return v3((float)p[0], (float)-p[2], (float)p[1]); }

// The angle (degrees) between a Tlender world matrix's axes and the file's (row-major 3x3, Y up) brought to Z up.
static double rgb_angle(mat4 m, const double r[9]) {
    // E = C * R: rows of C are (1,0,0), (0,0,-1), (0,1,0)
    double e[3][3];
    for (int j = 0; j < 3; j++) {
        e[0][j] = r[0 * 3 + j];
        e[1][j] = -r[2 * 3 + j];
        e[2][j] = r[1 * 3 + j];
    }
    double tr = 0.0;
    for (int i = 0; i < 3; i++) {
        double len = 0.0;
        for (int k = 0; k < 3; k++) len += (double)m.m[i * 4 + k] * m.m[i * 4 + k];
        len = len > 0.0 ? sqrt(len) : 1.0;
        for (int k = 0; k < 3; k++) tr += (double)m.m[i * 4 + k] / len * e[k][i]; // column i of m against column i of E
    }
    double c = (tr - 1.0) * 0.5;
    c = c > 1.0 ? 1.0 : c < -1.0 ? -1.0 : c;
    return acos(c) * 180.0 / 3.14159265358979323846;
}

static void rgb_read3(const JV* a, int i, double out[3]) {
    const JV* row = jat(a, i);
    for (int k = 0; k < 3; k++) out[k] = jnum(jat(row, k), 0.0);
}
static void rgb_read9(const JV* a, int i, double out[9]) {
    const JV* row = jat(a, i);
    for (int k = 0; k < 9; k++) out[k] = jnum(jat(row, k), 0.0);
}

// The worst difference of every joint at every frame, and the bind pose, against the truth.
typedef struct RgbErr {
    double pos_mm, rot_deg, bind_mm, bind_deg, ref_mm, ref_deg;
    int missing;
} RgbErr;

static int rgb_armature(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE) return i;
    return -1;
}

static float rgb_prop(const Scene* s, int o, const char* name) {
    int p = rig_prop_find(s, o, "", name);
    return p >= 0 ? s->rig.props[p].value : -1.0f;
}

static RgbErr rgb_compare(Scene* s, int o, const JV* truth, const char* bind_tag, int first_frame, bool ref) {
    RgbErr e = { 0 };
    Armature* a = object_armature(s, &s->objects[o]);
    const JV* names = jget(truth, "names");
    const JV* frames = jget(truth, "frames");
    const JV* bind = jget(jget(truth, "binds"), bind_tag);
    int nj = jlen(names);
    // the rest (the bind pose of the file)
    scene_update_world(s);
    mat4 om = object_matrix(&s->objects[o]);
    for (int j = 0; bind && j < nj; j++) {
        int b = armature_find_bone(a, jstr(jat(names, j)));
        if (b < 0) {
            e.missing++;
            continue;
        }
        double p[3], r[9];
        rgb_read3(jget(bind, "pos"), j, p);
        rgb_read9(jget(bind, "rot"), j, r);
        mat4 w = mat4_mul(om, a->bones[b].rest);
        vec3 want = rgb_conv(p);
        double d = v3_len(v3_sub(v3(w.m[12], w.m[13], w.m[14]), want)) * 1000.0;
        if (d > e.bind_mm) e.bind_mm = d;
        double ang = rgb_angle(w, r);
        if (ang > e.bind_deg) e.bind_deg = ang;
    }
    // each frame of the motion
    for (int t = 0; t < jlen(frames); t++) {
        anim_evaluate_scene(s, (float)(first_frame + t));
        scene_update_world(s);
        om = object_matrix(&s->objects[o]);
        const JV* fr = jat(frames, t);
        for (int j = 0; j < nj; j++) {
            int b = armature_find_bone(a, jstr(jat(names, j)));
            if (b < 0) continue;
            double p[3], r[9];
            rgb_read3(jget(fr, "pos"), j, p);
            rgb_read9(jget(fr, "rot"), j, r);
            mat4 w = mat4_mul(om, a->bones[b].pose);
            double d = v3_len(v3_sub(v3(w.m[12], w.m[13], w.m[14]), rgb_conv(p))) * 1000.0;
            if (d > e.pos_mm) e.pos_mm = d;
            double ang = rgb_angle(w, r);
            if (ang > e.rot_deg) e.rot_deg = ang;
        }
    }
    // the reference frame: the bind pose with a rest pose (the actor's own rest: the bones' display axes), the hips where
    // the motion starts
    if (ref && bind) {
        anim_evaluate_scene(s, (float)(first_frame - 1));
        scene_update_world(s);
        om = object_matrix(&s->objects[o]);
        for (int j = 1; j < nj; j++) {
            int b = armature_find_bone(a, jstr(jat(names, j)));
            if (b < 0) continue;
            double r[9];
            rgb_read9(jget(bind, "ref_rot"), j, r);
            mat4 w = mat4_mul(om, a->bones[b].pose);
            double ang = rgb_angle(w, r);
            if (ang > e.ref_deg) e.ref_deg = ang;
        }
    }
    return e;
}

typedef struct RgbCase {
    const char* file;   // in tests/data/fbx/rgbmocap
    const char* truth;  // <source>_truth.json
    const char* bind;   // the bind pose's tag in the truth
    int rest;           // CharRestPose expected (-1: any; the actor's own rest)
    bool ref;           // a reference frame first
    int bones;          // the skeleton's joints
    int lib;            // SkelLib
} RgbCase;

static void test_fbx_rgbmocap_files(void) {
    static const RgbCase cases[] = {
        { "exmr_none.fbx", "exmr", "none", -1, false, 52, SKL_RGBMOCAP52 },
        { "exmr_t.fbx", "exmr", "t", CRP_T, false, 52, SKL_RGBMOCAP52 },
        { "exmr_a.fbx", "exmr", "a", CRP_A, false, 52, SKL_RGBMOCAP52 },
        { "exmr_t_ref.fbx", "exmr", "t_ref", CRP_T, true, 52, SKL_RGBMOCAP52 },
        { "exmr_a_ref.fbx", "exmr", "a_ref", CRP_A, true, 52, SKL_RGBMOCAP52 },
        { "flow_a.fbx", "flow", "a", CRP_A, false, 52, SKL_RGBMOCAP52 },
        { "flow_none_ref.fbx", "flow", "none_ref", -1, true, 52, SKL_RGBMOCAP52 },
        { "flow_t_ref.fbx", "flow", "t_ref", CRP_T, true, 52, SKL_RGBMOCAP52 },
        { "soma77_t.fbx", "soma77", NULL, CRP_T, false, 77, SKL_SOMA77 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const RgbCase* k = &cases[i];
        char path[1200], jpath[1200];
        snprintf(path, sizeof path, "%s/%s", rgb_dir(), k->file);
        snprintf(jpath, sizeof jpath, "%s/%s_truth.json", rgb_dir(), k->truth);
        JV* truth = j_load(jpath);
        CHECK(truth != NULL, "RGB MoCap: verdade %s", jpath);
        if (!truth) continue;
        Scene s;
        memset(&s, 0, sizeof s);
        scene_init_empty(&s);
        s.fps = 24.0f;
        IoReport rep;
        if (!fbx_import(&s, path, &rep)) {
            scene_clear(&s);
            j_free(truth);
            continue;
        }
        int o = rgb_armature(&s);
        Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        int nframes = jlen(jget(truth, "frames"));
        int first = k->ref ? 2 : 1;
        bool tips = true;
        for (int b = 0; a && b < a->bone_count; b++) {
            size_t n = strlen(a->bones[b].name);
            tips = tips && !(n > 4 && strcmp(a->bones[b].name + n - 4, "_end") == 0);
        }
        CHECK(a && a->bone_count == k->bones && tips && strcmp(s.objects[o].name, "SourceAnimation") == 0,
              "RGB MoCap %s: armature SourceAnimation com %d ossos, sem as pontas _end (%d)", k->file, k->bones, a ? a->bone_count : -1);
        if (!a) {
            scene_clear(&s);
            j_free(truth);
            continue;
        }
        CHECK(fabsf(s.fps - (float)jnum(jget(truth, "fps"), 0)) < 1e-4f && s.frame_start == first && s.frame_end == first + nframes - 1,
              "RGB MoCap %s: %g qps (o do arquivo), cena do quadro %d ao %d (esperado %d a %d)", k->file, s.fps, s.frame_start, s.frame_end, first,
              first + nframes - 1);
        const CharMap* m = a->charmap;
        float ang[2] = { 0, 0 };
        int pose = m ? charpose_detect(a, m, ang) : -1;
        CHECK(m && strcmp(m->convention, skellib_code(k->lib)) == 0 && m->source == CSRC_NAMES && charmap_confidence(m) > 0.999f &&
                  charmap_missing_main(m, NULL, 0) == 0 && charmap_mapped_count(m) >= 52 && (k->rest < 0 || (m->rest_pose == k->rest && pose == k->rest)),
              "RGB MoCap %s: mapa de personagem pronto (%s, %d papéis, confiança %.2f, repouso %d = %d, braços %.1f°)", k->file, m ? m->convention : "-",
              m ? charmap_mapped_count(m) : 0, m ? charmap_confidence(m) : 0.0f, m ? m->rest_pose : -1, k->rest, 0.5f * (ang[0] + ang[1]));
        CHECK(rgb_prop(&s, o, "rgbmocap_reference_frame") == (k->ref ? 1.0f : 0.0f) && rig_prop_find(&s, o, "", "rgbmocap_skeleton") >= 0 &&
                  rig_prop_find(&s, o, "", "rgbmocap_rest") >= 0,
              "RGB MoCap %s: propriedades para o retarget (quadro de referência %g)", k->file, rgb_prop(&s, o, "rgbmocap_reference_frame"));
        if (strcmp(k->file, "exmr_a_ref.fbx") == 0)
            CHECK(strstr(rep.warnings, "exmr_a_ref_face.txt") != NULL, "RGB MoCap %s: o relatório aponta o rosto gravado ao lado", k->file);
        RgbErr e = rgb_compare(&s, o, truth, k->bind ? k->bind : "", first, k->ref);
        printf("    %s: juntas %.5f mm / %.5f°, repouso %.5f mm / %.5f°, referência %.5f°\n", k->file, e.pos_mm, e.rot_deg, e.bind_mm, e.bind_deg,
               e.ref_deg);
        CHECK(e.missing == 0 && e.pos_mm < 0.1 && e.rot_deg < 0.1, "RGB MoCap %s: %d quadros, cada junta no mundo igual à do RGB MoCap (%.4f mm, %.4f°)",
              k->file, nframes, e.pos_mm, e.rot_deg);
        if (k->bind)
            CHECK(e.bind_mm < 0.1 && e.bind_deg < 0.1, "RGB MoCap %s: repouso igual à bind pose do arquivo (%.4f mm, %.4f°)", k->file, e.bind_mm,
                  e.bind_deg);
        if (k->ref) CHECK(e.ref_deg < 0.1, "RGB MoCap %s: o quadro de referência fica no quadro 1, com a pose que o RGB MoCap gravou nele (%.4f°)", k->file, e.ref_deg);
        // a valid source of the retarget, onto a Mixamo character
        Armature dst;
        armature_init(&dst);
        CharMap* dm = skellib_build(SKL_MIXAMO, &dst, 1.8f) ? armature_charmap_ensure(&dst) : NULL;
        if (dm) skellib_map(SKL_MIXAMO, &dst, dm);
        Retarget* rt = retarget_new();
        RetargetParams rp;
        retarget_params_default(&rp);
        armature_update(a);
        bool bound = rt && dm && retarget_bind(rt, a, a->charmap, &dst, dm, &rp);
        CHECK(bound, "RGB MoCap %s: a armature importada é uma origem válida do retarget_bind", k->file);
        retarget_free(rt);
        armature_free(&dst);
        scene_clear(&s);
        j_free(truth);
    }
}

// The option: the tips kept as hidden bones.
static void test_fbx_rgbmocap_tips(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s/exmr_t.fbx", rgb_dir());
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    IoImportOptions opt;
    io_format_defaults(&g_io_fbx, &opt, NULL);
    opt.keep_end_bones = true;
    IoReport rep;
    char err[256] = "";
    bool ok = fbx_import_file(&s, path, &opt, &rep, err, sizeof err);
    int o = rgb_armature(&s);
    Armature* a = ok && o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
    int tips = 0, hidden = 0;
    for (int b = 0; a && b < a->bone_count; b++) {
        size_t n = strlen(a->bones[b].name);
        if (n > 4 && strcmp(a->bones[b].name + n - 4, "_end") == 0) tips++, hidden += a->bones[b].hide;
    }
    CHECK(ok && a && a->bone_count == 52 + tips && tips == 13 && hidden == tips && a->charmap && charmap_missing_main(a->charmap, NULL, 0) == 0,
          "RGB MoCap: com a opção as 13 pontas _end ficam como ossos escondidos (%d ossos, %d pontas, %d escondidas) e o mapa continua pronto",
          a ? a->bone_count : -1, tips, hidden);
    // without it each chain's last bone ends where its tip was: the head bone as long as the head's tip
    Scene s2;
    memset(&s2, 0, sizeof s2);
    scene_init_empty(&s2);
    io_format_defaults(&g_io_fbx, &opt, NULL);
    ok = ok && fbx_import_file(&s2, path, &opt, &rep, err, sizeof err);
    int o2 = rgb_armature(&s2);
    Armature* a2 = ok && o2 >= 0 ? object_armature(&s2, &s2.objects[o2]) : NULL;
    int hb = a ? armature_find_bone(a, "Head") : -1, hb2 = a2 ? armature_find_bone(a2, "Head") : -1, tb = a ? armature_find_bone(a, "Head_end") : -1;
    float tail_gap = hb >= 0 && hb2 >= 0 && tb >= 0 ? v3_len(v3_sub(a2->bones[hb2].tail, a->bones[tb].head)) : 1.0f;
    CHECK(a2 && tail_gap < 1e-4f && strstr(rep.warnings, "_end"), "RGB MoCap: sem a opção a ponta vira o fim do osso Head (%.6f m) e o relatório conta",
          tail_gap);
    scene_clear(&s2);
    scene_clear(&s);
}

// A file of another program is imported as before: no map, no properties.
static void test_fbx_rgbmocap_other(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s/v501/rig.fbx", fbx_data_dir());
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    IoReport rep;
    if (fbx_import(&s, path, &rep)) {
        int o = rgb_armature(&s);
        Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        CHECK(a && !a->charmap && rig_prop_find(&s, o, "", "rgbmocap_skeleton") < 0,
              "FBX de outro programa: nada muda (sem mapa nem propriedades do RGB MoCap)");
    }
    scene_clear(&s);
}

// --- The face ----------------------------------------------------------------------------------------------------------

static bool rgb_read_text(const char* path, char** out, size_t* len) {
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    *out = malloc((size_t)n + 1);
    *len = *out ? fread(*out, 1, (size_t)n, fp) : 0;
    fclose(fp);
    return *out != NULL;
}

static int rgb_face_mesh(Scene* s, const char* const* keys, int nkeys) {
    int o = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    shapekey_add(m, "Basis", false);
    for (int i = 0; i < nkeys; i++) shapekey_add(m, keys[i], false);
    return o;
}

static float rgb_key_value(Scene* s, int o, const char* key, float frame) {
    anim_evaluate_scene(s, frame);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    int k = shapekey_find(m, key);
    return k > 0 ? m->sk->keys[k].value : -1.0f;
}

static void test_fbx_rgbmocap_face(void) {
    char tpath[1200], cpath[1200];
    snprintf(tpath, sizeof tpath, "%s/exmr_a_ref_face.txt", rgb_dir());
    snprintf(cpath, sizeof cpath, "%s/exmr_a_ref_face.csv", rgb_dir());
    FaceAnim ft, fc;
    char err[256] = "";
    bool okt = faceanim_load(tpath, &ft, err, sizeof err);
    CHECK(okt && !ft.live_link && fabsf(ft.fps - 30.0f) < 1e-4f && ft.count == 9 && ft.channels == 52 && ft.reference[0] && !ft.reference[1] &&
              ft.frame[0] == 0 && ft.frame[8] == 8,
          "rosto .txt do RGB MoCap: 9 linhas (a de referência e 8), 52 canais ARKit, 30 qps (%s)", err);
    bool okc = faceanim_load(cpath, &fc, err, sizeof err);
    CHECK(okc && fc.live_link && fc.count == 9 && fc.channels == 52 && fc.frame[3] == 3, "rosto CSV do Live Link Face: 9 linhas, 52 canais (%s)", err);
    double diff = okt && okc ? 0.0 : 1.0;
    for (int r = 0; okt && okc && r < 9; r++)
        for (int c = 0; c < FACEANIM_CHANNELS; c++) {
            double d = fabs((double)ft.value[r][c] - fc.value[r][c]);
            if (d > diff) diff = d;
            if (ft.frame[r] != fc.frame[r]) diff = 1.0;
        }
    CHECK(diff < 1e-6, "os dois formatos dão os mesmos quadros e valores (%.2g)", diff);
    // onto a mesh: ARKit names, an alias (VRM's "Blink_L") and a key that is not of the face
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f;
    static const char* const keys[] = { "jawOpen", "eyeBlinkLeft", "Blink_R", "mouthSmileLeft", "Extra" };
    int o = rgb_face_mesh(&s, keys, 5);
    float extra0 = o >= 0 ? rgb_key_value(&s, o, "Extra", 1.0f) : -1.0f;
    FaceAnimReport fr;
    bool applied = o >= 0 && okt && faceanim_apply(&s, o, &ft, 0.0f, &fr, err, sizeof err);
    CHECK(applied && fr.matched == 4 && fr.frames == 9 && fr.first == 1 && fr.last == 9,
          "rosto nas shape keys: 4 de 5 recebem um valor ARKit (pelo nome ou apelido), quadros 1 a 9 (%d, %d a %d) %s", applied ? fr.matched : -1,
          fr.first, fr.last, err);
    int jaw = face_arkit_find("jawOpen"), blink_r = face_arkit_find("eyeBlinkRight");
    double worst = 0.0;
    for (int r = 0; applied && r < 9; r++) {
        float f = (float)(ft.frame[r] + 1);
        double d1 = fabs(rgb_key_value(&s, o, "jawOpen", f) - ft.value[r][jaw]);
        double d2 = fabs(rgb_key_value(&s, o, "Blink_R", f) - ft.value[r][blink_r]);
        worst = fmax(worst, fmax(d1, d2));
    }
    float extra = rgb_key_value(&s, o, "Extra", 3.0f), jaw_ref = rgb_key_value(&s, o, "jawOpen", 1.0f);
    CHECK(applied && worst < 1e-5 && extra == extra0 && jaw_ref == 0.0f,
          "cada quadro do arquivo é o valor da shape key no quadro + 1 (o mesmo do FBX), a de referência em repouso, a que não é do rosto intacta (%.2g; Extra %g, jawOpen no 1: %g)",
          worst, extra, jaw_ref);
    // the CSV at the scene's rate gives the same
    Scene s2;
    memset(&s2, 0, sizeof s2);
    scene_init_empty(&s2);
    s2.fps = 30.0f;
    int o2 = rgb_face_mesh(&s2, keys, 5);
    bool applied2 = o2 >= 0 && okc && faceanim_apply(&s2, o2, &fc, 0.0f, &fr, err, sizeof err);
    CHECK(applied2 && fabsf(rgb_key_value(&s2, o2, "jawOpen", 5.0f) - rgb_key_value(&s, o, "jawOpen", 5.0f)) < 1e-6f,
          "o CSV do Live Link Face nas mesmas shape keys dá os mesmos valores");
    scene_clear(&s2);
    scene_clear(&s);
    faceanim_free(&ft);
    faceanim_free(&fc);
    // rows without values make no key (the curve goes through); not a face file fails cleanly
    const char* gap = "# rgbmocap_face_v1\n# fps=30.000000000; capture_fps=30\nexport_frame\texport_seconds\tsource_frame\tsource_seconds\tstate\t"
                      "last_detected_source_frame\tjawOpen\n0\t0\t0\t0\ttracked\t0\t0.2\n1\t0.033\t1\t0.033\tmissing\t\t\n2\t0.066\t2\t0.066\ttracked\t2\t0.6\n";
    FaceAnim fg;
    bool okg = faceanim_parse(gap, strlen(gap), &fg, err, sizeof err);
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    s.fps = 30.0f;
    o = rgb_face_mesh(&s, keys, 1);
    bool applied3 = okg && o >= 0 && faceanim_apply(&s, o, &fg, 0.0f, &fr, err, sizeof err);
    CHECK(applied3 && fr.missing == 1 && fr.frames == 2 && fabsf(rgb_key_value(&s, o, "jawOpen", 2.0f) - 0.4f) < 1e-5f,
          "linha sem valores (missing) não vira key: a curva passa por ela (%.3f)", rgb_key_value(&s, o, "jawOpen", 2.0f));
    faceanim_free(&fg);
    scene_clear(&s);
    FaceAnim fx;
    const char* junk = "a,b,c\n1,2,3\n";
    CHECK(!faceanim_parse(junk, strlen(junk), &fx, err, sizeof err) && err[0], "um CSV qualquer é recusado com mensagem (%s)", err);
    char* text = NULL;
    size_t len = 0;
    if (rgb_read_text(tpath, &text, &len)) { // a mesh without face keys is refused
        FaceAnim fy;
        memset(&s, 0, sizeof s);
        scene_init_empty(&s);
        static const char* const other[] = { "Extra" };
        o = rgb_face_mesh(&s, other, 1);
        bool parsed = faceanim_parse(text, len, &fy, err, sizeof err);
        CHECK(parsed && !faceanim_apply(&s, o, &fy, 0.0f, &fr, err, sizeof err) && err[0], "malha sem shape keys de rosto: recusa com mensagem (%s)", err);
        faceanim_free(&fy);
        scene_clear(&s);
        free(text);
    }
}

static void test_fbx_rgbmocap_all(void) {
    printf("FBX do RGB MoCap (RG6)\n");
    test_fbx_rgbmocap_files();
    test_fbx_rgbmocap_tips();
    test_fbx_rgbmocap_other();
    test_fbx_rgbmocap_face();
}
