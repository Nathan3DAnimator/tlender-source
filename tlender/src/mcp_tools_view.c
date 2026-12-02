// MCP tools, F5: the AI checks its own work (render_view measure raycast; mcp_tool_util.h). All of them only read the
// scene (edits = false: no undo step, allowed in the read only access).
#include "mcp_tool_util.h"

#include "anim.h"
#include "imagelib.h"
#include "mcp_anim.h"
#include "texpaint.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "platform.h"
#include "render.h"
#include "rig.h"
#include "scene.h"

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define S_END "}}"
#define REQ(list) "},\"required\":[" list "]}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_V3(n, d) "\"" n "\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"" d "\"}"
#define P_NAMES(n, d) "\"" n "\":{\"type\":[\"array\",\"string\"],\"items\":{\"type\":\"string\"},\"description\":\"" d "\"}"

// 0 absent, 1 read, -1 refused (mcp_fail done): 3 finite numbers within MCP_MESH_MAX_COORD.
static int arg_point(McpCall* c, const char* key, vec3* out) {
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return 0;
    double d[3] = { 0 };
    bool ok = v->type == JSON_ARRAY && v->count == 3;
    for (int k = 0; ok && k < 3; k++) {
        ok = v->items[k].type == JSON_NUMBER && fabs(v->items[k].num) <= MCP_MESH_MAX_COORD;
        d[k] = v->items[k].num;
    }
    if (!ok) {
        mcp_fail(c, "\"%s\" must be [x,y,z]: 3 finite numbers up to 1e6", key);
        return -1;
    }
    *out = v3((float)d[0], (float)d[1], (float)d[2]);
    return 1;
}

static void jw_examples(JsonWriter* w, const char* key, const uint32_t* list, uint32_t n) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (uint32_t i = 0; i < n && i < MCP_WARN_LIST_MAX; i++) jw_int(w, list[i]);
    jw_arr_end(w);
}

// --- measure ------------------------------------------------------------------------------------------------------

static int t_measure(McpCall* c) {
    int obj = -1, mesh = -1;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mesh);
    if (!m) return MCP_DONE;
    const char* space = mcp_arg_str(c, "space", "world");
    bool world = strcmp(space, "world") == 0;
    if (!world && strcmp(space, "local") != 0) return mcp_fail(c, "\"space\": \"world\" (default) or \"local\" (the mesh's own coordinates)");
    int evaluated = mcp_arg_evaluated(c);
    if (evaluated < 0) return MCP_DONE;
    Scene* s = c->host->scene;
    const Mesh* read = m;
    if (evaluated && !(read = mcp_need_evaluated(c, obj))) return MCP_DONE;
    mat4 xf = mat4_identity();
    if (world) {
        scene_update_world(s);
        xf = object_matrix(&s->objects[obj]);
    }
    McpMeshMeasure r;
    if (!mcp_mesh_measure(read, world ? &xf : NULL, &r)) return mcp_fail(c, "out of memory measuring the mesh");
    int mods = 0;
    for (int i = 0; i < s->mods.count; i++) mods += s->mods.items[i].object == obj;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "space", world ? "world" : "local");
    if (evaluated) jw_kbool(&w, "evaluated", true); // its edge indices are not the base mesh's: no topo
    else {
        jw_key(&w, "topo");
        jw_int(&w, m->topo_stamp);
    }
    jw_key(&w, "bounds");
    jw_obj_begin(&w);
    mcp_jw_kv3(&w, "min", r.bmin);
    mcp_jw_kv3(&w, "max", r.bmax);
    mcp_jw_kv3(&w, "size", v3_sub(r.bmax, r.bmin));
    mcp_jw_kv3(&w, "center", v3_scale(v3_add(r.bmin, r.bmax), 0.5f));
    jw_obj_end(&w);
    jw_key(&w, "area");
    mcp_jw_num(&w, r.area);
    jw_key(&w, "volume");
    mcp_jw_num(&w, r.volume);
    jw_kbool(&w, "closed", r.closed);
    jw_key(&w, "boundary_edges");
    jw_obj_begin(&w);
    jw_key(&w, "n");
    jw_int(&w, r.boundary_edges);
    jw_examples(&w, "first", r.first_boundary, r.boundary_edges);
    jw_obj_end(&w);
    jw_key(&w, "nonmanifold_edges");
    jw_int(&w, r.nonmanifold_edges);
    if (r.nonmanifold_edges) jw_examples(&w, "nonmanifold_first", r.first_nonmanifold, r.nonmanifold_edges);
    jw_key(&w, "flipped_edges");
    jw_int(&w, r.flipped_edges);
    if (r.flipped_edges) jw_examples(&w, "flipped_first", r.first_flipped, r.flipped_edges);
    jw_key(&w, "loose");
    jw_obj_begin(&w);
    jw_key(&w, "v");
    jw_int(&w, r.loose_verts);
    jw_key(&w, "e");
    jw_int(&w, r.loose_edges);
    jw_obj_end(&w);
    jw_key(&w, "degenerate_faces");
    jw_int(&w, r.degenerate_faces);
    jw_key(&w, "modifiers");
    jw_int(&w, mods);
    if (mods && !evaluated)
        jw_kstr(&w, "note", "these are the base mesh's measures: the modifiers are not applied (evaluated:true measures with them)");
    mcp_jw_shared_with(&w, s, mesh, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- raycast ------------------------------------------------------------------------------------------------------

typedef struct Hit {
    int obj;
    uint32_t face;
    float t;
} Hit;

static void ray_object(const Scene* s, int i, vec3 origin, vec3 dir, float max_dist, Hit* best) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].used) return;
    mat4 inv;
    if (!mat4_inverse(object_matrix(o), &inv)) return; // flattened to nothing: no surface to hit
    // The local direction is not renormalized, so the hit parameter stays a world distance (as object_ray_hit).
    uint32_t face = 0;
    float t = mesh_ray_hit(&s->meshes[o->mesh], mat4_mul_point(inv, origin), mat4_mul_dir(inv, dir), &face);
    if (t >= 0.0f && t <= max_dist && (best->obj < 0 || t < best->t)) *best = (Hit){ i, face, t };
}

// The face's geometric normal in the world (Newell on its placed corners; a mirrored object keeps it outward).
static vec3 world_face_normal(const Mesh* m, uint32_t f, mat4 xf) {
    vec3 n = v3(0, 0, 0);
    uint32_t start = m->face_start[f], count = m->face_size[f];
    vec3 first = mat4_mul_point(xf, m->co[m->loops[start]]);
    for (uint32_t k = 1; k + 1 < count; k++) {
        vec3 a = v3_sub(mat4_mul_point(xf, m->co[m->loops[start + k]]), first);
        vec3 b = v3_sub(mat4_mul_point(xf, m->co[m->loops[start + k + 1]]), first);
        n = v3_add(n, v3_cross(a, b));
    }
    vec3 x = v3(xf.m[0], xf.m[1], xf.m[2]), y = v3(xf.m[4], xf.m[5], xf.m[6]), z = v3(xf.m[8], xf.m[9], xf.m[10]);
    if (v3_dot(v3_cross(x, y), z) < 0.0f) n = v3_scale(n, -1.0f);
    return v3_norm(n);
}

static int t_raycast(McpCall* c) {
    vec3 origin, dir;
    int a = arg_point(c, "origin", &origin);
    if (a < 0) return MCP_DONE;
    int b = arg_point(c, "dir", &dir);
    if (b < 0) return MCP_DONE;
    if (!a || !b) return mcp_fail(c, "\"origin\" and \"dir\" are required: [x,y,z] in world coordinates");
    float len = v3_len(dir);
    if (!(len > 1e-9f)) return mcp_fail(c, "\"dir\" has no length: give a direction such as [0,0,-1]");
    dir = v3_scale(dir, 1.0f / len);
    double max_dist = mcp_arg_num(c, "max_dist", FLT_MAX);
    if (!(max_dist > 0.0)) return mcp_fail(c, "\"max_dist\" must be a positive distance in meters");
    float limit = max_dist < FLT_MAX ? (float)max_dist : FLT_MAX;
    Scene* s = c->host->scene;
    scene_update_world(s);
    Hit best = { -1, 0, 0 };
    const JsonValue* list = mcp_arg(c, "objects");
    if (list) { // those, hidden or not
        uint32_t n = list->type == JSON_ARRAY ? list->count : list->type == JSON_STRING ? 1 : 0;
        if (!n) return mcp_fail(c, "\"objects\" is a list of mesh object names (or leave it out: every visible mesh)");
        for (uint32_t k = 0; k < n; k++) {
            const JsonValue* v = list->type == JSON_ARRAY ? &list->items[k] : list;
            int i = v->type == JSON_STRING ? mcp_find_object(s, v->str) : -1;
            if (i < 0) return mcp_fail(c, "objects[%u] is not the name of an object (list_objects has the names)", k);
            if (s->objects[i].type != OBJ_MESH)
                return mcp_fail(c, "objects[%u] \"%s\" is not a mesh object (list_objects with type MESH)", k, s->objects[i].name);
            ray_object(s, i, origin, dir, limit, &best);
        }
    } else
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].visible) ray_object(s, i, origin, dir, limit, &best);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kbool(&w, "hit", best.obj >= 0);
    if (best.obj >= 0) {
        const Object* o = &s->objects[best.obj];
        const Mesh* m = &s->meshes[o->mesh];
        jw_kstr(&w, "object", o->name);
        jw_key(&w, "face");
        jw_int(&w, best.face);
        jw_key(&w, "topo");
        jw_int(&w, m->topo_stamp);
        mcp_jw_kv3(&w, "point", v3_add(origin, v3_scale(dir, best.t)));
        mcp_jw_kv3(&w, "normal", world_face_normal(m, best.face, object_matrix(o)));
        jw_key(&w, "distance");
        mcp_jw_num(&w, best.t);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- render_view ----------------------------------------------------------------------------------------------------

#define VIEW_MAX 6
#define VIEW_SAMPLES_MAX 256
#define VIEW_SIZE_MIN 64
#define VIEW_SIZE_MAX 1024

// The named views, as Blender's numpad: where the eye is from the center of what is framed, and the picture's up.
static const struct ViewPreset {
    const char* name;
    float from[3], up[3];
} k_presets[] = {
    { "front", { 0, -1, 0 }, { 0, 0, 1 } }, { "back", { 0, 1, 0 }, { 0, 0, 1 } },   { "left", { -1, 0, 0 }, { 0, 0, 1 } },
    { "right", { 1, 0, 0 }, { 0, 0, 1 } },  { "top", { 0, 0, 1 }, { 0, 1, 0 } },    { "bottom", { 0, 0, -1 }, { 0, -1, 0 } },
    { "persp", { 1, -1, 0.7f }, { 0, 0, 1 } },
};

typedef struct ViewShot {
    const char* name;
    vec3 eye, target, fwd, right, up;
} ViewShot;

// A render_view in progress (McpCall.state): one RenderJob at a time, each view into its cell of the canvas.
typedef struct ViewState {
    RenderJob* job; // of shot[at]; owned here
    double t0, limit;
    ViewShot shot[VIEW_MAX];
    int n, at, cell, cols, rows, samples;
    float half;      // half width of the picture: its tangent, or meters when ortho
    float lens_mm, ortho_size;
    bool partial, hidden;
    bool has_frame, has_sim; // "frame": the scene seen at it; has_sim: something in it only has the current frame's state
    bool has_frame_driver;   // ...and a driver expression reads `frame` (the current one while rendering another)
    float frame;
    char object[TL_NAME_LEN];
    uint8_t* canvas; // cols * cell by rows * cell, RGBA8; owned here
} ViewState;

static void view_free(McpCall* c) {
    ViewState* st = c->state;
    if (!st) return;
    if (st->job) {
        render_cancel(st->job);
        render_free(st->job);
    }
    free(st->canvas);
    free(st);
    c->state = NULL;
}

// The world box of the object, or (obj < 0) of every geometry the render draws. False: nothing to frame.
static bool frame_box(const Scene* s, int obj, vec3* lo, vec3* hi) {
    if (obj >= 0) {
        object_world_bounds(s, &s->objects[obj], lo, hi);
        return true;
    }
    bool any = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!object_renders(o) || (o->type != OBJ_MESH && o->type != OBJ_CURVE && o->type != OBJ_HAIR && o->type != OBJ_VOLUME)) continue;
        if (o->type == OBJ_MESH && (o->mesh < 0 || !s->meshes[o->mesh].vert_count)) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        *lo = any ? v3_min(*lo, a) : a;
        *hi = any ? v3_max(*hi, b) : b;
        any = true;
    }
    return any;
}

// The picture's axes from eye, target and the wanted up. False: up lies along the line of sight (or eye == target).
static bool aim(ViewShot* v, vec3 up) {
    vec3 d = v3_sub(v->target, v->eye);
    if (!(v3_len(d) > 1e-6f)) return false;
    v->fwd = v3_norm(d);
    vec3 right = v3_cross(v->fwd, v3_norm(up));
    if (!(v3_len(right) > 1e-4f)) return false;
    v->right = v3_norm(right);
    v->up = v3_cross(v->right, v->fwd);
    return true;
}

static bool arg_range(McpCall* c, const char* key, double def, double lo, double hi, bool integer, double* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi) || (integer && v->num != floor(v->num))) {
        mcp_fail(c, "\"%s\" must be %s from %g to %g", key, integer ? "a whole number" : "a number", lo, hi);
        return false;
    }
    *out = v->num;
    return true;
}

// Every argument checked and every camera placed. False after mcp_fail.
static bool view_setup(McpCall* c, ViewState* st) {
    double samples, size, lens, ortho, limit;
    if (!arg_range(c, "samples", 8, 1, VIEW_SAMPLES_MAX, true, &samples) ||
        !arg_range(c, "max_size", 512, VIEW_SIZE_MIN, VIEW_SIZE_MAX, true, &size) || !arg_range(c, "lens_mm", 50, 1, 1000, false, &lens) ||
        !arg_range(c, "ortho_size", 0, 1e-4, 1e6, false, &ortho) || !arg_range(c, "time_limit", 60, 1, 600, false, &limit))
        return false;
    if (mcp_arg(c, "lens_mm") && mcp_arg(c, "ortho_size")) {
        mcp_fail(c, "give \"lens_mm\" (perspective) or \"ortho_size\" (orthographic), not both");
        return false;
    }
    vec3 eye = v3(0, 0, 0), target = v3(0, 0, 0), up = v3(0, 0, 1);
    int has_eye = arg_point(c, "eye", &eye);
    if (has_eye < 0) return false;
    int has_target = arg_point(c, "target", &target);
    if (has_target < 0) return false;
    int has_up = arg_point(c, "up", &up);
    if (has_up < 0) return false;
    const JsonValue* views = mcp_arg(c, "views");
    if (has_eye && views) {
        mcp_fail(c, "give \"eye\" (one free view) or \"views\" (named views), not both");
        return false;
    }
    if (!has_eye && (has_target || has_up)) {
        mcp_fail(c, "\"target\" and \"up\" go with \"eye\"");
        return false;
    }

    Scene* s = c->host->scene;
    int obj = -1;
    if (mcp_arg(c, "object") && mcp_need_object(c, "object", &obj)) return false;
    scene_update_world(s);
    vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    bool boxed = frame_box(s, obj, &lo, &hi);
    vec3 center = v3_scale(v3_add(lo, hi), 0.5f);
    float radius = 0.5f * v3_len(v3_sub(hi, lo));
    if (!(radius > 1e-4f)) radius = 1.0f;

    st->samples = (int)samples;
    st->limit = limit;
    st->ortho_size = (float)ortho;
    st->lens_mm = (float)lens;
    st->half = ortho > 0 ? (float)(0.5 * ortho) : (float)(18.0 / lens); // Blender's 36 mm sensor, a square picture
    if (obj >= 0) {
        snprintf(st->object, sizeof st->object, "%s", s->objects[obj].name);
        st->hidden = !object_renders(&s->objects[obj]);
    }
    if (has_eye) {
        if (!has_target && !boxed) {
            mcp_fail(c, "there is nothing to look at: give \"target\" too");
            return false;
        }
        ViewShot* v = &st->shot[0];
        *v = (ViewShot){ .name = "custom", .eye = eye, .target = has_target ? target : center };
        bool ok = aim(v, up);
        if (!ok && !has_up) ok = aim(v, v3(0, 1, 0)); // looking straight up or down
        if (!ok) {
            mcp_fail(c, "the view has no direction: \"eye\" and \"target\" must differ and \"up\" must not lie along the line between them");
            return false;
        }
        st->n = 1;
    } else {
        static const char* const k_default[] = { "front", "right", "top", "persp" };
        int n = 4;
        if (views) {
            n = views->type == JSON_ARRAY ? (int)views->count : views->type == JSON_STRING ? 1 : 0;
            if (n < 1 || n > VIEW_MAX) {
                mcp_fail(c, "\"views\" takes 1 to %d names: front back left right top bottom persp", VIEW_MAX);
                return false;
            }
        }
        if (!boxed) {
            mcp_fail(c, "there is nothing to frame (no mesh the render draws): give \"object\", or \"eye\" and \"target\"");
            return false;
        }
        for (int i = 0; i < n; i++) {
            const char* name = k_default[i % 4];
            if (views) {
                const JsonValue* x = views->type == JSON_ARRAY ? &views->items[i] : views;
                name = x->type == JSON_STRING ? x->str : "";
            }
            const struct ViewPreset* p = NULL;
            for (size_t k = 0; k < sizeof k_presets / sizeof k_presets[0]; k++)
                if (strcmp(k_presets[k].name, name) == 0) p = &k_presets[k];
            if (!p) {
                mcp_fail(c, "views[%d] is not a view: front back left right top bottom persp", i);
                return false;
            }
            // the sphere around the box fills the picture with a 10% margin; ortho: only far enough to be outside it
            float dist = ortho > 0 ? 2.2f * radius + 1.0f : 1.1f * radius / sinf(atanf(st->half));
            vec3 from = v3_norm(v3(p->from[0], p->from[1], p->from[2]));
            ViewShot* v = &st->shot[i];
            *v = (ViewShot){ .name = p->name, .eye = v3_add(center, v3_scale(from, dist)), .target = center };
            if (!aim(v, v3(p->up[0], p->up[1], p->up[2]))) {
                mcp_fail(c, "the view %s could not be placed: the coordinates are too large for what is framed", p->name);
                return false;
            }
        }
        st->n = n;
    }
    st->cols = st->n == 1 ? 1 : st->n <= 4 ? 2 : 3;
    st->rows = (st->n + st->cols - 1) / st->cols;
    st->cell = (int)size / st->cols;
    size_t pixels = (size_t)st->cell * st->cols * st->cell * st->rows;
    st->canvas = calloc(pixels, 4);
    if (!st->canvas) {
        mcp_fail(c, "out of memory: ask for a smaller \"max_size\"");
        return false;
    }
    for (size_t i = 0; i < pixels; i++) st->canvas[4 * i + 3] = 255; // empty cells: black
    return true;
}

// The scene as it is at the asked frame, until pose_end (call it on every path, whatever this returned). Both inside
// one call's frame: render_start_ex copies what it draws, so the scene is given back before the person's next frame.
static bool pose_begin(McpCall* c, const ViewState* st, McpPoseSave* p) {
    memset(p, 0, sizeof *p);
    if (!st->has_frame) return true;
    Scene* s = c->host->scene;
    if (!mcp_pose_save(s, p)) {
        mcp_fail(c, "out of memory keeping the pose");
        return false;
    }
    anim_evaluate_scene(s, st->frame);
    scene_evaluate(s, -1);
    return true;
}

static void pose_end(McpCall* c, McpPoseSave* p) {
    if (p->obj) { // saved: the scene was moved
        Scene* s = c->host->scene;
        anim_evaluate_scene(s, (float)s->frame_current); // the animated materials, World and render settings
        mcp_pose_restore(s, p);                          // the changes not keyed, exactly
        scene_update_world(s);
        scene_evaluate(s, -1);
    }
    mcp_pose_free(p);
}

// What the render draws in the current frame's state whatever frame was asked.
static bool has_simulation(const Scene* s) {
    if (s->particles.count > 0) return true;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_HAIR || o->rigid.type != RB_NONE || (o->anim_graph >= 0 && o->anim_graph_on)) return true;
    }
    for (int i = 0; i < s->image_count; i++)
        if (s->images[i].source == IMAGE_SOURCE_MOVIE || s->images[i].source == IMAGE_SOURCE_SEQUENCE) return true;
    return false;
}

// A driver whose expression reads `frame`: rig_evaluate gives it the scene's current frame. The identifier alone, not a
// part of another name nor of a quoted one (self["frame"]).
static bool has_frame_driver(const Scene* s) {
    for (int i = 0; i < s->rig.driver_count; i++) {
        const Driver* d = &s->rig.drivers[i];
        if (!d->enabled || d->type != DRIVER_EXPR) continue;
        char quote = 0, before = 0;
        for (const char* p = d->expr; *p; before = *p, p++) {
            if (quote) {
                if (*p == quote) quote = 0;
            } else if (*p == '"' || *p == '\'') {
                quote = *p;
            } else if (strncmp(p, "frame", 5) == 0 && !isalnum((unsigned char)before) && before != '_' && before != '.' &&
                       !isalnum((unsigned char)p[5]) && p[5] != '_') {
                return true;
            }
        }
    }
    return false;
}

static bool view_start(McpCall* c, ViewState* st) {
    const ViewShot* v = &st->shot[st->at];
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    cam.pos = v->eye;
    cam.fwd = v->fwd;
    cam.right = v->right;
    cam.up = v->up;
    cam.half_w = cam.half_h = st->half;
    cam.ortho = st->ortho_size > 0.0f;
    cam.width = cam.height = st->cell;
    char err[240] = "";
    texpaint_images_refresh(c->host->scene); // the painted textures as they are now
    st->job = render_start_ex(c->host->scene, &cam, st->samples, 0, err, sizeof err);
    if (!st->job) mcp_fail(c, "the view %s did not render: %s", v->name, err);
    return st->job != NULL;
}

// The job's picture into its cell. False without memory.
static bool view_store(McpCall* c, ViewState* st) {
    size_t row = (size_t)st->cell * 4, stride = row * st->cols;
    uint8_t* rgba = malloc(row * st->cell);
    if (!rgba) return false;
    ColorView cv = render_color_view(&c->host->scene->render);
    render_resolve(st->job, &cv, rgba);
    uint8_t* at = st->canvas + (size_t)(st->at / st->cols) * st->cell * stride + (size_t)(st->at % st->cols) * row;
    for (int y = 0; y < st->cell; y++) {
        memcpy(at + y * stride, rgba + y * row, row);
        for (int x = 0; x < st->cell; x++) at[y * stride + 4 * (size_t)x + 3] = 255;
    }
    free(rgba);
    return true;
}

static void view_answer(McpCall* c, const ViewState* st, int w, int h) {
    JsonWriter j;
    jw_init(&j);
    jw_obj_begin(&j);
    jw_key(&j, "width");
    jw_int(&j, w);
    jw_key(&j, "height");
    jw_int(&j, h);
    jw_key(&j, "grid"); // columns, rows: the views go left to right, top to bottom
    jw_arr_begin(&j);
    jw_int(&j, st->cols);
    jw_int(&j, st->rows);
    jw_arr_end(&j);
    jw_key(&j, "samples");
    jw_int(&j, st->samples);
    jw_key(&j, st->ortho_size > 0.0f ? "ortho_size" : "lens_mm");
    mcp_jw_num(&j, st->ortho_size > 0.0f ? st->ortho_size : st->lens_mm);
    jw_key(&j, "views");
    jw_arr_begin(&j);
    for (int i = 0; i < st->n; i++) {
        jw_obj_begin(&j);
        jw_kstr(&j, "name", st->shot[i].name);
        mcp_jw_kv3(&j, "eye", st->shot[i].eye);
        mcp_jw_kv3(&j, "target", st->shot[i].target);
        jw_obj_end(&j);
    }
    jw_arr_end(&j);
    if (st->partial) jw_kbool(&j, "partial", true); // the time limit stopped a view before all its samples
    if (st->has_frame) {
        jw_key(&j, "frame");
        mcp_jw_num(&j, st->frame);
    }
    if (st->hidden || st->has_sim || st->has_frame_driver) {
        jw_key(&j, "warnings");
        jw_arr_begin(&j);
        if (st->hidden) {
            char text[TL_NAME_LEN + 100];
            snprintf(text, sizeof text, "\"%s\" is hidden from the render: it is framed but not in the picture", st->object);
            jw_str(&j, text);
        }
        if (st->has_sim)
            jw_str(&j, "simulations (particles, hair, rigid bodies, AnimGraph) and movies show the current frame's state, not the "
                       "asked frame's (set_frame goes there)");
        if (st->has_frame_driver)
            jw_str(&j, "drivers that use `frame` show the current frame's value, not the asked frame's (set_frame goes there)");
        jw_arr_end(&j);
    }
    jw_obj_end(&j);
    mcp_put_json(c, &j);
}

static int t_render_view(McpCall* c) {
    ViewState* st = c->state;
    if (c->frames < 0) { // cancelled
        view_free(c);
        return MCP_DONE;
    }
    if (!st) {
        st = calloc(1, sizeof *st);
        if (!st) return mcp_fail(c, "out of memory");
        c->state = st;
        double frame = 0;
        if (!arg_range(c, "frame", 0, -MCP_ANIM_MAX_FRAME, MCP_ANIM_MAX_FRAME, false, &frame)) {
            view_free(c);
            return MCP_DONE;
        }
        st->has_frame = mcp_arg(c, "frame") != NULL;
        st->frame = (float)frame;
        st->has_sim = st->has_frame && has_simulation(c->host->scene);
        st->has_frame_driver = st->has_frame && has_frame_driver(c->host->scene);
        McpPoseSave pose; // the views are framed and the first one built at the asked frame
        bool ok = pose_begin(c, st, &pose) && view_setup(c, st) && view_start(c, st);
        pose_end(c, &pose);
        if (!ok) {
            view_free(c);
            return MCP_DONE;
        }
        st->t0 = tl_time_seconds();
        return MCP_PENDING;
    }
    RenderStatus rs;
    render_get_status(st->job, &rs);
    // out of time: every view still gets one pass over its picture
    if (!rs.finished && !(tl_time_seconds() - st->t0 > st->limit && rs.samples_done >= 1)) return MCP_PENDING;
    if (!rs.finished) {
        render_cancel(st->job);
        st->partial = true;
    }
    bool stored = view_store(c, st);
    render_free(st->job);
    st->job = NULL;
    if (!stored) {
        view_free(c);
        return mcp_fail(c, "out of memory: ask for a smaller \"max_size\"");
    }
    if (++st->at < st->n) {
        McpPoseSave pose;
        bool ok = pose_begin(c, st, &pose) && view_start(c, st);
        pose_end(c, &pose);
        if (!ok) {
            view_free(c);
            return MCP_DONE;
        }
        return MCP_PENDING;
    }
    int w = st->cell * st->cols, h = st->cell * st->rows, ow = 0, oh = 0;
    if (mcp_png(c, st->canvas, w, h, VIEW_SIZE_MAX, &ow, &oh)) view_answer(c, st, ow, oh);
    else mcp_fail(c, "the picture could not be encoded");
    view_free(c);
    return MCP_DONE;
}

// --- The table ----------------------------------------------------------------------------------------------------

static const McpToolInfo k_view_tools[] = {
    { "render_view", "Look at the model", "Check your work: renders the scene from free cameras (no camera object, nothing changes) into one image. "
      "No arguments: front, right, top and persp framing every mesh, in a 2x2 grid (left to right, top to bottom). views picks them; "
      "object frames one object (the others still show); or give eye and target. Lit by the scene's lights and World.",
      S_OBJ P_NAMES("views", "1 to 6 of: front back left right top bottom persp") "," P_STR("object", "frame this object") ","
      P_V3("eye", "free view: camera position (world)") "," P_V3("target", "free view: looked-at point, default the center") ","
      P_V3("up", "free view, default [0,0,1]") "," P_NUM("lens_mm", "perspective, 1..1000, default 50") ","
      P_NUM("ortho_size", "orthographic: width of each view in meters") "," P_NUM("samples", "1..256, default 8") ","
      P_NUM("max_size", "whole picture's longer side, 64..1024, default 512") "," P_NUM("time_limit", "seconds, 1..600, default 60 (then noisier)") ","
      P_NUM("frame", "see the animation at this frame (the scene stays as it is)")
      S_END, false, false, false, t_render_view },
    { "measure", "Measure mesh", "Checks a mesh: bounds, area, volume (signed: negative = inside out), closed, open / non-manifold / "
      "flipped edges (indices), loose parts, degenerate faces. The base mesh; evaluated:true measures what is drawn (shape keys, modifiers, "
      "armature pose).",
      S_OBJ P_STR("object", "mesh object") "," P_STR("space", "world (default) or local") ","
      "\"evaluated\":{\"type\":\"boolean\",\"description\":\"with modifiers and pose\"}" REQ("\"object\""), false, false, false, t_measure },
    { "raycast", "Cast a ray", "The first surface a world-space ray hits: object, face index, point, normal, distance. Base meshes (no modifiers).",
      S_OBJ P_V3("origin", "world point") "," P_V3("dir", "direction") "," P_NAMES("objects", "only these (default: every visible mesh)") ","
      P_NUM("max_dist", "meters") REQ("\"origin\",\"dir\""), false, false, false, t_raycast },
};

McpToolTable mcp_tools_view_table(void) { return (McpToolTable){ k_view_tools, (int)(sizeof k_view_tools / sizeof k_view_tools[0]) }; }
