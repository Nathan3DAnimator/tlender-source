// The modifiers' mesh operations (one input mesh, one new output mesh, no scene): modifier_eval.c calls them with the
// operands resolved (other objects' meshes and matrices in the object's space). Each returns false when it changed
// nothing or without memory (out is then empty and must still be freed with mesh_free). keep_groups: the output
// carries the vertex groups (a later Armature reads them).
#pragma once
#include <stdbool.h>

#include "math3d.h"
#include "mesh.h"
#include "modifier.h"

// mirror_mtx: the object space -> object space mirror of one axis is built from it (identity: the object's own axes,
// else inverse(object) * mirror object, the mirror object's frame in the object's space).
bool mod_mirror(const Mesh* in, Mesh* out, const MirrorSettings* ms, mat4 frame, bool keep_groups);
// mod_mirror's positions only, for an input with the same topology as the run that made out (one axis, no bisect):
// the originals (a merged one at the midpoint with its mirror), then the mirrors of the ones not merged. merged_key:
// which vertices merged (the topology mod_mirror would build depends on it: equal to that run's, the output is the
// same mesh with these positions). False when it does not apply or out_count is not the output's.
bool mod_mirror_positions(const Mesh* in, const MirrorSettings* ms, mat4 frame, vec3* out, uint32_t out_count,
                          uint64_t* merged_key);
// object_offset: the offset object's frame in the object's space (Object Offset); caps: their meshes and frames.
bool mod_array(const Mesh* in, Mesh* out, const ArraySettings* as, mat4 object_offset, const Mesh* start_cap,
               mat4 start_frame, const Mesh* end_cap, mat4 end_frame, bool keep_groups);
bool mod_solidify(const Mesh* in, Mesh* out, const SolidifySettings* ss, bool keep_groups);
// Only the positions mod_solidify gives (its vertex order), for a stage run again on the same topology: false when the
// count differs from out_count (the topology changed) or without memory.
bool mod_solidify_positions(const Mesh* in, const SolidifySettings* ss, vec3* out, uint32_t out_count);
// axis_frame: the axis object's frame in the object's space (identity: the object's own axis through its origin).
bool mod_screw(const Mesh* in, Mesh* out, const ScrewSettings* ss, mat4 axis_frame, bool use_object, bool render,
               bool keep_groups);
bool mod_triangulate(const Mesh* in, Mesh* out, const TriangulateSettings* ts, bool keep_groups);
bool mod_weld(const Mesh* in, Mesh* out, const WeldSettings* ws, bool keep_groups);
bool mod_edge_split(const Mesh* in, Mesh* out, const EdgeSplitSettings* es, bool keep_groups);
// world: the object's matrix (Global direction).
bool mod_displace(const Mesh* in, Mesh* out, const DisplaceSettings* ds, mat4 world, bool keep_groups);
bool mod_subsurf(const Mesh* in, Mesh* out, const SubsurfSettings* ss, int levels, bool keep_groups);
// Only the output positions of mod_subsurf for other input positions co (the same topology): count of them.
bool mod_subsurf_positions(const Mesh* in, const vec3* co, const SubsurfSettings* ss, int levels, vec3* out, uint32_t count);
bool mod_bevel(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups);
// I44: in's copy with the tension attributes against rest (the same vertices); false when rest doesn't fit.
bool mod_tension(const Mesh* in, Mesh* out, const TensionSettings* ts, const Mesh* rest);
// I26: only the edges whose two ends weigh more than 0.5 in vw (per vertex of in) are beveled (and the limit's ones).
bool mod_bevel_sel(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups, const float* vw);
// I27: with emask (per edge of in, NULL: all), only the marked edges can be beveled (and vw's, and the limit's).
bool mod_bevel_ex(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups, const float* vw, const uint8_t* emask);
// I27: the Boolean with face_from_b (per face of out, made with malloc: 1 when the face comes from the operand).
bool mod_boolean_ex(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                    bool keep_groups, uint8_t** face_from_b);
// I27: the Boolean's seam edges of a result (between a face from the object and one from the operand) into emask (per
// edge of m, allocated); returns how many, 0 also without memory (*emask NULL then).
uint32_t mod_boolean_seam(const Mesh* m, const uint8_t* face_from_b, uint8_t** emask);
// I27 Smart Bevel: the Boolean, then its seam beveled by bs's bevel_* settings (bevel_width 0: the plain Boolean).
bool mod_boolean_smart(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                       bool keep_groups);
// group_mask (MASK_ARMATURE): per input vertex group, whether it counts (the selected bones' groups); NULL otherwise.
bool mod_mask(const Mesh* in, Mesh* out, const MaskSettings* ms, const bool* group_mask, bool keep_groups);

// Decimate and Remesh (mod_decimate.c, mod_remesh.c): false when nothing changes (ratio 1, no iterations) or the result
// is empty.
bool mod_decimate(const Mesh* in, Mesh* out, const DecimateSettings* ds, bool keep_groups);
bool mod_remesh(const Mesh* in, Mesh* out, const RemeshSettings* rs, bool keep_groups);
// Shrinkwrap (mod_wrap.c): target: the other object's evaluated mesh, target_frame its matrix in the object's space.
bool mod_shrinkwrap(const Mesh* in, Mesh* out, const ShrinkwrapSettings* ss, const Mesh* target, mat4 target_frame,
                    bool keep_groups);
// Lattice (mod_wrap.c): points: the nu * nv * nw control points in the lattice's space (index u + v * nu + w * nu * nv;
// at rest they fill the unit cube, lattice_rest_point); interp: a LatticeInterp per axis, 2 bits each (u, v << 2,
// w << 4); lattice_frame: the lattice object's matrix in the object's space.
void lattice_rest_point(int u, int v, int w, int nu, int nv, int nw, vec3* out);
bool mod_lattice(const Mesh* in, Mesh* out, const LatticeSettings* ls, const vec3* points, int nu, int nv, int nw,
                 int interp, mat4 lattice_frame, bool keep_groups);

// --- Studio deformers (plan item I21) ---
// Nonlinear (mod_nonlinear.c): handle_frame: the handle object's matrix in the object's space (identity: the object's
// own axes).
bool mod_nonlinear(const Mesh* in, Mesh* out, const NonlinearSettings* ns, mat4 handle_frame, bool keep_groups);
// Cluster and Soft Mod (mod_cluster.c): handle_frame: the handle object's matrix in the object's space now (the
// settings hold what it was at the bind).
bool mod_cluster(const Mesh* in, Mesh* out, const ClusterSettings* cs, mat4 handle_frame, bool keep_groups);
bool mod_softmod(const Mesh* in, Mesh* out, const SoftModSettings* ss, mat4 handle_frame, bool keep_groups);
// Delta Mush (mod_deltamush.c): rest: the positions of the same vertices before any deformation (in->vert_count).
bool mod_deltamush(const Mesh* in, Mesh* out, const DeltaMushSettings* ds, const vec3* rest, bool keep_groups);
// Wire (mod_wire.c): base and wire: the evaluated points of the two curves' splines in the object's space, spline s at
// [spline_start[s], spline_start[s + 1]) in both (a closed spline has its first point again at the end and
// spline_closed[s] set).
bool mod_wire(const Mesh* in, Mesh* out, const WireSettings* ws, const vec3* base, const vec3* wire, const uint32_t* spline_start,
              uint32_t spline_count, const uint8_t* spline_closed, bool keep_groups);
// Spline Wrap (mod_splinewrap.c): pts: the evaluated points of the curve's first spline in the object's space (a closed
// spline has its first point again at the end, and closed set).
bool mod_splinewrap(const Mesh* in, Mesh* out, const SplineWrapSettings* ss, const vec3* pts, uint32_t count, bool closed, bool keep_groups);
// Proximity Wrap (mod_proxwrap.c): driver_rest: the driver's mesh before its deformation, bind_frame where its object
// was at the bind; driver_now: its evaluated mesh (the same vertices), now_frame its matrix now; both frames in the
// object's space.
bool mod_proxwrap(const Mesh* in, Mesh* out, const ProxWrapSettings* ps, const Mesh* driver_rest, mat4 bind_frame,
                  const Mesh* driver_now, mat4 now_frame, bool keep_groups);

// Surface Deform / Mesh Deform (mod_bind.c): a binding of the input's vertices to the target (a surface) or the cage as
// they are now (target_frame: its matrix in the object's space), then the input deformed by where they are now. apply
// fails (out empty) when the binding is for other counts.
typedef struct ModBind ModBind;
ModBind* mod_sdef_bind(const Mesh* in, const Mesh* target, mat4 target_frame, float falloff);
bool mod_sdef_apply(const ModBind* b, const Mesh* in, const Mesh* target, mat4 target_frame,
                    const SurfaceDeformSettings* ss, Mesh* out, bool keep_groups);
ModBind* mod_mdef_bind(const Mesh* in, const Mesh* cage, mat4 cage_frame);
bool mod_mdef_apply(const ModBind* b, const Mesh* in, const Mesh* cage, mat4 cage_frame, const MeshDeformSettings* ms,
                    Mesh* out, bool keep_groups);
void mod_bind_free(ModBind* b);

// operand: the other object's evaluated mesh, operand_frame its matrix in the object's space.
bool mod_boolean(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                 bool keep_groups);
