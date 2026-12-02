// The moving objects under the rain (wave 0.11; rain.h's ObjectRain): a character walking in the rain, a car driving
// out of a garage. The rain's map (rain.c) is of the world: what it says at a place is the first surface the rain meets
// there now, and its wetness mask stays where it was. An object that moves carries its own state instead, per vertex of
// its mesh and simulated frame by frame (the SimType "RAIN", stage FIELDS: after the armature and the modifiers, on the
// mesh as it is drawn in that frame):
//   - wetness: it gets wet where the rain reaches it (faster in a denser rain, faster when porous), and once out of the
//     rain it stays wet and dries slowly (Drying Time of the object or the rain's, longer when porous, in the humid air
//     of the rain, shorter when it moves fast through the air);
//   - snow: the flakes gather on its parts facing up, a hard shake throws some off;
//   - drops: beads that grow where the rain hits, stick while the pull along the surface is under what holds them
//     (contact angle hysteresis: the bigger the drop the easier it slips) and run when it is over, pulled by gravity
//     and by the surface's own acceleration taken the other way (inertia: a character that starts running leaves its
//     drops behind, one that stops throws them forward), leaving a wet trail; pulled off the surface (under a sleeve,
//     a hard swing) they fall, and a wet object out of the rain keeps dripping a while.
// Everything lives on the surface in its reference shape (the mesh at rest), so the drops and the wetness move with the
// deformed mesh in the same frame. The renderers read it in the rain's block (the objects' section, rewritten every
// frame) through the "tl_rain" attribute of the triangles (render_attr.c).
//
// Cache: every frame from the rain's start is stepped from the one before it (playing, or a jump through catch_up), so
// any frame comes out the same however it is reached; the frames are kept (the wetness 8 bits per vertex, the drops) and
// shown again when the timeline goes back.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Scene;
struct Mesh;

void rain_obj_register(void); // the SimType (sim_registry.c)

// The objects' section of the rain's block (kernel_rain_types.h ROBJ_*): its size (0: no moving objects), writing it at
// `at` (offsets inside it are from the block's start), what the scene's conversion depends on (which objects, their
// vertex counts) and a revision bumped whenever a step changed it.
int rain_obj_floats(const struct Scene* s);
void rain_obj_write(const struct Scene* s, float* block, int at);
uint64_t rain_obj_structure_key(const struct Scene* s);
int rain_obj_revision(const struct Scene* s);

// The "tl_rain" attribute of a corner of an evaluated mesh (render_attr.c): the vertex's reference position and, as
// bits, (slot + 1) << 24 | vertex. False when the mesh is not one of the moving objects'.
bool rain_obj_mesh(const struct Mesh* eval);
bool rain_obj_corner(const struct Mesh* eval, uint32_t vertex, float out[4]);

// Statistics (the panel, the tests).
typedef struct RainObjInfo {
    int object;
    int verts;
    int drops, running, trails, falling;
    float wet_avg, wet_max, snow_avg;
    int frames;       // frames kept
    double ms;        // the last step
} RainObjInfo;
int rain_obj_info(const struct Scene* s, RainObjInfo* out, int cap);
// The wetness and snow of an object's vertices (0..1, the frame shown; NULL: not a moving object). Tests.
const float* rain_obj_wetness(const struct Scene* s, int object, int* count);
const float* rain_obj_snow(const struct Scene* s, int object, int* count);
// A drop of an object, in the world (tests): where it is, its radius, its velocity on the surface, running.
typedef struct RainObjDrop {
    float pos[3];
    float r;
    float vel[3];
    bool running;
} RainObjDrop;
int rain_obj_drops(const struct Scene* s, int object, RainObjDrop* out, int cap);

// The drops falling off the moving objects (thrown or dripping): 8 floats each, position xyz, radius, velocity xyz,
// age (s). The viewport draws them (rain_gpu.c), the final render too.
int rain_obj_falling(const struct Scene* s, const float** out);
