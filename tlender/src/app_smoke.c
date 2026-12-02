// The app's smoke test (session J, wave 0.07): with TLENDER_SMOKE=1 the running app goes through every workspace tab,
// every editor type in an area, every Add menu item (primitives, curves, lights, armatures and meta-rigs, hair, every
// Add > Simulation preset), every modifier type, every mode of the active object, the viewport shadings, F12 in the three
// engines, deleting each object, undo and redo in a row, then quits. One action every few frames, so the renderer and the
// UI draw every state. TLENDER_SMOKE_LOG=<file> gets a line per action (flushed: a crash leaves the last one);
// TLENDER_SMOKE=<list> runs only the phases named (tabs,editors,add,sims,mods,modes,shading,render,delete,undo; ops, fuzz,
// jobs and play, the timeline of the file opened played in each shading, only when named).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nla.h"
#include "app.h"
#include "app_sim.h"
#include "app_tracking.h"
#include "edit_toolbar.h"
#include "crashlog.h"
#include "fileio.h"
#include "keymap.h"
#include "platform.h"
#include "ui.h"
#include "autorig.h"
#include "charmap.h"
#include "joint_limits.h"
#include "pose_ref.h"
#include "hair.h"
#include "interface_preset.h"
#include "cmd_line.h"
#include "channel_box.h"
#include "op_registry.h"
#include "setup_wizard.h"
#include "console_log.h"
#include "dlss.h"
#include "script.h"
#include "text_doc.h"
#include "test_log.h"
#include "app_update.h"
#include "ui_menus.h"
#include "ui_strips.h"
#include "viewport_hash.h"
#include "modifier.h"
#include "modifier_types.h"
#include "lattice_object.h"
#include "modifier_eval.h"
#include "mode_ops.h"
#include "uv.h"
#include "overlay.h"
#include "screen.h"
#include "workspace.h"
#include "anim.h"
#include "deformer_ops.h"
#include "mod_deform.h"

void ui_modifier_add(App* app, int type); // ui_modifiers.c

typedef enum SmokePhase {
    SP_TABS = 0, SP_EDITORS, SP_ADD, SP_SIMS, SP_MODS, SP_MODES, SP_SHADING, SP_RENDER, SP_DELETE, SP_UNDO, SP_OPS, SP_FUZZ, SP_JOBS,
    SP_TRACKING, SP_PLAY, SP_PROFILES, SP_MAYA, SP_SETUP, SP_OPERATORS, SP_HISTORY, SP_PREWARM, SP_DLSSF12, SP_F1ANIM, SP_F2MODEL, SP_F2NLA, SP_F1BAKE, SP_F2DEFORM, SP_COMPALPHA, SP_CRYPTO, SP_COMPCLIP, SP_AMREGRESS, SP_F2POSE, SP_PLAYCACHE, SP_F2SIM, SP_SKINLAYERS, SP_POSEINTERP, SP_LIPSYNC, SP_F2DRAG, SP_F2RIGOUT, SP_F2PICKER, SP_F2MODES, SP_SHOTS, SP_TAKES, SP_EPISODE, SP_REFS, SP_F2SIMB, SP_TEXT3D, SP_MI44, SP_F2CHECK, SP_F2MAP, SP_F2RETARGET, SP_F2BVH, SP_F2SKEL, SP_F2MOTION, SP_F2LOCK, SP_F2TRAIL, SP_MIPIVOT, SP_MIHIST, SP_LIVECAP, SP_DRAGCHECK, SP_TEXTRUN, SP_F4USD, SP_F4PBR, SP_F4M6C, SP_F4S41, SP_F4S40, SP_MAYA2, SP_F2SIMC, SP_GEONODES, SP_F4RASSET, SP_F2RIGSYS, SP_GEOP2, SP_GEOM2D, SP_GEOM2E, SP_F4S12, SP_F4I33, SP_F4I34, SP_F4ARQ, SP_I26, SP_I27, SP_I30, SP_I31, SP_I43, SP_I44, SP_I38, SP_I40, SP_SCRUB, SP_CAMCUT, SP_CAMCUTB, SP_ANIMPROP, SP_TEXLIVE, SP_TEXGPU, SP_MRB, SP_MRCORTE, SP_MRCHANFRO, SP_ANLAYOUT, SP_ANESPACOS, SP_ANVISUAL, SP_UICOLS, SP_PATHVIEW, SP_MATUX, SP_CENAS, SP_MOCAP, SP_MOCAPTAB, SP_RGMOCAP, SP_RGRETARGET, SP_RGPEOPLE, SP_RGMOCAP4, SP_RGFIT, SP_RGBONECO, SP_RGGIRAR, SP_RGCLIQUE, SP_RGPREVIA, SP_RGVIDEOS, SP_RGCHARS, SP_RGROSTO, SP_RGNOVO, SP_BONESIMDEF, SP_RGMODULAR, SP_RGRIG, SP_CAMXF, SP_GRAPHXY, SP_CAMZOOM, SP_PLAYSYNC, SP_PBRT, SP_VCAM, SP_DOFMSAA, SP_TDENOISE, SP_BONESEL, SP_MANUALSHOTS, SP_EXAMPLES, SP_DONE
} SmokePhase;
static const char* const PHASE_NAMES[SP_DONE] = { "tabs", "editors", "add", "sims", "mods", "modes", "shading", "render",
                                                  "delete", "undo", "ops", "fuzz", "jobs", "tracking", "play", "profiles", "maya",
                                                  "setup", "operators", "history", "prewarm", "dlssf12", "f1anim", "f2model", "f2nla", "f1bake",
                                                  "f2deform", "compalpha", "crypto", "compclip",
                                                  "amregress", "f2pose", "playcache", "f2sim", "skinlayers", "poseinterp", "lipsync", "f2drag", "f2rigout", "f2picker", "f2modes", "shots", "takes", "episode", "refs", "f2simb", "text3d", "mi44", "f2check", "f2map", "f2retarget", "f2bvh", "f2skel", "f2motion", "f2lock", "f2trail", "mipivot", "mihist", "livecap", "dragcheck", "textrun", "f4usd", "f4pbr", "f4m6c", "f4s41", "f4s40", "maya2", "f2simc", "geonodes", "f4rasset", "f2rigsys", "geop2", "geom2d", "geom2e", "f4s12", "f4i33", "f4i34", "f4arq", "i26", "i27", "i30", "i31", "i43", "i44", "i38", "i40", "scrub", "camcut", "camcutblend", "animprop", "texlive", "texgpu", "mrb", "mrcorte", "mrchanfro", "anlayout", "anespacos", "anvisual", "uicols", "pathview", "matux", "cenas", "mocap", "mocaptab", "rgmocap", "rgretarget", "rgpeople", "rgmocap4", "rgfit", "rgboneco", "rggirar", "rgclique", "rgprevia", "rgvideos", "rgchars", "rgrosto", "rgnovo", "bonesimdef", "rgmodular", "rgrig", "camxf", "graphxy", "camzoom", "playsync", "pbrt", "vcam", "dofmsaa", "tdenoise", "bonesel", "manualshots", "examples" };

static struct {
    bool on, started;
    int phase, step, wait, frames;
    char only[256];
    FILE* log;
    int baseline_objects;
    int undo_objects, undo_steps; // the last action undone before the next one: back to undo_objects objects, or undo_steps steps
} g_sm;

static void sm_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    FILE* f = g_sm.log ? g_sm.log : stdout;
    fprintf(f, "[smoke %6d] %s %d: ", g_sm.frames, g_sm.phase < SP_DONE ? PHASE_NAMES[g_sm.phase] : "fim", g_sm.step);
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    fflush(f);
    va_end(ap);
    if (getenv("TLENDER_SMOKE_STDERR")) { // interleaved with the Vulkan validation messages
        va_start(ap, fmt);
        fputs("[smoke] ", stderr);
        vfprintf(stderr, fmt, ap);
        fputc('\n', stderr);
        va_end(ap);
    }
}

// `name` is one of the names of `list` (separated by commas, spaces or semicolons): a whole name, so "f2simb" does not
// also ask for "f2sim", nor "playcache" for "play".
static bool phase_named(const char* list, const char* name) {
    size_t n = strlen(name);
    for (const char* p = strstr(list, name); p; p = strstr(p + 1, name)) {
        bool start = p == list || p[-1] == ',' || p[-1] == ' ' || p[-1] == ';';
        bool end = p[n] == 0 || p[n] == ',' || p[n] == ' ' || p[n] == ';';
        if (start && end) return true;
    }
    return false;
}

static bool phase_wanted(int p) {
    if (p >= SP_OPS) return g_sm.only[0] && phase_named(g_sm.only, PHASE_NAMES[p]); // long: only when named
    if (!g_sm.only[0] || strcmp(g_sm.only, "1") == 0) return true;
    return phase_named(g_sm.only, PHASE_NAMES[p]);
}

// The active object: the first mesh (a target for hair, modifiers and quick effects), selected
static int sm_select_mesh(App* app) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].visible) {
            app_set_object_selection(app, i, false);
            return i;
        }
    return -1;
}

static void sm_back_to_object(App* app) {
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
}

static void sm_play(App* app, int frames) {
    for (int f = 0; f < frames; f++) app_set_frame(app, app->scene.frame_current + 1);
}

// Undo back to `objects` objects (what the action added), at most 8 steps
static void sm_undo_to(App* app, int objects) {
    for (int k = 0; k < 8 && app->scene.object_count > objects; k++) app_undo(app);
}

// --- Every command (phase "ops") -----------------------------------------------------------------------------------
// A scene with one object of each kind (mesh, curve, armature, empty, hair, camera, light) saved once; then, for each
// object and each mode it allows, with its selection and with nothing selected: every keymap action injected as if its
// key were pressed, and every item of the registered menus (Add, Snap, UV, Edge, Shade, Key, Pose, Merge) run. The
// scene is reopened before each block, Escape after each command cancels what it left running.

#define OPS_MAX_ITEMS 2048
static struct {
    bool ready;
    char file[1100];
    int targets[16], target_count;
    int t, mode, sel, item, item_count;
    bool block, opening, opened;
    int start_item; // TLENDER_SMOKE_OPS_START: the first block starts at this item
    int base_objects; // the block's object count: what a command added is undone before the next
    char (*items)[200];
} g_ops;

static void ops_open(App* app, void* user) { // between frames, like File > Open
    (void)user;
    g_ops.opened = app_open_path(app, g_ops.file);
}

static void ops_collect(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user, (void)icon, (void)action;
    if (!enabled || g_ops.item_count >= OPS_MAX_ITEMS) return;
    snprintf(g_ops.items[g_ops.item_count++], 200, "%s|%s", path, item);
}

static bool ops_skip_action(int a) {
    return a == KM_QUIT || a == KM_RENDER_ANIMATION || a == KM_FILE_OPEN || a == KM_FILE_SAVE || a == KM_FILE_SAVE_AS;
}

static void sm_key_tap(ImGuiKey key) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiIO_AddKeyEvent(io, key, true);
    ImGuiIO_AddKeyEvent(io, key, false);
}

// Renders of the smoke land in the settings folder, small and short (never in the user's Documents)
static void sm_safe_output(App* app) {
    char dir[1024];
    if (tl_config_dir(dir, sizeof dir))
        snprintf(app->scene.render.out.filepath, sizeof app->scene.render.out.filepath, "%s/smoke_render/", dir);
    app->scene.render.res_percent = 10;
    app->scene.render.samples = 2;
    app->scene.frame_end = app->scene.frame_start + 10;
}

static bool ops_prepare(App* app) {
    if (!tl_config_dir(g_ops.file, sizeof g_ops.file)) return false;
    strncat(g_ops.file, "/smoke_ops.tlend", sizeof g_ops.file - strlen(g_ops.file) - 1);
    sm_back_to_object(app);
    Scene* s = &app->scene;
    g_ops.target_count = 0;
    app_add_primitive(app, PRIM_UV_SPHERE);
    int mesh = s->active;
    g_ops.targets[g_ops.target_count++] = mesh;
    app_add_curve(app, 0), g_ops.targets[g_ops.target_count++] = s->active;
    app_add_armature(app), g_ops.targets[g_ops.target_count++] = s->active;
    app_add_empty(app), g_ops.targets[g_ops.target_count++] = s->active;
    app_add_camera(app), g_ops.targets[g_ops.target_count++] = s->active;
    app_add_light(app, 0), g_ops.targets[g_ops.target_count++] = s->active;
    app_set_object_selection(app, mesh, false);
    app_add_hair(app, 0);
    if (s->active != mesh) g_ops.targets[g_ops.target_count++] = s->active;
    sm_safe_output(app);
    char err[256];
    if (!scene_save_file(s, &app->view, g_ops.file, err, sizeof err)) {
        sm_log("não deu para gravar %s: %s", g_ops.file, err);
        return false;
    }
    g_ops.items = malloc(sizeof *g_ops.items * OPS_MAX_ITEMS);
    return g_ops.items != NULL;
}

// false at the end of the phase
static bool ops_step(App* app) {
    if (!g_ops.ready) {
        g_ops.ready = true;
        if (!ops_prepare(app)) return false;
        const char* st = getenv("TLENDER_SMOKE_OPS_START"); // "objeto,modo,seleção,item": a block and command to start at
        if (st) sscanf(st, "%d,%d,%d,%d", &g_ops.t, &g_ops.mode, &g_ops.sel, &g_ops.start_item);
    }
    if (!g_ops.items) return false;
    for (;;) {
        if (g_ops.t >= g_ops.target_count) return false;
        if (!g_ops.block) {
            if (!g_ops.opening) {
                g_ops.opening = true;
                g_ops.opened = false;
                app_defer(app, ops_open, NULL);
                return true;
            }
            g_ops.opening = false;
            if (!g_ops.opened) return false;
            Scene* s = &app->scene;
            int o = g_ops.targets[g_ops.t];
            if (o >= s->object_count) {
                g_ops.t++;
                continue;
            }
            app_set_object_selection(app, o, false);
            if (g_ops.mode != MODE_OBJECT && !app_mode_allowed(app, g_ops.mode)) goto next_block;
            if (g_ops.mode != MODE_OBJECT) app_set_mode(app, g_ops.mode);
            if ((int)app->mode != g_ops.mode) goto next_block;
            if (g_ops.sel) app_select_all(app, 1);
            g_ops.item_count = 0;
            for (int id = 0; id < UIMENU_SEARCHED; id++) ui_menu_collect(app, id, ops_collect, NULL);
            g_ops.base_objects = s->object_count;
            g_ops.item = g_ops.start_item;
            g_ops.start_item = 0;
            g_ops.block = true;
            sm_log("bloco: %s, modo %d, %s, %d itens de menu", s->objects[o].name, g_ops.mode,
                   g_ops.sel ? "nada selecionado" : "selecionado", g_ops.item_count);
            return true;
        }
        // what the last command left: the playback stopped (a play simulated every liquid the Add items made) and the
        // objects it added undone, so the block keeps testing its object and not a scene grown heavy by the test
        app->playing = false;
        for (int u = 0; u < 4 && app->scene.object_count > g_ops.base_objects; u++) app_undo(app);
        int total = KM_ACTION_COUNT + g_ops.item_count;
        if (g_ops.item < total) {
            int k = g_ops.item++;
            if (k < KM_ACTION_COUNT) {
                if (ops_skip_action(k)) continue;
                tl_log_action("[smoke] ação %s", keymap_action_id((KmAction)k));
                sm_log("ação %s", keymap_action_id((KmAction)k));
                app->inject_action = k;
                app->inject_age = 0;
                KmContext c = keymap_action_context((KmAction)k);
                app->inject_editor = c == KMC_OUTLINER ? ED_OUTLINER : c == KMC_PROPERTIES ? ED_PROPERTIES : ED_VIEW3D;
            } else {
                const char* path = g_ops.items[k - KM_ACTION_COUNT];
                tl_log_action("[smoke] menu %s", path);
                sm_log("menu %s", path);
                ui_menu_replay(app, path);
            }
            sm_key_tap(ImGuiKey_Escape);
            return true;
        }
    next_block:
        g_ops.block = false;
        if (++g_ops.sel < 2) continue;
        g_ops.sel = 0;
        if (++g_ops.mode < MODE_COUNT) continue;
        g_ops.mode = 0;
        g_ops.t++;
    }
}

// --- Random input (phase "fuzz") ---------------------------------------------------------------------------------
// Mouse moves, clicks, drags, the wheel, keys with modifiers and typed characters go straight into ImGui's input queue
// (the OS mouse and keyboard aren't touched: the window doesn't need the focus), mixed with keymap actions, workspace
// tabs and modes. TLENDER_SMOKE_FUZZ=<seconds> (600), TLENDER_SMOKE_SEED=<n>, TLENDER_SMOKE_SCENES=<folder>: .tlend
// files reopened in turn every few minutes. Every event goes to the crash log's actions (crashlog.h).

static const ImGuiKey FUZZ_KEYS[] = {
    ImGuiKey_A, ImGuiKey_B, ImGuiKey_C, ImGuiKey_D, ImGuiKey_E, ImGuiKey_F, ImGuiKey_G, ImGuiKey_H, ImGuiKey_I, ImGuiKey_J,
    ImGuiKey_K, ImGuiKey_L, ImGuiKey_M, ImGuiKey_N, ImGuiKey_O, ImGuiKey_P, ImGuiKey_Q, ImGuiKey_R, ImGuiKey_S, ImGuiKey_T,
    ImGuiKey_U, ImGuiKey_V, ImGuiKey_W, ImGuiKey_X, ImGuiKey_Y, ImGuiKey_Z, ImGuiKey_0, ImGuiKey_1, ImGuiKey_2, ImGuiKey_3,
    ImGuiKey_4, ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8, ImGuiKey_9, ImGuiKey_F1, ImGuiKey_F2, ImGuiKey_F3,
    ImGuiKey_F4, ImGuiKey_F5, ImGuiKey_F6, ImGuiKey_F7, ImGuiKey_F8, ImGuiKey_F9, ImGuiKey_F10, ImGuiKey_F11, ImGuiKey_F12,
    ImGuiKey_Tab, ImGuiKey_Escape, ImGuiKey_Enter, ImGuiKey_Delete, ImGuiKey_Backspace, ImGuiKey_Space,
    ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End,
    ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Keypad0, ImGuiKey_Keypad1, ImGuiKey_Keypad3, ImGuiKey_Keypad5,
    ImGuiKey_Keypad7, ImGuiKey_KeypadDecimal, ImGuiKey_KeypadAdd, ImGuiKey_KeypadSubtract, ImGuiKey_KeypadDivide,
    ImGuiKey_KeypadMultiply, ImGuiKey_KeypadEnter, ImGuiKey_Period, ImGuiKey_Comma, ImGuiKey_Minus, ImGuiKey_Equal,
    ImGuiKey_Slash, ImGuiKey_GraveAccent, ImGuiKey_Apostrophe, ImGuiKey_LeftBracket, ImGuiKey_RightBracket,
};

static struct {
    bool ready;
    uint64_t rng;
    double t0, limit, last_scene, last_frame;
    float x, y;
    int button_down, button_left; // the button held (-1) and the frames left
    int key_up_mods;              // modifiers to release next frame (bits: 1 ctrl, 2 shift, 4 alt)
    long events;
    char scenes[64][260], open_path[260];
    int scene_count, scene_next;
} g_fz;

static void fz_open(App* app, void* user) {
    (void)user;
    if (app_open_path(app, g_fz.open_path)) sm_safe_output(app);
}

static uint32_t fz_rand(void) {
    g_fz.rng ^= g_fz.rng << 13;
    g_fz.rng ^= g_fz.rng >> 7;
    g_fz.rng ^= g_fz.rng << 17;
    return (uint32_t)(g_fz.rng >> 16);
}
static float fz_unit(void) { return (float)(fz_rand() & 0xffffff) / (float)0x1000000; }

static void fz_scene_add(void* user, const char* name) {
    const char* dir = user;
    size_t n = strlen(name);
    if (g_fz.scene_count < 64 && n > 6 && strcmp(name + n - 6, ".tlend") == 0)
        snprintf(g_fz.scenes[g_fz.scene_count++], 260, "%s/%s", dir, name);
}

static void fz_mods(ImGuiIO* io, int mods, bool down) {
    if (mods & 1) ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, down), ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftCtrl, down);
    if (mods & 2) ImGuiIO_AddKeyEvent(io, ImGuiMod_Shift, down), ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftShift, down);
    if (mods & 4) ImGuiIO_AddKeyEvent(io, ImGuiMod_Alt, down), ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftAlt, down);
}

// false when the time is up
static bool fuzz_frame(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    double now = tl_time_seconds();
    if (!g_fz.ready) {
        g_fz.ready = true;
        const char* e = getenv("TLENDER_SMOKE_FUZZ");
        g_fz.limit = e ? atof(e) : 600.0;
        e = getenv("TLENDER_SMOKE_SEED");
        g_fz.rng = e ? strtoull(e, NULL, 10) * 2654435761ull + 1 : ((uint64_t)(now * 1e6) | 1);
        sm_log("semente %llu, %.0f s", (unsigned long long)g_fz.rng, g_fz.limit);
        g_fz.t0 = g_fz.last_scene = g_fz.last_frame = now;
        g_fz.button_down = -1;
        g_fz.x = io->DisplaySize.x * 0.5f;
        g_fz.y = io->DisplaySize.y * 0.5f;
        const char* dir = getenv("TLENDER_SMOKE_SCENES");
        if (dir && dir[0]) tl_list_dir(dir, fz_scene_add, (void*)dir);
        sm_safe_output(app);
    }
    if (now - g_fz.last_frame > 2.0) sm_log("quadro lento: %.1f s", now - g_fz.last_frame);
    g_fz.last_frame = now;
    if (now - g_fz.t0 > g_fz.limit) {
        if (g_fz.button_down >= 0) ImGuiIO_AddMouseButtonEvent(io, g_fz.button_down, false);
        sm_log("fuzz: %ld eventos em %.0f s, %d objetos", g_fz.events, now - g_fz.t0, app->scene.object_count);
        return false;
    }
    if (g_fz.key_up_mods) fz_mods(io, g_fz.key_up_mods, false), g_fz.key_up_mods = 0;
    // every few minutes another scene (or the same reopened: the fuzz drifts into odd states)
    if (g_fz.scene_count && now - g_fz.last_scene > 180.0) {
        g_fz.last_scene = now;
        const char* p = g_fz.scenes[g_fz.scene_next++ % g_fz.scene_count];
        sm_log("cena %s", p);
        tl_log_action("[fuzz] abrir %s", p);
        snprintf(g_fz.open_path, sizeof g_fz.open_path, "%s", p);
        app_defer(app, fz_open, NULL);
        return true;
    }
    int events = 1 + (int)(fz_rand() % 3);
    for (int k = 0; k < events; k++, g_fz.events++) {
        uint32_t r = fz_rand() % 1000;
        float W = io->DisplaySize.x, H = io->DisplaySize.y;
        if (r < 380) { // the mouse: a jump or a short move (a drag when a button is held)
            if (g_fz.button_down >= 0 || fz_unit() < 0.6f) {
                g_fz.x += (fz_unit() - 0.5f) * 80.0f;
                g_fz.y += (fz_unit() - 0.5f) * 80.0f;
            } else {
                g_fz.x = fz_unit() * W;
                g_fz.y = fz_unit() * H;
            }
            g_fz.x = g_fz.x < 0 ? 0 : g_fz.x > W - 1 ? W - 1 : g_fz.x;
            g_fz.y = g_fz.y < 0 ? 0 : g_fz.y > H - 1 ? H - 1 : g_fz.y;
            ImGuiIO_AddMousePosEvent(io, g_fz.x, g_fz.y);
        } else if (r < 520) { // a button: pressed for a few frames, then released
            if (g_fz.button_down < 0) {
                uint32_t b = fz_rand() % 10;
                g_fz.button_down = b < 7 ? 0 : b < 9 ? 1 : 2;
                g_fz.button_left = 1 + (int)(fz_rand() % 30);
                tl_log_action("[fuzz] botão %d em %.0f,%.0f", g_fz.button_down, g_fz.x, g_fz.y);
                ImGuiIO_AddMouseButtonEvent(io, g_fz.button_down, true);
            }
        } else if (r < 760) { // a key with modifiers, pressed and released
            ImGuiKey key = FUZZ_KEYS[fz_rand() % (sizeof FUZZ_KEYS / sizeof FUZZ_KEYS[0])];
            int mods = (fz_unit() < 0.15f ? 1 : 0) | (fz_unit() < 0.2f ? 2 : 0) | (fz_unit() < 0.08f ? 4 : 0);
            if ((mods & 1) && key == ImGuiKey_F12) mods &= ~1; // Render Animation: minutes of frames
            tl_log_action("[fuzz] tecla %s%s%s%s", (mods & 1) ? "Ctrl+" : "", (mods & 2) ? "Shift+" : "",
                          (mods & 4) ? "Alt+" : "", igGetKeyName(key));
            fz_mods(io, mods, true);
            ImGuiIO_AddKeyEvent(io, key, true);
            ImGuiIO_AddKeyEvent(io, key, false);
            g_fz.key_up_mods = mods;
        } else if (r < 830) { // the wheel
            float wy = (float)((int)(fz_rand() % 5) - 2);
            ImGuiIO_AddMouseWheelEvent(io, 0.0f, wy);
        } else if (r < 900) { // typed text (search fields, names, numbers)
            static const char chars[] = "abcxyz0123456789.-+*/ ,e_";
            ImGuiIO_AddInputCharacter(io, (unsigned)chars[fz_rand() % (sizeof chars - 1)]);
        } else if (r < 960) { // a keymap action
            int a = (int)(fz_rand() % KM_ACTION_COUNT);
            if (ops_skip_action(a) || a == KM_RENDER_IMAGE) continue;
            tl_log_action("[fuzz] ação %s", keymap_action_id((KmAction)a));
            app->inject_action = a;
            app->inject_age = 0;
            app->inject_editor = ED_VIEW3D;
        } else if (r < 975) { // a mode of the active object
            int m = (int)(fz_rand() % MODE_COUNT);
            if (app_mode_allowed(app, m)) {
                tl_log_action("[fuzz] modo %d", m);
                app_set_mode(app, m);
            }
        } else if (r < 985) { // a workspace tab
            int ws = (int)(fz_rand() % WS_COUNT);
            tl_log_action("[fuzz] aba %d", ws);
            app_set_workspace(app, ws);
        } else if (r < 995) { // undo / redo
            bool undo = fz_unit() < 0.6f;
            tl_log_action("[fuzz] %s", undo ? "desfazer" : "refazer");
            if (undo) app_undo(app);
            else app_redo(app);
        } else if (app->scene.object_count < 3) { // keep something to work on in an almost empty scene
            sm_back_to_object(app);
            tl_log_action("[fuzz] primitiva");
            app_add_primitive(app, (PrimitiveType)(fz_rand() % PRIM_COUNT));
        }
    }
    if (g_fz.button_down >= 0 && --g_fz.button_left <= 0) {
        ImGuiIO_AddMouseButtonEvent(io, g_fz.button_down, false);
        g_fz.button_down = -1;
    }
    if (g_sm.frames % 600 == 0)
        sm_log("fuzz %.0f s: %ld eventos, %d objetos, modo %d, aba %d", now - g_fz.t0, g_fz.events, app->scene.object_count,
               (int)app->mode, app->workspace);
    return true;
}

bool app_smoke_holds_quit(void) { return g_sm.on && g_sm.phase < SP_DONE; }

// --- Jobs (phase "jobs"): the engine and the viewport shading switched while F12 and the Rendered viewport run, a
// render animation started, and the app closed with a render still running (the quit at the end of the smoke).
static bool jobs_step(App* app, int step) {
    Scene* s = &app->scene;
    if (step == 0) {
        sm_safe_output(app);
        s->render.res_percent = 50;
        s->render.samples = 4096;
        s->render.rt.final_frames = 512;
    }
    if (step >= 48) {
        sm_log("fechar com o render rodando (%s)", app_render_running(app) ? "sim" : "não");
        if (!app_render_running(app)) app_render_start(app);
        return false; // the quit at the end of the smoke finds the job running
    }
    int k = step % 8;
    if (k == 0) {
        s->render.engine = (step / 8) % 3;
        sm_log("F12 motor %d", s->render.engine);
        app_render_start(app);
    } else if (k == 2 || k == 5) {
        s->render.engine = (step + k) % 3;
        sm_log("motor %d durante o render", s->render.engine);
    } else if (k == 3 || k == 6) {
        app->view.shading = VP_HEADER_ORDER[(step + k) % VP_COUNT];
        sm_log("sombreamento %d durante o render", app->view.shading);
    } else if (k == 7 && step == 39) {
        sm_log("renderizar animação");
        app_render_animation(app);
    }
    return true;
}

// TLENDER_SMOKE=operators (plan item M1a): operators called by name in the program, through the same function the
// command line, the search and the profiles' menus use. A data operator with arguments and its undo; a keymap
// action by its id; reading and writing by a data path; the command line taking an operator with arguments; a data
// operator refused in Edit Mode. The log's last line of the phase says "operadores: OK" or "operadores: FALHOU".
static bool operators_step(App* app, int step) {
    static int bad, objects0;
    static float x0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        objects0 = s->object_count;
        int r = ui_op_run(app, "object.add type=cube x=3 y=1", 'm');
        bool made = r == OP_DONE && s->object_count == objects0 + 1 && s->objects[s->active].loc.x == 3.0f;
        app_undo(app);
        bool undone = s->object_count == objects0;
        app_redo(app);
        bool redone = s->object_count == objects0 + 1;
        app_undo(app);
        if (!made || !undone || !redone) bad++;
        sm_log("operadores: object.add type=cube x=3 y=1 criou o cubo%s; desfazer e refazer valem para a chamada pelo nome%s", made ? "" : " (NÃO)",
               undone && redone ? "" : " (NÃO)");
        return true;
    }
    if (step == 1) {
        int o = sm_select_mesh(app);
        x0 = o >= 0 ? s->objects[o].loc.x : 0.0f;
        int moved = ui_cmd_line_run(app, "object.translate x=2");
        bool ok = moved == KM_ACTION_COUNT && o >= 0 && fabsf(s->objects[o].loc.x - (x0 + 2.0f)) < 1e-5f;
        char path[200];
        snprintf(path, sizeof path, "data.get path=objects[\"%s\"].location[0]", o >= 0 ? s->objects[o].name : "");
        int read = ui_op_run(app, path, 'c');
        bool answered = read == OP_NOTHING && fabs(atof(ui_op_answer()) - (double)(x0 + 2.0f)) < 1e-4;
        app_undo(app);
        bool back = o >= 0 && fabsf(s->objects[o].loc.x - x0) < 1e-5f;
        if (!ok || !answered || !back) bad++;
        sm_log("operadores: a linha de comando rodou object.translate x=2%s; data.get respondeu %s%s; desfazer voltou%s", ok ? "" : " (NÃO)", ui_op_answer(),
               answered ? "" : " (ERRADO)", back ? "" : " (NÃO)");
        objects0 = s->object_count;
        sm_select_mesh(app);
        int r = ui_op_run(app, "GROUP", 'm'); // a keymap action by its id: runs as its key
        if (r != OP_NOTHING) bad++;
        return true;
    }
    if (step == 2 || step == 3) return true;
    if (step == 4) {
        bool grouped = s->object_count == objects0 + 1;
        if (!grouped) bad++;
        sm_log("operadores: GROUP pelo nome agrupou (%d -> %d objetos)%s", objects0, s->object_count, grouped ? "" : "  NÃO RODOU");
        app_undo(app);
        int unknown = ui_op_run(app, "objeto.voar", 'm');
        int bad_args = ui_op_run(app, "object.add tipo=cubo", 'm');
        if (unknown != OP_UNKNOWN || bad_args != OP_BAD_ARGS || s->object_count != objects0) bad++;
        sm_log("operadores: id desconhecido e argumento errado recusados sem mudar nada%s", unknown == OP_UNKNOWN && bad_args == OP_BAD_ARGS ? "" : "  ERRADO");
        sm_select_mesh(app);
        app_toggle_edit_mode(app);
        return true;
    }
    if (step == 5) {
        int r = app->mode == MODE_EDIT ? ui_op_run(app, "object.translate x=1", 'm') : OP_DONE;
        int read = ui_op_run(app, "data.get path=scene.frame_current", 'm');
        bool ok = app->mode == MODE_EDIT && r == OP_REFUSED && read == OP_NOTHING;
        if (!ok) bad++;
        sm_log("operadores: no Modo Edição um operador de dados é recusado e ler continua valendo%s", ok ? "" : "  ERRADO");
        sm_back_to_object(app);
        return true;
    }
    // Scripts (M1b): a line of Python through the same door; what it adds to the interface is drawn for a frame; an
    // error stays in the script. Without a Python on the machine the two steps say so and pass.
    if (step == 6) {
        char why[300] = "";
        if (!script_available(why, sizeof why)) {
            sm_log("scripts: sem Python nesta máquina, pulado (%s)", why);
            return true;
        }
        int n0 = s->object_count;
        int r = ui_op_run(app, "script.exec code=\"import tlender as t;t.ops.object.add(name='DoScript');t.ui.menu_add('T',print);t.ui.panel('T').label('oi')\"", 'm');
        bool ok = r == OP_DONE && s->object_count == n0 + 1 && !strcmp(s->objects[s->active].name, "DoScript") &&
                  script_menu_count() == 1 && script_panel_count() == 1;
        if (!ok) bad++;
        sm_log("scripts: Python %s; uma linha cria um objeto, um item de menu e um painel%s (%s)", script_python_version(),
               ok ? "" : "  ERRADO", ui_op_answer());
        app->view.side.open = true;
        app->view.side.tab = SIDE_SCRIPTS; // the panel is drawn in the next frame
        return true;
    }
    if (step == 7) {
        if (!script_loaded()) return true;
        int n0 = s->object_count;
        int r = ui_op_run(app, "script.exec code=\"1/0\"", 'm');
        bool err = r == OP_REFUSED && strstr(ui_op_answer(), "ZeroDivisionError") != NULL;
        app_undo(app); // the object the script added
        bool undone = s->object_count == n0 - 1;
        int r2 = ui_op_run(app, "script.exec code=\"import tlender;tlender.ui.clear()\"", 'm');
        bool ok = err && undone && r2 == OP_NOTHING && script_menu_count() == 0 && script_panel_count() == 0;
        if (!ok) bad++;
        sm_log("scripts: erro fica no script (%s), desfazer tira o objeto, ui.clear tira o menu e o painel%s", ui_op_answer()[0] ? ui_op_answer() : "ok",
               ok ? "" : "  ERRADO");
        app->view.side.tab = SIDE_ITEM;
        return true;
    }
    // The Text Editor and the Console (M1c): both open as floating editors and are drawn; a text is run with the
    // editor's Run Script and a line goes through the console.
    static int f_text = -1, f_con = -1;
    if (step == 8) {
        float r1[4] = { 80, 120, 620, 420 }, r2[4] = { 720, 120, 520, 320 };
        f_text = app_float_open(app, ED_TEXT, NULL, r1);
        f_con = app_float_open(app, ED_CONSOLE, NULL, r2);
        int slot = text_doc_new("smoke");
        bool ok = f_text >= 0 && f_con >= 0 && slot >= 0 &&
                  text_doc_set(slot, "import tlender\n# um comentário\nfor i in range(2):\n    print('linha', i)\ntlender.ops.object.add(name='DoEditor')\n");
        if (!ok) bad++;
        sm_log("editores: Editor de texto e Console abertos, texto de 5 linhas posto%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 9) {
        if (!script_loaded()) {
            sm_log("editores: sem Python, os dois editores foram só desenhados");
            return true;
        }
        int n0 = s->object_count, lines0 = console_line_count();
        ui_text_run(app);
        bool ran = s->object_count == n0 + 1 && !strcmp(s->objects[s->active].name, "DoEditor") && console_line_count() >= lines0 + 3;
        bool line = ui_console_run(app, "len(tlender.ops.list()) > 500");
        const ConsoleLine* last = console_line(console_line_count() - 1);
        bool shown = line && last && !strcmp(last->text, "True");
        text_doc_set(text_doc_active(), "x = 1\nraise ValueError('no editor')\n");
        ui_text_run(app);
        last = console_line(console_line_count() - 1);
        bool err = last && last->kind == CONSOLE_ERROR && strstr(last->text, "ValueError") != NULL;
        app_undo(app);
        bool ok = ran && shown && err && s->object_count == n0;
        if (!ok) bad++;
        sm_log("editores: Executar script cria o objeto e imprime no console; o console mostra o valor de uma linha; erro marcado%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 10) {
        text_doc_close_all();
        console_clear();
        if (f_text >= 0 && f_text < TL_MAX_FLOATS) app->floats[f_text].used = false;
        if (f_con >= 0 && f_con < TL_MAX_FLOATS) app->floats[f_con].used = false;
        return true;
    }
    sm_log(bad ? "operadores: FALHOU (%d coisa(s) fora do esperado)" : "operadores: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=history (plan item N3b): the undo history. Three operators make three steps; jumping to the first
// of them brings its scene back in one go, jumping to the newest brings everything again, and a new step after a
// jump back drops the steps ahead. The log's last line of the phase says "histórico: OK" or "histórico: FALHOU".
static bool history_step(App* app, int step) {
    static int bad, base_pos, n0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        n0 = s->object_count;
        ui_op_run(app, "object.add type=cube name=H1", 'm');
        ui_op_run(app, "object.add type=cone name=H2", 'm');
        ui_op_run(app, "object.add type=torus name=H3", 'm');
        bool ok = app->undo_pos == base_pos + 3 && app->undo_count == base_pos + 4 && s->object_count == n0 + 3 &&
                  undo_step_label(app, base_pos + 1) != NULL;
        if (!ok) bad++;
        sm_log("histórico: três operadores, três passos (%d estados)%s", app->undo_count, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) {
        bool went = app_undo_goto(app, base_pos + 1);
        bool ok = went && app->undo_pos == base_pos + 1 && s->object_count == n0 + 1 && !strcmp(s->objects[n0].name, "H1") &&
                  app->undo_count == base_pos + 4;
        if (!ok) bad++;
        sm_log("histórico: clicar no primeiro passo volta direto a ele (%d objetos)%s", s->object_count, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        bool went = app_undo_goto(app, base_pos + 3);
        bool same = !app_undo_goto(app, base_pos + 3) && !app_undo_goto(app, 999) && !app_undo_goto(app, -1);
        bool ok = went && same && s->object_count == n0 + 3 && !strcmp(s->objects[n0 + 2].name, "H3");
        if (!ok) bad++;
        sm_log("histórico: clicar no último passo traz tudo de volta; o passo atual e os que não existem não fazem nada%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) {
        app_undo_goto(app, base_pos + 1);
        ui_op_run(app, "object.add type=plane name=H4", 'm');
        bool ok = app->undo_count == base_pos + 3 && app->undo_pos == base_pos + 2 && s->object_count == n0 + 2;
        if (!ok) bad++;
        sm_log("histórico: um passo novo depois de voltar descarta os da frente (%d estados)%s", app->undo_count, ok ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        if (s->object_count != n0) bad++;
        return true;
    }
    sm_log(bad ? "histórico: FALHOU (%d coisa(s) fora do esperado)" : "histórico: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=prewarm (plan item M8a): the program opened with a heavy scene of the Real-Time engine (the file given
// on the command line) and no Rendered viewport. Says whether the scene's conversion was started as the file opened,
// waits a moment, presses F12 and says how long the image took. Run once as it is and once with
// TLENDER_RT_NO_PREWARM=1 to compare. The interface's frames during the background work are counted: the longest one
// tells whether it waited.
static bool prewarm_step(App* app, int step) {
    static double t_f12, t_frame, worst;
    static bool started;
    double now = tl_time_seconds();
    if (step == 0) {
        started = false;
        worst = 0.0;
        t_frame = now;
        sm_log("pré-aquecimento: %s (motor %d, %u triângulos)", app_rt_prewarm_pending(app) ? "iniciado ao abrir" : "não há (desligado, ou a cena não pede)",
               app->scene.render.engine, scene_stats(&app->scene).tris);
        return true;
    }
    if (!started) {
        if (now - t_frame > worst) worst = now - t_frame; // between two steps of the smoke test: several frames of the interface
        t_frame = now;
        if (step < 40) return true; // a few seconds of interface while the thread works
        sm_log("pré-aquecimento: maior intervalo entre passos da interface enquanto a thread trabalhava: %.0f ms", worst * 1000.0);
        started = true;
        t_f12 = tl_time_seconds();
        app_render_start(app);
        return true;
    }
    if (app_render_running(app)) return true;
    sm_log("pré-aquecimento: F12 pronto em %.2f s", tl_time_seconds() - t_f12);
    return false;
}

// TLENDER_SMOKE=dlssf12 (plan item M8b): the Real-Time engine with DLSS on the final render. Three F12 in a row; the
// time of the second and of the third is logged, with whether DLSS ran. Run once as it is and once with
// TLENDER_RT_DLSS_NEW_JOB=1 (a new job and feature at every F12, as before) to compare.
static bool dlssf12_step(App* app, int step) {
    static double t0, t_wait, times[3];
    static int n;
    static bool begun;
    if (step == 0) {
        n = 0;
        begun = false;
        sm_back_to_object(app);
        app->scene.render.engine = RENDER_ENGINE_REALTIME;
        app->scene.render.dlss[RENDER_ENGINE_REALTIME].final = DLSS_RT_RR;
        t_wait = tl_time_seconds();
        return true;
    }
    if (!begun) { // DLSS starts in the background when the program opens: the F12s wait for it (a minute at most)
        if (!dlss_available(DLSS_MODE_RR) && tl_time_seconds() - t_wait < 60.0) return true;
        sm_log("dlss no F12: motor Tempo real, DLSS RR no render final (%s)", dlss_available(DLSS_MODE_RR) ? "disponível" : dlss_status());
        begun = true;
        t0 = tl_time_seconds();
        app_render_start(app);
        return true;
    }
    if (app_render_running(app)) return true;
    times[n++] = tl_time_seconds() - t0;
    if (n < 3) {
        t0 = tl_time_seconds();
        app_render_start(app);
        return true;
    }
    sm_log("dlss no F12: primeiro %.0f ms, segundo %.0f ms, terceiro %.0f ms; DLSS no job: %s", times[0] * 1000.0, times[1] * 1000.0, times[2] * 1000.0,
           app->rt_job_dlss ? "sim" : "não");
    return false;
}

// TLENDER_SMOKE=setup (plan item MI47): the quick setup by the functions of its buttons. From the Blender profile:
// skipping leaves it; choosing Maya turns the Maya profile on and shows the tour, whose five steps have text and
// close the window after the last. The preferences of before are put back.
static bool setup_step(App* app, int step) {
    static Prefs* before;
    static int bad;
    const struct SetupWizard* w = ui_setup_state();
    if (step == 0) {
        interface_preset_set_user_root("tlender_smoke_perfis");
        for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
        ui_tabs_to_prefs(app);
        before = malloc(sizeof *before);
        if (!before) return false;
        *before = app->prefs;
        bad = 0;
        if (app->prefs.ui_preset != UIP_BLENDER) app_ui_profile_switch(app, UIP_BLENDER);
        return true;
    }
    if (step == 1) {
        ui_setup_open(app);
        return true;
    }
    if (step == 2) {
        bool open = w->stage == SETUP_CHOOSE && w->program == 0;
        ui_setup_skip(app);
        bool ok = open && w->stage == SETUP_CLOSED && app->prefs.ui_preset == UIP_BLENDER && app_state()->setup_done;
        if (!ok) bad++;
        sm_log("setup: abre na pergunta; pular fecha e deixa o perfil Blender%s", ok ? "" : "  ERRADO");
        ui_setup_open(app);
        return true;
    }
    if (step == 3) {
        ui_setup_choose(app, 1); // Maya
        return true;
    }
    if (step == 4) {
        bool ok = app->prefs.ui_preset == UIP_MAYA && w->stage == SETUP_TOUR && w->step == 0;
        if (!ok) bad++;
        sm_log("setup: escolher Maya ligou o perfil Maya e abriu o tour%s", ok ? "" : "  ERRADO");
        int steps = 0, texts = 0;
        do {
            char text[640] = "";
            ui_setup_step_text(app, w->step, text, sizeof text);
            if (strlen(text) > 40) texts++;
            steps++;
        } while (ui_setup_next(app) && steps < 20);
        bool tour = steps == SETUP_TOUR_STEPS && texts == SETUP_TOUR_STEPS && w->stage == SETUP_CLOSED;
        if (!tour) bad++;
        sm_log("setup: o tour mostrou %d passos com texto e fechou%s", steps, tour ? "" : "  ERRADO");
        // MI50: the test record: off; on by its menu's function, a task begun and ended, off again
        bool was_off = !test_log_on() && !app->prefs.test_log;
        char record_path[1100] = "";
        bool record_new = false; // the file is the user's when it was already there: left alone
        if (test_log_default_path(record_path, sizeof record_path)) {
            FILE* rf = tl_fopen(record_path, "rb");
            record_new = rf == NULL;
            if (rf) fclose(rf);
        }
        ui_test_log_set(app, true);
        bool on = test_log_on() && app->prefs.test_log && strstr(test_log_file(), "registro_de_teste.txt") != NULL;
        ui_test_log_task(app);
        ui_command_record(app, 'a', "VIEW_FRONT");
        bool open = test_log_task_open();
        ui_test_log_task(app);
        bool task_done = !test_log_task_open() && test_log_tasks_done() == 1;
        ui_test_log_set(app, false);
        if (record_new && record_path[0]) tl_remove_file(record_path);
        bool record = was_off && on && open && task_done && !test_log_on() && !app->prefs.test_log;
        if (!record) bad++;
        sm_log("setup: registro de teste desligado por padrão; ligado grava o arquivo local e a tarefa%s", record ? "" : "  ERRADO");
        // MI48: the shortcut sheet of the profile in use (Maya here), next to the log
        const char* log_path = getenv("TLENDER_SMOKE_LOG");
        if (log_path && log_path[0]) {
            char pdf[1100];
            snprintf(pdf, sizeof pdf, "%s.atalhos.pdf", log_path);
            bool wrote = ui_shortcut_sheet_write(app, pdf);
            FILE* f = wrote ? tl_fopen(pdf, "rb") : NULL;
            char head[9] = "";
            if (f) {
                if (fread(head, 1, 8, f) != 8) head[0] = 0;
                fclose(f);
            }
            bool ok = wrote && strcmp(head, "%PDF-1.4") == 0;
            if (!ok) bad++;
            sm_log("setup: folha de atalhos do perfil Maya gravada em PDF%s", ok ? "" : "  NÃO GRAVOU");
        }
        return true;
    }
    if (step == 5) return true; // a frame with the window closed
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    tl_remove_empty_dir("tlender_smoke_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_smoke_perfis/presets");
    tl_remove_empty_dir("tlender_smoke_perfis");
    interface_preset_set_user_root(NULL);
    app_prefs_apply(app, before);
    free(before);
    before = NULL;
    sm_log(bad ? "setup: FALHOU (%d coisa(s) fora do esperado)" : "setup: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=profiles (plan item MI2): the interface profile switched 100 times through the selector's own function
// with the scene open, each one drawn for a few frames; the scene's hash, the undo stack, the mode and the selection
// must come out the same, and the preferences of before are put back. The profiles' memory goes to a folder of the
// test (the user's is not touched). The log's last line of the phase says "perfis: OK" or "perfis: FALHOU".
static bool profiles_step(App* app, int step) {
    static Prefs* before;
    static uint64_t h0;
    static int undo_count, undo_pos, mode, active, objects, bad;
    static bool modified;
    Scene* s = &app->scene;
    if (step == 0) {
        interface_preset_set_user_root("tlender_smoke_perfis");
        for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
        ui_tabs_to_prefs(app);
        before = malloc(sizeof *before);
        if (!before) return false;
        *before = app->prefs;
        undo_push(app, "smoke");
        h0 = vp_scene_hash(s, false, true, NULL);
        undo_count = app->undo_count, undo_pos = app->undo_pos, mode = app->mode, active = s->active, objects = s->object_count;
        modified = app->modified;
        bad = 0;
        sm_log("perfis: começo no perfil %s, %d objetos, %d passos de desfazer", interface_preset_code(app->prefs.ui_preset), objects, undo_count);
        return true;
    }
    if (step <= 100) {
        int to = (app->prefs.ui_preset + 1 + step % 4) % UIP_COUNT;
        if (to == app->prefs.ui_preset) to = (to + 1) % UIP_COUNT;
        app_ui_profile_switch(app, to);
        app->open_ui_preset_confirm = 0; // no "Keep this interface?" in the way of the next switch
        uint64_t h = vp_scene_hash(s, false, true, NULL);
        bool same = h == h0 && app->undo_count == undo_count && app->undo_pos == undo_pos && app->mode == mode && s->active == active &&
                    s->object_count == objects && app->modified == modified && app->prefs.ui_preset == to;
        if (!same) bad++;
        sm_log("perfis: troca %d -> %s%s", step, interface_preset_code(to), same ? "" : "  MUDOU A CENA, O DESFAZER OU O MODO");
        return true;
    }
    // back to the interface of before: the same preferences
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    tl_remove_empty_dir("tlender_smoke_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_smoke_perfis/presets");
    tl_remove_empty_dir("tlender_smoke_perfis");
    interface_preset_set_user_root(NULL);
    app_prefs_apply(app, before);
    ui_tabs_to_prefs(app);
    bool back = interface_preset_same(&app->prefs, before);
    uint64_t h = vp_scene_hash(s, false, true, NULL);
    free(before);
    before = NULL;
    sm_log("perfis: %s (100 trocas, %d com diferença; cena %s; interface de antes %s)", !bad && h == h0 && back ? "OK" : "FALHOU", bad,
           h == h0 ? "igual" : "DIFERENTE", back ? "de volta" : "DIFERENTE");
    return false;
}

// TLENDER_SMOKE=maya (plan items MI24, MI25): in the Maya profile, with keys sent inside the program (no system
// input): F9, F10 and F11 enter vertex, edge and face select from Object Mode and F8 comes back; a new cube is called
// pCube<N> and Ctrl+G's command makes group<N>. The preferences of before are put back. The log's last line of the
// phase says "maya: OK" or "maya: FALHOU".
static bool maya_step(App* app, int step) {
    static Prefs* before;
    static int bad;
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    const View3D* v = &app->view;
    ImGuiIO_AddMousePosEvent(io, v->x + v->w * 0.5f, v->y + v->h * 0.5f); // the keys go to the 3D view
    static const ImGuiKey keys[3] = { ImGuiKey_F9, ImGuiKey_F10, ImGuiKey_F11 };
    static const SelectMode modes[3] = { SELECT_VERTEX, SELECT_EDGE, SELECT_FACE };
    static const char* const names[3] = { "F9 vértice", "F10 aresta", "F11 face" };
    if (step == 0) {
        interface_preset_set_user_root("tlender_smoke_perfis");
        for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
        ui_tabs_to_prefs(app);
        before = malloc(sizeof *before);
        if (!before) return false;
        *before = app->prefs;
        bad = 0;
        sm_back_to_object(app);
        if (app->prefs.ui_preset != UIP_MAYA) app_ui_profile_switch(app, UIP_MAYA);
        app->open_ui_preset_confirm = 0;
        int mesh = sm_select_mesh(app);
        sm_log("maya: perfil %s, objeto %d", interface_preset_code(app->prefs.ui_preset), mesh);
        if (mesh < 0 || app->prefs.ui_preset != UIP_MAYA) bad++;
        return true;
    }
    if (step >= 1 && step <= 9) {
        int k = (step - 1) / 3, part = (step - 1) % 3;
        if (part == 0) { // from Object Mode, the key of the select mode
            if (app->mode != MODE_OBJECT) bad++;
            sm_key_tap(keys[k]);
            sm_log("maya: %s do Modo Objeto", names[k]);
        } else if (part == 1) { // Edit Mode in that select mode; F8 goes back
            bool ok = app->mode == MODE_EDIT && app->select_mode == modes[k];
            if (!ok) bad++;
            sm_log("maya: %s -> %s", names[k], ok ? "Modo Edição no modo certo" : "NÃO ENTROU");
            sm_key_tap(ImGuiKey_F8);
        } else if (app->mode != MODE_OBJECT) {
            bad++;
            sm_log("maya: F8 não voltou ao Modo Objeto");
            sm_back_to_object(app);
        }
        return true;
    }
    if (step == 10) { // the names and the group
        int cube = scene_add_primitive(s, PRIM_CUBE, v3(3, 0, 0));
        bool named = cube >= 0 && strncmp(s->objects[cube].name, "pCube", 5) == 0;
        char cube_name[TL_NAME_LEN];
        snprintf(cube_name, sizeof cube_name, "%s", cube >= 0 ? s->objects[cube].name : "?");
        app_object_group(app);
        bool grouped = s->active >= 0 && strncmp(s->objects[s->active].name, "group", 5) == 0 && s->objects[s->active].type == OBJ_EMPTY;
        if (!named || !grouped) bad++;
        sm_log("maya: cubo novo \"%s\", grupo \"%s\"%s", cube_name, s->active >= 0 ? s->objects[s->active].name : "?",
               named && grouped ? "" : "  NOMES ERRADOS");
        app_undo(app); // the group
        return true;
    }
    // MI27: [ and ] walk the views the camera rested on; G repeats the last command; Save Incremental
    static float yaw0, yaw1;
    static int objects0;
    static char file0[TL_PATH_MAX];
    if (step == 11) {
        yaw0 = app->view.yaw;
        app->view.yaw += 0.8f; // the user orbits
        view3d_update(&app->view);
        yaw1 = app->view.yaw;
        return true;
    }
    if (step > 11 && step < 60) return true; // the view rests there (the history takes it after a quarter of a second)
    if (step == 60) {
        sm_key_tap(ImGuiKey_LeftBracket);
        return true;
    }
    if (step == 61) {
        bool ok = fabsf(app->view.yaw - yaw0) < 1e-4f;
        if (!ok) bad++;
        sm_log("maya: [ voltou a vista%s", ok ? "" : "  NÃO VOLTOU");
        sm_key_tap(ImGuiKey_RightBracket);
        return true;
    }
    if (step == 62) {
        bool ok = fabsf(app->view.yaw - yaw1) < 1e-4f;
        if (!ok) bad++;
        sm_log("maya: ] avançou a vista%s", ok ? "" : "  NÃO AVANÇOU");
        sm_select_mesh(app);
        ui_command_record(app, 'a', "GROUP"); // as when Group was picked in a menu
        app_object_group(app);
        sm_select_mesh(app);
        objects0 = s->object_count;
        sm_key_tap(ImGuiKey_G); // Repeat
        return true;
    }
    if (step == 63) return true;
    if (step == 64) {
        bool ok = s->object_count == objects0 + 1;
        if (!ok) bad++;
        sm_log("maya: G repetiu o último comando (%d -> %d objetos)%s", objects0, s->object_count, ok ? "" : "  NÃO REPETIU");
        app_undo(app);
        app_undo(app);
        // Save Incremental: a file of the test, twice
        snprintf(file0, sizeof file0, "%s", app->filepath);
        bool modified = app->modified;
        char dir[1024], first[TL_PATH_MAX], second[TL_PATH_MAX];
        bool saved = false;
        if (tl_config_dir(dir, sizeof dir)) {
            snprintf(app->filepath, sizeof app->filepath, "%s/smoke_incremental.tlend", dir);
            snprintf(first, sizeof first, "%s/smoke_incremental_001.tlend", dir);
            snprintf(second, sizeof second, "%s/smoke_incremental_002.tlend", dir);
            tl_remove_file(first);
            tl_remove_file(second);
            bool s1 = app_save_incremental(app) && strcmp(app->filepath, first) == 0;
            bool s2 = app_save_incremental(app) && strcmp(app->filepath, second) == 0;
            FILE* f1 = tl_fopen(first, "rb");
            FILE* f2 = tl_fopen(second, "rb");
            saved = s1 && s2 && f1 && f2;
            if (f1) fclose(f1);
            if (f2) fclose(f2);
            tl_remove_file(first);
            tl_remove_file(second);
        }
        if (!saved) bad++;
        sm_log("maya: Salvar incremental gravou _001 e _002%s", saved ? "" : "  NÃO GRAVOU");
        snprintf(app->filepath, sizeof app->filepath, "%s", file0);
        app->modified = modified;
        app_update_title(app);
        return true;
    }
    // MI5a: the menu bar and the header's menus come from the profile, and each item runs
    static int menu_obj;
    // MI49: "Where is it?": ten commands found in the menus and pointed at (the menu opens, the item is framed)
    static const struct {
        char kind;
        const char* data;
    } where[10] = { { 'a', "FILE_SAVE" },      { 'a', "UNDO" },         { 'a', "VIEW_FRONT" },   { 'a', "VIEW_SELECTED" },
                    { 'a', "RENDER_IMAGE" },   { 'a', "XRAY" },         { 'a', "AREA_MAXIMIZE" }, { 'i', "object|Aplicar|Todas as transformações" },
                    { 'i', "add_mesh|Cubo" },  { 'a', "PREFERENCES" } };
    static int where_at, where_hits, where_ok;
    if (step >= 111 && step < 111 + 20) {
        int k = (step - 111) / 2;
        if ((step - 111) % 2 == 0) { // open
            sm_back_to_object(app);
            sm_select_mesh(app);
            where_at = k;
            where_hits = ui_menu_locate_hits();
            char path[320] = "";
            bool found = ui_where_find(app, where[k].kind, where[k].data, path, sizeof path);
            bool opened = found && ui_where_open(app, where[k].kind, where[k].data);
            if (!opened) sm_log("maya: onde fica? %s: NÃO ACHOU", where[k].data);
            return true;
        }
        bool pointed = ui_menu_locate_hits() > where_hits; // drawn with the item framed
        if (pointed) where_ok++;
        else sm_log("maya: onde fica? %s (%s): NÃO APONTOU", where[where_at].data, ui_where_crumb());
        if (k == 9) {
            bool ok = where_ok == 10;
            if (!ok) bad++;
            sm_log("maya: onde fica? %d de 10 comandos achados e apontados (o último: %s)%s", where_ok, ui_where_crumb(), ok ? "" : "  ERRADO");
            ui_menu_locate(-1, NULL);
            ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, true); // closes the popup
            ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, false);
        }
        return true;
    }
    if (step == 131) return true;
    // MI10: the Shelf: the tabs of the profile, a button runs, the Custom tab takes a command and runs it
    static int shelf_objects, shelf_custom0;
    if (step == 104) {
        const struct Strip* shelf = ui_strips_find(STRIP_SHELF);
        int tabs = shelf ? ui_shelf_tab_count(shelf) : 0, items = 0, wrong = 0;
        for (int t = 0; t + 1 < tabs; t++) { // every button of every tab is something the program has
            const struct JsonValue* list = ui_shelf_tab_items(shelf, t);
            for (size_t k = 0; k < json_len(list); k++) {
                MenuItem it;
                if (!menus_item_read(json_at(list, k), &it)) wrong++;
                else if (it.kind != MENU_ITEM_SEPARATOR) items++;
            }
        }
        sm_back_to_object(app);
        sm_select_mesh(app);
        shelf_objects = s->object_count;
        shelf_custom0 = ui_shelf_custom_count(app);
        bool ran = shelf && ui_shelf_run(app, json_at(ui_shelf_tab_items(shelf, 0), 0)); // Poly Modeling > Cube
        ui_shelf_tab_pick(app, shelf, 5);
        bool tab = shelf && ui_shelf_tab_active(app, shelf) == 5 && strcmp(app->prefs.shelf_tab, "Animation") == 0;
        bool ok = ui_shelf_drawn() > 0 && tabs == 9 && strcmp(ui_shelf_tab_name(shelf, 8), "Custom") == 0 && items > 50 && wrong == 0 && ran && tab;
        if (!ok) bad++;
        sm_log("maya: Shelf desenhado: %d abas, %d botões, %d sem destino; troca de aba%s", tabs, items, wrong, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 105 || step == 106) return true;
    if (step == 107) {
        bool made = s->object_count == shelf_objects + 1;
        app_undo(app);
        // the Custom tab: what a drop from the F3 search does, then its button
        sm_select_mesh(app);
        bool added = ui_shelf_custom_add(app, 'a', "GROUP") && !ui_shelf_custom_add(app, 'a', "GROUP") && ui_shelf_custom_count(app) == shelf_custom0 + 1;
        shelf_objects = s->object_count;
        bool ran = ui_shelf_custom_run(app, shelf_custom0);
        if (!made || !added || !ran) bad++;
        sm_log("maya: o botão Cube do Shelf criou o cubo%s; a aba Custom recebeu um comando%s", made ? "" : " (NÃO)", added ? "" : " (NÃO)");
        return true;
    }
    if (step == 108 || step == 109) return true;
    if (step == 110) {
        bool grouped = s->object_count == shelf_objects + 1;
        bool removed = ui_shelf_custom_remove(app, shelf_custom0) && ui_shelf_custom_count(app) == shelf_custom0;
        if (!grouped || !removed) bad++;
        sm_log("maya: o botão da aba Custom rodou o comando (%d -> %d objetos)%s e saiu da aba%s", shelf_objects, s->object_count, grouped ? "" : "  NÃO RODOU",
               removed ? "" : " (NÃO)");
        app_undo(app);
        return true;
    }
    // MI9: the Status Line: every button does its thing
    if (step == 103) {
        int n = ui_status_line_buttons(), acted = 0, buttons = 0;
        SnapSettings snap0 = s->snap;
        unsigned mask0 = view3d_select_mask();
        for (int i = 0; i < n; i++) {
            int kind = ui_status_line_button_kind(i), value = ui_status_line_button_value(i);
            if (kind == 4) continue; // a gap
            buttons++;
            bool ok = false;
            if (kind == 0) { // a keymap action: it is asked for (and taken back here: New, Open, Save... would really run)
                app->inject_action = -1;
                ok = ui_status_line_press(app, i) && app->inject_action == value;
                app->inject_action = -1;
            } else if (kind == 1) { // a selection mask: the kind stops being selectable, and comes back
                bool before = view3d_type_selectable(value);
                ui_status_line_press(app, i);
                bool flipped = view3d_type_selectable(value) != before;
                ui_status_line_press(app, i);
                ok = flipped && view3d_type_selectable(value) == before;
            } else if (kind == 2) {
                bool before = s->snap.on;
                ui_status_line_press(app, i);
                ok = s->snap.on != before;
                ui_status_line_press(app, i);
            } else if (kind == 3) {
                uint8_t before = s->snap.elements;
                ui_status_line_press(app, i);
                ok = (s->snap.elements ^ before) == (uint8_t)value;
                ui_status_line_press(app, i);
            }
            if (ok) acted++;
        }
        bool restored = memcmp(&snap0, &s->snap, sizeof snap0) == 0 && view3d_select_mask() == mask0;
        bool ok = ui_status_line_drawn() > 0 && buttons >= 18 && acted == buttons && restored;
        if (!ok) bad++;
        sm_log("maya: Status Line desenhada; %d de %d botões agem%s", acted, buttons, ok ? "" : "  ERRADO");
        return true;
    }
    // MI17: the marking menus: a quick stroke runs the item of its direction; a stroke with a corner goes through a submenu
    static int mm_objects, mm_runs;
    if (step == 91) {
        sm_back_to_object(app);
        sm_select_mesh(app);
        mm_runs = ui_marking_menu_runs();
        const struct JsonValue* menu = ui_marking_menu_for(app, ImGuiMouseButton_Right, 0);
        static const float up[5][2] = { { 500, 400 }, { 500, 385 }, { 501, 370 }, { 500, 352 }, { 499, 335 } };
        bool ran = menu && ui_marking_menu_stroke(app, menu, up, 5); // N: Edge
        if (!ran) bad++;
        sm_log("maya: marking menu do objeto: traço para cima%s", ran ? "" : "  NÃO RODOU");
        return true;
    }
    if (step == 92 || step == 93) return true;
    if (step == 94) {
        bool ok = app->mode == MODE_EDIT && app->select_mode == SELECT_EDGE && ui_marking_menu_runs() == mm_runs + 1;
        if (!ok) bad++;
        sm_log("maya: o traço para cima entrou no modo de aresta%s", ok ? "" : "  NÃO ENTROU");
        sm_back_to_object(app);
        return true;
    }
    if (step == 95) {
        sm_select_mesh(app);
        mm_objects = s->object_count;
        const struct JsonValue* menu = ui_marking_menu_for(app, ImGuiMouseButton_Right, 0);
        static const float corner[9][2] = { { 500, 400 }, { 512, 388 }, { 524, 376 }, { 536, 364 }, { 548, 352 },
                                            { 548, 336 }, { 549, 320 }, { 548, 304 }, { 548, 288 } };
        bool ran = menu && ui_marking_menu_stroke(app, menu, corner, 9); // NE (Create) then N (Cube)
        if (!ran) bad++;
        return true;
    }
    if (step == 96 || step == 97) return true;
    if (step == 98) {
        bool ok = s->object_count == mm_objects + 1 && !ui_marking_menu_active();
        if (!ok) bad++;
        sm_log("maya: o traço com canto (Create, Cube) criou um cubo (%d -> %d objetos)%s", mm_objects, s->object_count, ok ? "" : "  NÃO CRIOU");
        app_undo(app);
        return true;
    }
    // the same with the mouse itself (events injected inside the program, none sent to the system): the right button
    // goes down over the view, the mouse goes left, the button goes up: W is Vertex
    if (step == 99) {
        sm_back_to_object(app);
        sm_select_mesh(app);
        mm_runs = ui_marking_menu_runs();
        float cx = v->x + v->w * 0.5f, cy = v->y + v->h * 0.5f;
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Right, true);
        ImGuiIO_AddMousePosEvent(io, cx - 30.0f, cy);
        ImGuiIO_AddMousePosEvent(io, cx - 70.0f, cy + 2.0f);
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Right, false);
        return true;
    }
    if (step == 100 || step == 101) return true;
    if (step == 102) {
        bool ok = app->mode == MODE_EDIT && app->select_mode == SELECT_VERTEX && ui_marking_menu_runs() == mm_runs + 1 && !ui_marking_menu_active();
        if (!ok) bad++;
        sm_log("maya: botão direito e traço para a esquerda com o mouse: modo de vértice%s", ok ? "" : "  NÃO ENTROU");
        sm_back_to_object(app);
        return true;
    }
    // MI26: Maya's keying: Key Selected by its action, Auto Key only on the animated channels
    static int key_obj, key_frame;
    if (step == 87) {
        sm_back_to_object(app);
        key_obj = sm_select_mesh(app);
        s->active = key_obj;
        key_frame = s->frame_current;
        s->frame_current = 91; // a frame without keys
        ui_channel_box_select((1u << CB_SX) | (1u << CB_SZ));
        ui_action_run(app, KM_KEY_SELECTED, ED_VIEW3D); // as its key or its menu item
        return true;
    }
    if (step == 88 || step == 89) return true;
    if (step == 90) {
        float frame = (float)s->frame_current;
        bool selected_only = cb_state_selected(s, CB_SX, frame) == CB_STATE_KEYED && cb_state_selected(s, CB_SZ, frame) == CB_STATE_KEYED &&
                             cb_state_selected(s, CB_SY, frame) != CB_STATE_KEYED;
        // Auto Key on another frame: the object changes in every channel, only the animated ones are keyed
        bool autokey = app->autokey;
        app->autokey = true;
        s->frame_current = 95;
        if (key_obj >= 0) {
            s->objects[key_obj].scale = v3(1.5f, 1.5f, 1.5f);
            s->objects[key_obj].rot.x += 0.3f;
            app_autokey(app, key_obj);
        }
        bool animated_only = app->autokey_profile_available && cb_state_selected(s, CB_SX, 95.0f) == CB_STATE_KEYED &&
                             cb_state_selected(s, CB_SY, 95.0f) != CB_STATE_KEYED && cb_state_selected(s, CB_RX, 95.0f) != CB_STATE_KEYED;
        app->autokey = autokey;
        if (!selected_only || !animated_only) bad++;
        sm_log("maya: Key Selected pôs key só nos canais escolhidos%s; Auto Key só nos canais animados%s", selected_only ? "" : " (NÃO)",
               animated_only ? "" : " (NÃO)");
        ui_channel_box_select(0);
        app_undo(app);
        s->frame_current = key_frame;
        app_set_frame(app, key_frame);
        return true;
    }
    // MI12: the Channel Box strip: a value for the selection, the virtual slider, the key on a channel, a new layer
    if (step == 86) {
        sm_back_to_object(app);
        int o = sm_select_mesh(app);
        s->active = o;
        int frame_before = s->frame_current;
        s->frame_current = 77; // a frame without the keys the Time Slider check left on this object
        float frame = (float)s->frame_current;
        float y0 = o >= 0 ? s->objects[o].loc.y : 0.0f;
        int set = ui_channel_box_set(app, CB_TX, 2.5f);
        ui_channel_box_select(1u << CB_TY);
        int slid = ui_channel_box_slide(app, 1.0f);
        int keyed = ui_channel_box_key(app);
        bool values = o >= 0 && s->objects[o].loc.x == 2.5f && fabsf(s->objects[o].loc.y - (y0 + 1.0f)) < 1e-5f;
        bool states = cb_state_selected(s, CB_TY, frame) == CB_STATE_KEYED && cb_state_selected(s, CB_TX, frame) != CB_STATE_KEYED;
        int layers0 = s->colls.count;
        int layer = ui_layer_editor_new(app);
        bool in_layer = layer > 0 && s->colls.count == layers0 + 1 && scene_coll_has(s, layer, o);
        bool ok = ui_channel_box_drawn() > 0 && set == 1 && slid == 1 && keyed == 1 && values && states && in_layer;
        if (!ok) bad++;
        sm_log("maya: Channel Box desenhado; valor para a seleção%s, slider virtual%s, key só no canal escolhido%s, camada nova com o objeto%s",
               set == 1 && values ? "" : " (NÃO)", slid == 1 ? "" : " (NÃO)", keyed == 1 && states ? "" : " (NÃO)", in_layer ? "" : " (NÃO)");
        ui_channel_box_select(0);
        for (int k = 0; k < 4; k++) app_undo(app);
        s->frame_current = frame_before;
        return true;
    }
    // MI16: a command typed in the command line runs; the history lists the commands
    static int cmd_objects, cmd_history0;
    if (step == 82) {
        sm_back_to_object(app);
        sm_select_mesh(app);
        cmd_objects = s->object_count;
        cmd_history0 = cmd_history_count();
        int unknown = ui_cmd_line_run(app, "xyzzy");
        bool said = strstr(ui_cmd_line_answer(), "xyzzy") != NULL;
        int pivot = cmd_line_resolve("Center Pivot", NULL);        // Maya's name of the action, only resolved here
        int group = ui_cmd_line_run(app, "group");                 // Maya's name of Agrupar objetos (and the id): runs
        bool ok = ui_cmd_line_drawn() > 0 && group == KM_GROUP && unknown == CMD_RESOLVE_NONE && said && pivot == KM_ORIGIN_CENTER;
        if (!ok) bad++;
        sm_log("maya: linha de comando desenhada; \"group\" e \"Center Pivot\" viram comandos, \"xyzzy\" não%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 83 || step == 84) return true;
    if (step == 85) {
        int n = cmd_history_count();
        bool listed = n >= cmd_history0 + 1 && strstr(cmd_history_line(n - 1), "] GROUP"); // "[comando]" in the interface's language
        bool ok = s->object_count == cmd_objects + 1 && listed;
        if (!ok) bad++;
        sm_log("maya: \"group\" rodou (%d -> %d objetos); o histórico lista os comandos (%d linhas)%s", cmd_objects, s->object_count, n, ok ? "" : "  ERRADO");
        app_undo(app);
        return true;
    }
    // MI15: the Time Slider and the Range Slider strips; the keys of an interval moved and scaled
    if (step == 81) {
        int o = sm_select_mesh(app);
        s->active = o;
        static const float at[3] = { 1.0f, 10.0f, 20.0f };
        for (int k = 0; o >= 0 && k < 3; k++) {
            s->objects[o].loc.x = (float)k;
            anim_key_object(s, o, at[k], KEY_LOC, 0, 0);
        }
        undo_push(app, N_("Inserir keyframe")); // the step the two undos below come back to
        bool drawn = ui_time_slider_drawn(0) > 0 && ui_time_slider_drawn(1) > 0;
        int picked = ui_time_slider_pick(app, 5.0f, 25.0f);
        bool moved = ui_time_slider_move(app, 3.0f);
        AnimFilter f = anim_filter_timeline(s);
        bool at13 = anim_keys_any_at(s, &f, 13.0f) && anim_keys_any_at(s, &f, 23.0f) && anim_keys_any_at(s, &f, 1.0f) && !anim_keys_any_at(s, &f, 10.0f);
        bool scaled = ui_time_slider_scale(app, false, 48.0f);
        bool at18 = anim_keys_any_at(s, &f, 18.0f) && anim_keys_any_at(s, &f, 38.0f) && !anim_keys_any_at(s, &f, 13.0f);
        float f0 = 0, f1 = 0;
        bool range = ui_time_slider_range(&f0, &f1) && f0 == 8.0f && f1 == 48.0f;
        bool ok = drawn && picked > 0 && moved && at13 && scaled && at18 && range;
        if (!ok) bad++;
        sm_log("maya: Time Slider e Range Slider desenhados%s; intervalo 5-25 movido 3 quadros%s e escalado até 48%s", drawn ? "" : " (NÃO)",
               moved && at13 ? "" : " (NÃO)", scaled && at18 && range ? "" : " (NÃO)");
        app_undo(app);
        app_undo(app);
        bool back = anim_keys_any_at(s, &f, 10.0f) && anim_keys_any_at(s, &f, 20.0f);
        if (!back) bad++;
        sm_log("maya: desfazer duas vezes devolve as keys a 10 e 20%s", back ? "" : "  NÃO DEVOLVEU");
        return true;
    }
    // MI14: the Outliner lists the objects without the collections' rows, the cameras first; a drag reparents
    if (step == 80) {
        int rows = 0, colls = 0, first = -1;
        ui_outliner_last_rows(&rows, &colls, &first);
        bool camera = first >= 0 && first < s->object_count && s->objects[first].type == OBJ_CAMERA;
        bool any_camera = false;
        for (int i = 0; i < s->object_count; i++) any_camera |= s->objects[i].type == OBJ_CAMERA;
        bool ok = app->outliner_flat && rows > 0 && colls == 0 && (camera || !any_camera);
        if (!ok) bad++;
        sm_log("maya: Outliner com %d objetos, %d linhas de coleção, primeira linha %s%s", rows, colls,
               first >= 0 && first < s->object_count ? s->objects[first].name : "-", ok ? "" : "  ERRADO");
        return true;
    }
    // MI11: the tools are in the Tool Box strip on the left, and in a mesh's Edit Mode the modeling tools too
    static int box_frames, box_tools;
    if (step == 76) {
        float bx = 0, bt = 0, bb = 0;
        int cols = 0;
        bool there = ui_strips_tool_box(app, &bx, &bt, &bb, &cols);
        bool left = there && bx < app->view.x && bb > bt && cols == 1; // left of the 3D view, out of it
        box_frames = ui_strips_tool_box_frames();
        box_tools = ui_toolbar_count("toolbar");
        int model_slots = 0; // the "Modelagem" group of Object Mode (edit_toolbar.h), when the tab shows it
        for (int k = 0; ui_object_model_tools_shown(app) && k < edit_toolbar_slot_count(); k++) model_slots += edit_toolbar_slot_object(k);
        bool ok = left && box_frames > 0 && box_tools == TOOL_COUNT + model_slots;
        if (!ok) bad++;
        sm_log("maya: Tool Box à esquerda da vista, %d ferramentas no Modo Objeto%s", box_tools, ok ? "" : "  ERRADO");
        sm_select_mesh(app);
        sm_key_tap(ImGuiKey_F9); // Edit Mode of the mesh
        return true;
    }
    if (step == 77 || step == 78) return true;
    if (step == 79) {
        int tools = ui_toolbar_count("toolbar");
        bool ok = app->mode == MODE_EDIT && tools > box_tools && ui_strips_tool_box_frames() > box_frames;
        if (!ok) bad++;
        sm_log("maya: no Modo Edição a Tool Box tem %d botões (as ferramentas de malha)%s", tools, ok ? "" : "  ERRADO");
        sm_back_to_object(app);
        return true;
    }
    if (step == 65) {
        int total = 0, broken = ui_menus_selftest(app, &total);
        bool drawn = ui_menus_drawn(0) > 0 && ui_menus_drawn(1) > 0;
        if (broken || total < 100 || !drawn) bad++;
        sm_log("maya: menus do perfil: barra e cabeçalho desenhados%s; %d itens, %d sem destino%s", drawn ? "" : " (NÃO)", total, broken,
               broken || total < 100 ? "  ERRADO" : "");
        // Edit > Group, as its click does
        sm_back_to_object(app);
        sm_select_mesh(app);
        objects0 = s->object_count;
        const struct JsonValue* item = ui_menus_find_item(app, "Edit", "GROUP");
        if (!item || !ui_menus_activate(app, item)) bad++;
        return true;
    }
    if (step == 66 || step == 67) return true;
    if (step == 68) {
        bool ok = s->object_count == objects0 + 1;
        if (!ok) bad++;
        sm_log("maya: Edit > Group pelo menu do perfil (%d -> %d objetos)%s", objects0, s->object_count, ok ? "" : "  NÃO RODOU");
        app_undo(app);
        // Modify > Freeze Transformations: an item of the Object menu, by its path
        menu_obj = sm_select_mesh(app);
        if (menu_obj >= 0) s->objects[menu_obj].scale = v3(2.0f, 2.0f, 2.0f);
        const struct JsonValue* item = ui_menus_find_item(app, "Modify", "object|Aplicar|Todas as transformações");
        if (!item || !ui_menus_activate(app, item)) bad++;
        return true;
    }
    if (step == 69 || step == 70) return true;
    if (step == 71) {
        bool ok = menu_obj >= 0 && fabsf(s->objects[menu_obj].scale.x - 1.0f) < 1e-5f;
        if (!ok) bad++;
        sm_log("maya: Modify > Freeze Transformations pelo caminho do item%s", ok ? "" : "  NÃO RODOU");
        if (ok) app_undo(app);
        else if (menu_obj >= 0) s->objects[menu_obj].scale = v3(1.0f, 1.0f, 1.0f);
        // the menu sets: the next one, and back
        int n = ui_menus_set_count(app);
        ui_menus_set_pick(app, 1);
        bool set_ok = n == 5 && ui_menus_set_active(app) == 1 && strcmp(app->prefs.menu_set, "Rigging") == 0;
        ui_menus_set_pick(app, 0);
        if (!set_ok || ui_menus_set_active(app) != 0) bad++;
        sm_log("maya: %d conjuntos de menus, a troca%s", n, set_ok ? "" : "  NÃO TROCOU");
        sm_key_tap(ImGuiKey_F5); // MI21: F2..F6 choose the set
        return true;
    }
    if (step == 72) return true;
    if (step == 73) {
        bool ok = ui_menus_set_active(app) == 3 && strcmp(app->prefs.menu_set, "FX") == 0;
        if (!ok) bad++;
        sm_log("maya: F5 escolheu o conjunto %s%s", app->prefs.menu_set, ok ? "" : "  (esperado FX)");
        sm_key_tap(ImGuiKey_F2);
        return true;
    }
    if (step == 74) return true;
    if (step == 75) {
        bool ok = ui_menus_set_active(app) == 0 && strcmp(app->prefs.menu_set, "Modeling") == 0;
        if (!ok) bad++;
        sm_log("maya: F2 voltou ao conjunto %s%s", app->prefs.menu_set, ok ? "" : "  (esperado Modeling)");
        return true;
    }
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    tl_remove_empty_dir("tlender_smoke_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_smoke_perfis/presets");
    tl_remove_empty_dir("tlender_smoke_perfis");
    interface_preset_set_user_root(NULL);
    app_prefs_apply(app, before);
    free(before);
    before = NULL;
    sm_log("maya: %s (%d coisa(s) fora do esperado)", bad ? "FALHOU" : "OK", bad);
    return false;
}

// TLENDER_SMOKE=tracking (a file with a clip opened, tlender_tests tracking-scene): the Motion Tracking tab, Tudo
// automático in the background while the timeline's needle moves every frame; the longest frame of the window while it
// runs (the program must stay free) and what came back.
static bool tracking_step(App* app, int step) {
    static double t_last, worst, t0;
    static int hold = -1;
    static int frames;
    double now = tl_time_seconds();
    if (step == 0) {
        app_set_workspace(app, WS_TRACKING);
        if (!app_clip_active(app)) {
            sm_log("tracking: nenhum clipe no arquivo");
            return false;
        }
        if (app_clip_active(app)->objects[0].cam_count > 0) { // a file already solved: only the view
            sm_log("tracking: o arquivo já tem a solução");
            hold = 0;
            return true;
        }
        app_track_everything(app);
        sm_log("tracking: Tudo automático começou (%s)", app_track_bg_running(app) ? "em segundo plano" : "não rodou");
        t_last = t0 = now, worst = 0, frames = 0;
        return app_track_bg_running(app);
    }
    if (now - t_last > worst) worst = now - t_last;
    t_last = now;
    frames++;
    if (hold >= 0) { // TLENDER_SMOKE_HOLD=<frames>: the Rendered view through the shot's camera stays (a screenshot)
        const char* e = getenv("TLENDER_SMOKE_HOLD");
        if (hold == 0) app_set_workspace(app, WS_LAYOUT); // the tab's view comes in on the next frames
        if (hold >= 10 && (!app->view.camera_view || app->view.shading != VP_RENDERED)) {
            app_view_camera(app);
            app->view.shading = VP_RENDERED;
            app_set_frame(app, app->scene.frame_start + 20);
        }
        if (hold == 20)
            sm_log("tracking: vista Renderizada pela câmera (%s), quadro %d", app->view.camera_view ? "sim" : "não",
                   app->scene.frame_current);
        return ++hold < (e ? atoi(e) : 0);
    }
    if (app_track_bg_running(app)) {
        app_set_frame(app, app->scene.frame_start + step % 30); // the user scrubs meanwhile
        float pr = 0;
        char detail[96] = "";
        if (step % 60 == 0 && app_track_bg_progress(&pr, detail, sizeof detail))
            sm_log("tracking: %.0f%% %s (quadro mais longo até aqui %.0f ms)", pr * 100.0f, detail, worst * 1000.0);
        return step < 100000;
    }
    int recon = -1, cam = -1;
    for (int i = 0; i < app->scene.object_count; i++) {
        if (strcmp(app->scene.objects[i].name, TR("Reconstrução")) == 0) recon = i;
        if (app->scene.objects[i].type == OBJ_CAMERA) cam = i;
    }
    const Mesh* rm = recon >= 0 ? object_eval_mesh(&app->scene, &app->scene.objects[recon]) : NULL;
    sm_log("tracking: pronto em %.1f s, %d quadros desenhados (%.0f por segundo), o mais longo %.0f ms; câmera %d, "
           "reconstrução %u faces; %s",
           now - t0, frames, frames / (now - t0 + 1e-9), worst * 1000.0, cam, rm ? rm->face_count : 0u, app->status);
    hold = 0;
    return true;
}

// One step of the phase; false when the phase has no more steps
static bool f1anim_step(App* app, int step); // below, with the phases added last
static bool f2model_step(App* app, int step);
static bool f2nla_step(App* app, int step);
static bool f1bake_step(App* app, int step);
static bool f2deform_step(App* app, int step);
static bool compalpha_step(App* app, int step);
static bool crypto_step(App* app, int step);
static bool compclip_step(App* app, int step);
static bool amregress_step(App* app, int step);
static bool f2pose_step(App* app, int step);
static bool playcache_step(App* app, int step);
static bool f2sim_step(App* app, int step);
static bool skinlayers_step(App* app, int step);
static bool poseinterp_step(App* app, int step);
static bool lipsync_step(App* app, int step);
static bool f2drag_step(App* app, int step);
static bool f2rigout_step(App* app, int step);
static bool f2picker_step(App* app, int step);
static bool f2modes_step(App* app, int step);
static bool shots_step(App* app, int step);
static bool takes_step(App* app, int step);
static bool episode_step(App* app, int step);
static bool refs_step(App* app, int step);
static bool f2simb_step(App* app, int step);
static bool text3d_step(App* app, int step);
static bool mi44_step(App* app, int step);
static bool f2check_step(App* app, int step);
static bool f2map_step(App* app, int step);
static bool f2retarget_step(App* app, int step);
static bool f2bvh_step(App* app, int step);
static bool f2skel_step(App* app, int step);
static bool f2motion_step(App* app, int step);
static bool f2lock_step(App* app, int step);
static bool f2trail_step(App* app, int step);
static bool mipivot_step(App* app, int step);
static bool mihist_step(App* app, int step);
static bool livecap_step(App* app, int step);
static bool vcam_step_smoke(App* app, int step);
static bool dofmsaa_step(App* app, int step); // app_smoke_dofmsaa.inl
static bool tdenoise_step(App* app, int step); // app_smoke_tdenoise.inl
static bool dragcheck_step(App* app, int step);
static bool textrun_step(App* app, int step);
static bool geonodes_step(App* app, int step);
static bool animprop_step(App* app, int step);
static bool anlayout_step(App* app, int step);
static bool uicols_step(App* app, int step); // app_smoke_uicols.inl
static bool matux_step(App* app, int step);  // app_smoke_matux.inl
static bool pathview_step(App* app, int step); // app_smoke_pathview.inl
static bool cenas_step(App* app, int step);    // app_smoke_cenas.inl
static bool mocap_step(App* app, int step);    // app_smoke_mocap.inl (MC1)
#ifdef __ANDROID__
static bool mocaptab_step(App* app, int step); // app_smoke_mocaptab.inl (MC11)
#endif
#ifdef __ANDROID__
static void mocaptab_draw_caption(App* app);     // its caption, drawn every frame (the steps run every few)
#endif
#ifndef __ANDROID__
static bool rgfit_step(App* app, int step);      // app_smoke_rgfit.inl (RG4: "Ajustar à imagem", the camera preview)
static bool rgboneco_step(App* app, int step);   // app_smoke_rgboneco.inl (the Mocap tab's "Boneco 3D")
static bool rgvideos_step(App* app, int step);   // app_smoke_rgvideos.inl (several videos: new person / another angle)
static bool rgchars_step(App* app, int step);    // app_smoke_rgchars.inl (RG 3: the retarget onto the user's characters)
static bool rgmocap_step(App* app, int step);    // app_smoke_rgmocap.inl (RG4: the Mocap tab on RGB MoCap's engine)
static bool rgretarget_step(App* app, int step); // app_smoke_rgretarget.inl (RG7: the Retarget window)
static bool bonesimdef_step(App* app, int step); // app_smoke_bonesimdef.inl (the bone physics on the mesh while playing)
static bool bonesel_step(App* app, int step); // app_smoke_bonesel.inl (a user scene: the selected bones, the wires, the fur)
static bool rgmodular_step(App* app, int step);  // app_smoke_rgmodular.inl (the modular face: a face panel, own expressions)
static bool rgnovo_step(App* app, int step);     // app_smoke_rgnovo.inl (File > New: the saved interface, the Mocap tab empty)
static bool rgrosto_step(App* app, int step);    // app_smoke_rgrosto.inl (onda RG 3: the face and the profiles of the Retarget window)
static bool rgrig_step(App* app, int step);      // app_smoke_rgrig.inl ("Configurar rig": per limb FK / IK, saved in the profile)
static bool rgpeople_step(App* app, int step);   // app_smoke_rgpeople.inl (RG4: Find person, several people)
static bool rggirar_step(App* app, int step);
static bool rgclique_step(App* app, int step);
static bool rgprevia_step(App* app, int step);  // app_smoke_rgprevia.inl (the Mocap tab: the video in real time)  // app_smoke_rgclique.inl (the Mocap tab: right after each click)   // app_smoke_rggirar.inl (the Mocap tab: turning the video, the progress bar)
static bool rgmocap4_step(App* app, int step);   // app_smoke_rgmocap4.inl (RG4: contacts, face, export of the Mocap tab)
#endif
static bool texlive_step(App* app, int step); // app_smoke_texlive.inl
static bool texgpu_step(App* app, int step); // app_smoke_texgpu.inl
static bool mrcorte_step(App* app, int step); // app_smoke_mrcorte.inl
static bool mrchanfro_step(App* app, int step); // app_smoke_mrchanfro.inl
static bool anespacos_step(App* app, int step); // app_smoke_anespacos.inl
static bool anvisual_step(App* app, int step); // app_smoke_anvisual.inl
static bool f4rasset_step(App* app, int step);
static bool f2rigsys_step(App* app, int step);
static bool geop2_step(App* app, int step);
static bool geom2d_step(App* app, int step);
static bool geom2e_step(App* app, int step);
static bool f4arq_step(App* app, int step);
static bool i40_step(App* app, int step);
static bool scrub_step(App* app, int step); // app_smoke_scrub.inl
static bool camcut_step(App* app, int step); // app_smoke_camcut.inl
static bool camxf_step(App* app, int step);  // app_smoke_camxf.inl
static bool graphxy_step(App* app, int step); // app_smoke_graphxy.inl
static bool camzoom_step(App* app, int step); // app_smoke_camzoom.inl
static bool playsync_step(App* app, int step); // app_smoke_playsync.inl
static void playsync_frame(void);
static bool pbrt_step(App* app, int step); // app_smoke_pbrt.inl
static bool mrb_step(App* app, int step);    // app_smoke_mrb.inl
static bool camcutblend_step(App* app, int step); // app_smoke_camcutb.inl
void camcutblend_drawn(App* app);
static bool i38_step(App* app, int step);
static bool i44_step(App* app, int step);
static bool i43_step(App* app, int step);
static bool i31_step(App* app, int step);
static bool i30_step(App* app, int step);
static bool i27_step(App* app, int step);
static bool i26_step(App* app, int step);
static bool f2simc_step(App* app, int step);
static bool maya2_step(App* app, int step);
static bool f4usd_step(App* app, int step);
static bool f4pbr_step(App* app, int step);
static bool f4m6c_step(App* app, int step);
static bool f4s41_step(App* app, int step);
static bool f4s40_step(App* app, int step);
static bool f4s12_step(App* app, int step);
static bool f4i33_step(App* app, int step);
static bool f4i34_step(App* app, int step);

#include "app_smoke_manual.inl" // TLENDER_SMOKE=manualshots, examples (F5)

static bool sm_step(App* app, int phase, int step) {
    Scene* s = &app->scene;
    switch (phase) {
    case SP_TABS:
        if (step >= WS_COUNT) {
            app_set_workspace(app, WS_LAYOUT);
            return false;
        }
        sm_log("aba %d", step);
        app_set_workspace(app, step);
        return true;
    case SP_EDITORS: {
        Screen* sc = app_screen(app);
        int area = -1;
        for (int i = 0; i < SCREEN_MAX_NODES && area < 0; i++)
            if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_TIMELINE) area = i;
        for (int i = 0; i < SCREEN_MAX_NODES && area < 0; i++)
            if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor != ED_VIEW3D) area = i;
        if (area < 0 || step > ED_COUNT) return false;
        int e = step < ED_COUNT ? step : ED_TIMELINE;
        sm_log("editor %d (%s) na área %d", e, editor_type_code(e), area);
        sc->n[area].editor = e;
        return step < ED_COUNT;
    }
    case SP_ADD: {
        // primitives, then curves, lights, camera, empty, armature, meta-rigs, hair presets; each one undone
        int k = step;
        sm_back_to_object(app);
        int before = s->object_count;
        if (k < PRIM_COUNT) sm_log("primitiva %d", k), app_add_primitive(app, (PrimitiveType)k);
        else if ((k -= PRIM_COUNT) < CURVE_PRIM_COUNT) sm_log("curva %d", k), app_add_curve(app, k);
        else if ((k -= CURVE_PRIM_COUNT) < 4) sm_log("luz %d", k), app_add_light(app, k);
        else if ((k -= 4) == 0) sm_log("câmera"), app_add_camera(app);
        else if (k == 1) sm_log("empty"), app_add_empty(app);
        else if (k == 2) sm_log("armature"), app_add_armature(app);
        else if ((k -= 3) < METARIG_COUNT) sm_log("meta-rig %d", k), app_add_metarig(app, k);
        else if ((k -= METARIG_COUNT) < HAIR_PRESET_COUNT) {
            sm_log("hair %d", k);
            if (sm_select_mesh(app) >= 0) app_add_hair(app, k);
        } else {
            return false;
        }
        sm_play(app, 3);
        app_set_frame(app, 1);
        (void)before;
        return true;
    }
    case SP_SIMS: {
        if (step >= app_sim_preset_count()) return false;
        const SimPreset* p = app_sim_preset_at(step);
        sm_back_to_object(app);
        sm_log("predefinição %s > %s", p->category, p->name);
        app_set_frame(app, 1);
        if (p->quick) sm_select_mesh(app);
        p->apply(app, p);
        sm_play(app, 4);
        return true;
    }
    case SP_MODS: {
        if (step >= MOD_TYPE_COUNT) return false;
        sm_back_to_object(app);
        int o = sm_select_mesh(app);
        if (o < 0) return false;
        const ModifierTypeInfo* mi = modifier_type_info(step);
        sm_log("modificador %d (%s)", step, mi ? mi->id : "?");
        ui_modifier_add(app, step);
        sm_play(app, 2);
        app_set_frame(app, 1);
        return true;
    }
    case SP_MODES: {
        // every object type: select one of each in turn and every mode it allows
        int obj = step / MODE_COUNT, mode = step % MODE_COUNT;
        if (obj >= s->object_count) {
            sm_back_to_object(app);
            return false;
        }
        if (mode == 0) {
            sm_back_to_object(app);
            app_set_object_selection(app, obj, false);
        }
        if (mode != MODE_OBJECT && app_mode_allowed(app, mode)) {
            sm_log("objeto %s, modo %d", s->objects[obj].name, mode);
            app_set_mode(app, mode);
        }
        return true;
    }
    case SP_SHADING:
        if (step >= VP_COUNT * 3) {
            app->view.shading = VP_SOLID;
            s->render.engine = 0;
            return false;
        }
        app->view.shading = VP_HEADER_ORDER[step % VP_COUNT];
        s->render.engine = step / VP_COUNT;
        sm_log("sombreamento %d, motor %d", app->view.shading, s->render.engine);
        return true;
    case SP_RENDER:
        if (step >= 3) {
            s->render.engine = 0;
            return false;
        }
        s->render.engine = step;
        s->render.res_percent = 25;
        s->render.samples = 4;
        s->render.rt.final_frames = 4;
        sm_log("F12 motor %d", step);
        app_render_start(app);
        return true;
    case SP_DELETE: {
        if (step >= s->object_count || step >= 64) return false;
        sm_back_to_object(app);
        sm_log("apagar %s", s->objects[step].name);
        app_set_object_selection(app, step, false);
        app_delete_selected(app);
        sm_play(app, 2);
        app_undo(app);
        return true;
    }
    case SP_OPS: return ops_step(app);
    case SP_FUZZ: return fuzz_frame(app);
    case SP_JOBS: return jobs_step(app, step);
    case SP_TRACKING: return tracking_step(app, step);
    case SP_PROFILES: return profiles_step(app, step);
    case SP_MAYA: return maya_step(app, step);
    case SP_SETUP: return setup_step(app, step);
    case SP_OPERATORS: return operators_step(app, step);
    case SP_HISTORY: return history_step(app, step);
    case SP_PREWARM: return prewarm_step(app, step);
    case SP_DLSSF12: return dlssf12_step(app, step);
    case SP_F1ANIM: return f1anim_step(app, step);
    case SP_F2MODEL: return f2model_step(app, step);
    case SP_F2NLA: return f2nla_step(app, step);
    case SP_F1BAKE: return f1bake_step(app, step);
    case SP_F2DEFORM: return f2deform_step(app, step);
    case SP_COMPALPHA: return compalpha_step(app, step);
    case SP_CRYPTO: return crypto_step(app, step);
    case SP_COMPCLIP: return compclip_step(app, step);
    case SP_AMREGRESS: return amregress_step(app, step);
    case SP_F2POSE: return f2pose_step(app, step);
    case SP_PLAYCACHE: return playcache_step(app, step);
    case SP_F2SIM: return f2sim_step(app, step);
    case SP_SKINLAYERS: return skinlayers_step(app, step);
    case SP_POSEINTERP: return poseinterp_step(app, step);
    case SP_LIPSYNC: return lipsync_step(app, step);
    case SP_F2DRAG: return f2drag_step(app, step);
    case SP_F2RIGOUT: return f2rigout_step(app, step);
    case SP_F2PICKER: return f2picker_step(app, step);
    case SP_F2MODES: return f2modes_step(app, step);
    case SP_SHOTS: return shots_step(app, step);
    case SP_TAKES: return takes_step(app, step);
    case SP_EPISODE: return episode_step(app, step);
    case SP_REFS: return refs_step(app, step);
    case SP_F2SIMB: return f2simb_step(app, step);
    case SP_TEXT3D: return text3d_step(app, step);
    case SP_MI44: return mi44_step(app, step);
    case SP_F2CHECK: return f2check_step(app, step);
    case SP_F2MAP: return f2map_step(app, step);
    case SP_F2RETARGET: return f2retarget_step(app, step);
    case SP_F2BVH: return f2bvh_step(app, step);
    case SP_F2SKEL: return f2skel_step(app, step);
    case SP_F2MOTION: return f2motion_step(app, step);
    case SP_F2LOCK: return f2lock_step(app, step);
    case SP_F2TRAIL: return f2trail_step(app, step);
    case SP_MIPIVOT: return mipivot_step(app, step);
    case SP_MIHIST: return mihist_step(app, step);
    case SP_LIVECAP: return livecap_step(app, step);
    case SP_DRAGCHECK: return dragcheck_step(app, step);
    case SP_TEXTRUN: return textrun_step(app, step);
    case SP_GEONODES: return geonodes_step(app, step);
    case SP_ANIMPROP: return animprop_step(app, step);
    case SP_ANLAYOUT: return anlayout_step(app, step);
    case SP_UICOLS: return uicols_step(app, step);
    case SP_MATUX: return matux_step(app, step);
    case SP_PATHVIEW: return pathview_step(app, step);
    case SP_CENAS: return cenas_step(app, step);
#ifdef __ANDROID__
    case SP_MOCAP: return mocap_step(app, step);
    case SP_MOCAPTAB: return mocaptab_step(app, step);
#else
    case SP_MOCAP: // RG8: the old six-step tab and its windows are only on the phone
    case SP_MOCAPTAB: sm_log("%s: só no Android (a aba antiga saiu do PC no RG8): OK", PHASE_NAMES[g_sm.phase]); return false;
#endif
#ifndef __ANDROID__
    case SP_RGMOCAP: return rgmocap_step(app, step);
    case SP_RGRETARGET: return rgretarget_step(app, step);
    case SP_RGPEOPLE: return rgpeople_step(app, step);
    case SP_RGMOCAP4: return rgmocap4_step(app, step);
    case SP_RGFIT: return rgfit_step(app, step);
    case SP_RGBONECO: return rgboneco_step(app, step);
    case SP_RGGIRAR: return rggirar_step(app, step);
    case SP_RGCLIQUE: return rgclique_step(app, step);
    case SP_RGPREVIA: return rgprevia_step(app, step);
    case SP_RGVIDEOS: return rgvideos_step(app, step);
    case SP_RGCHARS: return rgchars_step(app, step);
    case SP_RGROSTO: return rgrosto_step(app, step);
    case SP_RGNOVO: return rgnovo_step(app, step);
    case SP_BONESIMDEF: return bonesimdef_step(app, step);
    case SP_BONESEL: return bonesel_step(app, step);
    case SP_MANUALSHOTS: return manualshots_step(app, step);
    case SP_EXAMPLES: return examples_step(app, step);
    case SP_RGMODULAR: return rgmodular_step(app, step);
    case SP_RGRIG: return rgrig_step(app, step);
    case SP_CAMXF: return camxf_step(app, step);
    case SP_GRAPHXY: return graphxy_step(app, step);
    case SP_CAMZOOM: return camzoom_step(app, step);
    case SP_PLAYSYNC: return playsync_step(app, step);
    case SP_PBRT: return pbrt_step(app, step);
#endif
    case SP_VCAM: return vcam_step_smoke(app, step); // the PC and the phone
    case SP_DOFMSAA: return dofmsaa_step(app, step); // the view's depth of field with MSAA
    case SP_TDENOISE: return tdenoise_step(app, step); // Ctrl+F12's temporal denoise, both kinds of engine
    case SP_TEXLIVE: return texlive_step(app, step);
    case SP_TEXGPU: return texgpu_step(app, step);
    case SP_MRCORTE: return mrcorte_step(app, step);
    case SP_MRCHANFRO: return mrchanfro_step(app, step);
    case SP_ANESPACOS: return anespacos_step(app, step);
    case SP_ANVISUAL: return anvisual_step(app, step);
    case SP_F4RASSET: return f4rasset_step(app, step);
    case SP_F2RIGSYS: return f2rigsys_step(app, step);
    case SP_GEOP2: return geop2_step(app, step);
    case SP_GEOM2D: return geom2d_step(app, step);
    case SP_GEOM2E: return geom2e_step(app, step);
    case SP_F4ARQ: return f4arq_step(app, step);
    case SP_I40: return i40_step(app, step);
    case SP_SCRUB: return scrub_step(app, step);
    case SP_CAMCUT: return camcut_step(app, step);
    case SP_MRB: return mrb_step(app, step);
    case SP_CAMCUTB: return camcutblend_step(app, step);
    case SP_I38: return i38_step(app, step);
    case SP_I44: return i44_step(app, step);
    case SP_I43: return i43_step(app, step);
    case SP_I31: return i31_step(app, step);
    case SP_I30: return i30_step(app, step);
    case SP_I27: return i27_step(app, step);
    case SP_I26: return i26_step(app, step);
    case SP_F2SIMC: return f2simc_step(app, step);
    case SP_MAYA2: return maya2_step(app, step);
    case SP_F4USD: return f4usd_step(app, step);
    case SP_F4PBR: return f4pbr_step(app, step);
    case SP_F4M6C: return f4m6c_step(app, step);
    case SP_F4S41: return f4s41_step(app, step);
    case SP_F4S40: return f4s40_step(app, step);
    case SP_F4S12: return f4s12_step(app, step);
    case SP_F4I33: return f4i33_step(app, step);
    case SP_F4I34: return f4i34_step(app, step);
    case SP_PLAY: // the file's timeline played in each shading (the rain with an animated character: tlender-reports issue 6)
        if (step >= 2 * VP_COUNT) {
            if (app->playing) app_toggle_play(app);
            app->view.shading = VP_SOLID;
            return false;
        }
        if (step % 2 == 0) {
            app->view.shading = VP_HEADER_ORDER[(step / 2) % VP_COUNT];
            if (!app->playing) app_toggle_play(app);
            sm_log("tocando, sombreamento %d, quadro %d", app->view.shading, s->frame_current);
        } else {
            sm_log("tocou até o quadro %d", s->frame_current);
        }
        return true;
    case SP_UNDO:
        if (step >= 80) return false;
        sm_log(step < 40 ? "desfazer" : "refazer");
        if (step < 40) app_undo(app);
        else app_redo(app);
        return true;
    }
    return false;
}

// TLENDER_SMOKE=f1anim (plan item I10): the mesh ghosts and the editable motion path in the running program, by the
// functions the mouse calls (no system input). A cube with location keys at frames 1, 11 and 21: the onion skin draws
// its mesh ghosts; the keyed point of frame 11 is picked on the screen, dragged 60 px right and 40 px up and released
// (the key changes, the point lands under the mouse, one undo step); undo brings the key back, redo changes it again;
// a drag cancelled leaves the key and makes no step. The last line says "f1anim: OK" or "f1anim: FALHOU".
// TLENDER_SMOKE_HOLD=<frames> keeps the ghosts and the path on screen that long before the drag (for a screenshot).
static float f1anim_key(App* app, int obj, float frame) {
    const Action* act = anim_object_action(&app->scene, obj, 0, false);
    const FCurve* c = act ? action_find_curve_c(act, "", CH_LOC_X, NULL) : NULL;
    int k = c ? fcurve_find_key(c, frame) : -1;
    return k >= 0 ? c->keys[k].value : -9999.0f;
}

static bool f1anim_point(App* app, int obj, int frame, float* sx, float* sy) {
    int np = 0;
    const MotionPath* paths = app_motion_paths(app, &np);
    for (int p = 0; p < np; p++) {
        if (paths[p].object != obj || paths[p].bone >= 0) continue;
        int i = frame - paths[p].first;
        return i >= 0 && i < paths[p].count && view3d_project(&app->view, paths[p].pts[i], sx, sy);
    }
    return false;
}

static bool f1anim_step(App* app, int step) {
    static int bad, base_pos, obj;
    static float key0, key1, first0, last0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=cube name=F1Anim", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        for (int f = 1; f <= 21; f += 10) {
            s->objects[obj].loc = v3((float)(f - 11) * 0.4f, 0, 0);
            anim_key_object(s, obj, (float)f, KEY_LOC, 0, 0);
        }
        app_set_frame(app, 6);
        app_anim_changed(app);
        undo_push(app, "f1anim: cubo com keys");
        app->paths_on = app->paths_edit = true;
        app->onion_on = app->onion_mesh = true;
        key0 = f1anim_key(app, obj, 11.0f);
        first0 = f1anim_key(app, obj, 1.0f);
        last0 = f1anim_key(app, obj, 21.0f);
        bool ok = !strcmp(s->objects[obj].name, "F1Anim") && key0 == 0.0f && first0 < -3.9f && last0 > 3.9f;
        if (!ok) bad++;
        sm_log("f1anim: cubo com keys nos quadros 1, 11 e 21; fantasma da malha e caminhos editáveis ligados%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) { // the overlays were drawn for a few frames
        static int hold = -1; // TLENDER_SMOKE_HOLD=<frames>: the ghosts and the path stay on screen first (a screenshot)
        if (hold < 0) {
            const char* e = getenv("TLENDER_SMOKE_HOLD");
            hold = e ? atoi(e) / 9 : 0;
        }
        if (hold > 0) {
            if (hold % 200 == 0) {
                int np = 0;
                float sx = -1, sy = -1;
                app_motion_paths(app, &np);
                bool on = f1anim_point(app, obj, 11, &sx, &sy);
                sm_log("f1anim: na espera: selecionado %d, ativo %d (objeto %d), caminhos %d, ponto do quadro 11 na tela %d (%.0f, %.0f), "
                       "pontos de caminho desenhados %d",
                       s->objects[obj].selected, s->active, obj, np, on, sx, sy, ui_motion_path_points_drawn());
            }
            hold--;
            g_sm.step--; // this step again after the wait
            return true;
        }
        // During a long wait the window is on the user's screen: a click of theirs in the view changes the selection
        // (seen with TLENDER_SMOKE_HOLD). The cube is selected again and the overlays drawn once more, at most 3 times.
        static int reselected;
        if (!s->objects[obj].selected && reselected < 3) {
            reselected++;
            app_set_object_selection(app, obj, false);
            sm_log("f1anim: a seleção mudou durante a espera; cubo selecionado de novo");
            g_sm.step--;
            return true;
        }
        int ghosts = 0, tris = 0;
        ui_mesh_ghost_stats(&ghosts, &tris);
        int path_pts = ui_motion_path_points_drawn();
        bool ok = ghosts == app->onion_before + app->onion_after && tris > 0 && path_pts > 0;
        if (!ok) bad++;
        sm_log("f1anim: desenhados na viewport: %d fantasmas da malha (%d triângulos) e %d pontos do caminho%s", ghosts, tris, path_pts,
               ok ? "" : "  ERRADO");
        float mx = 0, my = 0, nx = 0, ny = 0;
        int po = -1, pb = -1, pf = 0, pos0 = app->undo_pos;
        bool on_screen = f1anim_point(app, obj, 11, &mx, &my);
        bool picked = on_screen && app_trail_pick(app, mx, my, &po, &pb, &pf) && po == obj && pb < 0 && pf == 11;
        bool began = picked && app_trail_drag_begin(app, mx, my) && app_trail_dragging(app);
        app_trail_drag_update(app, mx + 30.0f, my - 20.0f);
        app_trail_drag_update(app, mx + 60.0f, my - 40.0f);
        app_trail_drag_end(app, true);
        key1 = f1anim_key(app, obj, 11.0f);
        bool landed = f1anim_point(app, obj, 11, &nx, &ny);
        float err = landed ? hypotf(nx - (mx + 60.0f), ny - (my - 40.0f)) : -1.0f;
        ok = began && key1 != key0 && landed && err < 1.5f && app->undo_pos == pos0 + 1 && !app_trail_dragging(app) &&
             f1anim_key(app, obj, 1.0f) == first0 && f1anim_key(app, obj, 21.0f) == last0;
        if (!ok) bad++;
        sm_log("f1anim: arrastar o ponto do quadro 11: key X de %g para %g, ponto a %.2f px do mouse, %d passo de desfazer%s", key0, key1,
               err, app->undo_pos - pos0, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        app_undo(app);
        float undone = f1anim_key(app, obj, 11.0f);
        app_redo(app);
        float redone = f1anim_key(app, obj, 11.0f);
        app_undo(app);
        bool ok = undone == key0 && redone == key1 && f1anim_key(app, obj, 11.0f) == key0;
        if (!ok) bad++;
        sm_log("f1anim: desfazer volta a key (%g), refazer traz de novo (%g)%s", undone, redone, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) { // a few frames later (the paths were recomputed): a cancelled drag
        float mx = 0, my = 0;
        int pos0 = app->undo_pos;
        bool began = f1anim_point(app, obj, 11, &mx, &my) && app_trail_drag_begin(app, mx, my);
        app_trail_drag_update(app, mx - 50.0f, my + 35.0f);
        float during = f1anim_key(app, obj, 11.0f);
        app_trail_drag_end(app, false);
        bool ok = began && during != key0 && f1anim_key(app, obj, 11.0f) == key0 && app->undo_pos == pos0;
        if (!ok) bad++;
        sm_log("f1anim: arraste cancelado: a key foi a %g e voltou a %g, sem passo de desfazer%s", during, f1anim_key(app, obj, 11.0f),
               ok ? "" : "  ERRADO");
        return true;
    }
    app->paths_on = app->paths_edit = false;
    app->onion_on = app->onion_mesh = false;
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f1anim: FALHOU (%d coisa(s) fora do esperado)" : "f1anim: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2model (plan items M7b, M7c, M7d): the modelling block of phase F2 in the running program, by the
// functions the panels and menus call (no system input). The last line says "f2model: OK" or "f2model: FALHOU".
static uint32_t f2_eval_faces(App* app, int obj) {
    const Mesh* e = object_eval_mesh(&app->scene, &app->scene.objects[obj]);
    return e ? e->face_count : 0;
}

static float f2_eval_moved(App* app, int obj) { // how far the evaluated mesh is from the mesh itself
    const Object* o = &app->scene.objects[obj];
    const Mesh* e = object_eval_mesh(&app->scene, o);
    const Mesh* m = &app->scene.meshes[o->mesh];
    if (!e || e->vert_count != m->vert_count) return -1.0f;
    float d = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) d = fmaxf(d, v3_len(v3_sub(e->co[v], m->co[v])));
    return d;
}

static bool f2model_step(App* app, int step) {
    static int bad, base_pos, obj, cube, lat, seen0, seen1;
    static uint32_t base_faces;
    Scene* s = &app->scene;
    switch (step) {
    case 0: {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=sphere name=F2Sphere", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        app_evaluate(app);
        base_faces = f2_eval_faces(app, obj);
        sm_log("f2model: esfera com %u faces", base_faces);
        return true;
    }
    case 1: { // Decimate from the panel's function, one undo step, undone and redone
        int mi = app_mod_add(app, MOD_DECIMATE);
        if (mi >= 0) s->mods.items[mi].decimate.ratio = 0.3f;
        mods_touch(s);
        app_evaluate(app);
        undo_push(app, "f2model: Decimate 0,3");
        uint32_t f = f2_eval_faces(app, obj);
        app_undo(app);
        app_undo(app);
        app_evaluate(app);
        uint32_t undone = f2_eval_faces(app, obj);
        app_redo(app);
        app_redo(app);
        app_evaluate(app);
        uint32_t redone = f2_eval_faces(app, obj);
        bool ok = mi >= 0 && f > 0 && f < base_faces * 6 / 10 && undone == base_faces && redone == f;
        if (!ok) bad++;
        sm_log("f2model: Decimate 0,3: %u faces; desfazer %u, refazer %u%s", f, undone, redone, ok ? "" : "  ERRADO");
        return true;
    }
    case 2: { // Remesh in its three modes on top of the stack's result
        int di = mods_find(s, obj, MOD_DECIMATE);
        if (di >= 0) mods_remove(s, di);
        int mi = app_mod_add(app, MOD_REMESH);
        static const uint8_t modes[3] = { REMESH_VOXEL, REMESH_BLOCKS, REMESH_SMOOTH };
        uint32_t f[3] = { 0, 0, 0 };
        bool quads = mi >= 0;
        for (int k = 0; k < 3 && mi >= 0; k++) {
            s->mods.items[mi].remesh.mode = modes[k];
            mods_touch(s);
            app_evaluate(app);
            const Mesh* e = object_eval_mesh(s, &s->objects[obj]);
            f[k] = e ? e->face_count : 0;
            for (uint32_t i = 0; e && i < e->face_count; i++) quads = quads && e->face_size[i] == 4;
        }
        undo_push(app, "f2model: Remesh");
        bool ok = quads && f[0] > 500 && f[1] > 50 && f[2] > 50;
        if (!ok) bad++;
        sm_log("f2model: Remesh voxel %u, blocos %u, suave %u faces, só quads%s", f[0], f[1], f[2], ok ? "" : "  ERRADO");
        return true;
    }
    case 3: { // Shrinkwrap onto a cube
        int ri = mods_find(s, obj, MOD_REMESH);
        if (ri >= 0) mods_remove(s, ri);
        ui_op_run(app, "object.add type=cube name=F2Cube", 'm');
        cube = s->object_count - 1;
        s->objects[cube].scale = v3(0.4f, 0.4f, 0.4f);
        scene_update_world(s);
        app_set_object_selection(app, obj, false);
        int mi = app_mod_add(app, MOD_SHRINKWRAP);
        if (mi >= 0) s->mods.items[mi].shrinkwrap.target = cube;
        mods_touch(s);
        app_evaluate(app);
        undo_push(app, "f2model: Shrinkwrap");
        const Mesh* e = object_eval_mesh(s, &s->objects[obj]);
        float out = 0.0f;
        for (uint32_t v = 0; e && v < e->vert_count; v++) out = fmaxf(out, fmaxf(fabsf(e->co[v].x), fmaxf(fabsf(e->co[v].y), fabsf(e->co[v].z))));
        bool ok = mi >= 0 && fabsf(out - 0.4f) < 1e-3f;
        if (!ok) bad++;
        sm_log("f2model: Shrinkwrap no cubo: maior coordenada %.4f (cubo 0,4)%s", out, ok ? "" : "  ERRADO");
        return true;
    }
    case 4: { // Lattice: the Add menu's object, a cage point moved, On Cage in Edit Mode
        int si = mods_find(s, obj, MOD_SHRINKWRAP);
        if (si >= 0) mods_remove(s, si);
        app_add_lattice(app);
        lat = s->object_count - 1;
        s->objects[lat].loc = s->objects[obj].loc;
        s->objects[lat].scale = v3(2.5f, 2.5f, 2.5f);
        scene_update_world(s);
        app_set_object_selection(app, obj, false);
        int mi = app_mod_add(app, MOD_LATTICE);
        if (mi >= 0) s->mods.items[mi].lattice.object = lat;
        mods_touch(s);
        app_evaluate(app);
        float rest = f2_eval_moved(app, obj);
        Mesh* lm = &s->meshes[s->objects[lat].mesh];
        if (lm->vert_count == 8) lm->co[7] = v3_add(lm->co[7], v3(0.4f, 0.0f, 0.3f));
        mesh_update_positions(lm);
        app_evaluate(app);
        undo_push(app, "f2model: Lattice");
        float moved = f2_eval_moved(app, obj);
        if (mi >= 0) s->mods.items[mi].flags |= MODF_CAGE | MODF_EDITMODE;
        mods_touch(s);
        app_toggle_edit_mode(app);
        app_evaluate(app);
        const Mesh* m = &s->meshes[s->objects[obj].mesh];
        bool cage = app->mode == MODE_EDIT && m->cage_co && m->cage_count == m->vert_count;
        float cage_moved = 0.0f;
        for (uint32_t v = 0; cage && v < m->vert_count; v++) cage_moved = fmaxf(cage_moved, v3_len(v3_sub(m->cage_co[v], m->co[v])));
        bool ok = mi >= 0 && object_is_lattice(&s->objects[lat]) && rest == 0.0f && moved > 0.2f && cage && cage_moved > 0.2f;
        if (!ok) bad++;
        sm_log("f2model: Lattice: em repouso %.3f, com um ponto movido %.3f; On Cage no Modo Edição %d (gaiola a %.3f da malha)%s", rest,
               moved, cage, cage_moved, ok ? "" : "  ERRADO");
        return true;
    }
    case 5: { // M7c: Weight Paint, the header's Weights menu and its operations on the sphere
        sm_back_to_object(app);
        int li = mods_find(s, obj, MOD_LATTICE);
        if (li >= 0) mods_remove(s, li);
        app_set_object_selection(app, obj, false);
        Mesh* m = &s->meshes[s->objects[obj].mesh];
        int g = mesh_vgroup_add(m, "f2.L");
        for (uint32_t v = 0; g >= 0 && v < m->vert_count; v++) mesh_set_weight(m, g, v, clampf(m->co[v].x, 0.0f, 1.0f) * 0.5f);
        mesh_weights_changed(m);
        undo_push(app, "f2model: grupo f2.L");
        seen0 = ui_mode_menus_seen(0);
        app_set_mode(app, MODE_WEIGHT_PAINT);
        sm_log("f2model: Pintura de pesos (modo %d), grupo f2.L com pesos até 0,5", app->mode);
        return true;
    }
    case 6: { // a few frames later: the menu was in the header; the operations by name, as the menu's items run them
        Mesh* m = app_paint_mesh(app);
        int shown = ui_mode_menus_seen(0) - seen0;
        int pos0 = app->undo_pos;
        int r1 = ui_op_run(app, "paint.weight_normalize", 'm');
        float top = 0.0f;
        for (uint32_t v = 0; m && v < m->vert_count; v++) top = fmaxf(top, mesh_weight(m, m->vgroup_active, v));
        int r3 = ui_op_run(app, "paint.weight_quantize steps=4", 'm');
        int r2 = ui_op_run(app, "paint.weight_mirror", 'm'); // last: it takes the active group's weights to the other side
        int other = m ? mesh_vgroup_find(m, "f2.R") : -1;
        int steps = app->undo_pos - pos0;
        app_undo(app);
        app_undo(app);
        app_undo(app);
        m = app_paint_mesh(app);
        float back = 0.0f;
        for (uint32_t v = 0; m && v < m->vert_count; v++) back = fmaxf(back, mesh_weight(m, m->vgroup_active, v));
        bool ok = app->mode == MODE_WEIGHT_PAINT && shown > 0 && r1 == OP_DONE && r2 == OP_DONE && r3 == OP_DONE && fabsf(top - 1.0f) < 1e-5f &&
                  other >= 0 && steps == 3 && fabsf(back - 0.5f) < 1e-5f;
        if (!ok) bad++;
        sm_log("f2model: menu Pesos no cabeçalho em %d quadro(s); normalizar (maior peso %.2f), espelhar (grupo f2.R %d), quantizar: %d "
               "passos de desfazer; desfeitos, o maior peso volta a %.2f%s", shown, top, other >= 0, steps, back, ok ? "" : "  ERRADO");
        return true;
    }
    case 7: { // M7c: Sculpt Curves on a hair object, its Select and Curves menus
        sm_back_to_object(app);
        app_set_object_selection(app, obj, false);
        int ho = scene_add_hair(s, obj, HAIR_PRESET_FUR);
        if (ho >= 0) app_set_object_selection(app, ho, false);
        Hair* h = ho >= 0 ? app_hair_active(app) : NULL;
        if (h && h->guides.count < 100) app_hair_grow(app, 100, 0.1f, 6);
        undo_push(app, "f2model: hair");
        seen1 = ui_mode_menus_seen(1);
        app_set_mode(app, MODE_SCULPT_CURVES);
        sm_log("f2model: Sculpt de curvas (modo %d), %u guias", app->mode, h ? h->guides.count : 0u);
        return true;
    }
    case 8: {
        Hair* h = app_hair_active(app);
        int shown = ui_mode_menus_seen(1) - seen1;
        uint32_t total = h ? h->guides.count : 0;
        int r1 = ui_op_run(app, "curves.select_all action=deselect", 'm');
        uint32_t none = hair_selected_count(app_hair_active(app));
        int r2 = ui_op_run(app, "curves.select_random ratio=0.5 seed=5", 'm');
        uint32_t half = hair_selected_count(app_hair_active(app));
        int mode = app->mode; // the second undo goes back to before the mode was entered (the mode is part of a step)
        app_undo(app);
        app_undo(app);
        uint32_t back = hair_selected_count(app_hair_active(app));
        bool ok = mode == MODE_SCULPT_CURVES && shown > 0 && total >= 100 && r1 == OP_DONE && r2 == OP_DONE && none == 0 && half > 0 &&
                  half < total && back == total;
        if (!ok) bad++;
        sm_log("f2model: menus Selecionar e Curvas no cabeçalho em %d quadro(s); nada %u, aleatório %u de %u; desfeitos, %u selecionadas "
               "(modo %d, operadores %d e %d)%s", shown, none, half, total, back, mode, r1, r2, ok ? "" : "  ERRADO");
        return true;
    }
    case 9: { // M7d: Live Unwrap by the UV Editor's own Move (ui_uv_editor_test_move): a plane with two pinned corners
        sm_back_to_object(app);
        ui_op_run(app, "object.add type=plane name=F2Plane", 'm');
        int plane = s->object_count - 1;
        app_set_object_selection(app, plane, false);
        app_toggle_edit_mode(app);
        Mesh* m = app_edit_mesh(app);
        bool ok = m != NULL && m->loop_count == 4;
        float others_live = 0.0f, others_off = 0.0f, others_cancel = 0.0f, pin_err = 0.0f, undone = 0.0f;
        int islands = -1, islands_off = -1, steps = 0, cancel_steps = 0;
        if (ok) {
            mesh_select_all(m, true);
            UvUnwrapOptions uo = app->uv_unwrap;
            uo.pack = false;
            uo.selected_only = false;
            uv_unwrap(m, &uo, NULL);
            for (uint32_t l = 0; l < 4; l++) m->lflag[l] = 0;
            m->lflag[0] = MESH_LOOP_UV_PIN;                       // a fixed corner
            m->lflag[2] = MESH_LOOP_UV_PIN | MESH_LOOP_UV_SELECT; // the opposite one, pinned and selected: the one moved
            undo_push(app, "f2model: plano com dois pinos");
            float uv0[4][2], target[2];
            memcpy(uv0, m->uv, sizeof uv0);
            target[0] = uv0[2][0] + 0.20f, target[1] = uv0[2][1] - 0.10f;
            // Live Unwrap off: only the selected corner moves
            app->uv_live_unwrap = false;
            int pos = app->undo_pos;
            islands_off = ui_uv_editor_test_move(app, m, 0.20f, -0.10f, true);
            m = app_edit_mesh(app);
            others_off = fmaxf(fabsf(m->uv[1][0] - uv0[1][0]) + fabsf(m->uv[1][1] - uv0[1][1]), fabsf(m->uv[3][0] - uv0[3][0]) + fabsf(m->uv[3][1] - uv0[3][1]));
            app_undo(app);
            m = app_edit_mesh(app);
            // on: the other two corners follow at once; the pins are where they were put
            app->uv_live_unwrap = true;
            pos = app->undo_pos;
            islands = ui_uv_editor_test_move(app, m, 0.20f, -0.10f, true);
            steps = app->undo_pos - pos;
            m = app_edit_mesh(app);
            others_live = fminf(fabsf(m->uv[1][0] - uv0[1][0]) + fabsf(m->uv[1][1] - uv0[1][1]), fabsf(m->uv[3][0] - uv0[3][0]) + fabsf(m->uv[3][1] - uv0[3][1]));
            pin_err = fmaxf(fabsf(m->uv[2][0] - target[0]) + fabsf(m->uv[2][1] - target[1]), fabsf(m->uv[0][0] - uv0[0][0]) + fabsf(m->uv[0][1] - uv0[0][1]));
            app_undo(app);
            m = app_edit_mesh(app);
            for (uint32_t l = 0; l < 4; l++) undone = fmaxf(undone, fabsf(m->uv[l][0] - uv0[l][0]) + fabsf(m->uv[l][1] - uv0[l][1]));
            // cancelled: every corner back, no undo step
            pos = app->undo_pos;
            ui_uv_editor_test_move(app, m, 0.30f, 0.25f, false);
            cancel_steps = app->undo_pos - pos;
            m = app_edit_mesh(app);
            for (uint32_t l = 0; l < 4; l++) others_cancel = fmaxf(others_cancel, fabsf(m->uv[l][0] - uv0[l][0]) + fabsf(m->uv[l][1] - uv0[l][1]));
            app->uv_live_unwrap = false;
            ok = islands_off == 0 && others_off == 0.0f && islands == 1 && others_live > 0.05f && pin_err < 1e-4f && steps == 1 && undone < 1e-6f &&
                 cancel_steps == 0 && others_cancel < 1e-6f;
        }
        if (!ok) bad++;
        sm_log("f2model: Live Unwrap desligado: os outros cantos andam %.3f (%d ilhas); ligado: %d ilha refeita, os outros cantos andam %.3f, "
               "pinos a %.5f do lugar, %d passo de desfazer (desfeito: %.6f); cancelado: %d passos, UVs a %.6f%s", others_off, islands_off,
               islands, others_live, pin_err, steps, undone, cancel_steps, others_cancel, ok ? "" : "  ERRADO");
        return true;
    }
    case 10:
        sm_back_to_object(app);
        return true;
    default: break;
    }
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f2model: FALHOU (%d coisa(s) fora do esperado)" : "f2model: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

static struct {
    bool on;
    float x, y;
} g_sm_mouse;

// A phase holds the mouse at (x, y) from the next UI frame on (on false: lets it go)
static void app_smoke_hold_mouse(bool on, float x, float y) { g_sm_mouse.on = on, g_sm_mouse.x = x, g_sm_mouse.y = y; }

void app_smoke_input(App* app) {
    (void)app;
    if (g_sm.on && g_sm_mouse.on) ImGuiIO_AddMousePosEvent(igGetIO_Nil(), g_sm_mouse.x, g_sm_mouse.y);
    if (g_sm.on && g_sm.phase == SP_CAMCUTB) camcutblend_drawn(app); // the frame drawn last, before the view moves on
    if (g_sm.on && g_sm.phase == SP_PLAYSYNC) playsync_frame(); // a slow program: 150 ms per UI frame
}

void app_smoke_tick(App* app) {
    if (!g_sm.started) {
        g_sm.started = true;
        const char* e = getenv("TLENDER_SMOKE");
        g_sm.on = e && e[0];
        if (g_sm.on) g_platform_synthetic_input = true; // no native dialog, the OS cursor left alone
        if (!g_sm.on) return;
        snprintf(g_sm.only, sizeof g_sm.only, "%s", e);
        const char* lp = getenv("TLENDER_SMOKE_LOG");
        if (lp) g_sm.log = fopen(lp, "w");
        g_sm.wait = 60; // the app's first frames (kernels warming)
        g_sm.baseline_objects = app->scene.object_count;
        g_sm.undo_objects = -1;
        while (g_sm.phase < SP_DONE && !phase_wanted(g_sm.phase)) g_sm.phase++;
    }
    if (!g_sm.on) return;
#ifdef __ANDROID__
    mocaptab_draw_caption(app);
#endif
    g_sm.frames++;
    if (g_sm.wait > 0) {
        g_sm.wait--;
        return;
    }
    if (g_sm.phase == SP_RENDER && g_sm.step > 0 && app_render_running(app) && g_sm.frames % 600) return; // F12 to the end
    if (g_sm.phase >= SP_DONE) {
        sm_log("fim: %d objetos", app->scene.object_count);
        if (g_sm.log) fclose(g_sm.log), g_sm.log = NULL;
        app->quit_requested = true;
        g_sm.on = false;
        return;
    }
    // what the last action added, undone (after it was drawn) before the next one
    if (g_sm.undo_objects >= 0 || g_sm.undo_steps > 0) {
        sm_back_to_object(app);
        if (g_sm.undo_objects >= 0) sm_undo_to(app, g_sm.undo_objects);
        for (int k = 0; k < g_sm.undo_steps; k++) app_undo(app);
        app_set_frame(app, 1);
        sm_log("desfeito: %d objetos", app->scene.object_count);
        g_sm.undo_objects = -1;
        g_sm.undo_steps = 0;
        g_sm.wait = 4;
        return;
    }
    int objects = app->scene.object_count;
    if (sm_step(app, g_sm.phase, g_sm.step)) {
        g_sm.step++;
        g_sm.wait = g_sm.phase == SP_SIMS ? 20 : g_sm.phase == SP_SHADING ? 90 : g_sm.phase == SP_OPS ? 2
                    : g_sm.phase == SP_FUZZ || g_sm.phase == SP_TRACKING || g_sm.phase == SP_DRAGCHECK || g_sm.phase == SP_SCRUB ? 0 // a window drawn every frame
                    : g_sm.phase == SP_FUZZ || g_sm.phase == SP_TRACKING || g_sm.phase == SP_DRAGCHECK || g_sm.phase == SP_ANIMPROP || g_sm.phase == SP_TEXLIVE || g_sm.phase == SP_TEXGPU ? 0 // a window drawn every frame
                    : g_sm.phase == SP_PATHVIEW ? 0 // it waits for the samples itself
                    : g_sm.phase == SP_PROFILES ? 3 : g_sm.phase == SP_JOBS ? 25
                    : g_sm.phase == SP_PLAY ? 600 : 8;
        if (g_sm.phase == SP_ADD || g_sm.phase == SP_SIMS) g_sm.undo_objects = objects;
        if (g_sm.phase == SP_MODS) g_sm.undo_steps = 1;
    } else {
        sm_log("fase terminada");
        g_sm.phase++;
        while (g_sm.phase < SP_DONE && !phase_wanted(g_sm.phase)) g_sm.phase++;
        g_sm.step = 0;
        g_sm.wait = 10;
    }
}

// TLENDER_SMOKE=f2nla (plan items M4a and I13): the NLA in the running program. A cube gets two actions pushed down
// to the stack (a Replace strip and an Add strip that enters by inertialization); the NLA editor opens as a floating
// editor and is drawn with its rows, strips and the active strip's panel; the cube is where the stack puts it; moving
// a strip is one undo step that undo takes back. The last line says "f2nla: OK" or "f2nla: FALHOU".
static bool f2nla_step(App* app, int step) {
    static int bad, base_pos, obj, flt = -1;
    static float x_before;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=cube name=F2Nla", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        for (int f = 1; f <= 21; f += 20) { // walks 4 m along X
            s->objects[obj].loc = v3((float)(f - 1) * 0.2f, 0, 0);
            anim_key_object(s, obj, (float)f, KEY_LOC, 0, 0);
        }
        int t0 = nla_push_down(s, obj, 0);
        for (int f = 1; f <= 11; f += 10) { // and is lifted 1 m by a second clip, added on top
            s->objects[obj].loc = v3(0, 0, (float)(f - 1) * 0.1f);
            anim_key_object(s, obj, (float)f, KEY_LOC, 0, 0);
        }
        int t1 = nla_push_down(s, obj, 0);
        bool ok = t0 >= 0 && t1 >= 0 && nla_object_track_count(s, obj) == 2 && s->objects[obj].layer_action[0] < 0;
        if (ok) {
            NlaTrack* top = nla_track(s, t1);
            top->strips[0].blend = NLA_BLEND_ADD;
            nla_strip_move(s, t1, 0, 6.0f);
            top->strips[0].enter = NLA_ENTER_INERTIAL;
            top->strips[0].blend_in = 4.0f;
        }
        app_set_frame(app, 11);
        app_anim_changed(app);
        undo_push(app, "f2nla: cubo com duas strips");
        float r[4] = { 60, 90, 1180, 420 };
        flt = app_float_open(app, ED_NLA, NULL, r);
        ui_nla_set_active(ok ? t1 : -1, 0);
        if (!ok || flt < 0) bad++;
        sm_log("f2nla: cubo com duas ações empurradas para o NLA (2 faixas), editor NLA aberto%s", ok && flt >= 0 ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) {
        static int hold = -1; // TLENDER_SMOKE_HOLD=<frames>: the editor stays on screen first (a screenshot)
        if (hold < 0) {
            const char* e = getenv("TLENDER_SMOKE_HOLD");
            hold = e ? atoi(e) / 9 : 0;
        }
        if (hold > 0) {
            hold--;
            g_sm.step--; // this step again after the wait
            return true;
        }
        int rows = 0, strips = 0;
        bool panel = false;
        ui_nla_stats(&rows, &strips, &panel);
        // Frame 11: the base clip at X = 2, the added clip (frames 6 to 16) half way up: Z = 0.5, less what the
        // inertialization still holds back
        vec3 l = s->objects[obj].loc;
        bool placed = fabsf(l.x - 2.0f) < 1e-3f && l.z > 0.3f && l.z <= 0.5001f;
        bool ok = rows == 4 && strips == 2 && placed;
        if (!ok) bad++;
        sm_log("f2nla: editor desenhado com %d linhas e %d strips, painel da strip %s; cubo no quadro 11 em X %.3f Z %.3f%s", rows,
               strips, panel ? "à vista" : "fora (área estreita)", l.x, l.z, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        int t1 = nla_object_track(s, obj, 1);
        int pos0 = app->undo_pos;
        x_before = nla_track_c(s, t1)->strips[0].start;
        float got = nla_strip_move(s, t1, 0, 9.0f);
        app_anim_changed(app);
        undo_push(app, "f2nla: mover strip");
        float z_moved = s->objects[obj].loc.z;
        app_undo(app);
        const NlaTrack* t = nla_track_c(s, nla_object_track(s, obj, 1));
        bool ok = got == 9.0f && app->undo_pos == pos0 && t && t->count == 1 && t->strips[0].start == x_before &&
                  t->strips[0].enter == NLA_ENTER_INERTIAL && z_moved < s->objects[obj].loc.z;
        if (!ok) bad++;
        sm_log("f2nla: mover a strip de %g para %g baixa o cubo no quadro 11 (Z %.3f); desfazer devolve a strip e a pose (Z %.3f)%s",
               x_before, got, z_moved, s->objects[obj].loc.z, ok ? "" : "  ERRADO");
        return true;
    }
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    ui_nla_set_active(-1, -1);
    app_undo_goto(app, base_pos);
    bool clean = nla_track_total(s) == 0;
    if (!clean) bad++;
    sm_log("f2nla: desfeito até o começo: %d faixas na cena%s", nla_track_total(s), clean ? "" : "  ERRADO");
    sm_log(bad ? "f2nla: FALHOU (%d coisa(s) fora do esperado)" : "f2nla: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f1bake (plan items S3 and S6): the bake queue in the running program. A plane gets a Cloth modifier
// and its bake goes to the queue (Physics > Simulações da cena > Bake em segundo plano): the queue runs a slice per UI
// frame while the window keeps drawing, the scene stays at its frame, the cloth ends baked from its .tlsim, and Free
// Bake removes the file. The last line says "f1bake: OK" or "f1bake: FALHOU".
#include "cloth.h"
#include "sim_bake.h"
#include "simcache.h"

static bool f1bake_step(App* app, int step) {
    static int bad, base_pos, obj, mi, frames, frame0, ui0;
    static size_t mem0;
    static uint64_t reads0;
    static char file[1300];
    enum { F1BAKE_FRAMES = 1500 }; // long enough for the bake to take many UI frames
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        frames = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=plane name=F1Bake z=2", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        mi = mods_add(s, obj, MOD_CLOTH);
        if (mi >= 0) s->mods.items[mi].cloth.frame_end = F1BAKE_FRAMES;
        undo_push(app, "f1bake: plano com tecido");
        app_set_frame(app, 5);
        frame0 = s->frame_current;
        char name[160];
        snprintf(name, sizeof name, "%s > %s", s->objects[obj].name, mi >= 0 ? s->mods.items[mi].name : "");
        simcache_path("CLOTH", name, file, sizeof file);
        app_sim_queue_all(app);
        ui0 = g_sm.frames;
        bool ok = mi >= 0 && sim_queue_active() && sim_queue_count() >= 1;
        if (!ok) bad++;
        sm_log("f1bake: plano com tecido (%d quadros) e o bake na fila (%d item(ns))%s", (int)F1BAKE_FRAMES, sim_queue_count(), ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) { // the queue runs between the UI frames: this step again while it does
        if (sim_queue_active() && frames < 4000) {
            frames++;
            if (s->frame_current != frame0) bad++;
            g_sm.step--;
            g_sm.wait = 1; // looked at on every UI frame
            return true;
        }
        int drawn = g_sm.frames - ui0; // UI frames drawn while the bake ran
        const SimBakeItem* it = NULL;
        for (int i = 0; i < sim_queue_count(); i++)
            if (!strcmp(sim_queue_item(i)->type, "CLOTH") && strstr(sim_queue_item(i)->name, "F1Bake")) it = sim_queue_item(i);
        SimCacheInfo info;
        memset(&info, 0, sizeof info);
        bool on_disk = simcache_probe(file, &info) && info.complete && info.frames == F1BAKE_FRAMES;
        bool ok = it && it->state == SIM_BAKE_DONE && cloth_is_baked(s, mi) && on_disk && s->frame_current == frame0 && drawn >= 3;
        if (!ok) bad++;
        sm_log("f1bake: fila terminada, %d quadros da interface desenhados durante o bake: tecido %s, %d de %d quadros no .tlsim (%llu bytes), cena no quadro %d%s",
               drawn, cloth_is_baked(s, mi) ? "com bake" : "SEM bake", info.frames, (int)F1BAKE_FRAMES, (unsigned long long)info.bytes, s->frame_current,
               ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) { // a frame far from the ones the bake left in memory: shown by the next evaluation
        mem0 = simcache_memory();
        reads0 = simcache_disk_reads();
        app_set_frame(app, 200);
        return true;
    }
    if (step == 3) { // the baked frames are shown from the file, within the program's budget
        size_t after = simcache_memory();
        bool ok = cloth_is_baked(s, mi) && s->frame_current == 200 && after >= mem0 && after > 0 && after <= simcache_budget();
        if (!ok) bad++;
        sm_log("f1bake: quadro 200 mostrado do bake (%d quadro(s) lido(s) do arquivo; bakes na memória: %zu -> %zu bytes, orçamento %zu MB)%s",
               (int)(simcache_disk_reads() - reads0), mem0, after, simcache_budget() >> 20, ok ? "" : "  ERRADO");
        return true;
    }
    app_sim_free_all_bakes(app);
    bool freed = !cloth_is_baked(s, mi) && !simcache_probe(file, NULL);
    if (!freed) bad++;
    sm_log("f1bake: Liberar bakes tira o bake e o arquivo%s", freed ? "" : "  ERRADO");
    sim_queue_clear();
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f1bake: FALHOU (%d coisa(s) fora do esperado)" : "f1bake: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2deform (plan item I21): the studio deformers in the running program, by the functions the panel
// calls (no system input): each one added to a sphere's stack, its handle / curve / driver made and moved, the
// evaluated mesh measured. The last line says "f2deform: OK" or "f2deform: FALHOU".
static void f2d_clear(App* app, int obj) {
    Scene* s = &app->scene;
    int idx[TL_MOD_MAX_PER_OBJECT];
    for (int n = mods_of_object(s, obj, idx, TL_MOD_MAX_PER_OBJECT); n > 0; n = mods_of_object(s, obj, idx, TL_MOD_MAX_PER_OBJECT))
        mods_remove(s, idx[0]);
}

static bool f2deform_step(App* app, int step) {
    static int bad, base_pos, obj;
    Scene* s = &app->scene;
    switch (step) {
    case 0: {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=sphere name=F2DSphere", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        app_evaluate(app);
        sm_log("f2deform: esfera com %u vértices", s->meshes[s->objects[obj].mesh].vert_count);
        return true;
    }
    case 1: { // Nonlinear: a twist of 90 degrees, one undo step, undone and redone
        int mi = app_mod_add(app, MOD_NONLINEAR);
        float rest = f2_eval_moved(app, obj);
        if (mi >= 0) {
            s->mods.items[mi].nonlinear.mode = NONLIN_TWIST;
            s->mods.items[mi].nonlinear.end_angle = TL_PI * 0.5f;
        }
        mods_touch(s);
        app_evaluate(app);
        undo_push(app, "f2deform: Nonlinear");
        float moved = f2_eval_moved(app, obj);
        app_undo(app);
        app_evaluate(app);
        float undone = mods_find(s, obj, MOD_NONLINEAR) >= 0 ? f2_eval_moved(app, obj) : 0.0f;
        app_redo(app);
        app_evaluate(app);
        float redone = f2_eval_moved(app, obj);
        bool ok = mi >= 0 && rest == 0.0f && moved > 0.3f && undone == 0.0f && fabsf(redone - moved) < 1e-6f;
        if (!ok) bad++;
        sm_log("f2deform: Nonlinear: padrão %.4f, torcer 90° %.4f; desfazer %.4f, refazer %.4f%s", rest, moved, undone, redone, ok ? "" : "  ERRADO");
        return true;
    }
    case 2: { // Cluster: Create Handle, the handle moved
        f2d_clear(app, obj);
        int mi = app_mod_add(app, MOD_CLUSTER);
        int h = mi >= 0 ? deformer_handle_add(s, mi) : -1;
        app_evaluate(app);
        float rest = f2_eval_moved(app, obj);
        if (h >= 0) s->objects[h].loc = v3_add(s->objects[h].loc, v3(0, 0, 0.5f));
        scene_update_world(s);
        app_evaluate(app);
        undo_push(app, "f2deform: Cluster");
        float moved = f2_eval_moved(app, obj);
        bool ok = h >= 0 && s->active == obj && rest < 1e-5f && fabsf(moved - 0.5f) < 1e-4f;
        if (!ok) bad++;
        sm_log("f2deform: Cluster: alça criada (objeto %d), parada %.5f, movida 0,5: %.4f%s", h, rest, moved, ok ? "" : "  ERRADO");
        return true;
    }
    case 3: { // Soft Mod: every vertex of the unit sphere is at half the radius 2 from the center: Smooth gives half
        f2d_clear(app, obj);
        int mi = app_mod_add(app, MOD_SOFT_MOD);
        if (mi >= 0) s->mods.items[mi].softmod.radius = 2.0f;
        int h = mi >= 0 ? deformer_handle_add(s, mi) : -1;
        if (h >= 0) s->objects[h].loc = v3_add(s->objects[h].loc, v3(0, 0, 0.5f));
        scene_update_world(s);
        mods_touch(s);
        app_evaluate(app);
        float moved = f2_eval_moved(app, obj);
        // the Delta Mush after it: the whole sphere moved as a solid, so it must leave it as it is
        int dm = app_mod_add(app, MOD_DELTA_MUSH);
        app_evaluate(app);
        undo_push(app, "f2deform: Soft Mod e Delta Mush");
        float mush = f2_eval_moved(app, obj);
        float r = s->meshes[s->objects[obj].mesh].vert_count ? v3_len(s->meshes[s->objects[obj].mesh].co[0]) : 0.0f;
        float want = 0.5f * dfm_falloff(DFALL_SMOOTH, r / 2.0f);
        bool ok = h >= 0 && dm >= 0 && fabsf(moved - want) < 1e-3f && fabsf(mush - moved) < 1e-4f;
        if (!ok) bad++;
        sm_log("f2deform: Soft Mod (raio 2, esfera de raio %.2f): alça 0,5 acima move %.4f (esperado %.4f); com Delta Mush depois: %.4f%s", r,
               moved, want, mush, ok ? "" : "  ERRADO");
        return true;
    }
    case 4: { // Wire: a curve, its base made by the panel's function, the curve moved
        f2d_clear(app, obj);
        int cu = scene_add_curve(s, CURVE_PRIM_BEZIER, v3(0, 0, 0));
        app_set_object_selection(app, obj, false);
        int mi = app_mod_add(app, MOD_WIRE);
        if (mi >= 0) {
            s->mods.items[mi].wire.object = cu;
            s->mods.items[mi].wire.dropoff = 10.0f;
            s->mods.items[mi].wire.falloff = DFALL_CONSTANT;
        }
        int base = mi >= 0 ? deformer_wire_base_add(s, mi) : -1;
        app_evaluate(app);
        float rest = f2_eval_moved(app, obj);
        if (cu >= 0) s->objects[cu].loc = v3(0, 0, 0.3f);
        scene_update_world(s);
        app_evaluate(app);
        undo_push(app, "f2deform: Wire");
        float moved = f2_eval_moved(app, obj);
        bool ok = cu >= 0 && base >= 0 && deformer_wire_valid(s, mi) && rest == 0.0f && fabsf(moved - 0.3f) < 1e-4f;
        if (!ok) bad++;
        sm_log("f2deform: Wire: curva base criada (objeto %d), parada %g, curva 0,3 acima: %.4f%s", base, rest, moved, ok ? "" : "  ERRADO");
        return true;
    }
    case 5: { // Proximity Wrap: a cube as the driver, bound, moved
        f2d_clear(app, obj);
        ui_op_run(app, "object.add type=cube name=F2DDriver", 'm');
        int drv = s->object_count - 1;
        s->objects[drv].scale = v3(0.5f, 0.5f, 0.5f);
        scene_update_world(s);
        app_set_object_selection(app, obj, false);
        int mi = app_mod_add(app, MOD_PROXIMITY_WRAP);
        if (mi >= 0) s->mods.items[mi].proxwrap.target = drv;
        bool bound = mi >= 0 && deformer_bind_target(s, mi);
        app_evaluate(app);
        float rest = f2_eval_moved(app, obj);
        s->objects[drv].loc = v3_add(s->objects[drv].loc, v3(0.4f, 0, 0));
        scene_update_world(s);
        app_evaluate(app);
        undo_push(app, "f2deform: Proximity Wrap");
        float moved = f2_eval_moved(app, obj);
        bool ok = bound && rest < 1e-5f && fabsf(moved - 0.4f) < 1e-4f;
        if (!ok) bad++;
        sm_log("f2deform: Proximity Wrap: condutora parada %.5f, movida 0,4: %.4f%s", rest, moved, ok ? "" : "  ERRADO");
        return true;
    }
    default: break;
    }
    sm_back_to_object(app);
    int before = s->object_count;
    app_undo_goto(app, base_pos);
    sm_log("f2deform: desfeito até o começo: %d objetos (eram %d com os do teste)", s->object_count, before);
    sm_log(bad ? "f2deform: FALHOU (%d coisa(s) fora do esperado)" : "f2deform: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=compalpha (plan item M5a): Film > Transparent rendered without and with Compositing (the default tree:
// Render Layers into Composite). The alpha the render shows and the alpha of the saved PNG and EXR must be the same in
// both. The last line says "compalpha: OK" or "compalpha: FALHOU".
#include <math.h>

#include "image_read.h"
#include "imageout.h"

static float* ca_file_alpha(const char* path, int* w, int* h) {
    ImageDecoded d;
    memset(&d, 0, sizeof d);
    char err[160] = "";
    if (!image_read_file(path, &d, err, sizeof err)) {
        sm_log("compalpha: não leu %s (%s)", path, err);
        return NULL;
    }
    size_t n = (size_t)d.w * d.h;
    float* a = malloc(n * sizeof(float));
    for (size_t i = 0; a && i < n; i++) a[i] = d.rgbaf ? d.rgbaf[i * 4 + 3] : (float)d.rgba8[i * 4 + 3] / 255.0f;
    *w = d.w, *h = d.h;
    image_decoded_free(&d);
    return a;
}

static double ca_max_diff(const float* a, const float* b, size_t n) {
    double m = 0.0;
    for (size_t i = 0; i < n; i++) {
        double d = fabs((double)a[i] - b[i]);
        if (d > m) m = d;
    }
    return m;
}

static bool compalpha_step(App* app, int step) {
    (void)step;
    static int stage, bad, settle;
    static RenderSettings before;
    static bool had_tree, had_comp;
    static float *a0, *png0, *exr0;
    static size_t px;
    static int w0, h0;
    static double t0;
    static const char* const FILES[4] = { "smoke_compalpha_sem.png", "smoke_compalpha_sem.exr", "smoke_compalpha_com.png", "smoke_compalpha_com.exr" };
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        before = s->render;
        had_tree = s->comp_tree != NULL;
        had_comp = s->use_compositing;
        s->render.engine = RENDER_ENGINE_X;
        s->render.film_transparent = true;
        s->render.res_x = 160, s->render.res_y = 90, s->render.res_percent = 100;
        s->render.samples = 16;
        s->render.denoise = 0;
        s->use_compositing = false;
        t0 = tl_time_seconds();
        app_render_start(app);
        stage = 1, settle = 0;
        return true;
    }
    if (stage == 1 || stage == 3) { // the render ends, then a few UI frames for the final read (and the composite)
        if (app_render_running(app) && tl_time_seconds() - t0 < 120.0) return true;
        const float* ca = NULL;
        bool ready = stage == 1 || app_comp_render_alpha(app, &ca);
        if ((++settle < 8 || !ready) && tl_time_seconds() - t0 < 150.0) return true;
        OutputSettings o;
        output_settings_default(&o);
        o.color_mode = IMC_RGBA;
        char err[200] = "";
        const float* alpha = app_render_shown_alpha(app);
        px = app->render_pixels;
        bool with = stage == 3;
        o.file_format = IMF_PNG;
        o.color_depth = 8;
        bool okp = app_render_write_image(app, FILES[with ? 2 : 0], &o, err, sizeof err);
        o.file_format = IMF_OPEN_EXR;
        o.color_depth = 32;
        bool oke = app_render_write_image(app, FILES[with ? 3 : 1], &o, err, sizeof err);
        int pw = 0, ph = 0, ew = 0, eh = 0;
        float* png = okp ? ca_file_alpha(FILES[with ? 2 : 0], &pw, &ph) : NULL;
        float* exr = oke ? ca_file_alpha(FILES[with ? 3 : 1], &ew, &eh) : NULL;
        size_t below = 0;
        for (size_t i = 0; alpha && i < px; i++) below += alpha[i] < 1.0f;
        if (!with) {
            bool ok = alpha && below > 0 && below < px && png && exr && (size_t)pw * ph == px && (size_t)ew * eh == px;
            if (!ok) bad++;
            sm_log("compalpha: sem compositor: %zu de %zu pixels com alfa abaixo de 1; PNG %s, EXR %s%s", below, px, okp ? "salvo" : "NÃO salvo",
                   oke ? "salvo" : "NÃO salvo", ok ? "" : "  ERRADO");
            a0 = malloc(px * sizeof(float));
            if (a0 && alpha) memcpy(a0, alpha, px * sizeof(float));
            png0 = png, exr0 = exr;
            w0 = pw, h0 = ph;
            if (!s->comp_tree) app_comp_new_tree(app);
            s->use_compositing = true;
            t0 = tl_time_seconds();
            app_render_start(app);
            stage = 3, settle = 0;
            return true;
        }
        bool sizes = png && exr && png0 && exr0 && a0 && alpha && pw == w0 && ph == h0 && (size_t)ew * eh == px;
        double dm = sizes ? ca_max_diff(a0, alpha, px) : 1.0, dp = sizes ? ca_max_diff(png0, png, px) : 1.0, de = sizes ? ca_max_diff(exr0, exr, px) : 1.0;
        // the two renders are the same samples: the alpha is the same but for the last bit of the composite's float math
        bool ok = ready && sizes && dm <= 1e-5 && dp <= 0.5 / 255.0 && de <= 1e-5;
        if (!ok) bad++;
        sm_log("compalpha: com compositor (%s): %zu pixels com alfa abaixo de 1; diferença máxima do alfa: na tela %.6f, no PNG %.6f, no EXR %.6f%s",
               ready ? "composição pronta" : "composição NÃO ficou pronta", below, dm, dp, de, ok ? "" : "  ERRADO");
        free(png), free(exr), free(png0), free(exr0), free(a0);
        png0 = exr0 = a0 = NULL;
        for (int i = 0; i < 4; i++) remove(FILES[i]);
        s->render = before;
        s->use_compositing = had_comp;
        if (!had_tree && app->undo_pos > 0) app_undo(app); // the tree this test made
        sm_log(bad ? "compalpha: FALHOU (%d coisa(s) fora do esperado)" : "compalpha: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=crypto (plan item M5b): Cryptomatte in the running program. F12 with a Cryptomatte node between the
// Render Layers and the output; the eyedropper's click on an object puts its name in the node and the composite becomes
// that object's matte; the multilayer EXR saved with Output > Cryptomatte carries the passes. The last line says
// "crypto: OK" or "crypto: FALHOU".
#include "comp_nodes.h"
#include "compositor.h"
#include "cryptomatte.h"
#include "deep_exr.h"
#include "render_layers.h"

static bool crypto_step(App* app, int step) {
    (void)step;
    static int stage, bad, settle, node;
    static RenderSettings before;
    static bool had_tree, had_comp;
    static NodeTree* tree_before;
    static double t0;
    static char picked[CRYPTO_NAME_LEN];
    static size_t covered;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        before = s->render;
        had_tree = s->comp_tree != NULL;
        had_comp = s->use_compositing;
        tree_before = NULL;
        if (had_tree && (tree_before = malloc(sizeof *tree_before)) != NULL) memcpy(tree_before, s->comp_tree, sizeof *tree_before);
        if (!s->comp_tree) s->comp_tree = malloc(sizeof *s->comp_tree);
        if (!s->comp_tree) return false;
        NodeTree* t = s->comp_tree;
        comp_tree_default(t);
        int rl = -1, go = -1;
        for (int i = 0; i < t->node_count; i++) {
            if (t->nodes[i].type == CMP_NODE_RLAYERS) rl = i;
            if (t->nodes[i].type == CMP_NODE_GROUP_OUTPUT) go = i;
        }
        node = nodetree_add_node(t, CMP_NODE_CRYPTOMATTE, -100.0f, -80.0f);
        if (rl < 0 || go < 0 || node < 0) return false;
        nodetree_link(t, rl, CMP_RL_IMAGE, node, 0);
        nodetree_link(t, node, 0, go, 0);
        s->use_compositing = true;
        s->render.engine = RENDER_ENGINE_X;
        s->render.res_x = 160, s->render.res_y = 90, s->render.res_percent = 100;
        s->render.samples = 8;
        s->render.denoise = 0;
        t0 = tl_time_seconds();
        app_render_start(app);
        stage = 1, settle = 0;
        return true;
    }
    if (stage == 1) { // the render and its composite (no name yet: an empty matte)
        const float* ca = NULL;
        if ((app_render_running(app) || !app_comp_render_alpha(app, &ca) || ++settle < 8) && tl_time_seconds() - t0 < 150.0) return true;
        const CryptoPass* p = app_comp_crypto(app, CRYPTO_OBJECT);
        int px = -1, py = -1;
        covered = 0;
        for (int y = 0; p && y < p->h; y++)
            for (int x = 0; x < p->w; x++)
                if (crypto_pick(p, x, y) != 0.0f) {
                    if (px < 0) px = x, py = y;
                    covered++;
                }
        bool empty = ca != NULL; // every pixel transparent: the composite has an alpha
        size_t opaque = 0;
        for (size_t i = 0; ca && i < app->render_pixels; i++) opaque += ca[i] > 0.0f;
        bool ok = p && px >= 0 && empty && opaque == 0;
        if (!ok) bad++;
        sm_log("crypto: F12 com o node sem nomes: passe com %d nome(s), %zu pixel(s) com objeto, composite com %zu pixel(s) visível(is)%s",
               p ? p->name_count : 0, covered, opaque, ok ? "" : "  ERRADO");
        // the eyedropper on the first covered pixel
        app->scene.comp_tree->active = node;
        Node* nd = &s->comp_tree->nodes[node];
        bool armed_before = ui_crypto_pick_armed(app);
        node_crypto_pick_arm(node);
        bool added = p && px >= 0 && ui_crypto_pick_at(app, (px + 0.5f) / (float)p->w, (py + 0.5f) / (float)p->h, false);
        snprintf(picked, sizeof picked, "%s", nd->image);
        ok = !armed_before && added && picked[0];
        if (!ok) bad++;
        sm_log("crypto: conta-gotas no pixel (%d, %d): o node ficou com \"%s\"%s", px, py, picked, ok ? "" : "  ERRADO");
        ui_crypto_pick_cancel();
        stage = 2, settle = 0;
        t0 = tl_time_seconds();
        return true;
    }
    if (stage == 2) { // the composition runs again by itself with the name: the matte of that object
        const float* ca = NULL;
        bool ready = app_comp_render_alpha(app, &ca);
        size_t visible = 0;
        for (size_t i = 0; ready && ca && i < app->render_pixels; i++) visible += ca[i] > 0.0f;
        if ((!ready || visible == 0 || ++settle < 4) && tl_time_seconds() - t0 < 30.0) return true;
        bool ok = ready && visible > 0 && visible <= covered;
        if (!ok) bad++;
        sm_log("crypto: composite com o matte de \"%s\": %zu pixel(s) visível(is) (de %zu com objeto)%s", picked, visible, covered, ok ? "" : "  ERRADO");
        // the multilayer EXR with the passes
        ViewLayers* vl = view_layers_ensure(s);
        uint8_t was = vl ? vl->crypto : 0;
        bool deep_was = vl && vl->deep_exr;
        if (vl) vl->crypto = 7, vl->deep_exr = true;
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_OPEN_EXR_MULTILAYER;
        o.color_mode = IMC_RGBA;
        o.color_depth = 16;
        char err[200] = "";
        const char* path = "smoke_crypto.exr";
        bool wrote = app_render_write_image(app, path, &o, err, sizeof err);
        bool found = false;
        FILE* f = wrote ? tl_fopen(path, "rb") : NULL;
        long size = 0;
        if (f) {
            static char head[65536];
            size_t n = fread(head, 1, sizeof head - 1, f);
            fseek(f, 0, SEEK_END);
            size = ftell(f);
            fclose(f);
            const char* needles[3] = { "ViewLayer.CryptoObject00.r", "ViewLayer.CryptoMaterial00.r", "ViewLayer.CryptoAsset00.r" };
            int hits = 0;
            for (int k = 0; k < 3; k++) {
                size_t nl = strlen(needles[k]);
                for (size_t i = 0; i + nl <= n; i++)
                    if (memcmp(head + i, needles[k], nl) == 0) {
                        hits++;
                        break;
                    }
            }
            found = hits == 3;
        }
        if (!found) bad++;
        sm_log("crypto: EXR multicamada com Saída > Cryptomatte: %s, %ld bytes, os três passes %s%s", wrote ? "salvo" : err, size,
               found ? "no arquivo" : "NÃO achados", found ? "" : "  ERRADO");
        // the deep EXR beside it (P5): readable, one sample or more per pixel, flattening to the composite's alpha
        DeepImage dimg;
        bool dread = wrote && deep_exr_read("smoke_crypto_deep.exr", &dimg, err, sizeof err);
        bool dok = dread && dimg.w == 160 && dimg.h == 90 && dimg.total >= (uint32_t)(160 * 90);
        if (!dok) bad++;
        sm_log("crypto: deep EXR ao lado: %s, %u amostras em %d x %d%s", dread ? "lido" : err, dread ? dimg.total : 0u, dread ? dimg.w : 0,
               dread ? dimg.h : 0, dok ? "" : "  ERRADO");
        if (dread) deep_free(&dimg);
        remove("smoke_crypto_deep.exr");
        remove(path);
        if (vl) vl->crypto = was, vl->deep_exr = deep_was;
        s->render = before;
        s->use_compositing = had_comp;
        if (had_tree && tree_before) memcpy(s->comp_tree, tree_before, sizeof *tree_before);
        else if (!had_tree) {
            free(s->comp_tree);
            s->comp_tree = NULL;
        }
        free(tree_before);
        tree_before = NULL;
        sm_log(bad ? "crypto: FALHOU (%d coisa(s) fora do esperado)" : "crypto: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=compclip (plan item M5c): the Movie Clip node follows the timeline. A numbered clip (frame k is the
// gray 20 k) into the compositor's output; F12 at scene frames 2, 5 and 3: the saved image is the clip's frame of the
// same number. The last line says "compclip: OK" or "compclip: FALHOU".
#include "io_common.h"
#include "movieclip.h"

static bool compclip_step(App* app, int step) {
    (void)step;
    static int stage, bad, settle, base_pos, at, frame_before;
    static RenderSettings before;
    static bool had_tree, had_comp;
    static NodeTree* tree_before;
    static double t0;
    static const int FRAMES[3] = { 2, 5, 3 };
    enum { CW = 64, CH = 36, CN = 6 };
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0, at = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        before = s->render;
        frame_before = s->frame_current;
        had_tree = s->comp_tree != NULL;
        had_comp = s->use_compositing;
        tree_before = NULL;
        if (had_tree && (tree_before = malloc(sizeof *tree_before)) != NULL) memcpy(tree_before, s->comp_tree, sizeof *tree_before);
        io_make_dir("smoke_clip");
        uint8_t* px = malloc((size_t)CW * CH * 4);
        char path[64], err[200] = "";
        for (int k = 1; px && k <= CN; k++) {
            for (int i = 0; i < CW * CH; i++) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = (uint8_t)(20 * k), px[i * 4 + 3] = 255;
            snprintf(path, sizeof path, "smoke_clip/f_%04d.png", k);
            png_write_rgba(path, px, CW, CH);
        }
        free(px);
        int ci = clip_open(s, "smoke_clip/f_0001.png", err, sizeof err);
        if (ci < 0) {
            sm_log("compclip: FALHOU (não abriu o clipe: %s)", err);
            return false;
        }
        MovieClip* mc = &s->tracking->clips[ci];
        if (!s->comp_tree) s->comp_tree = malloc(sizeof *s->comp_tree);
        if (!s->comp_tree) return false;
        NodeTree* t = s->comp_tree;
        comp_tree_default(t);
        int go = -1;
        for (int i = 0; i < t->node_count; i++)
            if (t->nodes[i].type == CMP_NODE_GROUP_OUTPUT) go = i;
        int node = nodetree_add_node(t, CMP_NODE_MOVIECLIP, -100.0f, -80.0f);
        if (go < 0 || node < 0) return false;
        snprintf(t->nodes[node].image, sizeof t->nodes[node].image, "%s", mc->name);
        nodetree_link(t, node, 0, go, 0);
        s->use_compositing = true;
        s->render.engine = RENDER_ENGINE_X;
        s->render.res_x = CW, s->render.res_y = CH, s->render.res_percent = 100;
        s->render.samples = 4;
        s->render.denoise = 0;
        s->render.view_transform = VIEW_STANDARD;
        undo_push(app, "compclip: clipe numerado no compositor");
        sm_log("compclip: clipe \"%s\" de %d quadros (%d x %d), quadro 1 da cena no quadro %d", mc->name, mc->frames, mc->width, mc->height,
               mc->frame_start);
        app_set_frame(app, FRAMES[0]);
        t0 = tl_time_seconds();
        app_render_start(app);
        stage = 1, settle = 0;
        return true;
    }
    if (stage == 1) {
        const float* ca = NULL;
        if ((app_render_running(app) || !app_comp_render_alpha(app, &ca) || ++settle < 6) && tl_time_seconds() - t0 < 120.0) return true;
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_PNG;
        o.color_mode = IMC_RGB;
        o.color_depth = 8;
        char err[200] = "";
        const char* path = "smoke_compclip.png";
        bool wrote = app_render_write_image(app, path, &o, err, sizeof err);
        int w = 0, h = 0, got = -1;
        uint8_t* img = wrote ? png_read_rgba(path, &w, &h, err, sizeof err) : NULL;
        if (img && w == CW && h == CH) got = img[((size_t)(CH / 2) * CW + CW / 2) * 4];
        free(img);
        remove(path);
        int want = 20 * FRAMES[at];
        bool ok = got >= 0 && abs(got - want) <= 2;
        if (!ok) bad++;
        sm_log("compclip: quadro %d da cena: a imagem salva vale %d (o quadro %d do clipe vale %d)%s", FRAMES[at], got, FRAMES[at], want,
               ok ? "" : "  ERRADO");
        at++;
        if (at < 3) {
            app_set_frame(app, FRAMES[at]);
            t0 = tl_time_seconds();
            app_render_start(app);
            settle = 0;
            return true;
        }
        s->render = before;
        s->use_compositing = had_comp;
        app_undo_goto(app, base_pos);
        if (had_tree && tree_before && s->comp_tree) memcpy(s->comp_tree, tree_before, sizeof *tree_before);
        free(tree_before);
        tree_before = NULL;
        app_set_frame(app, frame_before);
        char path2[64];
        for (int k = 1; k <= CN; k++) {
            snprintf(path2, sizeof path2, "smoke_clip/f_%04d.png", k);
            remove(path2);
        }
        sm_log(bad ? "compclip: FALHOU (%d coisa(s) fora do esperado)" : "compclip: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=amregress (plan item AM33, rule 15.0): the menus and panels of animation that the running program
// shows, against the list recorded before the pose and motion tools existed (tests/data/am/ui_menus_paineis.ref.txt):
// every recorded menu item and panel must still be there (new ones are fine). A human auto-rig is generated and keyed,
// put in Pose Mode, the animation editors and the Properties editor (Data, Bone and Bone Constraints tabs) are opened
// as floating editors and the panels they draw are listed; then the items of the Key, Pose and Armature menus in
// each mode. The folder of the references: TLENDER_AM_REF, else tests/data/am found from the current folder up.
// TLENDER_AM_GRAVAR=1 records the list when it does not exist. The last line says "amregress: OK" or "FALHOU".
#define AMR_MAX 2048
static struct {
    char (*lines)[240];
    int count;
    const char* mode;
} g_amr;

static void amr_add(const char* line) {
    if (!g_amr.lines || g_amr.count >= AMR_MAX) return;
    for (int i = 0; i < g_amr.count; i++)
        if (strcmp(g_amr.lines[i], line) == 0) return;
    snprintf(g_amr.lines[g_amr.count++], 240, "%s", line);
}

static void amr_panel(const char* id, const char* label) {
    char line[240];
    snprintf(line, sizeof line, "painel %s | %s", id, label);
    amr_add(line);
}

static void amr_menu(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user, (void)icon, (void)action, (void)enabled;
    char line[240];
    snprintf(line, sizeof line, "menu %s | %s|%s", g_amr.mode, path, item);
    amr_add(line);
}

static void amr_menus(App* app, const char* mode, const char* const* ids, int count) {
    g_amr.mode = mode;
    for (int i = 0; i < count; i++) {
        int id = ui_menu_find(ids[i]);
        if (id >= 0) ui_menu_collect(app, id, amr_menu, NULL);
    }
}

// Closes a floating editor by the id app_float_open gave (its area id, not its slot).
static void amr_float_close(App* app, int area_id) {
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].area_id == area_id) app->floats[i].used = false;
}

static bool amr_ref_file(char* out, size_t cap) {
    const char* env = getenv("TLENDER_AM_REF");
    char dir[900];
    if (env && env[0]) {
        snprintf(out, cap, "%s/ui_menus_paineis.ref.txt", env);
        return true;
    }
    snprintf(dir, sizeof dir, "tests/data/am");
    for (int up = 0; up < 6; up++) {
        char probe[1000];
        snprintf(probe, sizeof probe, "%s/ui_animacao.ref.txt", dir);
        FILE* f = tl_fopen(probe, "rb");
        if (f) {
            fclose(f);
            snprintf(out, cap, "%s/ui_menus_paineis.ref.txt", dir);
            return true;
        }
        char next[900];
        snprintf(next, sizeof next, "../%.880s", dir);
        snprintf(dir, sizeof dir, "%s", next);
    }
    return false;
}

static bool amregress_step(App* app, int step) {
    static int bad, base_pos, rig, floats[TL_MAX_FLOATS], float_count;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        if (!g_amr.lines) g_amr.lines = malloc((size_t)AMR_MAX * sizeof *g_amr.lines);
        g_amr.count = 0;
        app_add_metarig(app, METARIG_HUMAN_SIMPLE);
        app_set_object_selection(app, s->object_count - 1, false);
        app_autorig_generate(app);
        rig = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* a = object_armature(s, &s->objects[i]);
            if (a && a->autorig_rig) rig = i;
        }
        Armature* a = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
        int ctrl = -1;
        for (int b = 0; a && b < a->bone_count && ctrl < 0; b++)
            if (a->bones[b].rig_role == RROLE_CTRL && a->bones[b].rig_kind == RK_FK) ctrl = b;
        bool ok = a && ctrl >= 0;
        if (ok) {
            app_set_object_selection(app, rig, false);
            anim_key_bone(s, rig, ctrl, 1.0f, KEY_ROT, 0, 0);
            quat_from_axis_angle(v3(1, 0, 0), 0.4f, a->bones[ctrl].quat);
            anim_key_bone(s, rig, ctrl, 10.0f, KEY_ROT, 0, 0);
            app_anim_changed(app);
            undo_push(app, "amregress: rig com keys");
            ok = app_set_mode(app, MODE_POSE);
            a->active = ctrl;
            a->bones[ctrl].select = true;
        }
        static const int editors[] = { ED_PROPERTIES, ED_DOPESHEET, ED_GRAPH, ED_NLA, ED_ANIMLAYERS, ED_ANIM_TIMELINE, ED_POSELIB, ED_PICKER };
        float_count = 0;
        for (int i = 0; i < (int)(sizeof editors / sizeof editors[0]); i++) {
            float r[4] = { 40.0f + 30.0f * (float)i, 80.0f + 20.0f * (float)i, 900.0f, 520.0f };
            int f = app_float_open(app, editors[i], NULL, r);
            if (f >= 0) floats[float_count++] = f;
        }
        ui_properties_show_tab("data");
        ui_panel_set_recorder(amr_panel);
        if (!ok || !g_amr.lines) bad++;
        sm_log("amregress: auto-rig humano com keys no Modo Pose, %d editores flutuantes abertos%s", float_count, ok ? "" : "  ERRADO");
        return true;
    }
    if (step >= 1 && step <= 3) {
        static const char* const tabs[3] = { "bone", "bone_constraints", "object" };
        int before = g_amr.count;
        ui_properties_show_tab(tabs[step - 1]);
        sm_log("amregress: %d painéis listados até aqui; aba %s das Propriedades", before, tabs[step - 1]);
        return true;
    }
    ui_panel_set_recorder(NULL);
    ui_properties_show_tab("object");
    int panels = g_amr.count;
    static const char* const pose_menus[] = { "key", "pose" };
    static const char* const edit_menus[] = { "armature" };
    static const char* const object_menus[] = { "key", "add_armature" };
    amr_menus(app, "pose", pose_menus, 2);
    if (app_set_mode(app, MODE_EDIT)) amr_menus(app, "edicao", edit_menus, 1);
    sm_back_to_object(app);
    amr_menus(app, "objeto", object_menus, 2);
    int items = g_amr.count - panels;
    for (int i = 0; i < float_count; i++)
        amr_float_close(app, floats[i]);
    app_undo_goto(app, base_pos);

    char ref[1100];
    bool have_dir = amr_ref_file(ref, sizeof ref);
    FILE* f = have_dir ? tl_fopen(ref, "rb") : NULL;
    const char* rec = getenv("TLENDER_AM_GRAVAR");
    int total = 0, missing = 0;
    if (f) {
        char line[300];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0]) continue;
            total++;
            bool found = false;
            for (int i = 0; i < g_amr.count && !found; i++) found = strcmp(g_amr.lines[i], line) == 0;
            if (!found) {
                missing++;
                sm_log("amregress: sumiu ou mudou: %s", line);
            }
        }
        fclose(f);
        if (missing || !total) bad++;
        sm_log("amregress: %d painéis e %d itens de menu agora; da lista gravada (%d linhas) faltam %d", panels, items, total, missing);
    } else if (have_dir && rec && rec[0] == '1') {
        f = tl_fopen(ref, "wb");
        for (int i = 0; f && i < g_amr.count; i++) fprintf(f, "%s\n", g_amr.lines[i]);
        if (f) fclose(f);
        else bad++;
        sm_log("amregress: lista gravada em %s (%d painéis, %d itens de menu)", ref, panels, items);
    } else {
        bad++;
        sm_log("amregress: sem a lista gravada (tests/data/am/ui_menus_paineis.ref.txt; TLENDER_AM_REF diz a pasta)");
    }
    if (panels < 1 || items < 5) {
        bad++;
        sm_log("amregress: poucos painéis (%d) ou itens de menu (%d) listados  ERRADO", panels, items);
    }
    sm_log(bad ? "amregress: FALHOU (%d coisa(s) fora do esperado)" : "amregress: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2pose (plan items AM1, AM2, AM3; rule 15.0): the optional pose tools in the running program. With the
// switch off (the default) the Character definition panel is not drawn; turned on, a generated human rig is analyzed
// by the function the panel's button calls, the panel is drawn with its report, the map goes through undo and redo
// and through a .tlmap; then the switch goes back to what it was. The last line says "f2pose: OK" or "f2pose: FALHOU".
static bool f2pose_panel_seen;
static void f2pose_panel(const char* id, const char* label) {
    (void)label;
    if (strcmp(id, "charmap") == 0) f2pose_panel_seen = true;
}

static bool f2pose_step(App* app, int step) {
    static int bad, base_pos, rig, flt = -1;
    static bool was_on;
    Scene* s = &app->scene;
    // TLENDER_SMOKE_HOLD=<frames>: what each step left stays on screen that long before the next one (to watch it);
    // the T pose then stays posed instead of being undone at once
    static int hold = -1, held;
    if (hold < 0) {
        const char* e = getenv("TLENDER_SMOKE_HOLD");
        hold = e ? atoi(e) / 9 : 0;
    }
    if (step > 0 && held < hold) {
        held++;
        g_sm.step--; // this step again after the wait
        return true;
    }
    held = 0;
    if (hold) ui_charmap_focus_panel();
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        // watching (TLENDER_SMOKE_HOLD): the meshes of the scene that was open (the default cube) out of the way; the
        // undo back to the start, at the end, shows them again
        for (int i = 0; hold && i < s->object_count; i++)
            if (s->objects[i].type == OBJ_MESH) s->objects[i].hide = true;
        app_add_metarig(app, METARIG_HUMAN);
        app_set_object_selection(app, s->object_count - 1, false);
        app_autorig_generate(app);
        rig = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* a = object_armature(s, &s->objects[i]);
            if (a && a->autorig_rig) rig = i;
        }
        if (rig >= 0) app_set_object_selection(app, rig, false);
        float r[4] = { 60, 90, 520, 760 };
        if (hold) { // watching: no opening screen over the view, a taller Properties window
            ui_splash_dismiss();
            r[1] = 70, r[2] = 620, r[3] = 1150;
        }
        flt = app_float_open(app, ED_PROPERTIES, NULL, r);
        ui_properties_show_tab("data");
        f2pose_panel_seen = false;
        ui_panel_set_recorder(f2pose_panel);
        bool ok = rig >= 0 && flt >= 0;
        if (!ok) bad++;
        sm_log("f2pose: rig humano gerado (objeto %d), Propriedades > Dados aberto, ferramentas desligadas%s", rig, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    if (step == 1) {
        bool ok = !f2pose_panel_seen && a && a->charmap == NULL;
        if (!ok) bad++;
        sm_log("f2pose: desligado, o painel Definição de personagem %s e o rig não tem mapa%s", f2pose_panel_seen ? "APARECEU" : "não aparece",
               ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        f2pose_panel_seen = false;
        if (hold) ui_prefs_open_animation(app); // watching: where the switch is
        return true;
    }
    if (step == 2) {
        bool shown = f2pose_panel_seen;
        CharAnalysis rep;
        memset(&rep, 0, sizeof rep);
        if (hold) app->show_prefs = false;
        bool ok = a && ui_charmap_analyze(app, a, &rep);
        ok = ok && shown && a->charmap && rep.rig_class == CRC_HUMANOID && rep.main_mapped == rep.main_total;
        if (!ok) bad++;
        sm_log("f2pose: ligado, o painel %s; Analisar rig: %s, %d de %d papéis principais, %d papéis, convenção %s%s", shown ? "aparece" : "NÃO APARECE",
               charmap_class_code(rep.rig_class), rep.main_mapped, rep.main_total, rep.mapped, rep.convention, ok ? "" : "  ERRADO");
        f2pose_panel_seen = false;
        return true;
    }
    if (step == 3) {
        // the panel drew the report of the map; undo takes the map away, redo brings it back
        bool drawn = f2pose_panel_seen;
        int roles = a && a->charmap ? charmap_mapped_count(a->charmap) : 0;
        app_undo(app);
        a = object_armature(s, &s->objects[rig]);
        bool gone = a && a->charmap == NULL;
        app_redo(app);
        a = object_armature(s, &s->objects[rig]);
        bool back = a && a->charmap && charmap_mapped_count(a->charmap) == roles;
        // through a .tlmap in the settings folder
        char path[1100] = "", err[256] = "";
        bool file_ok = false;
        if (back && tl_config_dir(path, sizeof path)) {
            strncat(path, "/smoke_f2pose.tlmap", sizeof path - strlen(path) - 1);
            static CharMap loaded;
            file_ok = charmap_save_file(a->charmap, path, err, sizeof err) && charmap_load_file(&loaded, path, err, sizeof err) &&
                      charmap_mapped_count(&loaded) == roles && loaded.rig_class == a->charmap->rig_class;
            tl_remove_file(path);
        }
        bool ok = drawn && roles > 0 && gone && back && file_ok;
        if (!ok) bad++;
        sm_log("f2pose: relatório desenhado %s; %d papéis; desfazer tira o mapa (%s), refazer devolve (%s); .tlmap ida e volta %s%s", drawn ? "sim" : "NÃO",
               roles, gone ? "sim" : "NÃO", back ? "sim" : "NÃO", file_ok ? "igual" : err, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 4) {
        // AM2: Put in T pose through the button's function; the deforming arm bones end along X; undo brings the pose back
        float rest_y = a ? a->bones[charmap_bone(a, a->charmap, CR_FOREARM_L)].pose.m[13] : 0.0f;
        float angle = a && a->charmap ? a->charmap->rest_arm_angle[0] : 0.0f;
        int pose = a && a->charmap ? a->charmap->rest_pose : CRP_UNKNOWN;
        bool posed = a && ui_charmap_pose(app, a, 0.0f);
        a = object_armature(s, &s->objects[rig]);
        float worst = 0.0f;
        static const int arm[3] = { CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L };
        for (int i = 0; posed && i < 3; i++) {
            const Bone* b = &a->bones[charmap_bone(a, a->charmap, arm[i])];
            vec3 d = v3_norm(v3_sub(bone_pose_tail(b), bone_pose_head(b)));
            worst = fmaxf(worst, v3_len(v3_sub(d, v3(1, 0, 0))));
        }
        if (!hold) app_undo(app);
        a = object_armature(s, &s->objects[rig]);
        float back_y = hold ? rest_y : a->bones[charmap_bone(a, a->charmap, CR_FOREARM_L)].pose.m[13];
        bool ok = posed && worst < 0.02f && pose != CRP_UNKNOWN && fabsf(back_y - rest_y) < 1e-4f;
        if (!ok) bad++;
        sm_log("f2pose: pose de descanso %s (braços %.1f graus abaixo da horizontal); Pôr em T-pose: braço esquerdo em X com erro %.4f; desfazer devolve a pose%s",
               charpose_name(pose), angle, worst, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 5) {
        // AM3: the human limits, the arm's elbow bent the wrong way through its FK control and Limit the Pose; the masses
        // and the center of mass
        bool ok = a && a->charmap;
        int limited = ok ? charlimit_preset_human(a->charmap) : 0, parts = ok ? charmass_preset_human(a->charmap) : 0;
        if (ok) undo_push(app, "f2pose: limites e massas");
        float before[3] = { 0, 0, 0 }, bent[3] = { 0, 0, 0 }, after[3] = { 0, 0, 0 };
        int changed = 0, out = 0;
        vec3 com = v3(0, 0, 0);
        float total = 0.0f;
        bool have_com = false;
        if (ok) {
            charlimit_angles(a, a->charmap, CR_FOREARM_L, before);
            // the forearm turned 60 degrees backward about the vertical: the elbow's flexion goes negative
            float cur[4], turn[4], want[4];
            charpose_bone_rotation(&a->bones[charmap_bone(a, a->charmap, CR_FOREARM_L)], false, cur);
            quat_from_axis_angle(v3(0, 0, 1), 60.0f * TL_PI / 180.0f, turn);
            quat_mul(turn, cur, want);
            charpose_set_role_rotation(a, a->charmap, CR_FOREARM_L, want);
            app_evaluate(app);
            charlimit_angles(a, a->charmap, CR_FOREARM_L, bent);
            out = charlimit_check(a, a->charmap, NULL, NULL, 0);
            changed = ui_charmap_clamp(app, a);
            a = object_armature(s, &s->objects[rig]);
            charlimit_angles(a, a->charmap, CR_FOREARM_L, after);
            have_com = charmap_center_of_mass(a, a->charmap, &com, &total);
            if (hold) a->active = charmap_control(a, a->charmap, CR_FOREARM_L); // watching: the active bone's range in the panel
        }
        float deg = 180.0f / TL_PI;
        ok = ok && limited > 40 && parts >= 15 && bent[0] < -20.0f / deg && out >= 1 && changed >= 1 && after[0] > -0.05f / deg && have_com && fabsf(com.x) < 0.05f &&
             com.z > 0.5f && com.z < 1.5f;
        if (!ok) bad++;
        sm_log("f2pose: %d juntas com limite, %d partes com massa; cotovelo %.1f graus no descanso, %.1f dobrado ao contrário (%d fora do limite), %.3f depois de Limitar a pose (%d mudadas); centro de massa (%.3f %.3f %.3f)%s",
               limited, parts, before[0] * deg, bent[0] * deg, out, after[0] * deg, changed, com.x, com.y, com.z, ok ? "" : "  ERRADO");
        return true;
    }
    ui_panel_set_recorder(NULL);
    ui_properties_show_tab("object");
    amr_float_close(app, flt);
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    for (int i = 0; hold && i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH) s->objects[i].hide = false;
    sm_log(bad ? "f2pose: FALHOU (%d coisa(s) fora do esperado)" : "f2pose: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=playcache (plan item I9): cached playback in the running program. A human auto-rig with keys; left
// alone, the program fills the play range in the background (the scene stays at its frame, the pose it shows does not
// change); playing finds the rig's nodes in the cache; a key changed leaves only its frames to redo; with the
// preference off nothing is remembered. The last line says "playcache: OK" or "playcache: FALHOU".
#include "app_playcache.h"

static uint64_t pcs_pose_hash(const Scene* s, int rig) {
    const Armature* a = &s->armatures[s->objects[rig].armature];
    uint64_t h = 1469598103934665603ull;
    for (int b = 0; a && b < a->bone_count; b++)
        for (int k = 0; k < 16; k++) {
            uint32_t u;
            memcpy(&u, &a->bones[b].pose.m[k], 4);
            h = (h ^ u) * 1099511628211ull;
        }
    return h;
}

static bool playcache_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, rig, ctrl, settle, f0, f1, cur, frames_played;
    static bool pref_before;
    static uint64_t pose0;
    static double t0;
    static long hits, misses;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        pref_before = app->prefs.cached_playback;
        app->prefs.cached_playback = true;
        f0 = s->frame_start, f1 = s->frame_end;
        app_add_metarig(app, METARIG_HUMAN_SIMPLE);
        app_set_object_selection(app, s->object_count - 1, false);
        app_autorig_generate(app);
        rig = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* a = object_armature(s, &s->objects[i]);
            if (a && a->autorig_rig) rig = i;
        }
        Armature* a = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
        ctrl = -1;
        for (int b = 0; a && b < a->bone_count && ctrl < 0; b++)
            if (a->bones[b].rig_role == RROLE_CTRL && a->bones[b].rig_kind == RK_FK) ctrl = b;
        if (!a || ctrl < 0) {
            sm_log("playcache: FALHOU (sem rig)");
            return false;
        }
        app_set_object_selection(app, rig, false);
        s->frame_start = 1, s->frame_end = 40;
        anim_key_bone(s, rig, ctrl, 1.0f, KEY_ROT, 0, 0);
        quat_from_axis_angle(v3(1, 0, 0), 0.5f, a->bones[ctrl].quat);
        anim_key_bone(s, rig, ctrl, 20.0f, KEY_ROT, 0, 0);
        quat_from_axis_angle(v3(0, 0, 1), 0.3f, a->bones[ctrl].quat);
        anim_key_bone(s, rig, ctrl, 40.0f, KEY_ROT, 0, 0);
        app_set_frame(app, 7);
        app_anim_changed(app);
        undo_push(app, "playcache: rig com keys");
        cur = s->frame_current;
        pose0 = pcs_pose_hash(s, rig);
        t0 = tl_time_seconds();
        stage = 1;
        return true;
    }
    if (stage == 1) { // idle: the range fills by itself
        int done = 0, total = 0;
        app_playcache_progress(app, &done, &total);
        if (done < total && tl_time_seconds() - t0 < 20.0) return true;
        bool ok = total == 40 && done == total && s->frame_current == cur && pcs_pose_hash(s, rig) == pose0 && !rig_memo_enabled(s);
        if (!ok) bad++;
        RigMemoStats st = rig_memo_stats(s);
        sm_log("playcache: parado, a linha de tempo encheu sozinha: %d de %d quadros em %.1f s (%d resultados, %.1f MB); a cena ficou no quadro %d com a mesma pose%s",
               done, total, tl_time_seconds() - t0, st.entries, (double)st.bytes / (1024.0 * 1024.0), s->frame_current, ok ? "" : "  ERRADO");
        app_toggle_play(app);
        hits = (long)st.hits_all, misses = (long)st.misses_all; // counted from here
        frames_played = 0;
        settle = 0;
        stage = 2;
        return true;
    }
    if (stage == 2) { // playing: the nodes come from the cache
        RigMemoStats st = rig_memo_stats(s);
        frames_played++;
        if (++settle < 60) return true;
        bool on = rig_memo_enabled(s);
        hits = (long)st.hits_all - hits, misses = (long)st.misses_all - misses;
        app_toggle_play(app);
        // (the nodes nothing animates are computed once when the cache turns on: they only run on a full pass)
        bool ok = on && hits > 0 && misses <= st.memo_nodes && misses * 10 < hits;
        if (!ok) bad++;
        sm_log("playcache: tocando %d quadros da interface: %ld nós vindos do cache, %ld calculados (uma vez, ao ligar; o grafo tem %d lembráveis)%s",
               frames_played, hits, misses, st.memo_nodes, ok ? "" : "  ERRADO");
        // a key changed at frame 30: the frames it reaches are the ones left to do
        app_set_frame(app, 30);
        Armature* a = object_armature(s, &s->objects[rig]);
        quat_from_axis_angle(v3(0, 1, 0), 0.6f, a->bones[ctrl].quat);
        anim_key_bone(s, rig, ctrl, 30.0f, KEY_ROT, 0, 0);
        app_anim_changed(app);
        undo_push(app, "playcache: key no quadro 30");
        t0 = tl_time_seconds();
        settle = 0;
        stage = 3;
        return true;
    }
    if (stage == 3) { // idle again: the range is visited again, only the changed frames are computed
        int done = 0, total = 0;
        app_playcache_progress(app, &done, &total);
        static long redo;
        if (settle == 0) redo = 0;
        settle++;
        redo += rig_memo_stats(s).misses > 0;
        if (done < total && tl_time_seconds() - t0 < 20.0) return true;
        bool ok = done == total && total == 40;
        if (!ok) bad++;
        sm_log("playcache: depois de mudar uma key no quadro 30 a linha de tempo encheu de novo (%d de %d)%s", done, total, ok ? "" : "  ERRADO");
        // the preference off: nothing is remembered while playing
        app->prefs.cached_playback = false;
        app_toggle_play(app);
        settle = 0;
        stage = 4;
        return true;
    }
    if (stage == 4) {
        if (++settle < 12) return true;
        bool off = !rig_memo_enabled(s);
        app_toggle_play(app);
        if (!off) bad++;
        sm_log("playcache: com a preferência desligada o cache não liga%s", off ? "" : "  ERRADO");
        app->prefs.cached_playback = pref_before;
        s->frame_start = f0, s->frame_end = f1;
        sm_back_to_object(app);
        app_undo_goto(app, base_pos);
        sm_log(bad ? "playcache: FALHOU (%d coisa(s) fora do esperado)" : "playcache: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

#include "app_crowd.h"
#include "crowd.h"

// TLENDER_SMOKE=f2sim (plan items S2, S29, S20 and S28a: simulation for the series), in the running program by the
// functions the panels call (no system input). S2: a skinned character crosses a smoke domain with "Colisores por SDF
// na GPU" on; the frames must take the character as a GPU grid. The last line says "f2sim: OK" or "f2sim: FALHOU".
#include "armature.h"
#include "sim_sdf.h"
#include "app_simbrush.h"
#include "physics.h"
#include "smoke.h"
#include "smoke_sim.h"
#include "volume_grid.h"
#include "volume_object.h"

static double f2s_density(Scene* s, int dom) {
    const VolumeGridSet* set = volume_object_grids(s, dom);
    const VolumeGrid* g = set ? volume_set_find(set, "density") : NULL;
    double t = 0.0;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int v = 0; v < VG_LEAF_VOXELS; v++) t += g->leaves[l].values[v];
    return t;
}

static bool f2sim_step(App* app, int step) {
    static int bad, base_pos, dom, arm, tube, sdf_frames, s29_cube, s20_cloth, s20_mod, s20_verts;
    static double sdf_ms, sdf_gpu_ms;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0, sdf_frames = 0, sdf_ms = sdf_gpu_ms = 0.0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        // the smoke: a 2 m domain, a sphere emitter at its bottom
        dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3(0, 0, 1.0f), v3(2, 2, 2));
        VolumeData* v = object_volume(s, &s->objects[dom]);
        v->smoke.voxel_size = 0.0625f;
        v->smoke.frame_start = 1;
        v->smoke.frame_end = 40;
        Object* e = scene_new_object(s, OBJ_EMPTY, "F2SEmitter", v3(0, 0, 0.3f));
        e->scale = v3(0.2f, 0.2f, 0.2f);
        smoke_object_defaults(&e->smoke);
        e->smoke.emit = true;
        e->smoke.shape = SMOKE_SHAPE_SPHERE;
        // the character: a cylinder skinned to three bones, lying across the plume
        arm = scene_add_armature(s, v3(-0.6f, 0, 0.9f));
        Armature* a = object_armature(s, &s->objects[arm]);
        a->bones[0].tail = v3(0, 0, 0.4f);
        int b1 = armature_add_bone(a, "F2S1", v3(0, 0, 0.4f), v3(0, 0, 0.8f));
        int b2 = armature_add_bone(a, "F2S2", v3(0, 0, 0.8f), v3(0, 0, 1.2f));
        armature_set_bone_parent(a, b1, 0, true);
        armature_set_bone_parent(a, b2, b1, true);
        armature_update(a);
        s->objects[arm].rot = v3(0, TL_DEG2RAD(90.0f), 0);
        tube = scene_add_primitive(s, PRIM_CYLINDER, v3(0, 0, 0));
        Object* o = &s->objects[tube];
        Mesh* m = &s->meshes[o->mesh];
        for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3(m->co[i].x * 0.2f, m->co[i].y * 0.2f, (m->co[i].z + 1.0f) * 0.6f);
        mesh_rebuild(m);
        int g0 = mesh_vgroup_add(m, a->bones[0].name), g2 = mesh_vgroup_add(m, a->bones[b2].name);
        for (uint32_t i = 0; i < m->vert_count; i++) mesh_set_weight(m, m->co[i].z < 0.6f ? g0 : g2, i, 1.0f);
        mesh_weights_changed(m);
        o->parent = arm;
        o->parent_type = PARENT_OBJECT;
        o->parent_inv = mat4_identity();
        o->deform_modifier = true;
        o->deform_armature = arm;
        smoke_object_defaults(&o->smoke);
        o->smoke.collide = true;
        o->smoke.shape = SMOKE_SHAPE_MESH;
        s->sim_gpu_colliders = true;
        scene_update_world(s);
        undo_push(app, "f2sim: fumaça com personagem");
        app_set_frame(app, 1);
        app_evaluate(app);
        sm_log("f2sim: S2: domínio de fumaça, emissor e personagem com esqueleto (%u vértices); colisores por SDF na GPU %s", m->vert_count,
               simcol_available() ? "disponíveis" : "INDISPONÍVEIS");
        if (!simcol_available()) bad++;
        return true;
    }
    if (step >= 1 && step <= 16) { // the timeline plays; the character's last bone waves
        Armature* a = object_armature(s, &s->objects[arm]);
        quat_from_axis_angle(v3(1, 0, 0), 0.5f * sinf((float)step * 0.5f), a->bones[a->bone_count - 1].quat);
        app_set_frame(app, 1 + step);
        app_evaluate(app);
        int count = 0;
        double w = 0.0, g = 0.0;
        if (smoke_sim_sdf_stats(s, dom, &count, &w, &g) && count > 0) sdf_frames++, sdf_ms += w, sdf_gpu_ms += g;
        return true;
    }
    if (step == 17) {
        double dens = f2s_density(s, dom);
        bool ok = sdf_frames >= 12 && dens > 0.0;
        if (!ok) bad++;
        sm_log("f2sim: S2: %d de 16 quadros com o personagem como grade da GPU (%.2f ms por quadro, %.2f ms de GPU), densidade %.1f%s", sdf_frames,
               sdf_frames ? sdf_ms / sdf_frames : 0.0, sdf_frames ? sdf_gpu_ms / sdf_frames : 0.0, dens, ok ? "" : "  ERRADO");
        // off again: the CPU voxelization takes the collider back
        s->sim_gpu_colliders = false;
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        app_set_frame(app, 2);
        app_evaluate(app);
        int count = 0;
        bool off = smoke_sim_sdf_stats(s, dom, &count, NULL, NULL) && count == 0;
        if (!off) bad++;
        sm_log("f2sim: S2: opção desligada, o colisor volta para a voxelização da CPU%s", off ? "" : "  ERRADO");
        return true;
    }
    // --- S29: the smoke driven into a shape, and the velocity brush by the functions the mouse calls ---
    if (step == 18) {
        s->objects[tube].smoke.collide = false; // the character out of the way
        int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 1.3f));
        s->objects[cube].scale = v3(0.3f, 0.3f, 0.3f);
        scene_update_world(s);
        VolumeData* v = object_volume(s, &s->objects[dom]);
        snprintf(v->smoke.target_object, sizeof v->smoke.target_object, "%s", s->objects[cube].name);
        v->smoke.target_start = 1, v->smoke.target_full = 4;
        v->smoke.smoke_dissipation = 0.0f;
        v->revision++;
        s29_cube = cube;
        undo_push(app, "f2sim: forma-alvo");
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        sm_log("f2sim: S29: cubo de 0,6 m como forma-alvo da fumaça");
        return true;
    }
    if (step >= 19 && step <= 58) {
        app_set_frame(app, step - 17); // frames 2..41
        app_evaluate(app);
        return true;
    }
    if (step == 59) {
        // the smoke inside the cube against all of it (the grids are in the domain object's space)
        const VolumeGridSet* set = volume_object_grids(s, dom);
        const VolumeGrid* g = set ? volume_set_find(set, "density") : NULL;
        mat4 inv;
        double in = 0.0, all = 0.0;
        if (g && mat4_inverse(object_matrix(&s->objects[dom]), &inv))
            for (int k = 0; k < 40 * 40 * 40; k++) {
                vec3 p = v3(-0.975f + 0.05f * (float)(k % 40), -0.975f + 0.05f * (float)((k / 40) % 40), 0.025f + 0.05f * (float)(k / 1600));
                float d = 0.0f;
                volume_grid_sample(g, mat4_mul_point(inv, p), &d);
                all += d;
                if (fabsf(p.x) < 0.34f && fabsf(p.y) < 0.34f && fabsf(p.z - 1.3f) < 0.34f) in += d;
            }
        bool ok = all > 0.0 && in > 0.6 * all;
        if (!ok) bad++;
        sm_log("f2sim: S29: no quadro 41, %.0f%% da fumaça está dentro do cubo-alvo%s", all > 0.0 ? 100.0 * in / all : 0.0, ok ? "" : "  ERRADO");
        // the velocity brush: armed, a stroke across the view while four frames go by, released
        int before = s->object_count, undo_before = app->undo_pos;
        app_simbrush_arm(app, true, dom);
        float cx = app->view.x + app->view.w * 0.5f, cy = app->view.y + app->view.h * 0.5f;
        bool began = app_simbrush_begin(app, cx - 60.0f, cy);
        for (int k = 1; k <= 4 && began; k++) {
            app_set_frame(app, 41 + k);
            app_simbrush_update(app, cx - 60.0f + 30.0f * (float)k, cy - 10.0f * (float)k);
        }
        app_simbrush_end(app, true);
        app_simbrush_arm(app, false, -1);
        int force = app_simbrush_last_object();
        bool made = began && s->object_count == before + 1 && force >= 0 && force < s->object_count && s->objects[force].field.type == FIELD_WIND &&
                    app->undo_pos == undo_before + 1 && anim_object_action(s, force, 0, false) != NULL;
        if (!made) bad++;
        sm_log("f2sim: S29: pincel de velocidade: o traço virou '%s' com campo de vento e keys, um passo de desfazer%s",
               made ? s->objects[force].name : "(nada)", made ? "" : "  ERRADO");
        (void)s29_cube;
        return true;
    }
    // --- S20: a cloth cut along a line at a frame, in the running program ---
    if (step == 60) {
        app_set_frame(app, 1);
        int cl = scene_add_primitive(s, PRIM_PLANE, v3(3.0f, 0, 1.0f));
        Mesh* m = &s->meshes[s->objects[cl].mesh];
        cloth_mesh_grid(m, 17, 17, 2.0f, 2.0f, false);
        int g = mesh_vgroup_add(m, "f2s_lados");
        for (uint32_t i = 0; i < m->vert_count; i++) mesh_set_weight(m, g, i, fabsf(m->co[i].x) > 0.99f ? 1.0f : 0.0f);
        mesh_weights_changed(m);
        s20_verts = (int)m->vert_count;
        int lm = scene_alloc_mesh(s);
        Mesh* line = &s->meshes[lm];
        for (int k = 0; k <= 4; k++) mesh_add_vert(line, v3(0.0f, -1.3f + 2.6f * (float)k / 4.0f, 0.0f));
        for (uint32_t k = 0; k < 4; k++) mesh_add_loose_edge(line, k, k + 1);
        mesh_rebuild(line);
        line->refcount = 1;
        Object* lo = scene_new_object(s, OBJ_MESH, "F2SCorte", v3(3.0f, 0, 1.2f));
        lo->mesh = lm;
        s20_cloth = cl;
        s20_mod = mods_add(s, cl, MOD_CLOTH);
        if (s20_mod >= 0) {
            ClothSettings* c = &s->mods.items[s20_mod].cloth;
            c->frame_end = 40;
            snprintf(c->vertex_group_mass, sizeof c->vertex_group_mass, "f2s_lados");
            snprintf(c->tear_curve, sizeof c->tear_curve, "F2SCorte");
            c->tear_gap = 0.0f;
            c->cut_frame = 8;
        }
        scene_update_world(s);
        undo_push(app, "f2sim: tecido com corte");
        app_evaluate(app);
        sm_log("f2sim: S20: pano de %d vértices preso pelos lados, com a linha de corte no meio (corte no quadro 8)", s20_verts);
        return true;
    }
    if (step >= 61 && step <= 75) {
        app_set_frame(app, step - 59); // frames 2..16
        app_evaluate(app);
        return true;
    }
    if (step == 76) {
        ClothInfo ci;
        memset(&ci, 0, sizeof ci);
        if (s20_mod >= 0) cloth_info(s, s20_mod, &ci);
        const Mesh* em = object_eval_mesh(s, &s->objects[s20_cloth]);
        bool ok = ci.tear_welds > 0 && ci.tear_torn == ci.tear_welds && em && (int)em->vert_count == s20_verts + ci.tear_welds;
        if (!ok) bad++;
        sm_log("f2sim: S20: no quadro 16, %d de %d pontos do caminho abertos; a malha mostrada tem %u vértices (eram %d)%s%s", ci.tear_torn,
               ci.tear_welds, em ? em->vert_count : 0, s20_verts, ci.gpu ? " (GPU)" : "", ok ? "" : "  ERRADO");
        return true;
    }
    // --- S28a: the "Crowd flees the wave" template, played: the crowd reads the liquid and runs from it
    static int s28_fled, s28_cells, s28_agents;
    if (step == 77) {
        app_set_frame(app, 1);
        int which = -1;
        for (int i = 0; i < crowd_template_count(); i++)
            if (crowd_template_at(i)->flee == CROWD_FLEE_WAVE + 1) which = i;
        s28_fled = s28_cells = s28_agents = 0;
        if (which < 0) {
            bad++;
            sm_log("f2sim: S28a: a predefinição da onda não está na lista  ERRADO");
            return true;
        }
        app_crowd_template(app, which);
        app_evaluate(app);
        return true;
    }
    if (step >= 78 && step <= 167) {
        app_set_frame(app, step - 76); // frames 2..91
        app_evaluate(app);
        CrowdStats st;
        memset(&st, 0, sizeof st);
        crowd_stats(s, 0, &st);
        s28_agents = st.agents;
        if (st.fleeing > s28_fled) s28_fled = st.fleeing;
        if (st.water_cells > s28_cells) s28_cells = st.water_cells;
        return true;
    }
    if (step == 168) {
        bool ok = s28_agents > 0 && s28_cells > 0 && s28_fled > 0;
        if (!ok) bad++;
        sm_log("f2sim: S28a: multidão foge da onda: %d agentes, até %d células de água perigosa lidas do líquido, até %d fugindo em 90 quadros%s",
               s28_agents, s28_cells, s28_fled, ok ? "" : "  ERRADO");
        return true;
    }
    sm_back_to_object(app);
    int before = s->object_count;
    app_set_frame(app, 1);
    app_undo_goto(app, base_pos);
    sm_log("f2sim: desfeito até o começo: %d objetos (eram %d com os do teste)", s->object_count, before);
    sm_log(bad ? "f2sim: FALHOU (%d coisa(s) fora do esperado)" : "f2sim: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=skinlayers (plan item I19): the skin layers in the running program. A sphere parented to an armature
// with the Geodesic Voxel Bind (Ctrl+P's entry), layers turned on by the panel's function, a layer filled by the
// Weights operator (it writes the active layer, the base stays), opacity, a locked group that the operator leaves
// alone, undo back through every step. The last line says "skinlayers: OK" or "skinlayers: FALHOU".
#include "app_skin.h"
#include "skin_layers.h"

static bool skinlayers_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, obj, arm;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        obj = s->active;
        app_add_armature(app);
        arm = s->active;
        // the mesh selected, the armature active: Ctrl+P > With Voxel Bind
        app_set_object_selection(app, obj, false);
        app_set_object_selection(app, arm, true);
        app_parent_set(app, PARENT_OP_ARM_VOXEL);
        Mesh* m = &s->meshes[s->objects[obj].mesh];
        float worst = 0.0f;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            float sum = 0.0f;
            for (int g = 0; g < m->vgroup_count; g++) sum += m->vgroups[g].w[v];
            worst = fmaxf(worst, fabsf(sum - 1.0f));
        }
        bool ok = s->objects[obj].deform_modifier && s->objects[obj].deform_armature == arm && m->vgroup_count == 1 && worst < 1e-3f;
        if (!ok) bad++;
        sm_log("skinlayers: Definir pai > Com voxel bind: %d grupo(s), a soma dos pesos foge de 1 em %.1e%s", m->vgroup_count, worst, ok ? "" : "  ERRADO");
        stage = 1;
        return true;
    }
    if (stage == 1) {
        app_set_object_selection(app, obj, false);
        Mesh* m = &s->meshes[s->objects[obj].mesh];
        int pos0 = app->undo_pos;
        app_skin_layers_enable(app, true);
        app_skin_layer_add(app);
        int g = mesh_vgroup_add(m, "extra");
        undo_push(app, "skinlayers: grupo extra");
        app_set_mode(app, MODE_WEIGHT_PAINT);
        int r = ui_op_run(app, "paint.weight_set weight=0.5", 'm'); // the Weights menu's Set Weight: into the active layer
        m = &s->meshes[s->objects[obj].mesh];
        float base0 = skin_layer_weight(m, 0, 0, 0), top = skin_layer_weight(m, 1, g, 0), res_b = m->vgroups[0].w[0], res_e = m->vgroups[g].w[0];
        bool ok = skin_layers_on(m) && m->skl->count == 2 && r == OP_DONE && fabsf(base0 - 1.0f) < 1e-3f && fabsf(top - 0.5f) < 1e-6f &&
                  fabsf(res_e - 0.5f) < 1e-5f && fabsf(res_b - 0.5f) < 1e-3f;
        if (!ok) bad++;
        sm_log("skinlayers: camadas ligadas, camada nova; Definir peso 0,5 pelo menu Pesos: a camada ativa ficou com %.2f, a base segue %.2f, o resultado é %.2f / %.2f%s",
               top, base0, res_e, res_b, ok ? "" : "  ERRADO");
        app_skin_layer_opacity(app, 1, 0.5f, true);
        m = &s->meshes[s->objects[obj].mesh];
        bool ok2 = fabsf(m->vgroups[g].w[0] - 0.25f) < 1e-5f && fabsf(m->vgroups[0].w[0] - 0.75f) < 1e-3f;
        if (!ok2) bad++;
        sm_log("skinlayers: opacidade 0,5 na camada de cima: resultado %.2f / %.2f%s", m->vgroups[g].w[0], m->vgroups[0].w[0], ok2 ? "" : "  ERRADO");
        // a locked group: the operator does not change it
        skin_layer_set_active(m, 0);
        m->vgroup_active = 0;
        app_skin_group_lock(app, 0, true);
        float before = skin_layer_weight(m, 0, 0, 0);
        ui_op_run(app, "paint.weight_set weight=0.1", 'm');
        m = &s->meshes[s->objects[obj].mesh];
        bool ok3 = skin_group_locked(m, 0) && skin_layer_weight(m, 0, 0, 0) == before;
        if (!ok3) bad++;
        sm_log("skinlayers: grupo travado: Definir peso não mexe nele (%.2f)%s", skin_layer_weight(m, 0, 0, 0), ok3 ? "" : "  ERRADO");
        // undo everything since the layers were turned on: the mesh has no layers again
        int steps = app->undo_pos - pos0;
        sm_back_to_object(app);
        app_undo_goto(app, pos0);
        m = &s->meshes[s->objects[obj].mesh];
        bool ok4 = !skin_layers_on(m) && !skin_group_locked(m, 0) && m->vgroup_count == 1 && fabsf(m->vgroups[0].w[0] - 1.0f) < 1e-3f;
        if (!ok4) bad++;
        sm_log("skinlayers: %d passos desfeitos: a malha volta a não ter camadas nem travas, com o peso do voxel bind (%.2f)%s", steps, m->vgroups[0].w[0],
               ok4 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "skinlayers: FALHOU (%d coisa(s) fora do esperado)" : "skinlayers: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=poseinterp (plan item I22): correctives by pose in the running program. A ball with a two-bone
// armature (voxel bind), posed; the panel's functions make the copy to sculpt, the copy is changed, Apply turns the
// difference into a shape key and stores the pose in the interpolator; back at rest the key is 0 and in the pose it
// is 1 with the mesh as sculpted; undo takes everything back. The last line says "poseinterp: OK" or "FALHOU".
#include "app_poseinterp.h"
#include "pose_interp.h"

static bool poseinterp_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, obj, arm;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        obj = s->active;
        app_add_armature(app);
        arm = s->active;
        Armature* a = object_armature(s, &s->objects[arm]);
        int up = armature_add_bone(a, "upper", v3(0, 0, -1), v3(0, 0, 0));
        armature_set_bone_parent(a, 0, up, true);
        a->bones[up].deform = true;
        a->active = 0;
        armature_update(a);
        app_set_object_selection(app, obj, false);
        app_set_object_selection(app, arm, true);
        app_parent_set(app, PARENT_OP_ARM_VOXEL);
        // the pose, then an interpolator on the mesh with the armature's active bone
        a = object_armature(s, &s->objects[arm]);
        quat_from_axis_angle(v3(1, 0, 0), 1.1f, a->bones[0].quat);
        a->revision++;
        app_set_object_selection(app, obj, false);
        app_evaluate(app);
        undo_push(app, "poseinterp: pose");
        app_pin_add(app);
        bool ok = s->rig.interp_count == 1 && s->rig.interps[0].object == obj && s->rig.interps[0].bone_count == 1;
        if (!ok) bad++;
        sm_log("poseinterp: malha com 2 ossos (voxel bind), posada; interpolador novo com o osso ativo (%d osso(s))%s", s->rig.interp_count ? s->rig.interps[0].bone_count : 0,
               ok ? "" : "  ERRADO");
        stage = 1;
        return true;
    }
    if (stage == 1) {
        int pos0 = app->undo_pos;
        Mesh* m = &s->meshes[s->objects[obj].mesh];
        uint32_t nv = m->vert_count;
        app_corrective_sculpt_copy(app);
        int copy = s->active;
        Mesh* cm = copy != obj && s->objects[copy].type == OBJ_MESH ? &s->meshes[s->objects[copy].mesh] : NULL;
        const Mesh* posed = object_eval_mesh(s, &s->objects[obj]);
        float worst = 0.0f;
        for (uint32_t v = 0; cm && cm->vert_count == nv && v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(cm->co[v], posed->co[v])));
        bool ok = cm && cm->vert_count == nv && worst < 1e-5f && s->objects[copy].deform_armature < 0 && !cm->sk && pose_interps_of(s, copy, NULL, 0) == 0;
        if (!ok) bad++;
        sm_log("poseinterp: cópia para esculpir %s: %u vértices, a %.1e m da malha posada, sem Armature nem chaves%s", cm ? s->objects[copy].name : "?", cm ? cm->vert_count : 0,
               worst, ok ? "" : "  ERRADO");
        if (!cm) {
            sm_log("poseinterp: FALHOU (sem cópia)");
            stage = 0;
            return false;
        }
        // "sculpt": the copy's vertices near the joint pushed out
        vec3* want = malloc(sizeof *want * nv);
        for (uint32_t v = 0; v < nv; v++) {
            float near = clampf(1.0f - fabsf(m->co[v].z) / 0.5f, 0.0f, 1.0f);
            cm->co[v] = v3_add(cm->co[v], v3_scale(v3_norm(cm->co[v]), 0.1f * near));
            want[v] = cm->co[v];
        }
        mesh_update_positions(cm);
        cm->revision++;
        undo_push(app, "poseinterp: escultura");
        // the sculpted copy selected, the character active: Apply
        app_set_object_selection(app, copy, false);
        app_set_object_selection(app, obj, true);
        app_corrective_apply(app);
        m = &s->meshes[s->objects[obj].mesh];
        int k = m->sk ? m->sk->count - 1 : -1;
        const PoseInterp* pi = &s->rig.interps[0];
        posed = object_eval_mesh(s, &s->objects[obj]);
        worst = 0.0f;
        for (uint32_t v = 0; v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(posed->co[v], want[v])));
        float at_pose = k > 0 ? m->sk->keys[k].value : -1.0f;
        bool ok2 = k > 0 && pi->pose_count == 2 && fabsf(at_pose - 1.0f) < 1e-3f && worst < 1e-4f;
        if (!ok2) bad++;
        sm_log("poseinterp: Aplicar como corretiva: chave %s, %d pose(s) no interpolador (neutra e a da chave); na pose a chave vale %.3f e a malha fica a %.1e m da "
               "escultura%s", k > 0 ? m->sk->keys[k].name : "?", pi->pose_count, at_pose, worst, ok2 ? "" : "  ERRADO");
        free(want);
        // back at rest: the key goes to 0; halfway: in between
        Armature* a = object_armature(s, &s->objects[arm]);
        quat_from_axis_angle(v3(1, 0, 0), 0.0f, a->bones[0].quat);
        a->revision++;
        app_evaluate(app);
        float at_rest = m->sk->keys[k].value;
        quat_from_axis_angle(v3(1, 0, 0), 0.55f, a->bones[0].quat);
        a->revision++;
        app_evaluate(app);
        float mid = m->sk->keys[k].value;
        bool ok3 = at_rest < 1e-3f && mid > 0.1f && mid < 0.9f;
        if (!ok3) bad++;
        sm_log("poseinterp: em repouso a chave vale %.3f, a meio caminho %.3f%s", at_rest, mid, ok3 ? "" : "  ERRADO");
        // undo back to before the copy: no key, no poses
        int steps = app->undo_pos - pos0;
        app_undo_goto(app, pos0);
        m = &s->meshes[s->objects[obj].mesh];
        bool ok4 = (!m->sk || m->sk->count <= 1) && s->rig.interp_count == 1 && s->rig.interps[0].pose_count == 0;
        if (!ok4) bad++;
        sm_log("poseinterp: %d passos desfeitos: %d chave(s), %d interpolador(es), %d pose(s)%s", steps, m->sk ? m->sk->count : 0, s->rig.interp_count,
               s->rig.interp_count ? s->rig.interps[0].pose_count : 0, ok4 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "poseinterp: FALHOU (%d coisa(s) fora do esperado)" : "poseinterp: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=lipsync (plan item I16): lip sync in the running program. A made-up sound of "mapa" (a hum, a vowel,
// a gap, a vowel) is written to a WAV file; the panel's function turns it and the word into keys on the active mesh:
// the viseme keys are made, the lips are closed at the hum and at the gap, the mouth is open at the vowels when the
// timeline is moved there; one undo step takes the keys and the shape keys away. Ends "lipsync: OK" or "FALHOU".
#include "app_lipsync.h"
#include "audio.h"
#include "shapekey.h"

static void lss_tone(float* x, int rate, float t0, float t1, float amp, bool vowel) {
    for (int i = (int)(t0 * (float)rate); i < (int)(t1 * (float)rate); i++) {
        float t = (float)i / (float)rate, v = 0.0f;
        float fade = fminf(1.0f, fminf((t - t0) / 0.015f, (t1 - t) / 0.015f));
        for (int h = 1; h <= (vowel ? 24 : 3); h++) { // a voice at 140 Hz: the vowel has the resonances of an "a" (750 and 1300 Hz)
            float hz = 140.0f * (float)h;
            float g = vowel ? expf(-0.5f * powf((hz - 750.0f) / 180.0f, 2.0f)) + 0.6f * expf(-0.5f * powf((hz - 1300.0f) / 200.0f, 2.0f)) + 0.05f : 1.0f / (float)h;
            v += g * sinf(6.2831853f * hz * t);
        }
        x[i] = amp * fade * v;
    }
}

static bool lipsync_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, obj;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        obj = s->active;
        stage = 1;
        return true;
    }
    if (stage == 1) {
        const int rate = 16000;
        const float len = 1.0f;
        float* x = calloc((size_t)((float)rate * len), sizeof *x);
        // m: 0.10 to 0.19; a: 0.19 to 0.37; p (closed): 0.37 to 0.46; a: 0.46 to 0.66
        lss_tone(x, rate, 0.10f, 0.19f, 0.08f, false);
        lss_tone(x, rate, 0.19f, 0.37f, 0.25f, true);
        lss_tone(x, rate, 0.46f, 0.66f, 0.25f, true);
        const char* path = "smoke_lipsync.wav";
        char err[128] = "";
        bool wrote = audio_write_wav(path, x, (int64_t)((float)rate * len), 1, rate, AUDIO_WAV_S16, err, sizeof err);
        free(x);
        int pos0 = app->undo_pos;
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        LipSyncReport rep;
        bool ran = wrote && app_lipsync_run(app, path, "mapa", 1.0f, 1.0f, &rep);
        remove(path);
        Mesh* m = &s->meshes[s->objects[obj].mesh];
        int kpp = shapekey_find(m, "viseme_PP"), kaa = shapekey_find(m, "viseme_aa");
        bool ok = ran && rep.phonemes == 4 && rep.created == 2 && rep.shapes == 2 && rep.keys >= 6 && kpp > 0 && kaa > 0 && app->undo_pos == pos0 + 1;
        if (!ok) bad++;
        sm_log("lipsync: \"mapa\" num som de %.1f s: %d fonemas, %d keys em %d shape keys (%d criadas), %.1f ms para alinhar, um passo de desfazer%s%s", rep.seconds,
               rep.phonemes, rep.keys, rep.shapes, rep.created, rep.align_ms, ok ? "" : "  ERRADO ", err);
        if (kpp > 0 && kaa > 0) {
            // the timeline moved to the middle of each sound: the keys drive the shape key values
            float at[4] = { 0.145f, 0.28f, 0.415f, 0.56f }, pp[4], aa[4];
            for (int k = 0; k < 4; k++) {
                app_set_frame(app, (int)lroundf(1.0f + at[k] * fps));
                app_evaluate(app);
                pp[k] = m->sk->keys[kpp].value, aa[k] = m->sk->keys[kaa].value;
            }
            bool ok2 = pp[0] > 0.6f && aa[1] > 0.6f && pp[2] > 0.6f && aa[3] > 0.6f && aa[0] < 0.5f && pp[1] < 0.5f && pp[3] < 0.5f;
            if (!ok2) bad++;
            sm_log("lipsync: no meio do m, do a, do p e do a: lábios fechados %.2f %.2f %.2f %.2f; boca aberta %.2f %.2f %.2f %.2f%s", pp[0], pp[1], pp[2], pp[3], aa[0],
                   aa[1], aa[2], aa[3], ok2 ? "" : "  ERRADO");
        }
        app_undo_goto(app, pos0);
        m = &s->meshes[s->objects[obj].mesh];
        bool ok3 = !m->sk || shapekey_find(m, "viseme_PP") <= 0;
        if (!ok3) bad++;
        sm_log("lipsync: desfeito: as chaves de visema e as keys saem%s", ok3 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "lipsync: FALHOU (%d coisa(s) fora do esperado)" : "lipsync: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// The optional Pose by dragging tool in the running program (plan items AM5, AM6, AM31, AM30): TLENDER_SMOKE=f2drag...
#include "app_smoke_posedrag.inl"
#include "app_smoke_rigout.inl" // TLENDER_SMOKE=f2rigout (AM6)
#include "app_smoke_posemodes.inl" // TLENDER_SMOKE=f2picker (AM31), f2modes (AM30)

// TLENDER_SMOKE=shots (plan item P4): the shots in the running program. Two cameras and three shots made by the
// panel's functions; with the timeline moved, the render camera is the camera of the shot at that frame; the scene
// saved to a temporary file, the queue file is written with the shots; undo takes the shots away. Ends "shots: OK" or
// "shots: FALHOU".
#include "app_shots.h"
#include "shots.h"

static bool shots_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_camera(app);
        int cam_a = s->object_count - 1;
        app_add_camera(app);
        int cam_b = s->object_count - 1;
        int pos0 = app->undo_pos;
        app_set_object_selection(app, cam_a, false);
        app_shot_add(app);
        app_set_object_selection(app, cam_b, false);
        app_shot_add(app);
        app_set_object_selection(app, cam_a, false);
        app_shot_add(app);
        const ShotList* l = s->shots;
        bool ok = l && l->count == 3 && app->undo_pos == pos0 + 3 && l->shots[1].start == l->shots[0].end + 1 && l->shots[1].end - l->shots[1].start == 47;
        if (!ok) bad++;
        sm_log("shots: 3 shots pelas funções do painel (%d a %d, %d a %d, %d a %d), 3 passos de desfazer%s", l ? l->shots[0].start : 0, l ? l->shots[0].end : 0,
               l ? l->shots[1].start : 0, l ? l->shots[1].end : 0, l ? l->shots[2].start : 0, l ? l->shots[2].end : 0, ok ? "" : "  ERRADO");
        if (l && l->count == 3) {
            int cams[3];
            for (int i = 0; i < 3; i++) {
                app_shot_goto(app, i);
                app_evaluate(app);
                cams[i] = render_find_camera(s);
            }
            bool ok2 = cams[0] == cam_a && cams[1] == cam_b && cams[2] == cam_a && s->frame_current == l->shots[2].start;
            if (!ok2) bad++;
            sm_log("shots: indo a cada shot a câmera do render é %s, %s, %s%s", s->objects[cams[0]].name, s->objects[cams[1]].name, s->objects[cams[2]].name,
                   ok2 ? "" : "  ERRADO");
            app_shots_set_use(app, false);
            app_shot_goto(app, 1);
            bool ok3 = render_find_camera(s) != cam_b || s->active == cam_b;
            app_shots_set_use(app, true);
            if (!ok3) bad++;
            // the queue file (the scene needs a file: a temporary one, the program's own path restored after)
            char keep[TL_PATH_MAX], queue[TL_PATH_MAX + 32] = "";
            snprintf(keep, sizeof keep, "%s", app->filepath);
            const char* tmp = getenv("TEMP");
            snprintf(app->filepath, sizeof app->filepath, "%s/tlender_smoke_shots.tlend", tmp ? tmp : ".");
            bool wrote = app_shots_write_queue(app, 4, true, queue, sizeof queue);
            char line[1600] = "", first[200] = "";
            FILE* f = wrote ? tl_fopen(queue, "r") : NULL;
            if (f) {
                if (fgets(first, sizeof first, f)) (void)fgets(line, sizeof line, f);
                fclose(f);
                remove(queue);
            }
            snprintf(app->filepath, sizeof app->filepath, "%s", keep);
            bool ok4 = wrote && strstr(line, "--render") && strstr(line, "--shots") && strstr(line, "--accum 4") && strstr(line, "--video \"//tlender_smoke_shots.mp4\"");
            if (!ok4) bad++;
            sm_log("shots: fila gravada: %s%s", line[0] ? "--render ... --shots --accum 4 --video //tlender_smoke_shots.mp4" : "(vazia)", ok4 ? "" : "  ERRADO");
        }
        app_undo_goto(app, pos0);
        bool ok5 = !s->shots || s->shots->count == 0;
        if (!ok5) bad++;
        sm_log("shots: desfeito: a cena volta a não ter shots%s", ok5 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "shots: FALHOU (%d coisa(s) fora do esperado)" : "shots: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=takes (plan item I37): the takes in the running program. A sphere with a material of its own, a take
// made by the panel's function (it captures the material and the camera), the sphere's material changed back, the take
// applied (the material and the render camera come back with it), a shot that picks the take; undo takes everything
// away. Ends "takes: OK" or "takes: FALHOU".
#include "app_takes.h"
#include "takes.h"

static bool takes_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        int obj = s->active;
        app_add_camera(app);
        int cam = s->object_count - 1;
        int mat = scene_add_material(s, "TakeVermelho");
        int before = s->objects[obj].mat_slots[0];
        undo_push(app, "takes: cena");
        int pos0 = app->undo_pos;
        // the variation: the sphere with the new material, filmed by the new camera
        object_set_material(&s->objects[obj], mat);
        app_set_object_selection(app, cam, false);
        app_set_object_selection(app, obj, true);
        s->active = cam; // the camera active, the sphere selected too
        app_take_add(app);
        const TakeList* l = s->takes;
        bool ok = l && l->count == 1 && strcmp(l->takes[0].camera, s->objects[cam].name) == 0 && l->takes[0].ov_count >= 2;
        if (!ok) bad++;
        sm_log("takes: take novo pelo painel: câmera %s, %d ajuste(s)%s", l && l->count ? l->takes[0].camera : "?", l && l->count ? l->takes[0].ov_count : 0, ok ? "" : "  ERRADO");
        // the scene back to the main version, then the take applied
        s->objects[obj].mat_slots[0] = before;
        app_set_object_selection(app, obj, false);
        int usual = render_find_camera(s);
        app_take_apply(app, 0);
        bool ok2 = s->objects[obj].mat_slots[0] == mat && render_find_camera(s) == cam && s->takes->applied == 0;
        if (!ok2) bad++;
        sm_log("takes: aplicar o take: o material volta a ser %s e a câmera do render passa de %s para %s%s", s->materials[s->objects[obj].mat_slots[0]].name,
               usual >= 0 ? s->objects[usual].name : "?", s->objects[render_find_camera(s)].name, ok2 ? "" : "  ERRADO");
        // a shot picks the take
        app_shot_add(app);
        app_shot_set_take(app, 0, 0);
        bool ok3 = s->shots && s->shots->count == 1 && strcmp(s->shots->shots[0].take, s->takes->takes[0].name) == 0;
        app_take_rename(app, 0, "Variante");
        ok3 = ok3 && strcmp(s->shots->shots[0].take, "Variante") == 0;
        if (!ok3) bad++;
        sm_log("takes: o shot escolhe o take e acompanha quando o take muda de nome (%s)%s", s->shots ? s->shots->shots[0].take : "?", ok3 ? "" : "  ERRADO");
        app_undo_goto(app, pos0);
        bool ok4 = (!s->takes || s->takes->count == 0) && (!s->shots || s->shots->count == 0);
        if (!ok4) bad++;
        sm_log("takes: desfeito: a cena volta a não ter takes nem shots%s", ok4 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "takes: FALHOU (%d coisa(s) fora do esperado)" : "takes: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=episode (plan item I49): the episode panel in the running program. An episode's folder made in the
// temporary folder with the series' layout (layouts, previews, animation versions, playblasts); the window is opened
// on it and drawn; it lists the scenes with their states; the folder is the same after it (no file more, none less,
// none changed). Ends "episode: OK" or "episode: FALHOU".
#include "episode.h"
#include "platform_files.h"

typedef struct EpsSum {
    unsigned hash;
    int files;
} EpsSum;

static void eps_sum_fn(void* user, const TlDirEntry* d) {
    EpsSum* s = user;
    for (const char* p = d->name; *p; p++) s->hash = (s->hash ^ (unsigned char)*p) * 16777619u;
    s->hash = (s->hash ^ (unsigned)d->size) * 16777619u;
    s->hash = (s->hash ^ (unsigned)d->mtime) * 16777619u;
    s->files++;
}

static EpsSum eps_sum(const char* ep) {
    EpsSum s = { 2166136261u, 0 };
    static const char* const sub[4] = { "", "/Shots", "/Preview", "/Animacao" };
    for (int k = 0; k < 4; k++) {
        char dir[1300];
        snprintf(dir, sizeof dir, "%s%s", ep, sub[k]);
        tl_dir_walk(dir, eps_sum_fn, &s);
    }
    return s;
}

static void eps_touch(const char* dir, const char* name) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = tl_fopen(path, "wb");
    if (f) fputs("x", f), fclose(f);
}

static bool episode_step(App* app, int step) {
    (void)step;
    static int stage, bad, frames;
    static char root[900], ep[1100];
    static EpsSum before;
    if (stage == 0) {
        bad = 0;
        const char* tmp = getenv("TEMP");
        snprintf(root, sizeof root, "%s/tlender_smoke_serie", tmp ? tmp : ".");
        for (char* q = root; *q; q++)
            if (*q == '\\') *q = '/';
        tl_remove_tree(root);
        snprintf(ep, sizeof ep, "%s/2026/7", root);
        char dir[1300];
        snprintf(dir, sizeof dir, "%s/Shots", ep), tl_make_dirs(dir);
        eps_touch(dir, "Scene_01.blend"), eps_touch(dir, "Scene_02.blend"), eps_touch(dir, "Scene_03.blend"), eps_touch(dir, "Scene_01.blend1"), eps_touch(dir, "Base.blend");
        snprintf(dir, sizeof dir, "%s/Preview", ep), tl_make_dirs(dir);
        eps_touch(dir, "Scene_01.mp4"), eps_touch(dir, "Scene_02.mp4"), eps_touch(dir, "07_Layout.mp4");
        snprintf(dir, sizeof dir, "%s/Animacao", ep), tl_make_dirs(dir);
        eps_touch(dir, "Scene_01_v01.blend"), eps_touch(dir, "Scene_01_v02.blend"), eps_touch(dir, "Scene_01_v02_playblast_completo.mp4");
        eps_touch(ep, "07_Roteiro.docx");
        before = eps_sum(ep);
        ui_episode_set_root(root, 2026, 7);
        ui_episode_open(app);
        frames = 0;
        stage = 1;
        return true;
    }
    if (stage == 1) {
        if (++frames < 6) return true; // the window is drawn a few frames
        int blast = 0;
        bool open = false;
        int shots = ui_episode_shot_count(&blast, &open);
        EpsSum after = eps_sum(ep);
        bool ok = open && shots == 3 && blast == 1 && after.files == before.files && after.hash == before.hash;
        if (!ok) bad++;
        sm_log("episode: janela aberta num episódio de teste: %d cenas, %d com playblast da última versão; a pasta do episódio tem os mesmos %d arquivos, iguais%s", shots, blast,
               after.files, ok ? "" : "  ERRADO");
        ui_episode_close();
        tl_remove_tree(root);
        sm_log(bad ? "episode: FALHOU (%d coisa(s) fora do esperado)" : "episode: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=refs (plan item I46): references with namespaces in the running program. A small character file is
// written to the temporary folder; the Link operation of the program references it twice under two namespaces; the
// scene has both sets of objects, each named with its prefix; a second link without a namespace is refused; undo takes
// the references away. Ends "refs: OK" or "refs: FALHOU".
#include "pipeline.h"

static bool refs_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, waited;
    static char lib[1100];
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        const char* tmp = getenv("TEMP");
        snprintf(lib, sizeof lib, "%s/tlender_smoke_ref.tlend", tmp ? tmp : ".");
        for (char* q = lib; *q; q++)
            if (*q == '\\') *q = '/';
        static Scene ls;
        scene_init_empty(&ls);
        int b = scene_add_primitive(&ls, PRIM_UV_SPHERE, v3(0, 0, 1));
        scene_rename_object(&ls, b, "Corpo");
        int m = scene_add_material(&ls, "Pele");
        object_set_material(&ls.objects[b], m);
        View3D v;
        view3d_init(&v);
        char err[200] = "";
        bool saved = scene_save_file(&ls, &v, lib, err, sizeof err);
        scene_clear(&ls);
        PipeLinkOptions o;
        pipe_link_options_default(&o, PIPE_ROLE_GENERAL, PIPE_ROLE_GENERAL);
        o.relative = false;
        o.proxy = false;
        snprintf(o.ns, sizeof o.ns, "heroi");
        bool l1 = saved && app_pipeline_link(app, lib, &o);
        if (!l1) {
            sm_log("refs: FALHOU (o primeiro link não entrou: %s%s)", err, app->status);
            remove(lib);
            return false;
        }
        waited = 0;
        stage = 1;
        return true;
    }
    if (stage == 1 || stage == 2) { // the link runs as a task: wait for its objects
        const char* want = stage == 1 ? "heroi:Corpo" : "vilao:Corpo";
        int found = -1;
        for (int i = 0; i < s->object_count; i++)
            if (strcmp(s->objects[i].name, want) == 0) found = i;
        if (found < 0 && ++waited < 600) return true;
        if (found < 0) {
            bad++;
            sm_log("refs: %s não apareceu  ERRADO", want);
        }
        if (stage == 1) {
            PipeLinkOptions o;
            pipe_link_options_default(&o, PIPE_ROLE_GENERAL, PIPE_ROLE_GENERAL);
            o.relative = false;
            o.proxy = false;
            snprintf(o.ns, sizeof o.ns, "vilao");
            app_pipeline_link(app, lib, &o);
            waited = 0;
            stage = 2;
            return true;
        }
        int libs = s->pipe ? s->pipe->lib_count : 0;
        int h = -1, vl = -1, mh = -1, mv = -1;
        for (int i = 0; i < s->object_count; i++) {
            if (strcmp(s->objects[i].name, "heroi:Corpo") == 0) h = i;
            if (strcmp(s->objects[i].name, "vilao:Corpo") == 0) vl = i;
        }
        for (int i = 0; i < s->material_count; i++) {
            if (strcmp(s->materials[i].name, "heroi:Pele") == 0) mh = i;
            if (strcmp(s->materials[i].name, "vilao:Pele") == 0) mv = i;
        }
        bool ok = libs == 2 && h >= 0 && vl >= 0 && mh >= 0 && mv >= 0 && s->objects[h].mesh != s->objects[vl].mesh && strcmp(s->pipe->libs[0].ns, "heroi") == 0 &&
                  strcmp(s->pipe->libs[1].ns, "vilao") == 0;
        if (!ok) bad++;
        sm_log("refs: o mesmo arquivo ligado duas vezes pelo programa: %d referências, heroi:Corpo e vilao:Corpo com malhas próprias, materiais heroi:Pele e vilao:Pele%s", libs,
               ok ? "" : "  ERRADO");
        // again without a namespace: refused by the link itself
        PipeLinkOptions o;
        pipe_link_options_default(&o, PIPE_ROLE_GENERAL, PIPE_ROLE_GENERAL);
        o.relative = false;
        char err[256] = "";
        PipeEnv env = { .scene_path = app->filepath[0] ? app->filepath : NULL };
        int again = pipeline_link(s, &env, lib, &o, err, sizeof err);
        bool ok2 = again < 0 && err[0] && s->pipe->lib_count == 2;
        if (!ok2) bad++;
        sm_log("refs: de novo sem namespace: recusado%s", ok2 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        bool ok3 = !s->pipe || s->pipe->lib_count == 0;
        if (!ok3) bad++;
        sm_log("refs: desfeito: a cena volta a não ter referências%s", ok3 ? "" : "  ERRADO");
        remove(lib);
        sm_log(bad ? "refs: FALHOU (%d coisa(s) fora do esperado)" : "refs: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    return false;
}

// TLENDER_SMOKE=f2simb (plan items S35, S9, S11 and S31: simulation and VFX, part B), in the running program by the
// functions the panels call (no system input). The last line says "f2simb: OK" or "f2simb: FALHOU".
// S35: a smoke domain simulated for 12 frames; "Simulações e instâncias" of Render > Motion Blur turned on as the
// checkbox does; the render's scene must then carry the gas velocity and the shutter's span, and F12 must finish.
// S9: the "Explosão aérea" preset played 16 frames without and with Disturbance (the gas must be more broken up), then
// the look's gain, which must change the render's grids without a new simulation.
// S11: the "Fogueira" preset with a character beside it and a second lamp (the viewport's smoke lit by both); "Luz do
// fogo" turned on and F12 in the Real-Time engine, whose conversion must make the fire's lights.
// S31: "Faixas toon" on the campfire (the render's grids and the viewport in bands, no new simulation), the magic
// trail quick effect on an animated ball (played 24 frames) and the "Luz divina" light preset.
#include "kernel/kernel_types.h"
#include "render.h"
#include "sim.h"
#include "smoke_presets.h"
#include "rt_engine.h"
#include "anim.h"
#include "app_lighting.h"
#include "light.h"

static int f2sb_int(const float* f, int i) {
    int v;
    memcpy(&v, &f[i], sizeof v);
    return v;
}

// The render's scene as F12 builds it: the number of grid records and the shutter's span for what moves by a velocity.
static bool f2sb_render_scene(Scene* s, int* grids, float* span) {
    RenderScene rs;
    char err[200] = "";
    if (!render_scene_build_ex(s, NULL, 1, &rs, err, sizeof err)) return false;
    *grids = f2sb_int(rs.kfloats, KD_OFFSET + KD_NUM_GRIDS);
    *span = rs.kfloats[KD_OFFSET + KD_MB_VEL_SPAN];
    render_scene_free(&rs);
    return true;
}

#define UNDO_F2SB_DOMAIN "f2simb: ajustes do domínio"

static double f2sb_total(const VolumeGridSet* set, const char* name) {
    const VolumeGrid* g = set ? volume_set_find(set, name) : NULL;
    double t = 0.0;
    for (int l = 0; g && l < g->leaf_count; l++)
        for (int v = 0; v < VG_LEAF_VOXELS; v++) t += g->leaves[l].values[v];
    return t;
}

// How broken up the gas of a domain is: the energy of what the mean of the 6 neighbors takes away from the density,
// over the density's energy (the voxels inside their bricks).
static double f2sb_edge_detail(Scene* s, int dom) {
    const VolumeGridSet* set = volume_object_grids(s, dom);
    const VolumeGrid* g = set ? volume_set_find(set, "density") : NULL;
    double hf = 0.0, en = 0.0;
    for (int l = 0; g && l < g->leaf_count; l++) {
        const float* v = g->leaves[l].values;
        for (int k = 1; k < 7; k++)
            for (int j = 1; j < 7; j++)
                for (int i = 1; i < 7; i++) {
                    int c = i + 8 * (j + 8 * k);
                    double m = (v[c - 1] + v[c + 1] + v[c - 8] + v[c + 8] + v[c - 64] + v[c + 64]) / 6.0, d = v[c] - m;
                    hf += d * d;
                    en += (double)v[c] * v[c];
                }
    }
    return en > 0.0 ? hf / en : 0.0;
}

static bool f2simb_step(App* app, int step) {
    static int bad, base_pos, dom, stage, s9_dom, s9_frame, s11_dom, s11_frame, s31_trail, s31_frame;
    static double t0, s9_hf[2];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0, stage = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3(0, 0, 1.0f), v3(2, 2, 2));
        VolumeData* v = object_volume(s, &s->objects[dom]);
        v->smoke.voxel_size = 0.0625f;
        v->smoke.frame_start = 1;
        v->smoke.frame_end = 40;
        Object* e = scene_new_object(s, OBJ_EMPTY, "F2SBEmitter", v3(0, 0, 0.3f));
        e->scale = v3(0.2f, 0.2f, 0.2f);
        smoke_object_defaults(&e->smoke);
        e->smoke.emit = true;
        e->smoke.shape = SMOKE_SHAPE_SPHERE;
        scene_update_world(s);
        undo_push(app, "f2simb: fumaça");
        app_set_frame(app, 1);
        app_evaluate(app);
        sm_log("f2simb: S35: domínio de fumaça e emissor");
        return true;
    }
    if (step >= 1 && step <= 12) { // the timeline plays
        app_set_frame(app, 1 + step);
        app_evaluate(app);
        return true;
    }
    if (step == 13) {
        int g0 = 0, g1 = 0;
        float sp0 = 0.0f, sp1 = 0.0f;
        s->render.motion_blur = true;
        s->render.mb_shutter = 1.0f;
        undo_push(app, "f2simb: desfoque de movimento");
        bool ok = f2sb_render_scene(s, &g0, &sp0);
        s->render.mb_extra = true; // Render > Desfoque de movimento > Simulações e instâncias
        undo_push(app, "Desfoque de simulações e instâncias");
        ok = ok && f2sb_render_scene(s, &g1, &sp1);
        bool right = ok && g0 >= 1 && sp0 == 0.0f && g1 == g0 + 1 && fabsf(sp1 - 1.0f / (s->fps > 0.0f ? s->fps : 24.0f)) < 1e-5f;
        if (!right) bad++;
        sm_log("f2simb: S35: cena do render sem a opção: %d grades, obturador das velocidades %.4f s; com a opção: %d grades (a velocity do quadro "
               "vivo), %.4f s%s",
               g0, sp0, g1, sp1, right ? "" : "  ERRADO");
        s->render.res_x = 160, s->render.res_y = 90, s->render.res_percent = 100;
        s->render.samples = 16;
        s->render.denoise = 0;
        t0 = tl_time_seconds();
        app_render_start(app);
        stage = 1;
        return true;
    }
    if (stage == 1) { // F12 with the option to the end
        if (app_render_running(app) && tl_time_seconds() - t0 < 180.0) return true;
        bool done = !app_render_running(app) && app->render_pixels > 0;
        if (!done) bad++;
        sm_log("f2simb: S35: F12 com o desfoque das simulações terminou em %.1f s%s", tl_time_seconds() - t0, done ? "" : "  ERRADO");
        stage = 2;
        return true;
    }
    if (stage == 2) { // S9: the explosion preset, as Add > Simulation makes it, with Disturbance on (the panel's fields)
        s9_dom = smoke_preset_apply(s, smoke_preset_find("aerial_explosion_1"), v3(12, 0, 0), NULL);
        VolumeData* v = s9_dom >= 0 ? object_volume(s, &s->objects[s9_dom]) : NULL;
        if (!v) {
            bad++;
            sm_log("f2simb: S9: a predefinição Explosão aérea não foi criada  ERRADO");
            stage = 5;
            return true;
        }
        v->smoke.max_resolution = 48; // (a light grid for the test)
        v->smoke.voxel_size = 1e-4f;
        // the whole domain: with the adaptive one this preset loses its smoke around frame 15 (found in S9, older than it),
        // and the comparison would measure that instead of the shaping
        v->smoke.adaptive = false;
        v->revision++;
        undo_push(app, "f2simb: explosão");
        s9_frame = 1;
        s9_hf[0] = s9_hf[1] = 0.0;
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = 3;
        return true;
    }
    if (stage == 3 || stage == 4) { // the timeline plays 16 frames without, then with Disturbance
        if (s9_frame < 16) {
            app_set_frame(app, ++s9_frame);
            app_evaluate(app);
            return true;
        }
        VolumeData* v = object_volume(s, &s->objects[s9_dom]);
        s9_hf[stage - 3] = f2sb_edge_detail(s, s9_dom);
        if (stage == 3) {
            v->smoke.disturbance = 10.0f; // Turbulência > Perturbação
            v->smoke.disturbance_scale = 3.0f * 8.0f / 48.0f; // 3 voxels
            v->revision++;
            undo_push(app, UNDO_F2SB_DOMAIN);
            app_sim_reset_all(app);
            s9_frame = 1;
            app_set_frame(app, 1);
            app_evaluate(app);
            stage = 4;
            return true;
        }
        bool more = s9_hf[0] > 0.0 && s9_hf[1] > 1.2 * s9_hf[0];
        if (!more) bad++;
        sm_log("f2simb: S9: explosão aérea no quadro 16: detalhe do gás %.5f sem Perturbação e %.5f com (%.2f vezes)%s", s9_hf[0], s9_hf[1],
               s9_hf[0] > 0.0 ? s9_hf[1] / s9_hf[0] : 0.0, more ? "" : "  ERRADO");
        // the look: no new simulation, the render's grids change
        const VolumeGridSet* set = volume_object_grids(s, s9_dom);
        double d0 = f2sb_total(set, "density");
        SimStats st0, st1;
        smoke_sim_domain_stats(s, s9_dom, &st0);
        v->smoke.look_density = 2.0f; // Look pós-simulação > Ganho da fumaça
        undo_push(app, UNDO_F2SB_DOMAIN);
        app_evaluate(app);
        double d1 = f2sb_total(volume_object_grids(s, s9_dom), "density");
        smoke_sim_domain_stats(s, s9_dom, &st1);
        bool look = d0 > 0.0 && fabs(d1 - 2.0 * d0) < 0.01 * d0 && st1.frames_cached == st0.frames_cached;
        if (!look) bad++;
        sm_log("f2simb: S9: look pós-simulação: ganho 2 dobra a fumaça das grades do render (%.1f para %.1f) sem simular de novo (%d quadros "
               "no cache, eram %d)%s",
               d0, d1, st1.frames_cached, st0.frames_cached, look ? "" : "  ERRADO");
        stage = 5;
        return true;
    }
    if (stage == 5) { // S11: the campfire preset, a character beside it and a second lamp; the timeline plays
        s11_dom = smoke_preset_apply(s, smoke_preset_find("campfire"), v3(-12, 0, 0), NULL);
        VolumeData* v = s11_dom >= 0 ? object_volume(s, &s->objects[s11_dom]) : NULL;
        if (!v) {
            bad++;
            sm_log("f2simb: S11: a predefinição Fogueira não foi criada  ERRADO");
            stage = 9;
            return true;
        }
        v->smoke.max_resolution = 48;
        v->smoke.voxel_size = 1e-4f;
        v->revision++;
        int who = scene_add_primitive(s, PRIM_CUBE, v3(-10.6f, 0.4f, 0.75f));
        s->objects[who].scale = v3(0.4f, 0.4f, 0.75f);
        scene_add_light(s, v3(-13.0f, -2.0f, 3.0f));
        scene_add_light(s, v3(-11.0f, 2.5f, 4.0f)); // a second lamp of its own: the startup scene may have none
        scene_update_world(s);
        undo_push(app, "f2simb: fogueira e personagem");
        vec3 dir[4], col[4];
        int nl = volume_view_lights(s, v3(-12, 0, 1), v3(0, 0, 1), dir, col);
        bool two = nl >= 2;
        if (!two) bad++;
        sm_log("f2simb: S11: a fumaça da vista é iluminada por %d luzes da cena%s", nl, two ? "" : "  ERRADO");
        s11_frame = 1;
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = 6;
        return true;
    }
    if (stage == 6) {
        if (s11_frame < 16) {
            app_set_frame(app, ++s11_frame);
            app_evaluate(app);
            return true;
        }
        VolumeData* v = object_volume(s, &s->objects[s11_dom]);
        v->smoke.fire_light = 1.0f; // Luz do fogo > Iluminar a cena
        undo_push(app, UNDO_F2SB_DOMAIN);
        s->render.motion_blur = false;
        s->render.engine = RENDER_ENGINE_REALTIME;
        s->render.res_x = 160, s->render.res_y = 90, s->render.res_percent = 100;
        t0 = tl_time_seconds();
        app_render_start(app);
        stage = 7;
        return true;
    }
    if (stage == 7) { // F12 in the Real-Time engine with the fire's lights
        if (app_render_running(app) && tl_time_seconds() - t0 < 180.0) return true;
        int lights = rt_fire_lights_last();
        bool done = !app_render_running(app) && app->render_pixels > 0 && lights >= 1;
        if (!done) bad++;
        sm_log("f2simb: S11: F12 do Tempo real com a fogueira iluminando a cena: %d luz(es) do fogo, terminou em %.1f s%s", lights,
               tl_time_seconds() - t0, done ? "" : "  ERRADO");
        stage = 9;
        return true;
    }
    if (stage == 9) { // S31: the toon look on the campfire (the panel's field), the magic trail, divine light
        s->render.engine = RENDER_ENGINE_RT;
        VolumeData* v = s11_dom >= 0 && s11_dom < s->object_count ? object_volume(s, &s->objects[s11_dom]) : NULL;
        if (v) {
            SimStats st0, st1;
            smoke_sim_domain_stats(s, s11_dom, &st0);
            v->smoke.look_toon = 3.0f; // Look pós-simulação > Faixas toon
            undo_push(app, UNDO_F2SB_DOMAIN);
            app_evaluate(app);
            const VolumeGridSet* set = volume_object_grids(s, s11_dom);
            const VolumeGrid* fg = set ? volume_set_find(set, "flame") : NULL;
            int levels = 0;
            float seen[8];
            for (int l = 0; fg && l < fg->leaf_count && levels <= 4; l++)
                for (int c = 0; c < VG_LEAF_VOXELS && levels <= 4; c++) {
                    float val = fg->leaves[l].values[c];
                    if (!(val > 0.0f)) continue;
                    bool have = false;
                    for (int k = 0; k < levels && !have; k++) have = fabsf(seen[k] - val) < 1e-5f;
                    if (!have && levels < 8) seen[levels++] = val;
                }
            VolumeDisplay disp;
            bool view = volume_object_display(s, s11_dom, &disp) && disp.toon == 3;
            smoke_sim_domain_stats(s, s11_dom, &st1);
            bool toon = levels >= 1 && levels <= 3 && view && st1.frames_cached == st0.frames_cached;
            if (!toon) bad++;
            sm_log("f2simb: S31: fogo toon com 3 faixas: %d nível(is) de chama nas grades do render, a vista com %d faixas, sem simular de "
                   "novo (%d quadros no cache)%s",
                   levels, disp.toon, st1.frames_cached, toon ? "" : "  ERRADO");
        } else {
            bad++;
            sm_log("f2simb: S31: sem a fogueira para o toon  ERRADO");
        }
        // the magic trail: an animated ball, the quick effect by its function
        int ball = scene_add_uv_sphere(s, 16, 8, 0.15f, v3(-2, 6, 1));
        Action* a = anim_object_action(s, ball, 0, true);
        FCurve* c = a ? action_ensure_curve(a, "", CH_LOC_X, NULL) : NULL;
        if (c) {
            fcurve_insert_ex(c, 1.0f, -2.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
            fcurve_insert_ex(c, 40.0f, 2.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
        }
        int fe = s->frame_end;
        s->frame_end = 40;
        int sel[1] = { ball };
        s31_trail = smoke_magic_trail(s, sel, 1);
        s->frame_end = fe;
        undo_push(app, "Rastro mágico");
        vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
        if (s31_trail >= 0) object_world_bounds(s, &s->objects[s31_trail], &lo, &hi);
        bool trail = s31_trail >= 0 && lo.x < -2.1f && hi.x > 2.1f && s->objects[ball].smoke.emit;
        if (!trail) bad++;
        sm_log("f2simb: S31: rastro mágico: domínio em volta do caminho da animação (x de %.2f a %.2f), o objeto emite%s", lo.x, hi.x,
               trail ? "" : "  ERRADO");
        // divine light: the preset, as the Lighting tab's list adds it
        int before_l = s->object_count;
        app_lighting_add_preset(app, LPRESET_GOD_RAYS);
        int gl = s->object_count - 1;
        bool god = s->object_count == before_l + 1 && s->objects[gl].type == OBJ_LIGHT && s->objects[gl].lx.vol.enabled && s->objects[gl].lx.gobo > 0;
        if (!god) bad++;
        sm_log("f2simb: S31: luz divina: holofote '%s' com volume de luz próprio e gobo%s", god ? s->objects[gl].name : "?", god ? "" : "  ERRADO");
        s31_frame = 1;
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = 10;
        return true;
    }
    if (stage == 10) { // the timeline plays: the trail appears behind the ball
        if (s31_frame < 24) {
            app_set_frame(app, ++s31_frame);
            app_evaluate(app);
            return true;
        }
        double gas = s31_trail >= 0 ? f2sb_total(volume_object_grids(s, s31_trail), "density") + f2sb_total(volume_object_grids(s, s31_trail), "flame") : 0.0;
        bool has = gas > 1.0;
        if (!has) bad++;
        sm_log("f2simb: S31: rastro mágico no quadro 24: gás no domínio %.1f%s", gas, has ? "" : "  ERRADO");
        stage = 11;
        return true;
    }
    sm_back_to_object(app);
    int before = s->object_count;
    app_set_frame(app, 1);
    app_undo_goto(app, base_pos);
    sm_log("f2simb: desfeito até o começo: %d objetos (eram %d com os do teste)", s->object_count, before);
    sm_log(bad ? "f2simb: FALHOU (%d coisa(s) fora do esperado)" : "f2simb: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=text3d (plan item I28): 3D text, Loft and Spline Wrap in the running program, by the menu's functions.
// A 3D text is added and its text changed by the Data panel's function; three circles make a loft; a bar gets a Spline
// Wrap along a curve; undo takes everything away. Ends "text3d: OK" or "text3d: FALHOU".
#include "app_text3d.h"

static bool text3d_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        int t = app_add_text3d(app);
        const Curve* cu = t >= 0 ? object_curve_c(s, &s->objects[t]) : NULL;
        int n0 = cu ? cu->spline_count : 0;
        TextData td;
        if (cu) td = *cu->text;
        snprintf(td.text, sizeof td.text, "Ola mundo");
        bool upd = cu && app_text3d_update(app, &td, true);
        cu = t >= 0 ? object_curve_c(s, &s->objects[t]) : NULL;
        app_evaluate(app);
        const Mesh* m = t >= 0 ? object_eval_mesh(s, &s->objects[t]) : NULL;
        bool ok = cu && upd && n0 > 0 && cu->spline_count > n0 && strcmp(cu->text->text, "Ola mundo") == 0 && m && m->face_count > 100;
        if (!ok) bad++;
        sm_log("text3d: Adicionar > Texto 3D (%d contornos), texto trocado no painel (%d contornos, malha de %u faces)%s", n0, cu ? cu->spline_count : 0, m ? m->face_count : 0,
               ok ? "" : "  ERRADO");
        // loft through three circles, the last active
        int c[3];
        for (int k = 0; k < 3; k++) {
            app_add_curve(app, CURVE_PRIM_CIRCLE);
            c[k] = s->object_count - 1;
            s->objects[c[k]].loc = v3(5.0f, 0.0f, (float)k);
        }
        scene_deselect_all(s);
        for (int k = 0; k < 3; k++) app_set_object_selection(app, c[k], true);
        LoftSettings ls;
        loft_defaults(&ls);
        int lo = app_loft_selected(app, &ls);
        const Mesh* lm = lo >= 0 ? &s->meshes[s->objects[lo].mesh] : NULL;
        bool ok2 = lm && lm->vert_count == 32u * 11u;
        if (!ok2) bad++;
        sm_log("text3d: Loft pelas 3 curvas selecionadas: %u vértices%s", lm ? lm->vert_count : 0, ok2 ? "" : "  ERRADO");
        // spline wrap: a cube along one of the circles
        app_add_primitive(app, PRIM_CUBE);
        int cube = s->object_count - 1;
        app_set_object_selection(app, c[0], false);
        app_set_object_selection(app, cube, true);
        int mi = app_spline_wrap_add(app);
        app_evaluate(app);
        bool ok3 = mi >= 0 && s->mods.items[mi].type == MOD_SPLINE_WRAP && s->mods.items[mi].splinewrap.object == c[0];
        if (!ok3) bad++;
        sm_log("text3d: Spline Wrap na malha ativa ao longo da curva selecionada%s", ok3 ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "text3d: FALHOU (%d coisa(s) fora do esperado)" : "text3d: OK (%d coisa(s) fora do esperado)", bad);
        return false;
    }
    return false;
}

#include "app_smoke_mi44.inl" // TLENDER_SMOKE=mi44 (MI44: the Blender profile's menus frozen)
#include "app_smoke_pose3.inl" // stage 2 of the pose tools: TLENDER_SMOKE=f2check, f2map, f2retarget, f2bvh, f2skel, f2motion...
#include "app_smoke_history.inl" // TLENDER_SMOKE=mipivot (MI31), mihist (MI29)
#include "app_smoke_livecap.inl" // TLENDER_SMOKE=livecap (I15)
#include "app_smoke_vcam.inl"    // TLENDER_SMOKE=vcam (the phone as a virtual camera)
#include "app_smoke_dofmsaa.inl" // TLENDER_SMOKE=dofmsaa (the depth of field in the 3D view with MSAA)
#include "app_smoke_tdenoise.inl" // TLENDER_SMOKE=tdenoise (Ctrl+F12 with the temporal denoise)
#include "app_smoke_fixes.inl" // TLENDER_SMOKE=dragcheck (issue 125), textrun (issue 126)
#include "app_smoke_usd.inl" // TLENDER_SMOKE=f4usd (P6) and the other phases of the F4-4 block
#include "app_smoke_maya2.inl" // TLENDER_SMOKE=maya2 (F2-11 part A: MI7, MI7a, MI13, MI18, MI19)
#include "app_smoke_simc.inl" // f2simc: simulation and VFX, part C (S16, S15, S32)
#include "app_smoke_geonodes.inl" // TLENDER_SMOKE=geonodes (plan item M2: Geometry Nodes)
#include "app_smoke_rasset.inl" // TLENDER_SMOKE=f4rasset (plan item A9: export to the Rivora Engine)
#include "app_smoke_rigsys.inl" // TLENDER_SMOKE=f2rigsys (rig systems: Auto-Rig Pro, the guide of the correspondence screen)
#include "app_smoke_geop2.inl" // TLENDER_SMOKE=geop2 (plan item P2: the Wrangle node)
#include "app_smoke_geom2d.inl" // TLENDER_SMOKE=geom2d (plan item M2d: the initial set of geometry nodes, the zones)
#include "app_smoke_geom2e.inl" // TLENDER_SMOKE=geom2e (plan item M2e: the trees through the .blend)
#include "app_smoke_f4tex.inl" // TLENDER_SMOKE=f4s12 (S12) and the other phases of the F4-4 block's second part (I33, I34)
#include "app_smoke_arquivos.inl" // TLENDER_SMOKE=f4arq (F4-6: files and video)
#include "app_smoke_f4model.inl" // F4-8: TLENDER_SMOKE=i26, i27, i30, i31, i43, i44, i38, i40 (modeling, sculpting, lookdev, motion design, pipeline)
#include "app_smoke_scrub.inl" // TLENDER_SMOKE=scrub: dragging the timeline, every mesh at the frame drawn; linked duplicates
#include "app_smoke_cenas.inl" // TLENDER_SMOKE=cenas (several scenes: the parked one off the GPU, the switch, an embed)
#ifdef __ANDROID__
#include "app_smoke_mocap.inl" // TLENDER_SMOKE=mocap (MC1: the mocap sources window lists this device's cameras)
#endif
#ifdef __ANDROID__
#include "app_smoke_mocaptab.inl" // TLENDER_SMOKE=mocaptab (MC11: the Mocap tab's six steps on the bench's videos)
#endif
#ifndef __ANDROID__
#include "app_smoke_rgmocap.inl"  // TLENDER_SMOKE=rgmocap (RG4: the Mocap tab on RGB MoCap's engine, a real reconstruction)
#include "app_smoke_rgretarget.inl" // TLENDER_SMOKE=rgretarget (RG7: the Retarget window with an RGB MoCap FBX)
#include "app_smoke_rgpeople.inl" // TLENDER_SMOKE=rgpeople (RG4: Find person and several people, one armature each)
#include "app_smoke_rggirar.inl"
#include "app_smoke_rgclique.inl" // TLENDER_SMOKE=rgclique (the Mocap tab: what shows right after each click)
#include "app_smoke_rgprevia.inl" // TLENDER_SMOKE=rgprevia (the Mocap tab: the video in real time) // TLENDER_SMOKE=rggirar (the Mocap tab: turning the video, the progress bar)
#include "app_smoke_rgmocap4.inl" // TLENDER_SMOKE=rgmocap4 (RG4: contacts edited + Apply Correction, face, export)
#include "app_smoke_rgchars.inl"  // TLENDER_SMOKE=rgchars (RG 3: the retarget onto a character file of the user, with pictures)
#include "app_smoke_bonesimdef.inl" // TLENDER_SMOKE=bonesimdef (bone physics on the mesh while playing, Pose Mode, bake to the action)
#include "app_smoke_bonesel.inl" // TLENDER_SMOKE=bonesel (a user scene photographed: selected bones, wires, fur)
#include "app_smoke_rgnovo.inl"   // TLENDER_SMOKE=rgnovo (File > New: the saved interface and an empty Mocap tab)
#include "app_smoke_rgrosto.inl"  // TLENDER_SMOKE=rgrosto (onda RG 3: the face in the Retarget window and the saved profiles, with pictures)
#include "app_smoke_rgmodular.inl"  // TLENDER_SMOKE=rgmodular (the modular face of the Retarget window on a studio character with a face panel)
#include "app_smoke_rgrig.inl"    // TLENDER_SMOKE=rgrig ("Configurar rig": per limb FK / IK, the fields, saved in the profile, with pictures)
#include "app_smoke_rgfit.inl"    // TLENDER_SMOKE=rgfit (RG4: "Ajustar à imagem" and the camera preview on a made project)
#include "app_smoke_rgboneco.inl" // TLENDER_SMOKE=rgboneco (the "Boneco 3D" of a made result, people, an imported FBX)
#include "app_smoke_rgvideos.inl" // TLENDER_SMOKE=rgvideos (several videos: the list, an angle fused, people side by side)
#endif
#include "app_smoke_graphxy.inl" // TLENDER_SMOKE=graphxy (G X and S Y in the Graph Editor)
#include "app_smoke_camzoom.inl" // TLENDER_SMOKE=camzoom (#166: the scene camera; the wheel through the camera)
#include "app_smoke_playsync.inl" // TLENDER_SMOKE=playsync (Sync to Audio at the scene's rate in a slow program)
#include "app_smoke_pbrt.inl" // TLENDER_SMOKE=pbrt (the playblast of a Rendered view of the Real-Time engine, #167)
#include "app_smoke_camxf.inl"  // TLENDER_SMOKE=camxf (G and R on the camera seen through, as Blender's)
#include "app_smoke_camcut.inl" // TLENDER_SMOKE=camcut (camera markers: Ctrl+B in the timeline, the cut in the camera view)
#include "app_smoke_camcutb.inl" // TLENDER_SMOKE=camcutblend (a .blend's camera cuts imported, checked while playing)
#include "app_smoke_uicols.inl" // TLENDER_SMOKE=uicols: categories in columns, modifier keys, arranging nodes
#include "app_smoke_matux.inl" // TLENDER_SMOKE=matux: the material library, layers, parameters and instances, drops, tips
#include "app_smoke_anlayout.inl" // TLENDER_SMOKE=anlayout (subchat AN-B: the animation bars by stage, the pie)
#include "app_smoke_animprop.inl" // TLENDER_SMOKE=animprop (tudo animável: keys and drivers on any field)
#include "app_smoke_anespacos.inl" // TLENDER_SMOKE=anespacos (AN-C: spaces and world transforms)
#include "app_smoke_texlive.inl" // TLENDER_SMOKE=texlive (Texture Graph outputs live in materials, "#expr" and math typed in fields)
#include "app_smoke_mrb.inl" // TLENDER_SMOKE=mrb (the modeling bar by categories, the Modelagem group, the pie, typed values, two views)
#include "app_smoke_mrchanfro.inl" // TLENDER_SMOKE=mrchanfro (MR-D: Quad Chamfer, Unbevel, Chamfer <-> Fillet, Press Pull, falloffs, action center)
#include "app_smoke_anvisual.inl" // TLENDER_SMOKE=anvisual (AN-D: drawing over the view, ghosts, arcs, spacing, physics)
#include "app_smoke_texgpu.inl" // TLENDER_SMOKE=texgpu (an 8k Texture Graph animated on the GPU, Material Preview FPS)
#include "app_smoke_mrcorte.inl" // TLENDER_SMOKE=mrcorte (MR-C: Multi-Cut, Connect, Smart Extrude, Close Hole, Stitch, Target Weld)
#include "image.h"
#include "app_smoke_pathview.inl" // TLENDER_SMOKE=pathview (the Rendered view of both path tracers, full resolution)
