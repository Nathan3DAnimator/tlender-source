// Texture display in the Solid viewport (Blender's Viewport Shading > Color: Texture and UV Grid).
// CPU side (viewtex.c, also in the tests): the generated UV Grid image, the image a material shows, what each material
// slot draws and the textured vertex/index data. GPU side (viewtex_gpu.c, app only): a cache of textures (RGBA8 with
// mipmaps) with a REPEAT sampler for the viewport, which also hands out ImGui texture ids (the UV Editor's background).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "image.h"
#include "material.h"
#include "mesh.h"
#include "overlay.h"
#include "scene.h"
#include "vkctx.h"

// Viewport Shading > Color in Solid mode (View3D.solid_color): SolidColor in overlay.h.

#define VIEWTEX_GRID_SIZE 1024
#define VIEWTEX_GRID_CELLS 8
#define VIEWTEX_VERTEX_FLOATS 8 // position, normal, uv
#define VIEWTEX_UDIM_TILES 1000 // tiles 1001..2000 (column + 10 * row)

// --- CPU ---

// Blender-like "Color Grid": size x size RGBA8 texels (R in the low byte, opaque), bottom row first like TlImage.
// 8 x 8 cells, a hue per column, a lighter/darker 4 x 4 checker inside each cell (stretching), dark cell borders and
// a label per cell: the column letter (A-H, left to right) and the row number (1-8, bottom to top), so rotated and
// flipped islands show at once. size: a multiple of 64.
void viewtex_uv_grid(uint32_t* texels, int size);
// Image file the Texture color shows for a material: the active node if it is an Image Texture with a file, else
// the first Image Texture with a file; NULL when there is none.
const char* viewtex_material_image(const Material* m);
// The Image Texture node of viewtex_material_image (NULL when there is none).
const struct Node* viewtex_material_image_node(const Material* m);

// What Texture / UV Grid shading draws on the faces of one material slot.
typedef struct ViewTexSlot {
    const TlImage* image; // the image to show (loaded; a UDIM image has tiles), NULL: plain color
    bool grid;            // the UV grid
    float color[3];       // multiplies the texture: white with a texture or the grid; the material's base color
                          // without an image, the object color without a material, magenta when the file fails
    bool alpha;           // the image has alpha and its node keeps it (alpha mode not None): Solid > Texture's TexAlpha
} ViewTexSlot;
// Slot `slot` of o (past the last slot: the last one, like Blender), for a SolidColor. Loads images through
// image_cache_get (main thread).
ViewTexSlot viewtex_slot(const Scene* s, const Object* o, int slot, int solid_color);
// Material slot of a render triangle (face_mat, clamped to TL_MAX_SLOTS - 1).
int viewtex_tri_slot(const Mesh* m, uint32_t tri);
// Triangles of the render data sorted by material slot: writes rindex_count indices into out, with each slot's first
// index and index count (both 0 for unused slots).
void viewtex_group_triangles(const Mesh* m, uint32_t* out, uint32_t first[TL_MAX_SLOTS], uint32_t count[TL_MAX_SLOTS]);
// Textured vertices of the render data: VIEWTEX_VERTEX_FLOATS per render vertex (render vertex i = loop i, so its UV
// is uv[i]; 0 without UVs).
void viewtex_vertices(const Mesh* m, float* out);

// --- GPU ---

typedef struct ViewTex {
    char path[TL_IMAGE_PATH_LEN]; // image file; "" for the white texture and the UV grid
    int revision;                 // TlImage.revision it was made from
    uint32_t gpu_rev;             // and its gpu_rev (an image made on the GPU)
    int width, height;
    uint32_t levels;              // mip levels
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;          // viewport: combined image + REPEAT sampler (ViewTexCache.set_layout; UDIM: udim_layout)
    uint32_t layers;              // UDIM: one array layer per readable tile (0: a plain 2D texture)
    GpuBuffer map;                // UDIM: the layer of each tile (VIEWTEX_UDIM_TILES ints, -1 without one)
    VkDescriptorSet imgui_set;    // ImGui texture, made on first request
    uint64_t last_used;           // VkCtx.frame_number
} ViewTex;

typedef struct ViewTexCache {
    VkDescriptorSetLayout set_layout; // set 0, binding 0: combined image sampler (fragment)
    VkDescriptorSetLayout udim_layout; // UDIM images: binding 0 the tile array, binding 1 the tile map (storage buffer)
    VkDescriptorPool pool, udim_pool;
    VkSampler sampler;            // linear, mipmapped, REPEAT
    ViewTex* white;               // 1 x 1 white: faces without a texture, tinted by the push color
    ViewTex* grid;                // the UV grid, made on first use
    ViewTex** items;              // images by path
    int count, cap;
    // Textures released while frames in flight may still read them, with the frame they were released in.
    ViewTex** garbage;
    uint64_t* garbage_frame;
    int garbage_count, garbage_cap;
} ViewTexCache;

bool viewtex_init(ViewTexCache* c, VkCtx* ctx);
// Destroys everything (device idle; viewtex_release_imgui must have run while the ImGui backend lived).
void viewtex_shutdown(ViewTexCache* c, VkCtx* ctx);
// Drops the ImGui texture ids (call before ImGui_ImplVulkan_Shutdown).
void viewtex_release_imgui(ViewTexCache* c);
// Frees released textures no frame in flight can use, and releases images unused for a while. After
// vkctx_begin_frame (renderer_collect_garbage calls it).
void viewtex_collect_garbage(ViewTexCache* c, VkCtx* ctx);
// Texture of a loaded image (made on first use, remade when TlImage.revision changes); NULL when img has no texels.
// A UDIM image gets an array texture (its tiles at the size of the largest one) and a tile map, for the tex_udim
// pipeline (udim_layout); no ImGui id.
ViewTex* viewtex_image(ViewTexCache* c, VkCtx* ctx, const TlImage* img);
ViewTex* viewtex_grid(ViewTexCache* c, VkCtx* ctx);

// ImGui texture ids for the UV Editor's background: use as (ImTextureID)(uintptr_t)set, like the Rendered viewport.
// Row 0 of every texture is the image's bottom (v = 0, Blender's convention), so draw UV (0,0)-(1,1) on screen with
// uv0 = (0, 1) at the top-left corner and uv1 = (1, 0) at the bottom-right. ImGui samples with its own clamping
// sampler. Main thread, while the ImGui Vulkan backend lives; an id stays valid for the frame it was asked in (a
// reloaded image gets a new one), so ask every frame. w/h (may be NULL) get the image size.
//  - grid true: the UV grid (VIEWTEX_GRID_SIZE square).
//  - grid false: the image of material slot `slot` of o (viewtex_slot), VK_NULL_HANDLE when the slot shows none.
VkDescriptorSet viewtex_imgui_id(ViewTexCache* c, VkCtx* ctx, const Scene* s, const Object* o, int slot, bool grid,
                                 int* w, int* h);
// Same for an image file (image_cache_get); VK_NULL_HANDLE for "" or an unreadable file.
VkDescriptorSet viewtex_imgui_image(ViewTexCache* c, VkCtx* ctx, const char* path, int* w, int* h);
// Same for an image the caller owns (the Image Editor's channel views): keyed by its path and revision, so give each
// one a path of its own and bump the revision when its texels change.
VkDescriptorSet viewtex_imgui_tlimage(ViewTexCache* c, VkCtx* ctx, const TlImage* img, int* w, int* h);
