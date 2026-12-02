// The .tlend's motion tracking and render layer blocks (v80): clips with their trackers, lens, reconstructions,
// stabilization and look; the view layers. Lines are optional: files without them open as before.
#include "clip_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_common.h"
#include "movieclip.h"
#include "render_layers.h"
#include "scene.h"

static bool rline(FILE* f, char** line, size_t* cap) {
    if (!*line) {
        *cap = 512;
        *line = malloc(*cap);
        if (!*line) return false;
    }
    size_t n = 0;
    for (;;) {
        if (!fgets(*line + n, (int)(*cap - n), f)) {
            if (n == 0) return false;
            break;
        }
        n += strlen(*line + n);
        if (n > 0 && (*line)[n - 1] == '\n') break;
        if (n + 1 >= *cap) {
            char* nl = realloc(*line, *cap * 2);
            if (!nl) return false;
            *line = nl;
            *cap *= 2;
        }
    }
    while (n > 0 && ((*line)[n - 1] == '\n' || (*line)[n - 1] == '\r')) (*line)[--n] = '\0';
    return true;
}

// The text after `skip` space-separated fields
static const char* after_fields(const char* s, int skip) {
    for (int k = 0; k < skip && *s; k++) {
        while (*s && *s != ' ') s++;
        if (*s == ' ') s++;
    }
    return s;
}

static void stored_path(const char* path, const char* blend_path, char* out, size_t cap) {
    char dir[1024] = "";
    if (blend_path && blend_path[0]) io_dirname(blend_path, dir, sizeof dir);
    size_t dl = strlen(dir);
    if (dl && strncmp(path, dir, dl) == 0 && (path[dl] == '/' || path[dl] == '\\'))
        snprintf(out, cap, "//%s", path + dl + 1);
    else snprintf(out, cap, "%s", path);
}

void tracking_save_tlend(FILE* f, const Scene* s, const char* path) {
    const TrackingData* t = s->tracking;
    if (t && t->clip_count > 0) {
        fprintf(f, "tracking %d %d\n", t->clip_count, t->active_clip);
        for (int ci = 0; ci < t->clip_count; ci++) {
            const MovieClip* c = &t->clips[ci];
            fprintf(f, "clip %d %d %d %d %d %d %.9g %d %d %d %s\n", c->source, c->frame_start, c->frame_offset, c->width,
                    c->height, c->frames, c->fps, c->track_count, c->active_track, c->active_object, c->name);
            char sp[TL_CLIP_PATH_LEN + 8];
            stored_path(c->path, path, sp, sizeof sp);
            fprintf(f, "clippath %s\n", sp);
            const ClipCamera* k = &c->camera;
            // "rs" came later (R5: the rolling shutter); older versions read the eleven numbers before it
            // "excl" (B2: the stretches left out of the solve) after it, only when there are: older versions stop at "rs"
            fprintf(f, "clipcam %.9g %.9g %.9g %.9g %d %.9g %.9g %.9g %.9g %.9g %.9g rs %.9g %d", k->sensor_mm, k->focal_mm,
                    k->principal[0], k->principal[1], k->model, k->k[0], k->k[1], k->k[2], k->p[0], k->p[1],
                    k->pixel_aspect, k->rolling_s, k->rolling_axis);
            if (c->excl_count > 0) {
                fprintf(f, " excl %d", c->excl_count);
                for (int e = 0; e < c->excl_count; e++) fprintf(f, " %d %d", c->excl[e][0], c->excl[e][1]);
            }
            fputc('\n', f);
            fprintf(f, "clipset %.9g %.9g %.9g %d %d %d %d %d %d %.9g %.9g %.9g", c->default_pattern_px,
                    c->default_search_px, c->default_min_correlation, c->default_motion, c->default_match,
                    c->default_prepass, c->default_normalize, c->frames_limit, c->detect_count, c->detect_min_distance,
                    c->detect_margin, c->detect_threshold);
            // (B3) " dense 1" at the end only when on: older versions read the 12 values and stop
            if (c->detect_dense) fprintf(f, " dense 1");
            if (c->artake) fprintf(f, " artake 1"); // (B4) the same way
            fputc('\n', f);
            const ClipStabilization* st = &c->stab;
            fprintf(f, "clipstab %d %d %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", st->enabled, st->anchor_frame,
                    st->use_rotation, st->use_scale, st->autoscale, st->influence_loc, st->influence_rot,
                    st->influence_scale, st->target_pos[0], st->target_pos[1], st->target_rot, st->target_scale,
                    st->max_scale);
            const ClipLook* L = &c->look;
            fprintf(f, "cliplook %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
                    L->valid, L->grain[0], L->grain[1], L->grain[2], L->grain_size, L->blur_px, L->white[0], L->white[1],
                    L->white[2], L->black_level, L->sun_dir.x, L->sun_dir.y, L->sun_dir.z, L->sun_strength,
                    L->ambient[0], L->ambient[1], L->ambient[2], L->sun_confidence);
            if (L->hdri_path[0]) fprintf(f, "cliphdri %s\n", L->hdri_path);
            int nobj = 0;
            for (int o = 0; o < TL_TRACK_OBJECTS; o++) nobj += c->objects[o].used;
            fprintf(f, "tobjs %d\n", nobj);
            for (int o = 0; o < TL_TRACK_OBJECTS; o++) {
                const TrackObject* to = &c->objects[o];
                if (!to->used) continue;
                fprintf(f, "tobj %d %d %.9g %.9g %d %d %d", o, to->is_camera, to->scale, to->error, to->keyframe_a,
                        to->keyframe_b, to->cam_count);
                for (int k2 = 0; k2 < 16; k2++) fprintf(f, " %.9g", to->orient.m[k2]);
                fprintf(f, " %s\n", to->name);
                fprintf(f, "tobjname %s\n", to->scene_object_name);
                for (int i = 0; i < to->cam_count; i++) {
                    const ReconCamera* rc = &to->cams[i];
                    fprintf(f, "tc %d", rc->frame);
                    for (int k2 = 0; k2 < 9; k2++) fprintf(f, " %.9g", rc->R[k2]);
                    fprintf(f, " %.9g %.9g %.9g %.9g\n", rc->t.x, rc->t.y, rc->t.z, rc->error);
                }
            }
            for (int i = 0; i < c->track_count; i++) {
                const MovieTrack* tr = &c->tracks[i];
                fprintf(f, "track %d %u %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %s\n", tr->object,
                        tr->flags, tr->motion, tr->match, tr->pattern_px, tr->search_px, tr->min_correlation, tr->weight,
                        tr->color[0], tr->color[1], tr->color[2], tr->bundle.x, tr->bundle.y, tr->bundle.z, tr->error,
                        tr->marker_count, tr->name);
                for (int m = 0; m < tr->marker_count; m++) {
                    const TrackMarker* mk = &tr->markers[m];
                    fprintf(f, "m %d %d %.8g %.8g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.5g\n", mk->frame, mk->flags,
                            mk->pos[0], mk->pos[1], mk->corners[0][0], mk->corners[0][1], mk->corners[1][0],
                            mk->corners[1][1], mk->corners[2][0], mk->corners[2][1], mk->corners[3][0], mk->corners[3][1],
                            mk->correlation);
                }
            }
        }
        fprintf(f, "trackingend\n");
    }
    const ViewLayers* v = s->view_layers;
    if (v) {
        // "crypto" came later (M5b): older versions read the six numbers before it and stop there
        fprintf(f, "viewlayers %d %d %d %.9g %d %d crypto %d %d deep %d volpass %d\n", v->count, v->active, v->ao_samples,
                v->ao_distance, v->shadow_samples, v->matte_aa, v->crypto, v->crypto_levels, v->deep_exr ? 1 : 0, v->pass_volume ? 1 : 0);
        for (int i = 0; i < v->count; i++) {
            const ViewLayer* l = &v->layers[i];
            fprintf(f, "vl %d %d %d %d %d %s\n", l->use, l->mode, l->transparent, l->samples, l->coll_count, l->name);
            for (int k = 0; k < l->coll_count; k++) fprintf(f, "vlc %d %s\n", l->colls[k].flags, l->colls[k].name);
        }
    }
}

#define NEED(cond)                                                                                                        \
    do {                                                                                                                  \
        if (!(cond)) goto fail;                                                                                           \
    } while (0)

bool tracking_load_tlend(FILE* f, char** line, size_t* cap, Scene* s, const char* path) {
    int nclip = 0, active = -1;
    if (sscanf(*line, "tracking %d %d", &nclip, &active) != 2 || nclip < 0 || nclip > 4096) return false;
    TrackingData* td = tracking_ensure(s);
    if (!td) return false;
    char dir[1024] = "";
    if (path && path[0]) io_dirname(path, dir, sizeof dir);
    for (int ci = 0; ci < nclip; ci++) {
        if (td->clip_count == td->clip_cap) {
            int nc = td->clip_cap ? td->clip_cap * 2 : 4;
            MovieClip* n = realloc(td->clips, sizeof *n * (size_t)nc);
            if (!n) return false;
            td->clips = n;
            td->clip_cap = nc;
        }
        MovieClip* c = &td->clips[td->clip_count];
        clip_init(c, "Clip");
        td->clip_count++;
        int ntr = 0, used = 0;
        NEED(rline(f, line, cap));
        NEED(sscanf(*line, "clip %d %d %d %d %d %d %f %d %d %d %n", &c->source, &c->frame_start, &c->frame_offset,
                    &c->width, &c->height, &c->frames, &c->fps, &ntr, &c->active_track, &c->active_object, &used) == 10);
        snprintf(c->name, sizeof c->name, "%s", *line + used);
        NEED(rline(f, line, cap) && strncmp(*line, "clippath ", 9) == 0);
        io_resolve_path(dir, *line + 9, c->path, sizeof c->path);
        ClipCamera* k = &c->camera;
        NEED(rline(f, line, cap));
        NEED(sscanf(*line, "clipcam %f %f %f %f %d %f %f %f %f %f %f", &k->sensor_mm, &k->focal_mm, &k->principal[0],
                    &k->principal[1], &k->model, &k->k[0], &k->k[1], &k->k[2], &k->p[0], &k->p[1], &k->pixel_aspect) == 11);
        k->rolling_s = 0.0f, k->rolling_axis = 0;
        const char* rsp = strstr(*line, " rs ");
        if (rsp && sscanf(rsp, " rs %f %d", &k->rolling_s, &k->rolling_axis) != 2) k->rolling_s = 0.0f, k->rolling_axis = 0;
        c->excl_count = 0;
        const char* exl = strstr(*line, " excl ");
        int nex = 0, used_ex = 0;
        if (exl && sscanf(exl, " excl %d%n", &nex, &used_ex) == 1 && nex > 0 && nex <= TL_CLIP_EXCL) {
            const char* q = exl + used_ex;
            for (int e = 0; e < nex; e++) {
                int a0, b0, u2 = 0;
                if (sscanf(q, " %d %d%n", &a0, &b0, &u2) != 2 || a0 > b0) break;
                c->excl[e][0] = a0, c->excl[e][1] = b0, c->excl_count = e + 1;
                q += u2;
            }
        }
        int dm, dmatch, dpre, dnorm;
        NEED(rline(f, line, cap));
        NEED(sscanf(*line, "clipset %f %f %f %d %d %d %d %d %d %f %f %f", &c->default_pattern_px, &c->default_search_px,
                    &c->default_min_correlation, &dm, &dmatch, &dpre, &dnorm, &c->frames_limit, &c->detect_count,
                    &c->detect_min_distance, &c->detect_margin, &c->detect_threshold) == 12);
        c->detect_dense = strstr(*line, " dense 1") != NULL;
        c->artake = strstr(*line, " artake 1") != NULL;
        c->default_motion = (uint8_t)dm, c->default_match = (uint8_t)dmatch;
        c->default_prepass = dpre != 0, c->default_normalize = dnorm != 0;
        ClipStabilization* st = &c->stab;
        int en, rot, scl, aut;
        NEED(rline(f, line, cap));
        NEED(sscanf(*line, "clipstab %d %d %d %d %d %f %f %f %f %f %f %f %f", &en, &st->anchor_frame, &rot, &scl, &aut,
                    &st->influence_loc, &st->influence_rot, &st->influence_scale, &st->target_pos[0], &st->target_pos[1],
                    &st->target_rot, &st->target_scale, &st->max_scale) == 13);
        st->enabled = en != 0, st->use_rotation = rot != 0, st->use_scale = scl != 0, st->autoscale = aut != 0;
        ClipLook* L = &c->look;
        int valid;
        NEED(rline(f, line, cap));
        NEED(sscanf(*line, "cliplook %d %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", &valid, &L->grain[0],
                    &L->grain[1], &L->grain[2], &L->grain_size, &L->blur_px, &L->white[0], &L->white[1], &L->white[2],
                    &L->black_level, &L->sun_dir.x, &L->sun_dir.y, &L->sun_dir.z, &L->sun_strength, &L->ambient[0],
                    &L->ambient[1], &L->ambient[2], &L->sun_confidence) == 18);
        L->valid = valid != 0;
        NEED(rline(f, line, cap));
        if (strncmp(*line, "cliphdri ", 9) == 0) {
            snprintf(L->hdri_path, sizeof L->hdri_path, "%s", *line + 9);
            NEED(rline(f, line, cap));
        }
        int nobj = 0;
        NEED(sscanf(*line, "tobjs %d", &nobj) == 1 && nobj >= 0 && nobj <= TL_TRACK_OBJECTS);
        c->objects[0].used = false;
        for (int o = 0; o < nobj; o++) {
            int idx, is_cam, ka, kb, ncam;
            float scale, error;
            NEED(rline(f, line, cap));
            NEED(sscanf(*line, "tobj %d %d %f %f %d %d %d %n", &idx, &is_cam, &scale, &error, &ka, &kb, &ncam, &used) == 7);
            NEED(idx >= 0 && idx < TL_TRACK_OBJECTS && ncam >= 0);
            TrackObject* to = &c->objects[idx];
            memset(to, 0, sizeof *to);
            to->used = true;
            to->is_camera = is_cam != 0;
            to->scale = scale, to->error = error, to->keyframe_a = ka, to->keyframe_b = kb;
            to->scene_object = -1;
            const char* p = *line + used;
            for (int m = 0; m < 16; m++) {
                char* e;
                to->orient.m[m] = strtof(p, &e);
                NEED(e != p);
                p = e;
                while (*p == ' ') p++;
            }
            snprintf(to->name, sizeof to->name, "%s", p);
            NEED(rline(f, line, cap) && strncmp(*line, "tobjname", 8) == 0);
            snprintf(to->scene_object_name, sizeof to->scene_object_name, "%s", after_fields(*line, 1));
            if (ncam) {
                to->cams = malloc(sizeof(ReconCamera) * (size_t)ncam);
                NEED(to->cams);
                to->cam_cap = ncam;
            }
            for (int i = 0; i < ncam; i++) {
                ReconCamera* rc = &to->cams[i];
                NEED(rline(f, line, cap));
                NEED(sscanf(*line, "tc %d %f %f %f %f %f %f %f %f %f %f %f %f %f", &rc->frame, &rc->R[0], &rc->R[1],
                            &rc->R[2], &rc->R[3], &rc->R[4], &rc->R[5], &rc->R[6], &rc->R[7], &rc->R[8], &rc->t.x,
                            &rc->t.y, &rc->t.z, &rc->error) == 14);
                to->cam_count = i + 1;
            }
        }
        if (!c->objects[0].used) { // a camera object always exists
            TrackObject tmp = c->objects[0];
            (void)tmp;
            c->objects[0].used = true;
            c->objects[0].is_camera = true;
            c->objects[0].scale = 1;
            c->objects[0].error = -1;
            c->objects[0].orient = mat4_identity();
            snprintf(c->objects[0].name, sizeof c->objects[0].name, "Camera");
        }
        if (ntr) {
            c->tracks = calloc((size_t)ntr, sizeof(MovieTrack));
            NEED(c->tracks);
            c->track_cap = ntr;
        }
        for (int i = 0; i < ntr; i++) {
            MovieTrack* tr = &c->tracks[i];
            int mot, mat, nm;
            unsigned flags;
            NEED(rline(f, line, cap));
            NEED(sscanf(*line, "track %d %u %d %d %f %f %f %f %f %f %f %f %f %f %f %d %n", &tr->object, &flags, &mot, &mat,
                        &tr->pattern_px, &tr->search_px, &tr->min_correlation, &tr->weight, &tr->color[0], &tr->color[1],
                        &tr->color[2], &tr->bundle.x, &tr->bundle.y, &tr->bundle.z, &tr->error, &nm, &used) == 16);
            NEED(nm >= 0 && tr->object >= 0 && tr->object < TL_TRACK_OBJECTS);
            tr->flags = flags, tr->motion = (uint8_t)mot, tr->match = (uint8_t)mat;
            snprintf(tr->name, sizeof tr->name, "%s", *line + used);
            c->track_count = i + 1;
            if (nm) {
                tr->markers = malloc(sizeof(TrackMarker) * (size_t)nm);
                NEED(tr->markers);
                tr->marker_cap = nm;
            }
            for (int m = 0; m < nm; m++) {
                TrackMarker* mk = &tr->markers[m];
                int mf;
                NEED(rline(f, line, cap));
                NEED(sscanf(*line, "m %d %d %f %f %f %f %f %f %f %f %f %f %f", &mk->frame, &mf, &mk->pos[0], &mk->pos[1],
                            &mk->corners[0][0], &mk->corners[0][1], &mk->corners[1][0], &mk->corners[1][1],
                            &mk->corners[2][0], &mk->corners[2][1], &mk->corners[3][0], &mk->corners[3][1],
                            &mk->correlation) == 13);
                mk->flags = (uint8_t)mf;
                tr->marker_count = m + 1;
            }
        }
    }
    NEED(rline(f, line, cap) && strcmp(*line, "trackingend") == 0);
    td->active_clip = active >= -1 && active < td->clip_count ? active : -1;
    return true;
fail:
    return false;
}

bool viewlayers_load_tlend(FILE* f, char** line, size_t* cap, Scene* s) {
    ViewLayers* v = view_layers_ensure(s);
    if (!v) return false;
    int n = 0;
    if (sscanf(*line, "viewlayers %d %d %d %f %d %d", &n, &v->active, &v->ao_samples, &v->ao_distance,
               &v->shadow_samples, &v->matte_aa) != 6 ||
        n < 1 || n > TL_VIEW_LAYERS)
        return false;
    v->crypto = 0;
    v->crypto_levels = 6;
    const char* cr = strstr(*line, " crypto ");
    int ck = 0, cl = 6;
    if (cr && sscanf(cr, " crypto %d %d", &ck, &cl) == 2) {
        v->crypto = (uint8_t)(ck & 7);
        v->crypto_levels = cl < 2 ? 2 : cl > 10 ? 10 : cl;
    }
    const char* dp = strstr(*line, " deep ");
    int dv = 0;
    v->deep_exr = dp && sscanf(dp, " deep %d", &dv) == 1 && dv != 0;
    const char* vp = strstr(*line, " volpass ");
    int vv = 0;
    v->pass_volume = vp && sscanf(vp, " volpass %d", &vv) == 1 && vv != 0;
    v->count = n;
    for (int i = 0; i < n; i++) {
        ViewLayer* l = &v->layers[i];
        memset(l, 0, sizeof *l);
        int use, mode, tr, used = 0;
        if (!rline(f, line, cap) ||
            sscanf(*line, "vl %d %d %d %d %d %n", &use, &mode, &tr, &l->samples, &l->coll_count, &used) != 5 ||
            l->coll_count < 0 || l->coll_count > TL_VIEW_LAYER_COLLS)
            return false;
        l->use = use != 0, l->mode = (uint8_t)(mode >= 0 && mode < VL_MODE_COUNT ? mode : 0), l->transparent = tr != 0;
        snprintf(l->name, sizeof l->name, "%s", *line + used);
        for (int k = 0; k < l->coll_count; k++) {
            int fl, u2 = 0;
            if (!rline(f, line, cap) || sscanf(*line, "vlc %d %n", &fl, &u2) != 1) return false;
            l->colls[k].flags = (uint8_t)fl;
            snprintf(l->colls[k].name, sizeof l->colls[k].name, "%s", *line + u2);
        }
    }
    if (v->active < 0 || v->active >= v->count) v->active = 0;
    return true;
}
