// The ready-made cloth, soft body and rope scenes (cloth.h, without the app: app_cloth.c registers them as Add >
// Simulation presets and quick effects, the tests build the same scenes).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cloth.h"
#include "mesh.h"
#include "modifier.h"
#include "modifier_types.h"
#include "physics.h"
#include "scene.h"

// A new mesh object holding a grid (nx x ny vertices, sx x sy m) in the XY (vertical: XZ) plane, at `at`
static int new_grid(Scene* s, const char* name, int nx, int ny, float sx, float sy, bool vertical, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    cloth_mesh_grid(m, nx, ny, sx, sy, vertical);
    scene_rename_object(s, o, name);
    return o;
}

// The vertices of the grid whose predicate holds go to a new vertex group (the pins)
static void pin_group(Scene* s, int o, const char* name, bool (*pred)(vec3 p, void* u), void* u) {
    Mesh* m = &s->meshes[s->objects[o].mesh];
    int g = mesh_vgroup_add(m, name);
    if (g < 0) return;
    for (uint32_t i = 0; i < m->vert_count; i++) m->vgroups[g].w[i] = pred(m->co[i], u) ? 1.0f : 0.0f;
    m->weight_revision++;
}

static void collide_on(Scene* s, int o) {
    if (o >= 0 && s->objects[o].type == OBJ_MESH && !s->objects[o].collision.use) mods_add(s, o, MOD_COLLISION);
}

static int floor_plane(Scene* s, float z) {
    int f = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, z));
    if (f < 0) return -1;
    s->objects[f].scale = v3(6, 6, 1);
    scene_rename_object(s, f, "Floor");
    collide_on(s, f);
    return f;
}

static ClothSettings* add_cloth(Scene* s, int o, const char* preset) {
    int mi = mods_add(s, o, MOD_CLOTH);
    if (mi < 0) return NULL;
    ClothSettings* c = &s->mods.items[mi].cloth;
    if (preset) cloth_apply_preset(c, preset);
    c->frame_start = s->frame_start;
    c->frame_end = s->frame_end;
    return c;
}

static bool pred_pole(vec3 p, void* u) { return p.x < *(float*)u + 1e-4f; }
static bool pred_curtain(vec3 p, void* u) { // the top row, every third vertex (the hooks: the pleats hang between)
    float* d = u;
    if (p.z < d[0] - 1e-4f) return false;
    int k = (int)floorf((p.x - d[1]) / d[2] + 0.5f);
    return k % 3 == 0;
}

int cloth_scene_drape(Scene* s) {
    int n = s->object_count, made = -1;
    for (int i = 0; i < n; i++) {
        if (!s->objects[i].selected || s->objects[i].type != OBJ_MESH) continue;
        vec3 lo, hi;
        object_world_bounds(s, &s->objects[i], &lo, &hi);
        float size = 1.5f * fmaxf(hi.x - lo.x, hi.y - lo.y);
        if (size < 0.1f) size = 2.0f;
        int c = new_grid(s, "Cloth", 72, 72, size, size, false, v3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), hi.z + 0.15f * size));
        if (c < 0) continue;
        collide_on(s, i);
        add_cloth(s, c, "COTTON");
        made = c;
    }
    if (made < 0) {
        int c = new_grid(s, "Cloth", 72, 72, 2.0f, 2.0f, false, v3(0, 0, 1.5f));
        add_cloth(s, c, "COTTON");
        made = c;
    }
    return made;
}

int cloth_scene_flag(Scene* s, vec3 c3) {
    int pole = scene_add_primitive(s, PRIM_CYLINDER, v3(c3.x, c3.y, c3.z + 1.75f));
    if (pole >= 0) {
        s->objects[pole].scale = v3(0.03f, 0.03f, 1.75f);
        scene_rename_object(s, pole, "Pole");
        collide_on(s, pole);
    }
    int f = new_grid(s, "Flag", 64, 40, 2.0f, 1.25f, true, v3(c3.x + 1.05f, c3.y, c3.z + 2.8f));
    if (f < 0) return -1;
    float edge = -1.0f;
    pin_group(s, f, "Pin", pred_pole, &edge);
    ClothSettings* c = add_cloth(s, f, "COTTON");
    if (c) snprintf(c->vertex_group_mass, TL_CLOTH_GROUP_LEN, "Pin");
    Object* w = scene_new_object(s, OBJ_EMPTY, "Wind", v3(c3.x - 2.0f, c3.y, c3.z + 2.5f));
    if (w) {
        phys_field_defaults(&w->field, FIELD_WIND);
        w->field.strength = 600.0f;
        w->field.noise = 4.0f;
        w->rot = v3(0.0f, 1.5707963f, 0.0f); // the wind blows along its Z: towards +X
    }
    return f;
}

int cloth_scene_curtain(Scene* s, vec3 c3) {
    int f = new_grid(s, "Curtain", 90, 75, 3.0f, 2.5f, true, v3(c3.x, c3.y, c3.z + 1.35f));
    if (f < 0) return -1;
    float d[3] = { 1.25f, -1.5f, 3.0f / 89.0f };
    pin_group(s, f, "Pin", pred_curtain, d);
    ClothSettings* c = add_cloth(s, f, "CANVAS");
    if (c) {
        snprintf(c->vertex_group_mass, TL_CLOTH_GROUP_LEN, "Pin");
        c->shrink_min = 0.0f;
    }
    // the pinned vertices gather towards the middle: the curtain hangs in pleats
    Mesh* m = &s->meshes[s->objects[f].mesh];
    int g = mesh_vgroup_find(m, "Pin");
    for (uint32_t i = 0; g >= 0 && i < m->vert_count; i++)
        if (m->vgroups[g].w[i] > 0.5f) m->co[i].x *= 0.7f;
    mesh_update_positions(m);
    floor_plane(s, c3.z);
    return f;
}

int cloth_scene_tablecloth(Scene* s, vec3 c3) {
    int t = scene_add_primitive(s, PRIM_CUBE, v3(c3.x, c3.y, c3.z + 0.4f));
    if (t >= 0) {
        s->objects[t].scale = v3(0.6f, 0.4f, 0.4f);
        scene_rename_object(s, t, "Table");
        collide_on(s, t);
    }
    floor_plane(s, c3.z);
    int f = new_grid(s, "Tablecloth", 80, 64, 2.0f, 1.6f, false, v3(c3.x, c3.y, c3.z + 1.05f));
    ClothSettings* c = add_cloth(s, f, "COTTON");
    if (c) c->use_self_collision = true;
    return f;
}

int cloth_scene_garment(Scene* s) {
    int body = s->active, made = -1;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (i == body || !o->selected || o->type != OBJ_MESH) continue;
        ClothSettings* c = add_cloth(s, i, "COTTON");
        if (!c) continue;
        c->use_self_collision = true;
        c->distance_min = 0.005f;
        c->self_distance_min = 0.005f;
        Mesh* m = &s->meshes[o->mesh];
        if (mesh_vgroup_find(m, "Pin") >= 0) snprintf(c->vertex_group_mass, TL_CLOTH_GROUP_LEN, "Pin");
        made = i;
    }
    if (made >= 0 && body >= 0) {
        collide_on(s, body);
        s->objects[body].collision.thickness_outer = 0.004f;
        s->objects[body].collision.cloth_friction = 5.0f;
    }
    return made;
}

int cloth_scene_soft(Scene* s, vec3 c3, const char* preset, bool sphere, const char* name) {
    floor_plane(s, c3.z);
    int o = sphere ? scene_add_uv_sphere(s, 32, 16, 0.5f, v3(c3.x, c3.y, c3.z + 1.5f))
                   : scene_add_primitive(s, PRIM_ICO_SPHERE, v3(c3.x, c3.y, c3.z + 1.5f));
    if (o < 0) return -1;
    scene_rename_object(s, o, name);
    int mi = mods_add(s, o, MOD_SOFTBODY);
    if (mi >= 0) {
        SoftBodySettings* sb = &s->mods.items[mi].softbody;
        softbody_apply_preset(sb, preset);
        sb->use_goal = false;
        sb->frame_start = s->frame_start;
        sb->frame_end = s->frame_end;
    }
    return o;
}

int cloth_scene_soft_selected(Scene* s) {
    int made = -1;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && s->objects[i].type == OBJ_MESH && mods_find(s, i, MOD_SOFTBODY) < 0) {
            int mi = mods_add(s, i, MOD_SOFTBODY);
            if (mi >= 0) {
                s->mods.items[mi].softbody.frame_start = s->frame_start;
                s->mods.items[mi].softbody.frame_end = s->frame_end;
            }
            made = i;
        }
    return made;
}

int cloth_scene_rope(Scene* s, vec3 c3, const char* name, const char* preset, float length, int points) {
    int o = scene_add_primitive(s, PRIM_PLANE, v3(c3.x, c3.y, c3.z + 2.0f));
    if (o < 0) return -1;
    vec3 pts[256];
    if (points > 256) points = 256;
    for (int k = 0; k < points; k++) pts[k] = v3(length * ((float)k / (points - 1) - 0.5f), 0.0f, 0.0f);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    rope_mesh_from_points(m, pts, points);
    scene_rename_object(s, o, name);
    int mi = mods_add(s, o, MOD_ROPE);
    if (mi >= 0) {
        RopeSettings* r = &s->mods.items[mi].rope;
        rope_apply_preset(r, preset);
        r->frame_start = s->frame_start;
        r->frame_end = s->frame_end;
        // the start is held where it is
        int g = mesh_vgroup_add(m, "Pin");
        if (g >= 0) {
            m->vgroups[g].w[0] = 1.0f;
            m->weight_revision++;
            snprintf(r->vertex_group_pin, TL_CLOTH_GROUP_LEN, "Pin");
        }
    }
    return o;
}

int cloth_scene_rope_from_curves(Scene* s) {
    int made = -1, n = s->object_count;
    static vec3 pts[4096], even[4096];
    for (int i = 0; i < n; i++) {
        if (!s->objects[i].selected || s->objects[i].type != OBJ_CURVE) continue;
        int np = rope_points_from_curve(s, i, pts, 4096);
        if (np < 2) continue;
        // the curve's points are as dense as its resolution makes them (bunched where its handles are short): the
        // rope gets them evenly spaced, about 2.5 cm apart (very short segments make very stiff springs)
        int ne = rope_resample(pts, np, 0.025f, even, 4096);
        int o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
        if (o < 0) continue;
        Mesh* m = &s->meshes[s->objects[o].mesh];
        rope_mesh_from_points(m, ne >= 2 ? even : pts, ne >= 2 ? ne : np);
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s.rope", s->objects[i].name);
        scene_rename_object(s, o, name);
        int mi = mods_add(s, o, MOD_ROPE);
        if (mi >= 0) {
            s->mods.items[mi].rope.frame_start = s->frame_start;
            s->mods.items[mi].rope.frame_end = s->frame_end;
        }
        s->objects[i].hide = true;
        made = o;
    }
    return made;
}
