// The geometry that flows through a geometry node tree (plan items M2a, M2b): a container of components — mesh, curves,
// points, instances and volume — each with named attributes on its domains (point, edge, face, corner, curve,
// instance), as Blender's GeometrySet. A geometry is shared by reference counting between the nodes that pass it on
// unchanged and copied before a node changes it (copy on write); instances share the geometries they place.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"

struct Mesh;

typedef enum GeoComponent { GEO_COMP_MESH = 0, GEO_COMP_CURVES, GEO_COMP_POINTS, GEO_COMP_INSTANCES, GEO_COMP_VOLUME, GEO_COMP_COUNT } GeoComponent;
// Blender's attribute domains. A mesh has point (its vertices), edge (the face edges, then the loose ones), face and
// corner (face corners, Blender's "Face Corner"); curves point (control points) and curve (splines); a point cloud
// point; instances instance.
typedef enum GeoDomain {
    GEO_DOMAIN_POINT = 0, GEO_DOMAIN_EDGE, GEO_DOMAIN_FACE, GEO_DOMAIN_CORNER, GEO_DOMAIN_CURVE, GEO_DOMAIN_INSTANCE, GEO_DOMAIN_COUNT
} GeoDomain;
typedef enum GeoAttrType { GEO_ATTR_FLOAT = 0, GEO_ATTR_INT, GEO_ATTR_BOOL, GEO_ATTR_VEC3, GEO_ATTR_COLOR, GEO_ATTR_TYPE_COUNT } GeoAttrType;

#define GEO_ATTR_NAME_LEN 64
typedef struct GeoAttr {
    char name[GEO_ATTR_NAME_LEN];
    uint8_t domain, type; // GeoDomain, GeoAttrType
    uint32_t count;       // the domain's size when it was made
    void* data;           // count values: float, int32_t, uint8_t (0 / 1), vec3, float[4]
} GeoAttr;
typedef struct GeoAttrs {
    GeoAttr* items;
    int count, cap;
} GeoAttrs;

// Curves (Blender's Curves: poly splines here): curve i has the points offsets[i] .. offsets[i + 1].
typedef struct GeoCurves {
    uint32_t curve_count, point_count;
    uint32_t* offsets; // curve_count + 1
    vec3* co;          // point_count
    uint8_t* cyclic;   // curve_count (0 / 1)
} GeoCurves;
// A point cloud (Blender's PointCloud): positions, and the built-in "radius" as an attribute when set.
typedef struct GeoPoints {
    uint32_t count;
    vec3* co;
} GeoPoints;
struct Geometry;
// Instances: placements (a transform each) of the geometries in refs (shared, never changed in place).
typedef struct GeoInstances {
    uint32_t count;
    mat4* xform;   // count
    int32_t* ref;  // count: index into refs
    struct Geometry** refs;
    int ref_count;
} GeoInstances;
// A volume: dense grids of floats over a box (Blender's VolumeGrid, dense here).
#define GEO_GRID_NAME_LEN 64
typedef struct GeoGrid {
    char name[GEO_GRID_NAME_LEN];
    int res[3];
    vec3 bmin, bmax;
    float* data; // res[0] * res[1] * res[2], x fastest
} GeoGrid;
typedef struct GeoVolume {
    GeoGrid* grids;
    int grid_count;
} GeoVolume;

typedef struct Geometry {
    int refs;
    // The mesh component, NULL: none. mesh_borrowed: the mesh is the modifier's input (not owned, never changed: a
    // node that changes it takes a copy first). The mesh's own attributes (Mesh.attrs) are not read while it is here:
    // attrs[GEO_COMP_MESH] holds them (geometry_from_mesh moves them there, geometry_to_mesh back).
    struct Mesh* mesh;
    bool mesh_borrowed;
    GeoCurves* curves;
    GeoPoints* points;
    GeoInstances* inst;
    GeoVolume* volume;
    GeoAttrs attrs[GEO_COMP_COUNT];
} Geometry;

Geometry* geometry_new(void);                       // empty, one reference; NULL without memory
// The mesh borrowed (not copied); its attributes (Mesh.attrs) copied into the mesh component's attributes.
Geometry* geometry_from_mesh(const struct Mesh* m);
Geometry* geometry_ref(Geometry* g);                // one reference more; returns g
void geometry_unref(Geometry* g);                   // frees it with the last reference
// A geometry the caller may change: g itself when it holds the only reference, else a copy (g's reference is given up;
// a borrowed mesh stays borrowed until geometry_mesh_for_write). NULL without memory (g is released then).
Geometry* geometry_mutable(Geometry* g);
// The mesh component, owned and changeable (a borrowed one is copied first); NULL without memory or without one.
struct Mesh* geometry_mesh_for_write(Geometry* g);
bool geometry_is_empty(const Geometry* g);
// The components, made empty when missing (NULL without memory); the old one is freed by geometry_set_*.
GeoCurves* geometry_curves_ensure(Geometry* g);
GeoPoints* geometry_points_ensure(Geometry* g);
GeoInstances* geometry_instances_ensure(Geometry* g);
GeoVolume* geometry_volume_ensure(Geometry* g);
// The mesh component replaced by m (taken over; NULL removes it); its attributes are dropped.
void geometry_set_mesh(Geometry* g, struct Mesh* m);
void geometry_remove_component(Geometry* g, int comp);

// Sizes.
bool geometry_has(const Geometry* g, int comp);
uint32_t geometry_domain_size(const Geometry* g, int comp, int domain); // 0 for a domain the component doesn't have
bool geometry_comp_has_domain(int comp, int domain);
const char* geometry_domain_name(int domain);       // msgid ("Ponto", "Aresta"...)
const char* geometry_component_name(int comp);      // msgid ("Malha", "Curvas"...)
const char* geometry_attr_type_name(int type);      // msgid
int geometry_attr_type_size(int type);              // bytes per value
int geometry_attr_type_comps(int type);             // floats per value as read (1, 1, 1, 3, 4)

// Building curves, points and instances.
bool geo_curves_resize(GeoCurves* c, uint32_t curves, uint32_t points); // contents kept up to the new sizes
bool geo_points_resize(GeoPoints* p, uint32_t count);
// One more placement of `ref` (its index in refs, geometry_instances_add_ref) with xform; false without memory.
bool geo_instances_add(GeoInstances* in, int ref, mat4 xform);
int geo_instances_add_ref(GeoInstances* in, Geometry* g); // takes one reference of g; its index, -1
bool geo_volume_add_grid(GeoVolume* v, const char* name, const int res[3], vec3 bmin, vec3 bmax); // zeroed

// Attributes. The built-in "position" (point domain of a mesh, curves or points; the instances' translation) is not
// in the list: read it with geometry_attr_read and write it through the component.
GeoAttrs* geometry_attrs(Geometry* g, int comp);
const GeoAttr* geometry_attr_find(const Geometry* g, int comp, const char* name);
// The attribute's data on a domain and type (made zeroed, or kept when it is already so with the right size; a
// different domain, type or size makes it again zeroed); NULL without memory or a domain the component lacks.
void* geometry_attr_ensure(Geometry* g, int comp, const char* name, int domain, int type);
bool geometry_attr_remove(Geometry* g, int comp, const char* name);
// An attribute (or "position") read on any domain of its component as `type` into out (domain size values): the
// values move between domains averaged (a boolean: true on a face, edge or curve when all its sources are, on a point
// or corner when any is) and convert between types as geometry_attr_convert. False when it doesn't exist or can't be
// read there.
bool geometry_attr_read(const Geometry* g, int comp, const char* name, int domain, int type, void* out);
// Moves values of `type` from one domain of a component to another (the same rules); in has the from domain's size.
bool geometry_domain_adapt(const Geometry* g, int comp, int from, int to, int type, const void* in, void* out);
// Converts count values between types: a vector to a float is the average of its components, a color its luminance;
// a float to an integer drops the fraction, to a boolean is "greater than zero", to a vector fills the three
// components, to a color is gray with alpha 1.
void geometry_attr_convert(int from_type, const void* in, int to_type, void* out, uint32_t count);
// The attribute `name` of src's component (on its domain) given to dst's component on `domain`: by index (the i-th
// element takes the i-th value; the ones past src's end get zero) or, nearest true, the value of src's nearest element by
// position (point domains; others by their centers). False when src lacks it.
bool geometry_attr_transfer(Geometry* dst, int comp, const Geometry* src, int src_comp, const char* name, int domain, bool nearest);
// The position of each element of a domain (points; edge midpoints, face centers, corner points, curve centers,
// instance origins) into out (domain size).
bool geometry_domain_positions(const Geometry* g, int comp, int domain, vec3* out);

// Leaving the tree: everything as one mesh (instances realized recursively, curves as loose edges, points as loose
// vertices) with the point, corner and face attributes as the mesh's attributes (Mesh.attrs). False without memory.
bool geometry_to_mesh(const Geometry* g, struct Mesh* out);

// A text form of a whole geometry (the .tlend's baked geometries): every component and attribute, exactly.
void geometry_write(FILE* f, const Geometry* g);
// Reads what geometry_write wrote, line by line through next_line (false at the end); NULL on a bad text.
Geometry* geometry_read(bool (*next_line)(void* user, char* out, size_t cap), void* user);

// Nodes (M2f): every part of g moved by m (g must be changeable: geometry_mutable): mesh, curves and point positions,
// the instances' transforms; a volume grid's box takes the moved corners' bounds (its rotation is not kept: the grids are
// axis aligned). False without memory.
bool geometry_transform(Geometry* g, mat4 m);
// The parts joined into one (Blender's Join Geometry): meshes, curves, points, instances and volume grids one after
// another in the order given; an attribute missing from a part is zero there, one on different domains or types takes
// the first part's domain and the widest type (bool < int < float < vector < color). One reference for the caller, NULL
// without memory.
Geometry* geometry_join(Geometry* const* parts, int n);
