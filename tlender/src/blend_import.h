// Imports Blender .blend files into a Tlender scene (tested with the files of Blender 4.0, 4.2, 4.5, 5.0, 5.1 and 5.3;
// the layouts of 2.8x-3.x are read too).
//
// What Tlender's model holds is converted without flattening: the object hierarchy (object and bone parents with their
// parent inverse), local transforms, meshes (n-gons, the render UV map, seams, material slots, vertex groups),
// materials with their whole node tree (nodes.c), cameras, every light type, empties, armatures (bones, B-Bones, bone
// collections, pose), Armature modifiers, bone and object constraints, custom properties, drivers, actions (F-curves of
// objects, bones and properties) and markers; render, world and timeline when replacing the scene. What it can't hold
// is approximated or left out and counted in BlendImport (blend_import_report gives the text). The BlendImport
// structure also keeps the file's raw material trees and camera/light settings.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scene.h"

#define BLEND_NAME_LEN 64

// --- Materials and node trees ------------------------------------------------------------------

typedef struct BlendSocket {
    char name[BLEND_NAME_LEN];       // UI name ("Base Color")
    char identifier[BLEND_NAME_LEN]; // stable id ("Base Color", "Emission Strength", ...)
    char idname[BLEND_NAME_LEN];     // socket type ("NodeSocketColor", "NodeSocketFloatFactor", ...)
    int node;                        // owning node (index into BlendNodeTree.nodes)
    bool is_output;
    bool linked;                     // an input with a link (its default value is not used)
    int value_count;                 // 0 (no default value), 1 (float/int/bool), 3 (vector) or 4 (color)
    float value[4];
    float lo, hi;                    // an int socket's range (bNodeSocketValueInt min / max); hi <= lo: none
} BlendSocket;

typedef struct BlendNode {
    char name[BLEND_NAME_LEN];   // unique name in the tree ("Principled BSDF")
    char idname[BLEND_NAME_LEN]; // node type ("ShaderNodeBsdfPrincipled", "ShaderNodeTexImage", ...)
    char label[BLEND_NAME_LEN];
    float location[2];
    int first_input, input_count;   // ranges in BlendNodeTree.sockets
    int first_output, output_count;
    char image[BLEND_NAME_LEN];     // image datablock name for image texture nodes ("" otherwise)
    char image_path[256];           // its file path as stored (may be relative: "//textures/a.png")
    int tl_node;                    // the node made from it in the Tlender material's tree, -1 (dropped or a reroute)
} BlendNode;

typedef struct BlendLink {
    int from_node, from_socket; // socket indices are global (into BlendNodeTree.sockets)
    int to_node, to_socket;
} BlendLink;

// An unlinked input of an expanded group node whose value went into a converted node's input (blend_import_nodes.c):
// a driver of the group's input drives each of them (the eyes' "Iris Emission" of the FNAF 2 rigs of NovaBandit).
typedef struct BlendFan {
    int socket;            // the group node's input (index into BlendNodeTree.sockets)
    int tl_node, tl_input; // the Tlender node and input that took its value
    bool spread;           // a float into a color / vector input: every component
    uint8_t round;         // the group's input is an int (DROUND_INT, its range in lo..hi) or a boolean (DROUND_BOOL)
    float lo, hi;
} BlendFan;

typedef struct BlendNodeTree {
    BlendNode* nodes;
    int node_count;
    BlendSocket* sockets;
    int socket_count;
    BlendLink* links;
    int link_count;
    BlendFan* fans;
    int fan_count;
} BlendNodeTree;

// Principled BSDF inputs (default values; the bit of `linked` is set when the input is driven by a link).
typedef enum BlendPrincipledInput {
    BP_BASE_COLOR, BP_METALLIC, BP_ROUGHNESS, BP_IOR, BP_ALPHA, BP_EMISSION_COLOR, BP_EMISSION_STRENGTH,
    BP_TRANSMISSION, BP_COAT, BP_COAT_ROUGHNESS, BP_SHEEN, BP_SHEEN_ROUGHNESS, BP_SUBSURFACE, BP_SPECULAR,
    BP_INPUT_COUNT
} BlendPrincipledInput;

typedef struct BlendPrincipled {
    bool found;        // the material has a Principled BSDF node (the one feeding the output if several)
    int node;          // its index in the node tree
    float base_color[4];
    float metallic, roughness, ior, alpha;
    float emission_color[4];
    float emission_strength;
    float transmission_weight;
    float coat_weight, coat_roughness;
    float sheen_weight, sheen_roughness;
    float subsurface_weight;
    float specular_ior_level;
    uint32_t linked;   // bit (1 << BlendPrincipledInput) per input driven by a link
} BlendPrincipled;

typedef struct BlendMaterial {
    char name[BLEND_NAME_LEN];
    float viewport_color[4]; // Material.diffuse_color (viewport display)
    float viewport_metallic, viewport_roughness;
    BlendPrincipled principled;
    BlendNodeTree tree;      // the file's tree as stored (Principled v1 sockets of Blender <= 3.6 not converted here)
    int tl_material;         // the Tlender material made from it (index in Scene.materials), -1
} BlendMaterial;

// --- Settings as stored in the file --------------------------------------------------------------------------------

typedef enum BlendLightType { BLEND_LIGHT_POINT = 0, BLEND_LIGHT_SUN = 1, BLEND_LIGHT_SPOT = 2, BLEND_LIGHT_AREA = 4 } BlendLightType;

typedef struct BlendCamera {
    int object;        // Tlender object index
    int type;          // 0 perspective, 1 orthographic, 2 panoramic
    float lens;        // mm
    float sensor_width, sensor_height;
    int sensor_fit;    // 0 auto, 1 horizontal, 2 vertical
    float clip_start, clip_end;
    float ortho_scale;
    float shift_x, shift_y;
    bool dof;
    float focus_distance, fstop;
    char focus_object[BLEND_NAME_LEN];
} BlendCamera;

typedef struct BlendLight {
    int object;        // Tlender object index
    int type;          // BlendLightType
    float energy;      // W (point/spot/area) or W/m² (sun), exposure already applied
    float color[3];
    float radius;      // point/spot soft size (m)
    float spot_size, spot_blend;
    int area_shape;    // 0 square, 1 rectangle, 2 disk, 3 ellipse
    float size_x, size_y;
    float sun_angle;
} BlendLight;

typedef struct BlendMeshExtra {
    int mesh;              // Tlender mesh index
    uint32_t face_count;
    uint8_t* smooth;       // per face: 1 = smooth shading (NULL: not kept, it is in Mesh.fflag)
    int* material_index;   // per face slot index (NULL: not kept, it is in Mesh.face_mat)
    int uv_count;
    int uv_active;         // the map imported into Mesh.uv (Blender's render map), index into uv_names, -1 if none
    char (*uv_names)[BLEND_NAME_LEN];
    float** uvs;           // NULL: only the active map is kept (Mesh.uv)
} BlendMeshExtra;

typedef struct BlendObjectExtra {
    int object;            // Tlender object index
    float color[4];        // Object.color (viewport display color)
    int material_count;
    int* materials;        // per slot: index into BlendImport.materials, -1 for empty slots
} BlendObjectExtra;

typedef struct BlendImport {
    // File
    int version;           // 503 = Blender 5.3
    int subversion;
    bool compressed;
    char scene_name[BLEND_NAME_LEN];

    // What was created (counts) and where (first object index of this import, for appends)
    int first_object;
    int objects, meshes, cameras, lights, keyed_objects, keyframes;
    uint64_t triangles;
    int empties, armatures, bones, materials_created, images, actions, fcurves, drivers, constraints, props, markers;
    int curves;              // curve objects (Blender's legacy Curve: Bezier, Poly, NURBS)

    // Unsupported or approximated data (blend_import_report)
    int ignored_modifiers, ignored_constraints, ignored_empties, ignored_other_objects;
    int ignored_drivers, ignored_nla, ignored_fcurves, ignored_fmodifiers, truncated_keys;
    int nla_strips; // NLA strips of actions read (nla.h); ignored_nla: transitions, meta and sound strips
    int approx_lights, sheared, special_interp, non_object_parents, instanced_collections;
    int converted_objects;   // objects of types Tlender doesn't have (surfaces, text...) made empties (children kept)
    int approx_curves;       // curve settings Tlender approximates (custom bevel profiles, custom NURBS knots)
    int ignored_nodes, ignored_links, truncated_trees, approx_nodes;
    int geo_groups, geo_unsupported_nodes; // M2e: Geometry Nodes groups read; their nodes with no equivalent (left out)
    int node_groups;         // node groups that could not be expanded (no tree: linked from another file; too deep)
    int expanded_groups;     // node group instances whose nodes went into the material
    int muted_nodes;         // muted nodes left out (their links go through them, as Blender renders them)
    int missing_images;
    int packed_images;       // packed images that could not be written to a file
    int extracted_images;    // packed images written next to the .blend (<name>_textures) and used
    int found_images;        // images missing at the stored path, found by name next to the .blend
    int ignored_props;       // custom properties that are not a number (strings, arrays, groups)
    int ignored_shapes;      // custom bone shapes that are not a mesh or an empty (curves, text...)
    int resampled_curves;    // rotations in other modes, animated deltas: keys resampled every frame
    int approx_constraints, approx_bones, approx_drivers, bad_expressions;
    int color_attributes;    // color attributes of the meshes (Vertex Paint), imported
    int shape_keys, approx_fmodifiers; // meshes with shape keys (imported)
    int shape_key_blocks;    // their keys
    int approx_shape_keys;   // keys whose vertex count differs from the mesh (left as the Basis)
    int approx_modifiers;    // Armature modifiers with envelopes, Preserve Volume, a group mask or modifiers before them
    int generic_attributes;  // mesh attributes kept as named attributes (generic, more UV maps, custom normals)
    int approx_cameras;      // orthographic or panoramic cameras, lens shift (Tlender: perspective only)
    int linked_objects;      // objects linked from other .blend files (their data is not in this one)
    int linked_collections;  // instanced collections read from their libraries (links)
    int linked_object_count; // objects linked by themselves, read from their libraries (sugestão #82)
    int linked_override_count; // library overrides whose data came from their libraries
    int missing_libraries;   // links whose library was not found (their empties stay empty)
    int linked_materials, linked_actions; // materials and actions linked by themselves, read from their libraries (M6b)
    char missing_libs[512];  // the missing libraries' file names, comma separated
    char ignored_types[512]; // names of the ignored kinds ("Bevel, Shrinkwrap, ShaderNodeAttribute"), comma separated
    int world_nodes;         // nodes of the World's tree (world.h; Blender's default tree when the file has none)

    // Settings read from the file (also applied to the scene when replacing it)
    RenderSettings render;
    int frame_start, frame_end, frame_current;
    float fps;
    int preview_start, preview_end; // the preview range (Scene.r.psfra / pefra) and whether it is on (SCER_PRV_RANGE)
    bool use_preview;
    bool lock_markers;     // ToolSettings.lock_markers
    int scene_camera;      // Tlender object index or -1
    // Camera cuts (cortes de câmera): markers bound to cameras, and the Scene strips of the file's sequencers that film
    // this scene through a camera of their own, made shots (shots.h)
    int camera_markers, shots_from_strips;
    int tracking_clips, solver_constraints; // movie clips with their tracking, Camera / Object Solver constraints

    // Importer-side data
    BlendMaterial* materials;
    int material_count;
    BlendCamera* camera_info;
    int camera_count;
    BlendLight* light_info;
    int light_count;
    BlendMeshExtra* mesh_extra;
    int mesh_extra_count;
    BlendObjectExtra* object_extra;
    int object_extra_count;

    // Timing (seconds)
    double t_read, t_build;
    // Rigid bodies (blend_import_rigid.c): bodies of the Rigid Body World and constraints read
    int rigid_bodies, rigid_constraints;
    // The scene's compositing tree (bi_compositing): its nodes, 0 without one
    int comp_nodes;
    // The sequencer (blend_import_seq.c): sound strips read, and the other strips (movies, images...) left out
    int sound_strips, other_strips, picture_strips; // picture: movies, images, colors, text, effects (0.13)
    // Hair and particles (blend_import_hair.c): Curves objects and legacy hair systems made hair objects, their guides,
    // emitter particle systems; hair without a surface, other particle types, approximations
    int hair_objects, hair_guides, particle_systems;
    int ignored_hair, ignored_particles, approx_hair, approx_particles;
    // Blender 2.7x files (M6a): layers made collections, Blender Internal materials (Principled from their colors),
    // their texture slots, lamps converted (Hemi, Blender Internal energy, Cycles strength from the lamp's nodes)
    int legacy_layers, legacy_bi_materials, legacy_textures, legacy_lights;
    int legacy_groups;     // 2.7x groups made collections (instanced or not)
    int legacy_bi_images;  // Blender Internal image texture slots made Image Texture nodes
    // What was left out or approximated, item by item: one line each, "kind<TAB>owner<TAB>what (why)" (driver,
    // fcurve, constraint, modifier, hair, particles...), for the report's details and `tlender_tests blend-audit`;
    // NULL when nothing. Capped at BLEND_LOST_MAX lines (lost_lines keeps counting).
    char* lost;
    size_t lost_len, lost_cap;
    int lost_lines;
} BlendImport;

#define BLEND_LOST_MAX 20000

// What a file holds, read without importing it (for the import dialog).
typedef struct BlendFileInfo {
    int version, subversion;  // 405 = Blender 4.5 (from the header and FileGlobal)
    char label[32];           // "Blender 4.5"
    bool compressed, big_endian;
    int ptr_size;
    bool supported;           // the importer knows this version's layout
    char note[256];           // translated remark about the version ("" if none): older/newer than tested...
    char scene_name[BLEND_NAME_LEN];
    int scenes, objects, meshes, materials, armatures, actions, cameras, lights, images;
} BlendFileInfo;

bool blend_probe(const char* path, BlendFileInfo* info, char* err, size_t err_cap);

typedef struct BlendImportOptions {
    bool append;           // true: added to the current scene (what File > Import does); false: replaces it
    int scene_index;       // which scene of the file, -1 = the active one
    bool materials;        // materials and node trees (else objects keep their viewport color)
    bool animation;        // actions, F-curves, drivers, markers
    bool armatures;        // armatures, bones, constraints, armature modifiers and vertex groups
    bool scene_settings;   // render, world and timeline (only used when replacing)
    bool select_imported;  // the imported objects become the selection (the first root is active)
    const char* textures_dir; // where packed images are written; NULL: <file>_textures next to the .blend (or APPDATA)
    // Links (relatório #84): collections an empty instances from another .blend (Blender's Link) are read from that
    // library, found at its stored path or by its file name under lib_dir (the "Find Missing Files" folder), the
    // .blend's folder and the one above it (NULL: those two only)
    const char* lib_dir;
    const char* only_collection; // internal: read only this collection (by name) as an excluded one, for a link
    const char* only_object;     // internal: read only this object (by name, with its parents as helpers), for a linked
                                 // object or a library override's data (sugestão #82)
    int link_depth;              // internal: libraries inside libraries, up to 4
} BlendImportOptions;

void blend_import_options_default(BlendImportOptions* o);

// Reads `path` into `s`, converting from whatever Blender version wrote it. Names that already exist in the scene
// get the next free ".NNN" (objects, materials, actions). Returns false with a translated message in err (the scene
// is unchanged then). The file is read into a scene of its own first: appending moves its data into `s`; replacing
// frees `s` (scene_clear, so its GPU buffers must already be released, as when opening a file) and takes its place.
// Object indices in `out` are the final ones in `s`.
bool blend_import_file(Scene* s, const char* path, const BlendImportOptions* opt, BlendImport* out, char* err,
                       size_t err_cap);
void blend_import_free(BlendImport* imp);

// Translated summary of the ignored/approximated data ("12 modificadores ignorados, ..."); "" if none.
void blend_import_report(const BlendImport* imp, char* out, size_t cap);

// Display colors of the imported objects without materials (the Blender object color when it was changed).
// blend_import_file calls it; also when materials are off, so objects show their first material's color.
void blend_apply_materials(Scene* s, const BlendImport* imp);

// Value of a Principled input by enum (for generic code).
float blend_principled_scalar(const BlendPrincipled* p, BlendPrincipledInput input);
