// BVH in the interface (plan item AM13, io_bvh.h): File > Import / Export entries, the drop of a .bvh file on the
// window and the buttons of the Retarget panel. All of it only with the optional pose tools on (rule 15.0 of the plan).
//
// Importing: the clip becomes a new armature object with plain keys. When an armature with a character definition is
// the target (the active object, or the Retarget panel's armature) and the clip is of ANOTHER rig, the clip is also
// retargeted onto it, on a new layer, with the feet's contacts of the JSON beside the file when there is one. When
// the clip is of the SAME rig (its joints are the target's bones), it is keyed straight on the target, on a new layer.
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "io_bvh.h"
#include "platform.h"
#include "pose_ref.h"
#include "retarget.h"
#include "skeleton_lib.h"
#include "ui.h"

static void file_stem(const char* path, char* out, size_t cap) {
    const char* slash = strrchr(path, '/');
    const char* back = strrchr(path, '\\');
    if (back && (!slash || back > slash)) slash = back;
    snprintf(out, cap, "%s", slash ? slash + 1 : path);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

static bool is_bvh(const char* path) {
    size_t n = strlen(path);
    return n > 4 && path[n - 4] == '.' && (path[n - 3] | 32) == 'b' && (path[n - 2] | 32) == 'v' && (path[n - 1] | 32) == 'h';
}

// What an import did.
static BvhImportInfo s_last;
const BvhImportInfo* ui_bvh_last_import(void) { return &s_last; }

// Imports a .bvh file. target: an armature object to receive the motion (-1: none; the clip only becomes a new
// armature). One undo step. Returns the object that holds the motion now: the target when the clip was keyed or
// retargeted on it, else the new armature; -1 when the file could not be read (the status line says why).
int ui_bvh_import(App* app, const char* path, int target) {
    Scene* s = &app->scene;
    memset(&s_last, 0, sizeof s_last);
    s_last.object = s_last.source = s_last.skeleton = -1;
    if (!posemotion_enabled()) return -1;
    BvhClip clip;
    char err[256] = "";
    if (!bvh_load_file(path, &clip, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return -1;
    }
    BvhSide side;
    bool has_side = bvh_side_load(path, &side);
    BvhImportOptions opt;
    memset(&opt, 0, sizeof opt);
    opt.frame_start = s->frame_start > 0 ? s->frame_start : 1;
    char stem[128];
    file_stem(path, stem, sizeof stem);
    Armature* ta = target >= 0 && target < s->object_count ? object_armature(s, &s->objects[target]) : NULL;
    s_last.joints = clip.joint_count, s_last.frames = clip.frame_count, s_last.has_side = has_side;
    s_last.scale = bvh_import_scale(&clip, &opt);
    int result = -1;
    // the same rig: most of the clip's joints are the target's bones
    if (ta && bvh_matching_bones(s, target, &clip) * 10 >= clip.joint_count * 8) {
        char name[TL_LAYER_NAME_LEN];
        snprintf(name, sizeof name, "BVH: %s", stem);
        int layer = anim_layer_add(s, name, LAYER_OVERRIDE);
        s_last.keyed = layer >= 0 ? bvh_apply(s, target, &clip, &opt, layer) : 0;
        if (s_last.keyed) {
            s_last.same_rig = true;
            s_last.object = result = target;
            s_last.layer = layer;
            app_set_status(app, TR("BVH: %d quadros gravados em %d ossos de %s, na camada %s"), clip.frame_count, s_last.keyed, s->objects[target].name, name);
        } else if (layer >= 0) anim_layer_remove(s, layer);
    }
    if (result < 0) {
        int src = bvh_import(s, &clip, &opt, stem);
        if (src < 0) {
            app_set_status(app, "%s", TR("BVH: não foi possível criar a armature"));
            bvh_side_free(&side);
            bvh_free(&clip);
            return -1;
        }
        s_last.source = s_last.object = result = src;
        // the clip's skeleton gets its character definition: it is the source of a retarget
        Armature* sa = object_armature(s, &s->objects[src]);
        CharMap* sm = armature_charmap_ensure(sa);
        CharAnalysis rep;
        static CharMap found;
        int known = has_side && side.skeleton[0] ? skellib_from_code(side.skeleton) : -1;
        if (known < 0) known = skellib_detect(sa);
        if (sm && known >= 0 && skellib_map(known, sa, &found)) {
            *sm = found;
            s_last.source_class = found.rig_class;
            s_last.source_main = charmap_main_total() - charmap_missing_main(&found, NULL, 0);
            s_last.skeleton = known;
        } else if (sm && charmap_analyze(sa, NULL, &found, &rep)) {
            *sm = found;
            charpose_update(sa, sm);
            s_last.source_class = rep.rig_class;
            s_last.source_main = rep.main_mapped;
        }
        ui_retarget_set_source(app, src);
        ui_retarget_set_contacts(src, has_side ? side.contacts : NULL, opt.frame_start, has_side ? side.contact_frames : 0);
        ta = target >= 0 && target < s->object_count && target != src ? object_armature(s, &s->objects[target]) : NULL;
        if (ta && ta->charmap && sm && charmap_bone(sa, sm, CR_HIPS) >= 0 && charmap_bone(ta, ta->charmap, CR_HIPS) >= 0) {
            // another rig: retarget onto the target, on a new layer, over the clip's frames
            ui_retarget_set_range(app, opt.frame_start, opt.frame_start + clip.frame_count - 1, 1);
            RetargetReport rrep;
            int frames = ui_retarget_bake_quiet(app, target, &rrep);
            if (frames) {
                s_last.retargeted = true;
                s_last.object = result = target;
                s_last.layer = s->layer_count - 1;
                s_last.keyed = rrep.bones_keyed;
                s_last.foot_error = rrep.worst_foot_error, s_last.foot_slide = rrep.foot_slide;
                s_last.contact_frames[0] = rrep.contact_frames[0], s_last.contact_frames[1] = rrep.contact_frames[1];
                app_set_status(app, TR("BVH: %d quadros retargetados para %s (%d ossos com keys); a armature do clipe ficou na cena como %s"), frames,
                               s->objects[target].name, rrep.bones_keyed, s->objects[src].name);
            }
        }
        if (!s_last.retargeted)
            app_set_status(app, TR("BVH: %d juntas e %d quadros importados como %s (escala %.2f)"), clip.joint_count, clip.frame_count, s->objects[src].name,
                           (double)s_last.scale);
    }
    bvh_side_free(&side);
    bvh_free(&clip);
    app_evaluate(app);
    undo_push(app, N_("Importar BVH"));
    return result;
}

// Exports the animation of an armature object over the scene's range to a .bvh file, with the JSON beside it (fps,
// frames, the skeleton's naming convention). false with the reason on the status line.
bool ui_bvh_export(App* app, int object, const char* path) {
    Scene* s = &app->scene;
    if (!posemotion_enabled()) return false;
    Armature* a = object >= 0 && object < s->object_count ? object_armature(s, &s->objects[object]) : NULL;
    if (!a) {
        app_set_status(app, "%s", TR("BVH: selecione uma armature para exportar"));
        return false;
    }
    BvhExportOptions opt;
    memset(&opt, 0, sizeof opt);
    // a control rig exports its skeleton (the deforming bones), not its controls
    int deform = 0;
    bool constraints = false;
    for (int b = 0; b < a->bone_count; b++) deform += a->bones[b].deform, constraints = constraints || a->bones[b].con_count > 0;
    opt.deform_only = constraints && deform >= 5 && deform < a->bone_count;
    BvhClip clip;
    char err[256] = "";
    if (!bvh_export(s, object, s->frame_start, s->frame_end, &opt, &clip) || !bvh_save_file(&clip, path, err, sizeof err)) {
        app_set_status(app, "%s", err[0] ? err : TR("BVH: nada para exportar"));
        bvh_free(&clip);
        return false;
    }
    BvhSide side;
    memset(&side, 0, sizeof side);
    side.fps = s->fps;
    side.frames = clip.frame_count;
    if (a->charmap) snprintf(side.skeleton, sizeof side.skeleton, "%s", a->charmap->convention);
    bvh_side_save(path, &side, err, sizeof err);
    app_set_status(app, TR("BVH: %d juntas e %d quadros exportados para %s"), clip.joint_count, clip.frame_count, path);
    bvh_free(&clip);
    return true;
}

static int import_target(App* app) {
    Scene* s = &app->scene;
    int o = s->active;
    Armature* a = o >= 0 && o < s->object_count ? object_armature(s, &s->objects[o]) : NULL;
    return a && a->charmap ? o : -1;
}

void ui_bvh_import_dialog(App* app, int target) {
    char path[TL_PATH_MAX] = "";
    if (platform_file_dialog_ext(app->window, false, TR("Captura de movimento BVH"), "bvh", path, sizeof path)) ui_bvh_import(app, path, target);
}

void ui_bvh_export_dialog(App* app, int object) {
    char path[TL_PATH_MAX] = "";
    if (platform_file_dialog_ext(app->window, true, TR("Captura de movimento BVH"), "bvh", path, sizeof path)) ui_bvh_export(app, object, path);
}

// The entry of File > Import and File > Export (drawn after the formats, only with the pose tools on).
static int s_menu_draws;
int ui_bvh_menu_draw_count(void) { return s_menu_draws; }
void ui_bvh_menu_item(App* app, bool export_menu) {
    if (!posemotion_enabled()) return;
    s_menu_draws++;
    igSeparator();
    if (ui_menu_item(export_menu ? ICON_EXPORT : ICON_IMPORT, TR("Captura de movimento BVH (.bvh)..."), -1, false, true)) {
        if (export_menu) ui_bvh_export_dialog(app, app->scene.active);
        else ui_bvh_import_dialog(app, import_target(app));
    }
    ui_tooltip(export_menu ? TR("Exporta a animação da armature ativa no intervalo da cena, com um JSON ao lado (fps e quadros)")
                           : TR("Importa um clipe de captura como uma armature com keys; com um personagem com definição de personagem ativo, o clipe "
                                "também é retargetado para ele numa camada nova"),
               -1);
}

// .bvh files dropped on the window are imported (with the pose tools on). true when every file was a .bvh.
bool ui_bvh_drop(App* app, int count, const char** paths) {
    if (!posemotion_enabled() || count <= 0) return false;
    int n = 0;
    for (int i = 0; i < count; i++)
        if (is_bvh(paths[i])) {
            ui_bvh_import(app, paths[i], import_target(app));
            n++;
        }
    return n == count;
}
