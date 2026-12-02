// Ready-made materials (Material > Add Preset, the Shader Editor's and the slots' menus): node trees for effects and hair
// looks. Water is glass with Cycles' water IOR, a volume absorption that tints the depth and wave bump; the stylized water
// is flat color bands by the view angle with a fresnel highlight band and Voronoi foam; the raindrop is clear water glass
// whose shadow rays pass (Light Path: no dark drops); the spark is an emission whose blackbody temperature and strength
// fall with the particle's age (Particle Info) and that fades out at the end of its life. The hair looks are the
// Principled Hair BSDF (melanin: brown, blond, red; Huang for fur) and the Hair Toon BSDF (anime, painted).
#pragma once
#include <stdbool.h>

#include "nodes.h"

struct Scene;

typedef enum MaterialPreset {
    MATPRESET_WATER = 0,
    MATPRESET_WATER_TOON,
    MATPRESET_RAINDROP,
    MATPRESET_SPARK,
    MATPRESET_HAIR_BROWN,
    MATPRESET_HAIR_BLOND,
    MATPRESET_HAIR_RED,
    MATPRESET_FUR,
    MATPRESET_HAIR_ANIME,
    MATPRESET_HAIR_PAINTED,
    // S16: the liquids' foam: the whitewater's (white, soft, a little light through it) and the water whose surface turns to
    // foam where the liquid's "foam" attribute is (the Attribute node mixes the water with the foam)
    MATPRESET_FOAM,
    MATPRESET_WATER_FOAM,
    // The simulation materials' shader nodes (nodes_sim.inc), one each
    MATPRESET_OCEAN,
    MATPRESET_LAKE,
    MATPRESET_WATER_TOON_NODE,
    MATPRESET_COTTON,
    MATPRESET_DENIM,
    MATPRESET_SILK,
    MATPRESET_VELVET,
    MATPRESET_WOOL,
    MATPRESET_SOIL,
    MATPRESET_MUD,
    MATPRESET_SAND,
    MATPRESET_SNOW,
    MATPRESET_ICE,
    MATPRESET_ROCK,
    MATPRESET_LAVA,
    MATPRESET_BARK,
    MATPRESET_LEAF,
    MATPRESET_BRICK_WALL,
    MATPRESET_COBBLESTONE,
    MATPRESET_WET_SURFACE,
    MATPRESET_RAIN_ASPHALT, // the rain (rain.h): dry materials through the Wet Surface node
    MATPRESET_RAIN_ROOF,
    MATPRESET_RAIN_CONCRETE,
    MATPRESET_RAIN_PAVERS,
    MATPRESET_RAIN_GLASS, // wave 0.10: the Rain Drops node on glass and on a wall
    MATPRESET_RAIN_WALL,
    // The materials wave of 2026-11-14: the everyday looks of the material library (Basics, Metals, Glass, Skin and
    // organic, Stylized), Principled BSDFs with a few textures; the rusted iron is two layers (material_layers.h)
    MATPRESET_PLASTIC,
    MATPRESET_PLASTIC_MATTE,
    MATPRESET_RUBBER,
    MATPRESET_CERAMIC,
    MATPRESET_CAR_PAINT,
    MATPRESET_WOOD,
    MATPRESET_MARBLE,
    MATPRESET_CONCRETE,
    MATPRESET_NEON,
    MATPRESET_CLAY,
    MATPRESET_GOLD,
    MATPRESET_SILVER,
    MATPRESET_COPPER,
    MATPRESET_ALUMINUM,
    MATPRESET_CHROME,
    MATPRESET_BRUSHED_STEEL,
    MATPRESET_RUSTY_IRON,
    MATPRESET_GLASS,
    MATPRESET_FROSTED_GLASS,
    MATPRESET_TINTED_GLASS,
    MATPRESET_DIAMOND,
    MATPRESET_SKIN_LIGHT,
    MATPRESET_SKIN_DARK,
    MATPRESET_WAX,
    MATPRESET_JADE,
    MATPRESET_TOON,
    MATPRESET_TOON_RIM,
    MATPRESET_HOLOGRAM,
    MATPRESET_COUNT
} MaterialPreset;

const char* material_preset_name(int preset); // msgid
const char* material_preset_tip(int preset);  // msgid
bool material_preset_is_hair(int preset);
// The menu's groups (Effects, Hair, Liquids, Fabrics, Terrain, Nature and buildings): a preset's group and the groups' names
// (msgids).
#define MATPRESET_CATEGORIES 11
int material_preset_category(int preset);
const char* material_preset_category_name(int category);
// The groups in the order the menus and the library show them (the everyday looks first): the group at position pos.
int material_preset_category_at(int pos);
// Words a search also finds a preset by (msgid: "metal brilho joia"), "" when none.
const char* material_preset_tags(int preset);
// The tree of a preset (replaces t).
void material_preset_build(NodeTree* t, int preset);
// A new material made from a preset, named after it (translated, made unique); its index or -1.
int scene_add_material_preset(struct Scene* s, int preset);
// The preset's material on a particle system's emitter: reused when a material of that name exists, put in a new slot
// of the emitter and chosen as the system's material (Rain: the raindrop, Sparks: the spark). The material's index.
int material_preset_for_particles(struct Scene* s, int system, int preset);
