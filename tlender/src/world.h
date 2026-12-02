// The World (Blender's bpy.data.worlds[0] of the scene): a shader node tree whose World Output's Surface is the light
// coming from every direction rays leave the scene in (Background, Environment Texture, Sky...), and whose Volume fills
// the space. The render compiles the tree like a material (svm_compile_world) and, unless it is a constant color,
// importance samples it as a light (the map of kernel/kernel_world.h, Cycles' background light).
//
// A scene without a tree (old files, scenes made in code) has the constant world of its RenderSettings: world_color
// times world_strength, and the material of world_volume as its volume. world_ensure_tree turns that into Blender's
// default world tree (Background -> World Output); from then on the tree is what renders, and world_color stays
// Blender's world.color (the Viewport Display color the Solid view's World background shows).
#pragma once
#include <stdbool.h>

#include "nodes.h"
#include "storm.h"

// Cycles' world sampling (world.cycles.sampling_method)
typedef enum WorldSampling { WORLD_SAMPLING_AUTO = 0, WORLD_SAMPLING_MANUAL = 1, WORLD_SAMPLING_NONE = 2 } WorldSampling;
#define WORLD_MAP_DEFAULT 1024 // Cycles' sample_map_resolution
#define WORLD_MAP_MAX 8192     // the widest importance map typed in the field (the slider goes to 4096; memory)
#define WORLD_NAME_LEN 64

struct RenderSettings;

typedef struct World {
    NodeTree* tree;      // owned; NULL: the constant world of RenderSettings (see above)
    char name[WORLD_NAME_LEN]; // "World"
    int sampling;        // WorldSampling
    int map_resolution;  // width of the importance map (Manual); 0 = WORLD_MAP_DEFAULT
    StormSettings storm; // the weather of its Sky node: gusts and shear, storm clouds, lightning (storm.h; .tlend v87)
} World;

// The render settings that belong to the World (the World panel, set_world and the sky presets write them), kept by an
// undo step beside the World itself (app.c's UndoState): the constant world and Viewport Display color, the exposure a
// sky preset sets, Film > Transparent and the World's volume material.
typedef struct WorldRenderState {
    float color[3];
    float strength;
    float exposure;
    bool film_transparent;
    int volume;
} WorldRenderState;
void world_render_capture(WorldRenderState* out, const struct RenderSettings* r);
void world_render_restore(struct RenderSettings* r, const WorldRenderState* st); // the other settings stay

void world_free(World* w);
bool world_copy(World* dst, const World* src); // deep copy (dst must not own a tree); false without memory
// Blender's new world tree: Background (color, strength) -> World Output.
void nodetree_default_world(NodeTree* t, const float color[3], float strength);
// Makes the tree from the RenderSettings' constant world when there is none (the default world of old files). False
// without memory.
bool world_ensure_tree(World* w, const struct RenderSettings* r);
// The World Output node of a tree, -1 if none.
int nodetree_world_output(const NodeTree* t);
// The world is one color in every direction (a Background with constant inputs, or nothing): its radiance in rgb.
// False when it varies (a texture, Light Path...), which renders it by its program and its importance map.
bool world_constant_radiance(const World* w, const struct RenderSettings* r, float rgb[3]);
// The Background node feeding the World Output directly (its color and strength are the world's simple settings), -1.
int world_background_node(const NodeTree* t);
// Width of the importance map the render makes (Auto: from the environment textures' size, 256..1024; 0: none).
int world_map_width(const World* w, int env_image_width);
// Node types a world tree offers in the Add menu (Blender's poll: no BSDFs, no Material Output; material trees don't
// offer World Output and Background).
bool node_type_in_world(int type);
bool node_type_in_material(int type);
// Sets the world's simple color: RenderSettings' constant world (and Viewport Display color) and, with a tree, its
// Background's color and strength (preset scenes made in code).
void world_set_color(World* w, struct RenderSettings* r, const float rgb[3], float strength);
