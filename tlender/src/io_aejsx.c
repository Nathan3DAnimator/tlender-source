// After Effects bridge (plan item I40): see io_aejsx.h.
#include "io_aejsx.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "camera.h"
#include "i18n.h"
#include "platform.h"
#include "render.h"

typedef struct Buf {
    char* p;
    size_t len, cap;
    bool fail;
} Buf;

static void bprintf(Buf* b, const char* fmt, ...) {
    if (b->fail) return;
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int n = vsnprintf(b->p ? b->p + b->len : NULL, b->p ? b->cap - b->len : 0, fmt, ap);
        va_end(ap);
        if (n < 0) {
            b->fail = true;
            return;
        }
        if (b->p && b->len + (size_t)n < b->cap) {
            b->len += (size_t)n;
            return;
        }
        size_t c = b->cap ? b->cap * 2 : 4096;
        while (c < b->len + (size_t)n + 1) c *= 2;
        char* q = realloc(b->p, c);
        if (!q) {
            b->fail = true;
            return;
        }
        b->p = q;
        b->cap = c;
    }
}

// A JavaScript string literal (quotes and backslashes escaped, control characters dropped)
static void bstr(Buf* b, const char* s) {
    bprintf(b, "\"");
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') bprintf(b, "\\%c", *s);
        else if ((unsigned char)*s >= 32) bprintf(b, "%c", *s);
    }
    bprintf(b, "\"");
}

static vec3 to_ae(vec3 p, float s, float cx, float cy) { return v3(cx + p.x * s, cy - p.z * s, p.y * s); }

// The roll of the camera around its view axis, against an auto-oriented camera (its up kept toward the world's up)
static float camera_roll_deg(vec3 fwd, vec3 up) {
    vec3 world_up = v3(0, 0, 1);
    vec3 right0 = v3_cross(fwd, world_up);
    if (v3_len(right0) < 1e-6f) return 0.0f; // looking straight up or down: no reference
    right0 = v3_norm(right0);
    vec3 up0 = v3_cross(right0, fwd);
    float c = v3_dot(up, up0), sn = v3_dot(v3_cross(up0, up), fwd);
    return atan2f(sn, c) * 180.0f / TL_PI;
}

static void key_times(Buf* b, int f0, int f1, float fps) {
    bprintf(b, "[");
    for (int f = f0; f <= f1; f++) bprintf(b, "%s%.6g", f > f0 ? "," : "", (double)(f - f0) / fps);
    bprintf(b, "]");
}

char* aejsx_build(Scene* s, int camera, const int* objects, int n, float ppm, int f0, int f1) {
    if (camera < 0) camera = render_find_camera(s);
    if (camera < 0 || camera >= s->object_count || s->objects[camera].type != OBJ_CAMERA) return NULL;
    if (f1 < f0) f0 = s->frame_start, f1 = s->frame_end;
    if (f1 < f0) f1 = f0;
    int frames = f1 - f0 + 1;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    int w = s->render.res_x * s->render.res_percent / 100, h = s->render.res_y * s->render.res_percent / 100;
    if (w < 4) w = 4;
    if (h < 4) h = 4;
    if (ppm <= 0.0f) ppm = 100.0f;
    float cx = 0.5f * (float)w, cy = 0.5f * (float)h;
    // the nulls: the given objects, or the selected ones other than the camera
    int* list = malloc(sizeof *list * (size_t)(s->object_count + 1));
    if (!list) return NULL;
    int nn = 0;
    if (objects) {
        for (int i = 0; i < n; i++)
            if (objects[i] >= 0 && objects[i] < s->object_count && objects[i] != camera) list[nn++] = objects[i];
    } else {
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].selected && i != camera) list[nn++] = i;
    }
    // every frame's values: the camera's position, point of interest, roll and zoom, each null's position
    size_t per = 3 + 3 + 1 + 1 + 3 * (size_t)nn;
    float* val = malloc(sizeof *val * per * (size_t)frames);
    if (!val) {
        free(list);
        return NULL;
    }
    int keep = s->frame_current;
    for (int k = 0; k < frames; k++) {
        anim_evaluate_scene(s, (float)(f0 + k));
        scene_update_world(s);
        float* v = val + per * (size_t)k;
        const Object* c = &s->objects[camera];
        mat4 m = object_matrix(c);
        vec3 pos = mat4_mul_point(m, v3(0, 0, 0));
        vec3 fwd = v3_norm(mat4_mul_dir(m, v3(0, 0, -1)));
        vec3 up = v3_norm(mat4_mul_dir(m, v3(0, 1, 0)));
        vec3 p = to_ae(pos, ppm, cx, cy), poi = to_ae(v3_add(pos, v3_scale(fwd, 10.0f)), ppm, cx, cy);
        v[0] = p.x, v[1] = p.y, v[2] = p.z;
        v[3] = poi.x, v[4] = poi.y, v[5] = poi.z;
        v[6] = camera_roll_deg(fwd, up);
        float sensor = c->cam.sensor_w > 0.0f ? c->cam.sensor_w : 36.0f;
        v[7] = (float)w * c->cam_lens_mm / sensor;
        for (int j = 0; j < nn; j++) {
            vec3 q = to_ae(object_world_pos(&s->objects[list[j]]), ppm, cx, cy);
            v[8 + 3 * j] = q.x, v[9 + 3 * j] = q.y, v[10 + 3 * j] = q.z;
        }
    }
    anim_evaluate_scene(s, (float)keep);
    scene_update_world(s);
    Buf b = { 0 };
    bprintf(&b, "// Tlender: After Effects comp with the scene's camera and nulls (File > Scripts > Run Script File)\n");
    bprintf(&b, "// %d x %d, %.6g fps, frames %d-%d, %.6g pixels per meter\n", w, h, fps, f0, f1, ppm);
    bprintf(&b, "(function () {\n    app.beginUndoGroup(\"Tlender\");\n    var comp = app.project.items.addComp(");
    bstr(&b, s->objects[camera].name);
    bprintf(&b, ", %d, %d, 1.0, %.6g, %.6g);\n", w, h, (double)frames / fps, fps);
    bprintf(&b, "    var t = ");
    key_times(&b, f0, f1, fps);
    bprintf(&b, ";\n    var cam = comp.layers.addCamera(");
    bstr(&b, s->objects[camera].name);
    bprintf(&b, ", [%.6g, %.6g]);\n    cam.autoOrient = AutoOrientType.CAMERA_OR_POINT_OF_INTEREST;\n", cx, cy);
    static const char* const props[4] = { "transform.position", "transform.pointOfInterest", "transform.zRotation", "cameraOption.zoom" };
    static const int offs[4] = { 0, 3, 6, 7 }, dims[4] = { 3, 3, 1, 1 };
    for (int pi = 0; pi < 4; pi++) {
        bprintf(&b, "    cam.%s.setValuesAtTimes(t, [", props[pi]);
        for (int k = 0; k < frames; k++) {
            const float* v = val + per * (size_t)k + offs[pi];
            if (dims[pi] == 3) bprintf(&b, "%s[%.6g, %.6g, %.6g]", k ? ", " : "", v[0], v[1], v[2]);
            else bprintf(&b, "%s%.6g", k ? ", " : "", v[0]);
        }
        bprintf(&b, "]);\n");
    }
    for (int j = 0; j < nn; j++) {
        bprintf(&b, "    var n%d = comp.layers.addNull();\n    n%d.threeDLayer = true;\n    n%d.name = ", j, j, j);
        bstr(&b, s->objects[list[j]].name);
        bprintf(&b, ";\n    n%d.transform.position.setValuesAtTimes(t, [", j);
        for (int k = 0; k < frames; k++) {
            const float* v = val + per * (size_t)k + 8 + 3 * j;
            bprintf(&b, "%s[%.6g, %.6g, %.6g]", k ? ", " : "", v[0], v[1], v[2]);
        }
        bprintf(&b, "]);\n");
    }
    bprintf(&b, "    comp.openInViewer();\n    app.endUndoGroup();\n})();\n");
    free(val);
    free(list);
    if (b.fail) {
        free(b.p);
        return NULL;
    }
    return b.p;
}

static bool aejsx_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    int f0 = opt && opt->frame_end >= opt->frame_start ? opt->frame_start : s->frame_start;
    int f1 = opt && opt->frame_end >= opt->frame_start ? opt->frame_end : s->frame_end;
    char* text = aejsx_build(s, -1, NULL, 0, 100.0f, f0, f1);
    if (!text) {
        snprintf(err, err_cap, "%s", TR("A cena não tem câmera para levar ao After Effects."));
        return false;
    }
    FILE* f = tl_fopen(path, "wb");
    bool ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
    if (f && fclose(f) != 0) ok = false;
    free(text);
    if (!ok) {
        snprintf(err, err_cap, "%s", TR("Erro ao gravar o arquivo."));
        return false;
    }
    if (rep) {
        rep->cameras = 1;
        rep->frames = f1 - f0 + 1;
    }
    return true;
}

const IoFormat g_io_aejsx = {
    IO_FMT_AEJSX, IO_CAT_SPECIAL, "After Effects (.jsx)", "jsx",
    N_("Script do After Effects: uma composição com a câmera da cena e um null por objeto selecionado, com uma key por quadro"),
    false, true,
    NULL, aejsx_export_file,
    0, 0,
    NULL, 0, NULL, 0, NULL,
};
