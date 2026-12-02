// Ready-made deformable terrains (granular.h): a terrain plane with the modifier and a material that reads the
// terrain's attribute image, and the demo of the preset "Creature coming out of the ground" (also
// tlender_tests granular-scene).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "granular.h"
#include "i18n.h"
#include "kernel/kernel_svm_types.h"
#include "material.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "scene.h"

// A flat grid of res x res quads, size meters across, centered on the object's origin, UVs over [0, 1]
static void grid_mesh(Mesh* m, float size, int res) {
    int refc = m->refcount;
    mesh_free(m);
    mesh_reset(m);
    m->refcount = refc;
    float h = 0.5f * size;
    for (int j = 0; j <= res; j++)
        for (int i = 0; i <= res; i++) mesh_add_vert(m, v3(-h + size * (float)i / (float)res, -h + size * (float)j / (float)res, 0.0f));
    for (int j = 0; j < res; j++)
        for (int i = 0; i < res; i++) {
            uint32_t a = (uint32_t)(j * (res + 1) + i);
            uint32_t v[4] = { a, a + 1, a + 1 + (uint32_t)(res + 1), a + (uint32_t)(res + 1) };
            float uv[4][2];
            for (int k = 0; k < 4; k++) {
                uv[k][0] = (m->co[v[k]].x + h) / size;
                uv[k][1] = (m->co[v[k]].y + h) / size;
            }
            mesh_add_face_uv(m, v, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
}

typedef struct TerrainLook {
    float rest[3], disturbed[3], wet[3];
    float roughness, wet_roughness, bump;
} TerrainLook;

static TerrainLook look_of(int material) {
    TerrainLook l = { { 0.78f, 0.66f, 0.47f }, { 0.62f, 0.50f, 0.34f }, { 0.42f, 0.33f, 0.22f }, 0.9f, 0.55f, 0.6f };
    switch (material) {
    case GRAN_SAND_WET: l = (TerrainLook){ { 0.60f, 0.49f, 0.34f }, { 0.48f, 0.38f, 0.26f }, { 0.36f, 0.28f, 0.19f }, 0.75f, 0.45f, 0.6f }; break;
    case GRAN_EARTH: l = (TerrainLook){ { 0.33f, 0.25f, 0.17f }, { 0.24f, 0.17f, 0.11f }, { 0.17f, 0.12f, 0.08f }, 0.92f, 0.6f, 0.8f }; break;
    case GRAN_MUD: l = (TerrainLook){ { 0.30f, 0.22f, 0.15f }, { 0.22f, 0.16f, 0.10f }, { 0.16f, 0.11f, 0.07f }, 0.45f, 0.2f, 0.5f }; break;
    case GRAN_SNOW: l = (TerrainLook){ { 0.93f, 0.95f, 0.98f }, { 0.80f, 0.84f, 0.90f }, { 0.70f, 0.74f, 0.80f }, 0.7f, 0.4f, 0.4f }; break;
    case GRAN_GRAVEL: l = (TerrainLook){ { 0.52f, 0.50f, 0.47f }, { 0.42f, 0.40f, 0.37f }, { 0.32f, 0.31f, 0.29f }, 0.95f, 0.7f, 1.0f }; break;
    default: break;
    }
    return l;
}

// A material over the existing nodes: the attribute image (Non-Color) split into its channels; the color goes from
// the rest color to the disturbed one by R (disturbance) and darkens with A (wetness); G (the trail's depth, 0.5 at
// rest) and a fine noise make the relief; wet ground is glossier.
static void build_terrain_material(NodeTree* t, const char* key, int material) {
    TerrainLook l = look_of(material);
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 820, 0);
    int bsdf = nodetree_add_node(t, NODE_BSDF_PRINCIPLED, 540, 0);
    int img = nodetree_add_node(t, NODE_TEX_IMAGE, -560, 40);
    snprintf(t->nodes[img].image, sizeof t->nodes[img].image, "%s", key);
    t->nodes[img].prop[2] = IMAGE_COLORSPACE_NONCOLOR;
    t->nodes[img].prop[1] = IMAGE_EXT_EXTEND;
    int sep = nodetree_add_node(t, NODE_SEPARATE_COLOR, -300, 40);
    nodetree_link(t, img, 0, sep, 0);
    // disturbance: rest -> disturbed
    int mix1 = nodetree_add_node(t, NODE_MIX, -40, 200);
    t->nodes[mix1].prop[0] = MIX_DATA_COLOR;
    memcpy(t->nodes[mix1].in[5], l.rest, sizeof l.rest);
    memcpy(t->nodes[mix1].in[6], l.disturbed, sizeof l.disturbed);
    nodetree_link(t, sep, 0, mix1, 0);
    // wetness: -> wet color
    int mix2 = nodetree_add_node(t, NODE_MIX, 200, 200);
    t->nodes[mix2].prop[0] = MIX_DATA_COLOR;
    memcpy(t->nodes[mix2].in[6], l.wet, sizeof l.wet);
    nodetree_link(t, mix1, 2, mix2, 5);
    nodetree_link(t, img, 1, mix2, 0); // alpha = wetness
    nodetree_link(t, mix2, 2, bsdf, 0);
    // roughness: dry -> wet
    int rmix = nodetree_add_node(t, NODE_MAP_RANGE, 200, -40);
    t->nodes[rmix].in[3][0] = l.roughness;     // To Min
    t->nodes[rmix].in[4][0] = l.wet_roughness; // To Max
    nodetree_link(t, img, 1, rmix, 0);
    nodetree_link(t, rmix, 0, bsdf, 2);
    // relief: the trail depth plus grains
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -300, -220);
    t->nodes[noise].in[2][0] = 180.0f; // scale: grains
    t->nodes[noise].in[3][0] = 2.0f;
    int sum = nodetree_add_node(t, NODE_MATH, -40, -160);
    t->nodes[sum].prop[0] = MATH_MULTIPLY_ADD; // noise * 0.03 + depth
    t->nodes[sum].in[1][0] = 0.03f;
    nodetree_link(t, noise, 0, sum, 0);
    nodetree_link(t, sep, 1, sum, 2);
    int bump = nodetree_add_node(t, NODE_BUMP, 300, -200);
    t->nodes[bump].in[0][0] = l.bump;
    t->nodes[bump].in[1][0] = 0.05f;
    nodetree_link(t, sum, 0, bump, 2);
    nodetree_link(t, bump, 0, bsdf, 5);
    nodetree_link(t, bsdf, 0, out, 0);
    t->active = -1;
}

static int terrain_material(Scene* s, int object, int material) {
    char key[160];
    granular_attr_key(s, object, key, sizeof key);
    int m = scene_add_material(s, TR(granular_material_name(material)));
    if (m < 0) return -1;
    build_terrain_material(s->materials[m].tree, key, material);
    Object* o = &s->objects[object];
    if (o->slot_count == 0) object_add_slot(o);
    o->mat_slots[0] = m;
    o->active_slot = 0;
    TerrainLook l = look_of(material);
    memcpy(o->color, l.rest, sizeof o->color);
    return m;
}

int granular_add_terrain_plane(Scene* s, vec3 at, float size, int res, int material) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, TR("Terreno"));
    grid_mesh(&s->meshes[s->objects[o].mesh], size, res < 1 ? 1 : res);
    if (granular_add_terrain(s, o, material) < 0) return o;
    terrain_material(s, o, material);
    return o;
}

// A creature body: a capsule of radius r and height h standing on z = 0 (rings x segments), with a bulge of a head
static int creature_mesh(Scene* s, vec3 at, float r, float h) {
    int o = scene_add_uv_sphere(s, 32, 24, 1.0f, at);
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v]; // unit sphere: stretched into a capsule from 0 to h, a head wider near the top
        float t = (p.z + 1.0f) * 0.5f;
        float z = t * h;
        float w = r * (0.75f + 0.35f * sinf(t * TL_PI * 0.9f)) * (t > 0.85f ? 1.0f - (t - 0.85f) * 2.0f : 1.0f);
        m->co[v] = v3(p.x * w, p.y * w * 0.85f, z);
    }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    return o;
}

int granular_add_creature(Scene* s, vec3 at, int material) {
    int terrain = granular_add_terrain_plane(s, at, 6.0f, 150, material);
    GranularSettings* gs = terrain >= 0 ? granular_terrain_settings(s, terrain) : NULL;
    if (gs) {
        gs->max_depth = 0.8f; // what the creature leaves deeper than this stays solid (a crater, not a shaft)
        gs->depth = 0.3f;
        gs->frame_end = 96;
    }
    // the creature: a body skinned to a chain of 4 bones in an armature that rises out of the ground, swaying
    float body = 1.6f;
    int arm = scene_add_armature(s, v3(at.x, at.y, at.z - body - 0.25f));
    scene_rename_object(s, arm, TR("Esqueleto"));
    Armature* a = object_armature(s, &s->objects[arm]);
    if (!a) return terrain;
    a->bones[0].head = v3(0, 0, 0);
    a->bones[0].tail = v3(0, 0, body * 0.25f);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Corpo.0");
    for (int k = 1; k < 4; k++) {
        char name[32];
        snprintf(name, sizeof name, "Corpo.%d", k);
        int b = armature_add_bone(a, name, v3(0, 0, body * 0.25f * (float)k), v3(0, 0, body * 0.25f * (float)(k + 1)));
        if (b >= 0) armature_set_bone_parent(a, b, b - 1, true);
    }
    armature_update(a);
    int cr = creature_mesh(s, v3(at.x, at.y, at.z - body - 0.25f), 0.42f, body);
    if (cr >= 0) {
        scene_rename_object(s, cr, TR("Criatura"));
        Mesh* m = &s->meshes[s->objects[cr].mesh];
        int g[4];
        for (int k = 0; k < 4; k++) g[k] = mesh_vgroup_add(m, a->bones[k].name);
        for (uint32_t v = 0; v < m->vert_count; v++) { // linear blend between the bones along the height
            float t = clampf(m->co[v].z / body * 4.0f - 0.5f, 0.0f, 3.0f);
            int k0 = (int)floorf(t), k1 = k0 + 1 < 4 ? k0 + 1 : 3;
            float f = t - (float)k0;
            for (int k = 0; k < 4; k++)
                if (g[k] >= 0) m->vgroups[g[k]].w[v] = 0.0f;
            if (g[k0] >= 0) m->vgroups[g[k0]].w[v] += 1.0f - f;
            if (g[k1] >= 0) m->vgroups[g[k1]].w[v] += f;
        }
        m->weight_revision++;
        s->objects[cr].deform_modifier = true;
        s->objects[cr].deform_armature = arm;
        mods_add(s, cr, MOD_COLLISION);
        s->objects[cr].collision.friction = 0.4f;
        s->objects[cr].color[0] = 0.35f, s->objects[cr].color[1] = 0.42f, s->objects[cr].color[2] = 0.30f;
        mods_sync(s);
    }
    // rising: the root bone from under the ground to well above it (as in Blender, the Armature modifier deforms in
    // the armature's space, so moving the armature object would leave the unparented body behind); the body sways
    float zs[4] = { at.z - body - 0.25f, at.z - body * 0.6f, at.z - 0.25f, at.z + 0.2f };
    int frames[4] = { 1, 30, 60, 84 };
    float sway[4] = { 0.0f, 0.22f, -0.25f, 0.12f };
    for (int k = 0; k < 4; k++) {
        a->bones[0].loc = v3(0.0f, zs[k] - zs[0], 0.0f); // the root points up: its local Y is the world Z
        anim_key_bone(s, arm, 0, (float)frames[k], KEY_LOC, 0, 0);
        for (int b = 1; b < a->bone_count; b++) {
            float q[4];
            quat_from_axis_angle(v3(1, 0, 0), sway[k] * (float)b / 3.0f, q);
            memcpy(a->bones[b].quat, q, sizeof q);
            anim_key_bone(s, arm, b, (float)frames[k], KEY_ROT, 0, 0);
        }
    }
    for (int b = 0; b < a->bone_count; b++) quat_identity(a->bones[b].quat);
    a->bones[0].loc = v3(0, 0, 0);
    armature_update(a);
    if (s->frame_end < 96) s->frame_end = 96;
    scene_deselect_all(s);
    if (terrain >= 0) {
        s->objects[terrain].selected = true;
        s->active = terrain;
    }
    return terrain;
}

int granular_demo_scene(Scene* s, int material) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = 96;
    int terrain = granular_add_creature(s, v3(0, 0, 0), material);
    int cam = scene_add_camera(s, v3(0.0f, -5.2f, 1.9f), v3(TL_DEG2RAD(72.0f), 0.0f, 0.0f));
    (void)cam;
    int sun = scene_add_light_type(s, v3(2, -3, 5), LIGHT_SUN);
    if (sun >= 0) {
        s->objects[sun].rot = v3(TL_DEG2RAD(45.0f), TL_DEG2RAD(10.0f), TL_DEG2RAD(30.0f));
        s->objects[sun].light_power_w = 4.0f;
    }
    world_set_color(&s->world, &s->render, (const float[3]){ 0.4f, 0.45f, 0.55f }, s->render.world_strength);
    scene_deselect_all(s);
    if (terrain >= 0) {
        s->objects[terrain].selected = true;
        s->active = terrain;
    }
    return terrain;
}
