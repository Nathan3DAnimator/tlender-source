// Hair into a .blend (blend_export_internal.h): every strands hair becomes a legacy Hair particle system on its surface
// mesh (a ParticleSystem modifier, the ParticleSettings, one particle per guide with its keys in hair space), which
// Blender opens with the same strands and the importer reads back the same (hair_psys.h). A hair imported from a
// particle system writes the settings it kept; a Tlender hair converts its own (children, steps, radius, clump, curl,
// noise) and says so in the report. The templates have no particle systems: the blocks are new ones (bw_new) with
// Blender's defaults (DNA_particle_defaults, read from 4.0-5.3 files) set member by member.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "blend_export_internal.h"
#include "hair.h"
#include "hair_psys.h"
#include "i18n.h"
#include "modifier.h"
#include "scene.h"

#define ID_PA BLEND_CODE('P', 'A', 0, 0)

// Blender's ParticleSettings defaults for a hair system (what a new one has, 4.0-5.3)
typedef struct PDefault { const char* name; double v; } PDefault;
static const PDefault k_part_defaults[] = {
    { "type", 2 }, { "from", 1 }, { "phystype", 1 }, { "rotmode", 2 }, { "avemode", 1 }, { "draw_size", 0.1 },
    { "draw_as", 10 }, { "ren_as", 6 }, { "draw_col", 1 }, { "draw_step", 2 }, { "ren_step", 3 }, { "hair_step", 5 },
    { "keys_step", 5 }, { "adapt_angle", 5 }, { "adapt_pix", 3 }, { "disp", 100 }, { "omat", 1 }, { "integrator", 1 },
    { "kink_axis", 2 }, { "bb_uv_split", 1 }, { "color_vec_max", 1 }, { "sta", 1 }, { "end", 200 }, { "lifetime", 50 },
    { "timetweak", 1 }, { "courant_target", 0.2 }, { "jitfac", 1 }, { "grid_res", 10 }, { "normfac", 1 }, { "mass", 1 },
    { "size", 0.05 }, { "childsize", 1 }, { "childrad", 0.2 }, { "kink_amp", 0.2 }, { "kink_freq", 2 },
    { "kink_amp_clump", 1 }, { "kink_extra_steps", 4 }, { "rough1_size", 1 }, { "rough2_size", 1 },
    { "rough_end_shape", 1 }, { "clength", 1 }, { "path_end", 1 }, { "keyed_loops", 1 }, { "clump_noise_size", 1 },
    { "rad_root", 1 }, { "rad_scale", 0.01 }, { "effector_amount", 1 },
};

// ParticleSettings.flag / draw / child_flag / shape_flag and ParticleSystem.flag bits (as the importer reads them)
enum { XF_TRAND = 1 << 7, XF_EDISTR = 1 << 8, XF_HAIR_BSPLINE = 1 << 10, XF_CHILD_LONG_HAIR = 1 << 28 };
enum { XD_PARENT = 1 << 8 };
enum { XC_CLUMP_NOISE = 1 << 0, XC_CLUMP_CURVE = 1 << 1, XC_ROUGH_CURVE = 1 << 2, XC_TWIST_CURVE = 1 << 3 };
enum { XS_CLOSE_TIP = 1 << 0 };
enum { XPSYS_CURRENT = 1, XPSYS_HAIR_UPDATED = 32, XPSYS_HAIR_DONE = 512, XPSYS_EDITED = 2048 };

static int surface_index(const Scene* s, const Hair* h) { return hair_surface_object(s, h); }

void exp_hair_mark_objects(Exp* e) {
    const Scene* s = e->s;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_HAIR) continue;
        const Hair* h = object_hair_c(s, o);
        int si = h ? surface_index(s, h) : -1;
        if (!h || h->kind != HAIR_STRANDS || si < 0 || s->objects[si].type != OBJ_MESH || s->objects[si].mesh < 0) continue;
        if (e->export_ob[i] && !e->export_ob[si]) e->export_ob[si] = true; // the hair needs its surface
        e->export_ob[i] = false; // written as the surface's particle system instead of an object
    }
}

static void set_curve(Exp* e, BwRef part, const char* member, const HairPsysCurve* c) {
    if (c->count < 2) return;
    BwRef cm = bw_new(&e->w, "CurveMapping", 1);
    if (!bw_ok(cm)) return;
    bw_set_i(cm, "flag", c->extrapolate ? 1 << 4 : 0); // CUMA_EXTEND_EXTRAPOLATE
    bw_set_i(cm, "cur", 0);
    bw_set_i(cm, "preset", 0);
    float clip[4] = { 0, 0, 1, 1 }; // rctf xmin xmax ymin ymax
    BwRef cr = bw_member(cm, "curr"), cl = bw_member(cm, "clipr");
    const char* rn[4] = { "xmin", "xmax", "ymin", "ymax" };
    float rv[4] = { clip[0], clip[2], clip[1], clip[3] };
    for (int k = 0; k < 4; k++) bw_set_f(cr, rn[k], rv[k]), bw_set_f(cl, rn[k], rv[k]);
    float bwmul[3] = { 1, 1, 1 };
    bw_set_fv(cm, "bwmul", bwmul, 3);
    BwRef map = bw_member_elem(cm, "cm", 0);
    BwRef pts = bw_new(&e->w, "CurveMapPoint", (size_t)c->count);
    if (!bw_ok(map) || !bw_ok(pts)) return;
    for (int i = 0; i < c->count; i++) {
        BwRef p = bw_elem(pts, (size_t)i);
        bw_set_f(p, "x", c->x[i]);
        bw_set_f(p, "y", c->y[i]);
        bw_set_i(p, "flag", c->handle[i] == 1 ? 1 << 1 : c->handle[i] == 2 ? 1 << 2 : 0);
    }
    bw_set_i(map, "totpoint", c->count);
    bw_set_ptr(map, "curve", 0, pts.addr);
    bw_set_ptr(part, member, 0, cm.addr);
}

// A Tlender hair as a Blender system (the conversion of its own settings; *approx counts what differs)
static HairPsys* psys_from_hair(const Hair* h, const Mesh* m, int* approx) {
    HairPsys* p = hair_psys_new();
    if (!p) return NULL;
    uint32_t ng = h->guides.count ? h->guides.count : 1;
    double total = h->dist_mode == HAIR_DIST_COUNT ? h->count : 0.0;
    if (h->dist_mode == HAIR_DIST_DENSITY) {
        double area = 0.0;
        for (uint32_t t = 0; t < m->tri_count; t++) {
            vec3 a = m->co[m->loops[m->rindices[3 * t]]], b = m->co[m->loops[m->rindices[3 * t + 1]]],
                 c = m->co[m->loops[m->rindices[3 * t + 2]]];
            area += 0.5 * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a)));
        }
        total = h->density * area;
    }
    int per = (int)lround(total / ng);
    p->childtype = h->children && per > 0 ? HPSYS_CHILD_INTERPOLATED : HPSYS_CHILD_NONE;
    p->ren_child_nbr = per < 1 ? 1 : per;
    p->child_nbr = (int)lround(p->ren_child_nbr * fmax(0.0, fmin(1.0, h->display_fraction)));
    if (p->child_nbr < 1) p->child_nbr = 1;
    p->ren_step = (int)lround(log2(h->segments_render > 0 ? h->segments_render : 1));
    p->draw_step = (int)lround(log2(h->segments_view > 0 ? h->segments_view : 1));
    if ((1 << p->ren_step) != h->segments_render || (1 << p->draw_step) != h->segments_view) (*approx)++;
    p->seed = h->seed;
    p->rad_scale = 2.0f * (h->radius_root > 0.0f ? h->radius_root : 0.005f);
    p->rad_root = 1.0f;
    p->rad_tip = h->radius_root > 0.0f ? h->radius_tip / h->radius_root : 0.0f;
    p->shape = 0.0f; // Cycles' shape 0 is the linear taper Tlender draws
    p->flag = HPSYS_TRAND;
    for (int i = 0; i < h->mod_count; i++) {
        const HairMod* md = &h->mods[i];
        if (!md->show_render) continue;
        switch (md->type) {
        case HMOD_CLUMP: // Tlender's profile t^shape; Blender's 1 + 9 x clumppow (>= 1) or 1 + clumppow
            p->clumpfac = md->p[0];
            p->clumppow = md->p[1] >= 1.0f ? (md->p[1] - 1.0f) / 9.0f : md->p[1] - 1.0f;
            if (md->p[2] != 0.0f) (*approx)++;
            break;
        case HMOD_CURL:
            p->kink = HPSYS_KINK_CURL, p->kink_amp = md->p[0], p->kink_freq = md->p[1];
            (*approx)++;
            break;
        case HMOD_NOISE:
            p->rough1 = md->p[0], p->rough1_size = md->p[1] > 0.0f ? 1.0f / md->p[1] : 1.0f;
            (*approx)++;
            break;
        case HMOD_FRIZZ:
            p->rough2 = md->p[0], p->rough2_size = 1.0f / (md->p[1] > 0.0f ? md->p[1] : 1.0f);
            (*approx)++;
            break;
        default: (*approx)++; break; // length, braid, trim: no Blender child setting
        }
    }
    if (h->density_group[0]) snprintf(p->vgroup[HPSYS_VG_DENSITY], sizeof p->vgroup[0], "%s", h->density_group);
    if (h->density_image[0] || h->min_dist > 0.0f) (*approx)++;
    return p;
}

// The legacy face and its weights for a guide's root (its Tlender triangle in a polygon of <= 4 sides, else the fan
// triangle that holds it)
static bool guide_face(const Mesh* m, const HairTessFace* tf, const uint32_t* poly_tf, const HairGuides* g, uint32_t c,
                       int* num, float fuv[4]) {
    uint32_t t = g->tri[c];
    if (t >= m->tri_count) return false;
    uint32_t f = m->tri_face[t];
    vec3 root = g->pts[g->start[c]];
    float best = INFINITY;
    for (uint32_t k = poly_tf[f]; k < poly_tf[f + 1]; k++) {
        const HairTessFace* x = &tf[k];
        // barycentric weights of the root in the triangle (v0, v1, v2) and, for a quad, (v0, v2, v3)
        int tris = x->nv == 4 ? 2 : 1;
        for (int q = 0; q < tris; q++) {
            int ia = 0, ib = q ? 2 : 1, ic = q ? 3 : 2;
            vec3 a = m->co[x->v[ia]], b = m->co[x->v[ib]], cc = m->co[x->v[ic]];
            vec3 e1 = v3_sub(b, a), e2 = v3_sub(cc, a), d = v3_sub(root, a);
            float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), dp1 = v3_dot(d, e1), dp2 = v3_dot(d, e2);
            float den = d11 * d22 - d12 * d12;
            if (den == 0.0f) continue;
            float u = (d22 * dp1 - d12 * dp2) / den, v = (d11 * dp2 - d12 * dp1) / den;
            float out = fmaxf(0.0f, -u) + fmaxf(0.0f, -v) + fmaxf(0.0f, u + v - 1.0f);
            if (out < best) {
                best = out;
                *num = (int)k;
                fuv[0] = fuv[1] = fuv[2] = fuv[3] = 0.0f;
                fuv[ia] = 1.0f - u - v, fuv[ib] = u, fuv[ic] = v;
            }
        }
    }
    return best < INFINITY;
}

void exp_write_hair_systems(Exp* e, BwRef ob, int index) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    const Object* so = &s->objects[index];
    if (so->type != OBJ_MESH || so->mesh < 0 || !bw_has_struct(w, "ParticleSystem")) return;
    const Mesh* m = &s->meshes[so->mesh];
    uint32_t ntf = 0;
    HairTessFace* tf = NULL;
    uint32_t* poly_tf = NULL;
    int n_sys = 0;
    for (int hi = 0; hi < s->object_count; hi++) {
        const Object* ho = &s->objects[hi];
        if (ho->type != OBJ_HAIR) continue;
        const Hair* h = object_hair_c(s, ho);
        if (!h || h->kind != HAIR_STRANDS || surface_index(s, h) != index || h->guides.count == 0) continue;
        if (!tf) {
            tf = hair_tessfaces(m, &ntf);
            poly_tf = calloc((size_t)m->face_count + 2, sizeof *poly_tf);
            if (!tf || !poly_tf) break;
            for (uint32_t k = 0; k < ntf; k++) poly_tf[tf[k].face + 1]++;
            for (uint32_t f = 0; f < m->face_count; f++) poly_tf[f + 1] += poly_tf[f];
        }
        int approx = 0;
        bool own = h->psys && hair_psys_active(h) && h->psys->parent_count == h->guides.count;
        HairPsys* p = own ? hair_psys_copy(h->psys) : psys_from_hair(h, m, &approx);
        if (!p) continue;
        // the particles: one per guide attached to the surface
        const HairGuides* g = &h->guides;
        int* num = malloc(sizeof *num * g->count);
        float (*fuv)[4] = malloc(sizeof *fuv * g->count);
        uint32_t np = 0;
        for (uint32_t c = 0; num && fuv && c < g->count; c++) {
            if (own && p->pa[c].num >= 0 && (uint32_t)p->pa[c].num < ntf) {
                num[c] = p->pa[c].num;
                memcpy(fuv[c], p->pa[c].fuv, sizeof fuv[c]);
            } else if (!guide_face(m, tf, poly_tf, g, c, &num[c], fuv[c])) {
                num[c] = -1;
                approx++;
                continue;
            }
            np++;
        }
        int group = bw_group(w);
        // ParticleSettings (its own ID)
        BwRef part = bw_new_id(w, ID_PA, "ParticleSettings");
        if (!bw_ok(part) || !num || !fuv || !np) {
            free(num), free(fuv), hair_psys_free(p);
            continue;
        }
        bw_set_group(w, part);
        bw_set_id_name(part, "PA", ho->name);
        bw_set_i(bw_member(part, "id"), "us", 1);
        for (size_t k = 0; k < sizeof k_part_defaults / sizeof k_part_defaults[0]; k++)
            bw_set_f(part, k_part_defaults[k].name, k_part_defaults[k].v);
        BwRef ew = bw_new(w, "EffectorWeights", 1);
        if (bw_ok(ew)) {
            float wt[14];
            for (int k = 0; k < 14; k++) wt[k] = 1.0f;
            bw_set_fv(ew, "weight", wt, 14);
            bw_set_f(ew, "global_gravity", 1.0f);
            bw_set_ptr(part, "effector_weights", 0, ew.addr);
        }
        int flag = XF_EDISTR | ((p->flag & HPSYS_TRAND) ? XF_TRAND : 0) | ((p->flag & HPSYS_BSPLINE) ? XF_HAIR_BSPLINE : 0) |
                   ((p->flag & HPSYS_LONG_HAIR) ? XF_CHILD_LONG_HAIR : 0);
        bw_set_i(part, "flag", flag);
        bw_set_i(part, "draw", (p->flag & HPSYS_DRAW_PARENT) ? XD_PARENT : 0);
        bw_set_i(part, "child_flag", ((p->flag & HPSYS_CLUMP_NOISE) ? XC_CLUMP_NOISE : 0) | ((p->flag & HPSYS_CLUMP_CURVE) ? XC_CLUMP_CURVE : 0) |
                                         ((p->flag & HPSYS_ROUGH_CURVE) ? XC_ROUGH_CURVE : 0) | ((p->flag & HPSYS_TWIST_CURVE) ? XC_TWIST_CURVE : 0));
        bw_set_i(part, "shape_flag", (p->flag & HPSYS_CLOSE_TIP) ? XS_CLOSE_TIP : 0);
        bw_set_i(part, "totpart", (int)np);
        bw_set_i(part, "hair_step", g->count ? (int)(g->start[1] - g->start[0]) - 1 : 5);
        bw_set_i(part, "childtype", p->childtype == HPSYS_CHILD_SIMPLE ? 1 : p->childtype == HPSYS_CHILD_INTERPOLATED ? 2 : 0);
        bw_set_i(part, "child_nbr|child_percent", p->child_nbr);
        bw_set_i(part, "ren_child_nbr|rendered_child_count", p->ren_child_nbr);
        bw_set_i(part, "draw_step", p->draw_step);
        bw_set_i(part, "ren_step", p->ren_step);
        bw_set_i(part, "kink", p->kink);
        bw_set_i(part, "kink_axis", p->kink_axis);
        bw_set_i(part, "kink_extra_steps", p->kink_extra_steps);
        struct { const char* n; float v; } fl[] = {
            { "childrad", p->childrad }, { "childflat", p->childflat }, { "clumpfac", p->clumpfac }, { "clumppow", p->clumppow },
            { "clump_noise_size", p->clump_noise_size }, { "rough1", p->rough1 }, { "rough1_size", p->rough1_size },
            { "rough2", p->rough2 }, { "rough2_size", p->rough2_size }, { "rough2_thres", p->rough2_thres },
            { "rough_end", p->rough_end }, { "rough_end_shape", p->rough_end_shape }, { "kink_amp", p->kink_amp },
            { "kink_amp_clump", p->kink_amp_clump }, { "kink_freq", p->kink_freq }, { "kink_shape", p->kink_shape },
            { "kink_flat", p->kink_flat }, { "kink_amp_random", p->kink_amp_random }, { "kink_axis_random", p->kink_axis_random },
            { "twist", p->twist }, { "clength", p->clength }, { "clength_thres", p->clength_thres },
            { "randlength", p->randlength }, { "parting_fac", p->parting_fac }, { "parting_min", p->parting_min },
            { "parting_max", p->parting_max }, { "parents", p->parents }, { "path_start", p->path_start },
            { "path_end", p->path_end }, { "rad_root", p->rad_root }, { "rad_tip", p->rad_tip }, { "rad_scale", p->rad_scale },
            { "shape", p->shape },
        };
        for (size_t k = 0; k < sizeof fl / sizeof fl[0]; k++) bw_set_f(part, fl[k].n, fl[k].v);
        // the hair length Blender would grow new strands with (the guides' mean)
        double len = 0.0;
        for (uint32_t c = 0; c < g->count; c++) len += guides_length(g, c);
        bw_set_f(part, "normfac", g->count ? len / g->count : 0.1);
        set_curve(e, part, "clumpcurve", &p->clumpcurve);
        set_curve(e, part, "roughcurve", &p->roughcurve);
        set_curve(e, part, "twistcurve", &p->twistcurve);
        // the strands' material: the surface's slot holding the hair's material
        int hm = ho->slot_count > 0 ? ho->mat_slots[0] : -1, omat = 1;
        for (int k = 0; k < so->slot_count && hm >= 0; k++)
            if (so->mat_slots[k] == hm) omat = k + 1;
        if (hm >= 0 && (omat > so->slot_count || so->slot_count == 0 || so->mat_slots[omat - 1] != hm)) approx++;
        bw_set_i(part, "omat", omat);
        bw_set_group_index(w, group);
        // ParticleSystem and its particles (data of the object)
        BwRef ps = bw_new(w, "ParticleSystem", 1);
        BwRef pa = bw_new(w, "ParticleData", np);
        if (!bw_ok(ps) || !bw_ok(pa)) {
            free(num), free(fuv), hair_psys_free(p);
            continue;
        }
        bw_set_str(ps, "name", ho->name);
        bw_set_ptr(ps, "part", 0, part.addr);
        bw_set_ptr(ps, "particles", 0, pa.addr);
        bw_set_i(ps, "seed", p->seed);
        bw_set_i(ps, "child_seed", p->child_seed);
        bw_set_i(ps, "flag", XPSYS_CURRENT | XPSYS_HAIR_UPDATED | XPSYS_HAIR_DONE | XPSYS_EDITED);
        bw_set_i(ps, "totpart", (int)np);
        float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        bw_set_fv(ps, "imat", ident, 16);
        bw_set_f(ps, "cfra", 1.0f);
        for (int k = 0; k < HPSYS_VG_COUNT; k++) {
            int vg = 0;
            for (int q = 0; q < m->vgroup_count && p->vgroup[k][0]; q++)
                if (strcmp(m->vgroups[q].name, p->vgroup[k]) == 0) vg = q + 1;
            bw_set_num(ps, "vgroup", k, vg);
        }
        bw_set_i(ps, "vg_neg", p->vg_neg);
        BwRef pc = bw_new(w, "PointCache", 1);
        if (bw_ok(pc)) {
            bw_set_i(pc, "flag", 16386); // as Blender writes a hair system's
            bw_set_i(pc, "step", 1);
            bw_set_i(pc, "startframe", 1);
            bw_set_i(pc, "endframe", 250);
            bw_set_i(pc, "index", -1);
            bw_list_append(ps, "ptcaches", pc);
            bw_set_ptr(ps, "pointcache", 0, pc.addr);
        }
        uint32_t k = 0;
        for (uint32_t c = 0; c < g->count; c++) {
            if (num[c] < 0) continue;
            BwRef x = bw_elem(pa, k++);
            uint32_t a = g->start[c], nk = g->start[c + 1] - a;
            BwRef keys = bw_new(w, "HairKey", nk);
            if (!bw_ok(keys)) continue;
            mat4 fr = hair_psys_frame(m, &tf[num[c]], fuv[c]), inv;
            if (!mat4_inverse(fr, &inv)) inv = mat4_identity();
            const float* kt = own && p->key_time && p->key_time_count == g->pt_count ? p->key_time + a : NULL;
            for (uint32_t q = 0; q < nk; q++) {
                BwRef hk = bw_elem(keys, q);
                vec3 hc = mat4_mul_point(inv, g->pts[a + q]);
                bw_set_fv(hk, "co", &hc.x, 3);
                bw_set_f(hk, "time", kt ? kt[q] : (nk > 1 ? 100.0 * q / (nk - 1) : 0.0));
                bw_set_f(hk, "weight", nk > 1 ? 1.0 - (double)q / (nk - 1) : 1.0);
                bw_set_i(hk, "editflag", 8);
                vec3 wc = g->pts[a + q];
                bw_set_fv(hk, "world_co", &wc.x, 3);
            }
            bw_set_ptr(x, "hair", 0, keys.addr);
            bw_set_i(x, "totkey", (int)nk);
            bw_set_i(x, "num", num[c]);
            bw_set_i(x, "num_dmcache", -1);
            bw_set_fv(x, "fuv", fuv[c], 4);
            bw_set_f(x, "foffset", own ? p->pa[c].foffset : 0.0f);
            bw_set_f(x, "lifetime", 100.0f);
            bw_set_f(x, "dietime", 100.0f);
            bw_set_f(x, "size", 0.05f);
            bw_set_i(x, "alive", 1);
        }
        bw_list_append(ob, "particlesystem", ps);
        // the modifier (last of the stack)
        BwRef md = exp_modifier_new(e, "ParticleSystemModifierData", 19, ho->name, MODF_VIEWPORT | MODF_RENDER | MODF_EXPANDED,
                                    0x3a1f00 + index * 13 + n_sys);
        if (bw_ok(md)) {
            bw_set_ptr(md, "psys", 0, ps.addr);
            bw_set_i(md, "flag", 3);
            bw_set_i(bw_member(md, "modifier"), "mode", (ho->visible && !ho->hide ? 1 : 0) | (ho->hide_render ? 0 : 2));
            bw_list_append(ob, "modifiers", md);
        }
        n_sys++;
        e->hair_systems++;
        if (approx) e->approx_hair++;
        free(num), free(fuv);
        hair_psys_free(p);
    }
    free(tf);
    free(poly_tf);
}

void exp_hair_report(Exp* e) {
    if (e->approx_hair)
        exp_warn(e, TR("%d hairs do Tlender exportados como partículas Hair com os ajustes aproximados (filhos, modificadores de hair ou material)."),
                 e->approx_hair);
    e->rep->hair_systems = e->hair_systems;
}
