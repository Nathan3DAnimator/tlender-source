// Movie clips and the Camera Solver into a .blend (the importer's counterpart: blend_import_clip.c). Blender's template
// files have no MovieClip, so the blocks are made from the target version's SDNA (bw_new_id / bw_new) with the values
// Blender's BKE_tracking_settings_init gives a new clip, then the Tlender clip's footage, camera, tracking objects,
// tracks with their markers and the solved cameras (Tlender's world -> camera rotation and translation back to
// Blender's camera -> scene matrix through the object's orientation).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "blend_export_internal.h"
#include "movieclip.h"
#include "track_scene.h"
#include "video_in.h"

enum { MCLIP_SRC_SEQUENCE = 1, MCLIP_SRC_MOVIE = 2 };
enum { TRACKING_OBJECT_CAMERA = 1 << 0 };
enum { TRACK_DNA_SELECT = 1 << 0, TRACK_DNA_HAS_BUNDLE = 1 << 1, TRACK_DNA_HIDDEN = 1 << 5, TRACK_DNA_LOCKED = 1 << 6,
       TRACK_DNA_USE_2D_STAB = 1 << 8, TRACK_DNA_USE_2D_STAB_ROT = 1 << 12 };
enum { MARKER_DNA_DISABLED = 1 << 0, MARKER_DNA_TRACKED = 1 << 1 };
enum { DNA_DISTORTION_POLYNOMIAL = 0, DNA_DISTORTION_DIVISION = 1, DNA_DISTORTION_BROWN = 3 };
enum { RECONSTRUCTION_SOLVED = 1 << 0 };

static int dna_motion(int m) {
    switch (m) {
    case TRACK_MOTION_PERSPECTIVE: return 4;
    case TRACK_MOTION_AFFINE: return 3;
    case TRACK_MOTION_LOC_ROT_SCALE: return 5;
    case TRACK_MOTION_LOC_SCALE: return 2;
    case TRACK_MOTION_LOC_ROT: return 6;
    default: return 0;
    }
}

static void write_tracks(Exp* e, BwRef owner, const MovieClip* c, int object) {
    BlendWriter* w = &e->w;
    float W = c->width > 0 ? (float)c->width : 1920.0f;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != object) continue;
        BwRef tr = bw_new(w, "MovieTrackingTrack", 1);
        bw_set_str(tr, "name", t->name);
        int fl = 0;
        if (t->flags & TRACK_SELECTED) fl |= TRACK_DNA_SELECT;
        if (t->flags & TRACK_HAS_BUNDLE) fl |= TRACK_DNA_HAS_BUNDLE;
        if (t->flags & TRACK_HIDDEN) fl |= TRACK_DNA_HIDDEN;
        if (t->flags & TRACK_LOCKED) fl |= TRACK_DNA_LOCKED;
        if (t->flags & TRACK_STAB_LOC) fl |= TRACK_DNA_USE_2D_STAB;
        if (t->flags & TRACK_STAB_ROT) fl |= TRACK_DNA_USE_2D_STAB_ROT;
        bw_set_i(tr, "flag", fl);
        bw_set_i(tr, "pat_flag", fl & TRACK_DNA_SELECT);
        bw_set_i(tr, "search_flag", fl & TRACK_DNA_SELECT);
        bw_set_fv(tr, "bundle_pos", &t->bundle.x, 3);
        bw_set_f(tr, "error", t->error);
        bw_set_fv(tr, "color", t->color, 3);
        bw_set_f(tr, "weight", t->weight > 0 ? t->weight : 1.0f);
        bw_set_f(tr, "weight_stab", 1.0f);
        bw_set_f(tr, "minimum_correlation", t->min_correlation);
        bw_set_i(tr, "motion_model", dna_motion(t->motion));
        bw_set_i(tr, "pattern_match", t->match == TRACK_MATCH_PREVIOUS ? 1 : 0);
        bw_set_i(tr, "algorithm_flag", 1); // TRACK_ALGORITHM_FLAG_USE_BRUTE
        float half_s = 0.5f * (t->search_px > 0 ? t->search_px : 71.0f) / W;
        if (t->marker_count > 0) {
            BwRef mk = bw_new(w, "MovieTrackingMarker", (size_t)t->marker_count);
            for (int m = 0; m < t->marker_count; m++) {
                BwRef me = bw_elem(mk, (size_t)m);
                const TrackMarker* tm = &t->markers[m];
                bw_set_fv(me, "pos", tm->pos, 2);
                bw_set_fv(me, "pattern_corners", &tm->corners[0][0], 8);
                float smin[2] = { -half_s, -half_s }, smax[2] = { half_s, half_s };
                bw_set_fv(me, "search_min", smin, 2);
                bw_set_fv(me, "search_max", smax, 2);
                bw_set_i(me, "framenr", tm->frame);
                bw_set_i(me, "flag", ((tm->flags & MARKER_DISABLED) ? MARKER_DNA_DISABLED : 0) | ((tm->flags & MARKER_TRACKED) ? MARKER_DNA_TRACKED : 0));
            }
            bw_set_ptr(tr, "markers", 0, mk.addr);
            bw_set_i(tr, "markersnr", t->marker_count);
        }
        bw_list_append(owner, "tracks", tr);
    }
}

// The solved cameras as Blender's matrices (camera -> scene; the Tlender's orientation folded in)
static void write_reconstruction(Exp* e, BwRef rec, const MovieClip* c, const TrackObject* o) {
    if (!o->cam_count) return;
    BwRef cams = bw_new(&e->w, "MovieReconstructedCamera", (size_t)o->cam_count);
    for (int i = 0; i < o->cam_count; i++) {
        BwRef rc = bw_elem(cams, (size_t)i);
        mat4 m;
        if (!track_camera_world(c, (float)o->cams[i].frame, &m)) m = mat4_identity();
        bw_set_i(rc, "framenr", o->cams[i].frame);
        bw_set_f(rc, "error", o->cams[i].error);
        bw_set_fv(rc, "mat", m.m, 16);
    }
    bw_set_ptr(rec, "cameras", 0, cams.addr);
    bw_set_i(rec, "camnr", o->cam_count);
    bw_set_i(rec, "flag", RECONSTRUCTION_SOLVED);
    bw_set_f(rec, "error", o->error > 0 ? o->error : 0.0f);
}

static uint64_t write_clip(Exp* e, const MovieClip* c) {
    BlendWriter* w = &e->w;
    BwRef mc = bw_new_id(w, BLEND_CODE('M', 'C', 0, 0), "MovieClip");
    if (!bw_ok(mc)) return 0;
    bw_set_id_name(mc, "MC", c->name);
    bw_set_i(bw_member(mc, "id"), "us", 1); // used (a constraint, a background): kept when Blender saves
    bw_set_str(mc, "name", c->path);
    bw_set_i(mc, "source", c->source == VIDEO_SEQUENCE ? MCLIP_SRC_SEQUENCE : MCLIP_SRC_MOVIE);
    bw_set_num(mc, "lastsize", 0, c->width);
    bw_set_num(mc, "lastsize", 1, c->height);
    bw_set_f(mc, "aspx", 1.0f);
    bw_set_f(mc, "aspy", 1.0f);
    bw_set_i(mc, "len", c->frames);
    bw_set_i(mc, "start_frame", c->frame_start);
    bw_set_i(mc, "frame_offset", c->frame_offset);
    bw_set_str(bw_member(mc, "colorspace_settings"), "name", "sRGB");
    BwRef tk = bw_member(mc, "tracking");
    BwRef st = bw_member(tk, "settings"); // BKE_tracking_settings_init
    bw_set_i(st, "default_motion_model", dna_motion(c->default_motion));
    bw_set_f(st, "default_minimum_correlation", c->default_min_correlation);
    bw_set_i(st, "default_pattern_size", (int)c->default_pattern_px);
    bw_set_i(st, "default_search_size", (int)c->default_search_px);
    bw_set_i(st, "default_algorithm_flag", c->default_prepass ? 1 : 0);
    bw_set_f(st, "default_weight", 1.0f);
    bw_set_f(st, "dist", 1.0f);
    bw_set_f(st, "object_distance", 1.0f);
    bw_set_i(st, "keyframe1", c->objects[0].keyframe_a > 0 ? c->objects[0].keyframe_a : 1);
    bw_set_i(st, "keyframe2", c->objects[0].keyframe_b > 0 ? c->objects[0].keyframe_b : 30);
    BwRef stab = bw_member(tk, "stabilization");
    bw_set_f(stab, "locinf", c->stab.influence_loc);
    bw_set_f(stab, "rotinf", c->stab.influence_rot);
    bw_set_f(stab, "scaleinf", c->stab.influence_scale);
    bw_set_f(stab, "maxscale", c->stab.max_scale);
    bw_set_f(stab, "scale", 1.0f);
    bw_set_f(stab, "target_scale", c->stab.target_scale);
    bw_set_i(stab, "anchor_frame", c->stab.anchor_frame);
    BwRef cam = bw_member(tk, "camera");
    const ClipCamera* k = &c->camera;
    float W = (float)(c->width > 0 ? c->width : 1), H = (float)(c->height > 0 ? c->height : 1);
    bw_set_f(cam, "sensor_width", k->sensor_mm);
    bw_set_f(cam, "pixel_aspect", k->pixel_aspect > 0 ? k->pixel_aspect : 1.0f);
    bw_set_f(cam, "focal", k->focal_mm > 0 && k->sensor_mm > 0 ? k->focal_mm * W / k->sensor_mm : 0.0f);
    bw_set_i(cam, "units", 1); // CAMERA_UNITS_MM
    float cx = k->principal[0] >= 0 ? k->principal[0] : 0.5f * W, cy = k->principal[1] >= 0 ? k->principal[1] : 0.5f * H;
    float pp[2] = { cx / W * 2.0f - 1.0f, (1.0f - cy / H) * 2.0f - 1.0f }, ppx[2] = { cx, H - cy };
    bw_set_fv(cam, "principal_point", pp, 2);
    bw_set_fv(cam, "principal", ppx, 2);
    if (k->model == LENS_DIVISION) {
        bw_set_i(cam, "distortion_model", DNA_DISTORTION_DIVISION);
        bw_set_f(cam, "division_k1", k->k[0]);
        bw_set_f(cam, "division_k2", k->k[1]);
    } else if (k->model == LENS_BROWN) {
        bw_set_i(cam, "distortion_model", DNA_DISTORTION_BROWN);
        bw_set_f(cam, "brown_k1", k->k[0]);
        bw_set_f(cam, "brown_k2", k->k[1]);
        bw_set_f(cam, "brown_k3", k->k[2]);
        bw_set_f(cam, "brown_p1", k->p[0]);
        bw_set_f(cam, "brown_p2", k->p[1]);
    } else {
        bw_set_i(cam, "distortion_model", DNA_DISTORTION_POLYNOMIAL);
        bw_set_f(cam, "k1", k->k[0]);
        bw_set_f(cam, "k2", k->k[1]);
        bw_set_f(cam, "k3", k->k[2]);
    }
    int n = 0;
    for (int oi = 0; oi < TL_TRACK_OBJECTS; oi++) {
        const TrackObject* o = &c->objects[oi];
        if (!o->used) continue;
        BwRef to = bw_new(w, "MovieTrackingObject", 1);
        bw_set_str(to, "name", o->name[0] ? o->name : "Camera");
        bw_set_i(to, "flag", oi == 0 ? TRACKING_OBJECT_CAMERA : 0);
        bw_set_f(to, "scale", o->scale > 0 ? o->scale : 1.0f);
        bw_set_i(to, "keyframe1", o->keyframe_a > 0 ? o->keyframe_a : 1);
        bw_set_i(to, "keyframe2", o->keyframe_b > 0 ? o->keyframe_b : 30);
        write_tracks(e, to, c, oi);
        write_reconstruction(e, bw_member(to, "reconstruction"), c, o);
        bw_list_append(tk, "objects", to);
        n++;
    }
    bw_set_i(tk, "objectnr", 0);
    bw_set_i(tk, "tot_object", n);
    return mc.addr;
}

void exp_write_clips(Exp* e) {
    const TrackingData* td = e->s->tracking;
    int group = bw_group(&e->w);
    for (int i = 0; td && i < td->clip_count && i < EXP_MAX_CLIPS; i++) {
        e->clip_addr[i] = write_clip(e, &td->clips[i]);
        if (e->clip_addr[i]) e->rep->clips++;
    }
    bw_set_group_index(&e->w, group);
}

uint64_t exp_clip_addr(Exp* e, const char* name, bool active) {
    const TrackingData* td = e->s->tracking;
    if (!td) return 0;
    if (active || !name || !name[0]) return td->active_clip >= 0 && td->active_clip < EXP_MAX_CLIPS ? e->clip_addr[td->active_clip] : 0;
    for (int i = 0; i < td->clip_count && i < EXP_MAX_CLIPS; i++)
        if (strcmp(td->clips[i].name, name) == 0) return e->clip_addr[i];
    return 0;
}

// The Camera Solver: a bConstraint of type 27 whose data is a bCameraSolverConstraint (made from the SDNA; the
// template has none), the bConstraint itself cloned from the template's Limit Location (no target) and retyped.
BwRef exp_camera_solver(Exp* e, BwRef bc, const BoneConstraint* c) {
    BwRef d = bw_new(&e->w, "bCameraSolverConstraint", 1);
    if (!bw_ok(d)) return (BwRef){ 0 };
    bw_set_ptr(d, "clip", 0, exp_clip_addr(e, c->solver.clip, c->solver.active_clip));
    bw_set_i(d, "flag", c->solver.active_clip ? 1 : 0); // CAMERASOLVER_ACTIVECLIP
    bw_set_i(bc, "type", 27);                           // CONSTRAINT_TYPE_CAMERASOLVER
    bw_set_ptr(bc, "data", 0, d.addr);
    bw_set_i(bc, "ownspace", 0);
    bw_set_i(bc, "tarspace", 0);
    return bc;
}
