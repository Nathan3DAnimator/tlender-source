// Lighting data (light.h): defaults, groups, files, colors and units, light and shadow linking, the light mixer and
// aiming. Presets and rigs: light_rigs.c; IES profiles: light_ies.c; gobos: light_gobo.c.
#include "light.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collection.h"
#include "i18n.h"
#include "render_tables.h"
#include "scene.h"

#include "kernel/kernel_types.h"

void light_settings_defaults(LightSettings* lx) {
    memset(lx, 0, sizeof *lx);
    lx->temperature = 6500.0f; // Blender's default
    lx->normalize = true;
    lx->cast_shadow = true;
    lx->spread = TL_PI;
    lx->ies_normalize = true;
    lx->gobo_scale = 1.0f;
    light_volumetric_defaults(&lx->vol);
}

void scene_lighting_defaults(SceneLighting* L) {
    memset(L, 0, sizeof *L);
    L->mix_mode = LMIX_OFF;
    L->live_viewport = true;
    L->unit = LUNIT_WATT;
}

// --- Groups and files ------------------------------------------------------------------------------------------------

int lighting_group_find(const SceneLighting* L, const char* name) {
    for (int g = 0; g < L->group_count; g++)
        if (strcmp(L->groups[g].name, name) == 0) return g;
    return -1;
}

int lighting_group_add(SceneLighting* L, const char* name) {
    if (L->group_count >= TL_MAX_LIGHT_GROUPS) return -1;
    char base[TL_LIGHT_NAME_LEN], cand[TL_LIGHT_NAME_LEN];
    snprintf(base, sizeof base, "%s", name && name[0] ? name : "Lightgroup");
    snprintf(cand, sizeof cand, "%s", base);
    for (int n = 1; lighting_group_find(L, cand) >= 0 && n < 1000; n++) snprintf(cand, sizeof cand, "%.56s.%03d", base, n);
    LightGroup* g = &L->groups[L->group_count];
    memset(g, 0, sizeof *g);
    snprintf(g->name, sizeof g->name, "%s", cand);
    g->tint[0] = g->tint[1] = g->tint[2] = 1.0f;
    L->revision++;
    return L->group_count++;
}

void lighting_group_remove(Scene* s, int group) {
    SceneLighting* L = &s->lighting;
    if (group < 0 || group >= L->group_count) return;
    for (int g = group; g + 1 < L->group_count; g++) L->groups[g] = L->groups[g + 1];
    L->group_count--;
    for (int i = 0; i < s->object_count; i++) {
        int* gi = &s->objects[i].lx.group;
        if (*gi == group + 1) *gi = 0;
        else if (*gi > group + 1) (*gi)--;
    }
    if (L->world_group == group + 1) L->world_group = 0;
    else if (L->world_group > group + 1) L->world_group--;
    L->revision++;
}

int lighting_file_add(SceneLighting* L, const char* path, int kind) {
    if (!path || !path[0]) return -1;
    for (int i = 0; i < L->file_count; i++)
        if (L->files[i].kind == kind && strcmp(L->files[i].path, path) == 0) return i;
    if (L->file_count >= TL_MAX_LIGHT_FILES) return -1;
    LightFile* f = &L->files[L->file_count];
    snprintf(f->path, sizeof f->path, "%s", path);
    f->kind = (uint8_t)kind;
    return L->file_count++;
}

const char* lighting_file_path(const Scene* s, int file_plus_one) {
    int i = file_plus_one - 1;
    if (i < 0 || i >= s->lighting.file_count) return NULL;
    return s->lighting.files[i].path;
}

void lighting_colls_removed(Scene* s, const int* remap, int old_count) {
    for (int i = 0; i < s->object_count; i++) {
        LightSettings* lx = &s->objects[i].lx;
        int* refs[2] = { &lx->receivers, &lx->blockers };
        for (int k = 0; k < 2; k++) {
            int c = *refs[k] - 1;
            *refs[k] = c >= 0 && c < old_count && remap[c] >= 0 ? remap[c] + 1 : 0;
        }
    }
}

// --- Colors and units --------------------------------------------------------------------------------------------------

// The kernel's svm_blackbody over render_tables' copy of Cycles' fit; Blender's temperature_color clamps the negative
// channels of the red end and holds 12000 K above it.
void lighting_blackbody(float t, float rgb[3]) {
    if (!(t >= 800.0f)) t = 800.0f;
    render_blackbody(t, rgb); // without building the tables (~0.2 s at the startup, for a light gizmo)
}

void lighting_light_color(const Object* o, float rgb[3]) {
    for (int k = 0; k < 3; k++) rgb[k] = o->light_color[k] > 0.0f ? o->light_color[k] : 0.0f;
    if (o->lx.use_temperature) {
        float bb[3];
        lighting_blackbody(o->lx.temperature > 0.0f ? o->lx.temperature : 6500.0f, bb);
        for (int k = 0; k < 3; k++) rgb[k] *= bb[k];
    }
}

float lighting_light_power(const Object* o) {
    float p = o->light_power_w > 0.0f ? o->light_power_w : 0.0f;
    return o->lx.exposure != 0.0f ? p * exp2f(o->lx.exposure) : p;
}

float lighting_light_area(const Object* o) {
    if (o->type != OBJ_LIGHT || o->light_type != LIGHT_AREA) return 0.0f;
    mat4 m = object_matrix(o);
    vec3 ax = v3(m.m[0], m.m[1], m.m[2]), ay = v3(m.m[4], m.m[5], m.m[6]);
    bool square = o->light_shape == AREA_SQUARE || o->light_shape == AREA_DISK;
    bool ellipse = o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE;
    float sx = fmaxf(o->light_size, 0.0f), sy = fmaxf(square ? o->light_size : o->light_size_y, 0.0f);
    float a = v3_len(v3_cross(v3_scale(ax, sx), v3_scale(ay, sy)));
    return ellipse ? a * 0.25f * TL_PI : a;
}

#define LM_PER_W 683.0 // Blender's glTF conventions (PBR_WATTS_TO_LUMENS)

const char* lighting_unit_name(int unit, int type) {
    switch (unit) {
    case LUNIT_LUMEN: return type == LIGHT_SUN ? "lux" : "lm";
    case LUNIT_CANDELA: return type == LIGHT_SUN ? "lux" : type == LIGHT_AREA ? "nit" : "cd";
    case LUNIT_EV: return "EV";
    default: return type == LIGHT_SUN ? "W/m²" : "W";
    }
}

// The photometric value of a power: the sun's illuminance; the others' flux (lumens), or intensity / luminance.
static double photometric(double watts, int unit, int type, double area) {
    if (type == LIGHT_SUN) return watts * LM_PER_W; // lux
    if (unit == LUNIT_LUMEN) return watts * LM_PER_W;
    if (type == LIGHT_AREA) return area > 1e-12 ? watts * LM_PER_W / (TL_PI * area) : 0.0; // nits: P / (pi A) x 683
    return watts * LM_PER_W / (4.0 * TL_PI); // candela: P / (4 pi) x 683
}

double lighting_watts_to_unit(double watts, int unit, int type, double area) {
    if (unit == LUNIT_WATT) return watts;
    if (unit == LUNIT_EV) {
        double v = photometric(watts, LUNIT_CANDELA, type, area);
        if (type == LIGHT_SUN) v /= 2.5; // EV100 of an illuminance
        return v > 0.0 ? log2(v) : -99.0;
    }
    return photometric(watts, unit, type, area);
}

double lighting_unit_to_watts(double value, int unit, int type, double area) {
    if (unit == LUNIT_WATT) return value;
    if (unit == LUNIT_EV) {
        double v = exp2(value);
        if (type == LIGHT_SUN) v *= 2.5;
        double one = photometric(1.0, LUNIT_CANDELA, type, area);
        return one > 0.0 ? v / one : 0.0;
    }
    double one = photometric(1.0, unit, type, area);
    return one > 0.0 ? value / one : 0.0;
}

// --- Light and shadow linking -----------------------------------------------------------------------------------------

static bool in_coll(const Scene* s, const uint8_t* member, int c, int object) {
    (void)s;
    (void)c;
    return member[object] != 0;
}

// Marks the objects of collection c (recursive) in member[].
static void mark_coll(const Scene* s, int c, uint8_t* member) {
    memset(member, 0, (size_t)(s->object_count ? s->object_count : 1));
    if (c < 0 || c >= s->colls.count) return;
    int* list = malloc(sizeof(int) * (size_t)(s->object_count ? s->object_count : 1));
    if (!list) return;
    int n = scene_coll_objects(s, c, true, list, s->object_count);
    if (n > s->object_count) n = s->object_count;
    for (int k = 0; k < n; k++)
        if (list[k] >= 0 && list[k] < s->object_count) member[list[k]] = 1;
    free(list);
}

bool lighting_links(const Scene* s, int e, int o) {
    const LightSettings* lx = &s->objects[e].lx;
    if (lx->receivers <= 0) return true;
    uint8_t* member = malloc((size_t)(s->object_count ? s->object_count : 1));
    if (!member) return true;
    mark_coll(s, lx->receivers - 1, member);
    bool in = in_coll(s, member, lx->receivers - 1, o);
    free(member);
    return in != lx->receivers_exclude;
}

bool lighting_blocks(const Scene* s, int e, int o) {
    const LightSettings* lx = &s->objects[e].lx;
    if (lx->blockers <= 0) return true;
    uint8_t* member = malloc((size_t)(s->object_count ? s->object_count : 1));
    if (!member) return true;
    mark_coll(s, lx->blockers - 1, member);
    bool in = in_coll(s, member, lx->blockers - 1, o);
    free(member);
    return in != lx->blockers_exclude;
}

// One kind of linking (receivers or blockers): objects with the same linking emitters reaching them share a set.
static int link_kind(const Scene* s, bool blockers, int* set_of, uint32_t* mask, bool* any, bool* overflow) {
    int n = s->object_count;
    for (int i = 0; i < n; i++) {
        set_of[i] = 0;
        mask[i] = 0xFFFFFFFFu;
    }
    int ne = 0; // emitters that link
    for (int i = 0; i < n; i++)
        if ((blockers ? s->objects[i].lx.blockers : s->objects[i].lx.receivers) > 0) ne++;
    *any = ne > 0;
    if (!ne) return 1;
    int* em = malloc(sizeof(int) * (size_t)ne);
    uint8_t* sig = calloc((size_t)n * (size_t)ne, 1); // [object][emitter]: does the emitter reach the object
    uint8_t* member = malloc((size_t)n);
    uint8_t* uniq = calloc((size_t)TL_LIGHT_SETS * (size_t)ne, 1);
    if (!em || !sig || !member || !uniq) {
        free(em), free(sig), free(member), free(uniq);
        *any = false;
        return 1;
    }
    int e = 0;
    for (int i = 0; i < n; i++) {
        const LightSettings* lx = &s->objects[i].lx;
        int c = (blockers ? lx->blockers : lx->receivers) - 1;
        if (c < 0) continue;
        bool excl = blockers ? lx->blockers_exclude : lx->receivers_exclude;
        mark_coll(s, c, member);
        for (int o = 0; o < n; o++) sig[(size_t)o * ne + e] = (uint8_t)((member[o] != 0) != excl);
        em[e++] = i;
    }
    int nsets = 0;
    for (int o = 0; o < n; o++) {
        const uint8_t* row = sig + (size_t)o * ne;
        int found = -1;
        for (int k = 0; k < nsets && found < 0; k++)
            if (memcmp(uniq + (size_t)k * ne, row, (size_t)ne) == 0) found = k;
        if (found < 0) {
            if (nsets < TL_LIGHT_SETS) {
                memcpy(uniq + (size_t)nsets * ne, row, (size_t)ne);
                found = nsets++;
            } else {
                found = TL_LIGHT_SETS - 1;
                *overflow = true;
            }
        }
        set_of[o] = found;
    }
    for (int k = 0; k < ne; k++) {
        uint32_t m = 0;
        for (int st = 0; st < nsets; st++)
            if (uniq[(size_t)st * ne + k]) m |= 1u << st;
        mask[em[k]] = m;
    }
    free(em), free(sig), free(member), free(uniq);
    return nsets;
}

bool lighting_link_sets(const Scene* s, LightLinkSets* out) {
    memset(out, 0, sizeof *out);
    size_t n = (size_t)(s->object_count ? s->object_count : 1);
    out->light_set = calloc(n, sizeof(int));
    out->shadow_set = calloc(n, sizeof(int));
    out->light_mask = malloc(n * sizeof(uint32_t));
    out->shadow_mask = malloc(n * sizeof(uint32_t));
    if (!out->light_set || !out->shadow_set || !out->light_mask || !out->shadow_mask) {
        lighting_link_sets_free(out);
        return false;
    }
    out->nlight_sets = link_kind(s, false, out->light_set, out->light_mask, &out->any_light, &out->overflow);
    out->nshadow_sets = link_kind(s, true, out->shadow_set, out->shadow_mask, &out->any_shadow, &out->overflow);
    return true;
}

void lighting_link_sets_free(LightLinkSets* l) {
    free(l->light_set);
    free(l->shadow_set);
    free(l->light_mask);
    free(l->shadow_mask);
    memset(l, 0, sizeof *l);
}

// --- Light channels and the mixer ---------------------------------------------------------------------------------------

static bool any_solo(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_LIGHT && s->objects[i].lx.solo) return true;
    return false;
}

void lighting_aov_plan(const Scene* s, bool live, LightAovMap* out) {
    memset(out, 0, sizeof *out);
    const SceneLighting* L = &s->lighting;
    int mode = live ? LMIX_LIGHTS : L->mix_mode;
    if (mode == LMIX_GROUPS) {
        bool used[TL_MAX_LIGHT_GROUPS] = { false };
        for (int i = 0; i < s->object_count; i++) {
            int g = s->objects[i].lx.group - 1;
            if (g >= 0 && g < L->group_count && object_renders(&s->objects[i])) used[g] = true;
        }
        if (L->world_group > 0 && L->world_group <= L->group_count) used[L->world_group - 1] = true;
        for (int g = 0; g < L->group_count; g++)
            if (used[g]) out->group[out->count++] = g;
    } else if (mode == LMIX_LIGHTS) {
        for (int i = 0; i < s->object_count && out->count < TL_MAX_LIGHT_GROUPS; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_LIGHT || !o->visible || o->coll_hide_render || o->lx.portal) continue;
            if (!live && (o->hide_render || (any_solo(s) && !o->lx.solo))) continue; // a final render: what is on
            float c[3];
            lighting_light_color(o, c);
            float p = lighting_light_power(o);
            // Rendered white at its power (1 W when off): the color and the power come back in the mix
            float ref = p > 0.0f ? p : 1.0f;
            out->ref[out->count][0] = out->ref[out->count][1] = out->ref[out->count][2] = ref;
            out->object[out->count++] = i;
        }
    }
    out->mode = out->count > 0 ? mode : LMIX_OFF;
}

void lighting_mix_factors(const Scene* s, const LightAovMap* map, float k[][3], float* rest) {
    *rest = 1.0f;
    const SceneLighting* L = &s->lighting;
    if (map->mode == LMIX_GROUPS) {
        bool solo = false;
        for (int g = 0; g < L->group_count; g++) solo |= L->groups[g].solo;
        if (solo) *rest = 0.0f;
        for (int c = 0; c < map->count; c++) {
            int g = map->group[c];
            const LightGroup* lg = g >= 0 && g < L->group_count ? &L->groups[g] : NULL;
            float gain = lg ? exp2f(lg->exposure) : 1.0f;
            bool off = !lg || lg->mute || (solo && !lg->solo);
            for (int ch = 0; ch < 3; ch++) k[c][ch] = off ? 0.0f : gain * (lg ? lg->tint[ch] : 1.0f);
        }
        return;
    }
    if (map->mode != LMIX_LIGHTS) return;
    bool solo = any_solo(s);
    if (solo) *rest = 0.0f;
    for (int c = 0; c < map->count; c++) {
        int i = map->object[c];
        for (int ch = 0; ch < 3; ch++) k[c][ch] = 0.0f;
        if (i < 0 || i >= s->object_count) continue;
        const Object* o = &s->objects[i];
        if (o->type != OBJ_LIGHT || o->hide_render || (solo && !o->lx.solo)) continue;
        float col[3];
        lighting_light_color(o, col);
        float p = lighting_light_power(o);
        int g = o->lx.group - 1; // the group's mixer gain applies too
        float gain = 1.0f;
        if (g >= 0 && g < L->group_count) {
            const LightGroup* lg = &L->groups[g];
            if (lg->mute) continue;
            gain = exp2f(lg->exposure);
            for (int ch = 0; ch < 3; ch++) col[ch] *= lg->tint[ch];
        }
        for (int ch = 0; ch < 3; ch++) k[c][ch] = map->ref[c][ch] > 0.0f ? gain * p * col[ch] / map->ref[c][ch] : 0.0f;
    }
}

bool lighting_mix_is_identity(int count, const float k[][3], float rest) {
    if (rest != 1.0f) return false;
    for (int c = 0; c < count; c++)
        for (int ch = 0; ch < 3; ch++)
            if (k[c][ch] != 1.0f) return false;
    return true;
}

void lighting_mix_apply(float* img, const float* channels, size_t pixels, int count, const float k[][3], float rest) {
    for (size_t p = 0; p < pixels; p++) {
        float sum[3] = { 0.0f, 0.0f, 0.0f }, mixed[3] = { 0.0f, 0.0f, 0.0f };
        for (int c = 0; c < count; c++) {
            const float* v = channels + ((size_t)c * pixels + p) * 3;
            for (int ch = 0; ch < 3; ch++) {
                sum[ch] += v[ch];
                mixed[ch] += k[c][ch] * v[ch];
            }
        }
        float* o = img + p * 3;
        for (int ch = 0; ch < 3; ch++) {
            float v = rest * (o[ch] - sum[ch]) + mixed[ch];
            o[ch] = v > 0.0f || rest != 0.0f ? v : 0.0f;
        }
    }
}

void lighting_mix_bake(Scene* s) {
    SceneLighting* L = &s->lighting;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        int g = o->lx.group - 1;
        if (g < 0 || g >= L->group_count || o->type != OBJ_LIGHT) continue;
        const LightGroup* lg = &L->groups[g];
        float gain = lg->mute ? 0.0f : exp2f(lg->exposure);
        o->light_power_w *= gain;
        for (int k = 0; k < 3; k++) o->light_color[k] *= lg->tint[k];
    }
    for (int g = 0; g < L->group_count; g++) {
        L->groups[g].exposure = 0.0f;
        L->groups[g].tint[0] = L->groups[g].tint[1] = L->groups[g].tint[2] = 1.0f;
        L->groups[g].mute = L->groups[g].solo = false;
    }
    L->revision++;
}

// --- Placement and aiming -----------------------------------------------------------------------------------------------

vec3 lighting_look_rotation(vec3 from, vec3 to) {
    vec3 d = v3_sub(to, from);
    float len = v3_len(d);
    if (len < 1e-9f) return v3(0, 0, 0);
    vec3 z = v3_scale(d, -1.0f / len); // the light's +Z points away from the target (it shines down -Z)
    vec3 x = v3_cross(v3(0, 0, 1), z);
    if (v3_len(x) < 1e-6f) x = v3(1, 0, 0);
    x = v3_norm(x);
    vec3 y = v3_cross(z, x);
    mat4 r = mat4_identity();
    r.m[0] = x.x, r.m[1] = x.y, r.m[2] = x.z;
    r.m[4] = y.x, r.m[5] = y.y, r.m[6] = y.z;
    r.m[8] = z.x, r.m[9] = z.y, r.m[10] = z.z;
    return mat4_to_euler_xyz(r);
}

vec3 lighting_place_position(vec3 eye, vec3 P, vec3 N, float dist, bool reflect) {
    vec3 n = v3_norm(N);
    if (!reflect) return v3_add(P, v3_scale(n, dist));
    vec3 view = v3_sub(P, eye);
    float l = v3_len(view);
    if (l < 1e-9f) return v3_add(P, v3_scale(n, dist));
    view = v3_scale(view, 1.0f / l);
    if (v3_dot(view, n) > 0.0f) n = v3_scale(n, -1.0f); // the side the viewer sees
    vec3 r = v3_sub(view, v3_scale(n, 2.0f * v3_dot(view, n))); // the mirror direction: the highlight's source
    return v3_add(P, v3_scale(v3_norm(r), dist));
}

vec3 lighting_orbit(vec3 pos, vec3 target, float yaw, float pitch) {
    vec3 d = v3_sub(pos, target);
    float r = v3_len(d);
    if (r < 1e-9f) return pos;
    float az = atan2f(d.y, d.x), el = asinf(fmaxf(-1.0f, fminf(1.0f, d.z / r)));
    az += yaw;
    el += pitch;
    float lim = TL_DEG2RAD(89.0f);
    if (el > lim) el = lim;
    if (el < -lim) el = -lim;
    return v3_add(target, v3(r * cosf(el) * cosf(az), r * cosf(el) * sinf(az), r * sinf(el)));
}

void lighting_aim(Scene* s, int i, const vec3* to) {
    if (i < 0 || i >= s->object_count) return;
    Object* o = &s->objects[i];
    vec3 t = to ? *to : o->lx.target;
    if (to) {
        o->lx.target = *to;
        o->lx.has_target = true;
    } else if (!o->lx.has_target) {
        return;
    }
    vec3 from = object_world_pos(o);
    vec3 rot = lighting_look_rotation(from, t);
    if (o->parent >= 0) { // the parent's rotation undone: rot is the world rotation
        mat4 pw = o->parent_mat, inv;
        if (mat4_inverse(pw, &inv)) {
            mat4 w = mat4_euler_xyz(rot);
            mat4 l = mat4_mul(inv, w);
            for (int c = 0; c < 3; c++) { // drop the parent's scale
                vec3 col = v3(l.m[c * 4], l.m[c * 4 + 1], l.m[c * 4 + 2]);
                float len = v3_len(col);
                if (len > 1e-9f)
                    for (int r = 0; r < 3; r++) l.m[c * 4 + r] /= len;
            }
            rot = mat4_to_euler_xyz(l);
        }
    }
    o->rot = mat4_to_euler_compat(mat4_euler_xyz(rot), o->rot);
}

// --- What a Rendered viewport's render depends on ------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t lighting_render_hash(const Scene* s, bool live, uint64_t h) {
    LightAovMap plan;
    lighting_aov_plan(s, live, &plan);
    h = fnv(h, &plan.mode, sizeof plan.mode);
    h = fnv(h, &plan.count, sizeof plan.count);
    h = fnv(h, plan.object, sizeof(int) * (size_t)plan.count);
    h = fnv(h, plan.group, sizeof(int) * (size_t)plan.count);
    if (plan.mode == LMIX_LIGHTS) h = fnv(h, plan.ref, sizeof(float) * 3 * (size_t)plan.count);
    const SceneLighting* L = &s->lighting;
    h = fnv(h, &L->world_group, sizeof L->world_group);
    for (int i = 0; i < L->file_count; i++) h = fnv(h, L->files[i].path, strlen(L->files[i].path));
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        bool remix = false; // a channel light of the live mix: its power, color and on / off are mixed, not rendered
        for (int c = 0; plan.mode == LMIX_LIGHTS && c < plan.count && !remix; c++) remix = plan.object[c] == i;
        LightSettings lx = o->lx;
        if (remix) {
            lx.exposure = 0.0f;
            lx.temperature = 0.0f;
            lx.use_temperature = false;
            lx.solo = false;
        }
        lx.has_target = false; // where it was aimed from doesn't change the image
        lx.target = v3(0, 0, 0);
        h = fnv(h, &lx, sizeof lx);
        if (o->type != OBJ_LIGHT) continue;
        h = fnv(h, &o->light_type, sizeof o->light_type);
        h = fnv(h, &o->light_radius, sizeof o->light_radius);
        h = fnv(h, &o->light_spot_size, sizeof o->light_spot_size);
        h = fnv(h, &o->light_spot_blend, sizeof o->light_spot_blend);
        h = fnv(h, &o->light_angle, sizeof o->light_angle);
        h = fnv(h, &o->light_shape, sizeof o->light_shape);
        h = fnv(h, &o->light_size, sizeof o->light_size);
        h = fnv(h, &o->light_size_y, sizeof o->light_size_y);
        if (!remix) {
            h = fnv(h, &o->light_power_w, sizeof o->light_power_w);
            h = fnv(h, o->light_color, sizeof o->light_color);
            h = fnv(h, &o->hide_render, sizeof o->hide_render);
        }
    }
    return h;
}

// --- Files (.tlend): the settings by name, as "name=value;..." ----------------------------------------------------------

typedef struct LightKV {
    const char* name;
    int kind; // 0 float, 1 int, 2 bool
    size_t off;
} LightKV;

#define LX(name, kind, field) { name, kind, offsetof(LightSettings, field) }
static const LightKV LX_KV[] = {
    LX("exposure", 0, exposure),        LX("temperature", 0, temperature),   LX("use_temperature", 2, use_temperature),
    LX("normalize", 2, normalize),      LX("use_shadow", 2, cast_shadow),     LX("is_portal", 2, portal),
    LX("spread", 0, spread),            LX("lightgroup", 1, group),           LX("receivers", 1, receivers),
    LX("receivers_exclude", 2, receivers_exclude), LX("blockers", 1, blockers), LX("blockers_exclude", 2, blockers_exclude),
    LX("ies", 1, ies),                  LX("ies_normalize", 2, ies_normalize), LX("gobo", 1, gobo),
    LX("gobo_scale", 0, gobo_scale),    LX("gobo_rotation", 0, gobo_rotation), LX("solo", 2, solo),
    LX("has_target", 2, has_target),    { "target_x", 0, offsetof(LightSettings, target) },
    { "target_y", 0, offsetof(LightSettings, target) + sizeof(float) }, { "target_z", 0, offsetof(LightSettings, target) + 2 * sizeof(float) },
};
#undef LX

void light_settings_params(const LightSettings* lx, char* out, size_t cap) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < (int)(sizeof LX_KV / sizeof LX_KV[0]) && n < cap; i++) {
        const char* p = (const char*)lx + LX_KV[i].off;
        int w = LX_KV[i].kind == 0 ? snprintf(out + n, cap - n, "%s%s=%.9g", n ? ";" : "", LX_KV[i].name, *(const float*)p)
              : LX_KV[i].kind == 1 ? snprintf(out + n, cap - n, "%s%s=%d", n ? ";" : "", LX_KV[i].name, *(const int*)p)
                                   : snprintf(out + n, cap - n, "%s%s=%d", n ? ";" : "", LX_KV[i].name, *(const bool*)p ? 1 : 0);
        if (w < 0) break;
        n += (size_t)w;
    }
}

void light_settings_set_params(LightSettings* lx, const char* list) {
    const char* q = list;
    while (q && *q) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[128];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            for (int i = 0; i < (int)(sizeof LX_KV / sizeof LX_KV[0]); i++) {
                if (strcmp(LX_KV[i].name, tok) != 0) continue;
                char* p = (char*)lx + LX_KV[i].off;
                if (LX_KV[i].kind == 0) *(float*)p = (float)atof(eq + 1);
                else if (LX_KV[i].kind == 1) *(int*)p = atoi(eq + 1);
                else *(bool*)p = atoi(eq + 1) != 0;
                break;
            }
        }
        q = end ? end + 1 : NULL;
    }
    if (!(lx->spread > 0.0f) || lx->spread > TL_PI) lx->spread = TL_PI;
    if (lx->group < 0 || lx->group > TL_MAX_LIGHT_GROUPS) lx->group = 0;
    if (lx->ies < 0 || lx->ies > TL_MAX_LIGHT_FILES) lx->ies = 0;
    if (lx->gobo < 0 || lx->gobo > TL_MAX_LIGHT_FILES) lx->gobo = 0;
    if (lx->receivers < 0) lx->receivers = 0;
    if (lx->blockers < 0) lx->blockers = 0;
}

bool light_settings_is_default(const LightSettings* lx) {
    LightSettings d;
    light_settings_defaults(&d);
    char a[1024], b[1024];
    light_settings_params(lx, a, sizeof a);
    light_settings_params(&d, b, sizeof b);
    return strcmp(a, b) == 0;
}
