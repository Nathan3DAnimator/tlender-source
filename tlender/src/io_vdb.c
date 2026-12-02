// OpenVDB import / export and flipbooks (io_vdb.h).
#include "io_vdb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "smoke_gpu.h"
#include "smoke_sim.h"
#include "vdb.h"
#include "nanovdb.h"
#include "flipbook.h"
#include "volume_object.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

bool vdb_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    VdbInfo info;
    char e[256] = "";
    if (flipbook_path(path)) { // S12: a flipbook (an atlas or its .json) becomes a plane playing its frames
        bool ok = flipbook_import(s, path, rep, err, err_cap);
        if (ok && opt && !opt->select_imported) s->objects[s->object_count - 1].selected = false;
        rep->seconds = tl_time_seconds() - t0;
        return ok;
    }
    if (!vdb_probe(path, &info, e, sizeof e)) {
        set_err(err, err_cap, e[0] ? TR(e) : TR("Não é um arquivo OpenVDB."));
        return false;
    }
    int o = scene_add_volume_object(s, VOL_SOURCE_FILE, path, s->cursor, v3(1, 1, 1));
    if (o < 0) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    Object* ob = &s->objects[o];
    if (opt && opt->scale > 0.0f && opt->scale != 1.0f) ob->scale = v3(opt->scale, opt->scale, opt->scale);
    if (opt && !opt->select_imported) ob->selected = false;
    rep->objects = 1;
    const VolumeData* v = object_volume_c(s, ob);
    if (v && v->sequence) {
        rep->frames = v->frame_duration;
        // the scene plays the sequence (Blender's import sets the frame range of a sequence too)
        if (v->frame_duration > 1) {
            s->frame_start = v->frame_start;
            s->frame_end = v->frame_start + v->frame_duration - 1;
        }
    }
    scene_evaluate(s, -1);
    if (!volume_object_grids(s, o)) io_report_warn(rep, "%s", TR("O arquivo não tem grades que o Tlender leia."));
    rep->seconds = tl_time_seconds() - t0;
    return true;
}

// The scene at a frame with every simulation caught up (what the timeline shows there).
static void goto_frame(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    sim_catch_up(s, frame);
    scene_evaluate(s, -1);
}

// A volume object's current grids in world space (a domain: the smoke; a file: its grids by the object's matrix).
// S40: the volume's grids of this frame as NanoVDB (a simulated one through a VDB of the frame next to it).
static bool write_object_nano(Scene* s, int o, const char* path, char* err, size_t cap) {
    const VolumeData* v = object_volume_c(s, &s->objects[o]);
    if (!v) return false;
    VolumeGridSet w;
    memset(&w, 0, sizeof w);
    bool ok;
    if (v->source == VOL_SOURCE_SIM) {
        char tmp[1100];
        snprintf(tmp, sizeof tmp, "%s.tmp.vdb", path);
        ok = smoke_sim_export_vdb(s, o, tmp, false, err, (int)cap) && vdb_read(tmp, &w, NULL, 0, err, (int)cap);
        tl_remove_file(tmp);
    } else {
        const VolumeGridSet* set = volume_object_grids(s, o);
        if (!set) {
            set_err(err, cap, TR("Nada para exportar neste quadro"));
            return false;
        }
        w.grids = calloc((size_t)set->count + 1, sizeof *w.grids);
        ok = w.grids != NULL;
        w.cap = set->count;
        mat4 m = object_matrix(&s->objects[o]);
        for (int i = 0; ok && i < set->count; i++) {
            ok = volume_grid_copy(&w.grids[i], &set->grids[i]);
            if (ok) {
                w.grids[i].xform = mat4_mul(m, set->grids[i].xform);
                w.count++;
            }
        }
    }
    ok = ok && nanovdb_write(path, &w, err, (int)cap);
    volume_set_free(&w);
    return ok;
}

static bool write_object(Scene* s, int o, const char* path, bool half, char* err, size_t cap) {
    const VolumeData* v = object_volume_c(s, &s->objects[o]);
    if (!v) return false;
    if (v->source == VOL_SOURCE_SIM) return smoke_sim_export_vdb(s, o, path, half, err, (int)cap);
    const VolumeGridSet* set = volume_object_grids(s, o);
    if (!set) {
        set_err(err, cap, TR("Nada para exportar neste quadro"));
        return false;
    }
    VolumeGridSet w;
    memset(&w, 0, sizeof w);
    w.grids = calloc((size_t)set->count, sizeof *w.grids);
    if (!w.grids) return false;
    w.cap = set->count;
    mat4 m = object_matrix(&s->objects[o]);
    bool ok = true;
    for (int i = 0; ok && i < set->count; i++) {
        ok = volume_grid_copy(&w.grids[i], &set->grids[i]);
        if (ok) {
            w.grids[i].xform = mat4_mul(m, set->grids[i].xform);
            w.count++;
        }
    }
    VdbWriteOptions wo = { half, true };
    ok = ok && vdb_write(path, &w, &wo, err, (int)cap);
    volume_set_free(&w);
    return ok;
}

// path_0001.vdb (or path_<object>_0001.vdb with several objects)
static void frame_path(const char* path, const char* object, int frame, char* out, size_t cap) {
    char base[1024];
    snprintf(base, sizeof base, "%s", path);
    char* dot = strrchr(base, '.');
    char* sep = strrchr(base, '/');
    char* bs = strrchr(base, '\\');
    if (bs > sep) sep = bs;
    char ext[32] = "";
    if (dot && (!sep || dot > sep)) {
        snprintf(ext, sizeof ext, "%s", dot);
        *dot = 0;
    }
    if (object) snprintf(out, cap, "%s_%s_%04d%s", base, object, frame, ext);
    else snprintf(out, cap, "%s_%04d%s", base, frame, ext);
}

static int collect_volumes(const Scene* s, const IoExportOptions* opt, int* list, int cap) {
    int n = 0;
    for (int i = 0; i < s->object_count && n < cap; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_VOLUME) continue;
        if (opt->selected_only && !o->selected) continue;
        if (opt->visible_only && !o->visible) continue;
        list[n++] = i;
    }
    return n;
}

// --- Flipbook: the frames ray marched from the front (the object's -Y), as EmberGen's flipbook atlases (flipbook.c) ---

uint8_t* vdb_flipbook(Scene* s, int object, int start, int end, int step, int tile, int* cols, int* w, int* h) {
    FlipbookOptions o = { 0 };
    o.start = start, o.end = end, o.step = step, o.tile = tile;
    Flipbook fb;
    if (!flipbook_render(s, object, &o, &fb, NULL, 0)) return NULL;
    *cols = fb.cols, *w = fb.w, *h = fb.h;
    uint8_t* img = flipbook_rgba8(&fb);
    flipbook_free(&fb);
    return img;
}

bool vdb_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    int list[256];
    int n = collect_volumes(s, opt, list, 256);
    if (!n) {
        set_err(err, err_cap, TR("Nenhum objeto Volume para exportar."));
        return false;
    }
    int start = s->frame_current, end = s->frame_current, step = 1;
    if (opt->animation) io_export_frames(s, opt, &start, &end, &step);
    int keep = s->frame_current;
    bool ok = true;
    if (opt->variant == 1) { // flipbook: one PNG per object
        for (int k = 0; ok && k < n; k++) {
            int cols, w, h;
            uint8_t* img = vdb_flipbook(s, list[k], start, end, step, 256, &cols, &w, &h);
            if (!img) {
                set_err(err, err_cap, TR("Memória insuficiente."));
                ok = false;
                break;
            }
            char p[1100];
            if (n == 1) snprintf(p, sizeof p, "%s", path);
            else frame_path(path, s->objects[list[k]].name, 0, p, sizeof p);
            char* dot = strrchr(p, '.'); // a PNG whatever the name says
            if (dot && strchr(dot, '/') == NULL && strchr(dot, 92) == NULL) *dot = 0;
            strncat(p, ".png", sizeof p - strlen(p) - 1);
            ok = png_write_rgba(p, img, w, h);
            free(img);
            if (!ok) set_err(err, err_cap, TR("Não foi possível gravar o arquivo."));
            rep->objects++;
            rep->images++;
            rep->frames = (end - start) / step + 1;
        }
    } else if (opt->variant == 4) { // S12: flipbook EXR with motion vectors and six-way lightmaps, and its .json
        for (int k = 0; ok && k < n; k++) {
            FlipbookOptions fo = { 0 };
            fo.start = start, fo.end = end, fo.step = step, fo.tile = 256, fo.vectors = true, fo.sixway = true;
            Flipbook fb;
            ok = flipbook_render(s, list[k], &fo, &fb, err, err_cap);
            if (!ok) break;
            if (fb.vector_source == FBV_NONE) { // nothing to make vectors from: none written
                free(fb.motion);
                fb.motion = NULL;
                io_report_warn(rep, TR("%s: sem velocidade (um bake ou um arquivo sem a grade velocity): o flipbook saiu sem vetores"),
                               s->objects[list[k]].name);
            }
            char p[1100];
            if (n == 1) snprintf(p, sizeof p, "%s", path);
            else frame_path(path, s->objects[list[k]].name, 0, p, sizeof p);
            int files = 0;
            ok = flipbook_write(&fb, p, &files, err, err_cap);
            flipbook_free(&fb);
            rep->objects++;
            rep->images += files;
            rep->frames = (end - start) / step + 1;
        }
    } else {
        for (int f = start; ok && f <= end; f += step) {
            if (f != s->frame_current || start != end) goto_frame(s, f);
            for (int k = 0; ok && k < n; k++) {
                char p[1100];
                if (start == end && n == 1) snprintf(p, sizeof p, "%s", path);
                else frame_path(path, n > 1 ? s->objects[list[k]].name : NULL, f, p, sizeof p);
                char e[256] = "";
                if (opt->variant == 3) { // S40: NanoVDB, .nvdb
                    char* dot = strrchr(p, '.');
                    if (dot && !strchr(dot, '/') && !strchr(dot, 92)) *dot = 0;
                    strncat(p, ".nvdb", sizeof p - strlen(p) - 1);
                }
                if (!(opt->variant == 3 ? write_object_nano(s, list[k], p, e, sizeof e) : write_object(s, list[k], p, opt->variant == 2, e, sizeof e))) {
                    // an empty frame is not an error (the smoke has not started): it is left out
                    if (strcmp(e, "Nada simulado neste quadro") == 0 || strcmp(e, TR("Nada para exportar neste quadro")) == 0) {
                        rep->skipped++;
                        continue;
                    }
                    set_err(err, err_cap, e[0] ? TR(e) : TR("Não foi possível gravar o arquivo."));
                    ok = false;
                }
            }
            rep->frames++;
        }
        rep->objects = n;
        if (rep->skipped) io_report_warn(rep, TR("%d quadros vazios ficaram de fora"), rep->skipped);
    }
    if (s->frame_current != keep) goto_frame(s, keep);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

static void vdb_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    (void)imp;
    exp->selected_only = false;
    exp->animation = true;
    exp->variant = 0;
}

static const char* const k_vdb_variants[] = { N_("OpenVDB (32 bits)"), N_("Flipbook (atlas PNG)"), N_("OpenVDB (16 bits)"),
                                               N_("NanoVDB (.nvdb)"), N_("Flipbook EXR (vetores e six-way)") };

const IoFormat g_io_vdb = {
    IO_FMT_VDB, IO_CAT_DEFAULT, "OpenVDB (.vdb)", "vdb;json;exr;png",
    N_("Volumes: fumaça, fogo e nuvens do EmberGen, do Blender e do Houdini (um arquivo por quadro), ou um flipbook"),
    true, true,
    vdb_import_file, vdb_export_file,
    IO_OPT_SCALE,
    IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_ANIMATION | IO_OPT_FRAME_RANGE | IO_OPT_VARIANT,
    NULL, 0, k_vdb_variants, 5, vdb_defaults,
};
