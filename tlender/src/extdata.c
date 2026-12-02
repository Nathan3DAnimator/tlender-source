#include "extdata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comp_nodes.h"
#include "curve.h"
#include "i18n.h"
#include "image.h"
#include "imagelib.h"
#include "io_common.h"
#include "material.h"
#include "movieclip.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "scene_set.h"
#include "sequencer.h"
#include "shgroup.h"
#include "text3d.h"
#include "video_in.h"
#include "volume_object.h"

// --- Kinds ------------------------------------------------------------------------------------------------------------

static const char* ext_of(const char* p) {
    const char* dot = NULL;
    for (const char* c = p; *c; c++) {
        if (*c == '.') dot = c;
        if (*c == '/' || *c == '\\') dot = NULL;
    }
    return dot ? dot + 1 : "";
}

static bool ext_in(const char* e, const char* const* list) {
    for (int i = 0; list[i]; i++) {
        const char *a = e, *b = list[i];
        while (*a && *b && (*a | 32) == *b) a++, b++;
        if (!*a && !*b) return true;
    }
    return false;
}

static const char* const k_video[] = { "mp4", "mov", "mkv", "avi", "webm", "m4v", "wmv", "mpg", "mpeg", "mts", "m2ts", NULL };
static const char* const k_sound[] = { "wav", "mp3", "ogg", "flac", "m4a", "aac", "aif", "aiff", "opus", "wma", NULL };
static const char* const k_font[] = { "ttf", "otf", "ttc", NULL };
static const char* const k_volume[] = { "vdb", "nvdb", NULL };
static const char* const k_cache[] = { "abc", "usd", "usda", "usdc", "usdz", NULL };

ExtKind extdata_kind_of_path(const char* path, ExtKind fallback) {
    const char* e = ext_of(path ? path : "");
    if (ext_in(e, k_video)) return EXT_VIDEO;
    if (ext_in(e, k_sound)) return EXT_SOUND;
    if (ext_in(e, k_font)) return EXT_FONT;
    if (ext_in(e, k_volume)) return EXT_VOLUME;
    if (ext_in(e, k_cache)) return EXT_CACHE;
    return fallback;
}

const char* extdata_kind_name(ExtKind k) {
    switch (k) {
    case EXT_IMAGE: return N_("Imagem");
    case EXT_VIDEO: return N_("Vídeo");
    case EXT_SOUND: return N_("Som");
    case EXT_VOLUME: return N_("Volume");
    case EXT_CACHE: return N_("Cache");
    case EXT_CLIP: return N_("Clipe");
    case EXT_FONT: return N_("Fonte");
    default: return "";
    }
}

const char* extdata_local_folder(ExtKind k) {
    switch (k) {
    case EXT_VIDEO: return "videos";
    case EXT_SOUND: return "sounds";
    case EXT_VOLUME: return "volumes";
    case EXT_CACHE: return "caches";
    case EXT_CLIP: return "clips";
    case EXT_FONT: return "fonts";
    default: return "textures";
    }
}

const char* extdata_unpack_mode_name(UnpackMode m) {
    switch (m) {
    case UNPACK_USE_LOCAL: return N_("Usar os arquivos da pasta do arquivo (criar quando faltar)");
    case UNPACK_WRITE_LOCAL: return N_("Gravar os arquivos na pasta do arquivo (substituir)");
    case UNPACK_USE_ORIGINAL: return N_("Usar os arquivos no local original (criar quando faltar)");
    case UNPACK_WRITE_ORIGINAL: return N_("Gravar os arquivos no local original (substituir)");
    case UNPACK_REMOVE: return N_("Descartar as cópias empacotadas");
    default: return "";
    }
}

bool extdata_file_present(const char* path) {
    if (!path || !path[0]) return false;
    if (packfile_is_packed(path)) return true;
    uint64_t size = 0;
    bool dir = false;
    return tl_file_stat(path, &size, NULL, &dir) && !dir;
}

// --- The walk ---------------------------------------------------------------------------------------------------------

typedef struct Walk {
    ExtFn fn;
    void* user;
} Walk;

static void visit(Walk* w, char* path, size_t cap, ExtKind kind, bool sequence, const SceneImage* tiled) {
    if (!path || !path[0] || image_is_generated(path)) return;
    ExtRef r = { path, cap, kind, sequence, tiled != NULL, tiled };
    w->fn(w->user, &r);
}

static NodeTree* tree_at(Scene* s, int i) {
    if (i > s->material_count) return shgroup_at(s, i - s->material_count - 1)->tree; // the shader node groups'
    return i < 0 ? s->comp_tree : i < s->material_count ? s->materials[i].tree : s->world.tree;
}

static void walk_scene(Scene* s, Walk* w, int depth) {
    // The image list first: its kinds (movie, sequence, UDIM) are known there
    for (int i = 0; i < s->image_count; i++) {
        SceneImage* im = &s->images[i];
        if (im->source == IMAGE_SOURCE_GENERATED) continue;
        bool tiled = imagelib_is_tiled(im);
        ExtKind k = im->source == IMAGE_SOURCE_MOVIE ? EXT_VIDEO : extdata_kind_of_path(im->path, EXT_IMAGE);
        visit(w, im->path, sizeof im->path, k, im->source == IMAGE_SOURCE_SEQUENCE, tiled ? im : NULL);
    }
    // The nodes that read a file (Image / Environment Texture, the compositor's Image)
    for (int mi = -1; mi <= s->material_count + shgroup_count(s); mi++) {
        NodeTree* t = tree_at(s, mi);
        for (int ni = 0; t && ni < t->node_count; ni++) {
            Node* n = &t->nodes[ni];
            if (!node_type_uses_image(n->type) && n->type != CMP_NODE_IMAGE) continue;
            int li = n->image[0] ? imagelib_find(s, n->image) : -1;
            const SceneImage* im = li >= 0 ? &s->images[li] : NULL;
            if (im && im->source == IMAGE_SOURCE_GENERATED) continue;
            ExtKind k = im && im->source == IMAGE_SOURCE_MOVIE ? EXT_VIDEO : extdata_kind_of_path(n->image, EXT_IMAGE);
            visit(w, n->image, sizeof n->image, k, im && im->source == IMAGE_SOURCE_SEQUENCE,
                  im && imagelib_is_tiled(im) ? im : NULL);
        }
    }
    // The objects: reference images, Alembic caches
    for (int o = 0; o < s->object_count; o++) {
        Object* ob = &s->objects[o];
        for (int k = 0; k < scene_ref_slots(ob); k++) {
            RefImage* r = &ob->ref[k];
            if (!r->path[0]) continue;
            int li = imagelib_find(s, r->path);
            const SceneImage* im = li >= 0 ? &s->images[li] : NULL;
            if (im && im->source == IMAGE_SOURCE_GENERATED) continue;
            ExtKind kind = im && im->source == IMAGE_SOURCE_MOVIE ? EXT_VIDEO : extdata_kind_of_path(r->path, EXT_IMAGE);
            visit(w, r->path, sizeof r->path, kind, im && im->source == IMAGE_SOURCE_SEQUENCE,
                  im && imagelib_is_tiled(im) ? im : NULL);
        }
        if (ob->cache_modifier) visit(w, ob->cache_path, sizeof ob->cache_path, EXT_CACHE, false, NULL);
    }
    // Volume objects (files; a simulation domain has none), 3D texts' fonts
    for (int i = 0; s->volumes && i < s->volume_cap; i++) {
        VolumeData* v = &s->volumes[i];
        if (v->used && v->source == VOL_SOURCE_FILE) visit(w, v->path, sizeof v->path, EXT_VOLUME, v->sequence, NULL);
    }
    for (int i = 0; s->curves && i < s->curve_cap; i++) {
        Curve* c = &s->curves[i];
        if (c->used && c->text && c->text->font[0]) visit(w, c->text->font, sizeof c->text->font, EXT_FONT, false, NULL);
    }
    // The video editor: sounds and the picture strips' files
    if (s->seq) {
        Sequencer* q = s->seq;
        for (int i = 0; i < q->sound_count; i++) visit(w, q->sounds[i].path, sizeof q->sounds[i].path, EXT_SOUND, false, NULL);
        for (int i = 0; i < q->strip_count; i++) {
            SeqStrip* st = &q->strips[i];
            if (!seq_type_is_visual(st->type) || !st->vis.path[0]) continue;
            ExtKind k = st->vis.media_kind == VIDEO_MOVIE ? EXT_VIDEO : extdata_kind_of_path(st->vis.path, EXT_IMAGE);
            visit(w, st->vis.path, sizeof st->vis.path, k, st->vis.media_kind == VIDEO_SEQUENCE, NULL);
        }
    }
    // Movie clips of the tracking
    if (s->tracking)
        for (int i = 0; i < s->tracking->clip_count; i++) {
            MovieClip* c = &s->tracking->clips[i];
            visit(w, c->path, sizeof c->path, EXT_CLIP, c->source == VIDEO_SEQUENCE, NULL);
        }
    // The other scenes of the file
    if (depth == 0 && s->scenes)
        for (int i = 0; i < s->scenes->count; i++) {
            Scene* p = s->scenes->slots[i].parked;
            if (p && i != s->scenes->active) walk_scene(p, w, 1);
        }
}

void extdata_foreach(Scene* s, ExtFn fn, void* user) {
    if (!s || !fn) return;
    Walk w = { fn, user };
    walk_scene(s, &w, 0);
}

// --- The list ---------------------------------------------------------------------------------------------------------

static ExtFile* list_add(ExtList* l, const char* path, const char* pattern, const ExtRef* r) {
    for (int i = 0; i < l->count; i++)
        if (packfile_same_path(l->files[i].path, path)) {
            l->files[i].users++;
            if (l->files[i].kind == EXT_IMAGE && r->kind != EXT_IMAGE) l->files[i].kind = r->kind;
            return &l->files[i];
        }
    if (l->count == l->cap) {
        int nc = l->cap ? l->cap * 2 : 32;
        ExtFile* nf = realloc(l->files, sizeof *nf * (size_t)nc);
        if (!nf) return NULL;
        l->files = nf;
        l->cap = nc;
    }
    ExtFile* f = &l->files[l->count++];
    memset(f, 0, sizeof *f);
    snprintf(f->path, sizeof f->path, "%s", path);
    snprintf(f->pattern, sizeof f->pattern, "%s", pattern);
    f->kind = r->kind;
    f->users = 1;
    f->sequence = r->sequence;
    f->tiled = r->tiled;
    f->packed = packfile_is_packed(path);
    f->present = f->packed || extdata_file_present(path);
    return f;
}

static void list_visit(void* user, ExtRef* r) {
    ExtList* l = user;
    if (r->tiled && r->image) { // every tile file of the pattern
        const SceneImage* im = r->image;
        for (int t = 0; t < im->tile_count; t++) {
            if (im->tiles[t].generated) continue;
            char tp[PACKFILE_PATH_LEN];
            imagelib_tile_source(im, &im->tiles[t], tp, sizeof tp);
            if (tp[0] && !image_is_generated(tp)) list_add(l, tp, r->path, r);
        }
        return;
    }
    list_add(l, r->path, r->path, r);
}

void extdata_list(Scene* s, ExtList* out) {
    out->count = out->missing = out->packed = 0;
    extdata_foreach(s, list_visit, out);
    for (int i = 0; i < out->count; i++) {
        out->missing += !out->files[i].present;
        out->packed += out->files[i].packed;
    }
}

void extdata_list_free(ExtList* l) {
    free(l->files);
    memset(l, 0, sizeof *l);
}

bool extdata_packable(const ExtFile* f) { return f && !f->sequence && f->kind != EXT_CACHE; }

// --- Rename / rebase --------------------------------------------------------------------------------------------------

typedef struct Ren {
    const char *old, *neu;
    const char *old_dir, *new_dir;
    int changed;
} Ren;

static void ren_visit(void* user, ExtRef* r) {
    Ren* x = user;
    if (x->old) {
        if (!packfile_same_path(r->path, x->old) || strlen(x->neu) >= r->cap) return;
        snprintf(r->path, r->cap, "%s", x->neu);
        x->changed++;
        return;
    }
    const char* rest = io_path_under(x->old_dir, r->path);
    if (!rest) return;
    char buf[PACKFILE_PATH_LEN];
    int n = snprintf(buf, sizeof buf, "%s/%s", x->new_dir, rest);
    if (n <= 0 || (size_t)n >= r->cap) return;
    snprintf(r->path, r->cap, "%s", buf);
    x->changed++;
}

int extdata_rename(Scene* s, const char* old_path, const char* new_path) {
    if (!old_path || !old_path[0] || !new_path || packfile_same_path(old_path, new_path)) return 0;
    char o[PACKFILE_PATH_LEN], n[PACKFILE_PATH_LEN]; // copies: old_path may be one of the scene's own buffers
    snprintf(o, sizeof o, "%s", old_path);
    snprintf(n, sizeof n, "%s", new_path);
    Ren x = { o, n, NULL, NULL, 0 };
    extdata_foreach(s, ren_visit, &x);
    packfile_rename(o, n);
    if (x.changed) image_cache_reload(n);
    return x.changed;
}

int extdata_rebase(Scene* s, const char* old_dir, const char* new_dir) {
    if (!old_dir || !old_dir[0] || !new_dir || !new_dir[0]) return 0;
    char o[PACKFILE_PATH_LEN], n[PACKFILE_PATH_LEN];
    snprintf(o, sizeof o, "%s", old_dir);
    snprintf(n, sizeof n, "%s", new_dir);
    size_t nl = strlen(n);
    while (nl > 1 && (n[nl - 1] == '/' || n[nl - 1] == '\\')) n[--nl] = '\0';
    Ren x = { NULL, NULL, o, n, 0 };
    extdata_foreach(s, ren_visit, &x);
    return x.changed;
}

typedef struct Under {
    const char* dir;
    int n;
} Under;

static void under_visit(void* user, ExtRef* r) {
    Under* u = user;
    if (io_path_under(u->dir, r->path)) u->n++;
}

int extdata_count_under(Scene* s, const char* tlend_path) {
    char dir[1024];
    if (!tlend_path || !tlend_path[0]) return 0;
    io_dirname(tlend_path, dir, sizeof dir);
    Under u = { dir, 0 };
    extdata_foreach(s, under_visit, &u);
    return u.n;
}

// --- Pack -------------------------------------------------------------------------------------------------------------

int extdata_pack_all(Scene* s, int* failed) {
    ExtList l = { 0 };
    extdata_list(s, &l);
    int packed = 0, bad = 0;
    for (int i = 0; i < l.count; i++) {
        ExtFile* f = &l.files[i];
        if (!extdata_packable(f) || f->packed) continue;
        if (!f->present) {
            bad++;
            continue;
        }
        char err[64];
        if (packfile_add(f->path, err, sizeof err)) packed++;
        else bad++;
    }
    extdata_list_free(&l);
    if (failed) *failed = bad;
    return packed;
}

bool extdata_pack_one(Scene* s, const char* path) {
    ExtList l = { 0 };
    extdata_list(s, &l);
    const ExtFile* me = NULL;
    for (int i = 0; i < l.count && !me; i++)
        if (packfile_same_path(l.files[i].path, path) || packfile_same_path(l.files[i].pattern, path)) me = &l.files[i];
    bool ok = false;
    for (int i = 0; me && i < l.count; i++) {
        const ExtFile* f = &l.files[i];
        bool take = me->tiled ? f->tiled && packfile_same_path(f->pattern, me->pattern) : f == me; // a tile: its pattern's all
        if (!take || !extdata_packable(f) || !f->present) continue;
        char err[64];
        if (packfile_add(f->path, err, sizeof err)) ok = true;
    }
    extdata_list_free(&l);
    return ok;
}

// --- Unpack -----------------------------------------------------------------------------------------------------------

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static bool write_copy(const PackedInfo* pi, const char* dst) {
    char dir[PACKFILE_PATH_LEN];
    io_dirname(dst, dir, sizeof dir);
    if (dir[0] && strcmp(dir, ".") != 0) tl_make_dirs(dir);
    FILE* in = tl_fopen(pi->cache, "rb");
    if (!in) return false;
    bool ok = packfile_write_from(in, pi->size, dst);
    fclose(in);
    return ok;
}

// The new path of a packed file for a mode ("" = stays).
static void unpack_target(const char* path, ExtKind kind, UnpackMode mode, const char* tlend_path, char* out, size_t cap) {
    out[0] = '\0';
    if ((mode == UNPACK_USE_LOCAL || mode == UNPACK_WRITE_LOCAL) && tlend_path && tlend_path[0]) {
        char dir[PACKFILE_PATH_LEN];
        io_dirname(tlend_path, dir, sizeof dir);
#ifdef _WIN32
        snprintf(out, cap, "%s\\%s\\%s", dir, extdata_local_folder(kind), base_name(path));
#else
        snprintf(out, cap, "%s/%s/%s", dir, extdata_local_folder(kind), base_name(path));
#endif
    }
}

// A path that is no file anywhere (packfile.h, PACKFILE_VIRTUAL_PREFIX): its packed copy is the only one, so only a mode
// that writes it to a file of its own may drop it ("Remove" and the original location would lose the picture).
static bool only_packed(const char* path) {
    return strncmp(path, PACKFILE_VIRTUAL_PREFIX, sizeof PACKFILE_VIRTUAL_PREFIX - 1) == 0;
}

static bool writes_beside(UnpackMode mode, const char* tlend_path) {
    return (mode == UNPACK_USE_LOCAL || mode == UNPACK_WRITE_LOCAL) && tlend_path && tlend_path[0];
}

// The names of these repeat ("Rotulo.png" twice): "<name>_<hash>.<ext>", so one never stands for another. False when the
// result doesn't fit a scene's image path.
static bool add_hash_to_name(char* path, size_t cap, uint64_t hash) {
    char ext[16] = "";
    char* dot = strrchr(path, '.');
    if (dot && !strchr(dot, '/') && !strchr(dot, '\\') && strlen(dot) < sizeof ext) {
        snprintf(ext, sizeof ext, "%s", dot);
        *dot = '\0';
    }
    size_t at = strlen(path);
    int n = snprintf(path + at, cap - at, "_%016llx%s", (unsigned long long)hash, ext);
    return n > 0 && (size_t)n < cap - at && strlen(path) < TL_IMAGE_PATH_LEN;
}

static bool unpack_file(Scene* s, const ExtFile* f, UnpackMode mode, const char* tlend_path, char* new_pattern, size_t npc,
                        char* err, size_t cap) {
    PackedInfo pi;
    if (!packfile_find(f->path, &pi)) return true; // not packed: nothing to do
    bool only = only_packed(f->path);
    if (only && !writes_beside(mode, tlend_path)) {
        if (err) snprintf(err, cap, "%s", N_("Esta imagem só existe dentro do .tlend: a cópia empacotada foi mantida."));
        return false;
    }
    if (mode == UNPACK_REMOVE) {
        packfile_remove(f->path);
        image_cache_reload(f->path);
        return true;
    }
    char target[PACKFILE_PATH_LEN];
    unpack_target(f->path, f->kind, mode, tlend_path, target, sizeof target);
    if (only && !add_hash_to_name(target, sizeof target, pi.hash)) {
        if (err) snprintf(err, cap, "%s", N_("Não foi possível gravar o arquivo."));
        return false;
    }
    const char* dst = target[0] ? target : f->path;
    bool overwrite = mode == UNPACK_WRITE_LOCAL || mode == UNPACK_WRITE_ORIGINAL;
    uint64_t have = 0;
    bool is_dir = false, exists = tl_file_stat(dst, &have, NULL, &is_dir) && !is_dir;
    if ((overwrite || !exists) && !write_copy(&pi, dst)) {
        if (err) snprintf(err, cap, "%s", N_("Não foi possível gravar o arquivo."));
        return false;
    }
    packfile_remove(f->path);
    if (target[0]) {
        if (f->tiled) { // the pattern moves to the folder of its tiles
            char dir[PACKFILE_PATH_LEN];
            io_dirname(target, dir, sizeof dir);
#ifdef _WIN32
            snprintf(new_pattern, npc, "%s\\%s", dir, base_name(f->pattern));
#else
            snprintf(new_pattern, npc, "%s/%s", dir, base_name(f->pattern));
#endif
        } else {
            extdata_rename(s, f->path, target);
        }
    }
    image_cache_reload(target[0] ? target : f->path);
    return true;
}

bool extdata_unpack_one(Scene* s, const char* path, UnpackMode mode, const char* tlend_path, char* err, size_t cap) {
    if (err && cap) err[0] = '\0';
    ExtList l = { 0 };
    extdata_list(s, &l);
    bool ok = true;
    const ExtFile* me = NULL;
    for (int i = 0; i < l.count; i++)
        if (packfile_same_path(l.files[i].path, path) || packfile_same_path(l.files[i].pattern, path)) me = &l.files[i];
    if (me) {
        char pattern[PACKFILE_PATH_LEN], new_pattern[PACKFILE_PATH_LEN] = "";
        snprintf(pattern, sizeof pattern, "%s", me->pattern);
        bool tiled = me->tiled;
        for (int i = 0; i < l.count; i++) {
            const ExtFile* f = &l.files[i];
            bool take = tiled ? f->tiled && packfile_same_path(f->pattern, pattern) : f == me;
            if (take && !unpack_file(s, f, mode, tlend_path, new_pattern, sizeof new_pattern, err, cap)) ok = false;
        }
        if (tiled && new_pattern[0]) extdata_rename(s, pattern, new_pattern);
    }
    extdata_list_free(&l);
    return ok;
}

int extdata_unpack_all(Scene* s, UnpackMode mode, const char* tlend_path, int* failed) {
    ExtList l = { 0 };
    extdata_list(s, &l);
    int done = 0, bad = 0;
    // one pattern at a time (its tiles together), then the plain files
    for (int i = 0; i < l.count; i++) {
        ExtFile* f = &l.files[i];
        if (!f->packed) continue;
        if (only_packed(f->path) && !writes_beside(mode, tlend_path)) continue; // kept: neither done nor failed
        char err[128];
        if (extdata_unpack_one(s, f->tiled ? f->pattern : f->path, mode, tlend_path, err, sizeof err)) done++;
        else bad++;
        // what moved is not in this list any more: the remaining entries keep their paths (packfile_find decides)
        for (int j = i + 1; j < l.count; j++)
            if (l.files[j].tiled && f->tiled && packfile_same_path(l.files[j].pattern, f->pattern)) l.files[j].packed = false;
    }
    extdata_list_free(&l);
    if (failed) *failed = bad;
    return done;
}
