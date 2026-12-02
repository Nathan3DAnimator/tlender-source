// Movie clips of a .blend (Blender's MovieClip with its MovieTracking) into the import scene's tracking (movieclip.h):
// the footage (path, start frame, offset, the last frame size), the tracking camera (sensor, focal length, optical
// center, the Polynomial / Divide / Brown lens models), the tracking objects with their tracks (markers per frame:
// position, pattern corners, disabled / tracked; bundles, error, color, weight, the motion model) and their solved
// cameras (MovieReconstructedCamera: camera-to-scene matrices, kept as Tlender's world -> camera rotation and
// translation with an identity orientation, so the solved camera is Blender's matrix as it is: the Camera Solver
// constraint puts the owner's own transform before it, as Blender does). The scene's active clip is Scene.clip.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "movieclip.h"
#include "video_in.h"

// DNA values (DNA_tracking_types.h, DNA_movieclip_types.h)
enum { MCLIP_SRC_SEQUENCE = 1, MCLIP_SRC_MOVIE = 2 };
enum { TRACKING_OBJECT_CAMERA = 1 << 0 };
enum { TRACK_DNA_SELECT = 1 << 0, TRACK_DNA_HAS_BUNDLE = 1 << 1, TRACK_DNA_HIDDEN = 1 << 5, TRACK_DNA_LOCKED = 1 << 6,
       TRACK_DNA_USE_2D_STAB = 1 << 8, TRACK_DNA_USE_2D_STAB_ROT = 1 << 12 };
enum { MARKER_DNA_DISABLED = 1 << 0, MARKER_DNA_TRACKED = 1 << 1 };
enum { DNA_TRACK_MOTION_2D_LOC = 0, DNA_TRACK_MOTION_2D_ROT = 1, DNA_TRACK_MOTION_2D_LOCSCALE = 2,
       DNA_TRACK_MOTION_2D_AFFINE = 3, DNA_TRACK_MOTION_2D_PERSPECTIVE = 4, DNA_TRACK_MOTION_2D_LOCROTSCALE = 5,
       DNA_TRACK_MOTION_2D_LOCROT = 6 };
enum { DNA_DISTORTION_POLYNOMIAL = 0, DNA_DISTORTION_DIVISION = 1, DNA_DISTORTION_NUKE = 2, DNA_DISTORTION_BROWN = 3 };

static int motion_model(int dna) {
    switch (dna) {
    case DNA_TRACK_MOTION_2D_PERSPECTIVE: return TRACK_MOTION_PERSPECTIVE;
    case DNA_TRACK_MOTION_2D_AFFINE: return TRACK_MOTION_AFFINE;
    case DNA_TRACK_MOTION_2D_LOCROTSCALE: return TRACK_MOTION_LOC_ROT_SCALE;
    case DNA_TRACK_MOTION_2D_LOCSCALE: return TRACK_MOTION_LOC_SCALE;
    case DNA_TRACK_MOTION_2D_LOCROT: return TRACK_MOTION_LOC_ROT;
    default: return TRACK_MOTION_LOC;
    }
}

// A solved camera of Blender (camera -> scene, column-major) as Tlender's (world -> camera rows: right, down, forward)
static void recon_camera(BlendRef rc, ReconCamera* out) {
    float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    blend_floats(rc, "mat", m, 16);
    out->frame = blend_int(rc, "framenr", 1);
    out->error = blend_float(rc, "error", 0.0f);
    vec3 ax[3];
    for (int k = 0; k < 3; k++) {
        vec3 a = v3(m[k * 4 + 0], m[k * 4 + 1], m[k * 4 + 2]);
        float l = sqrtf(v3_dot(a, a));
        ax[k] = l > 1e-12f ? v3_scale(a, 1.0f / l) : a;
    }
    vec3 rows[3] = { ax[0], v3_scale(ax[1], -1.0f), v3_scale(ax[2], -1.0f) }; // right, down (-up), forward (-back)
    vec3 C = v3(m[12], m[13], m[14]);
    for (int r = 0; r < 3; r++) {
        out->R[r * 3 + 0] = rows[r].x, out->R[r * 3 + 1] = rows[r].y, out->R[r * 3 + 2] = rows[r].z;
    }
    out->t = v3(-v3_dot(rows[0], C), -v3_dot(rows[1], C), -v3_dot(rows[2], C));
}

static void read_reconstruction(BlendRef rec, TrackObject* o) {
    int n = blend_int(rec, "camnr", 0);
    if (n <= 0) return;
    ReconCamera* cams = calloc((size_t)n, sizeof *cams);
    if (!cams) return;
    int k = 0;
    for (int i = 0; i < n; i++) {
        BlendRef rc = blend_deref_index(rec, "cameras", (size_t)i);
        if (!blend_ok(rc)) break;
        recon_camera(rc, &cams[k++]);
    }
    o->cams = cams;
    o->cam_count = o->cam_cap = k;
    o->error = blend_float(rec, "error", -1.0f);
    o->orient = mat4_identity(); // Blender's solution is in the scene already (its object transform does the rest)
}

static void read_tracks(Ctx* c, BlendRef first, MovieClip* clip, int object, float w, float h) {
    for (BlendRef tr = first; blend_ok(tr); tr = blend_list_next(tr)) {
        if (clip->track_count == clip->track_cap) {
            int nc = clip->track_cap ? clip->track_cap * 2 : 16;
            MovieTrack* nt = realloc(clip->tracks, sizeof *nt * (size_t)nc);
            if (!nt) return;
            clip->tracks = nt;
            clip->track_cap = nc;
        }
        MovieTrack* t = &clip->tracks[clip->track_count++];
        memset(t, 0, sizeof *t);
        blend_str(tr, "name", t->name, sizeof t->name);
        t->object = object;
        int fl = blend_int(tr, "flag", 0);
        if (fl & TRACK_DNA_SELECT) t->flags |= TRACK_SELECTED;
        if (fl & TRACK_DNA_HAS_BUNDLE) t->flags |= TRACK_HAS_BUNDLE;
        if (fl & TRACK_DNA_HIDDEN) t->flags |= TRACK_HIDDEN;
        if (fl & TRACK_DNA_LOCKED) t->flags |= TRACK_LOCKED;
        if (fl & TRACK_DNA_USE_2D_STAB) t->flags |= TRACK_STAB_LOC;
        if (fl & TRACK_DNA_USE_2D_STAB_ROT) t->flags |= TRACK_STAB_ROT;
        float b[3] = { 0, 0, 0 };
        blend_floats(tr, "bundle_pos", b, 3);
        t->bundle = v3(b[0], b[1], b[2]);
        t->error = blend_float(tr, "error", 0.0f);
        t->color[0] = t->color[1] = t->color[2] = 0.0f;
        blend_floats(tr, "color", t->color, 3);
        t->weight = blend_float(tr, "weight", 1.0f);
        t->min_correlation = blend_float(tr, "minimum_correlation", 0.75f);
        t->motion = (uint8_t)motion_model(blend_int(tr, "motion_model", 0));
        t->match = (uint8_t)(blend_int(tr, "pattern_match", 0) == 1 ? TRACK_MATCH_PREVIOUS : TRACK_MATCH_KEYFRAME);
        int n = blend_int(tr, "markersnr", 0);
        t->markers = n > 0 ? calloc((size_t)n, sizeof *t->markers) : NULL;
        t->marker_cap = t->markers ? n : 0;
        float pat = 0.0f, search = 0.0f;
        for (int i = 0; t->markers && i < n; i++) {
            BlendRef mk = blend_deref_index(tr, "markers", (size_t)i);
            if (!blend_ok(mk)) break;
            TrackMarker* m = &t->markers[t->marker_count++];
            m->frame = blend_int(mk, "framenr", 1);
            blend_floats(mk, "pos", m->pos, 2);
            blend_floats(mk, "pattern_corners", &m->corners[0][0], 8);
            int mf = blend_int(mk, "flag", 0);
            m->flags = (uint8_t)(((mf & MARKER_DNA_DISABLED) ? MARKER_DISABLED : 0) | ((mf & MARKER_DNA_TRACKED) ? MARKER_TRACKED : 0));
            m->correlation = 1.0f;
            if (i == 0) { // the sizes in pixels from the first marker's pattern and search area
                float smin[2] = { 0, 0 }, smax[2] = { 0, 0 };
                blend_floats(mk, "search_min", smin, 2);
                blend_floats(mk, "search_max", smax, 2);
                pat = fabsf(m->corners[1][0] - m->corners[0][0]) * w;
                search = fabsf(smax[0] - smin[0]) * w;
            }
        }
        (void)h;
        t->pattern_px = pat > 1.0f ? pat : clip->default_pattern_px;
        t->search_px = search > 1.0f ? search : clip->default_search_px;
    }
    (void)c;
}

static void read_camera(BlendRef tc, MovieClip* clip, float w, float h, BlendImport* imp) {
    ClipCamera* k = &clip->camera;
    k->sensor_mm = blend_float(tc, "sensor_width", 36.0f);
    k->pixel_aspect = blend_float(tc, "pixel_aspect", 1.0f);
    float focal_px = blend_float(tc, "focal", 0.0f); // Blender keeps the focal length in pixels
    k->focal_mm = w > 0.0f && focal_px > 0.0f ? focal_px * k->sensor_mm / w : 0.0f;
    float pp[2] = { 0, 0 };
    if (blend_has(tc, "principal_point")) { // normalized, -1..1 from the frame's center (y up)
        blend_floats(tc, "principal_point", pp, 2);
        k->principal[0] = w > 0.0f ? (pp[0] + 1.0f) * 0.5f * w : -1.0f;
        k->principal[1] = h > 0.0f ? (1.0f - (pp[1] + 1.0f) * 0.5f) * h : -1.0f;
    } else { // pixels from the bottom left (older files)
        blend_floats(tc, "principal", pp, 2);
        k->principal[0] = w > 0.0f ? pp[0] : -1.0f;
        k->principal[1] = h > 0.0f ? h - pp[1] : -1.0f;
    }
    int model = blend_int(tc, "distortion_model", 0);
    if (model == DNA_DISTORTION_DIVISION) {
        k->model = LENS_DIVISION;
        k->k[0] = blend_float(tc, "division_k1", 0.0f), k->k[1] = blend_float(tc, "division_k2", 0.0f);
    } else if (model == DNA_DISTORTION_BROWN) {
        k->model = LENS_BROWN;
        k->k[0] = blend_float(tc, "brown_k1", 0.0f), k->k[1] = blend_float(tc, "brown_k2", 0.0f), k->k[2] = blend_float(tc, "brown_k3", 0.0f);
        k->p[0] = blend_float(tc, "brown_p1", 0.0f), k->p[1] = blend_float(tc, "brown_p2", 0.0f);
        if (blend_float(tc, "brown_k4", 0.0f) != 0.0f) bi_lost(imp, "clip", clip->name, "k4 da lente Brown ignorado");
    } else {
        k->model = LENS_POLYNOMIAL;
        k->k[0] = blend_float(tc, "k1", 0.0f), k->k[1] = blend_float(tc, "k2", 0.0f), k->k[2] = blend_float(tc, "k3", 0.0f);
        if (model == DNA_DISTORTION_NUKE) bi_lost(imp, "clip", clip->name, "lente Nuke lida como polinomial sem distorção");
        if (model == DNA_DISTORTION_NUKE) k->k[0] = k->k[1] = k->k[2] = 0.0f;
    }
}

void bi_movie_clips(Ctx* c) {
    BlendImport* imp = c->imp;
    BlendRef scene_clip = blend_deref(c->scene, "clip");
    for (int b = 0; b < c->f->block_count; b++) {
        if (c->f->blocks[b].code != BLEND_CODE('M', 'C', 0, 0)) continue;
        BlendRef mc = blend_ref_block(c->f, &c->f->blocks[b], 0);
        if (!blend_is(mc, "MovieClip")) continue;
        TrackingData* td = tracking_ensure(c->s);
        if (!td) return;
        if (td->clip_count == td->clip_cap) {
            int nc = td->clip_cap ? td->clip_cap * 2 : 4;
            MovieClip* n = realloc(td->clips, sizeof *n * (size_t)nc);
            if (!n) return;
            td->clips = n;
            td->clip_cap = nc;
        }
        MovieClip* clip = &td->clips[td->clip_count];
        char name[BLEND_NAME_LEN];
        bi_id_name(mc, name, sizeof name);
        clip_init(clip, name);
        char stored[1024];
        blend_str(mc, "name", stored, sizeof stored); // MovieClip.name is its file
        bi_abs_path(c, stored, clip->path, sizeof clip->path);
        clip->source = blend_int(mc, "source", MCLIP_SRC_MOVIE) == MCLIP_SRC_SEQUENCE ? VIDEO_SEQUENCE : VIDEO_MOVIE;
        clip->frame_start = blend_int(mc, "start_frame", 1);
        clip->frame_offset = blend_int(mc, "frame_offset", 0);
        int size[2] = { 0, 0 };
        size[0] = (int)blend_num(mc, "lastsize", 0, 0);
        size[1] = (int)blend_num(mc, "lastsize", 1, 0);
        clip->width = size[0], clip->height = size[1];
        clip->frames = blend_int(mc, "len", 0);
        float w = (float)size[0], h = (float)size[1];
        BlendRef tracking = blend_member(mc, "tracking");
        read_camera(blend_member(tracking, "camera"), clip, w, h, imp);
        // The tracking objects: the camera's first (index 0), the moving objects after it
        int next = 1;
        bool camera_done = false;
        for (BlendRef to = blend_list_first(tracking, "objects"); blend_ok(to); to = blend_list_next(to)) {
            bool is_cam = (blend_int(to, "flag", 0) & TRACKING_OBJECT_CAMERA) != 0;
            int oi = is_cam && !camera_done ? 0 : next < TL_TRACK_OBJECTS ? next++ : -1;
            if (oi < 0) {
                bi_lost(imp, "clip", clip->name, "objeto de rastreamento a mais ignorado");
                continue;
            }
            if (oi == 0) camera_done = true;
            TrackObject* o = &clip->objects[oi];
            if (oi > 0) {
                memset(o, 0, sizeof *o);
                o->used = true;
                o->orient = mat4_identity();
                o->scene_object = -1;
            }
            blend_str(to, "name", o->name, sizeof o->name);
            o->is_camera = oi == 0;
            o->scale = blend_float(to, "scale", 1.0f);
            o->keyframe_a = blend_int(to, "keyframe1", 0);
            o->keyframe_b = blend_int(to, "keyframe2", 0);
            BlendRef tracks = blend_list_first(to, "tracks");
            if (oi == 0 && !blend_ok(tracks)) tracks = blend_list_first(tracking, "tracks"); // older files
            read_tracks(c, tracks, clip, oi, w, h);
            BlendRef rec = blend_member(to, "reconstruction");
            if (oi == 0 && blend_int(rec, "camnr", 0) <= 0) rec = blend_member(tracking, "reconstruction"); // older files
            read_reconstruction(rec, o);
        }
        if (!camera_done) { // a file without tracking objects (before 2.62): the camera's tracks and solution
            read_tracks(c, blend_list_first(tracking, "tracks"), clip, 0, w, h);
            read_reconstruction(blend_member(tracking, "reconstruction"), &clip->objects[0]);
        }
        if (blend_ok(blend_list_first(tracking, "plane_tracks")))
            bi_lost(imp, "clip", clip->name, "plane tracks ignorados");
        if (mc.p == scene_clip.p) td->active_clip = td->clip_count;
        td->clip_count++;
        imp->tracking_clips++;
    }
}

int bi_clip_index(Ctx* c, BlendRef clip) {
    const TrackingData* td = c->s->tracking;
    if (!td || !blend_ok(clip)) return -1;
    char name[BLEND_NAME_LEN];
    bi_id_name(clip, name, sizeof name);
    for (int i = 0; i < td->clip_count; i++)
        if (strcmp(td->clips[i].name, name) == 0) return i;
    return -1;
}
