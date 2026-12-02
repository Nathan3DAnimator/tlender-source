#include "overlay.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "manip.h"
#include "matchannel.h"
#include "material.h"
#include "mesh.h"
#include "view3d.h"
#include "viewtex.h"

const int VP_HEADER_ORDER[VP_COUNT] = { VP_WIREFRAME, VP_SOLID, VP_MATERIAL, VP_RENDERED };

const char* viewport_shading_name(int shading) {
    switch (shading) {
    case VP_WIREFRAME: return N_("Aramado");
    case VP_MATERIAL: return N_("Prévia do material");
    case VP_RENDERED: return N_("Renderizado");
    default: return N_("Sólido");
    }
}

const int SOLID_COLOR_ORDER[SOLID_COLOR_COUNT] = { SOLID_COLOR_MATERIAL, SOLID_COLOR_OBJECT,  SOLID_COLOR_ATTRIBUTE,
                                                   SOLID_COLOR_SINGLE,   SOLID_COLOR_RANDOM,  SOLID_COLOR_TEXTURE,
                                                   SOLID_COLOR_UV_GRID };

const char* solid_color_name(int color) {
    switch (color) {
    case SOLID_COLOR_TEXTURE: return N_("Textura");
    case SOLID_COLOR_UV_GRID: return N_("Grade UV");
    case SOLID_COLOR_MATERIAL: return N_("Material");
    case SOLID_COLOR_ATTRIBUTE: return N_("Atributo");
    case SOLID_COLOR_SINGLE: return N_("Única");
    case SOLID_COLOR_RANDOM: return N_("Aleatória");
    default: return N_("Objeto");
    }
}

void shading_defaults(ViewShading* s) {
    memset(s, 0, sizeof *s);
    s->light = SHADING_LIGHT_STUDIO;
    s->single_color[0] = s->single_color[1] = s->single_color[2] = 0.8f;
    s->wire_color = WIRE_COLOR_THEME;
    s->background = SHADING_BG_THEME;
    s->background_color[0] = s->background_color[1] = s->background_color[2] = 0.05f;
    s->xray_alpha = 0.5f;
    s->xray_wire = true;
    s->xray_alpha_wire = 0.0f;
    s->shadow_intensity = 0.5f;
    s->light_dir[0] = s->light_dir[1] = s->light_dir[2] = 0.57735f; // Blender's scene light direction
    s->cavity_type = CAVITY_WORLD;
    s->cavity_ridge = s->cavity_valley = 1.0f;
    s->curvature_ridge = s->curvature_valley = 1.0f;
    s->outline = true;
    s->specular = true;
    s->hdri_strength = 1.0f;
    s->hdri_blur = 0.5f;
    s->tex_alpha = TEX_ALPHA_CLIP;
    s->tex_alpha_cutoff = 0.1f; // Blender's Workbench (workbench_materials: alpha_cutoff 0.1)
}

void overlays_defaults(ViewOverlays* o) {
    memset(o, 0, sizeof *o);
    o->show = true;
    o->axis_x = o->axis_y = true;
    o->text_info = o->cursor = true;
    o->extras = o->relations = o->outline = o->origins = true;
    o->sel_style = SEL_STYLE_OUTLINE;
    o->wire_threshold = 1.0f;
    o->wire_opacity = 1.0f;
    o->fade_inactive_alpha = 0.4f;
    o->edit_faces = o->edit_centers = o->edit_seams = o->edit_sharp = o->edit_crease = o->edit_bevel = true;
    o->normal_size = 0.1f;
    o->camera_focus = o->camera_dof_limits = o->camera_guides = true;
}

void gizmos_defaults(ViewGizmos* g) {
    memset(g, 0, sizeof *g);
    g->show = g->navigate = g->tool = g->context = true;
    g->light_size = g->camera_lens = g->camera_focus = true;
}

bool shading_xray(const ViewShading* s, int shading, bool xray) {
    if (shading == VP_WIREFRAME) return s->xray_wire;
    return shading == VP_SOLID && xray;
}

OverlayVis overlay_visibility(const ViewOverlays* o, const ViewShading* s, bool show_grid, bool show_bones, int shading,
                              bool xray, bool editing) {
    OverlayVis v;
    memset(&v, 0, sizeof v);
    bool see_through = shading_xray(s, shading, xray);
    // The shading's own parts: they stay with the overlays off.
    if (shading == VP_SOLID && !see_through) {
        v.shade_outline = s->outline;
        v.cavity = s->cavity;
        v.shadow = s->shadow;
    }
    v.depth_only_meshes = shading == VP_RENDERED || (shading == VP_WIREFRAME && !see_through);
    if (shading == VP_WIREFRAME) { // the shading is the edges themselves
        v.wireframe = true;
        v.wire_opacity = 1.0f;
        v.wire_threshold = o->wire_threshold;
    }
    if (!o->show) return v;
    v.floor = show_grid;
    v.axis[0] = o->axis_x;
    v.axis[1] = o->axis_y;
    v.axis[2] = o->axis_z;
    v.text_info = o->text_info;
    v.stats = o->stats;
    v.cursor = o->cursor;
    v.extras = o->extras;
    v.relations = o->relations;
    // Wireframe shading colors the selected objects' edges instead (as Blender, no outline there)
    v.outline = o->outline && o->sel_style != SEL_STYLE_WIRE && shading != VP_WIREFRAME;
    v.sel_wire = o->outline && o->sel_style != SEL_STYLE_OUTLINE && shading != VP_WIREFRAME;
    v.origins = o->origins;
    v.origins_all = o->origins_all;
    v.bones = show_bones;
    if (o->wireframe && shading != VP_WIREFRAME) {
        v.wireframe = true;
        v.wire_opacity = o->wire_opacity;
        v.wire_threshold = o->wire_threshold;
    }
    v.face_orientation = o->face_orientation && shading != VP_WIREFRAME;
    v.fade_inactive = o->fade_inactive && editing;
    v.edit_mesh = editing;
    v.edit_faces = o->edit_faces;
    v.edit_centers = o->edit_centers;
    v.edit_seams = o->edit_seams;
    v.edit_sharp = o->edit_sharp;
    v.edit_crease = o->edit_crease;
    v.edit_bevel = o->edit_bevel;
    v.edit_vnormals = o->edit_vnormals;
    v.edit_lnormals = o->edit_lnormals;
    v.edit_fnormals = o->edit_fnormals;
    v.camera_focus = o->camera_focus && (o->extras || o->camera_focus_only);
    v.camera_dof_limits = o->camera_dof_limits && (o->extras || o->camera_focus_only);
    v.camera_guides = o->camera_guides;
    return v;
}

GizmoVis gizmo_visibility(const ViewGizmos* g, int tool_kinds) {
    GizmoVis v;
    memset(&v, 0, sizeof v);
    if (!g->show) return v;
    v.navigate = g->navigate;
    if (g->tool) v.manip_kinds |= tool_kinds;
    if (g->obj_move) v.manip_kinds |= MANIP_MOVE;
    if (g->obj_rotate) v.manip_kinds |= MANIP_ROTATE;
    if (g->obj_scale) v.manip_kinds |= MANIP_SCALE;
    v.light_size = g->context && g->light_size;
    v.camera_lens = g->context && g->camera_lens;
    v.camera_focus = g->context && g->camera_focus;
    return v;
}

void shading_toggle(int* shading, int* prev, int type) {
    if (*shading == type) {
        int back = *prev >= 0 && *prev < VP_COUNT && *prev != type ? *prev : (type == VP_SOLID ? VP_WIREFRAME : VP_SOLID);
        *prev = type;
        *shading = back;
        return;
    }
    *prev = *shading;
    *shading = type;
}

// --- Random color ---

static uint32_t hash_name(const char* s) { // FNV-1a, then an avalanche so close names get far hues
    uint32_t h = 2166136261u;
    for (; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

static void hsv_to_rgb(float h, float s, float v, float out[3]) {
    h = (h - floorf(h)) * 6.0f;
    int i = (int)h;
    float f = h - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    float c[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
    memcpy(out, c[i % 6], sizeof(float) * 3);
}

void overlay_random_color(const char* name, float out[3]) {
    // Blender: the hue from a hash of the name, saturation 0.5 and value 0.9 (workbench's random color)
    float hue = (float)(hash_name(name) & 0xffffffu) / 16777216.0f;
    hsv_to_rgb(hue, 0.5f, 0.9f, out);
}

// --- Selection outline (the reference of outline.frag) ---

static int outline_rank(uint32_t id) { return id == 0 ? 0 : (id & 1u) ? 2 : 1; } // active wins over selected

void overlay_outline_detect(const uint32_t* ids, int w, int h, int width, uint32_t* out) {
    static const int dirs[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
    if (width < 1) width = 1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t self = ids[(size_t)y * w + x], best = self;
            bool edge = false;
            for (int d = 0; d < 8; d++)
                for (int k = 1; k <= width; k++) {
                    int nx = x + dirs[d][0] * k, ny = y + dirs[d][1] * k;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h) break;
                    uint32_t n = ids[(size_t)ny * w + nx];
                    if (n == self) continue;
                    edge = true;
                    if (outline_rank(n) > outline_rank(best) || (outline_rank(n) == outline_rank(best) && n > best)) best = n;
                }
            out[(size_t)y * w + x] = edge ? best : 0u;
        }
}

// --- Wireframe threshold ---

uint32_t overlay_wire_edges(const Mesh* m, float threshold, uint32_t* out) {
    uint32_t n = 0;
    if (threshold >= 1.0f || !m->face_count) {
        for (uint32_t e = 0; e < m->edge_count; e++) out[n++] = e;
        return n;
    }
    uint32_t* le = mesh_loop_edges(m);
    uint32_t (*faces)[2] = malloc(sizeof *faces * (m->edge_count ? m->edge_count : 1));
    uint8_t* count = calloc(m->edge_count ? m->edge_count : 1, 1);
    vec3* fn = malloc(sizeof *fn * m->face_count);
    if (!le || !faces || !count || !fn) {
        for (uint32_t e = 0; e < m->edge_count; e++) out[n++] = e;
        free(le);
        free(faces);
        free(count);
        free(fn);
        return n;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        fn[f] = mesh_face_normal(m, f);
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            uint32_t e = le[l];
            if (e >= m->edge_count) continue;
            if (count[e] < 2) faces[e][count[e]] = f;
            if (count[e] < 255) count[e]++;
        }
    }
    float need = 1.0f - (threshold < 0.0f ? 0.0f : threshold);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool keep = count[e] != 2;
        if (!keep) {
            float d = v3_dot(fn[faces[e][0]], fn[faces[e][1]]);
            d = d > 1.0f ? 1.0f : d < -1.0f ? -1.0f : d;
            float sharp = acosf(d) / (0.5f * TL_PI);
            keep = (sharp > 1.0f ? 1.0f : sharp) >= need;
        }
        if (keep) out[n++] = e;
    }
    free(le);
    free(faces);
    free(count);
    free(fn);
    return n;
}

// --- Text form ---

typedef enum OptKind { OPT_INT, OPT_BOOL, OPT_FLOAT, OPT_VEC3 } OptKind;
typedef struct OptDesc {
    const char* key;
    OptKind kind;
    size_t offset; // in View3D
} OptDesc;

#define OPT(k, kind, field) { k, kind, offsetof(View3D, field) }
static const OptDesc OPTS[] = {
    OPT("shading", OPT_INT, shading), OPT("prev", OPT_INT, shading_prev), OPT("xray", OPT_BOOL, xray),
    OPT("color", OPT_INT, solid_color), OPT("light", OPT_INT, shade.light), OPT("studio", OPT_INT, shade.studio),
    OPT("matcap", OPT_INT, shade.matcap), OPT("mflip", OPT_BOOL, shade.matcap_flip),
    OPT("single", OPT_VEC3, shade.single_color), OPT("wirecol", OPT_INT, shade.wire_color),
    OPT("bg", OPT_INT, shade.background), OPT("bgcol", OPT_VEC3, shade.background_color),
    OPT("cull", OPT_BOOL, shade.backface_culling), OPT("xalpha", OPT_FLOAT, shade.xray_alpha),
    OPT("xwire", OPT_BOOL, shade.xray_wire), OPT("xwalpha", OPT_FLOAT, shade.xray_alpha_wire),
    OPT("shadow", OPT_BOOL, shade.shadow), OPT("shadowi", OPT_FLOAT, shade.shadow_intensity),
    OPT("lightdir", OPT_VEC3, shade.light_dir), OPT("cavity", OPT_BOOL, shade.cavity),
    OPT("cavtype", OPT_INT, shade.cavity_type), OPT("cridge", OPT_FLOAT, shade.cavity_ridge),
    OPT("cvalley", OPT_FLOAT, shade.cavity_valley), OPT("kridge", OPT_FLOAT, shade.curvature_ridge),
    OPT("kvalley", OPT_FLOAT, shade.curvature_valley), OPT("outline", OPT_BOOL, shade.outline),
    OPT("outcol", OPT_VEC3, shade.outline_color), OPT("spec", OPT_BOOL, shade.specular),
    OPT("hdri", OPT_INT, shade.hdri), OPT("hrot", OPT_FLOAT, shade.hdri_rotation),
    OPT("hstr", OPT_FLOAT, shade.hdri_strength), OPT("hop", OPT_FLOAT, shade.hdri_opacity),
    OPT("hblur", OPT_FLOAT, shade.hdri_blur), OPT("sworld", OPT_BOOL, shade.scene_world), OPT("rtview", OPT_INT, shade.rt_view),
    OPT("ov", OPT_BOOL, ov.show), OPT("grid", OPT_BOOL, show_grid), OPT("ax", OPT_BOOL, ov.axis_x),
    OPT("ay", OPT_BOOL, ov.axis_y), OPT("az", OPT_BOOL, ov.axis_z), OPT("text", OPT_BOOL, ov.text_info),
    OPT("stats", OPT_BOOL, ov.stats), OPT("cursor", OPT_BOOL, ov.cursor), OPT("extras", OPT_BOOL, ov.extras),
    OPT("rel", OPT_BOOL, ov.relations), OPT("sel", OPT_BOOL, ov.outline), OPT("selstyle", OPT_INT, ov.sel_style),
    OPT("orig", OPT_BOOL, ov.origins), OPT("origall", OPT_BOOL, ov.origins_all), OPT("wire", OPT_BOOL, ov.wireframe),
    OPT("wthr", OPT_FLOAT, ov.wire_threshold), OPT("wop", OPT_FLOAT, ov.wire_opacity),
    OPT("fade", OPT_BOOL, ov.fade_inactive), OPT("fadea", OPT_FLOAT, ov.fade_inactive_alpha),
    OPT("faceor", OPT_BOOL, ov.face_orientation), OPT("efaces", OPT_BOOL, ov.edit_faces),
    OPT("ecent", OPT_BOOL, ov.edit_centers), OPT("eseam", OPT_BOOL, ov.edit_seams), OPT("esharp", OPT_BOOL, ov.edit_sharp),
    OPT("ecrease", OPT_BOOL, ov.edit_crease), OPT("ebevel", OPT_BOOL, ov.edit_bevel),
    OPT("evn", OPT_BOOL, ov.edit_vnormals), OPT("eln", OPT_BOOL, ov.edit_lnormals), OPT("efn", OPT_BOOL, ov.edit_fnormals),
    OPT("nsize", OPT_FLOAT, ov.normal_size), OPT("bones", OPT_BOOL, show_bones), OPT("bcolobj", OPT_BOOL, bone_colors_object),
    OPT("gz", OPT_BOOL, gz.show), OPT("gnav", OPT_BOOL, gz.navigate), OPT("gtool", OPT_BOOL, gz.tool),
    OPT("gctx", OPT_BOOL, gz.context), OPT("gmove", OPT_BOOL, gz.obj_move), OPT("grot", OPT_BOOL, gz.obj_rotate),
    OPT("gscale", OPT_BOOL, gz.obj_scale), OPT("glsize", OPT_BOOL, gz.light_size),
    OPT("glens", OPT_BOOL, gz.camera_lens), OPT("gfocus", OPT_BOOL, gz.camera_focus),
    OPT("cfocus", OPT_BOOL, ov.camera_focus), OPT("cdof", OPT_BOOL, ov.camera_dof_limits),
    OPT("cguides", OPT_BOOL, ov.camera_guides),
    OPT("talpha", OPT_INT, shade.tex_alpha), OPT("tacut", OPT_FLOAT, shade.tex_alpha_cutoff),
    OPT("tchan", OPT_INT, shade.tex_channel), OPT("dof", OPT_BOOL, shade.dof),
};
#undef OPT

size_t view_options_write(const View3D* v, char* out, size_t cap) {
    size_t n = 0;
    if (cap) out[0] = '\0';
    for (size_t i = 0; i < sizeof OPTS / sizeof OPTS[0]; i++) {
        const OptDesc* d = &OPTS[i];
        const char* p = (const char*)v + d->offset;
        char word[96];
        switch (d->kind) {
        case OPT_INT: snprintf(word, sizeof word, "%s=%d", d->key, *(const int*)p); break;
        case OPT_BOOL: snprintf(word, sizeof word, "%s=%d", d->key, *(const bool*)p ? 1 : 0); break;
        case OPT_FLOAT: snprintf(word, sizeof word, "%s=%.6g", d->key, *(const float*)p); break;
        default: {
            const float* f = (const float*)p;
            snprintf(word, sizeof word, "%s=%.6g,%.6g,%.6g", d->key, f[0], f[1], f[2]);
        }
        }
        size_t len = strlen(word) + (n ? 1 : 0);
        if (n + len + 1 > cap) break;
        if (n) out[n++] = ' ';
        memcpy(out + n, word, strlen(word) + 1);
        n += strlen(word);
    }
    return n;
}

void view_options_parse(View3D* v, const char* text) {
    const char* s = text;
    while (s && *s) {
        while (*s == ' ' || *s == '\t') s++;
        const char* eq = strchr(s, '=');
        const char* end = s;
        while (*end && *end != ' ' && *end != '\t' && *end != '\n' && *end != '\r') end++;
        if (!eq || eq > end) {
            s = *end ? end + 1 : end;
            continue;
        }
        char key[32], val[96];
        size_t kl = (size_t)(eq - s), vl = (size_t)(end - eq - 1);
        if (kl < sizeof key && vl < sizeof val) {
            memcpy(key, s, kl);
            key[kl] = '\0';
            memcpy(val, eq + 1, vl);
            val[vl] = '\0';
            for (size_t i = 0; i < sizeof OPTS / sizeof OPTS[0]; i++) {
                const OptDesc* d = &OPTS[i];
                if (strcmp(d->key, key) != 0) continue;
                char* p = (char*)v + d->offset;
                if (d->kind == OPT_INT) *(int*)p = atoi(val);
                else if (d->kind == OPT_BOOL) *(bool*)p = atoi(val) != 0;
                else if (d->kind == OPT_FLOAT) *(float*)p = (float)atof(val);
                else {
                    float f[3];
                    if (sscanf(val, "%f,%f,%f", &f[0], &f[1], &f[2]) == 3) memcpy(p, f, sizeof f);
                }
                break;
            }
        }
        s = *end ? end + 1 : end;
    }
    // Out-of-range values from a damaged or newer file go back to something valid.
    if (v->shading < 0 || v->shading >= VP_COUNT) v->shading = VP_SOLID;
    if (v->shading_prev < 0 || v->shading_prev >= VP_COUNT) v->shading_prev = VP_SOLID;
    if (v->solid_color < 0 || v->solid_color >= SOLID_COLOR_COUNT) v->solid_color = SOLID_COLOR_MATERIAL;
    if (v->shade.light < 0 || v->shade.light >= SHADING_LIGHT_COUNT) v->shade.light = SHADING_LIGHT_STUDIO;
    if (v->shade.wire_color < 0 || v->shade.wire_color >= WIRE_COLOR_COUNT) v->shade.wire_color = WIRE_COLOR_THEME;
    if (v->shade.background < 0 || v->shade.background >= SHADING_BG_COUNT) v->shade.background = SHADING_BG_THEME;
    if (v->shade.cavity_type < 0 || v->shade.cavity_type >= CAVITY_COUNT) v->shade.cavity_type = CAVITY_WORLD;
    if (v->ov.sel_style < 0 || v->ov.sel_style >= SEL_STYLE_COUNT) v->ov.sel_style = SEL_STYLE_OUTLINE;
    if (v->shade.studio < 0) v->shade.studio = 0;
    if (v->shade.matcap < 0) v->shade.matcap = 0;
    if (v->shade.hdri < 0) v->shade.hdri = 0;
    if (v->shade.tex_alpha < 0 || v->shade.tex_alpha >= TEX_ALPHA_COUNT) v->shade.tex_alpha = TEX_ALPHA_CLIP;
    if (v->shade.tex_channel < 0 || v->shade.tex_channel >= MCH_COUNT) v->shade.tex_channel = MCH_IMAGE;
    if (!(v->shade.tex_alpha_cutoff >= 0.0f && v->shade.tex_alpha_cutoff <= 1.0f)) v->shade.tex_alpha_cutoff = 0.1f;
    if (v->shade.rt_view < 0 || v->shade.rt_view >= 13) v->shade.rt_view = 0; // RT_VIEW_COUNT (rt_engine.h)
}

// --- Solid colors ---

void overlay_object_color(const Scene* s, const Object* o, int slot, int color, const ViewShading* sh, float rgb[3],
                          float* metallic, float* roughness) {
    *metallic = 0.0f;
    *roughness = 0.5f;
    switch (color) {
    case SOLID_COLOR_OBJECT: memcpy(rgb, o->color, sizeof(float) * 3); return;
    case SOLID_COLOR_SINGLE: memcpy(rgb, sh->single_color, sizeof(float) * 3); return;
    case SOLID_COLOR_RANDOM: overlay_random_color(o->name, rgb); return;
    case SOLID_COLOR_ATTRIBUTE: rgb[0] = rgb[1] = rgb[2] = 1.0f; return;
    default: break; // Material, and the textured colors' plain faces
    }
    int mi = object_material(o, slot);
    if (mi < 0 || mi >= s->material_count) {
        memcpy(rgb, o->color, sizeof(float) * 3);
        return;
    }
    material_viewport_pbr(&s->materials[mi], rgb, metallic, roughness);
}

bool overlay_object_per_slot(const Object* o, int color, int shading) {
    bool by_material = shading == VP_MATERIAL || (shading == VP_SOLID && color == SOLID_COLOR_MATERIAL);
    return by_material && o->slot_count > 1;
}

bool overlay_object_has_image(const Scene* s, const Object* o) {
    for (int k = 0; k < o->slot_count; k++) {
        int mi = object_material(o, k);
        if (mi >= 0 && mi < s->material_count && viewtex_material_image(&s->materials[mi])) return true;
    }
    return false;
}
