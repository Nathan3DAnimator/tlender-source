// Sculpt data in the .tlend (v34): the scene's sculpt settings ("sculptset" and one "sbrush" line per brush that isn't
// at its defaults, after "snap") and a mesh's mask, face sets, hidden faces, remesh settings and multires levels
// (optional lines after the mesh's shape keys). Every line is optional: older files open without them.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "sculpt.h"

SculptSettings* sculpt_settings_get(struct Scene* s) {
    if (!s->sculpt) {
        s->sculpt = malloc(sizeof *s->sculpt);
        if (s->sculpt) sculpt_settings_defaults(s->sculpt);
    }
    return s->sculpt;
}

// --- settings ---

void sculpt_settings_write(const SculptSettings* s, void* file) {
    FILE* f = file;
    if (!s) return;
    fprintf(f, "sculptset %d %d %d %d %d %d %d %d %.9g %.9g %.9g %d %u %.9g %d %d %.9g %.9g %d %d %d %.9g %.9g %d %d %d %.9g\n",
            s->tool, s->symmetry, s->radial[0], s->radial[1], s->radial[2], s->sym_feather ? 1 : 0, s->dyntopo ? 1 : 0,
            s->detail_type, s->detail_px, s->detail_resolution, s->detail_percent, s->refine, s->automask, s->cavity_factor,
            s->show_mask ? 1 : 0, s->show_fsets ? 1 : 0, s->mask_opacity, s->fset_opacity, s->trim_mode, s->trim_orient,
            s->trim_from_surface ? 1 : 0, s->trim_depth, s->filter_strength, s->filter_type, s->filter_axes, s->filter_space,
            s->expand_falloff);
    for (int t = 0; t < SB_COUNT; t++) {
        SculptBrush d;
        sculpt_brush_defaults(&d, t);
        const SculptBrush* b = &s->brush[t];
        if (memcmp(&d, b, sizeof d) == 0) continue;
        fprintf(f,
                "sbrush %s %.9g %.9g %d %.9g %d %d %.9g %d %.9g %.9g %d %d %.9g %.9g %d %d %d %d %.9g %.9g %d %.9g %.9g %.9g %.9g "
                "%.9g %.9g %d %d %.9g %d %d %d %d %.9g %.9g %d %.9g %d %.9g %.9g %.9g %.9g %d %d %d %u %d %d %.9g %.9g %.9g %.9g %d",
                sculpt_brush_id(t), b->radius, b->unprojected, b->size_scene ? 1 : 0, b->strength, b->invert ? 1 : 0, b->curve,
                b->hardness, b->stroke, b->spacing, b->rate, b->space_atten ? 1 : 0, b->stabilize ? 1 : 0, b->stab_radius,
                b->stab_factor, b->pressure_size ? 1 : 0, b->pressure_strength ? 1 : 0, b->falloff_shape, b->frontface ? 1 : 0,
                b->normal_radius, b->plane_offset, b->plane_trim_on ? 1 : 0, b->plane_trim, b->autosmooth, b->tip_roundness,
                b->tip_scale_x, b->crease_pinch, b->multiplane_angle, b->original_normal ? 1 : 0, b->original_plane ? 1 : 0,
                b->pose_offset, b->pose_smooth, b->pose_segments, b->pose_deform, b->elastic_deform, b->elastic_volume,
                b->snake_rake, b->boundary_deform, b->boundary_offset, b->cloth_deform, b->cloth_mass, b->cloth_damping,
                b->cloth_gravity, b->cloth_sim_limit, b->slide_deform, b->smear_mode, b->mask_tool, b->automask, b->tex_proc,
                b->tex_map, b->tex_scale, b->tex_angle, b->tex_offset[0], b->tex_offset[1], b->curve_n);
        for (int i = 0; i < b->curve_n && i < SCULPT_CURVE_POINTS; i++) fprintf(f, " %.9g %.9g", b->curve_pts[i][0], b->curve_pts[i][1]);
        fprintf(f, " %s\n", b->tex_path[0] ? b->tex_path : "-");
    }
}

// Reads the next number of a line (advancing p); false at its end
static bool next_f(const char** p, float* out) {
    char* end;
    float v = strtof(*p, &end);
    if (end == *p) return false;
    *p = end;
    *out = v;
    return true;
}

static bool next_i(const char** p, int* out) {
    float v;
    if (!next_f(p, &v)) return false;
    *out = (int)v;
    return true;
}

bool sculpt_settings_read_line(SculptSettings* s, const char* line) {
    if (strncmp(line, "sculptset ", 10) == 0) {
        const char* p = line + 10;
        int v[27];
        float fv[27];
        int n = 0;
        for (; n < 27; n++) {
            if (!next_f(&p, &fv[n])) break;
            v[n] = (int)fv[n];
        }
        if (n < 27) return false;
        s->tool = v[0] >= 0 && v[0] < SB_COUNT ? v[0] : SB_DRAW;
        s->symmetry = (uint8_t)(v[1] & 7);
        for (int a = 0; a < 3; a++) s->radial[a] = v[2 + a] < 1 ? 1 : (v[2 + a] > SCULPT_RADIAL_MAX ? SCULPT_RADIAL_MAX : v[2 + a]);
        s->sym_feather = v[5] != 0;
        s->dyntopo = v[6] != 0;
        s->detail_type = (uint8_t)(v[7] >= 0 && v[7] <= SDET_MANUAL ? v[7] : 0);
        s->detail_px = fv[8];
        s->detail_resolution = fv[9];
        s->detail_percent = fv[10];
        s->refine = (uint8_t)(v[11] >= 0 && v[11] <= SREFINE_BOTH ? v[11] : SREFINE_BOTH);
        s->automask = (uint32_t)v[12];
        s->cavity_factor = fv[13];
        s->show_mask = v[14] != 0;
        s->show_fsets = v[15] != 0;
        s->mask_opacity = fv[16];
        s->fset_opacity = fv[17];
        s->trim_mode = v[18];
        s->trim_orient = v[19];
        s->trim_from_surface = v[20] != 0;
        s->trim_depth = fv[21];
        s->filter_strength = fv[22];
        s->filter_type = v[23];
        s->filter_axes = v[24];
        s->filter_space = v[25];
        s->expand_falloff = fv[26];
        return true;
    }
    if (strncmp(line, "sbrush ", 7) == 0) {
        char id[64];
        int used = 0;
        if (sscanf(line + 7, "%63s %n", id, &used) != 1) return false;
        int t = sculpt_brush_from_id(id);
        if (t < 0) return true; // a brush of a newer Tlender: skipped
        SculptBrush* b = &s->brush[t];
        sculpt_brush_defaults(b, t);
        const char* p = line + 7 + used;
        float x[54];
        int n = 0;
        for (; n < 54; n++)
            if (!next_f(&p, &x[n])) break;
        if (n < 54) return false;
        int k = 0;
        b->radius = x[k++];
        b->unprojected = x[k++];
        b->size_scene = x[k++] != 0;
        b->strength = x[k++];
        b->invert = x[k++] != 0;
        b->curve = (uint8_t)x[k++];
        b->hardness = x[k++];
        b->stroke = (uint8_t)x[k++];
        b->spacing = x[k++];
        b->rate = x[k++];
        b->space_atten = x[k++] != 0;
        b->stabilize = x[k++] != 0;
        b->stab_radius = x[k++];
        b->stab_factor = x[k++];
        b->pressure_size = x[k++] != 0;
        b->pressure_strength = x[k++] != 0;
        b->falloff_shape = (uint8_t)x[k++];
        b->frontface = x[k++] != 0;
        b->normal_radius = x[k++];
        b->plane_offset = x[k++];
        b->plane_trim_on = x[k++] != 0;
        b->plane_trim = x[k++];
        b->autosmooth = x[k++];
        b->tip_roundness = x[k++];
        b->tip_scale_x = x[k++];
        b->crease_pinch = x[k++];
        b->multiplane_angle = x[k++];
        b->original_normal = x[k++] != 0;
        b->original_plane = x[k++] != 0;
        b->pose_offset = x[k++];
        b->pose_smooth = (int)x[k++];
        b->pose_segments = (int)x[k++];
        b->pose_deform = (uint8_t)x[k++];
        b->elastic_deform = (uint8_t)x[k++];
        b->elastic_volume = x[k++];
        b->snake_rake = x[k++];
        b->boundary_deform = (uint8_t)x[k++];
        b->boundary_offset = x[k++];
        b->cloth_deform = (uint8_t)x[k++];
        b->cloth_mass = x[k++];
        b->cloth_damping = x[k++];
        b->cloth_gravity = x[k++];
        b->cloth_sim_limit = x[k++];
        b->slide_deform = (uint8_t)x[k++];
        b->smear_mode = (int)x[k++];
        b->mask_tool = (int)x[k++];
        b->automask = (uint32_t)x[k++];
        b->tex_proc = (int)x[k++];
        b->tex_map = (uint8_t)x[k++];
        b->tex_scale = x[k++];
        b->tex_angle = x[k++];
        b->tex_offset[0] = x[k++];
        b->tex_offset[1] = x[k++];
        int cn = (int)x[k++];
        if (cn < 0) cn = 0;
        if (cn > SCULPT_CURVE_POINTS) cn = SCULPT_CURVE_POINTS;
        b->curve_n = (uint8_t)(cn < 2 ? 2 : cn);
        for (int i = 0; i < cn; i++) {
            if (!next_f(&p, &b->curve_pts[i][0]) || !next_f(&p, &b->curve_pts[i][1])) return false;
        }
        while (*p == ' ') p++;
        if (strcmp(p, "-") != 0) snprintf(b->tex_path, sizeof b->tex_path, "%s", p);
        size_t l = strlen(b->tex_path);
        while (l && (b->tex_path[l - 1] == '\n' || b->tex_path[l - 1] == '\r')) b->tex_path[--l] = '\0';
        // keep the values sane
        if (b->curve >= SCURVE_COUNT) b->curve = SCURVE_SMOOTH;
        if (b->stroke >= SSTROKE_COUNT) b->stroke = SSTROKE_SPACE;
        if (b->tex_map >= STEX_COUNT) b->tex_map = STEX_VIEW_PLANE;
        if (b->radius < 1.0f) b->radius = 1.0f;
        return true;
    }
    return false;
}

// --- the mesh's data ---

void sculpt_data_write(const Mesh* m, void* file) {
    FILE* f = file;
    const MeshSculptData* sd = m->sd;
    if (!sd) return;
    const float* mask = sculpt_mask(m);
    if (mask) { // the masked vertices (quantized to 1/65535)
        uint32_t n = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) n += mask[v] > 0.0f;
        if (n) {
            fprintf(f, "smask %u", n);
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (mask[v] > 0.0f) {
                    unsigned q = (unsigned)lroundf(clampf(mask[v], 0.0f, 1.0f) * 65535.0f);
                    fprintf(f, " %u %u", v, q ? q : 1);
                }
            fputc('\n', f);
        }
    }
    const int32_t* fs = sculpt_fsets(m);
    if (fs) { // runs of equal face sets
        uint32_t runs = 0;
        for (uint32_t i = 0; i < m->face_count; i++) runs += i == 0 || fs[i] != fs[i - 1];
        fprintf(f, "sfset %u %d %d", runs, sd->fset_seed, sd->fset_default);
        for (uint32_t i = 0; i < m->face_count;) {
            uint32_t j = i;
            while (j < m->face_count && fs[j] == fs[i]) j++;
            fprintf(f, " %u %d", j - i, fs[i]);
            i = j;
        }
        fputc('\n', f);
    } else if (sd->fset_seed || sd->fset_default != 1) {
        fprintf(f, "sfset 0 %d %d\n", sd->fset_seed, sd->fset_default);
    }
    const uint8_t* h = sculpt_hide(m);
    if (h && sculpt_any_hidden(m)) {
        uint32_t runs = 0;
        for (uint32_t i = 0; i < m->face_count; i++) runs += i == 0 || h[i] != h[i - 1];
        fprintf(f, "shide %u", runs);
        for (uint32_t i = 0; i < m->face_count;) {
            uint32_t j = i;
            while (j < m->face_count && h[j] == h[i]) j++;
            fprintf(f, " %u %d", j - i, h[i] ? 1 : 0);
            i = j;
        }
        fputc('\n', f);
    }
    if (sd->voxel_size != 0.1f || sd->voxel_adaptivity != 0.0f || sd->remesh_fix_poles || !sd->remesh_preserve_volume ||
        !sd->remesh_preserve_mask || !sd->remesh_preserve_fsets)
        fprintf(f, "sremesh %.9g %.9g %d %d %d %d\n", sd->voxel_size, sd->voxel_adaptivity, sd->remesh_fix_poles ? 1 : 0,
                sd->remesh_preserve_volume ? 1 : 0, sd->remesh_preserve_mask ? 1 : 0, sd->remesh_preserve_fsets ? 1 : 0);
    if (sd->mr) multires_write_text(sd->mr, f);
}

bool sculpt_data_read_line(Mesh* m, const char* line, void* file) {
    const char* p;
    if (strncmp(line, "smask ", 6) == 0) {
        p = line + 6;
        int n;
        if (!next_i(&p, &n) || n < 0) return false;
        float* mask = sculpt_mask_ensure(m);
        if (!mask) return false;
        for (int i = 0; i < n; i++) {
            float vf, qf;
            if (!next_f(&p, &vf) || !next_f(&p, &qf)) return false;
            uint32_t v = (uint32_t)vf;
            if (v >= m->vert_count) return false;
            mask[v] = clampf(qf / 65535.0f, 0.0f, 1.0f);
        }
        return true;
    }
    if (strncmp(line, "sfset ", 6) == 0) {
        p = line + 6;
        int runs, seed, def;
        if (!next_i(&p, &runs) || !next_i(&p, &seed) || !next_i(&p, &def) || runs < 0) return false;
        MeshSculptData* sd = sculpt_data_get(m);
        if (!sd) return false;
        sd->fset_seed = seed;
        sd->fset_default = def;
        if (!runs) return true;
        int32_t* fs = sculpt_fsets_ensure(m);
        if (!fs) return false;
        uint32_t at = 0;
        for (int r = 0; r < runs; r++) {
            int c, v;
            if (!next_i(&p, &c) || !next_i(&p, &v) || c < 0 || at + (uint32_t)c > m->face_count) return false;
            for (int k = 0; k < c; k++) fs[at++] = v;
        }
        return at == m->face_count;
    }
    if (strncmp(line, "shide ", 6) == 0) {
        p = line + 6;
        int runs;
        if (!next_i(&p, &runs) || runs < 0) return false;
        uint8_t* h = sculpt_hide_ensure(m);
        if (!h) return false;
        uint32_t at = 0;
        for (int r = 0; r < runs; r++) {
            int c, v;
            if (!next_i(&p, &c) || !next_i(&p, &v) || c < 0 || at + (uint32_t)c > m->face_count) return false;
            for (int k = 0; k < c; k++) h[at++] = (uint8_t)(v != 0);
        }
        return at == m->face_count;
    }
    if (strncmp(line, "sremesh ", 8) == 0) {
        MeshSculptData* sd = sculpt_data_get(m);
        float vs, ad;
        int fp, pv, pm, pf;
        if (!sd || sscanf(line + 8, "%f %f %d %d %d %d", &vs, &ad, &fp, &pv, &pm, &pf) != 6) return false;
        sd->voxel_size = vs > 0.0f ? vs : 0.1f;
        sd->voxel_adaptivity = ad;
        sd->remesh_fix_poles = fp != 0;
        sd->remesh_preserve_volume = pv != 0;
        sd->remesh_preserve_mask = pm != 0;
        sd->remesh_preserve_fsets = pf != 0;
        return true;
    }
    if (strncmp(line, "mres ", 5) == 0) {
        char err[64];
        struct Multires* mr = multires_read_text(line, file, err, sizeof err);
        if (!mr) return false;
        MeshSculptData* sd = sculpt_data_get(m);
        if (!sd) {
            multires_free(mr);
            return false;
        }
        multires_free(sd->mr);
        sd->mr = mr;
        return true;
    }
    return false;
}
