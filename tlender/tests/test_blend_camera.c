// Cameras and camera cuts of the .blend one to one (`tlender_tests blend-camera [folder]`): the projections against
// Cycles pixel by pixel (tests/data/blend_camera/cam_dirs.json, tools/cam_dir_ref.py), and the files of
// tools/gen_blend_cameras.py for every Blender version (tests/data/blend_camera/<kind>_<ver>.blend + its JSON):
// the camera that films each frame (markers bound to cameras: hidden from the render, in an excluded collection, of
// another scene, linked from a library), the markers (selection, Lock Markers), the preview range, the frame rate,
// every camera setting, the animated lens and focus, the World with a Sky and an HDRI, the Scene strips of an edit
// scene and of the scene itself made shots; imported by replacing the scene and by appending it; exported to every
// target and read back with the same cut. With a folder, the exports are kept there for tools/blend_camera_verify.py
// (the same JSON checked in Blender). Included by test_core.c.
#include "blend_export.h"
#include "blend_import.h"
#include "camera.h"
#include "io_json.h"
#include "nodes.h"
#include "seq_render.h"
#include "sequencer.h"
#include "shots.h"

static const int k_bc_versions[] = { 400, 402, 405, 500, 501, 503 };
#define BC_VERSIONS ((int)(sizeof k_bc_versions / sizeof k_bc_versions[0]))

static bool bc_load_json(const char* path, JsonDoc* doc, char** text) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *text = malloc((size_t)n + 1);
    bool ok = *text && fread(*text, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    char err[160];
    ok = ok && json_parse(*text, (size_t)n, doc, err, sizeof err);
    if (!ok) free(*text), *text = NULL;
    return ok;
}

static int bc_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int bc_enum(const char* v, const char* const* names, int n) {
    for (int i = 0; i < n; i++)
        if (v && strcmp(v, names[i]) == 0) return i;
    return -1;
}

static const char* const k_bc_types[] = { "PERSP", "ORTHO", "PANO" };
static const char* const k_bc_fits[] = { "AUTO", "HORIZONTAL", "VERTICAL" };
static const char* const k_bc_panos[] = { "EQUIRECTANGULAR", "FISHEYE_EQUIDISTANT", "FISHEYE_EQUISOLID", "MIRRORBALL",
                                          "FISHEYE_LENS_POLYNOMIAL", "EQUIANGULAR_CUBEMAP_FACE", "CENTRAL_CYLINDRICAL" };

// Blender's camera RNA (the JSON's) into a CameraSettings (what the importer should have made)
static void bc_settings_from_rna(const JsonValue* rna, CameraSettings* c, float* lens) {
    camera_settings_default(c);
    c->type = bc_enum(json_get_str(rna, "type", "PERSP"), k_bc_types, 3);
    c->sensor_fit = bc_enum(json_get_str(rna, "sensor_fit", "AUTO"), k_bc_fits, 3);
    c->pano_type = bc_enum(json_get_str(rna, "panorama_type", "FISHEYE_EQUISOLID"), k_bc_panos, CAM_PANO_COUNT);
    c->lens_unit = strcmp(json_get_str(rna, "lens_unit", "MILLIMETERS"), "FOV") == 0 ? CAM_LENS_FOV : CAM_LENS_MM;
    *lens = (float)json_get_num(rna, "lens", 50.0);
    c->sensor_w = (float)json_get_num(rna, "sensor_width", 36.0);
    c->sensor_h = (float)json_get_num(rna, "sensor_height", 24.0);
    c->shift_x = (float)json_get_num(rna, "shift_x", 0.0);
    c->shift_y = (float)json_get_num(rna, "shift_y", 0.0);
    c->clip_start = (float)json_get_num(rna, "clip_start", 0.1);
    c->clip_end = (float)json_get_num(rna, "clip_end", 1000.0);
    c->ortho_scale = (float)json_get_num(rna, "ortho_scale", 6.0);
    c->fisheye_fov = (float)json_get_num(rna, "fisheye_fov", c->fisheye_fov);
    c->fisheye_lens = (float)json_get_num(rna, "fisheye_lens", c->fisheye_lens);
    c->lat_min = (float)json_get_num(rna, "latitude_min", c->lat_min);
    c->lat_max = (float)json_get_num(rna, "latitude_max", c->lat_max);
    c->lon_min = (float)json_get_num(rna, "longitude_min", c->lon_min);
    c->lon_max = (float)json_get_num(rna, "longitude_max", c->lon_max);
    for (int i = 0; i < 5; i++) {
        char k[32];
        snprintf(k, sizeof k, "fisheye_polynomial_k%d", i);
        c->poly_k[i] = (float)json_get_num(rna, k, c->poly_k[i]);
    }
    c->cyl_u_min = (float)json_get_num(rna, "central_cylindrical_range_u_min", c->cyl_u_min);
    c->cyl_u_max = (float)json_get_num(rna, "central_cylindrical_range_u_max", c->cyl_u_max);
    c->cyl_v_min = (float)json_get_num(rna, "central_cylindrical_range_v_min", c->cyl_v_min);
    c->cyl_v_max = (float)json_get_num(rna, "central_cylindrical_range_v_max", c->cyl_v_max);
    c->cyl_radius = (float)json_get_num(rna, "central_cylindrical_radius", c->cyl_radius);
    c->display_size = (float)json_get_num(rna, "display_size", 1.0);
    c->passepartout_alpha = (float)json_get_num(rna, "passepartout_alpha", 0.5);
    c->use_dof = json_get_bool(rna, "dof.use_dof", false);
    c->focus_distance = (float)json_get_num(rna, "dof.focus_distance", 10.0);
    c->fstop = (float)json_get_num(rna, "dof.aperture_fstop", 2.8);
    c->blades = json_get_int(rna, "dof.aperture_blades", 0);
    c->blade_rotation = (float)json_get_num(rna, "dof.aperture_rotation", 0.0);
    c->aperture_ratio = (float)json_get_num(rna, "dof.aperture_ratio", 1.0);
    snprintf(c->focus_object, sizeof c->focus_object, "%s", json_get_str(rna, "dof.focus_object", ""));
    snprintf(c->focus_bone, sizeof c->focus_bone, "%s", json_get_str(rna, "dof.focus_subtarget", ""));
    static const struct { const char* key; uint32_t bit; } flags[] = {
        { "show_limits", CAM_SHOW_LIMITS }, { "show_passepartout", CAM_SHOW_PASSEPARTOUT }, { "show_safe_areas", CAM_SHOW_SAFE },
        { "show_name", CAM_SHOW_NAME }, { "show_sensor", CAM_SHOW_SENSOR }, { "show_safe_center", CAM_SHOW_SAFE_CENTER },
    };
    static const struct { const char* key; uint32_t bit; } guides[] = {
        { "show_composition_center", CAM_GUIDE_CENTER }, { "show_composition_center_diagonal", CAM_GUIDE_CENTER_DIAG },
        { "show_composition_thirds", CAM_GUIDE_THIRDS }, { "show_composition_golden", CAM_GUIDE_GOLDEN },
        { "show_composition_golden_tria_a", CAM_GUIDE_GOLDEN_TRI_A }, { "show_composition_golden_tria_b", CAM_GUIDE_GOLDEN_TRI_B },
        { "show_composition_harmony_tri_a", CAM_GUIDE_HARMONY_TRI_A }, { "show_composition_harmony_tri_b", CAM_GUIDE_HARMONY_TRI_B },
    };
    c->flags = 0;
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++)
        if (json_get_bool(rna, flags[i].key, false)) c->flags |= flags[i].bit;
    c->guides = 0;
    for (size_t i = 0; i < sizeof guides / sizeof guides[0]; i++)
        if (json_get_bool(rna, guides[i].key, false)) c->guides |= guides[i].bit;
}

static bool bc_close(float a, float b) { return fabsf(a - b) <= 1e-4f * fmaxf(1.0f, fmaxf(fabsf(a), fabsf(b))); }

// The camera settings that differ (names), "" when none
static void bc_settings_diff(const CameraSettings* a, float lens_a, const CameraSettings* b, float lens_b, char* out, size_t cap) {
    out[0] = 0;
    size_t n = 0;
#define BCD(cond, name) \
    if (!(cond) && n + 24 < cap) n += (size_t)snprintf(out + n, cap - n, "%s%s", n ? ", " : "", name)
    BCD(a->type == b->type, "type");
    BCD(a->sensor_fit == b->sensor_fit, "sensor_fit");
    BCD(a->type != CAM_PANO || a->pano_type == b->pano_type, "panorama_type");
    BCD(a->lens_unit == b->lens_unit, "lens_unit");
    BCD(bc_close(lens_a, lens_b), "lens");
    BCD(bc_close(a->sensor_w, b->sensor_w) && bc_close(a->sensor_h, b->sensor_h), "sensor");
    BCD(bc_close(a->shift_x, b->shift_x) && bc_close(a->shift_y, b->shift_y), "shift");
    BCD(bc_close(a->clip_start, b->clip_start) && bc_close(a->clip_end, b->clip_end), "clip");
    BCD(bc_close(a->ortho_scale, b->ortho_scale), "ortho_scale");
    BCD(bc_close(a->fisheye_fov, b->fisheye_fov) && bc_close(a->fisheye_lens, b->fisheye_lens), "fisheye");
    BCD(bc_close(a->lat_min, b->lat_min) && bc_close(a->lat_max, b->lat_max) && bc_close(a->lon_min, b->lon_min) &&
            bc_close(a->lon_max, b->lon_max), "lat/long");
    bool pk = true;
    for (int i = 0; i < 5; i++) pk = pk && bc_close(a->poly_k[i], b->poly_k[i]);
    BCD(pk, "polynomial");
    BCD(bc_close(a->cyl_u_min, b->cyl_u_min) && bc_close(a->cyl_u_max, b->cyl_u_max) && bc_close(a->cyl_v_min, b->cyl_v_min) &&
            bc_close(a->cyl_v_max, b->cyl_v_max) && bc_close(a->cyl_radius, b->cyl_radius), "cylindrical");
    BCD(bc_close(a->display_size, b->display_size), "display_size");
    BCD(bc_close(a->passepartout_alpha, b->passepartout_alpha), "passepartout_alpha");
    BCD((a->flags & 0xffff) == (b->flags & 0xffff), "show_*");
    BCD(a->guides == b->guides, "composition");
    BCD(a->use_dof == b->use_dof, "use_dof");
    BCD(bc_close(a->fstop, b->fstop) && a->blades == b->blades && bc_close(a->blade_rotation, b->blade_rotation) &&
            bc_close(a->aperture_ratio, b->aperture_ratio), "aperture");
    BCD(strcmp(a->focus_object, b->focus_object) == 0 && strcmp(a->focus_bone, b->focus_bone) == 0, "focus_object");
#undef BCD
}

// --- The projections against Cycles -----------------------------------------------------------------------------------

static void test_bc_projections(void) {
    printf("Câmeras: projeções contra o Cycles, pixel a pixel (perspectiva, deslocamento, ajuste do sensor, panorâmicas)\n");
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/blend_camera/cam_dirs.json", TLENDER_SOURCE_DIR);
    JsonDoc doc;
    char* text = NULL;
    if (!bc_load_json(path, &doc, &text)) {
        CHECK(false, "cam_dirs.json não abriu (%s)", path);
        return;
    }
    const JsonValue* cams = json_get(&doc.root, "cameras");
    for (size_t k = 0; k < json_len(cams); k++) {
        const JsonValue* cam = json_at(cams, k);
        const char* name = json_get_str(cam, "name", "?");
        int w = json_get_int(cam, "width", 1), h = json_get_int(cam, "height", 1);
        CameraSettings cs;
        float lens = 50.0f;
        bc_settings_from_rna(json_get(cam, "camera"), &cs, &lens);
        CameraView v;
        camera_view_params(&cs, lens, w, h, &v);
        const JsonValue* dirs = json_get(cam, "dirs");
        float worst = 0.0f;
        int miss = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const JsonValue* ref = json_at(dirs, (size_t)(y * w + x));
                float sx = ((float)x + 0.5f) / (float)w * 2.0f - 1.0f, sy = 1.0f - ((float)y + 0.5f) / (float)h * 2.0f;
                float px = sx * v.half_w + v.off_x, py = sy * v.half_h + v.off_y;
                vec3 d;
                bool got = true;
                if (cs.type == CAM_PANO) got = camera_pano_direction(&v, px, py, &d);
                else d = v3_norm(v3(px, py, 1.0f));
                bool has = ref && ref->type == JSON_ARRAY;
                if (has != got) {
                    miss++;
                    continue;
                }
                if (!has) continue;
                float r[3] = { 0, 0, 0 };
                for (int i = 0; i < 3; i++) r[i] = (float)json_num(json_at(ref, (size_t)i), 0.0);
                float e = sqrtf((d.x - r[0]) * (d.x - r[0]) + (d.y - r[1]) * (d.y - r[1]) + (d.z - r[2]) * (d.z - r[2]));
                if (e > worst) worst = e;
            }
        CHECK(worst < 2e-3f && miss == 0, "%-22s %dx%d: a direção do raio de cada pixel é a do Cycles (pior %.5f, %d fora do círculo diferente)",
              name, w, h, worst, miss);
    }
    json_free(&doc);
    free(text);
}

// --- The files of every version ---------------------------------------------------------------------------------------

static int bc_at(Scene* s, int frame) {
    int keep = s->frame_current;
    s->frame_current = frame;
    int c = render_find_camera(s);
    s->frame_current = keep;
    return c;
}

static bool bc_import(Scene* s, const char* path, bool append, BlendImport* imp) {
    BlendImportOptions o;
    blend_import_options_default(&o);
    o.append = append;
    o.select_imported = false;
    char err[256] = "";
    memset(imp, 0, sizeof *imp);
    bool ok = blend_import_file(s, path, &o, imp, err, sizeof err);
    if (!ok) printf("  importar %s: %s\n", path, err);
    return ok;
}

// The frames whose camera is not the JSON's ("frames": frame -> name; "shots": frame -> name); `rename`: names that
// got a suffix when appended (CamA -> CamA.001), "" none
static int bc_frames_wrong(Scene* s, const JsonValue* frames, const char* suffix, char* first, size_t cap) {
    int bad = 0;
    first[0] = 0;
    for (uint32_t i = 0; frames && frames->type == JSON_OBJECT && i < frames->count; i++) {
        int f = atoi(frames->members[i].key);
        const char* want = json_str(&frames->members[i].value, "");
        char wname[160];
        snprintf(wname, sizeof wname, "%s%s", want, suffix);
        int c = bc_at(s, f);
        if (c >= 0 && strcmp(s->objects[c].name, wname) == 0) continue;
        if (!bad) snprintf(first, cap, "quadro %d: %s, esperado %s", f, c >= 0 ? s->objects[c].name : "nenhuma", wname);
        bad++;
    }
    return bad;
}

static int bc_lost_lines(const BlendImport* imp, const char* kind) {
    int n = 0;
    size_t kl = strlen(kind);
    for (const char* p = imp->lost; p && *p;) {
        if (strncmp(p, kind, kl) == 0 && p[kl] == '\t') n++;
        const char* nl = strchr(p, '\n');
        p = nl ? nl + 1 : p + strlen(p);
    }
    return n;
}

static bool bc_world_has(const Scene* s, const char* idname) {
    const NodeTree* t = s->world.tree;
    for (int i = 0; t && i < t->node_count; i++) {
        const NodeDef* d = node_def(t->nodes[i].type);
        if (d && d->idname && strcmp(d->idname, idname) == 0) return true;
    }
    return false;
}

// Every camera of the JSON against the scene's (names with the suffix of an append)
static int bc_cameras_wrong(Scene* s, const JsonValue* cams, char* first, size_t cap) {
    int bad = 0;
    first[0] = 0;
    for (uint32_t i = 0; cams && cams->type == JSON_OBJECT && i < cams->count; i++) {
        const char* name = cams->members[i].key;
        int o = bc_object(s, name);
        CameraSettings want;
        float lens;
        bc_settings_from_rna(&cams->members[i].value, &want, &lens);
        if (strcmp(name, "CamA") == 0) lens = s->objects[o >= 0 ? o : 0].cam_lens_mm, want.focus_distance = 0; // animated
        char diff[300] = "";
        if (o < 0 || s->objects[o].type != OBJ_CAMERA) snprintf(diff, sizeof diff, "não importada");
        else {
            CameraSettings got = s->objects[o].cam;
            if (strcmp(name, "CamA") == 0) got.focus_distance = 0;
            bc_settings_diff(&got, s->objects[o].cam_lens_mm, &want, lens, diff, sizeof diff);
        }
        if (!diff[0]) continue;
        if (!bad) snprintf(first, cap, "%s: %s", name, diff);
        bad++;
    }
    return bad;
}

static void bc_check_cuts(Scene* s, const JsonValue* exp, const BlendImport* imp, const char* tag, bool replaced) {
    char first[300];
    int wrong = bc_frames_wrong(s, json_get(exp, "frames"), "", first, sizeof first);
    CHECK(wrong == 0, "%s: a câmera de cada um dos 100 quadros é a do Blender (marcadores: escondida do render, coleção excluída, outra cena, linkada)%s%s",
          tag, wrong ? " — " : "", first);
    const JsonValue* mks = json_get(exp, "markers");
    int mk_bad = 0;
    for (size_t i = 0; i < json_len(mks); i++) {
        const JsonValue* m = json_at(mks, i);
        bool found = false;
        for (int k = 0; k < s->marker_count && !found; k++) {
            const TimeMarker* t = &s->markers[k];
            found = t->frame == json_get_int(m, "frame", 0) && strcmp(t->name, json_get_str(m, "name", "")) == 0 &&
                    strcmp(t->camera, json_get_str(m, "camera", "")) == 0 && t->select == json_get_bool(m, "select", false);
        }
        mk_bad += !found;
    }
    CHECK(mk_bad == 0 && s->marker_count == (int)json_len(mks), "%s: %d marcadores com nome, quadro, câmera e seleção (%d diferentes)", tag,
          s->marker_count, mk_bad);
    wrong = bc_cameras_wrong(s, json_get(exp, "cameras"), first, sizeof first);
    CHECK(wrong == 0, "%s: os ajustes de todas as câmeras (projeções, sensor, deslocamento, clip, DOF no osso, exibição)%s%s", tag,
          wrong ? " — " : "", first);
    int cama = bc_object(s, "CamA");
    const JsonValue* la = json_get(exp, "lens_at");
    const JsonValue* fa = json_get(exp, "focus_at");
    int anim_bad = 0;
    for (uint32_t i = 0; cama >= 0 && la && i < la->count; i++) {
        int f = atoi(la->members[i].key);
        anim_evaluate_scene(s, (float)f);
        anim_bad += !bc_close(s->objects[cama].cam_lens_mm, (float)json_num(&la->members[i].value, 0));
        const JsonValue* fv = json_get(fa, la->members[i].key);
        anim_bad += !bc_close(s->objects[cama].cam.focus_distance, (float)json_num(fv, 0));
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    CHECK(cama >= 0 && anim_bad == 0, "%s: a lente e a distância do foco animadas (4 quadros)", tag);
    if (!replaced) return;
    CHECK(s->lock_markers == json_get_bool(exp, "lock_markers", false) && s->use_preview == json_get_bool(exp, "use_preview", false) &&
              s->preview_start == json_get_int(exp, "preview_start", 0) && s->preview_end == json_get_int(exp, "preview_end", 0) &&
              fabsf(s->fps - (float)json_get_num(exp, "fps", 24)) < 1e-3f && s->frame_end == json_get_int(exp, "frame_end", 0),
          "%s: travar marcadores, intervalo de prévia %d-%d, %.3f fps", tag, s->preview_start, s->preview_end, s->fps);
    CHECK(bc_world_has(s, "ShaderNodeTexSky") && bc_world_has(s, "ShaderNodeTexEnvironment") && fabsf(s->render.world_strength - 1.7f) < 1e-4f,
          "%s: o World com o Sky e o HDRI (%d nodes)", tag, s->world.tree ? s->world.tree->node_count : 0);
    CHECK(bc_lost_lines(imp, "marker") + bc_lost_lines(imp, "camera") + bc_lost_lines(imp, "shot") == 0,
          "%s: nada de câmera, marcador ou corte fora (blend-audit)", tag);
}

static void bc_check_shots(Scene* s, const JsonValue* exp, const char* tag) {
    char first[300];
    int wrong = bc_frames_wrong(s, json_get(exp, "shots"), "", first, sizeof first);
    int n = s->shots ? s->shots->count : 0;
    CHECK(wrong == 0 && n > 0 && s->shots->use, "%s: as strips de Cena viram %d shots com a câmera certa em cada quadro da cena%s%s", tag, n,
          wrong ? " — " : "", first);
}

static void test_bc_files(const char* keep_dir) {
    printf("Câmeras e cortes do .blend em todas as versões (importar, anexar, exportar e ler de volta)\n");
    for (int vi = 0; vi < BC_VERSIONS; vi++) {
        int ver = k_bc_versions[vi];
        char path[1024], jpath[1024], tag[64];
        JsonDoc doc;
        char* text = NULL;
        snprintf(path, sizeof path, "%s/tests/data/blend_camera/cuts_%d.blend", TLENDER_SOURCE_DIR, ver);
        snprintf(jpath, sizeof jpath, "%s/tests/data/blend_camera/cuts_%d.json", TLENDER_SOURCE_DIR, ver);
        if (!bc_load_json(jpath, &doc, &text)) {
            CHECK(false, "cuts_%d.json não abriu", ver);
            continue;
        }
        static Scene s, s2;
        BlendImport imp;
        // replacing the scene (as a .blend opened)
        scene_init_empty(&s);
        snprintf(tag, sizeof tag, "%d.%d substituir", ver / 100, ver % 100);
        if (bc_import(&s, path, false, &imp)) bc_check_cuts(&s, &doc.root, &imp, tag, true);
        else CHECK(false, "%s: importou", tag);
        blend_import_free(&imp);
        // appended to the default scene (File > Import), and once more (names .001: the cut follows them)
        scene_init_default(&s2);
        snprintf(tag, sizeof tag, "%d.%d anexar", ver / 100, ver % 100);
        if (bc_import(&s2, path, true, &imp)) bc_check_cuts(&s2, &doc.root, &imp, tag, false);
        blend_import_free(&imp);
        if (bc_import(&s2, path, true, &imp)) {
            char first[300];
            int wrong = bc_frames_wrong(&s2, json_get(&doc.root, "frames"), "", first, sizeof first);
            CHECK(wrong == 0, "%d.%d anexar 2 vezes: o corte continua o mesmo%s%s", ver / 100, ver % 100, wrong ? " — " : "", first);
        }
        blend_import_free(&imp);
        scene_clear(&s2);
        // exported to every target and read back: the same cut, cameras and settings
        for (int t = 0; t < blend_export_target_count(); t++) {
            const BlendTarget* bt = blend_export_target(t);
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = bt->version;
            BlendExportReport rep;
            memset(&rep, 0, sizeof rep);
            char out[1100], err[256] = "";
            if (keep_dir) snprintf(out, sizeof out, "%s/cuts_%d_to_%d.blend", keep_dir, ver, bt->version);
            else snprintf(out, sizeof out, "tlender_test_bc_%d.blend", bt->version);
            bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
            scene_init_empty(&s2);
            snprintf(tag, sizeof tag, "%d.%d -> %d.%d -> Tlender", ver / 100, ver % 100, bt->version / 100, bt->version % 100);
            if (ok && bc_import(&s2, out, false, &imp)) {
                char first[300];
                int wrong = bc_frames_wrong(&s2, json_get(&doc.root, "frames"), "", first, sizeof first);
                bool cyl_missing = bt->version < 405; // Central Cylindrical: Blender 4.2+ (4.2's DNA lacks it: exported equirectangular)
                int cw = 0;
                if (!cyl_missing || ver < 405) cw = bc_cameras_wrong(&s2, json_get(&doc.root, "cameras"), first + 150, 150);
                CHECK(wrong == 0 && cw == 0 && s2.lock_markers == s.lock_markers && s2.use_preview == s.use_preview &&
                          s2.preview_start == s.preview_start && s2.preview_end == s.preview_end && fabsf(s2.fps - s.fps) < 1e-3f &&
                          s2.marker_count == s.marker_count,
                      "%s: o mesmo corte, câmeras, marcadores, prévia e fps%s%s %s", tag, wrong || cw ? " — " : "", first, first + 150);
            } else {
                CHECK(false, "%s: exportou e importou (%s)", tag, err);
            }
            blend_import_free(&imp);
            scene_clear(&s2);
            if (!keep_dir) tl_remove_file(out);
        }
        scene_clear(&s);
        json_free(&doc);
        free(text);

        // the edit scene and the scene's own strips
        static const char* const kinds[2] = { "edit", "self" };
        for (int k = 0; k < 2; k++) {
            snprintf(path, sizeof path, "%s/tests/data/blend_camera/%s_%d.blend", TLENDER_SOURCE_DIR, kinds[k], ver);
            snprintf(jpath, sizeof jpath, "%s/tests/data/blend_camera/%s_%d.json", TLENDER_SOURCE_DIR, kinds[k], ver);
            if (!bc_load_json(jpath, &doc, &text)) {
                CHECK(false, "%s_%d.json não abriu", kinds[k], ver);
                continue;
            }
            scene_init_empty(&s);
            snprintf(tag, sizeof tag, "%d.%d %s", ver / 100, ver % 100, k ? "strips da própria cena" : "cena de edição");
            if (bc_import(&s, path, false, &imp)) {
                bc_check_shots(&s, &doc.root, tag);
                if (k == 0)
                    CHECK(strcmp(imp.scene_name, "Layout") == 0 && bc_object(&s, "Shot1") >= 0 && bc_lost_lines(&imp, "shot") == 1,
                          "%s: abre a cena filmada (%s), a edição em outros quadros anotada", tag, imp.scene_name);
                else
                    CHECK(!seq_render_active(&s) && s.seq && s.seq->strip_count == 4,
                          "%s: as strips ficam no sequenciador e o F12 renderiza a cena com o corte", tag);
                // exported and read back: the cut as markers bound to the cameras
                BlendExportOptions eo;
                blend_export_options_default(&eo);
                BlendExportReport rep;
                memset(&rep, 0, sizeof rep);
                char err[256] = "";
                BlendImport imp2;
                bool ok = blend_export_file(&s, "tlender_test_bc_shots.blend", &eo, &rep, err, sizeof err);
                scene_init_empty(&s2);
                if (ok && bc_import(&s2, "tlender_test_bc_shots.blend", false, &imp2)) {
                    if (s2.shots) s2.shots->use = false; // only the markers: the export's cut
                    char first[300];
                    int wrong = bc_frames_wrong(&s2, json_get(&doc.root, "shots"), "", first, sizeof first);
                    CHECK(wrong == 0 && rep.shot_markers == s.shots->count, "%s: exportado, o corte dos shots vira %d marcadores com câmera%s%s", tag,
                          rep.shot_markers, wrong ? " — " : "", first);
                }
                blend_import_free(&imp2);
                scene_clear(&s2);
                tl_remove_file("tlender_test_bc_shots.blend");
            }
            blend_import_free(&imp);
            scene_clear(&s);
            json_free(&doc);
            free(text);
        }
    }
}

// `tlender_tests blend-camera-frames <file.blend> <json>`: the cameras of a file evaluated frame by frame against
// Blender's (tools/blend_camera_frames.py): world matrices (the Camera Solver, parents, animation), lens, focus distance
// and the camera that films each frame. For the user's files (Shot_01 of the motion tracking).
static int test_blend_camera_frames(const char* blend, const char* json) {
    JsonDoc doc;
    char* text = NULL;
    if (!bc_load_json(json, &doc, &text)) {
        printf("%s: não abriu\n", json);
        return 1;
    }
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bc_import(&s, blend, false, &imp)) return 1;
    printf("Câmeras de %s quadro a quadro contra o Blender\n", blend);
    const JsonValue* frames = json_get(&doc.root, "frames");
    float worst_m = 0.0f, worst_lens = 0.0f, worst_focus = 0.0f;
    int cut_bad = 0, n = 0, missing = 0;
    char worst_at[160] = "";
    for (uint32_t i = 0; frames && i < frames->count; i++) {
        int f = atoi(frames->members[i].key);
        const JsonValue* fr = &frames->members[i].value;
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        const char* want = json_get_str(fr, "camera", "");
        int c = render_find_camera(&s);
        if (want[0] && (c < 0 || strcmp(s.objects[c].name, want) != 0)) cut_bad++;
        const JsonValue* obs = json_get(fr, "objects");
        for (uint32_t k = 0; obs && k < obs->count; k++) {
            int o = bc_object(&s, obs->members[k].key);
            if (o < 0) {
                missing++;
                continue;
            }
            float m[16];
            json_get_floats(&obs->members[k].value, "matrix", m, 16);
            mat4 got = object_matrix(&s.objects[o]);
            for (int e = 0; e < 16; e++) {
                float d = fabsf(got.m[e] - m[e]);
                if (d > worst_m) {
                    worst_m = d;
                    snprintf(worst_at, sizeof worst_at, "%s no quadro %d", obs->members[k].key, f);
                }
            }
            worst_lens = fmaxf(worst_lens, fabsf(s.objects[o].cam_lens_mm - (float)json_get_num(&obs->members[k].value, "lens", 0)));
            worst_focus = fmaxf(worst_focus, fabsf(s.objects[o].cam.focus_distance - (float)json_get_num(&obs->members[k].value, "focus", 0)));
            n++;
        }
    }
    printf("  %d quadros x câmera: matriz pior %.6f (%s), lente %.6f mm, foco %.6f m, corte %d diferentes\n", n, worst_m, worst_at,
           worst_lens, worst_focus, cut_bad);
    CHECK(missing == 0 && worst_m < 1e-3f, "matrizes das câmeras em %d quadros x câmera (pior diferença %.6f, %s)", n, worst_m, worst_at);
    CHECK(worst_lens < 1e-3f && worst_focus < 1e-3f, "lente e foco (pior %.6f mm, %.6f m)", worst_lens, worst_focus);
    CHECK(cut_bad == 0, "a câmera que filma cada quadro (%d diferentes)", cut_bad);
    blend_import_free(&imp);
    scene_clear(&s);
    json_free(&doc);
    free(text);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// `tlender_tests blend-reexport <in.blend> <out.blend> [version]`: Blender -> Tlender -> Blender (the import replacing
// an empty scene, the export to the target, 5.1 by default), for the checks in Blender (tools/blend_camera_frames.py on
// both files, tools/blend_camera_verify.py).
static int test_blend_reexport(const char* in, const char* out, int version) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bc_import(&s, in, false, &imp)) return 1;
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    if (version > 0) eo.target_version = version;
    BlendExportReport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    printf("%s -> %s (Blender %d): %s; %d objetos, %d câmeras, %d clipes, %d marcadores de shots\n", in, out, eo.target_version,
           ok ? "ok" : err, rep.objects, rep.cameras, rep.clips, rep.shot_markers);
    blend_import_free(&imp);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_blend_camera_all(const char* keep_dir) {
    test_bc_projections();
    test_bc_files(keep_dir);
}
