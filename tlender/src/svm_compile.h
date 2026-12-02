// Compiles a material's node tree into the kernel's material record (KMAT_*) and, unless the tree is
// a plain Principled BSDF / Principled Volume with constant inputs, into SVM programs
// (layout in kernel/kernel_svm_types.h).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "kernel/kernel_types.h"
#include "nodes.h"

typedef struct SvmCompiled {
    float kmat[KMAT_SIZE];
    int32_t* code;  // surface program, then volume program (each ends with SVM_OP_END)
    int code_len, code_cap;
    float* pool;    // constants, stored after the code
    int pool_len, pool_cap;
    int* reloc;     // code words holding -(pool index + 1), patched to -(absolute address)
    int reloc_len, reloc_cap;
    int surface_entry, volume_entry; // code offsets, -1 = constant material record
    float emission_estimate;         // luminance of the emission (picking emissive triangles)
    int stack_used;                  // VM stack slots the programs use (after packing by lifetime)
    unsigned node_groups;            // the groups of its instructions (SVMG_*: svm_op_group)
    bool ok;
    char error[128];
} SvmCompiled;

// force_svm: compile even plain Principled trees (tests compare both paths).
void svm_compile_material(const NodeTree* t, SvmCompiled* out, bool force_svm);
// Index of an image file in the render's image table, -1 if it cannot be used (shown magenta).
// kind: the ImageTexels the node reads (image.h)
typedef int (*SvmImageFn)(void* user, const char* path, int kind);
void svm_compile_material_ex(const NodeTree* t, SvmCompiled* out, bool force_svm, SvmImageFn image_id, void* user);
void svm_compiled_free(SvmCompiled* c);
// Floats the program needs in kfloats (0 when the material is constant).
int svm_compiled_size(const SvmCompiled* c);
// Writes the program at kfloats + base and the material record (with absolute entries) at kmat_out.
void svm_compiled_emit(const SvmCompiled* c, float* kfloats, int base, float* kmat_out);
// Material record of Cycles' default surface: diffuse with a color (objects without a material).
void svm_default_surface(const float color[3], float* kmat);
void svm_default_volume(float* kmat); // Blender's default Principled Volume (volume objects without a material)
// Hair in the "surface color" material mode (Hair.mat_mode): the tree compiled so that the unlinked color input of
// each shader (Base Color, Color, the Toon's Root Color...) reads the strand's surface color (Hair Info's Surface
// Color, KINFO_HAIR_SURFACE_COLOR) and the Principled Hair BSDF colors directly. NULL tree: Cycles' default diffuse.
void svm_compile_material_surface_color(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user);
// The default surface of a particle (its sphere, or an instanced mesh without a material) whose color is the
// particle's own (Particle Info's Color, KINFO_PART_COLOR: Color over Life): Cycles' diffuse Principled BSDF.
void svm_compile_material_particle_color(const float base_color[3], SvmCompiled* out);
// A crowd agent's material (crowd.h): the tree compiled so that the color input of each shader, linked or not, is
// multiplied by Particle Info's Color over `base` (the slot's own color): a constant color becomes the agent's, a
// texture is tinted by it.
void svm_compile_material_tinted(const NodeTree* t, const float base[3], SvmCompiled* out, SvmImageFn image_id, void* user);
// The tree's surface color as a program: an Emission of the main shader's color input (the first shader's, through
// Mix / Add Shader), whose emission is the color at a point; constant colors give no program (kmat's emission).
// Used to read a surface's color at the hair roots on the CPU (hair_shade.c). False when the tree has no color.
bool svm_compile_base_color(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user, float constant[3]);
// The shader node types that make hair closures.
bool svm_is_hair_closure(int type);
// The surface shaders of the simulation materials (water, fabric, soil...: svm_sim_nodes.inc), compiled into other closures.
bool svm_is_sim_shader(int type);
bool svm_is_layer_shader(int type); // the Wet Layer and Burnt nodes (svm_layer_nodes.inc)
// Mesh attributes by name (the Attribute and Color Attribute nodes): while set, the compiler asks for each name an
// attribute id (render_attr.h; -1: none) and reads it with NODE_ATTRIBUTE_READ. Unset (viewport colors, tests): the
// attributes read as missing. color: the Color Attribute node ("" its mesh's first color attribute).
typedef int (*SvmAttrFn)(void* user, const char* name, bool color);
void svm_set_attribute_resolver(SvmAttrFn fn, void* user);
// The World's tree (world.h): the World Output's Surface (the Background's emission) as the surface program and its
// Volume as the volume program, in a material record the kernel evaluates for the rays that leave the scene
// (KD_WORLD_MAT, kernel/kernel_world.h).
void svm_compile_world(const NodeTree* t, SvmCompiled* out, SvmImageFn image_id, void* user);
// The closures of one node output (a node preview): a value or color output as an Emission of it, a shader output as
// its surface program and its volume program. NULL tree / bad socket: Blender's magenta.
void svm_compile_preview(const NodeTree* t, int node, int sock, SvmCompiled* out, SvmImageFn image_id, void* user);
