// Volume objects (OBJ_VOLUME, Blender's Volume): an OpenVDB file or sequence (vdb.h), or the result of a smoke
// simulation (smoke.h: the object is the domain). The data are slots in Scene.volumes like the curves and hairs (POD:
// the undo copies them); what is loaded or simulated lives in a runtime keyed by VolumeData.uid (volume_object.c,
// smoke_sim.c), so undo and duplicates do not lose caches.
//
// Spaces: a file's grids map their index space to the object's space by the grid transform (as Blender reads VDBs);
// a domain's box is the object's [-1, 1]^3 (like Blender's domain cube) and its grids map to that space.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "smoke.h"
#include "volume_grid.h"

struct Scene;
struct Object;

#define TL_VOLUME_PATH_LEN 260

typedef enum VolumeSource { VOL_SOURCE_FILE = 0, VOL_SOURCE_SIM = 1 } VolumeSource;
// Blender's sequence_mode
typedef enum VolumeSeqMode { VOL_SEQ_CLIP = 0, VOL_SEQ_EXTEND = 1, VOL_SEQ_REPEAT = 2, VOL_SEQ_PING_PONG = 3 } VolumeSeqMode;

typedef struct VolumeData {
    bool used;
    int refcount;
    uint32_t uid;              // runtime key (loaded grids, simulation caches, GPU state); new for copies
    uint8_t source;            // VolumeSource
    char path[TL_VOLUME_PATH_LEN]; // the .vdb (a sequence: its first file; the digits are the frame)
    bool sequence;             // a file per frame (Blender's is_sequence)
    int frame_start;           // the scene frame of the first file (Blender's frame_start), 1
    int frame_duration;        // files in the sequence (0: found on disk)
    int frame_offset;          // added to the file number
    uint8_t sequence_mode;     // VolumeSeqMode
    float display_density;     // viewport density (Blender's display.density), 1
    int display_resolution;    // viewport 3D texture size at most (cells), 256
    SmokeDomain smoke;         // VOL_SOURCE_SIM: the domain settings
    uint32_t revision;         // bumped on every settings change (the simulation's cache key)
} VolumeData;

void volume_data_defaults(VolumeData* v, int source);
bool scene_reserve_volumes(struct Scene* s, int count);
int scene_alloc_volume(struct Scene* s); // a slot with defaults (refcount 0), -1 without memory
VolumeData* object_volume(struct Scene* s, const struct Object* o); // NULL for other types
const VolumeData* object_volume_c(const struct Scene* s, const struct Object* o);
// Adds a volume object at `at`: a file (path, may be NULL) or a smoke domain (a box of `size` m, its own default
// settings). Selected and active. Returns its index, -1.
int scene_add_volume_object(struct Scene* s, int source, const char* path, vec3 at, vec3 size);
// The lights a volume at `center` is lit by in the viewport (renderer_volume.c): the scene's first visible light as
// before, or the view's key light without one; S11: the next visible lights too (up to 4 in all), each by its
// irradiance at the volume against the first one's, at most 4 times as bright. dir: toward each light (world); color:
// the first one's at unit luminance. Returns how many.
int volume_view_lights(const struct Scene* s, vec3 center, vec3 key, vec3 dir[4], vec3 color[4]);
// A new uid for a copied slot (duplicates: its own caches).
uint32_t volume_new_uid(void);

// The file of a sequence for a scene frame (Blender's BKE_volume_simplify / frame math): -1 outside with Clip.
int volume_sequence_frame(const VolumeData* v, int scene_frame);
// The grids of a volume object at the scene's current frame: a file (loaded once per file/frame), or the
// simulation's frame. NULL when there are none (missing file, nothing simulated yet). Valid until the next call for
// the object or a change of the scene.
const VolumeGridSet* volume_object_grids(struct Scene* s, int object);
// Why the last load failed ("" when it didn't), for the UI.
const char* volume_object_error(const struct Scene* s, int object);
// Bounds in the object's space (the active voxels; a domain: its box). False when empty.
bool volume_object_bounds(struct Scene* s, int object, vec3* lo, vec3* hi);
// A key of what volume_object_grids gives now (changes when the grids change): the render's and viewport's caches.
uint64_t volume_object_key(struct Scene* s, int object);
// Frees every slot and runtime entry of the scene (scene_clear, through the smoke simulation's scene_freed).
void volume_scene_freed(struct Scene* s);
// The runtime of uids no longer in the scene is dropped (after undo / delete). Cheap; scene_evaluate path.
void volume_runtime_gc(struct Scene* s);

// What the viewport draws of a volume object at the scene's frame: the occupied 8^3 bricks as half floats (density,
// temperature | fuel, flame, the SmokePacked layout; a file's grids by name: density or the first scalar grid,
// temperature / heat, fuel, flame / flames / fire, the ones in the density's index space), how their virtual cells map
// to the object's space (voxel centers at integer indices) and the display settings. False when there is nothing.
typedef struct VolumeDisplay {
    const struct SmokePacked* packed;
    mat4 index_to_object;
    uint64_t key;              // changes with the bricks
    float density;             // viewport density multiplier
    float flame;               // viewport flame brightness
    vec3 smoke_color;
    int fire_color;            // SmokeFireColor
    bool sim;
    int toon;                  // S31: bands of the toon look (0: off)
} VolumeDisplay;
bool volume_object_display(struct Scene* s, int object, VolumeDisplay* out);

// .tlend v45 (fileio.c): a slot as text ("vol" settings, "volpath", "volsmoke" with the domain settings by name).
void volume_write_text(FILE* f, const VolumeData* v);
bool volume_read_text(FILE* f, VolumeData* v); // the slot keeps its uid
