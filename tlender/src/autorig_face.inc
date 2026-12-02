// The face modules of the auto-rig (included by autorig.c: they use its generator). Studied from the public docs and
// tutorials of Rigify's face (skin chains, the jaw and the lips' corners blending the jaw), Advanced Skeleton's face
// (eyelids that rotate about the eye, sticky lips), mGear's eyelid and mouth components and Faceit / ARKit's FACS
// poses; no code of theirs.
//
// Point bones: every point of a face skin chain (lips, eyelids, brows, cheeks, nose) has an MCH bone and a tweak control
// there, both pointing forward (-Y) with Z up, so the local spaces of a module's points line up: a point follows a
// main control's animator offset by a Copy Location in local space with offset, weighted along the chain. The DEF
// bones run from point to point (each under its point's tweak, Stretch To the next tweak): the skin follows every
// control smoothly and the rest pose moves nothing.
//
// Mechanism bones (MCH-) of the face and why each exists:
//  - MCH-lips_jaw: the lower lips' parent, under the lips master with the jaw's local transform (Copy Transforms in
//    local space, its rest is the jaw's): the master moves the whole mouth and the jaw opens the lower lip.
//  - MCH-lip...: each lip point blends the upper (lips master) and the lower (MCH-lips_jaw) space by an Armature
//    constraint: the top lip from 0 at the middle to 0.5 at the corner, the bottom lip from 1 to 0.5 (the corners
//    follow the jaw half way, as Rigify's).
//  - MCH-lip_zip...: the middle between a top and a bottom point; with Zip (from the corners in) or Sticky (released as
//    the jaw opens, the middle first) the point goes there: the lips seal.
//  - MCH-lid_follow: the eye's rotation (local, Follow of it) for the lids: they follow where the eye looks.
//  - MCH-lid_blink...: a bone from the eye's center to a lid point, turned about the axis toward the other lid by Blink
//    (the upper lid travels Blink_Line of the way, the lower the rest): the lid closes along the eyeball's curvature.
//  - MCH-lid...: from the eye's center to the point, Damped Track to its target: the point stays on the eyeball's sphere
//    whatever the animator does with the lid controls.

#define FACE_FWD v3(0.0f, -1.0f, 0.0f)

// The suffix of a side (".L", ".R" or "").
static const char* side_sfx(int side) { return side == 1 ? ".L" : side == 2 ? ".R" : ""; }

// A point bone: at p, pointing forward, `len` long (all the points of a module share this orientation).
static int face_point(Gen* G, const char* name, vec3 p, float len, const char* parent, int role, int kind, int index) {
    vec3 t = v3_add(p, v3_scale(FACE_FWD, len));
    return gbone(G, name, p, t, roll_auto(p, t), parent, false, role, kind, index);
}

// The owner follows the target's animator offset (its local location), times influence.
static void face_follow(Gen* G, int b, const char* target, float influence) {
    if (influence <= 1e-4f) return;
    BoneConstraint* c = gcon(G, b, CON_COPY_LOCATION, target, NULL);
    if (!c) return;
    c->owner_space = c->target_space = CON_SPACE_LOCAL;
    c->offset = true;
    c->influence = clampf(influence, 0.0f, 1.0f);
}

// A DEF segment from p0 to p1 under the tweak t0, stretched to the tweak t1.
static int face_def(Gen* G, const char* meta_name, vec3 p0, vec3 p1, float roll, int t0, int t1, int index) {
    char dn[TL_BONE_NAME_LEN];
    snprintf(dn, sizeof dn, "DEF-%.58s", meta_name);
    int d = gbone(G, dn, p0, p1, roll, bname(G, t0), false, RROLE_DEF, RK_DEF, index);
    BoneConstraint* c = gcon(G, d, CON_STRETCH_TO, bname(G, t1), NULL);
    if (c) c->volume = 0.0f;
    set_pick(G, d, t0);
    return d;
}

static void gvar_rot_name(GenDriver* d, const char* name, const char* bone, int transform) {
    if (!d || d->nvar >= 3) return;
    GenVar* v = &d->var[d->nvar++];
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = DVAR_TRANSFORM;
    snprintf(v->bone, sizeof v->bone, "%s", bone);
    v->transform = transform;
    v->rot_mode = DROT_EULER;
    v->space = DSPACE_TRANSFORM;
}

static void gvar_prop_name(GenDriver* d, const char* name, const char* bone, const char* prop) {
    if (!d || d->nvar >= 3) return;
    GenVar* v = &d->var[d->nvar++];
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = DVAR_SINGLE_PROP;
    snprintf(v->bone, sizeof v->bone, "%s", bone);
    snprintf(v->prop, sizeof v->prop, "%s", prop);
}

// The joints of a chain (heads, then the last tail) and its names. Returns how many segments.
static int chain_points(const Armature* a, int start, vec3* P, const char** names, float* rolls, int cap) {
    int ch[TL_RIG_CHAIN];
    int n = connected_chain(a, start, ch, cap < TL_RIG_CHAIN ? cap : TL_RIG_CHAIN);
    for (int k = 0; k < n; k++) {
        P[k] = a->bones[ch[k]].head;
        names[k] = a->bones[ch[k]].name;
        rolls[k] = a->bones[ch[k]].roll;
    }
    if (n) P[n] = a->bones[ch[n - 1]].tail;
    return n;
}

// A point at fraction t (0..1 of the arc length) of a polyline of n segments.
static vec3 poly_at(const vec3* P, int n, float t) {
    float total = 0.0f;
    for (int k = 0; k < n; k++) total += v3_len(v3_sub(P[k + 1], P[k]));
    float want = clampf(t, 0.0f, 1.0f) * total, acc = 0.0f;
    for (int k = 0; k < n; k++) {
        float l = v3_len(v3_sub(P[k + 1], P[k]));
        if (acc + l >= want || k == n - 1) {
            float f = l > 1e-9f ? clampf((want - acc) / l, 0.0f, 1.0f) : 0.0f;
            return v3_add(P[k], v3_scale(v3_sub(P[k + 1], P[k]), f));
        }
        acc += l;
    }
    return P[n];
}

// The arc fraction of each joint.
static void poly_fractions(const vec3* P, int n, float* t) {
    float total = 0.0f;
    for (int k = 0; k < n; k++) total += v3_len(v3_sub(P[k + 1], P[k]));
    float acc = 0.0f;
    t[0] = 0.0f;
    for (int k = 0; k < n; k++) {
        acc += v3_len(v3_sub(P[k + 1], P[k]));
        t[k + 1] = total > 1e-9f ? acc / total : (float)(k + 1) / (float)n;
    }
}

static float face_len(const Gen* G) { return 0.008f * G->height; }

// --- Jaw --------------------------------------------------------------------------------------------------------------
// One bone from the hinge to the chin: the control (its circle drawn at the chin) and the DEF bone.
static void gen_jaw(Gen* G, ModCtx* M) {
    int coll = gcoll(G, TR("Rosto"));
    G->coll_of[M->bone] = coll;
    int c = gbone(G, M->name[0], M->J[0], M->J[1], M->roll[0], M->parent, false, RROLE_CTRL, RK_JAW, 0);
    gctrl(G, c, BSHAPE_CIRCLE, 0.025f * G->height, side_color(0, 0), coll);
    if (c >= 0) G->g.bones[c].shape_offset = v3(0.0f, seg_len(M, 0), 0.0f); // the circle at the chin
    char n[TL_BONE_NAME_LEN];
    snprintf(n, sizeof n, "DEF-%.58s", M->name[0]);
    int d = gbone(G, n, M->J[0], M->J[1], M->roll[0], M->parent, false, RROLE_DEF, RK_DEF, 0);
    gcon(G, d, CON_COPY_TRANSFORMS, bname(G, c), NULL);
    set_pick(G, d, c);
    set_attach(G, M->chain[0], d);
}

// The sign that makes a positive rotation about the jaw's X axis open the mouth (the chin goes down).
static float jaw_open_sign(const Bone* jaw) {
    mat4 r = bone_rest_matrix(jaw->head, jaw->tail, jaw->roll);
    return r.m[10] < 0.0f ? 1.0f : -1.0f; // +X turns Y toward Z: Z down moves the chin down
}

// --- Lips -------------------------------------------------------------------------------------------------------------
// The mouth marker's module: the lips master at the mouth, the top and bottom lip chains of both sides (center to
// corner), the corners, Sticky and Zip. The left side is made, the right comes from Symmetrize.
static void gen_lips(Gen* G, ModCtx* M) {
    const Armature* meta = G->meta;
    LipChains lc;
    lip_chains(meta, M->chain[0], &lc);
    int coll = gcoll(G, TR("Rosto")), tw = gcoll(G, TR("Rosto (ajustes)"));
    G->coll_of[M->bone] = coll;
    float pl = face_len(G);
    vec3 top[TL_RIG_CHAIN + 1], bot[TL_RIG_CHAIN + 1];
    const char *tn[TL_RIG_CHAIN], *bn[TL_RIG_CHAIN];
    float rt_[TL_RIG_CHAIN], rb_[TL_RIG_CHAIN];
    int nt = lc.start[0][0] >= 0 ? chain_points(meta, lc.start[0][0], top, tn, rt_, TL_RIG_CHAIN) : 0;
    int nb = lc.start[1][0] >= 0 ? chain_points(meta, lc.start[1][0], bot, bn, rb_, TL_RIG_CHAIN) : 0;
    // the master and the two spaces
    char nm[TL_BONE_NAME_LEN];
    int master = gbone(G, "lips", M->J[0], M->J[1], M->roll[0], M->parent, false, RROLE_CTRL, RK_FACE_MASTER, 0);
    gctrl(G, master, BSHAPE_CIRCLE, 0.035f * G->height, side_color(0, 0), coll);
    int jaw = armature_find_bone(meta, M->m->target);
    const Bone* jb = jaw >= 0 ? &meta->bones[jaw] : NULL;
    int lower = gbone(G, "MCH-lips_jaw", jb ? jb->head : M->J[0], jb ? jb->tail : M->J[1], jb ? jb->roll : M->roll[0],
                      bname(G, master), false, RROLE_MCH, RK_FACE_POINT, 0);
    if (jb && jb->rigmod.type == RMOD_JAW) {
        BoneConstraint* c = gcon(G, lower, CON_COPY_TRANSFORMS, jb->name, NULL);
        if (c) c->owner_space = c->target_space = CON_SPACE_LOCAL;
    }
    set_attach(G, M->chain[0], master);
    if (nt < 1 || nb < 1) return;
    char upper[TL_BONE_NAME_LEN], low[TL_BONE_NAME_LEN];
    snprintf(upper, sizeof upper, "%s", bname(G, master));
    snprintf(low, sizeof low, "%s", bname(G, lower));
    bool sticky = (M->m->flags & RMF_STICKY) != 0;
    float jsign = jb ? jaw_open_sign(jb) : 1.0f;
    // centers (on the mirror plane) and the left corner (where the top and bottom chains end)
    vec3 tc = v3(0.0f, top[0].y, top[0].z), bc = v3(0.0f, bot[0].y, bot[0].z);
    vec3 corner = v3_scale(v3_add(top[nt], bot[nb]), 0.5f);
    top[0] = tc;
    bot[0] = bc;
    top[nt] = bot[nb] = corner;
    int ct = face_point(G, "lip.T", tc, pl, upper, RROLE_CTRL, RK_FACE_TWEAK, 0);
    int cb = face_point(G, "lip.B", bc, pl, low, RROLE_CTRL, RK_FACE_TWEAK, 0);
    gctrl(G, ct, BSHAPE_SPHERE, 0.006f * G->height, side_color(0, 2), coll);
    gctrl(G, cb, BSHAPE_SPHERE, 0.006f * G->height, side_color(0, 2), coll);
    bool saved = G->left_mode;
    G->left_mode = true; // the left side: Symmetrize makes the right one
    int mk = face_point(G, "MCH-lip_corner.L", corner, pl, "", RROLE_MCH, RK_FACE_POINT, 0);
    BoneConstraint* ac = gcon(G, mk, CON_ARMATURE, NULL, NULL);
    if (ac) {
        con_list_add(ac, upper, 0.5f);
        con_list_add(ac, low, 0.5f);
    }
    int corner_c = face_point(G, "lip_corner.L", corner, pl, bname(G, mk), RROLE_CTRL, RK_FACE_MASTER, 1);
    gctrl(G, corner_c, BSHAPE_DIAMOND, 0.008f * G->height, side_color(1, 0), coll);
    if (sticky) gprop(G, corner_c, "Zip", PROP_FLOAT, 0.0f, 0.0f, 1.0f, TR("Fecha os lábios do canto para o meio"));
    char cornern[TL_BONE_NAME_LEN];
    snprintf(cornern, sizeof cornern, "%s", bname(G, corner_c));
    for (int lip = 0; lip < 2; lip++) {
        vec3* P = lip == 0 ? top : bot;
        vec3* O = lip == 0 ? bot : top;
        int n = lip == 0 ? nt : nb, no = lip == 0 ? nb : nt;
        const char** names = lip == 0 ? tn : bn;
        float* rolls = lip == 0 ? rt_ : rb_;
        int center_c = lip == 0 ? ct : cb;
        float t[TL_RIG_CHAIN + 1];
        poly_fractions(P, n, t);
        int tweak[TL_RIG_CHAIN + 1];
        tweak[0] = center_c;
        tweak[n] = corner_c;
        char centern[TL_BONE_NAME_LEN];
        snprintf(centern, sizeof centern, "%s", bname(G, center_c));
        for (int k = 1; k < n; k++) {
            float w = lip == 0 ? 0.5f * t[k] : 1.0f - 0.5f * t[k]; // the jaw's share
            gname(nm, "MCH-", names[k], "");
            int p = face_point(G, nm, P[k], pl, "", RROLE_MCH, RK_FACE_POINT, k);
            BoneConstraint* c = gcon(G, p, CON_ARMATURE, NULL, NULL);
            if (c) {
                con_list_add(c, upper, 1.0f - w);
                con_list_add(c, low, w);
            }
            if (sticky) { // the middle between this point and the other lip at the same place
                vec3 other = poly_at(O, no, t[k]);
                gname(nm, "MCH-", names[k], "_zip");
                int z = face_point(G, nm, v3_scale(v3_add(P[k], other), 0.5f), pl * 0.5f, "", RROLE_MCH, RK_FACE_POINT, k);
                BoneConstraint* az = gcon(G, z, CON_ARMATURE, NULL, NULL);
                if (az) {
                    con_list_add(az, upper, 0.5f);
                    con_list_add(az, low, 0.5f);
                }
                int zi = -1;
                BoneConstraint* cz = gcon(G, p, CON_COPY_LOCATION, bname(G, z), &zi);
                if (cz) cz->influence = 0.0f;
                char path[16], expr[TL_DRIVER_EXPR_LEN];
                snprintf(path, sizeof path, "con%d", zi);
                // Zip seals from the corner (t 1) in; Sticky holds until the jaw opens past an angle that grows toward the
                // corners (the middle lets go first)
                snprintf(expr, sizeof expr, "clamp(max(clamp((z * 1.2 - %.4f) * 5, 0, 1), s * clamp(1 - max(j * %.0f, 0) / %.4f, 0, 1)), 0, 1)",
                         1.0f - t[k], jsign, 0.02f + 0.33f * t[k]);
                GenDriver* d = gdriver(G, p, CH_PROP, path, expr);
                gvar_prop_name(d, "z", cornern, "Zip");
                gvar_prop_name(d, "s", "lips", "Sticky");
                gvar_rot_name(d, "j", jb ? jb->name : "lips", DT_ROT_X);
            }
            face_follow(G, p, cornern, t[k]);         // the corner control pulls its side of the lip
            face_follow(G, p, centern, 1.0f - t[k]);  // the middle control the middle
            gname(nm, "", names[k], "");
            tweak[k] = face_point(G, nm, P[k], pl, bname(G, p), RROLE_CTRL, RK_FACE_TWEAK, k);
            gctrl(G, tweak[k], BSHAPE_SPHERE, 0.004f * G->height, side_color(1, 2), tw);
        }
        for (int k = 0; k < n; k++) {
            int d = face_def(G, names[k], P[k], P[k + 1], rolls[k], tweak[k], tweak[k + 1], k);
            int mb = armature_find_bone(meta, names[k]);
            if (mb >= 0) set_attach(G, mb, d);
            // the right meta bone attaches to the mirrored DEF bone
            char mn[TL_BONE_NAME_LEN], dn[TL_BONE_NAME_LEN];
            bone_mirror_name(names[k], mn, sizeof mn);
            int mr = armature_find_bone(meta, mn);
            if (mr >= 0 && d >= 0) {
                bone_mirror_name(bname(G, d), dn, sizeof dn);
                snprintf(G->attach[mr], sizeof G->attach[0], "%s", dn);
            }
        }
    }
    G->left_mode = saved;
    if (sticky) gprop(G, master, "Sticky", PROP_FLOAT, 0.0f, 0.0f, 1.0f, TR("Os lábios grudam ao abrir a mandíbula (o meio solta primeiro)"));
}

// --- Eyelids ----------------------------------------------------------------------------------------------------------
// The upper lid's chain (inner corner to outer corner) has the module; the lower lid is the chain named with .B. The
// eye bone (the module's target) gives the center the lids turn about.
static void gen_eyelid(Gen* G, ModCtx* M) {
    const Armature* meta = G->meta;
    int coll = gcoll(G, TR("Rosto")), tw = gcoll(G, TR("Rosto (ajustes)"));
    G->coll_of[M->bone] = coll;
    float pl = face_len(G);
    const char* sfx = side_sfx(M->side);
    char nm[TL_BONE_NAME_LEN];
    vec3 L[2][TL_RIG_CHAIN + 1];
    const char* names[2][TL_RIG_CHAIN];
    float rolls[2][TL_RIG_CHAIN];
    int n[2];
    n[0] = M->n;
    for (int k = 0; k <= M->n; k++) L[0][k] = M->J[k];
    for (int k = 0; k < M->n; k++) {
        names[0][k] = M->name[k];
        rolls[0][k] = M->roll[k];
    }
    char pn[TL_BONE_NAME_LEN];
    int lower = lid_partner(M->name[0], pn, sizeof pn) ? armature_find_bone(meta, pn) : -1;
    n[1] = lower >= 0 ? chain_points(meta, lower, L[1], names[1], rolls[1], TL_RIG_CHAIN) : 0;
    int eye = face_eye_bone(meta, M->chain[0]);
    vec3 E = eye >= 0 ? meta->bones[eye].head : v3_scale(v3_add(L[0][0], L[0][n[0]]), 0.5f);
    // the lids' corners are shared
    if (n[1] > 0) {
        L[0][0] = L[1][0] = v3_scale(v3_add(L[0][0], L[1][0]), 0.5f);
        L[0][n[0]] = L[1][n[1]] = v3_scale(v3_add(L[0][n[0]], L[1][n[1]]), 0.5f);
    }
    // MCH-lid_follow: the eye's rotation, by Follow
    int follow = -1;
    if (eye >= 0) {
        const Bone* e = &meta->bones[eye];
        snprintf(nm, sizeof nm, "MCH-lid_follow%s", sfx);
        follow = gbone(G, nm, e->head, e->tail, e->roll, M->parent, false, RROLE_MCH, RK_FACE_POINT, 0);
        bool deform = (e->rigmod.flags & RMF_DEFORM) && e->deform;
        char eyen[TL_BONE_NAME_LEN];
        snprintf(eyen, sizeof eyen, "%s%.58s", deform ? "DEF-" : "MCH-", e->name);
        int ci = -1;
        BoneConstraint* c = e->rigmod.type == RMOD_AIM ? gcon(G, follow, CON_COPY_ROTATION, eyen, &ci) : NULL;
        if (c) {
            c->owner_space = c->target_space = CON_SPACE_LOCAL;
            c->influence = 0.25f;
        }
        if (ci >= 0) {
            char path[16];
            snprintf(path, sizeof path, "con%d", ci);
            GenDriver* d = gdriver(G, follow, CH_PROP, path, "v");
            snprintf(nm, sizeof nm, "%s", M->name[0]);
            gvar_prop_name(d, "v", nm, "Follow");
        }
    }
    const char* space = follow >= 0 ? bname(G, follow) : M->parent;
    char spacen[TL_BONE_NAME_LEN];
    snprintf(spacen, sizeof spacen, "%s", space);
    // the corners: controls in the head's space
    snprintf(nm, sizeof nm, "lid_in%s", sfx);
    int cin = face_point(G, nm, L[0][0], pl, M->parent, RROLE_CTRL, RK_FACE_TWEAK, 0);
    snprintf(nm, sizeof nm, "lid_out%s", sfx);
    int cout = face_point(G, nm, L[0][n[0]], pl, M->parent, RROLE_CTRL, RK_FACE_TWEAK, 1);
    gctrl(G, cin, BSHAPE_SPHERE, 0.003f * G->height, side_color(M->side, 2), tw);
    gctrl(G, cout, BSHAPE_SPHERE, 0.003f * G->height, side_color(M->side, 2), tw);
    char holder[TL_BONE_NAME_LEN];
    snprintf(holder, sizeof holder, "%s", M->name[0]); // the upper main control (made below) holds Blink and friends
    for (int lid = 0; lid < 2; lid++) {
        int m = n[lid];
        if (m < 1) continue;
        vec3* P = L[lid];
        vec3* O = L[1 - lid];
        int mo = n[1 - lid];
        float t[TL_RIG_CHAIN + 1];
        poly_fractions(P, m, t);
        int mid = m / 2 > 0 ? m / 2 : 1;
        if (mid >= m) mid = m - 1;
        int tweak[TL_RIG_CHAIN + 1];
        tweak[0] = cin;
        tweak[m] = cout;
        int main_c = -1;
        char mainn[TL_BONE_NAME_LEN] = "";
        for (int k = 1; k < m; k++) {
            vec3 dir = v3_sub(P[k], E);
            float r = v3_len(dir);
            dir = r > 1e-9f ? v3_scale(dir, 1.0f / r) : FACE_FWD;
            vec3 other = mo > 0 ? poly_at(O, mo, t[k]) : P[k];
            vec3 od = v3_sub(other, E);
            od = v3_len(od) > 1e-9f ? v3_norm(od) : dir;
            vec3 axis = v3_cross(dir, od);
            float theta = 0.0f;
            if (v3_len(axis) > 1e-6f) {
                theta = atan2f(v3_len(axis), v3_dot(dir, od));
                axis = v3_norm(axis);
            } else {
                axis = v3(1, 0, 0);
            }
            // the blink: about the axis toward the other lid (+X of this bone), Blink_Line of the gap for the upper lid
            gname(nm, "MCH-", names[lid][k], "_blink");
            int bl = gbone(G, nm, E, P[k], bone_roll_from_z(E, P[k], v3_cross(axis, dir)), spacen, false, RROLE_MCH,
                           RK_FACE_POINT, k);
            char expr[64];
            snprintf(expr, sizeof expr, lid == 0 ? "tan(b * l * %.5f)" : "tan(b * (1 - l) * %.5f)", theta * 0.5f);
            GenDriver* d = gdriver(G, bl, CH_ROT_X, "", expr);
            gvar_prop_name(d, "b", holder, "Blink");
            gvar_prop_name(d, "l", holder, "Blink_Line");
            int target;
            if (k == mid) { // the main control rides the blink; the point tracks it
                main_c = face_point(G, names[lid][0], P[k], pl, bname(G, bl), RROLE_CTRL, RK_FACE_MASTER, lid);
                gctrl(G, main_c, BSHAPE_CIRCLE, 0.007f * G->height, side_color(M->side, 0), coll);
                target = main_c;
                snprintf(mainn, sizeof mainn, "%s", bname(G, main_c));
            } else {
                gname(nm, "MCH-", names[lid][k], "_target");
                target = face_point(G, nm, P[k], pl * 0.5f, bname(G, bl), RROLE_MCH, RK_FACE_POINT, k);
            }
            gname(nm, "MCH-", names[lid][k], "");
            int rad = gbone(G, nm, E, P[k], bone_roll_from_z(E, P[k], v3_cross(axis, dir)), spacen, false, RROLE_MCH,
                            RK_FACE_POINT, k);
            gcon(G, rad, CON_DAMPED_TRACK, bname(G, target), NULL);
            gname(nm, "", names[lid][k], "_tweak");
            tweak[k] = face_point(G, nm, P[k], pl, bname(G, rad), RROLE_CTRL, RK_FACE_TWEAK, k);
            gctrl(G, tweak[k], BSHAPE_SPHERE, 0.0025f * G->height, side_color(M->side, 2), tw);
            (void)target;
        }
        // the points beside the main one follow its offset, less toward the corners
        for (int k = 1; k < m && mainn[0]; k++) {
            if (k == mid) continue;
            gname(nm, "MCH-", names[lid][k], "_target");
            int tg = armature_find_bone(&G->g, nm);
            float span = (float)(k < mid ? mid : m - mid);
            face_follow(G, tg, mainn, 1.0f - 0.7f * fabsf((float)(k - mid)) / span);
        }
        for (int k = 0; k < m; k++) {
            int d = face_def(G, names[lid][k], P[k], P[k + 1], rolls[lid][k], tweak[k], tweak[k + 1], k);
            int mb = armature_find_bone(meta, names[lid][k]);
            if (mb >= 0) set_attach(G, mb, d);
        }
        if (lid == 0 && main_c >= 0) {
            gprop(G, main_c, "Blink", PROP_FLOAT, 0.0f, 0.0f, 1.0f, TR("Fecha o olho: as pálpebras se encontram pela curva do olho"));
            gprop(G, main_c, "Blink_Line", PROP_FLOAT, 0.7f, 0.0f, 1.0f,
                  TR("Onde as pálpebras se encontram: a parte do caminho que a de cima percorre"));
            gprop(G, main_c, "Follow", PROP_FLOAT, 0.25f, 0.0f, 1.0f, TR("As pálpebras seguem a rotação do olho"));
        }
    }
}

// --- Skin chains: brows, cheeks, nose -------------------------------------------------------------------------------
// A master control (in the middle, or at the tip for the nose) and a tweak per point; the points follow the master's
// offset by a falloff (lo at the far ends). A cheek follows the lip corner of its side a little.
static void gen_skin(Gen* G, ModCtx* M) {
    int coll = gcoll(G, TR("Rosto")), tw = gcoll(G, TR("Rosto (ajustes)"));
    G->coll_of[M->bone] = coll;
    int n = M->n;
    float pl = face_len(G);
    bool tip = M->m->type == RMOD_NOSE;
    int mid = tip ? n : n / 2;
    float lo = tip ? 0.0f : M->m->type == RMOD_CHEEK ? 0.6f : 0.35f;
    char nm[TL_BONE_NAME_LEN];
    gname(nm, "", M->name[0], tip ? "_tip" : "_master");
    int master = face_point(G, nm, M->J[mid], pl * 1.5f, M->parent, RROLE_CTRL, RK_FACE_MASTER, 0);
    gctrl(G, master, tip ? BSHAPE_DIAMOND : BSHAPE_CIRCLE, (tip ? 0.008f : 0.012f) * G->height, side_color(M->side, 0), coll);
    char mastern[TL_BONE_NAME_LEN];
    snprintf(mastern, sizeof mastern, "%s", bname(G, master));
    if (M->m->type == RMOD_CHEEK && (M->m->flags & RMF_FOLLOW)) { // the lip corner of this side, when there are lips
        bool lips = false;
        for (int b = 0; b < G->meta->bone_count && !lips; b++) lips = G->meta->bones[b].rigmod.type == RMOD_LIPS;
        if (lips) {
            snprintf(nm, sizeof nm, "lip_corner%s", side_sfx(M->side == 2 ? 2 : 1));
            face_follow(G, master, nm, 0.4f);
        }
    }
    int tweak[TL_RIG_CHAIN + 1];
    for (int k = 0; k <= n; k++) {
        float span = (float)(k < mid ? mid : n - mid);
        float w = span > 0.0f ? 1.0f - (1.0f - lo) * fabsf((float)(k - mid)) / span : 1.0f;
        const char* base = M->name[k < n ? k : n - 1];
        if (k == n) gname(nm, "MCH-", base, "_end");
        else gname(nm, "MCH-", base, "");
        int p = face_point(G, nm, M->J[k], pl, w >= 0.999f ? mastern : M->parent, RROLE_MCH, RK_FACE_POINT, k);
        if (w < 0.999f) face_follow(G, p, mastern, w);
        if (k == n) gname(nm, "", base, "_end");
        else snprintf(nm, sizeof nm, "%s", base);
        tweak[k] = face_point(G, nm, M->J[k], pl, bname(G, p), RROLE_CTRL, RK_FACE_TWEAK, k);
        gctrl(G, tweak[k], BSHAPE_SPHERE, 0.004f * G->height, side_color(M->side, 2), tw);
    }
    for (int k = 0; k < n; k++) {
        int d = face_def(G, M->name[k], M->J[k], M->J[k + 1], M->roll[k], tweak[k], tweak[k + 1], k);
        set_attach(G, M->chain[k], d);
    }
}
