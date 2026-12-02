// .blend importer: armatures (bones, B-Bones, bone collections, pose), Armature modifiers, bone and object constraints,
// custom properties, actions (F-curves of objects, bones and properties) and drivers.
//
// Rotations Tlender keeps in one form only are resampled every frame: objects rotate in Euler XYZ, bones by quaternion,
// so the keys of other rotation modes (and of animated delta transforms) become linear keys of the evaluated rotation.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nla.h"
#include "anim.h"
#include "animprop.h"
#include "material.h"
#include "nodes.h"
#include "world.h"
#include "blend_import_internal.h"
#include "rig_panel.h"
#include "modifier.h"
#include "modifier_types.h"
#include "rig.h"
#include "rig_euler.h"
#include "shapekey.h"

// Bone.flag, bArmature.flag/drawtype, Object.dtx, bPoseChannel.protectflag (DNA_armature_types.h, DNA_object_types.h)
enum { BONE_SELECTED = 1 << 0, BONE_CONNECTED = 1 << 4, BONE_HIDDEN_P = 1 << 6, BONE_HINGE = 1 << 9,
       BONE_NO_DEFORM = 1 << 12, BONE_DRAWWIRE = 1 << 17, BONE_UNSELECTABLE = 1 << 21, BONE_NO_LOCAL_LOCATION = 1 << 22,
       BONE_RELATIVE_PARENTING = 1 << 23, BONE_ADD_PARENT_END_ROLL = 1 << 24, BONE_NO_SCALE_LEGACY = 1 << 10 };
enum { PCHAN_DRAW_NO_CUSTOM_BONE_SIZE = 1 << 0 }; // bPoseChannel.drawflag
enum { BBONE_ADD_PARENT_END_ROLL = 1 << 0, BBONE_SCALE_EASING = 1 << 1 }; // Bone.bbone_flag
enum { BBONE_HANDLE_SCALE_X = 1 << 0, BBONE_HANDLE_SCALE_Y = 1 << 1, BBONE_HANDLE_SCALE_Z = 1 << 2,
       BBONE_HANDLE_SCALE_EASE = 1 << 3 };
enum { ARM_RESTPOS = 1 << 0, ARM_DRAWAXES = 1 << 2, ARM_DRAWNAMES = 1 << 3, ARM_MIRROR_EDIT = 1 << 9, ARM_NO_CUSTOM = 1 << 10 };
enum { ARM_OCTA = 0, ARM_LINE = 1, ARM_B_BONE = 2 };
enum { OB_DRAW_IN_FRONT = 1 << 6 };
enum { BONE_COLLECTION_VISIBLE = 1 << 0 };
// Constraints (DNA_constraint_types.h)
enum { BCON_CHILDOF = 1, BCON_TRACKTO = 2, BCON_KINEMATIC = 3, BCON_FOLLOWPATH = 4, BCON_ROTLIMIT = 5,
       BCON_LOCLIMIT = 6, BCON_SIZELIMIT = 7, BCON_ROTLIKE = 8, BCON_LOCLIKE = 9, BCON_SIZELIKE = 10, BCON_PYTHON = 11,
       BCON_ACTION = 12, BCON_LOCKTRACK = 13, BCON_DISTLIMIT = 14, BCON_STRETCHTO = 15, BCON_MINMAX = 16,
       BCON_CLAMPTO = 18, BCON_TRANSFORM = 19, BCON_SHRINKWRAP = 20, BCON_DAMPTRACK = 21, BCON_SPLINEIK = 22,
       BCON_TRANSLIKE = 23, BCON_SAMEVOL = 24, BCON_PIVOT = 25, BCON_FOLLOWTRACK = 26, BCON_CAMERASOLVER = 27,
       BCON_OBJECTSOLVER = 28, BCON_TRANSFORM_CACHE = 29, BCON_ARMATURE = 30, BCON_GEOMETRY_ATTRIBUTE = 31 };
enum { CONSTRAINT_OFF = 1 << 9, CONSTRAINT_BBONE_SHAPE = 1 << 10 };
enum { BSPACE_WORLD = 0, BSPACE_LOCAL = 1, BSPACE_POSE = 2, BSPACE_PARLOCAL = 3, BSPACE_CUSTOM = 5, BSPACE_OWNLOCAL = 6 };
enum { IK_TIP = 1 << 0, IK_ROT = 1 << 1, IK_STRETCH = 1 << 4, IK_POS = 1 << 5 };
enum { CHILDOF_SET_INVERSE = 1 << 9 };
// bRotateLikeConstraint.mix_mode (read from Blender: the legacy Offset is 1)
enum { ROTLIKE_MIX_REPLACE = 0, ROTLIKE_MIX_OFFSET = 1, ROTLIKE_MIX_ADD = 2, ROTLIKE_MIX_BEFORE = 3, ROTLIKE_MIX_AFTER = 4 };
enum { SIZELIKE_OFFSET = 1 << 3, SIZELIKE_MULTIPLY = 1 << 4, SIZELIKE_UNIFORM = 1 << 5 };
enum { LIMIT_TRANSFORM = 1 << 1 }; // bLoc/Rot/SizeLimitConstraint.flag2: Affect Transform (measured in 5.3)
enum { TRANSLIKE_REMOVE_TARGET_SHEAR = 1 << 0, LIMIT_ROT_LEGACY = 1 << 3 }; // bTransLikeConstraint.flag, bRotLimitConstraint.flag (measured in 5.3)
enum { LIMITDIST_USESOFT = 1 << 0 };
enum { ARMCON_QUATERNION = 1 << 0, ARMCON_ENVELOPE = 1 << 1, ARMCON_CUR_LOCATION = 1 << 2 };
// bActionConstraint.mix_mode and .flag
enum { ACTCON_MIX_AFTER_FULL = 0, ACTCON_MIX_AFTER = 1, ACTCON_MIX_BEFORE = 2, ACTCON_MIX_BEFORE_FULL = 3,
       ACTCON_MIX_AFTER_SPLIT = 4, ACTCON_MIX_BEFORE_SPLIT = 5 };
enum { ACTCON_BONE_USE_OBJECT_ACTION = 1 << 0, ACTCON_USE_EVAL_TIME = 1 << 1 };
// Modifiers
enum { BMOD_ARMATURE = 8, BMOD_WEIGHTED_NORMAL = 54, BMOD_NODES = 57 };
enum { BMOD_MODE_REALTIME = 1 << 0 };
enum { ARM_DEF_VGROUP = 1 << 0, ARM_DEF_ENVELOPE = 1 << 1, ARM_DEF_QUATERNION = 1 << 2 };
// F-curves (DNA_anim_types.h, DNA_curve_types.h)
enum { FCURVE_PROTECTED = 1 << 3, FCURVE_MUTED = 1 << 4 };
enum { HD_FREE = 0, HD_AUTO = 1, HD_VECT = 2, HD_ALIGN = 3, HD_AUTO_ANIM = 4, HD_ALIGN_DOUBLESIDE = 5 };
enum { BEZT_KEYTYPE_KEYFRAME = 0, BEZT_KEYTYPE_EXTREME = 1, BEZT_KEYTYPE_BREAKDOWN = 2, BEZT_KEYTYPE_JITTER = 3,
       BEZT_KEYTYPE_MOVEHOLD = 4, BEZT_KEYTYPE_GENERATED = 5 };
enum { FMOD_GENERATOR = 1, FMOD_FN_GENERATOR = 2, FMOD_ENVELOPE = 3, FMOD_CYCLES = 4, FMOD_NOISE = 5, FMOD_LIMITS = 8,
       FMOD_STEPPED = 9 };
enum { FMOD_FLAG_MUTED = 1 << 3, FMOD_FLAG_RANGERESTRICT = 1 << 4, FMOD_FLAG_USEINFLUENCE = 1 << 5 };
enum { FCM_EXTRAPOLATE_NONE = 0, FCM_EXTRAPOLATE_CYCLIC, FCM_EXTRAPOLATE_CYCLIC_OFFSET, FCM_EXTRAPOLATE_MIRROR };
enum { ACT_FRAME_RANGE = 1 << 12, ACT_CYCLIC = 1 << 13 };
// Drivers
enum { BDRIVER_AVERAGE = 0, BDRIVER_PYTHON = 1, BDRIVER_SUM = 2, BDRIVER_MIN = 3, BDRIVER_MAX = 4 };
enum { BDVAR_SINGLE_PROP = 0, BDVAR_ROT_DIFF = 1, BDVAR_LOC_DIFF = 2, BDVAR_TRANSFORM = 3, BDVAR_CONTEXT_PROP = 4 };
enum { DRIVER_FLAG_INVALID = 1 << 0, DRIVER_FLAG_USE_SELF = 1 << 6 };
enum { DTAR_CONTEXT_PROPERTY_ACTIVE_SCENE = 0, DTAR_CONTEXT_PROPERTY_ACTIVE_VIEW_LAYER = 1 };
enum { DTAR_FLAG_LOCALSPACE = 1 << 2, DTAR_FLAG_LOCAL_CONSTS = 1 << 3 };
enum { DTAR_ROTMODE_AUTO = 0, DTAR_ROTMODE_QUATERNION = 7, DTAR_ROTMODE_SWING_TWIST_X = 8,
       DTAR_ROTMODE_SWING_TWIST_Y = 9 };

// ---------------------------------------------------------------------------
// Paths of animated properties
// ---------------------------------------------------------------------------

typedef enum PathKind {
    PK_NONE = 0, PK_LOC, PK_ROT_EULER, PK_ROT_QUAT, PK_ROT_AXIS, PK_SCALE, PK_DLOC, PK_DROT_EULER, PK_DROT_QUAT,
    PK_DSCALE, PK_PROP, PK_CON_INFL, PK_CON_WEIGHT, PK_CON_POLE, PK_BBONE,
    PK_SHAPE, PK_EVAL_TIME, // a shape key's value (key_blocks["name"].value) and the Key's evaluation time
    PK_ANIMPROP,            // any other animatable property (animprop.h): name holds Tlender's path
    PK_BONE_PROP,           // a bone's typed property (rig.h: rig_prop_resolve): name ("hide")
    PK_CON_PROP,            // a constraint's property other than its influence (rig.h): name, sub ("head_tail", "mute")
    PK_SHAPE_RANGE          // a shape key's slider_min / slider_max: name, sub
} PathKind;

// The kind's Blender name, for BlendImport.lost
static const char* path_kind_name(int k) {
    static const char* const n[] = { "?", "location", "rotation_euler", "rotation_quaternion", "rotation_axis_angle", "scale",
                                     "delta_location", "delta_rotation_euler", "delta_rotation_quaternion", "delta_scale",
                                     "propriedade", "influence", "targets.weight", "pole_angle", "bbone", "key_blocks.value",
                                     "eval_time", "animprop", "bone", "constraint", "slider" };
    return k >= 0 && k < (int)(sizeof n / sizeof n[0]) ? n[k] : "?";
}

typedef struct PathRef {
    char bone[TL_BONE_NAME_LEN]; // "" = the object
    int kind;                    // PathKind
    int index;                   // array index (and the target index of a constraint weight)
    char name[TL_CURVE_PROP_LEN + 32]; // property, constraint or B-Bone property name
    char sub[48];                // PK_CON_PROP, PK_SHAPE_RANGE: the property of the constraint or shape key
} PathRef;

// A quoted name with Blender's escapes (\" and \\) at p (just after the opening quote); returns the char after the
// closing quote, NULL when malformed.
static const char* quoted(const char* p, char* out, size_t cap) {
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return *p == '"' ? p + 1 : NULL;
}

// The shape keys (Key) of an object's mesh, or a null ref.
static BlendRef mesh_key(BlendRef ob) {
    BlendRef d = blend_deref(ob, "data");
    return blend_is(d, "Mesh") ? blend_deref(d, "key") : blend_null();
}

static bool parse_path(const char* path, int index, PathRef* r) {
    memset(r, 0, sizeof *r);
    r->index = index;
    const char* p = path;
    if (strncmp(p, "key_blocks[\"", 12) == 0) { // the Key's paths (its own animation data)
        p = quoted(p + 12, r->name, sizeof r->name);
        if (p && (strcmp(p, "].slider_min") == 0 || strcmp(p, "].slider_max") == 0)) {
            snprintf(r->sub, sizeof r->sub, "%s", p + 2);
            r->kind = PK_SHAPE_RANGE;
            return true;
        }
        if (!p || strcmp(p, "].value") != 0) return false;
        r->kind = PK_SHAPE;
        return true;
    }
    if (strcmp(p, "eval_time") == 0) {
        r->kind = PK_EVAL_TIME;
        return true;
    }
    if (strncmp(p, "pose.bones[\"", 12) == 0) {
        p = quoted(p + 12, r->bone, sizeof r->bone);
        if (!p || *p != ']') return false;
        p++;
        if (*p == '.') p++;
    }
    if (p[0] == '[' && p[1] == '"') { // custom property
        p = quoted(p + 2, r->name, sizeof r->name);
        if (!p || *p != ']' || p[1]) return false;
        r->kind = PK_PROP;
        return true;
    }
    if (strncmp(p, "constraints[\"", 13) == 0) {
        p = quoted(p + 13, r->name, sizeof r->name);
        if (!p || *p != ']') return false;
        if (strcmp(p, "].influence") == 0) {
            r->kind = PK_CON_INFL;
            return true;
        }
        if (strcmp(p, "].pole_angle") == 0) { // Auto-Rig Pro turns its IK poles by a driver (tlender-reports 7 and 13)
            r->kind = PK_CON_POLE;
            return true;
        }
        int j = 0;
        if (sscanf(p, "].targets[%d].weight", &j) == 1 && strstr(p, "].weight") && !strstr(p, "].weight")[8]) {
            r->kind = PK_CON_WEIGHT;
            r->index = j;
            return true;
        }
        if (p[0] == ']' && p[1] == '.' && strlen(p + 2) < sizeof r->sub && !strpbrk(p + 2, ".[")) { // head_tail, mute...
            snprintf(r->sub, sizeof r->sub, "%s", p + 2);
            r->kind = PK_CON_PROP;
            return true;
        }
        return false;
    }
    if (r->bone[0] && strcmp(p, "hide") == 0) { // Blender 5.0+'s pose bone visibility
        snprintf(r->name, sizeof r->name, "%s", p);
        r->kind = PK_BONE_PROP;
        return true;
    }
    static const struct { const char* name; int kind; bool bone_only; } t[] = {
        { "location", PK_LOC, false }, { "rotation_euler", PK_ROT_EULER, false },
        { "rotation_quaternion", PK_ROT_QUAT, false }, { "rotation_axis_angle", PK_ROT_AXIS, false },
        { "scale", PK_SCALE, false }, { "delta_location", PK_DLOC, false },
        { "delta_rotation_euler", PK_DROT_EULER, false }, { "delta_rotation_quaternion", PK_DROT_QUAT, false },
        { "delta_scale", PK_DSCALE, false },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (strcmp(p, t[i].name) == 0) {
            if (r->bone[0] && t[i].kind >= PK_DLOC) return false; // bones have no deltas
            r->kind = t[i].kind;
            return true;
        }
    if (r->bone[0] && strncmp(p, "bbone_", 6) == 0) {
        if (strcmp(p, "bbone_scalein") == 0 || strcmp(p, "bbone_scaleout") == 0)
            snprintf(r->name, sizeof r->name, "%s[%d]", p, index);
        else
            snprintf(r->name, sizeof r->name, "%s", p);
        if (bbone_prop_index(r->name) < 0) return false;
        r->kind = PK_BBONE;
        return true;
    }
    return false;
}

// Index of a constraint by (Blender) name on a Tlender bone, or on an object's stack; -1.
static int bone_con_index(const Bone* b, const char* name) {
    for (int i = 0; i < b->con_count; i++)
        if (strncmp(b->cons[i].name, name, sizeof b->cons[i].name - 1) == 0) return i;
    return -1;
}

static int object_con_slot(const Scene* s, int object, const char* name) {
    int idx[TL_BONE_MAX_CONSTRAINTS + 1];
    int n = rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS + 1);
    for (int i = 0; i < n; i++)
        if (strncmp(s->rig.ocons[idx[i]].c.name, name, sizeof s->rig.ocons[idx[i]].c.name - 1) == 0) return i;
    return -1;
}

// The armature of the object a path is on; NULL when it has none (or there is no object: a library action read before
// the scene has one, Mario_LINKED.blend)
static const Armature* path_armature(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    return o->type == OBJ_ARMATURE ? object_armature_c(s, o) : NULL;
}

// The Tlender channel of a path on an object (Euler XYZ rotation) or a bone (quaternion); false for the kinds that
// need resampling or have no place.
static bool path_channel(const Scene* s, int object, const PathRef* r, int* channel, char* prop, size_t prop_cap) {
    prop[0] = '\0';
    int i = r->index;
    switch (r->kind) {
    case PK_LOC: if (i < 0 || i > 2) return false; *channel = CH_LOC_X + i; return true;
    case PK_SCALE: if (i < 0 || i > 2) return false; *channel = CH_SCALE_X + i; return true;
    case PK_ROT_EULER:
        if (i < 0 || i > 2) return false;
        if (r->bone[0]) { // an Euler bone's channel (rig.h: written through its quaternion)
            const Armature* a = path_armature(s, object);
            int b = a ? armature_find_bone(a, r->bone) : -1;
            if (b < 0 || a->bones[b].rot_order <= 0) return false;
            *channel = CH_PROP;
            snprintf(prop, prop_cap, "rotation_euler[%d]", i);
            return true;
        }
        *channel = CH_ROT_X + i;
        return true;
    case PK_BONE_PROP:
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "%s", r->name);
        return true;
    case PK_SHAPE_RANGE: {
        char en[TL_SHAPEKEY_NAME_LEN * 2 + 4];
        if (strlen(r->name) >= TL_SHAPEKEY_NAME_LEN) return false;
        animprop_escape_name(r->name, en, (int)sizeof en);
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "key_blocks[\"%s\"].%s", en, r->sub);
        return true;
    }
    case PK_CON_PROP: {
        const BoneConstraint* c = NULL;
        int k = -1;
        if (r->bone[0]) {
            const Armature* a = path_armature(s, object);
            int b = a ? armature_find_bone(a, r->bone) : -1;
            if (b >= 0 && (k = bone_con_index(&a->bones[b], r->name)) >= 0) c = &a->bones[b].cons[k];
        } else {
            int idx[TL_BONE_MAX_CONSTRAINTS + 1];
            int n = rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS + 1);
            if ((k = object_con_slot(s, object, r->name)) >= 0 && k < n) c = &s->rig.ocons[idx[k]].c;
        }
        if (!c) return false;
        *channel = CH_PROP;
        if (strcmp(r->sub, "influence") == 0) snprintf(prop, prop_cap, "con%d", k);
        else if (strcmp(r->sub, "pole_angle") == 0 && c->type == CON_IK) snprintf(prop, prop_cap, "con%d.pole", k);
        else if (rig_con_prop_known(c->type, r->sub)) snprintf(prop, prop_cap, "con%d.%s", k, r->sub);
        else return false;
        return true;
    }
    case PK_ROT_QUAT:
        if (!r->bone[0] || i < 0 || i > 3) return false;
        *channel = i == 0 ? CH_ROT_W : CH_ROT_X + i - 1;
        return true;
    case PK_PROP:
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "%.*s", TL_CURVE_PROP_LEN - 1, r->name);
        return true;
    case PK_BBONE:
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "%s", r->name);
        return true;
    case PK_SHAPE:
        if (strlen(r->name) >= TL_SHAPEKEY_NAME_LEN) return false;
        *channel = CH_PROP;
        shapekey_value_path(r->name, prop, (int)prop_cap);
        return true;
    case PK_EVAL_TIME:
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "%s", SHAPEKEY_EVAL_TIME_PATH);
        return true;
    case PK_ANIMPROP:
        *channel = CH_PROP;
        snprintf(prop, prop_cap, "%s", r->name);
        return true;
    case PK_CON_INFL:
    case PK_CON_WEIGHT:
    case PK_CON_POLE: {
        int k = -1;
        if (r->bone[0]) {
            const Armature* a = path_armature(s, object);
            int b = a ? armature_find_bone(a, r->bone) : -1;
            if (b >= 0) k = bone_con_index(&a->bones[b], r->name);
        } else {
            k = object_con_slot(s, object, r->name);
        }
        if (k < 0) return false;
        *channel = CH_PROP;
        if (r->kind == PK_CON_INFL) snprintf(prop, prop_cap, "con%d", k);
        else if (r->kind == PK_CON_POLE) snprintf(prop, prop_cap, "con%d.pole", k);
        else snprintf(prop, prop_cap, "con%d.w%d", k, r->index);
        return true;
    }
    default: return false;
    }
}

// ---------------------------------------------------------------------------
// Animatable properties (animprop.h)
// ---------------------------------------------------------------------------

// The Tlender input of a Blender socket (identifier, name) of a node type, -1
static int tl_input_of(int type, const char* ident, const char* name) {
    const NodeDef* d = node_def(type);
    if (!d) return -1;
    for (int k = 0; k < d->nin; k++) {
        if (strcmp(socket_ident(&d->in[k]), ident) == 0) return k;
        if (type == NODE_MIX && strcmp(d->in[k].name, "Factor") == 0 && strcmp(ident, "Factor_Float") == 0) return k;
    }
    for (int k = 0; k < d->nin; k++)
        if (strcmp(d->in[k].name, name) == 0) return k;
    return -1;
}

// The trees of a node path's prefix: the file's tree as the importer read it and the Tlender tree made from it
static bool prefix_trees(Ctx* c, int owner, const char* path, const BlendNodeTree** bt, const NodeTree** tt, size_t* plen) {
    if (owner == TL_OWNER_SCENE && strncmp(path, "world.node_tree.", 16) == 0) {
        *bt = &c->world_tree;
        *tt = c->s->world.tree;
        *plen = 16;
        return *tt != NULL;
    }
    if (owner < 0 || owner >= c->s->object_count || strncmp(path, "material_slots[", 15) != 0) return false;
    char* end = NULL;
    long k = strtol(path + 15, &end, 10);
    if (!end || strncmp(end, "].material.node_tree.", 21) != 0) return false;
    const Object* o = &c->s->objects[owner];
    int mi = k >= 0 && k < o->slot_count && k < TL_MAX_SLOTS ? o->mat_slots[k] : -1;
    if (mi < 0 || mi >= c->s->material_count) return false;
    for (int i = 0; i < c->imp->material_count; i++)
        if (c->imp->materials[i].tl_material == mi) {
            *bt = &c->imp->materials[i].tree;
            *tt = c->s->materials[mi].tree;
            *plen = (size_t)(end + 21 - path);
            return *tt != NULL;
        }
    return false;
}

// A Blender path seen from the owner (an object or TL_OWNER_SCENE) and its array index as the path of a Tlender
// animatable property: node inputs by their identifier and the node's Tlender name. False when Tlender has no such
// property.
static bool tl_prop_path(Ctx* c, int owner, const char* path, int index, char* out, size_t cap, AnimPropRef* ref) {
    char conv[TL_CURVE_PROP_LEN + 64];
    const BlendNodeTree* bt = NULL;
    const NodeTree* tt = NULL;
    size_t plen = 0;
    if (prefix_trees(c, owner, path, &bt, &tt, &plen) && strncmp(path + plen, "nodes[\"", 7) == 0) {
        char bname[96];
        const char* p = quoted(path + plen + 7, bname, sizeof bname);
        if (!p || strncmp(p, "].inputs[", 9) != 0) return false;
        p += 9;
        int bn = -1;
        for (int i = 0; i < bt->node_count && bn < 0; i++)
            if (strcmp(bt->nodes[i].name, bname) == 0) bn = i;
        if (bn < 0 || bt->nodes[bn].tl_node < 0 || bt->nodes[bn].tl_node >= tt->node_count) return false;
        const BlendNode* n = &bt->nodes[bn];
        const BlendSocket* bs = NULL;
        if (*p == '"') {
            char sname[96];
            p = quoted(p + 1, sname, sizeof sname);
            for (int k = 0; p && k < n->input_count && !bs; k++) {
                const BlendSocket* so = &bt->sockets[n->first_input + k];
                if (!strcmp(so->identifier, sname) || !strcmp(so->name, sname)) bs = so;
            }
            if (!p || *p != ']') return false;
            p++;
        } else {
            char* end = NULL;
            long k = strtol(p, &end, 10);
            if (!end || *end != ']' || k < 0 || k >= n->input_count) return false;
            bs = &bt->sockets[n->first_input + k];
            p = end + 1;
        }
        if (!bs || strcmp(p, ".default_value") != 0) return false;
        int tn = n->tl_node;
        int ts = tl_input_of(tt->nodes[tn].type, bs->identifier, bs->name);
        const NodeDef* d = node_def(tt->nodes[tn].type);
        if (ts < 0 || !d) return false;
        char tname[96], en[200], ei[200];
        nodetree_node_name(tt, tn, tname, sizeof tname);
        animprop_escape_name(tname, en, (int)sizeof en);
        animprop_escape_name(socket_ident(&d->in[ts]), ei, (int)sizeof ei);
        snprintf(conv, sizeof conv, "%.*snodes[\"%s\"].inputs[\"%s\"].default_value", (int)plen, path, en, ei);
        path = conv;
    }
    char full[TL_CURVE_PROP_LEN + 80];
    snprintf(full, sizeof full, "%s[%d]", path, index);
    if (strlen(full) < cap && strlen(full) < TL_CURVE_PROP_LEN && animprop_resolve(c->s, owner, full, ref)) {
        snprintf(out, cap, "%s", full);
        return true;
    }
    if (index != 0 || strlen(path) >= cap || strlen(path) >= TL_CURVE_PROP_LEN || !animprop_resolve(c->s, owner, path, ref))
        return false;
    snprintf(out, cap, "%s", path);
    return true;
}

// A Blender path to an input of an expanded group node ("nodes[\"Group.002\"].inputs[38].default_value"): the paths of
// the converted inputs that took its value (BlendFan), each a Tlender animatable property; at most max. 0 for any other
// path (tl_prop_path handles those).
#define TL_PROP_FANS 16
static int tl_prop_fans(Ctx* c, int owner, const char* path, int index, char out[][TL_CURVE_PROP_LEN], BlendFan* info, int max) {
    const BlendNodeTree* bt = NULL;
    const NodeTree* tt = NULL;
    size_t plen = 0;
    if (!prefix_trees(c, owner, path, &bt, &tt, &plen) || strncmp(path + plen, "nodes[\"", 7) != 0 || !bt->fan_count) return 0;
    char bname[96];
    const char* p = quoted(path + plen + 7, bname, sizeof bname);
    if (!p || strncmp(p, "].inputs[", 9) != 0) return 0;
    p += 9;
    int bn = -1;
    for (int i = 0; i < bt->node_count && bn < 0; i++)
        if (strcmp(bt->nodes[i].name, bname) == 0) bn = i;
    if (bn < 0) return 0;
    const BlendNode* n = &bt->nodes[bn];
    int sock = -1;
    if (*p == '"') {
        char sname[96];
        p = quoted(p + 1, sname, sizeof sname);
        for (int k = 0; p && k < n->input_count && sock < 0; k++) {
            const BlendSocket* so = &bt->sockets[n->first_input + k];
            if (!strcmp(so->identifier, sname) || !strcmp(so->name, sname)) sock = n->first_input + k;
        }
        if (!p || *p != ']') return 0;
        p++;
    } else {
        char* end = NULL;
        long k = strtol(p, &end, 10);
        if (!end || *end != ']' || k < 0 || k >= n->input_count) return 0;
        sock = n->first_input + (int)k;
        p = end + 1;
    }
    if (sock < 0 || strcmp(p, ".default_value") != 0) return 0;
    int count = 0;
    for (int f = 0; f < bt->fan_count && count < max; f++) {
        const BlendFan* fan = &bt->fans[f];
        if (fan->socket != sock || fan->tl_node < 0 || fan->tl_node >= tt->node_count) continue;
        const NodeDef* d = node_def(tt->nodes[fan->tl_node].type);
        if (!d || fan->tl_input < 0 || fan->tl_input >= d->nin) continue;
        char tname[96], en[200], ei[200], full[TL_CURVE_PROP_LEN + 300];
        nodetree_node_name(tt, fan->tl_node, tname, sizeof tname);
        animprop_escape_name(tname, en, (int)sizeof en);
        animprop_escape_name(socket_ident(&d->in[fan->tl_input]), ei, (int)sizeof ei);
        for (int e = 0; e < (fan->spread ? 3 : 1) && count < max; e++) {
            AnimPropRef ref;
            snprintf(full, sizeof full, "%.*snodes[\"%s\"].inputs[\"%s\"].default_value", (int)plen, path, en, ei);
            size_t len = strlen(full);
            if (d->in[fan->tl_input].type != SOCK_FLOAT) snprintf(full + len, sizeof full - len, "[%d]", fan->spread ? e : index);
            if (strlen(full) < TL_CURVE_PROP_LEN && animprop_resolve(c->s, owner, full, &ref)) {
                info[count] = *fan;
                snprintf(out[count++], TL_CURVE_PROP_LEN, "%s", full);
            }
        }
    }
    return count;
}

// Keys of an enum hold Blender's values in the file: Tlender's in the curve
static void enum_keys_from_blender(const AnimPropRef* r, FCurve* fc) {
    if (r->kind != APK_ENUM || !r->enum_bl) return;
    for (int k = 0; k < fc->count; k++)
        fc->keys[k].value = fc->keys[k].ly = fc->keys[k].ry = animprop_enum_from_blender(r, fc->keys[k].value);
}

// ---------------------------------------------------------------------------
// F-curves
// ---------------------------------------------------------------------------

// BezTriple.ipo: constant, linear, Bezier, then the easings in alphabetical order (BEZT_IPO_BACK 3 .. BEZT_IPO_SINE 12)
static uint8_t map_interp(int ipo) {
    static const uint8_t easings[10] = { INTERP_BACK, INTERP_BOUNCE, INTERP_CIRC, INTERP_CUBIC, INTERP_ELASTIC,
                                         INTERP_EXPO, INTERP_QUAD, INTERP_QUART, INTERP_QUINT, INTERP_SINE };
    if (ipo == BIPO_CONST) return INTERP_CONSTANT;
    if (ipo == BIPO_LIN) return INTERP_LINEAR;
    return ipo >= 3 && ipo <= 12 ? easings[ipo - 3] : INTERP_BEZIER;
}

static uint8_t map_handle(int h) {
    switch (h) {
    case HD_FREE: return HANDLE_FREE;
    case HD_AUTO: return HANDLE_AUTO;
    case HD_VECT: return HANDLE_VECTOR;
    case HD_ALIGN: case HD_ALIGN_DOUBLESIDE: return HANDLE_ALIGNED;
    default: return HANDLE_AUTO_CLAMPED;
    }
}

static uint8_t map_key_type(int t) {
    switch (t) {
    case BEZT_KEYTYPE_EXTREME: return KEYTYPE_EXTREME;
    case BEZT_KEYTYPE_BREAKDOWN: return KEYTYPE_BREAKDOWN;
    case BEZT_KEYTYPE_JITTER: return KEYTYPE_JITTER;
    case BEZT_KEYTYPE_MOVEHOLD: return KEYTYPE_MOVING_HOLD;
    case BEZT_KEYTYPE_GENERATED: return KEYTYPE_GENERATED;
    default: return KEYTYPE_KEYFRAME;
    }
}

static uint8_t map_cycle(int mode, uint8_t fallback) {
    switch (mode) {
    case FCM_EXTRAPOLATE_CYCLIC: return EXTRAP_CYCLE;
    case FCM_EXTRAPOLATE_CYCLIC_OFFSET: return EXTRAP_CYCLE_OFFSET;
    case FCM_EXTRAPOLATE_MIRROR: return EXTRAP_PINGPONG;
    default: return fallback;
    }
}

// A Blender F-curve's keys, extrapolation and modifiers into out (initialized here). driver: a driver's curve (its
// default Generator is the identity, not a loss). False without keys.
static bool read_fcurve(Ctx* c, BlendRef fc, FCurve* out, Driver* driver) {
    fcurve_init(out, "", CH_LOC_X, NULL);
    BlendImport* imp = c->imp;
    int n = blend_int(fc, "totvert", 0);
    if (n < 0 || n > 10000000) n = 0;
    if (n) {
        out->keys = bi_calloc((size_t)n, sizeof *out->keys);
        out->cap = n;
    }
    const BlendStruct* bst = blend_struct_by_name(c->f, "BezTriple");
    size_t avail = 0;
    const uint8_t* bz = blend_ptr_data(fc, "bezt", &avail);
    if (bz && bst && (size_t)bst->size * (size_t)n <= avail) {
        for (int k = 0; k < n; k++) {
            BlendRef b = { c->f, bst, bz + (size_t)bst->size * (size_t)k, fc.block };
            float vec[9];
            if (blend_floats(b, "vec", vec, 9) < 9) break;
            BezKey* key = &out->keys[out->count++];
            key->lx = vec[0];
            key->ly = vec[1];
            key->frame = vec[3];
            key->value = vec[4];
            key->rx = vec[6];
            key->ry = vec[7];
            key->interp = map_interp(blend_int(b, "ipo", BIPO_BEZ));
            key->easing = (uint8_t)(blend_int(b, "easing", 0) & 3);
            key->hl = map_handle(blend_int(b, "h1", HD_AUTO_ANIM));
            key->hr = map_handle(blend_int(b, "h2", HD_AUTO_ANIM));
            key->type = map_key_type(blend_int(b, "hide", 0)); // BEZKEYTYPE: the key type lives in "hide"
            key->back = blend_float(b, "back", 1.70158f);
            key->amplitude = blend_float(b, "amplitude", 0.8f);
            key->period = blend_float(b, "period", 4.1f);
        }
    } else if (blend_ptr(fc, "fpt", 0)) { // baked samples
        const BlendStruct* pst = blend_struct_by_name(c->f, "FPoint");
        const uint8_t* fp = blend_ptr_data(fc, "fpt", &avail);
        for (int k = 0; pst && fp && k < n && (size_t)pst->size * (size_t)(k + 1) <= avail; k++) {
            BlendRef pr = { c->f, pst, fp + (size_t)pst->size * (size_t)k, fc.block };
            float v[2];
            if (blend_floats(pr, "vec", v, 2) < 2) break;
            BezKey* key = &out->keys[out->count++];
            key->frame = key->lx = key->rx = v[0];
            key->value = key->ly = key->ry = v[1];
            key->interp = INTERP_LINEAR;
            key->back = 1.70158f;
            key->amplitude = 0.8f;
            key->period = 4.1f;
        }
    }
    for (int k = 1; k < out->count; k++) // Blender keeps them sorted; drop what isn't
        if (out->keys[k].frame < out->keys[k - 1].frame) {
            out->count = k;
            break;
        }
    out->pre = out->post = blend_int(fc, "extend", 0) == 1 ? EXTRAP_LINEAR : EXTRAP_CONSTANT;
    int flag = blend_int(fc, "flag", 0);
    out->mute = (flag & FCURVE_MUTED) != 0;
    out->lock = (flag & FCURVE_PROTECTED) != 0;
    int index = 0;
    for (BlendRef m = blend_list_first(fc, "modifiers"); blend_ok(m); m = blend_list_next(m), index++) {
        int type = blend_int(m, "type", 0), mflag = blend_int(m, "flag", 0);
        if (mflag & FMOD_FLAG_MUTED) continue;
        bool partial = (mflag & (FMOD_FLAG_RANGERESTRICT | FMOD_FLAG_USEINFLUENCE)) != 0;
        BlendRef d = blend_deref(m, "data");
        if (type == FMOD_CYCLES) {
            out->pre = map_cycle(blend_int(d, "before_mode", 1), out->pre);
            out->post = map_cycle(blend_int(d, "after_mode", 1), out->post);
            if (partial || index > 0 || blend_int(d, "before_cycles", 0) || blend_int(d, "after_cycles", 0))
                imp->approx_fmodifiers++;
        } else if (type == FMOD_NOISE) {
            out->noise_strength = blend_float(d, "strength", 1.0f);
            out->noise_scale = blend_float(d, "size", 1.0f);
            out->noise_phase = blend_float(d, "phase", 1.0f);
            imp->approx_fmodifiers++; // Tlender's noise has its own pattern
        } else if (driver && type != FMOD_CYCLES && type != FMOD_NOISE && !(type == FMOD_GENERATOR && index == 0 && !partial)) {
            // the rest of a driver's stack (rig.h: DriverFMod), in order
            if (driver->fmod_count >= TL_DRIVER_FMODS) {
                imp->ignored_fmodifiers++;
                continue;
            }
            DriverFMod* dm = &driver->fmod[driver->fmod_count];
            memset(dm, 0, sizeof *dm);
            dm->use_range = (mflag & FMOD_FLAG_RANGERESTRICT) != 0;
            dm->use_influence = (mflag & FMOD_FLAG_USEINFLUENCE) != 0;
            dm->influence = blend_float(m, "influence", 1.0f);
            dm->range[0] = blend_float(m, "sfra", 0.0f);
            dm->range[1] = blend_float(m, "efra", 0.0f);
            dm->range[2] = blend_float(m, "blendin", 0.0f);
            dm->range[3] = blend_float(m, "blendout", 0.0f);
            bool ok = true;
            if (type == FMOD_GENERATOR) {
                int order = blend_int(d, "poly_order", 1), mode = blend_int(d, "mode", 0);
                size_t avail = 0;
                const float* co = (const float*)blend_ptr_data(d, "coefficients", &avail);
                int need = mode == 1 ? 2 * order : order + 1;
                ok = order >= 1 && need <= 8 && co && avail >= sizeof(float) * (size_t)need;
                if (ok) {
                    dm->type = DFM_GENERATOR;
                    dm->order = (uint8_t)order;
                    dm->mode = (uint8_t)(mode == 1);
                    dm->additive = (blend_int(d, "flag", 0) & 1) != 0;
                    memcpy(dm->p, co, sizeof(float) * (size_t)need);
                }
            } else if (type == FMOD_FN_GENERATOR) {
                dm->type = DFM_FN_GENERATOR;
                dm->p[0] = blend_float(d, "amplitude", 1.0f);
                dm->p[1] = blend_float(d, "phase_multiplier", 1.0f);
                dm->p[2] = blend_float(d, "phase_offset", 0.0f);
                dm->p[3] = blend_float(d, "value_offset", 0.0f);
                dm->mode = (uint8_t)blend_int(d, "type", 0);
                dm->additive = (blend_int(d, "flag", 0) & 1) != 0;
            } else if (type == FMOD_LIMITS) {
                dm->type = DFM_LIMITS;
                BlendRef rect = blend_member(d, "rect");
                dm->p[0] = blend_float(rect, "xmin", 0.0f);
                dm->p[1] = blend_float(rect, "xmax", 0.0f);
                dm->p[2] = blend_float(rect, "ymin", 0.0f);
                dm->p[3] = blend_float(rect, "ymax", 0.0f);
                dm->use = (uint8_t)(blend_int(d, "flag", 0) & 15);
            } else if (type == FMOD_STEPPED) {
                dm->type = DFM_STEPPED;
                dm->p[0] = blend_float(d, "step_size", 2.0f);
                dm->p[1] = blend_float(d, "offset", 0.0f);
                dm->p[2] = blend_float(d, "start_frame", 0.0f);
                dm->p[3] = blend_float(d, "end_frame", 0.0f);
                dm->use = (uint8_t)(blend_int(d, "flag", 0) & 3);
            } else if (type == FMOD_ENVELOPE) {
                dm->type = DFM_ENVELOPE;
                dm->p[0] = blend_float(d, "midval", 0.0f);
                dm->p[1] = blend_float(d, "min", -1.0f);
                dm->p[2] = blend_float(d, "max", 1.0f);
                int nv = blend_int(d, "totvert", 0);
                const BlendStruct* est = blend_struct_by_name(c->f, "FCM_EnvelopeData");
                size_t avail = 0;
                const uint8_t* ed = blend_ptr_data(d, "data", &avail);
                ok = nv <= TL_DRIVER_ENV_MAX && (nv == 0 || (est && ed && (size_t)est->size * (size_t)nv <= avail));
                for (int k = 0; ok && k < nv; k++) {
                    BlendRef e = { c->f, est, ed + (size_t)est->size * (size_t)k, d.block };
                    dm->env[k][0] = blend_float(e, "time", 0.0f);
                    dm->env[k][1] = blend_float(e, "min", -1.0f);
                    dm->env[k][2] = blend_float(e, "max", 1.0f);
                }
                if (ok) dm->env_count = (uint8_t)nv;
            } else {
                ok = false;
            }
            if (ok) driver->fmod_count++;
            else imp->ignored_fmodifiers++;
        } else if (type == FMOD_GENERATOR && driver && !driver->gen_order && !partial) {
            // FMod_Generator: the polynomial (Rigify's switches: 1 - x); the identity a new driver gets is left out
            int order = blend_int(d, "poly_order", 1), mode = blend_int(d, "mode", 0), gflag = blend_int(d, "flag", 0);
            size_t avail = 0;
            const float* co = (const float*)blend_ptr_data(d, "coefficients", &avail);
            int need = mode == 1 ? 2 * order : order + 1;
            if (order < 1 || order > TL_DRIVER_GEN_MAX || !co || avail < sizeof(float) * (size_t)need) {
                imp->ignored_fmodifiers++;
                continue;
            }
            bool identity = mode == 0 && order == 1 && co[0] == 0.0f && co[1] == 1.0f && !(gflag & 1);
            if (!identity) {
                driver->gen_order = (uint8_t)order;
                driver->gen_factorised = mode == 1;
                driver->gen_additive = (gflag & 1) != 0; // FCM_GENERATOR_ADDITIVE
                memcpy(driver->gen_coef, co, sizeof(float) * (size_t)need);
            }
        } else {
            imp->ignored_fmodifiers++;
        }
    }
    return out->count > 0;
}

static void key_defaults(BezKey* k, float frame, float value) {
    memset(k, 0, sizeof *k);
    k->frame = k->lx = k->rx = frame;
    k->value = k->ly = k->ry = value;
    k->interp = INTERP_LINEAR;
    k->back = 1.70158f;
    k->amplitude = 0.8f;
    k->period = 4.1f;
}

// A curve of an action from converted keys (moved in); value scale and offset applied to keys and handles.
static void put_curve(Action* a, const char* bone, int channel, const char* prop, FCurve* src, float mul, float add) {
    FCurve* dst = action_ensure_curve(a, bone, channel, prop);
    if (!dst) {
        fcurve_free(src);
        return;
    }
    char b[TL_CURVE_BONE_LEN], p[TL_CURVE_PROP_LEN];
    memcpy(b, dst->bone, sizeof b);
    memcpy(p, dst->prop, sizeof p);
    fcurve_free(dst);
    *dst = *src;
    memcpy(dst->bone, b, sizeof b);
    memcpy(dst->prop, p, sizeof p);
    dst->channel = channel;
    memset(src, 0, sizeof *src);
    if (mul != 1.0f || add != 0.0f)
        for (int k = 0; k < dst->count; k++) {
            BezKey* key = &dst->keys[k];
            key->value = key->value * mul + add;
            key->ly = key->ly * mul + add;
            key->ry = key->ry * mul + add;
        }
}

// Sampled curve: linear keys at the frames.
static void put_samples(Action* a, const char* bone, int channel, const float* frames, const float* values, int n) {
    FCurve* dst = action_ensure_curve(a, bone, channel, NULL);
    if (!dst || n <= 0) return;
    free(dst->keys);
    dst->keys = bi_calloc((size_t)n, sizeof *dst->keys);
    dst->count = dst->cap = n;
    for (int i = 0; i < n; i++) key_defaults(&dst->keys[i], frames[i], values[i]);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

typedef struct Raw {
    PathRef path;
    FCurve fc;      // converted (owned until moved)
    bool used;
} Raw;

// The F-curves of an action for a slot (layered actions, 4.4+) or all of them (legacy actions).
static int action_fcurves(BlendRef act, int slot, bool any_slot, BlendRef** out) {
    int n = 0, cap = 0;
    BlendRef* fcs = NULL;
    int layers = blend_int(act, "layer_array_num", 0);
    if (layers > 0) {
        BlendRef layer = blend_deref_array(act, "layer_array", 0); // Blender has one layer so far
        int strips = blend_int(layer, "strip_array_num", 0);
        BlendRef bag = blend_null();
        for (int si = 0; si < strips && !blend_ok(bag); si++) {
            BlendRef strip = blend_deref_array(layer, "strip_array", si);
            if (blend_int(strip, "strip_type", 0) != 0) continue; // keyframe strips
            BlendRef kd = blend_deref_array(act, "strip_keyframe_data_array", blend_int(strip, "data_index", 0));
            int nb = blend_int(kd, "channelbag_array_num", 0);
            for (int b = 0; b < nb; b++) {
                BlendRef cb = blend_deref_array(kd, "channelbag_array", b);
                if (!blend_ok(cb)) continue;
                if (any_slot || blend_int(cb, "slot_handle", -1) == slot || nb == 1) {
                    bag = cb;
                    break;
                }
            }
        }
        int nfc = blend_int(bag, "fcurve_array_num", 0);
        for (int k = 0; k < nfc; k++) {
            BlendRef fc = blend_deref_array(bag, "fcurve_array", k);
            if (!blend_ok(fc)) continue;
            if (n >= cap) {
                cap = cap ? cap * 2 : 32;
                fcs = realloc(fcs, sizeof *fcs * (size_t)cap);
                if (!fcs) abort();
            }
            fcs[n++] = fc;
        }
    } else {
        for (BlendRef fc = blend_list_first(act, "curves"); blend_ok(fc); fc = blend_list_next(fc)) {
            if (n >= cap) {
                cap = cap ? cap * 2 : 32;
                fcs = realloc(fcs, sizeof *fcs * (size_t)cap);
                if (!fcs) abort();
            }
            fcs[n++] = fc;
        }
    }
    *out = fcs;
    return n;
}

// Pose channel of a bone by name (null when missing).
static BlendRef pose_channel(BlendRef ob, const char* bone) {
    BlendRef pose = blend_deref(ob, "pose");
    for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
        char n[TL_BONE_NAME_LEN];
        if (strcmp(blend_str(pc, "name", n, sizeof n), bone) == 0) return pc;
    }
    return blend_null();
}

static Raw* find_raw(Raw* raw, int n, const char* bone, int kind, int index) {
    for (int i = 0; i < n; i++)
        if (raw[i].path.kind == kind && raw[i].path.index == index && strcmp(raw[i].path.bone, bone) == 0) return &raw[i];
    return NULL;
}

static float eval_or(const Raw* r, float frame, float def) { return r && r->fc.count ? fcurve_eval(&r->fc, frame) : def; }

// The integer frames over the keys of the given curves (first to last key).
static int sample_frames(Raw* const* rs, int n, float** out) {
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < n; i++) {
        if (!rs[i] || !rs[i]->fc.count) continue;
        lo = fminf(lo, rs[i]->fc.keys[0].frame);
        hi = fmaxf(hi, rs[i]->fc.keys[rs[i]->fc.count - 1].frame);
    }
    if (lo > hi) return 0;
    int a = (int)floorf(lo), b = (int)ceilf(hi);
    if (b - a > 100000) b = a + 100000;
    int count = b - a + 1;
    float* f = bi_calloc((size_t)count, sizeof *f);
    for (int i = 0; i < count; i++) f[i] = (float)(a + i);
    *out = f;
    return count;
}

// Object rotation in another mode (or with animated deltas) resampled as Euler XYZ keys.
static void bake_object_rotation(Ctx* c, const ObInfo* o, Raw* raw, int nraw, Action* a) {
    static const float qid[4] = { 1, 0, 0, 0 }, yaxis[3] = { 0, 1, 0 };
    BlendRef ob = o->ob;
    float e0[3] = { 0 }, de0[3] = { 0 }, q0[4], dq0[4], ax0[3], dax0[3];
    memcpy(q0, qid, sizeof q0);
    memcpy(dq0, qid, sizeof dq0);
    memcpy(ax0, yaxis, sizeof ax0);
    memcpy(dax0, yaxis, sizeof dax0);
    blend_floats(ob, "rot", e0, 3);
    blend_floats(ob, "drot", de0, 3);
    blend_floats(ob, "quat", q0, 4);
    blend_floats(ob, "dquat", dq0, 4);
    blend_floats(ob, "rotAxis", ax0, 3);
    blend_floats(ob, "drotAxis", dax0, 3);
    float ang0 = blend_float(ob, "rotAngle", 0.0f), dang0 = blend_float(ob, "drotAngle", 0.0f);
    Raw* rs[18];
    int nr = 0;
    for (int i = 0; i < 3; i++) rs[nr++] = find_raw(raw, nraw, "", PK_ROT_EULER, i);
    for (int i = 0; i < 4; i++) rs[nr++] = find_raw(raw, nraw, "", PK_ROT_QUAT, i);
    for (int i = 0; i < 4; i++) rs[nr++] = find_raw(raw, nraw, "", PK_ROT_AXIS, i);
    for (int i = 0; i < 3; i++) rs[nr++] = find_raw(raw, nraw, "", PK_DROT_EULER, i);
    for (int i = 0; i < 4; i++) rs[nr++] = find_raw(raw, nraw, "", PK_DROT_QUAT, i);
    float* frames = NULL;
    int nf = sample_frames(rs, nr, &frames);
    if (!nf) return;
    float* vals = bi_calloc((size_t)nf * 3, sizeof(float));
    float prev[3] = { e0[0], e0[1], e0[2] };
    for (int i = 0; i < nf; i++) {
        float t = frames[i], e[3], q[4], ax[3], de[3], dq[4];
        for (int k = 0; k < 3; k++) {
            e[k] = eval_or(rs[k], t, e0[k]);
            de[k] = eval_or(rs[11 + k], t, de0[k]);
        }
        for (int k = 0; k < 4; k++) {
            q[k] = eval_or(rs[3 + k], t, q0[k]);
            dq[k] = eval_or(rs[14 + k], t, dq0[k]);
        }
        float ang = eval_or(rs[7], t, ang0);
        for (int k = 0; k < 3; k++) ax[k] = eval_or(rs[8 + k], t, ax0[k]);
        double r[3][3], d[3][3], m[3][3];
        bi_rotation_mat3(o->rotmode, e, q, ax, ang, r);
        bi_rotation_mat3(o->rotmode, de, dq, dax0, dang0, d);
        for (int col = 0; col < 3; col++) // m = d * r
            for (int row = 0; row < 3; row++) m[col][row] = d[0][row] * r[col][0] + d[1][row] * r[col][1] + d[2][row] * r[col][2];
        float out[3];
        bi_mat3_to_euler_xyz(m, prev, out);
        memcpy(prev, out, sizeof prev);
        for (int k = 0; k < 3; k++) vals[(size_t)k * nf + i] = out[k];
    }
    for (int k = 0; k < 3; k++) put_samples(a, "", CH_ROT_X + k, frames, vals + (size_t)k * nf, nf);
    for (int i = 0; i < nr; i++)
        if (rs[i]) rs[i]->used = true;
    c->imp->resampled_curves++;
    free(frames);
    free(vals);
}

// Bone rotation in Euler or axis-angle mode resampled as quaternion keys (w, x, y, z), the sign kept continuous.
static void bake_bone_rotation(Ctx* c, BlendRef pchan, const char* bone, int rotmode, Raw* raw, int nraw, Action* a) {
    float e0[3] = { 0 }, ax0[3] = { 0, 1, 0 }, q0[4] = { 1, 0, 0, 0 };
    blend_floats(pchan, "eul", e0, 3);
    blend_floats(pchan, "rotAxis", ax0, 3);
    float ang0 = blend_float(pchan, "rotAngle", 0.0f);
    Raw* rs[7];
    int nr = 0;
    if (rotmode == ROT_AXIS_ANGLE)
        for (int i = 0; i < 4; i++) rs[nr++] = find_raw(raw, nraw, bone, PK_ROT_AXIS, i);
    else
        for (int i = 0; i < 3; i++) rs[nr++] = find_raw(raw, nraw, bone, PK_ROT_EULER, i);
    float* frames = NULL;
    int nf = sample_frames(rs, nr, &frames);
    if (!nf) return;
    float* vals = bi_calloc((size_t)nf * 4, sizeof(float));
    float last[4] = { 1, 0, 0, 0 };
    for (int i = 0; i < nf; i++) {
        float t = frames[i];
        double r[3][3];
        if (rotmode == ROT_AXIS_ANGLE) {
            float ax[3] = { eval_or(rs[1], t, ax0[0]), eval_or(rs[2], t, ax0[1]), eval_or(rs[3], t, ax0[2]) };
            bi_axis_angle_to_mat3(ax, eval_or(rs[0], t, ang0), r);
        } else {
            float e[3] = { eval_or(rs[0], t, e0[0]), eval_or(rs[1], t, e0[1]), eval_or(rs[2], t, e0[2]) };
            bi_euler_to_mat3(e, rotmode, r);
        }
        float q[4];
        bi_mat3_to_quat(r, q);
        if (i > 0 && q[0] * last[0] + q[1] * last[1] + q[2] * last[2] + q[3] * last[3] < 0.0f)
            for (int k = 0; k < 4; k++) q[k] = -q[k];
        memcpy(last, q, sizeof last);
        for (int k = 0; k < 4; k++) vals[(size_t)k * nf + i] = q[k];
    }
    put_samples(a, bone, CH_ROT_W, frames, vals, nf);
    for (int k = 0; k < 3; k++) put_samples(a, bone, CH_ROT_X + k, frames, vals + (size_t)(k + 1) * nf, nf);
    for (int i = 0; i < nr; i++)
        if (rs[i]) rs[i]->used = true;
    (void)q0;
    c->imp->resampled_curves++;
    free(frames);
    free(vals);
}

static bool static_delta_rotation(BlendRef ob, int rotmode) {
    float d[4] = { 0 };
    if (rotmode >= ROT_XYZ) {
        blend_floats(ob, "drot", d, 3);
        return d[0] != 0 || d[1] != 0 || d[2] != 0;
    }
    if (rotmode == ROT_AXIS_ANGLE) return blend_float(ob, "drotAngle", 0.0f) != 0.0f;
    float q[4] = { 1, 0, 0, 0 };
    blend_floats(ob, "dquat", q, 4);
    return q[0] != 1 || q[1] != 0 || q[2] != 0 || q[3] != 0;
}

// A Blender action (one slot of it) as a Tlender action in the import scene, converted for an owner object (its
// rotation mode, deltas and bones' modes; NULL: objects in Euler XYZ, bones by the curves they have). Returns the action
// slot, -1 when it has nothing Tlender can hold. Shared by every owner it converts the same way.
static int import_action(Ctx* c, BlendRef act, int slot, bool any_slot, const ObInfo* owner) {
    BlendImport* imp = c->imp;
    bool owner_specific = owner && (owner->rotmode != ROT_XYZ || static_delta_rotation(owner->ob, owner->rotmode) ||
                                    owner->type == BOB_ARMATURE);
    // Key: the action, its slot and (when the conversion depends on it) the owner
    uint64_t key_val = (uint64_t)(uintptr_t)act.p ^ ((uint64_t)(uint32_t)slot * 0x9E3779B97F4A7C15ull) ^
                       (owner_specific ? (uint64_t)(uintptr_t)owner->ob.p * 31u : 0);
    const void* key = (const void*)(uintptr_t)(key_val | 1u);
    int known = ptrmap_get(&c->act_map, key);
    if (known >= 0) return known;
    BlendRef* fcs = NULL;
    int nfc = action_fcurves(act, slot, any_slot, &fcs);
    Raw* raw = bi_calloc((size_t)nfc + 1, sizeof *raw);
    char owner_name[BLEND_NAME_LEN + 8];
    int nraw = 0;
    for (int i = 0; i < nfc; i++) {
        char path[512];
        blend_str(fcs[i], "rna_path", path, sizeof path);
        Raw* r = &raw[nraw];
        AnimPropRef pref;
        bool reg = false;
        if (!parse_path(path, blend_int(fcs[i], "array_index", 0), &r->path)) {
            // any other animatable property of the object (animprop.h): hide_render, modifiers["Name"].levels...
            char tp[TL_CURVE_PROP_LEN];
            if (!owner || !tl_prop_path(c, owner->tl, path, blend_int(fcs[i], "array_index", 0), tp, sizeof tp, &pref)) {
                imp->ignored_fcurves++;
                bi_lost(imp, "fcurve", bi_id_name(act, owner_name, sizeof owner_name), "%s[%d] (caminho sem equivalente)", path,
                        blend_int(fcs[i], "array_index", 0));
                continue;
            }
            memset(&r->path, 0, sizeof r->path);
            r->path.kind = PK_ANIMPROP;
            snprintf(r->path.name, sizeof r->path.name, "%s", tp);
            reg = true;
        }
        if (!read_fcurve(c, fcs[i], &r->fc, NULL)) {
            fcurve_free(&r->fc);
            continue;
        }
        if (reg) enum_keys_from_blender(&pref, &r->fc);
        nraw++;
    }
    free(fcs);
    if (!nraw) {
        free(raw);
        ptrmap_set(&c->act_map, key, -1);
        return -1;
    }
    char name[TL_ACTION_NAME_LEN];
    bi_id_name(act, name, sizeof name);
    int ai = scene_add_action(c->s, name);
    if (ai < 0) {
        for (int i = 0; i < nraw; i++) fcurve_free(&raw[i].fc);
        free(raw);
        return -1;
    }
    Action* a = &c->s->actions[ai];
    int aflag = blend_int(act, "flag", 0);
    a->manual_range = (aflag & ACT_FRAME_RANGE) != 0;
    a->cyclic = (aflag & ACT_CYCLIC) != 0;
    a->range_start = blend_float(act, "frame_start", 1.0f);
    a->range_end = blend_float(act, "frame_end", 1.0f);
    int obj = owner ? owner->tl : -1;
    // Object transform: resampled when its rotation is in another mode or has a delta, or deltas are animated
    int rotmode = owner ? owner->rotmode : ROT_XYZ;
    bool any_obj_rot = false, delta_curves = false;
    for (int i = 0; i < nraw; i++) {
        if (raw[i].path.bone[0]) continue;
        int k = raw[i].path.kind;
        if (k == PK_ROT_EULER || k == PK_ROT_QUAT || k == PK_ROT_AXIS || k == PK_DROT_EULER || k == PK_DROT_QUAT)
            any_obj_rot = true;
        if (k == PK_DLOC || k == PK_DSCALE || k == PK_DROT_EULER || k == PK_DROT_QUAT) delta_curves = true;
    }
    bool bake_rot = any_obj_rot && (rotmode != ROT_XYZ || (owner && static_delta_rotation(owner->ob, rotmode)) ||
                                    find_raw(raw, nraw, "", PK_DROT_EULER, 0) || find_raw(raw, nraw, "", PK_DROT_EULER, 1) ||
                                    find_raw(raw, nraw, "", PK_DROT_EULER, 2) || find_raw(raw, nraw, "", PK_DROT_QUAT, 0));
    if (bake_rot && owner) bake_object_rotation(c, owner, raw, nraw, a);
    // Static deltas shift / scale the curves (Blender: loc + dloc, size * dscale)
    float dloc[3] = { 0, 0, 0 }, dscale[3] = { 1, 1, 1 };
    if (owner) {
        blend_floats(owner->ob, "dloc", dloc, 3);
        if (blend_has(owner->ob, "dscale")) blend_floats(owner->ob, "dscale", dscale, 3);
        else blend_floats(owner->ob, "dsize", dscale, 3);
    }
    (void)delta_curves; // animated location/scale deltas are left out (counted with the ignored curves below)
    // Bones in Euler / axis-angle mode: resampled to quaternions
    if (owner && owner->type == BOB_ARMATURE) {
        BlendRef pose = blend_deref(owner->ob, "pose");
        for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
            int mode = blend_int(pc, "rotmode", ROT_QUAT);
            if (mode == ROT_QUAT) continue;
            char bone[TL_BONE_NAME_LEN];
            blend_str(pc, "name", bone, sizeof bone);
            bool has = false;
            for (int i = 0; i < nraw && !has; i++)
                has = strcmp(raw[i].path.bone, bone) == 0 &&
                      (mode == ROT_AXIS_ANGLE ? raw[i].path.kind == PK_ROT_AXIS : raw[i].path.kind == PK_ROT_EULER);
            if (has) bake_bone_rotation(c, pc, bone, mode, raw, nraw, a);
        }
    } else if (!owner) { // a library action: Euler bone curves as XYZ
        for (int i = 0; i < nraw; i++)
            if (raw[i].path.bone[0] && raw[i].path.kind == PK_ROT_EULER && !raw[i].used &&
                !find_raw(raw, nraw, raw[i].path.bone, PK_ROT_QUAT, 0))
                bake_bone_rotation(c, blend_null(), raw[i].path.bone, ROT_XYZ, raw, nraw, a);
    }
    for (int i = 0; i < nraw; i++) {
        Raw* r = &raw[i];
        if (r->used) {
            fcurve_free(&r->fc);
            continue;
        }
        int channel;
        char prop[TL_CURVE_PROP_LEN];
        bool ok;
        if (r->path.kind == PK_DLOC || r->path.kind == PK_DSCALE || r->path.kind == PK_DROT_EULER ||
            r->path.kind == PK_DROT_QUAT) {
            ok = false; // animated location/scale deltas are not held
        } else if (r->path.kind == PK_ROT_QUAT && r->path.bone[0] && owner && owner->type == BOB_ARMATURE &&
                   blend_int(pose_channel(owner->ob, r->path.bone), "rotmode", ROT_QUAT) != ROT_QUAT) {
            ok = false; // the bone rotates in another mode: Blender doesn't use these either
        } else if (r->path.kind == PK_ROT_EULER && !r->path.bone[0] && bake_rot) {
            ok = false;
        } else if (obj >= 0) {
            ok = path_channel(c->s, obj, &r->path, &channel, prop, sizeof prop);
        } else {
            // A library action: constraint paths can't be resolved without an owner
            ok = r->path.kind != PK_CON_INFL && r->path.kind != PK_CON_WEIGHT && r->path.kind != PK_CON_POLE &&
                 path_channel(c->s, 0, &r->path, &channel, prop, sizeof prop);
        }
        if (!ok) {
            imp->ignored_fcurves++;
            bi_lost(imp, "fcurve", bi_id_name(act, owner_name, sizeof owner_name), "%s%s%s %s[%d] (%s)", r->path.bone[0] ? "pose.bones[\"" : "",
                    r->path.bone, r->path.bone[0] ? "\"]" : "", path_kind_name(r->path.kind), r->path.index,
                    r->path.kind == PK_DLOC || r->path.kind == PK_DSCALE || r->path.kind == PK_DROT_EULER || r->path.kind == PK_DROT_QUAT
                        ? "delta animado"
                        : "canal sem equivalente");
            fcurve_free(&r->fc);
            continue;
        }
        float mul = 1.0f, add = 0.0f;
        if (!r->path.bone[0] && r->path.kind == PK_LOC && r->path.index >= 0 && r->path.index < 3) add = dloc[r->path.index];
        if (!r->path.bone[0] && r->path.kind == PK_SCALE && r->path.index >= 0 && r->path.index < 3)
            mul = dscale[r->path.index];
        put_curve(a, r->path.bone, channel, prop[0] ? prop : NULL, &r->fc, mul, add);
        imp->fcurves++;
        imp->keyframes += a->curves[a->curve_count - 1].count;
    }
    free(raw);
    action_touch(a);
    if (!a->curve_count) {
        scene_remove_action(c->s, ai);
        ptrmap_set(&c->act_map, key, -1);
        return -1;
    }
    imp->actions++;
    ptrmap_set(&c->act_map, key, ai);
    return ai;
}

// ---------------------------------------------------------------------------
// Armatures
// ---------------------------------------------------------------------------

static void read_bbone_curve(BlendRef r, BBoneCurve* bc, float ease_def) {
    bc->curve_in_x = blend_float(r, "curveInX|curve_in_x", 0.0f);
    bc->curve_in_z = blend_float(r, "curveInY|curve_in_z", 0.0f);
    bc->curve_out_x = blend_float(r, "curveOutX|curve_out_x", 0.0f);
    bc->curve_out_z = blend_float(r, "curveOutY|curve_out_z", 0.0f);
    bc->roll_in = blend_float(r, "roll1", 0.0f);
    bc->roll_out = blend_float(r, "roll2", 0.0f);
    bc->ease_in = blend_float(r, "ease1", ease_def);
    bc->ease_out = blend_float(r, "ease2", ease_def);
    float si[3] = { 1, 1, 1 }, so[3] = { 1, 1, 1 };
    if (blend_floats(r, "scale_in", si, 3) == 0) { // before 3.0: x and y only
        si[0] = blend_float(r, "scaleIn", 1.0f);
        si[2] = blend_float(r, "scale_in_y", 1.0f);
    }
    if (blend_floats(r, "scale_out", so, 3) == 0) {
        so[0] = blend_float(r, "scaleOut", 1.0f);
        so[2] = blend_float(r, "scale_out_y", 1.0f);
    }
    bc->scale_in = v3(si[0], si[1], si[2]);
    bc->scale_out = v3(so[0], so[1], so[2]);
}

// A ThemeWireColor (bone colors, bone groups): normal (solid), select and active, bytes to 0..1.
static void read_wire_color(BlendRef cs, float out[3][3]) {
    static const char* const names[3] = { "solid", "select", "active" };
    for (int k = 0; k < 3; k++)
        for (int j = 0; j < 3; j++) out[k][j] = (float)((int)blend_num(cs, names[k], j, 0) & 255) / 255.0f;
}

// Blender 4.0+'s BoneColor: a theme set 1..20, CUSTOM (-1) with its own colors, or 0 (the default).
static int read_bone_color(BlendRef col, float custom[3][3]) {
    int pal = blend_int(col, "palette_index", 0);
    if (pal == -1) {
        read_wire_color(blend_member(col, "custom"), custom);
        return TL_BONE_COLOR_CUSTOM;
    }
    return pal > 0 && pal < TL_BONE_COLORS ? pal : 0;
}

// seen: the bones already added (a damaged file can link a list back into itself, or a child list to an ancestor: the
// walk then never ends, found by the importers' fuzz)
static int add_bones(Ctx* c, Armature* a, BlendRef first, int parent, int depth, BlendRef* refs, int* count, int cap,
                     PtrMap* seen) {
    for (BlendRef b = first; blend_ok(b) && depth < 512; b = blend_list_next(b)) {
        if (ptrmap_get(seen, b.p) >= 0) break;
        ptrmap_set(seen, b.p, 1);
        char name[TL_BONE_NAME_LEN];
        blend_str(b, "name", name, sizeof name);
        float h[3] = { 0 }, t[3] = { 0, 1, 0 };
        blend_floats(b, "arm_head", h, 3);
        blend_floats(b, "arm_tail", t, 3);
        int bi = armature_add_bone(a, name[0] ? name : "Bone", v3(h[0], h[1], h[2]), v3(t[0], t[1], t[2]));
        if (bi < 0) return -1;
        Bone* bone = &a->bones[bi];
        snprintf(bone->name, sizeof bone->name, "%s", name[0] ? name : "Bone"); // unique in the file already
        bone->parent = parent;
        if (blend_has(b, "arm_roll")) {
            bone->roll = blend_float(b, "arm_roll", 0.0f);
        } else { // older files: the roll that turns the bone's Z toward its armature-space matrix's Z
            float m[16];
            if (blend_floats(b, "arm_mat", m, 16) == 16) bone->roll = bone_roll_from_z(bone->head, bone->tail, v3(m[8], m[9], m[10]));
        }
        int flag = blend_int(b, "flag", 0);
        bone->connected = (flag & BONE_CONNECTED) && parent >= 0;
        bone->deform = !(flag & BONE_NO_DEFORM);
        bone->hide = (flag & BONE_HIDDEN_P) != 0;
        bone->hide_select = (flag & BONE_UNSELECTABLE) != 0; // Selectable off
        bone->select = (flag & BONE_SELECTED) != 0;
        bone->hinge = (flag & BONE_HINGE) != 0;
        bone->no_local_location = (flag & BONE_NO_LOCAL_LOCATION) != 0;
        bone->relative_parent = (flag & BONE_RELATIVE_PARENTING) != 0;
        int ism = blend_has(b, "inherit_scale_mode") ? blend_int(b, "inherit_scale_mode", 0)
                                                       : (flag & BONE_NO_SCALE_LEGACY) ? BONE_INHERIT_SCALE_NONE_LEGACY : 0; // 2.80: a flag
        bone->inherit_scale = (uint8_t)(ism >= 0 && ism < BONE_INHERIT_SCALE_COUNT ? ism : 0);
        bone->env_dist = blend_float(b, "dist", 0.25f);
        bone->rad_head = blend_float(b, "rad_head", 0.1f);
        bone->rad_tail = blend_float(b, "rad_tail", 0.05f);
        bone->env_weight = blend_float(b, "weight", 1.0f);
        int seg = blend_int(b, "segments", 1);
        bone->bbone_segments = seg < 1 ? 1 : seg > TL_BBONE_MAX_SEGMENTS ? TL_BBONE_MAX_SEGMENTS : seg;
        bone->bbone_mapping = blend_int(b, "bbone_mapping_mode", 0) == 1 ? BBMAP_CURVED : BBMAP_STRAIGHT;
        bone->bbone_x = blend_float(b, "xwidth", 0.1f);
        bone->bbone_z = blend_float(b, "zwidth", 0.1f);
        read_bbone_curve(b, &bone->bbone_rest, 1.0f);
        static const char* types[2] = { "bbone_prev_type", "bbone_next_type" };
        static const char* flags[2] = { "bbone_prev_flag", "bbone_next_flag" };
        static const char* handles[2] = { "bbone_prev", "bbone_next" };
        for (int k = 0; k < 2; k++) {
            int ht = blend_int(b, types[k], 0);
            bone->bbone_handle_type[k] = ht >= BBHANDLE_AUTO && ht <= BBHANDLE_TANGENT ? ht : BBHANDLE_AUTO;
            int hf = blend_int(b, flags[k], 0);
            bone->bbone_handle_scale[k] = (uint8_t)(hf & (BBONE_HANDLE_SCALE_X | BBONE_HANDLE_SCALE_Y | BBONE_HANDLE_SCALE_Z));
            bone->bbone_handle_ease[k] = (hf & BBONE_HANDLE_SCALE_EASE) != 0;
            BlendRef hb = blend_deref(b, handles[k]);
            if (blend_ok(hb)) blend_str(hb, "name", bone->bbone_handle[k], sizeof bone->bbone_handle[k]);
        }
        int bflag = blend_int(b, "bbone_flag", 0);
        // In bbone_flag since 3.0, in the bone flags before
        bone->bbone_inherit_end_roll = blend_has(b, "bbone_flag") ? (bflag & BBONE_ADD_PARENT_END_ROLL) != 0 : (flag & BONE_ADD_PARENT_END_ROLL) != 0;
        bone->bbone_scale_easing = (bflag & BBONE_SCALE_EASING) != 0;
        bone->color = read_bone_color(blend_member(b, "color"), bone->color_custom);
        bone->shape_wireframe = (flag & BONE_DRAWWIRE) != 0;
        if (*count < cap) refs[(*count)++] = b;
        c->imp->bones++;
        if (add_bones(c, a, blend_list_first(b, "childbase"), bi, depth + 1, refs, count, cap, seen) < 0) return -1;
    }
    return 0;
}

static int bone_by_ref(const BlendRef* refs, int n, const void* p) {
    for (int i = 0; i < n; i++)
        if (refs[i].p == p) return i;
    return -1;
}

int bi_armature(Ctx* c, ObInfo* o, BlendRef arm) {
    int known = ptrmap_get(&c->arm_map, arm.p);
    if (known >= 0) return known;
    int ai = scene_alloc_armature(c->s);
    if (ai < 0) return -1;
    Armature* a = &c->s->armatures[ai];
    int nb = 0;
    for (BlendRef r = blend_list_first(arm, "bonebase"); blend_ok(r); r = blend_list_next(r)) nb++;
    int cap = 4096;
    BlendRef* refs = bi_calloc((size_t)cap, sizeof *refs);
    int count = 0;
    PtrMap seen;
    memset(&seen, 0, sizeof seen);
    add_bones(c, a, blend_list_first(arm, "bonebase"), -1, 0, refs, &count, cap, &seen);
    ptrmap_free(&seen);
    // Display
    int flag = blend_int(arm, "flag", 0), draw = blend_int(arm, "drawtype", ARM_OCTA);
    a->display = draw == ARM_LINE ? ARM_STICK : draw == ARM_B_BONE ? ARM_BBONE : ARM_OCTAHEDRAL;
    a->rest_position = (flag & ARM_RESTPOS) != 0;
    a->show_axes = (flag & ARM_DRAWAXES) != 0;
    a->show_names = (flag & ARM_DRAWNAMES) != 0;
    a->use_mirror_x = (flag & ARM_MIRROR_EDIT) != 0;
    a->show_shapes = !(flag & ARM_NO_CUSTOM); // the Shapes overlay
    a->in_front = (blend_int(o->ob, "dtx", 0) & OB_DRAW_IN_FRONT) != 0;
    // Bone collections (4.0+; files keep them in the "collections" list, the array is rebuilt on load) or the 32 bone
    // layers of 2.8x-3.x
    BlendRef colls[TL_MAX_BONE_COLLECTIONS];
    int nc = 0;
    for (BlendRef bc = blend_list_first(arm, "collections"); blend_ok(bc) && nc < TL_MAX_BONE_COLLECTIONS; bc = blend_list_next(bc))
        colls[nc++] = bc;
    int ncoll = blend_int(arm, "collection_array_num", 0);
    if (!nc && blend_ptr(arm, "collection_array", 0))
        for (int i = 0; i < ncoll && nc < TL_MAX_BONE_COLLECTIONS; i++) colls[nc++] = blend_deref_array(arm, "collection_array", i);
    if (nc > 0) {
        for (int i = 0; i < nc; i++) {
            char name[TL_BONE_NAME_LEN];
            blend_str(colls[i], "name", name, sizeof name);
            int ci = armature_collection_add(a, name);
            if (ci < 0) continue;
            a->collections[ci].visible = (blend_int(colls[i], "flags", BONE_COLLECTION_VISIBLE) & BONE_COLLECTION_VISIBLE) != 0;
            // Rigify's row in its rig UI (rigify_ui_row; 0: not shown) is the rig panel's
            double row = bi_idprop_number(bi_idprop_child(blend_deref(colls[i], "prop"), "rigify_ui_row"), -1.0);
            if (row >= 0.0) {
                a->collections[ci].panel_show = row >= 1.0;
                a->collections[ci].panel_row = (int16_t)(row >= 1.0 ? row : 0);
            }
            for (BlendRef m = blend_list_first(colls[i], "bones"); blend_ok(m); m = blend_list_next(m)) {
                int b = bone_by_ref(refs, count, blend_deref(m, "bone").p);
                if (b >= 0) a->bones[b].collections |= 1u << ci;
            }
        }
        a->collection_active = 0;
        rig_panel_normalize(a);
    } else if (blend_has(arm, "layer") && !blend_struct_by_name(c->f, "BoneCollection")) { // before 4.0
        uint32_t used = 0, visible = (uint32_t)blend_int(arm, "layer", 1);
        for (int b = 0; b < count; b++) used |= (uint32_t)blend_int(refs[b], "layer", 1);
        if (used && used != 1u) // more than the first layer: one collection per used layer
            for (int l = 0; l < 32; l++) {
                if (!(used & (1u << l))) continue;
                char name[32];
                snprintf(name, sizeof name, "Layer %d", l + 1);
                int ci = armature_collection_add(a, name);
                if (ci < 0) break;
                a->collections[ci].visible = (visible & (1u << l)) != 0;
                for (int b = 0; b < count; b++)
                    if ((uint32_t)blend_int(refs[b], "layer", 1) & (1u << l)) a->bones[b].collections |= 1u << ci;
            }
    }
    BlendRef act = blend_deref(arm, "act_bone");
    a->active = bone_by_ref(refs, count, act.p);
    free(refs);
    a->refcount = 0;
    c->imp->armatures++;
    ptrmap_set(&c->arm_map, arm.p, ai);
    armature_update(a);
    return ai;
}

// ---------------------------------------------------------------------------
// Constraints
// ---------------------------------------------------------------------------

// The constraint being converted, for the audit's lines (BlendImport.lost): "Rig pose.bones["x"] \"IK\""
static char g_con_where[200];
static bool g_con_approx_logged;

static void con_approx(Ctx* c, const char* why) {
    if (g_con_approx_logged) return; // one line (and one count) per constraint, the first reason
    g_con_approx_logged = true;
    c->imp->approx_constraints++;
    bi_lost(c->imp, "constraint-approx", "", "%s (%s)", g_con_where, why);
}

static uint8_t map_space(Ctx* c, int s, bool bone) {
    switch (s) {
    case BSPACE_WORLD: return CON_SPACE_WORLD;
    case BSPACE_LOCAL: return CON_SPACE_LOCAL;
    case BSPACE_POSE: return bone ? CON_SPACE_POSE : CON_SPACE_WORLD;
    case BSPACE_PARLOCAL: return bone ? CON_SPACE_LOCAL_PARENT : CON_SPACE_LOCAL;
    case BSPACE_OWNLOCAL: con_approx(c, "espaço Local com Orientação do Pai vira Local"); return CON_SPACE_LOCAL;
    case BSPACE_CUSTOM: return CON_SPACE_CUSTOM; // its object and bone: convert_constraint
    default: con_approx(c, "espaço desconhecido vira Mundo"); return CON_SPACE_WORLD;
    }
}

static const char* constraint_type_label(int type) {
    switch (type) {
    case BCON_FOLLOWPATH: return "Follow Path";
    case BCON_PYTHON: return "Python Constraint";
    case BCON_MINMAX: return "Floor";
    case BCON_CLAMPTO: return "Clamp To";
    case BCON_SHRINKWRAP: return "Shrinkwrap";
    case BCON_SPLINEIK: return "Spline IK";
    case BCON_PIVOT: return "Pivot";
    case BCON_FOLLOWTRACK: return "Follow Track";
    case BCON_CAMERASOLVER: return "Camera Solver";
    case BCON_OBJECTSOLVER: return "Object Solver";
    case BCON_TRANSFORM_CACHE: return "Transform Cache";
    case BCON_GEOMETRY_ATTRIBUTE: return "Geometry Attribute";
    default: return "Constraint";
    }
}

// The target object's name for target_obj ("" when it's the owner armature itself), and whether it was imported.
static bool target_name(Ctx* c, BlendRef tar, int owner_tl, bool bone_owner, char* out, size_t cap) {
    out[0] = '\0';
    int i = ptrmap_get(&c->ob_map, tar.p);
    if (i < 0 || c->obs[i].tl < 0) return false;
    if (bone_owner && c->obs[i].tl == owner_tl) return true;
    snprintf(out, cap, "%s", c->s->objects[c->obs[i].tl].name);
    return true;
}

static void set_target(Ctx* c, BoneConstraint* k, BlendRef data, int owner_tl, bool bone_owner) {
    BlendRef tar = blend_deref(data, "tar");
    if (!blend_is(tar, "Object") || !target_name(c, tar, owner_tl, bone_owner, k->target_obj, sizeof k->target_obj)) {
        k->target[0] = k->target_obj[0] = '\0';
        if (blend_ok(tar)) con_approx(c, "o alvo ficou fora da importação"); // its target was left out of the import
        return;
    }
    blend_str(data, "subtarget", k->target, sizeof k->target);
}

enum { BMOD_HOOK = 9, BCU_BEZIER = 1 };

// The control bones of a Spline IK curve rigged the usual way (and the way the exporter writes it): one Bezier spline
// with a Hook modifier per point on a bone of one armature. Fills names root to tip, the armature object and whether
// the handles at rest point along the bones' Y axes (Tlender's "control tangents and twist"). 0 when the curve is
// anything else (Tlender's Spline IK has no curve of its own).
int bi_spline_ik_hooks(Ctx* c, BlendRef cob, char names[][TL_BONE_NAME_LEN], int max, BlendRef* arm_ob, bool* ctrl_rot) {
    if (!blend_is(cob, "Object") || blend_int(cob, "type", -1) != BOB_CURVES_LEGACY) return 0;
    BlendRef nu = blend_list_first(blend_deref(cob, "data"), "nurb");
    if (!blend_ok(nu) || blend_ok(blend_list_next(nu)) || blend_int(nu, "type", -1) != BCU_BEZIER) return 0;
    int n = blend_int(nu, "pntsu", 0);
    const BlendStruct* hookst = blend_struct_by_name(c->f, "HookModifierData");
    if (n < 2 || n > max || !hookst) return 0;
    for (int j = 0; j < n; j++) names[j][0] = '\0';
    mat4 bind[TL_CON_LIST_MAX];
    *arm_ob = blend_null();
    for (BlendRef m = blend_list_first(cob, "modifiers"); blend_ok(m); m = blend_list_next(m)) {
        BlendRef md = blend_has(m, "type") ? m : blend_member(m, "modifier"); // each element starts with its ModifierData
        if (blend_int(md, "type", 0) != BMOD_HOOK) return 0;
        BlendRef hm = { c->f, hookst, md.p, md.block };
        BlendRef ob = blend_deref(hm, "object");
        if (!blend_is(ob, "Object") || blend_int(ob, "type", -1) != BOB_ARMATURE) return 0;
        if (blend_ok(*arm_ob) && arm_ob->p != ob.p) return 0;
        *arm_ob = ob;
        size_t avail = 0;
        const uint8_t* idx = blend_ptr_data(hm, "indexar", &avail);
        if (!idx || avail < 4 || blend_int(hm, "indexar_num|totindex", 0) < 1) return 0;
        int point = blend_read_i32(c->f, idx) / 3; // a Bezier point owns three indices: handle, knot, handle
        if (point < 0 || point >= n || names[point][0]) return 0;
        blend_str(hm, "subtarget", names[point], TL_BONE_NAME_LEN);
        if (!names[point][0]) return 0;
        mat4 inv; // the bone's rest matrix in the curve's space, inverted
        if (blend_floats(hm, "parentinv", inv.m, 16) != 16 || !mat4_inverse(inv, &bind[point])) return 0;
    }
    *ctrl_rot = true;
    for (int j = 0; j < n; j++) {
        if (!names[j][0]) return 0;
        float v[9];
        if (blend_floats(blend_deref_index(nu, "bezt", (size_t)j), "vec", v, 9) != 9) return 0;
        vec3 h = v3_sub(v3(v[6], v[7], v[8]), v3(v[0], v[1], v[2]));
        vec3 y = v3(bind[j].m[4], bind[j].m[5], bind[j].m[6]);
        if (v3_len(h) < 1e-8f || v3_len(y) < 1e-8f || v3_dot(v3_norm(h), v3_norm(y)) < 0.999f) *ctrl_rot = false;
    }
    return n;
}

// A Blender constraint as a Tlender one. owner_tl: the owner object; arm: the owner armature (bone constraints).
// Returns false for the types Tlender doesn't have (counted).
static bool convert_constraint(Ctx* c, BlendRef con, BoneConstraint* k, int owner_tl, Armature* arm, int bone) {
    BlendImport* imp = c->imp;
    bool on_bone = arm != NULL;
    int type = blend_int(con, "type", 0);
    BlendRef d = blend_deref(con, "data");
    int t;
    switch (type) {
    case BCON_KINEMATIC: t = CON_IK; break;
    case BCON_LOCLIKE: t = CON_COPY_LOCATION; break;
    case BCON_ROTLIKE: t = CON_COPY_ROTATION; break;
    case BCON_SIZELIKE: t = CON_COPY_SCALE; break;
    case BCON_TRANSLIKE: t = CON_COPY_TRANSFORMS; break;
    case BCON_DAMPTRACK: t = CON_DAMPED_TRACK; break;
    case BCON_LOCLIMIT: t = CON_LIMIT_LOCATION; break;
    case BCON_ROTLIMIT: t = CON_LIMIT_ROTATION; break;
    case BCON_SIZELIMIT: t = CON_LIMIT_SCALE; break;
    case BCON_STRETCHTO: t = CON_STRETCH_TO; break;
    case BCON_CHILDOF: t = CON_CHILD_OF; break;
    case BCON_ARMATURE: t = CON_ARMATURE; break;
    case BCON_TRANSFORM: t = CON_TRANSFORMATION; break;
    case BCON_TRACKTO: t = CON_TRACK_TO; break;
    case BCON_LOCKTRACK: t = CON_LOCKED_TRACK; break;
    case BCON_DISTLIMIT: t = CON_LIMIT_DISTANCE; break;
    case BCON_SAMEVOL: t = CON_MAINTAIN_VOLUME; break;
    case BCON_ACTION: t = CON_ACTION; break;
    case BCON_SPLINEIK: t = CON_SPLINE_IK; break;
    case BCON_CAMERASOLVER:
        if (!on_bone) { // objects (a bone's: left out below with the other unknown kinds)
            t = CON_CAMERA_SOLVER;
            break;
        }
        // fall through
    default: {
        char cn[64];
        imp->ignored_constraints++;
        bi_note_type(imp->ignored_types, sizeof imp->ignored_types, constraint_type_label(type));
        blend_str(con, "name", cn, sizeof cn);
        bi_lost(imp, "constraint", owner_tl >= 0 && owner_tl < c->s->object_count ? c->s->objects[owner_tl].name : "",
                "%s%s%s \"%s\" (%s sem equivalente)", on_bone ? "pose.bones[\"" : "", on_bone ? arm->bones[bone].name : "",
                on_bone ? "\"]" : "", cn, constraint_type_label(type));
        return false;
    }
    }
    if (!on_bone && !constraint_allowed_on_object(t)) {
        imp->ignored_constraints++;
        bi_lost(imp, "constraint", owner_tl >= 0 && owner_tl < c->s->object_count ? c->s->objects[owner_tl].name : "",
                "%s no objeto (só em osso no Tlender)", constraint_type_label(type));
        return false;
    }
    // Spline IK: its curve's hooks name the control bones (the curve object itself is left out, see bi_spline_helper)
    char spl[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
    int spl_n = 0;
    bool spl_rot = true;
    BlendRef spl_arm = blend_null();
    if (t == CON_SPLINE_IK) {
        spl_n = on_bone ? bi_spline_ik_hooks(c, blend_deref(d, "tar"), spl, TL_CON_LIST_MAX, &spl_arm, &spl_rot) : 0;
        if (!spl_n) {
            imp->ignored_constraints++;
            bi_note_type(imp->ignored_types, sizeof imp->ignored_types, constraint_type_label(type));
            return false;
        }
    }
    // Defaults of the type, then the file's values
    Bone tmp;
    memset(&tmp, 0, sizeof tmp);
    bone_constraint_add(&tmp, t);
    *k = tmp.cons[0];
    blend_str(con, "name", k->name, sizeof k->name);
    snprintf(g_con_where, sizeof g_con_where, "%s%s%s%s \"%s\"",
             owner_tl >= 0 && owner_tl < c->s->object_count ? c->s->objects[owner_tl].name : "", on_bone ? " pose.bones[\"" : "",
             on_bone ? arm->bones[bone].name : "", on_bone ? "\"]" : "", k->name);
    g_con_approx_logged = false;
    int flag = blend_int(con, "flag", 0);
    k->enabled = !(flag & CONSTRAINT_OFF);
    k->ui_flag = (uint8_t)(CON_UI_FROM_FILE | ((flag & (1 << 4)) ? CON_UI_ACTIVE : 0)); // CONSTRAINT_ACTIVE
    k->ui_expand = (uint16_t)blend_int(con, "ui_expand_flag", flag & 1);
    k->influence = blend_float(con, "enforce", 1.0f);
    k->head_tail = blend_float(con, "headtail", 0.0f);
    if (flag & CONSTRAINT_BBONE_SHAPE) con_approx(c, "segmentos do B-Bone do alvo");
    k->owner_space = map_space(c, blend_int(con, "ownspace", 0), on_bone);
    k->target_space = map_space(c, blend_int(con, "tarspace", 0), on_bone);
    if (k->owner_space == CON_SPACE_CUSTOM || k->target_space == CON_SPACE_CUSTOM) { // the Custom space's object, bone
        BlendRef so = blend_deref(con, "space_object");
        int si = blend_ok(so) ? ptrmap_get(&c->ob_map, so.p) : -1;
        if (si >= 0 && c->obs[si].tl >= 0) {
            snprintf(k->space_obj, sizeof k->space_obj, "%s", c->s->objects[c->obs[si].tl].name);
            blend_str(con, "space_subtarget", k->space_bone, sizeof k->space_bone);
        } else if (blend_ok(so)) {
            con_approx(c, "o objeto do espaço Custom ficou fora da importação");
        }
    }
    // Custom space without its object: Blender marks the constraint invalid and leaves it out (Auto-Rig Pro has some)
    if ((blend_int(con, "ownspace", 0) == BSPACE_CUSTOM || blend_int(con, "tarspace", 0) == BSPACE_CUSTOM) &&
        !blend_ok(blend_deref(con, "space_object")))
        k->enabled = false;
    bool approx = false;
    if (t != CON_ARMATURE && t != CON_LIMIT_LOCATION && t != CON_LIMIT_ROTATION && t != CON_LIMIT_SCALE &&
        t != CON_MAINTAIN_VOLUME && t != CON_SPLINE_IK && t != CON_CAMERA_SOLVER)
        set_target(c, k, d, owner_tl, on_bone);
    int df = blend_int(d, "flag", 0);
    switch (t) {
    case CON_IK: {
        int chain = blend_int(d, "rootbone", 0);
        k->chain = chain < 0 ? 0 : chain;
        int it = blend_int(d, "iterations", 500);
        k->iterations = it < 1 ? 1 : it > 10000 ? 10000 : it;
        k->use_tail = (df & IK_TIP) != 0;
        k->stretch = (df & IK_STRETCH) != 0;
        k->ik_solver = IK_SOLVER_STANDARD; // Blender's legacy solver (an iTaSC armature solves with it too)
        k->ik_use_location = (df & IK_POS) != 0;
        k->ik_use_rotation = (df & IK_ROT) != 0;
        k->ik_weight = blend_float(d, "weight", 1.0f);
        k->ik_orient_weight = blend_float(d, "orientweight", 1.0f);
        if (k->ik_use_location && k->ik_use_rotation) con_approx(c, "IK com posição e rotação do alvo"); // both goals: near Blender's, not the same
        if (blend_int(d, "type", 0) != 0) con_approx(c, "IK do tipo Distância"); // Limit Distance IK
        BlendRef pole = blend_deref(d, "poletar");
        if (blend_is(pole, "Object")) {
            char pn[TL_BONE_NAME_LEN];
            if (target_name(c, pole, owner_tl, on_bone, pn, sizeof pn) && strcmp(pn, k->target_obj) == 0) {
                blend_str(d, "polesubtarget", k->pole, sizeof k->pole);
                k->pole_angle = blend_float(d, "poleangle", 0.0f); // the Standard solver reads Blender's angle as it is
                if (!k->pole[0]) con_approx(c, "um objeto como polo"); // an object as the pole
            } else {
                con_approx(c, "polo noutro objeto que não o do alvo"); // a pole in another object than the target
            }
        }
        if (!k->target[0] && !k->target_obj[0]) con_approx(c, "IK sem alvo"); // targetless IK
        break;
    }
    case CON_COPY_LOCATION:
        for (int i = 0; i < 3; i++) {
            k->axis[i] = (df & (1 << i)) != 0;
            k->invert[i] = (df & (16 << i)) != 0;
        }
        k->offset = (df & 128) != 0;
        break;
    case CON_COPY_ROTATION: {
        for (int i = 0; i < 3; i++) {
            k->axis[i] = (df & (1 << i)) != 0;
            k->invert[i] = (df & (16 << i)) != 0;
        }
        int mix = blend_int(d, "mix_mode", ROTLIKE_MIX_REPLACE);
        k->mix = (uint8_t)(mix >= ROTLIKE_MIX_REPLACE && mix <= ROTLIKE_MIX_AFTER ? mix : ROTLIKE_MIX_REPLACE); // same values
        k->offset = false;
        int eo = blend_int(d, "euler_order", 0);
        k->euler_order = (uint8_t)(eo > 0 && eo < ROT_ORDER_COUNT ? eo : 0);
        break;
    }
    case CON_COPY_SCALE:
        for (int i = 0; i < 3; i++) k->axis[i] = (df & (1 << i)) != 0;
        k->offset = (df & SIZELIKE_OFFSET) != 0;
        k->scale_add = !(df & SIZELIKE_MULTIPLY); // Blender's use_add (it counts with the offset: 2.7's additive one)
        k->uniform = (df & SIZELIKE_UNIFORM) != 0;
        k->power = blend_float(d, "power", 1.0f);
        if (k->power <= 0.0f) con_approx(c, "potência 0"); // Tlender reads 0 as 1
        break;
    case CON_COPY_TRANSFORMS: {
        int mix = blend_int(d, "mix_mode", 0);
        k->mix = (uint8_t)(mix >= COPYXF_REPLACE && mix <= COPYXF_AFTER_FULL ? mix : COPYXF_REPLACE); // same values
        k->remove_shear = (df & TRANSLIKE_REMOVE_TARGET_SHEAR) != 0;
        break;
    }
    case CON_DAMPED_TRACK: k->track = blend_int(d, "trackflag", 1); break;
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_SCALE: {
        static const char* lo[3] = { "xmin", "ymin", "zmin" };
        static const char* hi[3] = { "xmax", "ymax", "zmax" };
        k->limit_transform = (blend_int(d, "flag2", 0) & LIMIT_TRANSFORM) != 0; // as the file has it (Blender's default: off)
        for (int i = 0; i < 3; i++) {
            bool use_min = (df & (1 << (2 * i))) != 0, use_max = (df & (2 << (2 * i))) != 0;
            k->axis[i] = use_min || use_max;
            k->min[i] = use_min ? blend_float(d, lo[i], 0.0f) : -1e30f;
            k->max[i] = use_max ? blend_float(d, hi[i], 0.0f) : 1e30f;
        }
        break;
    }
    case CON_LIMIT_ROTATION: {
        static const char* lo[3] = { "xmin", "ymin", "zmin" };
        static const char* hi[3] = { "xmax", "ymax", "zmax" };
        for (int i = 0; i < 3; i++) {
            k->axis[i] = (df & (1 << i)) != 0;
            k->min[i] = blend_float(d, lo[i], 0.0f);
            k->max[i] = blend_float(d, hi[i], 0.0f);
        }
        int eo = blend_int(d, "euler_order", 0);
        k->euler_order = (uint8_t)(eo > 0 && eo < ROT_ORDER_COUNT ? eo : 0);
        k->wrap_limit = c->f->version >= 402 && !(df & LIMIT_ROT_LEGACY); // Blender 4.2 made older files legacy
        k->limit_transform = (blend_int(d, "flag2", 0) & LIMIT_TRANSFORM) != 0;
        break;
    }
    case CON_STRETCH_TO: {
        int vol = blend_int(d, "volmode", 0), plane = blend_int(d, "plane", 0), sflag = blend_int(d, "flag", 0);
        k->volume_mode = (uint8_t)(vol >= 0 && vol <= 3 ? vol : 0);
        k->volume = blend_float(d, "bulge", 1.0f);
        k->rest_length = blend_float(d, "orglength", 0.0f);
        k->stretch_keep = plane == 0 ? 1 : plane == 2 ? 2 : 0; // Blender: PLANE_X 0, SWING_Y 1, PLANE_Z 2
        k->bulge_min_on = (sflag & 1) != 0; // STRETCHTOCON_USE_BULGE_MIN / MAX (measured in 5.3)
        k->bulge_max_on = (sflag & 2) != 0;
        k->bulge_min = blend_float(d, "bulge_min", 1.0f);
        k->bulge_max = blend_float(d, "bulge_max", 1.0f);
        k->bulge_smooth = blend_float(d, "bulge_smooth", 0.0f);
        break;
    }
    case CON_CHILD_OF: {
        k->childof.channels = (uint16_t)(df & CHILDOF_ALL);
        k->childof.set_inverse = (df & CHILDOF_SET_INVERSE) != 0;
        float m[16];
        if (blend_floats(d, "invmat", m, 16) == 16) memcpy(k->childof.inverse.m, m, sizeof m);
        break;
    }
    case CON_ARMATURE: {
        const char* names[TL_CON_LIST_MAX];
        char buf[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
        float w[TL_CON_LIST_MAX];
        int n = 0;
        for (BlendRef tg = blend_list_first(d, "targets"); blend_ok(tg); tg = blend_list_next(tg)) {
            if (n >= TL_CON_LIST_MAX) {
                con_approx(c, "mais alvos que o Tlender guarda");
                break;
            }
            BlendRef tar = blend_deref(tg, "tar");
            char on[TL_BONE_NAME_LEN];
            if (!blend_is(tar, "Object") || !target_name(c, tar, owner_tl, on_bone, on, sizeof on)) {
                con_approx(c, "um alvo ficou fora da importação");
                continue;
            }
            if (n == 0) snprintf(k->target_obj, sizeof k->target_obj, "%s", on);
            else if (strcmp(on, k->target_obj) != 0) con_approx(c, "alvos em mais de uma armature"); // Tlender's targets share one armature
            blend_str(tg, "subtarget", buf[n], sizeof buf[n]);
            names[n] = buf[n];
            w[n] = blend_float(tg, "weight", 1.0f);
            n++;
        }
        if (!con_list_set(k, names, n)) con_approx(c, "lista de alvos cheia");
        for (int i = 0; i < n && i < TL_CON_LIST_MAX; i++) k->list.weight[i] = w[i];
        if (df & (ARMCON_QUATERNION | ARMCON_ENVELOPE | ARMCON_CUR_LOCATION)) con_approx(c, "Armature com Preservar Volume, envelopes ou posição atual");
        break;
    }
    case CON_TRANSFORMATION: {
        int from = blend_int(d, "from", 0), to = blend_int(d, "to", 0);
        constraint_xform_set_mode(k, from >= 0 && from <= 2 ? from : 0, to >= 0 && to <= 2 ? to : 0);
        float map[3] = { 0, 1, 2 };
        blend_floats(d, "map", map, 3);
        for (int i = 0; i < 3; i++) k->xform.map[i] = (uint8_t)(map[i] >= 0 && map[i] <= 2 ? map[i] : i);
        k->xform.extrapolate = blend_int(d, "expo", 0) != 0;
        static const char* fmin[3] = { "from_min", "from_min_rot", "from_min_scale" };
        static const char* fmax[3] = { "from_max", "from_max_rot", "from_max_scale" };
        static const char* tmin[3] = { "to_min", "to_min_rot", "to_min_scale" };
        static const char* tmax[3] = { "to_max", "to_max_rot", "to_max_scale" };
        int fk = k->xform.from, tk = k->xform.to;
        blend_floats(d, fmin[fk], k->xform.from_min, 3);
        blend_floats(d, fmax[fk], k->xform.from_max, 3);
        blend_floats(d, tmin[tk], k->xform.to_min, 3);
        blend_floats(d, tmax[tk], k->xform.to_max, 3);
        if (tk == 0) k->xform.mix = blend_int(d, "mix_mode_loc", 0) == 1 ? MIX_REPLACE : MIX_ADD;
        else if (tk == 1) {
            int mr = blend_int(d, "mix_mode_rot", 0);
            k->xform.mix = mr == 1 ? MIX_REPLACE : mr == 2 ? MIX_BEFORE : mr == 3 ? MIX_AFTER : MIX_ADD;
        } else {
            k->xform.mix = blend_int(d, "mix_mode_scale", 0) == 1 ? MIX_MULTIPLY : MIX_REPLACE;
        }
        if (blend_int(d, "from_rotation_mode", 0) > ROT_XYZ || blend_int(d, "to_euler_order", 0) > ROT_XYZ) con_approx(c, "Transformation com outra ordem de rotação");
        break;
    }
    case CON_TRACK_TO:
        k->track = blend_int(d, "reserved1", 1);
        k->xform.up = (uint8_t)blend_int(d, "reserved2", 2);
        k->xform.target_z = (blend_int(d, "flags", 0) & 1) != 0;
        break;
    case CON_LOCKED_TRACK:
        k->track = blend_int(d, "trackflag", 1);
        k->xform.up = (uint8_t)blend_int(d, "lockflag", 2);
        break;
    case CON_LIMIT_DISTANCE:
        k->dist.distance = blend_float(d, "dist", 0.0f);
        k->dist.mode = (uint8_t)blend_int(d, "mode", 0);
        if (df & LIMITDIST_USESOFT) con_approx(c, "Limit Distance suave");
        break;
    case CON_MAINTAIN_VOLUME:
        k->vol.free_axis = (uint8_t)blend_int(d, "free_axis|flag", 1);
        k->vol.mode = (uint8_t)blend_int(d, "mode", 0);
        k->volume = blend_float(d, "volume", 1.0f);
        break;
    case CON_SPLINE_IK: {
        const char* list[TL_CON_LIST_MAX];
        for (int j = 0; j < spl_n; j++) list[j] = spl[j];
        if (!target_name(c, spl_arm, owner_tl, true, k->target_obj, sizeof k->target_obj) ||
            !con_list_set(k, list, spl_n)) {
            imp->ignored_constraints++;
            return false;
        }
        int chain = blend_int(d, "chainlen", 0);
        k->chain = chain < 0 ? 0 : chain;
        k->list.even = (df & 8) != 0; // CONSTRAINT_SPLINEIK_EVENSPLITS
        k->list.y_scale = (uint8_t)(blend_int(d, "yScaleMode", 1) % 3);
        k->list.xz_scale = (uint8_t)(blend_int(d, "xzScaleMode", 0) & 3);
        k->list.use_ctrl_rot = spl_rot;
        break;
    }
    case CON_CAMERA_SOLVER: { // bCameraSolverConstraint: the clip, CAMERASOLVER_ACTIVECLIP (1)
        k->solver.active_clip = (df & 1) != 0;
        BlendRef clip = blend_deref(d, "clip");
        if (blend_ok(clip)) bi_id_name(clip, k->solver.clip, sizeof k->solver.clip);
        imp->solver_constraints++;
        break;
    }
    case CON_ACTION: {
        int ch = blend_int(d, "type", 20);
        k->act.channel = (uint8_t)(ch >= 20 && ch <= 22 ? CONCH_LOC_X + ch - 20 : ch >= 10 && ch <= 12 ? CONCH_SCALE_X + ch - 10
                                                                          : ch >= 0 && ch <= 2 ? CONCH_ROT_X + ch : 0);
        int mix = blend_int(d, "mix_mode", ACTCON_MIX_BEFORE_SPLIT);
        static const uint8_t mixes[6] = { ACTMIX_AFTER_FULL, ACTMIX_AFTER, ACTMIX_BEFORE, ACTMIX_BEFORE_FULL,
                                          ACTMIX_AFTER_SPLIT, ACTMIX_BEFORE_SPLIT };
        k->act.mix = mix >= 0 && mix < 6 ? mixes[mix] : ACTMIX_BEFORE_SPLIT;
        k->act.min = blend_float(d, "min", 0.0f);
        k->act.max = blend_float(d, "max", 1.0f);
        k->act.frame_start = (float)blend_int(d, "start", 1);
        k->act.frame_end = (float)blend_int(d, "end", 10);
        if (df & (ACTCON_BONE_USE_OBJECT_ACTION | ACTCON_USE_EVAL_TIME)) con_approx(c, "Action pela ação do objeto ou pelo tempo de avaliação");
        BlendRef act = blend_deref(d, "act");
        if (blend_is(act, "bAction")) {
            int slot = blend_int(d, "action_slot_handle", 0);
            int owner = -1;
            for (int i = 0; i < c->ob_count; i++)
                if (c->obs[i].tl == owner_tl) owner = i;
            int ai = import_action(c, act, slot, !blend_has(d, "action_slot_handle"), owner >= 0 ? &c->obs[owner] : NULL);
            if (ai >= 0) snprintf(k->act.action, sizeof k->act.action, "%s", c->s->actions[ai].name);
        }
        break;
    }
    default: break;
    }
    if (approx) con_approx(c, "aproximada");
    imp->constraints++;
    return true;
}

// ---------------------------------------------------------------------------
// Custom properties
// ---------------------------------------------------------------------------

static void import_props(Ctx* c, BlendRef group, BlendRef sys, int object, const char* bone);

void bi_import_props_of(Ctx* c, BlendRef props, BlendRef sys, int object, const char* bone) {
    import_props(c, props, sys, object, bone);
}

void bi_import_texts(Ctx* c) {
    const BlendFile* f = c->f;
    for (int b = 0; b < f->block_count; b++) {
        if (f->blocks[b].code != BLEND_CODE('T', 'X', 0, 0)) continue;
        BlendRef t = blend_ref_block(f, &f->blocks[b], 0);
        if (!blend_is(t, "Text")) continue;
        char name[BLEND_NAME_LEN];
        bi_id_name(t, name, sizeof name);
        if (rig_prop_find_in(c->s, TL_OWNER_SCENE, TL_PROP_TEXT, "", name) >= 0) continue;
        size_t cap = 1024, len = 0;
        char* body = malloc(cap);
        int nline = 0;
        for (BlendRef l = blend_list_first(t, "lines"); body && blend_ok(l); l = blend_list_next(l), nline++) {
            size_t avail = 0;
            const uint8_t* s = blend_ptr_data(l, "line", &avail);
            size_t n = s ? strnlen((const char*)s, avail) : 0;
            if (len + n + 2 > cap) {
                while (len + n + 2 > cap) cap *= 2;
                char* q = realloc(body, cap);
                if (!q) break;
                body = q;
            }
            if (nline) body[len++] = '\n'; // (empty lines at the start count too)
            memcpy(body + len, s, n);
            len += n;
        }
        int pi = rig_prop_add_in(c->s, TL_OWNER_SCENE, TL_PROP_TEXT, "", name, PROP_STRING);
        if (pi >= 0 && body) {
            CustomProp* cp = &c->s->rig.props[pi];
            cp->pflags = PROPF_NO_UI;
            cp->list_len = blend_int(t, "flags", 0);
            size_t avail = 0;
            const uint8_t* fp = blend_ptr_data(t, "filepath|name", &avail);
            if (fp) snprintf(cp->desc, sizeof cp->desc, "%.*s", (int)strnlen((const char*)fp, avail), (const char*)fp);
            rig_prop_set_data(c->s, pi, body, (uint32_t)len);
        }
        free(body);
    }
}

void bi_import_scene_props(Ctx* c, BlendRef sce) {
    BlendRef id = blend_member(sce, "id");
    import_props(c, blend_deref(id, "properties"), blend_deref(id, "system_properties"), TL_OWNER_SCENE, "");
    // Cycles' group, kept with what the file has (read into the render settings by import_render): an empty one marks
    // a scene that had none (its settings at Cycles' defaults), so the exporter writes only what changed
    if (rig_prop_find(c->s, TL_OWNER_SCENE, "", "cycles") < 0) {
        int pi = rig_prop_add_in(c->s, TL_OWNER_SCENE, "", "", "cycles", PROP_GROUP);
        if (pi >= 0) c->s->rig.props[pi].pflags = PROPF_NO_UI | (blend_has(id, "system_properties") ? PROPF_SYSTEM : 0);
    }
}

// Blender's IDProperty types (DNA_ID.h: eIDPropertyType) and string subtypes
enum { IDP_STRING = 0, IDP_INT = 1, IDP_FLOAT = 2, IDP_ARRAY = 5, IDP_GROUP = 6, IDP_ID = 7, IDP_DOUBLE = 8,
       IDP_IDPARRAY = 9, IDP_BOOLEAN = 10, IDP_STRING_SUB_BYTE = 1 };
#define PROP_DEPTH_MAX 16

static double idp_double(BlendRef d) {
    uint32_t u[2] = { (uint32_t)blend_int(d, "val", 0), (uint32_t)blend_int(d, "val2", 0) };
    double v;
    memcpy(&v, u, 8);
    return v;
}

// The UI data of a property (limits, default, description, subtype) when the file has it; PROPF_NO_UI otherwise.
static void import_prop_ui(BlendRef p, CustomProp* cp, int type, int elem) {
    uint64_t ui = blend_ptr(p, "ui_data", 0);
    const char* st = type == IDP_STRING ? "IDPropertyUIDataString" : type == IDP_ID ? "IDPropertyUIDataID"
                   : elem == IDP_BOOLEAN ? "IDPropertyUIDataBool" : elem == IDP_INT ? "IDPropertyUIDataInt"
                   : (elem == IDP_FLOAT || elem == IDP_DOUBLE) ? "IDPropertyUIDataFloat" : NULL;
    BlendRef u = ui && st ? blend_ref_addr_in(p, ui, st) : blend_null();
    if (!blend_ok(u)) {
        cp->pflags |= PROPF_NO_UI;
        if (cp->type == PROP_FLOAT) { // Blender's: no hard limits, 0..1 on the slider
            cp->min = -1e30f;
            cp->max = 1e30f;
        }
        return;
    }
    BlendRef base = blend_member(u, "base");
    blend_str(base, "description", cp->desc, sizeof cp->desc);
    if (blend_ptr(base, "description", 0)) cp->pflags |= PROPF_DESC;
    cp->sub_ui = (uint8_t)blend_int(base, "rna_subtype", 0);
    if (elem == IDP_INT || elem == IDP_FLOAT || elem == IDP_DOUBLE) {
        cp->min = (float)fmax(blend_num(u, "min", 0, cp->min), -3.4028234663852886e38);
        cp->max = (float)fmin(blend_num(u, "max", 0, cp->max), 3.4028234663852886e38);
        cp->soft_min = (float)fmax(blend_num(u, "soft_min", 0, cp->soft_min), -3.4028234663852886e38);
        cp->soft_max = (float)fmin(blend_num(u, "soft_max", 0, cp->soft_max), 3.4028234663852886e38);
    }
    if (type != IDP_STRING && type != IDP_ID) cp->def = (float)blend_num(u, "default_value", 0, cp->def);
    if (blend_has(u, "step")) cp->step = (float)blend_num(u, "step", 0, 0);
    if (blend_has(u, "precision")) cp->precision = (uint8_t)blend_int(u, "precision", 0);
}

// An int property's enum items (4.1+) into its data: identifier, name, description, value, icon, each ended by 0x1f,
// the item by 0x1e
static void import_prop_enum(Ctx* c, BlendRef p, int pi) {
    uint64_t ui = blend_ptr(p, "ui_data", 0);
    BlendRef u = ui ? blend_ref_addr_in(p, ui, "IDPropertyUIDataInt") : blend_null();
    int n = blend_int(u, "enum_items_num", 0);
    if (!blend_ok(u) || n <= 0 || n > 4096) return;
    size_t cap = 256, len = 0;
    char* out = malloc(cap);
    for (int i = 0; out && i < n; i++) {
        BlendRef it = blend_deref_index(u, "enum_items", (size_t)i);
        if (!blend_ok(it)) break;
        static const char* const fields[3] = { "identifier", "name", "description" };
        char part[1200] = "";
        size_t pl = 0;
        for (int k = 0; k < 3; k++) {
            size_t avail = 0;
            const uint8_t* t = blend_ptr_data(it, fields[k], &avail);
            size_t sl = t ? strnlen((const char*)t, avail) : 0;
            if (sl > 380) sl = 380;
            memcpy(part + pl, t ? (const char*)t : "", sl);
            pl += sl;
            part[pl++] = 0x1f;
        }
        pl += (size_t)snprintf(part + pl, sizeof part - pl, "%d", blend_int(it, "value", i));
        part[pl++] = 0x1f;
        pl += (size_t)snprintf(part + pl, sizeof part - pl, "%d", blend_int(it, "icon", 0));
        part[pl++] = 0x1e;
        if (len + pl + 1 > cap) {
            while (len + pl + 1 > cap) cap *= 2;
            char* q = realloc(out, cap);
            if (!q) break;
            out = q;
        }
        memcpy(out + len, part, pl);
        len += pl;
    }
    if (out && len) rig_prop_set_data(c->s, pi, out, (uint32_t)len);
    free(out);
}

// The name of the ID a pointer points at ("Cube"), its two letters in *code; false when it is not an ID.
static bool idp_id_name(BlendRef ctx, uint64_t addr, char* out, size_t cap, uint16_t* code) {
    const BlendStruct* st = blend_struct_by_name(ctx.f, "ID");
    size_t off = 0;
    const BlendBlock* bl = addr ? blend_block_at(ctx.f, addr, &off) : NULL;
    if (!st || !bl || off != 0 || bl->len < (size_t)st->size) return false;
    BlendRef id = { ctx.f, st, (uint8_t*)bl->data, bl };
    char full[260];
    blend_str(id, "name", full, sizeof full);
    if (strlen(full) < 2) return false;
    *code = (uint16_t)((uint8_t)full[0] | (uint8_t)full[1] << 8);
    snprintf(out, cap, "%s", full + 2);
    return true;
}

static void import_prop_list(Ctx* c, BlendRef group, int object, const char* bone, const char* path, uint8_t pflags,
                             int depth, const char* owner);

// One IDProperty (and what it holds) as a property of the owner inside `path` ("" = the owner's own).
static void import_prop(Ctx* c, BlendRef p, int object, const char* bone, const char* path, uint8_t pflags, int depth,
                        const char* owner) {
    BlendImport* imp = c->imp;
    char name[260];
    blend_str(p, "name", name, sizeof name);
    int type = blend_int(p, "type", -1);
    if (!path[0] && (strcmp(name, "_RNA_UI") == 0 || strncmp(name, "_tl_", 4) == 0)) return; // read elsewhere
    int tl = type == IDP_INT ? PROP_INT : (type == IDP_FLOAT || type == IDP_DOUBLE) ? PROP_FLOAT : type == IDP_BOOLEAN ? PROP_BOOL
           : type == IDP_STRING ? PROP_STRING : type == IDP_ARRAY ? PROP_ARRAY : type == IDP_GROUP ? PROP_GROUP
           : type == IDP_IDPARRAY ? PROP_LIST : type == IDP_ID ? PROP_ID : -1;
    BlendRef d = blend_member(p, "data");
    int len = blend_int(p, "len", 0);
    int sub = blend_int(p, "subtype", 0);
    if (tl == PROP_ARRAY && sub != IDP_INT && sub != IDP_FLOAT && sub != IDP_DOUBLE && sub != IDP_BOOLEAN) tl = -1;
    if (tl < 0 || (!path[0] && prop_type_is_number(tl) && rig_prop_name_reserved(name))) {
        imp->ignored_props++;
        bi_lost(imp, "property", owner, "%s%s: %s", path, name, tl < 0 ? "tipo sem equivalente" : "nome reservado");
        return;
    }
    int pi = rig_prop_add_in(c->s, object, bone, path, name, tl);
    if (pi < 0) {
        imp->ignored_props++;
        bi_lost(imp, "property", owner, "%s%s: caminho longo demais", path, name);
        return;
    }
    CustomProp* cp = &c->s->rig.props[pi];
    cp->pflags = pflags;
    cp->idflag = (uint16_t)blend_int(p, "flag", 0);
    cp->min = -1e30f;
    cp->max = 1e30f;
    cp->soft_min = 0.0f;
    cp->soft_max = tl == PROP_INT ? 10.0f : 1.0f;
    cp->def = 0.0f;
    switch (tl) {
    case PROP_INT:
    case PROP_BOOL: {
        int v = blend_int(d, "val", 0);
        cp->value = (float)v;
        if (v != (int)(float)v) {
            cp->pflags |= PROPF_EXACT;
            cp->exact = v;
        }
        import_prop_ui(p, cp, type, type);
        if (tl == PROP_INT) import_prop_enum(c, p, pi);
        break;
    }
    case PROP_FLOAT: {
        double v;
        if (type == IDP_FLOAT) {
            int bits = blend_int(d, "val", 0);
            float f;
            memcpy(&f, &bits, 4);
            v = f;
            cp->pflags |= PROPF_SINGLE;
        } else {
            v = idp_double(d);
            if ((double)(float)v != v) {
                cp->pflags |= PROPF_EXACT;
                cp->exact = v;
            }
        }
        cp->value = (float)v;
        import_prop_ui(p, cp, type, type);
        break;
    }
    case PROP_STRING: {
        size_t avail = 0;
        const uint8_t* t = blend_ptr_data(d, "pointer", &avail);
        size_t n = t ? (len > 0 && (size_t)len <= avail ? (size_t)len : avail) : 0;
        if (sub == IDP_STRING_SUB_BYTE) cp->pflags |= PROPF_BYTES;
        else while (n && t[n - 1] == 0) n--; // the text's own zero
        if (n) rig_prop_set_data(c->s, pi, t, (uint32_t)n);
        import_prop_ui(p, cp, type, type);
        break;
    }
    case PROP_ARRAY: {
        size_t avail = 0;
        const uint8_t* t = blend_ptr_data(d, "pointer", &avail);
        int es = sub == IDP_DOUBLE ? 8 : sub == IDP_BOOLEAN ? 1 : 4;
        int n = t && len > 0 ? (int)((size_t)len * (size_t)es <= avail ? (size_t)len : avail / (size_t)es) : 0;
        cp->sub = (uint8_t)(sub == IDP_INT ? PROP_INT : sub == IDP_BOOLEAN ? PROP_BOOL : PROP_FLOAT);
        if (sub == IDP_FLOAT) cp->pflags |= PROPF_SINGLE;
        double* v = n ? malloc(sizeof *v * (size_t)n) : NULL;
        for (int k = 0; v && k < n; k++) {
            const uint8_t* e = t + (size_t)k * (size_t)es;
            if (sub == IDP_DOUBLE) {
                uint32_t u[2] = { (uint32_t)blend_read_i32(c->f, e), (uint32_t)blend_read_i32(c->f, e + 4) };
                if (c->f->big_endian) { uint32_t x = u[0]; u[0] = u[1]; u[1] = x; }
                memcpy(&v[k], u, 8);
            } else if (sub == IDP_FLOAT) {
                v[k] = blend_read_f32(c->f, e);
            } else if (sub == IDP_BOOLEAN) {
                v[k] = e[0] != 0;
            } else {
                v[k] = blend_read_i32(c->f, e);
            }
        }
        if (v) rig_prop_set_array(c->s, pi, v, n);
        free(v);
        import_prop_ui(p, cp, type, sub);
        break;
    }
    case PROP_ID: {
        char id[260];
        uint16_t code = 0;
        if (idp_id_name(p, blend_ptr(d, "pointer", 0), id, sizeof id, &code)) {
            cp->idcode = code;
            rig_prop_set_text(c->s, pi, id);
        } else { // no datablock: the kind its UI data allows
            uint64_t ui = blend_ptr(p, "ui_data", 0);
            BlendRef u = ui ? blend_ref_addr_in(p, ui, "IDPropertyUIDataID") : blend_null();
            if (blend_ok(u)) cp->idcode = (uint16_t)blend_int(u, "id_type", 0);
        }
        import_prop_ui(p, cp, type, type);
        break;
    }
    case PROP_GROUP:
    case PROP_LIST: {
        import_prop_ui(p, cp, type, type);
        char inner[TL_CURVE_PROP_LEN];
        if (depth >= PROP_DEPTH_MAX || !rig_prop_path(cp, inner, sizeof inner)) {
            bi_lost(imp, "property", owner, "%s%s: grupo fundo demais", path, name);
            break;
        }
        if (tl == PROP_GROUP) {
            import_prop_list(c, p, object, bone, inner, pflags, depth + 1, owner);
            break;
        }
        cp->list_len = len > 0 ? len : 0;
        int list_len = cp->list_len; // cp moves: the groups inside add properties (the array grows)
        uint64_t arr = blend_ptr(d, "pointer", 0);
        BlendRef first = arr ? blend_ref_addr_in(p, arr, "IDProperty") : blend_null();
        for (int k = 0; blend_ok(first) && k < list_len; k++) {
            if ((size_t)(k + 1) * (size_t)first.st->size > first.block->len) break;
            BlendRef e = first;
            e.p = (uint8_t*)first.block->data + (size_t)k * (size_t)first.st->size;
            char el[TL_CURVE_PROP_LEN];
            if (snprintf(el, sizeof el, "%s[%d]", inner, k) >= (int)sizeof el) break;
            if (blend_int(e, "type", -1) == IDP_GROUP) import_prop_list(c, e, object, bone, el, pflags, depth + 1, owner);
        }
        cp = &c->s->rig.props[pi];
        break;
    }
    default: break;
    }
    imp->props++;
}

// The properties of a group (an IDP_GROUP) inside `path`
static void import_prop_list(Ctx* c, BlendRef group, int object, const char* bone, const char* path, uint8_t pflags,
                             int depth, const char* owner) {
    if (!blend_ok(group) || blend_int(group, "type", -1) != IDP_GROUP) return;
    BlendRef data = blend_member(group, "data");
    for (BlendRef p = blend_list_first(data, "group"); blend_ok(p); p = blend_list_next(p))
        import_prop(c, p, object, bone, path, pflags, depth, owner);
}

// An owner's custom properties: Blender's properties and (5.x) system_properties, every kind (numbers, texts, arrays,
// groups, lists of groups, references)
static void import_props(Ctx* c, BlendRef group, BlendRef sys, int object, const char* bone) {
    char owner[160];
    snprintf(owner, sizeof owner, "%s%s%s", object >= 0 ? c->s->objects[object].name : "Scene", bone && bone[0] ? "/" : "",
             bone ? bone : "");
    import_prop_list(c, group, object, bone, "", 0, 0, owner);
    import_prop_list(c, sys, object, bone, "", PROPF_SYSTEM, 0, owner);
}

// ---------------------------------------------------------------------------
// Drivers
// ---------------------------------------------------------------------------

static int map_transform(int chan) {
    if (chan >= 0 && chan <= 5) return chan;      // location, rotation X Y Z
    if (chan >= 6 && chan <= 8) return chan + 1;  // scale
    if (chan == 9) return DT_SCALE_AVG;
    if (chan == 10) return DT_ROT_W;
    return DT_LOC_X;
}

static int map_dspace(int flag) {
    if (!(flag & DTAR_FLAG_LOCALSPACE)) return DSPACE_WORLD;
    return (flag & DTAR_FLAG_LOCAL_CONSTS) ? DSPACE_LOCAL : DSPACE_TRANSFORM;
}

// A Blender path's trailing element as its index: "location[1]", "scale.y" (a vector's component by name: for a
// quaternion w is 0), 'pose.bones["B"].rotation_euler[2]'. The path keeps what comes before.
static int path_split_index(char* path) {
    size_t len = strlen(path);
    if (len > 3 && path[len - 1] == ']' && path[len - 2] >= '0' && path[len - 2] <= '9') {
        char* br = strrchr(path, '[');
        if (br && br[1] != '"') {
            int index = atoi(br + 1);
            *br = '\0';
            return index;
        }
    }
    if (len > 2 && path[len - 2] == '.' && strchr("xyzw", path[len - 1])) {
        char comp = path[len - 1];
        path[len - 2] = '\0';
        bool quat = len >= 21 && strcmp(path + len - 2 - 19, "rotation_quaternion") == 0;
        if (quat) return comp == 'w' ? 0 : comp == 'x' ? 1 : comp == 'y' ? 2 : 3;
        return comp == 'x' ? 0 : comp == 'y' ? 1 : comp == 'z' ? 2 : 3;
    }
    return 0;
}

// The object and slot of the first object that uses a material (its node inputs are seen from there)
static bool material_user(Ctx* c, const void* ma, int* owner, int* slot) {
    int idx = ptrmap_get(&c->mat_map, ma);
    int mi = idx >= 0 && idx < c->imp->material_count ? c->imp->materials[idx].tl_material : -1;
    if (mi < 0) return false;
    for (int k = 0; k < c->s->object_count; k++)
        for (int j = 0; j < c->s->objects[k].slot_count && j < TL_MAX_SLOTS; j++)
            if (c->s->objects[k].mat_slots[j] == mi) {
                *owner = k;
                *slot = j;
                return true;
            }
    return false;
}

// The Tlender object of an ID a driver names (its data, its material...) and the prefix that makes the ID's paths
// the object's (animprop.h): "data.", "material_slots[0].material."; TL_OWNER_SCENE for the scene and the World.
// -1 when Tlender has no such owner. bones: the Armature's bones["x"] paths (become the bone's).
static int id_owner(Ctx* c, BlendRef id, char* prefix, size_t cap, bool* armature) {
    prefix[0] = '\0';
    *armature = false;
    if (blend_is(id, "Scene")) return TL_OWNER_SCENE;
    if (blend_is(id, "World")) {
        snprintf(prefix, cap, "world.");
        return TL_OWNER_SCENE;
    }
    if (blend_is(id, "Object")) {
        int oi = ptrmap_get(&c->ob_map, id.p);
        return oi >= 0 ? c->obs[oi].tl : -1;
    }
    if (blend_is(id, "Material")) {
        int owner = -1, slot = -1;
        if (!material_user(c, id.p, &owner, &slot)) return -1;
        snprintf(prefix, cap, "material_slots[%d].material.", slot);
        return owner;
    }
    if (blend_is(id, "bNodeTree")) { // a material's or the World's own tree
        if (blend_deref(blend_deref(c->scene, "world"), "nodetree").p == id.p) {
            snprintf(prefix, cap, "world.node_tree.");
            return TL_OWNER_SCENE;
        }
        for (int i = 0; i < c->f->block_count; i++) {
            if (c->f->blocks[i].code != BLEND_CODE('M', 'A', 0, 0)) continue;
            BlendRef ma = blend_ref_block(c->f, &c->f->blocks[i], 0);
            int owner = -1, slot = -1;
            if (blend_deref(ma, "nodetree").p != id.p) continue;
            if (!material_user(c, ma.p, &owner, &slot)) return -1;
            snprintf(prefix, cap, "material_slots[%d].material.node_tree.", slot);
            return owner;
        }
        return -1;
    }
    bool data = blend_is(id, "Camera") || blend_is(id, "Light") || blend_is(id, "Lamp") || blend_is(id, "bArmature");
    bool key = blend_is(id, "Key");
    if (!data && !key) return -1;
    for (int i = 0; i < c->ob_count; i++) {
        if (c->obs[i].tl < 0) continue;
        if (key ? mesh_key(c->obs[i].ob).p != id.p : blend_deref(c->obs[i].ob, "data").p != id.p) continue;
        if (blend_is(id, "bArmature")) *armature = true;
        else if (data) snprintf(prefix, cap, "data.");
        return c->obs[i].tl;
    }
    return -1;
}

// An Armature's bones["x"].<prop> as the bone's Tlender property ("data.bbone_easein", "hide"); false otherwise.
static bool armature_bone_path(const char* path, char* bone, size_t bcap, char* prop, size_t pcap) {
    if (strncmp(path, "bones[\"", 7) != 0) return false;
    const char* p = quoted(path + 7, bone, bcap);
    if (!p || p[0] != ']' || p[1] != '.') return false;
    p += 2;
    if (strcmp(p, "hide") == 0) snprintf(prop, pcap, "hide");
    else if (bbone_prop_index(p) >= 0 || strcmp(p, "bbone_scalein") == 0 || strcmp(p, "bbone_scaleout") == 0)
        snprintf(prop, pcap, "data.%s", p);
    else return false;
    return true;
}

// A Single Property (or Context Property) source: the path of an owner (an object or TL_OWNER_SCENE) and its
// prefix, into the target's channel; v may turn into a Transform Channel (a quaternion bone's Euler).
static bool sp_target(Ctx* c, int owner, const char* id_prefix, bool armature, const char* rna_path, DriverVar* v, DriverTarget* t) {
    char path[600];
    snprintf(path, sizeof path, "%s", rna_path);
    int index = path_split_index(path);
    t->bone[0] = '\0';
    t->object = owner;
    t->channel = CH_PROP;
    AnimPropRef pref;
    if (armature) { // the Armature's bones (rest values, visibility)
        char prop[TL_CURVE_PROP_LEN];
        if (strncmp(path, "bones[\"", 7) == 0 && (strcmp(path + strlen(path) - 13, "bbone_scalein") == 0 || strcmp(path + strlen(path) - 14, "bbone_scaleout") == 0)) {
            size_t l = strlen(path);
            snprintf(path + l, sizeof path - l, "[%d]", index);
        }
        if (!armature_bone_path(path, t->bone, sizeof t->bone, prop, sizeof prop)) return false;
        snprintf(t->prop, sizeof t->prop, "%s", prop);
        return rig_prop_resolve(c->s, owner, t->bone, t->prop, &pref);
    }
    PathRef r;
    if (owner == TL_OWNER_SCENE || id_prefix[0] || !parse_path(path, index, &r)) { // any other animatable property (animprop.h)
        char full[700], tp[TL_CURVE_PROP_LEN];
        snprintf(full, sizeof full, "%s%s", id_prefix, path);
        if (tl_prop_path(c, owner, full, index, tp, sizeof tp, &pref)) {
            snprintf(t->prop, sizeof t->prop, "%s", tp);
            return true;
        }
        if (strlen(full) >= sizeof t->prop || !rig_prop_resolve(c->s, owner, "", full, &pref)) return false; // frame_current...
        snprintf(t->prop, sizeof t->prop, "%s", full);
        return true;
    }
    snprintf(t->bone, sizeof t->bone, "%s", r.bone);
    int ch;
    char prop[TL_CURVE_PROP_LEN];
    if (path_channel(c->s, t->object, &r, &ch, prop, sizeof prop)) {
        t->channel = ch;
        snprintf(t->prop, sizeof t->prop, "%s", prop);
        return ch != CH_PROP || rig_channel_ptr(c->s, t->object, t->bone, ch, prop) || rig_prop_resolve(c->s, t->object, t->bone, prop, &pref) ||
               (!t->bone[0] && animprop_resolve(c->s, t->object, prop, &pref));
    }
    if (r.bone[0] && r.kind == PK_ROT_EULER && r.index >= 0 && r.index < 3) {
        // A bone's Euler channel: the transform channel of its own rotation (Tlender bones keep a quaternion)
        v->type = DVAR_TRANSFORM;
        v->rot_mode = DROT_EULER;
        t->transform = DT_ROT_X + r.index;
        t->space = DSPACE_TRANSFORM;
        return true;
    }
    return false;
}

// A driver variable's target (object and bone, and for Single Property the channel); false when Tlender can't read it.
static bool driver_target(Ctx* c, BlendRef tg, int var_type, DriverVar* v, int k) {
    DriverTarget* t = &v->t[k];
    t->object = -1;
    char path[512];
    blend_str(tg, "rna_path", path, sizeof path);
    if (var_type == BDVAR_CONTEXT_PROP) { // the active scene's property (the view layer's are not kept)
        if (blend_int(tg, "context_property", DTAR_CONTEXT_PROPERTY_ACTIVE_SCENE) != DTAR_CONTEXT_PROPERTY_ACTIVE_SCENE) return false;
        return sp_target(c, TL_OWNER_SCENE, "", false, path, v, t);
    }
    BlendRef id = blend_deref(tg, "id");
    char prefix[64];
    bool armature = false;
    int owner = id_owner(c, id, prefix, sizeof prefix, &armature);
    if (owner == -1) return false;
    if (var_type == BDVAR_SINGLE_PROP) return sp_target(c, owner, prefix, armature, path, v, t);
    if (owner < 0 || !blend_is(id, "Object")) return false; // Transform Channel, distances: an object
    t->object = owner;
    blend_str(tg, "pchan_name", t->bone, sizeof t->bone);
    t->space = map_dspace(blend_int(tg, "flag", 0));
    if (var_type == BDVAR_TRANSFORM) t->transform = map_transform(blend_int(tg, "transChan", 0));
    return true;
}

static void import_driver_into(Ctx* c, BlendRef fc, int owner, const char* bone, int ch, const char* prop);

// A driver of an expanded group's input, on one of the inputs that took its value: Blender's int / boolean group input
// cuts the value (an IntFactor 0..1 "Iris" of the FNAF 2 eyes: location*2 = 0.96 gives 0)
static void import_fan_driver(Ctx* c, BlendRef fc, int owner, const char* prop, const BlendFan* fan) {
    import_driver_into(c, fc, owner, "", CH_PROP, prop);
    int di = rig_driver_find(c->s, owner, "", CH_PROP, prop);
    if (di < 0) return;
    Driver* d = &c->s->rig.drivers[di];
    d->round = fan->round;
    d->round_lo = fan->lo;
    d->round_hi = fan->hi;
}

// The hair object made from the particle system of a Particle System modifier of the object (blend_import_hair.c
// makes one per hair system, in the order of the systems), -1
static int particle_hair_object(Ctx* c, ObInfo* o, const char* mod_name) {
    BlendRef psys = blend_null();
    for (BlendRef m = blend_list_first(o->ob, "modifiers"); blend_ok(m); m = blend_list_next(m)) {
        char n[80];
        BlendRef md = blend_has(m, "type") ? m : blend_member(m, "modifier"); // each modifier's own struct
        blend_str(md, "name", n, sizeof n);
        if (blend_int(md, "type", 0) == 19 && strcmp(n, mod_name) == 0) psys = blend_deref(m, "psys");
    }
    if (!blend_ok(psys)) return -1;
    int k = 0;
    for (BlendRef ps = blend_list_first(o->ob, "particlesystem"); blend_ok(ps); ps = blend_list_next(ps)) {
        if (ps.p == psys.p) break;
        if (blend_int(blend_deref(ps, "part"), "type", 0) == 2) k++; // PART_HAIR
    }
    if (blend_int(blend_deref(psys, "part"), "type", 0) != 2) return -1;
    const char* surface = c->s->objects[o->tl].name;
    for (int i = 0; i < c->s->object_count; i++) {
        const Object* h = &c->s->objects[i];
        if (h->type != OBJ_HAIR || h->hair < 0 || h->hair >= c->s->hair_cap) continue;
        if (strcmp(c->s->hairs[h->hair].surface, surface) == 0 && k-- == 0) return i;
    }
    return -1;
}

// Whether the file's object has a modifier of that name
static bool modifier_named(ObInfo* o, const char* name) {
    for (BlendRef m = blend_list_first(o->ob, "modifiers"); blend_ok(m); m = blend_list_next(m)) {
        char n[80];
        BlendRef md = blend_has(m, "type") ? m : blend_member(m, "modifier");
        if (strcmp(blend_str(md, "name", n, sizeof n), name) == 0) return true;
    }
    return false;
}

static void import_drivers(Ctx* c, ObInfo* o, BlendRef adt) {
    BlendImport* imp = c->imp;
    for (BlendRef fc = blend_list_first(adt, "drivers"); blend_ok(fc); fc = blend_list_next(fc)) {
        BlendRef drv = blend_deref(fc, "driver");
        char path[512];
        blend_str(fc, "rna_path", path, sizeof path);
        PathRef r;
        int ch;
        char prop[TL_CURVE_PROP_LEN];
        if (blend_ok(drv) && !parse_path(path, blend_int(fc, "array_index", 0), &r)) {
            // any other animatable property of the object (animprop.h)
            AnimPropRef pref;
            char mname[80];
            const char* q = strncmp(path, "modifiers[\"", 11) == 0 ? quoted(path + 11, mname, sizeof mname) : NULL;
            int hair = q && (strcmp(q, "].show_viewport") == 0 || strcmp(q, "].show_render") == 0) ? particle_hair_object(c, o, mname) : -1;
            static char fans[TL_PROP_FANS][TL_CURVE_PROP_LEN];
            BlendFan info[TL_PROP_FANS];
            int nfan = 0;
            if (tl_prop_path(c, o->tl, path, blend_int(fc, "array_index", 0), prop, sizeof prop, &pref))
                import_driver_into(c, fc, o->tl, "", CH_PROP, prop);
            else if ((nfan = tl_prop_fans(c, o->tl, path, blend_int(fc, "array_index", 0), fans, info, TL_PROP_FANS)) > 0)
                for (int k = 0; k < nfan; k++) import_fan_driver(c, fc, o->tl, fans[k], &info[k]); // a group's input
            else if (hair >= 0) // a hair particle system's switch: the hair object's (rig.h)
                import_driver_into(c, fc, hair, "", CH_PROP, q + 2);
            else {
                imp->ignored_drivers++;
                bool gone = q && !modifier_named(o, mname);
                bi_lost(imp, "driver", c->s->objects[o->tl].name, "%s[%d] (%s)", path, blend_int(fc, "array_index", 0),
                        gone ? "o modificador não existe no arquivo: inválido também no Blender"
                        : (blend_int(drv, "flag", 0) & DRIVER_FLAG_INVALID) ? "inválido também no Blender" : "caminho sem equivalente");
            }
            continue;
        }
        if (!blend_ok(drv) || !path_channel(c->s, o->tl, &r, &ch, prop, sizeof prop) ||
            (r.kind == PK_ROT_EULER && !r.bone[0] && o->rotmode != ROT_XYZ) ||
            (r.kind == PK_ROT_QUAT && blend_int(pose_channel(o->ob, r.bone), "rotmode", ROT_QUAT) != ROT_QUAT)) {
            imp->ignored_drivers++;
            bi_lost(imp, "driver", c->s->objects[o->tl].name, "%s[%d] (%s)", path, blend_int(fc, "array_index", 0),
                    !blend_ok(drv) ? "sem dados" : r.kind == PK_ROT_EULER || r.kind == PK_ROT_QUAT ? "sem efeito no Blender: o osso usa outro modo de rotação"
                    : r.kind == PK_CON_PROP ? "propriedade da restrição sem equivalente" : "canal sem equivalente");
            continue;
        }
        import_driver_into(c, fc, o->tl, r.bone, ch, prop[0] ? prop : NULL);
    }
}

// The drivers of an Armature's own data (Rigify's rubber tweak drives bones["x"].bbone_easein): the bones of the
// object using it
static void import_armature_drivers(Ctx* c, ObInfo* o, BlendRef adt) {
    BlendImport* imp = c->imp;
    for (BlendRef fc = blend_list_first(adt, "drivers"); blend_ok(fc); fc = blend_list_next(fc)) {
        char path[520], bone[TL_BONE_NAME_LEN], prop[TL_CURVE_PROP_LEN];
        blend_str(fc, "rna_path", path, sizeof path);
        int index = blend_int(fc, "array_index", 0);
        if (strcmp(path + (strlen(path) > 13 ? strlen(path) - 13 : 0), "bbone_scalein") == 0 ||
            strcmp(path + (strlen(path) > 14 ? strlen(path) - 14 : 0), "bbone_scaleout") == 0) {
            size_t l = strlen(path);
            snprintf(path + l, sizeof path - l, "[%d]", index);
        }
        AnimPropRef r;
        char dpath[TL_CURVE_PROP_LEN + 8];
        snprintf(dpath, sizeof dpath, "data.%s", path);
        if (blend_ok(blend_deref(fc, "driver")) && strncmp(path, "collections", 11) == 0 && strlen(dpath) < TL_CURVE_PROP_LEN &&
            animprop_resolve(c->s, o->tl, dpath, &r)) { // a bone collection's visibility (animprop.c)
            import_driver_into(c, fc, o->tl, "", CH_PROP, dpath);
            continue;
        }
        if (!blend_ok(blend_deref(fc, "driver")) || !armature_bone_path(path, bone, sizeof bone, prop, sizeof prop) ||
            !rig_prop_resolve(c->s, o->tl, bone, prop, &r)) {
            imp->ignored_drivers++;
            bi_lost(imp, "driver", c->s->objects[o->tl].name, "(Armature) %s[%d] (caminho sem equivalente)", path, index);
            continue;
        }
        import_driver_into(c, fc, o->tl, bone, CH_PROP, prop);
    }
}

// A driver F-curve of the file onto a Tlender channel (owner: an object or TL_OWNER_SCENE)
static void import_driver_into(Ctx* c, BlendRef fc, int owner, const char* bone, int ch, const char* prop) {
    BlendImport* imp = c->imp;
    BlendRef drv = blend_deref(fc, "driver");
    {
        int di = rig_driver_add(c->s, owner, bone, ch, prop);
        if (di < 0) return;
        Driver* d = &c->s->rig.drivers[di];
        int type = blend_int(drv, "type", BDRIVER_PYTHON);
        d->type = type == BDRIVER_AVERAGE ? DRIVER_AVERAGE : type == BDRIVER_SUM ? DRIVER_SUM : type == BDRIVER_MIN ? DRIVER_MIN
                : type == BDRIVER_MAX ? DRIVER_MAX : DRIVER_EXPR;
        blend_str(drv, "expression", d->expr, sizeof d->expr);
        d->var_count = 0;
        d->enabled = !(blend_int(fc, "flag", 0) & FCURVE_MUTED);
        d->use_self = (blend_int(drv, "flag", 0) & DRIVER_FLAG_USE_SELF) != 0;
        d->invalid = (blend_int(drv, "flag", 0) & DRIVER_FLAG_INVALID) != 0;
        bool approx = false;
        for (BlendRef var = blend_list_first(drv, "variables"); blend_ok(var); var = blend_list_next(var)) {
            if (d->var_count >= TL_DRIVER_VARS) {
                approx = true;
                char fp[300];
                blend_str(fc, "rna_path", fp, sizeof fp);
                bi_lost(imp, "driver-var", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene",
                        "%s: mais de %d variáveis", fp, TL_DRIVER_VARS);
                break;
            }
            DriverVar* v = &d->vars[d->var_count];
            memset(v, 0, sizeof *v);
            blend_str(var, "name", v->name, sizeof v->name);
            int vt = blend_int(var, "type", 0);
            v->type = vt == BDVAR_ROT_DIFF ? DVAR_ROT_DIFF : vt == BDVAR_LOC_DIFF ? DVAR_DISTANCE
                    : vt == BDVAR_TRANSFORM ? DVAR_TRANSFORM : vt == BDVAR_CONTEXT_PROP ? DVAR_CONTEXT : DVAR_SINGLE_PROP;
            if (vt > BDVAR_CONTEXT_PROP) { // a type of a newer Blender
                approx = true;
                char fp[300];
                blend_str(fc, "rna_path", fp, sizeof fp);
                bi_lost(imp, "driver-var", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene",
                        "%s: variável %s de contexto (tipo %d)", fp, v->name, vt);
            }
            const BlendStruct* tst = blend_struct_by_name(c->f, "DriverTarget");
            const BlendField* tf = blend_field(c->f, var.st, "targets");
            int nt = vt == BDVAR_ROT_DIFF || vt == BDVAR_LOC_DIFF ? 2 : 1;
            for (int k = 0; k < nt && tst && tf; k++) {
                BlendRef tg = { c->f, tst, var.p + tf->offset + (size_t)tst->size * (size_t)k, var.block };
                if (!driver_target(c, tg, vt, v, k)) {
                    approx = true;
                    char tp[300], fp[300], idn[BLEND_NAME_LEN + 8];
                    BlendRef tid = blend_deref(tg, "id");
                    blend_str(tg, "rna_path", tp, sizeof tp);
                    blend_str(fc, "rna_path", fp, sizeof fp);
                    bi_lost(imp, "driver-var", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene",
                            "%s: variável %s (tipo %d) alvo %s%s%s %s (%s)", fp, v->name, vt,
                            blend_ok(tid) && tid.st ? tid.st->name : "-", blend_ok(tid) ? ":" : "",
                            blend_ok(tid) ? bi_id_name(tid, idn, sizeof idn) : "", tp,
                            !blend_ok(tid) && vt != BDVAR_CONTEXT_PROP ? "sem alvo: inválida também no Blender, vale 0" : "não lido");
                }
                if (k == 0 && vt == BDVAR_TRANSFORM) {
                    int rm = blend_int(tg, "rotation_mode", DTAR_ROTMODE_AUTO);
                    // Blender's: Auto, the six orders, quaternion, swing and twist X / Y / Z
                    v->rot_mode = rm == DTAR_ROTMODE_QUATERNION ? DROT_QUATERNION
                                : rm == DTAR_ROTMODE_SWING_TWIST_X ? DROT_SWING_TWIST_X
                                : rm == DTAR_ROTMODE_SWING_TWIST_Y ? DROT_SWING_TWIST_Y
                                : rm == DTAR_ROTMODE_SWING_TWIST_Y + 1 ? DROT_SWING_TWIST_Z
                                : rm >= 1 && rm <= 6 ? DROT_EULER_XYZ + (rm - 1) : DROT_EULER;
                    if (rm > DTAR_ROTMODE_SWING_TWIST_Y + 1) approx = true;
                }
            }
            for (int k = nt; k < 2; k++) v->t[k] = v->t[0];
            d->var_count++;
        }
        // Use Self: each `self...` of the expression reads that property of the driven channel's owner (a hidden variable)
        if (d->use_self && d->type == DRIVER_EXPR) {
            char refs[TL_DRIVER_VARS][TL_DRIVER_VAR_LEN];
            int nr = driver_expr_self_refs(d->expr, refs, TL_DRIVER_VARS);
            char fp[300];
            blend_str(fc, "rna_path", fp, sizeof fp);
            for (int i = 0; i < nr; i++) {
                // the path after "self", as Blender's, relative to the owner (the pose bone of a bone's channel)
                char rel[200], bpath[300];
                const char* r = refs[i] + 4;
                if (*r == '.') r++;
                size_t n = 0;
                for (; *r && n + 1 < sizeof rel; r++) rel[n++] = *r == '\'' ? '"' : *r;
                rel[n] = '\0';
                if (bone && bone[0]) snprintf(bpath, sizeof bpath, "pose.bones[\"%s\"]%s%s", bone, rel[0] == '[' ? "" : ".", rel);
                else snprintf(bpath, sizeof bpath, "%s", rel);
                DriverVar* v = d->var_count < TL_DRIVER_VARS ? &d->vars[d->var_count] : NULL;
                if (v) {
                    memset(v, 0, sizeof *v);
                    snprintf(v->name, sizeof v->name, "%s", refs[i]);
                    v->type = DVAR_SINGLE_PROP;
                    v->flags = DVARF_SELF;
                }
                if (!v || owner < 0 || strlen(refs[i]) >= TL_DRIVER_VAR_LEN - 1 || !sp_target(c, owner, "", false, bpath, v, &v->t[0])) {
                    approx = true;
                    bi_lost(imp, "driver-var", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene",
                            "%s: %s (use_self) não lido", fp, refs[i]);
                    continue;
                }
                v->t[1] = v->t[0];
                d->var_count++;
            }
        }
        if (d->type == DRIVER_EXPR) { // Tlender's expressions are a subset of Python
            const char* names[TL_DRIVER_VARS];
            for (int i = 0; i < d->var_count; i++) names[i] = d->vars[i].name;
            DriverExpr e;
            char err[128];
            if (!driver_expr_compile(d->expr, names, d->var_count, &e, err, sizeof err)) {
                imp->bad_expressions++;
                char fp[300];
                blend_str(fc, "rna_path", fp, sizeof fp);
                bi_lost(imp, "driver-expr", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene",
                        "%s: \"%s\" (%s)", fp, d->expr, err);
            }
        }
        FCurve curve;
        if (read_fcurve(c, fc, &curve, d)) {
            fcurve_free(&d->curve);
            curve.channel = CH_LOC_X;
            d->curve = curve;
            d->use_curve = true;
        } else {
            fcurve_free(&curve);
        }
        if (approx) imp->approx_drivers++;
        imp->drivers++;
    }
}

// Animated properties of another ID (bi_id_animation in blend_import_internal.h)
void bi_id_animation(Ctx* c, int owner, BlendRef adt, const char* prefix) {
    BlendImport* imp = c->imp;
    if (!blend_ok(adt) || !c->opt.animation) return;
    BlendRef act = blend_deref(adt, "action");
    if (blend_is(act, "bAction")) {
        BlendRef* fcs = NULL;
        int n = action_fcurves(act, blend_int(adt, "slot_handle|binding_handle", 0), false, &fcs);
        for (int i = 0; i < n; i++) {
            char rel[512], path[700], tp[TL_CURVE_PROP_LEN];
            blend_str(fcs[i], "rna_path", rel, sizeof rel);
            snprintf(path, sizeof path, "%s%s", prefix, rel);
            AnimPropRef r;
            if (!tl_prop_path(c, owner, path, blend_int(fcs[i], "array_index", 0), tp, sizeof tp, &r)) {
                imp->ignored_fcurves++;
                bi_lost(imp, "fcurve", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene", "%s[%d] (caminho sem equivalente)",
                        path, blend_int(fcs[i], "array_index", 0));
                continue;
            }
            FCurve fc;
            if (!read_fcurve(c, fcs[i], &fc, NULL)) {
                fcurve_free(&fc);
                continue;
            }
            enum_keys_from_blender(&r, &fc);
            Action* a = owner == TL_OWNER_SCENE ? animprop_scene_action(c->s, true) : anim_object_action(c->s, owner, 0, true);
            FCurve* dst = a ? action_ensure_curve(a, "", CH_PROP, tp) : NULL;
            if (!dst || dst->count) {
                fcurve_free(&fc);
                continue;
            }
            fcurve_free(dst);
            *dst = fc; // the keys move into the action's curve
            snprintf(dst->bone, sizeof dst->bone, "%s", "");
            snprintf(dst->prop, sizeof dst->prop, "%s", tp);
            dst->channel = CH_PROP;
            action_touch(a);
            imp->fcurves++;
            imp->keyframes += dst->count;
        }
        free(fcs);
    }
    for (BlendRef fc = blend_list_first(adt, "drivers"); blend_ok(fc); fc = blend_list_next(fc)) {
        char rel[512], path[700], tp[TL_CURVE_PROP_LEN];
        blend_str(fc, "rna_path", rel, sizeof rel);
        snprintf(path, sizeof path, "%s%s", prefix, rel);
        AnimPropRef r;
        static char fans[TL_PROP_FANS][TL_CURVE_PROP_LEN];
        BlendFan info[TL_PROP_FANS];
        int nfan = 0;
        if (blend_ok(blend_deref(fc, "driver")) && !tl_prop_path(c, owner, path, blend_int(fc, "array_index", 0), tp, sizeof tp, &r) &&
            (nfan = tl_prop_fans(c, owner, path, blend_int(fc, "array_index", 0), fans, info, TL_PROP_FANS)) > 0) {
            for (int k = 0; k < nfan; k++) import_fan_driver(c, fc, owner, fans[k], &info[k]); // a group's input
            continue;
        }
        if (!blend_ok(blend_deref(fc, "driver")) ||
            !tl_prop_path(c, owner, path, blend_int(fc, "array_index", 0), tp, sizeof tp, &r)) {
            imp->ignored_drivers++;
            bi_lost(imp, "driver", owner >= 0 && owner < c->s->object_count ? c->s->objects[owner].name : "Scene", "%s[%d] (caminho sem equivalente)",
                    path, blend_int(fc, "array_index", 0));
            continue;
        }
        import_driver_into(c, fc, owner, "", CH_PROP, tp);
    }
}

// ---------------------------------------------------------------------------
// Per object
// ---------------------------------------------------------------------------

static const char* modifier_type_label(int type) {
    static const char* names[] = {
        "", "Subdivision Surface", "Lattice", "Curve", "Build", "Mirror", "Decimate", "Wave", "Armature", "Hook",
        "Soft Body", "Boolean", "Array", "Edge Split", "Displace", "UV Project", "Smooth", "Cast", "Mesh Deform",
        "Particle System", "Particle Instance", "Explode", "Cloth", "Collision", "Bevel", "Shrinkwrap", "Fluidsim",
        "Mask", "Simple Deform", "Multiresolution", "Surface", "Smoke", "Shape Key", "Solidify", "Screw", "Warp",
        "Vertex Weight Edit", "Vertex Weight Mix", "Vertex Weight Proximity", "Ocean", "Dynamic Paint", "Remesh", "Skin",
        "Laplacian Smooth", "Triangulate", "UV Warp", "Mesh Cache", "Laplacian Deform", "Wireframe", "Data Transfer",
        "Normal Edit", "Corrective Smooth", "Mesh Sequence Cache", "Surface Deform", "Weighted Normal", "Weld", "Fluid",
        "Geometry Nodes", "Mesh to Volume", "Volume Displace", "Volume to Mesh",
    };
    return type > 0 && type < (int)(sizeof names / sizeof names[0]) ? names[type] : "Modifier";
}

static void import_modifiers(Ctx* c, ObInfo* o) {
    BlendImport* imp = c->imp;
    Object* t = &c->s->objects[o->tl];
    bool first = true, have_armature = false;
    const BlendStruct* armst = blend_struct_by_name(c->f, "ArmatureModifierData");
    for (BlendRef m = blend_list_first(o->ob, "modifiers"); blend_ok(m); m = blend_list_next(m), first = false) {
        // The list holds each modifier's own struct, which starts with the ModifierData
        BlendRef md = blend_has(m, "type") ? m : blend_member(m, "modifier");
        int type = blend_int(md, "type", 0);
        if (type == 19 || o->type == BOB_CURVES) continue; // particle systems and the hair's nodes: blend_import_hair.c
        if (type == BMOD_ARMATURE && c->opt.armatures && t->type == OBJ_MESH && !have_armature && armst) {
            // no armature in it: Blender's does nothing (the FNAF rigs of NovaBandit have an empty one before the real one)
            if (!blend_ptr((BlendRef){ c->f, armst, m.p, m.block }, "object", 0)) continue;
            have_armature = true;
            if (!(blend_int(md, "mode", 1) & BMOD_MODE_REALTIME)) { // off in the viewport: left out
                imp->ignored_modifiers++;
                continue;
            }
            t->deform_modifier = true;
            blend_str(md, "name", t->deform_name, sizeof t->deform_name);
            BlendRef am = { c->f, armst, m.p, m.block };
            BlendRef arm = blend_deref(am, "object");
            int ai = ptrmap_get(&c->ob_map, arm.p);
            t->deform_armature = ai >= 0 && c->obs[ai].tl >= 0 && c->s->objects[c->obs[ai].tl].type == OBJ_ARMATURE
                                     ? c->obs[ai].tl : -1;
            int df = blend_int(am, "deformflag", ARM_DEF_VGROUP);
            char grp[68];
            blend_str(am, "defgrp_name", grp, sizeof grp);
            t->deform_preserve_volume = (df & ARM_DEF_QUATERNION) != 0;
            // Envelopes or a vertex group mask: Tlender skins by groups only
            if ((df & ARM_DEF_ENVELOPE) || !(df & ARM_DEF_VGROUP) || grp[0]) {
                imp->approx_modifiers++;
                bi_lost(imp, "modifier-approx", t->name, "\"%s\" (Armature %s)", t->deform_name,
                        grp[0] ? "com máscara de grupo de vértices" : (df & ARM_DEF_ENVELOPE) ? "com envelopes" : "sem grupos de vértices");
            }
            // its place in the stack (the modifiers before it run first, as in Blender)
            Modifier am2;
            modifier_defaults(&am2, MOD_ARMATURE);
            am2.object = o->tl;
            snprintf(am2.name, sizeof am2.name, "%s", t->deform_name);
            int amode = blend_int(md, "mode", 3);
            am2.flags = (amode & 1 ? MODF_VIEWPORT : 0) | (amode & 2 ? MODF_RENDER : 0) | (amode & 4 ? MODF_EDITMODE : 0) | MODF_EXPANDED;
            mods_append_loaded(c->s, &am2);
            continue;
        }
        // Shade Auto Smooth (4.1+): the mesh's auto smooth
        if (type == BMOD_NODES && (blend_int(md, "mode", 1) & BMOD_MODE_REALTIME) && bi_smooth_by_angle(c, m, t)) continue;
        // Geometry Nodes (M2e): its group read into the scene's groups (the nodes Tlender has; the others in the report)
        if (type == BMOD_NODES && t->type == OBJ_MESH && bi_geonodes_modifier(c, m, md, o->tl)) continue;
        // Weighted Normal: the mesh's (a vertex group is not read; off in the viewport: left out)
        const BlendStruct* wnst = blend_struct_by_name(c->f, "WeightedNormalModifierData");
        if (type == BMOD_WEIGHTED_NORMAL && wnst && t->type == OBJ_MESH && t->mesh >= 0 &&
            (blend_int(md, "mode", 1) & BMOD_MODE_REALTIME)) {
            BlendRef wm = { c->f, wnst, m.p, m.block };
            MeshWeightedNormal wn;
            mesh_wnormal_defaults(&wn);
            wn.on = true;
            int wmode = blend_int(wm, "mode", 0), wflag = blend_int(wm, "flag", 0);
            wn.mode = (uint8_t)(wmode >= 0 && wmode <= 2 ? wmode : 0);
            wn.weight = blend_int(wm, "weight", 50);
            wn.thresh = blend_float(wm, "thresh", 0.01f);
            wn.keep_sharp = (wflag & 1) != 0;
            wn.face_influence = (wflag & 4) != 0;
            char grp[68];
            blend_str(wm, "defgrp_name", grp, sizeof grp);
            if (grp[0]) imp->approx_modifiers++; // the vertex group
            mesh_set_wnormal(&c->s->meshes[t->mesh], &wn);
            continue;
        }
        // a mesh object whose mesh is in a library (an override, M6b): the rig is set when its data comes
        if (type == BMOD_ARMATURE && t->type == OBJ_EMPTY && o->type == BOB_MESH) continue;
        bool approx = false;
        if (t->type == OBJ_MESH && bi_import_modifier(c, o->tl, m, md, type, &approx)) {
            if (approx) imp->approx_modifiers++;
            continue;
        }
        imp->ignored_modifiers++;
        bi_note_type(imp->ignored_types, sizeof imp->ignored_types, modifier_type_label(type));
        {
            char mn[64];
            blend_str(md, "name", mn, sizeof mn);
            bi_lost(imp, "modifier", t->name, "\"%s\" (%s)", mn, modifier_type_label(type));
        }
    }
}

// The armature data's Bone of a name (its pose channel may not point at it: Blender 5.3 restores that on load)
static BlendRef find_bone_ref(BlendRef first, const char* name, int depth) {
    for (BlendRef r = first; blend_ok(r) && depth < 200; r = blend_list_next(r)) {
        char nm[TL_BONE_NAME_LEN];
        if (strcmp(blend_str(r, "name", nm, sizeof nm), name) == 0) return r;
        BlendRef in = find_bone_ref(blend_list_first(r, "childbase"), name, depth + 1);
        if (blend_ok(in)) return in;
    }
    return blend_null();
}

static void import_pose(Ctx* c, ObInfo* o) {
    Object* t = &c->s->objects[o->tl];
    Armature* a = object_armature(c->s, t);
    if (!a) return;
    BlendRef pose = blend_deref(o->ob, "pose");
    for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
        char name[TL_BONE_NAME_LEN];
        blend_str(pc, "name", name, sizeof name);
        int bi = armature_find_bone(a, name);
        if (bi < 0) continue;
        Bone* b = &a->bones[bi];
        float loc[3] = { 0 }, size[3] = { 1, 1, 1 }, eul[3] = { 0 }, quat[4] = { 1, 0, 0, 0 }, axis[3] = { 0, 1, 0 };
        blend_floats(pc, "loc", loc, 3);
        blend_floats(pc, "size", size, 3);
        blend_floats(pc, "eul", eul, 3);
        blend_floats(pc, "quat", quat, 4);
        blend_floats(pc, "rotAxis", axis, 3);
        int mode = blend_int(pc, "rotmode", ROT_QUAT);
        b->rot_order = (uint8_t)(mode > 0 && mode < ROT_ORDER_COUNT ? mode : 0); // the constraints' "Auto" order
        b->loc = v3(loc[0], loc[1], loc[2]);
        b->scale = v3(size[0], size[1], size[2]);
        if (mode == ROT_QUAT) {
            memcpy(b->quat, quat, sizeof b->quat);
        } else {
            double r[3][3];
            bi_rotation_mat3(mode, eul, quat, axis, blend_float(pc, "rotAngle", 0.0f), r);
            bi_mat3_to_quat(r, b->quat);
        }
        int lock = blend_int(pc, "protectflag", 0);
        for (int k = 0; k < 3; k++) {
            b->lock_loc[k] = (lock & (1 << k)) != 0;
            b->lock_rot[k] = (lock & (8 << k)) != 0;
            b->lock_scale[k] = (lock & (64 << k)) != 0;
        }
        // IK settings (bPoseChannel.ikflag: no X/Y/Z DOF 1, 2, 4; X/Y/Z limits 8, 16, 32)
        int ikflag = blend_int(pc, "ikflag", 0);
        b->ik_lock = (uint8_t)(ikflag & 7);
        b->ik_limit = (uint8_t)((ikflag >> 3) & 7);
        float lmin[3] = { -TL_PI, -TL_PI, -TL_PI }, lmax[3] = { TL_PI, TL_PI, TL_PI }, stiff[3] = { 0, 0, 0 };
        blend_floats(pc, "limitmin", lmin, 3);
        blend_floats(pc, "limitmax", lmax, 3);
        blend_floats(pc, "stiffness", stiff, 3);
        for (int k = 0; k < 3; k++) {
            b->ik_min[k] = lmin[k];
            b->ik_max[k] = lmax[k];
            b->ik_stiffness[k] = stiff[k];
        }
        b->ik_stretch = blend_float(pc, "ikstretch", 0.0f);
        read_bbone_curve(pc, &b->bbone_pose, 0.0f);
        // Colors: the pose bone's (4.0+; it wins over the bone's) or, before 4.0, the bone group's (Blender's
        // versioning turns them into bone colors)
        if (blend_has(pc, "color")) {
            b->pose_color = read_bone_color(blend_member(pc, "color"), b->pose_color_custom);
        } else {
            int gi = blend_int(pc, "agrp_index", 0), k = 1;
            BlendRef grp = blend_list_first(pose, "agroups");
            while (blend_ok(grp) && k < gi) grp = blend_list_next(grp), k++;
            int cc = gi > 0 && blend_ok(grp) ? blend_int(grp, "customCol", 0) : 0;
            if (cc == -1) {
                b->color = TL_BONE_COLOR_CUSTOM;
                read_wire_color(blend_member(grp, "cs"), b->color_custom);
            } else if (cc > 0 && cc < TL_BONE_COLORS) {
                b->color = cc;
            }
        }
        // Custom shape: the object (built already, under its Tlender name), the bone it is drawn at and its offsets
        BlendRef cust = blend_deref(pc, "custom");
        int si = blend_is(cust, "Object") ? ptrmap_get(&c->ob_map, cust.p) : -1;
        bool drawable = si >= 0 && (c->obs[si].type == BOB_MESH || c->obs[si].type == BOB_EMPTY); // curves, text...: not
        if (drawable && c->obs[si].tl >= 0)
            snprintf(b->shape_object, sizeof b->shape_object, "%s", c->s->objects[c->obs[si].tl].name);
        else if (blend_ok(cust))
            c->imp->ignored_shapes++;
        BlendRef ctx_bone = blend_deref(pc, "custom_tx");
        if (blend_ok(ctx_bone)) blend_str(ctx_bone, "name", b->shape_xform, sizeof b->shape_xform);
        float sc[3] = { 1, 1, 1 };
        if (blend_floats(pc, "custom_scale_xyz", sc, 3) < 3) sc[0] = sc[1] = sc[2] = blend_float(pc, "custom_scale", 1.0f);
        b->shape_scale_xyz = v3(sc[0], sc[1], sc[2]);
        float tr[3] = { 0 }, rot[3] = { 0 };
        blend_floats(pc, "custom_translation", tr, 3);
        blend_floats(pc, "custom_rotation_euler", rot, 3);
        b->shape_offset = v3(tr[0], tr[1], tr[2]);
        b->shape_rotation = v3(rot[0], rot[1], rot[2]);
        b->shape_bone_length = !(blend_int(pc, "drawflag", 0) & PCHAN_DRAW_NO_CUSTOM_BONE_SIZE);
        b->shape_wire_width = blend_float(pc, "custom_shape_wire_width", 1.0f);
        // Constraints
        b->con_count = 0;
        for (BlendRef con = blend_list_first(pc, "constraints"); blend_ok(con); con = blend_list_next(con)) {
            if (b->con_count >= TL_BONE_MAX_CONSTRAINTS) {
                c->imp->ignored_constraints++;
                continue;
            }
            BoneConstraint k;
            if (convert_constraint(c, con, &k, o->tl, a, bi)) {
                a = object_armature(c->s, &c->s->objects[o->tl]); // importing an Action may grow the arrays
                b = &a->bones[bi];
                b->cons[b->con_count++] = k;
            }
        }
        import_props(c, blend_deref(pc, "prop"), blend_deref(pc, "system_properties"), o->tl, b->name);
        BlendRef bdata = blend_deref(pc, "bone"); // the armature's Bone: its own properties
        if (!blend_ok(bdata)) bdata = find_bone_ref(blend_list_first(blend_deref(o->ob, "data"), "bonebase"), b->name, 0); // (5.3)
        if (blend_ok(bdata)) {
            char owner[TL_BONE_NAME_LEN];
            snprintf(owner, sizeof owner, "%c%s", TL_PROP_EDIT_BONE, b->name);
            import_props(c, blend_deref(bdata, "prop"), blend_deref(bdata, "system_properties"), o->tl, owner);
        }
    }
    a->revision++;
    armature_update(a);
}

static void import_object_constraints(Ctx* c, ObInfo* o) {
    for (BlendRef con = blend_list_first(o->ob, "constraints"); blend_ok(con); con = blend_list_next(con)) {
        BoneConstraint k;
        if (!convert_constraint(c, con, &k, o->tl, NULL, -1)) continue;
        int idx = rig_ocon_add(c->s, o->tl, k.type);
        if (idx < 0) {
            c->imp->ignored_constraints++;
            continue;
        }
        c->s->rig.ocons[idx].c = k;
    }
}

// --- NLA (plan item M4a) -------------------------------------------------------------------------------------------------
// Blender's values: NlaStrip.blendmode, .extendmode, .flag and .type, NlaTrack.flag, AnimData.flag
enum { BNLA_REPLACE = 0, BNLA_ADD = 1, BNLA_SUBTRACT = 2, BNLA_MULTIPLY = 3, BNLA_COMBINE = 4 };
enum { BNLA_EXTEND_HOLD = 0, BNLA_EXTEND_HOLD_FORWARD = 1, BNLA_EXTEND_NOTHING = 2 };
enum {
    BNLA_STRIP_SELECT = 1 << 1, BNLA_STRIP_USR_INFLUENCE = 1 << 5, BNLA_STRIP_USR_TIME = 1 << 6,
    BNLA_STRIP_USR_TIME_CYCLIC = 1 << 7, BNLA_STRIP_REVERSE = 1 << 11, BNLA_STRIP_MUTED = 1 << 12
};
enum { BNLA_TRACK_SELECTED = 1 << 1, BNLA_TRACK_MUTED = 1 << 2, BNLA_TRACK_SOLO = 1 << 3, BNLA_TRACK_PROTECTED = 1 << 4 };
enum { BADT_NLA_EVAL_OFF = 1 << 1, BADT_NLA_EDIT_ON = 1 << 2 };

static int map_nla_blend(int m) {
    switch (m) {
    case BNLA_ADD: return NLA_BLEND_ADD;
    case BNLA_SUBTRACT: return NLA_BLEND_SUBTRACT;
    case BNLA_MULTIPLY: return NLA_BLEND_MULTIPLY;
    case BNLA_COMBINE: return NLA_BLEND_COMBINE;
    default: return NLA_BLEND_REPLACE;
    }
}

static int map_nla_extend(int m) {
    return m == BNLA_EXTEND_NOTHING ? NLA_EXTEND_NOTHING : m == BNLA_EXTEND_HOLD_FORWARD ? NLA_EXTEND_HOLD_FORWARD : NLA_EXTEND_HOLD;
}

// A strip's own curve ("influence", "strip_time") into dst, which keeps its name.
static void strip_curve(Ctx* c, BlendRef st, const char* path, FCurve* dst) {
    for (BlendRef fc = blend_list_first(st, "fcurves"); blend_ok(fc); fc = blend_list_next(fc)) {
        char rna[128];
        if (strcmp(blend_str(fc, "rna_path", rna, sizeof rna), path) != 0) continue;
        FCurve tmp;
        if (read_fcurve(c, fc, &tmp, NULL)) {
            free(dst->keys);
            dst->keys = tmp.keys;
            dst->count = tmp.count;
            dst->cap = tmp.cap;
            dst->pre = tmp.pre;
            dst->post = tmp.post;
            tmp.keys = NULL;
        }
        fcurve_free(&tmp);
        return;
    }
}

// The object's tracks and strips of actions. Transitions, meta strips and sound strips are not held (counted).
static void import_nla(Ctx* c, ObInfo* o, BlendRef adt) {
    BlendImport* imp = c->imp;
    bool eval_off = (blend_int(adt, "flag", 0) & BADT_NLA_EVAL_OFF) != 0;
    for (BlendRef tr = blend_list_first(adt, "nla_tracks"); blend_ok(tr); tr = blend_list_next(tr)) {
        if (!bi_list_count(tr, "strips")) continue;
        char name[TL_NLA_NAME_LEN];
        blend_str(tr, "name", name, sizeof name);
        int ti = nla_track_add(c->s, o->tl, name);
        if (ti < 0) {
            imp->ignored_nla += bi_list_count(tr, "strips");
            continue;
        }
        int tflag = blend_int(tr, "flag", 0);
        int kept = 0;
        for (BlendRef st = blend_list_first(tr, "strips"); blend_ok(st); st = blend_list_next(st)) {
            BlendRef act = blend_deref(st, "act");
            if (blend_int(st, "type", 0) != 0 || !blend_is(act, "bAction")) {
                imp->ignored_nla++;
                continue;
            }
            int ai = import_action(c, act, blend_int(st, "action_slot_handle", 0), false, o);
            if (ai < 0) {
                imp->ignored_nla++;
                continue;
            }
            NlaStrip ns;
            char sname[TL_NLA_NAME_LEN];
            nla_strip_init(&ns, blend_str(st, "name", sname, sizeof sname));
            int flag = blend_int(st, "flag", 0);
            ns.action = ai;
            ns.start = blend_float(st, "start", 1.0f);
            ns.end = blend_float(st, "end", 1.0f);
            ns.act_start = blend_float(st, "actstart", 1.0f);
            ns.act_end = blend_float(st, "actend", 1.0f);
            ns.scale = blend_float(st, "scale", 1.0f);
            ns.repeat = blend_float(st, "repeat", 1.0f);
            if (!(ns.scale > 0.0f)) ns.scale = 1.0f;
            if (!(ns.repeat > 0.0f)) ns.repeat = 1.0f;
            ns.blend_in = blend_float(st, "blendin", 0.0f);
            ns.blend_out = blend_float(st, "blendout", 0.0f);
            ns.influence = blend_float(st, "influence", 1.0f);
            ns.blend = map_nla_blend(blend_int(st, "blendmode", 0));
            ns.extend = map_nla_extend(blend_int(st, "extendmode", BNLA_EXTEND_HOLD));
            ns.mute = (flag & BNLA_STRIP_MUTED) != 0;
            ns.reversed = (flag & BNLA_STRIP_REVERSE) != 0;
            ns.select = (flag & BNLA_STRIP_SELECT) != 0;
            ns.use_influence = (flag & BNLA_STRIP_USR_INFLUENCE) != 0;
            ns.use_time = (flag & BNLA_STRIP_USR_TIME) != 0;
            ns.time_cyclic = (flag & BNLA_STRIP_USR_TIME_CYCLIC) != 0;
            if (ns.use_influence) strip_curve(c, st, "influence", &ns.influence_curve);
            if (ns.use_time) strip_curve(c, st, "strip_time", &ns.time_curve);
            if (ns.use_time && !ns.time_curve.count) ns.use_time = false;
            if (!(ns.end > ns.start)) nla_strip_update_end(&ns);
            if (nla_strip_insert(c->s, ti, &ns) < 0) {
                nla_strip_free(&ns);
                imp->ignored_nla++;
                continue;
            }
            kept++;
            imp->nla_strips++;
        }
        if (!kept) {
            nla_track_remove(c->s, ti);
            continue;
        }
        NlaTrack* t = nla_track(c->s, ti);
        t->mute = (tflag & BNLA_TRACK_MUTED) != 0 || eval_off; // "NLA evaluation off": every track muted
        t->solo = (tflag & BNLA_TRACK_SOLO) != 0;
        t->lock = (tflag & BNLA_TRACK_PROTECTED) != 0;
        t->select = (tflag & BNLA_TRACK_SELECTED) != 0;
    }
}

static void object_animation(Ctx* c, ObInfo* o) {
    BlendImport* imp = c->imp;
    BlendRef adt = blend_deref(o->ob, "adt");
    if (blend_ok(adt)) {
        import_nla(c, o, adt);
        // In tweak mode the action being edited sits in `action` and the object's own in `tmpact`: the file is read
        // as if tweak mode had been left
        bool tweak = (blend_int(adt, "flag", 0) & BADT_NLA_EDIT_ON) != 0;
        BlendRef act = blend_deref(adt, tweak ? "tmpact" : "action");
        int lib = -1;
        if (!blend_is(act, "bAction")) { // an action linked by itself (M6b): read from its library
            uint64_t a = blend_ptr(adt, tweak ? "tmpact" : "action", 0);
            act = a ? bi_linked_id(c, adt.f, a, BLEND_CODE('A', 'C', 0, 0), &lib) : blend_null();
        }
        if (blend_is(act, "bAction")) {
            int slot = blend_int(adt, tweak ? "tmp_slot_handle" : "slot_handle|binding_handle", 0);
            BiLibSave sv;
            if (lib >= 0) bi_lib_enter(c, lib, &sv);
            int ai = import_action(c, act, slot, false, o);
            if (lib >= 0) {
                bi_lib_leave(c, &sv);
                if (ai >= 0) c->imp->linked_actions++;
            }
            if (ai >= 0) c->s->objects[o->tl].layer_action[0] = ai;
            // Over an NLA stack Blender blends the action like a strip: anything but a full Replace goes to the stack
            int bm = blend_int(adt, "act_blendmode", 0), ext = blend_int(adt, "act_extendmode", BNLA_EXTEND_HOLD);
            float inf = blend_float(adt, "act_influence", 1.0f);
            if (ai >= 0 && nla_object_has(c->s, o->tl) && (bm != BNLA_REPLACE || inf < 1.0f || ext == BNLA_EXTEND_NOTHING)) {
                int ti = nla_push_down(c->s, o->tl, 0);
                NlaTrack* t = nla_track(c->s, ti);
                if (t && t->count) {
                    t->strips[0].blend = map_nla_blend(bm);
                    t->strips[0].extend = map_nla_extend(ext);
                    t->strips[0].use_influence = true;
                    t->strips[0].influence = inf < 0.0f ? 0.0f : (inf > 1.0f ? 1.0f : inf);
                    imp->nla_strips++;
                }
            }
        }
    }
    // The shape key values (the Key's action): their curves join the object's action
    BlendRef kadt = blend_deref(mesh_key(o->ob), "adt");
    BlendRef kact = blend_deref(kadt, "action");
    if (blend_is(kact, "bAction")) {
        int ki = import_action(c, kact, blend_int(kadt, "slot_handle|binding_handle", 0), false, o);
        Object* t = &c->s->objects[o->tl];
        Action* oa = scene_action(c->s, t->layer_action[0]);
        if (ki >= 0 && !oa) {
            t->layer_action[0] = ki;
        } else if (ki >= 0 && ki != t->layer_action[0]) {
            const Action* ka = &c->s->actions[ki];
            for (int i = 0; i < ka->curve_count; i++) {
                const FCurve* src = &ka->curves[i];
                FCurve* dst = action_ensure_curve(oa, src->bone, src->channel, src->prop);
                if (dst && !dst->count) {
                    char bone[TL_CURVE_BONE_LEN], prop[TL_CURVE_PROP_LEN];
                    snprintf(bone, sizeof bone, "%s", dst->bone);
                    snprintf(prop, sizeof prop, "%s", dst->prop);
                    fcurve_free(dst);
                    fcurve_copy(dst, src);
                    snprintf(dst->bone, sizeof dst->bone, "%s", bone);
                    snprintf(dst->prop, sizeof dst->prop, "%s", prop);
                }
            }
            action_touch(oa);
            if (scene_action_users(c->s, ki) == 0) scene_remove_action(c->s, ki);
        }
    }
    // Animation of the object's data (lens, energy...): its properties seen from the object, "data.<path>" (animprop.h)
    BlendRef data = blend_deref(o->ob, "data");
    if (blend_is(data, "Camera") || blend_is(data, "Light") || blend_is(data, "Lamp"))
        bi_id_animation(c, o->tl, blend_deref(data, "adt"), "data.");
}

// The animated inputs of the materials' node trees: on the first object using each material (animprop.h)
static void material_animation(Ctx* c) {
    for (int i = 0; i < c->f->block_count; i++) {
        if (c->f->blocks[i].code != BLEND_CODE('M', 'A', 0, 0)) continue;
        BlendRef ma = blend_ref_block(c->f, &c->f->blocks[i], 0);
        BlendRef adt = blend_deref(blend_deref(ma, "nodetree"), "adt");
        int idx = blend_ok(adt) ? ptrmap_get(&c->mat_map, ma.p) : -1;
        int mi = idx >= 0 && idx < c->imp->material_count ? c->imp->materials[idx].tl_material : -1;
        if (mi < 0) continue;
        int owner = -1, slot = -1;
        for (int k = 0; k < c->s->object_count && owner < 0; k++)
            for (int j = 0; j < c->s->objects[k].slot_count && j < TL_MAX_SLOTS && owner < 0; j++)
                if (c->s->objects[k].mat_slots[j] == mi) owner = k, slot = j;
        if (owner < 0) {
            BlendRef* fcs = NULL; // no object uses it: nowhere to keep its curves
            c->imp->ignored_fcurves += action_fcurves(blend_deref(adt, "action"), blend_int(adt, "slot_handle", 0), false, &fcs);
            free(fcs);
            continue;
        }
        char prefix[64];
        snprintf(prefix, sizeof prefix, "material_slots[%d].material.node_tree.", slot);
        bi_id_animation(c, owner, adt, prefix);
    }
}

void bi_rig_and_animation(Ctx* c) {
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0) continue;
        if (c->s->objects[o->tl].type == OBJ_ARMATURE) import_pose(c, o);
    }
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0) continue;
        import_object_constraints(c, o);
        import_props(c, blend_deref(blend_member(o->ob, "id"), "properties"),
                     blend_deref(blend_member(o->ob, "id"), "system_properties"), o->tl, "");
        BlendRef data = blend_deref(o->ob, "data"); // its data's (once for shared data: the first user's)
        if (blend_ok(data) && blend_has(data, "id") && ptrmap_get(&c->data_props, data.p) < 0) {
            ptrmap_set(&c->data_props, data.p, o->tl);
            BlendRef id = blend_member(data, "id");
            import_props(c, blend_deref(id, "properties"), blend_deref(id, "system_properties"), o->tl, TL_PROP_DATA);
        }
        import_modifiers(c, o);
    }
    if (c->opt.animation) {
        for (int i = 0; i < c->ob_count; i++)
            if (c->obs[i].tl >= 0) object_animation(c, &c->obs[i]);
        material_animation(c);
        if (c->opt.scene_settings) { // the scene's own curves and drivers (animprop.h), now that the objects exist
            bi_id_animation(c, TL_OWNER_SCENE, blend_deref(c->scene, "adt"), "");
            bi_id_animation(c, TL_OWNER_SCENE, blend_deref(blend_deref(blend_deref(c->scene, "world"), "nodetree"), "adt"),
                            "world.node_tree.");
        }
        for (int i = 0; i < c->ob_count; i++)
            if (c->obs[i].tl >= 0) {
                import_drivers(c, &c->obs[i], blend_deref(c->obs[i].ob, "adt"));
                import_drivers(c, &c->obs[i], blend_deref(mesh_key(c->obs[i].ob), "adt")); // the shape key values'
                BlendRef data = blend_deref(c->obs[i].ob, "data");
                bool first = blend_is(data, "bArmature") && c->s->objects[c->obs[i].tl].type == OBJ_ARMATURE;
                for (int j = 0; j < i && first; j++) first = c->obs[j].tl < 0 || blend_deref(c->obs[j].ob, "data").p != data.p;
                if (first) import_armature_drivers(c, &c->obs[i], blend_deref(data, "adt")); // the Armature's own
            }
        // Actions nobody uses (kept with a fake user): a library for the AnimGraph and the Action Editor
        for (int i = 0; i < c->f->block_count; i++) {
            if (c->f->blocks[i].code != BLEND_CODE('A', 'C', 0, 0)) continue;
            BlendRef act = blend_ref_block(c->f, &c->f->blocks[i], 0);
            int users = blend_int(blend_member(act, "id"), "us", 0);
            bool assigned = false;
            for (int o = 0; o < c->ob_count && !assigned; o++) {
                BlendRef adt = blend_deref(c->obs[o].ob, "adt");
                assigned = blend_deref(adt, "action").p == act.p;
            }
            if (assigned || users <= 0) continue;
            // referenced only by Action constraints (imported with their owner) or by nothing
            bool by_con = false;
            for (int o = 0; o < c->ob_count && !by_con; o++) {
                BlendRef pose = blend_deref(c->obs[o].ob, "pose");
                for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc) && !by_con; pc = blend_list_next(pc))
                    for (BlendRef con = blend_list_first(pc, "constraints"); blend_ok(con) && !by_con; con = blend_list_next(con))
                        by_con = blend_int(con, "type", 0) == BCON_ACTION && blend_deref(blend_deref(con, "data"), "act").p == act.p;
            }
            if (!by_con) import_action(c, act, 0, true, NULL);
        }
    }
    for (int i = 0; i < c->s->armature_cap; i++)
        if (c->s->armatures[i].used) armature_update(&c->s->armatures[i]);
    rig_touch(c->s);
}

void bi_spline_helpers(Ctx* c, bool* skip) {
    if (!c->opt.armatures) return;
    for (int i = 0; i < c->ob_count; i++) {
        if (c->obs[i].type != BOB_ARMATURE) continue;
        BlendRef pose = blend_deref(c->obs[i].ob, "pose");
        for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc))
            for (BlendRef con = blend_list_first(pc, "constraints"); blend_ok(con); con = blend_list_next(con)) {
                if (blend_int(con, "type", 0) != BCON_SPLINEIK) continue;
                BlendRef tar = blend_deref(blend_deref(con, "data"), "tar");
                int k = ptrmap_get(&c->ob_map, tar.p);
                char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
                BlendRef arm = blend_null();
                bool rot;
                if (k < 0 || !bi_spline_ik_hooks(c, tar, names, TL_CON_LIST_MAX, &arm, &rot)) continue;
                bool has_children = false;
                for (int j = 0; j < c->ob_count && !has_children; j++) has_children = c->obs[j].parent == k;
                if (!has_children) skip[k] = true;
            }
    }
}

// For the other importers (the sequencer's strips: blend_import_seq.c): a curve, and an action's curves.
bool bi_read_fcurve(Ctx* c, BlendRef fc, FCurve* out) { return read_fcurve(c, fc, out, NULL); }
int bi_action_fcurves(BlendRef act, BlendRef** out) { return action_fcurves(act, 0, true, out); }
