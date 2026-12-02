// Texturing (the Texturing workspace, like Adobe Substance 3D Painter): a project per mesh object, a texture set per
// material slot, channels (Base Color, Metallic, Roughness, Normal, Height...), and a layer stack per texture set with
// paint, fill, folder and instance layers, a blend mode and an opacity per channel, masks, and effects inside the
// content and the mask (fill, paint, generator, filter, levels, color selection, anchor). Pure data and operations
// here (no UI, no GPU; also in the tests): texcomp.c composites the stack (CPU), texgpu.c on the GPU, texbrush.c paints,
// texlib.c is the library, texexport.c writes the textures, texio.c the file.
//
// The result feeds the object's material: each texture set's material gets Image Texture nodes (labeled
// "Texturing: <channel>") whose images are in-memory keys ("texset:<project>:<set>:<channel>", texpaint_image_key)
// served by the image cache from the CPU composite (texpaint_image_provider), so F12, the exporters and the .blend
// work as with any image; the Texture Paint mode draws straight from the GPU composite instead.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "meshmaps.h"
#include "texstore.h"

struct Scene;
struct Object;
struct Material;

#define TEX_NAME_LEN 64
#define TEX_GEN_ID_LEN 48
#define TEX_MAX_PARAMS 16
#define TEX_MIN_RES 128
#define TEX_MAX_RES 8192
#define TEX_KEY_PREFIX "texset:"

// --- Channels ---

typedef enum TexChannel {
    TCH_BASE_COLOR = 0, TCH_METALLIC, TCH_ROUGHNESS, TCH_NORMAL, TCH_HEIGHT, TCH_EMISSIVE, TCH_OPACITY, TCH_AO,
    TCH_SPECULAR, TCH_COAT, TCH_COAT_ROUGHNESS, TCH_SHEEN, TCH_SHEEN_COLOR, TCH_SCATTERING, TCH_ANISO_LEVEL,
    TCH_ANISO_ANGLE, TCH_TRANSMISSION,
    TCH_USER0, TCH_USER1, TCH_USER2, TCH_USER3, TCH_USER4, TCH_USER5, TCH_USER6, TCH_USER7,
    TCH_COUNT
} TexChannel;

// The storage formats of a channel (Substance's ChannelFormat). 16-bit fixed and 32-bit float channels keep half floats.
typedef enum TexChannelFormat {
    TCF_SRGB8 = 0, TCF_L8, TCF_RGB8, TCF_L16, TCF_RGB16, TCF_L16F, TCF_RGB16F, TCF_L32F, TCF_RGB32F, TCF_COUNT
} TexChannelFormat;

typedef enum TexChannelKind { TCK_GRAY = 0, TCK_COLOR = 1, TCK_NORMAL = 2 } TexChannelKind;

typedef struct TexChannelDef {
    const char* id;          // file and image keys ("basecolor")
    const char* name_msgid;  // "Base Color" (N_)
    int kind;                // TexChannelKind
    float def[3];            // the stack's bottom (an empty texture set)
    int format;              // default TexChannelFormat
    const char* socket;      // the Principled BSDF input it feeds (Blender's name), NULL: none
    bool non_color;          // the image is data (the node's Non-Color)
} TexChannelDef;

const TexChannelDef* texchannel_def(int ch);
int texchannel_find(const char* id); // -1
const char* texformat_name(int fmt); // "sRGB8", "L8"...
bool texformat_color(int fmt);       // three components
bool texformat_8bit(int fmt);
int texformat_plane(int fmt);        // the TexPlaneFormat of a paint plane of this format (value + coverage)

// --- Blending modes (Substance's, layerstack.BlendingMode; the numbers of kernel/texpaint_kernel.h's TKB_*) ---

typedef enum TexBlendMode {
    TBM_NORMAL = 0, TBM_PASSTHROUGH, TBM_DISABLE, TBM_REPLACE, TBM_MULTIPLY, TBM_DIVIDE, TBM_INV_DIVIDE, TBM_DARKEN,
    TBM_LIGHTEN, TBM_LINEAR_DODGE, TBM_SUBTRACT, TBM_INV_SUBTRACT, TBM_DIFFERENCE, TBM_EXCLUSION, TBM_SIGNED_ADD,
    TBM_OVERLAY, TBM_SCREEN, TBM_LINEAR_BURN, TBM_COLOR_BURN, TBM_COLOR_DODGE, TBM_SOFT_LIGHT, TBM_HARD_LIGHT,
    TBM_VIVID_LIGHT, TBM_LINEAR_LIGHT, TBM_PIN_LIGHT, TBM_TINT, TBM_SATURATION, TBM_COLOR, TBM_VALUE,
    TBM_NORMAL_COMBINE, TBM_NORMAL_DETAIL, TBM_NORMAL_INV_DETAIL, TBM_COUNT
} TexBlendMode;
const char* texblend_name(int mode); // msgid
const char* texblend_id(int mode);   // file ("normal", "multiply"...)
int texblend_find(const char* id);   // -1
// Blending a single value (the CPU reference of the kernel; tests): kind TexChannelKind.
void texblend_eval(int mode, const float below[3], const float top[3], int kind, float out[3]);

// --- Sources (what a fill or a channel of a fill shows) ---

typedef enum TexSourceKind {
    TSRC_NONE = 0,   // the channel is not affected
    TSRC_UNIFORM,    // a value
    TSRC_IMAGE,      // an image (the image cache: a file or a key)
    TSRC_PROCEDURAL, // a texgen procedural (texgen.h)
    TSRC_COUNT
} TexSourceKind;

typedef struct TexSource {
    uint8_t kind;                  // TexSourceKind
    bool invert;
    float value[3];                // TSRC_UNIFORM; the tint of an image or procedural (multiplies it)
    bool ramp;                     // image / procedural: its gray picks between value (0) and value2 (1) instead
    float value2[3];
    char image[TL_IMAGE_PATH_LEN]; // TSRC_IMAGE
    char gen[TEX_GEN_ID_LEN];      // TSRC_PROCEDURAL: TexGenDef.id
    float params[TEX_MAX_PARAMS][4];
    unsigned seed;
    uint8_t image_channel;         // TSRC_IMAGE: 0 the color (gray channels: red), 1..4 only R, G, B or A (packed maps: ORM...)
} TexSource;

// How a fill puts its images and procedurals on the mesh (Substance's projection modes).
typedef enum TexProjection { TPROJ_UV = 0, TPROJ_TRIPLANAR, TPROJ_PLANAR, TPROJ_SPHERICAL, TPROJ_CYLINDRICAL, TPROJ_COUNT } TexProjection;

typedef struct TexFill {
    uint8_t projection;     // TexProjection
    float scale[2];         // UV repetitions (1, 1)
    float offset[2];
    float rotation;         // radians
    float tri_hardness;     // triplanar: how sharp the blend between the three planes is (0..1)
    bool closest;           // nearest texel (else linear)
    char material[TEX_NAME_LEN]; // the library material it came from ("" none)
    TexSource src[TCH_COUNT];
} TexFill;

// --- Effects (inside a layer's content or its mask) ---

typedef enum TexEffectType {
    TFX_PAINT = 0,   // painted texels (content: a plane per channel; mask: one plane)
    TFX_FILL,        // a TexFill (content: per channel; mask: its first grayscale source)
    TFX_GENERATOR,   // a texgen generator (mesh maps -> a grayscale value)
    TFX_FILTER,      // a texgen filter on what is below it in the stack
    TFX_LEVELS,      // Levels
    TFX_COLOR_SELECT,// a mask from the ID map's colors
    TFX_ANCHOR,      // an anchor point: what the stack is up to here, for the generators above (micro details)
    TFX_COUNT
} TexEffectType;
const char* texeffect_name(int type); // msgid

#define TEX_MAX_PICK 8

typedef struct TexEffect {
    uint32_t uid;
    char name[TEX_NAME_LEN];
    uint8_t type;             // TexEffectType
    bool on;
    uint8_t blend;            // TexBlendMode (in a mask: the grayscale modes)
    float opacity;
    TexPlane* paint[TCH_COUNT]; // TFX_PAINT: content planes (lazy, NULL until painted); a mask uses paint[0] (TPF_R8)
    TexFill fill;             // TFX_FILL
    char gen[TEX_GEN_ID_LEN]; // TFX_GENERATOR / TFX_FILTER
    float params[TEX_MAX_PARAMS][4];
    unsigned seed;
    uint32_t ch_mask;         // TFX_FILTER / TFX_LEVELS in content: the channels it changes (0: all)
    float levels[5];          // in min, in max, gamma, out min, out max
    float pick[TEX_MAX_PICK][3]; // TFX_COLOR_SELECT: ID colors (linear 0..1)
    int pick_count;
    float pick_tolerance;
} TexEffect;

// --- Layers ---

typedef enum TexLayerType { TLT_PAINT = 0, TLT_FILL, TLT_FOLDER, TLT_INSTANCE, TLT_COUNT } TexLayerType;

typedef struct TexLayer {
    uint32_t uid;
    char name[TEX_NAME_LEN];
    uint8_t type;            // TexLayerType
    uint8_t depth;           // the outline: a folder's children follow it with depth + 1
    bool visible, expanded;  // expanded: a folder shows its children in the Layers panel
    bool has_mask, mask_on;
    uint8_t mask_bg;         // a new mask: 0 black (nothing), 1 white (everything)
    uint32_t ch_on;          // bit per TexChannel: the channels the layer affects
    uint8_t blend[TCH_COUNT];
    float opacity[TCH_COUNT];
    TexEffect* content;      // bottom first (the Layers panel lists them top first)
    int content_count;
    TexEffect* mask;         // bottom first
    int mask_count;
    uint32_t instance_of;    // TLT_INSTANCE: the source layer's uid (in any texture set of the project)
    char source[TEX_NAME_LEN]; // the library item it was made from (smart material, smart mask...), "" none
    uint32_t revision;       // bumped on every change (the caches follow it)
} TexLayer;

// --- Texture sets and projects ---

typedef struct TexChannelSlot {
    bool on;
    uint8_t format;          // TexChannelFormat
    char label[32];          // user channels: their name
} TexChannelSlot;

// The mesh maps of a set (meshmaps.h), shared between undo steps (reference counted).
typedef struct TexMaps {
    int refs;
    MeshMapSet* tiles;       // one set of maps per UV tile of the texture set (TexSet.tiles order)
    int tile_count;
    MeshMapSettings settings;
    uint32_t serial;         // bumped by every bake
    uint64_t mesh_key;       // I34: what the bake read (texpaint_bake_key; runtime, 0 unknown): Auto Rebake compares it
} TexMaps;

typedef struct TexSet {
    uint32_t uid;
    char name[TEX_NAME_LEN];
    int slot;                // material slot of the object
    int width, height;       // texels, powers of two (TEX_MIN_RES..TEX_MAX_RES)
    int tile_count;          // UV tiles: 1 (the 0..1 square, or tile 1001 when udim)
    int* tiles;              // the UDIM numbers (1001...)
    bool udim;
    TexChannelSlot ch[TCH_COUNT];
    TexLayer* layers;        // outline order: index 0 is the top of the stack
    int layer_count, layer_cap;
    int active;              // active layer, -1
    bool active_mask;        // the mask of the active layer is selected (painting goes there)
    int active_effect;       // -1: the layer's own content / mask paint; else an effect index in the selected stack
    float height_strength;   // height -> normal in the viewport and the exported normal (Substance's "Height force")
    TexMaps* maps;           // NULL until baked
    uint32_t revision;       // bumped on every change of the set (structure or texels)
} TexSet;

typedef struct TexProject {
    uint32_t uid;
    char object[64];         // the mesh object (by name: renaming follows, texpaint_object_renamed)
    char template_id[TEX_NAME_LEN];
    TexSet* sets;
    int set_count;
    int active_set;
    bool bound;              // the materials have the texture set's nodes
} TexProject;

typedef struct TexPaintData {
    TexProject* projects;
    int count, cap;
    uint32_t next_uid;
    struct TexRuntime* rt;   // caches (texcomp.c), not copied
    bool images_stale;       // the image cache's texset images are behind (texpaint_images_refresh)
} TexPaintData;

// --- Templates (Substance's .spt: the channels a new project starts with) ---

typedef struct TexTemplate {
    const char* id;
    const char* name_msgid;
    uint32_t channels;       // bit per TexChannel
    uint8_t formats[TCH_COUNT]; // 0xff: the channel's default
} TexTemplate;
int textemplate_count(void);
const TexTemplate* textemplate_get(int i);
const TexTemplate* textemplate_find(const char* id); // NULL: the first (PBR Metallic Roughness)

// --- Data ---

TexPaintData* texpaint_data(struct Scene* s);              // made on first use (NULL without memory)
void texpaint_data_free(TexPaintData* d);                  // and its runtime
TexPaintData* texpaint_data_copy(const TexPaintData* d);   // undo: shares the texels (no runtime)
// Puts a copy's contents in the scene's data (undo), keeping the runtime caches. The copy is consumed.
void texpaint_data_restore(struct Scene* s, TexPaintData* copy);
uint32_t texpaint_new_uid(TexPaintData* d);

void texfill_default(TexFill* f);
void texsource_uniform(TexSource* s, float r, float g, float b);
void texeffect_init(TexEffect* e, int type, uint32_t uid);
void texeffect_free(TexEffect* e);
bool texeffect_copy(TexEffect* dst, const TexEffect* src); // dst uninitialized
void texlayer_free(TexLayer* l);
bool texlayer_copy(TexLayer* dst, const TexLayer* src);   // shares the texels; same uids
void texset_free(TexSet* t);
bool texset_copy(TexSet* dst, const TexSet* src);
void texproject_free(TexProject* p);
bool texproject_copy(TexProject* dst, const TexProject* src);
TexMaps* texmaps_ref(TexMaps* m);
void texmaps_unref(TexMaps* m);

// --- Projects ---

TexProject* texproject_find(struct Scene* s, const char* object); // NULL
TexProject* texproject_of(struct Scene* s, const struct Object* o);
TexProject* texproject_by_uid(struct Scene* s, uint32_t uid);
TexSet* texproject_set_by_uid(TexProject* p, uint32_t uid);
// A new project for a mesh object: a texture set per material slot (one "DefaultMaterial" set and a material when the
// object has none), the template's channels, a resolution (one of TEX_MIN_RES..TEX_MAX_RES), UDIM tiles from the
// UVs when udim, a fill layer at the bottom like Substance's new project; the materials get their nodes. NULL when the
// object is no mesh or without memory.
TexProject* texproject_create(struct Scene* s, int object, const char* template_id, int resolution, bool udim);
void texproject_remove(struct Scene* s, TexProject* p); // the materials keep their nodes (their images go blank)
void texpaint_object_renamed(struct Scene* s, const char* old_name, const char* new_name);

// --- Texture sets ---

// The set's resolution: every plane resampled (bilinear down / up), like Substance's size change.
bool texset_set_resolution(TexSet* t, int width, int height);
void texset_channel_add(TexSet* t, int ch, int format);
void texset_channel_remove(TexSet* t, int ch);
void texset_channel_format(TexSet* t, int ch, int format); // the paint planes converted
int texset_tile_index(const TexSet* t, int number);        // -1
// The UDIM tiles the mesh's faces of the set's slot use (sorted, at most cap); 1 (1001) when none.
int texset_detect_tiles(const struct Scene* s, const struct Object* o, int slot, int* tiles, int cap);
void texset_touch(TexSet* t);                               // revision + 1

// --- Layers (each a texset_touch) ---

// Adds above the active layer (or at the top), in its folder; returns the index, -1.
int texset_add_layer(TexPaintData* d, TexSet* t, int type, const char* name);
// A fill layer with a library material's fill (NULL: Substance's default fill: base color, roughness, metallic).
int texset_add_fill(TexPaintData* d, TexSet* t, const TexFill* fill, const char* name);
void texset_delete_layer(TexSet* t, int index);             // a folder takes its children
int texset_duplicate_layer(TexPaintData* d, TexSet* t, int index); // the copy above (new uids, texels shared)
// Moves layer `index` (with its children) to sit above `target` (target == layer_count: at the bottom), at depth
// `depth` (into a folder: the folder's depth + 1). False when the move is not possible (into itself).
bool texset_move_layer(TexSet* t, int index, int target, int depth);
// The layers in [first, last] (siblings) into a new folder at their place; returns the folder's index.
int texset_group_layers(TexPaintData* d, TexSet* t, int first, int last);
int texset_layer_end(const TexSet* t, int index);           // one past its last child
int texset_layer_parent(const TexSet* t, int index);        // -1 at the root
int texset_find_layer(const TexSet* t, uint32_t uid);       // -1
TexLayer* texset_layer_uid(TexProject* p, uint32_t uid, TexSet** set); // in any set of the project
void texlayer_init(TexLayer* l, int type, uint32_t uid, const char* name);
void texlayer_touch(TexLayer* l);
void texlayer_set_blend(TexLayer* l, int ch, int mode);     // ch -1: every channel
void texlayer_set_opacity(TexLayer* l, int ch, float opacity);
// Adds a mask (bg 0 black, 1 white) with a paint effect, or nothing when it has one.
void texlayer_add_mask(TexPaintData* d, TexLayer* l, int bg);
void texlayer_remove_mask(TexLayer* l);
// Adds an effect on top of the content (mask false) or the mask stack; returns it (NULL without memory).
TexEffect* texlayer_add_effect(TexPaintData* d, TexLayer* l, bool mask, int type);
void texlayer_remove_effect(TexLayer* l, bool mask, int index);
bool texlayer_move_effect(TexLayer* l, bool mask, int index, int to);
// The paint plane a brush writes to: of the content's paint effect (channel ch) or of the mask (ch ignored). Made
// when missing (the set's size and tiles, the channel's format). NULL when the target has no paint effect.
TexPlane* texlayer_paint_plane(TexLayer* l, const TexSet* t, bool mask, int effect, int ch);

// --- Material binding and images ---

void texpaint_image_key(const TexProject* p, const TexSet* t, int ch, char* out, size_t cap); // "<UDIM>" when udim
// The material of the set (the object's slot), made when missing; its Principled BSDF gets an Image Texture per enabled
// channel (and Normal Map for the normal). False without memory.
bool texpaint_bind_material(struct Scene* s, TexProject* p, TexSet* t);
// The Principled BSDF of the set's material (its Subsurface Radius, Scale and Method go with the Scattering channel), NULL
struct Node* texpaint_set_principled(struct Scene* s, const TexProject* p, const TexSet* t);
void texpaint_bind_all(struct Scene* s, TexProject* p);
// The image cache's provider for "texset:" keys (image.h): the CPU composite as RGBA8, top row first.
uint8_t* texpaint_image_provider(const char* key, int* w, int* h, char* err, size_t err_cap);
void texpaint_image_provider_install(void); // registers it (main.c and the tests); the scene it reads is set below
void texpaint_set_provider_scene(struct Scene* s);
// The set's images in the cache read again (after the composite changed: the render, the exporters see the new texels).
void texpaint_images_reload(const TexProject* p, const TexSet* t);

// Totals of a set (the status line): layers, allocated paint blocks and their bytes.
void texset_stats(const TexSet* t, int* layers, int* blocks, size_t* bytes);
// The image cache's "texset:" images follow the data lazily: marked stale after strokes and undo (the Texture Paint
// mode draws from the GPU), read again (the CPU composite) when the render, an export or another mode needs them.
void texpaint_images_stale(struct Scene* s);
void texpaint_images_refresh(struct Scene* s);
struct Scene* texpaint_get_provider_scene(void);
// A texgen definition by id, also the ids of before the baker's texgen.c (projects and library files of then)
const struct TexGenDef* texpaint_gen_find(const char* id);
