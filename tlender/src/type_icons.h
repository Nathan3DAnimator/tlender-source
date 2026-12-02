// The icons of the things the Add menu creates and of the constraint types (Blender's MESH_CUBE, LIGHT_SUN,
// FORCE_VORTEX, CON_TRACKTO...), as plain tables: the menus, the search, Quick Favorites, the Outliner and the
// Properties use them; the tests check that every type has one.
#pragma once
#include "icons_raster.h"
#include "scene.h"

IconId icon_mesh_primitive(int prim);   // PrimitiveType (Plane, Cube, UV Sphere...)
IconId icon_curve_primitive(int prim);  // CurvePrimitive (Bezier, Circle, NURBS Curve, NURBS Circle, Path)
IconId icon_light_type(int type);       // LightType
IconId icon_hair_preset(int preset);    // HairPreset
IconId icon_force_field(int type);      // PhysFieldType (FIELD_NONE: the generic force field icon)
IconId icon_constraint(int type);       // ConstraintType
// The Outliner's icon of an object: its type, a light by its type, an empty that is a force field by the field's type.
IconId icon_object(const Object* o);
