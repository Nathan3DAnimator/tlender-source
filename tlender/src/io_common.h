// Shared by the interchange formats of File > Import / Export (FBX, glTF, Alembic, USD, OBJ, STL, PLY; io_formats.h):
// the import/export options and report, axis conversion, appending an import scene into the current one, and the
// conversion between Tlender materials (node trees) and the simple PBR description those formats store.
//
// An importer reads the file into a scene of its own (scene_init_empty), converted to Tlender's units and axes, and
// hands it to io_import_finish, which appends it to the current scene (names that exist get ".001"; nothing changes
// on failure), selects the new objects and evaluates the scene. An exporter reads the scene (object_eval_mesh for the
// deformed mesh) and leaves it as it was.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "image.h"
#include "math3d.h"
#include "scene.h"

// --- Axes ------------------------------------------------------------------------------------
// Tlender (like Blender) is Z up, -Y forward ("front" view looks along +Y). A file's axes are given the way Blender's
// importers/exporters do: the file's forward and up axes (OBJ: -Z forward, Y up).
typedef enum IoAxis { IO_AXIS_X, IO_AXIS_Y, IO_AXIS_Z, IO_AXIS_NEG_X, IO_AXIS_NEG_Y, IO_AXIS_NEG_Z, IO_AXIS_COUNT } IoAxis;

const char* io_axis_name(IoAxis a); // "X", "-Z"...
vec3 io_axis_vec(IoAxis a);
// Rotation taking vectors in the file's axes (forward, up) to Tlender's (Blender's axis_conversion with to_forward = Y,
// to_up = Z). Identity when forward = Y and up = Z. Invalid pairs (the same axis twice) give the identity.
mat4 io_axis_to_tlender(IoAxis forward, IoAxis up);
// The inverse: Tlender to the file's axes (exporters).
mat4 io_axis_from_tlender(IoAxis forward, IoAxis up);

// --- Options ---------------------------------------------------------------------------------
// Which of the options below a format uses (IoFormat.import_opts / export_opts): the windows only show those.
typedef enum IoOptionBits {
    IO_OPT_SCALE = 1u << 0,
    IO_OPT_AXES = 1u << 1,
    IO_OPT_FILE_AXES = 1u << 2,     // import: the file states its axes/units (FBX, glTF, USD): "use the file's"
    IO_OPT_MATERIALS = 1u << 3,
    IO_OPT_ANIMATION = 1u << 4,
    IO_OPT_ARMATURES = 1u << 5,     // bones + skin weights
    IO_OPT_CAMERAS = 1u << 6,
    IO_OPT_LIGHTS = 1u << 7,
    IO_OPT_NORMALS = 1u << 8,       // import: smooth shading from the normals; export: write normals
    IO_OPT_UVS = 1u << 9,
    IO_OPT_MERGE_VERTS = 1u << 10,  // import: weld vertices split by a per-vertex layout (glTF, STL, PLY)
    IO_OPT_SELECTED_ONLY = 1u << 11,
    IO_OPT_APPLY_DEFORM = 1u << 12, // export: write the armature-deformed mesh
    IO_OPT_TRIANGULATE = 1u << 13,
    IO_OPT_FRAME_RANGE = 1u << 14,  // export: frame range and step (animation, caches)
    IO_OPT_BAKE = 1u << 15,         // export: a key on every frame (layers, AnimGraph, constraints, drivers)
    IO_OPT_PATH_MODE = 1u << 16,    // export: how image paths are written (IoPathMode)
    IO_OPT_VARIANT = 1u << 17,      // the format's own choice (IoFormat.variants: binary/ASCII, .glb/.gltf...)
    IO_OPT_VISIBLE_ONLY = 1u << 18,
    IO_OPT_USD_LAYER = 1u << 19,    // export: only the edits of a linked USD stage, as a layer over it (usd_layers.h)
    IO_OPT_MATERIALX = 1u << 20,    // export: MaterialX shading networks besides the format's own surface (mtlx.h)
    IO_OPT_END_BONES = 1u << 21,    // import: keep a skeleton's "<bone>_end" tip markers as hidden bones (FBX, RG6)
} IoOptionBits;

typedef enum IoPathMode {
    IO_PATH_AUTO = 0,  // relative when the image is under the file's folder, else absolute
    IO_PATH_ABSOLUTE,
    IO_PATH_RELATIVE,
    IO_PATH_COPY,      // copy the images next to the file (relative paths)
    IO_PATH_EMBED,     // inside the file, when the format can (FBX, GLB, USDZ)
    IO_PATH_COUNT
} IoPathMode;
const char* io_path_mode_name(IoPathMode m); // msgid

typedef struct IoImportOptions {
    float scale;            // multiplies the file's lengths (after the file's own unit when it states one)
    IoAxis forward, up;     // the file's axes
    bool use_file_axes;     // the file states its axes/units (FBX, glTF, USD): use them instead of forward/up
    bool materials, animation, armatures, cameras, lights;
    bool smooth_from_normals; // shade smooth when the file's normals are smooth (Tlender has no custom normals)
    bool merge_vertices;
    bool select_imported;
    int variant;            // format-specific (IoFormat.variants)
    // FBX of the RGB MoCap (plan RG, RG6): its leaf bones "<bone>_end", which only mark where a chain ends, kept as
    // hidden bones. Off (default): they give their parent bone its length and are not made. Other files keep them, as
    // Blender does.
    bool keep_end_bones;
} IoImportOptions;

typedef struct IoExportOptions {
    bool selected_only, visible_only;
    float scale;
    IoAxis forward, up;
    bool apply_deform;      // the armature-deformed mesh (object_eval_mesh) instead of the rest mesh + skin
    bool triangulate;
    bool normals, uvs, materials;
    bool armatures;         // skeleton and skin weights
    bool animation;
    bool bake;              // a key on every frame (layers, AnimGraph, constraints, drivers baked)
    int frame_start, frame_end, frame_step; // frame_end < frame_start: the scene's frame range
    bool cameras, lights;
    int path_mode;          // IoPathMode
    int variant;            // format-specific (IoFormat.variants)
    bool apply_modifiers;   // the modifier stacks applied (Blender's default); a skinned mesh keeps its rest mesh + skin
    bool usd_edit_layer;    // USD: write only what changed in the linked stage, as a layer over it (P6; off)
    bool materialx;         // USD: a MaterialX network per material too (outputs:mtlx:surface; P6; off)
    int materialx_model;    // MtlxModel of that network
} IoExportOptions;

// Neutral defaults (every option on, scale 1, Tlender's axes); io_format_defaults gives each format Blender's.
void io_import_options_default(IoImportOptions* o);
void io_export_options_default(IoExportOptions* o);

// --- Report ----------------------------------------------------------------------------------
typedef struct IoReport {
    int objects, meshes, vertices, faces, materials, images, armatures, bones, actions, cameras, lights, frames;
    int skipped;            // things left out (see warnings)
    char warnings[2048];    // translated text, one item per line ("" if none)
    double seconds;
    int shape_keys;         // shape keys (morph targets, blend shapes) read or written
} IoReport;

// Appends a line to the warnings (fmt is already translated: TR("...")). Lines that do not fit are dropped.
void io_report_warn(IoReport* r, const char* fmt, ...);
// One translated line with the counts and the time ("3 objetos, 2 malhas, ... (12.3 ms)").
void io_report_summary(const IoReport* r, char* out, size_t cap);

// --- Import into the scene -------------------------------------------------------------------
// Moves tmp's data into dst (append): objects, meshes, materials, armatures, actions, rig data and markers. Names that
// exist get the lowest free ".NNN" and references by name (constraint targets, Action constraints) follow. Everything
// that allocates runs first, so a failure (false, no memory) leaves dst as it was. Optional maps (caller frees): the
// dst index of each tmp mesh slot / material (-1: none).
typedef struct IoMergeMap {
    int* mesh_of;     // [tmp->mesh_cap]
    int* material_of; // [tmp->material_count]
} IoMergeMap;
bool io_scene_merge(Scene* dst, Scene* tmp, IoMergeMap* map);
// The common tail of every importer: io_scene_merge, select the new objects (opt->select_imported: deselects the
// others and makes the first visible root active), evaluate the scene at its current frame and count objects,
// meshes, materials, cameras and lights into the report. tmp is cleared either way. False (no memory) leaves s as it
// was, with the message in err.
bool io_import_finish(Scene* s, Scene* tmp, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);

// --- Export helpers ----------------------------------------------------------------------------
// The objects an exporter writes: the visible/selected filters of the options and the camera/light/armature
// switches, plus (armatures on, apply_deform off) the armatures the written meshes' Armature modifiers use. A child of
// an object left out keeps its world transform (object_matrix). Returns a calloc'ed bool per object (caller frees);
// NULL without memory.
bool* io_export_object_mask(const Scene* s, const IoExportOptions* opt);
// The frame range of the options (the scene's when frame_end < frame_start) and its step (>= 1).
void io_export_frames(const Scene* s, const IoExportOptions* opt, int* start, int* end, int* step);

// --- Paths -----------------------------------------------------------------------------------
// The folder of a file path (without the trailing separator; "." when there is none).
void io_dirname(const char* path, char* out, size_t cap);
// A path stored in a file, made absolute against the file's folder (handles "/" and "\\", "./", "//" Blender-style).
void io_resolve_path(const char* file_dir, const char* stored, char* out, size_t cap);
// The rest of path after the folder dir and a separator ("tex/a.png" for "C:/proj/tex/a.png" in "C:\proj"), NULL when
// path is not inside dir. Case and / \ ignored on Windows.
const char* io_path_under(const char* dir, const char* path);
// Relative paths of the .tlend (#160, Blender's "//"): while a .tlend is written or read on this thread, the paths of
// files inside its folder are stored "//sub/file.png" (when relative) and the stored "//" ones read back against the
// folder it is read from. A push returns the base before it, for the pop.
typedef struct IoPathBase {
    char dir[1024];
    bool relative;
} IoPathBase;
IoPathBase io_path_base_push(const char* tlend_path, bool relative);
void io_path_base_pop(const IoPathBase* prev);
void io_path_store(const char* path, char* out, size_t cap); // what to write for a file path
void io_path_load(const char* stored, char* out, size_t cap); // what a stored path stands for
// The path to write for an image according to the mode (IO_PATH_COPY copies the file next to `out_file` and returns
// the relative name; IO_PATH_EMBED is decided by the exporter and treated as AUTO here). False if a copy failed.
bool io_image_path_for_export(const char* image, const char* out_file, int path_mode, char* out, size_t cap);
// Creates a folder (UTF-8; true if it exists afterwards).
bool io_make_dir(const char* path);
// The folder for files embedded in an imported file: <its folder>/<its name>_textures, else (not writable)
// %APPDATA%\Tlender\textures\<its name>. "" when neither can be made.
void io_embedded_dir(const char* file_path, char* out, size_t cap);
// Writes embedded bytes to <dir>/<name>.<ext> (characters a path can't hold replaced; name.001.ext... when another
// file has the name), or finds the identical file written by an earlier import. False when it can't be written.
bool io_extract_file(const char* dir, const char* name, const char* ext, const void* data, size_t len, char* out,
                     size_t cap);
// The image format of a file's first bytes ("png", "jpg", "exr", "hdr", "tga", "bmp", "tif", "webp"), NULL if unknown.
const char* io_image_ext_of(const void* data, size_t len);

// --- Materials <-> PBR -------------------------------------------------------------------------
// What FBX, glTF, USD (UsdPreviewSurface) and OBJ/MTL store, in Principled BSDF terms. A texture replaces the factor
// of its input when set (glTF multiplies them; the importer of such a format puts factor 1 or keeps the product in the
// factor when the texture is absent). Normal maps: Image Texture (Non-Color) -> Normal Map (tangent space, the strength)
// -> the Principled's Normal; io_pbr_from_material also finds the unconnected Image Texture labeled "Normal Map" that
// Tlender made before it had the node.
typedef struct IoTexture {
    char path[TL_IMAGE_PATH_LEN]; // absolute or as resolved by the importer; "" = no texture
    int channel;                  // -1: the color (RGB); 0..2: R/G/B through Separate Color; 3: the alpha output
    bool non_color;               // data (roughness, metallic, normal...) rather than sRGB color
    bool closest;                 // Closest interpolation (else Linear)
    int extension;                // IMAGE_EXT_* (Repeat by default)
    float offset[2], scale[2], rotation; // UV transform (Mapping node when not identity): uv' = R(rot) * S * uv + offset
    char udim[TL_IMAGE_PATH_LEN]; // a UDIM image: its pattern ("<UDIM>"); path is then its first tile's file (the formats
                                  // without tiles use it; USD writes the pattern)
} IoTexture;

typedef struct IoPbr {
    char name[TL_MAT_NAME_LEN];
    float base_color[4];          // linear RGB + alpha (alpha also in `alpha`)
    IoTexture base_color_tex;
    float metallic, roughness, ior, alpha;
    IoTexture metallic_tex, roughness_tex, alpha_tex;
    float emission_color[3], emission_strength;
    IoTexture emission_tex;
    float transmission;
    IoTexture transmission_tex;
    float specular_ior_level;     // Principled "Specular IOR Level" (0.5 = the IOR's own reflectance)
    float specular_tint[3];
    float coat, coat_roughness, coat_ior;
    float sheen, sheen_roughness, sheen_tint[3];
    float subsurface;
    IoTexture normal_tex;
    float normal_strength;
    bool double_sided;            // informational (Tlender renders both sides)
    bool alpha_blend;             // the file asks for blending (else opaque or clip)
    float alpha_cutoff;           // > 0: alpha clip threshold
    bool approximated;            // io_pbr_from_material: the tree had more than this can say (reported)
} IoPbr;

void io_pbr_default(IoPbr* p);            // the Principled BSDF's defaults
void io_texture_default(IoTexture* t);
// A new material in s built from p (Principled BSDF -> Material Output, Image Texture / Separate Color / Mapping nodes
// for the textures, images shared between inputs). Returns its index (the name made unique), -1 without memory.
int io_material_from_pbr(Scene* s, const IoPbr* p);
// The PBR description of a material: the Principled BSDF feeding the output (its unlinked values, Image Texture nodes
// reached directly or through Separate Color / Mapping / Tex Coord), else the viewport color with `approximated`.
void io_pbr_from_material(const Material* m, IoPbr* p);

// The mesh an exporter writes for a mesh object: the evaluated one (its modifiers and deformation) with apply_deform,
// or with apply_modifiers when it has no Armature modifier (a skinned mesh keeps its rest mesh, the skin moves it);
// else the object's mesh. NULL for other objects.
const Mesh* io_export_mesh(const Scene* s, const Object* o, const IoExportOptions* opt);
