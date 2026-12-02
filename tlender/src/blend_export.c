// .blend exporter: scene, collections, objects, meshes, cameras, lights, empties, materials with their node trees,
// images and the world. Armatures, constraints, custom properties, drivers and actions: blend_export_anim.c.
//
// Each target Blender version has a template (data/blend_templates/tpl_<version>.blend, written by
// tools/blend_template.py and embedded in the executable): every datablock is cloned from the template's instance of
// its kind and then changed member by member through that version's SDNA (blend_write.h), so the same code writes each
// version's native layout. What differs in kind between versions (mesh CustomData in 4.x / AttributeStorage in 5.x,
// legacy / slotted actions) is told apart by the template's SDNA, not by version numbers.
#include "blend_export.h"
#include "render_layers.h"
#include "scene_set.h"
#include "io_common.h"
#include "object_pivot.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animprop.h"
#include "blend_export_internal.h"
#include "lattice_object.h"
#include "tasks.h"
#include "mod_ops.h"
#include "bone_shape.h"
#include "i18n.h"
#include "imagelib.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "modifier_types.h"
#include "geonodes.h"
#include "nodes.h"
#include "platform.h"
#include "shapekey.h"
#include "render.h"
#include "shots.h"
#include "sky.h"
#include "shgroup.h"

const unsigned char* blend_template_data(int version, size_t* size); // blend_templates.c

// ---------------------------------------------------------------------------
// Targets
// ---------------------------------------------------------------------------

static const BlendTarget g_targets[] = {
    { 503, "Blender 5.3 beta", false, N_("Versão beta: o formato ainda pode mudar até o lançamento.") },
    { 501, "Blender 5.1", false, "" },
    { 500, "Blender 5.0", false, "" },
    { 405, "Blender 4.5 LTS", true, "" },
    { 402, "Blender 4.2 LTS", true, N_("Sem a entrada Rugosidade difusa do BSDF Principled.") },
    { 400, "Blender 4.0", false,
      N_("Sem as entradas Rugosidade difusa e Película fina do BSDF Principled e sem o tipo de key Gerada.") },
};
#define TARGET_COUNT ((int)(sizeof g_targets / sizeof g_targets[0]))

int blend_export_target_count(void) { return TARGET_COUNT; }
const BlendTarget* blend_export_target(int index) { return index >= 0 && index < TARGET_COUNT ? &g_targets[index] : NULL; }
int blend_export_target_find(int version) {
    for (int i = 0; i < TARGET_COUNT; i++)
        if (g_targets[i].version == version) return i;
    return -1;
}
int blend_export_default_target(void) { return blend_export_target_find(501); }

void blend_export_options_default(BlendExportOptions* o) {
    memset(o, 0, sizeof *o);
    o->target_version = g_targets[blend_export_default_target()].version;
    o->selected_only = false;
    o->materials = true;
    o->animation = true;
    o->bake_layers = true;
    o->relative_paths = true;
    o->scene_settings = true;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

void exp_warn(Exp* e, const char* fmt, ...) {
    char line[256];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    char* w = e->rep->warnings;
    size_t n = strlen(w), cap = sizeof e->rep->warnings;
    if (strstr(w, line)) return;
    if (n + strlen(line) + 2 >= cap) return;
    if (n) w[n++] = '\n';
    snprintf(w + n, cap - n, "%s", line);
}


BwRef exp_proto(Exp* e, const char* type_name, const char* skip) {
    const BlendFile* f = e->w.tpl;
    const BlendStruct* st = blend_struct_by_name(f, type_name);
    if (!st) return (BwRef){ 0 };
    int sdna = (int)(st - f->structs);
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (b->sdna != sdna || b->code != BLEND_CODE('D', 'A', 'T', 'A')) continue;
        char sk[512];
        snprintf(sk, sizeof sk, "%s.next %s.prev %s", type_name, type_name, skip ? skip : "");
        return bw_clone(&e->w, blend_ref_block(f, b, 0), 0, sk, NULL, NULL);
    }
    return bw_new(&e->w, type_name, 1);
}

BwRef exp_idprop_find(BwRef group, const char* name) {
    if (!bw_ok(group)) return (BwRef){ 0 };
    BwRef data = bw_member(group, "data");
    BwRef lb = bw_member(data, "group");
    for (BwRef it = bw_at(group.w, bw_get_ptr(lb, "first", 0), "IDProperty"); bw_ok(it);
         it = bw_at(group.w, bw_get_ptr(it, "next", 0), "IDProperty")) {
        char nm[80];
        const BlendField* fd = blend_field(group.w->tpl, it.st, "name");
        if (!fd) break;
        snprintf(nm, sizeof nm, "%.*s", fd->size, (const char*)it.p + fd->offset);
        if (strcmp(nm, name) == 0) return it;
    }
    return (BwRef){ 0 };
}

static void set_idprop_int(BwRef group, const char* name, int v) {
    BwRef p = exp_idprop_find(group, name);
    if (bw_ok(p)) bw_set_i(bw_member(p, "data"), "val", v);
}

static void set_idprop_float(BwRef group, const char* name, float v) {
    BwRef p = exp_idprop_find(group, name);
    if (!bw_ok(p)) return;
    int32_t bits;
    memcpy(&bits, &v, 4);
    bw_set_i(bw_member(p, "data"), "val", bits);
}

// The template scene's "cycles" property group (system properties in 5.x).
static BlendRef tpl_cycles_group(const BlendWriter* w) {
    BlendRef tsc = bw_tpl_id_ref(w, "SCScene");
    BlendRef id = blend_member(tsc, "id");
    const char* where[2] = { "system_properties", "properties" };
    for (int k = 0; k < 2; k++) {
        BlendRef g = blend_deref(id, where[k]);
        for (BlendRef p = blend_list_first(blend_member(g, "data"), "group"); blend_ok(p); p = blend_list_next(p)) {
            char nm[64];
            if (strcmp(blend_str(p, "name", nm, sizeof nm), "cycles") == 0) return p;
        }
    }
    return blend_null();
}

// Sets a property of a group, adding it when the template's group doesn't have it (Blender only writes the properties
// that were set): a clone of one of the same type there (IDP_INT 1, IDP_FLOAT 2). value: the int, or the float's bits.
static void put_cycles_prop(BlendWriter* w, BwRef sc, BwRef group, const char* name, int type, int32_t value) {
    BwRef p = exp_idprop_find(group, name);
    if (!bw_ok(p)) {
        BlendRef proto = blend_null();
        for (BlendRef q = blend_list_first(blend_member(tpl_cycles_group(w), "data"), "group"); blend_ok(q) && !blend_ok(proto);
             q = blend_list_next(q))
            if (blend_int(q, "type", -1) == type && !blend_ok(blend_deref(q, "ui_data"))) proto = q;
        if (!blend_ok(proto)) return;
        bw_set_group(w, sc);
        p = bw_clone(w, proto, 0, "IDProperty.next IDProperty.prev", NULL, NULL);
        if (!bw_ok(p)) return;
        bw_set_str(p, "name", name);
        bw_list_append(bw_member(group, "data"), "group", p);
        bw_set_i(group, "len", (long long)bw_get_num(group, "len", 0, 0) + 1);
    }
    bw_set_i(bw_member(p, "data"), "val", value);
}

static void id_set_users(BwRef id, int users) { bw_set_i(bw_member(id, "id"), "us", users); }

static void id_set_fake_user(BwRef id, bool on) {
    BwRef idm = bw_member(id, "id");
    bw_set_flag(idm, "flag", 512, on); // LIB_FAKEUSER
    if (on && bw_get_num(idm, "us", 0, 0) < 1) bw_set_i(idm, "us", 1);
}

static uint64_t ob_addr_of(const Exp* e, int object) {
    return object >= 0 && object < e->s->object_count ? e->ob_addr[object] : 0;
}

// ---------------------------------------------------------------------------
// Images
// ---------------------------------------------------------------------------

static const char* path_base(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

// p relative to dir ("//sub/file.png", with ".." when needed); false when on another drive.
static bool relative_path(const char* p, const char* dir, char* out, size_t cap) {
    char a[1024], b[1024];
    snprintf(a, sizeof a, "%s", p);
    snprintf(b, sizeof b, "%s", dir);
    for (char* c = a; *c; c++)
        if (*c == '\\') *c = '/';
    for (char* c = b; *c; c++)
        if (*c == '\\') *c = '/';
    size_t bl = strlen(b);
    while (bl && b[bl - 1] == '/') b[--bl] = '\0';
    if (!a[0] || !b[0]) return false;
    // Common prefix by folders (case-insensitive on Windows paths)
    size_t i = 0, last_sep = 0;
    while (a[i] && b[i]) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) break;
        if (a[i] == '/') last_sep = i + 1;
        i++;
    }
    if (!b[i] && a[i] == '/') last_sep = i + 1;
    if (last_sep == 0) return false;
    int ups = 0;
    for (size_t k = last_sep; k <= bl; k++)
        if (k == bl || b[k] == '/') {
            if (k > last_sep || (k == last_sep && k < bl)) ups++;
        }
    if (last_sep > bl) ups = 0;
    size_t n = (size_t)snprintf(out, cap, "//");
    for (int u = 0; u < ups && n < cap; u++) n += (size_t)snprintf(out + n, cap - n, "../");
    if (n < cap) snprintf(out + n, cap - n, "%s", a + last_sep);
    return true;
}

static uint64_t write_image(Exp* e, const char* path, int colorspace, int alpha_mode) {
    for (int i = 0; i < e->image_count; i++)
        if (strcmp(e->images[i].path, path) == 0 && e->images[i].colorspace == colorspace &&
            e->images[i].alpha_mode == alpha_mode)
            return e->images[i].addr;
    if (e->image_count == e->image_cap) {
        e->image_cap = e->image_cap ? e->image_cap * 2 : 8;
        e->images = realloc(e->images, sizeof *e->images * (size_t)e->image_cap);
    }
    // Unique name: the file's name (".001" when two files share it)
    char name[64];
    snprintf(name, sizeof name, "%.63s", path_base(path));
    for (int k = 1;; k++) {
        bool taken = false;
        for (int i = 0; i < e->image_count && !taken; i++) taken = strcmp(e->images[i].name, name) == 0;
        if (!taken) break;
        snprintf(name, sizeof name, "%.55s.%03d", path_base(path), k);
    }
    int group = e->w.group; // written from inside a material: its DATA keeps going there afterwards
    BwRef im = bw_clone_id(&e->w, "IMTplImage", NULL, NULL, NULL);
    bw_set_id_name(im, "IM", name);
    char fp[1024];
    if (!(e->opt->relative_paths && relative_path(path, e->out_dir, fp, sizeof fp))) snprintf(fp, sizeof fp, "%s", path);
    bw_set_str(im, "filepath|name", fp);
    BwRef cs = bw_member(im, "colorspace_settings");
    bw_set_str(cs, "name", colorspace == IMAGE_COLORSPACE_NONCOLOR ? "Non-Color" : "sRGB");
    bw_set_i(im, "alpha_mode", alpha_mode);
    exp_image_source(e, im, path); // a movie or image sequence (blend_export_refimage.c)
    if (image_key_is_tiled(path)) { // UDIM: source Tiled and one ImageTile per tile (numbers and labels of the list)
        bw_set_i(im, "source", 6);  // IMA_SRC_TILED
        int li = imagelib_find(e->s, path);
        const SceneImage* si = li >= 0 ? &e->s->images[li] : NULL;
        const TlImage* ti = si ? NULL : image_cache_get(path);
        int n = si ? si->tile_count : (ti ? ti->tile_count : 0);
        if (n > 0) {
            bw_list_clear(im, "tiles");
            for (int k = 0; k < n; k++) {
                BwRef t = exp_proto(e, "ImageTile", NULL);
                bw_set_i(t, "tile_number", si ? si->tiles[k].number : ti->tile_number[k]);
                bw_set_str(t, "label", si ? si->tiles[k].label : "");
                bw_list_append(im, "tiles", t);
            }
            bw_set_i(im, "active_tile_index", si ? si->active_tile : 0);
        }
    }
    id_set_users(im, 1);
    ExpImage* x = &e->images[e->image_count++];
    snprintf(x->path, sizeof x->path, "%s", path);
    snprintf(x->name, sizeof x->name, "%s", name);
    x->colorspace = colorspace;
    x->alpha_mode = alpha_mode;
    x->addr = im.addr;
    e->rep->images++;
    e->w.group = group;
    return im.addr;
}

uint64_t exp_write_image(Exp* e, const char* path, int colorspace, int alpha_mode) {
    return write_image(e, path, colorspace, alpha_mode);
}

// ---------------------------------------------------------------------------
// Node trees
// ---------------------------------------------------------------------------

// The template node of an idname (in TplMat's tree), invalid when this version has none.
static BlendRef tpl_node(Exp* e, const char* idname) {
    // the template material's nodes, then its World's (World Output, Background)
    static const char* const ids[2] = { "MATplMat", "WOTplWorld" };
    for (int k = 0; k < 2; k++) {
        BlendRef nt = blend_deref(bw_tpl_id_ref(&e->w, ids[k]), "nodetree");
        for (BlendRef n = blend_list_first(nt, "nodes"); blend_ok(n); n = blend_list_next(n)) {
            char id[64];
            blend_str(n, "idname", id, sizeof id);
            if (strcmp(id, idname) == 0) return n;
        }
    }
    return blend_null();
}

static BwRef socket_by_id(BwRef node, const char* list, const char* identifier) {
    BlendWriter* w = node.w;
    BwRef lb = bw_member(node, list);
    for (BwRef s = bw_at(w, bw_get_ptr(lb, "first", 0), "bNodeSocket"); bw_ok(s);
         s = bw_at(w, bw_get_ptr(s, "next", 0), "bNodeSocket")) {
        char id[64];
        const BlendField* fd = blend_field(w->tpl, s.st, "identifier");
        snprintf(id, sizeof id, "%.*s", fd->size, (const char*)s.p + fd->offset);
        if (strcmp(id, identifier) == 0) return s;
    }
    return (BwRef){ 0 };
}

// Blender's identifier of a Tlender input where they differ (the Mix node has a factor per data type).
static const char* input_id(int type, const char* name) {
    if (type == NODE_MIX && strcmp(name, "Factor") == 0) return "Factor_Float";
    return name;
}

int exp_node_input_index(Exp* e, int type, int sock) {
    const NodeDef* d = node_def(type);
    if (!d || sock < 0 || sock >= d->nin) return -1;
    BlendRef proto = tpl_node(e, d->idname);
    const char* want = input_id(type, d->in[sock].name);
    int k = 0;
    for (BlendRef so = blend_list_first(proto, "inputs"); blend_ok(so); so = blend_list_next(so), k++) {
        char id[64];
        blend_str(so, "identifier", id, sizeof id);
        if (strcmp(id, want) == 0) return k;
    }
    return -1;
}

static void socket_set_value(BwRef sock, const float* v, int n) {
    BwRef dv = bw_deref(sock, "default_value", NULL);
    if (!bw_ok(dv)) return;
    if (strcmp(dv.st->name, "bNodeSocketValueFloat") == 0 || strcmp(dv.st->name, "bNodeSocketValueInt") == 0 ||
        strcmp(dv.st->name, "bNodeSocketValueBoolean") == 0)
        bw_set_f(dv, "value", v[0]);
    else if (strcmp(dv.st->name, "bNodeSocketValueRotation") == 0) // the geometry nodes' rotations (Euler XYZ)
        bw_set_fv(dv, "value_euler", v, 3);
    else
        bw_set_fv(dv, "value", v, n);
}

// Distinct values of a node's input differ from its type's default (a lost socket is worth a warning).
static bool input_changed(const Node* n, const SocketDef* sd, int k) {
    for (int c = 0; c < 4; c++)
        if (fabsf(n->in[k][c] - sd->def[c]) > 1e-6f) return true;
    return false;
}

static void set_storage_num(BwRef node, const char* member, int v) {
    BwRef st = bw_deref(node, "storage", NULL);
    if (bw_ok(st)) bw_set_i(st, member, v);
}

static int ramp_ipo(int t) { // COLBAND_*
    return t == RAMP_EASE ? 1 : t == RAMP_BSPLINE ? 2 : t == RAMP_CARDINAL ? 3 : t == RAMP_CONSTANT ? 4 : 0;
}

// RGB / Vector / Float Curves: the control points of each curve (Node.ramp rows) into the CurveMapping's CurveMaps.
static void write_curves(Exp* e, BwRef nb, const Node* n) {
    BwRef cm = bw_deref(nb, "storage", "CurveMapping");
    if (!bw_ok(cm)) return;
    bw_set_flag(cm, "flag", 1 << 4, n->prop[0] != 0); // CUMA_EXTEND_EXTRAPOLATE
    int curves = n->type == NODE_RGB_CURVE ? 4 : n->type == NODE_VECTOR_CURVE ? 3 : 1;
    for (int c = 0; c < curves; c++) {
        int count = 0;
        for (int i = 0; i < n->ramp_count; i++) count += (int)n->ramp[i][2] == c;
        if (!count) continue;
        BwRef map = bw_member_elem(cm, "cm", c);
        BwRef pts = bw_new(&e->w, "CurveMapPoint", (size_t)count);
        if (!bw_ok(map) || !bw_ok(pts)) continue;
        int k = 0;
        for (int i = 0; i < n->ramp_count; i++) {
            if ((int)n->ramp[i][2] != c) continue;
            BwRef p = bw_elem(pts, (size_t)k++);
            int h = (int)n->ramp[i][3];
            bw_set_f(p, "x", n->ramp[i][0]);
            bw_set_f(p, "y", n->ramp[i][1]);
            bw_set_i(p, "flag", h == CURVE_HANDLE_VECTOR ? 2 : h == CURVE_HANDLE_AUTO_ANIM ? 4 : 0); // CUMA_HANDLE_*
        }
        bw_set_i(map, "totpoint", count);
        bw_set_ptr(map, "curve", 0, pts.addr);
        bw_zero(map, "table");
        bw_zero(map, "premultable");
    }
}

// SSS_* as Blender's SHD_SUBSURFACE_* (Burley 3, Random Walk 4, Random Walk Skin 5)
static int sss_method_dna(int m) { return m == SSS_RANDOM_WALK_SKIN ? 5 : m == SSS_BURLEY ? 3 : 4; }

// Properties of a node (Tlender's prop[] -> custom1/custom2/storage, Blender's enum values).
static void node_props(Exp* e, BwRef nb, const Node* n) {
    const int* p = n->prop;
    switch (n->type) {
    case NODE_BSDF_PRINCIPLED:
    case NODE_BSDF_GLOSSY:
    case NODE_BSDF_GLASS:
        bw_set_i(nb, "custom1", p[0] == DIST_GGX ? 2 : 4);
        if (n->type == NODE_BSDF_PRINCIPLED) bw_set_i(nb, "custom2", sss_method_dna(p[1])); // subsurface_method
        break;
    case NODE_SUBSURFACE_SCATTERING: bw_set_i(nb, "custom1", sss_method_dna(p[0])); break; // falloff
    case NODE_BSDF_TOON: bw_set_i(nb, "custom1", p[0] == TOON_GLOSSY ? 1 : 0); break; // component
    case NODE_BSDF_METALLIC:
        bw_set_i(nb, "custom1", p[0] == DIST_GGX ? 2 : 4);
        bw_set_i(nb, "custom2", p[1] == METAL_PHYSICAL ? 0 : 1); // fresnel_type
        break;
    case NODE_BSDF_REFRACTION: bw_set_i(nb, "custom1", 2); break; // GGX
    case NODE_MATH:
        bw_set_i(nb, "custom1", p[0]);
        bw_set_i(nb, "custom2", p[1] ? 1 : 0);
        break;
    case NODE_VECTOR_MATH: bw_set_i(nb, "custom1", p[0]); break;
    case NODE_CLAMP: bw_set_i(nb, "custom1", p[0]); break;
    case NODE_MAPPING: bw_set_i(nb, "custom1", p[0]); break;
    case NODE_BUMP: bw_set_i(nb, "custom1", p[0] ? 1 : 0); break;
    case NODE_MIX:
        set_storage_num(nb, "data_type", p[0]);
        set_storage_num(nb, "blend_type", p[1]);
        set_storage_num(nb, "clamp_factor", p[2] ? 1 : 0);
        set_storage_num(nb, "clamp_result", p[3] ? 1 : 0);
        break;
    case NODE_MAP_RANGE:
        set_storage_num(nb, "interpolation_type", p[0]);
        set_storage_num(nb, "clamp", p[1] ? 1 : 0);
        break;
    case NODE_SEPARATE_COLOR:
    case NODE_COMBINE_COLOR: set_storage_num(nb, "mode", p[0]); break;
    case NODE_TEX_GRADIENT: {
        int g = p[0] == GRADIENT_SPHERICAL ? 6 : (p[0] == GRADIENT_RADIAL ? 4 : p[0]);
        set_storage_num(nb, "gradient_type", g);
        break;
    }
    case NODE_TEX_WAVE:
        set_storage_num(nb, "wave_type", p[0]);
        set_storage_num(nb, "bands_direction", p[1]);
        set_storage_num(nb, "rings_direction", p[1]);
        set_storage_num(nb, "wave_profile", p[2]);
        break;
    case NODE_TEX_VORONOI:
        set_storage_num(nb, "feature", p[0]);
        set_storage_num(nb, "distance", p[1]);
        break;
    case NODE_TEX_NOISE: // NodeTexNoise (4.0 has no type: its other types were the Musgrave node)
        set_storage_num(nb, "dimensions", p[0] + 1);
        set_storage_num(nb, "type", p[1]);
        set_storage_num(nb, "normalize", p[2] ? 1 : 0);
        break;
    case NODE_TEX_BRICK: { // NodeTexBrick: frequencies from the props (index + 1), offset and squash from the inputs
        set_storage_num(nb, "offset_freq", p[0] + 1);
        set_storage_num(nb, "squash_freq", p[1] + 1);
        BwRef st = bw_deref(nb, "storage", NULL);
        if (bw_ok(st)) {
            bw_set_f(st, "offset", n->in[10][0]);
            bw_set_f(st, "squash", n->in[11][0]);
        }
        break;
    }
    case NODE_TEX_MAGIC: set_storage_num(nb, "depth", p[0]); break;
    case NODE_TEX_IMAGE: {
        set_storage_num(nb, "interpolation", p[0]);
        set_storage_num(nb, "extension", p[1]);
        if (n->image[0]) bw_set_ptr(nb, "id", 0, write_image(e, n->image, p[2], p[3]));
        if (n->image[0]) exp_node_image_user(e, nb, n->image); // the frames of a movie or sequence
        else bw_set_ptr(nb, "id", 0, 0);
        break;
    }
    case NODE_TEX_ENVIRONMENT: { // NodeTexEnvironment: Blender's interpolation and projection values
        set_storage_num(nb, "interpolation", p[0]);
        set_storage_num(nb, "projection", p[1]);
        if (n->image[0]) bw_set_ptr(nb, "id", 0, write_image(e, n->image, p[2], IMAGE_ALPHA_STRAIGHT));
        else bw_set_ptr(nb, "id", 0, 0);
        break;
    }
    case NODE_COLOR_RAMP: {
        BwRef cb = bw_deref(nb, "storage", "ColorBand");
        if (!bw_ok(cb)) break;
        int count = n->ramp_count < 1 ? 1 : (n->ramp_count > 32 ? 32 : n->ramp_count);
        bw_set_i(cb, "tot", count);
        bw_set_i(cb, "cur", 0);
        bw_set_i(cb, "ipotype", ramp_ipo(p[0]));
        for (int k = 0; k < count; k++) {
            BwRef d = bw_member_elem(cb, "data", k);
            bw_set_f(d, "pos", n->ramp[k][0]);
            bw_set_f(d, "r", n->ramp[k][1]);
            bw_set_f(d, "g", n->ramp[k][2]);
            bw_set_f(d, "b", n->ramp[k][3]);
            bw_set_f(d, "a", n->ramp[k][4]);
            bw_set_i(d, "cur", k);
        }
        break;
    }
    case NODE_NORMAL_MAP: {
        bw_set_i(nb, "custom1", p[0]);
        BwRef st = bw_deref(nb, "storage", "NodeShaderNormalMap"); // 5.1+: the space and the convention live here
        if (bw_ok(st) && bw_has(st, "space")) bw_set_i(st, "space", p[0]);
        if (bw_ok(st) && bw_has(st, "convention")) bw_set_i(st, "convention", p[1] ? 1 : 0);
        break;
    }
    case NODE_DISPLACEMENT: bw_set_i(nb, "custom1", p[0] ? 2 : 1); break; // SHD_SPACE_WORLD / SHD_SPACE_OBJECT
    case NODE_VECTOR_DISPLACEMENT: bw_set_i(nb, "custom1", p[0]); break;
    case NODE_VECTOR_ROTATE:
        bw_set_i(nb, "custom1", p[0]);
        bw_set_i(nb, "custom2", p[1] ? 1 : 0);
        break;
    case NODE_AMBIENT_OCCLUSION: bw_set_i(nb, "custom2", (p[0] ? 1 : 0) | (p[1] ? 2 : 0)); break;
    case NODE_BSDF_HAIR_PRINCIPLED:
        set_storage_num(nb, "model", p[0]);
        set_storage_num(nb, "parametrization", p[1]);
        break;
    case NODE_BSDF_HAIR: bw_set_i(nb, "custom1", p[0] ? 1 : 0); break;
    case NODE_WIREFRAME: bw_set_i(nb, "custom1", p[0] ? 1 : 0); break;
    case NODE_ATTRIBUTE: { // the UV map by its usual name, else an attribute Tlender doesn't have
        BwRef st = bw_deref(nb, "storage", "NodeShaderAttribute");
        if (bw_ok(st)) bw_set_str(st, "name", p[0] == 1 ? "UVMap" : n->image); // or the attribute by name
        break;
    }
    case NODE_COLOR_ATTRIBUTE: { // the color attribute by name ("" the first one)
        BwRef st = bw_deref(nb, "storage", "NodeShaderVertexColor");
        if (bw_ok(st)) bw_set_str(st, "layer_name", n->image);
        break;
    }
    case NODE_RGB_CURVE:
    case NODE_VECTOR_CURVE:
    case NODE_FLOAT_CURVE: write_curves(e, nb, n); break;
    default: break;
    }
}

// Rebuilds a cloned node tree (template's material or world tree) with Tlender's nodes and links.
// Blender's Sky Texture: the templates have none, so it is the template's Environment Texture (the same Vector in and
// Color out) retyped, with a NodeTexSky of the SDNA as its storage (the texture mapping copied from the environment's);
// Blender syncs the sockets to the node's declaration when it loads the file.
static void sky_node(Exp* e, BwRef nb, const Node* n) {
    bw_set_str(nb, "idname", "ShaderNodeTexSky");
    BwRef old = bw_deref(nb, "storage", NULL);
    BwRef st = bw_new(&e->w, "NodeTexSky", 1);
    const BlendStruct* base = bw_struct(&e->w, "NodeTexBase");
    if (!bw_ok(st)) return;
    if (bw_ok(old) && base && base->size <= old.st->size && base->size <= st.st->size) memcpy(st.p, old.p, (size_t)base->size);
    bw_set_i(st, "sky_model", sky_dna_from_menu((int)n->prop[0]));
    bw_set_i(st, "sun_disc", n->in[TSKY_SUN_DISC][0] > 0.5f ? 1 : 0);
    bw_set_f(st, "sun_size", n->in[TSKY_SUN_SIZE][0]);
    bw_set_f(st, "sun_intensity", n->in[TSKY_SUN_INTENSITY][0]);
    bw_set_f(st, "sun_elevation", n->in[TSKY_SUN_ELEVATION][0]);
    bw_set_f(st, "sun_rotation", n->in[TSKY_SUN_ROTATION][0]);
    bw_set_f(st, "altitude", n->in[TSKY_ALTITUDE][0]);
    bw_set_f(st, "air_density", n->in[TSKY_AIR][0]);
    bw_set_f(st, "aerosol_density|dust_density", n->in[TSKY_AEROSOL][0]);
    bw_set_f(st, "ozone_density", n->in[TSKY_OZONE][0]);
    bw_set_f(st, "turbidity", n->in[TSKY_TURBIDITY][0]);
    bw_set_f(st, "ground_albedo", n->in[TSKY_GROUND_ALBEDO][0]);
    float dir[3] = { 0.0f, 0.0f, 1.0f };
    bw_set_fv(st, "sun_direction", dir, 3);
    bw_set_ptr(nb, "storage", 0, st.addr);
}

// A conductor's unpolarized Fresnel for a complex IOR n + ik (kernel_bsdf.h's fresnel_conductor_1).
static float conductor_fresnel(float c, float eta, float k) {
    float c2 = c * c, s2 = 1.0f - c2, eta2 = eta * eta, k2 = k * k, t0 = eta2 - k2 - s2;
    float a2b2 = sqrtf(fmaxf(t0 * t0 + 4.0f * eta2 * k2, 0.0f)), t1 = a2b2 + c2;
    float a = sqrtf(fmaxf(0.5f * (a2b2 + t0), 0.0f)), t2 = 2.0f * c * a;
    float rs = (t1 - t2) / fmaxf(t1 + t2, 1e-12f), t3 = c2 * a2b2 + s2 * s2, t4 = t2 * s2;
    float rp = rs * (t3 - t4) / fmaxf(t3 + t4, 1e-12f);
    float f = 0.5f * (rp + rs);
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

static int principled_input(const char* name) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

// Blender before 4.3 has no Metallic BSDF: a Principled with Metallic 1 is its equivalent (the same F82 model). F82 Tint:
// Base Color and Edge Tint as Base Color and Specular Tint; Physical Conductor: the color at 0 degrees and the F82 tint
// that gives the conductor's color at ~82 degrees (the fit Cycles itself uses). A copy of the tree with those nodes
// replaced and the links into them moved to the Principled's sockets, or NULL when there is nothing to replace.
static NodeTree* metallic_as_principled(Exp* e, const NodeTree* t) {
    if (blend_ok(tpl_node(e, "ShaderNodeBsdfMetallic"))) return NULL;
    bool any = false;
    for (int i = 0; i < t->node_count && !any; i++) any = t->nodes[i].type == NODE_BSDF_METALLIC;
    if (!any) return NULL;
    NodeTree* c = malloc(sizeof *c);
    if (!c) return NULL;
    memcpy(c, t, sizeof *c);
    static const char* const to[NIN_BSDF_METALLIC] = { "Base Color", "Specular Tint", NULL, NULL, "Roughness", "Anisotropic",
                                                       "Anisotropic Rotation", "Normal", "Tangent", "Thin Film Thickness",
                                                       "Thin Film IOR" };
    for (int i = 0; i < c->node_count; i++) {
        Node* n = &c->nodes[i];
        if (n->type != NODE_BSDF_METALLIC) continue;
        Node m = *n;
        node_init(n, NODE_BSDF_PRINCIPLED);
        n->x = m.x, n->y = m.y, n->selected = m.selected;
        snprintf(n->label, sizeof n->label, "%s", m.label);
        n->prop[0] = m.prop[0];
        for (int k = 0; k < NIN_BSDF_METALLIC; k++) {
            int p = to[k] ? principled_input(to[k]) : -1;
            if (p >= 0) memcpy(n->in[p], m.in[k], sizeof m.in[k]);
        }
        n->in[principled_input("Metallic")][0] = 1.0f;
        if (m.prop[1] == METAL_PHYSICAL) {
            float* base = n->in[principled_input("Base Color")];
            float* tint = n->in[principled_input("Specular Tint")];
            float f5 = 0.46266436f; // (6/7)^5: the Schlick term at ~82 degrees
            for (int ch = 0; ch < 3; ch++) {
                float f0 = conductor_fresnel(1.0f, m.in[2][ch], m.in[3][ch]);
                float schlick = f0 + (1.0f - f0) * f5;
                base[ch] = f0;
                tint[ch] = schlick > 1e-6f ? conductor_fresnel(1.0f / 7.0f, m.in[2][ch], m.in[3][ch]) / schlick : 1.0f;
            }
        }
        for (int l = 0; l < c->link_count; l++) {
            NodeLink* k = &c->links[l];
            if (k->to != i) continue;
            int p = k->to_sock >= 0 && k->to_sock < NIN_BSDF_METALLIC && to[k->to_sock] ? principled_input(to[k->to_sock]) : -1;
            if (p >= 0) {
                k->to_sock = p;
            } else { // IOR / Extinction: folded into the colors (their links are lost)
                e->lost_sockets++;
                k->from = k->to = -1;
            }
        }
        exp_warn(e, TR("BSDF Metálico exportado como Principled metálico (esta versão do Blender não tem o node)."));
    }
    return c;
}

static void write_node_tree(Exp* e, BwRef tree, const NodeTree* t) {
    BlendWriter* w = &e->w;
    NodeTree* flat = NULL; // no node groups in the .blend yet: the tree goes expanded (shgroup.h)
    t = shgroup_view(t, &flat);
    NodeTree* converted = metallic_as_principled(e, t);
    if (converted) t = converted;
    bw_list_clear(tree, "nodes");
    bw_list_clear(tree, "links");
    BwRef* nodes = calloc((size_t)(t->node_count ? t->node_count : 1), sizeof *nodes);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        if (!d) continue;
        BlendRef proto = tpl_node(e, d->idname);
        bool sky = !blend_ok(proto) && strcmp(d->idname, "ShaderNodeTexSky") == 0;
        if (sky) proto = tpl_node(e, "ShaderNodeTexEnvironment");
        if (!blend_ok(proto)) {
            exp_warn(e, TR("Node \"%s\" não existe nesta versão do Blender."), TR(d->label));
            e->rep->skipped++;
            continue;
        }
        BwRef nb = bw_clone(w, proto, 0, "bNode.next bNode.prev bNode.parent bNodeSocket.link bNode.id", NULL, NULL);
        nodes[i] = nb;
        // Name: Blender's default, ".001" for the next of the same type (animprop.h: the paths of animated inputs name
        // the nodes the same way)
        char name[96];
        nodetree_node_name(t, i, name, sizeof name);
        bw_set_str(nb, "name", name);
        bw_set_str(nb, "label", n->label);
        bw_set_i(nb, "identifier", i + 1);
        bw_set_i(nb, "ui_order", i);
        bw_set_flag(nb, "flag", 1, n->selected); // NODE_SELECT
        bw_set_f(nb, "locx", n->x);
        bw_set_f(nb, "locy", -n->y);
        float loc[2] = { n->x, -n->y };
        if (bw_has(nb, "location")) bw_set_fv(nb, "location", loc, 2);
        // Input values (by Blender's socket identifier)
        for (int s = 0; s < d->nin; s++) {
            const SocketDef* sd = &d->in[s];
            if (sd->type == SOCK_SHADER) continue;
            if (n->type == NODE_TEX_BRICK && s >= 10) continue; // Offset and Squash are node properties in Blender
            if (sky && s != TSKY_VECTOR) continue;                // the Sky's settings: its storage (sky_node)
            BwRef sock = socket_by_id(nb, "inputs", input_id(n->type, sd->name));
            if (!bw_ok(sock)) {
                if (input_changed(n, sd, s) || nodetree_input_link(t, i, s) >= 0) e->lost_sockets++;
                continue;
            }
            socket_set_value(sock, n->in[s], sd->type == SOCK_COLOR ? 4 : 3);
        }
        if (n->type == NODE_RGB) {
            BwRef sock = socket_by_id(nb, "outputs", "Color");
            socket_set_value(sock, n->value, 4);
        } else if (n->type == NODE_VALUE) {
            BwRef sock = socket_by_id(nb, "outputs", "Value");
            socket_set_value(sock, n->value, 1);
        } else if (n->type == NODE_NORMAL) { // the direction is the output's value
            BwRef sock = socket_by_id(nb, "outputs", "Normal");
            socket_set_value(sock, n->value, 3);
        }
        node_props(e, nb, n);
        if (sky) sky_node(e, nb, n);
        bw_list_append(tree, "nodes", nb);
    }
    // Links
    BlendRef tma = bw_tpl_id_ref(w, "MATplMat");
    BlendRef tl = blend_list_first(blend_deref(tma, "nodetree"), "links");
    for (int i = 0; i < t->link_count; i++) {
        const NodeLink* l = &t->links[i];
        if (l->from < 0 || l->to < 0 || l->from >= t->node_count || l->to >= t->node_count) continue;
        BwRef fn = nodes[l->from], tn = nodes[l->to];
        const NodeDef* fd = node_def(t->nodes[l->from].type);
        const NodeDef* td = node_def(t->nodes[l->to].type);
        if (!bw_ok(fn) || !bw_ok(tn) || !fd || !td || l->from_sock >= fd->nout || l->to_sock >= td->nin) continue;
        BwRef fs = socket_by_id(fn, "outputs", fd->out[l->from_sock].name);
        BwRef ts = socket_by_id(tn, "inputs", input_id(t->nodes[l->to].type, td->in[l->to_sock].name));
        if (!bw_ok(fs) || !bw_ok(ts)) {
            e->lost_sockets++;
            continue;
        }
        BwRef lk = blend_ok(tl) ? bw_clone(w, tl, 0, ".next .prev .fromnode .tonode .fromsock .tosock", NULL, NULL)
                                : bw_new(w, "bNodeLink", 1);
        bw_set_ptr(lk, "fromnode", 0, fn.addr);
        bw_set_ptr(lk, "tonode", 0, tn.addr);
        bw_set_ptr(lk, "fromsock", 0, fs.addr);
        bw_set_ptr(lk, "tosock", 0, ts.addr);
        bw_set_ptr(ts, "link", 0, lk.addr);
        bw_list_append(tree, "links", lk);
    }
    free(nodes);
    free(converted);
    free(flat);
}

static uint64_t write_material(Exp* e, int index) {
    const Material* m = &e->s->materials[index];
    BwRef ma = bw_clone_id(&e->w, "MATplMat", "bNodeTree.nodes bNodeTree.links", NULL, NULL);
    bw_set_id_name(ma, "MA", m->name);
    {
        char owner[TL_BONE_NAME_LEN];
        snprintf(owner, sizeof owner, "%c%s", TL_PROP_MATERIAL, m->name);
        exp_write_owner_props(e, bw_member(ma, "id"), "properties", TL_OWNER_SCENE, owner);
    }
    float c[3];
    material_viewport_color(m, c);
    bw_set_f(ma, "r", c[0]);
    bw_set_f(ma, "g", c[1]);
    bw_set_f(ma, "b", c[2]);
    BwRef nt = bw_deref(ma, "nodetree", "bNodeTree");
    if (bw_ok(nt) && m->tree) write_node_tree(e, nt, m->tree);
    id_set_users(ma, 1);
    e->rep->materials++;
    return ma.addr;
}

// A World's ID name: its own, made unique among the Worlds this file has (one per scene of a file with several)
static void world_id_name(Exp* e, BwRef wo, const char* name) {
    char n[80];
    if (e->world_count > 0) snprintf(n, sizeof n, "%.60s.%03d", name, e->world_count);
    else snprintf(n, sizeof n, "%s", name);
    bw_set_id_name(wo, "WO", n);
}

static uint64_t write_world(Exp* e) {
    const RenderSettings* r = &e->s->render;
    BwRef wo = bw_clone_id(&e->w, "WOTplWorld", NULL, NULL, NULL);
    world_id_name(e, wo, "World");
    bw_set_f(wo, "horr", r->world_color[0]);
    bw_set_f(wo, "horg", r->world_color[1]);
    bw_set_f(wo, "horb", r->world_color[2]);
    if (bw_has(wo, "use_nodes")) bw_set_i(wo, "use_nodes", 1);
    BwRef nt = bw_deref(wo, "nodetree", "bNodeTree");
    if (e->s->world.tree && bw_ok(nt)) { // the World's tree, node by node (world.h)
        if (e->s->world.name[0]) world_id_name(e, wo, e->s->world.name);
        write_node_tree(e, nt, e->s->world.tree);
        id_set_users(wo, 1);
        e->world_count++;
        return wo.addr;
    }
    BwRef lb = bw_member(nt, "nodes");
    for (BwRef n = bw_at(&e->w, bw_get_ptr(lb, "first", 0), "bNode"); bw_ok(n); n = bw_at(&e->w, bw_get_ptr(n, "next", 0), "bNode")) {
        BwRef col = socket_by_id(n, "inputs", "Color");
        BwRef str = socket_by_id(n, "inputs", "Strength");
        if (!bw_ok(col) || !bw_ok(str)) continue;
        float cv[4] = { r->world_color[0], r->world_color[1], r->world_color[2], 1.0f };
        socket_set_value(col, cv, 4);
        socket_set_value(str, &r->world_strength, 1);
    }
    id_set_users(wo, 1);
    e->world_count++;
    return wo.addr;
}


// ---------------------------------------------------------------------------
// Geometry Nodes (plan item M2e): the scene's groups as GeometryNodeTree IDs, cloned from the template's TplGeo
// ---------------------------------------------------------------------------

// The template node for a Tlender geometry node (the Switch and Capture Attribute by their data type), invalid: none.
static BlendRef tpl_geo_node(Exp* e, const Node* n, const char* idname) {
    const char* want = NULL;
    if (n->type == GEO_NODE_SWITCH) want = n->prop[0] == 1 ? "TplSwitchVector" : n->prop[0] == 2 ? "TplSwitchGeometry" : "TplSwitchFloat";
    if (n->type == GEO_NODE_CAPTURE_ATTRIBUTE) want = n->prop[0] == 1 ? "TplCaptureVector" : "TplCaptureFloat";
    BlendRef nt = bw_tpl_id_ref(&e->w, "NTTplGeo");
    for (BlendRef nd = blend_list_first(nt, "nodes"); blend_ok(nd); nd = blend_list_next(nd)) {
        char s[64];
        blend_str(nd, want ? "name" : "idname", s, sizeof s);
        if (strcmp(s, want ? want : idname) == 0) return nd;
    }
    return blend_null();
}

static BwRef nth_socket(BwRef node, const char* list, int k) {
    BlendWriter* w = node.w;
    BwRef s = bw_at(w, bw_get_ptr(bw_member(node, list), "first", 0), "bNodeSocket");
    for (int i = 0; i < k && bw_ok(s); i++) s = bw_at(w, bw_get_ptr(s, "next", 0), "bNodeSocket");
    return s;
}

static bool socket_id_is(BwRef s, const char* id) {
    const BlendField* fd = blend_field(s.w->tpl, s.st, "identifier");
    return fd && strncmp((const char*)s.p + fd->offset, id, (size_t)fd->size) == 0;
}

// Blender's socket for a Tlender socket of a geometry node: by identifier; the group's Input / Output by position (the
// interface's first socket, the Geometry), the Switch and Capture Attribute by their data type. Invalid: none there.
static BwRef geo_bsocket(BwRef nb, const Node* n, const NodeDef* d, int sock, bool output) {
    const char* list = output ? "outputs" : "inputs";
    if (n->type == GEO_NODE_GROUP_INPUT || n->type == GEO_NODE_GROUP_OUTPUT) return sock == 0 ? nth_socket(nb, list, 0) : (BwRef){ 0 };
    if (n->type == GEO_NODE_SWITCH) {
        int ty = n->prop[0] >= 0 && n->prop[0] <= 2 ? n->prop[0] : 0;
        if (output) return sock == ty ? socket_by_id(nb, list, "Output") : (BwRef){ 0 };
        if (sock == 0) return socket_by_id(nb, list, "Switch");
        if ((sock - 1) / 2 != ty) return (BwRef){ 0 };
        return socket_by_id(nb, list, (sock - 1) % 2 ? "True" : "False");
    }
    if (n->type == GEO_NODE_CAPTURE_ATTRIBUTE && sock > 0) { // the captured item: the first socket after Geometry (and Selection)
        if ((sock == 2) != (n->prop[0] == 1)) return (BwRef){ 0 };
        for (int k = 0; k < 8; k++) {
            BwRef s = nth_socket(nb, list, k);
            if (!bw_ok(s)) break;
            if (!socket_id_is(s, "Geometry") && !socket_id_is(s, "Selection") && !socket_id_is(s, "__extend__")) return s;
        }
        return (BwRef){ 0 };
    }
    return socket_by_id(nb, list, socket_ident(output ? &d->out[sock] : &d->in[sock]));
}

static int geo_cd_type(int t) { // GeoAttrType -> Blender's CustomData type
    static const int cd[] = { 10, 11, 50, 48, 47 };
    return t >= 0 && t < 5 ? cd[t] : 10;
}

static void write_geo_tree(Exp* e, BwRef tree, const NodeTree* t) {
    BlendWriter* w = &e->w;
    bw_list_clear(tree, "nodes");
    bw_list_clear(tree, "links");
    BwRef* nodes = calloc((size_t)(t->node_count ? t->node_count : 1), sizeof *nodes);
    if (!nodes) return;
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        if (!d) continue;
        BlendRef proto = tpl_geo_node(e, n, d->idname);
        if (!blend_ok(proto)) { // the Wrangle (Tlender's own) or a node this version lacks
            exp_warn(e, TR("Node \"%s\" não existe nesta versão do Blender."), TR(d->label));
            e->rep->skipped++;
            continue;
        }
        BwRef nb = bw_clone(w, proto, 0, "bNode.next bNode.prev bNode.parent bNodeSocket.link bNode.id", NULL, NULL);
        nodes[i] = nb;
        char name[64];
        snprintf(name, sizeof name, "%s.%03d", d->idname, i);
        bw_set_str(nb, "name", name);
        bw_set_str(nb, "label", n->label);
        bw_set_i(nb, "identifier", i + 1);
        bw_set_i(nb, "ui_order", i);
        bw_set_flag(nb, "flag", 1, n->selected);
        bw_set_f(nb, "locx", n->x);
        bw_set_f(nb, "locy", -n->y);
        float loc[2] = { n->x, -n->y };
        if (bw_has(nb, "location")) bw_set_fv(nb, "location", loc, 2);
        for (int s = 0; s < d->nin; s++) { // the values of the inputs (by Blender's identifiers)
            const SocketDef* sd = &d->in[s];
            if (sd->kind == GEOF_GEOMETRY) continue;
            BwRef sock = geo_bsocket(nb, n, d, s, false);
            if (!bw_ok(sock)) {
                if (geonode_input_available(n, s) && (input_changed(n, sd, s) || nodetree_input_link(t, i, s) >= 0)) e->lost_sockets++;
                continue;
            }
            socket_set_value(sock, n->in[s], sd->type == SOCK_COLOR ? 4 : 3);
        }
        if (n->type == NODE_VALUE) socket_set_value(socket_by_id(nb, "outputs", "Value"), n->value, 1);
        BwRef st = bw_deref(nb, "storage", NULL);
        switch (n->type) { // the properties
        case GEO_NODE_STORE_ATTRIBUTE:
        case GEO_NODE_NAMED_ATTRIBUTE: {
            if (bw_ok(st)) bw_set_i(st, "data_type", geo_cd_type(n->prop[0]));
            if (n->type == GEO_NODE_STORE_ATTRIBUTE && bw_ok(st)) bw_set_i(st, "domain", n->prop[1]);
            BwRef dv = bw_deref(socket_by_id(nb, "inputs", "Name"), "default_value", NULL);
            if (bw_ok(dv)) bw_set_str(dv, "value", n->image);
            break;
        }
        case GEO_NODE_CAPTURE_ATTRIBUTE:
            if (bw_ok(st)) bw_set_i(st, "domain", n->prop[1]);
            break;
        case GEO_NODE_EXTRUDE_MESH: set_storage_num(nb, "mode", n->prop[0]); break;
        case GEO_NODE_MESH_CYLINDER:
        case GEO_NODE_MESH_CONE:
        case GEO_NODE_MESH_CIRCLE: set_storage_num(nb, "fill_type", n->prop[0]); break;
        case GEO_NODE_MESH_BOOLEAN:
            bw_set_i(nb, "custom1", n->prop[0]); // INTERSECT 0, UNION 1, DIFFERENCE 2
            bw_set_i(nb, "custom2", 0);          // the Exact solver (Tlender's)
            break;
        case GEO_NODE_DISTRIBUTE_POINTS: bw_set_i(nb, "custom1", 0); break; // Random
        case GEO_NODE_REPEAT_INPUT:
        case GEO_NODE_SIM_INPUT: set_storage_num(nb, "output_node_id", geonode_zone_partner(t, i) + 1); break;
        default:
            if (n->type < GEO_NODE_FIRST) node_props(e, nb, n); // Math, Vector Math, Noise...
            break;
        }
        bw_list_append(tree, "nodes", nb);
    }
    BlendRef tl = blend_list_first(blend_deref(bw_tpl_id_ref(w, "MATplMat"), "nodetree"), "links");
    for (int i = 0; i < t->link_count; i++) {
        const NodeLink* l = &t->links[i];
        if (l->from < 0 || l->to < 0 || l->from >= t->node_count || l->to >= t->node_count) continue;
        BwRef fn = nodes[l->from], tn = nodes[l->to];
        const NodeDef* fd = node_def(t->nodes[l->from].type);
        const NodeDef* td = node_def(t->nodes[l->to].type);
        if (!bw_ok(fn) || !bw_ok(tn) || !fd || !td || l->from_sock >= fd->nout || l->to_sock >= td->nin) continue;
        BwRef fs = geo_bsocket(fn, &t->nodes[l->from], fd, l->from_sock, true);
        BwRef ts = geo_bsocket(tn, &t->nodes[l->to], td, l->to_sock, false);
        if (!bw_ok(fs) || !bw_ok(ts)) {
            e->lost_sockets++;
            continue;
        }
        BwRef lk = blend_ok(tl) ? bw_clone(w, tl, 0, ".next .prev .fromnode .tonode .fromsock .tosock", NULL, NULL) : bw_new(w, "bNodeLink", 1);
        bw_set_ptr(lk, "fromnode", 0, fn.addr);
        bw_set_ptr(lk, "tonode", 0, tn.addr);
        bw_set_ptr(lk, "fromsock", 0, fs.addr);
        bw_set_ptr(lk, "tosock", 0, ts.addr);
        if (bw_has(lk, "multi_input_sort_id")) { // the order of a multi-input's links (Join Geometry: the order joined)
            int k = 0;
            for (int j = 0; j < i; j++) k += t->links[j].to == l->to && t->links[j].to_sock == l->to_sock;
            bw_set_i(lk, "multi_input_sort_id", k);
        }
        bw_set_ptr(ts, "link", 0, lk.addr);
        bw_list_append(tree, "links", lk);
    }
    free(nodes);
}

uint64_t exp_geo_group(Exp* e, const char* name) {
    int gi = geogroup_find(e->s, name);
    if (gi < 0 || gi >= EXP_MAX_GEO_GROUPS) return 0;
    if (!bw_ok(e->geo_nt[gi])) {
        if (!blend_ok(bw_tpl_id_ref(&e->w, "NTTplGeo"))) {
            if (!e->lost_geo_groups++) exp_warn(e, "%s", TR("Os nodes de geometria só são exportados para o Blender 5.3 (o modelo das outras versões não os tem)."));
            return 0;
        }
        BwRef nt = bw_clone_id(&e->w, "NTTplGeo", "bNodeTree.nodes bNodeTree.links", NULL, NULL);
        if (!bw_ok(nt)) return 0;
        bw_set_id_name(nt, "NT", e->s->geo_groups->items[gi].name);
        if (bw_has(nt, "nested_node_refs")) bw_zero(nt, "nested_node_refs"); // Blender makes them again (the template's are for its nodes)
        if (bw_has(nt, "nested_node_refs_num")) bw_zero(nt, "nested_node_refs_num");
        bw_set_flag(bw_member(nt, "id"), "flag", 512, false); // no fake user (TplGeo's)
        id_set_users(nt, 0);
        write_geo_tree(e, nt, e->s->geo_groups->items[gi].tree);
        e->geo_nt[gi] = nt;
    }
    BwRef idm = bw_member(e->geo_nt[gi], "id");
    bw_set_i(idm, "us", (long long)bw_get_num(idm, "us", 0, 0) + 1);
    return e->geo_nt[gi].addr;
}

// The groups no modifier uses: kept with a fake user (as Blender keeps an unused node group that has one).
static void write_unused_geo_groups(Exp* e) {
    for (int gi = 0; gi < geogroup_count(e->s) && gi < EXP_MAX_GEO_GROUPS; gi++) {
        if (bw_ok(e->geo_nt[gi])) continue;
        if (!exp_geo_group(e, e->s->geo_groups->items[gi].name)) continue;
        id_set_fake_user(e->geo_nt[gi], true);
    }
}

// ---------------------------------------------------------------------------
// Meshes
// ---------------------------------------------------------------------------

// The template's layer / attribute named like this (by name, or by suffix for ".uv_seam" / "uv_seam").
static BlendRef tpl_mesh_layer(Exp* e, const char* cd, const char* name) {
    BlendRef me = bw_tpl_id_ref(&e->w, "METplMeshData");
    BlendRef data = blend_member(me, cd);
    int n = blend_int(data, "totlayer", 0);
    for (int k = 0; k < n; k++) {
        BlendRef l = blend_deref_index(data, "layers", (size_t)k);
        char nm[80];
        blend_str(l, "name", nm, sizeof nm);
        if (strcmp(nm, name) == 0) return l;
    }
    return blend_null();
}

static BlendRef tpl_mesh_attr(Exp* e, const char* name) {
    BlendRef me = bw_tpl_id_ref(&e->w, "METplMeshData");
    BlendRef as = blend_member(me, "attribute_storage");
    int n = blend_int(as, "dna_attributes_num", 0);
    for (int k = 0; k < n; k++) {
        BlendRef a = blend_deref_index(as, "dna_attributes", (size_t)k);
        char nm[80];
        blend_str(a, "name", nm, sizeof nm);
        if (strcmp(nm, name) == 0) return a;
    }
    return blend_null();
}

typedef enum AttrDomain { DOM_POINT = 0, DOM_EDGE = 1, DOM_FACE = 2, DOM_CORNER = 3 } AttrDomain;
// Kinds of the generic attributes written (CustomData types of 4.x / AttrType of 5.x)
typedef enum AttrKind {
    AK_BOOL, AK_INT32, AK_INT32_2D, AK_FLOAT2, AK_FLOAT3, AK_INT8, AK_INT16_2D, AK_FLOAT, AK_BYTE_COLOR, AK_COLOR, AK_QUAT,
    AK_CUSTOM_NORMAL // Blender's custom normals: CD_CUSTOMLOOPNORMAL (4.x, a layer without a name), "custom_normal" (5.x)
} AttrKind;
// CD_PROP_BOOL, INT32, INT32_2D, FLOAT2, FLOAT3, INT8, (INT16_2D: INT32_2D in 4.x), FLOAT, BYTE_COLOR, COLOR, QUATERNION,
// CUSTOMLOOPNORMAL
static const int g_cd_type[] = { 50, 11, 46, 49, 48, 45, 46, 10, 17, 47, 52, 41 };
// AttrType::Bool, Int32, Int32_2D, Float2, Float3, Int8, Int16_2D, Float, ColorByte, ColorFloat, Quaternion, Int16_2D
static const int g_attr_type[] = { 0, 3, 4, 6, 7, 1, 2, 5, 9, 10, 11, 2 };
static const int g_attr_size[] = { 1, 4, 8, 8, 12, 1, 4, 4, 4, 16, 16, 4 };

typedef struct ExpAttr {
    const char* name;   // as this version names it
    int domain, kind;
    const void* data;
    size_t count;
    const char* proto;  // template layer / attribute it is like (block type of the data), NULL: raw
    int active, active_rnd; // 4.x CustomData: the active / render layer among those of its type (UV maps)
} ExpAttr;

// 4.x: CustomData layers in vdata / edata / pdata / ldata.
static void write_customdata(Exp* e, BwRef me, const char* cd_name, const ExpAttr* attrs, int count, uint64_t dvert,
                             size_t dvert_count) {
    BlendWriter* w = &e->w;
    BwRef cd = bw_member(me, cd_name);
    int total = count + (dvert ? 1 : 0);
    bw_set_ptr(cd, "layers", 0, 0);
    bw_set_i(cd, "totlayer", total);
    bw_set_i(cd, "maxlayer", total);
    bw_set_i(cd, "totsize", 0);
    const BlendField* tm = blend_field(w->tpl, cd.st, "typemap");
    if (tm)
        for (int i = 0; i < tm->count; i++) bw_set_num(cd, "typemap", i, -1);
    if (!total) return;
    // Layer prototypes: any template layer (zeroed fields filled below)
    BwRef layers = bw_new(w, "CustomDataLayer", (size_t)total);
    BlendRef any = tpl_mesh_layer(e, "vdata|vert_data", "position");
    int li = 0;
    int type_seen[64] = { 0 };
    if (dvert) {
        BwRef l = bw_elem(layers, (size_t)li++);
        bw_set_i(l, "type", 2); // CD_MDEFORMVERT
        bw_set_ptr(l, "data", 0, dvert);
        (void)dvert_count;
        if (tm) bw_set_num(cd, "typemap", 2, 0);
    }
    // Blender keeps the layers sorted by type (CustomData's typemap): stable, so the UV maps keep their order
    int* order = malloc(sizeof *order * (size_t)(count ? count : 1));
    for (int k = 0; k < count; k++) order[k] = k;
    for (int k = 1; order && k < count; k++)
        for (int j = k; j > 0 && g_cd_type[attrs[order[j - 1]].kind] > g_cd_type[attrs[order[j]].kind]; j--) {
            int t = order[j];
            order[j] = order[j - 1];
            order[j - 1] = t;
        }
    for (int k = 0; k < count; k++, li++) {
        const ExpAttr* a = &attrs[order ? order[k] : k];
        BwRef l = bw_elem(layers, (size_t)li);
        if (blend_ok(any)) memcpy(l.p, any.p, (size_t)l.st->size); // flags and defaults of a layer
        bw_set_ptr(l, "data", 0, 0);
        bw_set_ptr(l, "sharing_info", 0, 0);
        bw_set_i(l, "offset", 0);
        int type = g_cd_type[a->kind];
        bw_set_i(l, "type", type);
        bw_set_str(l, "name", a->name);
        int nth = type < 64 ? type_seen[type]++ : 0;
        (void)nth;
        bw_set_i(l, "active", a->active);
        bw_set_i(l, "active_rnd", a->active_rnd);
        bw_set_i(l, "active_clone", 0);
        bw_set_i(l, "active_mask", 0);
        bw_set_i(l, "uid", 0);
        bw_set_i(l, "flag", 0);
        size_t bytes = a->count * (size_t)g_attr_size[a->kind];
        uint64_t addr = bw_raw(w, a->data, bytes, a->proto);
        bw_set_ptr(l, "data", 0, addr);
        if (tm && type < tm->count && bw_get_num(cd, "typemap", type, -1) < 0) bw_set_num(cd, "typemap", type, li);
    }
    free(order);
    bw_set_ptr(cd, "layers", 0, layers.addr);
}

// 5.x: Attribute structs in Mesh.attribute_storage.
static void write_attribute_storage(Exp* e, BwRef me, const ExpAttr* attrs, int count) {
    BlendWriter* w = &e->w;
    BwRef as = bw_member(me, "attribute_storage");
    bw_set_ptr(as, "dna_attributes", 0, 0);
    bw_set_i(as, "dna_attributes_num", count);
    if (!count) return;
    BwRef arr = bw_new(w, "Attribute", (size_t)count);
    for (int k = 0; k < count; k++) {
        const ExpAttr* a = &attrs[k];
        BwRef at = bw_elem(arr, (size_t)k);
        bw_set_ptr(at, "name", 0, bw_string(w, a->name));
        bw_set_i(at, "data_type", g_attr_type[a->kind]);
        bw_set_i(at, "domain", a->domain);
        bw_set_i(at, "storage_type", 0); // Array
        BwRef aa = bw_new(w, "AttributeArray", 1);
        bw_set_ptr(aa, "data", 0, bw_raw(w, a->data, a->count * (size_t)g_attr_size[a->kind], NULL));
        bw_set_i(aa, "size", (long long)a->count);
        bw_set_ptr(at, "data", 0, aa.addr);
    }
    bw_set_ptr(as, "dna_attributes", 0, arr.addr);
}

// sRGB byte of a linear channel: the one Blender's byte -> linear decoding (blend_import.c) takes back to it
static float srgb_to_lin(int b) {
    float c = (float)b / 255.0f;
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static uint8_t lin_to_srgb_byte(float x) {
    float c = x <= 0.0031308f ? x * 12.92f : 1.055f * powf(x > 0.0f ? x : 0.0f, 1.0f / 2.4f) - 0.055f;
    int b = (int)lroundf(c * 255.0f);
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    for (int d = -1; d <= 1; d += 2) // the nearest by the decoding (exact for an imported byte)
        if (b + d >= 0 && b + d <= 255 && fabsf(srgb_to_lin(b + d) - x) < fabsf(srgb_to_lin(b) - x)) b += d;
    return (uint8_t)b;
}

// A named attribute (mesh_attr.h) as the type the .blend had (or as its floats), in a new buffer of count elements
static void* attr_bytes(const MeshAttr* a, int kind) {
    size_t n = a->count, es = (size_t)g_attr_size[kind];
    uint8_t* out = calloc(n ? n : 1, es);
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        const float* v = a->data + i * a->comps;
        uint8_t* o = out + i * es;
        switch (kind) {
        case AK_BOOL: o[0] = v[0] != 0.0f; break;
        case AK_INT8: o[0] = (uint8_t)(int8_t)lroundf(v[0]); break;
        case AK_INT16_2D:
        case AK_CUSTOM_NORMAL: {
            int16_t x[2] = { (int16_t)lroundf(v[0]), (int16_t)lroundf(a->comps > 1 ? v[1] : 0) };
            memcpy(o, x, 4);
            break;
        }
        case AK_INT32: { int32_t x = (int32_t)llroundf(v[0]); memcpy(o, &x, 4); break; }
        case AK_INT32_2D: {
            int32_t x[2] = { (int32_t)llroundf(v[0]), (int32_t)llroundf(a->comps > 1 ? v[1] : 0) };
            memcpy(o, x, 8);
            break;
        }
        case AK_BYTE_COLOR:
            for (int ch = 0; ch < 3; ch++) o[ch] = lin_to_srgb_byte(ch < a->comps ? v[ch] : 0.0f);
            o[3] = (uint8_t)lroundf((a->comps > 3 ? v[3] : 1.0f) * 255.0f);
            break;
        case AK_COLOR:
        case AK_QUAT: {
            float x[4] = { v[0], a->comps > 1 ? v[1] : 0, a->comps > 2 ? v[2] : 0, a->comps > 3 ? v[3] : 1.0f };
            memcpy(o, x, 16);
            break;
        }
        default: { // floats
            int nc = kind == AK_FLOAT ? 1 : kind == AK_FLOAT2 ? 2 : 3;
            float x[3] = { v[0], a->comps > 1 ? v[1] : 0, a->comps > 2 ? v[2] : 0 };
            memcpy(o, x, sizeof(float) * (size_t)nc);
        }
        }
    }
    return out;
}

// The export kind of a named attribute: the .blend's type, else by its components
static int attr_kind_of(const MeshAttr* a) {
    switch (a->btype) {
    case MATTR_B_BOOL: return AK_BOOL;
    case MATTR_B_INT8: return AK_INT8;
    case MATTR_B_INT16_2D: return strcmp(a->name, MESH_ATTR_CUSTOM_NORMAL) == 0 && a->domain == MESH_ATTR_CORNER ? AK_CUSTOM_NORMAL : AK_INT16_2D;
    case MATTR_B_INT32: return AK_INT32;
    case MATTR_B_INT32_2D: return AK_INT32_2D;
    case MATTR_B_FLOAT: return AK_FLOAT;
    case MATTR_B_FLOAT2: return AK_FLOAT2;
    case MATTR_B_FLOAT3: return AK_FLOAT3;
    case MATTR_B_BYTE_COLOR: return AK_BYTE_COLOR;
    case MATTR_B_COLOR: return AK_COLOR;
    case MATTR_B_QUAT: return AK_QUAT;
    default: return a->is_color ? AK_COLOR : a->comps == 1 ? AK_FLOAT : a->comps == 2 ? AK_FLOAT2 : a->comps == 3 ? AK_FLOAT3 : AK_COLOR;
    }
}

// Name of a layer in this version ("uv_seam" in 5.x, ".uv_seam" before): the template's when it has it.
static const char* seam_name(Exp* e, bool storage) {
    if (storage) return blend_ok(tpl_mesh_attr(e, ".uv_seam")) ? ".uv_seam" : "uv_seam";
    return blend_ok(tpl_mesh_layer(e, "edata|edge_data", "uv_seam")) ? "uv_seam" : ".uv_seam";
}

// Shape keys: a Key ID (Blender's BKE_key_add for a mesh: 3 floats per element) with a KeyBlock per key holding its
// absolute positions; the reference key is the first.
static uint64_t write_key(Exp* e, int mesh_index, uint64_t mesh_addr) {
    BlendWriter* w = &e->w;
    const Mesh* m = &e->s->meshes[mesh_index];
    const ShapeKeys* sk = m->sk;
    BwRef key = bw_new_id(w, ID_KE, "Key");
    if (!bw_ok(key)) return 0;
    bw_set_id_name(key, "KE", sk->name[0] ? sk->name : "Key");
    bw_set_i(bw_member(key, "id"), "us", 1);
    char elem[32] = { 3, 4, 0 }; // KEYELEM_FLOAT_LEN_COORD floats of IPO_FLOAT
    BwRef es = bw_member(key, "elemstr");
    if (bw_ok(es)) memcpy(es.p, elem, 3);
    else for (int i = 0; i < 3; i++) bw_set_num(key, "elemstr", i, elem[i]);
    bw_set_i(key, "elemsize", 12);
    bw_set_ptr(key, "from", 0, mesh_addr);
    bw_set_i(key, "type", sk->use_relative ? 1 : 0); // KEY_RELATIVE / KEY_NORMAL
    bw_set_f(key, "ctime", sk->eval_time);
    bw_set_i(key, "totkey", sk->count);
    uint32_t nv = m->vert_count;
    vec3* p = malloc(sizeof *p * (nv ? nv : 1));
    uint64_t first = 0;
    for (int k = 0; k < sk->count; k++) {
        const ShapeKey* t = &sk->keys[k];
        BwRef kb = bw_new(w, "KeyBlock", 1);
        bw_set_str(kb, "name", t->name);
        bw_set_str(kb, "vgroup", t->vgroup);
        bw_set_f(kb, "pos", t->pos);
        bw_set_f(kb, "curval", t->value);
        bw_set_i(kb, "type", t->interp);
        bw_set_i(kb, "relative", t->relative);
        bw_set_i(kb, "flag", (t->mute ? 1 : 0) | (t->lock_shape ? 8 : 0)); // KEYBLOCK_MUTE, KEYBLOCK_LOCKED_SHAPE
        bw_set_i(kb, "totelem", nv);
        bw_set_i(kb, "uid", k + 1);
        bw_set_f(kb, "slidermin", t->slider_min);
        bw_set_f(kb, "slidermax", t->slider_max);
        shapekey_positions(m, k, p);
        bw_set_ptr(kb, "data", 0, nv ? bw_raw(w, p, sizeof *p * nv, NULL) : 0);
        bw_list_append(key, "block", kb);
        if (!first) first = kb.addr;
    }
    free(p);
    bw_set_ptr(key, "refkey", 0, first);
    bw_set_i(key, "uidgen", sk->count + 1);
    e->ke_addr[mesh_index] = key.addr;
    e->rep->shape_keys += sk->count;
    return key.addr;
}

static uint64_t write_mesh(Exp* e, int mesh_index, const Object* first_user) {
    BlendWriter* w = &e->w;
    const Mesh* m = &e->s->meshes[mesh_index];
    BwRef me = bw_clone_id(w, "METplMeshData",
                           "Mesh.vertex_group_names Mesh.mat .layers Mesh.poly_offset_indices Mesh.face_offset_indices "
                           "AttributeStorage.dna_attributes",
                           NULL, NULL);
    bw_set_id_name(me, "ME", first_user->name);
    exp_write_owner_props(e, bw_member(me, "id"), "properties", (int)(first_user - e->s->objects), TL_PROP_DATA);
    uint32_t nv = m->vert_count, ne = m->edge_count + m->loose_count, nf = m->face_count, nl = m->loop_count; // loose last
    bw_set_i(me, "totvert|verts_num", nv);
    bw_set_i(me, "totedge|edges_num", ne);
    bw_set_i(me, "totpoly|faces_num", nf);
    bw_set_i(me, "totloop|corners_num", nl);
    // Face offsets
    int32_t* offs = malloc(sizeof(int32_t) * ((size_t)nf + 1));
    for (uint32_t f = 0; f < nf; f++) offs[f] = (int32_t)m->face_start[f];
    offs[nf] = (int32_t)nl;
    bw_set_ptr(me, "poly_offset_indices|face_offset_indices", 0, nf ? bw_raw(w, offs, sizeof(int32_t) * ((size_t)nf + 1), NULL) : 0);
    free(offs);
    // Edges, corners
    int32_t* edges = malloc(sizeof(int32_t) * 2 * ((size_t)ne + 1));
    for (uint32_t i = 0; i < ne; i++) {
        const uint32_t* ev = i < m->edge_count ? m->edges[i] : m->loose[i - m->edge_count];
        edges[2 * i] = (int32_t)ev[0];
        edges[2 * i + 1] = (int32_t)ev[1];
    }
    uint32_t* corner_edge = mesh_loop_edges(m);
    int32_t* corner_vert = malloc(sizeof(int32_t) * ((size_t)nl + 1));
    for (uint32_t l = 0; l < nl; l++) corner_vert[l] = (int32_t)m->loops[l];
    // Seams, pins, flat faces, material slots
    uint8_t* seam = calloc((size_t)ne + 1, 1);
    bool any_seam = false;
    for (uint32_t i = 0; i < m->edge_count; i++)
        if (mesh_edge_seam(m, i)) seam[i] = 1, any_seam = true;
    uint8_t* pin = calloc((size_t)nl + 1, 1);
    bool any_pin = false;
    for (uint32_t l = 0; l < nl && m->lflag; l++)
        if (m->lflag[l] & MESH_LOOP_UV_PIN) pin[l] = 1, any_pin = true;
    // Smooth shading: flat faces as "sharp_face", sharp edges as "sharp_edge". Auto smooth: 4.0 keeps it on the mesh
    // (ME_AUTOSMOOTH + smoothresh, sharp edges count only with it); later versions do it with a modifier, so the
    // edges over the angle are written sharp instead.
    bool old_auto = bw_has(me, "smoothresh");
    uint8_t* sharp = calloc((size_t)nf + 1, 1);
    bool flat = false;
    for (uint32_t f = 0; f < nf; f++) {
        sharp[f] = mesh_face_smooth(m, f) ? 0 : 1;
        flat = flat || sharp[f];
    }
    uint8_t* sharp_e = calloc((size_t)ne + 1, 1);
    bool any_sharp = false;
    for (uint32_t i = 0; i < m->edge_count; i++) // eflag has the face edges; the loose ones come after
        if (mesh_edge_sharp(m, i)) sharp_e[i] = 1, any_sharp = true;
    bool marked_sharp = any_sharp;
    if (m->auto_smooth && !old_auto && corner_edge) {
        uint32_t* ef = malloc(sizeof *ef * 2 * ((size_t)ne + 1));
        uint8_t* uses = calloc((size_t)ne + 1, 1);
        float cos_lim = cosf(m->auto_smooth_angle);
        for (uint32_t f = 0; ef && uses && f < nf; f++)
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t ei = corner_edge[m->face_start[f] + k];
                if (ei >= ne) continue;
                if (uses[ei] < 2) ef[2 * ei + uses[ei]] = f;
                if (uses[ei] < 3) uses[ei]++;
            }
        for (uint32_t i = 0; ef && uses && i < ne; i++)
            if (uses[i] == 2 && v3_dot(mesh_face_normal(m, ef[2 * i]), mesh_face_normal(m, ef[2 * i + 1])) < cos_lim)
                sharp_e[i] = 1, any_sharp = true;
        free(ef);
        free(uses);
    }
    int32_t* matidx = calloc((size_t)nf + 1, sizeof(int32_t));
    bool any_mat = false;
    int slots = first_user->slot_count;
    for (uint32_t f = 0; f < nf && m->face_mat; f++) { // the faces' slots as they are (Blender keeps an index past the
        int v = m->face_mat[f];                        // slots too: it draws with the last one)
        matidx[f] = v;
        if (v) any_mat = true;
    }
    float* pos = malloc(sizeof(float) * 3 * ((size_t)nv + 1));
    for (uint32_t i = 0; i < nv; i++) {
        pos[3 * i] = m->co[i].x;
        pos[3 * i + 1] = m->co[i].y;
        pos[3 * i + 2] = m->co[i].z;
    }
    bool storage = bw_has(me, "attribute_storage");
    // Face strengths (the Weighted Normal's Face Influence): Blender's attribute, -16384 / 0 / 16384
    int32_t* strength = NULL;
    for (uint32_t f = 0; f < nf && !strength; f++)
        if (mesh_face_strength(m, f) != MESH_STRENGTH_MEDIUM) strength = calloc((size_t)nf + 1, sizeof(int32_t));
    for (uint32_t f = 0; strength && f < nf; f++) {
        MeshFaceStrength fs = mesh_face_strength(m, f);
        strength[f] = fs == MESH_STRENGTH_WEAK ? -16384 : fs == MESH_STRENGTH_STRONG ? 16384 : 0;
    }
    // The UV map by its name (none when it was removed)
    bool has_uv = mesh_has_uv(m);
    char pin_name[80];
    snprintf(pin_name, sizeof pin_name, ".pn.%s", mesh_uv_name(m));
    // The named attributes (generic, more UV maps, colors, custom normals: mesh_attr.h), valid and in Tlender's order
    int nxa = m->attrs ? m->attrs->count : 0;
    ExpAttr* vattr = calloc((size_t)nxa + 1, sizeof *vattr);
    ExpAttr* eattr = calloc((size_t)nxa + 5, sizeof *eattr);
    ExpAttr* fattr = calloc((size_t)nxa + 3, sizeof *fattr);
    ExpAttr* lattr = calloc((size_t)nxa + 4, sizeof *lattr);
    void** xbuf = calloc((size_t)nxa + 1, sizeof *xbuf);
    ExpAttr* seq = calloc((size_t)nxa + 3, sizeof *seq); // 5.x: the UV maps and named attributes in the file's order
    int nva = 0, nea = 0, nfa = 0, nla = 0, nxb = 0, nseq = 0;
    vattr[nva++] = (ExpAttr){ "position", DOM_POINT, AK_FLOAT3, pos, nv, "vec3f" };
    eattr[nea++] = (ExpAttr){ ".edge_verts", DOM_EDGE, AK_INT32_2D, edges, ne, "vec2i" };
    if (any_seam) eattr[nea++] = (ExpAttr){ seam_name(e, storage), DOM_EDGE, AK_BOOL, seam, ne, NULL };
    if (any_sharp) eattr[nea++] = (ExpAttr){ "sharp_edge", DOM_EDGE, AK_BOOL, sharp_e, ne, NULL };
    // Edge creases and bevel weights (the face edges'; the loose ones come after, at 0)
    float* evals[2] = { NULL, NULL };
    for (int kind = 0; kind < 2; kind++) {
        const float* src = kind ? m->ebweight : m->ecrease;
        bool any = false;
        for (uint32_t i = 0; src && i < m->edge_count && !any; i++) any = src[i] != 0.0f;
        if (!any) continue;
        evals[kind] = calloc((size_t)ne + 1, sizeof(float));
        if (!evals[kind]) continue;
        memcpy(evals[kind], src, sizeof(float) * m->edge_count);
        eattr[nea++] = (ExpAttr){ kind ? "bevel_weight_edge" : "crease_edge", DOM_EDGE, AK_FLOAT, evals[kind], ne, NULL };
    }
    if (any_mat) fattr[nfa++] = (ExpAttr){ "material_index", DOM_FACE, AK_INT32, matidx, nf, "MIntProperty" };
    if (flat) fattr[nfa++] = (ExpAttr){ "sharp_face", DOM_FACE, AK_BOOL, sharp, nf, NULL };
    if (strength) fattr[nfa++] = (ExpAttr){ "__mod_weightednormals_faceweight", DOM_FACE, AK_INT32, strength, nf, "MIntProperty" };
    lattr[nla++] = (ExpAttr){ ".corner_vert", DOM_CORNER, AK_INT32, corner_vert, nl, "MIntProperty" };
    lattr[nla++] = (ExpAttr){ ".corner_edge", DOM_CORNER, AK_INT32, corner_edge, nl, "MIntProperty" };
    const char* active_uv = has_uv ? mesh_uv_name(m) : "";
    int nva0 = nva, nea0 = nea, nfa0 = nfa, nla0 = nla; // the base attributes (positions, edges, corners...)
    const char *def_color = "", *act_color = "";
    int uv_index = 0, main_uv = -1, act_uv = -1;
    for (int pass = 0; pass < 3; pass++) // the UV maps before the main one, the main one (and its pins), the others
        for (int i = (pass == 1 ? nxa - 1 : 0); i < nxa; i++) {
            if (pass == 1) {
                if (has_uv) {
                    main_uv = uv_index++;
                    lattr[nla++] = (ExpAttr){ mesh_uv_name(m), DOM_CORNER, AK_FLOAT2, m->uv, nl, "vec2f", 0, 0 };
                    seq[nseq++] = lattr[nla - 1];
                }
                if (any_pin && has_uv) lattr[nla++] = (ExpAttr){ pin_name, DOM_CORNER, AK_BOOL, pin, nl, NULL, 0, 0 };
                if (any_pin && has_uv) seq[nseq++] = lattr[nla - 1];
                break;
            }
            const MeshAttr* a = &m->attrs->items[i];
            if (!mesh_attr_find(m, a->name) || a->name[0] == '.') continue;
            int kind = attr_kind_of(a);
            bool uv = a->domain == MESH_ATTR_CORNER && kind == AK_FLOAT2;
            if (uv && (pass == 0) != ((a->flags & MATTR_UV_BEFORE_MAIN) != 0)) continue;
            if (!uv && pass == 0) continue;
            if (a->domain == MESH_ATTR_EDGE && a->count != ne) continue;
            if (any_sharp && strcmp(a->name, "sharp_edge") == 0) continue; // the shading's own (written above)
            if (kind == AK_INT16_2D && !storage) kind = AK_INT32_2D; // 4.x has no int16 pairs but the custom normals
            void* buf = attr_bytes(a, kind);
            if (!buf) continue;
            xbuf[nxb++] = buf;
            const char* nm = kind == AK_CUSTOM_NORMAL && !storage ? "" : a->name;
            ExpAttr x = { nm, a->domain == MESH_ATTR_POINT ? DOM_POINT : a->domain == MESH_ATTR_CORNER ? DOM_CORNER
                           : a->domain == MESH_ATTR_FACE ? DOM_FACE : DOM_EDGE, kind, buf, a->count,
                           kind == AK_FLOAT2 ? "vec2f" : kind == AK_FLOAT3 ? "vec3f" : kind == AK_INT32 ? "MIntProperty" : NULL, 0, 0 };
            if (uv) {
                if (a->flags & MATTR_ACTIVE_UV) act_uv = uv_index, active_uv = a->name;
                uv_index++;
            }
            if (a->is_color && (a->flags & MATTR_DEFAULT_COLOR) && !def_color[0]) def_color = a->name;
            if (a->is_color && (a->flags & MATTR_ACTIVE_COLOR) && !act_color[0]) act_color = a->name;
            seq[nseq++] = x;
            if (x.domain == DOM_POINT) vattr[nva++] = x;
            else if (x.domain == DOM_EDGE) eattr[nea++] = x;
            else if (x.domain == DOM_FACE) fattr[nfa++] = x;
            else lattr[nla++] = x;
        }
    for (int k = 0; k < nla; k++) // 4.x: the UV maps' active and render layer (among the UV maps)
        if (lattr[k].kind == AK_FLOAT2) {
            lattr[k].active = act_uv >= 0 ? act_uv : main_uv >= 0 ? main_uv : 0;
            lattr[k].active_rnd = main_uv >= 0 ? main_uv : 0;
        }
    const MeshAttr* fc = mesh_attr_first_color(m); // Tlender's default color: the first one
    if (!def_color[0] && fc) def_color = fc->name;
    if (!act_color[0]) act_color = def_color;
    bool has_cnor = mesh_has_custom_normals(m);

    // Vertex groups: names on the mesh, weights as MDeformVert (one MDeformWeight block per vertex, as Blender writes)
    bw_list_clear(me, "vertex_group_names");
    uint64_t dvert = 0;
    if (m->vgroup_count > 0) {
        for (int g = 0; g < m->vgroup_count; g++) {
            BwRef dg = exp_proto(e, "bDeformGroup", NULL);
            bw_set_str(dg, "name", m->vgroups[g].name);
            bw_list_append(me, "vertex_group_names", dg);
        }
        bw_set_i(me, "vertex_group_active_index", m->vgroup_active + 1);
        BwRef dv = bw_new(w, "MDeformVert", nv ? nv : 1);
        const BlendStruct* dws = bw_struct(w, "MDeformWeight");
        int dw_sdna = dws ? (int)(dws - w->tpl->structs) : 0;
        (void)dw_sdna;
        float* wv = malloc(sizeof(float) * (size_t)m->vgroup_count);
        int* wg = malloc(sizeof(int) * (size_t)m->vgroup_count);
        for (uint32_t i = 0; i < nv; i++) {
            int n = 0;
            for (int g = 0; g < m->vgroup_count; g++) {
                float x = m->vgroups[g].w ? m->vgroups[g].w[i] : 0.0f;
                if (x > 0.0f) {
                    wg[n] = g;
                    wv[n++] = x;
                }
            }
            BwRef d = bw_elem(dv, i);
            bw_set_i(d, "totweight", n);
            if (!n) continue;
            BwRef dwa = bw_new(w, "MDeformWeight", (size_t)n);
            for (int k = 0; k < n; k++) {
                BwRef x = bw_elem(dwa, (size_t)k);
                bw_set_i(x, "def_nr", wg[k]);
                bw_set_f(x, "weight", wv[k]);
            }
            bw_set_ptr(d, "dw", 0, dwa.addr);
        }
        free(wv);
        free(wg);
        dvert = dv.addr;
    }

    if (storage) {
        ExpAttr* all = calloc((size_t)(nva + nea + nfa + nla) + 1, sizeof *all);
        int na = 0;
        for (int k = 0; k < nva0; k++) all[na++] = vattr[k];
        for (int k = 0; k < nea0; k++) all[na++] = eattr[k];
        for (int k = 0; k < nfa0; k++) all[na++] = fattr[k];
        for (int k = 0; k < nla0; k++) all[na++] = lattr[k];
        for (int k = 0; k < nseq; k++) all[na++] = seq[k];
        write_attribute_storage(e, me, all, na);
        free(all);
        // vdata keeps only the deform weights; the other CustomData stay empty
        write_customdata(e, me, "vdata|vert_data", NULL, 0, dvert, nv);
        write_customdata(e, me, "edata|edge_data", NULL, 0, 0, 0);
        write_customdata(e, me, "pdata|face_data", NULL, 0, 0, 0);
        write_customdata(e, me, "ldata|corner_data", NULL, 0, 0, 0);
        bw_set_str(me, "active_uv_map_attribute", active_uv);
        bw_set_str(me, "default_uv_map_attribute", has_uv ? mesh_uv_name(m) : "");
    } else {
        write_customdata(e, me, "vdata|vert_data", vattr, nva, dvert, nv);
        write_customdata(e, me, "edata|edge_data", eattr, nea, 0, 0);
        write_customdata(e, me, "pdata|face_data", fattr, nfa, 0, 0);
        write_customdata(e, me, "ldata|corner_data", lattr, nla, 0, 0);
        if (bw_has(me, "active_uv_map_attribute")) {
            bw_set_str(me, "active_uv_map_attribute", active_uv);
            bw_set_str(me, "default_uv_map_attribute", has_uv ? mesh_uv_name(m) : "");
        }
    }
    // The color attributes' default (render) and active ones
    if (bw_has(me, "default_color_attribute")) bw_set_str(me, "default_color_attribute", def_color);
    if (bw_has(me, "active_color_attribute")) bw_set_str(me, "active_color_attribute", act_color);
    bw_set_i(me, "act_face", -1);
    bw_set_i(me, "attributes_active_index", -1);
    // ME_AUTOSMOOTH (4.0): without it the sharp edges don't shade, nor does the Weighted Normal modifier work
    bool autos = old_auto && (m->auto_smooth || marked_sharp || m->wn.on || has_cnor); // (custom normals need it too)
    bw_set_flag(me, "flag", 1 << 5, autos);
    if (autos) bw_set_f(me, "smoothresh", m->auto_smooth ? m->auto_smooth_angle : TL_PI);
    // Material slots (data-linked): the first user's
    if (slots > 0) {
        uint64_t mats[TL_MAX_SLOTS];
        for (int k = 0; k < slots; k++) {
            int mi = first_user->mat_slots[k];
            mats[k] = (mi >= 0 && mi < e->s->material_count && e->ma_addr) ? e->ma_addr[mi] : 0;
        }
        bw_set_ptr(me, "mat", 0, bw_ptr_array(w, mats, (size_t)slots));
    } else {
        bw_set_ptr(me, "mat", 0, 0);
    }
    bw_set_i(me, "totcol", slots);
    free(edges);
    free(corner_edge);
    free(corner_vert);
    free(seam);
    free(pin);
    free(sharp);
    free(sharp_e);
    free(matidx);
    free(strength);
    free(pos);
    for (int k = 0; k < nxb; k++) free(xbuf[k]);
    free(xbuf);
    free(seq);
    free(evals[0]);
    free(evals[1]);
    free(vattr);
    free(eattr);
    free(fattr);
    free(lattr);
    if (m->sk && m->sk->count) bw_set_ptr(me, "key", 0, write_key(e, mesh_index, me.addr));
    else bw_set_ptr(me, "key", 0, 0);
    id_set_users(me, 1);
    e->rep->meshes++;
    return me.addr;
}

// ---------------------------------------------------------------------------
// Cameras, lights
// ---------------------------------------------------------------------------

static uint64_t write_camera(Exp* e, const Object* o) {
    BwRef ca = bw_clone_id(&e->w, "CATplCamData", "Camera.dof.focus_object", NULL, NULL);
    bw_set_id_name(ca, "CA", o->name);
    exp_write_owner_props(e, bw_member(ca, "id"), "properties", (int)(o - e->s->objects), TL_PROP_DATA);
    const CameraSettings* c = &o->cam; // camera.h: the DNA's values and flag bits
    bw_set_f(ca, "lens", o->cam_lens_mm);
    bw_set_i(ca, "type", c->type);
    bw_set_i(ca, "lens_unit", c->lens_unit);
    bw_set_f(ca, "sensor_x", c->sensor_w);
    bw_set_f(ca, "sensor_y", c->sensor_h);
    bw_set_i(ca, "sensor_fit", c->sensor_fit);
    bw_set_f(ca, "clip_start|clipsta", c->clip_start);
    bw_set_f(ca, "clip_end|clipend", c->clip_end);
    bw_set_f(ca, "ortho_scale", c->ortho_scale);
    bw_set_f(ca, "shiftx|shift_x", c->shift_x);
    bw_set_f(ca, "shifty|shift_y", c->shift_y);
    bw_set_i(ca, "panorama_type", c->pano_type);
    bw_set_f(ca, "fisheye_fov", c->fisheye_fov);
    bw_set_f(ca, "fisheye_lens", c->fisheye_lens);
    bw_set_f(ca, "latitude_min", c->lat_min);
    bw_set_f(ca, "latitude_max", c->lat_max);
    bw_set_f(ca, "longitude_min", c->lon_min);
    bw_set_f(ca, "longitude_max", c->lon_max);
    static const char* const poly[5] = { "fisheye_polynomial_k0", "fisheye_polynomial_k1", "fisheye_polynomial_k2",
                                         "fisheye_polynomial_k3", "fisheye_polynomial_k4" };
    for (int i = 0; i < 5; i++) bw_set_f(ca, poly[i], c->poly_k[i]);
    bool cyl = bw_set_f(ca, "central_cylindrical_range_u_min", c->cyl_u_min); // Blender 4.2+
    bw_set_f(ca, "central_cylindrical_range_u_max", c->cyl_u_max);
    bw_set_f(ca, "central_cylindrical_range_v_min", c->cyl_v_min);
    bw_set_f(ca, "central_cylindrical_range_v_max", c->cyl_v_max);
    bw_set_f(ca, "central_cylindrical_radius", c->cyl_radius);
    if (!cyl && c->type == CAM_PANO && c->pano_type == CAM_PANO_CENTRAL_CYLINDRICAL) { // the version doesn't have it
        bw_set_i(ca, "panorama_type", CAM_PANO_EQUIRECT);
        e->rep->approx_cameras++;
    }
    bw_set_f(ca, "drawsize", c->display_size);
    bw_set_i(ca, "flag", (long long)((c->flags & 0xffff & ~(uint32_t)CAM_DNA_ANGLETOGGLE) | (c->lens_unit == CAM_LENS_FOV ? CAM_DNA_ANGLETOGGLE : 0)));
    bw_set_i(ca, "dtx", (long long)c->guides);
    bw_set_f(ca, "passepartalpha", c->passepartout_alpha);
    BwRef dof = bw_member(ca, "dof");
    bw_set_flag(dof, "flag", 1, c->use_dof); // CAM_DOF_ENABLED
    bw_set_f(dof, "focus_distance", c->focus_distance);
    bw_set_f(dof, "aperture_fstop", c->fstop);
    bw_set_i(dof, "aperture_blades", c->blades);
    bw_set_f(dof, "aperture_rotation", c->blade_rotation);
    bw_set_f(dof, "aperture_ratio", c->aperture_ratio);
    uint64_t focus = 0;
    for (int i = 0; c->focus_object[0] && i < e->s->object_count && !focus; i++)
        if (e->export_ob[i] && strcmp(e->s->objects[i].name, c->focus_object) == 0) focus = e->ob_addr[i];
    bw_set_ptr(dof, "focus_object", 0, focus);
    bw_set_str(dof, "focus_subtarget", focus ? c->focus_bone : "");
    exp_camera_refs(e, o, ca); // the background images (blend_export_refimage.c)
    id_set_users(ca, 1);
    e->rep->cameras++;
    return ca.addr;
}

static uint64_t write_light(Exp* e, const Object* o) {
    static const char* const tpl[] = { "LATplPointData", "LATplSunData", "LATplSpotData", "LATplAreaData" };
    int t = o->light_type >= 0 && o->light_type <= 3 ? o->light_type : 0;
    BwRef la = bw_clone_id(&e->w, tpl[t], NULL, NULL, NULL);
    bw_set_id_name(la, "LA", o->name);
    exp_write_owner_props(e, bw_member(la, "id"), "properties", (int)(o - e->s->objects), TL_PROP_DATA);
    static const int types[] = { 0, 1, 2, 4 };
    bw_set_i(la, "type", types[t]);
    bw_set_f(la, "energy", o->light_power_w);
    if (bw_has(la, "energy_new")) bw_set_f(la, "energy_new", o->light_power_w);
    bw_set_f(la, "r", o->light_color[0]);
    bw_set_f(la, "g", o->light_color[1]);
    bw_set_f(la, "b", o->light_color[2]);
    bw_set_f(la, "radius", o->light_radius);
    bw_set_f(la, "spotsize", o->light_spot_size);
    bw_set_f(la, "spotblend", o->light_spot_blend);
    bw_set_f(la, "sun_angle", o->light_angle);
    static const int shapes[] = { 0, 1, 4, 5 };
    bw_set_i(la, "area_shape", shapes[o->light_shape >= 0 && o->light_shape <= 3 ? o->light_shape : 0]);
    bw_set_f(la, "area_size", o->light_size);
    bw_set_f(la, "area_sizey", o->light_size_y);
    exp_light_settings(e, la, o); // shadows, temperature, exposure, Normalize, spread (blend_export_light.c)
    id_set_users(la, 1);
    e->rep->lights++;
    return la.addr;
}

// ---------------------------------------------------------------------------
// Curves
// ---------------------------------------------------------------------------

static int exp_object_named(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// A curve slot as Blender's legacy Curve (CU_LEGACY): its settings and the Nurb list (BezTriple for Bezier splines,
// BPoint with the weight in vec[3] otherwise; NURBS with their knots, which Blender reads from the file).
static uint64_t write_curve(Exp* e, int ci, const Object* first_user) {
    BlendWriter* w = &e->w;
    const Scene* s = e->s;
    const Curve* cu = &s->curves[ci];
    BlendRef tnurb = blend_list_first(bw_tpl_id_ref(w, "CUTplCurveData"), "nurb");
    BlendRef tbez = blend_deref(tnurb, "bezt");
    BwRef c = bw_clone_id(w, "CUTplCurveData", "Curve.nurb Curve.mat Curve.key Curve.adt Curve.bevobj Curve.taperobj", NULL,
                          NULL);
    if (!bw_ok(c)) return 0;
    bw_set_id_name(c, "CU", first_user->name);
    bw_list_clear(c, "nurb");
    bw_set_flag(c, "flag", 1, cu->is_3d);                                 // CU_3D
    bw_set_flag(c, "flag", 2, (cu->fill & CURVE_FILL_FRONT) != 0);        // CU_FRONT
    bw_set_flag(c, "flag", 4, (cu->fill & CURVE_FILL_BACK) != 0);         // CU_BACK
    bw_set_flag(c, "flag", 8, cu->path);                                  // CU_PATH
    bw_set_flag(c, "flag", 16, cu->path_follow);                          // CU_FOLLOW
    bw_set_flag(c, "flag", 128, cu->path_stretch);                        // CU_STRETCH
    bw_set_flag(c, "flag", 4096, cu->path_radius);                        // CU_PATH_RADIUS
    bw_set_flag(c, "flag", 16384, cu->fill_caps);                         // CU_FILL_CAPS
    bw_set_flag(c, "flag", 32768, cu->map_taper);                         // CU_MAP_TAPER
    static const int twist[] = { 0, 3, 4 };                               // Z-up, Minimum, Tangent
    bw_set_i(c, "twist_mode", twist[cu->twist_mode <= CURVE_TWIST_TANGENT ? cu->twist_mode : CURVE_TWIST_MINIMUM]);
    bw_set_f(c, "twist_smooth", cu->twist_smooth);
    bw_set_i(c, "pathlen", cu->path_duration);
    bw_set_i(c, "bevresol", cu->bevel_res);
    bw_set_i(c, "resolu", cu->resolu);
    bw_set_i(c, "resolu_ren", cu->resolu_ren);
    bw_set_f(c, "extrude|ext1", cu->extrude);
    bw_set_f(c, "bevel_radius|ext2", cu->bevel_depth);
    if (bw_has(c, "offset")) bw_set_f(c, "offset", cu->offset);
    else bw_set_f(c, "width", cu->offset + 1.0f);
    int bev = cu->bevel_mode == CURVE_BEVEL_OBJECT ? exp_object_named(s, cu->bevel_object) : -1;
    int tap = exp_object_named(s, cu->taper_object);
    bw_set_i(c, "bevel_mode", cu->bevel_mode == CURVE_BEVEL_OBJECT ? 1 : 0);
    bw_set_ptr(c, "bevobj", 0, bev >= 0 ? e->ob_addr[bev] : 0);
    bw_set_ptr(c, "taperobj", 0, tap >= 0 ? e->ob_addr[tap] : 0);
    bw_set_i(c, "taper_radius_mode", cu->taper_mode == CURVE_TAPER_MULTIPLY ? 1 : (cu->taper_mode == CURVE_TAPER_ADD ? 2 : 0));
    if (bw_has(c, "actnu")) bw_set_i(c, "actnu", cu->active_spline);
    if (bw_has(c, "actvert")) bw_set_i(c, "actvert", cu->active_point);
    for (int k = 0; k < cu->spline_count; k++) {
        const CurveSpline* sp = &cu->splines[k];
        if (sp->count <= 0) continue;
        BwRef nu = blend_ok(tnurb) ? bw_clone(w, tnurb, 0, "Nurb.next Nurb.prev Nurb.bezt Nurb.bp Nurb.knotsu Nurb.knotsv",
                                              NULL, NULL)
                                   : bw_new(w, "Nurb", 1);
        bw_set_i(nu, "type", sp->type);
        bw_set_i(nu, "pntsu", sp->count);
        bw_set_i(nu, "pntsv", 1);
        bw_set_i(nu, "orderu", sp->order);
        bw_set_i(nu, "orderv", 1);
        bw_set_i(nu, "resolu", sp->resolu);
        bw_set_i(nu, "resolv", sp->resolu);
        bw_set_i(nu, "flagu", (sp->cyclic ? 1 : 0) | (sp->endpoint ? 2 : 0) | (sp->bezier ? 4 : 0));
        bw_set_i(nu, "flagv", 0);
        bw_set_i(nu, "mat_nr", sp->mat);
        bw_set_i(nu, "flag", sp->smooth ? 1 : 0); // CU_SMOOTH
        bw_set_i(nu, "tilt_interp", sp->tilt_interp);
        bw_set_i(nu, "radius_interp", sp->radius_interp);
        bw_set_ptr(nu, "bezt", 0, 0);
        bw_set_ptr(nu, "bp", 0, 0);
        bw_set_ptr(nu, "knotsu", 0, 0);
        bw_set_ptr(nu, "knotsv", 0, 0);
        if (sp->type == CURVE_BEZIER) {
            BwRef bz = bw_new(w, "BezTriple", (size_t)sp->count);
            for (int j = 0; j < sp->count; j++) {
                const CurvePoint* p = &sp->pts[j];
                BwRef bt = bw_elem(bz, (size_t)j);
                if (blend_ok(tbez)) memcpy(bt.p, tbez.p, (size_t)bt.st->size);
                float vec[9] = { p->h1.x, p->h1.y, p->h1.z, p->co.x, p->co.y, p->co.z, p->h2.x, p->h2.y, p->h2.z };
                bw_set_fv(bt, "vec", vec, 9);
                bw_set_i(bt, "h1", p->ht1);
                bw_set_i(bt, "h2", p->ht2);
                bw_set_f(bt, "tilt|alfa", p->tilt);
                bw_set_f(bt, "radius", p->radius);
                bw_set_i(bt, "f1", (p->sel & CURVE_SEL_H1) ? 1 : 0);
                bw_set_i(bt, "f2", (p->sel & CURVE_SEL_KNOT) ? 1 : 0);
                bw_set_i(bt, "f3", (p->sel & CURVE_SEL_H2) ? 1 : 0);
                bw_set_i(bt, "hide", p->hide ? 1 : 0);
            }
            bw_set_ptr(nu, "bezt", 0, bz.addr);
        } else {
            BwRef bp = bw_new(w, "BPoint", (size_t)sp->count);
            for (int j = 0; j < sp->count; j++) {
                const CurvePoint* p = &sp->pts[j];
                BwRef b = bw_elem(bp, (size_t)j);
                float vec[4] = { p->co.x, p->co.y, p->co.z, sp->type == CURVE_NURBS ? p->w : 1.0f };
                bw_set_fv(b, "vec", vec, 4);
                bw_set_f(b, "tilt|alfa", p->tilt);
                bw_set_f(b, "radius", p->radius);
                bw_set_i(b, "f1", p->sel ? 1 : 0);
                bw_set_i(b, "hide", p->hide ? 1 : 0);
                if (bw_has(b, "weight")) bw_set_f(b, "weight", 1.0f); // the soft body goal weight
            }
            bw_set_ptr(nu, "bp", 0, bp.addr);
            if (sp->type == CURVE_NURBS) {
                int nk = sp->count + sp->order + (sp->cyclic ? sp->order - 1 : 0);
                float* kn = calloc((size_t)nk, sizeof(float));
                if (kn) {
                    spline_knots(sp, kn, nk);
                    bw_set_ptr(nu, "knotsu", 0, bw_raw(w, kn, sizeof(float) * (size_t)nk, NULL));
                    free(kn);
                }
            }
        }
        bw_list_append(c, "nurb", nu);
    }
    // Material slots (data-linked): the first user's
    int slots = first_user->slot_count;
    if (slots > 0) {
        uint64_t mats[TL_MAX_SLOTS];
        for (int k = 0; k < slots; k++) {
            int mi = first_user->mat_slots[k];
            mats[k] = (mi >= 0 && mi < s->material_count && e->ma_addr) ? e->ma_addr[mi] : 0;
        }
        bw_set_ptr(c, "mat", 0, bw_ptr_array(w, mats, (size_t)slots));
    } else {
        bw_set_ptr(c, "mat", 0, 0);
    }
    bw_set_i(c, "totcol", slots);
    id_set_users(c, 1);
    e->rep->curves++;
    return c.addr;
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

// A Lattice object (lattice_object.h: here a mesh of control points) as Blender's Lattice datablock: the points in
// `def`, at rest in the unit cube (fu -0.5, du 1 / (points - 1)).
static uint64_t write_lattice(Exp* e, const Object* o) {
    BlendWriter* w = &e->w;
    const Mesh* m = &e->s->meshes[o->mesh];
    BwRef lt = bw_new_id(w, ID_LT, "Lattice");
    if (!bw_ok(lt)) return 0;
    bw_set_id_name(lt, "LT", o->name);
    bw_set_i(bw_member(lt, "id"), "us", 1);
    static const char* const pnts[3] = { "pntsu", "pntsv", "pntsw" };
    static const char* const opnts[3] = { "opntsu", "opntsv", "opntsw" };
    static const char* const types[3] = { "typeu", "typev", "typew" };
    static const char* const first[3] = { "fu", "fv", "fw" };
    static const char* const step[3] = { "du", "dv", "dw" };
    int n[3] = { o->lattice_u, o->lattice_v, o->lattice_w };
    for (int k = 0; k < 3; k++) {
        bw_set_i(lt, pnts[k], n[k]);
        if (bw_has(lt, opnts[k])) bw_set_i(lt, opnts[k], n[k]);
        bw_set_i(lt, types[k], (o->lattice_interp >> (2 * k)) & 3);
        bw_set_f(lt, first[k], n[k] > 1 ? -0.5f : 0.0f);
        bw_set_f(lt, step[k], n[k] > 1 ? 1.0f / (float)(n[k] - 1) : 0.0f);
    }
    bw_set_i(lt, "flag", 1); // LT_GRID
    uint32_t total = (uint32_t)n[0] * (uint32_t)n[1] * (uint32_t)n[2];
    BwRef bp = bw_new(w, "BPoint", (size_t)total);
    for (uint32_t k = 0; k < total; k++) {
        BwRef b = bw_elem(bp, (size_t)k);
        vec3 p; // a cage that lost points: the missing ones at rest
        lattice_rest_point((int)(k % (uint32_t)n[0]), (int)(k / (uint32_t)n[0] % (uint32_t)n[1]), (int)(k / ((uint32_t)n[0] * (uint32_t)n[1])), n[0], n[1], n[2], &p);
        if (k < m->vert_count) p = m->co[k];
        float vec[4] = { p.x, p.y, p.z, 1.0f };
        bw_set_fv(b, "vec", vec, 4);
        bw_set_f(b, "radius", 1.0f);
        if (bw_has(b, "weight")) bw_set_f(b, "weight", 1.0f);
    }
    bw_set_ptr(lt, "def", 0, bp.addr);
    return lt.addr;
}

static const char* object_template(const Object* o) {
    if (lattice_object_valid_mesh(o)) return "OBTplEmpty"; // made a Lattice object in write_object
    switch (o->type) {
    case OBJ_MESH: return "OBTplMesh";
    case OBJ_CAMERA: return "OBTplCam";
    case OBJ_LIGHT: {
        static const char* const t[] = { "OBTplPoint", "OBTplSun", "OBTplSpot", "OBTplArea" };
        return t[o->light_type >= 0 && o->light_type <= 3 ? o->light_type : 0];
    }
    case OBJ_ARMATURE: return "OBTplArm";
    case OBJ_CURVE: return "OBTplCurve";
    default: return "OBTplEmpty";
    }
}

// The object's matrix relative to its exported parent (world when the parent is not written).
static void object_local(Exp* e, int index, vec3* loc, vec3* rot, vec3* scale, bool* keep_parent) {
    const Object* o = &e->s->objects[index];
    *keep_parent = o->parent >= 0 && o->parent < e->s->object_count && e->export_ob[o->parent];
    if (*keep_parent || o->parent < 0) {
        *loc = o->loc;
        *rot = o->rot;
        *scale = o->scale;
        if (object_has_pivots(o)) { // MI31: Blender has no pivots; the same matrix without them
            Object t = *o;
            object_pivot_clear(&t);
            *loc = t.loc;
        }
        return;
    }
    mat4 world = object_matrix(o), r;
    mat4_decompose(world, loc, &r, scale);
    *rot = mat4_to_euler_xyz(r);
}

static void write_object(Exp* e, int index) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    const Object* o = &s->objects[index];
    BwRef ob = bw_at(w, e->ob_addr[index], "Object");
    bw_set_group(w, ob);
    // Data
    uint64_t data = 0;
    bool lattice = lattice_object_valid_mesh(o);
    if (lattice) data = e->ob_data[index];
    else if (o->type == OBJ_MESH && o->mesh >= 0) data = e->me_addr[o->mesh];
    else if (o->type == OBJ_CAMERA || o->type == OBJ_LIGHT) data = e->ob_data[index];
    else if (o->type == OBJ_ARMATURE && o->armature >= 0) data = e->ar_addr[o->armature];
    else if (o->type == OBJ_CURVE && o->curve >= 0) data = e->cu_addr[o->curve];
    bw_set_ptr(ob, "data", 0, data);
    if (lattice) bw_set_i(ob, "type", 22); // OB_LATTICE
    // Transform
    vec3 loc, rot, scale;
    bool keep_parent;
    object_local(e, index, &loc, &rot, &scale, &keep_parent);
    bw_set_fv(ob, "loc", &loc.x, 3);
    bw_set_fv(ob, "rot", &rot.x, 3);
    bw_set_fv(ob, "size|scale", &scale.x, 3);
    bw_set_i(ob, "rotmode", 1); // ROT_MODE_XYZ
    float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    if (keep_parent) {
        bw_set_ptr(ob, "parent", 0, e->ob_addr[o->parent]);
        bool bone = o->parent_type == PARENT_BONE && o->parent_bone[0];
        bw_set_i(ob, "partype", bone ? 7 : 0); // PARBONE / PAROBJECT
        bw_set_str(ob, "parsubstr", bone ? o->parent_bone : "");
        bw_set_fv(ob, "parentinv", o->parent_inv.m, 16);
    } else {
        bw_set_ptr(ob, "parent", 0, 0);
        bw_set_i(ob, "partype", 0);
        bw_set_str(ob, "parsubstr", "");
        bw_set_fv(ob, "parentinv", ident, 16);
    }
    bw_set_fv(ob, "constinv", ident, 16);
    float col[4] = { o->color[0], o->color[1], o->color[2], 1.0f };
    if (o->type == OBJ_MESH || o->type == OBJ_CURVE) bw_set_fv(ob, "col|color", col, 4);
    bw_set_flag(ob, "flag", 1, o->selected); // SELECT
    bw_set_flag(ob, "visibility_flag|restrictflag", 1 << 2, o->hide_render); // OB_HIDE_RENDER
    if (o->display_type != DISPLAY_SOLID) bw_set_i(ob, "dt", o->display_type == DISPLAY_WIRE ? 2 : 1); // OB_WIRE / OB_BOUNDBOX
    if (o->type == OBJ_MESH && o->mesh >= 0 && s->meshes[o->mesh].sk && s->meshes[o->mesh].sk->count) { // shape keys
        const ShapeKeys* sk = s->meshes[o->mesh].sk;
        bw_set_i(ob, "shapenr", sk->active + 1);
        bw_set_flag(ob, "shapeflag", 1, sk->show_only);  // OB_SHAPE_LOCK
        bw_set_flag(ob, "shapeflag", 4, sk->edit_mode);  // OB_SHAPE_EDIT_MODE
    } else {
        bw_set_i(ob, "shapenr", 0);
        bw_set_i(ob, "shapeflag", 0);
    }
    if (o->type == OBJ_EMPTY) {
        bw_set_i(ob, "empty_drawtype", 2); // PLAIN_AXES
        bw_set_f(ob, "empty_drawsize", o->empty_size > 0 ? o->empty_size : 1.0f);
        exp_empty_refs(e, o, ob); // an image empty (blend_export_refimage.c)
    }
    // Material slots: object-linked where they differ from the mesh's (its first user's)
    bw_set_ptr(ob, "mat", 0, 0);
    bw_set_ptr(ob, "matbits", 0, 0);
    bw_set_i(ob, "totcol", 0);
    bw_set_i(ob, "actcol", 0);
    if ((o->type == OBJ_MESH || o->type == OBJ_CURVE) && o->slot_count > 0) {
        const Object* first = NULL;
        for (int i = 0; i < s->object_count && !first; i++)
            if (e->export_ob[i] && s->objects[i].type == o->type &&
                (o->type == OBJ_MESH ? s->objects[i].mesh == o->mesh : s->objects[i].curve == o->curve))
                first = &s->objects[i];
        bool same = first && first->slot_count == o->slot_count &&
                    memcmp(first->mat_slots, o->mat_slots, sizeof(int) * (size_t)o->slot_count) == 0;
        uint64_t mats[TL_MAX_SLOTS] = { 0 };
        char bits[TL_MAX_SLOTS] = { 0 };
        for (int k = 0; k < o->slot_count; k++) {
            if (same) continue;
            int mi = o->mat_slots[k];
            mats[k] = (mi >= 0 && mi < s->material_count && e->ma_addr) ? e->ma_addr[mi] : 0;
            bits[k] = 1;
        }
        bw_set_ptr(ob, "mat", 0, bw_ptr_array(w, mats, (size_t)o->slot_count));
        bw_set_ptr(ob, "matbits", 0, bw_raw(w, bits, (size_t)o->slot_count, NULL));
        bw_set_i(ob, "totcol", o->slot_count);
        bw_set_i(ob, "actcol", o->active_slot + 1);
    }
    // The modifier stack in its order (the Armature one keeps its settings on the object; a Mesh Sequence Cache
    // isn't written)
    bw_list_clear(ob, "modifiers");
    int mod_n = 0;
    for (int k = 0; k < s->mods.count; k++) {
        const Modifier* m = &s->mods.items[k];
        if (m->object != index || o->type != OBJ_MESH) continue;
        int uid = 0x2e5bd1 + index * 7 + 2 + mod_n * 3;
        if (m->type == MOD_ARMATURE) {
            if (!o->deform_modifier) continue;
            BwRef md = exp_proto(e, "ArmatureModifierData", NULL);
            BwRef mdh = bw_member(md, "modifier");
            bw_set_str(mdh, "name", o->deform_name[0] ? o->deform_name : "Armature");
            bw_set_ptr(md, "object", 0, ob_addr_of(e, o->deform_armature));
            int df = (int)bw_get_num(md, "deformflag", 0, 1) & ~4;
            bw_set_i(md, "deformflag", df | (o->deform_preserve_volume ? 4 : 0)); // ARM_DEF_QUATERNION: Preserve Volume
            bw_list_append(ob, "modifiers", md);
            mod_n++;
        } else if (exp_write_modifier(e, ob, m, uid))
            mod_n++;
        else if (m->type == MOD_NONLINEAR || m->type == MOD_CLUSTER || m->type == MOD_SOFT_MOD || m->type == MOD_DELTA_MUSH ||
                 m->type == MOD_WIRE || m->type == MOD_PROXIMITY_WRAP || m->type == MOD_SPLINE_WRAP)
            e->lost_deformers++;
    }
    if (o->type == OBJ_MESH && o->deform_modifier && mods_find(s, index, MOD_ARMATURE) < 0) {
        BwRef md = exp_proto(e, "ArmatureModifierData", NULL); // a stack not synced yet (mods_sync)
        BwRef mdh = bw_member(md, "modifier");
        bw_set_str(mdh, "name", o->deform_name[0] ? o->deform_name : "Armature");
        bw_set_ptr(md, "object", 0, ob_addr_of(e, o->deform_armature));
        bw_list_append(ob, "modifiers", md);
    }
    exp_write_hair_systems(e, ob, index); // the hairs on this surface: Hair particle systems (blend_export_hair.c)
    // Weighted Normal, last (as Tlender evaluates it). The templates have no instance: a new
    // WeightedNormalModifierData whose header (mode, flags) copies the template's Armature modifier.
    const Mesh* wm = o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
    if (wm && wm->wn.on) {
        BwRef md = exp_modifier_new(e, "WeightedNormalModifierData", 54, "WeightedNormal", MODF_VIEWPORT | MODF_RENDER | MODF_EDITMODE | MODF_EXPANDED,
                                    0x2e5bd1 + index * 7 + 1); // eModifierType_WeightedNormal
        if (bw_ok(md)) {
            bw_set_i(md, "mode", wm->wn.mode);
            bw_set_i(md, "weight", wm->wn.weight);
            bw_set_f(md, "thresh", wm->wn.thresh);
            bw_set_i(md, "flag", (wm->wn.keep_sharp ? 1 : 0) | (wm->wn.face_influence ? 4 : 0)); // KEEP_SHARP, FACE_INFLUENCE
            bw_list_append(ob, "modifiers", md);
        }
    }
    bw_list_clear(ob, "constraints");
    bw_set_ptr(ob, "pose", 0, 0);
    bw_set_ptr(ob, "adt", 0, 0);
    if (o->type == OBJ_ARMATURE) exp_write_pose(e, ob, index);
    exp_write_object_constraints(e, ob, index);
    exp_write_object_props(e, ob, index);
    exp_write_rigid_object(e, ob, index); // rigid body / rigid body constraint (blend_export_rigid.c)
    if (e->opt->animation) exp_write_animdata(e, ob, index);
    id_set_users(ob, 1);
    e->rep->objects++;
}

// ---------------------------------------------------------------------------
// Scene, collections, file globals
// ---------------------------------------------------------------------------

static uint64_t write_collection(Exp* e, const char* name, bool widgets) {
    BwRef gr = bw_clone_id(&e->w, "GRTplColl", "Collection.gobject Collection.children", NULL, NULL);
    bw_set_id_name(gr, "GR", name);
    for (int i = 0; i < e->s->object_count + e->extra_count && !widgets; i++) {
        uint64_t ob = i < e->s->object_count ? (e->export_ob[i] ? e->ob_addr[i] : 0) : e->extra_ob[i - e->s->object_count];
        if (!ob) continue;
        BwRef co = exp_proto(e, "CollectionObject", NULL);
        bw_set_ptr(co, "ob", 0, ob);
        bw_list_append(gr, "gobject", co);
    }
    if (widgets)
        for (int k = 0; k < 16; k++) {
            if (!e->widget_ob[k]) continue;
            BwRef co = exp_proto(e, "CollectionObject", NULL);
            bw_set_ptr(co, "ob", 0, e->widget_ob[k]);
            bw_list_append(gr, "gobject", co);
        }
    id_set_users(gr, 1);
    return gr.addr;
}

// The scene's collections (collection.h): a Collection ID for each one but the Scene Collection, with the exported
// objects linked to it and its children. The objects in no other collection and the helper objects go to the master.
// The instancing empties point to theirs (OB_DUPLICOLLECTION).
static void write_collections(Exp* e) {
    const Scene* s = e->s;
    int n = s->colls.count;
    e->coll_count = n;
    e->coll_addr = calloc((size_t)(n > 0 ? n : 1), sizeof *e->coll_addr);
    if (!e->coll_addr) return;
    for (int i = 1; i < n; i++) {
        BwRef gr = bw_clone_id(&e->w, "GRTplColl", "Collection.gobject Collection.children", NULL, NULL);
        const Collection* c = &s->colls.items[i];
        bw_set_id_name(gr, "GR", c->name);
        bw_set_flag(gr, "flag", 1 << 0, c->hide_viewport); // COLLECTION_HIDE_VIEWPORT
        bw_set_flag(gr, "flag", 1 << 1, c->hide_select);   // COLLECTION_HIDE_SELECT
        bw_set_flag(gr, "flag", 1 << 3, c->hide_render);   // COLLECTION_HIDE_RENDER
        bw_set_i(gr, "color_tag", c->color);
        bw_set_fv(gr, "dupli_ofs|instance_offset", &c->instance_offset.x, 3); // the DNA name
        id_set_users(gr, 1);
        e->coll_addr[i] = gr.addr;
    }
    for (int l = 0; l < s->colls.link_count; l++) {
        const CollLink* L = &s->colls.links[l];
        if (L->collection <= 0 || L->collection >= n || L->object < 0 || L->object >= s->object_count) continue;
        if (!e->export_ob[L->object] || !e->ob_addr[L->object]) continue;
        BwRef gr = bw_at(&e->w, e->coll_addr[L->collection], "Collection");
        bw_set_group(&e->w, gr); // the link block belongs to that collection's ID
        BwRef co = exp_proto(e, "CollectionObject", NULL);
        bw_set_ptr(co, "ob", 0, e->ob_addr[L->object]);
        if (exp_coll_excluded(e, L->collection) && bw_has(co, "light_linking")) // light linking: an excluded collection
            bw_set_i(bw_member(co, "light_linking"), "link_state", 1);
        bw_list_append(gr, "gobject", co);
    }
    for (int i = 1; i < n; i++) {
        int p = s->colls.items[i].parent;
        if (p <= 0 || p >= n) continue; // children of the Scene Collection: write_scene
        BwRef pg = bw_at(&e->w, e->coll_addr[p], "Collection");
        bw_set_group(&e->w, pg);
        BwRef ch = exp_proto(e, "CollectionChild", NULL);
        bw_set_ptr(ch, "collection", 0, e->coll_addr[i]);
        bw_list_append(pg, "children", ch);
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!e->export_ob[i] || o->type != OBJ_EMPTY || o->instance_type != OBJ_INSTANCE_COLLECTION) continue;
        int c = o->instance_collection;
        if (c <= 0 || c >= n) continue;
        BwRef ob = bw_at(&e->w, e->ob_addr[i], "Object");
        bw_set_flag(ob, "transflag", 1 << 8, true); // OB_DUPLICOLLECTION
        bw_set_ptr(ob, "instance_collection|dup_group", 0, e->coll_addr[c]);
    }
}

// The LayerCollection tree of collection k's children under lc: Exclude and the eye (the active view layer's are the
// collections' own; another layer's are its flags), Holdout and Indirect Only (the layer's)
static void write_layer_children(Exp* e, BwRef lc, BlendRef tlc, int k, const ViewLayer* L, bool active) {
    const Scene* s = e->s;
    for (int i = 1; i < s->colls.count; i++) {
        const Collection* c = &s->colls.items[i];
        if (c->parent != k) continue;
        if (k == 0 && e->scene_top < 0 && e->top_coll && e->top_coll[i]) continue; // another scene's
        BwRef l = blend_ok(tlc) ? bw_clone(&e->w, tlc, 0, ".next .prev .collection .layer_collections", NULL, NULL)
                                : bw_new(&e->w, "LayerCollection", 1);
        bw_set_ptr(l, "collection", 0, e->coll_addr[i]);
        bw_list_clear(l, "layer_collections");
        uint8_t f = view_layer_coll_flags(L, c->name);
        bool ex = active ? c->exclude : (f & VLC_EXCLUDE) != 0, hide = active ? c->hide : (f & VLC_HIDE) != 0;
        bw_set_flag(l, "flag", 1 << 4, ex);                         // LAYER_COLLECTION_EXCLUDE
        bw_set_flag(l, "flag", 1 << 5, (f & VLC_HOLDOUT) != 0);  // LAYER_COLLECTION_HOLDOUT
        bw_set_flag(l, "flag", 1 << 6, (f & VLC_INDIRECT) != 0); // LAYER_COLLECTION_INDIRECT_ONLY
        bw_set_flag(l, "flag", 1 << 7, hide);                       // LAYER_COLLECTION_HIDE
        bw_list_append(lc, "layer_collections", l);
        if (scene_coll_depth(s, i) < TL_COLL_MAX_DEPTH) write_layer_children(e, l, tlc, i, L, active);
    }
}

// The object is in the Scene block being written: under its top collection (another scene of the file), or under none
// of them (the live scene)
static bool in_written_scene(const Exp* e, int object) {
    if (!e->top_coll) return true;
    const Scene* s = e->s;
    int in[16], n = scene_object_colls(s, object, in, 16);
    for (int k = 0; k < n && k < 16; k++)
        for (int c = in[k]; c > 0 && c < s->colls.count; c = s->colls.items[c].parent) {
            if (e->scene_top >= 0 && c == e->scene_top) return true;
            if (e->scene_top < 0 && e->top_coll[c]) return false;
        }
    return e->scene_top < 0;
}

static void write_scene(Exp* e) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    BwRef sc = bw_clone_id(w, "SCScene", "Scene.ed Scene.markers ViewLayer.object_bases Collection.gobject", NULL, NULL);
    e->scene = sc.addr;
    bw_set_id_name(sc, "SC", e->scene_name && e->scene_name[0] ? e->scene_name : "Scene");
    if (e->opt->animation) exp_write_scene_animdata(e, sc); // render settings, the World's nodes (animprop.h)
    // Active camera: the one the Tlender films through at the current frame (render.c: render_find_camera; Blender's
    // camera switch of the markers sets it the same way), else the first exported camera
    uint64_t cam = 0;
    int now = render_find_camera(s);
    if (now >= 0 && e->export_ob[now]) cam = e->ob_addr[now];
    for (int i = 0; i < s->object_count && !cam; i++)
        if (e->export_ob[i] && s->objects[i].type == OBJ_CAMERA) cam = e->ob_addr[i];
    bw_set_ptr(sc, "camera", 0, cam);
    bw_set_ptr(sc, "world", 0, e->world);
    bw_set_ptr(sc, "clip", 0, exp_clip_addr(e, NULL, true)); // the active movie clip
    exp_write_rigid_world(e, sc); // the Rigid Body World (blend_export_rigid.c)
    exp_write_sequencer(e, sc);   // the sound strips (blend_export_seq.c)
    BwRef cur = bw_member(sc, "cursor");
    bw_set_fv(cur, "location", &s->cursor.x, 3);
    BwRef r = bw_member(sc, "r");
    bw_set_i(r, "sfra", s->frame_start);
    bw_set_i(r, "efra", s->frame_end);
    bw_set_i(r, "cfra", s->frame_current);
    bw_set_i(r, "psfra", s->preview_start);
    bw_set_i(r, "pefra", s->preview_end);
    bw_set_flag(r, "flag", 1, s->use_preview); // SCER_PRV_RANGE
    BwRef ts = bw_deref(sc, "toolsettings", "ToolSettings"); // Lock Markers
    if (bw_ok(ts)) bw_set_i(ts, "lock_markers", s->lock_markers ? 1 : 0);
    // fps = frs_sec / frs_sec_base
    float fps = s->fps > 0 ? s->fps : 24.0f;
    int ifps = (int)ceilf(fps - 1e-4f);
    if (ifps < 1) ifps = 1;
    bw_set_i(r, "frs_sec", ifps);
    bw_set_f(r, "frs_sec_base", (double)ifps / (double)fps);
    bool scene_props_done = false;
    if (e->opt->scene_settings) {
        const RenderSettings* rs = &s->render;
        bw_set_i(r, "xsch", rs->res_x);
        bw_set_i(r, "ysch", rs->res_y);
        bw_set_i(r, "size", rs->res_percent);
        bw_set_str(r, "engine", "CYCLES");
        BwRef vs = bw_member(sc, "view_settings");
        bw_set_str(vs, "view_transform", cm_view_name(rs->view_transform));
        bw_set_str(vs, "look", cm_look_name(rs->view_transform, rs->look));
        bw_set_f(vs, "exposure", rs->exposure);
        bw_set_f(vs, "gamma", rs->gamma);
        // Cycles' settings: the "cycles" ID property group (system properties in 5.x). An imported scene's group is the
        // file's: what Tlender reads from it is written back where the file had it or where it is not Cycles' default
        // now (Blender keeps only what was set); what Tlender does not read stays as it was.
        bool from_file = false;
        BwRef cyc = exp_write_scene_props(e, sc, &from_file);
        scene_props_done = true;
        if (bw_ok(cyc)) {
            float fdur = rs->mb_rolling_duration, ffw = rs->filter_width, one = 1.0f, dflt_dur = 0.1f, dflt_fw = 1.5f;
            int32_t dur, fw, fone, ddur, dfw;
            memcpy(&dur, &fdur, 4), memcpy(&fw, &ffw, 4), memcpy(&fone, &one, 4), memcpy(&ddur, &dflt_dur, 4), memcpy(&dfw, &dflt_fw, 4);
            float fthr = rs->x_threshold > 0.0f ? rs->x_threshold : 0.01f, dflt_thr = 0.01f;
            int32_t thr, dthr;
            memcpy(&thr, &fthr, 4), memcpy(&dthr, &dflt_thr, 4);
            struct { const char* name; int type; int32_t v, def; bool read; } cv[] = {
                { "samples", 1, rs->samples, 4096, true },
                { "preview_samples", 1, rs->samples < 32 ? rs->samples : 32, 1024, false },
                { "device", 1, rs->device == RENDER_GPU ? 1 : 0, 0, false },
                { "use_denoising", 1, rs->denoise ? 1 : 0, 1, false },
                { "max_bounces", 1, rs->max_bounces, 12, true },
                { "diffuse_bounces", 1, rs->diffuse_bounces, 4, true },
                { "glossy_bounces", 1, rs->glossy_bounces, 4, true },
                { "transmission_bounces", 1, rs->transmission_bounces, 12, true },
                { "volume_bounces", 1, rs->volume_bounces, 0, true },
                { "transparent_max_bounces", 1, rs->transparent_bounces, 8, true },
                { "volume_max_steps", 1, rs->volume_max_steps, 1024, false },
                { "volume_step_rate", 2, fone, fone, false },
                // the rolling shutter (NONE 0, TOP 1), the pixel filter (BOX 0, GAUSSIAN 1, BLACKMAN_HARRIS 2) and the
                // denoiser's prefilter (NONE 1, FAST 2, ACCURATE 3): Cycles' add-on properties (blend_import.c reads them)
                { "rolling_shutter_type", 1, rs->mb_rolling == MB_ROLLING_TOP ? 1 : 0, 0, true },
                { "rolling_shutter_duration", 2, dur, ddur, true },
                { "pixel_filter_type", 1, rs->filter_type, 2, true },
                { "filter_width", 2, fw, dfw, true },
                { "denoising_prefilter", 1, rs->denoise_prefilter + 1, 3, true },
                { "use_adaptive_sampling", 1, rs->adaptive ? 1 : 0, 1, true },
                { "adaptive_threshold", 2, thr, dthr, true },
                { "use_light_tree", 1, rs->light_tree ? 1 : 0, 1, true },
                // before 4.2 the shutter position was Cycles' own (START 0, CENTER 1, END 2)
                { blend_field(w->tpl, r.st, "motion_blur_position") ? NULL : "motion_blur_position", 1,
                  rs->mb_position == MB_POSITION_START ? 0 : rs->mb_position == MB_POSITION_END ? 2 : 1, 1, true },
            };
            for (size_t k = 0; k < sizeof cv / sizeof cv[0]; k++) {
                if (!cv[k].name) continue;
                if (from_file && (!cv[k].read || (!bw_ok(exp_idprop_find(cyc, cv[k].name)) && cv[k].v == cv[k].def))) continue;
                put_cycles_prop(w, sc, cyc, cv[k].name, cv[k].type, cv[k].v);
            }
        }
        // Motion blur: R_MBLUR, the shutter, its position (4.2+: SCE_MB_CENTER 0, START 1, END 2), EEVEE's steps, the shutter
        // curve as points with vector handles (the same polyline), the view layer's Vector pass
        bw_set_flag(r, "mode", 1 << 14, rs->motion_blur);
        bw_set_i(r, "alphamode", rs->film_transparent ? 1 : 0); // Film > Transparent: R_ALPHAPREMUL / R_ADDSKY
        bw_set_f(r, "blurfac", rs->mb_shutter);
        bw_set_i(r, "motion_blur_position", rs->mb_position == MB_POSITION_START ? 1 : rs->mb_position == MB_POSITION_END ? 2 : 0);
        bw_set_i(bw_member(sc, "eevee"), "motion_blur_steps", rs->mb_steps);
        BwRef safe = bw_member(sc, "safe_areas"); // the camera view's safe areas (DisplaySafeAreas)
        bw_set_fv(safe, "title", e->s->safe_areas.title, 2);
        bw_set_fv(safe, "action", e->s->safe_areas.action, 2);
        bw_set_fv(safe, "title_center", e->s->safe_areas.title_center, 2);
        bw_set_fv(safe, "action_center", e->s->safe_areas.action_center, 2);
        BwRef map = bw_member_elem(bw_member(r, "mblur_shutter_curve"), "cm", 0);
        bw_set_group(w, sc); // the points belong to the Scene
        BwRef pts = bw_new(&e->w, "CurveMapPoint", MB_CURVE_POINTS);
        if (bw_ok(map) && bw_ok(pts)) {
            for (int i = 0; i < MB_CURVE_POINTS; i++) {
                BwRef p = bw_elem(pts, (size_t)i);
                bw_set_f(p, "x", (double)i / (MB_CURVE_POINTS - 1));
                bw_set_f(p, "y", rs->mb_curve[i]);
                bw_set_i(p, "flag", 2); // CUMA_HANDLE_VECTOR
            }
            bw_set_i(map, "totpoint", MB_CURVE_POINTS);
            bw_set_ptr(map, "curve", 0, pts.addr);
            bw_zero(map, "table");
            bw_zero(map, "premultable");
        }
        BwRef vl = bw_at(w, bw_get_ptr(bw_member(sc, "view_layers"), "first", 0), "ViewLayer");
        if (bw_ok(vl)) bw_set_flag(vl, "passflag", 1 << 9, rs->pass_vector); // SCE_PASS_VECTOR
    } else {
        bw_set_ptr(sc, "world", 0, 0);
    }
    if (!scene_props_done) { // the file's own, not the template's add-ons'
        bool from_file;
        exp_write_scene_props(e, sc, &from_file);
    }
    // Markers
    bw_list_clear(sc, "markers");
    // The shots' cut (shots.h), which Blender does not have, goes as markers bound to the shots' cameras at their first
    // frames (Bind Camera to Markers: the same cut); the scene's own camera markers then lose their cameras (the shots
    // came first in the Tlender)
    bool shot_cut = false;
    const ShotList* sl = s->shots;
    if (e->opt->animation && sl && sl->use)
        for (int i = 0; i < sl->count; i++) {
            int sc_cam = shots_camera_at(s, sl->shots[i].start);
            if (sc_cam < 0 || !e->export_ob[sc_cam]) continue;
            BwRef tm = exp_proto(e, "TimeMarker", ".camera");
            bw_set_i(tm, "frame", sl->shots[i].start);
            bw_set_str(tm, "name", sl->shots[i].name);
            bw_set_i(tm, "flag", 0);
            bw_set_ptr(tm, "camera", 0, e->ob_addr[sc_cam]);
            bw_list_append(sc, "markers", tm);
            shot_cut = true;
            e->rep->shot_markers++;
        }
    if (e->opt->animation)
        for (int i = 0; i < s->marker_count; i++) {
            BwRef tm = exp_proto(e, "TimeMarker", ".camera");
            bw_set_i(tm, "frame", s->markers[i].frame);
            bw_set_str(tm, "name", s->markers[i].name);
            bw_set_i(tm, "flag", s->markers[i].select ? 1 : 0);
            int mcam = -1; // Ctrl+B: the camera bound to the marker (Blender's TimeMarker.camera)
            for (int o = 0; s->markers[i].camera[0] && o < s->object_count && mcam < 0; o++)
                if (s->objects[o].type == OBJ_CAMERA && strcmp(s->objects[o].name, s->markers[i].camera) == 0) mcam = o;
            if (mcam >= 0 && e->export_ob[mcam] && !shot_cut) bw_set_ptr(tm, "camera", 0, e->ob_addr[mcam]);
            bw_list_append(sc, "markers", tm);
        }
    // Master collection: the "Collection" child (and the widgets)
    BwRef master = bw_deref(sc, "master_collection", "Collection");
    bw_list_clear(master, "children");
    bw_list_clear(master, "gobject");
    uint64_t colls[2] = { e->coll, e->wgt_coll };
    bool tree = e->coll_addr && e->coll_count > 1;
    int root = e->scene_top > 0 ? e->scene_top : 0; // another scene of the file: its top collection is its master
    if (tree) { // the Scene Collection's children and its own objects (and the helpers)
        for (int i = 1; i < e->coll_count; i++) {
            if (s->colls.items[i].parent != root) continue;
            if (root == 0 && e->top_coll && e->top_coll[i]) continue; // another scene's
            BwRef ch = exp_proto(e, "CollectionChild", NULL);
            bw_set_ptr(ch, "collection", 0, e->coll_addr[i]);
            bw_list_append(master, "children", ch);
        }
        for (int i = 0; i < s->object_count + e->extra_count; i++) {
            uint64_t ob = i < s->object_count ? (e->export_ob[i] ? e->ob_addr[i] : 0) : e->extra_ob[i - s->object_count];
            if (!ob) continue;
            if (i < s->object_count) {
                int in[8], nc = scene_object_colls(s, i, in, 8);
                bool master_only = false;
                for (int k = 0; k < nc && k < 8; k++) master_only |= in[k] == root;
                if (!master_only) continue;
            } else if (root) {
                continue; // the helpers belong to the live scene
            }
            BwRef co = exp_proto(e, "CollectionObject", NULL);
            bw_set_ptr(co, "ob", 0, ob);
            bw_list_append(master, "gobject", co);
        }
        colls[0] = 0;
    }
    for (int k = 0; k < 2; k++) {
        if (!colls[k]) continue;
        BwRef ch = exp_proto(e, "CollectionChild", NULL);
        bw_set_ptr(ch, "collection", 0, colls[k]);
        bw_list_append(master, "children", ch);
    }
    // View layers (render_layers.h): one ViewLayer per layer of the scene (the template's first one for a scene without
    // them), with a base per object of the scene and its LayerCollection tree; the active one is the file's current
    BwRef vl0 = bw_at(w, bw_get_ptr(bw_member(sc, "view_layers"), "first", 0), "ViewLayer");
    BlendRef tsc = bw_tpl_id_ref(w, "SCScene");
    BlendRef tvl = blend_list_first(tsc, "view_layers");
    BlendRef tbase = blend_list_first(tvl, "object_bases");
    const ViewLayers* vls = s->view_layers;
    int nvl = vls && vls->count > 0 ? vls->count : 1;
    int vactive = vls && vls->active >= 0 && vls->active < nvl ? vls->active : 0;
    e->view_layer = vl0.addr;
    for (int li = 0; li < nvl; li++) {
        const ViewLayer* L = vls && vls->count > 0 ? &vls->layers[li] : NULL;
        BwRef vl = vl0;
        if (li > 0) { // another layer: the template's, appended to the scene's list
            bw_set_group(w, sc);
            vl = blend_ok(tvl) ? bw_clone(w, tvl, 0, ".next .prev .object_bases .layer_collections .basact .active_collection", NULL, NULL)
                               : bw_new(w, "ViewLayer", 1);
            if (!bw_ok(vl)) break;
            bw_list_clear(vl, "object_bases");
            bw_list_clear(vl, "layer_collections");
            bw_list_append(sc, "view_layers", vl);
            if (blend_ok(tvl)) { // its root LayerCollection (the master), as the template's
                BlendRef tlc0 = blend_list_first(tvl, "layer_collections");
                BwRef lc0 = blend_ok(tlc0) ? bw_clone(w, tlc0, 0, ".next .prev .collection .layer_collections", NULL, NULL)
                                           : bw_new(w, "LayerCollection", 1);
                if (bw_ok(lc0)) bw_list_append(vl, "layer_collections", lc0);
            }
        }
        if (li == vactive) e->view_layer = vl.addr;
        if (L) {
            bw_set_str(vl, "name", L->name);
            bw_set_flag(vl, "flag", 1 << 0, L->use); // VIEW_LAYER_RENDER
            if (bw_has(vl, "samples")) bw_set_i(vl, "samples", L->samples);
        }
        if (e->opt->scene_settings) bw_set_flag(vl, "passflag", 1 << 9, s->render.pass_vector); // SCE_PASS_VECTOR
        bw_list_clear(vl, "object_bases");
        bw_set_ptr(vl, "basact", 0, 0);
        for (int i = 0; i < s->object_count; i++) {
            if (!e->export_ob[i] || !in_written_scene(e, i)) continue;
            BwRef b = blend_ok(tbase) ? bw_clone(w, tbase, 0, ".next .prev .object", NULL, NULL) : bw_new(w, "Base", 1);
            bw_set_ptr(b, "object", 0, e->ob_addr[i]);
            bw_set_flag(b, "flag", 1, s->objects[i].selected);        // BASE_SELECTED
            bw_set_flag(b, "flag", 1 << 8, s->objects[i].hide);       // BASE_HIDDEN (the own eye; collections: the layer tree)
            bw_list_append(vl, "object_bases", b);
            if (i == s->active) bw_set_ptr(vl, "basact", 0, b.addr);
            BwRef ob = bw_at(w, e->ob_addr[i], "Object");
            if (li == vactive) bw_set_i(ob, "base_flag", (long long)bw_get_num(b, "flag", 0, 0));
        }
        for (int k = 0; e->scene_top < 0 && k < e->extra_count; k++) { // helper objects (Spline IK curves): hidden
            BwRef b = blend_ok(tbase) ? bw_clone(w, tbase, 0, ".next .prev .object", NULL, NULL) : bw_new(w, "Base", 1);
            bw_set_ptr(b, "object", 0, e->extra_ob[k]);
            bw_set_flag(b, "flag", 1, false);
            bw_set_flag(b, "flag", 1 << 8, true);
            bw_list_append(vl, "object_bases", b);
        }
        BwRef lc = bw_at(w, bw_get_ptr(bw_member(vl, "layer_collections"), "first", 0), "LayerCollection");
        if (bw_ok(lc)) {
            bw_set_ptr(lc, "collection", 0, master.addr);
            BlendRef tlc = blend_list_first(blend_list_first(tvl, "layer_collections"), "layer_collections");
            bw_list_clear(lc, "layer_collections");
            if (tree) write_layer_children(e, lc, tlc, root, L, li == vactive);
            for (int k = 0; k < 2; k++) {
                if (!colls[k]) continue;
                BwRef c = blend_ok(tlc) ? bw_clone(w, tlc, 0, ".next .prev .collection .layer_collections", NULL, NULL)
                                        : bw_new(w, "LayerCollection", 1);
                bw_set_ptr(c, "collection", 0, colls[k]);
                bw_set_flag(c, "flag", 1 << 4, k == 1); // LAYER_COLLECTION_EXCLUDE: the widgets
                bw_list_append(lc, "layer_collections", c);
            }
            bw_set_ptr(vl, "active_collection", 0, lc.addr);
        }
    }
    id_set_users(sc, 0);
}

static void write_header_blocks(Exp* e, const char* path) {
    BlendWriter* w = &e->w;
    const BlendFile* f = w->tpl;
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (b->code == BLEND_CODE('R', 'E', 'N', 'D')) {
            BwRef rd = bw_new_header(w, b->code, NULL, b->data, b->len);
            BwBlock* ob = bw_block_at(w, rd.addr);
            if (ob && ob->len >= 8) {
                int32_t se[2] = { e->s->frame_start, e->s->frame_end };
                memcpy(ob->data, se, 8);
                memset(ob->data + 8, 0, ob->len - 8);
                memcpy(ob->data + 8, "Scene", 5);
            }
        }
    }
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (b->code != BLEND_CODE('G', 'L', 'O', 'B')) continue;
        BwRef g = bw_new_header(w, b->code, "FileGlobal", NULL, 0);
        if (!bw_ok(g)) break;
        memcpy(g.p, b->data, b->len < (size_t)g.st->size ? b->len : (size_t)g.st->size);
        for (int k = 0; k < g.st->field_count; k++) // no pointer of the template survives
            if (g.st->fields[k].ptr_level) memset(g.p + g.st->fields[k].offset, 0, (size_t)g.st->fields[k].size);
        bw_set_ptr(g, "curscreen", 0, 0);
        bw_set_ptr(g, "curscene", 0, e->scene);
        bw_set_ptr(g, "cur_view_layer", 0, e->view_layer);
        bw_set_flag(g, "fileflags", 1 << 1, false); // G_FILE_COMPRESS: written uncompressed
        bw_set_str(g, "filepath|filename", path);
        break;
    }
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

static void report_warnings(Exp* e) {
    if (e->lost_sockets) exp_warn(e, TR("%d entradas de nodes não existem nesta versão (valores ou ligações perdidos)."), e->lost_sockets);
    if (e->lost_layers) exp_warn(e, TR("%d objetos com camadas de animação: só a camada base foi exportada."), e->lost_layers);
    if (e->lost_graphs) exp_warn(e, TR("%d objetos com AnimGraph: o grafo não foi exportado."), e->lost_graphs);
    if (e->approx_layers) exp_warn(e, TR("%d camadas de animação exportadas como strips NLA aproximadas."), e->approx_layers);
    if (e->lost_clip_options)
        exp_warn(e, TR("%d strips NLA com osso casado ou som: o Blender não tem essas opções, ficaram de fora."), e->lost_clip_options);
    if (e->lost_deformers)
        exp_warn(e, TR("%d deformadores (Nonlinear, Cluster, Soft Mod, Delta Mush, Wire, Proximity Wrap) não existem no Blender: ficaram de fora."),
                 e->lost_deformers);
    if (e->lost_constraints) exp_warn(e, TR("%d restrições não exportadas."), e->lost_constraints);
    if (e->lost_geo_groups) exp_warn(e, TR("%d modificadores Geometry Nodes sem o grupo (versão do Blender sem os nodes no modelo)."), e->lost_geo_groups);
    if (e->lost_spline_ik) exp_warn(e, TR("%d restrições Spline IK sem curva (faltam os ossos de controle)."), e->lost_spline_ik);
    if (e->lost_drivers) exp_warn(e, TR("%d drivers não exportados."), e->lost_drivers);
    exp_hair_report(e);
    if (e->rep->baked_objects) exp_warn(e, TR("%d objetos com camadas ou AnimGraph viraram keys em cada quadro (bake)."), e->rep->baked_objects);
    e->rep->skipped += e->lost_sockets + e->lost_constraints + e->lost_spline_ik + e->lost_drivers;
}

static void exp_free(Exp* e) {
    free(e->idfix);
    exp_finish_bake(e); // the baked actions
    bw_free(&e->w);
    blend_close(&e->tpl);
    free(e->export_ob);
    free(e->rb_helper);
    free(e->coll_addr);
    free(e->ob_addr);
    free(e->ob_data);
    free(e->me_addr);
    free(e->ke_addr);
    free(e->ke_anim);
    free(e->ac_key_addr);
    free(e->baked_key_addr);
    free(e->cu_addr);
    free(e->ma_addr);
    free(e->ma_anim);
    free(e->scene_targets);
    free(e->ar_addr);
    free(e->ac_addr);
    free(e->ac_owner);
    free(e->images);
    free(e->baked);
    free(e->has_baked);
    free(e->baked_addr);
    free(e->extra_ob);
    free(e->splines);
}

// A file with several scenes (scene_set.h): one scene holding every scene's objects, each other scene's under a top
// collection of its own (tops[slot]; -1: the slot shows the live scene's objects, or is the live one). The live
// scene's settings. NULL when there is nothing to combine (one scene, Selected Only) or without memory.
static Scene* combined_scene(Scene* live, int* tops, char* err, size_t err_cap) {
    SceneSet* set = live->scenes;
    if (!set || set->count < 2) return NULL;
    Scene* x = malloc(sizeof *x);
    if (!x || !scene_deep_copy(live, x, err, err_cap)) {
        free(x);
        return NULL;
    }
    for (int i = 0; i < set->count; i++) {
        tops[i] = -1;
        if (i == set->active || scene_set_same_content(set, i, set->active) || scene_set_owner(set, i) != i || !set->slots[i].parked) continue;
        Scene tmp;
        if (!scene_deep_copy(set->slots[i].parked, &tmp, err, err_cap)) continue;
        scene_colls_ensure(x);
        int top = scene_coll_new(x, 0, set->slots[i].name);
        if (top < 0) {
            scene_clear(&tmp);
            continue;
        }
        x->colls.active = top;
        if (!io_scene_merge(x, &tmp, NULL)) scene_coll_remove(x, top);
        else tops[i] = top;
        scene_clear(&tmp);
    }
    for (int i = 0; i < set->count; i++) // Linked Copies of a parked scene: its top collection
        if (tops[i] < 0 && i != set->active && !scene_set_same_content(set, i, set->active)) tops[i] = tops[scene_set_owner(set, i)];
    x->colls.active = 0;
    scene_colls_update(x);
    scene_update_world(x);
    scene_evaluate(x, -1);
    return x;
}

static bool export_one(Scene* s, Scene* live, const int* tops, const char* path, const BlendExportOptions* opt,
                       BlendExportReport* rep, char* err, size_t err_cap);

bool blend_export_file(Scene* s, const char* path, const BlendExportOptions* opt, BlendExportReport* rep, char* err,
                       size_t err_cap) {
    BlendExportOptions def;
    if (!opt) {
        blend_export_options_default(&def);
        opt = &def;
    }
    int tops[TL_MAX_SCENES];
    Scene* x = !opt->selected_only ? combined_scene(s, tops, err, err_cap) : NULL;
    bool ok = export_one(x ? x : s, s, x ? tops : NULL, path, opt, rep, err, err_cap);
    if (x) {
        scene_clear(x);
        free(x);
    }
    return ok;
}

// s: the scene written (the combined one, or the live one); live: the file's live scene (its set)
static bool export_one(Scene* s, Scene* live, const int* tops, const char* path, const BlendExportOptions* opt,
                       BlendExportReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    BlendExportOptions def;
    if (!opt) {
        blend_export_options_default(&def);
        opt = &def;
    }
    BlendExportReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    rep->target_version = opt->target_version;
    int ti = blend_export_target_find(opt->target_version);
    if (ti < 0) {
        snprintf(err, err_cap, TR("Versão do Blender não suportada: %d."), opt->target_version);
        return false;
    }
    size_t tsize = 0;
    const unsigned char* tdata = blend_template_data(opt->target_version, &tsize);
    Exp e;
    memset(&e, 0, sizeof e);
    e.s = s;
    e.opt = opt;
    e.rep = rep;
    e.target = &g_targets[ti];
    char terr[256];
    if (!tdata || !blend_open_memory(&e.tpl, tdata, tsize, terr, sizeof terr)) {
        snprintf(err, err_cap, TR("Modelo do Blender %d inválido."), opt->target_version);
        return false;
    }
    if (!bw_init(&e.w, &e.tpl)) {
        blend_close(&e.tpl);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    snprintf(e.out_dir, sizeof e.out_dir, "%s", path);
    {
        char* sl = NULL;
        for (char* c = e.out_dir; *c; c++)
            if (*c == '/' || *c == '\\') sl = c;
        if (sl) *sl = '\0';
        else e.out_dir[0] = '\0';
    }
    int no = s->object_count;
    e.export_ob = calloc((size_t)no + 1, sizeof *e.export_ob);
    e.ob_addr = calloc((size_t)no + 1, sizeof *e.ob_addr);
    e.ob_data = calloc((size_t)no + 1, sizeof *e.ob_data);
    e.me_addr = calloc((size_t)s->mesh_cap + 1, sizeof *e.me_addr);
    e.ke_addr = calloc((size_t)s->mesh_cap + 1, sizeof *e.ke_addr);
    e.ke_anim = calloc((size_t)s->mesh_cap + 1, sizeof *e.ke_anim);
    e.cu_addr = calloc((size_t)s->curve_cap + 1, sizeof *e.cu_addr);
    e.ma_addr = calloc((size_t)s->material_count + 1, sizeof *e.ma_addr);
    e.ma_anim = calloc((size_t)s->material_count + 1, sizeof *e.ma_anim);
    e.ar_addr = calloc((size_t)s->armature_cap + 1, sizeof *e.ar_addr);
    e.baked = calloc((size_t)no + 1, sizeof *e.baked);
    e.has_baked = calloc((size_t)no + 1, sizeof *e.has_baked);
    e.baked_addr = calloc((size_t)no + 1, sizeof *e.baked_addr);
    e.baked_key_addr = calloc((size_t)no + 1, sizeof *e.baked_key_addr);

    // What is written: every object, or the selected ones plus the armatures deforming them
    for (int i = 0; i < no; i++) e.export_ob[i] = !opt->selected_only || s->objects[i].selected;
    if (opt->selected_only)
        for (int i = 0; i < no; i++) {
            const Object* o = &s->objects[i];
            if (e.export_ob[i] && o->type == OBJ_MESH && o->deform_modifier && o->deform_armature >= 0 &&
                o->deform_armature < no)
                e.export_ob[o->deform_armature] = true;
        }
    exp_hair_mark_objects(&e); // hairs: particle systems of their surfaces, not objects
    for (int i = 0; i < no; i++) // Grease Pencil is not exported (the core, plan F7)
        if (s->objects[i].type == OBJ_GPENCIL) e.export_ob[i] = false;
    // the bevel and taper objects of the curves written (Blender points at them)
    for (int i = 0; i < no; i++) {
        const Curve* cu = e.export_ob[i] ? object_curve_c(s, &s->objects[i]) : NULL;
        if (!cu) continue;
        int b = cu->bevel_mode == CURVE_BEVEL_OBJECT ? exp_object_named(s, cu->bevel_object) : -1;
        int t = exp_object_named(s, cu->taper_object);
        if (b >= 0) e.export_ob[b] = true;
        if (t >= 0) e.export_ob[t] = true;
    }
    // and the custom shape objects of the armatures written
    for (int i = 0; i < no; i++) {
        const Armature* a = e.export_ob[i] ? object_armature_c(s, &s->objects[i]) : NULL;
        for (int b = 0; a && b < a->bone_count; b++) {
            int so = bone_shape_object(s, a, b);
            if (so >= 0) e.export_ob[so] = true;
        }
    }

    // Layers and AnimGraphs baked into temporary actions (outside the scene)
    if (opt->animation) exp_bake(&e);
    e.ac_addr = calloc((size_t)s->action_cap + 1, sizeof *e.ac_addr);
    e.ac_key_addr = calloc((size_t)s->action_cap + 1, sizeof *e.ac_key_addr);
    e.ac_owner = malloc(sizeof(int) * ((size_t)s->action_cap + 1));
    for (int i = 0; i < s->action_cap; i++) e.ac_owner[i] = -1;

    exp_write_clips(&e); // movie clips (the cameras' backgrounds and the Camera Solvers point at them)
    // Object IDs first (empty, filled at the end), so every pointer to an object is known
    for (int i = 0; i < no; i++) {
        if (!e.export_ob[i]) continue;
        BwRef ob = bw_clone_id(&e.w, object_template(&s->objects[i]),
                               "Object.adt Object.pose Object.modifiers Object.constraints Object.mat Object.matbits",
                               NULL, NULL);
        if (!bw_ok(ob)) {
            snprintf(err, err_cap, "%s", TR("Modelo do Blender incompleto."));
            exp_free(&e);
            return false;
        }
        bw_set_id_name(ob, "OB", s->objects[i].name);
        e.ob_addr[i] = ob.addr;
    }
    // Materials
    if (opt->materials)
        for (int i = 0; i < s->material_count; i++) {
            bool used = false;
            for (int k = 0; k < no && !used; k++) {
                if (!e.export_ob[k]) continue;
                for (int j = 0; j < s->objects[k].slot_count; j++)
                    if (s->objects[k].mat_slots[j] == i) used = true;
            }
            if (used) e.ma_addr[i] = write_material(&e, i);
        }
    // Object data
    task_step(0.1f);
    for (int i = 0; i < no; i++) {
        if (!e.export_ob[i]) continue;
        task_step(0.1f + 0.6f * (float)i / (float)(no > 0 ? no : 1)); // M6d: the meshes are most of a big scene
        const Object* o = &s->objects[i];
        if (lattice_object_valid_mesh(o)) e.ob_data[i] = write_lattice(&e, o);
        else if (o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && !e.me_addr[o->mesh])
            e.me_addr[o->mesh] = write_mesh(&e, o->mesh, o);
        else if (o->type == OBJ_CAMERA) e.ob_data[i] = write_camera(&e, o);
        else if (o->type == OBJ_LIGHT) e.ob_data[i] = write_light(&e, o);
        else if (o->type == OBJ_ARMATURE && o->armature >= 0 && !e.ar_addr[o->armature])
            e.ar_addr[o->armature] = exp_write_armature(&e, o->armature, i);
        else if (o->type == OBJ_CURVE && o->curve >= 0 && o->curve < s->curve_cap && !e.cu_addr[o->curve])
            e.cu_addr[o->curve] = write_curve(&e, o->curve, o);
    }
    if (opt->animation) exp_write_actions(&e);
    exp_write_spline_curves(&e);
    if (exp_uses_widgets(&e)) exp_write_widgets(&e);
    for (int i = 0; i < no; i++)
        if (e.export_ob[i]) write_object(&e, i);
    exp_write_rigid_helpers(&e);     // helper empties of constraints without an owner, then the world's collections
    write_unused_geo_groups(&e);     // M2e: the Geometry Nodes groups no modifier uses (with a fake user)
    exp_write_rigid_collections(&e);
    if (s->colls.count > 1) write_collections(&e); // the scene's tree (collection.h)
    else e.coll = write_collection(&e, "Collection", false);
    if (exp_uses_widgets(&e)) e.wgt_coll = write_collection(&e, "Widgets", true);
    if (opt->scene_settings) e.world = write_world(&e);
    const SceneSet* set = live->scenes;
    bool* top_coll = NULL;
    if (tops && set) { // the other scenes' top collections, out of the live scene's master
        top_coll = calloc((size_t)s->colls.count + 1, 1);
        for (int i = 0; top_coll && i < set->count; i++)
            if (tops[i] > 0 && tops[i] < s->colls.count) top_coll[tops[i]] = true;
    }
    e.top_coll = top_coll;
    e.scene_top = -1;
    e.scene_name = set ? scene_set_active_name(live) : NULL;
    write_scene(&e);
    uint64_t live_scene = e.scene, live_vl = e.view_layer;
    for (int i = 0; set && i < set->count; i++) { // the other scenes: their settings, their objects
        if (i == set->active || !set->slots[i].parked) continue;
        Scene* own = set->slots[i].parked;
        bool live_content = scene_set_same_content(set, i, set->active);
        if (!live_content && (!tops || tops[i] <= 0)) continue; // its objects could not be put in
        scene_settings_swap(s, own);
        e.scene_name = set->slots[i].name;
        e.scene_top = live_content ? -1 : tops[i];
        e.top_coll = top_coll;
        if (opt->scene_settings) e.world = write_world(&e);
        write_scene(&e);
        scene_settings_swap(s, own);
    }
    e.scene = live_scene;
    e.view_layer = live_vl;
    e.top_coll = top_coll;
    e.scene_top = -1;
    exp_write_lighting(&e); // light groups and light / shadow linking (blend_export_light.c)
    exp_resolve_prop_ids(&e); // the custom properties that point at datablocks
    write_header_blocks(&e, path);
    report_warnings(&e);
    task_step(0.8f);
    bool ok = bw_write_file(&e.w, path, err, err_cap);
    if (!ok && err && err[0]) {
        char tmp[256];
        snprintf(tmp, sizeof tmp, "%s", TR(err));
        snprintf(err, err_cap, "%s", tmp);
    }
    exp_free(&e);
    free(top_coll);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}
