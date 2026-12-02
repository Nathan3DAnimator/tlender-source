#include "app_assets.h"
#include "app_texpaint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset_types.h"
#include "i18n.h"
#include "imagelib.h"
#include "io_common.h"
#include "platform.h"
#include "platform_files.h"
#include "texasset.h"
#include "tasks.h"
#include "view3d.h"

#define THUMB_QUEUE 1024
#define THUMB_STATES 8192
#define THUMB_WORKERS 2

typedef struct ThumbState {
    AssetId id;
    int8_t state; // 1 waiting / running, 2 made, -1 failed
} ThumbState;

static struct {
    bool init;
    AssetDB db;
    char project_path[1024]; // the .tlend whose "Assets" folder is the project library
    int target_lib;
    char target_cat[512];
    AssetId queue[THUMB_QUEUE];
    int queue_n;
    ThumbState states[THUMB_STATES]; // open addressing on the id
    int state_count;
    AssetThumbJob* render_job;         // one path tracer job at a time
    AssetThumbJob* workers[THUMB_WORKERS];
    int task;
    double last_flush;
    char* drops[64];
    int drop_count;
    float drop_x, drop_y;
    int drop_age;
} g = { .target_lib = -1 };

static void status_err(App* app, const char* err) { app_set_status(app, "%s", err && err[0] ? err : TR("Erro")); }

// --- Thumbnail states --------------------------------------------------------------------------------------------------

static ThumbState* state_slot(AssetId id, bool create) {
    uint32_t h = (uint32_t)(id.lo ^ id.hi) & (THUMB_STATES - 1);
    for (int k = 0; k < THUMB_STATES; k++, h = (h + 1) & (THUMB_STATES - 1)) {
        ThumbState* s = &g.states[h];
        if (asset_hash_eq(s->id, id)) return s;
        if (asset_hash_zero(s->id)) {
            if (!create) return NULL;
            if (g.state_count > THUMB_STATES * 3 / 4) { // full: forget everything (the browser asks again)
                memset(g.states, 0, sizeof g.states);
                g.state_count = 0;
                return state_slot(id, true);
            }
            s->id = id;
            s->state = 0;
            g.state_count++;
            return s;
        }
    }
    return NULL;
}

void app_assets_thumb_request(App* app, AssetId id) {
    (void)app;
    ThumbState* s = state_slot(id, true);
    if (!s || s->state) return;
    s->state = 1;
    if (g.queue_n == THUMB_QUEUE) { // the oldest requests go (they scrolled away)
        memmove(g.queue, g.queue + THUMB_QUEUE / 4, sizeof g.queue[0] * (THUMB_QUEUE - THUMB_QUEUE / 4));
        g.queue_n -= THUMB_QUEUE / 4;
    }
    g.queue[g.queue_n++] = id;
}

int app_assets_thumb_state(App* app, AssetId id) {
    (void)app;
    ThumbState* s = state_slot(id, false);
    return s ? s->state : 0;
}

void app_assets_thumb_forget(App* app, AssetId id) {
    (void)app;
    ThumbState* s = state_slot(id, false);
    if (s) s->state = 0;
}

int app_assets_thumbs_pending(App* app) {
    (void)app;
    int n = g.queue_n + (g.render_job != NULL);
    for (int i = 0; i < THUMB_WORKERS; i++) n += g.workers[i] != NULL;
    return n;
}

// --- Libraries ---------------------------------------------------------------------------------------------------------

static void add_libraries(App* app) {
    AssetDB* db = &g.db;
    char cfg[1024] = "";
    tl_config_dir(cfg, sizeof cfg);
    // The project library first (Unreal's Content folder), then the user's, the extra folders and the built-in one
    g.project_path[0] = '\0';
    if (app->prefs.asset_project_library && app->filepath[0]) {
        char dir[1024], path[1100];
        io_dirname(app->filepath, dir, sizeof dir);
        snprintf(path, sizeof path, "%s/Assets", dir);
        if (asset_db_add_library(db, TR("Projeto"), path, ASSET_LIB_PROJECT) >= 0)
            snprintf(g.project_path, sizeof g.project_path, "%s", app->filepath);
    }
    char user[1100];
    if (app->prefs.asset_user_library[0]) snprintf(user, sizeof user, "%s", app->prefs.asset_user_library);
    else snprintf(user, sizeof user, "%s/Library", cfg);
    asset_db_add_library(db, TR("Biblioteca do usuário"), user, ASSET_LIB_USER);
    for (int i = 0; i < app->prefs.asset_lib_count; i++) {
        const struct PrefsAssetLib* l = &app->prefs.asset_libs[i];
        if (!l->enabled || !l->path[0]) continue;
        asset_db_add_library(db, l->name[0] ? l->name : asset_path_leaf(l->path), l->path, ASSET_LIB_CUSTOM);
    }
    asset_db_add_library(db, TR("Embutida"), NULL, ASSET_LIB_BUILTIN);
    texasset_add_builtin_library(db); // the Texturing shelf's built-in materials, smart materials, masks, alphas, brushes
}

AssetDB* app_assets(App* app) {
    if (g.init) return &g.db;
    g.init = true;
    if (asset_type_count() == 0) asset_types_register_builtin();
    texasset_register(); // the texturing's types (texasset.h)
    char cfg[1024] = "", cache[1100], state[1100];
    tl_config_dir(cfg, sizeof cfg);
    snprintf(cache, sizeof cache, "%s/AssetCache", cfg);
    snprintf(state, sizeof state, "%s/asset_user.txt", cfg);
    asset_db_init(&g.db, cache, state);
    add_libraries(app);
    g.target_lib = -1;
    g.last_flush = tl_time_seconds();
    return &g.db;
}

static void jobs_stop(void) {
    asset_thumb_job_free(g.render_job);
    g.render_job = NULL;
    for (int i = 0; i < THUMB_WORKERS; i++) {
        asset_thumb_job_free(g.workers[i]);
        g.workers[i] = NULL;
    }
    g.queue_n = 0;
    memset(g.states, 0, sizeof g.states);
    g.state_count = 0;
}

void app_assets_reload(App* app) {
    if (!g.init) return;
    char err[160];
    jobs_stop();
    asset_db_flush(&g.db, err, sizeof err);
    while (g.db.lib_count) asset_db_remove_library(&g.db, g.db.lib_count - 1);
    add_libraries(app);
    g.target_lib = -1;
}

void app_assets_flush(App* app) {
    (void)app;
    if (!g.init) return;
    char err[160];
    asset_db_flush(&g.db, err, sizeof err);
}

void app_assets_shutdown(App* app) {
    (void)app;
    if (!g.init) return;
    jobs_stop();
    if (g.task) task_end(g.task);
    g.task = 0;
    char err[160];
    asset_db_flush(&g.db, err, sizeof err);
    asset_db_free(&g.db);
    for (int i = 0; i < g.drop_count; i++) free(g.drops[i]);
    g.drop_count = 0;
    g.init = false;
}

// --- The background work -----------------------------------------------------------------------------------------------

// The next request that can run in a slot of this kind (render: a preview scene; else a thumbnail of files).
static int next_request(AssetDB* db, bool render) {
    for (int i = g.queue_n - 1; i >= 0; i--) {
        int e = asset_db_find(db, g.queue[i]);
        const AssetType* t = e >= 0 ? asset_entry_type(&db->entries[e]) : NULL;
        if (!asset_type_has_thumb(t) || asset_has_thumb(db, &db->entries[e])) { // nothing to make
            ThumbState* s = state_slot(g.queue[i], true);
            if (s) s->state = e >= 0 && t && asset_has_thumb(db, &db->entries[e]) ? 2 : -1;
            memmove(g.queue + i, g.queue + i + 1, sizeof g.queue[0] * (size_t)(g.queue_n - i - 1));
            g.queue_n--;
            continue;
        }
        bool is_render = t->thumb_scene && !t->thumbnail && !t->thumb_prepare;
        bool is_thread = t->thumbnail && (t->flags & ASSET_TYPE_THUMB_THREAD);
        (void)is_thread;
        if (render == is_render) {
            memmove(g.queue + i, g.queue + i + 1, sizeof g.queue[0] * (size_t)(g.queue_n - i - 1));
            g.queue_n--;
            return e;
        }
    }
    return -1;
}

static void job_finish(AssetDB* db, AssetThumbJob** slot) {
    static uint8_t rgba[ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4];
    int r = asset_thumb_job_poll(*slot, rgba);
    if (r == 0) return;
    AssetId id = asset_thumb_job_id(*slot);
    int e = asset_db_find(db, id);
    bool ok = r > 0 && e >= 0 && asset_thumb_store(db, &db->entries[e], rgba);
    ThumbState* s = state_slot(id, true);
    if (s) s->state = ok ? 2 : -1;
    asset_thumb_job_free(*slot);
    *slot = NULL;
}

static void project_library(App* app) {
    AssetDB* db = &g.db;
    const char* want = app->prefs.asset_project_library ? app->filepath : "";
    if (!strcmp(want, g.project_path)) return;
    int pl = asset_db_find_library(db, ASSET_LIB_PROJECT);
    char err[160];
    if (pl >= 0) {
        asset_db_flush(db, err, sizeof err);
        asset_db_remove_library(db, pl);
    }
    g.project_path[0] = '\0';
    if (want[0]) {
        char dir[1024], path[1100];
        io_dirname(want, dir, sizeof dir);
        snprintf(path, sizeof path, "%s/Assets", dir);
        int li = asset_db_add_library(db, TR("Projeto"), path, ASSET_LIB_PROJECT);
        if (li >= 0) { // first in the list, as the other libraries are listed after it
            AssetLibrary tmp = db->libs[li];
            memmove(&db->libs[1], &db->libs[0], sizeof db->libs[0] * (size_t)li);
            db->libs[0] = tmp;
            snprintf(g.project_path, sizeof g.project_path, "%s", want);
            db->index_dirty = true;
        }
    }
    g.target_lib = -1;
}

void app_assets_tick(App* app) {
    if (!g.init) return;
    AssetDB* db = &g.db;
    project_library(app);
    // Files dropped from Windows that no browser took: applied over a 3D viewport, then forgotten
    if (g.drop_count && ++g.drop_age > 2) {
        if (app->hover_editor == ED_VIEW3D) {
            int done = 0;
            for (int i = 0; i < g.drop_count; i++) {
                AssetApplyCtx c = { 0 };
                c.scene = &app->scene;
                c.object = view3d_pick(&app->view, &app->scene, g.drop_x, g.drop_y);
                c.target = c.object >= 0 ? ASSET_TARGET_OBJECT : ASSET_TARGET_SCENE;
                c.slot = -1;
                vec3 cur = app->scene.cursor, cur_rot = app->scene.cursor_rot;
                app_cursor_place(app, g.drop_x, g.drop_y);
                c.has_location = true;
                c.location[0] = app->scene.cursor.x;
                c.location[1] = app->scene.cursor.y;
                c.location[2] = app->scene.cursor.z;
                app->scene.cursor = cur;
                app->scene.cursor_rot = cur_rot;
                AssetApplyResult r;
                char err[256];
                if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
                if (asset_apply_file(db, g.drops[i], &c, &r, err, sizeof err)) {
                    done++;
                    undo_push(app, r.undo_label ? r.undo_label : N_("Adicionar asset"));
                } else status_err(app, err);
            }
            if (done) app_set_status(app, TR("%d arquivo(s) aplicados"), done);
        }
        for (int i = 0; i < g.drop_count; i++) free(g.drops[i]);
        g.drop_count = 0;
    }
    // Thumbnails: finished jobs stored, free slots take the newest requests
    if (g.render_job) job_finish(db, &g.render_job);
    for (int i = 0; i < THUMB_WORKERS; i++)
        if (g.workers[i]) job_finish(db, &g.workers[i]);
    if (!g.render_job && g.queue_n) {
        int e = next_request(db, true);
        if (e >= 0) {
            int threads = tl_cpu_count() / 2;
            g.render_job = asset_thumb_job_start(db, e, 24, threads < 1 ? 1 : threads);
            if (!g.render_job) {
                ThumbState* s = state_slot(db->entries[e].id, true);
                if (s) s->state = -1;
            }
        }
    }
    for (int i = 0; i < THUMB_WORKERS && g.queue_n; i++) {
        if (g.workers[i]) continue;
        int e = next_request(db, false);
        if (e < 0) break;
        g.workers[i] = asset_thumb_job_start(db, e, 0, 1);
        if (!g.workers[i]) {
            ThumbState* s = state_slot(db->entries[e].id, true);
            if (s) s->state = -1;
        }
    }
    int pending = app_assets_thumbs_pending(app);
    if (pending && !g.task) g.task = task_begin(N_("Miniaturas de assets"), 0);
    if (g.task) {
        if (!pending) {
            task_end(g.task);
            g.task = 0;
        } else {
            char d[64];
            snprintf(d, sizeof d, TR("%d restantes"), pending);
            task_set_detail(g.task, d);
            task_set_progress(g.task, -1.0f);
        }
    }
    // The packs and the user state are written a few seconds after a change (and at quit)
    double now = tl_time_seconds();
    if (now - g.last_flush > 3.0) {
        g.last_flush = now;
        char err[160];
        if (!asset_db_flush(db, err, sizeof err)) app_set_status(app, "%s", err);
    }
}

// --- Target library ------------------------------------------------------------------------------------------------------

void app_assets_set_target(App* app, int lib, const char* catalog) {
    AssetDB* db = app_assets(app);
    if (!asset_library_writable(db, lib)) return;
    g.target_lib = lib;
    snprintf(g.target_cat, sizeof g.target_cat, "%s", catalog ? catalog : "");
}

int app_assets_target(App* app, const char** catalog) {
    AssetDB* db = app_assets(app);
    if (g.target_lib >= 0 && asset_library_writable(db, g.target_lib)) {
        if (catalog) *catalog = g.target_cat;
        return g.target_lib;
    }
    if (catalog) *catalog = "";
    int u = asset_db_find_library(db, ASSET_LIB_USER);
    return u;
}

// --- Applying ------------------------------------------------------------------------------------------------------------

static bool apply(App* app, int entry, AssetApplyCtx* c) {
    AssetDB* db = app_assets(app);
    const AssetType* t = entry >= 0 && entry < db->entry_count ? asset_entry_type(&db->entries[entry]) : NULL;
    if (t && (t->flags & ASSET_TYPE_DROP_VIEWPORT) && app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    AssetApplyResult r;
    char err[256] = "";
    int first_new = app->scene.object_count;
    if (!asset_apply(db, entry, c, &r, err, sizeof err)) {
        status_err(app, err);
        return false;
    }
    imagelib_sync(&app->scene);
    undo_push(app, r.undo_label ? r.undo_label : N_("Adicionar asset"));
    app_set_status(app, TR("Asset '%s' aplicado"), asset_str(db, db->entries[entry].name));
    // a clip of motion dropped on the window (an RGB MoCap FBX, RG7): the Retarget window offers itself
    if (t && (t->flags & ASSET_TYPE_DROP_VIEWPORT) && app->scene.object_count > first_new) ui_retarget_window_offer(app, first_new);
    return true;
}

static void cursor_ctx(App* app, AssetApplyCtx* c) {
    c->has_location = true;
    c->location[0] = app->scene.cursor.x;
    c->location[1] = app->scene.cursor.y;
    c->location[2] = app->scene.cursor.z;
}

bool app_asset_activate(App* app, int entry) {
    AssetApplyCtx c = { 0 };
    c.scene = &app->scene;
    c.target = ASSET_TARGET_SCENE;
    c.object = -1;
    c.slot = -1;
    cursor_ctx(app, &c);
    return apply(app, entry, &c);
}

bool app_asset_drop(App* app, int entry, float mx, float my) {
    AssetDB* db = app_assets(app);
    if (entry < 0 || entry >= db->entry_count) return false;
    const AssetType* t = asset_entry_type(&db->entries[entry]);
    AssetApplyCtx c = { 0 };
    c.scene = &app->scene;
    c.object = -1;
    c.slot = -1;
    if (app->hover_editor == ED_SHADER) {
        Scene* s = &app->scene;
        Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
        int mi = o ? object_active_material(s, o) : -1;
        float x, y;
        if (t && (t->flags & ASSET_TYPE_DROP_NODES) && mi >= 0 && node_editor_point(app, mx, my, &x, &y)) {
            c.target = ASSET_TARGET_NODES;
            c.nodes = s->materials[mi].tree;
            c.node_pos[0] = x;
            c.node_pos[1] = y;
            c.object = s->active;
            return apply(app, entry, &c);
        }
        if (t && (t->flags & ASSET_TYPE_DROP_NODES)) { // no material yet: a material asset gives one
            c.target = ASSET_TARGET_NODES;
            return apply(app, entry, &c);
        }
        app_set_status(app, "%s", TR("Este tipo de asset não pode ser aplicado aqui"));
        return false;
    }
    if (app->hover_editor != ED_VIEW3D) {
        app_set_status(app, "%s", TR("Solte o asset na Viewport 3D, no Editor de shader ou num slot de material"));
        return false;
    }
    // Texture Paint: a texturing asset goes onto the region of the painted mesh under the mouse, in the mode
    // (Substance's drop on the viewport); other assets leave the mode as before
    if (app->mode == MODE_TEXTURE_PAINT && texasset_lib_type(db->entries[entry].type) >= 0)
        return app_texpaint_drop_entry(app, entry, mx, my);
    int obj = view3d_pick(&app->view, &app->scene, mx, my);
    if (obj >= 0 && t && (t->flags & ASSET_TYPE_DROP_OBJECT)) {
        c.target = ASSET_TARGET_OBJECT;
        c.object = obj;
        return apply(app, entry, &c);
    }
    if (t && !(t->flags & ASSET_TYPE_DROP_VIEWPORT) && (t->flags & ASSET_TYPE_DROP_OBJECT)) {
        app_set_status(app, "%s", TR("Solte sobre um objeto"));
        return false;
    }
    // On the surface under the mouse (Blender's and Unreal's drop), keeping the 3D cursor where it was
    vec3 cur = app->scene.cursor, cur_rot = app->scene.cursor_rot;
    app_cursor_place(app, mx, my);
    cursor_ctx(app, &c);
    app->scene.cursor = cur;
    app->scene.cursor_rot = cur_rot;
    c.target = ASSET_TARGET_SCENE;
    return apply(app, entry, &c);
}

bool app_asset_drop_slot(App* app, int entry, int object, int slot) {
    AssetApplyCtx c = { 0 };
    c.scene = &app->scene;
    c.target = ASSET_TARGET_SLOT;
    c.object = object;
    c.slot = slot;
    return apply(app, entry, &c);
}

void app_assets_os_drop(App* app, int count, const char** paths, float mx, float my) {
    (void)app;
    for (int i = 0; i < g.drop_count; i++) free(g.drops[i]);
    g.drop_count = 0;
    for (int i = 0; i < count && g.drop_count < 64; i++) {
        size_t n = strlen(paths[i]);
        char* p = malloc(n + 1);
        if (!p) break;
        memcpy(p, paths[i], n + 1);
        for (char* c = p; *c; c++)
            if (*c == '\\') *c = '/';
        g.drops[g.drop_count++] = p;
    }
    g.drop_x = mx;
    g.drop_y = my;
    g.drop_age = 0;
}

int app_assets_os_drop_peek(App* app, const char*** paths) {
    (void)app;
    *paths = (const char**)g.drops;
    return g.drop_age >= 1000 ? 0 : g.drop_count;
}

int app_assets_os_drop_take(App* app, const char*** paths) {
    (void)app;
    int n = g.drop_count;
    *paths = (const char**)g.drops;
    g.drop_age = 1000; // freed by the next tick, not applied
    return n;
}

// --- Mark as Asset -----------------------------------------------------------------------------------------------------

static void marked(App* app, int e, const char* err) {
    AssetDB* db = app_assets(app);
    if (e < 0) {
        status_err(app, err);
        return;
    }
    app_assets_thumb_request(app, db->entries[e].id);
    app_set_status(app, TR("'%s' adicionado à biblioteca %s"), asset_str(db, db->entries[e].name),
                   db->libs[db->entries[e].library].name);
}

void app_assets_mark_selected(App* app) {
    const char* cat;
    AssetDB* db = app_assets(app);
    int lib = app_assets_target(app, &cat);
    char err[256] = "";
    marked(app, asset_capture_objects(db, lib, &app->scene, NULL, NULL, cat, err, sizeof err), err);
}

void app_assets_mark_material(App* app, int material) {
    const char* cat;
    AssetDB* db = app_assets(app);
    int lib = app_assets_target(app, &cat);
    char err[256] = "";
    marked(app, asset_capture_material(db, lib, &app->scene, material, cat, err, sizeof err), err);
}

void app_assets_mark_pose(App* app) {
    const char* cat;
    AssetDB* db = app_assets(app);
    int lib = app_assets_target(app, &cat);
    char err[256] = "";
    const Object* o = app_mode_object(app);
    int obj = o ? (int)(o - app->scene.objects) : app->scene.active;
    marked(app, asset_capture_pose(db, lib, &app->scene, obj, NULL, cat, err, sizeof err), err);
}

void app_assets_mark_action(App* app, int action) {
    const char* cat;
    AssetDB* db = app_assets(app);
    int lib = app_assets_target(app, &cat);
    char err[256] = "";
    marked(app, asset_capture_action(db, lib, &app->scene, action, false, cat, err, sizeof err), err);
}

void app_assets_mark_image(App* app, int image) {
    const Scene* s = &app->scene;
    if (image < 0 || image >= s->image_count) return;
    const char* cat;
    AssetDB* db = app_assets(app);
    int lib = app_assets_target(app, &cat);
    char err[256] = "";
    marked(app, asset_capture_image(db, lib, s->images[image].path, cat, err, sizeof err), err);
}
