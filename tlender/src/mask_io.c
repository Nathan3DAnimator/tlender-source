// Masks in files (mask.h): the .tlend block (v81; v103: the pins' radii), the mattes' sidecar "<file>.tlroto" (TLROTO2
// since v103: 16-bit frames) and exporting the mask as images.
//   masks <count> <active>
//   mk <width> <height> <start> <end> <layers> <active layer> <name>      then  mkclip <path>  (when it has a clip)
//   ml <kind> <alpha> <blend> <falloff> <invert> <holes> <hide> <hide render> <locked> <r g b> <splines> <active>
//      <track enabled> <track ref> <track first> <track count> <seeds> <name>
//      then "mt <valid> <9 floats>" per tracked frame, "mlseed <frame> <x0 y0 x1 y1> <n> <x y label>..." per seed,
//      v103: after a seed with pins of their own size "mlpins <n> <radius>..." (normalized to the larger side)
//   ms <type> <cyclic> <fill> <resolution> <stroke> <points>
//   mp <handle> <co h1 h2 feather (7)> <keys>    then "mkey <frame> <interp> <7 values>" per key
//   mend
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "io_common.h"
#include "mask.h"
#include "platform.h"
#include "tasks.h"

static bool mline(FILE* f, char** line, size_t* cap) {
    size_t n = 0;
    int c;
    if (!*line) {
        *cap = 256;
        *line = malloc(*cap);
        if (!*line) return false;
    }
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (n + 1 >= *cap) {
            char* nl = realloc(*line, *cap * 2);
            if (!nl) return false;
            *line = nl;
            *cap *= 2;
        }
        (*line)[n++] = (char)c;
    }
    if (n && (*line)[n - 1] == '\r') n--;
    (*line)[n] = '\0';
    return c != EOF || n > 0;
}

// The rest of the line after `fields` space-separated fields (a name with spaces).
static const char* rest_after(const char* s, int fields) {
    for (int i = 0; i < fields; i++) {
        while (*s == ' ') s++;
        while (*s && *s != ' ') s++;
    }
    if (*s == ' ') s++;
    return s;
}

static void put_vals(FILE* f, const MaskPointValue* v) {
    fprintf(f, " %.9g %.9g %.9g %.9g %.9g %.9g %.9g", v->co[0], v->co[1], v->h1[0], v->h1[1], v->h2[0], v->h2[1],
            v->feather);
}

void mask_save_tlend(FILE* f, const MaskSet* s) {
    if (!s || s->count == 0) return;
    fprintf(f, "masks %d %d\n", s->count, s->active);
    for (int mi = 0; mi < s->count; mi++) {
        const Mask* m = &s->masks[mi];
        fprintf(f, "mk %d %d %d %d %d %d %s\n", m->width, m->height, m->frame_start, m->frame_end, m->layer_count,
                m->active_layer, m->name);
        if (m->clip[0]) fprintf(f, "mkclip %s\n", m->clip);
        for (int li = 0; li < m->layer_count; li++) {
            const MaskLayer* l = &m->layers[li];
            int tracked = 0;
            for (int i = 0; i < l->track.count; i++) tracked += l->track.valid[i] != 0;
            fprintf(f, "ml %d %.9g %d %d %d %d %d %d %d %.6g %.6g %.6g %d %d %d %d %d %d %d %s\n", l->kind, l->alpha,
                    l->blend, l->falloff, l->invert, l->holes, l->hide, l->hide_render, l->locked, l->color[0],
                    l->color[1], l->color[2], l->spline_count, l->active_spline, l->track.enabled, l->track.ref_frame,
                    l->track.first, tracked, l->matte.seed_count, l->name);
            for (int i = 0; i < l->track.count; i++) {
                if (!l->track.valid[i]) continue;
                const float* h = l->track.h[i];
                fprintf(f, "mt %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", l->track.first + i, h[0], h[1],
                        h[2], h[3], h[4], h[5], h[6], h[7], h[8]);
            }
            for (int i = 0; i < l->matte.seed_count; i++) {
                const MaskSeed* sd = &l->matte.seeds[i];
                fprintf(f, "mlseed %d %.9g %.9g %.9g %.9g %d", sd->frame, sd->box[0], sd->box[1], sd->box[2], sd->box[3],
                        sd->count);
                for (int k = 0; k < sd->count; k++)
                    fprintf(f, " %.9g %.9g %d", sd->pts[k][0], sd->pts[k][1], (int)sd->pts[k][2]);
                fputc('\n', f);
                if (sd->radius && sd->count) { // v103: the pins' radii (an optional line: older files have none)
                    fprintf(f, "mlpins %d", sd->count);
                    for (int k = 0; k < sd->count; k++) fprintf(f, " %.9g", sd->radius[k]);
                    fputc('\n', f);
                }
            }
            for (int si = 0; si < l->spline_count; si++) {
                const MaskSpline* sp = &l->splines[si];
                fprintf(f, "ms %d %d %d %d %.9g %d\n", sp->type, sp->cyclic, sp->fill, sp->resolution, sp->stroke,
                        sp->point_count);
                for (int pi = 0; pi < sp->point_count; pi++) {
                    const MaskPoint* p = &sp->points[pi];
                    fprintf(f, "mp %d", p->handle);
                    put_vals(f, &p->v);
                    fprintf(f, " %d\n", p->key_count);
                    for (int k = 0; k < p->key_count; k++) {
                        fprintf(f, "mkey %d %d", p->keys[k].frame, p->keys[k].interp);
                        put_vals(f, &p->keys[k].v);
                        fputc('\n', f);
                    }
                }
            }
        }
    }
    fprintf(f, "mend\n");
}

static bool read_vals(const char* s, MaskPointValue* v) {
    return sscanf(s, "%f %f %f %f %f %f %f", &v->co[0], &v->co[1], &v->h1[0], &v->h1[1], &v->h2[0], &v->h2[1],
                  &v->feather) == 7;
}

bool mask_load_tlend(FILE* f, char** line, size_t* cap, MaskSet* s) {
    int count = 0, active = -1;
    if (sscanf(*line, "masks %d %d", &count, &active) != 2 || count < 0 || count > 100000) return false;
    mask_set_free(s);
    for (int mi = 0; mi < count; mi++) {
        if (!mline(f, line, cap) || strncmp(*line, "mk ", 3) != 0) return false;
        int w, h, fs, fe, nl, al;
        if (sscanf(*line, "mk %d %d %d %d %d %d", &w, &h, &fs, &fe, &nl, &al) != 6 || nl < 0) return false;
        int idx = mask_set_add(s, rest_after(*line + 3, 6));
        if (idx < 0) return false;
        Mask* m = &s->masks[idx];
        snprintf(m->name, sizeof m->name, "%s", rest_after(*line + 3, 6)); // exactly as saved
        mask_remove_layer(m, 0);
        m->width = w, m->height = h, m->frame_start = fs, m->frame_end = fe;
        long pos = ftell(f);
        if (mline(f, line, cap) && strncmp(*line, "mkclip ", 7) == 0) snprintf(m->clip, sizeof m->clip, "%s", *line + 7);
        else fseek(f, pos, SEEK_SET);
        for (int li = 0; li < nl; li++) {
            if (!mline(f, line, cap) || strncmp(*line, "ml ", 3) != 0) return false;
            int kind, blend, fall, inv, holes, hide, hider, lock, nsp, asp, ten, tref, tfirst, tcount, nseed;
            float alpha, col[3];
            if (sscanf(*line, "ml %d %f %d %d %d %d %d %d %d %f %f %f %d %d %d %d %d %d %d", &kind, &alpha, &blend, &fall,
                       &inv, &holes, &hide, &hider, &lock, &col[0], &col[1], &col[2], &nsp, &asp, &ten, &tref, &tfirst,
                       &tcount, &nseed) != 19)
                return false;
            int lidx = mask_add_layer(m, rest_after(*line + 3, 19), kind);
            if (lidx < 0) return false;
            MaskLayer* l = &m->layers[lidx];
            snprintf(l->name, sizeof l->name, "%s", rest_after(*line + 3, 19));
            l->alpha = alpha, l->blend = blend, l->falloff = fall;
            l->invert = inv != 0, l->holes = holes != 0, l->hide = hide != 0, l->hide_render = hider != 0;
            l->locked = lock != 0;
            memcpy(l->color, col, sizeof col);
            l->track.enabled = ten != 0, l->track.ref_frame = tref;
            (void)tfirst;
            for (int t = 0; t < tcount; t++) {
                float hm[9];
                int fr;
                if (!mline(f, line, cap) ||
                    sscanf(*line, "mt %d %f %f %f %f %f %f %f %f %f", &fr, &hm[0], &hm[1], &hm[2], &hm[3], &hm[4],
                           &hm[5], &hm[6], &hm[7], &hm[8]) != 10)
                    return false;
                mask_track_set(&l->track, fr, hm);
            }
            for (int k = 0; k < nseed; k++) {
                if (!mline(f, line, cap) || strncmp(*line, "mlseed ", 7) != 0) return false;
                MaskSeed sd;
                memset(&sd, 0, sizeof sd);
                int np = 0;
                if (sscanf(*line, "mlseed %d %f %f %f %f %d", &sd.frame, &sd.box[0], &sd.box[1], &sd.box[2], &sd.box[3],
                           &np) != 6 || np < 0 || np > 100000)
                    return false;
                if (np) sd.pts = malloc(sizeof *sd.pts * (size_t)np);
                const char* p = rest_after(*line + 7, 6);
                for (int q = 0; sd.pts && q < np; q++) {
                    int lab = 0, used = 0;
                    if (sscanf(p, "%f %f %d%n", &sd.pts[q][0], &sd.pts[q][1], &lab, &used) != 3) break;
                    sd.pts[q][2] = (float)lab;
                    p += used;
                    sd.count = q + 1;
                }
                long ppos = ftell(f); // v103: the pins' radii
                int nr = 0, used = 0;
                if (mline(f, line, cap) && sscanf(*line, "mlpins %d%n", &nr, &used) == 1) {
                    if (nr == sd.count && nr > 0 && (sd.radius = calloc((size_t)nr, sizeof *sd.radius)) != NULL) {
                        const char* r = *line + used;
                        for (int q = 0; q < nr; q++) {
                            int u = 0;
                            if (sscanf(r, "%f%n", &sd.radius[q], &u) != 1) break;
                            r += u;
                        }
                    }
                } else {
                    fseek(f, ppos, SEEK_SET);
                }
                mask_seed_set(l, &sd);
                mask_seed_free(&sd);
            }
            for (int si = 0; si < nsp; si++) {
                if (!mline(f, line, cap) || strncmp(*line, "ms ", 3) != 0) return false;
                int type, cyc, fill, res, np;
                float stroke;
                if (sscanf(*line, "ms %d %d %d %d %f %d", &type, &cyc, &fill, &res, &stroke, &np) != 6 || np < 0)
                    return false;
                int sidx = mask_layer_add_spline(l, type);
                if (sidx < 0) return false;
                MaskSpline* sp = &l->splines[sidx];
                sp->cyclic = cyc != 0, sp->fill = fill != 0, sp->resolution = res, sp->stroke = stroke;
                for (int pi = 0; pi < np; pi++) {
                    if (!mline(f, line, cap) || strncmp(*line, "mp ", 3) != 0) return false;
                    int handle, nk = 0;
                    MaskPointValue v;
                    if (sscanf(*line, "mp %d", &handle) != 1 || !read_vals(rest_after(*line + 3, 1), &v)) return false;
                    sscanf(rest_after(*line + 3, 8), "%d", &nk);
                    int pidx = mask_spline_add_point(sp, -1, &v, handle);
                    if (pidx < 0) return false;
                    MaskPoint* p = &sp->points[pidx];
                    free(p->keys);
                    p->keys = NULL;
                    p->key_count = p->key_cap = 0;
                    for (int k = 0; k < nk; k++) {
                        int fr, interp;
                        MaskPointValue kv;
                        if (!mline(f, line, cap) || sscanf(*line, "mkey %d %d", &fr, &interp) != 2 ||
                            !read_vals(rest_after(*line + 5, 2), &kv))
                            return false;
                        MaskPointValue keep = p->v;
                        p->v = kv;
                        mask_point_key(p, fr, interp);
                        p->v = keep;
                    }
                }
            }
            l->active_spline = asp < l->spline_count ? asp : l->spline_count - 1;
        }
        m->active_layer = al < m->layer_count ? al : m->layer_count - 1;
    }
    s->active = active < s->count ? active : s->count - 1;
    if (!mline(f, line, cap) || strncmp(*line, "mend", 4) != 0) return false;
    return true;
}

// --- The mattes' sidecar -----------------------------------------------------------------------------------------------

static void sidecar_path(const char* tlend, char* out, size_t cap) { snprintf(out, cap, "%s.tlroto", tlend); }

static bool any_matte(const MaskSet* s) {
    for (int mi = 0; mi < s->count; mi++)
        for (int li = 0; li < s->masks[mi].layer_count; li++)
            if (mask_matte_frames(&s->masks[mi].layers[li])) return true;
    return false;
}

static bool any_matte16(const MaskSet* s) {
    for (int mi = 0; mi < s->count; mi++)
        for (int li = 0; li < s->masks[mi].layer_count; li++) {
            const MaskMatte* mt = &s->masks[mi].layers[li].matte;
            for (int i = 0; i < mt->count; i++)
                if (mt->frames[i] && mt->frames[i]->bits == 16) return true;
        }
    return false;
}

static bool w32(FILE* f, int32_t v) { return fwrite(&v, 4, 1, f) == 1; }
static bool r32(FILE* f, int32_t* v) { return fread(v, 4, 1, f) == 1; }

bool mask_save_mattes(const MaskSet* s, const char* tlend_path, char* err, size_t err_cap) {
    char path[MASK_PATH_LEN + 16];
    sidecar_path(tlend_path, path, sizeof path);
    if (!s || !any_matte(s)) {
        tl_remove_file(path);
        return true;
    }
    char tmp[MASK_PATH_LEN + 24];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        snprintf(err, err_cap, "%s", TR("Não foi possível gravar as máscaras automáticas (.tlroto)."));
        return false;
    }
    // TLROTO1: 8-bit frames only (what the builds before v103 read); TLROTO2 when a frame has 16 bits: the frame's
    // flag says its bits (1: 8 bits, 2: 16 bits)
    bool v2 = any_matte16(s);
    bool ok = fwrite(v2 ? "TLROTO2\n" : "TLROTO1\n", 8, 1, f) == 1;
    for (int mi = 0; ok && mi < s->count; mi++) {
        const Mask* m = &s->masks[mi];
        for (int li = 0; ok && li < m->layer_count; li++) {
            const MaskLayer* l = &m->layers[li];
            if (!mask_matte_frames(l)) continue;
            ok = w32(f, mi) && w32(f, li) && w32(f, l->matte.first) && w32(f, l->matte.count);
            for (int i = 0; ok && i < l->matte.count; i++) {
                const MaskMatteFrame* fr = l->matte.frames[i];
                ok = w32(f, fr ? (fr->bits == 16 ? 2 : 1) : 0);
                if (ok && fr)
                    ok = w32(f, fr->width) && w32(f, fr->height) && w32(f, (int32_t)fr->len) &&
                         fwrite(fr->data, 1, fr->len, f) == fr->len;
            }
        }
    }
    ok = w32(f, -1) && ok;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        snprintf(err, err_cap, "%s", TR("Erro ao gravar as máscaras automáticas (.tlroto)."));
    }
    return ok;
}

bool mask_load_mattes(MaskSet* s, const char* tlend_path) {
    char path[MASK_PATH_LEN + 16];
    sidecar_path(tlend_path, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return true;
    char magic[8];
    bool ok = fread(magic, 8, 1, f) == 1 && (memcmp(magic, "TLROTO1\n", 8) == 0 || memcmp(magic, "TLROTO2\n", 8) == 0);
    bool v2 = ok && magic[6] == '2';
    while (ok) {
        int32_t mi, li, first, count;
        if (!r32(f, &mi) || mi < 0) break;
        ok = r32(f, &li) && r32(f, &first) && r32(f, &count) && count >= 0 && count < 10000000;
        MaskLayer* l = ok && mi < s->count && li >= 0 && li < s->masks[mi].layer_count ? &s->masks[mi].layers[li] : NULL;
        for (int i = 0; ok && i < count; i++) {
            int32_t has;
            ok = r32(f, &has);
            if (!ok || !has) continue;
            int32_t w, h, len;
            ok = r32(f, &w) && r32(f, &h) && r32(f, &len) && w > 0 && h > 0 && len >= 0 && (int64_t)w * h < (1ll << 31);
            if (!ok) break;
            MaskMatteFrame* fr = malloc(sizeof *fr + (size_t)len);
            ok = fr && fread(fr->data, 1, (size_t)len, f) == (size_t)len;
            if (!ok) {
                free(fr);
                break;
            }
            fr->refs = 1, fr->width = w, fr->height = h, fr->len = (size_t)len;
            fr->bits = v2 && has == 2 ? 16 : 8;
            if (!l) {
                free(fr);
                continue;
            }
            // place it (the layer's matte array grows like mask_matte_set's)
            MaskMatte* mt = &l->matte;
            int frame = first + i;
            if (mt->count == 0) {
                mt->frames = calloc((size_t)count, sizeof *mt->frames);
                if (!mt->frames) {
                    free(fr);
                    ok = false;
                    break;
                }
                mt->first = first, mt->count = count;
            }
            if (frame >= mt->first && frame < mt->first + mt->count) {
                mask_matte_frame_release(mt->frames[frame - mt->first]);
                mt->frames[frame - mt->first] = fr;
            } else {
                free(fr);
            }
        }
    }
    fclose(f);
    return ok;
}

// --- Export ------------------------------------------------------------------------------------------------------------

void mask_frame_path(const char* path, int frame, char* out, size_t cap) {
    char buf[MASK_PATH_LEN];
    snprintf(buf, sizeof buf, "%s", path);
    char* hash = strrchr(buf, '#');
    if (hash) {
        char* start = hash;
        while (start > buf && start[-1] == '#') start--;
        int digits = (int)(hash - start) + 1;
        *start = '\0';
        snprintf(out, cap, "%s%0*d%s", buf, digits, frame, hash + 1);
    } else {
        snprintf(out, cap, "%s%04d", buf, frame);
    }
}

int mask_export_images(const Mask* m, const MaskRasterOptions* base, int first, int last, const char* path, int format,
                       int depth, char* err, size_t err_cap) {
    if (!m || !base || base->width <= 0 || base->height <= 0 || !path || !path[0]) {
        snprintf(err, err_cap, "%s", TR("Nada para exportar."));
        return -1;
    }
    OutputSettings o;
    output_settings_default(&o);
    o.file_format = format == IMF_OPEN_EXR ? IMF_OPEN_EXR : IMF_PNG;
    o.color_mode = IMC_BW;
    o.color_depth = depth;
    output_settings_validate(&o);
    o.color_mode = IMC_BW;
    int w = base->width, h = base->height;
    size_t np = (size_t)w * h;
    float* v = malloc(sizeof(float) * np);
    float* rgb = malloc(sizeof(float) * 3 * np);
    if (!v || !rgb) {
        free(v), free(rgb);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return -1;
    }
    int written = 0;
    for (int fr = first; fr <= last; fr++) {
        MaskRasterOptions ro = *base;
        ro.frame = (float)fr;
        if (!mask_rasterize(m, &ro, v)) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
            written = -1;
            break;
        }
        for (int y = 0; y < h; y++) // top row first
            for (int x = 0; x < w; x++) {
                float a = v[(size_t)(h - 1 - y) * w + x];
                float* d = rgb + ((size_t)y * w + x) * 3;
                d[0] = d[1] = d[2] = a;
            }
        OutImage im = { w, h, rgb, rgb, NULL, "ViewLayer" };
        char file[MASK_PATH_LEN + 32];
        mask_frame_path(path, fr, file, sizeof file);
        const char* ext = imf_extension(o.file_format, &o);
        size_t fl = strlen(file), el = strlen(ext);
        if (fl < el || _stricmp(file + fl - el, ext) != 0) snprintf(file + fl, sizeof file - fl, "%s", ext);
        char dir[MASK_PATH_LEN + 32];
        snprintf(dir, sizeof dir, "%s", file);
        char* sl = strrchr(dir, '/');
        char* bs = strrchr(dir, '\\');
        if (bs && (!sl || bs > sl)) sl = bs;
        if (sl) {
            *sl = '\0';
            io_make_dir(dir);
        }
        if (!image_write(file, &im, &o, err, err_cap)) {
            written = -1;
            break;
        }
        written++;
        task_step((float)(fr - first + 1) / (float)(last - first + 1));
    }
    free(v), free(rgb);
    return written;
}
