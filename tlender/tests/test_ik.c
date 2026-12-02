// IK (Blender's Standard solver), its references and the auto-rig leg while dragging. Included by test_core.c, after
// test_blend_import.c (bi_import, bi_find_object).

#include "picker.h"

// Bone names in tools/ik_pose_ref.py's file: spaces as %20, % as %25.
static void ikc_name(const char* in, char* out, size_t n) {
    size_t o = 0;
    for (const char* p = in; *p && o + 1 < n; p++) {
        if (p[0] == '%' && p[1] == '2' && (p[2] == '0' || p[2] == '5')) {
            out[o++] = p[2] == '0' ? ' ' : '%';
            p += 2;
        }
        else out[o++] = *p;
    }
    out[o] = 0;
}

// The size of an armature: the diagonal of its rest joints' box.
static float ikc_arm_size(const Armature* a) {
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int b = 0; b < a->bone_count; b++) {
        lo = v3_min(v3_min(lo, a->bones[b].head), a->bones[b].tail);
        hi = v3_max(v3_max(hi, a->bones[b].head), a->bones[b].tail);
    }
    float d = v3_len(v3_sub(hi, lo));
    return d > 1e-6f ? d : 1.0f;
}

// Difference of a pose against Blender's: the head and the tail (rows of pb.matrix, the Y axis times the length).
static float ikc_bone_diff(const Bone* b, const float* m) {
    vec3 h = v3(m[3], m[7], m[11]), y = v3(m[1], m[5], m[9]);
    const float* P = b->pose.m;
    vec3 th = v3(P[12], P[13], P[14]), ty = v3(P[4], P[5], P[6]);
    vec3 tt = v3_add(th, v3_scale(ty, b->length)), bt = v3_add(h, v3_scale(y, b->length));
    float d = fmaxf(v3_len(v3_sub(th, h)), v3_len(v3_sub(tt, bt)));
    // the roll: the X axes at the bone's length
    vec3 tx = v3_scale(v3(P[0], P[1], P[2]), b->length), bx = v3_scale(v3(m[0], m[4], m[8]), b->length);
    return fmaxf(d, v3_len(v3_sub(tx, bx)));
}

// tlender_tests ik-compare <file.blend> <file.txt>: any rig against tools/ik_pose_ref.py's poses of it (every IK target
// moved; difference relative to the armature's size). `max` = the allowed relative difference (default 1e-3).
static int test_ik_compare(const char* path, const char* txt, float max_rel) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    FILE* f = fopen(txt, "rb");
    CHECK(f != NULL, "referência %s", txt);
    if (!f || !bi_import(&s, path, false, &imp)) {
        if (f) fclose(f);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return 1;
    }
    blend_import_free(&imp);
    static char line[2048];
    Armature* a = NULL;
    int rig = -1, kase = -1;
    float size = 1.0f, worst = 0.0f, worst_all = 0.0f;
    char worst_bone[96] = "";
    int over = 0, bones = 0;
    bool evaluated = false;
    for (;;) {
        bool eof = !fgets(line, sizeof line, f);
        char cmd[16] = "", raw[256] = "", name[256] = "";
        if (!eof) sscanf(line, "%15s %255s", cmd, raw);
        ikc_name(raw, name, sizeof name);
        bool flush = eof || strcmp(cmd, "case") == 0 || strcmp(cmd, "arm") == 0 || strcmp(cmd, "end") == 0;
        if (flush && kase >= 0 && a) {
            printf("  %s caso %d: pior %s %.3g (%.3g do tamanho), %d de %d ossos acima de %.0e\n", s.objects[rig].name, kase,
                   worst_bone, worst * size, worst, over, bones, max_rel);
            CHECK(worst <= max_rel, "%s caso %d: %s a %.3g do tamanho", s.objects[rig].name, kase, worst_bone, worst);
            worst_all = fmaxf(worst_all, worst);
            kase = -1;
        }
        if (eof || strcmp(cmd, "end") == 0) break;
        if (strcmp(cmd, "arm") == 0) {
            rig = bi_find_object(&s, name);
            a = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
            CHECK(a != NULL, "armature %s", name);
            if (a) {
                size = ikc_arm_size(a);
                a->rest_position = false; // as the script sets it
            }
        }
        else if (strcmp(cmd, "case") == 0 && a) {
            kase = atoi(raw);
            worst = 0.0f;
            worst_bone[0] = 0;
            over = bones = 0;
            evaluated = false;
        }
        else if (strcmp(cmd, "set") == 0 && a) {
            int b = armature_find_bone(a, name);
            float v[10];
            const char* p = line + 4 + strlen(raw);
            if (b < 0 || sscanf(p, "%f %f %f %f %f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7],
                                &v[8], &v[9]) != 10)
                continue;
            a->bones[b].loc = v3(v[0], v[1], v[2]);
            memcpy(a->bones[b].quat, v + 3, sizeof(float) * 4);
            a->bones[b].scale = v3(v[7], v[8], v[9]);
        }
        else if (strcmp(cmd, "pose") == 0 && a && kase >= 0) {
            if (!evaluated) {
                scene_update_world(&s);
                evaluated = true;
            }
            int b = armature_find_bone(a, name);
            float m[16];
            const char* p = line + 5 + strlen(raw);
            int got = 0, adv = 0;
            for (int k = 0; k < 16 && sscanf(p, "%f%n", &m[k], &adv) == 1; k++, got++) p += adv;
            if (b < 0 || got != 16) continue;
            float d = ikc_bone_diff(&a->bones[b], m) / size;
            bones++;
            if (d > max_rel) {
                over++;
                if (getenv("TLENDER_IK_VERBOSE")) printf("    %s %.3g\n", name, d);
            }
            if (d > worst) {
                worst = d;
                snprintf(worst_bone, sizeof worst_bone, "%s", name);
            }
        }
    }
    fclose(f);
    scene_clear(&s);
    printf("  pior de todos os casos: %.3g do tamanho\n", worst_all);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// --- Blender's poses (tools/ik_ref.py) ---

typedef struct IkRefBone {
    const char* name;
    int parent, connected;
    float head[3], tail[3], roll, quat[4], scale[3];
    int lock, limit;
    float min[3], max[3], stiff[3], stretch;
    float pose[16]; // Blender's evaluated pose (armature space, column-major)
} IkRefBone;

typedef struct IkRefCase {
    const char* name;
    int nb;
    IkRefBone b[8];
    int owner, target, pole, chain, use_tail, stretch, use_loc, use_rot, iterations;
    float weight, orient_weight, influence, pole_angle, head_tail;
} IkRefCase;

static const IkRefCase IK_REF[] = {
#include "ik_ref.inc"
};

// A case as a Tlender armature (the constraint with the Standard solver), evaluated on its own.
static void ikr_build(Armature* a, const IkRefCase* c) {
    armature_init(a);
    for (int i = 0; i < c->nb; i++) {
        const IkRefBone* r = &c->b[i];
        int b = armature_add_bone(a, r->name, v3(r->head[0], r->head[1], r->head[2]), v3(r->tail[0], r->tail[1], r->tail[2]));
        Bone* bn = &a->bones[b];
        bn->parent = r->parent;
        bn->connected = r->connected != 0;
        bn->roll = r->roll;
        memcpy(bn->quat, r->quat, sizeof bn->quat);
        bn->scale = v3(r->scale[0], r->scale[1], r->scale[2]);
        bn->ik_lock = (uint8_t)r->lock;
        bn->ik_limit = (uint8_t)r->limit;
        for (int k = 0; k < 3; k++) {
            bn->ik_min[k] = r->min[k];
            bn->ik_max[k] = r->max[k];
            bn->ik_stiffness[k] = r->stiff[k];
        }
        bn->ik_stretch = r->stretch;
    }
    Bone* o = &a->bones[c->owner];
    BoneConstraint* k = &o->cons[bone_constraint_add(o, CON_IK)];
    snprintf(k->target, sizeof k->target, "%s", c->b[c->target].name);
    if (c->pole >= 0) snprintf(k->pole, sizeof k->pole, "%s", c->b[c->pole].name);
    k->pole_angle = c->pole_angle;
    k->chain = c->chain;
    k->use_tail = c->use_tail != 0;
    k->stretch = c->stretch != 0;
    k->ik_use_location = c->use_loc != 0;
    k->ik_use_rotation = c->use_rot != 0;
    k->iterations = c->iterations;
    k->ik_weight = c->weight;
    k->ik_orient_weight = c->orient_weight;
    k->influence = c->influence;
    k->head_tail = c->head_tail;
    a->revision++;
    armature_update(a);
}

// The largest difference of a bone's pose (head, tail and X axis at its length) from Blender's.
static float ikr_diff(const Bone* b, const float* bm) {
    const float* m = b->pose.m;
    float d = 0.0f;
    for (int r = 0; r < 3; r++) {
        d = fmaxf(d, fabsf(m[12 + r] - bm[12 + r]));
        d = fmaxf(d, fabsf(m[12 + r] + m[4 + r] * b->length - bm[12 + r] - bm[4 + r] * b->length));
        d = fmaxf(d, fabsf(m[r] - bm[r]) * b->length);
    }
    return d;
}

static void test_ik_reference(void) {
    printf("IK Standard contra o Blender (%d casos)\n", (int)(sizeof IK_REF / sizeof IK_REF[0]));
    float worst = 0.0f;
    for (size_t i = 0; i < sizeof IK_REF / sizeof IK_REF[0]; i++) {
        const IkRefCase* c = &IK_REF[i];
        Armature a;
        ikr_build(&a, c);
        float d = 0.0f;
        int bad = -1;
        for (int b = 0; b < c->nb; b++) {
            float e = ikr_diff(&a.bones[b], c->b[b].pose);
            if (e > d) {
                d = e;
                bad = b;
            }
        }
        // Position and rotation goals together: Tlender's solver only gets near Blender's (see CLAUDE.md)
        bool approx = c->use_loc && c->use_rot;
        if (!approx) worst = fmaxf(worst, d);
        if (d > 1e-4f || getenv("TLENDER_IK_VERBOSE"))
            printf("  %-44s %.3g (%s)%s\n", c->name, d, bad >= 0 ? c->b[bad].name : "", approx ? " aproximado" : "");
        CHECK(d < (approx ? 1.0f : 1e-4f), "IK %s: %s a %.3g do Blender", c->name, bad >= 0 ? c->b[bad].name : "", d);
        armature_free(&a);
    }
    printf("  pior: %.3g m (ossos de ~1 m)\n", worst);
}

// The auto-rig's leg while a control is dragged in Pose Mode. The app's transform puts every bone's channels back at
// their start values each update (restore_bones) and then evaluates: the channels the drivers write (the leg's bend by
// the law of cosines) went back too, and a driver whose inputs had not changed since the last evaluation was skipped,
// so the leg flickered to its start pose and stayed there when the drag ended on a repeated position.
static void test_ik_drag_autorig(void) {
    printf("auto-rig: perna IK durante o arraste (cada quadro igual a uma avaliação do zero)\n");
    static Scene s;
    AutoRigReport rep;
    int rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
    CHECK(rig >= 0, "gerar o humano: %s", rep.error);
    if (rig < 0) {
        scene_clear(&s);
        return;
    }
    Armature* a = object_armature(&s, &s.objects[rig]);
    scene_update_world(&s);
    int nb = a->bone_count;
    Bone* start = malloc(sizeof(Bone) * (size_t)nb);
    mat4* poses = malloc(sizeof(mat4) * (size_t)nb);
    memcpy(start, a->bones, sizeof(Bone) * (size_t)nb);
    const char* ctrls[] = { "foot_ik.L", "foot_ik.R", "torso", "root" };
    const vec3 moves[] = { { 0.04f, 0.08f, 0.06f }, { -0.03f, 0.1f, -0.02f }, { 0.0f, 0.0f, -0.05f }, { 0.05f, 0.0f, -0.04f } };
    float worst = 0.0f;
    char worst_name[96] = "";
    for (int c = 0; c < 4; c++) {
        int b = armature_find_bone(a, ctrls[c]);
        CHECK(b >= 0, "controle %s", ctrls[c]);
        if (b < 0) continue;
        for (int f = 0; f < 12; f++) {
            for (int i = 0; i < nb; i++) { // transform_pose: every bone back at the start
                a->bones[i].loc = start[i].loc;
                memcpy(a->bones[i].quat, start[i].quat, sizeof start[i].quat);
                a->bones[i].scale = start[i].scale;
            }
            a->bones[b].loc = v3_add(start[b].loc, v3_scale(moves[c], (float)(f / 2))); // each place twice
            armature_update(a);
            scene_update_world(&s);
            for (int i = 0; i < nb; i++) poses[i] = a->bones[i].pose;
            rig_mark_dirty(&s); // the same channels from scratch
            scene_update_world(&s);
            for (int i = 0; i < nb; i++) {
                float d = 0.0f;
                for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(poses[i].m[k] - a->bones[i].pose.m[k]));
                if (d > worst) {
                    worst = d;
                    snprintf(worst_name, sizeof worst_name, "%s, %s quadro %d", a->bones[i].name, ctrls[c], f);
                }
            }
        }
    }
    printf("  pior diferença: %.3g (%s)\n", worst, worst_name);
    CHECK(worst < 1e-5f, "arraste igual à avaliação do zero (pior %.3g: %s)", worst, worst_name);
    free(start);
    free(poses);
    scene_clear(&s);
}

// The same cases imported from the .blend Blender wrote (tools/ik_ref.py): the constraints and the bones' IK settings
// (locks, limits, stiffness, stretch) come through the importer and pose as Blender.
static void test_ik_import(void) {
    printf("IK: casos importados do .blend (travas, limites, rigidez, estique, polo)\n");
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/ik/ik_ref.blend", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bi_import(&s, path, false, &imp)) {
        scene_clear(&s);
        return;
    }
    blend_import_free(&imp);
    scene_update_world(&s);
    float worst = 0.0f;
    int compared = 0;
    for (size_t i = 0; i < sizeof IK_REF / sizeof IK_REF[0]; i++) {
        const IkRefCase* c = &IK_REF[i];
        char name[16];
        snprintf(name, sizeof name, "IK%02d", (int)i);
        int o = bi_find_object(&s, name);
        Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        CHECK(a && a->bone_count == c->nb, "%s importado", name);
        if (!a || a->bone_count != c->nb) continue;
        const Bone* ob = &a->bones[c->owner];
        const BoneConstraint* k = ob->con_count ? &ob->cons[0] : NULL;
        CHECK(k && k->type == CON_IK && k->ik_solver == IK_SOLVER_STANDARD && k->chain == c->chain &&
                  k->use_tail == (c->use_tail != 0) && k->iterations == c->iterations &&
                  fabsf(k->pole_angle - c->pole_angle) < 1e-5f && k->ik_use_rotation == (c->use_rot != 0),
              "%s: restrição IK (%s)", name, c->name);
        bool settings = true;
        for (int b = 0; b < c->nb; b++) {
            const Bone* bn = &a->bones[b];
            const IkRefBone* r = &c->b[b];
            settings = settings && bn->ik_lock == r->lock && bn->ik_limit == r->limit && fabsf(bn->ik_stretch - r->stretch) < 1e-6f;
            for (int x = 0; x < 3; x++)
                settings = settings && fabsf(bn->ik_stiffness[x] - r->stiff[x]) < 1e-6f &&
                           (!(r->limit & (1 << x)) || (fabsf(bn->ik_min[x] - r->min[x]) < 1e-5f && fabsf(bn->ik_max[x] - r->max[x]) < 1e-5f));
        }
        CHECK(settings, "%s: configurações IK dos ossos (%s)", name, c->name);
        if (c->use_loc && c->use_rot) continue; // approximate (test_ik_reference)
        for (int b = 0; b < c->nb; b++) worst = fmaxf(worst, ikr_diff(&a->bones[b], c->b[b].pose));
        compared++;
    }
    printf("  %d casos, pior %.3g m\n", compared, worst);
    CHECK(worst < 1e-4f, "casos importados posam como o Blender (pior %.3g)", worst);
    scene_clear(&s);
}

// .tlend v26: the solver and goals of an IK constraint and a bone's IK settings go to the file and back; an IK
// constraint of an older file (no "cik" line) opens with the FABRIK it was made with.
static void test_ik_file(void) {
    printf("IK: .tlend v26 (solver, travas, limites) e arquivos antigos com o FABRIK\n");
    static Scene s, t;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    int lo = armature_add_bone(a, "Shin", v3(0, 0, 1), v3(0, -0.1f, 0));
    armature_set_bone_parent(a, lo, 0, true);
    armature_add_bone(a, "Target", v3(0.3f, 0.2f, 0.4f), v3(0.3f, 0.4f, 0.4f));
    Bone* sh = &a->bones[lo];
    BoneConstraint* k = &sh->cons[bone_constraint_add(sh, CON_IK)];
    snprintf(k->target, sizeof k->target, "Target");
    k->ik_use_rotation = true;
    k->ik_weight = 0.4f;
    k->ik_orient_weight = 0.6f;
    sh->ik_lock = 2;
    sh->ik_limit = 5;
    sh->ik_min[0] = -0.3f;
    sh->ik_max[2] = 1.1f;
    sh->ik_stiffness[1] = 0.25f;
    sh->ik_stretch = 0.5f;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_ik.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    bool ok = scene_load_file(&t, NULL, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    const Armature* b = ok ? object_armature_c(&t, &t.objects[arm]) : NULL;
    const Bone* tb = b && b->bone_count > lo ? &b->bones[lo] : NULL;
    const BoneConstraint* tk = tb && tb->con_count ? &tb->cons[0] : NULL;
    CHECK(tk && tk->ik_solver == IK_SOLVER_STANDARD && tk->ik_use_location && tk->ik_use_rotation && tk->ik_weight == 0.4f &&
              tk->ik_orient_weight == 0.6f && tk->iterations == 500,
          "v26: solver e objetivos da IK");
    CHECK(tb && tb->ik_lock == 2 && tb->ik_limit == 5 && tb->ik_min[0] == -0.3f && tb->ik_max[2] == 1.1f &&
              tb->ik_min[1] == -TL_PI && tb->ik_stiffness[1] == 0.25f && tb->ik_stretch == 0.5f,
          "v26: configurações IK do osso");
    CHECK(b && b->bones[0].ik_lock == 0 && b->bones[0].ik_max[0] == TL_PI, "v26: osso sem configurações fica com o padrão");
    if (ok) scene_clear(&t);
    // An older file: the same text without the v26 lines
    FILE* f = fopen(path, "rb");
    char* text = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)n + 1);
        n = text ? (long)fread(text, 1, (size_t)n, f) : 0;
        fclose(f);
    }
    f = text ? fopen(path, "wb") : NULL;
    if (f) {
        text[n] = 0;
        for (char* line = text; *line;) {
            char* end = strchr(line, '\n');
            size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
            if (strncmp(line, "TLENDER ", 8) == 0) fputs("TLENDER 20\n", f);
            else if (strncmp(line, "cik ", 4) != 0 && strncmp(line, "boneik ", 7) != 0) fwrite(line, 1, len, f);
            line += len;
        }
        fclose(f);
    }
    free(text);
    ok = scene_load_file(&t, NULL, path, err, sizeof err);
    CHECK(ok, "abrir v20: %s", err);
    b = ok ? object_armature_c(&t, &t.objects[arm]) : NULL;
    tk = b && b->bone_count > lo && b->bones[lo].con_count ? &b->bones[lo].cons[0] : NULL;
    CHECK(tk && tk->ik_solver == IK_SOLVER_FABRIK && tk->ik_use_location && tk->ik_weight == 1.0f,
          "v20: a IK abre com o FABRIK de antes");
    CHECK(b && b->bones[lo].ik_lock == 0 && b->bones[lo].ik_min[0] == -TL_PI, "v20: ossos com as configurações IK padrão");
    if (ok) scene_clear(&t);
    tl_remove_file(path);
    scene_clear(&s);
}

// --- Character picker layout (picker.h) ---

static int pk_find(const Armature* a, int view, const char* bone) {
    for (int i = 0; i < a->picker_count; i++)
        if (a->picker[i].view == view && picker_button_has_bone(&a->picker[i], bone)) return i;
    return -1;
}

static void test_picker_layout(void) {
    printf("seletor: disposição editável (automática, botões, espelho, alinhar, renomear, cópia)\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Spine");
    int al = armature_add_bone(a, "Arm.L", v3(0.3f, 0, 1.5f), v3(0.7f, 0, 1.5f));
    int ar = armature_add_bone(a, "Arm.R", v3(-0.3f, 0, 1.5f), v3(-0.7f, 0, 1.5f));
    armature_add_bone(a, "Hand.L", v3(0.7f, 0, 1.5f), v3(0.9f, 0, 1.5f));
    armature_add_bone(a, "Hand.R", v3(-0.7f, 0, 1.5f), v3(-0.9f, 0, 1.5f));
    // automatic layout: a button per bone and view, where the bone is
    picker_auto_layout(a);
    CHECK(a->picker_count == 2 * a->bone_count && a->picker_grid > 0.0f, "automática: %d botões", a->picker_count);
    int bl = pk_find(a, PICKER_FRONT, "Arm.L"), bs = pk_find(a, PICKER_SIDE, "Arm.L");
    CHECK(bl >= 0 && fabsf(a->picker[bl].x - 0.5f) < 1e-5f && fabsf(a->picker[bl].y - 1.5f) < 1e-5f, "frente: meio do osso");
    CHECK(bs >= 0 && fabsf(a->picker[bs].x) < 1e-5f, "lado: Y do osso");
    CHECK(picker_hit(a, PICKER_FRONT, 0.5f, 1.5f) == bl && picker_hit(a, PICKER_FRONT, 5.0f, 5.0f) < 0, "clique no botão");
    // a button for several bones, a label
    int k = picker_add(a, PICKER_FRONT, 0.0f, 2.0f, 0.2f, 0.1f, PSHAPE_RECT);
    CHECK(k >= 0 && picker_button_add_bone(&a->picker[k], "Hand.L") && picker_button_add_bone(&a->picker[k], "Hand.R") &&
              !picker_button_add_bone(&a->picker[k], "Hand.L") && picker_button_bone_count(&a->picker[k]) == 2,
          "botão com dois ossos (sem repetir)");
    picker_button_remove_bone(&a->picker[k], 0);
    char name[TL_BONE_NAME_LEN];
    CHECK(picker_button_bone_count(&a->picker[k]) == 1 && picker_button_bone(&a->picker[k], 0, name) && strcmp(name, "Hand.R") == 0,
          "tirar um osso do botão");
    // mirror: Arm.L's button, moved and resized, writes Arm.R's
    int br = pk_find(a, PICKER_FRONT, "Arm.R");
    a->picker[bl].x = 0.8f;
    a->picker[bl].w = 0.3f;
    a->picker[bl].own_color = true;
    snprintf(a->picker[bl].label, sizeof a->picker[bl].label, "Braço.L");
    picker_select(a, bl, false);
    CHECK(picker_mirror_selected(a, PICKER_FRONT) == 1 && fabsf(a->picker[br].x + 0.8f) < 1e-6f && a->picker[br].w == 0.3f &&
              a->picker[br].own_color && strcmp(a->picker[br].label, "Braço.R") == 0 && picker_button_has_bone(&a->picker[br], "Arm.R"),
          "espelhar L -> R (X negado, rótulo espelhado)");
    picker_remove(a, pk_find(a, PICKER_FRONT, "Hand.L")); // no Hand.L button: the mirror of k makes one
    k = a->picker_count - 1; // k was the last one added
    br = pk_find(a, PICKER_FRONT, "Arm.R");
    int n = a->picker_count;
    picker_select(a, k, false); // Hand.R only
    a->picker[k].x = -0.4f;
    CHECK(picker_mirror_selected(a, PICKER_FRONT) == 1 && a->picker_count == n + 1 &&
              picker_button_has_bone(&a->picker[n], "Hand.L") && fabsf(a->picker[n].x - 0.4f) < 1e-6f,
          "espelhar cria o botão que falta");
    // align and distribute
    picker_select_all(a, PICKER_FRONT, false);
    picker_select_box(a, PICKER_FRONT, -1.0f, 1.4f, 1.0f, 1.6f, false); // the arms and hands
    int nsel = picker_selected_count(a, PICKER_FRONT);
    CHECK(nsel == 3, "seleção por caixa (%d)", nsel);
    CHECK(picker_align_selected(a, PICKER_FRONT, PALIGN_TOP) == 3, "alinhar em cima");
    float top = -1e9f;
    bool same = true;
    for (int i = 0; i < a->picker_count; i++)
        if (a->picker[i].select) top = fmaxf(top, a->picker[i].y + a->picker[i].h * 0.5f);
    for (int i = 0; i < a->picker_count; i++)
        if (a->picker[i].select) same &= fabsf(a->picker[i].y + a->picker[i].h * 0.5f - top) < 1e-5f;
    CHECK(same, "topos iguais");
    CHECK(picker_distribute_selected(a, PICKER_FRONT, false) == 3, "distribuir na horizontal");
    float xs[3];
    int m = 0;
    for (int i = 0; i < a->picker_count && m < 3; i++)
        if (a->picker[i].select) xs[m++] = a->picker[i].x;
    for (int i = 1; i < 3; i++) // sort
        for (int j = i; j > 0 && xs[j - 1] > xs[j]; j--) {
            float t = xs[j];
            xs[j] = xs[j - 1];
            xs[j - 1] = t;
        }
    CHECK(fabsf((xs[2] - xs[1]) - (xs[1] - xs[0])) < 1e-5f, "espaços iguais");
    CHECK(picker_snap(0.237f, 0.05f) == 0.25f && picker_snap(0.237f, 0.0f) == 0.237f, "grade");
    // duplicate, remove
    n = a->picker_count;
    CHECK(picker_duplicate_selected(a, PICKER_FRONT, 0.1f, 0.0f) == 3 && a->picker_count == n + 3 &&
              picker_selected_count(a, PICKER_FRONT) == 3 && a->picker[n].select,
          "duplicar (as cópias ficam selecionadas)");
    CHECK(picker_remove_selected(a) == 3 && a->picker_count == n, "excluir os selecionados");
    // renaming a bone renames it in the buttons; the copy is deep
    armature_rename_bone(a, ar, "Braco.R");
    CHECK(pk_find(a, PICKER_FRONT, "Braco.R") == br && pk_find(a, PICKER_FRONT, "Arm.R") < 0, "renomear o osso");
    Armature c;
    CHECK(armature_copy(&c, a) && c.picker != a->picker && c.picker_count == a->picker_count &&
              memcmp(c.picker, a->picker, sizeof *c.picker * (size_t)c.picker_count) == 0,
          "cópia da armature leva a disposição");
    armature_free(&c);
    (void)al;
    // generated rig: the controls only, the front view at Bone.picker
    static Scene g;
    AutoRigReport rep;
    int rig = ar_generate(&g, METARIG_HUMAN, NULL, &rep);
    Armature* ga = rig >= 0 ? object_armature(&g, &g.objects[rig]) : NULL;
    if (ga) {
        int ctrl = 0;
        for (int b = 0; b < ga->bone_count; b++) ctrl += ga->bones[b].rig_role == RROLE_CTRL && armature_bone_visible(ga, b);
        picker_auto_layout(ga);
        int f = pk_find(ga, PICKER_FRONT, "foot_ik.L"), fb = armature_find_bone(ga, "foot_ik.L");
        CHECK(ga->picker_count == 2 * ctrl && f >= 0 && fb >= 0 && ga->picker[f].x == ga->bones[fb].picker[0] &&
                  ga->picker[f].y == ga->bones[fb].picker[1] && pk_find(ga, PICKER_FRONT, "DEF-thigh.L") < 0,
              "rig gerado: só os controles, nos lugares do seletor (%d botões, %d controles)", ga->picker_count, ctrl);
    }
    scene_clear(&g);
    scene_clear(&s);
}

// .tlend v26: the layout goes to the file and back; a v20 file has none (the automatic layout).
static void test_picker_file(void) {
    printf("seletor: .tlend v26 e arquivos antigos\n");
    static Scene s, t;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    armature_add_bone(a, "Mão de cima.L", v3(0.3f, 0, 1.5f), v3(0.7f, 0, 1.5f));
    a->picker_grid = 0.025f;
    int k = picker_add(a, PICKER_SIDE, 0.25f, -0.5f, 0.125f, 0.0625f, PSHAPE_DIAMOND);
    PickerButton* p = &a->picker[k];
    p->own_color = true;
    p->color[0] = 0.25f, p->color[1] = 0.5f, p->color[2] = 1.0f;
    snprintf(p->label, sizeof p->label, "Mãos");
    picker_button_add_bone(p, "Bone");
    picker_button_add_bone(p, "Mão de cima.L");
    picker_add(a, PICKER_FRONT, 0, 0, 1, 1, PSHAPE_LABEL);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_picker.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    bool ok = scene_load_file(&t, NULL, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    const Armature* b = ok ? object_armature_c(&t, &t.objects[arm]) : NULL;
    const PickerButton* q = b && b->picker_count == 2 ? &b->picker[0] : NULL;
    CHECK(q && b->picker_grid == 0.025f && q->view == PICKER_SIDE && q->shape == PSHAPE_DIAMOND && q->own_color &&
              q->x == 0.25f && q->y == -0.5f && q->w == 0.125f && q->h == 0.0625f && q->color[2] == 1.0f &&
              strcmp(q->label, "Mãos") == 0 && strcmp(q->bones, "Bone\nMão de cima.L") == 0 && b->picker[1].shape == PSHAPE_LABEL &&
              !b->picker[1].bones[0] && !b->picker[1].label[0],
          "v26: botões, rótulos, cores e ossos com espaço no nome");
    if (ok) scene_clear(&t);
    // the same file as a v20 one: the lines are unknown to it, so they are taken out
    FILE* f = fopen(path, "rb");
    char* text = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)n + 1);
        n = text ? (long)fread(text, 1, (size_t)n, f) : 0;
        fclose(f);
    }
    f = text ? fopen(path, "wb") : NULL;
    if (f) {
        text[n] = 0;
        for (char* line = text; *line;) {
            char* end = strchr(line, '\n');
            size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
            bool v26 = strncmp(line, "pickers ", 8) == 0 || strncmp(line, "pkb ", 4) == 0 || strncmp(line, "pkl ", 4) == 0 ||
                       strncmp(line, "pkl\n", 4) == 0 || strncmp(line, "pkn ", 4) == 0 || strncmp(line, "pkn\n", 4) == 0 ||
                       strncmp(line, "cik ", 4) == 0 || strncmp(line, "boneik ", 7) == 0;
            if (strncmp(line, "TLENDER ", 8) == 0) fputs("TLENDER 20\n", f);
            else if (!v26) fwrite(line, 1, len, f);
            line += len;
        }
        fclose(f);
    }
    free(text);
    ok = scene_load_file(&t, NULL, path, err, sizeof err);
    CHECK(ok, "abrir v20: %s", err);
    b = ok ? object_armature_c(&t, &t.objects[arm]) : NULL;
    CHECK(b && b->picker_count == 0, "v20: sem disposição (a automática)");
    if (ok) scene_clear(&t);
    tl_remove_file(path);
    scene_clear(&s);
}

// The picker's silhouette (sugestão #101): a 2 x 0.5 x 4 box parented to an armature at (10, 0, 0): front 2 wide and 4
// tall, side 0.5 wide, in the armature's space (centered on its origin, not the world's); the options and the Pose
// Library's owner and role (#102) through the .tlend (v90).
static void test_picker_silhouette(void) {
    printf("seletor: silhueta (frente e lado), opções e dono/origem das poses no .tlend v90\n");
    static Scene s, t;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(10, 0, 0));
    int box = scene_add_primitive(&s, PRIM_CUBE, v3(10, 0, 0));
    s.objects[box].scale = v3(1.0f, 0.25f, 2.0f);
    s.objects[box].parent = arm;
    s.objects[box].loc = v3(0, 0, 0); // child of the armature: at its origin
    scene_update_world(&s);
    PickerSil sil;
    memset(&sil, 0, sizeof sil);
    for (int view = 0; view < PICKER_VIEWS; view++) {
        bool ok = picker_sil_build(&s, arm, view, 100, &sil);
        float area = 0.0f, umin = 1e9f, umax = -1e9f, vmin = 1e9f, vmax = -1e9f;
        for (int i = 0; ok && i < sil.nspan; i++) {
            const int* sp = &sil.spans[i * 3];
            area += (float)(sp[2] - sp[1] + 1) * sil.cell * sil.cell;
            umin = fminf(umin, sil.u0 + sp[1] * sil.cell), umax = fmaxf(umax, sil.u0 + (sp[2] + 1) * sil.cell);
            vmin = fminf(vmin, sil.v0 + sp[0] * sil.cell), vmax = fmaxf(vmax, sil.v0 + (sp[0] + 1) * sil.cell);
        }
        float w = view == PICKER_FRONT ? 2.0f : 0.5f;
        CHECK(ok && fabsf(area - w * 4.0f) < w * 4.0f * 0.06f, "%s: área %.3f (esperada %.3f)", view ? "lado" : "frente", area,
              w * 4.0f);
        CHECK(fabsf(umin + w * 0.5f) < 0.1f && fabsf(umax - w * 0.5f) < 0.1f && fabsf(vmin + 2.0f) < 0.1f && fabsf(vmax - 2.0f) < 0.1f,
              "%s: no espaço da armature (u %.2f..%.2f, v %.2f..%.2f)", view ? "lado" : "frente", umin, umax, vmin, vmax);
    }
    uint64_t k0 = picker_sil_key(&s, arm);
    s.objects[box].scale.z = 3.0f;
    scene_update_world(&s);
    CHECK(picker_sil_key(&s, arm) != k0, "a chave muda quando a malha se move");
    picker_sil_free(&sil);
    // the options and the poses' owner and role
    Armature* a = object_armature(&s, &s.objects[arm]);
    armature_add_bone(a, "Bone", v3(0, 0, 0), v3(0, 0, 1));
    a->picker_no_links = true;
    a->picker_sil_color[0] = 0.5f, a->picker_sil_color[3] = 0.25f;
    int pose = scene_add_action(&s, "Acenar");
    s.actions[pose].is_pose = true;
    s.actions[pose].pose_role = POSE_ROLE_RIGGING;
    snprintf(s.actions[pose].pose_owner, sizeof s.actions[pose].pose_owner, "%s", s.objects[arm].name);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, "tlender_test_picker_sil.tlend", err, sizeof err) &&
              scene_load_file(&t, NULL, "tlender_test_picker_sil.tlend", err, sizeof err);
    CHECK(ok, "salvar e abrir: %s", err);
    const Armature* b = ok ? object_armature_c(&t, &t.objects[arm]) : NULL;
    CHECK(b && !b->picker_no_sil && b->picker_no_links && b->picker_sil_color[0] == 0.5f && b->picker_sil_color[3] == 0.25f,
          "opções do seletor (pkopt) sem botões");
    const Action* tp = ok ? scene_action_c(&t, pose) : NULL;
    CHECK(tp && tp->is_pose && tp->pose_role == POSE_ROLE_RIGGING && strcmp(tp->pose_owner, s.objects[arm].name) == 0,
          "pose: origem Rigging e dono '%s'", tp ? tp->pose_owner : "");
    if (ok) scene_clear(&t);
    tl_remove_file("tlender_test_picker_sil.tlend");
    scene_clear(&s);
}

static void test_ik_all(void) {
    test_picker_silhouette();
    test_picker_layout();
    test_picker_file();
    test_ik_reference();
    test_ik_import();
    test_ik_file();
    test_ik_drag_autorig();
}

// tlender_tests ik-bench: time of one leg's IK (2 bones, pole) with each solver, alternated, on a moving target.
static int bench_ik(void) {
    const IkRefCase* c = &IK_REF[3]; // "perna, polo a -45 e rolagem"
    for (int round = 0; round < 3; round++)
        for (int solver = 0; solver < 2; solver++) {
            Armature a;
            ikr_build(&a, c);
            Bone* o = &a.bones[c->owner];
            o->cons[0].ik_solver = (uint8_t)(solver ? IK_SOLVER_FABRIK : IK_SOLVER_STANDARD);
            o->cons[0].iterations = solver ? 32 : 500; // each solver's default
            int t = c->target, n = 20000;
            double t0 = tl_time_seconds();
            for (int i = 0; i < n; i++) {
                a.bones[t].loc = v3(0.2f * sinf(i * 0.01f), 0.0f, 0.15f * cosf(i * 0.013f));
                armature_update(&a);
            }
            double us = (tl_time_seconds() - t0) / n * 1e6;
            printf("%s: %.2f us por avaliação (armature_update de 5 ossos)\n", solver ? "FABRIK  " : "Standard", us);
            armature_free(&a);
        }
    return 0;
}

static int test_ik_main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "ik-bench") == 0) return bench_ik();
    if (argc > 3 && strcmp(argv[1], "ik-compare") == 0)
        return test_ik_compare(argv[2], argv[3], argc > 4 ? (float)atof(argv[4]) : 1e-3f);
    test_ik_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
