// X-axis symmetry of armatures and actions (included by test_core.c; `tlender_tests mirror` runs only these):
// Symmetrize, Auto-Name, Flip Names and the mirrored pose against Blender 5.1 (tools: the values below came from
// bpy.ops.armature.symmetrize / autoside_names and pose.paste(flipped=True) on the same rig), the X-Axis Mirror of Edit
// Mode, the exact conversion for rests that aren't mirror images, Mirror Animation (twice = identity, half a cycle
// of a walk, resampled bones) and the .tlend v12 line.
#include "anim_mirror.h"
#include "armature_mirror.h"

static bool mnear(float a, float b, float eps) { return fabsf(a - b) <= eps; }
static bool mnear3(vec3 a, vec3 b, float eps) { return mnear(a.x, b.x, eps) && mnear(a.y, b.y, eps) && mnear(a.z, b.z, eps); }

// M m M, M = scale -1 on X (the mirror image of an armature-space matrix).
static mat4 mirror_mat(mat4 m) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            if ((c == 0) != (r == 0)) m.m[c * 4 + r] = -m.m[c * 4 + r];
    return m;
}

static float mirror_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static int mbone(Armature* a, const char* name, vec3 h, vec3 t, float roll, int parent, bool connected) {
    int b = armature_add_bone(a, name, h, t);
    a->bones[b].roll = roll;
    if (parent >= 0) armature_set_bone_parent(a, b, parent, connected);
    return b;
}

// The rig of the Blender script: Spine, Arm.L (roll 0.3) under it, Forearm.L connected, Hand_IK.L and Pole.L.
static void blender_rig(Armature* a) {
    armature_init(a);
    int sp = mbone(a, "Spine", v3(0, 0, 1), v3(0, 0, 1.6f), 0.0f, -1, false);
    int arm = mbone(a, "Arm.L", v3(0.2f, 0, 1.5f), v3(0.7f, 0.1f, 1.4f), 0.3f, sp, false);
    int fo = mbone(a, "Forearm.L", v3(0.7f, 0.1f, 1.4f), v3(1.1f, -0.1f, 1.3f), -0.2f, arm, true);
    mbone(a, "Hand_IK.L", v3(1.1f, -0.1f, 1.3f), v3(1.3f, -0.1f, 1.3f), 0.1f, -1, false);
    mbone(a, "Pole.L", v3(0.7f, 0.8f, 1.4f), v3(0.7f, 0.8f, 1.6f), 0.0f, -1, false);
    Bone* f = &a->bones[fo];
    int c = bone_constraint_add(f, CON_IK);
    snprintf(f->cons[c].target, sizeof f->cons[c].target, "Hand_IK.L");
    snprintf(f->cons[c].pole, sizeof f->cons[c].pole, "Pole.L");
    f->cons[c].pole_angle = 0.5f;
    f->cons[c].chain = 2;
    c = bone_constraint_add(f, CON_LIMIT_ROTATION);
    f->cons[c].axis[1] = true;
    f->cons[c].min[1] = -0.2f;
    f->cons[c].max[1] = 0.6f;
    Bone* ab = &a->bones[arm];
    c = bone_constraint_add(ab, CON_LIMIT_LOCATION);
    ab->cons[c].axis[0] = true;
    ab->cons[c].min[0] = 0.1f;
    ab->cons[c].max[0] = 0.4f;
    ab->color = 4;
    ab->shape = BSHAPE_CIRCLE;
    ab->shape_scale = 1.7f;
    ab->collections = 5u;
    ab->lock_rot[1] = true;
    armature_update(a);
}

static void test_mirror_names(void) {
    printf("espelho: nomes\n");
    char out[TL_BONE_NAME_LEN];
    // Blender 5.1 autoside_names on A (+X), B (-X), C (head on the axis, tail -X), D (on the axis), E.R (+X), F.Top (+X).
    CHECK(bone_autoside_name("A", 0.3f, 0.5f, out, sizeof out) && strcmp(out, "A.L") == 0, "A -> A.L (%s)", out);
    CHECK(bone_autoside_name("B", -0.3f, -0.5f, out, sizeof out) && strcmp(out, "B.R") == 0, "B -> B.R (%s)", out);
    CHECK(bone_autoside_name("C", 0.0f, -0.2f, out, sizeof out) && strcmp(out, "C.R") == 0, "C pela cauda -> C.R (%s)", out);
    CHECK(!bone_autoside_name("D", 0.0f, 0.0f, out, sizeof out) && strcmp(out, "D") == 0, "D no eixo fica (%s)", out);
    CHECK(bone_autoside_name("E.R", 0.4f, 0.4f, out, sizeof out) && strcmp(out, "E.L") == 0, "E.R em +X -> E.L (%s)", out);
    CHECK(bone_autoside_name("F.Top", 0.4f, 0.6f, out, sizeof out) && strcmp(out, "F.L") == 0, "F.Top -> F.L (%s)", out);

    // Flip Names on a scene: the bones swap, and the vertex groups and action curves follow them.
    static Scene s;
    scene_init_empty(&s);
    int ao = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ao]);
    armature_rename_bone(a, 0, "Arm.L");
    a->bones[0].head = v3(0.2f, 0, 1);
    a->bones[0].tail = v3(0.6f, 0, 1);
    int r = armature_add_bone(a, "Arm.R", v3(-0.2f, 0, 1), v3(-0.6f, 0, 1));
    int h = armature_add_bone(a, "Hand.L", v3(0.6f, 0, 1), v3(0.8f, 0, 1));
    int mo = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    mesh_vgroup_add(m, "Arm.L");
    mesh_vgroup_add(m, "Hand.L");
    s.objects[mo].deform_armature = ao;
    Action* act = anim_object_action(&s, ao, 0, true);
    fcurve_insert(action_ensure_curve(act, "Arm.L", CH_LOC_X, ""), 1, 0.5f);
    fcurve_insert(action_ensure_curve(act, "Hand.L", CH_LOC_Y, ""), 1, 0.25f);
    armature_select_all(a, 0, false);
    int n = scene_bones_flip_names(&s, a);
    act = anim_object_action(&s, ao, 0, false);
    CHECK(n == 3, "3 ossos invertidos (%d)", n);
    CHECK(strcmp(a->bones[0].name, "Arm.R") == 0 && strcmp(a->bones[r].name, "Arm.L") == 0 && strcmp(a->bones[h].name, "Hand.R") == 0,
          "o par troca de nome sem .001 (%s, %s, %s)", a->bones[0].name, a->bones[r].name, a->bones[h].name);
    CHECK(mesh_vgroup_find(m, "Arm.R") == 0 && mesh_vgroup_find(m, "Hand.R") == 1 && mesh_vgroup_find(m, "Arm.L") < 0,
          "grupos de vértices seguem os ossos");
    CHECK(action_find_curve(act, "Arm.R", CH_LOC_X, "") && action_find_curve(act, "Hand.R", CH_LOC_Y, "") &&
              !action_find_curve(act, "Arm.L", CH_LOC_X, ""),
          "curvas da action seguem os ossos");
    // Auto-Name through the scene: by side.
    armature_select_all(a, 1, false);
    int c = armature_add_bone(a, "Finger", v3(-0.9f, 0, 1), v3(-1.0f, 0, 1));
    a->bones[c].select = true;
    CHECK(scene_bones_autoname(&s, a) == 1 && strcmp(a->bones[c].name, "Finger.R") == 0, "nomes automáticos (%s)", a->bones[c].name);
    char l[TL_BONE_NAME_LEN], rr[TL_BONE_NAME_LEN];
    armature_pair_names(a, "Arm.L", l, rr);
    CHECK(strcmp(l, "Arm.L.001") == 0 && strcmp(rr, "Arm.R.001") == 0, "par de nomes livre (%s / %s)", l, rr);
    scene_clear(&s);
}

static void test_mirror_symmetrize(void) {
    printf("espelho: simetrizar\n");
    static Armature a;
    blender_rig(&a);
    for (int b = 1; b < a.bone_count; b++) a.bones[b].select = true; // all but Spine
    int n = armature_symmetrize(&a, -1);
    CHECK(n == 4, "4 ossos criados (%d)", n);
    int ar = armature_find_bone(&a, "Arm.R"), fr = armature_find_bone(&a, "Forearm.R");
    int hr = armature_find_bone(&a, "Hand_IK.R"), pr = armature_find_bone(&a, "Pole.R");
    CHECK(ar >= 0 && fr >= 0 && hr >= 0 && pr >= 0, "nomes espelhados");
    if (ar < 0 || fr < 0 || hr < 0 || pr < 0) return;
    // Blender 5.1: Arm.R (-0.2,0,1.5)-(-0.7,0.1,1.4) roll -0.3 parent Spine; Forearm.R roll 0.2 connected to Arm.R.
    Bone* A = &a.bones[ar];
    Bone* F = &a.bones[fr];
    CHECK(mnear3(A->head, v3(-0.2f, 0, 1.5f), 1e-6f) && mnear3(A->tail, v3(-0.7f, 0.1f, 1.4f), 1e-6f) && mnear(A->roll, -0.3f, 1e-6f),
          "Arm.R como no Blender");
    CHECK(A->parent == armature_find_bone(&a, "Spine") && !A->connected, "pai central mantido");
    CHECK(F->parent == ar && F->connected && mnear(F->roll, 0.2f, 1e-6f), "Forearm.R conectado ao Arm.R, rolagem 0,2");
    CHECK(a.bones[hr].parent < 0 && mnear(a.bones[hr].roll, -0.1f, 1e-6f), "Hand_IK.R sem pai, rolagem -0,1");
    CHECK(arm_mirror_rest_symmetric(&a.bones[armature_find_bone(&a, "Arm.L")], A), "repousos espelhados");
    // Constraints: targets mirrored, limits flipped as Blender (Limit Rotation Y [-0.6, 0.2], Limit Location X
    // [-0.4, -0.1]); the pole angle as Blender's Symmetrize gives it (-180 - angle, wrapped: pi - 0.5).
    const BoneConstraint* ik = &F->cons[0];
    CHECK(ik->type == CON_IK && strcmp(ik->target, "Hand_IK.R") == 0 && strcmp(ik->pole, "Pole.R") == 0 &&
              mnear(ik->pole_angle, TL_PI - 0.5f, 1e-5f),
          "IK espelhado (%s, %s, %.3f)", ik->target, ik->pole, ik->pole_angle);
    CHECK(F->cons[1].type == CON_LIMIT_ROTATION && mnear(F->cons[1].min[1], -0.6f, 1e-6f) && mnear(F->cons[1].max[1], 0.2f, 1e-6f),
          "Limit Rotation Y [-0,6, 0,2]");
    CHECK(A->cons[0].type == CON_LIMIT_LOCATION && mnear(A->cons[0].min[0], -0.4f, 1e-6f) && mnear(A->cons[0].max[0], -0.1f, 1e-6f),
          "Limit Location X [-0,4, -0,1]");
    CHECK(A->color == 4 && A->shape == BSHAPE_CIRCLE && mnear(A->shape_scale, 1.7f, 1e-6f) && A->collections == 5u && A->lock_rot[1],
          "cor, forma, coleções e travas copiadas");
    // Again: the existing mirrors are updated, nothing new.
    a.bones[ar].roll = 1.0f;
    int count = a.bone_count;
    armature_select_all(&a, 1, true);
    a.bones[armature_find_bone(&a, "Arm.L")].select = true;
    CHECK(armature_symmetrize(&a, -1) == 1 && a.bone_count == count && mnear(a.bones[ar].roll, -0.3f, 1e-6f),
          "simetrizar de novo atualiza o espelho existente");
    // Both of a pair selected: the source is on -X (Blender's default direction).
    armature_select_all(&a, 1, true);
    a.bones[ar].roll = 0.7f;
    a.bones[ar].select = a.bones[armature_find_bone(&a, "Arm.L")].select = true;
    armature_symmetrize(&a, -1);
    CHECK(mnear(a.bones[armature_find_bone(&a, "Arm.L")].roll, -0.7f, 1e-6f), "par selecionado: -X para +X");

    // The mirrored IK chain poses as the mirror image of the original.
    armature_select_all(&a, 1, true);
    a.bones[ar].roll = -0.3f;
    a.bones[armature_find_bone(&a, "Arm.L")].roll = 0.3f;
    a.revision++;
    armature_update(&a);
    const ArmMirrorMap* map = armature_mirror_map(&a);
    int hl = armature_find_bone(&a, "Hand_IK.L");
    a.bones[hl].loc = v3(0.1f, -0.25f, 0.2f);
    float q[4] = { 0.95f, 0.1f, -0.2f, 0.15f };
    quat_normalize(q);
    memcpy(a.bones[hl].quat, q, sizeof q);
    vec3 loc = a.bones[hl].loc, sc = a.bones[hl].scale;
    arm_mirror_channel(map, hl, &loc, q, &sc, NULL);
    a.bones[hr].loc = loc;
    memcpy(a.bones[hr].quat, q, sizeof q);
    armature_update(&a);
    float d = mirror_mat_diff(a.bones[fr].pose, mirror_mat(a.bones[armature_find_bone(&a, "Forearm.L")].pose));
    float d2 = mirror_mat_diff(a.bones[ar].pose, mirror_mat(a.bones[armature_find_bone(&a, "Arm.L")].pose));
    CHECK(d < 1e-4f && d2 < 1e-4f, "cadeia IK espelhada = imagem espelhada (%.2g, %.2g)", d, d2);
    armature_free(&a);
}

static void test_mirror_pose(void) {
    printf("espelho: pose\n");
    static Armature a;
    blender_rig(&a);
    for (int b = 0; b < a.bone_count; b++) a.bones[b].con_count = 0;
    a.bones[1].select = true;
    armature_symmetrize(&a, -1);
    int al = armature_find_bone(&a, "Arm.L"), ar = armature_find_bone(&a, "Arm.R");
    const ArmMirrorMap* map = armature_mirror_map(&a);
    CHECK(map->pair[al] == ar && map->pair[ar] == al && map->pair[0] == 0, "pares pelo nome; Spine é central");
    CHECK(map->symmetric[al] && map->symmetric[ar], "par simétrico: a regra rápida do canal");
    // Blender's Paste Flipped of loc (0.1, 0.2, 0.3), quat (0.9, 0.1, 0.2, 0.3) normalized, scale (1, 1.5, 0.8).
    Bone* L = &a.bones[al];
    L->loc = v3(0.1f, 0.2f, 0.3f);
    float q[4] = { 0.9f, 0.1f, 0.2f, 0.3f };
    quat_normalize(q);
    memcpy(L->quat, q, sizeof q);
    L->scale = v3(1.0f, 1.5f, 0.8f);
    vec3 loc = L->loc, sc = L->scale;
    arm_mirror_channel(map, al, &loc, q, &sc, NULL);
    CHECK(mnear3(loc, v3(-0.1f, 0.2f, 0.3f), 1e-6f) && mnear3(sc, v3(1.0f, 1.5f, 0.8f), 1e-6f), "loc e escala como no Blender");
    CHECK(mnear(q[0], 0.92338f, 2e-5f) && mnear(q[1], 0.102598f, 2e-5f) && mnear(q[2], -0.205196f, 2e-5f) && mnear(q[3], -0.307794f, 2e-5f),
          "quatérnio como no Blender (%.5f %.5f %.5f %.5f)", q[0], q[1], q[2], q[3]);
    Bone* R = &a.bones[ar];
    R->loc = loc;
    memcpy(R->quat, q, sizeof q);
    R->scale = sc;
    armature_update(&a);
    // PoseBone.matrix of Blender 5.1 for both (row by row).
    static const float BL[16] = { 0.641524f, 1.10873f, 0.164145f, 0.473538f, -0.559754f, 0.950933f, -0.426915f, -0.089278f,
                                  -0.52452f, 0.341241f, 0.656354f, 1.739179f, 0, 0, 0, 1 };
    static const float BR[16] = { 0.641525f, -1.108729f, -0.164145f, -0.473538f, 0.559754f, 0.950933f, -0.426915f, -0.089278f,
                                  0.524521f, 0.341242f, 0.656353f, 1.739179f, 0, 0, 0, 1 };
    mat4 bl, br;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            bl.m[c * 4 + r] = BL[r * 4 + c];
            br.m[c * 4 + r] = BR[r * 4 + c];
        }
    float dl = mirror_mat_diff(L->pose, bl), dr = mirror_mat_diff(R->pose, br);
    CHECK(dl < 2e-5f && dr < 2e-5f, "matrizes de pose iguais às do Blender (L %.2g, R %.2g)", dl, dr);

    // Rests that are not mirror images (the same roll on both legs): the exact conversion keeps the mirror image.
    static Armature n;
    armature_init(&n);
    int ll = mbone(&n, "Leg.L", v3(0.3f, 0.05f, 1.0f), v3(0.35f, 0.1f, 0.2f), 0.4f, -1, false);
    int lr = mbone(&n, "Leg.R", v3(-0.3f, 0.05f, 1.0f), v3(-0.35f, 0.1f, 0.2f), 0.4f, -1, false);
    armature_update(&n);
    const ArmMirrorMap* nm = armature_mirror_map(&n);
    CHECK(!nm->symmetric[ll] && !nm->symmetric[lr], "rolagens iguais: não simétrico");
    Bone* NL = &n.bones[ll];
    NL->loc = v3(0.05f, -0.1f, 0.2f);
    float q2[4] = { 0.8f, 0.3f, -0.4f, 0.2f };
    quat_normalize(q2);
    memcpy(NL->quat, q2, sizeof q2);
    loc = NL->loc;
    sc = NL->scale;
    arm_mirror_channel(nm, ll, &loc, q2, &sc, NULL);
    n.bones[lr].loc = loc;
    memcpy(n.bones[lr].quat, q2, sizeof q2);
    n.bones[lr].scale = sc;
    armature_update(&n);
    mat4 il, ir;
    mat4_inverse(n.bones[ll].rest, &il);
    mat4_inverse(n.bones[lr].rest, &ir);
    // The deviation from the rest, in armature space, mirrors exactly.
    float dd = mirror_mat_diff(mat4_mul(n.bones[lr].pose, ir), mirror_mat(mat4_mul(n.bones[ll].pose, il)));
    CHECK(dd < 1e-5f, "conversão exata pelo repouso (%.2g)", dd);
    // Twice: the channel comes back.
    arm_mirror_channel(nm, lr, &loc, q2, &sc, NL->quat);
    CHECK(mnear3(loc, NL->loc, 1e-5f) && mnear(q2[0], NL->quat[0], 1e-5f) && mnear(q2[2], NL->quat[2], 1e-5f), "duas vezes = identidade");
    // Cache: same map until the rest changes.
    const ArmMirrorMap* again = armature_mirror_map(&n);
    n.bones[lr].roll = -0.4f;
    n.revision++;
    const ArmMirrorMap* changed = armature_mirror_map(&n);
    CHECK(again == nm && changed->symmetric[lr], "cache refeito quando o repouso muda");
    armature_free(&n);
    armature_free(&a);
}

static void test_mirror_edit(void) {
    printf("espelho: modo edição\n");
    static Armature a;
    armature_init(&a);
    int sp = mbone(&a, "Spine", v3(0, 0, 1), v3(0, 0, 1.6f), 0.0f, -1, false);
    int al = mbone(&a, "Arm.L", v3(0.2f, 0, 1.5f), v3(0.7f, 0, 1.5f), 0.2f, sp, false);
    int ar = mbone(&a, "Arm.R", v3(-0.2f, 0, 1.5f), v3(-0.7f, 0, 1.5f), -0.2f, sp, false);
    int hr = mbone(&a, "Hand.R", v3(-0.7f, 0, 1.5f), v3(-0.9f, 0, 1.5f), 0.0f, ar, true);
    uint8_t moved[8] = { 0 };
    a.bones[al].tail = v3(0.9f, 0.2f, 1.3f);
    a.bones[al].roll = 0.5f;
    moved[al] = 2;
    armature_edit_mirror_update(&a, moved, -1);
    CHECK(mnear3(a.bones[ar].tail, v3(-0.9f, 0.2f, 1.3f), 1e-6f) && mnear(a.bones[ar].roll, -0.5f, 1e-6f),
          "cauda e rolagem espelhadas");
    CHECK(mnear3(a.bones[hr].head, a.bones[ar].tail, 1e-6f), "filho conectado do espelho acompanha");
    CHECK(mnear3(a.bones[ar].head, v3(-0.2f, 0, 1.5f), 1e-6f), "a cabeça parada fica");
    // Both moved: the preferred (active) one leads.
    a.bones[al].head = v3(0.3f, 0, 1.5f);
    a.bones[ar].head = v3(-0.1f, 0.5f, 1.5f);
    moved[al] = moved[ar] = 1;
    armature_edit_mirror_update(&a, moved, ar);
    CHECK(mnear3(a.bones[al].head, v3(0.1f, 0.5f, 1.5f), 1e-6f), "o ativo comanda o par");
    // Selecting the mirrors (delete, parent clear).
    armature_select_all(&a, 1, true);
    a.bones[al].select = a.bones[al].select_tail = true;
    CHECK(armature_select_mirrored(&a, true) == 1 && a.bones[ar].select && a.bones[ar].select_tail, "selecionar espelho");
    // Extrude with X mirror: the mirror grows too, the names a pair.
    armature_select_all(&a, 1, true);
    a.bones[al].select_tail = true;
    int before = a.bone_count;
    CHECK(armature_extrude_mirrored(&a, false) == 2 && a.bone_count == before + 2, "extrusão espelhada cria 2 ossos");
    int nl = armature_find_bone(&a, "Arm.L.001"), nr = armature_find_bone(&a, "Arm.R.001");
    CHECK(nl >= 0 && nr >= 0 && a.bones[nl].parent == al && a.bones[nr].parent == ar && a.bones[nl].select_tail &&
              !a.bones[nr].select_tail,
          "Arm.L.001 / Arm.R.001 nos pais certos, só o original selecionado");
    // Forked (Shift+E) from the central spine.
    armature_select_all(&a, 1, true);
    a.bones[sp].select_tail = true;
    before = a.bone_count;
    CHECK(armature_extrude_mirrored(&a, true) == 2, "extrudar bifurcado");
    int fl = armature_find_bone(&a, "Spine_L"), fr = armature_find_bone(&a, "Spine_R");
    CHECK(fl >= 0 && fr >= 0 && a.bones[fl].parent == sp && a.bones[fr].parent == sp && a.active == fl, "Spine_L / Spine_R");
    armature_free(&a);
}

// --- Actions ---------------------------------------------------------------------------------------------------------

static bool curves_equal(const FCurve* a, const FCurve* b, float eps) {
    if (!a || !b || a->count != b->count || a->pre != b->pre || a->post != b->post) return false;
    if (!mnear(a->noise_strength, b->noise_strength, eps)) return false;
    for (int k = 0; k < a->count; k++) {
        const BezKey* x = &a->keys[k];
        const BezKey* y = &b->keys[k];
        if (!mnear(x->frame, y->frame, eps) || !mnear(x->value, y->value, eps) || !mnear(x->ly, y->ly, eps) ||
            !mnear(x->ry, y->ry, eps) || !mnear(x->lx, y->lx, eps) || !mnear(x->rx, y->rx, eps) || x->interp != y->interp ||
            x->type != y->type || x->hl != y->hl || x->hr != y->hr)
            return false;
    }
    return true;
}

static bool actions_equal(const Action* a, const Action* b, float eps) {
    if (a->curve_count != b->curve_count) return false;
    for (int i = 0; i < a->curve_count; i++) {
        const FCurve* c = &a->curves[i];
        if (!curves_equal(c, action_find_curve_c(b, c->bone, c->channel, c->prop), eps)) return false;
    }
    return true;
}

static float curves_eval_diff(const FCurve* a, const FCurve* b, float f0, float f1) {
    float d = 0.0f;
    for (float f = f0; f <= f1 + 1e-4f; f += 0.25f) d = fmaxf(d, fabsf(fcurve_eval(a, f) - fcurve_eval(b, f)));
    return d;
}

static void keys3(FCurve* c, float v1, float v2, float v3_) {
    fcurve_insert(c, 1, v1);
    fcurve_insert(c, 10, v2);
    int k = fcurve_insert_ex(c, 20, v3_, INTERP_LINEAR, KEYTYPE_BREAKDOWN);
    c->keys[k].easing = EASE_IN;
    fcurve_handles_recalc(c);
}

static void test_mirror_action(void) {
    printf("espelho: actions\n");
    static Armature a;
    blender_rig(&a);
    for (int b = 0; b < a.bone_count; b++) a.bones[b].con_count = 0;
    for (int b = 1; b < a.bone_count; b++) a.bones[b].select = true;
    armature_symmetrize(&a, -1);
    armature_select_all(&a, 1, true);
    Action act, orig;
    action_init(&act, "Andar");
    keys3(action_ensure_curve(&act, "", CH_LOC_X, ""), 0.0f, 1.0f, 2.0f);
    keys3(action_ensure_curve(&act, "Spine", CH_ROT_Z, ""), 0.1f, -0.2f, 0.05f);
    keys3(action_ensure_curve(&act, "Arm.L", CH_LOC_X, ""), 0.5f, 1.0f, 0.2f);
    keys3(action_ensure_curve(&act, "Arm.L", CH_ROT_Y, ""), 0.1f, 0.3f, -0.1f);
    keys3(action_ensure_curve(&act, "Arm.L", CH_ROT_W, ""), 0.99f, 0.95f, 0.98f);
    keys3(action_ensure_curve(&act, "Arm.L", CH_PROP, "con0"), 1.0f, 0.0f, 0.5f);
    keys3(action_ensure_curve(&act, "Arm.R", CH_LOC_Y, ""), 0.0f, 0.3f, 0.0f);
    FCurve* noisy = action_ensure_curve(&act, "Forearm.L", CH_ROT_Z, "");
    keys3(noisy, 0.0f, 0.2f, 0.1f);
    noisy->noise_strength = 0.1f;
    noisy->post = EXTRAP_CYCLE;
    action_copy(&orig, &act);
    MirrorActionOptions opt = { false, true, 0.0f };
    MirrorActionReport rep;
    anim_mirror_action(&act, &a, &opt, &rep);
    const FCurve* rx = action_find_curve_c(&act, "Arm.R", CH_LOC_X, "");
    const FCurve* lx = action_find_curve_c(&orig, "Arm.L", CH_LOC_X, "");
    CHECK(rx && rx->count == 3 && mnear(rx->keys[0].value, -0.5f, 1e-6f) && mnear(rx->keys[1].ry, -lx->keys[1].ry, 1e-6f),
          "loc X vai para o Arm.R com o sinal e as alças invertidos");
    CHECK(rx && rx->keys[2].interp == INTERP_LINEAR && rx->keys[2].type == KEYTYPE_BREAKDOWN && rx->keys[2].easing == EASE_IN,
          "interpolação, tipo de key e easing ficam");
    const FCurve* ry = action_find_curve_c(&act, "Arm.R", CH_ROT_Y, "");
    const FCurve* rw = action_find_curve_c(&act, "Arm.R", CH_ROT_W, "");
    CHECK(ry && mnear(ry->keys[1].value, -0.3f, 1e-6f) && rw && mnear(rw->keys[1].value, 0.95f, 1e-6f), "quatérnio: y troca, w não");
    const FCurve* ly = action_find_curve_c(&act, "Arm.L", CH_LOC_Y, "");
    CHECK(ly && mnear(ly->keys[1].value, 0.3f, 1e-6f) && !action_find_curve_c(&act, "Arm.L", CH_LOC_X, ""), "o lado R vai para o L");
    const FCurve* pr = action_find_curve_c(&act, "Arm.R", CH_PROP, "con0");
    CHECK(pr && mnear(pr->keys[0].value, 1.0f, 1e-6f), "propriedade só troca de lado");
    const FCurve* sz = action_find_curve_c(&act, "Spine", CH_ROT_Z, "");
    const FCurve* ox = action_find_curve_c(&act, "", CH_LOC_X, "");
    CHECK(sz && mnear(sz->keys[1].value, 0.2f, 1e-6f) && ox && mnear(ox->keys[2].value, -2.0f, 1e-6f), "osso central e objeto invertem");
    const FCurve* nr = action_find_curve_c(&act, "Forearm.R", CH_ROT_Z, "");
    const FCurve* nl = action_find_curve_c(&orig, "Forearm.L", CH_ROT_Z, "");
    CHECK(nr && nr->post == EXTRAP_CYCLE && mnear(fcurve_eval(nr, 37.3f), -fcurve_eval(nl, 37.3f), 1e-5f),
          "ruído e extrapolação acompanham");
    anim_mirror_action(&act, &a, &opt, &rep);
    CHECK(actions_equal(&act, &orig, 1e-6f), "espelhar duas vezes = a action original");
    // Without the root and the object: Spine (a root) and the object's curves stay.
    opt.include_root = false;
    anim_mirror_action(&act, &a, &opt, &rep);
    CHECK(curves_equal(action_find_curve(&act, "Spine", CH_ROT_Z, ""), action_find_curve(&orig, "Spine", CH_ROT_Z, ""), 1e-6f) &&
              curves_equal(action_find_curve(&act, "", CH_LOC_X, ""), action_find_curve(&orig, "", CH_LOC_X, ""), 1e-6f),
          "sem a raiz: o objeto e o Spine ficam");
    anim_mirror_action(&act, &a, &opt, &rep);
    // Selected only: Arm.R selected takes its pair, the rest stays.
    opt.include_root = true;
    opt.selected_only = true;
    a.bones[armature_find_bone(&a, "Arm.R")].select = true;
    anim_mirror_action(&act, &a, &opt, &rep);
    CHECK(action_find_curve(&act, "Arm.R", CH_LOC_X, "") && action_find_curve(&act, "Forearm.L", CH_ROT_Z, "") &&
              curves_equal(action_find_curve(&act, "Spine", CH_ROT_Z, ""), action_find_curve(&orig, "Spine", CH_ROT_Z, ""), 1e-6f),
          "só os selecionados e seus espelhos");
    action_free(&act);
    action_free(&orig);
    armature_free(&a);
}

// A walk cycle (frames 1-33) whose right side is the left one mirrored half a cycle later: mirroring with an offset
// of 16 frames gives the same walk back.
static void test_mirror_half_cycle(void) {
    printf("espelho: meio ciclo\n");
    static Armature a;
    armature_init(&a);
    mbone(&a, "Hips", v3(0, 0, 1), v3(0, 0, 1.2f), 0.0f, -1, false);
    mbone(&a, "Thigh.L", v3(0.15f, 0, 1), v3(0.15f, 0, 0.5f), 0.0f, 0, false);
    mbone(&a, "Thigh.R", v3(-0.15f, 0, 1), v3(-0.15f, 0, 0.5f), 0.0f, 0, false);
    armature_update(&a);
    Action act;
    action_init(&act, "Andar");
    // Curves first (adding one moves the others in the array), then their pointers.
    static const struct { const char* bone; int ch; } WALK[8] = { { "Thigh.L", CH_ROT_X }, { "Thigh.L", CH_ROT_Z },
                                                                  { "Thigh.L", CH_LOC_X }, { "Thigh.R", CH_ROT_X },
                                                                  { "Thigh.R", CH_ROT_Z }, { "Thigh.R", CH_LOC_X },
                                                                  { "Hips", CH_ROT_Z },    { "Hips", CH_LOC_Z } };
    for (int i = 0; i < 8; i++) action_ensure_curve(&act, WALK[i].bone, WALK[i].ch, "");
    FCurve* lq = action_find_curve(&act, "Thigh.L", CH_ROT_X, "");
    FCurve* lz = action_find_curve(&act, "Thigh.L", CH_ROT_Z, "");
    FCurve* lx = action_find_curve(&act, "Thigh.L", CH_LOC_X, "");
    FCurve* rq = action_find_curve(&act, "Thigh.R", CH_ROT_X, "");
    FCurve* rz = action_find_curve(&act, "Thigh.R", CH_ROT_Z, "");
    FCurve* rx = action_find_curve(&act, "Thigh.R", CH_LOC_X, "");
    FCurve* hz = action_find_curve(&act, "Hips", CH_ROT_Z, "");
    FCurve* hy = action_find_curve(&act, "Hips", CH_LOC_Z, "");
    for (int i = 0; i <= 8; i++) {
        float f = 1.0f + 4.0f * (float)i, ph = 2.0f * TL_PI * (float)i / 8.0f, ph2 = ph + TL_PI;
        fcurve_insert(lq, f, 0.3f * sinf(ph));
        fcurve_insert(lz, f, 0.1f * cosf(ph) + 0.05f);
        fcurve_insert(lx, f, 0.02f * sinf(ph));
        fcurve_insert(rq, f, 0.3f * sinf(ph2));                // R(t) = flip(L(t + 16)): x stays
        fcurve_insert(rz, f, -(0.1f * cosf(ph2) + 0.05f));     // quat z flips
        fcurve_insert(rx, f, -0.02f * sinf(ph2));              // loc x flips
        fcurve_insert(hz, f, 0.1f * sinf(2.0f * ph));          // central: hips sway, flips (period 16)
        fcurve_insert(hy, f, 0.04f * cosf(2.0f * ph));         // up and down, stays (period 16)
    }
    for (int i = 0; i < act.curve_count; i++) {
        act.curves[i].pre = act.curves[i].post = EXTRAP_CYCLE;
        fcurve_handles_recalc(&act.curves[i]);
    }
    // The hips sway's sign flip with half a cycle: sin(2(ph + pi)) = sin(2 ph), so it would come back negated; make it
    // a true mirror image: z(t + 16) = -z(t) needs period 32 with odd symmetry.
    for (int k = 0; k < hz->count; k++) hz->keys[k].value = 0.1f * sinf(2.0f * TL_PI * (float)k / 8.0f);
    fcurve_handles_recalc(hz);
    Action orig;
    action_copy(&orig, &act);
    MirrorActionOptions opt = { false, true, 16.0f };
    MirrorActionReport rep;
    anim_mirror_action(&act, &a, &opt, &rep);
    float worst = 0.0f;
    for (int i = 0; i < orig.curve_count; i++) {
        const FCurve* o = &orig.curves[i];
        const FCurve* m = action_find_curve_c(&act, o->bone, o->channel, o->prop);
        float d = m ? curves_eval_diff(o, m, 1.0f, 33.0f) : 1e9f;
        if (d > 1e-4f) printf("    %s, canal %d: %.3g\n", o->bone, o->channel, d);
        if (d > worst) worst = d;
    }
    CHECK(worst < 1e-4f && rep.open_curves == 0, "andar espelhado meio ciclo depois = o mesmo andar (%.2g)", worst);
    // Twice with half a cycle each: the original curves (a whole cycle later = the same loop).
    anim_mirror_action(&act, &a, &opt, &rep);
    worst = 0.0f;
    for (int i = 0; i < orig.curve_count; i++) {
        const FCurve* o = &orig.curves[i];
        float d = curves_eval_diff(o, action_find_curve_c(&act, o->bone, o->channel, o->prop), 1.0f, 33.0f);
        if (d > worst) worst = d;
    }
    CHECK(worst < 1e-4f, "duas vezes com meio ciclo = identidade (%.2g)", worst);
    action_free(&act);
    action_free(&orig);

    // The shape survives the cut: a Bezier curve with constant extrapolation, cut inside a segment.
    FCurve c, before;
    fcurve_init(&c, "", CH_LOC_X, "");
    fcurve_insert(&c, 0, 0.0f);
    fcurve_insert(&c, 7, 2.0f);
    fcurve_insert(&c, 13, -1.0f);
    fcurve_insert(&c, 20, 0.0f);
    fcurve_copy(&before, &c);
    CHECK(fcurve_cycle_offset(&c, 0, 20, 5.5f), "ciclo fechado");
    float d = 0.0f;
    for (float f = 0.0f; f <= 20.0f; f += 0.1f) {
        float src = fmodf(f - 5.5f + 20.0f, 20.0f);
        d = fmaxf(d, fabsf(fcurve_eval(&c, f) - fcurve_eval(&before, src)));
    }
    CHECK(d < 1e-3f && mnear(c.keys[0].frame, 0.0f, 1e-5f) && mnear(c.keys[c.count - 1].frame, 20.0f, 1e-5f),
          "deslocar mantém a forma, com keys nas pontas (%.2g)", d);
    fcurve_free(&c);
    fcurve_free(&before);
    armature_free(&a);
}

// Rests that aren't mirror images: those bones are resampled through the exact conversion.
static void test_mirror_sampled(void) {
    printf("espelho: ossos sem repouso simétrico\n");
    static Armature a;
    armature_init(&a);
    int ll = mbone(&a, "Leg.L", v3(0.3f, 0.05f, 1.0f), v3(0.35f, 0.1f, 0.2f), 0.4f, -1, false);
    int lr = mbone(&a, "Leg.R", v3(-0.3f, 0.05f, 1.0f), v3(-0.35f, 0.1f, 0.2f), 0.4f, -1, false);
    armature_update(&a);
    Action act, orig;
    action_init(&act, "Chute");
    float q0[4] = { 1, 0, 0, 0 }, q1[4] = { 0.8f, 0.4f, -0.3f, 0.2f };
    quat_normalize(q1);
    for (int ch = CH_ROT_X; ch <= CH_ROT_Z; ch++) {
        FCurve* c = action_ensure_curve(&act, "Leg.L", ch, "");
        fcurve_insert(c, 1, q0[1 + ch - CH_ROT_X]);
        fcurve_insert(c, 11, q1[1 + ch - CH_ROT_X]);
    }
    FCurve* w = action_ensure_curve(&act, "Leg.L", CH_ROT_W, "");
    fcurve_insert(w, 1, q0[0]);
    fcurve_insert(w, 11, q1[0]);
    action_copy(&orig, &act);
    MirrorActionOptions opt = { false, true, 0.0f };
    MirrorActionReport rep;
    anim_mirror_action(&act, &a, &opt, &rep);
    CHECK(rep.sampled_bones == 1 && action_find_curve(&act, "Leg.R", CH_ROT_W, "") && !action_find_curve(&act, "Leg.L", CH_ROT_W, ""),
          "reamostrado para o Leg.R (%d)", rep.sampled_bones);
    float worst = 0.0f;
    const ArmMirrorMap* map = armature_mirror_map(&a);
    for (float f = 1.0f; f <= 11.0f; f += 1.0f) {
        float q[4] = { fcurve_eval(action_find_curve_c(&orig, "Leg.L", CH_ROT_W, ""), f),
                       fcurve_eval(action_find_curve_c(&orig, "Leg.L", CH_ROT_X, ""), f),
                       fcurve_eval(action_find_curve_c(&orig, "Leg.L", CH_ROT_Y, ""), f),
                       fcurve_eval(action_find_curve_c(&orig, "Leg.L", CH_ROT_Z, ""), f) };
        vec3 loc = v3(0, 0, 0), sc = v3(1, 1, 1);
        arm_mirror_channel(map, ll, &loc, q, &sc, NULL);
        float r[4] = { fcurve_eval(action_find_curve_c(&act, "Leg.R", CH_ROT_W, ""), f),
                       fcurve_eval(action_find_curve_c(&act, "Leg.R", CH_ROT_X, ""), f),
                       fcurve_eval(action_find_curve_c(&act, "Leg.R", CH_ROT_Y, ""), f),
                       fcurve_eval(action_find_curve_c(&act, "Leg.R", CH_ROT_Z, ""), f) };
        float dot = fabsf(q[0] * r[0] + q[1] * r[1] + q[2] * r[2] + q[3] * r[3]);
        worst = fmaxf(worst, 1.0f - fminf(dot, 1.0f));
    }
    CHECK(worst < 1e-5f, "valores reamostrados = conversão exata nos quadros (%.2g)", worst);
    (void)lr;
    action_free(&act);
    action_free(&orig);
    armature_free(&a);
}

static void test_mirror_file(void) {
    printf("espelho: .tlend v12\n");
    static Scene s, b, c;
    scene_init_empty(&s);
    int ao = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ao]);
    a->use_mirror_x = true;
    a->pose_mirror_x = true;
    a->pose_mirror_relative = true;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, "tlender_test_mirror.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_mirror.tlend", err, sizeof err), "abrir: %s", err);
    const Armature* ba = object_armature_c(&b, &b.objects[0]);
    CHECK(ba && ba->use_mirror_x && ba->pose_mirror_x && ba->pose_mirror_relative, "espelho X salvo na armature");
    // Without the line (a file of a session that has no symmetry): it still opens, mirror off.
    FILE* f = fopen("tlender_test_mirror.tlend", "rb");
    char* text = NULL;
    long len = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)len + 1);
        if (text) text[fread(text, 1, (size_t)len, f)] = '\0';
        fclose(f);
    }
    if (text) {
        char* m = strstr(text, "mirror 1 1 1\n");
        if (m) memmove(m, m + 13, strlen(m + 13) + 1);
        f = fopen("tlender_test_mirror_old.tlend", "wb");
        if (f) {
            fputs(text, f);
            fclose(f);
        }
        free(text);
    }
    CHECK(scene_load_file(&c, NULL, "tlender_test_mirror_old.tlend", err, sizeof err), "abrir sem a linha: %s", err);
    ba = c.object_count ? object_armature_c(&c, &c.objects[0]) : NULL;
    CHECK(ba && !ba->use_mirror_x && !ba->pose_mirror_x, "sem a linha: espelho desligado");
    scene_clear(&s);
    scene_clear(&b);
    scene_clear(&c);
}

// Symmetrize of a B-Bone: the bent shape of the new side is the mirror image (curves and rolls flipped), the handles
// point at the mirrored bones.
static void test_mirror_bbone(void) {
    printf("espelho: simetrizar B-Bones\n");
    static Armature a;
    blender_rig(&a);
    int al = armature_find_bone(&a, "Arm.L");
    Bone* L = &a.bones[al];
    L->bbone_segments = 6;
    L->bbone_rest.curve_in_x = 0.3f;
    L->bbone_rest.curve_out_z = -0.2f;
    L->bbone_rest.roll_in = 0.4f;
    L->bbone_rest.roll_out = -0.25f;
    L->bbone_rest.ease_in = 1.6f;
    L->bbone_handle_type[1] = BBHANDLE_ABSOLUTE;
    snprintf(L->bbone_handle[1], sizeof L->bbone_handle[1], "Forearm.L");
    a.revision++;
    armature_update(&a);
    for (int b = 1; b < a.bone_count; b++) a.bones[b].select = true; // all but Spine: the handle's mirror too
    armature_symmetrize(&a, -1);
    int ar = armature_find_bone(&a, "Arm.R");
    CHECK(ar >= 0, "Arm.R criado");
    if (ar < 0) return;
    armature_update(&a);
    const Bone* R = &a.bones[ar];
    L = &a.bones[al];
    CHECK(R->bbone_segments == 6 && strcmp(R->bbone_handle[1], "Forearm.R") == 0 && R->bbone_handle_type[1] == BBHANDLE_ABSOLUTE,
          "segmentos e alça espelhada (%d, %s)", R->bbone_segments, R->bbone_handle[1]);
    float worst = 0.0f;
    for (int rest = 0; rest < 2; rest++)
        for (int i = 0; i <= 8; i++) {
            float y = L->length * (float)i / 8.0f;
            vec3 pl = mat4_mul_point(L->rest, armature_bbone_bend_point(&a, al, v3(0.05f, y, 0.03f), rest != 0));
            vec3 pr = mat4_mul_point(R->rest, armature_bbone_bend_point(&a, ar, v3(-0.05f, y, 0.03f), rest != 0));
            vec3 d = v3_sub(pr, v3(-pl.x, pl.y, pl.z));
            float e = fmaxf(fabsf(d.x), fmaxf(fabsf(d.y), fabsf(d.z)));
            if (e > worst) worst = e;
        }
    CHECK(worst < 1e-4f, "forma curvada do B-Bone espelhada (%.2g)", worst);
    armature_free(&a);
}

static void test_mirror_all(void) {
    test_mirror_names();
    test_mirror_symmetrize();
    test_mirror_bbone();
    test_mirror_pose();
    test_mirror_edit();
    test_mirror_action();
    test_mirror_half_cycle();
    test_mirror_sampled();
    test_mirror_file();
}
