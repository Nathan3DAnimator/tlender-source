// Rigging of armatures: the bone constraint stack (types, Blender's defaults, target lists), bone colors and shapes,
// bone collections, mirrored bone names and Apply Visual Transform. The constraints are evaluated in rig.c.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "i18n.h"

// ---------------------------------------------------------------------------
// Names, colors, shapes
// ---------------------------------------------------------------------------

const char* constraint_type_name(int type) {
    static const char* names[CON_COUNT] = { "",
                                            N_("Cinemática inversa (IK)"),
                                            N_("Copiar localização"),
                                            N_("Copiar rotação"),
                                            N_("Copiar escala"),
                                            N_("Copiar transformações"),
                                            N_("Rastrear (Damped Track)"),
                                            N_("Limitar localização"),
                                            N_("Limitar rotação"),
                                            N_("Limitar escala"),
                                            N_("Esticar até (Stretch To)"),
                                            N_("Filho de (Child Of)"),
                                            N_("Armature (vários pais)"),
                                            N_("Transformação (mapear canais)"),
                                            N_("Rastrear até (Track To)"),
                                            N_("Rastrear travado (Locked Track)"),
                                            N_("Limitar distância"),
                                            N_("Manter volume"),
                                            N_("Action (pose por canal)"),
                                            N_("Spline IK"),
                                            N_("Solucionador de câmera (Camera Solver)") };
    return type > 0 && type < CON_COUNT ? names[type] : "";
}

const char* bone_shape_name(int shape) {
    static const char* names[BSHAPE_COUNT] = { N_("Osso"), N_("Círculo"), N_("Quadrado"), N_("Esfera"),
                                               N_("Cubo"), N_("Losango"), N_("Setas"),    N_("Cruz") };
    return shape >= 0 && shape < BSHAPE_COUNT ? names[shape] : "";
}

// Line segments of a control shape in the bone's space, the bone's length = 1 (pairs of points): rings and squares
// around the head across the bone, solids around its middle.
int bone_shape_lines(int shape, vec3* out, int cap) {
    int n = 0;
#define SEGMENT(a, b)              \
    do {                           \
        if (n + 2 <= cap) {        \
            out[n++] = (a);        \
            out[n++] = (b);        \
        }                          \
    } while (0)
    enum { RING = 32 };
    float r = 0.35f;
    switch (shape) {
    case BSHAPE_CIRCLE:
        for (int i = 0; i < RING; i++) {
            float a0 = 2.0f * TL_PI * i / RING, a1 = 2.0f * TL_PI * (i + 1) / RING;
            SEGMENT(v3(r * cosf(a0), 0, r * sinf(a0)), v3(r * cosf(a1), 0, r * sinf(a1)));
        }
        break;
    case BSHAPE_SQUARE: {
        vec3 q[4] = { v3(-r, 0, -r), v3(r, 0, -r), v3(r, 0, r), v3(-r, 0, r) };
        for (int i = 0; i < 4; i++) SEGMENT(q[i], q[(i + 1) % 4]);
        break;
    }
    case BSHAPE_SPHERE:
        for (int axis = 0; axis < 3; axis++)
            for (int i = 0; i < RING; i++) {
                float a0 = 2.0f * TL_PI * i / RING, a1 = 2.0f * TL_PI * (i + 1) / RING;
                vec3 p0, p1;
                float c0 = r * cosf(a0), s0 = r * sinf(a0), c1 = r * cosf(a1), s1 = r * sinf(a1);
                if (axis == 0) p0 = v3(0, 0.5f + c0, s0), p1 = v3(0, 0.5f + c1, s1);
                else if (axis == 1) p0 = v3(c0, 0.5f, s0), p1 = v3(c1, 0.5f, s1);
                else p0 = v3(c0, 0.5f + s0, 0), p1 = v3(c1, 0.5f + s1, 0);
                SEGMENT(p0, p1);
            }
        break;
    case BSHAPE_CUBE: {
        float h = 0.3f;
        for (int i = 0; i < 4; i++) {
            float x0 = (i & 1) ? h : -h, z0 = (i & 2) ? h : -h;
            SEGMENT(v3(x0, 0.5f - h, z0), v3(x0, 0.5f + h, z0));
            for (int top = 0; top < 2; top++) {
                float y = top ? 0.5f + h : 0.5f - h;
                if (!(i & 1)) SEGMENT(v3(-h, y, z0), v3(h, y, z0));
                if (!(i & 2)) SEGMENT(v3(x0, y, -h), v3(x0, y, h));
            }
        }
        break;
    }
    case BSHAPE_DIAMOND: {
        vec3 top = v3(0, 1, 0), bottom = v3(0, 0, 0);
        vec3 mid[4] = { v3(r, 0.5f, 0), v3(0, 0.5f, r), v3(-r, 0.5f, 0), v3(0, 0.5f, -r) };
        for (int i = 0; i < 4; i++) {
            SEGMENT(mid[i], mid[(i + 1) % 4]);
            SEGMENT(mid[i], top);
            SEGMENT(mid[i], bottom);
        }
        break;
    }
    case BSHAPE_ARROWS: // four arrows on the plane across the bone, like a move control
        for (int i = 0; i < 4; i++) {
            float a = TL_PI * 0.5f * i;
            vec3 d = v3(cosf(a), 0, sinf(a)), side = v3(-sinf(a), 0, cosf(a));
            vec3 tip = v3_scale(d, 0.6f), base = v3_scale(d, 0.15f);
            SEGMENT(base, tip);
            SEGMENT(tip, v3_add(v3_scale(d, 0.45f), v3_scale(side, 0.1f)));
            SEGMENT(tip, v3_sub(v3_scale(d, 0.45f), v3_scale(side, 0.1f)));
        }
        break;
    case BSHAPE_CROSS:
        SEGMENT(v3(-r, 0.5f, 0), v3(r, 0.5f, 0));
        SEGMENT(v3(0, 0.5f - r, 0), v3(0, 0.5f + r, 0));
        SEGMENT(v3(0, 0.5f, -r), v3(0, 0.5f, r));
        break;
    default: break;
    }
#undef SEGMENT
    return n / 2;
}

// Blender's default theme bone color sets (normal, select, active).
static const uint32_t BONE_COLORS[TL_BONE_COLORS][3] = {
    { 0, 0, 0 },
    { 0x9a0000, 0xbd1111, 0xf70a0a }, { 0xf74018, 0xf66913, 0xfa9900 }, { 0x1e9109, 0x59b70b, 0x83ef1d },
    { 0x0a3694, 0x3667df, 0x5ec1ef }, { 0xa9294e, 0xc1416a, 0xf05d91 }, { 0x430c78, 0x543aa3, 0x8764d5 },
    { 0x24785a, 0x3c9579, 0x6fb6ab }, { 0x4b707c, 0x6a8691, 0x9bc2cd }, { 0xf4c90c, 0xeec236, 0xf3ff00 },
    { 0x1e2024, 0x484c56, 0xffffff }, { 0x6f2f6a, 0x9845be, 0xd330d6 }, { 0x6c8e22, 0x7fb022, 0xbbef5b },
    { 0x8d8d8d, 0xb0b0b0, 0xdedede }, { 0x834326, 0x8b5811, 0xbd6a11 }, { 0x08310e, 0x1c430b, 0x34622b },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, // THEME16..20: black in the default theme
};

static void hex_rgb(uint32_t h, float out[3]) {
    out[0] = (float)((h >> 16) & 255) / 255.0f;
    out[1] = (float)((h >> 8) & 255) / 255.0f;
    out[2] = (float)(h & 255) / 255.0f;
}

void bone_color_set(int set, float normal[3], float select[3], float active[3]) {
    if (set <= 0 || set >= TL_BONE_COLORS) { // the theme's own bone colors
        hex_rgb(0x000000, normal);
        hex_rgb(0x4b8cdc, select);
        hex_rgb(0x8cd2ff, active);
        return;
    }
    hex_rgb(BONE_COLORS[set][0], normal);
    hex_rgb(BONE_COLORS[set][1], select);
    hex_rgb(BONE_COLORS[set][2], active);
}

const char* bone_color_name(int set) {
    static const char* names[TL_BONE_COLORS] = { N_("Padrão"),    N_("Vermelho"),  N_("Laranja"), N_("Verde"),
                                                 N_("Azul"),      N_("Rosa"),      N_("Violeta"), N_("Turquesa"),
                                                 N_("Azul-cinza"), N_("Amarelo"),  N_("Contraste"), N_("Magenta"),
                                                 N_("Lima"),      N_("Cinza"),     N_("Marrom"),  N_("Verde-escuro"),
                                                 N_("Tema 16"),   N_("Tema 17"),   N_("Tema 18"), N_("Tema 19"),
                                                 N_("Tema 20") };
    if (set == TL_BONE_COLOR_CUSTOM) return N_("Personalizada");
    return set >= 0 && set < TL_BONE_COLORS ? names[set] : "";
}

bool bone_display_colors(const Bone* b, bool pose, float normal[3], float select[3], float active[3]) {
    int set = pose && b->pose_color != 0 ? b->pose_color : b->color;
    if (set == TL_BONE_COLOR_CUSTOM) {
        const float(*c)[3] = pose && b->pose_color != 0 ? b->pose_color_custom : b->color_custom;
        memcpy(normal, c[0], sizeof(float) * 3);
        memcpy(select, c[1], sizeof(float) * 3);
        memcpy(active, c[2], sizeof(float) * 3);
        return true;
    }
    if (set <= 0 || set >= TL_BONE_COLORS) return false;
    bone_color_set(set, normal, select, active);
    return true;
}

void bone_shape_defaults(Bone* b) {
    b->shape_object[0] = b->shape_xform[0] = '\0';
    b->shape_offset = b->shape_rotation = v3(0, 0, 0);
    b->shape_scale_xyz = v3(1, 1, 1);
    b->shape_bone_length = true;
    b->shape_wireframe = false;
    b->shape_wire_width = 1.0f;
    // Blender's custom colors start from the THEME01 set
    for (int k = 0; k < 2; k++) {
        float (*c)[3] = k ? b->pose_color_custom : b->color_custom;
        bone_color_set(1, c[0], c[1], c[2]);
    }
}

mat4 bone_shape_local(const Bone* b) {
    float len = b->shape_bone_length ? (b->length > 1e-6f ? b->length : 1e-6f) : 1.0f;
    float k = len * (b->shape_scale > 0.0f ? b->shape_scale : 1.0f);
    return mat4_trs(b->shape_offset, b->shape_rotation, v3_scale(b->shape_scale_xyz, k));
}

mat4 bone_shape_matrix(const Armature* a, int b) {
    const Bone* bone = &a->bones[b];
    int x = bone->shape_xform[0] ? armature_find_bone(a, bone->shape_xform) : -1;
    return mat4_mul(x >= 0 ? a->bones[x].pose : bone->pose, bone_shape_local(bone));
}

void bone_copy_display(Bone* dst, const Bone* src) {
    memcpy(dst->shape_object, src->shape_object, sizeof dst->shape_object);
    memcpy(dst->shape_xform, src->shape_xform, sizeof dst->shape_xform);
    dst->shape_offset = src->shape_offset;
    dst->shape_rotation = src->shape_rotation;
    dst->shape_scale_xyz = src->shape_scale_xyz;
    dst->shape_bone_length = src->shape_bone_length;
    dst->shape_wireframe = src->shape_wireframe;
    dst->shape_wire_width = src->shape_wire_width;
    dst->pose_color = src->pose_color;
    memcpy(dst->pose_color_custom, src->pose_color_custom, sizeof dst->pose_color_custom);
}

// ---------------------------------------------------------------------------
// Constraint stack
// ---------------------------------------------------------------------------

int bone_constraint_add(Bone* b, int type) {
    if (b->con_count >= TL_BONE_MAX_CONSTRAINTS || type <= CON_NONE || type >= CON_COUNT) return -1;
    BoneConstraint* c = &b->cons[b->con_count];
    memset(c, 0, sizeof *c);
    c->type = type;
    c->enabled = true;
    c->influence = 1.0f;
    c->chain = 2;      // the two-bone limb (Blender's default 0 reaches to the root)
    c->iterations = type == CON_IK ? 500 : 32; // Blender's 500 for the Standard IK
    c->ik_use_location = true;
    c->ik_weight = c->ik_orient_weight = 1.0f;
    c->use_tail = true;
    c->track = 1;      // +Y
    c->volume = 1.0f;
    bool limit = type == CON_LIMIT_LOCATION || type == CON_LIMIT_ROTATION || type == CON_LIMIT_SCALE;
    for (int k = 0; k < 3; k++) {
        c->axis[k] = !limit;  // Blender: copy constraints use every axis, limits start with no clamp
        c->min[k] = c->max[k] = type == CON_LIMIT_SCALE ? 1.0f : 0.0f;
    }
    // Spaces: Blender's defaults (World / World), but the limits keep Tlender's channel space (what rigs use).
    c->owner_space = c->target_space = CON_SPACE_WORLD;
    if (limit) c->owner_space = CON_SPACE_LOCAL;
    c->limit_transform = limit; // Affect Transform on (Blender's default is off): a drag stops at the limit
    switch (type) {
    case CON_CHILD_OF:
        c->owner_space = CON_SPACE_POSE;
        c->childof.channels = CHILDOF_ALL;
        c->childof.set_inverse = true; // Blender: the first evaluation with a target keeps the bone in place
        c->childof.inverse = mat4_identity();
        break;
    case CON_TRANSFORMATION:
        for (int k = 0; k < 3; k++) c->xform.map[k] = (uint8_t)k;
        c->xform.mix = MIX_ADD;
        break;
    case CON_TRACK_TO:
        c->track = 5;      // -Z
        c->xform.up = 1;   // Y
        break;
    case CON_LOCKED_TRACK:
        c->track = 1;      // Y
        c->xform.up = 2;   // Z locked
        break;
    case CON_LIMIT_DISTANCE: c->dist.mode = LIMITDIST_INSIDE; break;
    case CON_MAINTAIN_VOLUME:
        c->vol.free_axis = 1;
        c->vol.mode = VOLUME_STRICT;
        break;
    case CON_ACTION:
        c->owner_space = CON_SPACE_LOCAL;
        c->act.mix = ACTMIX_BEFORE_SPLIT;
        c->act.max = 1.0f;
        c->act.frame_start = 1.0f;
        c->act.frame_end = 10.0f;
        break;
    case CON_CAMERA_SOLVER: c->solver.active_clip = true; break;
    case CON_SPLINE_IK:
        c->chain = 3;
        c->list.y_scale = SPLINE_Y_FIT_CURVE;
        c->list.xz_scale = SPLINE_XZ_NONE;
        c->list.use_ctrl_rot = true;
        break;
    default: break;
    }
    // Unique name from the type's English name, as Blender does ("IK", "Copy Location.001").
    static const char* base[CON_COUNT] = { "",           "IK",           "Copy Location",  "Copy Rotation",
                                           "Copy Scale", "Copy Transforms", "Damped Track", "Limit Location",
                                           "Limit Rotation", "Limit Scale", "Stretch To", "Child Of", "Armature",
                                           "Transformation", "Track To", "Locked Track", "Limit Distance",
                                           "Maintain Volume", "Action", "Spline IK", "Camera Solver" };
    snprintf(c->name, sizeof c->name, "%s", base[type]);
    for (int n = 1; n < 100; n++) {
        bool taken = false;
        for (int i = 0; i < b->con_count && !taken; i++) taken = strcmp(b->cons[i].name, c->name) == 0;
        if (!taken) break;
        snprintf(c->name, sizeof c->name, "%.24s.%03d", base[type], n);
    }
    return b->con_count++;
}

void bone_constraint_remove(Bone* b, int index) {
    if (index < 0 || index >= b->con_count) return;
    memmove(&b->cons[index], &b->cons[index + 1], sizeof b->cons[0] * (size_t)(b->con_count - index - 1));
    b->con_count--;
}

void bone_constraint_move(Bone* b, int index, int dir) {
    int j = index + dir;
    if (index < 0 || index >= b->con_count || j < 0 || j >= b->con_count) return;
    BoneConstraint t = b->cons[index];
    b->cons[index] = b->cons[j];
    b->cons[j] = t;
}

void constraint_xform_set_mode(BoneConstraint* c, int from, int to) {
    from = from < 0 || from > 2 ? 0 : from;
    to = to < 0 || to > 2 ? 0 : to;
    if (from != c->xform.from)
        for (int k = 0; k < 3; k++) c->xform.from_min[k] = c->xform.from_max[k] = from == 2 ? 1.0f : 0.0f;
    if (to != c->xform.to) {
        for (int k = 0; k < 3; k++) c->xform.to_min[k] = c->xform.to_max[k] = to == 2 ? 1.0f : 0.0f;
        c->xform.mix = to == 2 ? MIX_REPLACE : MIX_ADD;
    }
    c->xform.from = (uint8_t)from;
    c->xform.to = (uint8_t)to;
}

bool constraint_uses_list(int type) { return type == CON_ARMATURE || type == CON_SPLINE_IK; }

bool constraint_has_target(int type) {
    return type != CON_LIMIT_LOCATION && type != CON_LIMIT_ROTATION && type != CON_LIMIT_SCALE &&
           type != CON_MAINTAIN_VOLUME && type != CON_CAMERA_SOLVER && !constraint_uses_list(type);
}

// The list keeps the names one per line in a fixed buffer, so a constraint stays plain data (copied by value).
int con_list_count(const BoneConstraint* c) {
    if (!c->list.names[0]) return 0;
    int n = 1;
    for (const char* p = c->list.names; *p && p < c->list.names + TL_CON_LIST_LEN; p++) n += *p == '\n';
    return n < TL_CON_LIST_MAX ? n : TL_CON_LIST_MAX;
}

bool con_list_get(const BoneConstraint* c, int i, char* out) {
    out[0] = '\0';
    const char* p = c->list.names;
    for (int k = 0; k < i; k++) {
        p = strchr(p, '\n');
        if (!p) return false;
        p++;
    }
    if (!*p && i > 0) return false;
    size_t len = strcspn(p, "\n");
    if (len >= TL_BONE_NAME_LEN) len = TL_BONE_NAME_LEN - 1;
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

bool con_list_set(BoneConstraint* c, const char* const* names, int count) {
    char buf[TL_CON_LIST_LEN];
    size_t used = 0;
    if (count > TL_CON_LIST_MAX) return false;
    for (int i = 0; i < count; i++) {
        size_t len = strlen(names[i]);
        if (used + len + (i ? 1 : 0) >= sizeof buf || strchr(names[i], '\n')) return false;
        if (i) buf[used++] = '\n';
        memcpy(buf + used, names[i], len);
        used += len;
    }
    buf[used] = '\0';
    memcpy(c->list.names, buf, used + 1);
    return true;
}

bool con_list_add(BoneConstraint* c, const char* name, float weight) {
    char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
    const char* ptr[TL_CON_LIST_MAX];
    int n = con_list_count(c);
    if (n >= TL_CON_LIST_MAX) return false;
    for (int i = 0; i < n; i++) {
        con_list_get(c, i, names[i]);
        ptr[i] = names[i];
    }
    ptr[n] = name;
    if (!con_list_set(c, ptr, n + 1)) return false;
    c->list.weight[n] = weight;
    return true;
}

void con_list_remove(BoneConstraint* c, int i) {
    char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
    const char* ptr[TL_CON_LIST_MAX];
    int n = con_list_count(c), w = 0;
    if (i < 0 || i >= n) return;
    for (int k = 0; k < n; k++) {
        if (k == i) continue;
        con_list_get(c, k, names[w]);
        ptr[w] = names[w];
        c->list.weight[w] = c->list.weight[k];
        w++;
    }
    con_list_set(c, ptr, w);
}

void con_list_rename(BoneConstraint* c, const char* from, const char* to) {
    char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
    const char* ptr[TL_CON_LIST_MAX];
    int n = con_list_count(c);
    bool any = false;
    for (int k = 0; k < n; k++) {
        con_list_get(c, k, names[k]);
        if (strcmp(names[k], from) == 0) {
            snprintf(names[k], sizeof names[k], "%s", to);
            any = true;
        }
        ptr[k] = names[k];
    }
    if (any) con_list_set(c, ptr, n);
}

// ---------------------------------------------------------------------------
// Bone collections
// ---------------------------------------------------------------------------

bool armature_bone_visible(const Armature* a, int bone) {
    const Bone* b = &a->bones[bone];
    if (b->hide) return false;
    uint32_t mask = b->collections;
    if (!mask || a->collection_count == 0) return true;
    for (int i = 0; i < a->collection_count; i++)
        if ((mask & (1u << i)) && a->collections[i].visible) return true;
    return false;
}

bool armature_bone_selectable(const Armature* a, int bone) { return !a->bones[bone].hide_select && armature_bone_visible(a, bone); }

int armature_collection_add(Armature* a, const char* name) {
    if (a->collection_count >= TL_MAX_BONE_COLLECTIONS) return -1;
    BoneCollection* c = &a->collections[a->collection_count];
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name && name[0] ? name : "Bones");
    c->visible = true;
    c->panel_show = true; // a row of its own after the others (rig_panel.h)
    int row = 0;
    for (int i = 0; i < a->collection_count; i++)
        if (a->collections[i].panel_row > row) row = a->collections[i].panel_row;
    c->panel_row = (int16_t)(row + 1);
    a->collection_active = a->collection_count;
    return a->collection_count++;
}

void armature_collection_remove(Armature* a, int index) {
    if (index < 0 || index >= a->collection_count) return;
    memmove(&a->collections[index], &a->collections[index + 1],
            sizeof a->collections[0] * (size_t)(a->collection_count - index - 1));
    a->collection_count--;
    for (int b = 0; b < a->bone_count; b++) { // the bits above the removed one move down
        uint32_t m = a->bones[b].collections;
        uint32_t low = m & ((1u << index) - 1u);
        uint32_t high = index + 1 < 32 ? (m >> (index + 1)) << index : 0u;
        a->bones[b].collections = low | high;
    }
    if (a->collection_active >= a->collection_count) a->collection_active = a->collection_count - 1;
    if (a->collection_active < 0) a->collection_active = 0;
}

// ---------------------------------------------------------------------------
// Mirrored names (Blender's BLI_string_flip_side_name)
// ---------------------------------------------------------------------------

static char flip_side(char c) {
    switch (c) {
    case 'L': return 'R';
    case 'R': return 'L';
    case 'l': return 'r';
    case 'r': return 'l';
    default: return 0;
    }
}

void bone_mirror_name(const char* name, char* out, int cap) {
    char base[TL_BONE_NAME_LEN], num[16] = "";
    snprintf(base, sizeof base, "%s", name);
    size_t len = strlen(base);
    // A ".001" number stays at the end.
    if (len > 4 && base[len - 4] == '.' && base[len - 3] >= '0' && base[len - 3] <= '9' && base[len - 2] >= '0' &&
        base[len - 2] <= '9' && base[len - 1] >= '0' && base[len - 1] <= '9') {
        snprintf(num, sizeof num, "%s", base + len - 4);
        base[len - 4] = '\0';
        len -= 4;
    }
    static const char SEP[] = "._- ";
    bool done = false;
    if (len >= 2 && strchr(SEP, base[len - 2]) && flip_side(base[len - 1])) { // "hand.L", "hand_L"
        base[len - 1] = flip_side(base[len - 1]);
        done = true;
    }
    if (!done && len >= 2 && strchr(SEP, base[1]) && flip_side(base[0])) { // "L.hand", "L_hand"
        base[0] = flip_side(base[0]);
        done = true;
    }
    static const char* const WORDS[][2] = { { "Left", "Right" }, { "Right", "Left" }, { "left", "right" },
                                            { "right", "left" }, { "LEFT", "RIGHT" }, { "RIGHT", "LEFT" },
                                            { "Esquerda", "Direita" }, { "Direita", "Esquerda" },
                                            { "esquerda", "direita" }, { "direita", "esquerda" } };
    for (size_t w = 0; !done && w < sizeof WORDS / sizeof WORDS[0]; w++) {
        char* p = strstr(base, WORDS[w][0]);
        if (!p) continue;
        char tmp[TL_BONE_NAME_LEN];
        snprintf(tmp, sizeof tmp, "%.*s%s%s", (int)(p - base), base, WORDS[w][1], p + strlen(WORDS[w][0]));
        snprintf(base, sizeof base, "%s", tmp);
        done = true;
    }
    snprintf(out, (size_t)cap, "%s%s", base, num);
}

int armature_mirror_bone(const Armature* a, int bone) {
    if (bone < 0 || bone >= a->bone_count) return -1;
    char m[TL_BONE_NAME_LEN];
    bone_mirror_name(a->bones[bone].name, m, sizeof m);
    if (strcmp(m, a->bones[bone].name) == 0) return -1;
    return armature_find_bone(a, m);
}

// ---------------------------------------------------------------------------
// Apply Visual Transform
// ---------------------------------------------------------------------------

static mat4 inverse_or_identity(mat4 m) {
    mat4 inv;
    return mat4_inverse(m, &inv) ? inv : mat4_identity();
}

// The bone's parent space from its parent's current pose.
static mat4 base_now(const Armature* a, int i) {
    const Bone* b = &a->bones[i];
    if (b->parent < 0) return b->rest;
    const Bone* p = &a->bones[b->parent];
    return mat4_mul(p->pose, mat4_mul(inverse_or_identity(p->rest), b->rest));
}

static void split(mat4 m, vec3* loc, float q[4], vec3* scale) {
    mat4 rot;
    mat4_decompose(m, loc, &rot, scale);
    quat_from_mat4(rot, q);
}

void armature_apply_visual(Armature* a, bool selected_only) {
    // Parents first, so each channel is taken against its parent's final pose.
    int n = a->bone_count;
    if (n == 0) return;
    uint8_t* mark = calloc((size_t)n, 1);
    if (!mark) return;
    for (int pass = 0; pass < n; pass++) {
        bool progress = false;
        for (int i = 0; i < n; i++) {
            if (mark[i]) continue;
            int p = a->bones[i].parent;
            if (p >= 0 && !mark[p]) continue;
            Bone* b = &a->bones[i];
            mat4 inv;
            if ((!selected_only || b->select) && mat4_inverse(base_now(a, i), &inv)) {
                vec3 loc, sc;
                float q[4];
                split(mat4_mul(inv, b->pose), &loc, q, &sc);
                float d = q[0] * b->quat[0] + q[1] * b->quat[1] + q[2] * b->quat[2] + q[3] * b->quat[3];
                if (d < 0.0f)
                    for (int k = 0; k < 4; k++) q[k] = -q[k];
                b->loc = loc;
                memcpy(b->quat, q, sizeof q);
                b->scale = sc;
            }
            mark[i] = 1;
            progress = true;
        }
        if (!progress) break;
    }
    free(mark);
}
