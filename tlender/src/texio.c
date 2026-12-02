// The texturing's block of the .tlend and its binary file (texio.h).
#include "texio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_fbx_internal.h" // fbx_deflate / fbx_inflate
#include "platform.h"
#include "scene.h"
#include "texcomp.h"
#include "texpaint.h"

double texio_last_ms;
long long texio_last_bytes;

#define SIDE_MAGIC "TLTEX1\0\0"
#define SIDE_VERSION 1u

void texio_sidecar_path(const char* tlend_path, char* out, size_t cap) {
    snprintf(out, cap, "%s", tlend_path);
    char* dot = strrchr(out, '.');
    char* slash = strrchr(out, '\\');
    char* fs = strrchr(out, '/');
    if (fs > slash) slash = fs;
    if (dot && (!slash || dot > slash)) *dot = '\0';
    size_t n = strlen(out);
    snprintf(out + n, cap > n ? cap - n : 0, "%s", TEXIO_SIDECAR_EXT);
}

static const char* file_name(const char* path) {
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    if (b > a) a = b;
    return a ? a + 1 : path;
}

static void clean(char* s) {
    for (; *s; s++)
        if (*s == '\n' || *s == '\r') *s = ' ';
}

static void put_name(FILE* f, const char* tag, const char* v) {
    char buf[TL_IMAGE_PATH_LEN + 8];
    snprintf(buf, sizeof buf, "%s", v && v[0] ? v : "");
    clean(buf);
    fprintf(f, "%s %s\n", tag, buf);
}

// --- Saving -------------------------------------------------------------------------------------------------------

typedef struct SavePlane {
    const TexPlane* p;
} SavePlane;

typedef struct Saver {
    SavePlane* planes;
    int n, cap;
    int next;       // the text's ids: the gathering order
    bool no_planes; // the library's files: the structure only (painted texels left out)
} Saver;

static int save_plane_id(Saver* sv, const TexPlane* p) {
    if (sv->n == sv->cap) {
        int c = sv->cap ? sv->cap * 2 : 64;
        SavePlane* np = realloc(sv->planes, sizeof *np * (size_t)c);
        if (!np) return -1;
        sv->planes = np;
        sv->cap = c;
    }
    sv->planes[sv->n].p = p;
    return sv->n++;
}

static void put_floats(FILE* f, const float* v, int n) {
    for (int i = 0; i < n; i++) fprintf(f, " %.9g", v[i]);
}

static void save_source(FILE* f, int ch, const TexSource* s) {
    fprintf(f, "tpes %d %d %d %.9g %.9g %.9g %u", ch, s->kind, s->invert ? 1 : 0, s->value[0], s->value[1], s->value[2], s->seed);
    put_floats(f, &s->params[0][0], TEX_MAX_PARAMS * 4);
    fprintf(f, " %s\n", s->gen[0] ? s->gen : "-");
    fprintf(f, "tpesr %d %.9g %.9g %.9g %d\n", s->ramp ? 1 : 0, s->value2[0], s->value2[1], s->value2[2], s->image_channel);
    if (s->kind == TSRC_IMAGE) put_name(f, "tpesi", s->image);
}

static void save_effect(FILE* f, Saver* sv, const TexEffect* e) {
    fprintf(f, "tpe %u %d %d %d %.9g %x %u %d %.9g\n", e->uid, e->type, e->on ? 1 : 0, e->blend, e->opacity, e->ch_mask, e->seed,
            e->pick_count, e->pick_tolerance);
    put_name(f, "tpen", e->name);
    fprintf(f, "tpeg %s\n", e->gen[0] ? e->gen : "-");
    fprintf(f, "tpev");
    put_floats(f, e->levels, 5);
    put_floats(f, &e->params[0][0], TEX_MAX_PARAMS * 4);
    fputc('\n', f);
    fprintf(f, "tpek");
    put_floats(f, &e->pick[0][0], TEX_MAX_PICK * 3);
    fputc('\n', f);
    const TexFill* fl = &e->fill;
    fprintf(f, "tpef %d %.9g %.9g %.9g %.9g %.9g %.9g %d\n", fl->projection, fl->scale[0], fl->scale[1], fl->offset[0],
            fl->offset[1], fl->rotation, fl->tri_hardness, fl->closest ? 1 : 0);
    put_name(f, "tpefm", fl->material);
    int ns = 0;
    for (int c = 0; c < TCH_COUNT; c++) ns += fl->src[c].kind != TSRC_NONE;
    fprintf(f, "tpesc %d\n", ns);
    for (int c = 0; c < TCH_COUNT; c++)
        if (fl->src[c].kind != TSRC_NONE) save_source(f, c, &fl->src[c]);
    int np = 0;
    for (int c = 0; c < TCH_COUNT && !sv->no_planes; c++) np += e->paint[c] != NULL;
    fprintf(f, "tpepc %d\n", np);
    for (int c = 0; c < TCH_COUNT && !sv->no_planes; c++)
        if (e->paint[c]) fprintf(f, "tpep %d %d\n", c, sv->next++);
}

static void save_layer(FILE* f, Saver* sv, const TexLayer* ly) {
    fprintf(f, "tpl %u %d %d %d %d %d %d %d %x %u %d %d\n", ly->uid, ly->type, ly->depth, ly->visible ? 1 : 0,
            ly->expanded ? 1 : 0, ly->has_mask ? 1 : 0, ly->mask_on ? 1 : 0, ly->mask_bg, ly->ch_on, ly->instance_of,
            ly->content_count, ly->mask_count);
    put_name(f, "tpln", ly->name);
    put_name(f, "tpls", ly->source);
    fprintf(f, "tplb");
    for (int c = 0; c < TCH_COUNT; c++) fprintf(f, " %d", ly->blend[c]);
    fputc('\n', f);
    fprintf(f, "tplo");
    put_floats(f, ly->opacity, TCH_COUNT);
    fputc('\n', f);
    for (int e = 0; e < ly->content_count; e++) save_effect(f, sv, &ly->content[e]);
    for (int e = 0; e < ly->mask_count; e++) save_effect(f, sv, &ly->mask[e]);
}

typedef struct CompJob {
    const TexPlane* p;
    int block;
    uint8_t* data;
    size_t len;
} CompJob;

static void comp_job(void* arg, int i) {
    CompJob* j = &((CompJob*)arg)[i];
    const TexBlock* b = j->p->blocks[j->block];
    j->data = fbx_deflate((const uint8_t*)b->data, texfmt_block_words(j->p->fmt) * 4, &j->len);
}

typedef struct HashFile {
    FILE* f;
    uint64_t h;
    long long bytes;
    bool ok;
} HashFile;

static void hput(HashFile* hf, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) hf->h = (hf->h ^ p[i]) * 1099511628211ull;
    if (fwrite(d, 1, n, hf->f) != n) hf->ok = false;
    hf->bytes += (long long)n;
}
static void hput_u32(HashFile* hf, uint32_t v) { hput(hf, &v, 4); }

static bool write_sidecar(const Saver* sv, const Scene* s, const char* path, uint64_t* hash, char* err, size_t err_cap) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        snprintf(err, err_cap, "%s", tr("Não foi possível gravar as texturas pintadas (.tltex)."));
        return false;
    }
    // every allocated block, compressed in parallel
    int njobs = 0;
    for (int i = 0; i < sv->n; i++) njobs += texplane_block_count(sv->planes[i].p);
    CompJob* jobs = calloc((size_t)(njobs ? njobs : 1), sizeof *jobs);
    bool ok = jobs != NULL;
    int k = 0;
    for (int i = 0; ok && i < sv->n; i++) {
        const TexPlane* p = sv->planes[i].p;
        for (int b = 0; b < p->bw * p->bh * p->tiles; b++)
            if (p->blocks[b]) jobs[k++] = (CompJob){ p, b, NULL, 0 };
    }
    if (ok && njobs) {
        size_t probe_len;
        uint32_t probe = 0;
        free(fbx_deflate((const uint8_t*)&probe, 4, &probe_len)); // its tables, before the threads
        tl_parallel_for(njobs, comp_job, jobs);
    }
    HashFile hf = { f, 1469598103934665603ull, 0, true };
    hput(&hf, SIDE_MAGIC, 8);
    hput_u32(&hf, SIDE_VERSION);
    hput_u32(&hf, (uint32_t)sv->n);
    int nmaps = 0;
    const TexPaintData* d = s->tex;
    for (int i = 0; d && i < d->count; i++)
        for (int t = 0; t < d->projects[i].set_count; t++) nmaps += d->projects[i].sets[t].maps != NULL;
    hput_u32(&hf, (uint32_t)nmaps);
    k = 0;
    for (int i = 0; ok && i < sv->n; i++) {
        const TexPlane* p = sv->planes[i].p;
        hput_u32(&hf, (uint32_t)i);
        uint8_t fmt[4] = { p->fmt, 0, 0, 0 };
        hput(&hf, fmt, 4);
        hput_u32(&hf, (uint32_t)p->width);
        hput_u32(&hf, (uint32_t)p->height);
        hput_u32(&hf, (uint32_t)p->tiles);
        hput(&hf, p->def, sizeof(float) * 4);
        int nb = texplane_block_count(p);
        hput_u32(&hf, (uint32_t)nb);
        for (int b = 0; b < nb; b++, k++) {
            if (!jobs[k].data) {
                ok = false;
                break;
            }
            hput_u32(&hf, (uint32_t)jobs[k].block);
            hput_u32(&hf, (uint32_t)jobs[k].len);
            hput(&hf, jobs[k].data, jobs[k].len);
        }
    }
    for (int i = 0; i < njobs; i++) free(jobs[i].data);
    free(jobs);
    // baked mesh maps (half floats, deflated)
    for (int i = 0; ok && d && i < d->count; i++)
        for (int t = 0; t < d->projects[i].set_count; t++) {
            const TexSet* ts = &d->projects[i].sets[t];
            if (!ts->maps) continue;
            hput_u32(&hf, ts->uid);
            hput_u32(&hf, (uint32_t)ts->maps->tile_count);
            hput_u32(&hf, (uint32_t)sizeof ts->maps->settings);
            hput(&hf, &ts->maps->settings, sizeof ts->maps->settings);
            for (int tl = 0; tl < ts->maps->tile_count; tl++)
                for (int m = 0; m < MESHMAP_COUNT; m++) {
                    const TexImage* im = &ts->maps->tiles[tl].map[m];
                    uint32_t w = im->data ? (uint32_t)im->width : 0, h = im->data ? (uint32_t)im->height : 0;
                    uint32_t c = im->data ? (uint32_t)im->channels : 0;
                    hput_u32(&hf, w);
                    hput_u32(&hf, h);
                    hput_u32(&hf, c);
                    if (!w) continue;
                    size_t n = (size_t)w * h * c;
                    uint16_t* half = malloc(n * 2);
                    if (!half) {
                        ok = false;
                        break;
                    }
                    for (size_t q = 0; q < n; q++) half[q] = tex_f32_to_f16(im->data[q]);
                    size_t clen = 0;
                    uint8_t* cd = fbx_deflate((const uint8_t*)half, n * 2, &clen);
                    free(half);
                    if (!cd) {
                        ok = false;
                        break;
                    }
                    hput_u32(&hf, (uint32_t)clen);
                    hput(&hf, cd, clen);
                    free(cd);
                }
        }
    ok = ok && hf.ok;
    if (fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        snprintf(err, err_cap, "%s", tr("Não foi possível gravar as texturas pintadas (.tltex)."));
        return false;
    }
    *hash = hf.h;
    texio_last_bytes = hf.bytes;
    return true;
}

bool texio_save(FILE* f, const Scene* s, const char* tlend_path, char* err, size_t err_cap) {
    const TexPaintData* d = s->tex;
    if (!d || d->count == 0) return true;
    double t0 = tl_time_seconds();
    Saver sv = { NULL, 0, 0, 0, false };
    for (int i = 0; i < d->count; i++) // the planes, in the order the text names them
        for (int si = 0; si < d->projects[i].set_count; si++) {
            const TexSet* t = &d->projects[i].sets[si];
            for (int l = 0; l < t->layer_count; l++) {
                const TexLayer* ly = &t->layers[l];
                for (int pass = 0; pass < 2; pass++)
                    for (int e = 0; e < (pass ? ly->mask_count : ly->content_count); e++)
                        for (int c = 0; c < TCH_COUNT; c++) {
                            const TexPlane* pl = (pass ? ly->mask : ly->content)[e].paint[c];
                            if (pl && save_plane_id(&sv, pl) < 0) {
                                free(sv.planes);
                                return false;
                            }
                        }
            }
        }
    char side[1100];
    texio_sidecar_path(tlend_path, side, sizeof side);
    uint64_t hash = 0;
    if (!write_sidecar(&sv, s, side, &hash, err, err_cap)) {
        free(sv.planes);
        return false;
    }
    fprintf(f, "texpaint %d %u %016llx %s\n", d->count, d->next_uid, (unsigned long long)hash, file_name(side));
    FILE* mem = f;
    for (int i = 0; i < d->count; i++) {
        const TexProject* p = &d->projects[i];
        fprintf(mem, "tp %u %d %d %d %s\n", p->uid, p->active_set, p->set_count, p->bound ? 1 : 0,
                p->template_id[0] ? p->template_id : "-");
        put_name(mem, "tpo", p->object);
        for (int si = 0; si < p->set_count; si++) {
            const TexSet* t = &p->sets[si];
            fprintf(mem, "tpset %u %d %d %d %d %d %d %d %d %.9g %d\n", t->uid, t->slot, t->width, t->height, t->udim ? 1 : 0,
                    t->tile_count, t->active, t->active_mask ? 1 : 0, t->active_effect, t->height_strength, t->layer_count);
            put_name(mem, "tpsn", t->name);
            fprintf(mem, "tpt");
            for (int k = 0; k < t->tile_count; k++) fprintf(mem, " %d", t->tiles[k]);
            fputc('\n', mem);
            for (int c = 0; c < TCH_COUNT; c++)
                fprintf(mem, "tpc %d %d %d %s\n", c, t->ch[c].on ? 1 : 0, t->ch[c].format, t->ch[c].label[0] ? t->ch[c].label : "-");
            for (int l = 0; l < t->layer_count; l++) save_layer(mem, &sv, &t->layers[l]);
        }
    }
    fprintf(f, "tpend\n");
    free(sv.planes);
    bool ok = !ferror(f);
    texio_last_ms = (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

// --- Loading ------------------------------------------------------------------------------------------------------

static bool next_line(FILE* f, char** buf, size_t* cap) {
    if (!*buf) {
        *cap = 4096;
        *buf = malloc(*cap);
        if (!*buf) return false;
    }
    size_t len = 0;
    (*buf)[0] = '\0';
    for (;;) {
        if (!fgets(*buf + len, (int)(*cap - len), f)) break;
        len += strlen(*buf + len);
        if (len && (*buf)[len - 1] == '\n') break;
        if (len + 1 < *cap) continue;
        *cap *= 2;
        char* nb = realloc(*buf, *cap);
        if (!nb) return false;
        *buf = nb;
    }
    while (len && ((*buf)[len - 1] == '\n' || (*buf)[len - 1] == '\r')) (*buf)[--len] = '\0';
    return len > 0 || !feof(f);
}

static bool tagged(const char* line, const char* tag) {
    size_t n = strlen(tag);
    return strncmp(line, tag, n) == 0 && (line[n] == ' ' || line[n] == '\0');
}

static const char* rest(const char* line, const char* tag) {
    size_t n = strlen(tag);
    return line[n] == ' ' ? line + n + 1 : line + n;
}

static int read_floats(const char* s, float* v, int n) {
    int k = 0;
    char* end;
    while (k < n) {
        float x = strtof(s, &end);
        if (end == s) break;
        v[k++] = x;
        s = end;
    }
    return k;
}

typedef struct Fixup {
    TexPlane** slot;
    int id;
} Fixup;

typedef struct Loader {
    FILE* f;
    char** line;
    size_t* cap;
    Fixup* fix;
    int nfix, cfix;
} Loader;

static bool want(Loader* L, const char* tag) { return next_line(L->f, L->line, L->cap) && tagged(*L->line, tag); }

static bool load_effect(Loader* L, TexEffect* e) {
    memset(e, 0, sizeof *e);
    if (!want(L, "tpe")) return false;
    int type, on, blend, pick_count;
    unsigned uid, chm, seed;
    if (sscanf(*L->line, "tpe %u %d %d %d %f %x %u %d %f", &uid, &type, &on, &blend, &e->opacity, &chm, &seed, &pick_count,
               &e->pick_tolerance) != 9)
        return false;
    texeffect_init(e, type < 0 || type >= TFX_COUNT ? TFX_PAINT : type, uid);
    sscanf(*L->line, "tpe %u %d %d %d %f %x %u %d %f", &uid, &type, &on, &blend, &e->opacity, &chm, &seed, &pick_count,
           &e->pick_tolerance);
    e->on = on != 0;
    e->blend = (uint8_t)(blend >= 0 && blend < TBM_COUNT ? blend : 0);
    e->ch_mask = chm;
    e->seed = seed;
    e->pick_count = pick_count < 0 ? 0 : pick_count > TEX_MAX_PICK ? TEX_MAX_PICK : pick_count;
    if (!want(L, "tpen")) return false;
    snprintf(e->name, sizeof e->name, "%s", rest(*L->line, "tpen"));
    if (!want(L, "tpeg")) return false;
    const char* g = rest(*L->line, "tpeg");
    snprintf(e->gen, sizeof e->gen, "%s", strcmp(g, "-") == 0 ? "" : g);
    if (!want(L, "tpev")) return false;
    float lv[5 + TEX_MAX_PARAMS * 4];
    int n = read_floats(rest(*L->line, "tpev"), lv, 5 + TEX_MAX_PARAMS * 4);
    if (n >= 5) memcpy(e->levels, lv, sizeof e->levels);
    if (n == 5 + TEX_MAX_PARAMS * 4) memcpy(e->params, lv + 5, sizeof e->params);
    if (!want(L, "tpek")) return false;
    read_floats(rest(*L->line, "tpek"), &e->pick[0][0], TEX_MAX_PICK * 3);
    if (!want(L, "tpef")) return false;
    TexFill* fl = &e->fill;
    int proj, closest;
    if (sscanf(*L->line, "tpef %d %f %f %f %f %f %f %d", &proj, &fl->scale[0], &fl->scale[1], &fl->offset[0], &fl->offset[1],
               &fl->rotation, &fl->tri_hardness, &closest) != 8)
        return false;
    fl->projection = (uint8_t)(proj >= 0 && proj < TPROJ_COUNT ? proj : 0);
    fl->closest = closest != 0;
    if (!want(L, "tpefm")) return false;
    snprintf(fl->material, sizeof fl->material, "%s", rest(*L->line, "tpefm"));
    for (int c = 0; c < TCH_COUNT; c++) fl->src[c].kind = TSRC_NONE;
    int ns = 0;
    if (!want(L, "tpesc") || sscanf(*L->line, "tpesc %d", &ns) != 1) return false;
    for (int i = 0; i < ns; i++) {
        if (!want(L, "tpes")) return false;
        int ch, kind, inv;
        float v[3];
        unsigned sd;
        int used = 0;
        if (sscanf(*L->line, "tpes %d %d %d %f %f %f %u%n", &ch, &kind, &inv, &v[0], &v[1], &v[2], &sd, &used) != 7 || ch < 0 ||
            ch >= TCH_COUNT)
            return false;
        TexSource* s = &fl->src[ch];
        memset(s, 0, sizeof *s);
        s->kind = (uint8_t)(kind >= 0 && kind < TSRC_COUNT ? kind : TSRC_UNIFORM);
        s->invert = inv != 0;
        memcpy(s->value, v, sizeof v);
        s->seed = sd;
        const char* p = *L->line + used;
        char* end = NULL;
        for (int k = 0; k < TEX_MAX_PARAMS * 4; k++) {
            float x = strtof(p, &end);
            if (end == p) break;
            (&s->params[0][0])[k] = x;
            p = end;
        }
        while (*p == ' ') p++;
        snprintf(s->gen, sizeof s->gen, "%s", strcmp(p, "-") == 0 ? "" : p);
        int ramp = 0, comp = 0;
        if (!want(L, "tpesr") ||
            sscanf(*L->line, "tpesr %d %f %f %f %d", &ramp, &s->value2[0], &s->value2[1], &s->value2[2], &comp) < 4)
            return false;
        s->ramp = ramp != 0;
        s->image_channel = (uint8_t)(comp >= 0 && comp <= 4 ? comp : 0); // v82 (before: the color)
        if (s->kind == TSRC_IMAGE) {
            if (!want(L, "tpesi")) return false;
            snprintf(s->image, sizeof s->image, "%s", rest(*L->line, "tpesi"));
        }
    }
    int np = 0;
    if (!want(L, "tpepc") || sscanf(*L->line, "tpepc %d", &np) != 1) return false;
    for (int i = 0; i < np; i++) {
        int ch, id;
        if (!want(L, "tpep") || sscanf(*L->line, "tpep %d %d", &ch, &id) != 2 || ch < 0 || ch >= TCH_COUNT) return false;
        if (L->nfix == L->cfix) {
            int c = L->cfix ? L->cfix * 2 : 64;
            Fixup* nf = realloc(L->fix, sizeof *nf * (size_t)c);
            if (!nf) return false;
            L->fix = nf;
            L->cfix = c;
        }
        L->fix[L->nfix++] = (Fixup){ &e->paint[ch], id };
    }
    return true;
}

static bool load_layer(Loader* L, TexLayer* ly) {
    memset(ly, 0, sizeof *ly);
    if (!want(L, "tpl")) return false;
    unsigned uid, chon, inst;
    int type, depth, vis, exp, hm, mo, mb, cc, mc;
    if (sscanf(*L->line, "tpl %u %d %d %d %d %d %d %d %x %u %d %d", &uid, &type, &depth, &vis, &exp, &hm, &mo, &mb, &chon, &inst,
               &cc, &mc) != 12 || cc < 0 || mc < 0 || cc > 4096 || mc > 4096)
        return false;
    texlayer_init(ly, type >= 0 && type < TLT_COUNT ? type : TLT_PAINT, uid, "");
    ly->depth = (uint8_t)(depth < 0 ? 0 : depth > 200 ? 200 : depth);
    ly->visible = vis != 0;
    ly->expanded = exp != 0;
    ly->has_mask = hm != 0;
    ly->mask_on = mo != 0;
    ly->mask_bg = (uint8_t)(mb != 0);
    ly->ch_on = chon;
    ly->instance_of = inst;
    if (!want(L, "tpln")) return false;
    snprintf(ly->name, sizeof ly->name, "%s", rest(*L->line, "tpln"));
    if (!want(L, "tpls")) return false;
    snprintf(ly->source, sizeof ly->source, "%s", rest(*L->line, "tpls"));
    if (!want(L, "tplb")) return false;
    const char* p = rest(*L->line, "tplb");
    for (int c = 0; c < TCH_COUNT; c++) {
        char* end;
        long b = strtol(p, &end, 10);
        if (end == p) break;
        ly->blend[c] = (uint8_t)(b >= 0 && b < TBM_COUNT ? b : 0);
        p = end;
    }
    if (!want(L, "tplo")) return false;
    read_floats(rest(*L->line, "tplo"), ly->opacity, TCH_COUNT);
    ly->content = cc ? calloc((size_t)cc, sizeof *ly->content) : NULL;
    ly->mask = mc ? calloc((size_t)mc, sizeof *ly->mask) : NULL;
    if ((cc && !ly->content) || (mc && !ly->mask)) return false;
    for (int i = 0; i < cc; i++) {
        if (!load_effect(L, &ly->content[i])) return false;
        ly->content_count = i + 1;
    }
    for (int i = 0; i < mc; i++) {
        if (!load_effect(L, &ly->mask[i])) return false;
        ly->mask_count = i + 1;
    }
    return true;
}

static bool load_set(Loader* L, TexSet* t) {
    memset(t, 0, sizeof *t);
    if (!want(L, "tpset")) return false;
    unsigned uid;
    int udim, am, nl;
    if (sscanf(*L->line, "tpset %u %d %d %d %d %d %d %d %d %f %d", &uid, &t->slot, &t->width, &t->height, &udim, &t->tile_count,
               &t->active, &am, &t->active_effect, &t->height_strength, &nl) != 11 || t->width < TEX_MIN_RES ||
        t->height < TEX_MIN_RES || t->width > TEX_MAX_RES || t->height > TEX_MAX_RES || t->tile_count < 1 ||
        t->tile_count > 1000 || nl < 0 || nl > 100000)
        return false;
    t->uid = uid;
    t->udim = udim != 0;
    t->active_mask = am != 0;
    t->revision = 1;
    if (!want(L, "tpsn")) return false;
    snprintf(t->name, sizeof t->name, "%s", rest(*L->line, "tpsn"));
    if (!want(L, "tpt")) return false;
    t->tiles = malloc(sizeof(int) * (size_t)t->tile_count);
    if (!t->tiles) return false;
    const char* p = rest(*L->line, "tpt");
    for (int k = 0; k < t->tile_count; k++) {
        char* end;
        t->tiles[k] = (int)strtol(p, &end, 10);
        if (end == p) t->tiles[k] = 1001 + k;
        p = end;
    }
    for (int c = 0; c < TCH_COUNT; c++) {
        int ch, on, fmt;
        char label[64] = "";
        if (!want(L, "tpc") || sscanf(*L->line, "tpc %d %d %d %63s", &ch, &on, &fmt, label) < 3 || ch < 0 || ch >= TCH_COUNT)
            return false;
        t->ch[ch].on = on != 0;
        t->ch[ch].format = (uint8_t)(fmt >= 0 && fmt < TCF_COUNT ? fmt : texchannel_def(ch)->format);
        snprintf(t->ch[ch].label, sizeof t->ch[ch].label, "%s", strcmp(label, "-") == 0 ? "" : label);
    }
    t->layers = nl ? calloc((size_t)nl, sizeof *t->layers) : NULL;
    if (nl && !t->layers) return false;
    t->layer_cap = nl;
    for (int l = 0; l < nl; l++) {
        if (!load_layer(L, &t->layers[l])) return false;
        t->layer_count = l + 1;
    }
    if (t->active >= t->layer_count) t->active = t->layer_count - 1;
    return true;
}

static uint32_t rd_u32(const uint8_t** p, const uint8_t* end, bool* ok) {
    uint32_t v = 0;
    if (*p + 4 > end) {
        *ok = false;
        return 0;
    }
    memcpy(&v, *p, 4);
    *p += 4;
    return v;
}

static TexSet* set_by_uid(Scene* s, uint32_t uid) {
    for (int i = 0; s->tex && i < s->tex->count; i++) {
        TexSet* t = texproject_set_by_uid(&s->tex->projects[i], uid);
        if (t) return t;
    }
    return NULL;
}

// The binary file into the fixups' planes and the sets' maps. False when it is missing, damaged or another one.
static bool read_sidecar(Loader* L, Scene* s, const char* path, uint64_t want_hash) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = size > 0 ? malloc((size_t)size) : NULL;
    bool ok = buf && fread(buf, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(buf);
        return false;
    }
    uint64_t h = 1469598103934665603ull;
    for (long i = 0; i < size; i++) h = (h ^ buf[i]) * 1099511628211ull;
    if (h != want_hash || memcmp(buf, SIDE_MAGIC, 8) != 0) {
        free(buf);
        return false;
    }
    const uint8_t* p = buf + 8;
    const uint8_t* end = buf + size;
    uint32_t ver = rd_u32(&p, end, &ok);
    uint32_t nplanes = rd_u32(&p, end, &ok);
    uint32_t nmaps = rd_u32(&p, end, &ok);
    ok = ok && ver == SIDE_VERSION;
    TexPlane** planes = calloc(nplanes ? nplanes : 1, sizeof *planes);
    ok = ok && planes;
    for (uint32_t i = 0; ok && i < nplanes; i++) {
        uint32_t id = rd_u32(&p, end, &ok);
        if (!ok || p + 4 > end) break;
        int fmt = p[0];
        p += 4;
        uint32_t w = rd_u32(&p, end, &ok), hh = rd_u32(&p, end, &ok), tiles = rd_u32(&p, end, &ok);
        float def[4];
        if (p + 16 > end) {
            ok = false;
            break;
        }
        memcpy(def, p, 16);
        p += 16;
        uint32_t nb = rd_u32(&p, end, &ok);
        if (!ok || id >= nplanes || fmt >= TPF_COUNT || w > TEX_MAX_RES || hh > TEX_MAX_RES || tiles > 1000) {
            ok = false;
            break;
        }
        TexPlane* pl = texplane_create(fmt, (int)w, (int)hh, (int)tiles, def);
        if (!pl) {
            ok = false;
            break;
        }
        planes[id] = pl;
        int total = pl->bw * pl->bh * pl->tiles;
        size_t bytes = texfmt_block_words(fmt) * 4;
        for (uint32_t b = 0; ok && b < nb; b++) {
            uint32_t idx = rd_u32(&p, end, &ok), clen = rd_u32(&p, end, &ok);
            if (!ok || (int)idx >= total || p + clen > end) {
                ok = false;
                break;
            }
            int tile = (int)idx / (pl->bw * pl->bh), r = (int)idx % (pl->bw * pl->bh);
            TexBlock* blk = texplane_block_write(pl, tile, r % pl->bw, r / pl->bw);
            ok = blk && fbx_inflate(p, clen, (uint8_t*)blk->data, bytes);
            p += clen;
        }
    }
    for (uint32_t i = 0; ok && i < nmaps; i++) {
        uint32_t uid = rd_u32(&p, end, &ok), tiles = rd_u32(&p, end, &ok), sset = rd_u32(&p, end, &ok);
        if (!ok || tiles > 1000 || p + sset > end) {
            ok = false;
            break;
        }
        TexMaps* m = calloc(1, sizeof *m);
        if (!m) {
            ok = false;
            break;
        }
        m->refs = 1;
        m->serial = 1;
        if (sset == sizeof m->settings) memcpy(&m->settings, p, sset);
        p += sset;
        m->tiles = calloc(tiles ? tiles : 1, sizeof *m->tiles);
        m->tile_count = (int)tiles;
        for (uint32_t tl = 0; ok && m->tiles && tl < tiles; tl++)
            for (int k = 0; ok && k < MESHMAP_COUNT; k++) {
                uint32_t w = rd_u32(&p, end, &ok), hh = rd_u32(&p, end, &ok), c = rd_u32(&p, end, &ok);
                if (!ok || !w) continue;
                uint32_t clen = rd_u32(&p, end, &ok);
                if (!ok || w > TEX_MAX_RES || hh > TEX_MAX_RES || c > 4 || p + clen > end) {
                    ok = false;
                    break;
                }
                size_t n = (size_t)w * hh * c;
                uint16_t* half = malloc(n * 2);
                TexImage* im = &m->tiles[tl].map[k];
                ok = half && fbx_inflate(p, clen, (uint8_t*)half, n * 2) && teximage_alloc(im, (int)w, (int)hh, (int)c);
                for (size_t q = 0; ok && q < n; q++) im->data[q] = tex_f16_to_f32(half[q]);
                free(half);
                p += clen;
            }
        TexSet* t = set_by_uid(s, uid);
        if (ok && t) {
            texmaps_unref(t->maps);
            t->maps = m;
        } else {
            texmaps_unref(m);
        }
    }
    if (ok)
        for (int i = 0; i < L->nfix; i++) {
            int id = L->fix[i].id;
            if (id < 0 || id >= (int)nplanes || !planes[id]) continue;
            *L->fix[i].slot = id >= 0 ? texplane_copy(planes[id]) : NULL;
        }
    for (uint32_t i = 0; planes && i < nplanes; i++) texplane_free(planes[i]);
    free(planes);
    free(buf);
    return ok;
}

bool texio_load(FILE* f, char** line, size_t* cap, Scene* s, const char* tlend_path, char* warn, size_t warn_cap) {
    double t0 = tl_time_seconds();
    int count = 0;
    unsigned next = 0;
    unsigned long long hash = 0;
    char side_name[512] = "";
    if (sscanf(*line, "texpaint %d %u %llx %511[^\n]", &count, &next, &hash, side_name) < 3 || count < 0 || count > 100000)
        return false;
    TexPaintData* d = texpaint_data(s);
    if (!d) return false;
    Loader L = { f, line, cap, NULL, 0, 0 };
    bool ok = true;
    d->projects = count ? calloc((size_t)count, sizeof *d->projects) : NULL;
    if (count && !d->projects) return false;
    d->cap = count;
    for (int i = 0; ok && i < count; i++) {
        TexProject* p = &d->projects[i];
        unsigned uid;
        int act, sc, bound;
        char tpl[TEX_NAME_LEN] = "";
        ok = want(&L, "tp") && sscanf(*line, "tp %u %d %d %d %63s", &uid, &act, &sc, &bound, tpl) == 5 && sc >= 0 && sc < 4096;
        if (!ok) break;
        p->uid = uid;
        p->active_set = act;
        p->bound = bound != 0;
        snprintf(p->template_id, sizeof p->template_id, "%s", strcmp(tpl, "-") == 0 ? "" : tpl);
        ok = want(&L, "tpo");
        if (!ok) break;
        snprintf(p->object, sizeof p->object, "%s", rest(*line, "tpo"));
        p->sets = calloc(sc ? (size_t)sc : 1, sizeof *p->sets);
        ok = p->sets != NULL;
        d->count = i + 1;
        for (int k = 0; ok && k < sc; k++) {
            ok = load_set(&L, &p->sets[k]);
            p->set_count = k + 1;
        }
        if (p->active_set >= p->set_count) p->active_set = 0;
    }
    ok = ok && want(&L, "tpend");
    d->next_uid = next ? next : d->next_uid;
    if (ok) {
        char side[1100];
        // the binary file next to this .tlend (the name in the block is what it was saved as)
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", tlend_path);
        char* sl = strrchr(dir, '\\');
        char* fs = strrchr(dir, '/');
        if (fs > sl) sl = fs;
        if (sl) sl[1] = '\0';
        else dir[0] = '\0';
        snprintf(side, sizeof side, "%s%s", dir, side_name);
        if (!read_sidecar(&L, s, side, hash)) {
            char alt[1100];
            texio_sidecar_path(tlend_path, alt, sizeof alt);
            if (!read_sidecar(&L, s, alt, hash) && warn)
                snprintf(warn, warn_cap, tr("As texturas pintadas (%s) não foram encontradas ou não combinam com o arquivo."),
                         side_name);
        }
    }
    free(L.fix);
    texio_last_ms = (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

// --- The library's text (texlib.c): layers, effects and fills without texels ---

bool texio_write_layers(FILE* f, const TexLayer* layers, int count) {
    Saver sv = { NULL, 0, 0, 0, true };
    fprintf(f, "tplayers %d\n", count);
    for (int i = 0; i < count; i++) save_layer(f, &sv, &layers[i]);
    return !ferror(f);
}

bool texio_write_effects(FILE* f, const TexEffect* fx, int count) {
    Saver sv = { NULL, 0, 0, 0, true };
    fprintf(f, "tpeffects %d\n", count);
    for (int i = 0; i < count; i++) save_effect(f, &sv, &fx[i]);
    return !ferror(f);
}

bool texio_read_layers(FILE* f, char** line, size_t* cap, TexLayer** out, int* count) {
    *out = NULL;
    *count = 0;
    int n = 0;
    if (!next_line(f, line, cap) || sscanf(*line, "tplayers %d", &n) != 1 || n < 0 || n > 4096) return false;
    TexLayer* l = n ? calloc((size_t)n, sizeof *l) : NULL;
    if (n && !l) return false;
    Loader L = { f, line, cap, NULL, 0, 0 };
    bool ok = true;
    for (int i = 0; ok && i < n; i++) {
        ok = load_layer(&L, &l[i]);
        if (ok) *count = i + 1;
    }
    free(L.fix);
    if (!ok) {
        for (int i = 0; i < *count; i++) texlayer_free(&l[i]);
        free(l);
        *count = 0;
        return false;
    }
    *out = l;
    return true;
}

bool texio_read_effects(FILE* f, char** line, size_t* cap, TexEffect** out, int* count) {
    *out = NULL;
    *count = 0;
    int n = 0;
    if (!next_line(f, line, cap) || sscanf(*line, "tpeffects %d", &n) != 1 || n < 0 || n > 4096) return false;
    TexEffect* e = n ? calloc((size_t)n, sizeof *e) : NULL;
    if (n && !e) return false;
    Loader L = { f, line, cap, NULL, 0, 0 };
    bool ok = true;
    for (int i = 0; ok && i < n; i++) {
        ok = load_effect(&L, &e[i]);
        if (ok) *count = i + 1;
    }
    free(L.fix);
    if (!ok) {
        for (int i = 0; i < *count; i++) texeffect_free(&e[i]);
        free(e);
        *count = 0;
        return false;
    }
    *out = e;
    return true;
}
