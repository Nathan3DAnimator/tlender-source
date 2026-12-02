// Volume objects (volume_object.h): the slots, the sequences (Blender's frame math) and the loaded files.
#include "volume_object.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_common.h"
#include "platform.h"
#include "scene.h"
#include "smoke_sim.h"
#include "imageout_internal.h"
#include "vdb.h"

void volume_data_defaults(VolumeData* v, int source) {
    memset(v, 0, sizeof *v);
    v->used = true;
    v->uid = volume_new_uid();
    v->source = (uint8_t)source;
    v->frame_start = 1;
    v->sequence_mode = VOL_SEQ_CLIP;
    v->display_density = 1.0f;
    v->display_resolution = 256;
    smoke_domain_defaults(&v->smoke);
}

static uint32_t g_uid;
uint32_t volume_new_uid(void) {
    // unique in the process (caches are keyed by it): a counter that also mixes the time, so a file read twice in one
    // session doesn't collide with itself
    if (!g_uid) g_uid = (uint32_t)(tl_time_seconds() * 1000.0) * 2654435761u | 1u;
    return ++g_uid;
}

bool scene_reserve_volumes(Scene* s, int count) {
    if (count <= s->volume_cap) return true;
    int cap = s->volume_cap ? s->volume_cap : 4;
    while (cap < count) cap *= 2;
    VolumeData* nv = realloc(s->volumes, sizeof *nv * (size_t)cap);
    if (!nv) return false;
    memset(nv + s->volume_cap, 0, sizeof *nv * (size_t)(cap - s->volume_cap));
    s->volumes = nv;
    s->volume_cap = cap;
    return true;
}

int scene_alloc_volume(Scene* s) {
    for (int i = 0; i < s->volume_cap; i++)
        if (!s->volumes[i].used) {
            volume_data_defaults(&s->volumes[i], VOL_SOURCE_FILE);
            return i;
        }
    int i = s->volume_cap;
    if (!scene_reserve_volumes(s, i + 1)) return -1;
    volume_data_defaults(&s->volumes[i], VOL_SOURCE_FILE);
    return i;
}

const VolumeData* object_volume_c(const Scene* s, const Object* o) {
    if (!o || o->type != OBJ_VOLUME || o->volume < 0 || o->volume >= s->volume_cap || !s->volumes[o->volume].used) return NULL;
    return &s->volumes[o->volume];
}
VolumeData* object_volume(Scene* s, const Object* o) { return (VolumeData*)object_volume_c(s, o); }

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

// A sequence: the files from the first one's number up (Blender: frame_duration files, frame_offset = first - 1).
static void detect_sequence(VolumeData* v) {
    const char* b = base_name(v->path);
    int n = (int)strlen(b), end = -1, start = -1;
    for (int i = n - 1; i >= 0; i--) {
        if (b[i] >= '0' && b[i] <= '9') {
            if (end < 0) end = i;
            start = i;
        } else if (end >= 0) {
            break;
        }
    }
    if (end < 0) return;
    int first = atoi(b + start), count = 0;
    char p[TL_VOLUME_PATH_LEN + 16];
    for (int f = first; count < 100000; f++, count++) {
        vdb_sequence_path(v->path, f, p, sizeof p);
        FILE* fh = tl_fopen(p, "rb");
        if (!fh) break;
        fclose(fh);
    }
    if (count > 1) {
        v->sequence = true;
        v->frame_duration = count;
        v->frame_offset = first - 1;
    }
}

int scene_add_volume_object(Scene* s, int source, const char* path, vec3 at, vec3 size) {
    int slot = scene_alloc_volume(s);
    if (slot < 0) return -1;
    VolumeData* v = &s->volumes[slot];
    v->source = (uint8_t)source;
    char name[TL_NAME_LEN] = "Volume";
    if (source == VOL_SOURCE_SIM) snprintf(name, sizeof name, "Smoke Domain"); // Blender's quick smoke name
    if (path && path[0]) {
        snprintf(v->path, sizeof v->path, "%s", path);
        detect_sequence(v);
        snprintf(name, sizeof name, "%s", base_name(path));
        char* dot = strrchr(name, '.');
        if (dot) *dot = 0;
        // drop the frame number of a sequence ("fire_0001" -> "fire")
        int k = (int)strlen(name);
        while (v->sequence && k > 0 && name[k - 1] >= '0' && name[k - 1] <= '9') name[--k] = 0;
        while (k > 1 && (name[k - 1] == '_' || name[k - 1] == '.' || name[k - 1] == '-')) name[--k] = 0;
        if (!name[0]) snprintf(name, sizeof name, "Volume");
    }
    Object* o = scene_new_object(s, OBJ_VOLUME, name, at);
    if (!o) {
        v->used = false;
        return -1;
    }
    o->volume = slot;
    v->refcount = 1;
    if (source == VOL_SOURCE_SIM) {
        o->scale = v3(size.x * 0.5f, size.y * 0.5f, size.z * 0.5f);
        o->display_type = DISPLAY_WIRE; // a domain shows as its box (Blender's domains are wireframe)
    }
    int idx = (int)(o - s->objects);
    scene_select_only(s, idx);
    return idx;
}

int volume_sequence_frame(const VolumeData* v, int scene_frame) {
    if (!v->sequence) return 0;
    int dur = v->frame_duration;
    if (dur <= 0) return -1;
    int f = scene_frame - v->frame_start + 1;
    switch (v->sequence_mode) {
    case VOL_SEQ_CLIP:
        if (f < 1 || f > dur) return -1;
        break;
    case VOL_SEQ_EXTEND: f = f < 1 ? 1 : f > dur ? dur : f; break;
    case VOL_SEQ_REPEAT:
        f %= dur;
        if (f < 0) f += dur;
        if (f == 0) f = dur;
        break;
    case VOL_SEQ_PING_PONG: {
        int pp = dur * 2 - 2;
        if (pp <= 0) {
            f = 1;
            break;
        }
        f %= pp;
        if (f < 0) f += pp;
        if (f == 0) f = pp;
        if (f > dur) f = dur * 2 - f;
        break;
    }
    default: break;
    }
    return f + v->frame_offset; // after the mode, as Blender (loops on frames 100 - 110)
}

// --- Loaded files -------------------------------------------------------------------------------------------------------

typedef struct VolFile {
    uint32_t uid;
    const Scene* scene;
    char path[TL_VOLUME_PATH_LEN + 16];
    bool tried;
    bool ok;
    VolumeGridSet grids;
    char err[160];
    uint64_t key;
    SmokePacked packed;        // the display bricks (volume_object_display), for packed_key
    uint64_t packed_key;
    mat4 index_to_object;
} VolFile;

static VolFile* g_files;
static int g_file_count, g_file_cap;

static VolFile* file_of(const Scene* s, uint32_t uid, bool create) {
    for (int i = 0; i < g_file_count; i++)
        if (g_files[i].uid == uid && g_files[i].scene == s) return &g_files[i];
    if (!create) return NULL;
    if (g_file_count == g_file_cap) {
        int cap = g_file_cap ? g_file_cap * 2 : 8;
        VolFile* n = realloc(g_files, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        g_files = n;
        g_file_cap = cap;
    }
    VolFile* f = &g_files[g_file_count++];
    memset(f, 0, sizeof *f);
    f->uid = uid;
    f->scene = s;
    return f;
}

static void file_drop(int i) {
    volume_set_free(&g_files[i].grids);
    smoke_packed_free(&g_files[i].packed);
    g_files[i] = g_files[--g_file_count];
}

static uint64_t hash_str(const char* p, uint64_t h) {
    for (; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    return h;
}

const VolumeGridSet* volume_object_grids(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    const VolumeData* v = object_volume_c(s, o);
    if (!v) return NULL;
    if (v->source == VOL_SOURCE_SIM) return smoke_sim_grids(s, object);
    if (!v->path[0]) return NULL;
    char path[TL_VOLUME_PATH_LEN + 16];
    if (v->sequence) {
        int f = volume_sequence_frame(v, s->frame_current);
        if (f < 0) return NULL;
        vdb_sequence_path(v->path, f, path, sizeof path);
    } else {
        snprintf(path, sizeof path, "%s", v->path);
    }
    VolFile* vf = file_of(s, v->uid, true);
    if (!vf) return NULL;
    if (!vf->tried || strcmp(vf->path, path) != 0) {
        volume_set_free(&vf->grids);
        snprintf(vf->path, sizeof vf->path, "%s", path);
        vf->tried = true;
        vf->err[0] = 0;
        vf->ok = vdb_read(path, &vf->grids, NULL, 0, vf->err, sizeof vf->err);
        vf->key = hash_str(path, 1469598103934665603ull ^ v->uid) ^ (uint64_t)tl_time_seconds();
    }
    return vf->ok && vf->grids.count ? &vf->grids : NULL;
}

const char* volume_object_error(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return "";
    const VolumeData* v = object_volume_c(s, &s->objects[object]);
    if (!v || v->source == VOL_SOURCE_SIM) return "";
    VolFile* vf = file_of(s, v->uid, false);
    return vf && vf->tried && !vf->ok ? vf->err : "";
}

bool volume_object_bounds(Scene* s, int object, vec3* lo, vec3* hi) {
    if (object < 0 || object >= s->object_count) return false;
    const VolumeData* v = object_volume_c(s, &s->objects[object]);
    if (!v) return false;
    if (v->source == VOL_SOURCE_SIM) {
        *lo = v3(-1, -1, -1);
        *hi = v3(1, 1, 1);
        return true;
    }
    const VolumeGridSet* set = volume_object_grids(s, object);
    bool any = false;
    for (int i = 0; set && i < set->count; i++) {
        vec3 a, b;
        if (!volume_grid_world_bounds(&set->grids[i], &a, &b)) continue;
        if (!any) *lo = a, *hi = b;
        else *lo = v3_min(*lo, a), *hi = v3_max(*hi, b);
        any = true;
    }
    return any;
}

uint64_t volume_object_key(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return 0;
    const VolumeData* v = object_volume_c(s, &s->objects[object]);
    if (!v) return 0;
    if (v->source == VOL_SOURCE_SIM) return smoke_sim_key(s, object);
    volume_object_grids(s, object);
    VolFile* vf = file_of(s, v->uid, false);
    return vf ? vf->key : 0;
}

void volume_scene_freed(Scene* s) {
    for (int i = g_file_count - 1; i >= 0; i--)
        if (g_files[i].scene == s) file_drop(i);
    free(s->volumes);
    s->volumes = NULL;
    s->volume_cap = 0;
}

void volume_runtime_gc(Scene* s) {
    for (int i = g_file_count - 1; i >= 0; i--) {
        if (g_files[i].scene != s) continue;
        bool alive = false;
        for (int k = 0; k < s->volume_cap && !alive; k++) alive = s->volumes[k].used && s->volumes[k].uid == g_files[i].uid;
        if (!alive) file_drop(i);
    }
}

// --- Viewport display ---------------------------------------------------------------------------------------------------

static const VolumeGrid* find_scalar(const VolumeGridSet* set, const char* const* names, int count) {
    for (int n = 0; n < count; n++)
        for (int i = 0; i < set->count; i++)
            if (strcmp(set->grids[i].name, names[n]) == 0 && volume_grid_components(&set->grids[i]) == 1) return &set->grids[i];
    return NULL;
}

static bool same_xform(const VolumeGrid* a, const VolumeGrid* b) {
    for (int i = 0; i < 16; i++)
        if (fabsf(a->xform.m[i] - b->xform.m[i]) > 1e-6f * (1.0f + fabsf(a->xform.m[i]))) return false;
    return true;
}

static int cmp_origin(const void* a, const void* b) {
    const int32_t *x = a, *y = b;
    for (int k = 2; k >= 0; k--)
        if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1;
    return 0;
}

// The bricks of a file's grids (density, temperature, fuel, flame in the density's index space).
static bool pack_file(const VolumeGridSet* set, SmokePacked* out, mat4* index_to_object) {
    memset(out, 0, sizeof *out);
    static const char* dn[] = { "density" };
    static const char* tn[] = { "temperature", "heat" };
    static const char* fn[] = { "fuel" };
    static const char* ln[] = { "flame", "flames", "fire" };
    const VolumeGrid* gr[4] = { find_scalar(set, dn, 1), find_scalar(set, tn, 2), find_scalar(set, fn, 1), find_scalar(set, ln, 3) };
    if (!gr[0])
        for (int i = 0; i < set->count && !gr[0]; i++)
            if (volume_grid_components(&set->grids[i]) == 1 && set->grids[i].grid_class != VG_CLASS_LEVEL_SET) gr[0] = &set->grids[i];
    const VolumeGrid* ref = gr[0] ? gr[0] : gr[3] ? gr[3] : gr[1];
    if (!ref) return false;
    for (int c = 0; c < 4; c++)
        if (gr[c] && !same_xform(gr[c], ref)) gr[c] = NULL;
    *index_to_object = ref->xform;
    int total = 0;
    for (int c = 0; c < 4; c++) total += gr[c] ? gr[c]->leaf_count : 0;
    int32_t* org = malloc(sizeof(int32_t) * 3 * (size_t)(total ? total : 1));
    if (!org) return false;
    int n = 0;
    for (int c = 0; c < 4; c++)
        for (int l = 0; gr[c] && l < gr[c]->leaf_count; l++) memcpy(&org[n++ * 3], gr[c]->leaves[l].origin, sizeof(int32_t) * 3);
    qsort(org, (size_t)n, sizeof(int32_t) * 3, cmp_origin);
    int u = 0;
    for (int i = 0; i < n; i++)
        if (u == 0 || cmp_origin(&org[i * 3], &org[(u - 1) * 3]) != 0) memmove(&org[u++ * 3], &org[i * 3], sizeof(int32_t) * 3);
    out->origin = org;
    out->data = calloc((size_t)(u ? u : 1) * SMOKE_BRICK_WORDS, sizeof(uint32_t));
    if (!out->data) {
        smoke_packed_free(out);
        return false;
    }
    out->count = u;
    for (int b = 0; b < u; b++) {
        uint32_t* w = out->data + (size_t)b * SMOKE_BRICK_WORDS;
        const VolumeLeaf* lf[4];
        for (int c = 0; c < 4; c++) lf[c] = gr[c] ? volume_grid_leaf(gr[c], org[b * 3], org[b * 3 + 1], org[b * 3 + 2]) : NULL;
        for (int cell = 0; cell < 512; cell++) {
            float v[4];
            for (int c = 0; c < 4; c++) v[c] = lf[c] ? lf[c]->values[cell] : 0.0f;
            w[cell * 2] = (uint32_t)imo_float_to_half(v[0]) | ((uint32_t)imo_float_to_half(v[1]) << 16);
            w[cell * 2 + 1] = (uint32_t)imo_float_to_half(v[2]) | ((uint32_t)imo_float_to_half(v[3]) << 16);
        }
        for (int a = 0; a < 3; a++) {
            if (b == 0 || org[b * 3 + a] < out->lo[a]) out->lo[a] = org[b * 3 + a];
            if (b == 0 || org[b * 3 + a] + 7 > out->hi[a]) out->hi[a] = org[b * 3 + a] + 7;
        }
    }
    out->any = u > 0;
    return true;
}

bool volume_object_display(Scene* s, int object, VolumeDisplay* out) {
    memset(out, 0, sizeof *out);
    if (object < 0 || object >= s->object_count) return false;
    const VolumeData* v = object_volume_c(s, &s->objects[object]);
    if (!v) return false;
    out->density = v->display_density;
    out->smoke_color = v3(0.6f, 0.6f, 0.6f);
    out->flame = 1.0f;
    if (v->source == VOL_SOURCE_SIM) {
        out->sim = true;
        out->density *= v->smoke.display_density * v->smoke.look_density; // (S9: the look's gains show here too)
        out->flame = v->smoke.display_flame * v->smoke.look_flame;
        out->smoke_color = v->smoke.smoke_color;
        out->fire_color = v->smoke.fire_color;
        out->toon = smoke_toon_bands(&v->smoke);
        out->packed = smoke_sim_packed_nowait(s, object, &out->key);
        out->index_to_object = smoke_index_to_object(s, object);
        return out->packed && out->packed->count > 0;
    }
    const VolumeGridSet* set = volume_object_grids(s, object);
    VolFile* vf = file_of(s, v->uid, false);
    if (!set || !vf) return false;
    if (vf->packed_key != vf->key || !vf->packed.data) {
        smoke_packed_free(&vf->packed);
        if (!pack_file(set, &vf->packed, &vf->index_to_object)) return false;
        vf->packed_key = vf->key;
    }
    out->packed = &vf->packed;
    out->key = vf->key;
    out->index_to_object = vf->index_to_object;
    return vf->packed.count > 0;
}

// --- .tlend ------------------------------------------------------------------------------------------------------------

static bool read_text_line(FILE* f, char* buf, int cap) {
    if (!fgets(buf, cap, f)) return false;
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return true;
}

void volume_write_text(FILE* f, const VolumeData* v) {
    fprintf(f, "vol %d %d %d %d %d %d %.9g %d\n", v->source, v->sequence ? 1 : 0, v->frame_start, v->frame_duration,
            v->frame_offset, v->sequence_mode, v->display_density, v->display_resolution);
    char path[TL_VOLUME_PATH_LEN];
    snprintf(path, sizeof path, "%s", v->path);
    for (char* c = path; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
    char stored[TL_VOLUME_PATH_LEN + 8];
    io_path_store(path, stored, sizeof stored); // "//" inside the .tlend's folder (#160)
    fprintf(f, "volpath %s\n", stored);
    char params[4096];
    smoke_domain_params(&v->smoke, params, sizeof params);
    fprintf(f, "volsmoke %s\n", params);
}

bool volume_read_text(FILE* f, VolumeData* v) {
    char line[4352];
    int src, seq, fs, fd, fo, mode, res;
    float dens;
    if (!read_text_line(f, line, sizeof line) ||
        sscanf(line, "vol %d %d %d %d %d %d %f %d", &src, &seq, &fs, &fd, &fo, &mode, &dens, &res) != 8)
        return false;
    uint32_t uid = v->uid;
    volume_data_defaults(v, src == VOL_SOURCE_SIM ? VOL_SOURCE_SIM : VOL_SOURCE_FILE);
    v->uid = uid;
    v->sequence = seq != 0;
    v->frame_start = fs, v->frame_duration = fd < 0 ? 0 : fd, v->frame_offset = fo;
    v->sequence_mode = (uint8_t)(mode >= 0 && mode <= VOL_SEQ_PING_PONG ? mode : VOL_SEQ_CLIP);
    v->display_density = dens >= 0.0f ? dens : 1.0f;
    v->display_resolution = res > 0 ? res : 256;
    if (!read_text_line(f, line, sizeof line) || strncmp(line, "volpath", 7) != 0) return false;
    io_path_load(line[7] == ' ' ? line + 8 : "", v->path, sizeof v->path);
    if (!read_text_line(f, line, sizeof line) || strncmp(line, "volsmoke", 8) != 0) return false;
    smoke_domain_set_params(&v->smoke, line[8] == ' ' ? line + 9 : "");
    return true;
}

// --- The viewport's lights (volume_object.h) ---------------------------------------------------------------------------

int volume_view_lights(const Scene* s, vec3 center, vec3 key, vec3 dir[4], vec3 color[4]) {
    int n = 0;
    float e0 = 0.0f;
    for (int i = 0; i < s->object_count && n < 4; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_LIGHT || !o->visible) continue;
        mat4 m = object_matrix(o);
        vec3 p = mat4_mul_point(m, v3(0, 0, 0));
        if (o->light_type == LIGHT_SUN) dir[n] = v3_norm(mat4_mul_dir(m, v3(0, 0, 1)));
        else dir[n] = v3_norm(v3_sub(p, center));
        float lum = 0.2126f * o->light_color[0] + 0.7152f * o->light_color[1] + 0.0722f * o->light_color[2];
        float k = 1.0f / fmaxf(lum, 0.05f);
        color[n] = v3(o->light_color[0] * k, o->light_color[1] * k, o->light_color[2] * k);
        vec3 to = v3_sub(p, center);
        float pw = o->light_power_w > 0.0f ? o->light_power_w : 0.0f;
        float e = o->light_type == LIGHT_SUN ? pw : pw / (4.0f * TL_PI * fmaxf(v3_dot(to, to), 1e-4f));
        if (n == 0) {
            e0 = e;
        } else {
            float rel = e0 > 0.0f ? e / e0 : (e > 0.0f ? 4.0f : 0.0f);
            color[n] = v3_scale(color[n], rel > 4.0f ? 4.0f : rel);
        }
        n++;
    }
    if (n == 0) {
        dir[0] = key;
        color[0] = v3(1, 1, 1);
        n = 1;
    }
    return n;
}
