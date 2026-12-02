// Blender's legacy hair particles, strand by strand (hair_psys.c): a hair imported from a .blend particle system keeps
// the ParticleSettings it was made with (HairPsys) and its strands are made the way Blender makes them: the parents'
// paths from their keys (cardinal or B-spline, 2^steps segments), the children distributed on the emitter's legacy
// faces with Blender's random numbers (interpolated: the 3 nearest parents; simple: around one parent), then the child
// modifiers in Blender's order (twist, clump with shape/curve/noise, kink of every type, roughness 1/2/end, the length
// cut). Measured against Blender's evaluated strands (tools/psys_hair_ref.py, `tlender_tests psys-hair`).
//
// The strands are made in world space with the surface object's matrix (as Blender) and returned in its space at rest;
// the hair deforms them with their root triangles (like the guides).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "mesh.h"

struct Hair;

#define HPSYS_VG_COUNT 13   // Blender's PSYS_VG_*: density, velocity, length, clump, kink, rough1, rough2, rough end,
                            // size, tangent, rotation, effector, twist
enum { HPSYS_VG_DENSITY = 0, HPSYS_VG_LENGTH = 2, HPSYS_VG_CLUMP = 3, HPSYS_VG_KINK = 4, HPSYS_VG_ROUGH1 = 5,
       HPSYS_VG_ROUGH2 = 6, HPSYS_VG_ROUGHE = 7, HPSYS_VG_TWIST = 12 };
enum { HPSYS_CHILD_NONE = 0, HPSYS_CHILD_SIMPLE = 1, HPSYS_CHILD_INTERPOLATED = 2 };
enum { HPSYS_KINK_NO = 0, HPSYS_KINK_CURL = 1, HPSYS_KINK_RADIAL = 2, HPSYS_KINK_WAVE = 3, HPSYS_KINK_BRAID = 4,
       HPSYS_KINK_SPIRAL = 5 };
// HairPsys.flag
enum {
    HPSYS_BSPLINE = 1 << 0,      // PART_HAIR_BSPLINE
    HPSYS_LONG_HAIR = 1 << 1,    // PART_CHILD_LONG_HAIR
    HPSYS_CLUMP_CURVE = 1 << 2,  // PART_CHILD_USE_CLUMP_CURVE
    HPSYS_CLUMP_NOISE = 1 << 3,
    HPSYS_ROUGH_CURVE = 1 << 4,
    HPSYS_TWIST_CURVE = 1 << 5,
    HPSYS_DRAW_PARENT = 1 << 6,  // PART_DRAW_PARENT: the parents are strands too
    HPSYS_CLOSE_TIP = 1 << 7,    // Cycles' close tip (the last point's radius 0)
    HPSYS_TRAND = 1 << 8,        // PART_TRAND: random distribution order
    HPSYS_ABS_PATH_TIME = 1 << 9,
    HPSYS_SUBSURF = 1 << 10,     // a Subdivision before the particle system: the strands grow on its surface (sub_*)
};

#define HPSYS_CURVE_MAX 32
typedef struct HairPsysCurve {   // a CurveMapping's first curve (clump, roughness, twist)
    int count;
    float x[HPSYS_CURVE_MAX], y[HPSYS_CURVE_MAX];
    uint8_t handle[HPSYS_CURVE_MAX]; // CURVE_HANDLE_* (nodes.h)
    bool extrapolate;
} HairPsysCurve;

typedef struct HairPsysParent { // a parent particle (one per guide, in the guides' order): its legacy face
    int32_t num;                // the tessellated face (MFace) it grows from
    float fuv[4];
    float foffset;
} HairPsysParent;

typedef struct HairPsys {
    int childtype;              // HPSYS_CHILD_*
    int child_nbr, ren_child_nbr; // children per parent: viewport, render
    int draw_step, ren_step;    // 2^steps segments
    int from;                   // 0 vertices, 1 faces, 2 volume
    int seed, child_seed;
    uint32_t flag;              // HPSYS_*
    float childrad, childflat;  // simple children: radius, roundness
    float clumpfac, clumppow, clump_noise_size;
    float rough1, rough1_size, rough2, rough2_size, rough2_thres, rough_end, rough_end_shape;
    int kink, kink_axis, kink_extra_steps;
    float kink_amp, kink_amp_clump, kink_freq, kink_shape, kink_flat, kink_amp_random, kink_axis_random;
    float twist;
    float clength, clength_thres, randlength;
    float parting_fac, parting_min, parting_max;
    float parents;              // virtual parents
    float path_start, path_end;
    float rad_root, rad_tip, rad_scale, shape; // Cycles' strand radius: (rad_scale / 2) x root .. tip, shaped
    // The emitter mesh's texture space (Blender's auto texture space: its bounds), which the nearest parents of the
    // interpolated children are searched in (BKE_mesh_orco_verts_transform back from the orco)
    bool texspace_auto;
    float texloc[3], texsize[3];
    char vgroup[HPSYS_VG_COUNT][64]; // vertex group names ("" none)
    uint16_t vg_neg;            // inverted groups (bits by PSYS_VG_*)
    HairPsysCurve clumpcurve, roughcurve, twistcurve;
    // The emitter's Subdivision modifier before the particle system modifier (HPSYS_SUBSURF): Blender places every
    // root on the subdivided mesh (the particles' faces mapped by num_dmcache, the children distributed on it); here
    // they are the base mesh's, moved to the same place on it (hair_psys_build: the viewport's or the render's levels)
    int sub_levels, sub_render_levels;
    uint8_t sub_boundary;       // SubsurfBoundary
    bool sub_creases, sub_limit, sub_simple;
    float world[16];            // the surface object's matrix the strands are made with (its rest place when imported)
    uint32_t parent_count;      // the guides it was made with (valid while equal to the guide count)
    HairPsysParent* pa;
    float* key_time;            // per guide point (the HairKey times), NULL: evenly spaced
    uint32_t key_time_count;
} HairPsys;

// The strands of a system, in Blender's order (the parents, then the children).
typedef struct HairPsysStrands {
    uint32_t count;
    int points;                 // points per strand (segments + 1, plus the spiral's extra steps)
    vec3* pts;                  // count * points, the surface object's space at rest; a cut strand repeats its end
    uint16_t* n;                // per strand: its valid points (0: hidden, Blender's segments -1, or a parent not drawn)
    uint32_t* tri;              // per strand: the rest triangle of its root (Mesh.rindices / 3), UINT32_MAX: none
    float (*bary)[2];
    float* len;                 // per strand: its length (for Cycles' radius by arc length)
    uint32_t parents;           // the first strands are the parents (their points made even when not drawn)
    bool parents_drawn;         // Blender draws the parents (no children, or Render > Parent Particles)
    bool approx;                // n-gon faces (Blender's polyfill and its sort among equal faces aren't reproduced)
} HairPsysStrands;

HairPsys* hair_psys_new(void);  // Blender's defaults
HairPsys* hair_psys_copy(const HairPsys* p);
void hair_psys_free(HairPsys* p);
void hair_psys_strands_free(HairPsysStrands* s);

// The legacy tessellated faces of a mesh (Blender's MFace from BKE_mesh_tessface_calc for triangles and quads, with
// test_index_face's rotation away from vertex 0; n-gons fanned): up to 4 vertices each, and its polygon.
typedef struct HairTessFace {
    uint32_t v[4];
    int nv;
    uint32_t face;
    bool fan;
} HairTessFace;
HairTessFace* hair_tessfaces(const Mesh* m, uint32_t* count);
// Blender's psys_mat_hair_to_object: the hair frame of a particle on face tf (z the normal, y the first edge).
mat4 hair_psys_frame(const Mesh* m, const HairTessFace* tf, const float fuv[4]);

// Blender's distribution of the parents of a hair system the file keeps none of (an unedited system: Blender makes
// them each time it evaluates it; distribute_particles_on_dm from the faces): totpart particles on the base mesh with
// p's seed and density group, distr 0 jittered (userjit, jitfac), 1 random, even: by face area (PART_EDISTR).
// Returns how many were placed (0: no faces with weight).
int hair_psys_distribute(const HairPsys* p, const Mesh* m, int totpart, int distr, int userjit, float jitfac, bool even,
                         HairPsysParent* out);
// The point of a parent on the base mesh and its face's normal (object space).
void hair_psys_parent_root(const Mesh* m, const HairTessFace* tf, const float fuv[4], vec3* co, vec3* nor);

// Makes the strands: `nbr` children per parent and 2^steps segments (the viewport's or the render's), with world the
// surface object's matrix and guides as the parents' keys (object space). render: Blender's render ratio of the virtual
// parents. False when the system doesn't fit the mesh/guides (then the hair shows its guides).
bool hair_psys_build(const HairPsys* p, const struct Hair* h, const Mesh* m, mat4 world, int nbr, int steps,
                     bool render, HairPsysStrands* out);
// The text lines of a system in a .tlend (after the hair's guides: `hpsys` and its parents), and reading them back
// (line: the `hpsys` line already read; NULL on a bad block).
void hair_psys_write_text(FILE* f, const HairPsys* p);
HairPsys* hair_psys_read_text(FILE* f, const char* line);
// Cycles' radius of a point at arc-length fraction t (shape, close tip at the last point).
float hair_psys_radius(const HairPsys* p, float t, bool last);
