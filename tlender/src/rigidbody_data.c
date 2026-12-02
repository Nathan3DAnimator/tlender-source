// Rigid body data (rigidbody.h): settings, world, constraints and their bookkeeping. The solver is elsewhere.
#include "rigidbody.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "scene.h"

void rigid_body_defaults(RigidBodySettings* rb, int type) {
    memset(rb, 0, sizeof *rb);
    rb->type = (uint8_t)type;
    rb->shape = RB_SHAPE_CONVEXH;
    rb->mesh_source = RB_SOURCE_DEFORM;
    rb->enabled = true;
    rb->mass = 1.0f;
    rb->friction = 0.5f;
    rb->restitution = 0.0f;
    rb->linear_damping = 0.04f;
    rb->angular_damping = 0.1f;
    rb->margin = 0.04f;
    rb->deactivate_linear_velocity = 0.4f;
    rb->deactivate_angular_velocity = 0.5f;
    rb->collision_collections = 1u;
    if (type == RB_PASSIVE) {
        rb->enabled = false; // Blender: passive bodies are not dynamic
        rb->shape = RB_SHAPE_TRIMESH;
    }
}

void rigid_world_defaults(RigidWorld* w) {
    memset(w, 0, sizeof *w);
    w->enabled = true;
    w->collection = -1;
    w->time_scale = 1.0f;
    w->substeps = 10;
    w->solver_iterations = 10;
    w->frame_start = 1;
    w->frame_end = 250;
    w->auto_sleep = true;
    w->cache_mb = 1024;
}

void rigid_world_free(RigidWorld* w) {
    free(w->constraints);
    w->constraints = NULL;
    w->constraint_count = w->constraint_cap = 0;
    rigid_runtime_free(w); // the solver's runtime (rigidbody.c)
    w->rt = NULL;
}

bool rigid_world_copy(RigidWorld* dst, const RigidWorld* src) {
    RigidWorld w = *src;
    w.rt = NULL;
    w.constraints = NULL;
    w.constraint_cap = 0;
    if (src->constraint_count) {
        w.constraints = malloc((size_t)src->constraint_count * sizeof *w.constraints);
        if (!w.constraints) return false;
        memcpy(w.constraints, src->constraints, (size_t)src->constraint_count * sizeof *w.constraints);
        w.constraint_cap = src->constraint_count;
    }
    *dst = w;
    return true;
}

void rigid_constraint_defaults(RigidConstraint* c, int type) {
    memset(c, 0, sizeof *c);
    c->type = (uint8_t)type;
    c->enabled = true;
    c->disable_collisions = true;
    c->solver_iterations = 10;
    c->object1 = c->object2 = c->owner = -1;
    c->breaking_threshold = 10.0f;
    c->frame = mat4_identity();
    for (int a = 0; a < RBC_AXES; a++) {
        c->limit_lo[a] = a < 3 ? -1.0f : -0.785398f;
        c->limit_hi[a] = a < 3 ? 1.0f : 0.785398f;
        c->spring_stiffness[a] = 10.0f;
        c->spring_damping[a] = 0.5f;
    }
    c->spring_type = 1;
    c->motor_lin_target_velocity = c->motor_ang_target_velocity = 1.0f;
    c->motor_lin_max_impulse = c->motor_ang_max_impulse = 1.0f;
}

int rigid_constraint_add(Scene* s, int type, int object1, int object2, mat4 frame) {
    RigidWorld* w = &s->rigid;
    if (w->constraint_count == w->constraint_cap) {
        int cap = w->constraint_cap ? w->constraint_cap * 2 : 16;
        RigidConstraint* n = realloc(w->constraints, (size_t)cap * sizeof *n);
        if (!n) return -1;
        w->constraints = n;
        w->constraint_cap = cap;
    }
    RigidConstraint* c = &w->constraints[w->constraint_count];
    rigid_constraint_defaults(c, type);
    c->object1 = object1;
    c->object2 = object2;
    c->frame = frame;
    w->revision++;
    return w->constraint_count++;
}

void rigid_constraint_remove(Scene* s, int index) {
    RigidWorld* w = &s->rigid;
    if (index < 0 || index >= w->constraint_count) return;
    memmove(&w->constraints[index], &w->constraints[index + 1], (size_t)(w->constraint_count - index - 1) * sizeof *w->constraints);
    w->constraint_count--;
    w->revision++;
}

void rigid_objects_remapped(Scene* s, const int* remap, int old_count) {
    RigidWorld* w = &s->rigid;
    rigid_rt_objects_remapped(s, remap, old_count); // the solver's runtime follows (rigidbody.c)
    int n = 0;
    for (int i = 0; i < w->constraint_count; i++) {
        RigidConstraint c = w->constraints[i];
        int* refs[3] = { &c.object1, &c.object2, &c.owner };
        bool gone = false;
        for (int r = 0; r < 3; r++) {
            int v = *refs[r];
            if (v < 0) continue;
            int nv = v < old_count ? remap[v] : -1;
            if (nv < 0 && r < 2) gone = true;
            *refs[r] = nv;
        }
        if (!gone) w->constraints[n++] = c;
    }
    w->constraint_count = n;
    w->revision++;
}

int rigid_body_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) n += s->objects[i].rigid.type != RB_NONE;
    return n;
}

const char* rigid_shape_name(int shape) {
    static const char* const names[RB_SHAPE_COUNT] = { N_("Caixa"), N_("Esfera"), N_("Cápsula"), N_("Cilindro"), N_("Cone"),
                                                       N_("Casco convexo"), N_("Malha"), N_("Composto") };
    return shape >= 0 && shape < RB_SHAPE_COUNT ? names[shape] : "";
}

const char* rigid_constraint_type_name(int type) {
    static const char* const names[RBC_TYPE_COUNT] = { N_("Fixa"), N_("Ponto"), N_("Dobradiça"), N_("Deslizante"), N_("Pistão"),
                                                       N_("Genérica"), N_("Genérica com mola"), N_("Motor") };
    return type >= 0 && type < RBC_TYPE_COUNT ? names[type] : "";
}

// --- RNA-named settings ---------------------------------------------------------------------------------------------
typedef enum { KV_F, KV_U8, KV_B, KV_U32 } KvKind;
typedef struct {
    const char* name;
    KvKind kind;
    size_t off;
} KvField;
#define RF(n, k, m) { n, k, offsetof(RigidBodySettings, m) }
static const KvField RB_KV[] = {
    RF("type", KV_U8, type), RF("collision_shape", KV_U8, shape), RF("mesh_source", KV_U8, mesh_source),
    RF("enabled", KV_B, enabled), RF("kinematic", KV_B, kinematic), RF("use_margin", KV_B, use_margin),
    RF("use_deactivation", KV_B, use_deactivation), RF("use_start_deactivated", KV_B, start_deactivated),
    RF("use_deform", KV_B, use_deform), RF("mass", KV_F, mass), RF("friction", KV_F, friction),
    RF("restitution", KV_F, restitution), RF("linear_damping", KV_F, linear_damping),
    RF("angular_damping", KV_F, angular_damping), RF("collision_margin", KV_F, margin),
    RF("deactivate_linear_velocity", KV_F, deactivate_linear_velocity),
    RF("deactivate_angular_velocity", KV_F, deactivate_angular_velocity),
    RF("collision_collections", KV_U32, collision_collections), RF("cluster", KV_U32, cluster), RF("density", KV_F, density),
};
#undef RF

int rigid_body_params(const RigidBodySettings* rb, char* out, int cap) {
    int len = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < (int)(sizeof RB_KV / sizeof RB_KV[0]); i++) {
        const char* p = (const char*)rb + RB_KV[i].off;
        char v[64];
        switch (RB_KV[i].kind) {
        case KV_F: snprintf(v, sizeof v, "%.9g", *(const float*)p); break;
        case KV_U8: snprintf(v, sizeof v, "%d", *(const uint8_t*)p); break;
        case KV_U32: snprintf(v, sizeof v, "%u", *(const uint32_t*)p); break;
        default: snprintf(v, sizeof v, "%d", *(const bool*)p ? 1 : 0); break;
        }
        int w = snprintf(out + len, len < cap ? (size_t)(cap - len) : 0, "%s%s=%s", i ? ";" : "", RB_KV[i].name, v);
        if (w > 0) len += w;
    }
    return len;
}

void rigid_body_set_params(RigidBodySettings* rb, const char* list) {
    const char* q = list;
    while (q && *q) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[128];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            for (int i = 0; i < (int)(sizeof RB_KV / sizeof RB_KV[0]); i++) {
                if (strcmp(RB_KV[i].name, tok) != 0) continue;
                char* p = (char*)rb + RB_KV[i].off;
                switch (RB_KV[i].kind) {
                case KV_F: *(float*)p = (float)atof(eq + 1); break;
                case KV_U8: *(uint8_t*)p = (uint8_t)atoi(eq + 1); break;
                case KV_U32: *(uint32_t*)p = (uint32_t)strtoul(eq + 1, NULL, 10); break;
                default: *(bool*)p = atoi(eq + 1) != 0; break;
                }
                break;
            }
        }
        q = end ? end + 1 : NULL;
    }
    if (rb->type > RB_PASSIVE) rb->type = RB_NONE;
    if (rb->shape >= RB_SHAPE_COUNT) rb->shape = RB_SHAPE_CONVEXH;
}

// --- World and constraints as Blender's RNA names (files) -------------------------------------------------------------
static int kv_append(char* out, int cap, int len, const char* name, const char* v) {
    int w = snprintf(out + len, len < cap ? (size_t)(cap - len) : 0, "%s%s=%s", len ? ";" : "", name, v);
    return w > 0 ? len + w : len;
}

static int kv_f(char* out, int cap, int len, const char* name, float v) {
    char b[48];
    snprintf(b, sizeof b, "%.9g", v);
    return kv_append(out, cap, len, name, b);
}

static int kv_i(char* out, int cap, int len, const char* name, int v) {
    char b[24];
    snprintf(b, sizeof b, "%d", v);
    return kv_append(out, cap, len, name, b);
}

// Calls fn(user, name, value) for each "name=value" of the list.
static void kv_each(const char* list, void (*fn)(void* user, const char* name, const char* value), void* user) {
    const char* q = list;
    while (q && *q) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[1024];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            fn(user, tok, eq + 1);
        }
        q = end ? end + 1 : NULL;
    }
}

int rigid_world_params(const RigidWorld* w, char* out, int cap) {
    int n = 0;
    if (cap > 0) out[0] = 0;
    n = kv_i(out, cap, n, "enabled", w->enabled);
    n = kv_i(out, cap, n, "collection", w->collection);
    n = kv_f(out, cap, n, "time_scale", w->time_scale);
    n = kv_i(out, cap, n, "substeps_per_frame", w->substeps);
    n = kv_i(out, cap, n, "solver_iterations", w->solver_iterations);
    n = kv_i(out, cap, n, "use_split_impulse", w->use_split_impulse);
    n = kv_i(out, cap, n, "frame_start", w->frame_start);
    n = kv_i(out, cap, n, "frame_end", w->frame_end);
    n = kv_i(out, cap, n, "auto_sleep", w->auto_sleep);
    n = kv_i(out, cap, n, "cache_mb", w->cache_mb);
    n = kv_i(out, cap, n, "show_shapes", w->show_shapes);
    n = kv_i(out, cap, n, "show_contacts", w->show_contacts);
    n = kv_i(out, cap, n, "bake_disk", w->bake_disk);
    n = kv_i(out, cap, n, "scaled_inertia", w->scaled_inertia);
    return n;
}

static void world_kv(void* user, const char* k, const char* v) {
    RigidWorld* w = user;
    int i = atoi(v);
    if (strcmp(k, "enabled") == 0) w->enabled = i != 0;
    else if (strcmp(k, "collection") == 0) w->collection = i;
    else if (strcmp(k, "time_scale") == 0) w->time_scale = (float)atof(v);
    else if (strcmp(k, "substeps_per_frame") == 0) w->substeps = i < 1 ? 1 : i;
    else if (strcmp(k, "solver_iterations") == 0) w->solver_iterations = i < 1 ? 1 : i;
    else if (strcmp(k, "use_split_impulse") == 0) w->use_split_impulse = i != 0;
    else if (strcmp(k, "frame_start") == 0) w->frame_start = i;
    else if (strcmp(k, "frame_end") == 0) w->frame_end = i;
    else if (strcmp(k, "auto_sleep") == 0) w->auto_sleep = i != 0;
    else if (strcmp(k, "cache_mb") == 0) w->cache_mb = i;
    else if (strcmp(k, "show_shapes") == 0) w->show_shapes = i != 0;
    else if (strcmp(k, "show_contacts") == 0) w->show_contacts = i != 0;
    else if (strcmp(k, "bake_disk") == 0) w->bake_disk = i != 0;
    else if (strcmp(k, "scaled_inertia") == 0) w->scaled_inertia = i != 0;
}

void rigid_world_set_params(RigidWorld* w, const char* list) { kv_each(list, world_kv, w); }

static const char* const AXIS_NAMES[RBC_AXES] = { "lin_x", "lin_y", "lin_z", "ang_x", "ang_y", "ang_z" };

int rigid_constraint_params(const RigidConstraint* c, char* out, int cap) {
    int n = 0;
    if (cap > 0) out[0] = 0;
    n = kv_i(out, cap, n, "type", c->type);
    n = kv_i(out, cap, n, "enabled", c->enabled);
    n = kv_i(out, cap, n, "disable_collisions", c->disable_collisions);
    n = kv_i(out, cap, n, "use_breaking", c->breakable);
    n = kv_f(out, cap, n, "breaking_threshold", c->breaking_threshold);
    n = kv_i(out, cap, n, "use_override_solver_iterations", c->use_override_solver_iterations);
    n = kv_i(out, cap, n, "solver_iterations", c->solver_iterations);
    n = kv_i(out, cap, n, "object1", c->object1);
    n = kv_i(out, cap, n, "object2", c->object2);
    n = kv_i(out, cap, n, "owner", c->owner);
    n = kv_i(out, cap, n, "group", (int)c->group);
    if (c->chain_link) { // Tlender: the joint of interlocked chain links
        n = kv_i(out, cap, n, "tl_chain_link", 1);
        n = kv_f(out, cap, n, "tl_chain_st", c->chain_st);
        n = kv_f(out, cap, n, "tl_chain_hole", c->chain_hole);
        n = kv_f(out, cap, n, "tl_chain_tip", c->chain_tip);
    }
    n = kv_i(out, cap, n, "spring_type", c->spring_type);
    n = kv_i(out, cap, n, "use_motor_lin", c->use_motor_lin);
    n = kv_i(out, cap, n, "use_motor_ang", c->use_motor_ang);
    n = kv_f(out, cap, n, "motor_lin_target_velocity", c->motor_lin_target_velocity);
    n = kv_f(out, cap, n, "motor_ang_target_velocity", c->motor_ang_target_velocity);
    n = kv_f(out, cap, n, "motor_lin_max_impulse", c->motor_lin_max_impulse);
    n = kv_f(out, cap, n, "motor_ang_max_impulse", c->motor_ang_max_impulse);
    char k[64];
    for (int a = 0; a < RBC_AXES; a++) {
        snprintf(k, sizeof k, "use_limit_%s", AXIS_NAMES[a]);
        n = kv_i(out, cap, n, k, c->use_limit[a]);
        snprintf(k, sizeof k, "limit_%s_lower", AXIS_NAMES[a]);
        n = kv_f(out, cap, n, k, c->limit_lo[a]);
        snprintf(k, sizeof k, "limit_%s_upper", AXIS_NAMES[a]);
        n = kv_f(out, cap, n, k, c->limit_hi[a]);
        snprintf(k, sizeof k, "use_spring_%s", AXIS_NAMES[a]);
        n = kv_i(out, cap, n, k, c->use_spring[a]);
        snprintf(k, sizeof k, "spring_stiffness_%s", AXIS_NAMES[a]);
        n = kv_f(out, cap, n, k, c->spring_stiffness[a]);
        snprintf(k, sizeof k, "spring_damping_%s", AXIS_NAMES[a]);
        n = kv_f(out, cap, n, k, c->spring_damping[a]);
    }
    char fr[400];
    int fl = 0;
    for (int i = 0; i < 16; i++) fl += snprintf(fr + fl, sizeof fr - (size_t)fl, "%s%.9g", i ? "," : "", c->frame.m[i]);
    n = kv_append(out, cap, n, "frame", fr);
    return n;
}

static void con_kv(void* user, const char* k, const char* v) {
    RigidConstraint* c = user;
    int i = atoi(v);
    float f = (float)atof(v);
    if (strcmp(k, "type") == 0) c->type = (uint8_t)(i >= 0 && i < RBC_TYPE_COUNT ? i : RBC_FIXED);
    else if (strcmp(k, "enabled") == 0) c->enabled = i != 0;
    else if (strcmp(k, "disable_collisions") == 0) c->disable_collisions = i != 0;
    else if (strcmp(k, "use_breaking") == 0) c->breakable = i != 0;
    else if (strcmp(k, "breaking_threshold") == 0) c->breaking_threshold = f;
    else if (strcmp(k, "use_override_solver_iterations") == 0) c->use_override_solver_iterations = i != 0;
    else if (strcmp(k, "solver_iterations") == 0) c->solver_iterations = i;
    else if (strcmp(k, "object1") == 0) c->object1 = i;
    else if (strcmp(k, "object2") == 0) c->object2 = i;
    else if (strcmp(k, "owner") == 0) c->owner = i;
    else if (strcmp(k, "group") == 0) c->group = (uint32_t)strtoul(v, NULL, 10);
    else if (strcmp(k, "tl_chain_link") == 0) c->chain_link = i != 0;
    else if (strcmp(k, "tl_chain_st") == 0) c->chain_st = f;
    else if (strcmp(k, "tl_chain_hole") == 0) c->chain_hole = f;
    else if (strcmp(k, "tl_chain_tip") == 0) c->chain_tip = f;
    else if (strcmp(k, "spring_type") == 0) c->spring_type = i;
    else if (strcmp(k, "use_motor_lin") == 0) c->use_motor_lin = i != 0;
    else if (strcmp(k, "use_motor_ang") == 0) c->use_motor_ang = i != 0;
    else if (strcmp(k, "motor_lin_target_velocity") == 0) c->motor_lin_target_velocity = f;
    else if (strcmp(k, "motor_ang_target_velocity") == 0) c->motor_ang_target_velocity = f;
    else if (strcmp(k, "motor_lin_max_impulse") == 0) c->motor_lin_max_impulse = f;
    else if (strcmp(k, "motor_ang_max_impulse") == 0) c->motor_ang_max_impulse = f;
    else if (strcmp(k, "frame") == 0) {
        const char* q = v;
        for (int m = 0; m < 16 && q; m++) {
            c->frame.m[m] = (float)atof(q);
            q = strchr(q, ',');
            if (q) q++;
        }
    } else {
        for (int a = 0; a < RBC_AXES; a++) {
            char key[64];
            snprintf(key, sizeof key, "use_limit_%s", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->use_limit[a] = i != 0;
            snprintf(key, sizeof key, "limit_%s_lower", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->limit_lo[a] = f;
            snprintf(key, sizeof key, "limit_%s_upper", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->limit_hi[a] = f;
            snprintf(key, sizeof key, "use_spring_%s", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->use_spring[a] = i != 0;
            snprintf(key, sizeof key, "spring_stiffness_%s", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->spring_stiffness[a] = f;
            snprintf(key, sizeof key, "spring_damping_%s", AXIS_NAMES[a]);
            if (strcmp(k, key) == 0) c->spring_damping[a] = f;
        }
    }
}

void rigid_constraint_set_params(RigidConstraint* c, const char* list) { kv_each(list, con_kv, c); }
