// The meshes and curves the geometry nodes of plan item M2d make (geonodes_mesh.c): the primitives, Curve to Mesh,
// Extrude Mesh, Distribute Points on Faces and the instance helpers. Each returns a new mesh (calloc'd and built, owned
// by the caller: mesh_free + free) or false / NULL without memory.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "geometry.h"
#include "math3d.h"

struct Mesh;

struct Mesh* gnm_new(void); // an empty mesh
struct Mesh* gnm_grid(float size_x, float size_y, int verts_x, int verts_y);
struct Mesh* gnm_cube(vec3 size, int nx, int ny, int nz);
struct Mesh* gnm_uv_sphere(int segments, int rings, float radius);
struct Mesh* gnm_ico_sphere(float radius, int subdivisions); // Blender's node: 1 is the icosahedron
// Cylinder and cone: `verts` around, `side` rings of side faces, the caps by fill (0 none, 1 n-gon, 2 triangle fan); a
// zero radius makes one tip vertex there; the bottom at z0 (Blender's Cylinder is centered, its Cone stands on z = 0).
struct Mesh* gnm_cone(int verts, int side, float r_top, float r_bottom, float depth, int fill, float z0);
struct Mesh* gnm_line(int count, vec3 start, vec3 offset);
struct Mesh* gnm_circle(int verts, float radius, int fill);
bool gnc_line(Geometry* g, vec3 start, vec3 end);       // the curves component made one line
bool gnc_circle(Geometry* g, int resolution, float radius);
// Each curve of c swept with each curve of profile (NULL or empty: the curve's own edges); scale: one per point of c
// (NULL: 1); caps: a closed profile on an open curve closes both ends with an n-gon.
struct Mesh* gnm_curve_to_mesh(const GeoCurves* c, const GeoCurves* profile, const float* scale, bool caps);

// Extrude Mesh. mode 0 vertices, 1 edges, 2 faces; sel: per element of the mode's domain (points for vertices, the
// mesh's edges for edges, faces), offset: per element too (4 floats each, the x y z of the vector); individual: each
// face on its own. *top / *side (face count of the result, malloc'd, may be NULL): which faces are the extruded tops and
// the new sides (as 0 / 1); *vsrc (the result's vertex count): the input vertex each vertex comes from.
struct Mesh* gnm_extrude(const struct Mesh* m, int mode, const float* sel, const float* offset, bool individual, uint8_t** top,
                         uint8_t** side, uint32_t** vsrc, uint32_t** fsrc);

// Distribute Points on Faces (Random): points over the selected faces (sel per face, 4 floats each), density per square
// unit, seed; the positions into *co, each point's face into *face (malloc'd); the count.
uint32_t gnm_distribute(const struct Mesh* m, const float* sel, float density, int seed, vec3** co, uint32_t** face);
// The Euler XYZ rotation that turns +Z onto n (Blender's rotation of the distributed points: Align Z to the normal).
vec3 gnm_rotation_to_normal(vec3 n);
