// The video mocap on characters (mocap_retarget.h, plan item MC10): the profile per character, a clip baked onto a
// character on a new layer (the ready skeleton posed by the clip, the retarget of AM11 onto the character, the face),
// the live path and the export to the Rivora Engine.
#include "mocap_retarget.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "charmap.h"
#include "face_rig.h"
#include "io_rasset.h"
#include "platform.h"
#include "platform_files.h"
#include "pose_ref.h"
#include "pose_rigout.h"
#include "scene.h"
#include "shapekey.h"

// --- The profile -----------------------------------------------------------------------------------------------------------
void mrt_profile_default(MrtProfile* p) {
    memset(p, 0, sizeof *p);
    p->body = p->hands = p->face = true;
    retarget_params_roles(&p->params); // the video mocap of MC10 keeps the retarget it was measured with (AM11)
    p->face_mode = MRT_FMODE_AUTO;
    p->face_gain = 1.0f;
    p->bone_gain = 1.0f;
    p->rig_to_fk = true;
    mf_solve_defaults(&p->solve);
}

bool mrt_profile_path(const char* character, char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    char sub[1100];
    snprintf(sub, sizeof sub, "%s/mocap/retarget", dir);
    tl_make_dirs(sub);
    // the name as a file name: letters, digits, '-', '_' and ' ' kept
    char safe[96];
    size_t n = 0;
    for (const unsigned char* c = (const unsigned char*)(character && character[0] ? character : "personagem"); *c && n + 1 < sizeof safe; c++)
        safe[n++] = (*c >= 128 || (*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '-' || *c == '_' || *c == ' ') ? (char)*c : '_';
    safe[n] = 0;
    snprintf(out, cap, "%s/%s%s", sub, safe, MRT_PROFILE_EXT);
    return true;
}

// One entry of the face's map as a line of the profile ("map <ARKit> <kind> <axis> <amount> <curve x5> <on> <from>
// <local> <sure>\t<target>": the window's fields after the old ones, an older reader stops at the tenth) and back.
// The character's own expressions are "@<k>" (its k-th own expression, kept in the same lines as MRT_FT_EXPR).
void mrt_map_write_line(FILE* f, const MrtMapEntry* e) {
    char own[16];
    snprintf(own, sizeof own, "@%d", e->src - MRT_EXPR_ARKIT);
    fprintf(f, "map %s %d %d %g %g %g %g %g %g %d %g %d %d\t%s\n", e->src < MRT_EXPR_ARKIT ? face_arkit_name(e->src) : own, e->kind, e->axis, e->amount, e->curve[0], e->curve[1],
            e->curve[2], e->curve[3], e->curve[4], e->on, e->from, e->local, e->sure, e->target);
}

bool mrt_map_parse_line(const char* text, MrtMapEntry* e) {
    if (strncmp(text, "map ", 4) != 0) return false;
    char line[512], src[64];
    snprintf(line, sizeof line, "%s", text);
    line[strcspn(line, "\r\n")] = 0;
    memset(e, 0, sizeof *e);
    char* tab = strchr(line, '\t');
    if (!tab) return false;
    *tab = 0;
    int on = 0, loc = 0, sure = 0;
    int got = sscanf(line + 4, "%63s %d %d %f %f %f %f %f %f %d %f %d %d", src, &e->kind, &e->axis, &e->amount, &e->curve[0], &e->curve[1],
                     &e->curve[2], &e->curve[3], &e->curve[4], &on, &e->from, &loc, &sure);
    if (got < 10) return false;
    if (got < 13) e->from = 0.0f, loc = 0, sure = 1; // an older profile: what it had was the user's
    e->src = face_arkit_find(src);
    if (src[0] == '@' && src[1] >= '0' && src[1] <= '9') e->src = MRT_EXPR_ARKIT + atoi(src + 1);
    if (e->src >= MRT_EXPR_TOTAL) e->src = -1;
    if (e->kind == MRT_FT_ROUTE && face_arkit_find(tab + 1) < 0) return false; // a route from a value the source has not
    if (e->src < 0 || e->kind < 0 || e->kind >= MRT_FT_COUNT || e->axis < 0 || e->axis > 2) return false;
    e->on = on != 0, e->local = loc != 0, e->sure = sure != 0;
    snprintf(e->target, sizeof e->target, "%s", tab + 1);
    return e->target[0] != 0;
}

bool mrt_profile_save(const MrtProfile* p, const char* path, char* err, size_t cap) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return snprintf(err, cap, "não abriu %s", path), false;
    fprintf(f, "tlmrt 1\n");
    fprintf(f, "character\t%s\n", p->character);
    fprintf(f, "parts %d %d %d\n", p->body, p->hands, p->face);
    const RetargetParams* r = &p->params;
    fprintf(f, "retarget %d %d %d %d %d %d %g %g %g %d\n", r->ik_feet, r->hands, r->foot_contact, r->floor_clamp, r->fingers, r->limits,
            r->scale, r->contact_height, r->contact_speed, r->release_frames);
    fprintf(f, "root %g %g %g %g\n", p->root_offset[0], p->root_offset[1], p->root_offset[2], p->hip_scale);
    fprintf(f, "rigfk %d\n", p->rig_to_fk);
    for (int j = 0; j < MBJ_COUNT; j++)
        if (p->offset_deg[j][0] != 0.0f || p->offset_deg[j][1] != 0.0f || p->offset_deg[j][2] != 0.0f)
            fprintf(f, "offset %d %g %g %g\n", j, p->offset_deg[j][0], p->offset_deg[j][1], p->offset_deg[j][2]);
    fprintf(f, "face %d %g %g %g\n", p->face_mode, p->face_gain, p->face_smooth, p->bone_gain);
    const MfSolveOptions* so = &p->solve;
    fprintf(f, "solve %d %g %g %g %g %d %d\n", so->iterations, so->w_depth, so->w_prior, so->w_reg, so->w_temporal, so->eyes_from_gaze, so->controls);
    for (int i = 0; i < p->map_count; i++) {
        mrt_map_write_line(f, &p->map[i]);
    }
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) return snprintf(err, cap, "não gravou %s", path), false;
    return true;
}

bool mrt_profile_load(MrtProfile* p, const char* path, char* err, size_t cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return snprintf(err, cap, "não abriu %s", path), false;
    char line[512];
    if (!fgets(line, sizeof line, f) || strncmp(line, "tlmrt ", 6) != 0) {
        fclose(f);
        return snprintf(err, cap, "não é um perfil de retarget (%s)", path), false;
    }
    mrt_profile_default(p);
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        int a, b, c, d, e2, g, h;
        float x, y, z, w;
        if (strncmp(line, "character\t", 10) == 0) snprintf(p->character, sizeof p->character, "%s", line + 10);
        else if (sscanf(line, "parts %d %d %d", &a, &b, &c) == 3) p->body = a, p->hands = b, p->face = c;
        else if (strncmp(line, "retarget ", 9) == 0) {
            RetargetParams* r = &p->params;
            if (sscanf(line + 9, "%d %d %d %d %d %d %f %f %f %d", &a, &b, &c, &d, &e2, &g, &x, &y, &z, &h) == 10)
                r->ik_feet = a, r->hands = b, r->foot_contact = c, r->floor_clamp = d, r->fingers = e2, r->limits = g, r->scale = x,
                r->contact_height = y, r->contact_speed = z, r->release_frames = h;
        } else if (sscanf(line, "rigfk %d", &a) == 1)
            p->rig_to_fk = a != 0;
        else if (sscanf(line, "root %f %f %f %f", &x, &y, &z, &w) == 4)
            p->root_offset[0] = x, p->root_offset[1] = y, p->root_offset[2] = z, p->hip_scale = w;
        else if (sscanf(line, "offset %d %f %f %f", &a, &x, &y, &z) == 4 && a >= 0 && a < MBJ_COUNT)
            p->offset_deg[a][0] = x, p->offset_deg[a][1] = y, p->offset_deg[a][2] = z;
        else if (sscanf(line, "face %d %f %f %f", &a, &x, &y, &z) == 4)
            p->face_mode = a, p->face_gain = x, p->face_smooth = y, p->bone_gain = z;
        else if (strncmp(line, "solve ", 6) == 0) {
            MfSolveOptions* so = &p->solve;
            if (sscanf(line + 6, "%d %f %f %f %f %d %d", &a, &x, &y, &z, &w, &b, &c) == 7)
                so->iterations = a, so->w_depth = x, so->w_prior = y, so->w_reg = z, so->w_temporal = w, so->eyes_from_gaze = b, so->controls = c;
        } else if (strncmp(line, "map ", 4) == 0 && p->map_count < MRT_MAP_MAX) {
            if (mrt_map_parse_line(line, &p->map[p->map_count])) p->map_count++;
        }
    }
    fclose(f);
    return true;
}

void mrt_profile_for(Scene* s, int object, MrtProfile* p) {
    mrt_profile_default(p);
    if (object < 0 || object >= s->object_count) return;
    snprintf(p->character, sizeof p->character, "%s", s->objects[object].name);
    char path[1200], err[256];
    if (mrt_profile_path(p->character, path, sizeof path) && mrt_profile_load(p, path, err, sizeof err)) return;
    MrtFaceInfo fi;
    if (mrt_face_detect(s, object, &fi)) mrt_face_auto_map(s, &fi, p);
    // the ready skeleton's head: its keys are the ARKit values themselves (the map, not the points)
    MrtRig rig;
    if (mrt_rig_find(s, object, &rig) && rig.head >= 0) p->face_mode = MRT_FMODE_MAP;
}

// --- Helpers -----------------------------------------------------------------------------------------------------------------
// Removes an object and the objects parented to it (the hidden source), keeping the selection of the others.
static void remove_with_children(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return;
    int n = s->object_count;
    bool* was = malloc(sizeof(bool) * (size_t)n);
    if (!was) return;
    char active[TL_NAME_LEN] = "";
    if (s->active >= 0 && s->active < n && s->active != object) snprintf(active, sizeof active, "%s", s->objects[s->active].name);
    for (int i = 0; i < n; i++) {
        was[i] = s->objects[i].selected;
        s->objects[i].selected = i == object || scene_is_ancestor(s, object, i);
    }
    // the names of those that stay selected (the indices move after the delete)
    char (*names)[TL_NAME_LEN] = malloc(sizeof *names * (size_t)n);
    int nn = 0;
    for (int i = 0; names && i < n; i++)
        if (was[i] && !s->objects[i].selected) snprintf(names[nn++], TL_NAME_LEN, "%s", s->objects[i].name);
    // its actions (the source's keys on the layers) go too when nothing else uses them
    int acts[TL_MAX_ANIM_LAYERS], nacts = 0;
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
        if (s->objects[object].layer_action[l] >= 0) acts[nacts++] = s->objects[object].layer_action[l];
    int freed[64];
    scene_delete_selected(s, freed, 64);
    for (int i = 0; i < nacts; i++)
        if (scene_action(s, acts[i]) && scene_action_users(s, acts[i]) == 0) scene_remove_action(s, acts[i]);
    s->active = -1;
    for (int i = 0; i < s->object_count; i++) {
        s->objects[i].selected = false;
        for (int k = 0; names && k < nn; k++)
            if (strcmp(names[k], s->objects[i].name) == 0) s->objects[i].selected = true;
        if (active[0] && strcmp(active, s->objects[i].name) == 0) s->active = i;
    }
    free(names);
    free(was);
}

// The face frame at time t of the clip: values and points linear between the frames, the pose from the nearer one.
static bool clip_face_at(const MrtClip* c, double t, MfFrame* out) {
    if (!c->has_face || !c->face || c->frames < 1) return false;
    double x = t * c->fps;
    int i0 = (int)floor(x), i1 = i0 + 1;
    if (i0 < 0) i0 = i1 = 0;
    if (i1 > c->frames - 1) i1 = c->frames - 1;
    if (i0 > c->frames - 1) i0 = c->frames - 1;
    float u = i1 > i0 ? (float)(x - i0) : 0.0f;
    const MfFrame* a = &c->face[i0];
    const MfFrame* b = &c->face[i1];
    if (!a->ok && !b->ok) return false;
    if (!a->ok) a = b, u = 0.0f;
    if (!b->ok) b = a, u = 0.0f;
    *out = u < 0.5f ? *a : *b;
    out->t = t;
    if (u > 0.0f) {
        for (int i = 0; i < MF_LM; i++)
            for (int k = 0; k < 3; k++) out->lm[i][k] = a->lm[i][k] + (b->lm[i][k] - a->lm[i][k]) * u;
        for (int s = 0; s < MF_ARKIT; s++) {
            out->arkit[s] = a->arkit[s] + (b->arkit[s] - a->arkit[s]) * u;
            out->raw[s] = a->raw[s] + (b->raw[s] - a->raw[s]) * u;
        }
        for (int e = 0; e < 2; e++) {
            out->gaze[e][0] = a->gaze[e][0] + (b->gaze[e][0] - a->gaze[e][0]) * u;
            out->gaze[e][1] = a->gaze[e][1] + (b->gaze[e][1] - a->gaze[e][1]) * u;
            out->aperture[e] = a->aperture[e] + (b->aperture[e] - a->aperture[e]) * u;
        }
    }
    return true;
}

// The source's own face bones (jaw, eyes) by the ARKit values of the frame, as mrt_rig_pose_face, without the meshes.
static void source_face(Scene* s, const MrtRig* src, const LiveFrame* lf) {
    float ak[MF_ARKIT];
    bool any = false;
    for (int i = 0; i < MF_ARKIT; i++) ak[i] = lf->has_blend[i] ? lf->blend[i] : 0.0f, any |= lf->has_blend[i];
    if (!any) return;
    MrtRig r = *src;
    r.head = -1;
    mrt_rig_pose_face(s, &r, ak);
}

// The character's armature with a character definition (made by the analyzer when missing).
static Armature* char_armature(Scene* s, int object, int* arm_obj) {
    *arm_obj = -1;
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    int ao = o->type == OBJ_ARMATURE ? object : (object_has_mesh(o) && o->deform_modifier ? o->deform_armature : -1);
    if (ao < 0 || ao >= s->object_count) return NULL;
    Armature* a = object_armature(s, &s->objects[ao]);
    if (!a) return NULL;
    if (!a->charmap || charmap_bone(a, a->charmap, CR_HIPS) < 0) {
        CharMap* m = armature_charmap_ensure(a);
        CharAnalysis rep;
        if (!m || !charmap_analyze(a, NULL, m, &rep)) return NULL;
        charpose_update(a, m);
    }
    *arm_obj = ao;
    return a;
}

// --- Applying --------------------------------------------------------------------------------------------------------------
int mrt_apply(Scene* s, const MrtClip* c, const MrtApplyArgs* args, MrtReport* rep) {
    MrtReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    rep->layer = rep->source_rig = -1;
    if (!s || !c || !args || c->frames < 1 || !(s->fps > 0.0f)) return snprintf(rep->error, sizeof rep->error, "nada para aplicar"), 0;
    MrtProfile prof;
    if (args->profile) prof = *args->profile;
    else mrt_profile_for(s, args->character, &prof);
    int arm_obj = -1;
    Armature* da = char_armature(s, args->character, &arm_obj);
    bool body = prof.body && c->has_body && da;
    MrtFaceInfo fi;
    bool face = prof.face && c->has_face && prof.face_mode != MRT_FMODE_OFF && mrt_face_detect(s, args->character, &fi) && fi.kind != MRT_FACE_NONE;
    if (!body && !face) return snprintf(rep->error, sizeof rep->error, "o personagem não tem esqueleto mapeado nem rosto"), 0;
    double duration = (double)(c->frames - 1) / c->fps;
    int frames = (int)floor(duration * (double)s->fps + 1e-6) + 1;
    int f0 = args->frame_start, f1 = f0 + frames - 1;
    if (s->frame_end < f1) s->frame_end = f1;
    rep->layer = anim_layer_add(s, args->layer_name && args->layer_name[0] ? args->layer_name : "Mocap", LAYER_OVERRIDE);
    if (rep->layer < 0) return snprintf(rep->error, sizeof rep->error, "sem espaço para outra camada"), 0;
    int layer = rep->layer;
    int frame_now = s->frame_current;
    // the body: the ready skeleton posed by the clip, keyed on the layer, retargeted onto the character
    if (body) {
        MrtRig src;
        bool made = false;
        char err[160] = "";
        if (args->source_rig >= 0 && mrt_rig_find(s, args->source_rig, &src)) {
        } else if (mrt_rig_build(s, &c->profile, c->has_hand[0] ? &c->hand_model[0] : NULL, MRT_RIG_FINGERS, v3(0, 0, 0),
                                 "Mocap Tlender (fonte)", &src, err, sizeof err)) {
            made = true;
            s->objects[src.arm].hide = true;
        } else {
            snprintf(rep->error, sizeof rep->error, "%s", err);
            return 0;
        }
        rep->source_rig = src.arm;
        // the actor's place in the source's own space: the source armature sits at its object's place
        double t0 = tl_time_seconds();
        uint8_t* contacts = c->has_contact ? malloc((size_t)frames * 2) : NULL;
        Armature* sa = object_armature(s, &s->objects[src.arm]);
        for (int i = 0; i < frames; i++) {
            double t = (double)i / (double)s->fps;
            LiveFrame lf;
            mrt_clip_live_frame(c, t, (const float (*)[3])prof.offset_deg, prof.root_offset, &lf);
            livecap_source_pose(s, &src.lr, &lf);
            source_face(s, &src, &lf);
            for (int b = 0; b < LCB_COUNT; b++) {
                if (src.lr.bone[b] < 0) continue;
                anim_key_bone(s, src.arm, src.lr.bone[b], (float)(f0 + i), KEY_ROT | (b == LCB_HIPS ? KEY_LOC : 0), layer, 0);
            }
            if (contacts) {
                int k = (int)floor(t * c->fps + 0.5);
                if (k > c->frames - 1) k = c->frames - 1;
                contacts[2 * i] = c->contact[2 * k], contacts[2 * i + 1] = c->contact[2 * k + 1];
            }
        }
        (void)sa;
        RetargetBakeArgs ra;
        memset(&ra, 0, sizeof ra);
        ra.src_object = src.arm, ra.dst_object = arm_obj;
        ra.frame_start = f0, ra.frame_end = f1, ra.step = 1, ra.layer = layer;
        ra.params = prof.params;
        if (prof.hip_scale > 0.0f) ra.params.scale = prof.hip_scale;
        ra.params.fingers = prof.hands && ra.params.fingers;
        ra.rig_to_fk = prof.rig_to_fk;
        ra.contacts = contacts, ra.contact_first = f0, ra.contact_count = contacts ? frames : 0;
        rep->frames = retarget_bake(s, &ra, &rep->rt);
        free(contacts);
        rep->ms_body = frames ? (tl_time_seconds() - t0) * 1000.0 / frames : 0.0;
        if (made && !args->keep_source) { // made last: the objects before it keep their indices
            remove_with_children(s, src.arm);
            rep->source_rig = -1;
        }
        if (rep->frames == 0) {
            snprintf(rep->error, sizeof rep->error, "o retarget do corpo não rodou (mapa do personagem sem quadril?)");
            return 0;
        }
    }
    // the face, frame by frame on the same layer
    if (face) {
        if (!mrt_face_detect(s, args->character, &fi)) fi.kind = MRT_FACE_NONE;
        char err[160] = "";
        MrtFace* mf = fi.kind != MRT_FACE_NONE ? mrt_face_new(s, &fi, &prof, err, sizeof err) : NULL;
        if (mf) {
            rep->face_kind = fi.kind;
            rep->face_mode = mrt_face_mode(mf);
            if (rep->face_mode == MRT_FMODE_SOLVE && c->has_actor) {
                mrt_face_bind_actor(mf, &c->actor);
                mrt_face_set_actor(mf, &c->actor);
            }
            double t0 = tl_time_seconds(), rms = 0.0;
            int nrms = 0;
            static MfFrame fr;
            for (int i = 0; i < frames; i++) {
                double t = (double)i / (double)s->fps;
                if (!clip_face_at(c, t, &fr)) continue;
                anim_evaluate_scene(s, (float)(f0 + i));
                scene_update_world(s);
                if (!mrt_face_frame(mf, &fr, NULL)) continue;
                rep->face_keys += mrt_face_key(mf, (float)(f0 + i), layer);
                float r = mrt_face_rms_mm(mf);
                if (r > 0.0f) rms += r, nrms++;
            }
            rep->face_rms_mm = nrms ? (float)(rms / nrms) : 0.0f;
            rep->ms_face = frames ? (tl_time_seconds() - t0) * 1000.0 / frames : 0.0;
            mrt_face_free(mf);
        } else if (!rep->frames) {
            snprintf(rep->error, sizeof rep->error, "%s", err);
            return 0;
        }
        if (!rep->frames) rep->frames = frames;
    }
    anim_evaluate_scene(s, (float)frame_now);
    scene_update_world(s);
    return rep->frames;
}

// --- Live ---------------------------------------------------------------------------------------------------------------------
typedef struct MrtLiveRec {
    double t;
    bool body, hand[2], face;
    float root[3];
    float rot[MBJ_COUNT][4];
    float hand_rot[2][4], hand_local[2][MH_BONES][4], hand_conf[2];
    MfFrame fr;
} MrtLiveRec;

struct MrtLive {
    Scene* s;
    int character, arm_obj;
    MrtProfile p;
    MrtRig src;
    Retarget* rt;
    PoseRig rig;
    bool control;
    MrtFace* face;
    MrtClip one;      // a one-frame clip: the conversions of mrt_clip_live_frame
    bool recording;
    double rec_fps;
    MrtLiveRec* rec;
    int nrec, caprec;
    double seconds;
    int frames;
};

MrtLive* mrt_live_new(Scene* s, int character, const MrtProfile* p, const MocapActorProfile* actor, const MfActor* actor_face,
                      char* err, size_t cap) {
    MrtLive* l = calloc(1, sizeof *l);
    if (!l) return snprintf(err, cap, "sem memória"), NULL;
    l->s = s;
    l->character = character;
    if (p) l->p = *p;
    else mrt_profile_for(s, character, &l->p);
    mrt_clip_init(&l->one, 30.0, 1);
    if (actor) l->one.profile = *actor;
    if (!mrt_clip_alloc_body(&l->one) || !mrt_clip_alloc_hands(&l->one) || !mrt_clip_alloc_face(&l->one)) {
        mrt_live_free(l);
        return snprintf(err, cap, "sem memória"), NULL;
    }
    Armature* da = char_armature(s, character, &l->arm_obj);
    if (da && l->p.body) {
        if (!mrt_rig_build(s, &l->one.profile, NULL, MRT_RIG_FINGERS, v3(0, 0, 0), "Mocap Tlender (ao vivo)", &l->src, err, cap)) {
            mrt_live_free(l);
            return NULL;
        }
        s->objects[l->src.arm].hide = true;
        // the source was added after the character: the character's index did not move
        l->rt = retarget_new();
        RetargetParams rp = l->p.params;
        if (l->p.hip_scale > 0.0f) rp.scale = l->p.hip_scale;
        if (!l->rt || !retarget_bake_bind(s, l->src.arm, l->arm_obj, &rp, l->rt)) {
            mrt_live_free(l);
            return snprintf(err, cap, "o personagem não tem quadril no mapa"), NULL;
        }
        da = object_armature(s, &s->objects[l->arm_obj]);
        l->control = poserig_is_control_rig(da, da->charmap);
        if (l->control) {
            poserig_init(&l->rig, s, l->arm_obj);
            PoseDragHooks h = poserig_hooks(&l->rig);
            retarget_set_hooks(l->rt, &h);
        }
    } else {
        l->src.arm = -1;
    }
    MrtFaceInfo fi;
    if (l->p.face && mrt_face_detect(s, character, &fi) && fi.kind != MRT_FACE_NONE) {
        char ferr[160];
        l->face = mrt_face_new(s, &fi, &l->p, ferr, sizeof ferr);
        if (l->face && actor_face) mrt_live_set_actor(l, actor_face);
    }
    return l;
}

void mrt_live_free(MrtLive* l) {
    if (!l) return;
    retarget_free(l->rt);
    mrt_face_free(l->face);
    if (l->src.arm >= 0 && l->src.arm < l->s->object_count) remove_with_children(l->s, l->src.arm);
    mrt_clip_free(&l->one);
    free(l->rec);
    free(l);
}

bool mrt_live_set_actor(MrtLive* l, const MfActor* actor_face) {
    if (!l || !l->face || !actor_face) return false;
    l->one.actor = *actor_face;
    l->one.has_actor = true;
    if (mrt_face_mode(l->face) == MRT_FMODE_SOLVE) {
        mrt_face_bind_actor(l->face, actor_face);
        return mrt_face_set_actor(l->face, actor_face);
    }
    return true;
}

bool mrt_live_push(MrtLive* l, double t, const float* root, const float (*rot)[4], const MhHandResult* hands[2], const MfFrame* face,
                   float dt) {
    if (!l) return false;
    double t0 = tl_time_seconds();
    Scene* s = l->s;
    MrtClip* c = &l->one;
    c->has_body = root && rot;
    if (c->has_body) {
        memcpy(c->root, root, 3 * sizeof(float));
        memcpy(c->rot, rot, MBJ_COUNT * 4 * sizeof(float));
        c->body_ok[0] = 1;
    }
    for (int h = 0; h < 2; h++) {
        c->has_hand[h] = hands && hands[h];
        if (!c->has_hand[h]) continue;
        memcpy(&c->hand_rot[h * 4], hands[h]->pose.rot, 4 * sizeof(float));
        memcpy(&c->hand_local[h * MH_BONES * 4], hands[h]->local, MH_BONES * 4 * sizeof(float));
        c->hand_conf[h] = hands[h]->conf;
    }
    c->has_face = face && face->ok;
    if (c->has_face) c->face[0] = *face;
    bool posed = false;
    if (l->rt && l->src.arm >= 0 && c->has_body) {
        LiveFrame lf;
        mrt_clip_live_frame(c, 0.0, (const float (*)[3])l->p.offset_deg, l->p.root_offset, &lf);
        livecap_source_pose(s, &l->src.lr, &lf);
        source_face(s, &l->src, &lf);
        Armature* sa = object_armature(s, &s->objects[l->src.arm]);
        Armature* da = object_armature(s, &s->objects[l->arm_obj]);
        if (l->control) poserig_begin(&l->rig);
        RetargetResult res;
        posed = retarget_pose(l->rt, sa, sa->charmap, da, da->charmap, dt, &res);
        scene_update_world(s);
    }
    if (l->face && c->has_face) posed |= mrt_face_frame(l->face, face, NULL);
    if (l->recording) {
        if (l->nrec == l->caprec) {
            int ncap = l->caprec ? l->caprec * 2 : 256;
            MrtLiveRec* r = realloc(l->rec, sizeof *r * (size_t)ncap);
            if (r) l->rec = r, l->caprec = ncap;
        }
        if (l->nrec < l->caprec) {
            MrtLiveRec* r = &l->rec[l->nrec++];
            memset(r, 0, sizeof *r);
            r->t = t;
            r->body = c->has_body;
            if (r->body) memcpy(r->root, root, sizeof r->root), memcpy(r->rot, rot, sizeof r->rot);
            for (int h = 0; h < 2; h++) {
                r->hand[h] = c->has_hand[h];
                if (!r->hand[h]) continue;
                memcpy(r->hand_rot[h], hands[h]->pose.rot, sizeof r->hand_rot[h]);
                memcpy(r->hand_local[h], hands[h]->local, sizeof r->hand_local[h]);
                r->hand_conf[h] = hands[h]->conf;
            }
            r->face = c->has_face;
            if (r->face) r->fr = *face;
        }
    }
    l->seconds += tl_time_seconds() - t0;
    l->frames++;
    return posed;
}

void mrt_live_record(MrtLive* l, bool on, double fps) {
    if (!l) return;
    if (on && !l->recording) l->nrec = 0;
    l->recording = on;
    l->rec_fps = fps > 0.0 ? fps : 30.0;
}

bool mrt_live_take_clip(MrtLive* l, MrtClip* out) {
    if (!l || l->nrec < 2) return false;
    double t0 = l->rec[0].t, t1 = l->rec[l->nrec - 1].t;
    int n = (int)floor((t1 - t0) * l->rec_fps + 1e-6) + 1;
    mrt_clip_init(out, l->rec_fps, n);
    out->profile = l->one.profile;
    bool body = false, hand[2] = { false, false }, face = false;
    for (int i = 0; i < l->nrec; i++) body |= l->rec[i].body, hand[0] |= l->rec[i].hand[0], hand[1] |= l->rec[i].hand[1], face |= l->rec[i].face;
    if ((body && !mrt_clip_alloc_body(out)) || ((hand[0] || hand[1]) && !mrt_clip_alloc_hands(out)) || (face && !mrt_clip_alloc_face(out))) {
        mrt_clip_free(out);
        return false;
    }
    out->has_body = body, out->has_hand[0] = hand[0], out->has_hand[1] = hand[1], out->has_face = face;
    if (l->one.has_actor) out->actor = l->one.actor, out->has_actor = true;
    int k = 0;
    for (int i = 0; i < n; i++) {
        double t = t0 + (double)i / l->rec_fps;
        while (k + 1 < l->nrec && l->rec[k + 1].t <= t) k++;
        const MrtLiveRec* a = &l->rec[k];
        const MrtLiveRec* b = &l->rec[k + 1 < l->nrec ? k + 1 : k];
        float u = b->t > a->t ? (float)((t - a->t) / (b->t - a->t)) : 0.0f;
        u = clampf(u, 0.0f, 1.0f);
        if (body && a->body && b->body) {
            for (int q = 0; q < 3; q++) out->root[i * 3 + q] = a->root[q] + (b->root[q] - a->root[q]) * u;
            for (int j = 0; j < MBJ_COUNT; j++) quat_slerp(a->rot[j], b->rot[j], u, &out->rot[((size_t)i * MBJ_COUNT + j) * 4]);
            out->body_ok[i] = 1;
        } else if (body && (a->body || b->body)) {
            const MrtLiveRec* r = a->body ? a : b;
            memcpy(&out->root[i * 3], r->root, sizeof r->root);
            memcpy(&out->rot[(size_t)i * MBJ_COUNT * 4], r->rot, sizeof r->rot);
            out->body_ok[i] = 1;
        }
        for (int h = 0; h < 2; h++) {
            if (!hand[h]) continue;
            const MrtLiveRec* r = u < 0.5f ? a : b;
            if (!r->hand[h]) r = r == a ? b : a;
            if (!r->hand[h]) continue;
            memcpy(&out->hand_rot[((size_t)i * 2 + h) * 4], r->hand_rot[h], 4 * sizeof(float));
            memcpy(&out->hand_local[((size_t)i * 2 + h) * MH_BONES * 4], r->hand_local[h], sizeof r->hand_local[h]);
            out->hand_conf[i * 2 + h] = r->hand_conf[h];
        }
        if (face) {
            const MrtLiveRec* r = u < 0.5f ? a : b;
            if (!r->face) r = r == a ? b : a;
            if (r->face) {
                out->face[i] = r->fr;
                out->face[i].t = (double)i / l->rec_fps;
            }
        }
    }
    return true;
}

void mrt_live_stats(const MrtLive* l, double* ms_per_frame, int* frames) {
    if (ms_per_frame) *ms_per_frame = l && l->frames ? l->seconds * 1000.0 / l->frames : 0.0;
    if (frames) *frames = l ? l->frames : 0;
}

// --- The Rivora Engine -----------------------------------------------------------------------------------------------------------
bool mrt_export_rasset(Scene* s, int character, int frame_start, int frame_end, const char* path, char* err, size_t cap) {
    if (character < 0 || character >= s->object_count) return snprintf(err, cap, "nenhum personagem"), false;
    int arm = -1;
    const Object* co = &s->objects[character];
    if (co->type == OBJ_ARMATURE) arm = character;
    else if (object_has_mesh(co) && co->deform_modifier) arm = co->deform_armature;
    // only the character: its armature and the meshes it deforms (or the mesh itself)
    int n = s->object_count;
    bool* was = malloc(sizeof(bool) * (size_t)n);
    if (!was) return snprintf(err, cap, "sem memória"), false;
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        was[i] = o->selected;
        bool mine = i == character || (arm >= 0 && (i == arm || (object_has_mesh(o) && o->deform_modifier && o->deform_armature == arm) ||
                                                    o->parent == arm));
        o->selected = mine;
    }
    IoExportOptions opt;
    io_export_options_default(&opt);
    opt.selected_only = true;
    opt.visible_only = false;
    opt.animation = true;
    opt.bake = true;
    opt.cameras = opt.lights = false;
    opt.frame_start = frame_start, opt.frame_end = frame_end, opt.frame_step = 1;
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    bool ok = rasset_export_file(s, path, &opt, &rep, err, cap);
    for (int i = 0; i < n && i < s->object_count; i++) s->objects[i].selected = was[i];
    free(was);
    return ok;
}
