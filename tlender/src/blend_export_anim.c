// .blend exporter, rigging and animation: armatures (bones, B-Bones, bone collections), poses, bone and object
// constraints, custom properties, drivers, actions (legacy list in 4.0-4.3, slotted from 4.4) and the custom bone
// shapes (widget meshes). See blend_export.c for how the templates are used.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nla.h"
#include "hair.h"
#include "rig_euler.h"
#include "anim.h"
#include "animprop.h"
#include "material.h"
#include "nodes.h"
#include "world.h"
#include "blend_export_internal.h"
#include "bone_shape.h"
#include "i18n.h"
#include "shapekey.h"

static int hair_switch_host(const Scene* s, const Driver* dr);

static uint64_t coll_panel_props(Exp* e, int row);

// ---------------------------------------------------------------------------
// Small matrix helpers (Blender's float[3][3] / float[4][4] are column-major, like mat4)
// ---------------------------------------------------------------------------

static void m3_from_m4(mat4 m, float out[9]) {
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) out[c * 3 + r] = m.m[c * 4 + r];
}

static mat4 m4_rot_only(mat4 m) {
    mat4 r = m;
    r.m[12] = r.m[13] = r.m[14] = 0.0f;
    return r;
}

// ---------------------------------------------------------------------------
// Armature data
// ---------------------------------------------------------------------------

static void write_owner_props(Exp* e, BwRef owner, const char* member, int object, const char* bone);
static uint64_t text_addr(Exp* e, const char* name);

static const char* const BONE_SKIP = "Bone.next Bone.prev Bone.parent Bone.childbase Bone.bbone_prev Bone.bbone_next";

// Hidden flag of a bone in this version (BONE_HIDDEN_P before 5.x, BONE_HIDDEN_A after): the template's "Hidden" bone.
static int bone_hide_bit(Exp* e) {
    BlendRef ar = bw_tpl_id_ref(&e->w, "ARTplArmData");
    for (BlendRef b = blend_list_first(ar, "bonebase"); blend_ok(b); b = blend_list_next(b)) {
        char nm[64];
        if (strcmp(blend_str(b, "name", nm, sizeof nm), "Hidden") == 0) {
            int f = blend_int(b, "flag", 0) & ~(1 | 2 | 4 | 8);
            return f ? f : 64;
        }
    }
    return 64;
}

// A driver writes the bone's visibility: from Blender 5.0 it goes to the pose bone's (PoseBone.hide), and the bone's own
// flag stays clear (Blender hides the bone when either is set)
static bool bone_hide_driven(const Scene* s, int object, const char* bone) {
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* dr = &s->rig.drivers[d];
        if (dr->object == object && dr->channel == CH_PROP && strcmp(dr->prop, "hide") == 0 && strcmp(dr->bone, bone) == 0) return true;
    }
    return false;
}

// A BoneColor (Blender 4.0+): a theme set, or CUSTOM (-1) with its normal / select / active colors as bytes.
static void write_bone_color(BwRef col, int set, const float custom[3][3]) {
    bool own = set == TL_BONE_COLOR_CUSTOM;
    bw_set_i(col, "palette_index", own ? -1 : (set >= 0 && set < TL_BONE_COLORS ? set : 0));
    if (!own) return;
    static const char* const names[3] = { "solid", "select", "active" };
    BwRef cu = bw_member(col, "custom");
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 3; j++) {
            float x = custom[k][j] < 0.0f ? 0.0f : (custom[k][j] > 1.0f ? 1.0f : custom[k][j]);
            bw_set_num(cu, names[k], j, (double)(int)(x * 255.0f + 0.5f));
        }
        bw_set_num(cu, names[k], 3, 255);
    }
}

uint64_t exp_write_armature(Exp* e, int arm_index, int object) {
    BlendWriter* w = &e->w;
    const Armature* a = &e->s->armatures[arm_index];
    const Object* o = &e->s->objects[object];
    BwRef ar = bw_clone_id(w, "ARTplArmData", "bArmature.bonebase bArmature.collections bArmature.act_bone "
                                              "bArmature.act_edbone bArmature.collection_array",
                           NULL, NULL);
    bw_set_id_name(ar, "AR", o->name);
    write_owner_props(e, bw_member(ar, "id"), "properties", object, TL_PROP_DATA);
    bw_set_i(ar, "drawtype", a->display == ARM_STICK ? 1 : (a->display == ARM_BBONE ? 2 : 0));
    bw_set_flag(ar, "flag", 1, a->rest_position);   // ARM_RESTPOS
    bw_set_flag(ar, "flag", 4, a->show_axes);       // ARM_DRAWAXES
    bw_set_flag(ar, "flag", 8, a->show_names);      // ARM_DRAWNAMES
    bw_set_flag(ar, "flag", 512, a->use_mirror_x);  // ARM_MIRROR_EDIT
    bw_set_flag(ar, "flag", 1024, !a->show_shapes); // ARM_NO_CUSTOM: the Shapes overlay off

    // Rest matrices (Tlender's runtime ones may be stale: computed here from head / tail / roll)
    int n = a->bone_count;
    mat4* rest = malloc(sizeof(mat4) * (size_t)(n ? n : 1));
    for (int i = 0; i < n; i++) rest[i] = bone_rest_matrix(a->bones[i].head, a->bones[i].tail, a->bones[i].roll);
    BwRef* bones = calloc((size_t)(n ? n : 1), sizeof *bones);
    BlendRef proto = blend_list_first(bw_tpl_id_ref(w, "ARTplArmData"), "bonebase"); // "Root"
    int hide_bit = bone_hide_bit(e);
    for (int i = 0; i < n; i++) {
        const Bone* b = &a->bones[i];
        BwRef bb = blend_ok(proto) ? bw_clone(w, proto, 0, BONE_SKIP, NULL, NULL) : bw_new(w, "Bone", 1);
        bones[i] = bb;
        bw_set_str(bb, "name", b->name);
        { // the Bone's own properties (not the pose bone's)
            char owner[TL_BONE_NAME_LEN];
            snprintf(owner, sizeof owner, "%c%s", TL_PROP_EDIT_BONE, b->name);
            write_owner_props(e, bb, "prop", object, owner);
        }
        int p = b->parent >= 0 && b->parent < n ? b->parent : -1;
        // Parent-relative head / tail (ED_armature_from_edit) and the local roll (fix_bonelist_roll)
        vec3 head = b->head, tail = b->tail;
        if (p >= 0) {
            const Bone* pb = &a->bones[p];
            mat4 prot = m4_rot_only(rest[p]), inv;
            mat4_inverse(prot, &inv);
            head = mat4_mul_dir(inv, v3_sub(b->head, pb->tail));
            tail = mat4_mul_dir(inv, v3_sub(b->tail, pb->tail));
        }
        bw_set_fv(bb, "head", &head.x, 3);
        bw_set_fv(bb, "tail", &tail.x, 3);
        bw_set_fv(bb, "arm_head", &b->head.x, 3);
        bw_set_fv(bb, "arm_tail", &b->tail.x, 3);
        bw_set_f(bb, "arm_roll", b->roll);
        bw_set_fv(bb, "arm_mat", rest[i].m, 16);
        mat4 local = rest[i];
        if (p >= 0) {
            mat4 pinv;
            mat4_inverse(rest[p], &pinv);
            local = mat4_mul(pinv, rest[i]);
        }
        float bm[9];
        m3_from_m4(local, bm);
        bw_set_fv(bb, "bone_mat", bm, 9);
        // roll relative to the bone's own rest without roll
        mat4 premat = bone_rest_matrix(v3(0, 0, 0), v3_sub(tail, head), 0.0f), pinv3;
        mat4_inverse(m4_rot_only(premat), &pinv3);
        mat4 dif = mat4_mul(pinv3, m4_rot_only(local));
        bw_set_f(bb, "roll", atan2f(dif.m[2 * 4 + 0], dif.m[2 * 4 + 2]));
        bw_set_f(bb, "length", v3_len(v3_sub(b->tail, b->head)));
        int flag = (int)bw_get_num(bb, "flag", 0, 0) & ~(1 | 2 | 4 | 16 | 64 | 1024 | 4096 | 131072 | 512 | (1 << 21) | (1 << 22) | (1 << 23));
        if (b->hinge) flag |= 512;                  // BONE_HINGE (Inherit Rotation off)
        if (b->no_local_location) flag |= 1 << 22;  // BONE_NO_LOCAL_LOCATION
        if (b->relative_parent) flag |= 1 << 23;    // BONE_RELATIVE_PARENTING
        bw_set_i(bb, "inherit_scale_mode", b->inherit_scale);
        if (b->shape_wireframe) flag |= 131072;     // BONE_DRAWWIRE: the custom shape as a wireframe
        if (b->connected && p >= 0) flag |= 16;     // BONE_CONNECTED
        if (!b->deform) flag |= 4096;               // BONE_NO_DEFORM
        if (b->hide && !(e->target->version >= 500 && bone_hide_driven(e->s, object, b->name))) flag |= hide_bit;
        if (b->hide_select) flag |= 1 << 21;     // BONE_UNSELECTABLE (Selectable off)
        if (b->select) flag |= 1;
        if (b->select_head) flag |= 2;
        if (b->select_tail) flag |= 4;
        bw_set_i(bb, "flag", flag);
        bw_set_f(bb, "dist", b->env_dist);
        bw_set_f(bb, "weight", b->env_weight);
        bw_set_f(bb, "rad_head", b->rad_head);
        bw_set_f(bb, "rad_tail", b->rad_tail);
        write_bone_color(bw_member(bb, "color"), b->color, b->color_custom);
        // B-Bone
        bw_set_i(bb, "segments", b->bbone_segments < 1 ? 1 : b->bbone_segments);
        bw_set_i(bb, "bbone_mapping_mode", b->bbone_mapping);
        bw_set_f(bb, "xwidth", b->bbone_x);
        bw_set_f(bb, "zwidth", b->bbone_z);
        const BBoneCurve* c = &b->bbone_rest;
        bw_set_f(bb, "curve_in_x|curveInX", c->curve_in_x);
        bw_set_f(bb, "curve_in_z|curveInY", c->curve_in_z);
        bw_set_f(bb, "curve_out_x|curveOutX", c->curve_out_x);
        bw_set_f(bb, "curve_out_z|curveOutY", c->curve_out_z);
        bw_set_f(bb, "roll1", c->roll_in);
        bw_set_f(bb, "roll2", c->roll_out);
        bw_set_f(bb, "ease1", c->ease_in);
        bw_set_f(bb, "ease2", c->ease_out);
        bw_set_fv(bb, "scale_in", &c->scale_in.x, 3);
        bw_set_fv(bb, "scale_out", &c->scale_out.x, 3);
        static const int htype[] = { 0, 1, 2, 3 };
        bw_set_i(bb, "bbone_prev_type", htype[b->bbone_handle_type[0] & 3]);
        bw_set_i(bb, "bbone_next_type", htype[b->bbone_handle_type[1] & 3]);
        int bflag = 0;
        if (b->bbone_inherit_end_roll) bflag |= 1; // BBONE_ADD_PARENT_END_ROLL
        if (b->bbone_scale_easing) bflag |= 2;     // BBONE_SCALE_EASING
        bw_set_i(bb, "bbone_flag", bflag);
        for (int h = 0; h < 2; h++) {
            int hf = b->bbone_handle_scale[h] & 7;
            if (b->bbone_handle_ease[h]) hf |= 8;
            bw_set_i(bb, h ? "bbone_next_flag" : "bbone_prev_flag", hf);
        }
    }
    // Links: parents, children, B-Bone handles
    bw_list_clear(ar, "bonebase");
    for (int i = 0; i < n; i++) {
        const Bone* b = &a->bones[i];
        int p = b->parent >= 0 && b->parent < n ? b->parent : -1;
        if (p >= 0) {
            bw_set_ptr(bones[i], "parent", 0, bones[p].addr);
            bw_list_append(bones[p], "childbase", bones[i]);
        } else {
            bw_list_append(ar, "bonebase", bones[i]);
        }
        for (int h = 0; h < 2; h++) {
            int hb = b->bbone_handle[h][0] ? armature_find_bone(a, b->bbone_handle[h]) : -1;
            bw_set_ptr(bones[i], h ? "bbone_next" : "bbone_prev", 0, hb >= 0 ? bones[hb].addr : 0);
        }
    }
    // Bone collections (a list in the file; 4.1+ rebuilds its array from it)
    bw_list_clear(ar, "collections");
    BlendRef tcol = blend_list_first(bw_tpl_id_ref(w, "ARTplArmData"), "collections");
    for (int k = 0; k < a->collection_count; k++) {
        BwRef bc = blend_ok(tcol) ? bw_clone(w, tcol, 0, "BoneCollection.next BoneCollection.prev BoneCollection.bones "
                                                         "BoneCollection.prop BoneCollection.system_properties",
                                             NULL, NULL)
                                  : bw_new(w, "BoneCollection", 1);
        bw_set_str(bc, "name", a->collections[k].name);
        bw_set_flag(bc, "flags", 1, a->collections[k].visible); // BONECOLL_VISIBLE
        // the rig panel as Rigify keeps it: rigify_ui_row (0: not in the panel)
        bw_set_ptr(bc, "prop", 0, coll_panel_props(e, a->collections[k].panel_show ? a->collections[k].panel_row : 0));
        bw_set_i(bc, "child_index", 0);
        bw_set_i(bc, "child_count", 0);
        for (int i = 0; i < n; i++) {
            if (!(a->bones[i].collections & (1u << k))) continue;
            BwRef m = bw_new(w, "BoneCollectionMember", 1);
            bw_set_ptr(m, "bone", 0, bones[i].addr);
            bw_list_append(bc, "bones", m);
        }
        bw_list_append(ar, "collections", bc);
    }
    bw_set_i(ar, "collection_array_num", a->collection_count);
    bw_set_i(ar, "collection_root_count", a->collection_count);
    bw_set_i(ar, "runtime_active_collection_index|active_collection_index", a->collection_active);
    bw_set_str(ar, "active_collection_name", a->collection_active >= 0 && a->collection_active < a->collection_count
                                                 ? a->collections[a->collection_active].name : "");
    free(rest);
    free(bones);
    bw_set_i(bw_member(ar, "id"), "us", 1);
    e->rep->armatures++;
    e->rep->bones += n;
    return ar.addr;
}

// ---------------------------------------------------------------------------
// Custom properties
// ---------------------------------------------------------------------------

// The template group to clone for custom properties (object: TplArm's id.properties; bone: its pose bone's prop).
static BlendRef tpl_prop_group(Exp* e, bool bone) {
    BlendRef ob = bw_tpl_id_ref(&e->w, "OBTplArm");
    if (!bone) return blend_deref(blend_member(ob, "id"), "properties");
    BlendRef pose = blend_deref(ob, "pose");
    for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
        char nm[64];
        if (strcmp(blend_str(pc, "name", nm, sizeof nm), "Bone") == 0) return blend_deref(pc, "prop");
    }
    return blend_null();
}

// The template property of a kind (its IDProperty with its UI data) in a group.
static BlendRef tpl_prop(BlendRef group, const char* name) {
    BlendRef data = blend_member(group, "data");
    for (BlendRef p = blend_list_first(data, "group"); blend_ok(p); p = blend_list_next(p)) {
        char nm[64];
        if (strcmp(blend_str(p, "name", nm, sizeof nm), name) == 0) return p;
    }
    return blend_null();
}

// A bone collection's properties: Rigify's rigify_ui_row (the rig panel's row, 0 = not shown).
static uint64_t coll_panel_props(Exp* e, int row) {
    BlendRef tg = tpl_prop_group(e, true);
    BlendRef proto = blend_ok(tg) ? tpl_prop(tg, "tpl_int") : blend_null();
    if (!blend_ok(proto)) return 0;
    BwRef g = bw_clone(&e->w, tg, 0, "IDPropertyData.group", NULL, NULL);
    BwRef ip = bw_clone(&e->w, proto, 0, "IDProperty.next IDProperty.prev IDProperty.ui_data", NULL, NULL);
    bw_set_str(ip, "name", "rigify_ui_row");
    bw_set_i(bw_member(ip, "data"), "val", row < 0 ? 0 : row);
    bw_list_append(bw_member(g, "data"), "group", ip);
    bw_set_i(g, "len", 1);
    return g.addr;
}

static void put_double(BwRef data, double v) {
    const BlendField* fd = blend_field(data.w->tpl, data.st, "val");
    if (fd) memcpy(data.p + fd->offset, &v, 8);
}

// Blender's IDProperty types (DNA_ID.h)
enum { XIDP_STRING = 0, XIDP_INT = 1, XIDP_FLOAT = 2, XIDP_ARRAY = 5, XIDP_GROUP = 6, XIDP_ID = 7, XIDP_DOUBLE = 8,
       XIDP_IDPARRAY = 9, XIDP_BOOLEAN = 10 };

typedef struct ExpIdFix {
    BwRef data;          // the IDPropertyData
    uint16_t code;
    char name[TL_CURVE_PROP_LEN];
} ExpIdFix;

// The properties of one owner being written
typedef struct PropW {
    Exp* e;
    int* idx;
    int n;
    BlendRef tgo, tgb; // the template's object and bone groups (their tpl_float, tpl_int, tpl_bool)
} PropW;

// The number to write: the file's own when the value was not changed since (ints past 2^24, doubles)
static double prop_number(const CustomProp* p) {
    if ((p->pflags & PROPF_EXACT) && (float)p->exact == p->value) return p->exact;
    return p->value;
}

static BwRef new_idprop(Exp* e, int type, const char* name) {
    BwRef ip = bw_new(&e->w, "IDProperty", 1);
    if (!bw_ok(ip)) return ip;
    bw_set_i(ip, "type", type);
    bw_set_str(ip, "name", name);
    return ip;
}

// The UI data of a text, array or reference (description, subtype, an array's limits)
static void write_prop_ui(Exp* e, BwRef ip, const CustomProp* p, int elem) {
    if (p->pflags & PROPF_NO_UI) return;
    const char* st = p->type == PROP_STRING ? "IDPropertyUIDataString" : p->type == PROP_ID ? "IDPropertyUIDataID"
                   : elem == PROP_INT ? "IDPropertyUIDataInt" : elem == PROP_BOOL ? "IDPropertyUIDataBool"
                   : "IDPropertyUIDataFloat";
    if (!bw_has_struct(&e->w, st)) return;
    BwRef ui = bw_new(&e->w, st, 1);
    if (!bw_ok(ui)) return;
    BwRef base = bw_member(ui, "base");
    if (p->desc[0] || (p->pflags & PROPF_DESC)) bw_set_ptr(base, "description", 0, bw_string(&e->w, p->desc));
    bw_set_i(base, "rna_subtype", p->sub_ui);
    if (p->type == PROP_ARRAY && elem != PROP_BOOL) {
        bw_set_f(ui, "min", p->min);
        bw_set_f(ui, "max", p->max);
        bw_set_f(ui, "soft_min", p->soft_min);
        bw_set_f(ui, "soft_max", p->soft_max);
        bw_set_f(ui, "step", p->step != 0.0f ? p->step : 1); // the file's, else Blender's default
        if (p->precision) bw_set_i(ui, "precision", p->precision);
        if (elem == PROP_FLOAT) bw_set_i(ui, "precision", 3);
    }
    if (p->type == PROP_ID) bw_set_i(ui, "id_type", p->idcode);
    bw_set_ptr(ip, "ui_data", 0, ui.addr);
}

static void fill_prop_group(PropW* pw, BwRef group, const char* path, int sys);

// One property as an IDProperty (with what it holds); a NULL ref when it cannot be made.
static BwRef write_prop(PropW* pw, const CustomProp* p) {
    Exp* e = pw->e;
    Scene* s = e->s;
    BwRef ip = { 0 };
    if (prop_type_is_number(p->type)) {
        BlendRef proto = p->type == PROP_FLOAT ? tpl_prop(pw->tgo, "tpl_float")
                                               : (p->type == PROP_INT ? tpl_prop(pw->tgb, "tpl_int") : tpl_prop(pw->tgb, "tpl_bool"));
        if (!blend_ok(proto)) return ip;
        ip = bw_clone(&e->w, proto, 0,
                      p->pflags & PROPF_NO_UI ? "IDProperty.next IDProperty.prev IDProperty.ui_data"
                                              : "IDProperty.next IDProperty.prev", NULL, NULL);
        if (!bw_ok(ip)) return ip;
        bw_set_str(ip, "name", p->name);
        BwRef d = bw_member(ip, "data");
        BwRef ui = bw_deref(ip, "ui_data", NULL);
        BwRef base = bw_member(ui, "base");
        if (bw_ok(base)) {
            bw_set_str(base, "description", p->desc);
            if (!p->desc[0] && (p->pflags & PROPF_DESC)) bw_set_ptr(base, "description", 0, bw_string(&e->w, "")); // "", not none
            if (p->sub_ui) bw_set_i(base, "rna_subtype", p->sub_ui);
        }
        if (p->type == PROP_FLOAT) {
            if (p->pflags & PROPF_SINGLE) { // IDP_FLOAT: the float's bits in val
                float f = p->value;
                int32_t bits;
                memcpy(&bits, &f, 4);
                bw_set_i(ip, "type", XIDP_FLOAT);
                bw_set_i(d, "val", bits);
                bw_set_i(d, "val2", 0);
            } else {
                put_double(d, prop_number(p));
            }
            bw_set_f(ui, "min", p->min);
            bw_set_f(ui, "max", p->max);
            bw_set_f(ui, "soft_min", p->soft_min);
            bw_set_f(ui, "soft_max", p->soft_max);
            bw_set_f(ui, "default_value", p->def);
        } else if (p->type == PROP_INT) {
            bw_set_i(d, "val", (long long)llround(prop_number(p)));
            bw_set_i(ui, "min", (long long)lroundf(fmaxf(p->min, -2147483648.0f)));
            bw_set_i(ui, "max", (long long)lroundf(fminf(p->max, 2147483520.0f)));
            bw_set_i(ui, "soft_min", (long long)lroundf(fmaxf(p->soft_min, -2147483648.0f)));
            bw_set_i(ui, "soft_max", (long long)lroundf(fminf(p->soft_max, 2147483520.0f)));
            bw_set_i(ui, "default_value", (long long)lroundf(p->def));
        } else {
            bw_set_i(d, "val", p->value != 0.0f ? 1 : 0);
            bw_set_i(ui, "default_value", p->def != 0.0f ? 1 : 0);
        }
        if (bw_ok(ui) && p->step != 0.0f) bw_set_f(ui, "step", p->step); // the file's UI step and precision
        if (bw_ok(ui) && p->precision) bw_set_i(ui, "precision", p->precision);
        uint32_t el = 0;
        const uint8_t* items = p->type == PROP_INT ? rig_prop_data(s, p, &el) : NULL;
        if (bw_ok(ui) && items && el && bw_has(ui, "enum_items") && bw_has_struct(&e->w, "IDPropertyUIDataEnumItem")) {
            int n = 0;
            for (uint32_t k = 0; k < el; k++) n += items[k] == 0x1e;
            BwRef arr = n ? bw_new(&e->w, "IDPropertyUIDataEnumItem", (size_t)n) : (BwRef){ 0 };
            const char* q = (const char*)items;
            for (int k = 0; bw_ok(arr) && k < n; k++) {
                char fl[5][400];
                for (int j = 0; j < 5; j++) {
                    const char* end = q;
                    while (*end && *end != 0x1f && *end != 0x1e) end++;
                    snprintf(fl[j], sizeof fl[j], "%.*s", (int)(end - q), q);
                    q = *end ? end + 1 : end;
                }
                BwRef it = bw_elem(arr, (size_t)k);
                bw_set_str(it, "identifier", fl[0]);
                bw_set_str(it, "name", fl[1]);
                bw_set_str(it, "description", fl[2]);
                bw_set_i(it, "value", atoi(fl[3]));
                bw_set_i(it, "icon", atoi(fl[4]));
            }
            bw_set_ptr(ui, "enum_items", 0, bw_ok(arr) ? arr.addr : 0);
            bw_set_i(ui, "enum_items_num", bw_ok(arr) ? n : 0);
        }
        if (p->idflag || (p->pflags & PROPF_NO_UI)) bw_set_i(ip, "flag", p->idflag); // the file's (else the template's)
        return ip;
    }
    uint32_t dl = 0;
    const uint8_t* data = rig_prop_data(s, p, &dl);
    switch (p->type) {
    case PROP_STRING: {
        ip = new_idprop(e, XIDP_STRING, p->name);
        if (!bw_ok(ip)) return ip;
        bool bytes = (p->pflags & PROPF_BYTES) != 0;
        size_t n = (size_t)dl + (bytes ? 0 : 1); // a text keeps its zero (rig_prop_data's)
        static const uint8_t zero = 0;
        uint64_t a = n ? bw_raw(&e->w, data ? data : &zero, n, NULL) : 0;
        BwRef d = bw_member(ip, "data");
        bw_set_ptr(d, "pointer", 0, a);
        bw_set_i(ip, "subtype", bytes ? 1 : 0);
        bw_set_i(ip, "len", (long long)n);
        bw_set_i(ip, "totallen", (long long)n);
        write_prop_ui(e, ip, p, p->type);
        break;
    }
    case PROP_ARRAY: {
        ip = new_idprop(e, XIDP_ARRAY, p->name);
        if (!bw_ok(ip)) return ip;
        int n = 0;
        const double* v = rig_prop_array(s, p, &n);
        int sub = p->sub == PROP_INT ? XIDP_INT : p->sub == PROP_BOOL ? XIDP_BOOLEAN
                : (p->pflags & PROPF_SINGLE) ? XIDP_FLOAT : XIDP_DOUBLE;
        size_t es = sub == XIDP_DOUBLE ? 8 : sub == XIDP_BOOLEAN ? 1 : 4;
        uint64_t a = 0;
        uint8_t* out = n ? bw_raw_alloc(&e->w, es * (size_t)n, NULL, &a) : NULL;
        for (int k = 0; out && k < n; k++) {
            uint8_t* o = out + es * (size_t)k;
            if (sub == XIDP_DOUBLE) memcpy(o, &v[k], 8);
            else if (sub == XIDP_FLOAT) { float f = (float)v[k]; memcpy(o, &f, 4); }
            else if (sub == XIDP_BOOLEAN) o[0] = v[k] != 0.0;
            else { int32_t x = (int32_t)llround(v[k]); memcpy(o, &x, 4); }
        }
        bw_set_ptr(bw_member(ip, "data"), "pointer", 0, a);
        bw_set_i(ip, "subtype", sub);
        bw_set_i(ip, "len", n);
        bw_set_i(ip, "totallen", n);
        write_prop_ui(e, ip, p, p->sub);
        break;
    }
    case PROP_GROUP: {
        ip = new_idprop(e, XIDP_GROUP, p->name);
        char path[TL_CURVE_PROP_LEN];
        if (bw_ok(ip) && rig_prop_path(p, path, sizeof path)) fill_prop_group(pw, ip, path, -1);
        break;
    }
    case PROP_LIST: {
        ip = new_idprop(e, XIDP_IDPARRAY, p->name);
        char path[TL_CURVE_PROP_LEN];
        if (!bw_ok(ip) || !rig_prop_path(p, path, sizeof path)) break;
        int n = p->list_len;
        BwRef arr = n > 0 ? bw_new(&e->w, "IDProperty", (size_t)n) : (BwRef){ 0 };
        for (int k = 0; bw_ok(arr) && k < n; k++) {
            BwRef el = bw_elem(arr, (size_t)k);
            bw_set_i(el, "type", XIDP_GROUP);
            char ep[TL_CURVE_PROP_LEN + 16];
            snprintf(ep, sizeof ep, "%s[%d]", path, k);
            fill_prop_group(pw, el, ep, -1);
        }
        bw_set_ptr(bw_member(ip, "data"), "pointer", 0, bw_ok(arr) ? arr.addr : 0);
        bw_set_i(ip, "len", bw_ok(arr) ? n : 0);
        bw_set_i(ip, "totallen", bw_ok(arr) ? n : 0);
        break;
    }
    case PROP_ID: {
        ip = new_idprop(e, XIDP_ID, p->name);
        if (!bw_ok(ip)) return ip;
        write_prop_ui(e, ip, p, p->type);
        if (!data || !dl) break;
        if (e->idfix_count >= e->idfix_cap) {
            int cap = e->idfix_cap ? e->idfix_cap * 2 : 32;
            ExpIdFix* nf = realloc(e->idfix, sizeof *nf * (size_t)cap);
            if (!nf) break;
            e->idfix = nf;
            e->idfix_cap = cap;
        }
        ExpIdFix* fx = &e->idfix[e->idfix_count++];
        fx->data = bw_member(ip, "data");
        fx->code = p->idcode;
        snprintf(fx->name, sizeof fx->name, "%s", (const char*)data);
        break;
    }
    default: break;
    }
    if (bw_ok(ip)) bw_set_i(ip, "flag", p->idflag);
    return ip;
}

// The owner's properties directly in `path` into a group IDProperty; sys: at the owner's level, 1 = only Blender 5's
// system properties, 0 = only the others, -1 = all
static void fill_prop_group(PropW* pw, BwRef group, const char* path, int sys) {
    const Scene* s = pw->e->s;
    int count = 0;
    for (int k = 0; k < pw->n; k++) {
        const CustomProp* p = &s->rig.props[pw->idx[k]];
        if (strcmp(p->group, path) != 0) continue;
        if (sys >= 0 && ((p->pflags & PROPF_SYSTEM) != 0) != (sys == 1)) continue;
        BwRef ip = write_prop(pw, p);
        if (!bw_ok(ip)) continue;
        bw_list_append(bw_member(group, "data"), "group", ip);
        count++;
    }
    bw_set_i(group, "len", count);
}

// Properties of an owner (object, or a bone of it) into a new group; 0 when it has none. sys: as fill_prop_group.
static uint64_t write_props_sys(Exp* e, int object, const char* bone, int sys) {
    Scene* s = e->s;
    PropW pw = { e, NULL, 0, tpl_prop_group(e, false), tpl_prop_group(e, true) };
    BlendRef tg = tpl_prop_group(e, bone != NULL);
    if (!blend_ok(tg)) return 0;
    const char* b = bone ? bone : "";
    int top = 0;
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object != object || strcmp(p->bone, b) != 0) continue;
        if (!p->group[0] && (sys < 0 || ((p->pflags & PROPF_SYSTEM) != 0) == (sys == 1))) top++;
        if (pw.n % 64 == 0) {
            int* ni = realloc(pw.idx, sizeof *ni * (size_t)(pw.n + 64));
            if (!ni) break;
            pw.idx = ni;
        }
        pw.idx[pw.n++] = i;
    }
    uint64_t addr = 0;
    if (top) {
        BwRef g = bw_clone(&e->w, tg, 0, "IDPropertyData.group", NULL, NULL);
        if (bw_ok(g)) {
            fill_prop_group(&pw, g, "", sys);
            addr = g.addr;
        }
    }
    free(pw.idx);
    return addr;
}

// The owner's properties and (when the version has them, 5.0+) system properties
static void write_owner_props(Exp* e, BwRef owner, const char* member, int object, const char* bone) {
    bool has_sys = bw_has(owner, "system_properties");
    bw_set_ptr(owner, member, 0, write_props_sys(e, object, bone, has_sys ? 0 : -1));
    if (has_sys) bw_set_ptr(owner, "system_properties", 0, write_props_sys(e, object, bone, 1));
}

// The Scene's properties: the file's (owner TL_OWNER_SCENE) and the "cycles" group the exporter filled; the template's
// own (its add-ons' groups) stay out.
BwRef exp_write_scene_props(Exp* e, BwRef sc, bool* from_file) {
    BwRef id = bw_member(sc, "id");
    bool has_sys = bw_has(id, "system_properties");
    BwRef cyc = exp_idprop_find(bw_deref(id, has_sys ? "system_properties" : "properties", "IDProperty"), "cycles");
    if (!bw_ok(cyc)) cyc = exp_idprop_find(bw_deref(id, "properties", "IDProperty"), "cycles");
    // Cycles' group of an imported scene: in Blender 5 a system property whatever the file was
    // (a file can have two: a stale one in properties next to Blender 5's in system_properties; that one is Cycles')
    int ci = -1, other = -1;
    for (int i = 0; i < e->s->rig.prop_count; i++) {
        const CustomProp* p = &e->s->rig.props[i];
        if (p->object != TL_OWNER_SCENE || p->bone[0] || p->group[0] || strcmp(p->name, "cycles") != 0) continue;
        if ((p->pflags & PROPF_SYSTEM) && ci < 0) ci = i;
        else if (other < 0) other = i;
    }
    if (ci < 0) ci = other, other = -1;
    if (ci >= 0 && other < 0) { // the only one goes where this version keeps Cycles'
        CustomProp* cp = &e->s->rig.props[ci];
        cp->pflags = (uint8_t)(has_sys ? cp->pflags | PROPF_SYSTEM : cp->pflags & ~PROPF_SYSTEM);
    }
    *from_file = ci >= 0;
    uint64_t gp = write_props_sys(e, TL_OWNER_SCENE, NULL, has_sys ? 0 : -1);
    uint64_t gs = has_sys ? write_props_sys(e, TL_OWNER_SCENE, NULL, 1) : 0;
    if (ci >= 0) { // the file's: written with the others
        bool in_sys = (e->s->rig.props[ci].pflags & PROPF_SYSTEM) != 0 && has_sys;
        cyc = exp_idprop_find(bw_at(&e->w, in_sys ? gs : gp, "IDProperty"), "cycles");
    } else if (bw_ok(cyc)) { // the template's, into the system group (5.x) or the properties (4.x)
        uint64_t* host = has_sys ? &gs : &gp;
        if (!*host) {
            BlendRef tg = tpl_prop_group(e, false);
            BwRef g = blend_ok(tg) ? bw_clone(&e->w, tg, 0, "IDPropertyData.group", NULL, NULL) : (BwRef){ 0 };
            if (bw_ok(g)) bw_set_i(g, "len", 0);
            *host = bw_ok(g) ? g.addr : 0;
        }
        BwRef g = bw_at(&e->w, *host, "IDProperty");
        if (bw_ok(g)) {
            bw_list_append(bw_member(g, "data"), "group", cyc);
            bw_set_i(g, "len", (long long)bw_get_num(g, "len", 0, 0) + 1);
        }
    }
    bw_set_ptr(id, "properties", 0, gp);
    if (has_sys) bw_set_ptr(id, "system_properties", 0, gs);
    return cyc;
}

void exp_write_owner_props(Exp* e, BwRef owner, const char* member, int object, const char* bone) {
    write_owner_props(e, owner, member, object, bone);
}

void exp_write_object_props(Exp* e, BwRef ob, int object) {
    write_owner_props(e, bw_member(ob, "id"), "properties", object, NULL);
}

// The datablock a reference names, by its kind and name (0: not in the file)
static uint64_t prop_id_addr(Exp* e, uint16_t code, const char* name) {
    Scene* s = e->s;
    char c0 = (char)(code & 0xff), c1 = (char)(code >> 8);
    if (c0 == 'O' && c1 == 'B') {
        for (int i = 0; i < s->object_count; i++)
            if (e->export_ob[i] && strcmp(s->objects[i].name, name) == 0) return e->ob_addr[i];
    } else if (c0 == 'M' && c1 == 'A') {
        for (int i = 0; i < s->material_count; i++)
            if (e->ma_addr[i] && strcmp(s->materials[i].name, name) == 0) return e->ma_addr[i];
    } else if (c0 == 'G' && c1 == 'R' && e->coll_addr) {
        for (int i = 1; i < s->colls.count; i++)
            if (e->coll_addr[i] && strcmp(s->colls.items[i].name, name) == 0) return e->coll_addr[i];
    } else if (c0 == 'S' && c1 == 'C') {
        return e->scene;
    } else if (c0 == 'T' && c1 == 'X') {
        return text_addr(e, name);
    }
    return 0;
}

// The scene's Text datablocks (rig.h: TL_PROP_TEXT) as Blender's Text with its lines; returns the one named (0: none)
static uint64_t text_addr(Exp* e, const char* name) {
    Scene* s = e->s;
    for (int i = 0; i < s->rig.prop_count; i++) {
        CustomProp* p = &s->rig.props[i];
        if (p->object != TL_OWNER_SCENE || strcmp(p->bone, TL_PROP_TEXT) != 0 || strcmp(p->name, name) != 0) continue;
        if (p->exact != 0.0) return (uint64_t)p->exact; // written already (its address while exporting)
        int keep_group = bw_group(&e->w);
        BwRef t = bw_new_id(&e->w, BLEND_CODE('T', 'X', 0, 0), "Text");
        if (!bw_ok(t)) return 0;
        bw_set_group(&e->w, t); // its lines are its data
        bw_set_id_name(t, "TX", p->name);
        bw_set_i(bw_member(t, "id"), "us", 1);
        bw_set_i(t, "flags", p->list_len);
        if (p->desc[0]) bw_set_str(t, "filepath|name", p->desc);
        uint32_t len = 0;
        const uint8_t* body = rig_prop_data(s, p, &len);
        const char* q = body ? (const char*)body : "";
        const char* end = q + len;
        BwRef first = { 0 };
        for (;;) { // one TextLine per line (an empty text has one empty line, as Blender's)
            const char* nl = q;
            while (nl < end && *nl != '\n') nl++;
            BwRef l = bw_new(&e->w, "TextLine", 1);
            if (!bw_ok(l)) break;
            size_t n = (size_t)(nl - q);
            char* line = malloc(n + 1);
            if (line) {
                memcpy(line, q, n);
                line[n] = 0;
                bw_set_ptr(l, "line", 0, bw_raw(&e->w, line, n + 1, NULL));
                free(line);
            }
            bw_set_i(l, "len", (long long)n);
            bw_list_append(t, "lines", l);
            if (!bw_ok(first)) first = l;
            if (nl >= end) break;
            q = nl + 1;
        }
        bw_set_ptr(t, "curl", 0, first.addr);
        bw_set_ptr(t, "sell", 0, first.addr);
        p->exact = (double)t.addr;
        bw_set_group_index(&e->w, keep_group);
        return t.addr;
    }
    return 0;
}

void exp_resolve_prop_ids(Exp* e) {
    Scene* s = e->s;
    for (int i = 0; i < s->rig.prop_count; i++) // every Text, used or not (their exact holds the address meanwhile)
        if (s->rig.props[i].object == TL_OWNER_SCENE && strcmp(s->rig.props[i].bone, TL_PROP_TEXT) == 0) s->rig.props[i].exact = 0.0;
    for (int i = 0; i < s->rig.prop_count; i++)
        if (s->rig.props[i].object == TL_OWNER_SCENE && strcmp(s->rig.props[i].bone, TL_PROP_TEXT) == 0)
            text_addr(e, s->rig.props[i].name);
    for (int i = 0; i < e->idfix_count; i++) {
        uint64_t a = prop_id_addr(e, e->idfix[i].code, e->idfix[i].name);
        bw_set_ptr(e->idfix[i].data, "pointer", 0, a); // not in the file: None, as Blender reads a missing ID
    }
}

// ---------------------------------------------------------------------------
// Constraints
// ---------------------------------------------------------------------------

static const char* const CON_TPL[CON_COUNT] = {
    NULL, "TplIK", "TplCOPY_LOCATION", "TplCOPY_ROTATION", "TplCOPY_SCALE", "TplCOPY_TRANSFORMS", "TplDAMPED_TRACK",
    "TplLIMIT_LOCATION", "TplLIMIT_ROTATION", "TplLIMIT_SCALE", "TplSTRETCH_TO", "TplCHILD_OF", "TplARMATURE",
    "TplTRANSFORM", "TplTRACK_TO", "TplLOCKED_TRACK", "TplLIMIT_DISTANCE", "TplMAINTAIN_VOLUME", "TplACTION",
    "TplSPLINE_IK",
};

static BlendRef tpl_constraint(Exp* e, int type) {
    if (type <= 0 || type >= CON_COUNT || !CON_TPL[type]) return blend_null();
    BlendRef ob = bw_tpl_id_ref(&e->w, "OBTplArm");
    BlendRef pose = blend_deref(ob, "pose");
    for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
        char nm[64];
        if (strcmp(blend_str(pc, "name", nm, sizeof nm), "Con") != 0) continue;
        for (BlendRef c = blend_list_first(pc, "constraints"); blend_ok(c); c = blend_list_next(c))
            if (strcmp(blend_str(c, "name", nm, sizeof nm), CON_TPL[type]) == 0) return c;
    }
    return blend_null();
}

static const int SPACE_MAP[CON_SPACE_COUNT] = { 0, 2, 3, 1, 5 }; // world, pose, local with parent, local, custom

static int object_by_name(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// The target object of a constraint (its armature for "" names), 0 when not written.
static uint64_t con_target(Exp* e, const BoneConstraint* c, int owner) {
    int t = c->target_obj[0] ? object_by_name(e->s, c->target_obj) : owner;
    return t >= 0 ? e->ob_addr[t] : 0;
}

// The Action constraint's action by name.
static uint64_t action_addr_by_name(Exp* e, const char* name) {
    for (int i = 0; i < e->s->action_cap; i++) {
        const Action* a = scene_action_c(e->s, i);
        if (a && strcmp(a->name, name) == 0) return e->ac_addr[i];
    }
    return 0;
}

static void limit_minmax(BwRef d, const BoneConstraint* c, bool rot) {
    static const char* const mn[3] = { "xmin", "ymin", "zmin" };
    static const char* const mx[3] = { "xmax", "ymax", "zmax" };
    int flag = 0;
    for (int k = 0; k < 3; k++) {
        bw_set_f(d, mn[k], c->min[k]);
        bw_set_f(d, mx[k], c->max[k]);
        if (rot) {
            if (c->axis[k]) flag |= 1 << k; // LIMIT_XROT, YROT, ZROT
        } else if (c->axis[k]) {
            flag |= 3 << (2 * k); // LIMIT_XMIN | LIMIT_XMAX ...
        }
    }
    bw_set_i(d, "flag", flag);
}

// Bones of an IK / Spline IK chain: `chain` of them, or up to the root (0).
static int chain_length(Exp* e, int object, int bone, int chain) {
    const Object* o = &e->s->objects[object];
    if (bone < 0 || o->armature < 0) return chain > 0 ? chain : 1;
    const Armature* a = &e->s->armatures[o->armature];
    int n = 0;
    for (int b = bone; b >= 0 && (chain <= 0 || n < chain); b = a->bones[b].parent) n++;
    return n > 0 ? n : 1;
}

void exp_write_spline_curves(Exp* e) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    BlendRef tcob = bw_tpl_id_ref(w, "OBTplCurve");
    BlendRef thook = blend_list_first(tcob, "modifiers");
    BlendRef tnurb = blend_list_first(bw_tpl_id_ref(w, "CUTplCurveData"), "nurb");
    BlendRef tbez = blend_deref(tnurb, "bezt");
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!e->export_ob[i] || o->type != OBJ_ARMATURE || o->armature < 0) continue;
        const Armature* a = &s->armatures[o->armature];
        mat4 owner_world = object_matrix(o), owner_inv;
        mat4_inverse(owner_world, &owner_inv);
        for (int b = 0; b < a->bone_count; b++)
            for (int k = 0; k < a->bones[b].con_count; k++) {
                const BoneConstraint* c = &a->bones[b].cons[k];
                if (c->type != CON_SPLINE_IK) continue;
                // Controls: bones of the target armature (this one for ""), at rest, in this armature's space
                int to = c->target_obj[0] ? object_by_name(s, c->target_obj) : i;
                if (to < 0 || !e->ob_addr[to] || s->objects[to].type != OBJ_ARMATURE || s->objects[to].armature < 0) continue;
                const Armature* ta = &s->armatures[s->objects[to].armature];
                mat4 to_owner = mat4_mul(owner_inv, object_matrix(&s->objects[to]));
                int nc = 0;
                vec3 P[TL_CON_LIST_MAX], Y[TL_CON_LIST_MAX];
                mat4 bind[TL_CON_LIST_MAX];
                char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
                for (int j = 0; j < con_list_count(c) && nc < TL_CON_LIST_MAX; j++) {
                    char nm[TL_BONE_NAME_LEN];
                    if (!con_list_get(c, j, nm)) continue;
                    int cb = armature_find_bone(ta, nm);
                    if (cb < 0) continue;
                    mat4 rest = mat4_mul(to_owner, bone_rest_matrix(ta->bones[cb].head, ta->bones[cb].tail, ta->bones[cb].roll));
                    P[nc] = mat4_mul_point(rest, v3(0, 0, 0));
                    Y[nc] = v3_norm(mat4_mul_dir(rest, v3(0, 1, 0)));
                    bind[nc] = rest;
                    snprintf(names[nc], sizeof names[nc], "%s", nm);
                    nc++;
                }
                if (nc < 2) continue;
                // Curve data: one Bezier spline, handles as Tlender's solver builds them at rest
                char cname[TL_NAME_LEN + TL_BONE_NAME_LEN + 8];
                snprintf(cname, sizeof cname, "%.24s_%.24s_spline", o->name, a->bones[b].name);
                BwRef cu = bw_clone_id(w, "CUTplCurveData", "Curve.nurb Curve.mat Curve.key Curve.adt", NULL, NULL);
                bw_set_id_name(cu, "CU", cname);
                BwRef nu = blend_ok(tnurb) ? bw_clone(w, tnurb, 0, "Nurb.next Nurb.prev Nurb.bezt Nurb.bp", NULL, NULL)
                                           : bw_new(w, "Nurb", 1);
                bw_set_i(nu, "type", 1); // CU_BEZIER
                bw_set_i(nu, "pntsu", nc);
                bw_set_i(nu, "pntsv", 1);
                BwRef bz = bw_new(w, "BezTriple", (size_t)nc);
                for (int j = 0; j < nc; j++) {
                    vec3 dir;
                    if (c->list.use_ctrl_rot) dir = Y[j];
                    else {
                        vec3 d = j == 0 ? v3_sub(P[1], P[0]) : j == nc - 1 ? v3_sub(P[j], P[j - 1]) : v3_sub(P[j + 1], P[j - 1]);
                        dir = v3_len(d) > 1e-8f ? v3_norm(d) : v3(0, 0, 1);
                    }
                    float lin = j > 0 ? v3_len(v3_sub(P[j], P[j - 1])) / 3.0f : v3_len(v3_sub(P[1], P[0])) / 3.0f;
                    float lout = j < nc - 1 ? v3_len(v3_sub(P[j + 1], P[j])) / 3.0f : lin;
                    vec3 hin = v3_sub(P[j], v3_scale(dir, lin)), hout = v3_add(P[j], v3_scale(dir, lout));
                    BwRef bt = bw_elem(bz, (size_t)j);
                    if (blend_ok(tbez)) memcpy(bt.p, tbez.p, (size_t)bt.st->size);
                    float vec[9] = { hin.x, hin.y, hin.z, P[j].x, P[j].y, P[j].z, hout.x, hout.y, hout.z };
                    bw_set_fv(bt, "vec", vec, 9);
                    bw_set_i(bt, "h1", 3); // HD_ALIGN
                    bw_set_i(bt, "h2", 3);
                    bw_set_f(bt, "radius", 1.0f);
                }
                bw_set_ptr(nu, "bezt", 0, bz.addr);
                bw_list_append(cu, "nurb", nu);
                bw_set_i(bw_member(cu, "id"), "us", 1);
                // Object: a child of the armature with no transform of its own, so its space is the armature's
                BwRef cob = bw_clone_id(w, "OBTplCurve", "Object.adt Object.pose Object.modifiers Object.constraints "
                                                         "Object.mat Object.matbits Object.parent",
                                        NULL, NULL);
                bw_set_id_name(cob, "OB", cname);
                bw_set_ptr(cob, "data", 0, cu.addr);
                bw_set_ptr(cob, "parent", 0, e->ob_addr[i]);
                bw_set_i(cob, "partype", 0);
                float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
                bw_set_fv(cob, "parentinv", ident, 16);
                float zero[3] = { 0, 0, 0 }, one[3] = { 1, 1, 1 };
                bw_set_fv(cob, "loc", zero, 3);
                bw_set_fv(cob, "rot", zero, 3);
                bw_set_fv(cob, "size|scale", one, 3);
                bw_list_clear(cob, "modifiers");
                for (int j = 0; j < nc; j++) {
                    BwRef hk = blend_ok(thook) ? bw_clone(w, thook, 0, "ModifierData.next ModifierData.prev "
                                                                       "HookModifierData.object HookModifierData.indexar",
                                                          NULL, NULL)
                                               : bw_new(w, "HookModifierData", 1);
                    char mname[80];
                    snprintf(mname, sizeof mname, "Hook-%s", names[j]);
                    BwRef md = bw_member(hk, "modifier");
                    bw_set_str(md, "name", mname);
                    bw_set_i(md, "persistent_uid", 1000 + j);
                    bw_set_ptr(hk, "object", 0, e->ob_addr[to]);
                    bw_set_str(hk, "subtarget", names[j]);
                    mat4 inv; // the bone's rest matrix in the curve's space, inverted: the hook starts with no effect
                    mat4_inverse(bind[j], &inv);
                    bw_set_fv(hk, "parentinv", inv.m, 16);
                    bw_set_fv(hk, "cent", &P[j].x, 3);
                    int32_t idx[3] = { 3 * j, 3 * j + 1, 3 * j + 2 };
                    bw_set_ptr(hk, "indexar", 0, bw_raw(w, idx, sizeof idx, NULL));
                    bw_set_i(hk, "totindex", 3);
                    bw_set_f(hk, "falloff", 0.0f);
                    bw_list_append(cob, "modifiers", hk);
                }
                bw_set_i(bw_member(cob, "id"), "us", 1);
                if (e->extra_count == e->extra_cap) {
                    e->extra_cap = e->extra_cap ? e->extra_cap * 2 : 8;
                    e->extra_ob = realloc(e->extra_ob, sizeof *e->extra_ob * (size_t)e->extra_cap);
                }
                e->extra_ob[e->extra_count++] = cob.addr;
                if (e->spline_count == e->spline_cap) {
                    e->spline_cap = e->spline_cap ? e->spline_cap * 2 : 8;
                    e->splines = realloc(e->splines, sizeof *e->splines * (size_t)e->spline_cap);
                }
                e->splines[e->spline_count++] = (struct ExpSpline){ i, b, k, cob.addr };
            }
    }
}

// Blender's pole angle for a Tlender IK. Blender turns the chain so that the root bone's X axis, rotated by the pole
// angle toward its Z axis, points at the pole; Tlender's solver bends toward the pole keeping each bone's twist. So at
// rest Blender needs the angle from the root's X axis to the pole (about the root -> tip direction), plus Tlender's own
// pole angle.
static float ik_pole_angle(Exp* e, int owner, int bone, const BoneConstraint* c) {
    const Scene* s = e->s;
    const Object* o = &s->objects[owner];
    if (!c->pole[0] || bone < 0 || o->armature < 0) return c->pole_angle;
    const Armature* a = &s->armatures[o->armature];
    int root = bone;
    for (int n = 1; a->bones[root].parent >= 0 && (c->chain <= 0 || n < c->chain); n++) root = a->bones[root].parent;
    const Bone* rb = &a->bones[root];
    mat4 rm = bone_rest_matrix(rb->head, rb->tail, rb->roll);
    vec3 x = mat4_mul_dir(rm, v3(1, 0, 0)), z = mat4_mul_dir(rm, v3(0, 0, 1));
    vec3 tip = c->use_tail ? a->bones[bone].tail : a->bones[bone].head;
    // The pole bone (in the target armature, brought into this one's space)
    int to = c->target_obj[0] ? object_by_name(s, c->target_obj) : owner;
    if (to < 0 || s->objects[to].armature < 0) return c->pole_angle;
    const Armature* ta = &s->armatures[s->objects[to].armature];
    int pb = armature_find_bone(ta, c->pole);
    if (pb < 0) return c->pole_angle;
    mat4 inv;
    mat4_inverse(object_matrix(o), &inv);
    vec3 pole = mat4_mul_point(mat4_mul(inv, object_matrix(&s->objects[to])), ta->bones[pb].head);
    vec3 dir = v3_sub(tip, rb->head);
    if (v3_len(dir) < 1e-8f) return c->pole_angle;
    dir = v3_norm(dir);
    vec3 u = v3_sub(pole, rb->head);
    u = v3_sub(u, v3_scale(dir, v3_dot(u, dir)));
    if (v3_len(u) < 1e-8f) return c->pole_angle;
    return atan2f(v3_dot(z, u), v3_dot(x, u)) + c->pole_angle;
}

// One constraint (bone or object) as a bConstraint with its data; invalid when the version or type has none.
static BwRef write_constraint(Exp* e, const BoneConstraint* c, int owner, int bone, int con) {
    BlendWriter* w = &e->w;
    BlendRef proto = tpl_constraint(e, c->type == CON_CAMERA_SOLVER ? CON_LIMIT_LOCATION : c->type);
    if (!blend_ok(proto)) {
        e->lost_constraints++;
        return (BwRef){ 0 };
    }
    BwRef bc = bw_clone(w, proto, 0, "bConstraint.next bConstraint.prev .tar .act .poletar bConstraintTarget.next "
                                     "bConstraintTarget.prev bArmatureConstraint.targets .space_object",
                        NULL, NULL);
    bw_set_str(bc, "name", c->name);
    // "Auto" Euler order: the bone's own (its channels are written as a quaternion), so the order goes in the constraint
    const Object* own = &e->s->objects[owner];
    int auto_order = bone >= 0 && own->armature >= 0 ? e->s->armatures[own->armature].bones[bone].rot_order : 0;
    bw_set_f(bc, "enforce", c->influence);
    bw_set_f(bc, "headtail", c->head_tail);
    bw_set_flag(bc, "flag", 512, !c->enabled); // CONSTRAINT_OFF
    if (c->ui_flag & CON_UI_FROM_FILE) { // a .blend's panel state: the active one, its panels open
        bw_set_flag(bc, "flag", 16, (c->ui_flag & CON_UI_ACTIVE) != 0);
        if (bw_has(bc, "ui_expand_flag")) bw_set_i(bc, "ui_expand_flag", c->ui_expand);
    }
    bw_set_i(bc, "ownspace", SPACE_MAP[c->owner_space % CON_SPACE_COUNT]);
    bw_set_i(bc, "tarspace", SPACE_MAP[c->target_space % CON_SPACE_COUNT]);
    if (c->space_obj[0]) { // the Custom space: its object (exported) and bone
        uint64_t so = 0;
        for (int k = 0; k < e->s->object_count && !so; k++)
            if (e->export_ob[k] && strcmp(e->s->objects[k].name, c->space_obj) == 0) so = e->ob_addr[k];
        bw_set_ptr(bc, "space_object", 0, so);
        bw_set_str(bc, "space_subtarget", c->space_bone);
    }
    if (c->type == CON_CAMERA_SOLVER) return exp_camera_solver(e, bc, c); // blend_export_clip.c
    BwRef d = bw_deref(bc, "data", NULL);
    uint64_t tar = con_target(e, c, owner);
    if (bw_has(d, "tar")) {
        bw_set_ptr(d, "tar", 0, tar);
        bw_set_str(d, "subtarget", c->target);
    }
    switch (c->type) {
    case CON_IK: {
        bool standard = c->ik_solver == IK_SOLVER_STANDARD;
        int flag = (int)bw_get_num(d, "flag", 0, 0) & ~(1 | 2 | 16 | 32);
        if (c->use_tail) flag |= 1;  // CONSTRAINT_IK_TIP
        if (c->stretch) flag |= 16;  // CONSTRAINT_IK_STRETCH
        if (!standard || c->ik_use_location) flag |= 32; // CONSTRAINT_IK_POS
        if (standard && c->ik_use_rotation) flag |= 2;   // CONSTRAINT_IK_ROT
        bw_set_f(d, "weight", standard ? c->ik_weight : 1.0f);
        bw_set_f(d, "orientweight", standard ? c->ik_orient_weight : 1.0f);
        bw_set_i(d, "flag", flag);
        bw_set_i(d, "rootbone", c->chain);
        bw_set_i(d, "iterations", c->iterations > 0 ? c->iterations : 500);
        if (c->pole[0]) {
            bw_set_ptr(d, "poletar", 0, tar);
            bw_set_str(d, "polesubtarget", c->pole);
        }
        bw_set_f(d, "poleangle", standard ? c->pole_angle : ik_pole_angle(e, owner, bone, c)); // the same solver: as it is
        break;
    }
    case CON_COPY_LOCATION:
    case CON_COPY_ROTATION: {
        int flag = 0;
        for (int k = 0; k < 3; k++) {
            if (c->axis[k]) flag |= 1 << k;
            if (c->invert[k]) flag |= 16 << k;
        }
        if (c->type == CON_COPY_LOCATION && c->offset) flag |= 128; // LOCLIKE_OFFSET
        bw_set_i(d, "flag", flag);
        // Copy Rotation: Blender's mix mode; the "offset" of files before v87 puts the target before the owner with all
        // axes (BEFORE, 3) and adds the Euler angles otherwise (ADD, 2), as rig_eval.c evaluates it
        if (c->type == CON_COPY_ROTATION) {
            bw_set_i(d, "mix_mode", c->mix ? c->mix : !c->offset ? 0 : (c->axis[0] && c->axis[1] && c->axis[2] ? 3 : 2));
            bw_set_i(d, "euler_order", c->euler_order ? c->euler_order : auto_order); // the bones go out as quaternions
        }
        break;
    }
    case CON_COPY_SCALE: {
        int flag = (int)bw_get_num(d, "flag", 0, 0) & ~(1 | 2 | 4 | 8);
        for (int k = 0; k < 3; k++)
            if (c->axis[k]) flag |= 1 << k;
        flag &= ~(16 | 32);
        if (c->offset) flag |= 8;     // SIZELIKE_OFFSET
        if (!c->scale_add) flag |= 16; // SIZELIKE_MULTIPLY (use_add off; 2.7's additive offset without it)
        if (c->uniform) flag |= 32;                         // SIZELIKE_UNIFORM
        bw_set_i(d, "flag", flag);
        bw_set_f(d, "power", c->power > 0.0f ? c->power : 1.0f);
        break;
    }
    case CON_COPY_TRANSFORMS:
        bw_set_i(d, "mix_mode", c->mix);
        bw_set_i(d, "flag", c->remove_shear ? 1 : 0); // TRANSLIKE_REMOVE_TARGET_SHEAR
        break;
    case CON_DAMPED_TRACK: bw_set_i(d, "trackflag", c->track); break;
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_SCALE:
        limit_minmax(d, c, false);
        bw_set_i(d, "flag2", c->limit_transform ? 2 : 0); // LIMIT_TRANSFORM (Affect Transform)
        break;
    case CON_LIMIT_ROTATION:
        limit_minmax(d, c, true);
        bw_set_i(d, "flag2", c->limit_transform ? 2 : 0);
        bw_set_i(d, "flag", (int)bw_get_num(d, "flag", 0, 0) | (c->wrap_limit ? 0 : 8)); // LIMIT_ROT_LEGACY
        bw_set_i(d, "euler_order", c->euler_order ? c->euler_order : auto_order); // the bones go out as quaternions
        break;
    case CON_STRETCH_TO: {
        // files before v87 kept only the bulge (0: no volume); the modes and the limits are Blender's
        int vol = c->volume_mode ? c->volume_mode : c->volume <= 0.0f ? 3 : 0;
        bw_set_i(d, "volmode", vol);
        bw_set_f(d, "bulge", c->volume > 0.0f ? c->volume : 1.0f);
        bw_set_f(d, "orglength", c->rest_length);
        bw_set_i(d, "plane", c->stretch_keep == 1 ? 0 : c->stretch_keep == 2 ? 2 : 1); // PLANE_X 0, SWING_Y 1, PLANE_Z 2
        bw_set_i(d, "flag", (c->bulge_min_on ? 1 : 0) | (c->bulge_max_on ? 2 : 0));
        bw_set_f(d, "bulge_min", c->bulge_min);
        bw_set_f(d, "bulge_max", c->bulge_max);
        bw_set_f(d, "bulge_smooth", c->bulge_smooth);
        break;
    }
    case CON_CHILD_OF: {
        int flag = c->childof.channels & 0x1ff;
        if (c->childof.set_inverse) flag |= 512; // CHILDOF_SET_INVERSE
        bw_set_i(d, "flag", flag);
        bw_set_fv(d, "invmat", c->childof.inverse.m, 16);
        break;
    }
    case CON_ARMATURE: {
        BlendRef tt = blend_list_first(blend_deref(proto, "data"), "targets");
        bw_list_clear(d, "targets");
        int nt = con_list_count(c);
        for (int k = 0; k < nt; k++) {
            char nm[TL_BONE_NAME_LEN];
            if (!con_list_get(c, k, nm)) continue;
            BwRef t = blend_ok(tt) ? bw_clone(w, tt, 0, ".next .prev .tar", NULL, NULL) : bw_new(w, "bConstraintTarget", 1);
            bw_set_ptr(t, "tar", 0, tar);
            bw_set_str(t, "subtarget", nm);
            bw_set_f(t, "weight", c->list.weight[k]);
            bw_list_append(d, "targets", t);
        }
        break;
    }
    case CON_TRANSFORMATION: {
        bw_set_i(d, "from", c->xform.from);
        bw_set_i(d, "to", c->xform.to);
        for (int k = 0; k < 3; k++) bw_set_num(d, "map", k, c->xform.map[k]);
        bw_set_i(d, "expo", c->xform.extrapolate ? 1 : 0);
        static const char* const sfx[3] = { "", "_rot", "_scale" };
        char nm[32];
        snprintf(nm, sizeof nm, "from_min%s", sfx[c->xform.from % 3]);
        bw_set_fv(d, nm, c->xform.from_min, 3);
        snprintf(nm, sizeof nm, "from_max%s", sfx[c->xform.from % 3]);
        bw_set_fv(d, nm, c->xform.from_max, 3);
        snprintf(nm, sizeof nm, "to_min%s", sfx[c->xform.to % 3]);
        bw_set_fv(d, nm, c->xform.to_min, 3);
        snprintf(nm, sizeof nm, "to_max%s", sfx[c->xform.to % 3]);
        bw_set_fv(d, nm, c->xform.to_max, 3);
        int mix = c->xform.mix;
        if (c->xform.to == 0) bw_set_i(d, "mix_mode_loc", mix == MIX_REPLACE ? 1 : 0);
        else if (c->xform.to == 1)
            bw_set_i(d, "mix_mode_rot", mix == MIX_REPLACE ? 1 : (mix == MIX_BEFORE ? 2 : (mix == MIX_AFTER ? 3 : 0)));
        else bw_set_i(d, "mix_mode_scale", mix == MIX_MULTIPLY ? 1 : 0);
        break;
    }
    case CON_TRACK_TO:
        bw_set_i(d, "reserved1", c->track);
        bw_set_i(d, "reserved2", c->xform.up);
        bw_set_i(d, "flags", c->xform.target_z ? 1 : 0);
        break;
    case CON_LOCKED_TRACK:
        bw_set_i(d, "trackflag", c->track);
        bw_set_i(d, "lockflag", c->xform.up);
        break;
    case CON_LIMIT_DISTANCE:
        bw_set_f(d, "dist", c->dist.distance);
        bw_set_i(d, "mode", c->dist.mode);
        break;
    case CON_MAINTAIN_VOLUME:
        bw_set_i(d, "flag", c->vol.free_axis);
        bw_set_i(d, "mode", c->vol.mode);
        bw_set_f(d, "volume", c->volume);
        break;
    case CON_ACTION: {
        static const int base[3] = { 20, 0, 10 }; // location, rotation, scale channels
        int ch = c->act.channel % CONCH_COUNT;
        bw_set_i(d, "type", base[ch / 3] + ch % 3);
        static const int mixmap[ACTMIX_COUNT] = { 3, 2, 5, 0, 1, 4 };
        bw_set_i(d, "mix_mode", mixmap[c->act.mix % ACTMIX_COUNT]);
        bw_set_f(d, "min", c->act.min);
        bw_set_f(d, "max", c->act.max);
        bw_set_i(d, "start", (int)lroundf(c->act.frame_start));
        bw_set_i(d, "end", (int)lroundf(c->act.frame_end));
        bw_set_ptr(d, "act", 0, action_addr_by_name(e, c->act.action));
        break;
    }
    case CON_SPLINE_IK: {
        // The curve object made for it (exp_write_spline_curves); the joints are bound by Blender on first use
        uint64_t curve = 0;
        for (int k = 0; k < e->spline_count; k++)
            if (e->splines[k].object == owner && e->splines[k].bone == bone && e->splines[k].con == con)
                curve = e->splines[k].curve_ob;
        if (!curve) e->lost_spline_ik++;
        bw_set_ptr(d, "tar", 0, curve);
        bw_set_ptr(d, "points", 0, 0);
        bw_set_i(d, "numpoints", 0);
        bw_set_i(d, "chainlen", chain_length(e, owner, bone, c->chain));
        int flag = (int)bw_get_num(d, "flag", 0, 0) & ~(1 | 2 | 8);
        if (c->list.even) flag |= 8; // CONSTRAINT_SPLINEIK_EVENSPLITS
        flag |= 16;                  // CONSTRAINT_SPLINEIK_NO_CURVERAD: Tlender's curves have no radius
        bw_set_i(d, "flag", flag);
        bw_set_i(d, "yScaleMode", c->list.y_scale % 3);
        bw_set_i(d, "xzScaleMode", c->list.xz_scale & 3);
        break;
    }
    default: break;
    }

    return bc;
}

void exp_write_object_constraints(Exp* e, BwRef ob, int object) {
    Scene* s = e->s;
    int idx[64];
    int n = rig_ocons_of(s, object, idx, 64);
    for (int k = 0; k < n; k++) {
        BwRef c = write_constraint(e, &s->rig.ocons[idx[k]].c, object, -1, k);
        if (bw_ok(c)) bw_list_append(ob, "constraints", c);
    }
}

// ---------------------------------------------------------------------------
// Pose
// ---------------------------------------------------------------------------

// An Euler bone (Bone.rot_order) whose Euler channels a driver writes goes out in its Euler mode, unless keys turn
// its quaternion (they would do nothing in Blender then): the drivers work as in Tlender (rig.h)
static bool bone_exports_euler(const Scene* s, int object, const Bone* b) {
    if (b->rot_order <= 0) return false;
    bool driven = false;
    for (int d = 0; d < s->rig.driver_count && !driven; d++) {
        const Driver* dr = &s->rig.drivers[d];
        driven = dr->object == object && dr->channel == CH_PROP && strcmp(dr->bone, b->name) == 0 &&
                 strncmp(dr->prop, "rotation_euler[", 15) == 0;
    }
    return driven;
}

static bool is_quat_channel(int ch) { return (ch >= CH_ROT_X && ch <= CH_ROT_Z) || ch == CH_ROT_W; }

// The quaternion keys of a bone that goes out in Euler mode as Euler curves (Blender ignores the quaternion of an
// Euler bone): sampled at every frame a quaternion curve has a key, each the solution nearest the one before, linear.
// Returns how many curves (3, or 0 without keys).
static int euler_curves_of(const Action* a, const Bone* b, FCurve out[3]) {
    const FCurve* q[4] = { NULL, NULL, NULL, NULL };
    int nf = 0;
    for (int c = 0; c < a->curve_count; c++) {
        const FCurve* cu = &a->curves[c];
        if (strcmp(cu->bone, b->name) != 0 || !is_quat_channel(cu->channel) || !cu->count) continue;
        q[cu->channel == CH_ROT_W ? 0 : 1 + cu->channel - CH_ROT_X] = cu;
        nf += cu->count;
    }
    if (!nf) return 0;
    float* fr = malloc(sizeof(float) * (size_t)nf);
    if (!fr) return 0;
    int n = 0;
    for (int i = 0; i < 4; i++)
        for (int k = 0; q[i] && k < q[i]->count; k++) fr[n++] = q[i]->keys[k].frame;
    for (int i = 1; i < n; i++) // insertion sort, then unique
        for (int j = i; j > 0 && fr[j] < fr[j - 1]; j--) {
            float t = fr[j];
            fr[j] = fr[j - 1];
            fr[j - 1] = t;
        }
    int m = 0;
    for (int i = 0; i < n; i++)
        if (!m || fr[i] - fr[m - 1] > 1e-4f) fr[m++] = fr[i];
    char prop[24];
    for (int ax = 0; ax < 3; ax++) {
        snprintf(prop, sizeof prop, "rotation_euler[%d]", ax);
        fcurve_init(&out[ax], b->name, CH_PROP, prop);
        out[ax].keys = calloc((size_t)m, sizeof(BezKey));
        out[ax].cap = out[ax].keys ? m : 0;
    }
    vec3 prev = v3(0, 0, 0);
    for (int i = 0; i < m && out[0].keys && out[1].keys && out[2].keys; i++) {
        float qq[4];
        for (int k = 0; k < 4; k++) qq[k] = q[k] ? fcurve_eval(q[k], fr[i]) : b->quat[k];
        float len = sqrtf(qq[0] * qq[0] + qq[1] * qq[1] + qq[2] * qq[2] + qq[3] * qq[3]);
        if (len < 1e-12f) qq[0] = 1.0f, qq[1] = qq[2] = qq[3] = 0.0f, len = 1.0f;
        for (int k = 0; k < 4; k++) qq[k] /= len;
        vec3 e = i ? euler_order_from_mat_compatible(mat4_from_quat(qq), prev, b->rot_order)
                   : euler_order_from_mat(mat4_from_quat(qq), b->rot_order);
        prev = e;
        for (int ax = 0; ax < 3; ax++) {
            BezKey* k = &out[ax].keys[out[ax].count++];
            k->frame = k->lx = k->rx = fr[i];
            k->value = k->ly = k->ry = ax == 0 ? e.x : ax == 1 ? e.y : e.z;
            k->interp = INTERP_LINEAR;
            k->hl = k->hr = HANDLE_VECTOR;
            k->back = 1.70158f;
            k->amplitude = 0.8f;
            k->period = 4.1f;
        }
    }
    free(fr);
    for (int ax = 0; ax < 3; ax++) fcurve_handles_recalc(&out[ax]);
    return 3;
}

void exp_write_pose(Exp* e, BwRef ob, int object) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    const Object* o = &s->objects[object];
    if (o->armature < 0) return;
    const Armature* a = &s->armatures[o->armature];
    BlendRef tob = bw_tpl_id_ref(w, "OBTplArm");
    BlendRef tpose = blend_deref(tob, "pose");
    BlendRef tpc = blend_list_first(tpose, "chanbase"); // "Root": a plain channel
    BwRef pose = blend_ok(tpose) ? bw_clone(w, tpose, 0, "bPose.chanbase bPose.agroups", NULL, NULL) : bw_new(w, "bPose", 1);
    bw_set_flag(pose, "flag", 1, true); // POSE_RECALC: Blender links the channels to the bones on load
    bw_set_ptr(ob, "pose", 0, pose.addr);
    uint64_t* pcs = calloc((size_t)a->bone_count + 1, sizeof *pcs); // each bone's channel
    if (!pcs) return;
    for (int i = 0; i < a->bone_count; i++) {
        const Bone* b = &a->bones[i];
        BwRef pc = bw_clone(w, tpc, 0, "bPoseChannel.next bPoseChannel.prev bPoseChannel.parent bPoseChannel.child "
                                       "bPoseChannel.constraints bPoseChannel.prop bPoseChannel.system_properties "
                                       "bPoseChannel.custom bPoseChannel.bone bPoseChannel.bbone_prev "
                                       "bPoseChannel.bbone_next bPoseChannel.custom_tx",
                            NULL, NULL);
        bw_set_str(pc, "name", b->name);
        bw_set_fv(pc, "loc", &b->loc.x, 3);
        bw_set_fv(pc, "quat", b->quat, 4);
        bw_set_fv(pc, "size|scale", &b->scale.x, 3);
        if (bone_exports_euler(s, object, b)) { // Blender's eRotationModes 1..6 are Tlender's orders
            float eu[3] = { bone_euler_get(b, 0), bone_euler_get(b, 1), bone_euler_get(b, 2) };
            bw_set_i(pc, "rotmode", b->rot_order);
            bw_set_fv(pc, "eul", eu, 3);
        } else {
            bw_set_i(pc, "rotmode", 0); // ROT_MODE_QUAT
        }
        int lock = 0;
        for (int k = 0; k < 3; k++) {
            if (b->lock_loc[k]) lock |= 1 << k;
            if (b->lock_rot[k]) lock |= 8 << k;
            if (b->lock_scale[k]) lock |= 64 << k;
        }
        bw_set_i(pc, "protectflag", lock | ((int)bw_get_num(pc, "protectflag", 0, 0) & 1024)); // keeps OB_LOCK_ROT4D
        // IK settings (ikflag: no X/Y/Z DOF 1, 2, 4; X/Y/Z limits 8, 16, 32)
        bw_set_i(pc, "ikflag", ((int)bw_get_num(pc, "ikflag", 0, 0) & ~63) | (b->ik_lock & 7) | (b->ik_limit & 7) << 3);
        bw_set_fv(pc, "limitmin", b->ik_min, 3);
        bw_set_fv(pc, "limitmax", b->ik_max, 3);
        bw_set_fv(pc, "stiffness", b->ik_stiffness, 3);
        bw_set_f(pc, "ikstretch", b->ik_stretch);
        write_bone_color(bw_member(pc, "color"), b->pose_color, b->pose_color_custom);
        // B-Bone pose values
        const BBoneCurve* c = &b->bbone_pose;
        bw_set_f(pc, "curve_in_x|curveInX", c->curve_in_x);
        bw_set_f(pc, "curve_in_z|curveInY", c->curve_in_z);
        bw_set_f(pc, "curve_out_x|curveOutX", c->curve_out_x);
        bw_set_f(pc, "curve_out_z|curveOutY", c->curve_out_z);
        bw_set_f(pc, "roll1", c->roll_in);
        bw_set_f(pc, "roll2", c->roll_out);
        bw_set_f(pc, "ease1", c->ease_in);
        bw_set_f(pc, "ease2", c->ease_out);
        bw_set_fv(pc, "scale_in", &c->scale_in.x, 3);
        bw_set_fv(pc, "scale_out", &c->scale_out.x, 3);
        // Custom shape: its object (or the widget of a built-in shape) and the offsets
        int so = bone_shape_object(s, a, i);
        uint64_t shape = so >= 0 && e->export_ob[so] ? e->ob_addr[so] : 0;
        if (!shape && b->shape > BSHAPE_BONE && b->shape < BSHAPE_COUNT) shape = e->widget_ob[b->shape];
        if (shape) {
            bw_set_ptr(pc, "custom", 0, shape);
            float k = b->shape_scale > 0.0f ? b->shape_scale : 1.0f;
            float sc[3] = { b->shape_scale_xyz.x * k, b->shape_scale_xyz.y * k, b->shape_scale_xyz.z * k };
            bw_set_fv(pc, "custom_scale_xyz", sc, 3);
            bw_set_fv(pc, "custom_translation", &b->shape_offset.x, 3);
            bw_set_fv(pc, "custom_rotation_euler", &b->shape_rotation.x, 3);
            bw_set_flag(pc, "drawflag", 1, !b->shape_bone_length); // PCHAN_DRAW_NO_CUSTOM_BONE_SIZE
            bw_set_f(pc, "custom_shape_wire_width", b->shape_wire_width > 0.0f ? b->shape_wire_width : 1.0f); // 4.2+
        }
        pcs[i] = pc.addr;
        // Constraints and custom properties
        for (int k = 0; k < b->con_count; k++) {
            BwRef cn = write_constraint(e, &b->cons[k], object, i, k);
            if (bw_ok(cn)) bw_list_append(pc, "constraints", cn);
        }
        write_owner_props(e, pc, "prop", object, b->name);
        bw_list_append(pose, "chanbase", pc);
    }
    // Shapes drawn at another bone: its channel (all written now)
    for (int i = 0; i < a->bone_count; i++) {
        int x = a->bones[i].shape_xform[0] ? armature_find_bone(a, a->bones[i].shape_xform) : -1;
        if (x >= 0 && pcs[i] && pcs[x]) bw_set_ptr(bw_at(w, pcs[i], "bPoseChannel"), "custom_tx", 0, pcs[x]);
    }
    free(pcs);
}

// ---------------------------------------------------------------------------
// Widgets (custom bone shapes)
// ---------------------------------------------------------------------------

bool exp_uses_widgets(const Exp* e) {
    const Scene* s = e->s;
    for (int i = 0; i < s->object_count; i++) {
        if (!e->export_ob[i] || s->objects[i].type != OBJ_ARMATURE || s->objects[i].armature < 0) continue;
        const Armature* a = &s->armatures[s->objects[i].armature];
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].shape > BSHAPE_BONE && a->bones[b].shape < BSHAPE_COUNT) return true;
    }
    return false;
}

static uint64_t write_wire_mesh(Exp* e, const char* name, const vec3* pts, int npts) {
    BlendWriter* w = &e->w;
    // Merge the segment ends into vertices
    int nseg = npts / 2;
    float* pos = malloc(sizeof(float) * 3 * (size_t)(npts ? npts : 1));
    int32_t* edges = malloc(sizeof(int32_t) * 2 * (size_t)(nseg ? nseg : 1));
    int nv = 0;
    for (int k = 0; k < npts; k++) {
        int found = -1;
        for (int j = 0; j < nv && found < 0; j++)
            if (fabsf(pos[3 * j] - pts[k].x) < 1e-6f && fabsf(pos[3 * j + 1] - pts[k].y) < 1e-6f &&
                fabsf(pos[3 * j + 2] - pts[k].z) < 1e-6f)
                found = j;
        if (found < 0) {
            pos[3 * nv] = pts[k].x;
            pos[3 * nv + 1] = pts[k].y;
            pos[3 * nv + 2] = pts[k].z;
            found = nv++;
        }
        edges[k] = found;
    }
    BwRef me = bw_clone_id(w, "METplWidgetData",
                           "Mesh.vertex_group_names Mesh.mat .layers Mesh.poly_offset_indices Mesh.face_offset_indices "
                           "AttributeStorage.dna_attributes Mesh.active_uv_map_attribute Mesh.default_uv_map_attribute",
                           NULL, NULL);
    bw_set_id_name(me, "ME", name);
    bw_set_i(me, "totvert|verts_num", nv);
    bw_set_i(me, "totedge|edges_num", nseg);
    bw_set_i(me, "totpoly|faces_num", 0);
    bw_set_i(me, "totloop|corners_num", 0);
    bw_set_ptr(me, "poly_offset_indices|face_offset_indices", 0, 0);
    bw_set_i(me, "totcol", 0);
    bool storage = bw_has(me, "attribute_storage");
    if (storage) {
        BwRef as = bw_member(me, "attribute_storage");
        BwRef arr = bw_new(w, "Attribute", 2);
        const char* names[2] = { "position", ".edge_verts" };
        const int types[2] = { 7, 4 }, doms[2] = { 0, 1 };
        const void* data[2] = { pos, edges };
        size_t counts[2] = { (size_t)nv, (size_t)nseg }, sizes[2] = { 12, 8 };
        for (int k = 0; k < 2; k++) {
            BwRef at = bw_elem(arr, (size_t)k);
            bw_set_ptr(at, "name", 0, bw_string(w, names[k]));
            bw_set_i(at, "data_type", types[k]);
            bw_set_i(at, "domain", doms[k]);
            BwRef aa = bw_new(w, "AttributeArray", 1);
            bw_set_ptr(aa, "data", 0, bw_raw(w, data[k], counts[k] * sizes[k], NULL));
            bw_set_i(aa, "size", (long long)counts[k]);
            bw_set_ptr(at, "data", 0, aa.addr);
        }
        bw_set_ptr(as, "dna_attributes", 0, arr.addr);
        bw_set_i(as, "dna_attributes_num", 2);
        static const char* const cds[4] = { "vdata|vert_data", "edata|edge_data", "pdata|face_data", "ldata|corner_data" };
        for (int k = 0; k < 4; k++) {
            BwRef cd = bw_member(me, cds[k]);
            bw_set_ptr(cd, "layers", 0, 0);
            bw_set_i(cd, "totlayer", 0);
            bw_set_i(cd, "maxlayer", 0);
        }
    } else {
        static const char* const cds[4] = { "vdata|vert_data", "edata|edge_data", "pdata|face_data", "ldata|corner_data" };
        for (int k = 0; k < 4; k++) {
            BwRef cd = bw_member(me, cds[k]);
            bw_set_ptr(cd, "layers", 0, 0);
            bw_set_i(cd, "totlayer", 0);
            bw_set_i(cd, "maxlayer", 0);
            bw_set_i(cd, "totsize", 0);
            const BlendField* tm = blend_field(w->tpl, cd.st, "typemap");
            for (int i = 0; tm && i < tm->count; i++) bw_set_num(cd, "typemap", i, -1);
            if (k > 1) continue;
            BwRef l = bw_new(w, "CustomDataLayer", 1);
            bw_set_i(l, "type", k == 0 ? 48 : 46); // CD_PROP_FLOAT3 / CD_PROP_INT32_2D
            bw_set_str(l, "name", k == 0 ? "position" : ".edge_verts");
            bw_set_ptr(l, "data", 0, k == 0 ? bw_raw(w, pos, (size_t)nv * 12, "vec3f") : bw_raw(w, edges, (size_t)nseg * 8, "vec2i"));
            bw_set_ptr(cd, "layers", 0, l.addr);
            bw_set_i(cd, "totlayer", 1);
            bw_set_i(cd, "maxlayer", 1);
            bw_set_num(cd, "typemap", k == 0 ? 48 : 46, 0);
        }
    }
    free(pos);
    free(edges);
    bw_set_i(bw_member(me, "id"), "us", 1);
    return me.addr;
}

void exp_write_widgets(Exp* e) {
    const Scene* s = e->s;
    bool used[BSHAPE_COUNT] = { false };
    for (int i = 0; i < s->object_count; i++) {
        if (!e->export_ob[i] || s->objects[i].type != OBJ_ARMATURE || s->objects[i].armature < 0) continue;
        const Armature* a = &s->armatures[s->objects[i].armature];
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].shape > BSHAPE_BONE && a->bones[b].shape < BSHAPE_COUNT) used[a->bones[b].shape] = true;
    }
    static const char* const names[BSHAPE_COUNT] = { "", "WGT-circle", "WGT-square", "WGT-sphere", "WGT-cube",
                                                     "WGT-diamond", "WGT-arrows", "WGT-cross" };
    vec3* pts = malloc(sizeof(vec3) * TL_BONE_SHAPE_MAX_POINTS);
    for (int k = 1; k < BSHAPE_COUNT; k++) {
        if (!used[k]) continue;
        int nseg = bone_shape_lines(k, pts, TL_BONE_SHAPE_MAX_POINTS);
        uint64_t me = write_wire_mesh(e, names[k], pts, nseg * 2);
        BwRef ob = bw_clone_id(&e->w, "OBTplWidget", "Object.adt Object.pose Object.modifiers Object.constraints "
                                                     "Object.mat Object.matbits Object.parent",
                               NULL, NULL);
        bw_set_id_name(ob, "OB", names[k]);
        bw_set_ptr(ob, "data", 0, me);
        bw_set_i(bw_member(ob, "id"), "us", 1);
        e->widget_ob[k] = ob.addr;
    }
    free(pts);
}

// ---------------------------------------------------------------------------
// F-curves
// ---------------------------------------------------------------------------

static const int INTERP_MAP[INTERP_COUNT] = { 2, 1, 0, 12, 9, 6, 10, 11, 8, 5, 3, 4, 7 };
static const int HANDLE_MAP[HANDLE_COUNT] = { 4, 1, 2, 3, 0, 4 }; // Plateau (Tlender only) goes as Auto Clamped
static const int KEYTYPE_MAP[KEYTYPE_COUNT] = { 0, 2, 4, 1, 3, 5 };

// RNA path and index of a channel of an object ("" bone) or of a bone. False when Blender has no such property.
bool exp_is_key_path(const char* bone, int channel, const char* prop) {
    char name[TL_SHAPEKEY_NAME_LEN];
    if (channel != CH_PROP || (bone && bone[0]) || !prop) return false;
    size_t n = strlen(prop);
    if (strncmp(prop, "key_blocks[\"", 12) == 0 && n > 12 &&
        (strcmp(prop + (n > 12 ? n - 12 : 0), "].slider_min") == 0 || strcmp(prop + (n > 12 ? n - 12 : 0), "].slider_max") == 0))
        return true; // a shape key's slider range (rig.h)
    return strcmp(prop, SHAPEKEY_EVAL_TIME_PATH) == 0 || shapekey_parse_value_path(prop, name, sizeof name);
}

// Bone properties that live on the Armature's own bones in the file: the rest B-Bone values ("data.bbone_easein") and,
// before Blender 5.0 (no PoseBone.hide), the visibility. Set by the export from its target version.
static int g_bone_hide_on_armature;

static bool armature_bone_prop(const char* bone, int channel, const char* prop) {
    return bone && bone[0] && channel == CH_PROP && prop &&
           (strncmp(prop, "data.", 5) == 0 || (g_bone_hide_on_armature && strcmp(prop, "hide") == 0));
}

// --- Animatable properties (animprop.h) --------------------------------------------------------------------------------
// Where a curve or driver goes in the file: the object's AnimData, its mesh's Key, its data (Camera, Light), the node tree
// of the material in one of its slots, the scene, the World's node tree.
enum { XT_OBJECT = 0, XT_KEY, XT_DATA, XT_MATERIAL, XT_SCENE, XT_WORLD, XT_ARMATURE };

static bool is_registry_path(const Scene* s, int owner, const char* bone, int channel, const char* prop) {
    if (channel != CH_PROP || (bone && bone[0]) || !prop || !prop[0]) return false;
    if (owner == TL_OWNER_SCENE) return true;
    if (rig_channel_ptr((Scene*)s, owner, "", CH_PROP, prop)) return false; // custom properties, constraints, shape keys
    AnimPropRef r;
    return animprop_resolve((Scene*)s, owner, prop, &r);
}

static int path_target(const Scene* s, int owner, const char* bone, int channel, const char* prop, int* slot) {
    *slot = -1;
    if (owner != TL_OWNER_SCENE && exp_is_key_path(bone, channel, prop)) return XT_KEY;
    if (armature_bone_prop(bone, channel, prop)) return XT_ARMATURE;
    if (!is_registry_path(s, owner, bone, channel, prop)) return XT_OBJECT;
    const char* rel;
    switch (animprop_id_of(owner, prop, slot, &rel)) {
    case AID_DATA: return XT_DATA;
    case AID_MATERIAL: return XT_MATERIAL;
    case AID_SCENE: return XT_SCENE;
    case AID_WORLD: return XT_WORLD;
    default: return XT_OBJECT;
    }
}

// A quoted name of a path at p (just after the quote), unescaped; returns the char after the closing quote, NULL.
static const char* path_quoted(const char* p, char* out, size_t cap) {
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return *p == '"' ? p + 1 : NULL;
}

// Blender's path of an animatable property and its array index: relative to its ID, or (full) as seen from the owner
// (a driver variable reading it through the object). Node inputs go by position (inputs[k]). False when the file can't
// name it (an input Blender's node doesn't have).
static bool registry_path(Exp* e, int owner, const char* prop, bool full, char* out, size_t cap, int* index) {
    int slot = -1;
    const char* rel;
    int kind = animprop_id_of(owner, prop, &slot, &rel);
    size_t pre_len = full ? (size_t)(rel - prop) : 0;
    int bl;
    int elem = animprop_path_elem(rel, &bl);
    *index = elem < 0 ? 0 : elem;
    char base[TL_CURVE_PROP_LEN];
    snprintf(base, sizeof base, "%.*s", bl, rel);
    if (strncmp(base, "nodes[\"", 7) == 0) {
        const NodeTree* t = NULL;
        if (kind == AID_WORLD) {
            t = e->s->world.tree;
        } else if (kind == AID_MATERIAL && owner >= 0 && owner < e->s->object_count) {
            const Object* o = &e->s->objects[owner];
            int mi = slot >= 0 && slot < o->slot_count && slot < TL_MAX_SLOTS ? o->mat_slots[slot] : -1;
            t = mi >= 0 && mi < e->s->material_count ? e->s->materials[mi].tree : NULL;
        }
        char name[96], ident[96];
        const char* p = path_quoted(base + 7, name, sizeof name);
        if (!t || !p || strncmp(p, "].inputs[\"", 10) != 0 || !path_quoted(p + 10, ident, sizeof ident)) return false;
        int ni = nodetree_node_by_name(t, name);
        const NodeDef* d = ni >= 0 ? node_def(t->nodes[ni].type) : NULL;
        int si = -1;
        for (int k = 0; d && k < d->nin && si < 0; k++)
            if (strcmp(socket_ident(&d->in[k]), ident) == 0) si = k;
        int bi = si >= 0 ? exp_node_input_index(e, t->nodes[ni].type, si) : -1;
        if (bi < 0) return false;
        // the node's name as written in the path (escaped), between nodes[" and "]
        const char* nstart = base + 7;
        int nlen = (int)(p - 1 - nstart);
        snprintf(out, cap, "%.*snodes[\"%.*s\"].inputs[%d].default_value", (int)pre_len, prop, nlen, nstart, bi);
        return true;
    }
    snprintf(out, cap, "%.*s%s", (int)pre_len, prop, base);
    return true;
}

static bool channel_path(const Scene* s, int object, const char* bone, int channel, const char* prop, char* out,
                         size_t cap, int* index) {
    char pre[160] = "";
    if (exp_is_key_path(bone, channel, prop)) { // the Key's own path
        snprintf(out, cap, "%s", prop);
        *index = 0;
        return true;
    }
    if (bone && bone[0]) snprintf(pre, sizeof pre, "pose.bones[\"%s\"]", bone);
    *index = 0;
    if (channel <= CH_SCALE_Z || channel == CH_ROT_W) {
        static const char* const obj_paths[3] = { "location", "rotation_euler", "scale" };
        static const char* const bone_paths[3] = { "location", "rotation_quaternion", "scale" };
        bool is_bone = pre[0] != 0;
        if (channel == CH_ROT_W) {
            if (!is_bone) return false;
            snprintf(out, cap, "%s.rotation_quaternion", pre);
            *index = 0;
            return true;
        }
        int group = channel / 3, axis = channel % 3;
        if (is_bone) {
            snprintf(out, cap, "%s.%s", pre, bone_paths[group]);
            *index = group == 1 ? axis + 1 : axis;
        } else {
            snprintf(out, cap, "%s", obj_paths[group]);
            *index = axis;
        }
        return true;
    }
    if (channel != CH_PROP || !prop || !prop[0]) return false;
    if (pre[0] && strncmp(prop, "rotation_euler[", 15) == 0) { // an Euler bone's channel (rig.h)
        *index = atoi(prop + 15);
        snprintf(out, cap, "%s.rotation_euler", pre);
        return true;
    }
    if (pre[0] && armature_bone_prop(bone, channel, prop)) { // the Armature's bones["x"]
        char base[48];
        snprintf(base, sizeof base, "%s", strncmp(prop, "data.", 5) == 0 ? prop + 5 : prop);
        char* br = strchr(base, '[');
        if (br) {
            *index = atoi(br + 1);
            *br = '\0';
        }
        snprintf(out, cap, "bones[\"%s\"].%s", bone, base);
        return true;
    }
    if (pre[0] && strcmp(prop, "hide") == 0) { // Blender 5.0+'s PoseBone.hide
        snprintf(out, cap, "%s.hide", pre);
        return true;
    }
    // B-Bone pose values
    if (pre[0] && bbone_prop_index(prop) >= 0) {
        char base[48];
        snprintf(base, sizeof base, "%s", prop);
        char* br = strchr(base, '[');
        if (br) {
            *index = atoi(br + 1);
            *br = '\0';
        }
        snprintf(out, cap, "%s.%s", pre, base);
        return true;
    }
    // Constraint influence / Armature target weight: con<i> / con<i>.w<j>
    if (strncmp(prop, "con", 3) == 0 && prop[3] >= '0' && prop[3] <= '9') {
        int ci = atoi(prop + 3);
        const char* wpos = strstr(prop, ".w");
        const BoneConstraint* c = NULL;
        if (pre[0]) {
            const Object* o = &s->objects[object];
            if (o->armature >= 0) {
                const Armature* a = &s->armatures[o->armature];
                int b = armature_find_bone(a, bone);
                if (b >= 0 && ci < a->bones[b].con_count) c = &a->bones[b].cons[ci];
            }
        } else {
            int idx[64];
            int n = rig_ocons_of(s, object, idx, 64);
            if (ci < n) c = &s->rig.ocons[idx[ci]].c;
        }
        if (!c) return false;
        const char* dot = strchr(prop, '.');
        if (dot && strcmp(dot, ".pole") == 0) snprintf(out, cap, "%s%sconstraints[\"%s\"].pole_angle", pre, pre[0] ? "." : "", c->name);
        else if (wpos && wpos == dot && wpos[2] >= '0' && wpos[2] <= '9')
            snprintf(out, cap, "%s%sconstraints[\"%s\"].targets[%d].weight", pre, pre[0] ? "." : "", c->name, atoi(wpos + 2));
        else if (dot && rig_con_prop_known(c->type, dot + 1)) // mute, head_tail, distance... (rig.h)
            snprintf(out, cap, "%s%sconstraints[\"%s\"].%s", pre, pre[0] ? "." : "", c->name, dot + 1);
        else if (!dot) snprintf(out, cap, "%s%sconstraints[\"%s\"].influence", pre, pre[0] ? "." : "", c->name);
        else return false;
        return true;
    }
    // Tlender's own names that the file has nowhere for (a hair object's particle switches)
    if (!pre[0] && (strcmp(prop, "show_viewport") == 0 || strcmp(prop, "show_render") == 0) && s->objects[object].type == OBJ_HAIR)
        return false;
    // A custom property (AnimGraph parameters too)
    snprintf(out, cap, "%s[\"%s\"]", pre, prop);
    return true;
}

// The keys of a Tlender curve into an F-curve (cloned from the template's), extrapolation and noise as modifiers.
static void fill_fcurve(Exp* e, BwRef fc, const FCurve* c) {
    BlendWriter* w = &e->w;
    bw_set_ptr(fc, "bezt", 0, 0);
    bw_set_i(fc, "totvert", c->count);
    bw_set_i(fc, "active_keyframe_index", c->count ? c->count - 1 : 0);
    bool generated_ok = e->target->version >= 402;
    if (c->count) {
        BlendRef tb = blend_null();
        { // a template key (defaults: back, amplitude, period, selection)
            BlendRef ta = bw_tpl_id_ref(w, "ACTplArmAction");
            BlendRef tf = blend_list_first(ta, "curves");
            tb = blend_deref(tf, "bezt");
        }
        BwRef bz = bw_new(w, "BezTriple", (size_t)c->count);
        for (int k = 0; k < c->count; k++) {
            const BezKey* key = &c->keys[k];
            BwRef b = bw_elem(bz, (size_t)k);
            if (blend_ok(tb)) memcpy(b.p, tb.p, (size_t)b.st->size);
            float vec[9] = { key->lx, key->ly, 0, key->frame, key->value, 0, key->rx, key->ry, 0 };
            bw_set_fv(b, "vec", vec, 9);
            bw_set_i(b, "ipo", INTERP_MAP[key->interp % INTERP_COUNT]);
            bw_set_i(b, "easing", key->easing % EASE_COUNT);
            bw_set_i(b, "h1", HANDLE_MAP[key->hl % HANDLE_COUNT]);
            bw_set_i(b, "h2", HANDLE_MAP[key->hr % HANDLE_COUNT]);
            int kt = KEYTYPE_MAP[key->type % KEYTYPE_COUNT];
            if (kt == 5 && !generated_ok) kt = 0;
            bw_set_i(b, "hide", kt);
            bw_set_f(b, "back", key->back);
            bw_set_f(b, "amplitude", key->amplitude);
            bw_set_f(b, "period", key->period);
            bw_set_i(b, "f1", (key->select & KEY_SEL_LEFT) ? 1 : 0);
            bw_set_i(b, "f2", (key->select & KEY_SEL) ? 1 : 0);
            bw_set_i(b, "f3", (key->select & KEY_SEL_RIGHT) ? 1 : 0);
        }
        bw_set_ptr(fc, "bezt", 0, bz.addr);
    }
    // Extrapolation: linear / constant, cycles through the Cycles modifier
    bool lin = c->pre == EXTRAP_LINEAR || c->post == EXTRAP_LINEAR;
    bw_set_i(fc, "extend", lin ? 1 : 0);
    int flag = (int)bw_get_num(fc, "flag", 0, 0) & ~(16 | 8);
    if (c->mute) flag |= 16; // FCURVE_MUTED
    if (c->lock) flag |= 8;  // FCURVE_PROTECTED
    if (c->select) flag |= 2;
    else flag &= ~2;
    bw_set_i(fc, "flag", flag);
    bw_list_clear(fc, "modifiers");
    static const int cyc[EXTRAP_COUNT] = { 0, 0, 1, 2, 3 };
    if (cyc[c->pre % EXTRAP_COUNT] || cyc[c->post % EXTRAP_COUNT]) {
        BwRef m = exp_proto(e, "FModifier", ".curve .data");
        BwRef d = bw_new(w, "FMod_Cycles", 1);
        bw_set_i(m, "type", 4); // FMODIFIER_TYPE_CYCLES
        bw_set_str(m, "name", "Cycles");
        bw_set_i(d, "before_mode", cyc[c->pre % EXTRAP_COUNT]);
        bw_set_i(d, "after_mode", cyc[c->post % EXTRAP_COUNT]);
        bw_set_ptr(m, "data", 0, d.addr);
        bw_set_ptr(m, "curve", 0, fc.addr);
        bw_list_append(fc, "modifiers", m);
    }
    if (c->noise_strength != 0.0f) {
        BwRef m = exp_proto(e, "FModifier", ".curve .data");
        BwRef d = exp_proto(e, "FMod_Noise", NULL);
        bw_set_i(m, "type", 5); // FMODIFIER_TYPE_NOISE
        bw_set_str(m, "name", "Noise");
        bw_set_f(d, "size", c->noise_scale);
        bw_set_f(d, "strength", c->noise_strength);
        bw_set_f(d, "phase", c->noise_phase);
        bw_set_ptr(m, "data", 0, d.addr);
        bw_set_ptr(m, "curve", 0, fc.addr);
        bw_list_append(fc, "modifiers", m);
    }
}

static BwRef new_fcurve(Exp* e) {
    BlendRef ta = bw_tpl_id_ref(&e->w, "ACTplArmAction");
    BlendRef tf = blend_list_first(ta, "curves");
    if (!blend_ok(tf)) return bw_new(&e->w, "FCurve", 1);
    return bw_clone(&e->w, tf, 0, "FCurve.next FCurve.prev FCurve.grp FCurve.bezt FCurve.modifiers FCurve.rna_path "
                                  "FCurve.driver FCurve.fpt",
                    NULL, NULL);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

// Bakes an object's animation layers and AnimGraph into a temporary action of its own (not in the scene): the channel
// values on every frame, before constraints and drivers, which Blender applies itself. False without memory.
static bool bake_object(Exp* e, int object) {
    Scene* s = e->s;
    const Object* o = &s->objects[object];
    char name[TL_ACTION_NAME_LEN];
    snprintf(name, sizeof name, "%.48s.baked", o->name);
    Action* out = &e->baked[object];
    action_init(out, name);
    // Which channels: every curve of any layer (object, bones, properties), and every bone when a graph drives them
    for (int l = 0; l < s->layer_count; l++) {
        const Action* a = scene_action_c(s, o->layer_action[l]);
        if (!a) continue;
        for (int k = 0; k < a->curve_count; k++) {
            const FCurve* c = &a->curves[k];
            if (!action_ensure_curve(out, c->bone, c->channel, c->prop)) return false;
        }
    }
    for (int t = 0; t < nla_track_total(s); t++) {
        const NlaTrack* tr = nla_track_c(s, t);
        for (int k = 0; tr->object == object && k < tr->count; k++) {
            const Action* a = scene_action_c(s, tr->strips[k].action);
            for (int c = 0; a && c < a->curve_count; c++)
                if (!action_ensure_curve(out, a->curves[c].bone, a->curves[c].channel, a->curves[c].prop)) return false;
        }
    }
    const Armature* arm = o->armature >= 0 ? &s->armatures[o->armature] : NULL;
    if (o->anim_graph >= 0 && o->anim_graph_on && arm)
        for (int b = 0; b < arm->bone_count; b++)
            for (int ch = 0; ch <= CH_ROT_W; ch++)
                if (!action_ensure_curve(out, arm->bones[b].name, ch, "")) return false;
    // A key on every frame of the scene's range (the defaults of a new key, handles computed once at the end)
    int frames = s->frame_end - s->frame_start + 1;
    if (frames < 1) frames = 1;
    FCurve tmp;
    fcurve_init(&tmp, "", CH_LOC_X, "");
    fcurve_insert(&tmp, 0.0f, 0.0f);
    BezKey proto = tmp.keys[0];
    fcurve_free(&tmp);
    for (int k = 0; k < out->curve_count; k++) {
        FCurve* c = &out->curves[k];
        BezKey* keys = realloc(c->keys, sizeof(BezKey) * (size_t)frames);
        if (!keys) return false;
        c->keys = keys;
        c->cap = frames;
        c->count = 0;
    }
    for (int f = s->frame_start; f <= s->frame_end || f == s->frame_start; f++) {
        anim_evaluate_scene(s, (float)f);
        for (int k = 0; k < out->curve_count; k++) {
            FCurve* c = &out->curves[k];
            float v;
            if (c->channel == CH_PROP) {
                float* p = rig_channel_ptr(s, object, c->bone, CH_PROP, c->prop);
                AnimPropRef r;
                v = p ? *p : (!c->bone[0] && animprop_resolve(s, object, c->prop, &r) ? animprop_get(&r) : 0.0f);
            } else if (!c->bone[0]) {
                const Object* ob = &s->objects[object];
                float vals[10] = { ob->loc.x, ob->loc.y, ob->loc.z, ob->rot.x, ob->rot.y, ob->rot.z,
                                   ob->scale.x, ob->scale.y, ob->scale.z, 1.0f };
                v = vals[c->channel];
            } else {
                int b = arm ? armature_find_bone(arm, c->bone) : -1;
                if (b < 0) continue;
                const Bone* bn = &arm->bones[b];
                float vals[10] = { bn->loc.x, bn->loc.y, bn->loc.z, bn->quat[1], bn->quat[2], bn->quat[3],
                                   bn->scale.x, bn->scale.y, bn->scale.z, bn->quat[0] };
                v = vals[c->channel];
            }
            if (c->count >= c->cap) continue;
            BezKey* key = &c->keys[c->count++];
            *key = proto;
            key->frame = key->lx = key->rx = (float)f;
            key->value = key->ly = key->ry = v;
        }
    }
    for (int k = 0; k < out->curve_count; k++) fcurve_handles_recalc(&out->curves[k]);
    return true;
}

// Whether an object's animation needs baking (more than the base layer, or an AnimGraph). An object with NLA tracks
// keeps them: its layers go to the file as strips on top of the tracks (write_nla), so only its AnimGraph bakes it.
static bool needs_bake(const Scene* s, const Object* o, bool* layers, bool* graph) {
    *layers = false;
    for (int l = 1; l < s->layer_count; l++)
        if (o->layer_action[l] >= 0 && scene_action_c(s, o->layer_action[l]) && anim_layer_enabled(s, l)) *layers = true;
    if (nla_object_has(s, (int)(o - s->objects))) *layers = false;
    *graph = o->anim_graph >= 0 && o->anim_graph_on;
    return *layers || *graph;
}

// --- NLA (plan item M4a) -------------------------------------------------------------------------------------------------
// Layers above the base with an action (muted ones too: they become muted tracks).
static bool upper_layers(const Scene* s, int object) {
    const Object* o = &s->objects[object];
    for (int l = 1; l < s->layer_count; l++)
        if (o->layer_action[l] >= 0 && scene_action_c(s, o->layer_action[l])) return true;
    return false;
}

// The object's animation goes to the file as NLA tracks: it has tracks, or its layers are not baked.
static bool strip_mode(const Exp* e, int object) {
    if (e->has_baked[object]) return false;
    if (nla_object_has(e->s, object)) return true;
    return !e->opt->bake_layers && upper_layers(e->s, object);
}

// Writes one action (its curves grouped by bone) for the object it belongs to (slot name).
// key: the action of the shape key curves (for the owner mesh's Key; 0 when it has none), else the object's without them.
// Blender's ID code of an export target (Action.idroot, ActionSlot.idtype) and the two letters of its slot's identifier
static int target_idcode(int xt, const Object* o, const char** prefix) {
    switch (xt) {
    case XT_KEY: *prefix = "KE"; return 17739;
    case XT_DATA:
        if (o && o->type == OBJ_LIGHT) {
            *prefix = "LA";
            return 16716;
        }
        *prefix = "CA";
        return 16707;
    case XT_MATERIAL:
    case XT_WORLD: *prefix = "NT"; return 21582;
    case XT_SCENE: *prefix = "SC"; return 17235;
    case XT_ARMATURE: *prefix = "AR"; return 21057;
    default: *prefix = "OB"; return 16975;
    }
}

// The name of the ID an export target's AnimData belongs to (the slot's identifier after its two letters)
static void target_id_name(Exp* e, int owner, int xt, char* out, size_t cap) {
    const Scene* s = e->s;
    const Object* o = owner >= 0 && owner < s->object_count ? &s->objects[owner] : NULL;
    const ShapeKeys* sk = o && o->type == OBJ_MESH && o->mesh >= 0 ? s->meshes[o->mesh].sk : NULL;
    switch (xt) {
    case XT_KEY: snprintf(out, cap, "%s", sk && sk->name[0] ? sk->name : "Key"); break;
    case XT_MATERIAL:
    case XT_WORLD: snprintf(out, cap, "%s", "Shader Nodetree"); break;
    case XT_SCENE: snprintf(out, cap, "%s", "Scene"); break;
    default: snprintf(out, cap, "%s", o ? o->name : ""); break;
    }
}

static uint64_t write_action_t(Exp* e, const Action* a, int owner, int xt, int mslot);

static uint64_t write_action(Exp* e, const Action* a, int owner, bool key) {
    return write_action_t(e, a, owner, key ? XT_KEY : XT_OBJECT, -1);
}

// Writes one action for the curves of an export target (key: the shape key values of the owner mesh's Key; data, a
// material slot's node tree, the scene, the World's tree). 0 when the target has no curves (the object's action is
// always written).
static uint64_t write_action_t(Exp* e, const Action* a, int owner, int xt, int mslot) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    int nmine = 0;
    for (int k = 0; k < a->curve_count; k++) {
        int sl;
        nmine += path_target(s, owner, a->curves[k].bone, a->curves[k].channel, a->curves[k].prop, &sl) == xt &&
                 (xt != XT_MATERIAL || sl == mslot);
    }
    const Object* oo = owner >= 0 && owner < s->object_count ? &s->objects[owner] : NULL;
    const Mesh* om = oo && oo->type == OBJ_MESH && oo->mesh >= 0 ? &s->meshes[oo->mesh] : NULL;
    bool key = xt == XT_KEY;
    if (key && (!nmine || !om || !om->sk)) return 0;
    if (xt != XT_OBJECT && !nmine) return 0;
    BwRef ac = bw_clone_id(w, "ACTplArmAction", "bAction.curves bAction.groups bAction.markers ActionChannelBag.fcurve_array "
                                                "ActionChannelBag.group_array",
                           NULL, NULL);
    if (xt != XT_OBJECT && xt != XT_SCENE) { // its own name: the object's action keeps the original one
        static const char* const sfx[] = { "", "Key", "Data", "Material", "", "World", "Armature" };
        char kname[TL_ACTION_NAME_LEN + 16];
        if (xt == XT_MATERIAL) snprintf(kname, sizeof kname, "%.50s.%s%d", a->name, sfx[xt], mslot);
        else snprintf(kname, sizeof kname, "%.50s.%s", a->name, sfx[xt]);
        bw_set_id_name(ac, "AC", kname);
    } else {
        bw_set_id_name(ac, "AC", a->name);
    }
    bool layered = bw_has(ac, "layer_array") && bw_get_num(ac, "layer_array_num", 0, 0) > 0;
    // Curves, grouped: one group per bone (and "Object Transforms")
    int n = 0;
    uint64_t* fcs = malloc(sizeof(uint64_t) * (size_t)(3 * a->curve_count + 1)); // an Euler bone's 1 curve may become 3
    uint64_t* groups = malloc(sizeof(uint64_t) * (size_t)(3 * a->curve_count + 1));
    int ngroups = 0;
    BwRef grp = { 0 };
    char grp_name[TL_CURVE_BONE_LEN + 1] = "\x01";
    BlendRef tgrp = blend_list_first(bw_tpl_id_ref(w, "ACTplArmAction"), "groups");
    int grp_first = 0;
    const Armature* oarm = oo && oo->type == OBJ_ARMATURE && oo->armature >= 0 ? &s->armatures[oo->armature] : NULL;
    FCurve conv[3];
    int nconv = 0, sub = 0;
    for (int k = 0; k < a->curve_count; k += sub >= nconv ? 1 : 0) {
        const FCurve* c = &a->curves[k];
        if (sub >= nconv) { // the next curve of the action: an Euler bone's quaternion keys turn into its Euler curves
            for (int i = 0; i < nconv; i++) fcurve_free(&conv[i]);
            nconv = sub = 0;
            int bi = oarm && c->bone[0] && is_quat_channel(c->channel) && xt == XT_OBJECT ? armature_find_bone(oarm, c->bone) : -1;
            if (bi >= 0 && bone_exports_euler(s, owner, &oarm->bones[bi])) {
                bool first = true; // the bone's first quaternion curve writes the three Euler ones; the rest go
                for (int j = 0; j < k && first; j++) first = strcmp(a->curves[j].bone, c->bone) != 0 || !is_quat_channel(a->curves[j].channel);
                if (!first || !(nconv = euler_curves_of(a, &oarm->bones[bi], conv))) {
                    sub = 1; // left out: the loop moves to the next curve
                    continue;
                }
            }
        }
        if (sub < nconv) c = &conv[sub++];
        else sub = nconv = 0;
        if (!nconv) sub = 1; // a plain curve: one pass
        char path[256];
        int index;
        int sl;
        if (path_target(s, owner, c->bone, c->channel, c->prop, &sl) != xt || (xt == XT_MATERIAL && sl != mslot)) continue;
        bool reg = xt != XT_KEY && is_registry_path(s, owner, c->bone, c->channel, c->prop);
        if (reg ? !registry_path(e, owner, c->prop, false, path, sizeof path, &index)
                : !channel_path(s, owner, c->bone, c->channel, c->prop, path, sizeof path, &index))
            continue;
        const char* gname = c->bone[0] ? c->bone : (c->channel == CH_PROP ? "" : "Object Transforms");
        if (strcmp(gname, grp_name) != 0) {
            if (bw_ok(grp)) bw_set_i(grp, "fcurve_range_length", n - grp_first);
            snprintf(grp_name, sizeof grp_name, "%s", gname);
            grp = (BwRef){ 0 };
            if (gname[0]) {
                grp = blend_ok(tgrp) ? bw_clone(w, tgrp, 0, "bActionGroup.next bActionGroup.prev bActionGroup.channels "
                                                            "bActionGroup.channel_bag",
                                                 NULL, NULL)
                                     : bw_new(w, "bActionGroup", 1);
                bw_set_str(grp, "name", gname);
                bw_set_i(grp, "fcurve_range_start", n);
                groups[ngroups++] = grp.addr;
                bw_list_append(ac, "groups", grp);
            }
            grp_first = n;
        }
        BwRef fc = new_fcurve(e);
        bw_set_ptr(fc, "rna_path", 0, bw_string(w, path));
        bw_set_i(fc, "array_index", index);
        AnimPropRef pr;
        bool typed = reg && animprop_resolve(s, owner, c->prop, &pr);
        FCurve mapped;
        if (typed && pr.kind == APK_ENUM && pr.enum_bl && fcurve_copy(&mapped, c)) {
            // enum keys hold Tlender's values: Blender's in the file
            for (int k = 0; k < mapped.count; k++)
                mapped.keys[k].value = mapped.keys[k].ly = mapped.keys[k].ry = animprop_enum_to_blender(&pr, mapped.keys[k].value);
            fill_fcurve(e, fc, &mapped);
            fcurve_free(&mapped);
        } else {
            fill_fcurve(e, fc, c);
        }
        // FCURVE_INT_VALUES (1 << 11) and FCURVE_DISCRETE_VALUES (1 << 12), as Blender's own curves of ints and booleans
        if (typed && animprop_discrete(&pr)) bw_set_i(fc, "flag", (int)bw_get_num(fc, "flag", 0, 0) | 2048 | 4096);
        else if (typed && pr.kind == APK_INT) bw_set_i(fc, "flag", (int)bw_get_num(fc, "flag", 0, 0) | 2048);
        if (!typed && c->channel == CH_PROP && !rig_prop_name_reserved(c->prop)) { // an int or bool custom property
            int pi = rig_prop_find(s, owner, c->bone, c->prop);
            int pt = pi >= 0 ? s->rig.props[pi].type : PROP_FLOAT;
            if (pt != PROP_FLOAT) bw_set_i(fc, "flag", (int)bw_get_num(fc, "flag", 0, 0) | 2048 | (pt == PROP_BOOL ? 4096 : 0));
        }
        if (bw_ok(grp)) {
            bw_set_ptr(fc, "grp", 0, grp.addr);
            BwRef ch = bw_member(grp, "channels");
            if (!bw_get_ptr(ch, "first", 0)) bw_set_ptr(ch, "first", 0, fc.addr);
            bw_set_ptr(ch, "last", 0, fc.addr);
        }
        bw_list_append(ac, "curves", fc);
        fcs[n++] = fc.addr;
        e->rep->fcurves++;
    }
    for (int i = 0; i < nconv; i++) fcurve_free(&conv[i]);
    if (bw_ok(grp)) bw_set_i(grp, "fcurve_range_length", n - grp_first);
    // Frame range, cycles
    bw_set_flag(ac, "flag", 1 << 12, a->manual_range); // ACT_FRAME_RANGE
    bw_set_flag(ac, "flag", 1 << 13, a->cyclic);       // ACT_CYCLIC
    bw_set_f(ac, "frame_start", a->range_start);
    bw_set_f(ac, "frame_end", a->range_end);
    const char* idp;
    int idcode = target_idcode(xt, oo, &idp);
    bw_set_i(ac, "idroot", idcode); // ID_OB, ID_KE, ID_CA, ID_LA, ID_NT, ID_SCE
    if (layered) {
        // One layer, one infinite keyframe strip, one slot: the channelbag holds the curves (the list above is the
        // copy Blender also writes for older versions)
        uint64_t sk = bw_get_ptr(ac, "strip_keyframe_data_array", 0);
        BwBlock* skb = bw_block_at(w, sk);
        BwRef skd = skb && skb->len >= 8 ? bw_at(w, *(uint64_t*)skb->data, "ActionStripKeyframeData") : (BwRef){ 0 };
        uint64_t cbs = bw_get_ptr(skd, "channelbag_array", 0);
        BwBlock* cbb = bw_block_at(w, cbs);
        BwRef cb = cbb && cbb->len >= 8 ? bw_at(w, *(uint64_t*)cbb->data, "ActionChannelBag") : (BwRef){ 0 };
        bw_set_ptr(cb, "fcurve_array", 0, bw_ptr_array(w, fcs, (size_t)n));
        bw_set_i(cb, "fcurve_array_num", n);
        bw_set_ptr(cb, "group_array", 0, bw_ptr_array(w, groups, (size_t)ngroups));
        bw_set_i(cb, "group_array_num", ngroups);
        for (int g = 0; g < ngroups; g++) bw_set_ptr(bw_at(w, groups[g], "bActionGroup"), "channel_bag", 0, cb.addr);
        uint64_t sl = bw_get_ptr(ac, "slot_array", 0);
        BwBlock* slb = bw_block_at(w, sl);
        BwRef slot = slb && slb->len >= 8 ? bw_at(w, *(uint64_t*)slb->data, "ActionSlot") : (BwRef){ 0 };
        char ident[80], idn[64];
        target_id_name(e, owner, xt, idn, sizeof idn);
        snprintf(ident, sizeof ident, "%s%s", idp, idn);
        bw_set_str(slot, "name|identifier", ident);
        if (xt != XT_OBJECT) bw_set_i(slot, "idtype", idcode);
    }
    free(fcs);
    free(groups);
    bw_set_i(bw_member(ac, "id"), "us", 1);
    e->rep->actions++;
    return ac.addr;
}

void exp_bake(Exp* e) {
    Scene* s = e->s;
    // Baking (layers / AnimGraph) on the scene, restored afterwards
    bool any_bake = false;
    for (int i = 0; i < s->object_count; i++) {
        bool l, g;
        if (!e->export_ob[i] || !needs_bake(s, &s->objects[i], &l, &g)) continue;
        if (e->opt->bake_layers) any_bake = true;
        else if (g) e->lost_graphs++; // the layers go as NLA strips (write_nla)
    }
    if (any_bake) {
        // What the bake changes: transforms, pose channels and properties (restored as they were)
        int no = s->object_count;
        Object* saved_ob = malloc(sizeof(Object) * (size_t)no);
        memcpy(saved_ob, s->objects, sizeof(Object) * (size_t)no);
        Bone** saved_bones = calloc((size_t)s->armature_cap + 1, sizeof *saved_bones);
        for (int a = 0; a < s->armature_cap; a++) {
            if (!s->armatures[a].used || !s->armatures[a].bone_count) continue;
            saved_bones[a] = malloc(sizeof(Bone) * (size_t)s->armatures[a].bone_count);
            memcpy(saved_bones[a], s->armatures[a].bones, sizeof(Bone) * (size_t)s->armatures[a].bone_count);
        }
        float* saved_props = malloc(sizeof(float) * (size_t)(s->rig.prop_count + 1));
        for (int p = 0; p < s->rig.prop_count; p++) saved_props[p] = s->rig.props[p].value;
        for (int i = 0; i < no; i++) {
            bool l, g;
            if (!e->export_ob[i] || !needs_bake(s, &s->objects[i], &l, &g)) continue;
            e->has_baked[i] = bake_object(e, i);
            if (e->has_baked[i]) e->rep->baked_objects++;
        }
        for (int i = 0; i < no; i++) {
            s->objects[i].loc = saved_ob[i].loc;
            s->objects[i].rot = saved_ob[i].rot;
            s->objects[i].scale = saved_ob[i].scale;
        }
        for (int a = 0; a < s->armature_cap; a++) {
            if (!saved_bones[a]) continue;
            for (int b = 0; b < s->armatures[a].bone_count; b++) {
                Bone* bn = &s->armatures[a].bones[b];
                bn->loc = saved_bones[a][b].loc;
                memcpy(bn->quat, saved_bones[a][b].quat, sizeof bn->quat);
                bn->scale = saved_bones[a][b].scale;
                bn->bbone_pose = saved_bones[a][b].bbone_pose;
                memcpy(bn->cons, saved_bones[a][b].cons, sizeof bn->cons);
            }
            free(saved_bones[a]);
        }
        for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = saved_props[p];
        free(saved_bones);
        free(saved_props);
        free(saved_ob);
        scene_update_world(s);
    }
}

// The action of a strip, written once (for the first object that plays it).
static void strip_action(Exp* e, int ai, int owner) {
    const Action* a = scene_action_c(e->s, ai);
    if (!a || e->ac_addr[ai]) return;
    e->ac_owner[ai] = owner;
    e->ac_addr[ai] = write_action(e, a, owner, false);
}

void exp_write_actions(Exp* e) {
    Scene* s = e->s;
    g_bone_hide_on_armature = e->target->version < 500; // where a bone's visibility goes (no PoseBone.hide before 5.0)
    // Which actions: the one each object plays, and those Action constraints use
    for (int i = 0; i < s->object_count; i++) {
        if (!e->export_ob[i]) continue;
        if (e->has_baked[i]) {
            e->baked_addr[i] = write_action(e, &e->baked[i], i, false);
            e->baked_key_addr[i] = write_action(e, &e->baked[i], i, true);
            continue;
        }
        int ai = s->objects[i].layer_action[0];
        if (ai >= 0 && scene_action_c(s, ai) && !e->ac_addr[ai]) {
            e->ac_owner[ai] = i;
            e->ac_addr[ai] = write_action(e, scene_action_c(s, ai), i, false);
            e->ac_key_addr[ai] = write_action(e, scene_action_c(s, ai), i, true);
        }
        if (!strip_mode(e, i)) continue;
        // The actions of its NLA strips and of its layers above the base (strips too)
        for (int t = 0; t < nla_track_total(s); t++) {
            const NlaTrack* tr = nla_track_c(s, t);
            for (int k = 0; tr->object == i && k < tr->count; k++) strip_action(e, tr->strips[k].action, i);
        }
        for (int l = 1; l < s->layer_count; l++) strip_action(e, s->objects[i].layer_action[l], i);
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!e->export_ob[i] || o->type != OBJ_ARMATURE || o->armature < 0) continue;
        const Armature* a = &s->armatures[o->armature];
        for (int b = 0; b < a->bone_count; b++)
            for (int k = 0; k < a->bones[b].con_count; k++) {
                const BoneConstraint* c = &a->bones[b].cons[k];
                if (c->type != CON_ACTION) continue;
                int ai = scene_find_action(s, c->act.action);
                if (ai >= 0 && !e->ac_addr[ai]) {
                    e->ac_owner[ai] = i;
                    e->ac_addr[ai] = write_action(e, scene_action_c(s, ai), i, false);
                    BwRef ac = bw_at(&e->w, e->ac_addr[ai], "bAction");
                    bw_set_flag(bw_member(ac, "id"), "flag", 512, true); // fake user: no AnimData plays it
                }
            }
    }
}

void exp_finish_bake(Exp* e) {
    for (int i = 0; i < e->s->object_count; i++)
        if (e->has_baked && e->has_baked[i]) action_free(&e->baked[i]);
}

// ---------------------------------------------------------------------------
// AnimData: action and drivers
// ---------------------------------------------------------------------------

static int find_object_index(const Exp* e, int object) { return object >= 0 && object < e->s->object_count ? object : -1; }

// Whether a channel's Blender path takes the array element (channel_path's index)
static bool channel_path_indexed(int channel, const char* prop) {
    if (channel != CH_PROP) return true;
    if (!prop) return false;
    const char* p = strncmp(prop, "data.", 5) == 0 ? prop + 5 : prop;
    return strncmp(p, "rotation_euler[", 15) == 0 || (bbone_prop_index(p) >= 0 && strchr(p, '[')) || bbone_prop_index(p) >= 0;
}

static void write_driver_target(Exp* e, BwRef t, const DriverTarget* dt, int var_type) {
    Scene* s = e->s;
    if (var_type == DVAR_CONTEXT) { // Blender's Context Property: the active scene's path
        char path[300];
        int index = 0;
        bw_set_ptr(t, "id", 0, 0);
        bw_set_i(t, "context_property", 0); // DTAR_CONTEXT_PROPERTY_ACTIVE_SCENE
        bw_set_str(t, "pchan_name", "");
        AnimPropRef r;
        if (animprop_resolve(s, TL_OWNER_SCENE, dt->prop, &r) && registry_path(e, TL_OWNER_SCENE, dt->prop, true, path, sizeof path, &index)) {
            char p2[320];
            if (animprop_path_elem(dt->prop, NULL) >= 0) snprintf(p2, sizeof p2, "%s[%d]", path, index);
            else snprintf(p2, sizeof p2, "%s", path);
            bw_set_str(t, "rna_path", p2);
        } else {
            bw_set_str(t, "rna_path", dt->prop); // frame_current, render.fps (rig.h)
        }
        return;
    }
    if (var_type == DVAR_SINGLE_PROP && dt->object == TL_OWNER_SCENE) { // a property of the scene (animprop.h)
        char path[300];
        int index = 0;
        bw_set_ptr(t, "id", 0, e->scene); // 0 until write_scene: fixed then (exp_write_scene_animdata)
        bw_set_i(t, "idtype", 17235);     // ID_SCE
        bw_set_str(t, "pchan_name", "");
        if (registry_path(e, TL_OWNER_SCENE, dt->prop, true, path, sizeof path, &index)) {
            char p2[320];
            AnimPropRef r;
            bool arr = animprop_path_elem(dt->prop, NULL) >= 0 && animprop_resolve(s, TL_OWNER_SCENE, dt->prop, &r);
            if (arr) snprintf(p2, sizeof p2, "%s[%d]", path, index);
            else snprintf(p2, sizeof p2, "%s", path);
            bw_set_str(t, "rna_path", p2);
        }
        if (!e->scene) {
            if (e->scene_target_count == e->scene_target_cap) {
                int cap = e->scene_target_cap ? e->scene_target_cap * 2 : 8;
                BwRef* nt = realloc(e->scene_targets, sizeof *nt * (size_t)cap);
                if (!nt) return;
                e->scene_targets = nt;
                e->scene_target_cap = cap;
            }
            e->scene_targets[e->scene_target_count++] = t;
        }
        return;
    }
    int ob = find_object_index(e, dt->object);
    if (var_type == DVAR_SINGLE_PROP && ob >= 0 && is_registry_path(s, ob, dt->bone, dt->channel, dt->prop)) {
        // any animatable property of the object, read from the ID that has it as Blender does (the Camera's lens, the
        // Material's node tree: Blender 4.0 crashes evaluating material_slots[0].material in a driver)
        char path[300];
        int index = 0;
        bw_set_ptr(t, "id", 0, e->ob_addr[ob]);
        bw_set_i(t, "idtype", 16975);
        bw_set_str(t, "pchan_name", "");
        int slot = -1;
        const char* rel = NULL;
        int kind = animprop_id_of(ob, dt->prop, &slot, &rel);
        const Object* o = &s->objects[ob];
        int mi = kind == AID_MATERIAL && slot >= 0 && slot < o->slot_count && slot < TL_MAX_SLOTS ? o->mat_slots[slot] : -1;
        uint64_t data = kind == AID_DATA ? e->ob_data[ob] : mi >= 0 && mi < s->material_count && e->ma_addr ? e->ma_addr[mi] : 0;
        if (data && registry_path(e, ob, dt->prop, false, path, sizeof path, &index)) {
            char p2[340];
            bool arr = animprop_path_elem(dt->prop, NULL) >= 0;
            snprintf(p2, sizeof p2, "%s%s", kind == AID_MATERIAL ? "node_tree." : "", path);
            if (arr) snprintf(p2 + strlen(p2), sizeof p2 - strlen(p2), "[%d]", index);
            bw_set_ptr(t, "id", 0, data);
            bw_set_i(t, "idtype", kind == AID_MATERIAL ? 16717 : o->type == OBJ_LIGHT ? 16716 : 16707); // ID_MA, ID_LA, ID_CA
            bw_set_str(t, "rna_path", p2);
            return;
        }
        if (registry_path(e, ob, dt->prop, true, path, sizeof path, &index)) {
            char p2[320];
            if (animprop_path_elem(dt->prop, NULL) >= 0) snprintf(p2, sizeof p2, "%s[%d]", path, index);
            else snprintf(p2, sizeof p2, "%s", path);
            bw_set_str(t, "rna_path", p2);
        }
        return;
    }
    if (var_type == DVAR_SINGLE_PROP && ob >= 0 && exp_is_key_path(dt->bone, dt->channel, dt->prop)) { // the mesh's Key
        const Object* o = &s->objects[ob];
        bw_set_ptr(t, "id", 0, o->type == OBJ_MESH && o->mesh >= 0 ? e->ke_addr[o->mesh] : 0);
        bw_set_i(t, "idtype", 17739);
        bw_set_str(t, "pchan_name", "");
        bw_set_str(t, "rna_path", dt->prop);
        return;
    }
    bw_set_ptr(t, "id", 0, ob >= 0 ? e->ob_addr[ob] : 0);
    bw_set_i(t, "idtype", 16975);
    bw_set_str(t, "pchan_name", dt->bone);
    if (var_type == DVAR_SINGLE_PROP && ob >= 0 && armature_bone_prop(dt->bone, dt->channel, dt->prop)) { // the Armature's bones
        const Object* o = &s->objects[ob];
        bw_set_ptr(t, "id", 0, o->type == OBJ_ARMATURE && o->armature >= 0 ? e->ar_addr[o->armature] : 0);
        bw_set_i(t, "idtype", 21057); // ID_AR
    }
    if (var_type == DVAR_SINGLE_PROP) {
        char path[256];
        int index = 0;
        bw_set_str(t, "pchan_name", "");
        if (ob >= 0 && channel_path(s, ob, dt->bone, dt->channel, dt->prop, path, sizeof path, &index)) {
            if (channel_path_indexed(dt->channel, dt->prop)) {
                char p2[300];
                snprintf(p2, sizeof p2, "%s[%d]", path, index);
                bw_set_str(t, "rna_path", p2);
            } else {
                bw_set_str(t, "rna_path", path);
            }
        }
        return;
    }
    static const int tchan[DT_COUNT] = { 0, 1, 2, 3, 4, 5, 10, 6, 7, 8, 9 };
    bw_set_i(t, "transChan", tchan[dt->transform % DT_COUNT]);
    int flag = 3; // DTAR_FLAG_STRUCT_REF | DTAR_FLAG_ID_OB_ONLY
    if (dt->space == DSPACE_TRANSFORM) flag |= 4;
    else if (dt->space == DSPACE_LOCAL) flag |= 12;
    bw_set_i(t, "flag", flag);
}

// One F-modifier of a driver's curve after its Generator (rig.h: DriverFMod) as Blender's FModifier and its data
static void write_driver_fmod(Exp* e, BwRef fc, const DriverFMod* dm) {
    BlendWriter* w = &e->w;
    static const struct { int type; const char* st; const char* name; } K[DFM_COUNT] = {
        { 1, "FMod_Generator", "Generator" }, { 2, "FMod_FunctionGenerator", "Built-In Function" }, { 8, "FMod_Limits", "Limits" },
        { 9, "FMod_Stepped", "Stepped" }, { 5, "FMod_Noise", "Noise" }, { 3, "FMod_Envelope", "Envelope" },
    };
    if (dm->type >= DFM_COUNT || dm->type == DFM_NOISE || !bw_has_struct(w, K[dm->type].st)) {
        e->lost_drivers++;
        return;
    }
    BwRef m = exp_proto(e, "FModifier", ".curve .data");
    BwRef d = bw_new(w, K[dm->type].st, 1);
    bw_set_i(m, "type", K[dm->type].type);
    bw_set_str(m, "name", K[dm->type].name);
    bw_set_flag(m, "flag", 8, dm->mute);           // FMODIFIER_FLAG_MUTED
    bw_set_flag(m, "flag", 16, dm->use_range);     // FMODIFIER_FLAG_RANGERESTRICT
    bw_set_flag(m, "flag", 32, dm->use_influence); // FMODIFIER_FLAG_USEINFLUENCE
    bw_set_f(m, "influence", dm->influence);
    bw_set_f(m, "sfra", dm->range[0]);
    bw_set_f(m, "efra", dm->range[1]);
    bw_set_f(m, "blendin", dm->range[2]);
    bw_set_f(m, "blendout", dm->range[3]);
    switch (dm->type) {
    case DFM_GENERATOR: {
        int n = dm->mode == 1 ? 2 * dm->order : dm->order + 1;
        if (n > 8) n = 8;
        bw_set_ptr(d, "coefficients", 0, bw_raw(w, dm->p, sizeof(float) * (size_t)n, NULL));
        bw_set_i(d, "arraysize", n);
        bw_set_i(d, "poly_order", dm->order);
        bw_set_i(d, "mode", dm->mode);
        bw_set_i(d, "flag", dm->additive ? 1 : 0);
        break;
    }
    case DFM_FN_GENERATOR:
        bw_set_f(d, "amplitude", dm->p[0]);
        bw_set_f(d, "phase_multiplier", dm->p[1]);
        bw_set_f(d, "phase_offset", dm->p[2]);
        bw_set_f(d, "value_offset", dm->p[3]);
        bw_set_i(d, "type", dm->mode);
        bw_set_i(d, "flag", dm->additive ? 1 : 0);
        break;
    case DFM_LIMITS: {
        BwRef r = bw_member(d, "rect");
        bw_set_f(r, "xmin", dm->p[0]);
        bw_set_f(r, "xmax", dm->p[1]);
        bw_set_f(r, "ymin", dm->p[2]);
        bw_set_f(r, "ymax", dm->p[3]);
        bw_set_i(d, "flag", dm->use);
        break;
    }
    case DFM_STEPPED:
        bw_set_f(d, "step_size", dm->p[0]);
        bw_set_f(d, "offset", dm->p[1]);
        bw_set_f(d, "start_frame", dm->p[2]);
        bw_set_f(d, "end_frame", dm->p[3]);
        bw_set_i(d, "flag", dm->use);
        break;
    case DFM_ENVELOPE: {
        bw_set_f(d, "midval", dm->p[0]);
        bw_set_f(d, "min", dm->p[1]);
        bw_set_f(d, "max", dm->p[2]);
        bw_set_i(d, "totvert", dm->env_count);
        if (dm->env_count) {
            BwRef ed = bw_new(w, "FCM_EnvelopeData", dm->env_count);
            for (int k = 0; k < dm->env_count; k++) {
                BwRef el = bw_elem(ed, (size_t)k);
                bw_set_f(el, "time", dm->env[k][0]);
                bw_set_f(el, "min", dm->env[k][1]);
                bw_set_f(el, "max", dm->env[k][2]);
            }
            bw_set_ptr(d, "data", 0, ed.addr);
        }
        break;
    }
    default: break;
    }
    bw_set_ptr(m, "data", 0, d.addr);
    bw_set_ptr(m, "curve", 0, fc.addr);
    bw_list_append(fc, "modifiers", m);
}

static uint64_t write_drivers(Exp* e, int object, BwRef adt, int xt, int mslot) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    BlendRef tadt = blend_deref(bw_tpl_id_ref(w, "OBTplArm"), "adt");
    BlendRef tdrv = blend_list_first(tadt, "drivers");
    BlendRef tcd = blend_deref(tdrv, "driver");
    // Template variables by type (their target flags and defaults)
    BlendRef tvars[DVAR_TYPE_COUNT] = { blend_null(), blend_null(), blend_null(), blend_null(), blend_null() };
    static const int vtype_map[DVAR_TYPE_COUNT] = { 0, 3, 1, 2, 4 }; // single prop, transforms, rotation diff, loc diff, context
    for (BlendRef v = blend_list_first(tcd, "variables"); blend_ok(v); v = blend_list_next(v)) {
        int bt = blend_int(v, "type", 0);
        for (int k = 0; k < DVAR_TYPE_COUNT; k++)
            if (vtype_map[k] == bt && !blend_ok(tvars[k])) tvars[k] = v;
    }
    uint64_t first = 0;
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* dr = &s->rig.drivers[d];
        bool hair_switch = xt == XT_OBJECT && hair_switch_host(s, dr) == object;
        if (dr->object != object && !hair_switch) continue;
        int sl;
        if (!hair_switch &&
            (path_target(s, object, dr->bone, dr->channel, dr->prop, &sl) != xt || (xt == XT_MATERIAL && sl != mslot)))
            continue;
        char path[256];
        int index = 0;
        if (hair_switch) {
            snprintf(path, sizeof path, "modifiers[\"%s\"].%s", s->objects[dr->object].name, dr->prop);
        } else if (dr->bone[0] && dr->channel == CH_PROP && strncmp(dr->prop, "rotation_euler[", 15) == 0) {
            const Object* o = &s->objects[object];
            const Armature* a = o->type == OBJ_ARMATURE && o->armature >= 0 ? &s->armatures[o->armature] : NULL;
            int b = a ? armature_find_bone(a, dr->bone) : -1;
            if (b < 0 || !bone_exports_euler(s, object, &a->bones[b])) { // a keyed quaternion: Blender ignores Euler
                e->lost_drivers++;
                continue;
            }
        }
        bool reg = !hair_switch && xt != XT_KEY && is_registry_path(s, object, dr->bone, dr->channel, dr->prop);
        if (!hair_switch && (reg ? !registry_path(e, object, dr->prop, false, path, sizeof path, &index)
                                 : !channel_path(s, object, dr->bone, dr->channel, dr->prop, path, sizeof path, &index))) {
            e->lost_drivers++;
            continue;
        }
        BwRef fc = new_fcurve(e);
        bw_set_ptr(fc, "rna_path", 0, bw_string(w, path));
        bw_set_i(fc, "array_index", index);
        if (dr->use_curve && dr->curve.count) fill_fcurve(e, fc, &dr->curve);
        else {
            bw_set_ptr(fc, "bezt", 0, 0);
            bw_set_i(fc, "totvert", 0);
            bw_list_clear(fc, "modifiers");
        }
        if (dr->gen_order) { // the curve's Generator (Rigify's 1 - x)
            BwRef m = exp_proto(e, "FModifier", ".curve .data");
            BwRef g = bw_new(w, "FMod_Generator", 1);
            int n = dr->gen_factorised ? 2 * dr->gen_order : dr->gen_order + 1;
            bw_set_i(m, "type", 1); // FMODIFIER_TYPE_GENERATOR
            bw_set_str(m, "name", "Generator");
            bw_set_ptr(g, "coefficients", 0, bw_raw(w, dr->gen_coef, sizeof(float) * (size_t)n, NULL));
            bw_set_i(g, "arraysize", n);
            bw_set_i(g, "poly_order", dr->gen_order);
            bw_set_i(g, "mode", dr->gen_factorised ? 1 : 0);
            bw_set_i(g, "flag", dr->gen_additive ? 1 : 0);
            bw_set_ptr(m, "data", 0, g.addr);
            bw_set_ptr(m, "curve", 0, fc.addr);
            bw_list_append(fc, "modifiers", m);
        }
        for (int k = 0; k < dr->fmod_count; k++) write_driver_fmod(e, fc, &dr->fmod[k]);
        bw_set_flag(fc, "flag", 1024, false); // FCURVE_DISABLED: Blender's "invalid path"
        bw_set_flag(fc, "flag", 16, !dr->enabled); // FCURVE_MUTED
        BwRef cd = blend_ok(tcd) ? bw_clone(w, tcd, 0, "ChannelDriver.variables ChannelDriver.expr_comp ChannelDriver.expr_simple",
                                            NULL, NULL)
                                 : bw_new(w, "ChannelDriver", 1);
        static const int dtype[DRIVER_TYPE_COUNT] = { 0, 2, 3, 4, 1 };
        bw_set_i(cd, "type", dtype[dr->type % DRIVER_TYPE_COUNT]);
        bw_set_str(cd, "expression", dr->type == DRIVER_EXPR ? dr->expr : "");
        bw_set_f(cd, "curval", 0.0);
        bw_set_flag(cd, "flag", 1 << 6, dr->use_self); // DRIVER_FLAG_USE_SELF
        bw_set_flag(cd, "flag", 1, dr->invalid);       // DRIVER_FLAG_INVALID: as the file had it (Blender then leaves it)
        for (int k = 0; k < dr->var_count; k++) {
            const DriverVar* dv = &dr->vars[k];
            if (dv->flags & DVARF_SELF) continue; // `self...` of the expression: Blender reads it itself
            int vt = dv->type % DVAR_TYPE_COUNT;
            BwRef v = blend_ok(tvars[vt]) ? bw_clone(w, tvars[vt], 0, "DriverVar.next DriverVar.prev DriverTarget.id "
                                                                      "DriverTarget.rna_path",
                                                     NULL, NULL)
                                          : bw_new(w, "DriverVar", 1);
            bw_set_str(v, "name", dv->name);
            bw_set_i(v, "type", vtype_map[vt]);
            int nt = (vt == DVAR_ROT_DIFF || vt == DVAR_DISTANCE) ? 2 : 1;
            bw_set_i(v, "num_targets", nt);
            static const int rot_map[DROT_COUNT] = { 0, 7, 9, 1, 2, 3, 4, 5, 6, 8, 10 }; // Blender's DTAR_ROTMODE_*
            for (int t = 0; t < nt; t++) {
                BwRef tg = bw_member_elem(v, "targets", t);
                write_driver_target(e, tg, &dv->t[t], vt);
                bw_set_i(tg, "rotation_mode", rot_map[dv->rot_mode % DROT_COUNT]);
            }
            bw_list_append(cd, "variables", v);
        }
        bw_set_ptr(fc, "driver", 0, cd.addr);
        bw_list_append(adt, "drivers", fc);
        if (!first) first = fc.addr;
    }
    return first;
}

static int blender_nla_blend(int b) {
    switch (b) { // NlaStrip.blendmode
    case NLA_BLEND_ADD: return 1;
    case NLA_BLEND_SUBTRACT: return 2;
    case NLA_BLEND_MULTIPLY: return 3;
    case NLA_BLEND_COMBINE: return 4;
    default: return 0;
    }
}

// A strip's own curve ("influence", "strip_time").
static void write_strip_curve(Exp* e, BwRef strip, const char* path, const FCurve* c) {
    if (!c->count) return;
    BwRef fc = new_fcurve(e);
    bw_set_ptr(fc, "rna_path", 0, bw_string(&e->w, path));
    bw_set_i(fc, "array_index", 0);
    fill_fcurve(e, fc, c);
    bw_list_append(strip, "fcurves", fc);
}

static void write_strip(Exp* e, BwRef track, const NlaStrip* st) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    uint64_t act = st->action >= 0 && st->action < s->action_cap ? e->ac_addr[st->action] : 0;
    if (!act) return;
    BwRef r = bw_new(w, "NlaStrip", 1);
    bw_set_str(r, "name", st->name);
    bw_set_ptr(r, "act", 0, act);
    bw_set_f(r, "start", st->start);
    bw_set_f(r, "end", st->end);
    bw_set_f(r, "actstart", st->act_start);
    bw_set_f(r, "actend", st->act_end);
    bw_set_f(r, "scale", st->scale);
    bw_set_f(r, "repeat", st->repeat);
    // Tlender's inertialization has no place in Blender: it goes as a blend in of the same length
    bw_set_f(r, "blendin", st->blend_in);
    bw_set_f(r, "blendout", st->blend_out);
    bw_set_f(r, "influence", st->influence);
    bw_set_i(r, "blendmode", blender_nla_blend(st->blend));
    bw_set_i(r, "extendmode", st->extend == NLA_EXTEND_NOTHING ? 2 : st->extend == NLA_EXTEND_HOLD_FORWARD ? 1 : 0);
    bool warp = st->use_time && st->time_curve.count;
    int flag = (st->select ? 1 << 1 : 0) | (st->use_influence ? 1 << 5 : 0) | (warp ? 1 << 6 : 0) |
               (warp && st->time_cyclic ? 1 << 7 : 0) | (st->reversed ? 1 << 11 : 0) | (st->mute ? 1 << 12 : 0);
    bw_set_i(r, "flag", flag);
    bw_set_i(r, "type", 0); // an action clip
    BwRef ac = bw_at(w, act, "bAction");
    if (bw_has(r, "action_slot_handle") && bw_has(ac, "slot_array")) {
        uint64_t sl = bw_get_ptr(ac, "slot_array", 0);
        BwBlock* slb = bw_block_at(w, sl);
        BwRef slot = slb && slb->len >= 8 ? bw_at(w, *(uint64_t*)slb->data, "ActionSlot") : (BwRef){ 0 };
        bw_set_i(r, "action_slot_handle", (long long)bw_get_num(slot, "handle", 0, 0));
        char ident[80];
        snprintf(ident, sizeof ident, "OB%s", s->objects[e->ac_owner[st->action]].name);
        bw_set_str(r, "last_slot_identifier", ident);
    }
    BwRef id = bw_member(ac, "id");
    bw_set_i(id, "us", (long long)bw_get_num(id, "us", 0, 0) + 1);
    if (st->use_influence) write_strip_curve(e, r, "influence", &st->influence_curve);
    if (warp) write_strip_curve(e, r, "strip_time", &st->time_curve);
    bw_list_append(track, "strips", r);
    e->rep->nla_strips++;
    // Studio clip options Blender has no place for: the matched bone's offset and the clip's sound
    bool matched = st->match_bone[0] && (st->match_offset[0] != 0.0f || st->match_offset[1] != 0.0f || st->match_offset[2] != 0.0f);
    if (matched || st->sound[0]) e->lost_clip_options++;
}

static BwRef new_track(Exp* e, BwRef adt, const char* name, int index, bool mute, bool solo, bool lock) {
    BwRef t = bw_new(&e->w, "NlaTrack", 1);
    bw_set_str(t, "name", name);
    bw_set_i(t, "index", index);
    bw_set_i(t, "flag", (mute ? 1 << 2 : 0) | (solo ? 1 << 3 : 0) | (lock ? 1 << 4 : 0)); // NLATRACK_MUTED / SOLO / PROTECTED
    bw_list_append(adt, "nla_tracks", t);
    return t;
}

// The object's NLA: its tracks, bottom to top. When it has layers above the base they follow as tracks, the base
// layer's action first (Blender plays the active action over the whole stack, so the base can't stay there): a
// Replace strip that holds, then each layer as a strip over its action's range with the layer's weight as influence.
// Returns whether the base layer's action went to a strip.
static bool write_nla(Exp* e, int object, BwRef adt) {
    Scene* s = e->s;
    const Object* o = &s->objects[object];
    int index = 0;
    bool solo = false;
    for (int t = 0; t < nla_track_total(s); t++) {
        const NlaTrack* tr = nla_track_c(s, t);
        if (tr->object != object || !tr->count) continue;
        BwRef bt = new_track(e, adt, tr->name, index++, tr->mute, tr->solo, tr->lock);
        solo = solo || tr->solo;
        for (int k = 0; k < tr->count; k++) write_strip(e, bt, &tr->strips[k]);
    }
    bw_set_flag(adt, "flag", 1 << 0, solo); // ADT_NLA_SOLO_TRACK
    if (!upper_layers(s, object)) return false;
    for (int l = 0; l < s->layer_count; l++) {
        const Action* a = scene_action_c(s, o->layer_action[l]);
        if (!a) continue;
        const AnimLayer* L = &s->layers[l];
        NlaStrip st;
        nla_strip_init(&st, a->name);
        st.action = o->layer_action[l];
        action_clip_range(a, &st.act_start, &st.act_end);
        st.start = st.act_start;
        nla_strip_update_end(&st);
        if (l > 0) {
            bool quat = L->rot_mode == LAYER_ROT_QUATERNION, mul = L->scale_mode == LAYER_SCALE_MULTIPLY;
            if (L->mode == LAYER_ADDITIVE) st.blend = quat && mul ? NLA_BLEND_COMBINE : NLA_BLEND_ADD;
            // What a strip can't say: an Override over the rest pose, an additive layer mixing the two rotation / scale
            // conventions, a multiplied scale at a partial weight
            bool partial = L->weight_curve.count || L->weight < 1.0f;
            if (L->mode == LAYER_OVERRIDE_REST || (L->mode == LAYER_ADDITIVE && (quat != mul || (mul && partial)))) e->approx_layers++;
            if (partial) {
                st.use_influence = true;
                st.influence = clampf(L->weight, 0.0f, 1.0f);
                fcurve_copy(&st.influence_curve, &L->weight_curve);
            }
        }
        BwRef bt = new_track(e, adt, l == 0 ? a->name : L->name, index++, !anim_layer_enabled(s, l), false, L->lock);
        write_strip(e, bt, &st);
        nla_strip_free(&st);
    }
    return true;
}

// One AnimData (the action, its slot, the drivers) for an ID: the object's (key false) or its mesh's Key's (key true).
static uint64_t write_adt_t(Exp* e, int object, uint64_t act, int xt, int mslot);

// A hair object's particle switch (Visible / Render of a hair written as its surface's particle system,
// blend_export_hair.c): the surface object carries the driver as modifiers["<hair>"].show_viewport / show_render, as
// Blender has it. Returns the surface, else -1.
static int hair_switch_host(const Scene* s, const Driver* dr) {
    if (dr->object < 0 || dr->object >= s->object_count || dr->bone[0] || dr->channel != CH_PROP) return -1;
    const Object* o = &s->objects[dr->object];
    if (o->type != OBJ_HAIR || (strcmp(dr->prop, "show_viewport") != 0 && strcmp(dr->prop, "show_render") != 0)) return -1;
    const Hair* h = object_hair_c(s, o);
    if (!h || h->kind != HAIR_STRANDS) return -1;
    int si = hair_surface_object(s, h);
    return si >= 0 && s->objects[si].type == OBJ_MESH && s->objects[si].mesh >= 0 ? si : -1;
}

static uint64_t write_adt(Exp* e, int object, uint64_t act, bool key) {
    return write_adt_t(e, object, act, key ? XT_KEY : XT_OBJECT, -1);
}

// The AnimData of an export target: its action, its drivers (and the object's NLA tracks); 0 when it has none.
static uint64_t write_adt_t(Exp* e, int object, uint64_t act, int xt, int mslot) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    bool has_drivers = false;
    for (int d = 0; d < s->rig.driver_count && !has_drivers; d++) {
        const Driver* dr = &s->rig.drivers[d];
        int sl;
        has_drivers = (dr->object == object && path_target(s, object, dr->bone, dr->channel, dr->prop, &sl) == xt &&
                       (xt != XT_MATERIAL || sl == mslot)) ||
                      (xt == XT_OBJECT && hair_switch_host(s, dr) == object);
    }
    bool key = xt == XT_KEY;
    bool nla = xt == XT_OBJECT && strip_mode(e, object);
    if (!act && !has_drivers && !nla) return 0;
    BlendRef tadt = blend_deref(bw_tpl_id_ref(w, "OBTplArm"), "adt");
    BwRef adt = blend_ok(tadt) ? bw_clone(w, tadt, 0, "AnimData.action AnimData.drivers AnimData.nla_tracks AnimData.tmpact "
                                                      "AnimData.act_track AnimData.actstrip AnimData.overrides",
                                          NULL, NULL)
                               : bw_new(w, "AnimData", 1);
    bw_list_clear(adt, "nla_tracks");
    if (nla && write_nla(e, object, adt)) act = 0; // the base layer's action went to a strip under the layers'
    bw_set_ptr(adt, "action", 0, act);
    if (act) {
        BwRef ac = bw_at(w, act, "bAction");
        if (bw_has(ac, "slot_array")) {
            uint64_t sl = bw_get_ptr(ac, "slot_array", 0);
            BwBlock* slb = bw_block_at(w, sl);
            BwRef slot = slb && slb->len >= 8 ? bw_at(w, *(uint64_t*)slb->data, "ActionSlot") : (BwRef){ 0 };
            bw_set_i(adt, "slot_handle", (long long)bw_get_num(slot, "handle", 0, 0));
            char ident[80], idn[64];
            const char* idp;
            target_idcode(xt, object >= 0 ? &s->objects[object] : NULL, &idp);
            target_id_name(e, object, xt, idn, sizeof idn);
            snprintf(ident, sizeof ident, "%s%s", idp, idn);
            bw_set_str(adt, "slot_name|last_slot_identifier", ident);
        }
    } else {
        bw_set_i(adt, "slot_handle", 0);
        bw_set_str(adt, "slot_name|last_slot_identifier", "");
    }
    bw_list_clear(adt, "drivers");
    write_drivers(e, object, adt, xt, mslot);
    (void)key;
    return adt.addr;
}

// The AnimData of an ID other than the object (its data, a material's node tree, the scene, the World's tree): the
// target's action from the owner's action and its drivers. `holder` gets the AnimData (adt); `id` is the ID its blocks
// belong to (the Material or World of an embedded node tree, else the holder itself).
static void write_id_animdata(Exp* e, BwRef id, BwRef holder, const Action* act, int owner, int xt, int mslot) {
    if (!bw_ok(id) || !bw_ok(holder)) return;
    int prev = bw_group(&e->w);
    uint64_t ac = act ? write_action_t(e, act, owner, xt, mslot) : 0; // a new ID (its own group)
    bw_set_group(&e->w, id);
    uint64_t adt = write_adt_t(e, owner, ac, xt, mslot);
    bw_set_group_index(&e->w, prev);
    if (adt) bw_set_ptr(holder, "adt", 0, adt);
}

static void write_data_animdata(Exp* e, int object);

void exp_write_animdata(Exp* e, BwRef ob, int object) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    g_bone_hide_on_armature = e->target->version < 500;
    int ai = s->objects[object].layer_action[0];
    bool valid = ai >= 0 && ai < s->action_cap;
    uint64_t act = e->has_baked[object] ? e->baked_addr[object] : (valid ? e->ac_addr[ai] : 0);
    uint64_t adt = write_adt(e, object, act, false);
    if (adt) bw_set_ptr(ob, "adt", 0, adt);
    write_data_animdata(e, object);
    // The shape key values (curves and drivers) go to the mesh's Key, by its first exported user
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || !e->ke_addr[o->mesh] || e->ke_anim[o->mesh]) return;
    e->ke_anim[o->mesh] = true;
    uint64_t kact = e->has_baked[object] ? e->baked_key_addr[object] : (valid ? e->ac_key_addr[ai] : 0);
    BwRef key = bw_at(w, e->ke_addr[o->mesh], "Key");
    BwRef prev = ob;
    bw_set_group(w, key); // the AnimData belongs to the Key
    uint64_t kadt = write_adt(e, object, kact, true);
    bw_set_group(w, prev);
    if (kadt) bw_set_ptr(key, "adt", 0, kadt);
}

// The animated properties of an object's data and of its materials' node trees (animprop.h)
static void write_data_animdata(Exp* e, int object) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    const Object* o = &s->objects[object];
    int ai = o->layer_action[0];
    const Action* act = e->has_baked[object] ? &e->baked[object] : scene_action_c(s, ai);
    if ((o->type == OBJ_CAMERA || o->type == OBJ_LIGHT) && e->ob_data[object]) {
        BwRef data = bw_at(w, e->ob_data[object], o->type == OBJ_CAMERA ? "Camera" : "Lamp"); // Light is "Lamp" in the DNA
        if (!bw_ok(data) && o->type == OBJ_LIGHT) data = bw_at(w, e->ob_data[object], "Light");
        write_id_animdata(e, data, data, act, object, XT_DATA, -1);
    }
    if (o->type == OBJ_ARMATURE && o->armature >= 0 && e->ar_addr[o->armature]) { // its bones' rest values (Rigify's ease)
        BwRef data = bw_at(w, e->ar_addr[o->armature], "bArmature");
        if (!bw_has(data, "adt") || !bw_get_ptr(data, "adt", 0)) write_id_animdata(e, data, data, act, object, XT_ARMATURE, -1);
    }
    for (int k = 0; k < o->slot_count && k < TL_MAX_SLOTS; k++) {
        int mi = o->mat_slots[k];
        if (mi < 0 || mi >= s->material_count || !e->ma_addr || !e->ma_addr[mi] || e->ma_anim[mi]) continue;
        bool any = false;
        for (int c = 0; act && c < act->curve_count && !any; c++) {
            int sl;
            any = path_target(s, object, act->curves[c].bone, act->curves[c].channel, act->curves[c].prop, &sl) == XT_MATERIAL && sl == k;
        }
        for (int d = 0; d < s->rig.driver_count && !any; d++) {
            const Driver* dr = &s->rig.drivers[d];
            int sl;
            any = dr->object == object && path_target(s, object, dr->bone, dr->channel, dr->prop, &sl) == XT_MATERIAL && sl == k;
        }
        if (!any) continue;
        e->ma_anim[mi] = true; // the first object that animates a material writes it (Blender keeps one per tree)
        BwRef ma = bw_at(w, e->ma_addr[mi], "Material");
        write_id_animdata(e, ma, bw_deref(ma, "nodetree", "bNodeTree"), act, object, XT_MATERIAL, k);
    }
}

void exp_write_scene_animdata(Exp* e, BwRef sc) {
    BlendWriter* w = &e->w;
    Scene* s = e->s;
    for (int i = 0; i < e->scene_target_count; i++) bw_set_ptr(e->scene_targets[i], "id", 0, sc.addr);
    const Action* act = scene_action_c(s, s->scene_anim_action);
    write_id_animdata(e, sc, sc, act, TL_OWNER_SCENE, XT_SCENE, -1);
    if (e->world) {
        BwRef wo = bw_at(w, e->world, "World");
        write_id_animdata(e, wo, bw_deref(wo, "nodetree", "bNodeTree"), act, TL_OWNER_SCENE, XT_WORLD, -1);
    }
}

// A group of double properties (names, values) for an ID (Tlender's own data in the file); 0 when it cannot be made.
uint64_t exp_double_props(Exp* e, const char* const* names, const double* vals, int n) {
    BlendRef tg = tpl_prop_group(e, false);
    BlendRef proto = blend_ok(tg) ? tpl_prop(tg, "tpl_float") : blend_null();
    if (!blend_ok(tg) || !blend_ok(proto) || n <= 0) return 0;
    BwRef g = bw_clone(&e->w, tg, 0, "IDPropertyData.group", NULL, NULL);
    for (int k = 0; k < n; k++) {
        BwRef ip = bw_clone(&e->w, proto, 0, "IDProperty.next IDProperty.prev", NULL, NULL);
        bw_set_str(ip, "name", names[k]);
        put_double(bw_member(ip, "data"), vals[k]);
        bw_list_append(bw_member(g, "data"), "group", ip);
    }
    bw_set_i(g, "len", n);
    return g.addr;
}
