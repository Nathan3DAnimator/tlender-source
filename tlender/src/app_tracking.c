// Motion tracking operations of the app: each one a step of undo. The long ones (Tudo automático, the reconstruction,
// the automatic tracking, the solve) run on a thread of their own (see "Work in the background"); tracking the selected
// markers is a blocking task with the progress bar (app_busy_run: the window redraws on task_step, Esc cancels).
#include "app_tracking.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "artake.h"
#include "artake_scene.h"
#include "compositor.h"
#include "comp_nodes.h"
#include "i18n.h"
#include "mesh.h"
#include "movieclip.h"
#include "nodes.h"
#include "platform.h"
#include "render_layers.h"
#include "scene.h"
#include "tasks.h"
#include "track_light.h"
#include "track_recon.h"
#include "track_scene.h"
#include "track_solve.h"
#include "tracking.h"

MovieClip* app_clip_active(App* app) {
    TrackingData* td = app->scene.tracking;
    if (!td || td->active_clip < 0 || td->active_clip >= td->clip_count) return NULL;
    return &td->clips[td->active_clip];
}

int app_clip_frame(App* app, const MovieClip* c) {
    int f = clip_scene_to_clip_frame(c, app->scene.frame_current);
    if (f < 1) f = 1;
    if (c->frames > 0 && f > c->frames) f = c->frames;
    return f;
}

static int active_index(App* app) { return app->scene.tracking ? app->scene.tracking->active_clip : -1; }

// The clip's tracking data is being worked on in the background: edits now would be lost when the result comes back.
static bool clip_busy(App* app) {
    if (!app_track_bg_running(app)) return false;
    app_set_status(app, "%s", TR("O tracking em segundo plano ainda está rodando: espere ou cancele."));
    return true;
}

void app_clip_set_scene_frames(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c || c->frames <= 0) return;
    Scene* s = &app->scene;
    s->frame_start = clip_clip_to_scene_frame(c, 1);
    s->frame_end = clip_clip_to_scene_frame(c, c->frames);
    if (c->fps > 0) s->fps = c->fps;
    if (c->width > 0) s->render.res_x = c->width, s->render.res_y = c->height, s->render.res_percent = 100;
    app_set_frame(app, s->frame_start);
}

void app_clip_open(App* app) {
    char path[1024] = "";
    if (!platform_file_dialog_ext(app->window, false, TR("Vídeos e sequências de imagens"),
                                  "mp4;mov;mkv;avi;webm;m4v;wmv;png;jpg;jpeg;exr;hdr;tif;tiff;bmp;tga;json", path, sizeof path))
        return;
    app_clip_open_path(app, path);
}

bool app_clip_open_path(App* app, const char* path) {
    char err[256] = "";
    // (B4) a take recorded with ARCore (its tomada.json or its video): the lens, the rolling shutter and the poses
    ArTake take;
    int ci = artake_open(&app->scene, path, &take, err, sizeof err);
    if (ci >= 0) {
        app->scene.tracking->active_clip = ci;
        app_clip_set_scene_frames(app);
        MovieClip* c = app_clip_active(app);
        if (c->artake)
            app_set_status(app, TR("Tomada do ARCore aberta: %s (%d x %d, %d quadros, %d com a pose do ARCore): o Resolver usa as poses (escala em metros)."),
                           take.info.name[0] ? take.info.name : c->name, c->width, c->height, c->frames, take.tracked);
        else
            app_set_status(app, TR("Clipe aberto: %s (%d x %d, %d quadros)"), c->name, c->width, c->height, c->frames);
        artake_free(&take);
        undo_push(app, N_("Abrir clipe"));
        return true;
    }
    if (ci == -1) {
        app_set_status(app, "%s", err[0] ? err : TR("Não foi possível abrir o clipe."));
        return false;
    }
    ci = clip_open(&app->scene, path, err, sizeof err);
    if (ci < 0) {
        app_set_status(app, "%s", err[0] ? err : TR("Não foi possível abrir o clipe."));
        return false;
    }
    app->scene.tracking->active_clip = ci;
    app_clip_set_scene_frames(app);
    MovieClip* c = app_clip_active(app);
    app_set_status(app, TR("Clipe aberto: %s (%d x %d, %d quadros)"), c->name, c->width, c->height, c->frames);
    undo_push(app, N_("Abrir clipe"));
    return true;
}

// --- Tracking ----------------------------------------------------------------------------------------------------------

typedef struct TrackJob {
    int dir, max_frames;
    TrackRunStats st;
    int made;
    bool ok;
    char msg[256];
} TrackJob;

static void run_track(App* app, void* user) {
    TrackJob* j = user;
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    int f = app_clip_frame(app, c);
    track_run(c, NULL, 0, f, j->dir, j->max_frames, NULL, &j->st);
}

void app_track_markers(App* app, int dir, bool one_step) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    bool any = false;
    for (int i = 0; i < c->track_count && !any; i++)
        any = (c->tracks[i].flags & TRACK_SELECTED) && !(c->tracks[i].flags & (TRACK_HIDDEN | TRACK_LOCKED));
    if (!any) {
        app_set_status(app, "%s", TR("Selecione trackers para rastrear."));
        return;
    }
    TrackJob j;
    memset(&j, 0, sizeof j);
    j.dir = dir;
    j.max_frames = one_step ? 1 : 0;
    if (one_step) run_track(app, &j);
    else app_busy_run(app, dir > 0 ? N_("Rastreando para a frente") : N_("Rastreando para trás"), c->name, TASK_CANCELLABLE,
                      run_track, &j);
    if (j.st.frames > 0) {
        int f = app_clip_frame(app, c) + dir * j.st.frames;
        if (f >= 1 && (c->frames <= 0 || f <= c->frames)) app_set_frame(app, clip_clip_to_scene_frame(c, f));
    }
    app_set_status(app, TR("Rastreados %d marcadores em %d quadros (%d trackers parados), %.2f s"), j.st.tracked, j.st.frames,
                   j.st.lost, j.st.seconds);
    undo_push(app, N_("Rastrear"));
}

void app_track_detect(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int f = app_clip_frame(app, c);
    int ob = c->active_object;
    int n = track_detect(c, ob, f, c->detect_count, c->detect_min_distance, c->detect_margin, c->detect_threshold);
    app_set_status(app, TR("%d pontos detectados no quadro %d."), n, f);
    if (n > 0) undo_push(app, N_("Detectar pontos"));
}

void app_track_orient(App* app, int what) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int sel[256], n = 0;
    for (int i = 0; i < c->track_count && n < 256; i++)
        if ((c->tracks[i].flags & TRACK_SELECTED) && (c->tracks[i].flags & TRACK_HAS_BUNDLE)) sel[n++] = i;
    bool ok = false;
    switch (what) {
    case 0: ok = track_orient_auto(c, 1.6f); break;
    case 1: ok = n >= 3 && track_set_floor(c, sel, n); break;
    case 2: ok = n >= 1 && track_set_origin(c, sel, n); break;
    case 3: ok = n >= 1 && track_set_axis(c, sel[0], 0); break;
    case 4: ok = n >= 1 && track_set_axis(c, sel[0], 1); break;
    default:
        track_orient_reset(c, c->active_object);
        ok = true;
        break;
    }
    if (!ok) {
        app_set_status(app, "%s",
                       what == 1 ? TR("Selecione 3 ou mais trackers resolvidos no chão.")
                       : what == 0 ? TR("Não achei o chão: resolva a câmera antes ou marque o chão com 3 trackers.")
                                   : TR("Selecione um tracker resolvido."));
        return;
    }
    track_update_keys(&app->scene, active_index(app));
    static const char* const labels[] = { N_("Orientar automaticamente"), N_("Definir o chão"), N_("Definir a origem"),
                                          N_("Definir o eixo X"), N_("Definir o eixo Y"), N_("Limpar a orientação") };
    undo_push(app, labels[what < 0 || what > 5 ? 5 : what]);
}

void app_track_setup_scene(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    TrackSetupOptions o;
    track_setup_defaults(&o);
    char err[256] = "";
    int cam = track_setup_scene(&app->scene, active_index(app), &o, err, sizeof err);
    if (cam < 0) {
        app_set_status(app, "%s", err);
        return;
    }
    app->scene.active = cam;
    scene_set_camera(&app->scene, cam); // the solved camera films the scene
    app_set_status(app, "%s", TR("Cena montada: a câmera resolvida, o clipe no fundo e as keys."));
    undo_push(app, N_("Montar a cena do tracking"));
}

void app_track_ground(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    int g = track_ground_plane(&app->scene, active_index(app));
    if (g < 0) {
        app_set_status(app, "%s", TR("Resolva a câmera antes."));
        return;
    }
    undo_push(app, N_("Plano do chão"));
}

typedef struct LookJob {
    bool ok;
    char msg[256];
} LookJob;

static void run_look(App* app, void* user) {
    LookJob* j = user;
    LookSettings ls;
    look_settings_default(&ls);
    j->ok = track_estimate_look(&app->scene, active_index(app), &ls, NULL, j->msg, sizeof j->msg);
    if (j->ok) track_apply_light(&app->scene, active_index(app));
}

void app_track_arcore_scene(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    ArSceneReport r;
    bool ok = artake_setup_scene(&app->scene, active_index(app), ARSCENE_ALL, NULL, &r);
    app_set_status(app, "%s", r.message);
    if (ok) undo_push(app, N_("Cena do ARCore"));
}

void app_track_light(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    LookJob j;
    memset(&j, 0, sizeof j);
    app_busy_run(app, N_("Estimando a luz do vídeo"), c->name, TASK_CANCELLABLE, run_look, &j);
    app_set_status(app, "%s", j.msg);
    if (j.ok) undo_push(app, N_("Luz do vídeo"));
}

// The compositor tree of a tracked shot: Render Layers (image, object matte, shadow) -> Mesclar com o clipe, the clip
// as the plate, into Group Output and the Viewer; the view layers' tracking presets.
static void composite_tree(App* app, const MovieClip* c) {
    Scene* s = &app->scene;
    if (!s->comp_tree) s->comp_tree = malloc(sizeof *s->comp_tree);
    if (!s->comp_tree) return;
    NodeTree* t = s->comp_tree;
    nodetree_init(t);
    int rl = nodetree_add_node(t, CMP_NODE_RLAYERS, -520.0f, 0.0f);
    int mc = nodetree_add_node(t, CMP_NODE_MOVIECLIP, -520.0f, -320.0f);
    int tc = nodetree_add_node(t, CMP_NODE_TRACK_COMPOSITE, -160.0f, -60.0f);
    int go = nodetree_add_node(t, CMP_NODE_GROUP_OUTPUT, 180.0f, -40.0f);
    int vw = nodetree_add_node(t, CMP_NODE_VIEWER, 180.0f, 120.0f);
    if (rl < 0 || mc < 0 || tc < 0 || go < 0 || vw < 0) return;
    snprintf(t->nodes[mc].image, sizeof t->nodes[mc].image, "%s", c->name);
    snprintf(t->nodes[tc].image, sizeof t->nodes[tc].image, "%s", c->name);
    nodetree_link(t, rl, CMP_RL_IMAGE, tc, 0);
    nodetree_link(t, rl, CMP_RL_OBJECT_MATTE, tc, 1);
    nodetree_link(t, rl, CMP_RL_SHADOW, tc, 2);
    nodetree_link(t, mc, 0, tc, 3);
    nodetree_link(t, tc, 0, go, 0);
    nodetree_link(t, tc, 0, vw, 0);
    t->active = vw;
    t->view_x = -600.0f;
    t->view_y = -360.0f;
    s->use_compositing = true;
    ViewLayers* v = view_layers_ensure(s);
    if (v && v->count <= 1) view_layers_tracking_presets(v);
}

void app_track_composite(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c) return;
    composite_tree(app, c);
    app_set_status(app, "%s", TR("Composição pronta: o render sobre o clipe, com a sombra, o grão e o desfoque do vídeo."));
    undo_push(app, N_("Composição do tracking"));
}

// --- Work in the background ------------------------------------------------------------------------------------------
// The long operations (Tudo automático, the reconstruction, the automatic tracking, the solve) run on a thread of their
// own over a copy of the clip (its cache of frames goes along), the program answering meanwhile; the corner notice
// shows the progress and cancels. The result comes back on the main thread (app_track_bg_tick): the clip's tracking
// data replaced, the meshes made into objects, the scene set up, one undo step. One job at a time.

enum { BG_AUTO, BG_SOLVE, BG_RECON, BG_ALL };

typedef struct TrackBg {
    int kind;
    MovieClip clip;                // the worker's copy
    char path[TL_CLIP_PATH_LEN];   // finds the clip again when done
    int task;
    TlThread* thread;
    volatile int32_t done;
    volatile int cancel;
    ReconSettings rs;
    // results
    TrackRunStats st;
    int made;
    SolveReport sr;
    bool solved, looked;
    bool ar_floor;                 // the orientation came from the ARCore take's floor (B5)
    ReconReport rr;
    Mesh recon, ground;
    bool have_recon, have_ground;
    char look[256];
} TrackBg;

static TrackBg* g_bg;
static ReconSettings g_recon;
static bool g_recon_init;

ReconSettings* app_track_recon_settings(void) {
    if (!g_recon_init) recon_settings_default(&g_recon), g_recon_init = true;
    return &g_recon;
}

bool app_track_bg_running(const App* app) {
    (void)app;
    return g_bg != NULL;
}

bool app_track_bg_progress(float* progress, char* detail, size_t cap) {
    TaskInfo t;
    if (!g_bg || !task_get(g_bg->task, &t)) return false;
    if (progress) *progress = t.progress;
    if (detail && cap) snprintf(detail, cap, "%s", t.detail[0] ? t.detail : TR(t.name));
    return true;
}

void app_track_bg_request_cancel(void) {
    if (g_bg) g_bg->cancel = 1;
}

// The whole chain on the worker: track, solve, orient, the floor, the reconstruction, the light (no scene: the scene
// steps are done when it comes back)
static void bg_all(TrackBg* j) {
    MovieClip* c = &j->clip;
    volatile int* cancel = &j->cancel;
    // the steps' share of the bar: tracking 30%, solve 20%, reconstruction 40%, light 10%; the detail names the step
    task_step_detail(TR("1 de 5: rastreando os pontos"));
    task_step_push(0.0f, 0.3f);
    if (c->track_count < 8) {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        as.dense = c->detect_dense;
        j->made = track_auto(c, 0, 1, c->frames, &as, cancel, &j->st);
    }
    task_step_pop();
    if (track_cancelled(cancel)) return;
    task_step_detail(TR("2 de 5: resolvendo a câmera e a lente"));
    task_step_push(0.3f, 0.5f);
    SolveSettings ss;
    solve_settings_default(&ss);
    j->solved = track_solve(c, &ss, cancel, &j->sr);
    task_step_pop();
    if (!j->solved || track_cancelled(cancel)) return;
    task_step_detail(TR("3 de 5: orientando a cena"));
    // B5: a clip from an ARCore take: its floor gives the world (up, origin, meters); its planes become the floor and
    // the walls when the result comes back (artake_setup_scene)
    if (c->artake) {
        ArTake t;
        if (artake_of_clip(c, &t)) {
            ArTakeAlign a;
            ArTakePlane* pl = NULL;
            int np = artake_read_planes(t.dir, &pl);
            j->ar_floor = artake_align(&t, c, &a) && artake_orient_floor(c, pl, np, &a);
            artake_planes_free(pl, np);
            artake_free(&t);
        }
    }
    if (!j->ar_floor) track_orient_auto(c, 1.6f);
    j->have_ground = !j->ar_floor && track_ground_mesh(c, &j->ground);
    task_step_detail(TR("4 de 5: reconstruindo a malha do ambiente"));
    task_step_push(0.5f, 0.9f);
    mesh_reset(&j->recon);
    j->have_recon = track_reconstruct(c, &j->rs, &j->recon, cancel, &j->rr);
    task_step_pop();
    if (track_cancelled(cancel)) return;
    task_step_detail(TR("5 de 5: estimando a luz"));
    task_step_push(0.9f, 1.0f);
    const Mesh* ms[2];
    int n = 0;
    if (j->have_recon) ms[n++] = &j->recon;
    if (j->have_ground) ms[n++] = &j->ground;
    LookSettings ls;
    look_settings_default(&ls);
    j->looked = track_estimate_look_meshes(c, &ls, ms, n, cancel, j->look, sizeof j->look);
    task_step_pop();
}

static int bg_main(void* arg) {
    TrackBg* j = arg;
    task_worker_bind(j->task);
    MovieClip* c = &j->clip;
    switch (j->kind) {
    case BG_AUTO: {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        if (c->detect_count > 0) as.count = c->detect_count;
        as.dense = c->detect_dense;
        j->made = track_auto(c, c->active_object, 1, c->frames, &as, &j->cancel, &j->st);
        break;
    }
    case BG_SOLVE: {
        SolveSettings s;
        solve_settings_default(&s);
        s.object = c->active_object;
        j->solved = track_solve(c, &s, &j->cancel, &j->sr);
        break;
    }
    case BG_RECON:
        mesh_reset(&j->recon);
        j->have_recon = track_reconstruct(c, &j->rs, &j->recon, &j->cancel, &j->rr);
        break;
    default: bg_all(j); break;
    }
    task_worker_bind(0);
    tl_atomic_store(&j->done, 1);
    return 0;
}

static void bg_free(TrackBg* j) {
    clip_free(&j->clip); // with its cache when it was not given back
    if (j->recon.vert_count || j->recon.face_count) mesh_free(&j->recon);
    if (j->ground.vert_count || j->ground.face_count) mesh_free(&j->ground);
    free(j);
}

static bool bg_start(App* app, int kind, const char* name_msgid) {
    MovieClip* c = app_clip_active(app);
    if (!c) {
        app_set_status(app, "%s", TR("Abra um clipe antes."));
        return false;
    }
    if (g_bg) {
        app_set_status(app, "%s", TR("O tracking em segundo plano ainda está rodando: espere ou cancele."));
        return false;
    }
    TrackBg* j = calloc(1, sizeof *j);
    if (!j || !clip_copy(&j->clip, c)) {
        free(j);
        app_set_status(app, "%s", TR("Sem memória."));
        return false;
    }
    j->kind = kind;
    j->rs = *app_track_recon_settings();
    snprintf(j->path, sizeof j->path, "%s", c->path);
    j->clip.rt = c->rt; // the decoded frames go with the work (the editor decodes the frames it shows meanwhile)
    c->rt = NULL;
    j->task = task_begin(name_msgid, TASK_CANCELLABLE);
    task_set_detail(j->task, c->name);
    task_set_progress(j->task, 0.0f);
    g_bg = j;
    j->thread = tl_thread_start(bg_main, j);
    if (!j->thread) bg_main(j); // no thread: the work right here (the window waits)
    app_set_status(app, TR("%s em segundo plano: o programa continua livre (cancele no aviso do canto)."), TR(name_msgid));
    return true;
}

// The clip the job worked on, in the scene now; -1 when it was closed meanwhile.
static int bg_clip_index(App* app, const TrackBg* j) {
    TrackingData* td = app->scene.tracking;
    if (!td) return -1;
    if (td->active_clip >= 0 && td->active_clip < td->clip_count && strcmp(td->clips[td->active_clip].path, j->path) == 0)
        return td->active_clip;
    for (int i = 0; i < td->clip_count; i++)
        if (strcmp(td->clips[i].path, j->path) == 0) return i;
    return -1;
}

// The cache of frames back to the scene's clip (the one it decoded meanwhile goes).
static void bg_give_cache(MovieClip* dst, TrackBg* j) {
    if (!j->clip.rt) return;
    clip_rt_free(dst);
    dst->rt = j->clip.rt;
    j->clip.rt = NULL;
}

// The job's tracking data (tracks, solution, lens, orientation, look) replaces the scene clip's, with the cache.
static void bg_take_clip(MovieClip* dst, TrackBg* j) {
    MovieClip old = *dst;
    *dst = j->clip;
    memset(&j->clip, 0, sizeof j->clip);
    clip_free(&old);
    clip_touch(dst);
}

// The status line's warning: the frames the solve left without a camera, and why.
static void bg_warn_unsolved(App* app, const MovieClip* c) {
    int r[8][2];
    char why[160], ranges[128];
    int n = track_unsolved_ranges(c, 0, r, 8, why, sizeof why);
    if (n <= 0) return;
    track_ranges_text((const int(*)[2])r, n < 8 ? n : 8, ranges, sizeof ranges);
    app_set_status(app, TR("Atenção: quadros sem solução %s (%s); a câmera fica parada neles."), ranges, why);
}

static void bg_apply(App* app, TrackBg* j) {
    int ci = bg_clip_index(app, j);
    if (ci < 0) {
        app_set_status(app, "%s", TR("O clipe foi fechado: o resultado do tracking foi descartado."));
        return;
    }
    Scene* s = &app->scene;
    MovieClip* c = &s->tracking->clips[ci];
    if (j->cancel) {
        bg_give_cache(c, j);
        app_set_status(app, "%s", TR("Cancelado."));
        return;
    }
    switch (j->kind) {
    case BG_AUTO:
        bg_take_clip(c, j);
        app_set_status(app, TR("Rastreamento automático: %d trackers, %d marcadores em %.1f s."), j->made, j->st.tracked,
                       j->st.seconds);
        undo_push(app, N_("Rastreamento automático"));
        break;
    case BG_SOLVE:
        if (!j->solved) {
            bg_give_cache(c, j);
            app_set_status(app, "%s", j->sr.message);
            break;
        }
        bg_take_clip(c, j);
        track_update_keys(s, ci); // keys of a camera already set up follow the new solution
        app_set_status(app, "%s", j->sr.message);
        undo_push(app, N_("Resolver a câmera"));
        if (j->sr.unsolved_count > 0) bg_warn_unsolved(app, c);
        break;
    case BG_RECON:
        bg_give_cache(c, j);
        app_set_status(app, "%s", j->rr.message);
        if (j->have_recon && track_recon_add_object(s, &j->recon, j->rs.catcher) >= 0) {
            j->have_recon = false;
            undo_push(app, N_("Reconstruir a cena"));
        }
        break;
    default: {
        if (j->made <= 0 && !j->solved) {
            bg_give_cache(c, j);
            app_set_status(app, "%s", j->sr.message[0] ? j->sr.message : TR("O tracking não achou pontos para seguir."));
            break;
        }
        bg_take_clip(c, j);
        if (!j->solved) {
            app_set_status(app, "%s", j->sr.message);
            undo_push(app, N_("Tracking automático"));
            break;
        }
        TrackSetupOptions o;
        track_setup_defaults(&o);
        char err[256] = "";
        int cam = track_setup_scene(s, ci, &o, err, sizeof err);
        if (j->have_ground && track_ground_add_object(s, &j->ground) >= 0) j->have_ground = false;
        if (j->have_recon && track_recon_add_object(s, &j->recon, j->rs.catcher) >= 0) j->have_recon = false;
        // B5: the take's planes (the floor, the walls) and its light, which wins over the footage's
        ArSceneReport ar;
        memset(&ar, 0, sizeof ar);
        if (s->tracking->clips[ci].artake) artake_setup_scene(s, ci, ARSCENE_PLANES | ARSCENE_LIGHT, NULL, &ar);
        c = &s->tracking->clips[ci];
        if (j->looked && !ar.light) track_apply_light(s, ci);
        composite_tree(app, c);
        if (cam >= 0) s->active = cam, scene_set_camera(s, cam); // the solved camera films the scene
        app_set_status(app, TR("Pronto: %s %s %s %s"), j->sr.message, j->rr.message, ar.light || ar.objects ? ar.message : "",
                       j->look);
        undo_push(app, N_("Tracking automático"));
        if (j->sr.unsolved_count > 0) bg_warn_unsolved(app, c);
        break;
    }
    }
}

void app_track_bg_tick(App* app) {
    TrackBg* j = g_bg;
    if (!j) return;
    if (task_cancel_requested(j->task)) j->cancel = 1;
    if (!tl_atomic_load(&j->done)) return;
    if (j->thread) tl_thread_join(j->thread);
    g_bg = NULL;
    task_end(j->task);
    bg_apply(app, j);
    bg_free(j);
}

void app_track_bg_cancel(App* app) {
    (void)app;
    TrackBg* j = g_bg;
    if (!j) return;
    j->cancel = 1;
    if (j->thread) tl_thread_join(j->thread);
    g_bg = NULL;
    task_end(j->task);
    bg_free(j);
}

void app_track_auto(App* app) { bg_start(app, BG_AUTO, N_("Rastreamento automático")); }

void app_track_solve(App* app) { bg_start(app, BG_SOLVE, N_("Resolvendo a câmera")); }

void app_track_reconstruct(App* app) { bg_start(app, BG_RECON, N_("Reconstruindo a cena")); }

void app_track_everything(App* app) { bg_start(app, BG_ALL, N_("Tracking automático")); }

// --- Track list edits --------------------------------------------------------------------------------------------------

void app_track_delete_selected(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int before = c->track_count;
    clip_tracks_remove_selected(c);
    if (c->track_count != before) undo_push(app, N_("Excluir trackers"));
}

void app_track_clear_path(App* app, int dir) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int f = app_clip_frame(app, c);
    bool any = false;
    for (int i = 0; i < c->track_count; i++)
        if (c->tracks[i].flags & TRACK_SELECTED) clip_track_clear_path(&c->tracks[i], f, dir), any = true;
    if (any) {
        clip_touch(c);
        undo_push(app, N_("Limpar o caminho"));
    }
}

void app_track_exclude_range(App* app, int first, int last, bool on) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    if (first > last) {
        int t = first;
        first = last, last = t;
    }
    if (first < 1) first = 1;
    if (c->frames > 0 && last > c->frames) last = c->frames;
    if (first > last) return;
    if (!clip_exclude_range(c, first, last, on)) {
        app_set_status(app, "%s", TR("Trechos excluídos demais: inclua algum de volta antes."));
        return;
    }
    undo_push(app, on ? N_("Excluir trecho da solução") : N_("Incluir trecho na solução"));
    app_set_status(app, on ? TR("Quadros %d a %d fora da solução: resolva de novo.") : TR("Quadros %d a %d de volta à solução: resolva de novo."),
                   first, last);
}

void app_track_exclude_clear(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app) || c->excl_count == 0) return;
    c->excl_count = 0;
    clip_touch(c);
    undo_push(app, N_("Incluir todos os trechos"));
    app_set_status(app, "%s", TR("Todos os quadros voltam à solução: resolva de novo."));
}

void app_track_hide_above(App* app, float max_px) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int n = clip_tracks_hide_above(c, c->active_object, max_px);
    if (n == 0) {
        app_set_status(app, TR("Nenhum ponto com erro acima de %.2f px."), max_px);
        return;
    }
    undo_push(app, N_("Excluir pontos ruins"));
    app_set_status(app, TR("%d pontos com erro acima de %.2f px ocultos (Alt+H os mostra): resolvendo de novo."), n, max_px);
    app_track_solve(app);
}

void app_track_join(App* app) {
    MovieClip* c = app_clip_active(app);
    if (!c || clip_busy(app)) return;
    int a = c->active_track, joined = 0;
    if (a < 0 || a >= c->track_count || !(c->tracks[a].flags & TRACK_SELECTED)) return;
    for (int i = c->track_count - 1; i >= 0; i--) {
        if (i == a || !(c->tracks[i].flags & TRACK_SELECTED)) continue;
        if (clip_tracks_join(c, a, i)) {
            joined++;
            if (i < a) a--;
        }
    }
    c->active_track = a;
    if (joined) undo_push(app, N_("Juntar trackers"));
}
