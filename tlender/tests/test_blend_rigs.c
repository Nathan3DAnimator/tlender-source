// Rigs from .blend files: any file against tools/rig_compare_ref.py (poses, objects and deformed vertices of random
// poses as Blender evaluates them), and the synthetic cases of what those files use. Included by test_core.c after
// test_ik.c (ikc_name, ikc_bone_diff).

#include "modifier.h"
#include "modifier_eval.h"
#include "mod_mesh.h"
#include "shapekey.h"

// The modifiers after the last Armature one off (the script turns them off in Blender).
static void brc_trim_stacks(Scene* s) {
    for (int o = 0; o < s->object_count; o++) {
        int last = -1;
        for (int i = 0; i < s->mods.count; i++)
            if (s->mods.items[i].object == o && s->mods.items[i].type == MOD_ARMATURE) last = i;
        for (int i = last + 1; i < s->mods.count; i++)
            if (s->mods.items[i].object == o) s->mods.items[i].flags &= ~(uint32_t)MODF_VIEWPORT;
    }
    s->mods.revision++;
}

static int brc_floats(const char* p, float* v, int n) {
    int got = 0, adv = 0;
    for (; got < n && sscanf(p, "%f%n", &v[got], &adv) == 1; got++) p += adv;
    return got;
}

typedef struct BrcWorst {
    float d;
    char what[160];
} BrcWorst;

static void brc_note(BrcWorst* w, float d, const char* fmt, const char* a, const char* b) {
    if (d <= w->d) return;
    w->d = d;
    snprintf(w->what, sizeof w->what, fmt, a, b);
}

// The largest distance from a point of b to the nearest point of a (a grid over a's box).
static float brc_set_dist(const vec3* a, int na, const vec3* b, int nb) {
    if (na <= 0 || nb <= 0) return na == nb ? 0.0f : 1e30f;
    vec3 lo = a[0], hi = a[0];
    for (int i = 1; i < na; i++) lo = v3_min(lo, a[i]), hi = v3_max(hi, a[i]);
    vec3 ext = v3_sub(hi, lo);
    float cell = fmaxf(fmaxf(ext.x, fmaxf(ext.y, ext.z)) / cbrtf((float)na) * 1.5f, 1e-5f);
    int dim[3];
    for (int k = 0; k < 3; k++) dim[k] = (int)fminf(v3_get(ext, k) / cell, 255.0f) + 1;
    int ncell = dim[0] * dim[1] * dim[2];
    int* start = calloc((size_t)ncell + 1, sizeof *start);
    int* idx = malloc(sizeof *idx * (size_t)na);
    int* cof = malloc(sizeof *cof * (size_t)na);
    for (int i = 0; i < na; i++) {
        int c[3];
        for (int k = 0; k < 3; k++) c[k] = (int)fminf((v3_get(a[i], k) - v3_get(lo, k)) / cell, (float)(dim[k] - 1));
        cof[i] = (c[2] * dim[1] + c[1]) * dim[0] + c[0];
        start[cof[i] + 1]++;
    }
    for (int c = 0; c < ncell; c++) start[c + 1] += start[c];
    int* fill = malloc(sizeof *fill * (size_t)ncell);
    memcpy(fill, start, sizeof *fill * (size_t)ncell);
    for (int i = 0; i < na; i++) idx[fill[cof[i]]++] = i;
    float worst = 0.0f;
    for (int j = 0; j < nb; j++) {
        float best = 1e30f;
        int c0[3];
        for (int k = 0; k < 3; k++) c0[k] = (int)floorf((v3_get(b[j], k) - v3_get(lo, k)) / cell);
        for (int r = 0; r < 64 && best > (float)(r - 1) * cell; r++) // rings of cells until nothing nearer can be found
            for (int z = c0[2] - r; z <= c0[2] + r; z++)
                for (int y = c0[1] - r; y <= c0[1] + r; y++)
                    for (int x = c0[0] - r; x <= c0[0] + r; x++) {
                        if (abs(x - c0[0]) != r && abs(y - c0[1]) != r && abs(z - c0[2]) != r) continue;
                        if (x < 0 || y < 0 || z < 0 || x >= dim[0] || y >= dim[1] || z >= dim[2]) continue;
                        int c = (z * dim[1] + y) * dim[0] + x;
                        for (int q = start[c]; q < start[c + 1]; q++) best = fminf(best, v3_len(v3_sub(a[idx[q]], b[j])));
                    }
        worst = fmaxf(worst, best);
    }
    free(start);
    free(idx);
    free(cof);
    free(fill);
    return worst;
}

// tlender_tests blend-rig-compare <file.blend> <file.txt> [tolerance m]. Vertices are compared by index; a mesh whose
// numbering differs (a Subdivision or a Mirror's merge before the Armature: Blender numbers them its own way) by the
// distance to the nearest vertex both ways.
static void brc_compare(const char* path, const char* txt, float tol) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    FILE* f = fopen(txt, "rb");
    CHECK(f != NULL, "referência %s", txt);
    double t0 = tl_time_seconds();
    if (!f || !bi_import(&s, path, false, &imp)) {
        if (f) fclose(f);
        CHECK(false, "importa %s", path);
        return;
    }
    printf("  importado em %.2f s\n", tl_time_seconds() - t0);
    blend_import_free(&imp);
    for (int i = 0; i < s.armature_cap; i++) s.armatures[i].rest_position = false;
    brc_trim_stacks(&s);
    const char* mute = getenv("TLENDER_RIG_MUTE"); // "bone:constraint;..." as the script's --mute
    for (const char* p = mute; p && *p;) {
        const char* e = strchr(p, ';');
        char item[256];
        snprintf(item, sizeof item, "%.*s", (int)(e ? e - p : (ptrdiff_t)strlen(p)), p);
        char* colon = strchr(item, ':');
        if (colon) {
            *colon = 0;
            for (int i = 0; i < s.armature_cap; i++) {
                Armature* am = &s.armatures[i];
                int b = am->used ? armature_find_bone(am, item) : -1;
                for (int k = 0; b >= 0 && k < am->bones[b].con_count; k++)
                    if (strcmp(am->bones[b].cons[k].name, colon + 1) == 0) am->bones[b].cons[k].enabled = false;
            }
        }
        p = e ? e + 1 : NULL;
    }
    bool verbose = getenv("TLENDER_RIG_VERBOSE") != NULL;
    static char line[4096];
    Armature* a = NULL;
    int arm_obj = -1, kase = -1, mesh_obj = -1;
    const Mesh* em = NULL;
    vec3* ref = NULL; // Blender's vertices of the current mesh
    int nref = 0, cref = 0;
    bool evaluated = false;
    BrcWorst wb = { 0 }, wo = { 0 }, wv = { 0 }, all = { 0 };
    int bones = 0, objs = 0, verts = 0, over_b = 0, reordered = 0;
    for (;;) {
        bool eof = !fgets(line, sizeof line, f);
        char cmd[16] = "", raw[512] = "", name[512] = "", raw2[512] = "", name2[512] = "";
        if (!eof) sscanf(line, "%15s %511s %511s", cmd, raw, raw2);
        ikc_name(raw, name, sizeof name);
        ikc_name(raw2, name2, sizeof name2);
        if (em && (eof || strcmp(cmd, "v") != 0)) { // the mesh's vertices are all read
            float d = 0.0f;
            int printed = 0;
            for (int v = 0; v < nref && v < (int)em->vert_count; v++) {
                float dv = v3_len(v3_sub(em->co[v], ref[v]));
                if (verbose && dv > (getenv("TLENDER_RIG_VTOL") ? (float)atof(getenv("TLENDER_RIG_VTOL")) : 0.05f) && printed++ < 6 && getenv("TLENDER_RIG_VERTS"))
                    printf("      #%d: tlender %.4f %.4f %.4f, blender %.4f %.4f %.4f\n", v, em->co[v].x, em->co[v].y, em->co[v].z,
                           ref[v].x, ref[v].y, ref[v].z);
                d = fmaxf(d, dv);
            }
            bool by_pos = false;
            if (d > tol) {
                float ds = fmaxf(brc_set_dist(em->co, (int)em->vert_count, ref, nref), brc_set_dist(ref, nref, em->co, (int)em->vert_count));
                if (ds < d) d = ds, by_pos = true, reordered++;
            }
            verts += nref;
            if (verbose) printf("    malha %s: pior %.3g m%s\n", s.objects[mesh_obj].name, d, by_pos ? " (por posição)" : "");
            if (verbose && d > tol && getenv("TLENDER_RIG_VERTS") && s.objects[mesh_obj].mesh >= 0 && s.meshes[s.objects[mesh_obj].mesh].sk) {
                const ShapeKeys* ks = s.meshes[s.objects[mesh_obj].mesh].sk; // the values after the evaluation (drivers)
                for (int k = 0; k < ks->count; k++) printf("      key %s = %.4g%s\n", ks->keys[k].name, ks->keys[k].value, ks->keys[k].mute ? " (mute)" : "");
            }
            brc_note(&wv, d, "%s%s", s.objects[mesh_obj].name, by_pos ? " (por posição)" : "");
            em = NULL;
        }
        if ((eof || strcmp(cmd, "case") == 0 || strcmp(cmd, "end") == 0) && kase >= 0) {
            printf("  caso %d: ossos %d (pior %.3g m %s; %d acima), objetos %d (pior %.3g %s), vértices %d (pior %.3g m %s; %d malhas por posição)\n",
                   kase, bones, wb.d, wb.what, over_b, objs, wo.d, wo.what, verts, wv.d, wv.what, reordered);
            CHECK(wb.d <= tol, "caso %d: ossos (pior %.3g m: %s)", kase, wb.d, wb.what);
            CHECK(wo.d <= tol, "caso %d: objetos (pior %.3g: %s)", kase, wo.d, wo.what);
            CHECK(wv.d <= tol, "caso %d: vértices (pior %.3g m: %s)", kase, wv.d, wv.what);
            if (wv.d > all.d) all = wv;
            if (wb.d > all.d) all = wb;
            kase = -1;
        }
        if (eof || strcmp(cmd, "end") == 0) break;
        if (strcmp(cmd, "case") == 0) {
            kase = atoi(raw);
            memset(&wb, 0, sizeof wb);
            memset(&wo, 0, sizeof wo);
            memset(&wv, 0, sizeof wv);
            bones = objs = verts = over_b = reordered = 0;
            evaluated = false;
        } else if (strcmp(cmd, "arm") == 0) {
            arm_obj = bi_find_object(&s, name);
            a = arm_obj >= 0 ? object_armature(&s, &s.objects[arm_obj]) : NULL;
        } else if (strcmp(cmd, "set") == 0 && a) {
            int b = armature_find_bone(a, name);
            float v[10];
            if (b < 0 || brc_floats(line + 4 + strlen(raw), v, 10) != 10) continue;
            a->bones[b].loc = v3(v[0], v[1], v[2]);
            memcpy(a->bones[b].quat, v + 3, sizeof(float) * 4);
            a->bones[b].scale = v3(v[7], v[8], v[9]);
        } else if (strcmp(cmd, "sk") == 0) {
            int o = bi_find_object(&s, name);
            if (o < 0 || s.objects[o].mesh < 0) continue;
            ShapeKeys* sk = s.meshes[s.objects[o].mesh].sk;
            if (!sk) continue;
            float v = 0.0f;
            sscanf(line + 4 + strlen(raw) + 1 + strlen(raw2), "%f", &v);
            for (int k = 0; k < sk->count; k++)
                if (strcmp(sk->keys[k].name, name2) == 0) sk->keys[k].value = v;
        } else if (strcmp(cmd, "pose") == 0 || strcmp(cmd, "obj") == 0 || strcmp(cmd, "mesh") == 0) {
            if (!evaluated) {
                double e0 = tl_time_seconds();
                scene_update_world(&s);
                if (verbose && kase == 0 && getenv("TLENDER_RIG_DRIVERS")) // every driver with its first targets
                    for (int di = 0; di < s.rig.driver_count; di++) {
                        const Driver* dv = &s.rig.drivers[di];
                        printf("    driver %d %s/%s %s ch %d: %s%s", di, dv->object >= 0 && dv->object < s.object_count ? s.objects[dv->object].name : "?",
                               dv->bone, dv->prop, dv->channel, dv->expr, dv->invalid ? " (inválido)" : "");
                        for (int v = 0; v < dv->var_count; v++)
                            printf(" [%s: obj %d osso '%s' prop '%s']", dv->vars[v].name, dv->vars[v].t[0].object, dv->vars[v].t[0].bone,
                                   dv->vars[v].t[0].prop);
                        printf("\n");
                    }
                if (verbose && kase == 0) // drivers that do not run as written (a target missing, Blender's invalid flag)
                    for (int di = 0; di < s.rig.driver_count; di++)
                        if (rig_driver_error(&s, di) && rig_driver_error(&s, di)[0])
                            printf("    driver %s%s%s %s: %s%s%c", s.rig.drivers[di].object >= 0 ? s.objects[s.rig.drivers[di].object].name : "?",
                                   s.rig.drivers[di].bone[0] ? "/" : "", s.rig.drivers[di].bone, s.rig.drivers[di].prop, rig_driver_error(&s, di),
                                   s.rig.drivers[di].invalid ? " (inválido)" : "", 10);
                if (verbose && a) {
                    int nc = 0;
                    for (int bb = 0; bb < a->bone_count; bb++) nc += rig_bone_in_cycle(&s, a, bb) ? 1 : 0;
                    printf("    ciclos: %d no grafo da cena, %d ossos em ciclo%c", rig_cycle_count(&s), nc, 10);
                }
                if (verbose) { // objects whose parent matrix is not what their parent shows now (evaluated too early)
                    for (int oi = 0; oi < s.object_count; oi++) {
                        const Object* ob = &s.objects[oi];
                        if (ob->parent < 0) continue;
                        mat4 want = mat4_mul(scene_parent_world(&s, ob), ob->parent_inv);
                        float dd = 0.0f;
                        for (int q = 0; q < 16; q++) dd = fmaxf(dd, fabsf(want.m[q] - ob->parent_mat.m[q]));
                        if (dd > 1e-3f) printf("    objeto atrasado %s (pai %s, osso %s): %.3g%c", ob->name, s.objects[ob->parent].name, ob->parent_bone, dd, 10);
                    }
                }
                if (getenv("TLENDER_RIG_TWICE")) { // a study: everything evaluated again from scratch
                    rig_touch(&s);
                    scene_update_world(&s);
                }
                scene_evaluate(&s, -1);
                if (verbose) printf("    avaliação %.2f ms\n", (tl_time_seconds() - e0) * 1e3);
                evaluated = true;
            }
            if (strcmp(cmd, "pose") == 0 && a) {
                int b = armature_find_bone(a, name);
                float m[16];
                if (b < 0 || brc_floats(line + 5 + strlen(raw), m, 16) != 16) continue;
                float d = ikc_bone_diff(&a->bones[b], m);
                bones++;
                if (d > tol) {
                    over_b++;
                    if (verbose) {
                        const float* P = a->bones[b].pose.m;
                        printf("    osso %s: %.3g m\n", name, d);
                        if (getenv("TLENDER_RIG_VERTS"))
                            for (int r = 0; r < 3; r++)
                                printf("      [%7.4f %7.4f %7.4f %7.4f]  blender [%7.4f %7.4f %7.4f %7.4f]\n", P[r], P[4 + r], P[8 + r],
                                       P[12 + r], m[r * 4], m[r * 4 + 1], m[r * 4 + 2], m[r * 4 + 3]);
                    }
                }
                brc_note(&wb, d, "%s/%s", s.objects[arm_obj].name, name);
            } else if (strcmp(cmd, "obj") == 0) {
                int o = bi_find_object(&s, name);
                float m[16];
                if (o < 0 || brc_floats(line + 4 + strlen(raw), m, 16) != 16) continue;
                mat4 w = object_matrix(&s.objects[o]);
                float d = 0.0f;
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 4; c++) d = fmaxf(d, fabsf(w.m[c * 4 + r] - m[r * 4 + c]));
                objs++;
                if (d > tol && verbose) printf("    objeto %s: %.3g\n", name, d);
                brc_note(&wo, d, "%s%s", name, "");
            } else {
                mesh_obj = bi_find_object(&s, name);
                em = mesh_obj >= 0 ? object_eval_mesh(&s, &s.objects[mesh_obj]) : NULL;
                int n = atoi(raw2);
                nref = 0;
                if (n > cref) {
                    free(ref);
                    cref = n;
                    ref = malloc(sizeof *ref * (size_t)cref);
                }
                if (em && (int)em->vert_count != n) {
                    printf("    %s: %u vértices, o Blender %d\n", name, em->vert_count, n);
                    CHECK(false, "caso %d: %s com %u vértices, o Blender %d", kase, name, em->vert_count, n);
                    em = NULL;
                }
            }
        } else if (strcmp(cmd, "v") == 0 && em && nref < cref) {
            float p[3];
            if (sscanf(line + 2, "%f %f %f", &p[0], &p[1], &p[2]) == 3) ref[nref++] = v3(p[0], p[1], p[2]);
        }
    }
    free(ref);
    fclose(f);
    scene_clear(&s);
    printf("  pior de todos os casos: %.3g m (%s)\n", all.d, all.what);
}

static int test_blend_rig_compare(const char* path, const char* txt, float tol) {
    brc_compare(path, txt, tol);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// --- Bone inheritance (tools/bone_inherit_ref.py) ---

typedef struct InhRefBone {
    const char* name;
    int parent, connected;
    float head[3], tail[3], roll;
    int inherit_scale, hinge, no_local_location;
    float loc[3], quat[4], scale[3];
    float pose[16]; // Blender's pose matrix (armature space, column-major)
} InhRefBone;

static const InhRefBone INH_REF[] = {
#include "bone_inherit_ref.inc"
};
#define INH_REF_N ((int)(sizeof INH_REF / sizeof INH_REF[0]))

static float brc_mat_diff(mat4 m, const float* ref) {
    float d = 0.0f;
    for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(m.m[k] - ref[k]));
    return d;
}

// Every bone of the reference against Blender; from_file: the armature imported from tests/data/rigs/inherit.blend.
static void test_bone_inherit_cases(Armature* a, const char* tag) {
    float worst = 0.0f;
    const char* wn = "";
    for (int i = 0; i < INH_REF_N; i++) {
        int b = armature_find_bone(a, INH_REF[i].name);
        CHECK(b >= 0, "%s: osso %s", tag, INH_REF[i].name);
        if (b < 0) continue;
        float d = brc_mat_diff(a->bones[b].pose, INH_REF[i].pose);
        if (d > 1e-4f) printf("    %s: %s a %.3g\n", tag, INH_REF[i].name, d);
        if (d > worst) worst = d, wn = INH_REF[i].name;
    }
    CHECK(worst < 1e-4f, "%s: herança de %d ossos igual à do Blender (pior %.2e: %s)", tag, INH_REF_N, worst, wn);
    // The channels back from the poses (Blender's pose_to_bone): G/R/S, Apply Visual Transform and snapping use it
    float wl = 0.0f;
    for (int i = 0; i < INH_REF_N; i++) {
        int b = armature_find_bone(a, INH_REF[i].name);
        if (b < 0) continue;
        Bone* bn = &a->bones[b];
        mat4 local = armature_pose_to_local(a, b, bn->pose);
        mat4 chan = mat4_mul(mat4_translate(bn->connected && bn->parent >= 0 ? v3(0, 0, 0) : bn->loc), mat4_mul(mat4_from_quat(bn->quat), mat4_scale(bn->scale)));
        for (int k = 0; k < 16; k++) wl = fmaxf(wl, fabsf(local.m[k] - chan.m[k]));
    }
    CHECK(wl < 1e-4f, "%s: canais de volta da pose (pior %.2e)", tag, wl);
}

static void test_bone_inherit(void) {
    printf("Herança de ossos (Blender 5.3):\n");
    static Armature a;
    armature_init(&a);
    for (int i = 0; i < INH_REF_N; i++) {
        const InhRefBone* r = &INH_REF[i];
        int b = armature_add_bone(&a, r->name, v3(r->head[0], r->head[1], r->head[2]), v3(r->tail[0], r->tail[1], r->tail[2]));
        Bone* bn = &a.bones[b];
        bn->parent = r->parent;
        bn->connected = r->connected != 0;
        bn->roll = r->roll;
        bn->inherit_scale = (uint8_t)r->inherit_scale;
        bn->hinge = r->hinge != 0;
        bn->no_local_location = r->no_local_location != 0;
        bn->loc = v3(r->loc[0], r->loc[1], r->loc[2]);
        memcpy(bn->quat, r->quat, sizeof bn->quat);
        bn->scale = v3(r->scale[0], r->scale[1], r->scale[2]);
    }
    armature_update(&a);
    test_bone_inherit_cases(&a, "construída");
    // The same through the rig graph (the evaluation the app uses)
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/rigs/inherit.blend", TLENDER_SOURCE_DIR);
    bool ok = bi_import(&s, path, false, &imp);
    CHECK(ok, "importa tests/data/rigs/inherit.blend");
    if (ok) {
        blend_import_free(&imp);
        int o = bi_find_object(&s, "InheritRig");
        Armature* ia = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        CHECK(ia != NULL, "armature importada");
        if (ia) {
            int changed = 0;
            for (int i = 0; i < INH_REF_N; i++) {
                int b = armature_find_bone(ia, INH_REF[i].name);
                if (b >= 0 && (ia->bones[b].inherit_scale != INH_REF[i].inherit_scale || ia->bones[b].hinge != (INH_REF[i].hinge != 0) ||
                               ia->bones[b].no_local_location != (INH_REF[i].no_local_location != 0)))
                    printf("    %s: importado %d %d %d, Blender %d %d %d\n", INH_REF[i].name, ia->bones[b].inherit_scale, ia->bones[b].hinge,
                           ia->bones[b].no_local_location, INH_REF[i].inherit_scale, INH_REF[i].hinge, INH_REF[i].no_local_location);
                if (b >= 0)
                    changed += ia->bones[b].inherit_scale != INH_REF[i].inherit_scale || ia->bones[b].hinge != (INH_REF[i].hinge != 0) ||
                               ia->bones[b].no_local_location != (INH_REF[i].no_local_location != 0);
            }
            CHECK(changed == 0, "importador: herança lida do .blend (%d ossos diferentes)", changed);
            scene_update_world(&s);
            test_bone_inherit_cases(ia, "importada");
        }
    }
    scene_clear(&s);
    armature_free(&a);
}

// The synthetic rig (tools/rig_cases_ref.py) in a pose: every bone channel turned a little.
static void rig_cases_pose(Scene* s, float t) {
    for (int i = 0; i < s->armature_cap; i++) {
        Armature* a = &s->armatures[i];
        if (!a->used) continue;
        for (int b = 0; b < a->bone_count; b++) {
            float q[4];
            quat_from_axis_angle(v3_norm(v3(0.4f, 0.3f + 0.1f * (float)b, 0.8f)), 0.3f * sinf(t + (float)b), q);
            memcpy(a->bones[b].quat, q, sizeof q);
            a->bones[b].scale = v3(1.0f + 0.1f * sinf(t * 2 + (float)b), 1.0f, 1.0f - 0.1f * sinf(t + (float)b));
        }
    }
}

static int rig_cases_path(char* out, size_t cap, const char* name) {
    return snprintf(out, cap, "%s/tests/data/rigs/%s", TLENDER_SOURCE_DIR, name);
}

// What the rigs need goes through a .tlend: inheritance, rotation orders, constraint options, the Generator of a
// driver and Preserve Volume, the same poses and vertices after opening it.
static void test_rig_cases_tlend(void) {
    printf("Rigs: .tlend v87 (herança, opções das restrições, Generator, Preserve Volume)\n");
    static Scene s, t;
    scene_init_empty(&s);
    char path[1024];
    rig_cases_path(path, sizeof path, "cases.blend");
    BlendImport imp;
    bool ok = bi_import(&s, path, false, &imp);
    CHECK(ok, "importa cases.blend");
    if (!ok) return;
    blend_import_free(&imp);
    rig_cases_pose(&s, 0.7f);
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* file = "tlender_test_rigs.tlend";
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "salvar: %s", err);
    ok = scene_load_file(&t, NULL, file, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        scene_evaluate(&t, -1);
        int ra = bi_find_object(&s, "CasesRig"), rb = bi_find_object(&t, "CasesRig");
        const Armature *a = object_armature_c(&s, &s.objects[ra]), *b = object_armature_c(&t, &t.objects[rb]);
        float worst = 0.0f;
        for (int i = 0; i < a->bone_count; i++) worst = fmaxf(worst, brc_mat_diff(b->bones[i].pose, a->bones[i].pose.m));
        int pv = bi_find_object(&t, "PV_Tube"), gen = 0, cxb = 0;
        for (int d = 0; d < t.rig.driver_count; d++) gen += t.rig.drivers[d].gen_order != 0;
        for (int i = 0; i < b->bone_count; i++)
            for (int k = 0; k < b->bones[i].con_count; k++) cxb += b->bones[i].cons[k].euler_order || b->bones[i].cons[k].mix || b->bones[i].cons[k].uniform;
        CHECK(worst < 1e-5f, "poses iguais depois de abrir (%.2e)", worst);
        CHECK(gen == 1 && cxb >= 4 && pv >= 0 && t.objects[pv].deform_preserve_volume && b->bones[armature_find_bone(b, "heel_roll")].rot_order == 5 &&
                  b->bones[armature_find_bone(b, "rel_parent")].relative_parent,
              "campos novos guardados (Generator %d, opções %d, Preserve Volume, ordem ZXY, Relative Parenting)", gen, cxb);
        float dv = 0.0f;
        const char* names[] = { "PV_Tube", "Mirror_Half", "Face" };
        for (int n = 0; n < 3; n++) {
            int oa = bi_find_object(&s, names[n]), ob = bi_find_object(&t, names[n]);
            const Mesh* ma = oa >= 0 ? object_eval_mesh(&s, &s.objects[oa]) : NULL;
            const Mesh* mb = ob >= 0 ? object_eval_mesh(&t, &t.objects[ob]) : NULL;
            if (!ma || !mb || ma->vert_count != mb->vert_count) {
                dv = 1e30f;
                continue;
            }
            float dn = 0.0f;
            for (uint32_t i = 0; i < ma->vert_count; i++) dn = fmaxf(dn, v3_len(v3_sub(ma->co[i], mb->co[i])));
            if (dn > 1e-5f) {
                printf("    %s: %.2e m depois de abrir\n", names[n], dn);
                const ShapeKeys* ka = s.meshes[s.objects[oa].mesh].sk;
                const ShapeKeys* kb = t.meshes[t.objects[ob].mesh].sk;
                for (int k = 0; ka && kb && k < ka->count && k < kb->count; k++)
                    printf("      %s %.4f / %s %.4f (rel %d/%d, grupo %s/%s)\n", ka->keys[k].name, ka->keys[k].value, kb->keys[k].name,
                           kb->keys[k].value, ka->keys[k].relative, kb->keys[k].relative, ka->keys[k].vgroup, kb->keys[k].vgroup);
            }
            dv = fmaxf(dv, dn);
        }
        CHECK(dv < 1e-5f, "vértices deformados iguais depois de abrir (%.2e)", dv);
    }
    scene_clear(&t);
    scene_clear(&s);
}

// The synthetic rig through the .blend exporter and back (the newest target): the same poses and vertices, so the new
// options are written as the importer reads them.
static void test_rig_cases_blend_export(void) {
    printf("Rigs: exportar .blend e importar de novo\n");
    static Scene s, t;
    scene_init_empty(&s);
    scene_init_empty(&t);
    char path[1024];
    rig_cases_path(path, sizeof path, "cases.blend");
    BlendImport imp;
    bool ok = bi_import(&s, path, false, &imp);
    if (ok) blend_import_free(&imp);
    rig_cases_pose(&s, 1.3f);
    scene_evaluate(&s, -1);
    BlendExportOptions o;
    blend_export_options_default(&o);
    BlendExportReport rep;
    char err[256] = "";
    const char* file = "tlender_test_rigs_export.blend";
    ok = ok && blend_export_file(&s, file, &o, &rep, err, sizeof err);
    CHECK(ok, "exportar: %s", err);
    ok = ok && bi_import(&t, file, false, &imp);
    CHECK(ok, "importar o exportado");
    if (ok) {
        blend_import_free(&imp);
        rig_cases_pose(&t, 1.3f);
        scene_evaluate(&t, -1);
        int ra = bi_find_object(&s, "CasesRig"), rb = bi_find_object(&t, "CasesRig");
        const Armature *a = object_armature_c(&s, &s.objects[ra]), *b = rb >= 0 ? object_armature_c(&t, &t.objects[rb]) : NULL;
        float worst = b ? 0.0f : 1e30f;
        const char* wn = "";
        for (int i = 0; b && i < a->bone_count; i++) {
            int j = armature_find_bone(b, a->bones[i].name);
            float d = j >= 0 ? brc_mat_diff(b->bones[j].pose, a->bones[i].pose.m) : 1e30f;
            if (d > worst) worst = d, wn = a->bones[i].name;
        }
        CHECK(worst < 1e-4f, "poses iguais depois de exportar e importar (pior %.2e: %s)", worst, wn);
        float dv = 0.0f;
        const char* names[] = { "PV_Tube", "Mirror_Half", "Face" };
        for (int n = 0; n < 3; n++) {
            int oa = bi_find_object(&s, names[n]), ob = bi_find_object(&t, names[n]);
            const Mesh* ma = oa >= 0 ? object_eval_mesh(&s, &s.objects[oa]) : NULL;
            const Mesh* mb = ob >= 0 ? object_eval_mesh(&t, &t.objects[ob]) : NULL;
            if (!ma || !mb || ma->vert_count != mb->vert_count) {
                dv = 1e30f;
                continue;
            }
            float dn = 0.0f;
            for (uint32_t i = 0; i < ma->vert_count; i++) dn = fmaxf(dn, v3_len(v3_sub(ma->co[i], mb->co[i])));
            dv = fmaxf(dv, dn);
        }
        CHECK(dv < 1e-4f, "vértices iguais depois de exportar e importar (%.2e)", dv);
    }
    scene_clear(&t);
    scene_clear(&s);
}

// Bone Selectable off (Blender's Bone.hide_select): Select All and a box pass it by, the Outliner's click makes it
// active only, and it goes through the .tlend (v101) and the .blend (BONE_UNSELECTABLE) and back.
static void test_bone_selectable(void) {
    printf("Rigs: osso não selecionável (Selecionável desligado)\n");
    static Scene s, t, u;
    scene_init_empty(&s);
    char path[1024];
    rig_cases_path(path, sizeof path, "cases.blend");
    BlendImport imp;
    bool ok = bi_import(&s, path, false, &imp);
    CHECK(ok, "importa cases.blend");
    if (!ok) return;
    blend_import_free(&imp);
    int ra = bi_find_object(&s, "CasesRig");
    Armature* a = ra >= 0 ? object_armature(&s, &s.objects[ra]) : NULL;
    int nb = a ? armature_find_bone(a, "rel_parent") : -1;
    CHECK(nb >= 0, "o osso rel_parent");
    if (nb < 0) {
        scene_clear(&s);
        return;
    }
    int imported = 0;
    for (int b = 0; b < a->bone_count; b++) imported += a->bones[b].hide_select;
    CHECK(imported == 0, "os ossos do arquivo são selecionáveis (%d não)", imported);
    a->bones[nb].hide_select = true;
    armature_select_all(a, 0, false);
    int others = 0, shown = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (b != nb && armature_bone_visible(a, b)) shown++, others += a->bones[b].select;
    CHECK(!a->bones[nb].select && others == shown, "Selecionar tudo: só os selecionáveis (%d de %d)", others, shown);
    CHECK(armature_bone_visible(a, nb) && !armature_bone_selectable(a, nb), "continua visível, não selecionável");
    a->bones[nb].select = true; // Select None still deselects it
    armature_select_all(a, 1, false);
    CHECK(!a->bones[nb].select, "Desmarcar tudo também o desmarca");
    // a box over the whole view
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    v.x = 0, v.y = 0, v.w = 800, v.h = 600;
    view3d_update(&v);
    bone_box_select(&v, &s.objects[ra], a, false, -1e5f, -1e5f, 1e5f, 1e5f, SELOP_SET);
    int boxed = 0;
    for (int b = 0; b < a->bone_count; b++) boxed += a->bones[b].select;
    CHECK(boxed > 0 && !a->bones[nb].select, "caixa: passa pelo não selecionável (%d selecionados)", boxed);
    // .tlend
    char err[256] = "";
    const char* file = "tlender_test_bonesel.tlend";
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "salvar: %s", err);
    ok = scene_load_file(&t, NULL, file, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        int rb = bi_find_object(&t, "CasesRig");
        const Armature* b = rb >= 0 ? object_armature_c(&t, &t.objects[rb]) : NULL;
        int n = 0, j = b ? armature_find_bone(b, "rel_parent") : -1;
        for (int k = 0; b && k < b->bone_count; k++) n += b->bones[k].hide_select;
        CHECK(j >= 0 && b->bones[j].hide_select && n == 1, ".tlend: guardado só no osso dele (%d)", n);
    }
    tl_remove_file(file);
    // .blend
    BlendExportOptions o;
    blend_export_options_default(&o);
    BlendExportReport rep;
    const char* bfile = "tlender_test_bonesel.blend";
    ok = blend_export_file(&s, bfile, &o, &rep, err, sizeof err);
    CHECK(ok, "exportar .blend: %s", err);
    scene_init_empty(&u);
    ok = ok && bi_import(&u, bfile, false, &imp);
    CHECK(ok, "importar o .blend exportado");
    if (ok) {
        blend_import_free(&imp);
        int rb = bi_find_object(&u, "CasesRig");
        const Armature* b = rb >= 0 ? object_armature_c(&u, &u.objects[rb]) : NULL;
        int n = 0, j = b ? armature_find_bone(b, "rel_parent") : -1;
        for (int k = 0; b && k < b->bone_count; k++) n += b->bones[k].hide_select;
        CHECK(j >= 0 && b->bones[j].hide_select && n == 1, ".blend: BONE_UNSELECTABLE de ida e volta (%d)", n);
    }
    if (!getenv("TLENDER_KEEP_BONESEL")) tl_remove_file(bfile); // kept: to open in Blender
    scene_clear(&u);
    scene_clear(&t);
    scene_clear(&s);
}

// A Subdivision after the Armature: the stack's stencil table and topology templates frame after frame, against a fresh
// evaluation of the stack.
static void test_rig_cases_stencil(void) {
    printf("Rigs: Subdivision depois do Armature por tabela de estêncil\n");
    static Scene s;
    scene_init_empty(&s);
    char path[1024];
    rig_cases_path(path, sizeof path, "cases.blend");
    BlendImport imp;
    if (!bi_import(&s, path, false, &imp)) {
        CHECK(false, "importa cases.blend");
        return;
    }
    blend_import_free(&imp);
    const char* names[] = { "Mirror_Half", "Face" };
    for (int n = 0; n < 2; n++) {
        int o = bi_find_object(&s, names[n]);
        int k = o >= 0 ? mods_add(&s, o, MOD_SUBSURF) : -1;
        if (k >= 0) s.mods.items[k].subsurf.levels = 2;
    }
    uint32_t h0, b0, f0;
    mods_stencil_stats(&h0, &b0, &f0);
    float worst = 0.0f;
    for (int f = 0; f < 8; f++) {
        rig_cases_pose(&s, 0.4f * (float)f);
        scene_evaluate(&s, -1);
        for (int n = 0; n < 2; n++) {
            int o = bi_find_object(&s, names[n]);
            const Mesh* em = object_eval_mesh(&s, &s.objects[o]);
            Mesh* fresh = mods_eval_export(&s, o, true, false);
            if (!em || !fresh || em->vert_count != fresh->vert_count) worst = 1e30f;
            else
                for (uint32_t v = 0; v < em->vert_count; v++) worst = fmaxf(worst, v3_len(v3_sub(em->co[v], fresh->co[v])));
            if (fresh) mods_mesh_delete(fresh);
        }
    }
    uint32_t h1, b1, f1;
    mods_stencil_stats(&h1, &b1, &f1);
    printf("  %u Subdivisions por tabela, %u tabelas, %u recusadas; pior %.2e m\n", h1 - h0, b1 - b0, f1 - f0, worst);
    CHECK(h1 - h0 >= 8 && b1 - b0 == 2 && f1 == f0, "tabelas feitas e usadas (%u usos, %u tabelas)", h1 - h0, b1 - b0);
    CHECK(worst < 1e-5f, "pilha em cache igual à avaliação nova (%.2e m)", worst);
    scene_clear(&s);
}

// Preserve Volume on the GPU (skin.comp's dual quaternions) against the CPU's (armature_deform_from_ex), with a scaled
// bone (the pivot) and B-Bones.
static void test_dq_gpu_parity(SkinDevice* d, bool bbones) {
    static Scene s;
    scene_init_empty(&s);
    int mo;
    int arm = rp_small_scene(&s, bbones, 4, &mo);
    s.objects[mo].deform_preserve_volume = true;
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[1].scale = v3(1.3f, 0.8f, 1.1f); // non-uniform: the scale goes through the pivot
    a->bones[2].loc = v3(0.05f, 0.1f, 0.0f);
    scene_evaluate(&s, -1);
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    const Mesh* cpu = object_eval_mesh(&s, &s.objects[mo]);
    const DeformLayout* l = armature_deform_layout(a, m->deform_rel, m);
    SkinTables t = { 0 };
    bool ok = cpu != m && m->deform_dq && l && skin_tables_build(m, l, 0, &t);
    uint32_t slots = l ? 2 * l->mat_count + 2 : 0;
    SkinGpu* g = ok ? skin_gpu_sync(d, NULL, m, &t, slots, NULL, 1) : NULL;
    float(*mats)[12] = slots ? malloc(sizeof *mats * slots) : NULL;
    vec3* pos = malloc(sizeof *pos * m->vert_count);
    vec3* lbs = malloc(sizeof *lbs * m->vert_count);
    if (mats) armature_deform_dq_table(a, m->deform_rel, l, mats);
    skin_gpu_set_dq(g, l ? 2 * l->mat_count : 0);
    ok = g && mats && pos && lbs && skin_gpu_run(d, g, (const float(*)[12])mats, NULL, pos, NULL, NULL);
    CHECK(ok, "Preserve Volume na GPU roda (%s)", bbones ? "B-Bones" : "ossos");
    if (ok) {
        float dp = 0.0f, dl = 0.0f;
        armature_deform_from_ex(a, m->deform_rel, m, m->co, lbs, false);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            dp = fmaxf(dp, v3_len(v3_sub(pos[v], cpu->co[v])));
            dl = fmaxf(dl, v3_len(v3_sub(lbs[v], cpu->co[v])));
        }
        printf("  Preserve Volume GPU × CPU (%s): %.2e m (a mistura linear difere %.3f m)\n", bbones ? "B-Bones" : "ossos", dp, dl);
        CHECK(dp < 2e-5f && dl > 1e-3f, "Preserve Volume GPU × CPU (%s): %.2e m", bbones ? "B-Bones" : "ossos", dp);
    }
    if (g) skin_gpu_free(d, g);
    skin_tables_free(&t);
    free(mats);
    free(pos);
    free(lbs);
    scene_clear(&s);
}

// tlender_tests bench-blend-rig <file.blend> [frames]: the evaluation of an imported rig while its visible bones move
// every frame (as playback or a drag would): the rig graph, then the deformation and modifier stacks, with the
// slowest stacks. gpu: the GPU skinning's path (the scene only marks the meshes; the app's renderer skins them).
static int bench_blend_rig(const char* path, int frames, bool gpu) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    double t0 = tl_time_seconds();
    if (!bi_import(&s, path, false, &imp)) {
        printf("não importou %s\n", path);
        return 1;
    }
    printf("  importado em %.2f s\n", tl_time_seconds() - t0);
    blend_import_free(&imp);
    s.gpu_skinning = gpu;
    scene_evaluate(&s, -1);
    if (getenv("TLENDER_BENCH_STILL")) { // nothing changes: what still runs
        for (int r = 0; r < 2; r++) {
            double a0 = tl_time_seconds();
            scene_evaluate(&s, -1);
            printf("  parado: %.3f ms;", (tl_time_seconds() - a0) * 1e3);
            for (int o = 0; o < s.object_count; o++)
                if (mods_last_ran(&s, o)) printf(" %s(%d)", s.objects[o].name, mods_last_ran(&s, o));
            printf("\n");
        }
    }
    double rig_ms = 0, eval_ms = 0, min_frame = 1e30, ab_ms[2] = { 0, 0 }, ab_min[2] = { 1e30, 1e30 };
    static double obj_ms[4096];
    static uint32_t obj_evals[4096];
    for (int o = 0; o < s.object_count && o < 4096; o++) obj_evals[o] = mods_eval_count(&s, o);
    memset(obj_ms, 0, sizeof obj_ms);
    for (int f = 0; f < frames; f++) {
        for (int i = 0; i < s.armature_cap; i++) {
            Armature* a = &s.armatures[i];
            if (!a->used) continue;
            for (int b = 0; b < a->bone_count; b++) {
                Bone* bn = &a->bones[b];
                if (bn->hide) continue;
                float ang = 0.15f * sinf(0.3f * (float)f + (float)b), q[4];
                quat_from_axis_angle(v3(0.6f, 0.0f, 0.8f), ang, q);
                memcpy(bn->quat, q, sizeof q);
            }
        }
        bool ab = getenv("TLENDER_BENCH_AB") != NULL; // every other frame without the topology templates
        if (ab) mods_set_templates(f % 2 == 0);
        double a0 = tl_time_seconds();
        scene_update_world(&s);
        double a1 = tl_time_seconds();
        scene_evaluate(&s, -1);
        double a2 = tl_time_seconds();
        rig_ms += (a1 - a0) * 1e3;
        eval_ms += (a2 - a1) * 1e3;
        min_frame = fmin(min_frame, (a2 - a0) * 1e3);
        if (ab) ab_ms[f % 2] += (a2 - a1) * 1e3, ab_min[f % 2] = fmin(ab_min[f % 2], (a2 - a1) * 1e3);
        for (int o = 0; o < s.object_count && o < 4096; o++) {
            uint32_t e = mods_eval_count(&s, o);
            if (e != obj_evals[o]) obj_ms[o] += mods_last_ms(&s, o);
            obj_evals[o] = e;
        }
    }
    mods_set_templates(true);
    if (getenv("TLENDER_BENCH_AB"))
        printf("  A/B: com moldes %.3f ms (mín. %.3f), sem %.3f ms (mín. %.3f)\n", ab_ms[0] / ((frames + 1) / 2), ab_min[0],
               ab_ms[1] / (frames / 2 ? frames / 2 : 1), ab_min[1]);
    printf("  %d quadros: rig %.3f ms/quadro, deformação + modificadores %.3f ms/quadro (total %.3f)\n", frames, rig_ms / frames,
           eval_ms / frames, (rig_ms + eval_ms) / frames);
    // the cached stacks (topology templates) against a fresh evaluation of each one
    float worst = 0.0f;
    const char* wname = "";
    for (int o = 0; o < s.object_count; o++) {
        if (s.objects[o].type != OBJ_MESH || s.objects[o].mesh < 0 || !mods_eval_count(&s, o)) continue;
        const Mesh* em = object_eval_mesh(&s, &s.objects[o]);
        Mesh* fresh = mods_eval_export(&s, o, true, false);
        if (!em || !fresh) {
            if (fresh) mods_mesh_delete(fresh);
            continue;
        }
        float d = fresh->vert_count == em->vert_count ? 0.0f : 1e30f;
        for (uint32_t v = 0; d < 1e30f && v < em->vert_count; v++) d = fmaxf(d, v3_len(v3_sub(em->co[v], fresh->co[v])));
        if (d > worst) worst = d, wname = s.objects[o].name;
        mods_mesh_delete(fresh);
    }
    uint32_t sh, sb, sf;
    mods_stencil_stats(&sh, &sb, &sf);
    printf("  pilhas em cache x avaliação nova: pior %.3g m (%s), %u montagens pelo molde, %u Subdivisions por tabela (%u tabelas, "
           "%u recusadas)\n", worst, wname, mb_template_hits(), sh, sb, sf);
    for (int k = 0; k < 6; k++) {
        int best = -1;
        for (int o = 0; o < s.object_count && o < 4096; o++)
            if (obj_ms[o] > 0 && (best < 0 || obj_ms[o] > obj_ms[best])) best = o;
        if (best < 0) break;
        printf("    pilha de %s: %.3f ms/quadro\n", s.objects[best].name, obj_ms[best] / frames);
        obj_ms[best] = 0;
        // each stage on its own, on the result of the ones before
        const Mesh* cur = &s.meshes[s.objects[best].mesh];
        Mesh* own = NULL;
        for (int i = 0; i < s.mods.count; i++) {
            const Modifier* md = &s.mods.items[i];
            if (md->object != best || !(md->flags & MODF_VIEWPORT)) continue;
            Mesh* next = calloc(1, sizeof *next);
            bool changed = false;
            double ms = 1e30;
            for (int rep = 0; rep < 5; rep++) { // the fastest of 5 (the machine may be busy)
                if (rep) mods_mesh_delete(next), next = calloc(1, sizeof *next);
                double m0 = tl_time_seconds();
                changed = mod_eval_single(&s, best, md, cur, next, false);
                ms = fmin(ms, (tl_time_seconds() - m0) * 1e3);
            }
            printf("      %s: %.3f ms (%u -> %u vértices)\n", md->name, ms, cur->vert_count, changed ? next->vert_count : cur->vert_count);
            if (changed) {
                if (own) mods_mesh_delete(own);
                own = next;
                cur = next;
            } else {
                mods_mesh_delete(next);
            }
        }
        if (own) mods_mesh_delete(own);
    }
    scene_clear(&s);
    return 0;
}

// Everything that needs no user file (also in the whole suite: the GPU device is reused when one is open)
static void test_blend_rigs_all(void) {
    test_bone_inherit();
    {
        printf("Rigs sintéticos contra o Blender 5.3 (tests/data/rigs/cases: tools/rig_cases_ref.py)\n");
        char blend[1024], txt[1024];
        rig_cases_path(blend, sizeof blend, "cases.blend");
        rig_cases_path(txt, sizeof txt, "cases.txt");
        brc_compare(blend, txt, 2e-5f);
    }
    test_rig_cases_tlend();
    test_rig_cases_blend_export();
    test_bone_selectable();
    test_rig_cases_stencil();
    {
        char err[256] = "";
        bool own = !g_gpu_ok;
        if (own) g_gpu_ok = test_gpu_device(err, sizeof err);
        SkinDevice d;
        if (g_gpu_ok && skin_device_init(&d, g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family)) {
            printf("Preserve Volume: GPU × CPU\n");
            test_dq_gpu_parity(&d, false);
            test_dq_gpu_parity(&d, true);
            vkDeviceWaitIdle(g_gpu.device);
            skin_device_destroy(&d);
        } else {
            printf("sem GPU: %s\n", err);
        }
        if (own && g_gpu_ok) gpu_device_destroy(&g_gpu), g_gpu_ok = false;
    }
}

// The material of "material_slots[k].material..." of an object and the path after the slot (NULL: not a material path)
static const char* brl_slot_material(const Scene* s, int o, const char* prop, int* mat) {
    *mat = -1;
    if (o < 0 || strncmp(prop, "material_slots[", 15) != 0) return NULL;
    int k = atoi(prop + 15);
    const char* tail = strchr(prop, ']');
    if (!tail || k < 0 || k >= s->objects[o].slot_count) return NULL;
    *mat = s->objects[o].mat_slots[k];
    return tail + 1;
}

// tlender_tests blend-rig-limits <file.blend> <file.txt> (tools/driver_limits_ref.py): the "switch" bones of a rig at
// their limits; every driver's property against Blender's, by the importer's name of the driven channel (object, bone,
// Blender path). Lists the drivers that differ in each case; TLENDER_RIG_VERBOSE=1 also the ones with no match.
static void brl_compare(const char* path, const char* txt) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    FILE* f = fopen(txt, "rb");
    CHECK(f != NULL, "referência %s", txt);
    if (!f || !bi_import(&s, path, false, &imp)) {
        if (f) fclose(f);
        CHECK(false, "importa %s", path);
        return;
    }
    blend_import_free(&imp);
    for (int i = 0; i < s.armature_cap; i++) s.armatures[i].rest_position = false;
    bool verbose = getenv("TLENDER_RIG_VERBOSE") != NULL;
    static char line[4096], what[1024];
    Armature* a = NULL;
    int kase = -1, values = 0, diffs = 0, unmatched = 0, case_diffs = 0, bad_cases = 0;
    bool evaluated = false;
    for (;;) {
        bool eof = !fgets(line, sizeof line, f);
        char cmd[16] = "", raw[512] = "", raw2[512] = "", raw3[1024] = "", name[512] = "", bone[512] = "", prop[1024] = "";
        if (!eof) sscanf(line, "%15s %511s %511s %1023s", cmd, raw, raw2, raw3);
        if ((eof || strcmp(cmd, "case") == 0 || strcmp(cmd, "end") == 0) && kase >= 0 && case_diffs) bad_cases++;
        if (eof || strcmp(cmd, "end") == 0) break;
        if (strcmp(cmd, "case") == 0) {
            kase = atoi(raw);
            snprintf(what, sizeof what, "%s", raw2);
            evaluated = false;
            case_diffs = 0;
        } else if (strcmp(cmd, "arm") == 0) {
            ikc_name(raw, name, sizeof name);
            int o = bi_find_object(&s, name);
            a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        } else if (strcmp(cmd, "set") == 0 && a) {
            ikc_name(raw, name, sizeof name);
            int b = armature_find_bone(a, name);
            float v[13];
            if (b < 0 || brc_floats(line + 4 + strlen(raw), v, 13) != 13) continue;
            Bone* bb = &a->bones[b];
            bb->loc = v3(v[0], v[1], v[2]);
            memcpy(bb->quat, v + 3, sizeof(float) * 4);
            bb->scale = v3(v[7], v[8], v[9]);
            if (bb->rot_order > 0)
                for (int k = 0; k < 3; k++) bone_euler_set(bb, k, v[10 + k]);
        } else if (strcmp(cmd, "dv") == 0) {
            if (!evaluated) {
                rig_touch(&s);
                scene_update_world(&s);
                scene_evaluate(&s, -1);
                evaluated = true;
            }
            ikc_name(raw, name, sizeof name);
            ikc_name(raw2, bone, sizeof bone);
            ikc_name(raw3, prop, sizeof prop);
            if (strcmp(bone, "-") == 0) bone[0] = 0;
            float want = (float)atof(line + 3 + strlen(raw) + 1 + strlen(raw2) + 1 + strlen(raw3) + 1);
            int o = bi_find_object(&s, name);
            // a hair particle system's switch (modifiers["P"].show_viewport) is the hair object's (blend_import_anim.c)
            const char* hq = strncmp(prop, "modifiers[\"", 11) == 0 ? strstr(prop, "\"].show_") : NULL;
            // a material's driver lives in the material: Tlender keeps it on one of the objects that use it
            int want_mat;
            const char* mtail = brl_slot_material(&s, o, prop, &want_mat);
            // the input of a group node the importer expanded: the drivers of the inputs that took its value (BlendFan), on
            // the same material with the same expression (the 5th field)
            char rawx[1024] = "", expr[1024] = "", rawb[512] = "", src_bone[512] = "";
            sscanf(line, "%*s %*s %*s %*s %*s %1023s %511s", rawx, rawb);
            ikc_name(rawx, expr, sizeof expr);
            ikc_name(rawb, src_bone, sizeof src_bone);
            bool group_in = mtail && want_mat >= 0 && expr[0] && strcmp(expr, "-") != 0 && src_bone[0] && strcmp(src_bone, "-") != 0 &&
                            strstr(mtail, "\"].inputs[");
            bool found = false;
            for (int pass = 0; pass < (group_in ? 2 : 1) && !found; pass++)
            for (int d = 0; d < s.rig.driver_count && o >= 0; d++) {
                const Driver* dv = &s.rig.drivers[d];
                bool hair = hq && !bone[0] && dv->object >= 0 && s.objects[dv->object].type == OBJ_HAIR && s.objects[dv->object].hair >= 0 &&
                            strcmp(s.hairs[s.objects[dv->object].hair].surface, name) == 0 && strcmp(dv->prop, hq + 3) == 0;
                int dm;
                const char* dt = mtail && want_mat >= 0 && !dv->bone[0] ? brl_slot_material(&s, dv->object, dv->prop, &dm) : NULL;
                bool shared = dt && dm == want_mat &&
                              (pass == 0 ? strcmp(dt, mtail) == 0
                                         : strcmp(dv->expr, expr) == 0 && dv->var_count > 0 && strcmp(dv->vars[0].t[0].bone, src_bone) == 0);
                if (pass == 1 && !shared) continue;
                if (!hair && !shared && (dv->object != o || strcmp(dv->bone, bone) != 0 || strcmp(dv->prop, prop) != 0)) continue;
                float got;
                if (!rig_driver_out(&s, d, &got)) continue;
                found = true;
                values++;
                if (fabsf(got - want) > 1e-3f * (1.0f + fabsf(want))) {
                    diffs++;
                    if (case_diffs++ < 12 || verbose)
                        printf("  caso %d %s: %s%s%s %s = %.4g, o Blender %.4g (driver %.9g, depois da curva %.9g)\n", kase, what, name,
                               bone[0] ? "/" : "", bone, prop, got, want, rig_driver_last_value(&s, d),
                               driver_curve_value(dv, rig_driver_last_value(&s, d)));
                    if (verbose && case_diffs == 1)
                        for (int k = 0; dv->use_curve && k < dv->curve.count; k++) {
                            const BezKey* bk = &dv->curve.keys[k];
                            printf("    key %d: (%g, %g) alças (%g, %g) (%g, %g) interp %d\n", k, bk->frame, bk->value, bk->lx, bk->ly, bk->rx,
                                   bk->ry, bk->interp);
                        }
                }
                if (pass == 0) break; // the inputs of an expanded group: every one
            }
            if (found && kase == 0 && verbose && mtail && want_mat >= 0) // a driven node that does not reach the material's output
                for (int d = 0; d < s.rig.driver_count; d++) {
                    int dm;
                    const char* dt = brl_slot_material(&s, s.rig.drivers[d].object, s.rig.drivers[d].prop, &dm);
                    const char* nq = dt ? strstr(dt, "nodes[\"") : NULL;
                    if (!nq || dm != want_mat || !s.materials[dm].tree) continue;
                    const NodeTree* nt = s.materials[dm].tree;
                    char nn[96], tn[96];
                    size_t k = 0;
                    for (const char* q = nq + 7; *q && *q != '"' && k + 1 < sizeof nn; q++) nn[k++] = *q;
                    nn[k] = 0;
                    int start = -1;
                    for (int n = 0; n < nt->node_count && start < 0; n++) {
                        nodetree_node_name(nt, n, tn, sizeof tn);
                        if (strcmp(tn, nn) == 0) start = n;
                    }
                    bool reach[NT_MAX_NODES] = { 0 }, out = false;
                    if (start >= 0) reach[start] = true;
                    for (bool grew = start >= 0; grew && !out;) { // downstream along the links
                        grew = false;
                        for (int l = 0; l < nt->link_count; l++)
                            if (reach[nt->links[l].from] && !reach[nt->links[l].to]) reach[nt->links[l].to] = grew = true;
                        for (int n = 0; n < nt->node_count; n++) out |= reach[n] && nt->nodes[n].type == NODE_OUTPUT_MATERIAL;
                    }
                    printf("  node dirigido %s do material %s: %s\n", nn, s.materials[dm].name,
                           start < 0 ? "não existe" : out ? "chega à saída" : "NÃO chega à saída");
                }
            if (!found && kase == 0) {
                unmatched++;
                if (verbose) printf("  sem par no Tlender: %s/%s %s\n", name, bone, prop);
            }
        }
    }
    fclose(f);
    scene_clear(&s);
    printf("  %d casos, %d valores, %d diferentes em %d casos, %d drivers sem par\n", kase + 1, values, diffs, bad_cases, unmatched);
    CHECK(diffs == 0, "%d valores dirigidos diferentes do Blender", diffs);
}

static int test_blend_rigs_main(int argc, char** argv) {
    if (argc > 3 && strcmp(argv[1], "blend-rig-limits") == 0) {
        brl_compare(argv[2], argv[3]);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 2 && strcmp(argv[1], "bench-blend-rig") == 0)
        return bench_blend_rig(argv[2], argc > 3 ? atoi(argv[3]) : 60, argc > 4 && strcmp(argv[4], "gpu") == 0);
    if (argc > 3 && strcmp(argv[1], "blend-rig-compare") == 0)
        return test_blend_rig_compare(argv[2], argv[3], argc > 4 ? (float)atof(argv[4]) : 1e-3f);
    test_blend_rigs_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
