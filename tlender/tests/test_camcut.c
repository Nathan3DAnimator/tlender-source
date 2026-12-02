// Camera markers (`tlender_tests camcut`): Blender's Bind Camera to Markers (Ctrl+B in the timeline, shots.h). A marker
// bound to a camera makes the scene film through it from its frame on; the render camera switches on the right frames,
// before the first marker the first one's camera; unbinding, renaming and hiding the camera; the shots come first;
// the round trip through the .tlend and through the .blend (every export target). Included by test_core.c after
// test_shots.c.
#include "blend_export.h"
#include "blend_import.h"
#include "shots.h"

static int camcut_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int camcut_at(Scene* s, int frame) {
    int keep = s->frame_current;
    s->frame_current = frame;
    int c = render_find_camera(s);
    s->frame_current = keep;
    return c;
}

static const char* camcut_name(const Scene* s, int o) { return o >= 0 && o < s->object_count ? s->objects[o].name : "-"; }

// The marker at a frame (the first one), -1
static int camcut_marker(const Scene* s, int frame) {
    for (int i = 0; i < s->marker_count; i++)
        if (s->markers[i].frame == frame) return i;
    return -1;
}

// The camera filming at each frame of [a, b] matches `want` (camera names); returns how many frames do
static int camcut_frames_match(Scene* s, int a, int b, const char* const* want) {
    int ok = 0;
    for (int f = a; f <= b; f++) ok += strcmp(camcut_name(s, camcut_at(s, f)), want[f - a]) == 0;
    return ok;
}

static void test_camcut_markers(void) {
    printf("Cortes de câmera: marcadores ligados a câmeras (Ctrl+B)\n");
    static Scene s, back;
    scene_init_default(&s);
    int cam_a = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam_a = i;
    int cam_b = scene_add_camera(&s, v3(6, -2, 3), v3(1.2f, 0, 1.0f));
    scene_rename_object(&s, cam_b, "CamB");
    int cube = camcut_find(&s, "Cube");
    s.frame_start = 1;
    s.frame_end = 40;
    s.active = cube;
    int def = camcut_at(&s, 1);
    CHECK(cam_a >= 0 && cam_b >= 0 && def == cam_a && markers_camera_count(&s) == 0 && markers_camera_at(&s, 10) < 0,
          "sem marcadores com câmera a câmera é a de sempre (%s)", camcut_name(&s, def));

    // An ordinary marker on frame 10 (M), then Ctrl+B on frames 1 (A), 10 (B: the same marker) and 25 (A)
    s.markers = calloc(4, sizeof *s.markers);
    s.marker_cap = 4;
    s.markers[0].frame = 10;
    snprintf(s.markers[0].name, sizeof s.markers[0].name, "F_10");
    s.marker_count = 1;
    int m1 = marker_camera_bind(&s, 1, cam_a);
    int m10 = marker_camera_bind(&s, 10, cam_b);
    int m25 = marker_camera_bind(&s, 25, cam_a);
    int sel = 0;
    for (int i = 0; i < s.marker_count; i++) sel += s.markers[i].select;
    CHECK(s.marker_count == 3 && m10 == 0 && m1 == 1 && m25 == 2 && strcmp(s.markers[0].name, "F_10") == 0 &&
              strcmp(s.markers[0].camera, "CamB") == 0 && s.markers[1].name[0] == 0 && sel == 1 && s.markers[2].select,
          "Ctrl+B: o marcador do quadro 10 é religado (nome mantido), os quadros 1 e 25 ganham marcadores novos; só o último fica selecionado (%d marcadores)",
          s.marker_count);
    CHECK(marker_camera_bind(&s, 30, cube) < 0 && s.marker_count == 3, "um objeto que não é câmera não é ligado");
    char label[TL_NAME_LEN * 2 + 4];
    marker_label(&s.markers[0], label, (int)sizeof label);
    char label1[TL_NAME_LEN * 2 + 4];
    marker_label(&s.markers[1], label1, (int)sizeof label1);
    CHECK(strcmp(label, "F_10 (CamB)") == 0 && strcmp(label1, "Camera") == 0, "o marcador mostra o nome da câmera (\"%s\", \"%s\")", label1, label);

    // The switch on the right frames: 1..9 A, 10..24 B, 25..40 A; before the first marker, the first one's camera
    const char* want[40];
    for (int f = 1; f <= 40; f++) want[f - 1] = f < 10 ? "Camera" : f < 25 ? "CamB" : "Camera";
    int ok = camcut_frames_match(&s, 1, 40, want);
    CHECK(ok == 40, "a câmera troca nos quadros certos: 1-9 Camera, 10-24 CamB, 25-40 Camera (%d de 40 quadros)", ok);
    s.markers[1].frame = 5; // moved: 5..9 A, before it also A (the first marker's camera)
    CHECK(camcut_at(&s, 0) == cam_a && camcut_at(&s, 4) == cam_a && camcut_at(&s, 9) == cam_a && camcut_at(&s, 10) == cam_b,
          "antes do primeiro marcador vale a câmera dele (quadros 0 e 4: %s)", camcut_name(&s, camcut_at(&s, 4)));
    s.markers[1].frame = 1;
    s.markers[1].camera[0] = 0; // the first marker unbound: before frame 10 the first camera marker left is CamB's
    CHECK(camcut_at(&s, 3) == cam_b, "sem câmera no quadro 1, antes do quadro 10 vale a CamB (o primeiro ligado)");
    snprintf(s.markers[1].camera, sizeof s.markers[1].camera, "Camera");

    // The active object being a camera does not change the cut (as Blender: the markers set the scene camera)
    s.active = cam_b;
    CHECK(camcut_at(&s, 3) == cam_a && camcut_at(&s, 30) == cam_a, "a câmera ativa não muda o corte dos marcadores");
    s.active = cube;

    // Hidden from the render: skipped (frames 10..24 fall back to the marker before)
    s.objects[cam_b].hide_render = true;
    CHECK(camcut_at(&s, 15) == cam_a, "câmera escondida do render: o marcador dela é pulado (quadro 15: %s)", camcut_name(&s, camcut_at(&s, 15)));
    s.objects[cam_b].hide_render = false;

    // Renamed: the marker follows
    scene_rename_object(&s, cam_b, "Lateral");
    CHECK(strcmp(s.markers[0].camera, "Lateral") == 0 && camcut_at(&s, 15) == cam_b, "câmera renomeada: o marcador acompanha (%s)", s.markers[0].camera);

    // The shots' cut comes first
    shot_add(&s, "sh010", 12, 20, cam_a);
    CHECK(camcut_at(&s, 15) == cam_a && camcut_at(&s, 22) == cam_b, "os shots vêm antes dos marcadores (quadro 15 do shot: %s; 22 fora dele: %s)",
          camcut_name(&s, camcut_at(&s, 15)), camcut_name(&s, camcut_at(&s, 22)));
    free(s.shots);
    s.shots = NULL;

    // Unbind: the selected markers lose their camera
    for (int i = 0; i < s.marker_count; i++) s.markers[i].select = i == 2;
    int n = markers_camera_unbind_selected(&s);
    CHECK(n == 1 && !s.markers[2].camera[0] && s.marker_count == 3 && camcut_at(&s, 30) == cam_b,
          "desligar: o marcador do quadro 25 fica sem câmera e continua lá; o quadro 30 volta à Lateral");
    CHECK(markers_camera_unbind_selected(&s) == 0, "desligar de novo não muda nada");
    marker_camera_bind(&s, 25, cam_a);

    // .tlend
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "test_camcut.tlend";
    bool saved = scene_save_file(&s, &v, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    CHECK(loaded, ".tlend gravado e lido (%s)", err);
    if (loaded) {
        int same = back.marker_count == s.marker_count;
        for (int i = 0; same && i < s.marker_count; i++)
            same = back.markers[i].frame == s.markers[i].frame && strcmp(back.markers[i].name, s.markers[i].name) == 0 &&
                   strcmp(back.markers[i].camera, s.markers[i].camera) == 0;
        const char* want2[40];
        for (int f = 1; f <= 40; f++) want2[f - 1] = f < 10 ? "Camera" : f < 25 ? "Lateral" : "Camera";
        int okb = camcut_frames_match(&back, 1, 40, want2);
        CHECK(same && okb == 40, ".tlend: marcadores e câmeras voltam iguais e o corte também (%d de 40 quadros)", okb);
        FILE* f = tl_fopen(path, "r");
        int mkcam = 0;
        char line[512];
        while (f && fgets(line, sizeof line, f)) mkcam += strncmp(line, "mkcam ", 6) == 0;
        if (f) fclose(f);
        CHECK(mkcam == 3, ".tlend: uma linha mkcam por marcador ligado (%d)", mkcam);
        scene_clear(&back);
    }
    remove(path);

    // .blend: every export target, read back
    const char* tdir = getenv("TEMP");
    BlendImportOptions io;
    blend_import_options_default(&io);
    for (int ti = 0; ti < blend_export_target_count(); ti++) {
        const BlendTarget* t = blend_export_target(ti);
        char bpath[1100];
        snprintf(bpath, sizeof bpath, "%s/tlender_camcut_%d.blend", tdir && tdir[0] ? tdir : ".", t->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = t->version;
        BlendExportReport rep;
        bool ok1 = blend_export_file(&s, bpath, &eo, &rep, err, sizeof err);
        CHECK(ok1, ".blend %d exportado (%s)", t->version, err);
        if (!ok1) continue;
        static Scene r;
        scene_init_empty(&r);
        BlendImport imp;
        bool rd = blend_import_file(&r, bpath, &io, &imp, err, sizeof err);
        CHECK(rd, ".blend %d lido de volta (%s)", t->version, err);
        if (rd) {
            blend_import_free(&imp);
            int bound = 0;
            for (int i = 0; i < s.marker_count; i++) {
                int k = camcut_marker(&r, s.markers[i].frame);
                bound += k >= 0 && strcmp(r.markers[k].camera, s.markers[i].camera) == 0;
            }
            const char* want3[40];
            for (int f = 1; f <= 40; f++) want3[f - 1] = f < 10 ? "Camera" : f < 25 ? "Lateral" : "Camera";
            int okc = camcut_frames_match(&r, 1, 40, want3);
            CHECK(bound == s.marker_count && okc == 40, ".blend %d: TimeMarker.camera de ida e volta (%d de %d marcadores; corte certo em %d de 40 quadros)",
                  t->version, bound, s.marker_count, okc);
        }
        scene_clear(&r);
        remove(bpath);
    }
    scene_clear(&s);
}

static void test_camcut_all(void) { test_camcut_markers(); }
