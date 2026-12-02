// io_realscan.c - see io_realscan.h.
#include "io_realscan.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "i18n.h"
#include "io_json.h"
#include "mesh.h"
#include "movieclip.h"
#include "platform.h"
#include "scene.h"
#include "track_recon.h"
#include "track_scene.h"
#include "view3d.h"

#define RS_MAX_TRACKS 800 // trackers made (the best points by error): enough for the clip editor, light for the UI
#define RS_EMPTIES 12     // empties at the best points (to snap things to)

static char* read_all(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

bool realscan_is_file(const char* path) {
    FILE* f = path ? tl_fopen(path, "rb") : NULL;
    if (!f) return false;
    char head[512];
    size_t n = fread(head, 1, sizeof head - 1, f);
    fclose(f);
    head[n] = 0;
    return strstr(head, "realscan_tracking") != NULL;
}

// The JSON's folder + a relative path (absolute paths and drive letters kept).
static void resolve_path(const char* json_path, const char* rel, char* out, size_t cap) {
    if (!rel || !*rel) { out[0] = 0; return; }
    bool abs = rel[0] == '/' || rel[0] == '\\' || (rel[0] && rel[1] == ':');
    if (abs) { snprintf(out, cap, "%s", rel); return; }
    const char* a = strrchr(json_path, '\\');
    const char* b = strrchr(json_path, '/');
    const char* sep = a > b ? a : b;
    size_t dl = sep ? (size_t)(sep - json_path + 1) : 0;
    snprintf(out, cap, "%.*s%s", (int)dl, json_path, rel);
}

// A polygon (world points) as a mesh with one n-gon.
static bool polygon_mesh(const JsonValue* poly, Mesh* m) {
    size_t n = json_len(poly);
    if (n < 3 || n > 4096) return false;
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    uint32_t* idx = malloc(sizeof(uint32_t) * n);
    if (!idx) return false;
    for (size_t i = 0; i < n; i++) {
        float p[3] = { 0, 0, 0 };
        const JsonValue* q = json_at(poly, i);
        for (int k = 0; k < 3; k++) p[k] = (float)json_num(json_at(q, (size_t)k), 0);
        idx[i] = mesh_add_vert(m, v3(p[0], p[1], p[2]));
    }
    mesh_add_face(m, idx, (uint32_t)n);
    free(idx);
    mesh_rebuild(m);
    return true;
}

// The simple mesh (OBJ written by the RealScan in the final world: v x y z [r g b], f a b c).
static bool obj_mesh(const char* path, Mesh* m) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    char line[256];
    uint32_t nv = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == 'v' && line[1] == ' ') {
            float x, y, z;
            if (sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) { mesh_add_vert(m, v3(x, y, z)); nv++; }
        } else if (line[0] == 'f' && line[1] == ' ') {
            uint32_t v[3];
            if (sscanf(line + 2, "%u%*[^ ] %u%*[^ ] %u", &v[0], &v[1], &v[2]) == 3 || sscanf(line + 2, "%u %u %u", &v[0], &v[1], &v[2]) == 3) {
                if (!v[0] || !v[1] || !v[2] || v[0] > nv || v[1] > nv || v[2] > nv) continue;
                uint32_t t[3] = { v[0] - 1, v[1] - 1, v[2] - 1 };
                mesh_add_face(m, t, 3);
            }
        }
    }
    fclose(f);
    if (!nv) { mesh_free(m); return false; }
    mesh_rebuild(m);
    return true;
}

typedef struct { int index; float err; int n; } PointPick;
static int cmp_pick(const void* a, const void* b) {
    float x = ((const PointPick*)a)->err, y = ((const PointPick*)b)->err;
    return x < y ? -1 : x > y;
}

bool realscan_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    (void)opt;
    size_t len = 0;
    char* text = read_all(path, &len);
    if (!text) { snprintf(err, err_cap, TR("Não foi possível ler %s."), path); return false; }
    JsonDoc doc;
    char jerr[256];
    if (!json_parse(text, len, &doc, jerr, sizeof jerr)) {
        snprintf(err, err_cap, "%s %s", TR("Arquivo de tracking do RealScan inválido:"), jerr);
        free(text);
        return false;
    }
    free(text);
    const JsonValue* r = &doc.root;
    if (strcmp(json_get_str(r, "formato", ""), "realscan_tracking") != 0) {
        snprintf(err, err_cap, "%s", TR("Não é um arquivo de tracking do RealScan."));
        json_free(&doc);
        return false;
    }
    char video[TL_CLIP_PATH_LEN];
    resolve_path(path, json_get_str(r, "video", ""), video, sizeof video);
    int ci = clip_open(s, video, err, err_cap);
    if (ci < 0) { json_free(&doc); return false; }
    MovieClip* c = &s->tracking->clips[ci];
    s->tracking->active_clip = ci;
    snprintf(c->name, sizeof c->name, "%s", json_get_str(r, "tomada", "RealScan"));
    int W = json_get_int(r, "largura", c->width), H = json_get_int(r, "altura", c->height);
    if (c->width <= 0) c->width = W;
    if (c->height <= 0) c->height = H;
    // the lens: focal in pixels over the clip width = 36 mm (Setup Tracking Scene fits the sensor horizontally)
    const JsonValue* L = json_get(r, "lente");
    float fpx = (float)json_get_num(L, "f_px", 0), aspect = (float)json_get_num(L, "aspecto", 1);
    c->camera.sensor_mm = 36.0f;
    c->camera.focal_mm = fpx > 0 && c->width > 0 ? fpx * 36.0f / (float)c->width : 0;
    c->camera.principal[0] = (float)json_get_num(L, "cx", c->width * 0.5);
    c->camera.principal[1] = (float)json_get_num(L, "cy", c->height * 0.5);
    c->camera.model = LENS_BROWN;
    c->camera.k[0] = (float)json_get_num(L, "k1", 0);
    c->camera.k[1] = (float)json_get_num(L, "k2", 0);
    c->camera.k[2] = 0;
    c->camera.p[0] = (float)json_get_num(L, "p1", 0);
    c->camera.p[1] = (float)json_get_num(L, "p2", 0);
    c->camera.pixel_aspect = aspect > 0 ? aspect : 1;
    // The sensor's read-out time (R5). An upright shot is the sensor turned 90 degrees: its lines are the video's
    // columns and line 0 is the right one (the protocol's "linha = sh - x")
    float rsec = (float)json_get_num(r, "rolling_shutter_s", 0);
    c->camera.rolling_s = rsec > 0.0f && rsec < 0.5f ? rsec : 0.0f;
    c->camera.rolling_axis = strcmp(json_get_str(r, "orientacao", ""), "retrato") == 0 ? ROLL_COLS_RIGHT : ROLL_ROWS_TOP;
    // the camera solution, already in the world (Z up, meters)
    TrackObject* o = &c->objects[0];
    o->used = true;
    o->is_camera = true;
    o->orient = mat4_identity();
    o->error = (float)json_get_num(json_get(r, "erro"), "medio_px", 0);
    const JsonValue* cams = json_get(r, "cameras");
    size_t nc = json_len(cams);
    int first = 0, last = 0;
    for (size_t i = 0; i < nc; i++) {
        const JsonValue* q = json_at(cams, i);
        ReconCamera rc;
        memset(&rc, 0, sizeof rc);
        rc.frame = json_get_int(q, "q", (int)i + 1);
        float Rm[9], T[3];
        if (json_get_floats(q, "R", Rm, 9) != 9 || json_get_floats(q, "T", T, 3) != 3) continue;
        memcpy(rc.R, Rm, sizeof Rm);
        rc.t = v3(T[0], T[1], T[2]);
        rc.error = (float)json_num(json_get(q, "erro"), 0);
        clip_object_set_camera(o, &rc);
        if (!first) first = rc.frame;
        last = rc.frame;
    }
    o->keyframe_a = first;
    o->keyframe_b = last;
    if (o->cam_count < 2) {
        snprintf(err, err_cap, "%s", TR("O arquivo do RealScan não tem a câmera resolvida."));
        json_free(&doc);
        return false;
    }
    // the trackers: the best points (by error, with enough observations)
    const JsonValue* pts = json_get(r, "pontos");
    size_t np = json_len(pts);
    PointPick* pick = np ? malloc(sizeof *pick * np) : NULL;
    int npick = 0;
    for (size_t i = 0; pick && i < np; i++) {
        const JsonValue* q = json_at(pts, i);
        int n = (int)json_len(json_get(q, "obs"));
        if (n < 8) continue;
        pick[npick].index = (int)i;
        pick[npick].err = (float)json_num(json_get(q, "erro"), 9);
        pick[npick].n = n;
        npick++;
    }
    if (pick) qsort(pick, (size_t)npick, sizeof *pick, cmp_pick);
    int made = 0;
    for (int k = 0; k < npick && made < RS_MAX_TRACKS; k++) {
        const JsonValue* q = json_at(pts, (size_t)pick[k].index);
        const JsonValue* obs = json_get(q, "obs");
        float X[3];
        if (json_get_floats(q, "X", X, 3) != 3) continue;
        size_t no = json_len(obs);
        int ti = -1, lastf = 0;
        for (size_t j = 0; j < no; j++) {
            const JsonValue* ob = json_at(obs, j);
            int fr = json_int(json_at(ob, 0), 0);
            float px = (float)json_num(json_at(ob, 1), 0), py = (float)json_num(json_at(ob, 2), 0);
            float pos[2];
            clip_px_to_norm(c, px, py, pos);
            if (ti < 0) {
                ti = clip_track_add(c, 0, pos, fr);
                if (ti < 0) break;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = fr;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            m.correlation = 1;
            clip_marker_square_corners(c, &m, c->tracks[ti].pattern_px);
            clip_track_set_marker(&c->tracks[ti], &m);
            lastf = fr;
        }
        if (ti < 0) continue;
        MovieTrack* t = &c->tracks[ti];
        if (lastf < c->frames) { // the track ends: no "estimated" marker after the last observation
            TrackMarker m;
            memset(&m, 0, sizeof m);
            const TrackMarker* lm = clip_track_marker_c(t, lastf);
            if (lm) m = *lm;
            m.frame = lastf + 1;
            m.flags = MARKER_DISABLED;
            clip_track_set_marker(t, &m);
        }
        snprintf(t->name, sizeof t->name, "RealScan.%04d", json_get_int(q, "id", made));
        t->bundle = v3(X[0], X[1], X[2]);
        t->flags = (t->flags | TRACK_HAS_BUNDLE) & ~(uint32_t)TRACK_SELECTED;
        t->error = pick[k].err;
        made++;
    }
    clip_touch(c);
    // the scene: camera with the lens and keys, the clip behind it
    TrackSetupOptions so;
    track_setup_defaults(&so);
    int cam = track_setup_scene(s, ci, &so, err, err_cap);
    if (cam < 0) { free(pick); json_free(&doc); return false; }
    if (rep) rep->cameras++, rep->frames = c->frames;
    // reference geometry: the floor, walls, tables, ceiling
    const JsonValue* planes = json_get(r, "planos");
    int nfloor = 0;
    for (size_t i = 0; i < json_len(planes); i++) {
        const JsonValue* pl = json_at(planes, i);
        Mesh m;
        if (!polygon_mesh(json_get(pl, "poligono"), &m)) continue;
        const char* kind = json_get_str(pl, "tipo", "outro");
        int oi;
        if (!strcmp(kind, "chao") && nfloor++ == 0) oi = track_ground_add_object(s, &m);
        else {
            oi = track_recon_add_object(s, &m, !strcmp(kind, "chao"));
            if (oi >= 0) {
                const char* nm = !strcmp(kind, "parede") ? TR("Parede do tracking") : !strcmp(kind, "mesa") ? TR("Mesa do tracking")
                               : !strcmp(kind, "teto") ? TR("Teto do tracking") : TR("Plano do tracking");
                scene_rename_object(s, oi, nm);
            }
        }
        if (oi >= 0 && rep) rep->objects++, rep->meshes++;
    }
    if (!nfloor) { // no floor from the ARCore: the Tlender's grid under the points
        int oi = track_ground_plane(s, ci);
        if (oi >= 0 && rep) rep->objects++;
    }
    // the simple mesh of the shot
    const char* mesh_rel = json_get_str(r, "malha", NULL);
    if (mesh_rel) {
        char mp[1024];
        resolve_path(path, mesh_rel, mp, sizeof mp);
        Mesh m;
        if (obj_mesh(mp, &m)) {
            int oi = track_recon_add_object(s, &m, true);
            if (oi >= 0) scene_rename_object(s, oi, TR("Malha do RealScan"));
            if (oi >= 0 && rep) rep->objects++, rep->meshes++;
        }
    }
    // the points: crosses of all bundles + empties at the best ones
    track_bundles_object(s, ci);
    for (int k = 0, e = 0; k < npick && e < RS_EMPTIES; k++) {
        const JsonValue* q = json_at(pts, (size_t)pick[k].index);
        float X[3];
        if (json_get_floats(q, "X", X, 3) != 3 || pick[k].n < 20) continue;
        int oi = scene_add_empty(s, v3(X[0], X[1], X[2]));
        if (oi < 0) break;
        char nm[64];
        snprintf(nm, sizeof nm, "%s %d", TR("Ponto do tracking"), ++e);
        scene_rename_object(s, oi, nm);
        s->objects[oi].empty_size = 0.05f;
        if (rep) rep->objects++;
    }
    free(pick);
    if (rep) {
        char w[160];
        snprintf(w, sizeof w, TR("RealScan: %d quadros, %d trackers, erro do solve %.3f px"), o->cam_count, made, o->error);
        io_report_warn(rep, "%s", w);
    }
    json_free(&doc);
    return true;
}

int realscan_convert_cli(const char* json_path, const char* out_tlend) {
    static Scene s;
    scene_init_default(&s);
    char err[512] = "";
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    bool ok = realscan_import_file(&s, json_path, NULL, &rep, err, sizeof err);
    if (ok) {
        View3D v;
        view3d_init(&v);
        ok = scene_save_file(&s, &v, out_tlend, err, sizeof err);
    }
    printf("%s: %s\n", out_tlend, ok ? "ok" : err);
    if (ok && rep.warnings[0]) printf("%s\n", rep.warnings);
    scene_clear(&s);
    return ok ? 0 : 1;
}

const IoFormat g_io_realscan = {
    IO_FMT_REALSCAN, IO_CAT_SPECIAL, "RealScan tracking (.rstrack, .json)", "rstrack;json",
    N_("Camera tracking do RealScan: câmera animada com a lente, o vídeo de fundo, os pontos, os planos e a malha"),
    true, false,
    realscan_import_file, NULL,
    0, 0,
    NULL, 0, NULL, 0, NULL,
};
