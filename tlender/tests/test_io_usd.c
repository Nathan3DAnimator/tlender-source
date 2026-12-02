// USD import/export tests (tlender_tests usd...; included by test_core.c after test_blend_import.c, whose JSON reader
// it uses). test_io_usd_all runs in the whole suite; test_io_usd_main gets every mode starting with "usd".
//
// tests/data/usd/vNNN/scene.{usda,usdc,usdz} were written by the USD exporter of each Blender (tools/usd_ref.py gen),
// with what pxr sees (<file>.pxr.json: every prim, attribute value and time sample) and what Blender's importer made
// of them (<file>.blender.json). tests/data/usd/comp/ holds hand-written files (composition, xformOps, primvars,
// shaders, lights...) with the same dumps (usd_ref.py comp). The stage read here is compared value by value with pxr,
// and the imported scene with Blender's. Exports are read back (usda/usdc/usdz) and round-tripped through the scenes of
// test_blend_export.c; `usd-export <folder>` writes them with what to expect for tools/usd_ref.py verify.
#include "io_usd.h"
#include "io_usd_internal.h"

static bool g_usd_verbose;

static const char* usd_data_dir(void) {
    static char dir[512];
    if (!dir[0]) {
        const char* cands[] = { "../../tests/data/usd", "../tests/data/usd", "tests/data/usd", "../../../tests/data/usd" };
        for (size_t i = 0; i < sizeof cands / sizeof cands[0]; i++) {
            char p[600];
            snprintf(p, sizeof p, "%s/checker.png", cands[i]);
            FILE* f = tl_fopen(p, "rb");
            if (f) {
                fclose(f);
                snprintf(dir, sizeof dir, "%s", cands[i]);
                break;
            }
        }
    }
    return dir;
}

// --- Stage against pxr ---------------------------------------------------------------------------------------------

// The JSON value flattened: numbers into nums, strings into strs (first only).
static void jflat(const JV* v, double* nums, int* nn, int cap, const char** str) {
    if (!v) return;
    if (v->type == JNUM || v->type == JBOOL) {
        if (*nn < cap) nums[*nn] = v->num;
        (*nn)++;
    } else if (v->type == JSTR) {
        if (!*str) *str = v->str;
    } else if (v->type == JARR) {
        for (int i = 0; i < v->count; i++) jflat(v->items[i], nums, nn, cap, str);
    } else if (v->type == JOBJ) {
        const JV* a = jget(v, "asset");
        if (a) *str = jstr(a);
    }
}

static bool usd_value_matches(const UsdValue* mine, const JV* ref, char* why, size_t cap) {
    if (!ref || ref->type == JNULL) return !mine || !mine->type || mine->type == UT_VALUE_BLOCK;
    if (!mine || !mine->type) {
        snprintf(why, cap, "no value");
        return false;
    }
    static double nums[1 << 16];
    int nn = 0;
    const char* str = NULL;
    jflat(ref, nums, &nn, 1 << 16, &str);
    if (usd_type_is_string(mine->type)) {
        // arrays of strings: compare each
        if (ref->type == JARR) {
            if ((int)mine->n != ref->count) {
                snprintf(why, cap, "%u strings, pxr %d", mine->n, ref->count);
                return false;
            }
            for (int i = 0; i < ref->count; i++) {
                const char* a = usd_value_str(mine, i);
                const char* b = jstr(ref->items[i]);
                if (ref->items[i]->type == JOBJ) b = jstr(jget(ref->items[i], "asset"));
                if (!a || strcmp(a, b) != 0) {
                    snprintf(why, cap, "string %d '%s' != '%s'", i, a ? a : "(null)", b);
                    return false;
                }
            }
            return true;
        }
        const char* a = usd_value_str(mine, 0);
        if (!a || !str || strcmp(a, str) != 0) {
            snprintf(why, cap, "'%s' != '%s'", a ? a : "(null)", str ? str : "(null)");
            return false;
        }
        return true;
    }
    int total = (int)mine->n * usd_type_comps(mine->type);
    if (total != nn) {
        snprintf(why, cap, "%d numbers, pxr %d", total, nn);
        return false;
    }
    double* v = malloc(sizeof(double) * (size_t)(total ? total : 1));
    usd_value_doubles(mine, v, total);
    bool ok = true;
    bool half = mine->type == UT_HALF || mine->type == UT_VEC2H || mine->type == UT_VEC3H || mine->type == UT_VEC4H ||
                mine->type == UT_QUATH;
    for (int i = 0; i < total && ok; i++) {
        double tol = (half ? 2e-3 : 2e-6) * (1.0 + fabs(nums[i]));
        if (fabs(v[i] - nums[i]) > tol) {
            snprintf(why, cap, "[%d] %.9g != %.9g", i, v[i], nums[i]);
            ok = false;
        }
    }
    free(v);
    return ok;
}

// Every prim, attribute and relationship pxr reports, in the stage read here. Returns the mismatches.
static int usd_compare_pxr(const char* path, const char* json_path, int* checked) {
    JV* j = j_load(json_path);
    if (!j) return -1;
    UsdStage st;
    usd_stage_init(&st);
    int bad = 0;
    *checked = 0;
    if (!usd_open_stage(&st, path)) {
        if (g_usd_verbose) printf("    open: %s\n", st.err);
        j_free(j);
        usd_stage_free(&st);
        return 1;
    }
    usd_assign_paths(&st);
    const JV* meta = jget(j, "stage");
    const UsdLayer* L = st.root_layer;
    double mpu = L->has_mpu ? L->mpu : 0.01;
    if (fabs(mpu - jf(meta, "metersPerUnit", 0)) > 1e-6) bad++;
    const char* up = L->up_axis ? L->up_axis : "Y";
    if (strcmp(up, jstr(jget(meta, "upAxis"))) != 0) bad++;
    const JV* prims = jget(j, "prims");
    for (int i = 0; i < jlen(prims); i++) {
        const JV* pe = jat(prims, i);
        const char* ppath = jstr(jget(pe, "path"));
        UsdPrim* p = usd_find_prim(&st, st.root, ppath);
        (*checked)++;
        if (!p) {
            if (g_usd_verbose && bad < 40) printf("    missing prim %s\n", ppath);
            bad++;
            continue;
        }
        if (strcmp(p->type_name, jstr(jget(pe, "type"))) != 0) {
            if (g_usd_verbose && bad < 40) printf("    %s type %s != %s\n", ppath, p->type_name, jstr(jget(pe, "type")));
            bad++;
        }
        const JV* api = jget(pe, "apiSchemas"); // pxr also lists the schemas built into the prim's type
        for (int k = 0; k < p->napi; k++) {
            bool found = false;
            for (int q = 0; q < jlen(api) && !found; q++) found = strcmp(p->api[k], jstr(jat(api, q))) == 0;
            if (!found) {
                if (g_usd_verbose && bad < 40) printf("    %s: api %s not in pxr\n", ppath, p->api[k]);
                bad++;
            }
        }
        const JV* world = jget(pe, "world"); // the transforms as USD composes them (row-major = Tlender's array)
        for (int k = 0; k < jlen(world); k++) {
            double m[16];
            usd_prim_world(p, atof(world->keys[k]), m);
            float d = 0;
            for (int q = 0; q < 16; q++) d = fmaxf(d, (float)fabs(m[q] - jnum(jat(world->items[k], q), 0)));
            (*checked)++;
            if (d > 1e-4f) {
                if (g_usd_verbose && bad < 40) printf("    %s: mundo em %s difere %.3g\n", ppath, world->keys[k], d);
                bad++;
            }
        }
        const JV* attrs = jget(pe, "attrs");
        for (int k = 0; k < jlen(attrs); k++) {
            const char* name = attrs->keys[k];
            const JV* ae = attrs->items[k];
            const UsdProp* pr = usd_prop(p, name);
            (*checked)++;
            if (!pr) {
                if (g_usd_verbose && bad < 40) printf("    %s.%s missing\n", ppath, name);
                bad++;
                continue;
            }
            char why[160] = "";
            bool ok = true;
            const char* tn = jstr(jget(ae, "type"));
            if (!pr->type_name || strcmp(pr->type_name, tn) != 0) {
                snprintf(why, sizeof why, "type %s != %s", pr->type_name ? pr->type_name : "(null)", tn);
                ok = false;
            }
            const JV* conn = jget(ae, "connect");
            if (ok && conn) {
                ok = pr->ntargets == jlen(conn);
                for (int c = 0; ok && c < jlen(conn); c++) ok = strcmp(pr->targets[c], jstr(jat(conn, c))) == 0;
                if (!ok) snprintf(why, sizeof why, "connections");
            }
            const JV* interp = jget(ae, "interpolation");
            if (ok && interp && (!pr->interpolation || strcmp(pr->interpolation, jstr(interp)) != 0)) {
                ok = false;
                snprintf(why, sizeof why, "interpolation");
            }
            const JV* es = jget(ae, "elementSize");
            if (ok && es && pr->element_size != (int)jnum(es, 0)) {
                ok = false;
                snprintf(why, sizeof why, "elementSize %d", pr->element_size);
            }
            const JV* samples = jget(ae, "samples");
            if (ok && samples) {
                if (pr->nsamples != jlen(samples)) {
                    ok = false;
                    snprintf(why, sizeof why, "%d samples, pxr %d", pr->nsamples, jlen(samples));
                }
                for (int s = 0; ok && s < jlen(samples); s++) {
                    double t = atof(samples->keys[s]);
                    if (fabs(pr->times[s] - t) > 1e-9) {
                        ok = false;
                        snprintf(why, sizeof why, "sample time %g != %g", pr->times[s], t);
                        break;
                    }
                    ok = usd_value_matches(&pr->samples[s], samples->items[s], why, sizeof why);
                }
            } else if (ok && jget(ae, "value") && !conn) {
                ok = usd_value_matches(&pr->def, jget(ae, "value"), why, sizeof why);
            }
            if (!ok) {
                if (g_usd_verbose && bad < 40) printf("    %s.%s: %s\n", ppath, name, why);
                bad++;
            }
        }
        const JV* rels = jget(pe, "rels");
        for (int k = 0; k < jlen(rels); k++) {
            const UsdProp* pr = usd_prop(p, rels->keys[k]);
            const JV* t = rels->items[k];
            (*checked)++;
            bool ok = pr && pr->rel && pr->ntargets == jlen(t);
            for (int c = 0; ok && c < jlen(t); c++) ok = strcmp(pr->targets[c], jstr(jat(t, c))) == 0;
            if (!ok) {
                if (g_usd_verbose && bad < 40) printf("    %s.%s targets differ\n", ppath, rels->keys[k]);
                bad++;
            }
        }
    }
    j_free(j);
    usd_stage_free(&st);
    return bad;
}

// --- Import against Blender ----------------------------------------------------------------------------------------

static float usd_mat_diff_rows(mat4 m, const JV* rows) {
    // JSON: 16 numbers row-major (Blender's matrix_world rows); m is column-major
    float d = 0;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) d = fmaxf(d, fabsf(m.m[c * 4 + r] - (float)jnum(jat(rows, r * 4 + c), 0)));
    return d;
}

static const char* usd_bl_type(int t) {
    switch (t) {
    case OBJ_MESH: return "MESH";
    case OBJ_CAMERA: return "CAMERA";
    case OBJ_LIGHT: return "LIGHT";
    case OBJ_ARMATURE: return "ARMATURE";
    default: return "EMPTY";
    }
}

typedef struct UsdCmp {
    int objects, missing, types, meshes, mats, cams, lights, bones, frames_bad, deform_bad, weights_bad;
    float worst_world, worst_bone, worst_deform;
    char worst[160];
} UsdCmp;

// 2^exposure of the light prim named `name` in the pxr dump (1 when it has none).
static float usd_exposure_of(const JV* pxr, const char* name) {
    const JV* prims = jget(pxr, "prims");
    size_t n = strlen(name);
    for (int i = 0; i < jlen(prims); i++) {
        const char* path = jstr(jget(jat(prims, i), "path"));
        size_t pn = strlen(path);
        if (pn < n + 1 || strcmp(path + pn - n, name) != 0 || path[pn - n - 1] != '/') continue;
        if (!strstr(jstr(jget(jat(prims, i), "type")), "Light")) continue;
        const JV* ex = jget(jget(jget(jat(prims, i), "attrs"), "inputs:exposure"), "value");
        return ex ? powf(2.0f, (float)jnum(ex, 0)) : 1.0f;
    }
    return 1.0f;
}

static void usd_compare_blender(Scene* s, const JV* j, const JV* pxr, bool sun_x4, bool do_frames, UsdCmp* c) {
    memset(c, 0, sizeof *c);
    const JV* objs = jget(j, "objects");
    for (int i = 0; i < jlen(objs); i++) {
        const JV* oe = jat(objs, i);
        const char* name = jstr(jget(oe, "name"));
        const char* type = jstr(jget(oe, "type"));
        c->objects++;
        int oi = bi_find_object(s, name);
        if (oi < 0) {
            if (g_usd_verbose) printf("    falta o objeto %s\n", name);
            c->missing++;
            continue;
        }
        const Object* o = &s->objects[oi];
        if (strcmp(usd_bl_type(o->type), type) != 0) {
            if (g_usd_verbose) printf("    %s: tipo %s, Blender %s\n", name, usd_bl_type(o->type), type);
            c->types++;
        }
        const JV* me = jget(oe, "mesh");
        if (me && o->type == OBJ_MESH && o->mesh >= 0 && strncmp(name, "Shape", 5) == 0) {
            // UsdGeom shapes: Blender's tessellation is its own; the bounds must match
            const Mesh* m = &s->meshes[o->mesh];
            const JV* co = jget(me, "co");
            float bl[6] = { 1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f }, tl[6] = { 1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f };
            for (int v = 0; v + 2 < jlen(co); v += 3)
                for (int q = 0; q < 3; q++) {
                    float x = (float)jnum(jat(co, v + q), 0);
                    bl[q] = fminf(bl[q], x), bl[q + 3] = fmaxf(bl[q + 3], x);
                }
            for (uint32_t v = 0; v < m->vert_count; v++)
                for (int q = 0; q < 3; q++) {
                    float x = v3_get(m->co[v], q);
                    tl[q] = fminf(tl[q], x), tl[q + 3] = fmaxf(tl[q + 3], x);
                }
            float d = 0, size = fmaxf(bl[3] - bl[0], fmaxf(bl[4] - bl[1], bl[5] - bl[2]));
            for (int q = 0; q < 6; q++) d = fmaxf(d, fabsf(bl[q] - tl[q]));
            if (d > 0.05f * size) {
                if (g_usd_verbose) printf("    %s: caixa da forma difere %.3g\n", name, d);
                c->meshes++;
            }
        } else if (me && o->type == OBJ_MESH && o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            const JV* co = jget(me, "co");
            const JV* fs = jget(me, "face_sizes");
            const JV* lp = jget(me, "loops");
            bool ok = (int)m->vert_count * 3 == jlen(co) && (int)m->face_count == jlen(fs) && (int)m->loop_count == jlen(lp);
            for (uint32_t v = 0; ok && v < m->vert_count; v++)
                ok = fabsf(m->co[v].x - (float)jnum(jat(co, (int)v * 3), 0)) < 1e-5f &&
                     fabsf(m->co[v].y - (float)jnum(jat(co, (int)v * 3 + 1), 0)) < 1e-5f &&
                     fabsf(m->co[v].z - (float)jnum(jat(co, (int)v * 3 + 2), 0)) < 1e-5f;
            for (uint32_t f = 0; ok && f < m->face_count; f++) ok = (int)m->face_size[f] == (int)jnum(jat(fs, (int)f), 0);
            for (uint32_t l = 0; ok && l < m->loop_count; l++) ok = (int)m->loops[l] == (int)jnum(jat(lp, (int)l), 0);
            const JV* uv = jget(me, "uv");
            if (ok && jlen(uv) == (int)m->loop_count * 2)
                for (uint32_t l = 0; ok && l < m->loop_count; l++)
                    ok = fabsf(m->uv[l][0] - (float)jnum(jat(uv, (int)l * 2), 0)) < 1e-5f &&
                         fabsf(m->uv[l][1] - (float)jnum(jat(uv, (int)l * 2 + 1), 0)) < 1e-5f;
            else if (ok && jlen(uv)) ok = false;
            // Slots: the materials by name, then each face's
            const JV* slots = jget(me, "slots");
            if (ok) ok = o->slot_count == jlen(slots);
            for (int k = 0; ok && k < jlen(slots); k++) {
                int mi = object_material(o, k);
                ok = mi >= 0 && strcmp(s->materials[mi].name, jstr(jat(slots, k))) == 0;
            }
            const JV* fm = jget(me, "face_mat");
            for (uint32_t f = 0; ok && f < m->face_count && jlen(slots) > 1; f++)
                ok = m->face_mat[f] == (int)jnum(jat(fm, (int)f), 0);
            if (!ok) {
                if (g_usd_verbose) printf("    %s: malha diferente (%u vértices, %u faces)\n", name, m->vert_count, m->face_count);
                c->meshes++;
            }
            // Weights: the groups by name
            const JV* vg = jget(me, "vgroups");
            const JV* w = jget(me, "weights");
            bool wok = jlen(vg) == m->vgroup_count;
            for (uint32_t v = 0; wok && v < m->vert_count && jlen(w) == (int)m->vert_count; v++) {
                const JV* vw = jat(w, (int)v);
                for (int k = 0; wok && k < jlen(vw); k++) {
                    const char* gname = jstr(jat(vg, (int)jnum(jat(jat(vw, k), 0), 0)));
                    int g = mesh_vgroup_find(m, gname);
                    wok = g >= 0 && fabsf(mesh_weight(m, g, v) - (float)jnum(jat(jat(vw, k), 1), 0)) < 1e-4f;
                }
            }
            if (!wok) {
                if (g_usd_verbose) printf("    %s: pesos diferentes (%d grupos)\n", name, m->vgroup_count);
                c->weights_bad++;
            }
            const JV* mods = jget(me, "modifiers");
            bool arm_mod = jlen(mods) && strcmp(jstr(jat(jat(mods, 0), 0)), "ARMATURE") == 0;
            if (arm_mod != o->deform_modifier) c->weights_bad++;
            if (arm_mod && o->deform_armature >= 0 &&
                strcmp(s->objects[o->deform_armature].name, jstr(jat(jat(mods, 0), 1))) != 0)
                c->weights_bad++;
        }
        const JV* cam = jget(oe, "camera");
        if (cam && o->type == OBJ_CAMERA) {
            bool vert = strcmp(jstr(jget(cam, "sensor_fit")), "VERTICAL") == 0; // the 36 mm on the fitted side
            float lens = jf(cam, "lens", 50) * 36.0f / jf(cam, vert ? "sensor_height" : "sensor_width", 36);
            if (fabsf(o->cam_lens_mm - lens) > 1e-3f) {
                if (g_usd_verbose) printf("    %s: lente %g, Blender %g\n", name, o->cam_lens_mm, lens);
                c->cams++;
            }
        }
        const JV* li = jget(oe, "light");
        if (li && o->type == OBJ_LIGHT) {
            const char* lt = jstr(jget(li, "type"));
            int want = strcmp(lt, "SUN") == 0 ? LIGHT_SUN : strcmp(lt, "SPOT") == 0 ? LIGHT_SPOT : strcmp(lt, "AREA") == 0 ? LIGHT_AREA : LIGHT_POINT;
            float e = jf(li, "energy", 0) * usd_exposure_of(pxr, name); // Blender ignores the exposure
            if (!sun_x4 && o->light_type == LIGHT_SUN) continue; // Blender 4.0 read suns as point lights
            bool ok = o->light_type == want;
            if (ok && (want != LIGHT_SUN || sun_x4)) ok = fabsf(o->light_power_w - e) <= 1e-4f * fmaxf(1.0f, e);
            for (int k = 0; ok && k < 3; k++) ok = fabsf(o->light_color[k] - jfi(li, "color", k)) < 1e-5f;
            if (ok && want == LIGHT_SPOT)
                ok = fabsf(o->light_spot_size - jf(li, "spot_size", 0)) < 1e-4f && fabsf(o->light_spot_blend - jf(li, "spot_blend", 0)) < 1e-4f;
            if (ok && (want == LIGHT_POINT || want == LIGHT_SPOT)) ok = fabsf(o->light_radius - jf(li, "shadow_soft_size", 0)) < 1e-5f;
            if (ok && want == LIGHT_SUN) ok = fabsf(o->light_angle - jf(li, "angle", 0)) < 1e-4f;
            if (ok && want == LIGHT_AREA) {
                const char* sh = jstr(jget(li, "shape"));
                int shape = strcmp(sh, "DISK") == 0 ? AREA_DISK : strcmp(sh, "ELLIPSE") == 0 ? AREA_ELLIPSE : strcmp(sh, "SQUARE") == 0 ? AREA_SQUARE : AREA_RECTANGLE;
                ok = o->light_shape == shape && fabsf(o->light_size - jf(li, "size", 0)) < 1e-4f;
                if (ok && shape == AREA_RECTANGLE) ok = fabsf(o->light_size_y - jf(li, "size_y", 0)) < 1e-4f;
            }
            if (!ok) {
                if (g_usd_verbose)
                    printf("    %s: luz tipo %d %.4g W, Blender %s %.4g\n", name, o->light_type, o->light_power_w, lt, e);
                c->lights++;
            }
        }
        const JV* bones = jget(oe, "bones");
        if (bones && o->type == OBJ_ARMATURE) {
            const Armature* a = &s->armatures[o->armature];
            bool ok = a->bone_count == jlen(bones);
            for (int k = 0; ok && k < jlen(bones); k++) {
                const JV* be = jat(bones, k);
                int b = armature_find_bone(a, jstr(jget(be, "name")));
                ok = b >= 0;
                if (!ok) break;
                const Bone* bn = &a->bones[b];
                const char* pn = jstr(jget(be, "parent"));
                ok = (bn->parent < 0 && !pn[0]) || (bn->parent >= 0 && strcmp(a->bones[bn->parent].name, pn) == 0);
                for (int q = 0; ok && q < 3; q++)
                    ok = fabsf(v3_get(bn->head, q) - jfi(be, "head", q)) < 1e-4f && fabsf(v3_get(bn->tail, q) - jfi(be, "tail", q)) < 1e-4f;
                if (ok) ok = usd_mat_diff_rows(bn->rest, jget(be, "matrix")) < 1e-4f;
            }
            if (!ok) {
                if (g_usd_verbose) printf("    %s: ossos diferentes\n", name);
                c->bones++;
            }
        }
    }
    // Materials by name
    const JV* mats = jget(j, "materials");
    for (int i = 0; i < jlen(mats); i++) {
        const JV* me = jat(mats, i);
        int mi = bi_find_material(s, jstr(jget(me, "name")));
        if (mi < 0) continue; // Blender keeps unused ones too
        IoPbr p;
        io_pbr_from_material(&s->materials[mi], &p);
        const JV* in = jget(me, "inputs");
        bool ok = true;
        for (int k = 0; ok && k < 3; k++) ok = p.base_color_tex.path[0] || fabsf(p.base_color[k] - jfi(in, "Base Color", k)) < 1e-4f;
        ok = ok && fabsf(p.metallic - jf(in, "Metallic", 0)) < 1e-4f && fabsf(p.roughness - jf(in, "Roughness", 0)) < 1e-4f &&
             fabsf(p.ior - jf(in, "IOR", 0)) < 1e-4f && fabsf(p.alpha - jf(in, "Alpha", 1)) < 1e-4f &&
             fabsf(p.emission_strength - jf(in, "Emission Strength", 0)) < 1e-4f;
        for (int k = 0; ok && k < 3 && p.emission_strength > 0; k++)
            ok = fabsf(p.emission_color[k] - jfi(in, "Emission Color", k)) < 1e-4f;
        const JV* texs = jget(me, "textures");
        const JV* bc = jget(texs, "Base Color");
        int ntex_files = 0; // Blender shares one image (and its color space) between the nodes of a file
        for (int k = 0; k < jlen(texs); k++) ntex_files += jget(texs->items[k], "file") != NULL;
        bool single_tex = ntex_files == 1;
        if (ok && bc) {
            const char* file = jstr(jget(bc, "file"));
            size_t n = strlen(p.base_color_tex.path), fn = strlen(file);
            ok = n >= fn && strcmp(p.base_color_tex.path + n - fn, file) == 0 &&
                 (single_tex ? p.base_color_tex.non_color == (strcmp(jstr(jget(bc, "colorspace")), "Non-Color") == 0) : true);
        } else if (ok) ok = !p.base_color_tex.path[0];
        if (!ok) {
            if (g_usd_verbose)
                printf("    material %s diferente: cor %.3g %.3g %.3g met %.3g rug %.3g ior %.3g alfa %.3g emis %.3g (%s) "
                       "tex %s; Blender met %.3g rug %.3g ior %.3g alfa %.3g emis %.3g\n",
                       s->materials[mi].name, p.base_color[0], p.base_color[1], p.base_color[2], p.metallic, p.roughness,
                       p.ior, p.alpha, p.emission_strength, p.emission_tex.path, p.base_color_tex.path, jf(in, "Metallic", 0),
                       jf(in, "Roughness", 0), jf(in, "IOR", 0), jf(in, "Alpha", 1), jf(in, "Emission Strength", 0));
            c->mats++;
        }
    }
    // Evaluated frames: world matrices, bone poses, skinned vertices
    const JV* frames = do_frames ? jget(j, "frames") : NULL;
    for (int fi = 0; fi < jlen(frames); fi++) {
        float frame = (float)atof(frames->keys[fi]);
        const JV* fe = frames->items[fi];
        anim_evaluate_scene(s, frame);
        scene_evaluate(s, -1);
        const JV* world = jget(fe, "world");
        for (int k = 0; k < jlen(world); k++) {
            int oi = bi_find_object(s, world->keys[k]);
            if (oi < 0) continue;
            float d = usd_mat_diff_rows(object_matrix(&s->objects[oi]), world->items[k]);
            if (d > c->worst_world) {
                c->worst_world = d;
                snprintf(c->worst, sizeof c->worst, "%s @%g", world->keys[k], frame);
            }
        }
        const JV* bones = jget(fe, "bones");
        for (int k = 0; k < jlen(bones); k++) {
            int oi = bi_find_object(s, bones->keys[k]);
            if (oi < 0 || s->objects[oi].type != OBJ_ARMATURE) continue;
            const Armature* a = &s->armatures[s->objects[oi].armature];
            const JV* pb = bones->items[k];
            for (int q = 0; q < jlen(pb); q++) {
                int b = armature_find_bone(a, pb->keys[q]);
                if (b < 0) continue;
                float d = usd_mat_diff_rows(a->bones[b].pose, pb->items[q]);
                if (d > c->worst_bone) c->worst_bone = d;
            }
        }
        const JV* def = jget(fe, "deformed");
        for (int k = 0; k < jlen(def); k++) {
            int oi = bi_find_object(s, def->keys[k]);
            if (oi < 0) continue;
            const Mesh* m = object_eval_mesh(s, &s->objects[oi]);
            const JV* co = def->items[k];
            if (!m || (int)m->vert_count * 3 != jlen(co)) {
                c->deform_bad++;
                continue;
            }
            for (uint32_t v = 0; v < m->vert_count; v++)
                for (int q = 0; q < 3; q++) {
                    float d = fabsf(v3_get(m->co[v], q) - (float)jnum(jat(co, (int)v * 3 + q), 0));
                    if (d > c->worst_deform) c->worst_deform = d;
                }
        }
    }
}

static bool usd_import_path(Scene* s, const char* path, IoReport* rep) {
    scene_init_empty(s);
    IoImportOptions o;
    io_format_defaults(&g_io_usd, &o, NULL);
    char err[256] = "";
    bool ok = usd_import_file(s, path, &o, rep, err, sizeof err);
    if (!ok && g_usd_verbose) printf("    importar: %s\n", err);
    return ok;
}

// One file: its stage against pxr's, its import against Blender's (frames: also the evaluated frames).
static void usd_check_file(const char* path, const char* tag, bool sun_x4, bool frames, bool blender) {
    char json[720];
    snprintf(json, sizeof json, "%s.pxr.json", path);
    int checked = 0;
    int bad = usd_compare_pxr(path, json, &checked);
    CHECK(bad == 0, "USD %s: o estágio igual ao do pxr (%d diferenças em %d itens)", tag, bad, checked);
    JV* pxr = j_load(json);
    static Scene s;
    IoReport rep;
    bool ok = usd_import_path(&s, path, &rep);
    CHECK(ok, "USD %s: importa", tag);
    snprintf(json, sizeof json, "%s.blender.json", path);
    JV* j = blender ? j_load(json) : NULL;
    if (ok && j) {
        UsdCmp c;
        usd_compare_blender(&s, j, pxr, sun_x4, frames, &c);
        CHECK(c.missing == 0 && c.types == 0, "USD %s: objetos como no Blender (%d faltando, %d com outro tipo, de %d)", tag,
              c.missing, c.types, c.objects);
        CHECK(c.meshes == 0 && c.weights_bad == 0, "USD %s: malhas, UVs, slots e pesos (%d, %d)", tag, c.meshes, c.weights_bad);
        CHECK(c.mats == 0 && c.cams == 0 && c.lights == 0 && c.bones == 0,
              "USD %s: materiais %d, câmeras %d, luzes %d, armatures %d diferentes", tag, c.mats, c.cams, c.lights, c.bones);
        if (frames)
            CHECK(c.worst_world < 1e-4f && c.worst_bone < 1e-4f && c.worst_deform < 1e-4f && c.deform_bad == 0,
                  "USD %s: quadros avaliados (mundo %.2g em %s, ossos %.2g, deformação %.2g)", tag, c.worst_world, c.worst,
                  c.worst_bone, c.worst_deform);
    }
    j_free(j);
    j_free(pxr);
    scene_clear(&s);
}

// The files of every Blender's exporter. Blender 4.0's importer reads the sun as a point light, ignores parents'
// animation in some cases and keeps vertex animation (Tlender takes the first frame): its frames and sun are left out.
static void test_usd_blender_files(void) {
    static const char* const versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    static const char* const exts[] = { "usda", "usdc", "usdz" };
    const char* dir = usd_data_dir();
    CHECK(dir[0], "pasta tests/data/usd encontrada");
    if (!dir[0]) return;
    for (size_t v = 0; v < sizeof versions / sizeof versions[0]; v++)
        for (size_t e = 0; e < 3; e++) {
            char path[700], tag[64];
            snprintf(path, sizeof path, "%s/%s/scene.%s", dir, versions[v], exts[e]);
            snprintf(tag, sizeof tag, "%s scene.%s", versions[v], exts[e]);
            bool old = strcmp(versions[v], "v400") == 0;
            usd_check_file(path, tag, !old, !old, true);
        }
}

// The hand-written files (and pxr's crate of each). Instances: Blender makes collection instances, Tlender copies;
// only pxr's stage is compared.
static void test_usd_comp_files(void) {
    static const char* const files[] = { "xformops", "meshes", "shading", "lights", "skel", "compose", "instancing" };
    const char* dir = usd_data_dir();
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        for (int e = 0; e < 2; e++) {
            char path[700], tag[64];
            snprintf(path, sizeof path, "%s/comp/%s.usd%c", dir, files[i], e ? 'c' : 'a');
            snprintf(tag, sizeof tag, "comp/%s.usd%c", files[i], e ? 'c' : 'a');
            usd_check_file(path, tag, true, true, strcmp(files[i], "instancing") != 0);
        }
}

// --- Export: round trip --------------------------------------------------------------------------------------------

static const char* const USD_VARIANT_EXT[3] = { "usdc", "usda", "usdz" };

static bool usd_export_variant(Scene* s, const char* path, int variant, bool animation, IoReport* rep) {
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.variant = variant;
    o.animation = animation;
    o.path_mode = IO_PATH_AUTO;
    char err[256] = "";
    bool ok = usd_export_file(s, path, &o, rep, err, sizeof err);
    if (!ok && g_usd_verbose) printf("    exportar: %s\n", err);
    return ok;
}

// Evaluates both scenes on a frame and returns the worst world-matrix and bone-pose differences of the source's
// objects (by name).
static void usd_rt_frame(Scene* a, Scene* b, float frame, float* obj_err, float* bone_err, char* worst, size_t cap) {
    a->frame_current = b->frame_current = (int)frame; // the frame as playing sets it (the exporter samples so: S41)
    anim_evaluate_scene(a, frame);
    scene_evaluate(a, -1);
    anim_evaluate_scene(b, frame);
    scene_evaluate(b, -1);
    *obj_err = *bone_err = 0.0f;
    for (int i = 0; i < a->object_count; i++) {
        const Object* oa = &a->objects[i];
        int j = bi_find_object(b, oa->name);
        if (j < 0) continue;
        const Object* ob = &b->objects[j];
        mat4 ma = object_matrix(oa), mb = object_matrix(ob);
        float d = 0;
        for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(ma.m[k] - mb.m[k]));
        if (d > *obj_err) {
            *obj_err = d;
            snprintf(worst, cap, "%s", oa->name);
        }
        if (oa->type != OBJ_ARMATURE || ob->type != OBJ_ARMATURE) continue;
        const Armature* aa = &a->armatures[oa->armature];
        const Armature* ab = &b->armatures[ob->armature];
        for (int k = 0; k < aa->bone_count; k++) {
            int q = armature_find_bone(ab, aa->bones[k].name);
            if (q < 0) continue;
            float e = 0;
            for (int m = 0; m < 16; m++) e = fmaxf(e, fabsf(aa->bones[k].pose.m[m] - ab->bones[q].pose.m[m]));
            if (e > *bone_err) {
                *bone_err = e;
                snprintf(worst, cap, "%s:%s", oa->name, aa->bones[k].name);
            }
        }
    }
}

static void usd_roundtrip(Scene* src, const char* tag, int variant, float bone_tol) {
    char path[256];
    snprintf(path, sizeof path, "tlender_test_usd_rt_%s.%s", tag, USD_VARIANT_EXT[variant]);
    IoReport rep;
    bool ok = usd_export_variant(src, path, variant, true, &rep);
    CHECK(ok, "USD ida e volta %s .%s: exporta", tag, USD_VARIANT_EXT[variant]);
    if (!ok) return;
    static Scene dst;
    IoReport irep;
    ok = usd_import_path(&dst, path, &irep);
    CHECK(ok, "USD ida e volta %s .%s: importa", tag, USD_VARIANT_EXT[variant]);
    if (!ok) {
        tl_remove_file(path);
        scene_clear(&dst);
        return;
    }
    int missing = 0, wrong_type = 0, wrong_parent = 0, wrong_mesh = 0, wrong_mat = 0, wrong_bones = 0, hidden = 0;
    for (int i = 0; i < src->object_count; i++) {
        const Object* a = &src->objects[i];
        int bi = bi_find_object(&dst, a->name);
        if (bi < 0) {
            if (!a->visible) hidden++; // invisible prims are left out on import (Blender's importer)
            else {
                if (g_usd_verbose) printf("    falta %s\n", a->name);
                missing++;
            }
            continue;
        }
        const Object* b = &dst.objects[bi];
        if (!a->visible && b->type == OBJ_EMPTY && a->type != OBJ_EMPTY) { // its invisible data left out (Blender)
            hidden++;
            continue;
        }
        wrong_type += a->type != b->type;
        // The parent: the same object (a bone parent becomes its armature)
        const char* pa = a->parent >= 0 ? src->objects[a->parent].name : "";
        const char* pb = b->parent >= 0 ? dst.objects[b->parent].name : "";
        if (strcmp(pa, pb) != 0) {
            if (g_usd_verbose) printf("    %s: pai %s, de volta %s\n", a->name, pa, pb);
            wrong_parent++;
        }
        if (a->type == OBJ_MESH && b->type == OBJ_MESH && a->mesh >= 0 && b->mesh >= 0) {
            const Mesh* ma = &src->meshes[a->mesh];
            const Mesh* mb = &dst.meshes[b->mesh];
            bool same = ma->vert_count == mb->vert_count && ma->face_count == mb->face_count && ma->loop_count == mb->loop_count;
            for (uint32_t v = 0; same && v < ma->vert_count; v++) same = v3_len(v3_sub(ma->co[v], mb->co[v])) < 1e-5f;
            for (uint32_t l = 0; same && l < ma->loop_count; l++)
                same = ma->loops[l] == mb->loops[l] && fabsf(ma->uv[l][0] - mb->uv[l][0]) < 1e-6f &&
                       fabsf(ma->uv[l][1] - mb->uv[l][1]) < 1e-6f;
            same = same && mesh_smooth_face_count(ma) == mesh_smooth_face_count(mb);
            if (!same) {
                if (g_usd_verbose) printf("    %s: malha diferente\n", a->name);
                wrong_mesh++;
            }
            // Materials of the used slots: the same PBR description
            for (uint32_t f = 0; f < ma->face_count && f < mb->face_count; f++) {
                int sa = object_material(a, ma->face_mat[f]), sb = object_material(b, mb->face_mat[f]);
                if ((sa < 0) != (sb < 0)) {
                    wrong_mat++;
                    break;
                }
                if (sa < 0) continue;
                IoPbr pa2, pb2;
                io_pbr_from_material(&src->materials[sa], &pa2);
                io_pbr_from_material(&dst.materials[sb], &pb2);
                bool same_mat = strcmp(src->materials[sa].name, dst.materials[sb].name) == 0;
                for (int k = 0; k < 3; k++) same_mat = same_mat && fabsf(pa2.base_color[k] - pb2.base_color[k]) < 1e-5f;
                same_mat = same_mat && fabsf(pa2.metallic - pb2.metallic) < 1e-5f && fabsf(pa2.roughness - pb2.roughness) < 1e-5f &&
                           (pa2.base_color_tex.path[0] != 0) == (pb2.base_color_tex.path[0] != 0);
                if (!same_mat) {
                    if (g_usd_verbose) printf("    %s: material %s diferente\n", a->name, src->materials[sa].name);
                    wrong_mat++;
                    break;
                }
            }
            if (a->deform_modifier != b->deform_modifier) wrong_mesh++;
        }
        if (a->type == OBJ_ARMATURE && b->type == OBJ_ARMATURE) {
            const Armature* aa = &src->armatures[a->armature];
            const Armature* ab = &dst.armatures[b->armature];
            bool same = aa->bone_count == ab->bone_count;
            for (int k = 0; same && k < aa->bone_count; k++) {
                int q = armature_find_bone(ab, aa->bones[k].name);
                same = q >= 0 && v3_len(v3_sub(aa->bones[k].head, ab->bones[q].head)) < 1e-4f &&
                       v3_len(v3_sub(aa->bones[k].tail, ab->bones[q].tail)) < 1e-4f &&
                       fabsf(remainderf(aa->bones[k].roll - ab->bones[q].roll, 2.0f * TL_PI)) < 1e-3f;
                if (same) {
                    int pa3 = aa->bones[k].parent, pb3 = ab->bones[q].parent;
                    same = (pa3 < 0) == (pb3 < 0) && (pa3 < 0 || strcmp(aa->bones[pa3].name, ab->bones[pb3].name) == 0);
                }
            }
            if (!same) {
                if (g_usd_verbose) printf("    %s: ossos diferentes\n", a->name);
                wrong_bones++;
            }
        }
    }
    CHECK(missing == 0 && wrong_type == 0 && wrong_parent == 0,
          "USD ida e volta %s .%s: objetos (%d faltando, %d com outro tipo, %d com outro pai; %d ocultos)", tag,
          USD_VARIANT_EXT[variant], missing, wrong_type, wrong_parent, hidden);
    CHECK(wrong_mesh == 0 && wrong_mat == 0 && wrong_bones == 0,
          "USD ida e volta %s .%s: %d malhas, %d materiais e %d armatures diferentes", tag, USD_VARIANT_EXT[variant],
          wrong_mesh, wrong_mat, wrong_bones);
    // The evaluated scene, frame by frame from the start (the AnimGraph keeps state), on three frames
    int checks[3] = { src->frame_start, src->frame_start + 7, (src->frame_start + src->frame_end) / 2 };
    int f_end = checks[2] > checks[1] ? checks[2] : checks[1];
    for (int f = src->frame_start, c = 0; f <= f_end && c < 3; f++) {
        float oe, be;
        char worst[160] = "";
        usd_rt_frame(src, &dst, (float)f, &oe, &be, worst, sizeof worst);
        if (f != checks[c]) continue;
        c++;
        CHECK(oe < 1e-3f && be < bone_tol, "USD ida e volta %s .%s, quadro %d: objetos %.2g, ossos %.2g (pior: %s)", tag,
              USD_VARIANT_EXT[variant], f, oe, be, worst);
    }
    anim_evaluate_scene(src, (float)src->frame_current);
    scene_evaluate(src, -1);
    scene_clear(&dst);
    tl_remove_file(path);
}

static void test_usd_roundtrip(void) {
    printf("Ida e volta USD (Tlender -> USD -> Tlender)\n");
    static Scene s;
    for (int k = 0; k < BE_SCENES; k++) {
        bool ok = be_make_scene(&s, &g_be_scenes[k]);
        CHECK(ok, "cena %s", g_be_scenes[k].tag);
        if (!ok) continue;
        // UsdSkel joints are translate/rotate/scale: the shear a stretched Spline IK gives (rigpose) is lost (2 mm)
        float tol = strcmp(g_be_scenes[k].tag, "rigpose") == 0 ? 3e-3f : 1e-3f;
        for (int v = 0; v < 3; v++) usd_roundtrip(&s, g_be_scenes[k].tag, v, tol);
        scene_clear(&s);
    }
}

// --- Export: textures, axes, options, damaged files ----------------------------------------------------------------

static bool usd_same_file(const char* a, const char* b) {
    FILE* fa = tl_fopen(a, "rb");
    FILE* fb = tl_fopen(b, "rb");
    bool same = fa && fb;
    while (same) {
        int x = fgetc(fa), y = fgetc(fb);
        if (x != y) same = false;
        if (x == EOF || y == EOF) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

// A plane with a textured material (base color + roughness from the green channel through a UV transform).
static void usd_textured_scene(Scene* s, const char* image) {
    scene_init_empty(s);
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    snprintf(s->objects[pl].name, sizeof s->objects[pl].name, "Chao");
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Xadrez");
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "%s", image);
    p.base_color_tex.scale[0] = p.base_color_tex.scale[1] = 4.0f;
    p.roughness_tex = p.base_color_tex;
    p.roughness_tex.channel = 1;
    p.roughness_tex.non_color = true;
    p.metallic = 0.25f;
    int mi = io_material_from_pbr(s, &p);
    object_set_material(&s->objects[pl], mi);
    scene_update_world(s);
}

static void test_usd_textures(void) {
    char image[700];
    snprintf(image, sizeof image, "%s/checker.png", usd_data_dir());
    static Scene s, d;
    usd_textured_scene(&s, image);
    // usdz: the image inside the package, extracted next to it on import
    IoReport rep;
    bool ok = usd_export_variant(&s, "tlender_test_usd_tex.usdz", 2, false, &rep);
    CHECK(ok && rep.images == 1, "USD textura: exporta o .usdz com a imagem (%d)", rep.images);
    UsdArena a;
    memset(&a, 0, sizeof a);
    FILE* f = tl_fopen("tlender_test_usd_tex.usdz", "rb");
    uint8_t* data = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        data = malloc((size_t)n);
        if (data && fread(data, 1, (size_t)n, f) != (size_t)n) n = 0;
        fclose(f);
    }
    UsdZip z;
    bool zok = data && usd_zip_open(&z, &a, data, (size_t)n);
    CHECK(zok && z.count == 2 && strcmp(z.entries[0].name, "tlender_test_usd_tex.usdc") == 0 &&
              usd_zip_find(&z, "textures/checker.png") && z.entries[0].offset % 64 == 0 && z.entries[1].offset % 64 == 0,
          "USD textura: o pacote tem a camada primeiro e a imagem, alinhadas a 64 bytes");
    free(data);
    ua_free(&a);
    ok = usd_import_path(&d, "tlender_test_usd_tex.usdz", &rep);
    int mi = bi_find_material(&d, "Xadrez");
    IoPbr p;
    if (mi >= 0) io_pbr_from_material(&d.materials[mi], &p);
    CHECK(ok && mi >= 0 && usd_same_file(p.base_color_tex.path, image) && p.roughness_tex.channel == 1 &&
              p.roughness_tex.non_color && fabsf(p.base_color_tex.scale[0] - 4.0f) < 1e-6f && fabsf(p.metallic - 0.25f) < 1e-6f,
          "USD textura: o .usdz importado traz a imagem extraída (%s), o canal G da rugosidade e a escala da UV",
          mi >= 0 ? p.base_color_tex.path : "");
    if (mi >= 0) tl_remove_file(p.base_color_tex.path);
    scene_clear(&d);
    tl_remove_file("tlender_test_usd_tex.usdz");
    // usdc with the images copied next to it: a relative path
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.path_mode = IO_PATH_COPY;
    char err[256];
    ok = usd_export_file(&s, "tlender_test_usd_tex.usda", (o.variant = 1, &o), &rep, err, sizeof err);
    UsdStage st;
    usd_stage_init(&st);
    const char* asset = NULL;
    if (ok && usd_open_stage(&st, "tlender_test_usd_tex.usda")) {
        UsdPrim* t = usd_find_prim(&st, st.root, "/root/_materials/Xadrez/checker");
        const UsdProp* fp = t ? usd_prop(t, "inputs:file") : NULL;
        asset = fp ? usd_value_str(&fp->def, 0) : NULL;
    }
    CHECK(ok && asset && strcmp(asset, "./checker.png") == 0 && usd_same_file("checker.png", image),
          "USD textura: copiada para junto do arquivo, caminho relativo (%s)", asset ? asset : "-");
    usd_stage_free(&st);
    tl_remove_file("tlender_test_usd_tex.usda");
    tl_remove_file("checker.png");
    scene_clear(&s);
}

// Y up on export (the scene turned so its Z goes to Y) and the file's up axis on import: the same world matrices.
static void test_usd_axes(void) {
    static Scene s, d;
    scene_init_default(&s);
    s.objects[0].loc = v3(1, 2, 3);
    s.objects[0].rot = v3(0.3f, 0.2f, 0.1f);
    scene_update_world(&s);
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.up = IO_AXIS_Y;
    o.forward = IO_AXIS_NEG_Z;
    o.scale = 100.0f; // and centimeters
    IoReport rep;
    char err[256];
    bool ok = usd_export_file(&s, "tlender_test_usd_axes.usda", (o.variant = 1, &o), &rep, err, sizeof err);
    UsdStage st;
    usd_stage_init(&st);
    ok = ok && usd_open_stage(&st, "tlender_test_usd_axes.usda");
    CHECK(ok && st.root_layer->up_axis && strcmp(st.root_layer->up_axis, "Y") == 0, "USD eixos: upAxis Y gravado");
    usd_stage_free(&st);
    IoImportOptions io;
    io_format_defaults(&g_io_usd, &io, NULL);
    scene_init_empty(&d);
    ok = usd_import_file(&d, "tlender_test_usd_axes.usda", &io, &rep, err, sizeof err); // metersPerUnit 1: 100x
    int c = bi_find_object(&d, "Cube");
    float diff = 0;
    if (ok && c >= 0) {
        mat4 a = object_matrix(&s.objects[0]), b = object_matrix(&d.objects[c]);
        for (int k = 0; k < 16; k++) diff = fmaxf(diff, fabsf(b.m[k] - (k % 4 == 3 ? a.m[k] : a.m[k] * 100.0f)));
    }
    CHECK(ok && c >= 0 && diff < 1e-3f, "USD eixos: Y up volta a Z up, a escala de 100 na matriz (%.2g)", diff);
    // Without the file's axes: the options' (Y up, -Z forward) and scale
    scene_clear(&d);
    scene_init_empty(&d);
    io.use_file_axes = false;
    io.scale = 0.01f;
    ok = usd_import_file(&d, "tlender_test_usd_axes.usda", &io, &rep, err, sizeof err);
    c = bi_find_object(&d, "Cube");
    diff = 0;
    if (ok && c >= 0) {
        mat4 a = object_matrix(&s.objects[0]), b = object_matrix(&d.objects[c]);
        for (int k = 0; k < 16; k++) diff = fmaxf(diff, fabsf(a.m[k] - b.m[k]));
    }
    CHECK(ok && c >= 0 && diff < 1e-4f, "USD eixos: com os eixos e a escala das opções, a matriz de antes (%.2g)", diff);
    // Only the selected objects, without cameras and lights
    io_format_defaults(&g_io_usd, NULL, &o);
    o.selected_only = true;
    o.cameras = o.lights = false;
    scene_select_only(&s, 0);
    ok = usd_export_file(&s, "tlender_test_usd_axes.usdc", &o, &rep, err, sizeof err);
    CHECK(ok && rep.objects == 1 && rep.cameras == 0 && rep.lights == 0, "USD opções: só os selecionados (%d objetos)", rep.objects);
    scene_clear(&d);
    tl_remove_file("tlender_test_usd_axes.usda");
    tl_remove_file("tlender_test_usd_axes.usdc");
    scene_clear(&s);
}

// Damaged files: truncated or with bytes changed, read without a crash (refused or imported).
static void test_usd_damaged(void) {
    char path[700];
    snprintf(path, sizeof path, "%s/v501/scene.usdc", usd_data_dir());
    FILE* f = tl_fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = malloc((size_t)n);
    bool read_ok = data && fread(data, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!read_ok) {
        free(data);
        return;
    }
    int runs = 0, imported = 0;
    uint32_t seed = 12345;
    for (int k = 0; k < 300; k++) {
        uint8_t* copy = malloc((size_t)n);
        memcpy(copy, data, (size_t)n);
        long len = n;
        if (k < 20) len = n * (k + 1) / 21; // truncated
        else
            for (int q = 0; q < 8; q++) { // bytes changed
                seed = seed * 1664525u + 1013904223u;
                copy[88 + (seed >> 8) % (uint32_t)(n - 88)] ^= (uint8_t)(1 + (seed & 0x7f));
            }
        FILE* g = tl_fopen("tlender_test_usd_bad.usdc", "wb");
        if (g) {
            fwrite(copy, 1, (size_t)len, g);
            fclose(g);
        }
        static Scene s;
        IoReport rep;
        if (g_usd_verbose) printf("    danificado %d (%ld bytes)\n", k, len);
        imported += usd_import_path(&s, "tlender_test_usd_bad.usdc", &rep);
        scene_clear(&s);
        free(copy);
        runs++;
    }
    tl_remove_file("tlender_test_usd_bad.usdc");
    free(data);
    CHECK(runs == 300, "USD arquivos danificados: %d lidos sem falha (%d importados, os outros recusados)", runs, imported);
    // Text cut in the middle of a prim
    snprintf(path, sizeof path, "%s/v501/scene.usda", usd_data_dir());
    f = tl_fopen(path, "rb");
    char* text = malloc(70000);
    size_t tn = f ? fread(text, 1, 69999, f) : 0;
    if (f) fclose(f);
    FILE* g = tl_fopen("tlender_test_usd_bad.usda", "wb");
    if (g) {
        fwrite(text, 1, tn / 2, g);
        fclose(g);
    }
    static Scene s;
    IoReport rep;
    char err[256] = "";
    scene_init_empty(&s);
    IoImportOptions io;
    io_format_defaults(&g_io_usd, &io, NULL);
    bool ok = usd_import_file(&s, "tlender_test_usd_bad.usda", &io, &rep, err, sizeof err);
    CHECK(!ok && strstr(err, "line") && s.object_count == 0, "USD texto cortado: recusado com a linha (%s)", err);
    scene_clear(&s);
    free(text);
    tl_remove_file("tlender_test_usd_bad.usda");
}

// Floats and doubles written as text and read back bit for bit (the shortest form of each), in both file kinds.
static void test_usd_numbers(void) {
    UsdStage st;
    usd_stage_init(&st);
    UsdLayer* l = usd_new_layer(&st, "numbers.usda");
    UsdPrim* p = usd_new_prim(&st.arena, l->root, "N", "Xform", USD_SPEC_DEF);
    enum { NF = 200000 };
    float* fv = malloc(sizeof(float) * NF);
    double* dv = malloc(sizeof(double) * 4096);
    uint32_t seed = 7;
    for (int i = 0; i < NF; i++) {
        uint32_t bits;
        do {
            seed = seed * 1664525u + 1013904223u;
            bits = seed;
        } while (((bits >> 23) & 0xff) == 0xff); // finite
        memcpy(&fv[i], &bits, 4);
        if (i % 4 == 1) fv[i] = (float)(seed % 100000) / 1000.0f; // typical coordinates
        if (i % 4 == 2) fv[i] = -(float)(seed % 1000) * 0.001f;
    }
    fv[0] = 0.0f, fv[1] = -0.0f, fv[2] = 1e-45f, fv[3] = 3.4028235e38f, fv[4] = 0.99999994f, fv[5] = 1e7f;
    for (int i = 0; i < 4096; i++) {
        seed = seed * 1664525u + 1013904223u;
        dv[i] = ((double)seed / 4294967296.0 - 0.5) * pow(10.0, (double)(i % 40) - 20.0);
    }
    UsdProp* a = usd_add_prop(&st.arena, p, "f");
    a->type_name = "float[]";
    a->def = usd_v_array_ref(UT_FLOAT, fv, NF);
    UsdProp* b = usd_add_prop(&st.arena, p, "d");
    b->type_name = "double[]";
    b->def = usd_v_array_ref(UT_DOUBLE, dv, 4096);
    FILE* f = tl_fopen("tlender_test_usd_num.usda", "wb");
    bool ok = f && usda_write(l, f);
    if (f) fclose(f);
    uint8_t* crate = NULL;
    size_t clen = 0;
    ok = ok && usdc_write(l, &crate, &clen);
    f = tl_fopen("tlender_test_usd_num.usdc", "wb");
    if (f) {
        fwrite(crate, 1, clen, f);
        fclose(f);
    }
    free(crate);
    for (int k = 0; k < 2; k++) {
        UsdStage r;
        usd_stage_init(&r);
        int badf = 0, badd = 0;
        bool rok = usd_open_stage(&r, k ? "tlender_test_usd_num.usdc" : "tlender_test_usd_num.usda");
        UsdPrim* q = rok ? usd_child(r.root, "N") : NULL;
        const UsdProp* qa = q ? usd_prop(q, "f") : NULL;
        const UsdProp* qb = q ? usd_prop(q, "d") : NULL;
        if (qa && qa->def.n == NF && qb && qb->def.n == 4096) {
            for (int i = 0; i < NF; i++) badf += memcmp(&((const float*)qa->def.p)[i], &fv[i], 4) != 0;
            for (int i = 0; i < 4096; i++) badd += memcmp(&((const double*)qb->def.p)[i], &dv[i], 8) != 0;
        } else badf = badd = -1;
        CHECK(ok && badf == 0 && badd == 0, "USD números (%s): %d floats e %d doubles diferentes", k ? "usdc" : "usda", badf, badd);
        usd_stage_free(&r);
    }
    tl_remove_file("tlender_test_usd_num.usda");
    tl_remove_file("tlender_test_usd_num.usdc");
    free(fv);
    free(dv);
    usd_stage_free(&st);
}

// --- Export: files for tools/usd_ref.py verify ---------------------------------------------------------------------

static void usd_json_rows(FILE* f, mat4 m) { // row-major, as Blender's matrix_world rows and pxr's GfMatrix
    fputc('[', f);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) fprintf(f, "%s%.7g", r || c ? "," : "", (double)m.m[c * 4 + r]);
    fputc(']', f);
}

static bool usd_is_data_type(const char* t) {
    return strcmp(t, "Mesh") == 0 || strcmp(t, "Camera") == 0 || strstr(t, "Light") || strcmp(t, "Skeleton") == 0;
}

// What the verifier expects of an exported file: pxr's prims and world matrices (from the file as read here), and
// Blender's objects (named as Blender's importer names them: an Xform with one data child becomes that child; else an
// empty and the data object, ".001" after it) with Tlender's evaluated transforms and skinned vertices.
static void usd_write_expected(Scene* s, const char* file, const char* json) {
    UsdStage st;
    usd_stage_init(&st);
    if (!usd_open_stage(&st, file)) return;
    usd_assign_paths(&st);
    FILE* f = tl_fopen(json, "w");
    if (!f) {
        usd_stage_free(&st);
        return;
    }
    int checks[3] = { s->frame_start, s->frame_start + 7, (s->frame_start + s->frame_end) / 2 };
    fprintf(f, "{\"stage\": {\"upAxis\": \"Z\", \"startTimeCode\": %d, \"endTimeCode\": %d},\n", s->frame_start, s->frame_end);
    // Per object: its Xform prim, its data prim, the name Blender gives it
    int n = s->object_count;
    UsdPrim** xf = calloc((size_t)n + 1, sizeof *xf);
    UsdPrim** dp = calloc((size_t)n + 1, sizeof *dp);
    char(*bname)[TL_NAME_LEN] = calloc((size_t)n + 1, TL_NAME_LEN);
    UsdPrim* stack[4096];
    int sp = 0;
    stack[sp++] = st.root;
    while (sp > 0) {
        UsdPrim* p = stack[--sp];
        for (int k = 0; k < p->nkids && sp < 4096; k++) stack[sp++] = p->kids[k];
        const UsdProp* on = usd_prop(p, "userProperties:blender:object_name");
        const char* oname = on ? usd_value_str(&on->def, 0) : NULL;
        int oi = oname ? bi_find_object(s, oname) : -1;
        if (oi < 0) continue;
        xf[oi] = p;
        for (int k = 0; k < p->nkids; k++)
            if (usd_is_data_type(p->kids[k]->type_name) && strcmp(p->kids[k]->name, p->name) == 0) dp[oi] = p->kids[k];
        bool merged = dp[oi] && p->nkids == 1 && strcmp(p->type_name, "Xform") == 0;
        snprintf(bname[oi], TL_NAME_LEN, "%s%s", dp[oi] ? dp[oi]->name : p->name, dp[oi] && !merged ? ".001" : "");
    }
    fprintf(f, "\"prims\": [");
    bool first = true;
    for (int i = 0; i < n; i++) {
        if (!xf[i]) continue;
        fprintf(f, "%s\n{\"path\": \"%s\", \"type\": \"%s\", \"world\": {", first ? "" : ",", xf[i]->path, xf[i]->type_name);
        first = false;
        for (int c = 0; c < 3; c++) {
            double m[16];
            usd_prim_world(xf[i], checks[c], m);
            fprintf(f, "%s\"%d.0\": [", c ? ", " : "", checks[c]); // pxr's GfMatrix rows: the array as it is
            for (int k = 0; k < 16; k++) fprintf(f, "%s%.9g", k ? "," : "", m[k]);
            fputc(']', f);
        }
        fputc('}', f);
        if (dp[i] && strcmp(dp[i]->type_name, "Mesh") == 0) {
            const UsdProp* pts = usd_prop(dp[i], "points");
            fprintf(f, "}, {\"path\": \"%s\", \"type\": \"Mesh\", \"points\": %u", dp[i]->path, pts ? pts->def.n : 0);
        }
        fputc('}', f);
    }
    fprintf(f, "],\n\"objects\": [");
    first = true;
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        if (!xf[i] || !dp[i] || !o->visible) continue;
        fprintf(f, "%s\n{\"name\": \"%s\", \"type\": \"%s\"", first ? "" : ",", bname[i], usd_bl_type(o->type));
        first = false;
        if (o->type == OBJ_MESH && o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            int used = 0;
            uint8_t seen[TL_MAX_SLOTS] = { 0 };
            for (uint32_t q = 0; q < m->face_count; q++) {
                int k = m->face_mat[q] < o->slot_count ? m->face_mat[q] : o->slot_count - 1;
                if (k >= 0 && !seen[k] && object_material(o, k) >= 0) seen[k] = 1, used++;
            }
            fprintf(f, ", \"verts\": %u, \"faces\": %u, \"slots\": %d", m->vert_count, m->face_count, used);
        }
        if (o->type == OBJ_LIGHT) {
            static const char* const LT[4] = { "POINT", "SUN", "SPOT", "AREA" };
            fprintf(f, ", \"light\": \"%s\", \"energy\": %.7g", LT[o->light_type & 3], (double)o->light_power_w);
        }
        if (o->type == OBJ_CAMERA) fprintf(f, ", \"lens\": %.7g", (double)o->cam_lens_mm);
        if (o->type == OBJ_ARMATURE) {
            const UsdProp* jp = usd_prop(dp[i], "joints");
            fprintf(f, ", \"bones\": [");
            for (uint32_t k = 0; jp && k < jp->def.n; k++) {
                const char* j = usd_value_str(&jp->def, (int)k);
                const char* slash = strrchr(j, '/');
                fprintf(f, "%s\"%s\"", k ? ", " : "", slash ? slash + 1 : j);
            }
            fputc(']', f);
        }
        fputc('}', f);
    }
    fprintf(f, "],\n\"frames\": {");
    int fmax = checks[2] > checks[1] ? checks[2] : checks[1];
    for (int fr = s->frame_start, c = 0; c < 3 && fr <= fmax; fr++) {
        anim_evaluate_scene(s, (float)fr);
        scene_evaluate(s, -1);
        if (fr != checks[c]) continue;
        fprintf(f, "%s\n\"%d\": {\"world\": {", c ? "," : "", fr);
        bool f1 = true;
        for (int i = 0; i < n; i++) {
            if (!xf[i] || !s->objects[i].visible) continue;
            fprintf(f, "%s\"%s\": ", f1 ? "" : ", ", bname[i]);
            usd_json_rows(f, object_matrix(&s->objects[i]));
            f1 = false;
        }
        fprintf(f, "}, \"deformed\": {");
        f1 = true;
        for (int i = 0; i < n; i++) {
            const Object* o = &s->objects[i];
            if (!xf[i] || !dp[i] || o->type != OBJ_MESH || !o->deform_modifier || !o->visible) continue;
            // B-Bones bend the skin: UsdSkel has only linear blend skinning by the joints (as Blender's exporter)
            int dai = object_deform_armature(s, o);
            const Armature* da = dai >= 0 ? object_armature_c(s, &s->objects[dai]) : NULL;
            bool bbones = false;
            for (int b = 0; da && b < da->bone_count; b++) bbones |= da->bones[b].bbone_segments > 1 && da->bones[b].deform;
            if (bbones) continue;
            const Mesh* m = object_eval_mesh(s, o);
            if (!m) continue;
            mat4 w = object_matrix(o);
            fprintf(f, "%s\"%s\": [", f1 ? "" : ", ", bname[i]);
            for (uint32_t v = 0; v < m->vert_count; v++) {
                vec3 p = mat4_mul_point(w, m->co[v]);
                fprintf(f, "%s%.6g,%.6g,%.6g", v ? "," : "", (double)p.x, (double)p.y, (double)p.z);
            }
            fputc(']', f);
            f1 = false;
        }
        fprintf(f, "}}");
        c++;
        if (c == 3) break;
    }
    fprintf(f, "}}\n");
    fclose(f);
    free(xf);
    free(dp);
    free(bname);
    usd_stage_free(&st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_evaluate(s, -1);
}

static int usd_export_files(const char* dir) {
    static Scene s;
    int bad = 0;
    for (int k = 0; k < BE_SCENES; k++) {
        if (!be_make_scene(&s, &g_be_scenes[k])) {
            bad++;
            continue;
        }
        for (int v = 0; v < 3; v++) {
            char path[600], json[640];
            snprintf(path, sizeof path, "%s/%s.%s", dir, g_be_scenes[k].tag, USD_VARIANT_EXT[v]);
            IoExportOptions o;
            io_format_defaults(&g_io_usd, NULL, &o);
            o.variant = v;
            o.animation = true;
            IoReport rep;
            char err[256] = "";
            if (!usd_export_file(&s, path, &o, &rep, err, sizeof err)) {
                printf("%s: %s\n", path, err);
                bad++;
                continue;
            }
            snprintf(json, sizeof json, "%s.json", path);
            usd_write_expected(&s, path, json);
            printf("%s (%.1f ms)\n", path, rep.seconds * 1000.0);
        }
        scene_clear(&s);
    }
    return bad ? 1 : 0;
}

// --- Bench ---------------------------------------------------------------------------------------------------------

// usd-bench [folder]: a 1000 x 500 quad grid (1 M triangles, UVs, smooth normals, a material) exported and imported in
// each kind (best of 3). tools/usd_ref.py bench <file> times Blender on the same file.
static int usd_bench(const char* dir) {
    static Scene s;
    scene_init_empty(&s);
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    m->refcount = 1;
    const int nx = 1000, ny = 500;
    for (int y = 0; y <= ny; y++)
        for (int x = 0; x <= nx; x++)
            mesh_add_vert(m, v3((float)x * 0.01f, (float)y * 0.01f, 0.05f * sinf((float)x * 0.05f) * cosf((float)y * 0.07f)));
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            uint32_t a = (uint32_t)(y * (nx + 1) + x);
            uint32_t v[4] = { a, a + 1, a + 1 + (uint32_t)(nx + 1), a + (uint32_t)(nx + 1) };
            float uv[4][2] = { { (float)x / nx, (float)y / ny }, { (float)(x + 1) / nx, (float)y / ny },
                               { (float)(x + 1) / nx, (float)(y + 1) / ny }, { (float)x / nx, (float)(y + 1) / ny } };
            mesh_add_face_uv(m, v, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    Object* o = scene_new_object(&s, OBJ_MESH, "Grade", v3(0, 0, 0));
    o->mesh = mi;
    mesh_set_smooth(&s.meshes[o->mesh], true);
    object_set_material(o, scene_add_material(&s, "Material"));
    scene_update_world(&s);
    printf("Grade: %u vértices, %u quads (%u triângulos)\n", m->vert_count, m->face_count, m->tri_count);
    for (int v = 0; v < 3; v++) {
        char path[600];
        snprintf(path, sizeof path, "%s/usd_bench.%s", dir, USD_VARIANT_EXT[v]);
        double best_e = 1e9, best_i = 1e9;
        for (int r = 0; r < 3; r++) {
            IoReport rep;
            double t0 = tl_time_seconds();
            if (!usd_export_variant(&s, path, v, false, &rep)) return 1;
            double t1 = tl_time_seconds();
            static Scene d;
            if (!usd_import_path(&d, path, &rep)) return 1;
            double t2 = tl_time_seconds();
            scene_clear(&d);
            if (t1 - t0 < best_e) best_e = t1 - t0;
            if (t2 - t1 < best_i) best_i = t2 - t1;
        }
        FILE* f = tl_fopen(path, "rb");
        long size = 0;
        if (f) {
            fseek(f, 0, SEEK_END);
            size = ftell(f);
            fclose(f);
        }
        double best_r = 1e9;
        for (int r = 0; r < 3; r++) { // reading the stage alone
            UsdStage st;
            usd_stage_init(&st);
            double t0 = tl_time_seconds();
            usd_open_stage(&st, path);
            double t1 = tl_time_seconds();
            usd_stage_free(&st);
            if (t1 - t0 < best_r) best_r = t1 - t0;
        }
        printf("%s: exportar %.3f s, importar %.3f s (leitura %.3f s) (%.1f MB)\n", path, best_e, best_i, best_r,
               size / 1048576.0);
    }
    scene_clear(&s);
    return 0;
}

static void test_io_usd_all(void) {
    printf("== USD ==\n");
    g_usd_verbose = getenv("TLENDER_USD_VERBOSE") != NULL;
    test_usd_blender_files();
    test_usd_comp_files();
    test_usd_roundtrip();
    test_usd_textures();
    test_usd_axes();
    test_usd_damaged();
    test_usd_numbers();
}

static int test_io_usd_main(int argc, char** argv) {
    g_usd_verbose = getenv("TLENDER_USD_VERBOSE") != NULL;
    if (argc > 1 && strcmp(argv[1], "usd-bench") == 0) return usd_bench(argc > 2 ? argv[2] : ".");
    if (argc > 2 && strcmp(argv[1], "usd-export") == 0) return usd_export_files(argv[2]); // files + JSON for usd_ref.py verify
    if (argc > 2 && strcmp(argv[1], "usd-debug-pose") == 0) { // the exported joint samples against the scene's poses
        static Scene s;
        for (int k = 0; k < BE_SCENES; k++) {
            if (strcmp(g_be_scenes[k].tag, argv[2]) != 0 || !be_make_scene(&s, &g_be_scenes[k])) continue;
            IoReport rep;
            const char* path = "tlender_test_usd_dbg.usda";
            usd_export_variant(&s, path, 1, true, &rep);
            UsdStage st;
            usd_stage_init(&st);
            usd_open_stage(&st, path);
            usd_assign_paths(&st);
            for (int f = s.frame_start; f <= s.frame_end && f < s.frame_start + 130; f++) {
                anim_evaluate_scene(&s, (float)f);
                scene_evaluate(&s, -1);
                for (int i = 0; i < s.object_count; i++) {
                    if (s.objects[i].type != OBJ_ARMATURE) continue;
                    const Armature* a = &s.armatures[s.objects[i].armature];
                    char p[512];
                    snprintf(p, sizeof p, "/root/%s/%s", s.objects[i].name, s.objects[i].name);
                    UsdPrim* sk = usd_find_prim(&st, st.root, p);
                    if (f == s.frame_start) printf("%s: %s\n", p, sk ? "achado" : "faltando");
                    if (!sk) continue;
                    UsdPrim* an = sk->nkids ? sk->kids[0] : NULL;
                    if (!an) continue;
                    const UsdProp* tr = usd_prop(an, "translations");
                    const UsdProp* ro = usd_prop(an, "rotations");
                    const UsdProp* sc = usd_prop(an, "scales");
                    float worst = 0;
                    int wb = -1;
                    mat4* J = malloc(sizeof(mat4) * (size_t)a->bone_count);
                    for (int b = 0; b < a->bone_count; b++) {
                        float t[3], q[4], sv[3];
                        const UsdValue* tv = tr->nsamples ? &tr->samples[f - s.frame_start] : &tr->def;
                        const UsdValue* qv = ro->nsamples ? &ro->samples[f - s.frame_start] : &ro->def;
                        const UsdValue* svv = sc->nsamples ? &sc->samples[f - s.frame_start] : &sc->def;
                        memcpy(t, (float*)tv->p + b * 3, sizeof t);
                        memcpy(q, (float*)qv->p + b * 4, sizeof q);
                        memcpy(sv, (float*)svv->p + b * 3, sizeof sv);
                        mat4 L = mat4_mul(mat4_translate(v3(t[0], t[1], t[2])), mat4_mul(mat4_from_quat(q), mat4_scale(v3(sv[0], sv[1], sv[2]))));
                        J[b] = a->bones[b].parent >= 0 ? mat4_mul(J[a->bones[b].parent], L) : L;
                        float d = 0;
                        for (int m = 0; m < 16; m++) d = fmaxf(d, fabsf(J[b].m[m] - a->bones[b].pose.m[m]));
                        if (d > worst) worst = d, wb = b;
                    }
                    free(J);
                    if (worst > 1e-4f) printf("quadro %d: %s %.3g\n", f, wb >= 0 ? a->bones[wb].name : "", worst);
                }
            }
            usd_stage_free(&st);
            return 0;
        }
        return 1;
    }
    if (argc > 3 && strcmp(argv[1], "usd-export-one") == 0) { // usd-export-one <scene tag> <file> [variant]: one export
        static Scene s;
        for (int k = 0; k < BE_SCENES; k++)
            if (strcmp(g_be_scenes[k].tag, argv[2]) == 0 && be_make_scene(&s, &g_be_scenes[k])) {
                IoReport rep;
                bool ok = usd_export_variant(&s, argv[3], argc > 4 ? atoi(argv[4]) : 0, true, &rep);
                char sum[1024];
                io_report_summary(&rep, sum, sizeof sum);
                printf("%s\n%s\n%s\n", ok ? "ok" : "falhou", sum, rep.warnings);
                return ok ? 0 : 1;
            }
        return 1;
    }
    if (argc > 2 && strcmp(argv[1], "usd-dump") == 0) { // the stage as read here, written as usda to stdout
        UsdStage st;
        usd_stage_init(&st);
        if (!usd_open_stage(&st, argv[2])) {
            printf("erro: %s\n", st.err);
            return 1;
        }
        usda_write(st.root_layer, stdout);
        usd_stage_free(&st);
        return 0;
    }
    test_io_usd_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
