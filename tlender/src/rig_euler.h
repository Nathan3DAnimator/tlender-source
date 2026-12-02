// Euler angles in any of Blender's six rotation orders and the matrix helpers Blender's constraints use
// (BLI_math_rotation: eulO_to_mat3, mat3_normalized_to_eulO, compatible_eul, rotate_eulO; orthogonalize_m4_stable).
// The constraints of imported rigs (Copy / Limit Rotation, Transformation) decompose in the owner's order.
#pragma once
#include <stdbool.h>

#include "math3d.h"

// Blender's eRotationModes for Euler angles (0 is not an order: the constraints' "Auto", the owner's own)
typedef enum RotOrder { ROT_ORDER_AUTO = 0, ROT_ORDER_XYZ = 1, ROT_ORDER_XZY, ROT_ORDER_YXZ, ROT_ORDER_YZX, ROT_ORDER_ZXY,
                        ROT_ORDER_ZYX, ROT_ORDER_COUNT } RotOrder;

mat4 euler_order_to_mat(vec3 e, int order);                  // a rotation (no translation)
vec3 euler_order_from_mat(mat4 m, int order);                // the 3x3 part normalized; the smaller of the two solutions
vec3 euler_order_from_mat_compatible(mat4 m, vec3 old, int order); // the solution nearest old
void euler_compatible(vec3* e, vec3 old);                    // whole turns taken out toward old (compatible_eul)
void euler_order_rotate(vec3* e, int order, int axis, float angle); // e then a rotation about one axis (rotate_eulO)
// Blender's orthogonalize_m4_stable: the axis-th column is the reference; the others made orthogonal to it and to each
// other by half the correction each; normalize gives unit axes, else the scale (and area) is kept.
void mat4_ortho_stable(mat4* m, int axis, bool normalize);
