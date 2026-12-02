// bonecol-probe <file> [frames]: a user's scene with simulated bones played from its first frame, and what goes wrong
// in it measured per frame: links stretched off their length, links folded on their parent, capsules of simulated bones
// inside each other or inside collider bones, and a link that turned far in one frame (a jump). Prints the bones' setup
// and the worst frames. (22/11/2026: the user's BonesCollision.tlend, wires with Dynamic / Heavy Chain colliding.)

typedef struct ProbeBone {
    int obj, bone;
} ProbeBone;

static float probe_seg2(vec3 p1, vec3 q1, vec3 p2, vec3 q2) {
    vec3 d1 = v3_sub(q1, p1), d2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
    float a = v3_dot(d1, d1), e = v3_dot(d2, d2), f = v3_dot(d2, r), s = 0, t = 0;
    if (a <= 1e-12f && e <= 1e-12f) return v3_dot(r, r);
    if (a <= 1e-12f) t = clampf(f / e, 0, 1);
    else {
        float c = v3_dot(d1, r);
        if (e <= 1e-12f) s = clampf(-c / a, 0, 1);
        else {
            float b = v3_dot(d1, d2), den = a * e - b * b;
            s = den > 1e-12f ? clampf((b * f - c * e) / den, 0, 1) : 0;
            t = (b * s + f) / e;
            if (t < 0) t = 0, s = clampf(-c / a, 0, 1);
            else if (t > 1) t = 1, s = clampf((b - c) / a, 0, 1);
        }
    }
    vec3 c1 = v3_add(p1, v3_scale(d1, s)), c2 = v3_add(p2, v3_scale(d2, t)), d = v3_sub(c1, c2);
    return v3_dot(d, d);
}

// fur-probe <file> [frame]: each hair object and its surface (how each is moved: parent, bone, Armature modifier), and
// between the first frame and `frame` how far the hair object's matrix strays from its surface's (the roots are drawn
// in the hair object's space on the surface's vertices: they must move together).
static int fur_probe(const char* path, int frame) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    s.gpu_skinning = !getenv("PROBE_CPU_SKIN");
    int f0 = s.frame_start, f1 = frame > 0 ? frame : s.frame_start + 60;
    mat4 rel0[512];
    for (int pass = 0; pass < 2; pass++) {
        int fr = pass ? f1 : f0;
        anim_evaluate_scene(&s, (float)fr);
        s.frame_current = fr;
        if (pass == 1 && getenv("PROBE_POSE")) // posed as in Pose Mode: the bone named turned 40° about its X
            for (int o = 0; o < s.object_count; o++) {
                Armature* a = s.objects[o].type == OBJ_ARMATURE ? object_armature(&s, &s.objects[o]) : NULL;
                int b = a ? armature_find_bone(a, getenv("PROBE_POSE")) : -1;
                if (b < 0) continue;
                quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(40.0f), a->bones[b].quat);
                armature_update(a);
                printf("posado: %s girado 40°\n", a->bones[b].name);
            }
        scene_evaluate(&s, -1);
        for (int o = 0; o < s.object_count; o++) { // where the hand bones are, and how they deform
            Armature* a = s.objects[o].type == OBJ_ARMATURE ? object_armature(&s, &s.objects[o]) : NULL;
            int b = a ? armature_find_bone(a, "Hand.R") : -1;
            if (b < 0) continue;
            vec3 hh = mat4_mul_point(object_matrix(&s.objects[o]), bone_pose_head(&a->bones[b]));
            mat4 dm = bone_deform_matrix(&a->bones[b]);
            float dd = 0;
            for (int e = 0; e < 16; e++) dd = fmaxf(dd, fabsf(dm.m[e] - ((e % 5) == 0 ? 1.0f : 0.0f)));
            printf("  q%d Hand.R: cabeca %.3f %.3f %.3f, deforma %d, matriz de deformacao longe da identidade %.4f\n", fr, hh.x, hh.y, hh.z,
                   a->bones[b].deform, dd);
        }
        int k = 0;
        for (int i = 0; i < s.object_count && k < 512; i++) {
            const Object* o = &s.objects[i];
            const Hair* h = object_hair_c(&s, o);
            if (!h) continue;
            int si = hair_surface_object(&s, h);
            const Object* so = si >= 0 ? &s.objects[si] : NULL;
            mat4 inv, rel = mat4_identity();
            if (so && mat4_inverse(object_matrix(so), &inv)) rel = mat4_mul(inv, object_matrix(o));
            if (pass == 0) {
                rel0[k] = rel;
                printf("hair %d %s: superficie %d %s | hair: pai %d tipo %d osso '%s' deform %d mod %d | superficie: pai %d tipo %d osso "
                       "'%s' deform %d mod %d, %u verts\n",
                       i, o->name, si, so ? so->name : "-", o->parent, o->parent_type, o->parent_bone, o->deform_armature,
                       o->deform_modifier, so ? so->parent : -9, so ? so->parent_type : -9, so ? so->parent_bone : "",
                       so ? so->deform_armature : -9, so ? so->deform_modifier : 0, so ? s.meshes[so->mesh].vert_count : 0);
                if (so && so->deform_modifier) {
                    const Mesh* m = &s.meshes[so->mesh];
                    for (int g = 0; g < m->vgroup_count; g++) {
                        uint32_t cnt = 0;
                        for (uint32_t v = 0; v < m->vert_count; v++)
                            if (m->vgroups[g].w[v] > 0) cnt++;
                        if (cnt) printf("    grupo %s: %u verts\n", m->vgroups[g].name, cnt);
                    }
                    printf("    pai do hair: %s; pai da superficie: %s\n", s.objects[o->parent].name, s.objects[so->parent].name);
                }
            } else {
                float d = 0;
                for (int e = 0; e < 16; e++) d = fmaxf(d, fabsf(rel.m[e] - rel0[k].m[e]));
                vec3 sp = so ? mat4_mul_point(object_matrix(so), v3(0, 0, 0)) : v3(0, 0, 0);
                vec3 hp = mat4_mul_point(object_matrix(o), v3(0, 0, 0));
                printf("  q%d hair %s: matriz relativa mudou %.4f; origem do hair %.3f %.3f %.3f, da superficie %.3f %.3f %.3f\n", fr, o->name, d,
                       hp.x, hp.y, hp.z, sp.x, sp.y, sp.z);
                if (so && so->deform_modifier) {
                    const Mesh* rest = &s.meshes[so->mesh];
                    bool pend = object_deform_pending(&s, so);
                    const Mesh* e = object_eval_mesh(&s, so);
                    float mv = 0;
                    if (e && e != rest && e->vert_count == rest->vert_count)
                        for (uint32_t v = 0; v < rest->vert_count; v++) mv = fmaxf(mv, v3_len(v3_sub(e->co[v], rest->co[v])));
                    printf("    superficie deformada: deform_on %d deformed %d pendente %d eval==rest %d, maior desvio do repouso %.3f m; "
                           "hair tipo %d fios na CPU %d psys %d\n",
                           rest->deform_on, rest->deformed != NULL, pend, e == rest, mv, h->kind, hair_cpu_strands(h), hair_psys_active(h));
                    // what the hair takes now (hair_surface_def), against the evaluated (subdivided) mesh's middle
                    const vec3* def = hair_surface_def(&s, h, so, NULL);
                    vec3 cd = v3(0, 0, 0), ce = v3(0, 0, 0);
                    float dv = 0;
                    if (def)
                        for (uint32_t v = 0; v < rest->vert_count; v++) {
                            cd = v3_add(cd, def[v]);
                            dv = fmaxf(dv, v3_len(v3_sub(def[v], rest->co[v])));
                        }
                    for (uint32_t v = 0; e && v < e->vert_count; v++) ce = v3_add(ce, e->co[v]);
                    if (def) cd = v3_scale(cd, 1.0f / (float)rest->vert_count);
                    if (e && e->vert_count) ce = v3_scale(ce, 1.0f / (float)e->vert_count);
                    printf("    o hair recebe: %s, desvio do repouso %.3f m; meio %.3f %.3f %.3f, meio da malha avaliada %.3f %.3f %.3f (%u verts)\n",
                           def ? "deformada" : "NADA (repouso)", dv, cd.x, cd.y, cd.z, ce.x, ce.y, ce.z, e ? e->vert_count : 0);
                }
            }
            k++;
        }
    }
    scene_clear(&s);
    return 0;
}

static int bonecol_probe(const char* path, int frames) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    int cap = 4096, n = 0;
    ProbeBone* pb = malloc(sizeof *pb * (size_t)cap);
    ProbeBone* col = malloc(sizeof *col * (size_t)cap);
    int ncol = 0;
    for (int o = 0; o < s.object_count; o++) {
        if (s.objects[o].type != OBJ_ARMATURE) continue;
        Armature* a = object_armature(&s, &s.objects[o]);
        if (!a) continue;
        printf("armature %s: dyn %d substeps %d iter %d margin %g colide malhas proprias %d outras %d\n", s.objects[o].name,
               a->dyn.enabled, a->dyn.substeps, a->dyn.iterations, a->dyn.margin, a->dyn.collide_own, a->dyn.collide_others);
        for (int b = 0; b < a->bone_count; b++) {
            BoneDynamics* dm = &a->bones[b].dyn;
            if (getenv("PROBE_NOBONES")) dm->collide_bones = false;
            if (getenv("PROBE_NOMESH")) dm->collide_mesh = false;
            const BoneDynamics* d = dm;
            if ((d->enabled || d->collider) && n < cap) {
                if (d->enabled) pb[n++] = (ProbeBone){ o, b };
                else col[ncol++] = (ProbeBone){ o, b };
                printf("  %-24s pai %-20s %s modo %d rig %.2f amort %.2f grav %.2f inerc %.2f arrasto %.2f cone %.0f raio %.4f "
                       "osso-osso %d malha %d len %.4f\n",
                       a->bones[b].name, a->bones[b].parent >= 0 ? a->bones[a->bones[b].parent].name : "-",
                       d->enabled ? "SIM" : "colisor", d->mode, d->stiffness, d->damping, d->gravity, d->inertia, d->drag,
                       TL_RAD2DEG(d->angle_limit), d->radius, d->collide_bones, d->collide_mesh, a->bones[b].length);
            }
        }
    }
    if (getenv("PROBE_OBJS")) // the mesh objects and their vertex groups of the simulated bones (max weight, vertices)
        for (int o = 0; o < s.object_count; o++) {
            const Object* ob = &s.objects[o];
            if (ob->type != OBJ_MESH || ob->mesh < 0) continue;
            const Mesh* m = &s.meshes[ob->mesh];
            printf("obj %d %s: deform %d, %u verts, colisao %d, visivel %d, pai %d %s\n", o, ob->name, object_deform_armature(&s, ob),
                   m->vert_count, ob->collision.use, ob->visible, ob->parent, ob->parent_bone);
            for (int k = 0; k < m->vgroup_count; k++) {
                if (strncmp(m->vgroups[k].name, "Wire", 4) != 0) continue;
                float mx = 0;
                uint32_t cnt = 0;
                for (uint32_t v = 0; v < m->vert_count; v++)
                    if (m->vgroups[k].w[v] > 0) cnt++, mx = fmaxf(mx, m->vgroups[k].w[v]);
                printf("    grupo %s: %u verts, max %.3f\n", m->vgroups[k].name, cnt, mx);
            }
        }
    printf("%d ossos simulados, %d só colisores; quadros %d..%d\n", n, ncol, s.frame_start, s.frame_end);
    if (frames <= 0) frames = s.frame_end - s.frame_start + 1;
    vec3* prev_dir = calloc((size_t)n, sizeof(vec3));
    vec3* prev_tail = calloc((size_t)n, sizeof(vec3));
    float worst_stretch = 0, worst_fold = 0, worst_pen = 0, worst_jump = 0, worst_cpen = 0;
    int f_stretch = -1, f_fold = -1, f_pen = -1, f_jump = -1, f_cpen = -1, jumps = 0;
    char w_pen[96] = "", w_jump[64] = "", w_fold[64] = "", w_cpen[96] = "";
    for (int i = 0; i < frames; i++) {
        int fr = s.frame_start + i;
        anim_evaluate_scene(&s, (float)fr);
        s.frame_current = fr;
        scene_evaluate(&s, -1);
        float fs = 0, ff = 0, fp = 0, fj = 0, fc = 0;
        for (int k = 0; k < n; k++) {
            Armature* a = object_armature(&s, &s.objects[pb[k].obj]);
            const Bone* bo = &a->bones[pb[k].bone];
            mat4 w = object_matrix(&s.objects[pb[k].obj]);
            vec3 h = mat4_mul_point(w, bone_pose_head(bo)), t = mat4_mul_point(w, bone_pose_tail(bo));
            vec3 dir = v3_sub(t, h);
            float l = v3_len(dir), rest = bo->length * cbrtf(fabsf(mat4_det3(w)));
            float st = rest > 1e-7f ? fabsf(l / rest - 1.0f) : 0;
            if (st > fs) fs = st;
            if (st > worst_stretch) worst_stretch = st, f_stretch = fr;
            if (bo->parent >= 0) {
                const Bone* pa = &a->bones[bo->parent];
                vec3 pd = v3_sub(mat4_mul_point(w, bone_pose_tail(pa)), mat4_mul_point(w, bone_pose_head(pa)));
                float cang = v3_dot(v3_norm(pd), v3_norm(dir));
                float ang = TL_RAD2DEG(acosf(clampf(cang, -1, 1)));
                if (ang > ff) ff = ang;
                if (ang > worst_fold) worst_fold = ang, f_fold = fr, snprintf(w_fold, sizeof w_fold, "%s", bo->name);
            }
            if (i > 0) {
                float cj = v3_dot(v3_norm(prev_dir[k]), v3_norm(dir));
                float jang = TL_RAD2DEG(acosf(clampf(cj, -1, 1)));
                if (jang > fj) fj = jang;
                if (jang > 60.0f) jumps++;
                if (jang > worst_jump) worst_jump = jang, f_jump = fr, snprintf(w_jump, sizeof w_jump, "%s", bo->name);
            }
            prev_dir[k] = dir;
            prev_tail[k] = t;
            // capsules of other simulated bones (not the parent, the children nor the siblings at a shared head)
            float rk = bo->dyn.radius * cbrtf(fabsf(mat4_det3(w)));
            for (int j = k + 1; j < n; j++) {
                Armature* a2 = object_armature(&s, &s.objects[pb[j].obj]);
                const Bone* b2 = &a2->bones[pb[j].bone];
                if (pb[j].obj == pb[k].obj && (b2->parent == pb[k].bone || bo->parent == pb[j].bone || b2->parent == bo->parent))
                    continue;
                if (!bo->dyn.collide_bones && !b2->dyn.collide_bones) continue;
                mat4 w2 = object_matrix(&s.objects[pb[j].obj]);
                vec3 h2 = mat4_mul_point(w2, bone_pose_head(b2)), t2 = mat4_mul_point(w2, bone_pose_tail(b2));
                float rr = rk + b2->dyn.radius * cbrtf(fabsf(mat4_det3(w2)));
                float d = sqrtf(probe_seg2(h, t, h2, t2));
                float pen = rr > 0 ? (rr - d) / rr : 0;
                if (pen > fp) fp = pen;
                if (pen > worst_pen) worst_pen = pen, f_pen = fr, snprintf(w_pen, sizeof w_pen, "%s x %s", bo->name, b2->name);
            }
            if (bo->dyn.collide_bones)
                for (int j = 0; j < ncol; j++) {
                    Armature* a2 = object_armature(&s, &s.objects[col[j].obj]);
                    const Bone* b2 = &a2->bones[col[j].bone];
                    if (col[j].obj == pb[k].obj && (col[j].bone == bo->parent || b2->parent == pb[k].bone)) continue;
                    mat4 w2 = object_matrix(&s.objects[col[j].obj]);
                    vec3 h2 = mat4_mul_point(w2, bone_pose_head(b2)), t2 = mat4_mul_point(w2, bone_pose_tail(b2));
                    float rr = rk + b2->dyn.radius * cbrtf(fabsf(mat4_det3(w2)));
                    float d = sqrtf(probe_seg2(h, t, h2, t2));
                    float pen = rr > 0 ? (rr - d) / rr : 0;
                    if (pen > fc) fc = pen;
                    if (pen > worst_cpen) worst_cpen = pen, f_cpen = fr, snprintf(w_cpen, sizeof w_cpen, "%s x %s", bo->name, b2->name);
                }
        }
        const char* dump = getenv("PROBE_DUMP");
        if (dump && fr >= atoi(dump) && fr < atoi(dump) + 4) {
            for (int o = 0; o < s.object_count; o++) {
                const Object* ob = &s.objects[o];
                if (ob->type != OBJ_MESH || !ob->collision.use || ob->mesh < 0) continue;
                const Mesh* em = object_eval_mesh(&s, ob);
                if (!em) em = &s.meshes[ob->mesh];
                mat4 w = object_matrix(ob);
                vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
                for (uint32_t v = 0; v < em->vert_count; v++) {
                    vec3 p = mat4_mul_point(w, em->co[v]);
                    lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
                    hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
                }
                printf("    q%d colisor %d %s: %.3f %.3f %.3f .. %.3f %.3f %.3f (inner %.3f outer %.3f)\n", fr, o, ob->name, lo.x, lo.y,
                       lo.z, hi.x, hi.y, hi.z, ob->collision.thickness_inner, ob->collision.thickness_outer);
            }
            for (int k = 0; k < n; k++) {
                Armature* a = object_armature(&s, &s.objects[pb[k].obj]);
                const Bone* bo = &a->bones[pb[k].bone];
                mat4 w = object_matrix(&s.objects[pb[k].obj]);
                vec3 h = mat4_mul_point(w, bone_pose_head(bo)), t = mat4_mul_point(w, bone_pose_tail(bo));
                printf("    q%d %s: %.3f %.3f %.3f -> %.3f %.3f %.3f\n", fr, bo->name, h.x, h.y, h.z, t.x, t.y, t.z);
            }
        }
        if (getenv("PROBE_ALL") || fj > 60.0f || fp > 0.5f || fc > 0.5f)
            printf("  q%4d: esticado %.3f dobra %5.1f° entre-capsulas %.2f no-colisor %.2f salto %5.1f°\n", fr, fs, ff, fp, fc, fj);
    }
    printf("pior esticado %.4f (q%d) | pior dobra %.1f° (q%d, %s) | pior capsulas simuladas %.2f do raio (q%d, %s) | "
           "pior no colisor %.2f (q%d, %s) | pior salto %.1f° (q%d, %s), %d saltos > 60°\n",
           worst_stretch, f_stretch, worst_fold, f_fold, w_fold, worst_pen, f_pen, w_pen, worst_cpen, f_cpen, w_cpen, worst_jump,
           f_jump, w_jump, jumps);
    free(pb), free(col), free(prev_dir), free(prev_tail);
    scene_clear(&s);
    return 0;
}
