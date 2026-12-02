#include "type_icons.h"

#include "armature.h"
#include "hair.h"
#include "physics.h"

IconId icon_mesh_primitive(int prim) {
    static const IconId k[PRIM_COUNT] = { ICON_PRIM_PLANE,    ICON_PRIM_CUBE, ICON_PRIM_UVSPHERE, ICON_PRIM_ICOSPHERE,
                                          ICON_PRIM_CYLINDER, ICON_PRIM_CONE, ICON_PRIM_TORUS };
    return prim >= 0 && prim < PRIM_COUNT ? k[prim] : ICON_MESH;
}

IconId icon_curve_primitive(int prim) {
    static const IconId k[CURVE_PRIM_COUNT] = { ICON_CURVE_BEZIER, ICON_CURVE_BCIRCLE, ICON_CURVE_NURBS, ICON_CURVE_NCIRCLE,
                                                ICON_CURVE_PATH };
    return prim >= 0 && prim < CURVE_PRIM_COUNT ? k[prim] : ICON_CURVE;
}

IconId icon_light_type(int type) {
    static const IconId k[4] = { ICON_LIGHT_POINT, ICON_LIGHT_SUN, ICON_LIGHT_SPOT, ICON_LIGHT_AREA };
    return type >= LIGHT_POINT && type <= LIGHT_AREA ? k[type] : ICON_LIGHT;
}

IconId icon_hair_preset(int preset) {
    static const IconId k[HAIR_PRESET_COUNT] = { ICON_HAIR, ICON_HAIR_FUR, ICON_HAIR_LONG, ICON_SCATTER };
    return preset >= 0 && preset < HAIR_PRESET_COUNT ? k[preset] : ICON_HAIR;
}

IconId icon_force_field(int type) {
    switch (type) {
    case FIELD_WIND: return ICON_WIND;
    case FIELD_VORTEX: return ICON_FORCE_VORTEX;
    case FIELD_MAGNET: return ICON_FORCE_MAGNETIC;
    case FIELD_HARMONIC: return ICON_FORCE_HARMONIC;
    case FIELD_CHARGE: return ICON_FORCE_CHARGE;
    case FIELD_LENNARDJ: return ICON_FORCE_LENNARDJ;
    case FIELD_TURBULENCE: return ICON_FORCE_TURBULENCE;
    case FIELD_DRAG: return ICON_FORCE_DRAG;
    default: return ICON_FORCE_FIELD; // Force, and the generic one
    }
}

IconId icon_constraint(int type) {
    switch (type) {
    case CON_IK: return ICON_CON_IK;
    case CON_SPLINE_IK: return ICON_CON_SPLINEIK;
    case CON_COPY_LOCATION: return ICON_CON_LOCLIKE;
    case CON_COPY_ROTATION: return ICON_CON_ROTLIKE;
    case CON_COPY_SCALE: return ICON_CON_SIZELIKE;
    case CON_COPY_TRANSFORMS: return ICON_CON_TRANSLIKE;
    case CON_DAMPED_TRACK: // Blender draws Damped Track with Track To's icon
    case CON_TRACK_TO: return ICON_CON_TRACKTO;
    case CON_LOCKED_TRACK: return ICON_CON_LOCKTRACK;
    case CON_STRETCH_TO: return ICON_CON_STRETCHTO;
    case CON_LIMIT_LOCATION: return ICON_CON_LOCLIMIT;
    case CON_LIMIT_ROTATION: return ICON_CON_ROTLIMIT;
    case CON_LIMIT_SCALE: return ICON_CON_SIZELIMIT;
    case CON_LIMIT_DISTANCE: return ICON_CON_DISTLIMIT;
    case CON_MAINTAIN_VOLUME: return ICON_CON_SAMEVOL;
    case CON_CHILD_OF: return ICON_CON_CHILDOF;
    case CON_ARMATURE: return ICON_ARMATURE;
    case CON_TRANSFORMATION: return ICON_CON_TRANSFORM;
    case CON_ACTION: return ICON_CON_ACTION;
    case CON_CAMERA_SOLVER: return ICON_CAMERA; // a movie clip's solved camera (Blender's Camera Solver)
    default: return ICON_CONSTRAINT;
    }
}

IconId icon_object(const Object* o) {
    switch (o->type) {
    case OBJ_CAMERA: return ICON_CAMERA;
    case OBJ_LIGHT: return icon_light_type(o->light_type);
    case OBJ_ARMATURE: return ICON_ARMATURE;
    case OBJ_EMPTY: return o->field.type != FIELD_NONE ? icon_force_field(o->field.type) : ICON_EMPTY;
    case OBJ_CURVE: return ICON_CURVE;
    case OBJ_HAIR: return ICON_HAIR;
    case OBJ_VOLUME: return ICON_VOLUME;
    case OBJ_GPENCIL: return ICON_BRUSH; // no icon of its own yet
    default: return ICON_MESH;
    }
}
