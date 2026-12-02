// FBX (.fbx) import and export: Autodesk FBX 7.x, binary and ASCII. The format's entry in File > Import / Export and
// the double-precision matrix helpers the importer (io_fbx_import.c) and the exporter (io_fbx_export.c) share.
#include "io_fbx.h"

#include <float.h>
#include <stdio.h>

#include "i18n.h"
#include "io_fbx_internal.h"

// ---------------------------------------------------------------------------------------------------------------------
// Double matrices (Blender's mathutils conventions)
// ---------------------------------------------------------------------------------------------------------------------

dmat4 dm_rot_axis(int axis, double a) {
    dmat4 r = dm_identity();
    double c = cos(a), s = sin(a);
    if (axis == 0) {
        r.m[5] = c;
        r.m[6] = s;
        r.m[9] = -s;
        r.m[10] = c;
    } else if (axis == 1) {
        r.m[0] = c;
        r.m[2] = -s;
        r.m[8] = s;
        r.m[10] = c;
    } else {
        r.m[0] = c;
        r.m[1] = s;
        r.m[4] = -s;
        r.m[5] = c;
    }
    return r;
}

dmat4 dm_euler(const int order[3], double x, double y, double z) {
    double a[3] = { x, y, z };
    dmat4 r = dm_rot_axis(order[0], a[order[0]]);
    r = dm_mul(dm_rot_axis(order[1], a[order[1]]), r);
    return dm_mul(dm_rot_axis(order[2], a[order[2]]), r);
}

dmat4 dm_inverse(dmat4 a) {
    const double* m = a.m;
    double inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (det == 0.0 || !isfinite(det)) return dm_identity();
    dmat4 r;
    for (int i = 0; i < 16; i++) r.m[i] = inv[i] / det;
    return r;
}

dmat4 dm_normalized(dmat4 a) {
    for (int c = 0; c < 3; c++) {
        double l = sqrt(a.m[c * 4] * a.m[c * 4] + a.m[c * 4 + 1] * a.m[c * 4 + 1] + a.m[c * 4 + 2] * a.m[c * 4 + 2]);
        if (l > 0.0)
            for (int r = 0; r < 3; r++) a.m[c * 4 + r] /= l;
    }
    return a;
}

static double det3(const dmat4* a) {
    const double* m = a->m;
    return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
}

// Blender's mat3_normalized_to_quat (w >= 0)
static void mat3_to_quat(const dmat4* r, double q[4]) {
#define M(c, k) r->m[(c) * 4 + (k)]
    double tr = M(0, 0) + M(1, 1) + M(2, 2), s;
    if (tr > 0.0) {
        s = 2.0 * sqrt(1.0 + tr);
        q[0] = 0.25 * s;
        s = 1.0 / s;
        q[1] = (M(1, 2) - M(2, 1)) * s;
        q[2] = (M(2, 0) - M(0, 2)) * s;
        q[3] = (M(0, 1) - M(1, 0)) * s;
    } else if (M(0, 0) > M(1, 1) && M(0, 0) > M(2, 2)) {
        s = 2.0 * sqrt(1.0 + M(0, 0) - M(1, 1) - M(2, 2));
        q[1] = 0.25 * s;
        s = 1.0 / s;
        q[0] = (M(1, 2) - M(2, 1)) * s;
        q[2] = (M(1, 0) + M(0, 1)) * s;
        q[3] = (M(2, 0) + M(0, 2)) * s;
    } else if (M(1, 1) > M(2, 2)) {
        s = 2.0 * sqrt(1.0 + M(1, 1) - M(0, 0) - M(2, 2));
        q[2] = 0.25 * s;
        s = 1.0 / s;
        q[0] = (M(2, 0) - M(0, 2)) * s;
        q[1] = (M(1, 0) + M(0, 1)) * s;
        q[3] = (M(2, 1) + M(1, 2)) * s;
    } else {
        s = 2.0 * sqrt(1.0 + M(2, 2) - M(0, 0) - M(1, 1));
        q[3] = 0.25 * s;
        s = 1.0 / s;
        q[0] = (M(0, 1) - M(1, 0)) * s;
        q[1] = (M(2, 0) + M(0, 2)) * s;
        q[2] = (M(2, 1) + M(1, 2)) * s;
    }
#undef M
    if (q[0] < 0.0)
        for (int i = 0; i < 4; i++) q[i] = -q[i];
    double l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l > 0.0)
        for (int i = 0; i < 4; i++) q[i] /= l;
    else
        q[0] = 1.0;
}

void dm_decompose(dmat4 m, double loc[3], double quat[4], double scale[3]) {
    loc[0] = m.m[12];
    loc[1] = m.m[13];
    loc[2] = m.m[14];
    dmat4 n = dm_normalized(m);
    if (det3(&m) < 0.0)
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) n.m[c * 4 + r] = -n.m[c * 4 + r];
    mat3_to_quat(&n, quat);
    // scale = diagonal of normalized^-1 * m (the transpose: n is a rotation)
    for (int i = 0; i < 3; i++)
        scale[i] = n.m[i * 4] * m.m[i * 4] + n.m[i * 4 + 1] * m.m[i * 4 + 1] + n.m[i * 4 + 2] * m.m[i * 4 + 2];
}

dmat4 dm_from_quat(const double q[4]) {
    double w = q[0], x = q[1], y = q[2], z = q[3];
    dmat4 r = dm_identity();
    r.m[0] = 1 - 2 * (y * y + z * z);
    r.m[1] = 2 * (x * y + w * z);
    r.m[2] = 2 * (x * z - w * y);
    r.m[4] = 2 * (x * y - w * z);
    r.m[5] = 1 - 2 * (x * x + z * z);
    r.m[6] = 2 * (y * z + w * x);
    r.m[8] = 2 * (x * z + w * y);
    r.m[9] = 2 * (y * z - w * x);
    r.m[10] = 1 - 2 * (x * x + y * y);
    return r;
}

// Blender's mat3_normalized_to_eul2: the two Euler XYZ solutions of a rotation.
static void mat3_to_eul2(const dmat4* r, double e1[3], double e2[3]) {
#define M(c, k) r->m[(c) * 4 + (k)]
    double cy = hypot(M(0, 0), M(0, 1));
    if (cy > 16.0 * FLT_EPSILON) {
        e1[0] = atan2(M(1, 2), M(2, 2));
        e1[1] = atan2(-M(0, 2), cy);
        e1[2] = atan2(M(0, 1), M(0, 0));
        e2[0] = atan2(-M(1, 2), -M(2, 2));
        e2[1] = atan2(-M(0, 2), -cy);
        e2[2] = atan2(-M(0, 1), -M(0, 0));
    } else {
        e1[0] = atan2(-M(2, 1), M(1, 1));
        e1[1] = atan2(-M(0, 2), cy);
        e1[2] = 0.0;
        memcpy(e2, e1, sizeof(double) * 3);
    }
#undef M
}

// Blender's compatible_eul: the angles turned by whole turns toward the previous ones.
static void compatible_eul(double e[3], const double old[3]) {
    const double pi_thresh = 5.1, pi_x2 = 2.0 * 3.14159265358979323846;
    double d[3];
    for (int i = 0; i < 3; i++) {
        d[i] = e[i] - old[i];
        if (d[i] > pi_thresh) {
            e[i] -= floor(d[i] / pi_x2 + 0.5) * pi_x2;
            d[i] = e[i] - old[i];
        } else if (d[i] < -pi_thresh) {
            e[i] += floor(-d[i] / pi_x2 + 0.5) * pi_x2;
            d[i] = e[i] - old[i];
        }
    }
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        if (fabs(d[i]) > 3.2 && fabs(d[j]) < 1.6 && fabs(d[k]) < 1.6) e[i] += d[i] > 0.0 ? -pi_x2 : pi_x2;
    }
}

void dm_quat_to_euler_xyz(const double q[4], const double* prev, double out[3]) {
    double l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    double n[4] = { 1, 0, 0, 0 };
    if (l > 0.0)
        for (int i = 0; i < 4; i++) n[i] = q[i] / l;
    dmat4 r = dm_from_quat(n);
    double e1[3], e2[3];
    mat3_to_eul2(&r, e1, e2);
    if (prev) {
        compatible_eul(e1, prev);
        compatible_eul(e2, prev);
        double d1 = fabs(e1[0] - prev[0]) + fabs(e1[1] - prev[1]) + fabs(e1[2] - prev[2]);
        double d2 = fabs(e2[0] - prev[0]) + fabs(e2[1] - prev[1]) + fabs(e2[2] - prev[2]);
        memcpy(out, d1 > d2 ? e2 : e1, sizeof(double) * 3);
    } else {
        double s1 = fabs(e1[0]) + fabs(e1[1]) + fabs(e1[2]), s2 = fabs(e2[0]) + fabs(e2[1]) + fabs(e2[2]);
        memcpy(out, s1 > s2 ? e2 : e1, sizeof(double) * 3);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The format
// ---------------------------------------------------------------------------------------------------------------------

static void fbx_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    if (imp) {
        imp->forward = IO_AXIS_NEG_Z; // Blender's FBX defaults (the file's own axes win unless turned off)
        imp->up = IO_AXIS_Y;
    }
    if (exp) {
        exp->forward = IO_AXIS_NEG_Z;
        exp->up = IO_AXIS_Y;
        exp->bake = true;
        exp->triangulate = false;
    }
}

static const char* const EXPORT_VARIANTS[] = { N_("Binário (FBX 7.4)"), N_("ASCII (FBX 7.4)") };

const IoFormat g_io_fbx = {
    IO_FMT_FBX, IO_CAT_DEFAULT, "FBX (.fbx)", "fbx",
    N_("Autodesk FBX 7.x: malhas, materiais, câmeras, luzes, armatures com pesos e animação"),
    true, true,
    fbx_import_file, fbx_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_FILE_AXES | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_ARMATURES | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_NORMALS | IO_OPT_END_BONES,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_BAKE | IO_OPT_ARMATURES | IO_OPT_APPLY_DEFORM | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_TRIANGULATE | IO_OPT_FRAME_RANGE | IO_OPT_PATH_MODE | IO_OPT_VARIANT,
    NULL, 0, EXPORT_VARIANTS, 2, fbx_defaults,
};
