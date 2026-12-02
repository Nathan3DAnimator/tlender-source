// Several scenes in one file: the parked scenes, the switch, the copies (scene_set.h).
#include "scene_set.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animgraph.h"
#include "crowd.h"
#include "fileio.h"
#include "geonodes.h"
#include "nodes.h"
#include "ocean.h"
#include "particles.h"
#include "platform.h"
#include "rain.h"
#include "render_layers.h"
#include "rig.h"
#include "scene.h"
#include "scene_embed.h"
#include "scene_eval.h"
#include "sequencer.h"
#include "shots.h"
#include "sim.h"
#include "sim_bake.h"
#include "simnodes.h"
#include "takes.h"
#include "view3d.h"

// --- The set ---------------------------------------------------------------------------------------------------------

static bool set_grow(SceneSet* set) {
    if (set->count < set->cap) return true;
    int cap = set->cap ? set->cap * 2 : 4;
    SceneSlot* n = realloc(set->slots, sizeof *n * (size_t)cap);
    if (!n) return false;
    memset(n + set->cap, 0, sizeof *n * (size_t)(cap - set->cap));
    set->slots = n;
    set->cap = cap;
    return true;
}

SceneSet* scene_set_ensure(Scene* live) {
    if (live->scenes) return live->scenes;
    SceneSet* set = calloc(1, sizeof *set);
    if (!set) return NULL;
    set->next_uid = 1;
    if (!set_grow(set)) {
        free(set);
        return NULL;
    }
    SceneSlot* sl = &set->slots[0];
    snprintf(sl->name, sizeof sl->name, "Scene");
    sl->uid = set->next_uid++;
    set->count = 1;
    set->active = 0;
    live->scenes = set;
    return set;
}

void scene_set_free(SceneSet* set) {
    if (!set) return;
    for (int i = 0; i < set->count; i++) {
        Scene* p = set->slots[i].parked;
        if (!p) continue;
        scene_clear(p);
        free(p);
    }
    free(set->slots);
    free(set);
}

int scene_set_count(const Scene* live) { return live->scenes ? live->scenes->count : 1; }

const char* scene_set_active_name(const Scene* live) {
    const SceneSet* set = live->scenes;
    return set && set->active >= 0 && set->active < set->count ? set->slots[set->active].name : "Scene";
}

int scene_set_find(const SceneSet* set, const char* name) {
    for (int i = 0; set && name && i < set->count; i++)
        if (strcmp(set->slots[i].name, name) == 0) return i;
    return -1;
}

int scene_set_find_uid(const SceneSet* set, uint32_t uid) {
    for (int i = 0; set && uid && i < set->count; i++)
        if (set->slots[i].uid == uid) return i;
    return -1;
}

uint32_t scene_set_active_uid(const Scene* live) {
    const SceneSet* set = live->scenes;
    return set && set->active >= 0 && set->active < set->count ? set->slots[set->active].uid : 0;
}

int scene_set_owner(const SceneSet* set, int slot) {
    if (!set || slot < 0 || slot >= set->count) return -1;
    if (!set->slots[slot].share) return slot;
    int o = scene_set_find_uid(set, set->slots[slot].share);
    return o >= 0 ? o : slot;
}

bool scene_set_same_content(const SceneSet* set, int a, int b) {
    int oa = scene_set_owner(set, a), ob = scene_set_owner(set, b);
    return oa >= 0 && oa == ob;
}

const Scene* scene_set_content(const Scene* live, int slot) {
    const SceneSet* set = live->scenes;
    if (!set) return slot == 0 ? live : NULL;
    if (slot < 0 || slot >= set->count) return NULL;
    if (slot == set->active || scene_set_same_content(set, slot, set->active)) return live;
    int o = scene_set_owner(set, slot);
    return o >= 0 ? set->slots[o].parked : NULL;
}

void scene_set_unique_name(const SceneSet* set, const char* base, char* out) {
    char root[TL_SCENE_NAME_LEN];
    snprintf(root, sizeof root, "%s", base && base[0] ? base : "Scene");
    // "Scene.003" counts on from its own number, like Blender
    size_t n = strlen(root);
    if (n > 4 && root[n - 4] == '.' && root[n - 3] >= '0' && root[n - 3] <= '9' && root[n - 2] >= '0' && root[n - 2] <= '9' &&
        root[n - 1] >= '0' && root[n - 1] <= '9')
        root[n - 4] = '\0';
    if (scene_set_find(set, root) < 0) {
        snprintf(out, TL_SCENE_NAME_LEN, "%s", root);
        return;
    }
    for (int k = 1; k < 1000; k++) {
        char name[TL_SCENE_NAME_LEN + 8];
        snprintf(name, sizeof name, "%.*s.%03d", TL_SCENE_NAME_LEN - 5, root, k);
        if (scene_set_find(set, name) < 0) {
            snprintf(out, TL_SCENE_NAME_LEN, "%s", name);
            return;
        }
    }
    snprintf(out, TL_SCENE_NAME_LEN, "%s", root);
}

// --- Settings --------------------------------------------------------------------------------------------------------
// The fields a scene has of its own (a Linked Copy shares everything else). Keep scene_settings_copy and
// scene_settings_free in step.
#define SWAPF(a, b, f)                                                                                                 \
    do {                                                                                                               \
        unsigned char tmp_[sizeof((a)->f)];                                                                            \
        memcpy(tmp_, &(a)->f, sizeof tmp_);                                                                            \
        memcpy(&(a)->f, &(b)->f, sizeof tmp_);                                                                         \
        memcpy(&(b)->f, tmp_, sizeof tmp_);                                                                            \
    } while (0)

void scene_settings_swap(Scene* a, Scene* b) {
    if (a == b) return;
    SWAPF(a, b, render);
    SWAPF(a, b, frame_start);
    SWAPF(a, b, frame_end);
    SWAPF(a, b, frame_current);
    SWAPF(a, b, fps);
    SWAPF(a, b, use_preview);
    SWAPF(a, b, preview_start);
    SWAPF(a, b, preview_end);
    SWAPF(a, b, cursor);
    SWAPF(a, b, cursor_rot);
    SWAPF(a, b, world);
    SWAPF(a, b, view_layers);
    SWAPF(a, b, comp_tree);
    SWAPF(a, b, use_compositing);
    SWAPF(a, b, seq);
    SWAPF(a, b, use_sequencer);
    SWAPF(a, b, shots);
    SWAPF(a, b, takes);
    SWAPF(a, b, markers);
    SWAPF(a, b, marker_count);
    SWAPF(a, b, marker_cap);
    SWAPF(a, b, lock_markers);
    SWAPF(a, b, safe_areas);
    SWAPF(a, b, rain);
    SWAPF(a, b, embeds);
    SWAPF(a, b, embed_rt);
}

void scene_settings_free(Scene* s) {
    world_free(&s->world);
    free(s->view_layers);
    free(s->comp_tree);
    scene_sequencer_free(s);
    free(s->shots);
    free(s->takes);
    free(s->markers);
    scene_embed_runtime_free(s);
    free(s->embeds);
    Scene* d = malloc(sizeof *d);
    if (d) {
        scene_init_empty(d);
        scene_settings_swap(s, d); // s takes a new scene's settings; d the freed pointers' old values (dropped)
        free(d);
    } else {
        memset(&s->world, 0, sizeof s->world);
        s->view_layers = NULL;
        s->comp_tree = NULL;
        s->shots = NULL;
        s->takes = NULL;
        s->markers = NULL;
        s->marker_count = s->marker_cap = 0;
        s->embeds = NULL;
    }
}

bool scene_settings_copy(Scene* dst, const Scene* src) {
    if (dst == src) return true;
    scene_settings_free(dst);
    bool ok = true;
    dst->render = src->render;
    dst->frame_start = src->frame_start;
    dst->frame_end = src->frame_end;
    dst->frame_current = src->frame_current;
    dst->fps = src->fps;
    dst->use_preview = src->use_preview;
    dst->preview_start = src->preview_start;
    dst->preview_end = src->preview_end;
    dst->cursor = src->cursor;
    dst->cursor_rot = src->cursor_rot;
    dst->use_compositing = src->use_compositing;
    dst->use_sequencer = src->use_sequencer;
    dst->lock_markers = src->lock_markers;
    dst->safe_areas = src->safe_areas;
    memcpy(dst->camera, src->camera, sizeof dst->camera); // the scene camera (#166), by name
    dst->rain = src->rain;
    world_free(&dst->world);
    memset(&dst->world, 0, sizeof dst->world);
    if (!world_copy(&dst->world, &src->world)) ok = false;
    if (src->view_layers && (dst->view_layers = malloc(sizeof *dst->view_layers)) != NULL) *dst->view_layers = *src->view_layers;
    else if (src->view_layers) ok = false;
    if (src->comp_tree && (dst->comp_tree = malloc(sizeof *dst->comp_tree)) != NULL) *dst->comp_tree = *src->comp_tree;
    else if (src->comp_tree) ok = false;
    if (src->seq) {
        dst->seq = malloc(sizeof *dst->seq);
        if (!dst->seq || !seq_copy(dst->seq, src->seq)) {
            free(dst->seq);
            dst->seq = NULL;
            ok = false;
        }
    }
    if (src->shots && (dst->shots = malloc(sizeof *dst->shots)) != NULL) *dst->shots = *src->shots;
    else if (src->shots) ok = false;
    if (src->takes && (dst->takes = malloc(sizeof *dst->takes)) != NULL) *dst->takes = *src->takes;
    else if (src->takes) ok = false;
    if (src->marker_count > 0) {
        dst->markers = malloc(sizeof *dst->markers * (size_t)src->marker_count);
        if (dst->markers) {
            memcpy(dst->markers, src->markers, sizeof *dst->markers * (size_t)src->marker_count);
            dst->marker_count = dst->marker_cap = src->marker_count;
        } else ok = false;
    }
    if (src->embeds && (dst->embeds = malloc(sizeof *dst->embeds)) != NULL) *dst->embeds = *src->embeds;
    else if (src->embeds) ok = false;
    return ok;
}

void scene_runtime_drop(Scene* s) {
    // the data some of the callbacks free with the runtime stays: put aside, given back after
    struct DestructionData* d = s->destruction;
    struct FoliageData* fo = s->foliage;
    struct VolumeData* vol = s->volumes;
    int vcap = s->volume_cap;
    s->destruction = NULL;
    s->foliage = NULL;
    s->volumes = NULL;
    s->volume_cap = 0;
    sim_scene_freed(s); // the simulations (smoke, liquids, cloth, rigid bodies, grains, voxels...) and the bake queue
    rain_scene_freed(s);
    ocean_scene_freed(s);
    crowd_runtime_reset(s);
    geonodes_runtime_free(s);
    simtree_runtime_reset(s);
    s->destruction = d;
    s->foliage = fo;
    s->volumes = vol;
    s->volume_cap = vcap;
    // the runtime kept in the scene itself (it may point back at the scene's address): made again when used
    particles_runtime_free(s);
    animgraph_runtime_reset(s);
    rig_runtime_free(s);
    scene_eval_free(s);
    scene_embed_runtime_free(s);
    s->gpu_skinning = false; // a parked scene has no GPU: its deformations, when evaluated, on the CPU
}

void scene_strip_content(Scene* s) {
    Scene* e = malloc(sizeof *e);
    if (!e) return;
    scene_init_empty(e);
    scene_settings_swap(e, s); // e: s's settings; s: a new scene's settings with s's content
    SceneSet* set = s->scenes;
    s->scenes = NULL;
    scene_clear(s);
    s->scenes = set;
    scene_settings_swap(s, e); // back, over the empty content
    scene_clear(e);            // a new scene's settings (nothing owned)
    free(e);
    s->render.world_volume = -1; // its material went with the content
}

// --- Copies ----------------------------------------------------------------------------------------------------------

static void temp_path(char* out, size_t cap, const char* tag) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) {
        const char* t = getenv("TEMP");
        if (!t) t = getenv("TMPDIR");
        snprintf(dir, sizeof dir, "%s", t ? t : ".");
    }
    static int s_serial;
    snprintf(out, cap, "%s/scene_%s_%d_%d.tlend", dir, tag, (int)(tl_time_seconds() * 1000.0) & 0xffffff, ++s_serial);
}

static void remove_sidecars(const char* path) {
    tl_remove_file(path);
    char side[1200];
    snprintf(side, sizeof side, "%s.tlroto", path); // the masks' automatic mattes (mask_io.c)
    tl_remove_file(side);
    const char* dot = strrchr(path, '.');
    if (dot) { // the painted textures (texio.c: the extension replaced)
        snprintf(side, sizeof side, "%.*s.tltex", (int)(dot - path), path);
        tl_remove_file(side);
    }
}

bool scene_deep_copy(const Scene* src, Scene* dst, char* err, size_t err_cap) {
    char path[1200];
    temp_path(path, sizeof path, "copy");
    // the set is not copied: the copy is one scene
    Scene* s = (Scene*)src;
    SceneSet* set = s->scenes;
    s->scenes = NULL;
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(src, &v, path, err, err_cap);
    s->scenes = set;
    if (ok) ok = scene_load_file(dst, NULL, path, err, err_cap);
    else scene_init_empty(dst);
    remove_sidecars(path);
    if (ok) {
        scene_set_free(dst->scenes);
        dst->scenes = NULL;
    }
    return ok;
}

// --- Operations ------------------------------------------------------------------------------------------------------

int scene_set_new(Scene* live, int kind, const char* name) {
    SceneSet* set = scene_set_ensure(live);
    if (!set || set->count >= TL_MAX_SCENES || !set_grow(set)) return -1;
    Scene* p = malloc(sizeof *p);
    if (!p) return -1;
    int a = set->active;
    char err[256] = "";
    if (kind == SCENE_NEW_FULL) {
        if (!scene_deep_copy(live, p, err, sizeof err)) {
            scene_clear(p);
            free(p);
            return -1;
        }
        scene_runtime_drop(p);
    } else {
        scene_init_empty(p);
        scene_colls_ensure(p);
        if (kind == SCENE_NEW_SETTINGS || kind == SCENE_NEW_LINKED) {
            scene_settings_copy(p, live);
            if (kind == SCENE_NEW_SETTINGS) { // Copy Settings: no embeds, no markers (they name the objects)
                free(p->embeds);
                p->embeds = NULL;
                free(p->markers);
                p->markers = NULL;
                p->marker_count = p->marker_cap = 0;
            }
        } else { // New: Blender copies the render settings and the frame range
            p->render = live->render;
            p->render.world_volume = -1;
            p->frame_start = live->frame_start;
            p->frame_end = live->frame_end;
            p->frame_current = live->frame_start;
            p->fps = live->fps;
            world_ensure_tree(&p->world, &p->render);
        }
        if (kind != SCENE_NEW_LINKED) p->render.world_volume = -1;
    }
    SceneSlot* sl = &set->slots[set->count];
    memset(sl, 0, sizeof *sl);
    char base[TL_SCENE_NAME_LEN];
    snprintf(base, sizeof base, "%s", name && name[0] ? name : set->slots[a].name);
    scene_set_unique_name(set, base, sl->name);
    sl->uid = set->next_uid++;
    sl->parked = p;
    if (kind == SCENE_NEW_LINKED) {
        int o = scene_set_owner(set, a);
        sl->share = set->slots[o].uid;
    }
    return set->count++;
}

void scene_set_rename(Scene* live, int slot, const char* name) {
    SceneSet* set = scene_set_ensure(live);
    if (!set || slot < 0 || slot >= set->count || !name || !name[0]) return;
    if (strcmp(set->slots[slot].name, name) == 0) return;
    char old[TL_SCENE_NAME_LEN];
    snprintf(old, sizeof old, "%s", set->slots[slot].name);
    set->slots[slot].name[0] = '\0'; // its own name doesn't count as taken
    scene_set_unique_name(set, name, set->slots[slot].name);
    (void)old;
}

bool scene_set_remove(Scene* live, int slot) {
    SceneSet* set = live->scenes;
    if (!set || slot < 0 || slot >= set->count || slot == set->active || set->count <= 1) return false;
    SceneSlot* sl = &set->slots[slot];
    uint32_t uid = sl->uid;
    if (!sl->share) { // its Linked Copies: the first one takes the content (it becomes an owner)
        int heir = -1;
        for (int i = 0; i < set->count; i++)
            if (i != slot && set->slots[i].share == uid) {
                heir = i;
                break;
            }
        if (heir >= 0) {
            SceneSlot* h = &set->slots[heir];
            if (heir == set->active) { // the content is live: the removed scene had only its settings
                scene_clear(sl->parked);
                free(sl->parked);
            } else { // the content moves to the heir with the heir's settings; the removed settings go
                Scene* content = sl->parked;
                Scene* hs = h->parked;
                scene_settings_swap(content, hs); // content: the heir's settings; hs: the removed ones
                h->parked = content;
                scene_clear(hs);
                free(hs);
            }
            sl->parked = NULL;
            h->share = 0;
            for (int i = 0; i < set->count; i++)
                if (set->slots[i].share == uid) set->slots[i].share = h->uid;
        }
    }
    if (sl->parked) {
        scene_clear(sl->parked);
        free(sl->parked);
    }
    memmove(&set->slots[slot], &set->slots[slot + 1], sizeof *set->slots * (size_t)(set->count - slot - 1));
    set->count--;
    if (set->active > slot) set->active--;
    // embeds of the removed scene (in the live one and the parked ones) stay, showing nothing until removed
    return true;
}

bool scene_set_switch(Scene* live, int b) {
    SceneSet* set = live->scenes;
    if (!set || b < 0 || b >= set->count || b == set->active) return false;
    double t0 = tl_time_seconds();
    int a = set->active;
    scene_embed_runtime_free(live);
    if (scene_set_same_content(set, a, b)) { // a Linked Copy: only the settings move
        Scene* pb = set->slots[b].parked;
        if (!pb) return false;
        scene_settings_swap(live, pb);
        set->slots[a].parked = pb;
        set->slots[b].parked = NULL;
        set->switch_objects_in = set->switch_meshes_in = 0;
    } else {
        int oa = scene_set_owner(set, a), ob = scene_set_owner(set, b);
        Scene* in = set->slots[ob].parked;
        Scene* park = malloc(sizeof *park);
        if (!park || !in || (ob != b && !set->slots[b].parked) || (oa != a && !set->slots[oa].parked)) {
            free(park);
            return false;
        }
        scene_runtime_drop(live);
        live->scenes = NULL;
        if (oa == a) {
            *park = *live;
            set->slots[a].parked = park;
        } else { // a is a Linked Copy: its settings to its slot, the content (with the owner's settings) to the owner
            Scene* po = set->slots[oa].parked;
            scene_settings_swap(live, po);
            *park = *live;
            set->slots[oa].parked = park;
            set->slots[a].parked = po;
        }
        scene_runtime_drop(in); // what an embed evaluated at its parked address
        *live = *in;
        free(in);
        set->slots[ob].parked = NULL;
        if (ob != b) { // b is a Linked Copy of a parked scene: its settings over the owner's content
            Scene* pb = set->slots[b].parked;
            scene_settings_swap(live, pb);
            set->slots[ob].parked = pb;
            set->slots[b].parked = NULL;
        }
        live->scenes = set;
        set->switch_objects_in = live->object_count;
        int nm = 0;
        for (int i = 0; i < live->mesh_cap; i++) nm += live->meshes[i].used;
        set->switch_meshes_in = nm;
    }
    set->active = b;
    set->slots[b].switches++;
    set->switch_ms = (tl_time_seconds() - t0) * 1000.0;
    return true;
}

void scene_set_move(Scene* live, int from, int to) {
    SceneSet* set = live->scenes;
    if (!set || from < 0 || from >= set->count || to < 0 || to >= set->count || from == to) return;
    SceneSlot t = set->slots[from];
    if (from < to) memmove(&set->slots[from], &set->slots[from + 1], sizeof t * (size_t)(to - from));
    else memmove(&set->slots[to + 1], &set->slots[to], sizeof t * (size_t)(from - to));
    set->slots[to] = t;
    if (set->active == from) set->active = to;
    else if (from < set->active && to >= set->active) set->active--;
    else if (from > set->active && to <= set->active) set->active++;
}

int scene_set_adopt(Scene* live, Scene* other, const char* other_name) {
    SceneSet* set = scene_set_ensure(live);
    SceneSet* os = other->scenes;
    other->scenes = NULL;
    int n = os ? os->count : 1;
    uint32_t old_uid[TL_MAX_SCENES], new_uid[TL_MAX_SCENES];
    int slot_of[TL_MAX_SCENES];
    int added = 0;
    for (int i = 0; i < n && i < TL_MAX_SCENES; i++) {
        bool is_live = !os || i == os->active;
        Scene* p = is_live ? other : os->slots[i].parked;
        slot_of[i] = -1;
        old_uid[i] = os ? os->slots[i].uid : 0;
        if (!set || set->count >= TL_MAX_SCENES || !set_grow(set) || !p) {
            if (p) {
                scene_clear(p);
                free(p);
            }
            continue;
        }
        if (is_live) scene_runtime_drop(p);
        SceneSlot* sl = &set->slots[set->count];
        memset(sl, 0, sizeof *sl);
        scene_set_unique_name(set, os ? os->slots[i].name : (other_name && other_name[0] ? other_name : "Scene"), sl->name);
        sl->uid = set->next_uid++;
        sl->parked = p;
        new_uid[i] = sl->uid;
        slot_of[i] = set->count++;
        added++;
    }
    for (int i = 0; os && i < n && i < TL_MAX_SCENES; i++) { // Linked Copies and embeds: the new uids
        if (slot_of[i] < 0) continue;
        SceneSlot* sl = &set->slots[slot_of[i]];
        uint32_t share = os->slots[i].share;
        for (int k = 0; share && k < n; k++)
            if (old_uid[k] == share && slot_of[k] >= 0) sl->share = new_uid[k];
        SceneEmbeds* l = sl->parked ? sl->parked->embeds : NULL;
        for (int e = 0; l && e < l->count; e++)
            for (int k = 0; k < n; k++)
                if (old_uid[k] == l->items[e].scene_uid && slot_of[k] >= 0) {
                    l->items[e].scene_uid = new_uid[k];
                    break;
                }
    }
    // the other file's live scene was a Linked Copy: its data came with it, so it becomes the owner of its group
    int li = os ? os->active : 0;
    if (os && li >= 0 && li < n && slot_of[li] >= 0 && set->slots[slot_of[li]].share) {
        uint32_t old_owner = set->slots[slot_of[li]].share, me = set->slots[slot_of[li]].uid;
        for (int k = 0; k < set->count; k++)
            if (set->slots[k].share == old_owner || set->slots[k].uid == old_owner) set->slots[k].share = me;
        set->slots[slot_of[li]].share = 0;
    }
    if (os) {
        free(os->slots);
        free(os);
    }
    return added;
}
