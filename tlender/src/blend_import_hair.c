// Hair and particles of a .blend (blend_import_internal.h): Blender's Curves objects (the new hair, 3.3+: guide curves
// on a surface mesh, with the procedural hair assets' geometry nodes groups on top) and the legacy particle systems
// (Hair: parent strands with their keys, children, clump, kink, roughness; Emitter: the settings of a Tlender particle
// system). Called once every object exists (bi_hair_and_particles), so surfaces, instanced objects and parents resolve.
//
// Legacy hair keys live in "hair space": each parent's frame on the emitter face it grows from (Blender's
// psys_mat_hair_to_object: the face's normal as z, its first edge as y, the root, interpolated by the particle's fuv on
// the legacy tessellated face, as the translation). The tessellated faces are rebuilt here as BKE_mesh_tessface_calc
// makes them for triangles and quads (with test_index_face's rotation away from vertex 0); n-gons are fanned (Blender's
// polyfill may differ: counted as approximated).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "hair.h"
#include "hair_bnodes.h"
#include "hair_psys.h"
#include "mesh_attr.h"
#include "nodes.h"
#include "modifier.h"
#include "modifier_types.h"
#include "particles.h"
#include "platform.h"
#include "scene.h"

enum { PART_EMITTER = 0, PART_HAIR = 2 };
enum { PART_CHILD_NONE = 0, PART_CHILD_PARTICLES = 1, PART_CHILD_FACES = 2 };
enum { PART_KINK_NO = 0, PART_KINK_CURL = 1, PART_KINK_RADIAL = 2, PART_KINK_WAVE = 3, PART_KINK_BRAID = 4,
       PART_KINK_SPIRAL = 5 };
// ParticleSettings.ren_as
enum { PART_DRAW_NOT = 0, PART_DRAW_DOT = 1, PART_DRAW_CIRC = 2, PART_DRAW_CROSS = 3, PART_DRAW_AXIS = 4,
       PART_DRAW_LINE = 5, PART_DRAW_PATH = 6, PART_DRAW_OB = 7, PART_DRAW_GR = 8, PART_DRAW_BB = 9, PART_DRAW_REND = 10 };
// ParticleSettings.flag
enum { PART_TRAND = 1 << 7, PART_EDISTR = 1 << 8, PART_ROTATIONS = 1 << 9, PART_DIE_ON_COL = 1 << 12 };
// ParticleSettings.draw
enum { PART_DRAW_ROTATE_OB = 1 << 3, PART_DRAW_NO_SCALE_OB = 1 << 14 };
// eModifierType
enum { BMOD_PARTICLESYSTEM = 19, BMOD_NODES_H = 57 };
#define DMCACHE_NOTFOUND -1

// --- Attributes of a CurvesGeometry ---------------------------------------------------------------------------------
enum { CAT_FLOAT = 5, CAT_FLOAT2 = 6, CAT_FLOAT3 = 7 };   // AttrType (5.x) numbering
enum { CDOM_POINT = 0, CDOM_CURVE = 4 };                 // AttrDomain numbering
enum { CCD_PROP_FLOAT = 10, CCD_PROP_FLOAT3 = 48, CCD_PROP_FLOAT2 = 49 };

typedef struct CAttr {
    char name[68];
    int kind, domain;
    const uint8_t* data;
    size_t avail;
    bool single;
} CAttr;

static int cd_kind(int t) {
    return t == CCD_PROP_FLOAT ? CAT_FLOAT : t == CCD_PROP_FLOAT2 ? CAT_FLOAT2 : t == CCD_PROP_FLOAT3 ? CAT_FLOAT3 : -1;
}

static int curves_attrs(BlendRef geo, CAttr* a, int cap) {
    int n = 0;
    BlendRef as = blend_member(geo, "attribute_storage");
    int na = blend_int(as, "dna_attributes_num", 0);
    for (int k = 0; k < na && n < cap; k++) {
        BlendRef at = blend_deref_index(as, "dna_attributes", (size_t)k);
        if (!blend_ok(at)) continue;
        CAttr* x = &a[n];
        memset(x, 0, sizeof *x);
        blend_str(at, "name", x->name, sizeof x->name);
        x->kind = blend_int(at, "data_type", -1);
        x->domain = blend_int(at, "domain", -1);
        int storage = blend_int(at, "storage_type", 0);
        BlendRef h = blend_ref_addr_in(at, blend_ptr(at, "data", 0), storage == 1 ? "AttributeSingle" : "AttributeArray");
        x->data = blend_ptr_data(h, "data", &x->avail);
        x->single = storage == 1 || blend_int(h, "is_single", 0) != 0;
        if (x->data) n++;
    }
    const char* doms[2] = { "point_data", "curve_data" };
    for (int d = 0; d < 2; d++) {
        BlendRef cd = blend_member(geo, doms[d]);
        int nl = blend_int(cd, "totlayer", 0);
        for (int k = 0; k < nl && k < 4096 && n < cap; k++) {
            BlendRef layer = blend_deref_index(cd, "layers", (size_t)k);
            if (!blend_ok(layer)) continue;
            CAttr* x = &a[n];
            memset(x, 0, sizeof *x);
            blend_str(layer, "name", x->name, sizeof x->name);
            x->kind = cd_kind(blend_int(layer, "type", -1));
            x->domain = d ? CDOM_CURVE : CDOM_POINT;
            x->data = blend_ptr_data(layer, "data", &x->avail);
            if (x->data && x->kind >= 0) n++;
        }
    }
    return n;
}

static const CAttr* curves_attr(const CAttr* a, int n, const char* name, int domain, int kind) {
    for (int i = 0; i < n; i++)
        if (a[i].domain == domain && a[i].kind == kind && strcmp(a[i].name, name) == 0) return &a[i];
    return NULL;
}

static float attr_f(const BlendFile* f, const CAttr* x, size_t i, int comp, int ncomp) {
    size_t at = x->single ? (size_t)comp * 4 : (i * (size_t)ncomp + (size_t)comp) * 4;
    if (at + 4 > x->avail) return 0.0f;
    return blend_read_f32(f, x->data + at);
}

// A float attribute on the points of the surface's Blender mesh (4.x vert_data, 5.x attribute_storage) copied to the
// Tlender mesh as a float point attribute (what a hair node group's Density Mask reads); vertex groups are already there.
static void import_mask_attr(Ctx* c, int surface, const char* name) {
    Mesh* m = &c->s->meshes[c->s->objects[surface].mesh];
    if (mesh_attr_find(m, name)) return;
    for (int g = 0; g < m->vgroup_count; g++)
        if (strcmp(m->vgroups[g].name, name) == 0) return;
    BlendRef me = blend_null();
    for (int i = 0; i < c->ob_count; i++)
        if (c->obs[i].tl == surface) me = blend_deref(c->obs[i].ob, "data");
    if (!blend_ok(me)) return;
    CAttr at[64];
    int na = 0;
    BlendRef as = blend_member(me, "attribute_storage");
    int nd = blend_int(as, "dna_attributes_num", 0);
    for (int k = 0; k < nd && na < 64; k++) {
        BlendRef a = blend_deref_index(as, "dna_attributes", (size_t)k);
        if (!blend_ok(a)) continue;
        CAttr* x = &at[na];
        memset(x, 0, sizeof *x);
        blend_str(a, "name", x->name, sizeof x->name);
        x->kind = blend_int(a, "data_type", -1);
        x->domain = blend_int(a, "domain", -1);
        int storage = blend_int(a, "storage_type", 0);
        BlendRef h = blend_ref_addr_in(a, blend_ptr(a, "data", 0), storage == 1 ? "AttributeSingle" : "AttributeArray");
        x->data = blend_ptr_data(h, "data", &x->avail);
        x->single = storage == 1;
        if (x->data) na++;
    }
    BlendRef vd = blend_member(me, "vert_data|vdata");
    int nl = blend_int(vd, "totlayer", 0);
    for (int k = 0; k < nl && k < 4096 && na < 64; k++) {
        BlendRef layer = blend_deref_index(vd, "layers", (size_t)k);
        if (!blend_ok(layer)) continue;
        CAttr* x = &at[na];
        memset(x, 0, sizeof *x);
        blend_str(layer, "name", x->name, sizeof x->name);
        x->kind = cd_kind(blend_int(layer, "type", -1));
        x->domain = CDOM_POINT;
        x->data = blend_ptr_data(layer, "data", &x->avail);
        if (x->data && x->kind >= 0) na++;
    }
    const CAttr* x = curves_attr(at, na, name, CDOM_POINT, CAT_FLOAT);
    if (!x) return;
    float* d = mesh_attr_ensure(m, name, MESH_ATTR_POINT, 1, false);
    if (!d) return;
    for (uint32_t v = 0; v < m->vert_count; v++) d[v] = attr_f(c->f, x, v, 0, 1);
    mesh_attr_changed(m, name);
}

// --- Geometry nodes inputs by name ------------------------------------------------------------------------------------

// The identifier of a node group's input socket by its name (4.0+: the interface tree; before: the inputs list).
static bool group_input_id(BlendRef group, const char* name, char* out, size_t cap) {
    BlendRef iface = blend_member(group, "tree_interface");
    if (blend_ok(iface)) {
        // a stack of panels (the root first): their items, sockets compared by name
        BlendRef stack[16];
        int top = 0;
        stack[top++] = blend_member(iface, "root_panel");
        while (top > 0) {
            BlendRef panel = stack[--top];
            int ni = blend_int(panel, "items_num", 0);
            size_t avail = 0;
            const uint8_t* arr = blend_ptr_data(panel, "items_array", &avail); // an array of item pointers
            int ps = panel.f->ptr_size;
            for (int k = 0; k < ni && k < 1024 && arr && (size_t)(k + 1) * (size_t)ps <= avail; k++) {
                uint64_t ip = blend_read_ptr(panel.f, arr + (size_t)k * (size_t)ps);
                BlendRef it = blend_ref_addr_in(panel, ip, "bNodeTreeInterfaceItem");
                if (!blend_ok(it)) continue;
                int type = blend_int(it, "item_type", -1);
                if (type == 0) { // NODE_INTERFACE_PANEL (sockets are 1)
                    BlendRef pr = blend_ref_addr_in(panel, ip, "bNodeTreeInterfacePanel");
                    if (blend_ok(pr) && top < 16) stack[top++] = pr;
                    continue;
                }
                BlendRef so = blend_ref_addr_in(panel, ip, "bNodeTreeInterfaceSocket");
                if (!blend_ok(so)) continue;
                size_t avail = 0;
                const uint8_t* nm = blend_ptr_data(so, "name", &avail);
                if (!nm || strnlen((const char*)nm, avail) >= avail || strcmp((const char*)nm, name) != 0) continue;
                const uint8_t* id = blend_ptr_data(so, "identifier", &avail);
                if (!id) continue;
                snprintf(out, cap, "%.*s", (int)strnlen((const char*)id, avail), (const char*)id);
                return true;
            }
        }
        return false;
    }
    for (BlendRef s = blend_list_first(group, "inputs"); blend_ok(s); s = blend_list_next(s)) {
        char n[68];
        if (strcmp(blend_str(s, "name", n, sizeof n), name) != 0) continue;
        blend_str(s, "identifier", out, cap);
        return true;
    }
    return false;
}

typedef struct GnMod {
    BlendRef group, props;
    char group_name[68];
} GnMod;

static double gn_num(const GnMod* g, const char* name, double def) {
    char id[68];
    bool found = group_input_id(g->group, name, id, sizeof id);
    if (!found) return def;
    return bi_idprop_number(bi_idprop_child(g->props, id), def);
}

// A field input set to read an attribute (the modifier's "<id>_use_attribute" and "<id>_attribute_name"): its name
static bool gn_attr(const GnMod* g, const char* name, char* out, size_t cap) {
    char id[68], key[96];
    if (!group_input_id(g->group, name, id, sizeof id)) return false;
    snprintf(key, sizeof key, "%s_use_attribute", id);
    if (bi_idprop_number(bi_idprop_child(g->props, key), 0.0) == 0.0) return false;
    snprintf(key, sizeof key, "%s_attribute_name", id);
    BlendRef p = bi_idprop_child(g->props, key);
    if (!blend_ok(p) || blend_int(p, "type", -1) != 0) return false; // IDP_STRING
    size_t avail = 0;
    const uint8_t* s = blend_ptr_data(blend_member(p, "data"), "pointer", &avail);
    if (!s || !avail) return false;
    snprintf(out, cap, "%.*s", (int)strnlen((const char*)s, avail), (const char*)s);
    return out[0] != '\0';
}

// The group's distribution: 4.x "Poisson Disk Distribution" (on by default), 5.x the "Distribution Method" menu
static bool gn_poisson(const GnMod* g) {
    char id[68];
    if (group_input_id(g->group, "Poisson Disk Distribution", id, sizeof id)) return gn_num(g, "Poisson Disk Distribution", 1.0) != 0.0;
    return gn_num(g, "Distribution Method", 0.0) == 1.0;
}

// The node group's name without a ".001" suffix
static bool gn_is(const GnMod* g, const char* name) {
    size_t n = strlen(name);
    return strncmp(g->group_name, name, n) == 0 && (g->group_name[n] == '\0' || g->group_name[n] == '.');
}

// --- The hair of a Curves object ------------------------------------------------------------------------------------

static Hair* make_hair(Ctx* c, int ti, int surface) {
    int hi = scene_alloc_hair(c->s);
    if (hi < 0) return NULL;
    Hair* h = &c->s->hairs[hi];
    Object* t = &c->s->objects[ti];
    snprintf(h->surface, sizeof h->surface, "%s", c->s->objects[surface].name);
    t->type = OBJ_HAIR;
    t->hair = hi;
    t->empty_size = 1.0f;
    // a child of the surface without an inverse: its space is the surface's (where the guides live)
    t->parent = -1;
    scene_set_parent(c->s, ti, surface, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
    t = &c->s->objects[ti];
    t->loc = v3(0, 0, 0), t->rot = v3(0, 0, 0), t->scale = v3(1, 1, 1);
    t->parent_inv = mat4_identity();
    return h;
}

static float mat_scale(mat4 m) {
    return (v3_len(v3(m.m[0], m.m[1], m.m[2])) + v3_len(v3(m.m[4], m.m[5], m.m[6])) + v3_len(v3(m.m[8], m.m[9], m.m[10]))) / 3.0f;
}

// Appends guide curve pts[0..n) (surface space) attached at its root's closest point.
// A damaged file's NaN or infinite key: the strand is left out (the callers see no new guide).
static void add_guide(Hair* h, const Mesh* m, const vec3* pts, uint32_t n) {
    for (uint32_t k = 0; k < n; k++)
        if (!isfinite(pts[k].x) || !isfinite(pts[k].y) || !isfinite(pts[k].z)) return;
    uint32_t tri = UINT32_MAX;
    float bary[2] = { 0, 0 }, uv[2] = { 0, 0 };
    if (hair_closest_on_mesh(m, pts[0], &tri, bary)) {
        vec3 nrm;
        hair_surface_point(m, tri, bary, &nrm, uv);
    }
    guides_add(&h->guides, pts, n, tri, bary, uv);
}

// The hair node groups after which the strands are no longer the group's own (Tlender's modifiers approximate them)
static bool shape_group(const GnMod* g) {
    static const char* const keep[] = { "Interpolate Hair Curves", "Generate Hair Curves", "Set Hair Curve Profile",
                                        "Surface Deform", "Attach Hair Curves to Surface" };
    for (size_t k = 0; k < sizeof keep / sizeof keep[0]; k++)
        if (gn_is(g, keep[k])) return false;
    return true;
}

static void curves_modifiers(Ctx* c, ObInfo* o, Hair* h, const Mesh* m, float scale, mat4 to_surface) {
    BlendImport* imp = c->imp;
    const BlendStruct* st = blend_struct_by_name(c->f, "NodesModifierData");
    int shapes = 0;
    for (BlendRef mr = blend_list_first(o->ob, "modifiers"); blend_ok(mr); mr = blend_list_next(mr)) {
        BlendRef md = blend_has(mr, "type") ? mr : blend_member(mr, "modifier");
        if (blend_int(md, "type", 0) != BMOD_NODES_H || !st || !(blend_int(md, "mode", 1) & 1)) continue;
        BlendRef nm = { c->f, st, mr.p, mr.block };
        GnMod g;
        memset(&g, 0, sizeof g);
        g.group = blend_deref(nm, "node_group");
        if (blend_ok(g.group)) bi_id_name(g.group, g.group_name, sizeof g.group_name);
        shapes += shape_group(&g);
    }
    for (BlendRef mr = blend_list_first(o->ob, "modifiers"); blend_ok(mr); mr = blend_list_next(mr)) {
        BlendRef md = blend_has(mr, "type") ? mr : blend_member(mr, "modifier");
        int type = blend_int(md, "type", 0);
        if (!(blend_int(md, "mode", 1) & 1)) continue; // off in the viewport
        if (type != BMOD_NODES_H || !st) {
            imp->ignored_modifiers++;
            continue;
        }
        BlendRef nm = { c->f, st, mr.p, mr.block };
        GnMod g;
        memset(&g, 0, sizeof g);
        g.group = blend_deref(nm, "node_group");
        g.props = blend_deref(blend_member(nm, "settings"), "properties");
        if (blend_ok(g.group)) bi_id_name(g.group, g.group_name, sizeof g.group_name);
        HairMod* hm = NULL;
        bool exact_group = (gn_is(&g, "Interpolate Hair Curves") || gn_is(&g, "Generate Hair Curves")) && !h->bnodes;
        if (exact_group && shapes) {
            bi_lost(imp, "hair-approx", c->s->objects[o->tl].name, "%s com %d grupos de hair depois (Clump, Frizz...): "
                    "filhos e modificadores do Tlender", g.group_name, shapes);
        } else if (exact_group) { // Blender's own strands (hair_bnodes.h)
            HairBNodes* b = hair_bnodes_new();
            if (b) {
                b->kind = gn_is(&g, "Generate Hair Curves") ? HBN_GENERATE : HBN_INTERPOLATE;
                b->poisson = gn_poisson(&g);
                b->density = (float)gn_num(&g, "Density", 10.0);
                b->density_mask = (float)gn_num(&g, "Density Mask", 1.0);
                if (gn_attr(&g, "Density Mask", b->mask_attr, sizeof b->mask_attr)) {
                    int si = hair_surface_object(c->s, h);
                    if (si >= 0) import_mask_attr(c, si, b->mask_attr);
                }
                b->viewport_amount = (float)gn_num(&g, "Viewport Amount", 1.0);
                b->seed = (int)gn_num(&g, "Seed", 0.0);
                b->guides_k = (int)gn_num(&g, "Interpolation Guides", 4.0);
                b->part_islands = gn_num(&g, "Part by Mesh Islands", 1.0) != 0.0;
                b->follow_normal = gn_num(&g, "Follow Surface Normal", 0.0) != 0.0;
                b->distance_to_guides = (float)gn_num(&g, "Distance to Guides", 0.0);
                b->hair_length = (float)gn_num(&g, "Hair Length", 1.0);
                b->control_points = (int)gn_num(&g, "Control Points", 12.0);
                memcpy(b->to_surface, to_surface.m, sizeof b->to_surface);
                char sid[68]; // 5.3: no Surface object input (the curves' surface, Object Info Relative) or a Surface Source
                b->surface_relative = !group_input_id(g.group, "Surface", sid, sizeof sid) ||
                                      group_input_id(g.group, "Surface Source", sid, sizeof sid);
                h->bnodes = b;
                char tex[68];
                if (group_input_id(g.group, "Mask Texture", tex, sizeof tex) &&
                    blend_ok(blend_deref(bi_idprop_child(g.props, tex), "data")))
                    bi_lost(imp, "hair-approx", c->s->objects[o->tl].name, "%s: Mask Texture não aplicada", g.group_name);
                if (gn_num(&g, "Surface Rest Position", 0.0) != 0.0)
                    bi_lost(imp, "hair-approx", c->s->objects[o->tl].name, "%s: Surface Rest Position (a superfície em "
                            "repouso do Tlender)", g.group_name);
            }
        }
        if (gn_is(&g, "Interpolate Hair Curves")) {
            h->children = true;
            double dens = gn_num(&g, "Density", -1.0);
            if (dens >= 0.0) {
                h->dist_mode = HAIR_DIST_DENSITY;
                h->density = (float)dens / (scale * scale);
            }
            h->display_fraction = (float)gn_num(&g, "Viewport Amount", 1.0);
            h->seed = (int)gn_num(&g, "Seed", 0.0);
            int k = (int)gn_num(&g, "Interpolation Guides", HAIR_GUIDE_K);
            if (k != HAIR_GUIDE_K && !h->bnodes) imp->approx_modifiers++; // Tlender interpolates HAIR_GUIDE_K guides
        } else if (gn_is(&g, "Generate Hair Curves")) {
            double len = gn_num(&g, "Length", 0.1) * scale;
            int pts = (int)gn_num(&g, "Control Points", 8.0);
            double dens = gn_num(&g, "Density", 0.0);
            double area = 0.0;
            for (uint32_t t = 0; t < m->tri_count; t++) {
                vec3 a = m->co[m->loops[m->rindices[3 * t]]], b = m->co[m->loops[m->rindices[3 * t + 1]]],
                     cc = m->co[m->loops[m->rindices[3 * t + 2]]];
                area += 0.5 * v3_len(v3_cross(v3_sub(b, a), v3_sub(cc, a)));
            }
            int n = (int)gn_num(&g, "Amount", dens > 0.0 ? dens * area : 1000.0);
            if (n > 20000) n = 20000; // guides; the rest are children
            hair_grow_guides(h, m, n, (float)len, pts < 2 ? 2 : pts, -1.0f, 0.0f, (uint32_t)gn_num(&g, "Seed", 0.0));
            if (h->bnodes) h->bnodes->guide_count = h->guides.count; // the strands are the group's; these guides to sculpt
            else imp->approx_modifiers++;
        } else if (gn_is(&g, "Clump Hair Curves")) {
            if ((hm = hair_add_mod(h, HMOD_CLUMP))) {
                hm->p[0] = (float)gn_num(&g, "Factor", hm->p[0]);
                hm->p[1] = (float)gn_num(&g, "Shape", hm->p[1]);
                hm->p[2] = (float)gn_num(&g, "Tip Spread", hm->p[2]) / (scale > 0 ? scale : 1);
            }
        } else if (gn_is(&g, "Frizz Hair Curves")) {
            if ((hm = hair_add_mod(h, HMOD_FRIZZ))) {
                hm->p[0] = (float)(gn_num(&g, "Factor", hm->p[0] / 0.1) * 0.1) * scale;
                hm->p[1] = (float)gn_num(&g, "Frequency", hm->p[1]);
                hm->p[2] = (float)gn_num(&g, "Shape", hm->p[2]);
            }
        } else if (gn_is(&g, "Curl Hair Curves")) {
            if ((hm = hair_add_mod(h, HMOD_CURL))) {
                hm->p[0] = (float)gn_num(&g, "Radius", hm->p[0]) * scale;
                hm->p[1] = (float)gn_num(&g, "Frequency", hm->p[1]);
                hm->p[2] = (float)gn_num(&g, "Start", hm->p[2]);
            }
        } else if (gn_is(&g, "Hair Curves Noise")) {
            if ((hm = hair_add_mod(h, HMOD_NOISE))) {
                hm->p[0] = (float)gn_num(&g, "Factor", hm->p[0]) * scale;
                hm->p[1] = (float)gn_num(&g, "Scale", hm->p[1]) / (scale > 0 ? scale : 1);
            }
        } else if (gn_is(&g, "Trim Hair Curves")) {
            if ((hm = hair_add_mod(h, HMOD_TRIM))) hm->p[0] = (float)gn_num(&g, "Scale", hm->p[0]);
        } else if (gn_is(&g, "Braid Hair Curves")) {
            if ((hm = hair_add_mod(h, HMOD_BRAID))) {
                hm->p[0] = (float)gn_num(&g, "Radius", hm->p[0]) * scale;
                hm->p[1] = (float)gn_num(&g, "Frequency", hm->p[1]);
                hm->p[2] = (float)gn_num(&g, "Strands", hm->p[2]);
            }
        } else if (gn_is(&g, "Set Hair Curve Profile")) {
            float r = (float)gn_num(&g, "Radius", h->radius_root) * scale;
            h->radius_root = r;
            h->radius_tip = r * (float)gn_num(&g, "Tip Radius Factor", 0.0);
        } else if (gn_is(&g, "Surface Deform") || gn_is(&g, "Attach Hair Curves to Surface")) {
            // Tlender's guides follow the surface's deformation by themselves (Deform Curves on Surface)
        } else {
            imp->ignored_modifiers++;
            bi_note_type(imp->ignored_types, sizeof imp->ignored_types, g.group_name[0] ? g.group_name : "Geometry Nodes");
        }
    }
}

static void import_curves_hair(Ctx* c, ObInfo* o) {
    BlendImport* imp = c->imp;
    BlendRef cv = blend_deref(o->ob, "data");
    if (!blend_is(cv, "Curves")) return;
    int si = ptrmap_get(&c->ob_map, blend_deref(cv, "surface").p);
    int surface = si >= 0 ? c->obs[si].tl : -1;
    if (surface < 0 || c->s->objects[surface].type != OBJ_MESH || c->s->objects[surface].mesh < 0) {
        imp->ignored_hair++; // hair without a surface mesh: an empty
        bi_lost(imp, "hair", c->s->objects[o->tl].name, "Curves sem malha de superfície");
        return;
    }
    const Mesh* m = &c->s->meshes[c->s->objects[surface].mesh];
    BlendRef geo = blend_member(cv, "geometry");
    int ncurves = blend_int(geo, "curve_num|curve_size", 0), npts = blend_int(geo, "point_num|point_size", 0);
    size_t oavail = 0;
    const uint8_t* offs = blend_ptr_data(geo, "curve_offsets", &oavail);
    CAttr at[64];
    int na = curves_attrs(geo, at, 64);
    const CAttr* pos = curves_attr(at, na, "position", CDOM_POINT, CAT_FLOAT3);
    const CAttr* rad = curves_attr(at, na, "radius", CDOM_POINT, CAT_FLOAT);
    const CAttr* suv = curves_attr(at, na, "surface_uv_coordinate", CDOM_CURVE, CAT_FLOAT2);
    size_t pavail = 0;
    const uint8_t* legacy_pos = pos ? NULL : blend_ptr_data(geo, "position", &pavail); // 3.0-3.2
    bool empty = ncurves <= 0; // no guides: a Generate Hair Curves modifier makes the strands from nothing
    if (!empty && (npts <= 0 || !offs || oavail < (size_t)(ncurves + 1) * 4 ||
                   (!pos && (!legacy_pos || pavail < (size_t)npts * 12)) || (pos && !pos->single && pos->avail < (size_t)npts * 12))) {
        imp->ignored_hair++;
        return;
    }
    int ti = o->tl;
    scene_update_world(c->s);
    mat4 cw = object_matrix(&c->s->objects[ti]), sw = object_matrix(&c->s->objects[surface]), swi;
    if (!mat4_inverse(sw, &swi)) swi = mat4_identity();
    mat4 to_surface = mat4_mul(swi, cw);
    float scale = mat_scale(to_surface);
    Hair* h = make_hair(c, ti, surface);
    if (!h) return;
    h->children = false; // only the guides unless an Interpolate Hair Curves modifier makes children
    h->kind = HAIR_STRANDS;
    if (empty) ncurves = 0, npts = 0;
    vec3* tmp = malloc(sizeof(vec3) * (size_t)npts + 1);
    double r_root = 0, r_tip = 0;
    int nr = 0;
    guides_reserve(&h->guides, (uint32_t)ncurves, (uint32_t)npts);
    for (int k = 0; k < ncurves && tmp; k++) {
        int a = blend_read_i32(c->f, offs + 4 * k), b = blend_read_i32(c->f, offs + 4 * (k + 1));
        if (a < 0 || b > npts || b - a < 2) continue;
        for (int p = a; p < b; p++) {
            vec3 q = pos ? v3(attr_f(c->f, pos, (size_t)p, 0, 3), attr_f(c->f, pos, (size_t)p, 1, 3), attr_f(c->f, pos, (size_t)p, 2, 3))
                         : v3(blend_read_f32(c->f, legacy_pos + 12 * p), blend_read_f32(c->f, legacy_pos + 12 * p + 4),
                              blend_read_f32(c->f, legacy_pos + 12 * p + 8));
            tmp[p - a] = mat4_mul_point(to_surface, q);
        }
        uint32_t before = h->guides.count;
        add_guide(h, m, tmp, (uint32_t)(b - a));
        if (suv && h->guides.count > before) { // the attachment UV Blender's groups sample (Sample UV Surface)
            h->guides.uv[before][0] = attr_f(c->f, suv, (size_t)k, 0, 2);
            h->guides.uv[before][1] = attr_f(c->f, suv, (size_t)k, 1, 2);
        }
        if (rad) {
            r_root += attr_f(c->f, rad, (size_t)a, 0, 1);
            r_tip += attr_f(c->f, rad, (size_t)(b - 1), 0, 1);
            nr++;
        }
    }
    free(tmp);
    if (nr) {
        h->radius_root = (float)(r_root / nr) * scale;
        h->radius_tip = (float)(r_tip / nr) * scale;
    }
    curves_modifiers(c, o, h, m, scale, to_surface);
    if (h->bnodes && h->bnodes->kind == HBN_INTERPOLATE) h->bnodes->guide_count = h->guides.count;
    hair_changed(h);
    imp->hair_objects++;
    imp->hair_guides += h->guides.count;
}

// --- Legacy particle systems -----------------------------------------------------------------------------------------

// A CurveMapping's first curve (clump, roughness, twist)
enum { CUMA_EXTRAPOLATE_H = 1 << 4, CUMA_VECTOR_H = 1 << 1, CUMA_AUTO_ANIM_H = 1 << 2 };
static void read_psys_curve(Ctx* c, BlendRef cuma, HairPsysCurve* out) {
    memset(out, 0, sizeof *out);
    if (!blend_ok(cuma)) return;
    out->extrapolate = (blend_int(cuma, "flag", 0) & CUMA_EXTRAPOLATE_H) != 0;
    const BlendField* fd = blend_field(c->f, cuma.st, "cm");
    const BlendStruct* cms = blend_struct_by_name(c->f, "CurveMap");
    if (!fd || !cms) return;
    BlendRef cm = { c->f, cms, cuma.p + fd->offset, cuma.block };
    int tot = blend_int(cm, "totpoint", 0);
    for (int i = 0; i < tot && out->count < HPSYS_CURVE_MAX; i++) {
        BlendRef pt = blend_deref_index(cm, "curve", (size_t)i);
        if (!blend_ok(pt)) break;
        int pf = blend_int(pt, "flag", 0);
        out->x[out->count] = blend_float(pt, "x", 0.0f);
        out->y[out->count] = blend_float(pt, "y", 0.0f);
        out->handle[out->count] = (uint8_t)(pf & CUMA_VECTOR_H ? CURVE_HANDLE_VECTOR
                                            : pf & CUMA_AUTO_ANIM_H ? CURVE_HANDLE_AUTO_ANIM : CURVE_HANDLE_AUTO);
        out->count++;
    }
}

// ParticleSettings.flag / draw / child_flag / shape_flag bits and ParticleSystem.flag (measured in files of 4.0-5.3)
enum { PFLAG_HAIR_BSPLINE = 1 << 10, PFLAG_CHILD_EFFECT = 1 << 27, PFLAG_CHILD_LONG_HAIR = 1 << 28, PFLAG_CHILD_GUIDE = 1 << 30 };
enum { PDRAW_PARENT = 1 << 8 };
enum { PCHILD_CLUMP_NOISE = 1 << 0, PCHILD_CLUMP_CURVE = 1 << 1, PCHILD_ROUGH_CURVE = 1 << 2, PCHILD_TWIST_CURVE = 1 << 3 };
enum { PSHAPE_CLOSE_TIP = 1 << 0 };
enum { PSYS_HAIR_DYNAMICS_F = 1 << 2 };

// The settings of a legacy hair system as Blender makes its strands (hair_psys.h)
static HairPsys* read_psys(Ctx* c, int emitter, BlendRef ps, BlendRef part, const char* name) {
    BlendImport* imp = c->imp;
    HairPsys* p = hair_psys_new();
    if (!p) return NULL;
    int ct = blend_int(part, "childtype", PART_CHILD_NONE);
    p->childtype = ct == PART_CHILD_PARTICLES ? HPSYS_CHILD_SIMPLE : ct == PART_CHILD_FACES ? HPSYS_CHILD_INTERPOLATED : HPSYS_CHILD_NONE;
    p->child_nbr = blend_int(part, "child_nbr|child_percent", 10);
    p->ren_child_nbr = blend_int(part, "ren_child_nbr|rendered_child_count", 100);
    p->draw_step = blend_int(part, "draw_step", 2);
    p->ren_step = blend_int(part, "ren_step", 3);
    p->from = blend_int(part, "from", 1);
    p->seed = blend_int(ps, "seed", 0);
    p->child_seed = blend_int(ps, "child_seed", 0);
    int flag = blend_int(part, "flag", 0), draw = blend_int(part, "draw", 0), cflag = blend_int(part, "child_flag", 0);
    p->flag = 0;
    if (flag & PFLAG_HAIR_BSPLINE) p->flag |= HPSYS_BSPLINE;
    if (flag & PFLAG_CHILD_LONG_HAIR) p->flag |= HPSYS_LONG_HAIR;
    if (flag & PART_TRAND) p->flag |= HPSYS_TRAND;
    if (draw & PDRAW_PARENT) p->flag |= HPSYS_DRAW_PARENT;
    if (cflag & PCHILD_CLUMP_NOISE) p->flag |= HPSYS_CLUMP_NOISE;
    if (cflag & PCHILD_CLUMP_CURVE) p->flag |= HPSYS_CLUMP_CURVE;
    if (cflag & PCHILD_ROUGH_CURVE) p->flag |= HPSYS_ROUGH_CURVE;
    if (cflag & PCHILD_TWIST_CURVE) p->flag |= HPSYS_TWIST_CURVE;
    if (blend_int(part, "shape_flag", 0) & PSHAPE_CLOSE_TIP) p->flag |= HPSYS_CLOSE_TIP;
    p->childrad = blend_float(part, "childrad", 0.2f);
    p->childflat = blend_float(part, "childflat", 0.0f);
    p->clumpfac = blend_float(part, "clumpfac", 0.0f);
    p->clumppow = blend_float(part, "clumppow", 0.0f);
    p->clump_noise_size = blend_float(part, "clump_noise_size", 1.0f);
    p->rough1 = blend_float(part, "rough1", 0.0f);
    p->rough1_size = blend_float(part, "rough1_size", 1.0f);
    p->rough2 = blend_float(part, "rough2", 0.0f);
    p->rough2_size = blend_float(part, "rough2_size", 1.0f);
    p->rough2_thres = blend_float(part, "rough2_thres", 0.0f);
    p->rough_end = blend_float(part, "rough_end", 0.0f);
    p->rough_end_shape = blend_float(part, "rough_end_shape", 1.0f);
    p->kink = blend_int(part, "kink", PART_KINK_NO);
    p->kink_axis = blend_int(part, "kink_axis", 2);
    if (p->kink_axis < 0 || p->kink_axis > 2) p->kink_axis = 2;
    p->kink_extra_steps = blend_int(part, "kink_extra_steps", 4);
    p->kink_amp = blend_float(part, "kink_amp", 0.2f);
    p->kink_amp_clump = blend_float(part, "kink_amp_clump", 0.0f);
    p->kink_freq = blend_float(part, "kink_freq", 2.0f);
    p->kink_shape = blend_float(part, "kink_shape", 0.0f);
    p->kink_flat = blend_float(part, "kink_flat", 0.0f);
    p->kink_amp_random = blend_float(part, "kink_amp_random", 0.0f);
    p->kink_axis_random = blend_float(part, "kink_axis_random", 0.0f);
    p->twist = blend_float(part, "twist", 0.0f);
    p->clength = blend_float(part, "clength", 1.0f);
    p->clength_thres = blend_float(part, "clength_thres", 0.0f);
    p->randlength = blend_float(part, "randlength", 0.0f);
    p->parting_fac = blend_float(part, "parting_fac", 0.0f);
    p->parting_min = blend_float(part, "parting_min", 0.0f);
    p->parting_max = blend_float(part, "parting_max", 0.0f);
    p->parents = blend_float(part, "parents", 0.0f);
    p->path_start = blend_float(part, "path_start", 0.0f);
    p->path_end = blend_float(part, "path_end", 1.0f);
    p->rad_root = blend_float(part, "rad_root", 1.0f);
    p->rad_tip = blend_float(part, "rad_tip", 0.0f);
    p->rad_scale = blend_float(part, "rad_scale", 0.01f);
    p->shape = blend_float(part, "shape", 0.0f);
    read_psys_curve(c, blend_deref(part, "clumpcurve"), &p->clumpcurve);
    read_psys_curve(c, blend_deref(part, "roughcurve"), &p->roughcurve);
    read_psys_curve(c, blend_deref(part, "twistcurve"), &p->twistcurve);
    // the texture space of the emitter's mesh (auto: its bounds, made by hair_psys_build)
    const Object* e = &c->s->objects[emitter];
    BlendRef me = blend_null();
    for (int i = 0; i < c->ob_count; i++)
        if (c->obs[i].tl == emitter) me = blend_deref(c->obs[i].ob, "data");
    if (blend_ok(me)) {
        p->texspace_auto = (blend_int(me, "texspace_flag|texflag", 1) & 1) != 0; // ME_TEXSPACE_FLAG_AUTO
        blend_floats(me, "texspace_location|loc", p->texloc, 3);
        blend_floats(me, "texspace_size|size", p->texsize, 3);
    }
    // vertex groups by name (ParticleSystem.vgroup: 1-based indices into the mesh's groups)
    const Mesh* m = &c->s->meshes[e->mesh];
    for (int k = 0; k < HPSYS_VG_COUNT; k++) {
        int vg = (int)blend_num(ps, "vgroup", k, 0);
        if (vg > 0 && vg <= m->vgroup_count) snprintf(p->vgroup[k], sizeof p->vgroup[k], "%s", m->vgroups[vg - 1].name);
    }
    p->vg_neg = (uint16_t)blend_int(ps, "vg_neg", 0);
    scene_update_world(c->s);
    mat4 w = object_matrix(&c->s->objects[emitter]);
    memcpy(p->world, w.m, sizeof p->world);
    // what Blender does that this doesn't: listed
    for (int k = 0; k < 18; k++) {
        BlendRef mt = blend_deref_array(part, "mtex", k);
        if (blend_ok(mt) && blend_ok(blend_deref(mt, "tex")) && blend_int(mt, "mapto", 0) != 0) {
            imp->approx_hair++;
            bi_lost(imp, "hair-approx", name, "textura de partícula (slot %d, mapto %d) não aplicada", k, blend_int(mt, "mapto", 0));
        }
    }
    if (flag & (PFLAG_CHILD_EFFECT | PFLAG_CHILD_GUIDE)) {
        imp->approx_hair++;
        bi_lost(imp, "hair-approx", name, "efetores nos filhos ignorados");
    }
    if (blend_int(ps, "flag", 0) & PSYS_HAIR_DYNAMICS_F) {
        imp->approx_hair++;
        bi_lost(imp, "hair-approx", name, "dinâmica de hair do Blender (cloth) não importada: as chaves em repouso");
    }
    if (p->from != 1) {
        imp->approx_hair++;
        bi_lost(imp, "hair-approx", name, "emitido de %s (só faces é exato)", p->from == 0 ? "vértices" : "volume");
    }
    return p;
}

// The modifiers before the particle system's own in the emitter's stack: a Subdivision (on in the render) puts the
// strands on its surface; other modifiers that make geometry are listed (the roots stay on the base mesh).
static void psys_stack(Ctx* c, ObInfo* o, BlendRef ps, HairPsys* p, const char* name) {
    for (BlendRef mr = blend_list_first(o->ob, "modifiers"); blend_ok(mr); mr = blend_list_next(mr)) {
        BlendRef md = blend_has(mr, "type") ? mr : blend_member(mr, "modifier");
        int bt = blend_int(md, "type", 0);
        if (bt == BMOD_PARTICLESYSTEM) {
            const BlendStruct* st = blend_struct_by_name(c->f, "ParticleSystemModifierData");
            BlendRef pm = { c->f, st, mr.p, mr.block };
            if (st && blend_deref(pm, "psys").p == ps.p) return;
            continue;
        }
        int mode = blend_int(md, "mode", 3), tt = bi_modifier_type(bt);
        if (!(mode & 2) || tt < 0 || modifier_type_deform_only(tt)) continue; // off in the render, or a deformer
        if (tt == MOD_SUBSURF && !(p->flag & HPSYS_SUBSURF)) {
            SubsurfSettings ss;
            memset(&ss, 0, sizeof ss);
            bi_subsurf_settings(c, mr, &ss);
            p->flag |= HPSYS_SUBSURF;
            p->sub_levels = ss.levels;
            p->sub_render_levels = ss.render_levels;
            p->sub_boundary = ss.boundary;
            p->sub_creases = ss.creases;
            p->sub_limit = ss.limit_surface;
            p->sub_simple = ss.simple;
            continue;
        }
        c->imp->approx_hair++;
        bi_lost(c->imp, "hair-approx", name, "modificador que gera geometria antes das partículas (tipo %d): raízes na malha base", bt);
    }
}

// An unedited system (the file keeps no particles; Blender makes them each time it evaluates it): its parents placed
// as Blender's distribution does and grown straight along the face's normal, hair_step + 1 keys (zero length when the
// Hair Length is 0: the children's roughness makes the fur). Returns the parents (pa, the caller frees) and adds the
// guides.
static HairPsysParent* grow_unedited(Ctx* c, Hair* h, const Mesh* m, const HairTessFace* tf, uint32_t ntf, BlendRef part,
                                     const HairPsys* p, const char* name, int* count, bool* approx) {
    *count = 0;
    int totpart = blend_int(part, "totpart", 0);
    if (totpart <= 0 || !p) return NULL;
    if (totpart > 10000000) totpart = 10000000;
    HairPsysParent* pa = calloc((size_t)totpart + 1, sizeof *pa);
    if (!pa) return NULL;
    int distr = blend_int(part, "distr", 0), flag = blend_int(part, "flag", 0);
    if (distr == 2) { // grid: not reproduced
        c->imp->approx_hair++;
        bi_lost(c->imp, "hair-approx", name, "distribuição em grade (feita como aleatória)");
        distr = 1;
    }
    int placed = hair_psys_distribute(p, m, totpart, distr == 1 ? 1 : 0, blend_int(part, "userjit", 0),
                                      blend_float(part, "jitfac", 1.0f), (flag & PART_EDISTR) != 0, pa);
    // the hair growth: 100 frames of velocity (4 s at the default time scale)
    float len = 4.0f * blend_float(part, "normfac", 1.0f) * blend_float(part, "timetweak", 1.0f);
    int steps = blend_int(part, "hair_step", 5);
    if (steps < 1) steps = 1;
    if (steps > 50) steps = 50;
    if (blend_float(part, "tanfac", 0.0f) != 0.0f || blend_float(part, "randfac", 0.0f) != 0.0f ||
        blend_float(part, "obfac", 0.0f) != 0.0f) {
        c->imp->approx_hair++;
        bi_lost(c->imp, "hair-approx", name, "crescimento com tangente/aleatório/objeto (fios retos pela normal)");
    }
    // grown in world space (the normal by the object's matrix, normalized), kept in the object's
    mat4 w, inv;
    memcpy(w.m, p->world, sizeof w.m);
    if (!mat4_inverse(w, &inv)) inv = mat4_identity();
    vec3 pts[64];
    int n = 0;
    for (int i = 0; i < placed; i++) {
        if (pa[i].num < 0 || (uint32_t)pa[i].num >= ntf) continue;
        *approx = *approx || tf[pa[i].num].fan; // Blender's polyfill: other triangles, the same area per polygon
        vec3 root, nor;
        hair_psys_parent_root(m, &tf[pa[i].num], pa[i].fuv, &root, &nor);
        nor = mat4_mul_dir(inv, v3_norm(mat4_mul_dir(w, nor)));
        for (int k = 0; k <= steps; k++) pts[k] = v3_add(root, v3_scale(nor, len * (float)k / (float)steps));
        uint32_t before = h->guides.count;
        add_guide(h, m, pts, (uint32_t)steps + 1);
        if (h->guides.count == before) continue;
        pa[n++] = pa[i];
    }
    *count = n;
    return pa;
}

static void import_particle_hair(Ctx* c, ObInfo* o, int emitter, BlendRef ps, BlendRef part, const char* name) {
    BlendImport* imp = c->imp;
    const Mesh* m = &c->s->meshes[c->s->objects[emitter].mesh];
    int totpart = blend_int(ps, "totpart", 0);
    if (totpart <= 0) totpart = 0;
    Object* placeholder = scene_new_object(c->s, OBJ_EMPTY, NULL, v3(0, 0, 0));
    if (!placeholder) return;
    int ti = c->s->object_count - 1;
    snprintf(c->s->objects[ti].name, sizeof c->s->objects[ti].name, "%s", name);
    scene_rename_object(c->s, ti, name); // unique
    Hair* h = make_hair(c, ti, emitter);
    if (!h) return;
    uint32_t ntf = 0;
    HairTessFace* tf = hair_tessfaces(m, &ntf);
    HairPsys* p = read_psys(c, emitter, ps, part, c->s->objects[ti].name);
    if (p) psys_stack(c, o, ps, p, c->s->objects[ti].name);
    bool sub = p && (p->flag & HPSYS_SUBSURF);
    HairPsysParent* pa = p ? calloc((size_t)totpart + 1, sizeof *pa) : NULL;
    size_t times_cap = (size_t)totpart * 64, ntimes = 0;
    float* times = p ? malloc(sizeof *times * (times_cap + 1)) : NULL;
    bool uniform = true, approx = false;
    vec3 pts[256];
    for (int i = 0; i < totpart && tf; i++) {
        BlendRef pr = blend_deref_index(ps, "particles", (size_t)i);
        int nk = blend_int(pr, "totkey", 0);
        if (!blend_ok(pr) || nk < 2) continue;
        if (nk > 256) nk = 256;
        // num: the base mesh's face; num_dmcache: the evaluated mesh's (only the base mesh's when nothing before the
        // system makes geometry)
        int num = sub ? DMCACHE_NOTFOUND : blend_int(pr, "num_dmcache", DMCACHE_NOTFOUND);
        if (num < 0) num = blend_int(pr, "num", -1);
        if (num < 0 || (uint32_t)num >= ntf) continue;
        approx = approx || tf[num].fan;
        float fuv[4] = { 0, 0, 0, 0 };
        blend_floats(pr, "fuv", fuv, 4);
        mat4 hm = hair_psys_frame(m, &tf[num], fuv);
        float kt[256];
        for (int k = 0; k < nk; k++) {
            BlendRef key = blend_deref_index(pr, "hair", (size_t)k);
            float co[3] = { 0, 0, 0 };
            blend_floats(key, "co", co, 3);
            pts[k] = mat4_mul_point(hm, v3(co[0], co[1], co[2]));
            kt[k] = blend_float(key, "time", (float)k);
        }
        uint32_t before = h->guides.count;
        add_guide(h, m, pts, (uint32_t)nk);
        if (h->guides.count == before) continue;
        if (pa) {
            HairPsysParent* x = &pa[h->guides.count - 1];
            x->num = num;
            memcpy(x->fuv, fuv, sizeof x->fuv);
            x->foffset = blend_float(pr, "foffset", 0.0f);
        }
        if (times && ntimes + (size_t)nk <= times_cap) {
            for (int k = 0; k < nk; k++) {
                times[ntimes + (size_t)k] = kt[k];
                if (fabsf(kt[k] - (float)k / (float)(nk - 1) * 100.0f) > 1e-3f) uniform = false;
            }
            ntimes += (size_t)nk;
        }
    }
    if (p && h->guides.count == 0 && totpart == 0) { // an unedited system: Blender's own parents
        int n = 0;
        HairPsysParent* gp = grow_unedited(c, h, m, tf, ntf, part, p, c->s->objects[ti].name, &n, &approx);
        if (gp && n > 0) {
            free(pa);
            pa = gp;
        } else {
            free(gp);
        }
    }
    free(tf);
    if (approx) {
        imp->approx_hair++;
        bi_lost(imp, "hair-approx", c->s->objects[ti].name, "faces com mais de 4 lados (o polyfill do Blender não é refeito)");
    }
    // Children: Blender's own (hair_psys.c); the Tlender children (the fallback once guides are added or removed) by count
    int childtype = blend_int(part, "childtype", PART_CHILD_NONE);
    int disp = blend_int(part, "child_nbr|child_percent", 10), rend = blend_int(part, "ren_child_nbr|rendered_child_count", 100);
    h->children = childtype != PART_CHILD_NONE && rend > 0;
    if (h->children) {
        h->dist_mode = HAIR_DIST_COUNT;
        h->count = totpart * rend;
        h->display_fraction = rend > 0 ? fminf(1.0f, (float)disp / (float)rend) : 1.0f;
    }
    h->seed = blend_int(ps, "seed", 0);
    int ren_step = blend_int(part, "ren_step", 3), draw_step = blend_int(part, "draw_step", 2);
    h->segments_render = 1 << (ren_step < 0 ? 0 : (ren_step > 6 ? 6 : ren_step));
    h->segments_view = 1 << (draw_step < 0 ? 0 : (draw_step > 6 ? 6 : draw_step));
    float rs = blend_float(part, "rad_scale", 0.01f);
    h->radius_root = 0.5f * blend_float(part, "rad_root", 1.0f) * rs;
    h->radius_tip = 0.5f * blend_float(part, "rad_tip", 0.0f) * rs;
    if (p && pa) {
        p->pa = pa;
        p->parent_count = h->guides.count;
        if (!uniform && times && ntimes == h->guides.pt_count) {
            p->key_time = times;
            p->key_time_count = (uint32_t)ntimes;
            times = NULL;
        }
        if (p->kink == PART_KINK_SPIRAL) { // the spiral's extra steps make longer strands
            h->segments_view += p->kink_extra_steps;
            h->segments_render += p->kink_extra_steps;
            if (h->segments_view > HAIR_MAX_SEGMENTS) h->segments_view = HAIR_MAX_SEGMENTS;
            if (h->segments_render > HAIR_MAX_SEGMENTS) h->segments_render = HAIR_MAX_SEGMENTS;
        }
        h->psys = p;
    } else {
        free(pa);
        hair_psys_free(p);
    }
    free(times);
    // The strands' material: the emitter's slot omat
    Object* t = &c->s->objects[ti];
    const Object* e = &c->s->objects[emitter];
    int omat = blend_int(part, "omat", 1) - 1;
    if (omat >= 0 && omat < e->slot_count && e->mat_slots[omat] >= 0) {
        t->mat_slots[0] = e->mat_slots[omat];
        t->slot_count = 1;
    }
    t->visible = e->visible;
    t->hide = e->hide;
    hair_changed(h);
    imp->hair_objects++;
    imp->hair_guides += h->guides.count;
}

static PtrMap g_settings_map; // ParticleSettings -> Tlender settings slot, for one import

// The settings a ParticleSettings becomes: a slot read once (shared by its systems); `own` (the slot the new system made)
// takes it the first time, else it is freed.
static int import_emitter_settings(Ctx* c, BlendRef part, const char* name, int own) {
    int si = ptrmap_get(&g_settings_map, part.p);
    if (si >= 0) {
        if (own >= 0 && own != si) c->s->particles.settings[own].used = false;
        return si;
    }
    si = own >= 0 ? own : particles_add_settings(c->s, name);
    if (si < 0) return -1;
    snprintf(c->s->particles.settings[si].name, sizeof c->s->particles.settings[si].name, "%s", name);
    ptrmap_set(&g_settings_map, part.p, si);
    ParticleSettings* p = &c->s->particles.settings[si];
    p->count = blend_int(part, "totpart", p->count);
    p->frame_start = blend_float(part, "sta", p->frame_start);
    p->frame_end = blend_float(part, "end", p->frame_end);
    p->lifetime = blend_float(part, "lifetime", p->lifetime);
    p->lifetime_random = blend_float(part, "randlife", p->lifetime_random);
    int from = blend_int(part, "from", 1);
    p->emit_from = (uint8_t)(from == 0 ? PART_FROM_VERT : from == 2 ? PART_FROM_VOLUME : PART_FROM_FACE);
    int distr = blend_int(part, "distr", 0);
    p->distribution = (uint8_t)(distr == 1 ? PART_DISTR_RAND : PART_DISTR_JIT);
    int flag = blend_int(part, "flag", 0);
    p->use_emit_random = (flag & PART_TRAND) != 0;
    p->use_even_distribution = (flag & PART_EDISTR) != 0;
    p->use_rotations = (flag & PART_ROTATIONS) != 0;
    p->use_die_on_collision = (flag & PART_DIE_ON_COL) != 0;
    p->normal_factor = blend_float(part, "normfac", p->normal_factor);
    p->tangent_factor = blend_float(part, "tanfac", p->tangent_factor);
    p->tangent_phase = blend_float(part, "tanphase", p->tangent_phase);
    p->object_factor = blend_float(part, "obfac", p->object_factor);
    p->factor_random = blend_float(part, "randfac", p->factor_random);
    float ov[3] = { 0, 0, 0 };
    if (blend_floats(part, "ob_vel", ov, 3) == 3) p->object_align_factor = v3(ov[0], ov[1], ov[2]);
    p->rotation_factor_random = blend_float(part, "randrotfac", p->rotation_factor_random);
    p->phase_factor = blend_float(part, "phasefac", p->phase_factor);
    p->phase_factor_random = blend_float(part, "randphasefac", p->phase_factor_random);
    p->angular_velocity_factor = blend_float(part, "avefac", p->angular_velocity_factor);
    int phys = blend_int(part, "phystype", 1);
    p->physics_type = (uint8_t)(phys == 0 ? PART_PHYS_NONE : phys == 3 ? PART_PHYS_BOIDS : PART_PHYS_NEWTON);
    if (phys != 0 && phys != 1 && phys != 3) c->imp->approx_particles++; // keyed, fluid
    p->mass = blend_float(part, "mass", p->mass);
    p->particle_size = blend_float(part, "size", p->particle_size);
    p->size_random = blend_float(part, "randsize", p->size_random);
    p->drag_factor = blend_float(part, "dragfac", p->drag_factor);
    p->brownian_factor = blend_float(part, "brownfac", p->brownian_factor);
    p->damping = blend_float(part, "dampfac", p->damping);
    p->timestep = blend_float(part, "timetweak", 1.0f) * 0.04f;
    p->subframes = blend_int(part, "subframes", p->subframes);
    int ren = blend_int(part, "ren_as", PART_DRAW_REND);
    if (ren == PART_DRAW_OB) {
        int oi = ptrmap_get(&c->ob_map, blend_deref(part, "instance_object|dup_ob").p);
        p->render_type = PART_RENDER_OBJECT;
        p->instance_object = oi >= 0 ? c->obs[oi].tl : -1;
        int draw = blend_int(part, "draw", 0);
        p->use_rotation_instance = (draw & PART_DRAW_ROTATE_OB) != 0;
        p->use_scale_instance = !(draw & PART_DRAW_NO_SCALE_OB);
    } else if (ren == PART_DRAW_GR) {
        p->render_type = PART_RENDER_COLLECTION;
        c->imp->approx_particles++; // the collection resolves after the collections are built (by name, not kept here)
    } else {
        p->render_type = ren == PART_DRAW_NOT ? PART_RENDER_NONE : PART_RENDER_HALO;
    }
    p->material_slot = blend_int(part, "omat", 1);
    return si;
}

static void import_particle_systems(Ctx* c, ObInfo* o) {
    BlendImport* imp = c->imp;
    int ti = o->tl;
    if (ti < 0 || c->s->objects[ti].type != OBJ_MESH || c->s->objects[ti].mesh < 0) return;
    for (BlendRef ps = blend_list_first(o->ob, "particlesystem"); blend_ok(ps); ps = blend_list_next(ps)) {
        BlendRef part = blend_deref(ps, "part");
        if (!blend_ok(part)) continue;
        char name[68], pname[68];
        blend_str(ps, "name", name, sizeof name);
        bi_id_name(part, pname, sizeof pname);
        int type = blend_int(part, "type", PART_EMITTER);
        if (type == PART_HAIR) {
            import_particle_hair(c, o, ti, ps, part, name[0] ? name : pname);
            continue;
        }
        if (type != PART_EMITTER) {
            imp->ignored_particles++;
            bi_lost(imp, "particles", c->s->objects[ti].name, "sistema %s tipo %d", pname, type);
            continue;
        }
        int sys = particles_add_system(c->s, ti);
        if (sys < 0) continue;
        int si = import_emitter_settings(c, part, pname[0] ? pname : name, c->s->particles.systems[sys].settings);
        ParticleSystem* p = &c->s->particles.systems[sys];
        if (si >= 0) p->settings = si;
        if (name[0]) {
            snprintf(p->name, sizeof p->name, "%s", name);
            for (int m = 0; m < c->s->mods.count; m++) // its stack item's name
                if (c->s->mods.items[m].type == MOD_PARTICLE_SYSTEM && c->s->mods.items[m].psys.uid == p->uid)
                    snprintf(c->s->mods.items[m].name, sizeof c->s->mods.items[m].name, "%s", name);
        }
        p->seed = blend_int(ps, "seed", 0);
        imp->particle_systems++;
    }
}

void bi_hair_and_particles(Ctx* c) {
    memset(&g_settings_map, 0, sizeof g_settings_map);
    int n = c->ob_count;
    for (int i = 0; i < n; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0) continue;
        if (o->type == BOB_CURVES) import_curves_hair(c, o);
        else if (o->type == BOB_MESH) import_particle_systems(c, o);
    }
    ptrmap_free(&g_settings_map);
    particles_count_users(c->s);
}
