// The dangers of the "crowd runs from the fire" and "crowd runs from the wave" presets (S28a; crowd.h): a fire in a
// smoke domain and a wave in a liquid domain, made with the simulations that already exist, and the presets as whole
// scenes (the crowd's nodes come from the templates of crowd_demo.c).
#include <stdio.h>
#include <string.h>

#include "crowd.h"
#include "liquid.h"
#include "scene.h"
#include "smoke.h"
#include "volume_object.h"

int crowd_flee_add_fire(Scene* s, vec3 at) {
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3(at.x, at.y, at.z + 2.0f), v3(4, 4, 4));
    if (dom < 0) return -1;
    VolumeData* v = object_volume(s, &s->objects[dom]);
    v->smoke.voxel_size = 0.125f;
    v->smoke.frame_start = s->frame_start > 0 ? s->frame_start : 1;
    v->smoke.frame_end = v->smoke.frame_start + 399;
    v->smoke.noise_strength = 0.0f;
    Object* e = scene_new_object(s, OBJ_EMPTY, "Fogueira", v3(at.x, at.y, at.z + 0.4f));
    if (!e) return dom;
    e->scale = v3(0.5f, 0.5f, 0.4f);
    smoke_object_defaults(&e->smoke);
    e->smoke.emit = true;
    e->smoke.shape = SMOKE_SHAPE_SPHERE;
    e->smoke.fuel = 1.0f;
    e->smoke.density = 0.0f;
    e->smoke.temperature = 1.0f;
    return dom;
}

int crowd_flee_add_wave(Scene* s, vec3 at) {
    int dom = scene_add_primitive(s, PRIM_CUBE, v3(at.x, at.y, at.z + 1.0f));
    if (dom < 0) return -1;
    scene_rename_object(s, dom, "Onda");
    s->objects[dom].scale = v3(5.0f, 3.0f, 1.0f);
    int m = liquid_add(s, dom, LIQ_DOMAIN);
    if (m >= 0) {
        s->mods.items[m].liquid.resolution = 40;
        s->mods.items[m].liquid.frame_end = (s->frame_start > 0 ? s->frame_start : 1) + 399;
    }
    int blk = scene_add_primitive(s, PRIM_CUBE, v3(at.x - 4.0f, at.y, at.z + 0.95f));
    if (blk >= 0) {
        scene_rename_object(s, blk, "Água da onda");
        s->objects[blk].scale = v3(0.9f, 2.8f, 0.9f);
        liquid_add(s, blk, LIQ_FLOW);
    }
    scene_update_world(s);
    return dom;
}

bool crowd_flee_preset(Scene* s, int kind) {
    if (!s || (kind != CROWD_FLEE_FIRE && kind != CROWD_FLEE_WAVE)) return false;
    // a character of its own when none is active
    bool has = s->active >= 0 && s->active < s->object_count && (s->objects[s->active].type == OBJ_ARMATURE || s->objects[s->active].type == OBJ_MESH);
    if (!has) {
        static const float BLUE[3] = { 0.1f, 0.3f, 0.7f };
        int arm = crowd_demo_character(s, "Pessoa", v3(s->cursor.x - 12.0f, s->cursor.y, s->cursor.z), BLUE);
        if (arm < 0) return false;
        s->active = arm;
    }
    NodeTree* t = crowdtree_ensure(s);
    if (!t) return false;
    int index = -1;
    for (int i = 0; i < crowd_template_count(); i++)
        if (crowd_template_at(i)->flee == kind + 1) index = i;
    return index >= 0 && crowd_template_apply(s, t, index, s->cursor) > 0;
}
