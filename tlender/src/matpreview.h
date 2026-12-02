// Material Preview's materials (the CPU side of renderer_matpreview.c): every scene material compiled into one kernel
// block, the same node programs the render runs (svm_compile), with its images and one record per scene object (their
// transforms: Object and Generated coordinates). The 3D view's matpreview.frag runs the programs per pixel; here the
// same kernel code shades a point on the CPU (the tests compare it with the path tracer). No GPU, no ImGui.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "scene.h"

#define MATPREVIEW_ATTRS 2 // attributes a Material Preview reads (two rgba per corner in its vertex stream)

#define MATPREVIEW_GPU_IMAGES 16

typedef struct MatPreviewBlock {
    float* f;          // the kernel floats: tables, KernelData, materials, objects, images, programs
    uint32_t nf;
    uint32_t* tex;     // the images' texels (RGBA8 / RGBE)
    uint32_t ntex;
    uint32_t obj_off;  // the objects' records (KOBJ_SIZE each, one per scene object)
    int nobj, nmat;
    unsigned node_groups; // the node groups (SVMG_*) the programs use: the pipeline's specialization
    bool extended;        // a program makes hair closures or reads the simulation textures (the extended module)
    uint8_t* mat_flags;   // per material: MATPREVIEW_* below
    uint64_t key;         // matpreview_materials_key it was built for
    uint64_t obj_key;     // matpreview_objects_key of its object records
    uint64_t tex_key;     // the images it reads (each one's pointer, revision, kind and size): what its texels are
    // matpreview_build_channels: MCH_COUNT records per material (material * MCH_COUNT + channel), how each value shows
    // (MatChannelDisplay) and its scale (the Emission Strength); per_mat 1 for the materials themselves
    int per_mat;
    uint8_t* ch_display;
    float* ch_scale;
    // The mesh attributes the programs read (Attribute / Color Attribute nodes by name; "" with color: the mesh's first
    // color attribute), id = index: the 3D view gives each drawn corner their values (renderer_matpreview.c). More names
    // than MATPREVIEW_ATTRS read as missing.
    int nattr;
    char attr_name[MATPREVIEW_ATTRS][64];
    bool attr_color[MATPREVIEW_ATTRS];
    // Images made on the GPU (image_gpu_source: the Texture Graph's live outputs): their texels are not in tex (zeros
    // there); the renderer copies them buffer to buffer at tex_at (words) and again when their revision changes.
    int ngpu;
    const void* gpu_img[MATPREVIEW_GPU_IMAGES]; // the TlImage
    uint32_t gpu_at[MATPREVIEW_GPU_IMAGES], gpu_words[MATPREVIEW_GPU_IMAGES];
    uint32_t gpu_rev[MATPREVIEW_GPU_IMAGES];    // runtime: the revision copied (0: none yet)
} MatPreviewBlock;

#define MATPREVIEW_SURFACE 1 // the material has a surface (else: volume only, or nothing)
#define MATPREVIEW_PROGRAM 2 // its surface is a node program (else the packed Principled constants)

// What the block depends on: the materials' output subtrees (types, values, links, images and their revisions) and the
// counts. Equal keys: the block is still right.
uint64_t matpreview_materials_key(const Scene* s);
// What the object records depend on: the objects' matrices, colors and their meshes' bounds.
uint64_t matpreview_objects_key(const Scene* s);
// Compiles every material (main thread: the compiler is). False without memory (b is then empty).
bool matpreview_build(const Scene* s, MatPreviewBlock* b);
// The same without copying the texels (b->tex NULL; b->tex_key says which images): the 3D view uploads them only when
// that key changes, not at every value dragged in the Shader Editor.
bool matpreview_build_ex(const Scene* s, MatPreviewBlock* b, bool texels);
// Solid > Texture's material channels (matchannel.h): every material's channels as Emission programs of the values that
// feed them, MCH_COUNT records per material (material * MCH_COUNT + channel).
bool matpreview_build_channels(const Scene* s, MatPreviewBlock* b, bool texels);
// Rewrites the object records (nobj * KOBJ_SIZE floats at rec): transforms, texture space, color, random.
void matpreview_write_objects(const Scene* s, float* rec);
void matpreview_free(MatPreviewBlock* b);

// The preview environment of the CPU shading (the 3D view uses the view's HDRI): uniform, its radiance.
typedef struct MatPreviewEnv {
    float color[3];
} MatPreviewEnv;

// Shades material `mat` of `object` at a surface point as matpreview.frag does: the closure of the material's output
// lit by the environment, plus its emission (rgb, linear; not tonemapped): the color where the surface is drawn, and
// its opacity (the share of the pixels the dithered transparency draws). N: the smooth normal, Ng:
// the geometric one, wo: toward the eye, dpdu / dpdv: the surface's tangents along the UV map (for the derivatives).
void matpreview_shade_cpu(const MatPreviewBlock* b, const MatPreviewEnv* env, int mat, int object, vec3 P, vec3 N, vec3 Ng,
                          vec3 wo, float u, float v, vec3 dpdu, vec3 dpdv, float rgb[3], float* alpha);
