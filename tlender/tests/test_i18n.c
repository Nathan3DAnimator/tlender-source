// Interface languages: every text of the code is in the translation table, the translations keep the printf
// conversions of the msgid, and the language switches while running (included by test_core.c).
#include "comp_nodes.h"
#include "simnodes.h"
#include "texgen.h"
#include <ctype.h>

#include "i18n.h"

// Files with TR("..."), TR_ID("...") or N_("..."). A new file that shows text goes here too.
static const char* const I18N_SOURCES[] = {
    "meshmaps.c", "texgen.c", "texgen_filters.c", "app.c", "ui.c", "ui_prefs.c", "ui_theme.c", "node_editor.c", "input.c", "view3d.c", "manip.c", "xform.c", "keymap.c",
    "prefs.c", "theme.c", "interface_preset.c", "ui_profile.c", "ui_profile_blender.c", "ui_strips.c", "ui_strips_draw.c", "ui_menus.c", "ui_menus_draw.c", "time_slider.c", "ui_time_slider.c", "cmd_line.c", "ui_cmd_line.c", "channel_box.c", "ui_channel_box.c", "marking_menu.c", "ui_marking_menu.c", "ui_status_line.c", "ui_shelf.c", "setup_wizard.c", "ui_setup.c", "shortcut_sheet.c", "ui_where.c", "test_log.c", "data_api.c", "op_registry.c", "op_scene.c", "app_object_ops.c", "ui_theme_editor.c", "fileio.c", "render.c", "image.c", "gpu_render.c", "denoise.c", "platform_win32.c", "ui_screen.c", "screen.c",
    "app_uv.c", "uv_editor.c", "app_modeling.c", "ui_modeling.c", "mesh_merge.c", "app_merge.c", "ui_merge.c", "app_multiedit.c", "app_gesture.c", "app_isolate.c", "ui_isolate.c", "ui_numfield.c", "mesh_hide.c", "app_shapekeys.c", "ui_shapekeys.c", "app_hs.c", "ui_hs.c", "app_meshtool.c", "ui_meshtool.c", "meshtool_table.c", "app_retopo.c", "ui_retopo.c", "retopo_tools.c", "autoretopo.c", "sculpt.c", "sculpt_brush.c", "sculpt_tools.c", "sculpt_dyntopo.c", "sculpt_remesh.c", "sculpt_multires.c", "app_sculpt.c", "ui_sculpt.c", "app_anim.c", "ui_anim.c", "anim_channels.c", "ui_rig.c", "ui_poselib.c", "mech_rig.c", "editor_menu.c", "picker.c", "animgraph_editor.c", "animgraph.c", "armature_rig.c",
    "imagelib.c", "ui_image.c", "image_editor.c", "asset.c", "asset_pack.c", "asset_query.c", "asset_types.c",
    "app_uv.c", "uv_editor.c", "app_modeling.c", "ui_modeling.c", "mesh_merge.c", "app_merge.c", "ui_merge.c", "app_shapekeys.c", "ui_shapekeys.c", "app_hs.c", "ui_hs.c", "app_meshtool.c", "ui_meshtool.c", "meshtool_table.c", "app_retopo.c", "ui_retopo.c", "autoretopo.c", "sculpt.c", "sculpt_brush.c", "sculpt_tools.c", "sculpt_dyntopo.c", "sculpt_remesh.c", "sculpt_multires.c", "app_sculpt.c", "ui_sculpt.c", "app_anim.c", "ui_anim.c", "anim_channels.c", "ui_rig.c", "ui_poselib.c", "mech_rig.c", "editor_menu.c", "picker.c", "animgraph_editor.c", "animgraph.c", "armature_rig.c",
    "imagelib.c", "video_in.c", "refimage.c", "refimage_scene.c", "app_video.c", "ui_video.c", "blend_import_refimage.c",
    "blend_export_refimage.c", "ui_image.c", "image_editor.c", "asset.c", "asset_pack.c", "asset_query.c", "asset_types.c",
    "asset_builtin.c", "asset_browser.c", "app_assets.c",
    // the modeling and animation reviews (MR-B..D, AN-B..D)
    "edit_toolbar.c", "app_mrcut.c", "anim_ui.c", "app_animspace.c", "ui_anim_visual.c",
    // Interface: favorites, F3, area corners, the modifier menu
    "ui_favorites.c", "ui_mode_menus.c", "ui_input.c", "ui_expr.c", "ui_dragtoggle.c", "num_expr.c", "numinput.c", "ui_filter.c", "ui_nav.c", "modifier_types.c", "app_busy.c", "modifier.c", "app_modifiers.c", "ui_modifiers.c", "ui_stack.c", "ui_sidebar.c", "constraint_stack.c", "type_icons.c",
    "overlay.c", "studiolight.c", "ui_overlays.c", "image_hdr.c", "matchannel.c", "dof_view.c", "renderer_dof.c", "image_read.c", "image_tiff.c", "image_dds.c", "image_exr.c", "image_webp.c", "image_jp2.c", "image_wic.c", "node_preview.c", "world_preview.c", "world.c", "renderer_overlay.c", "docs.c", "ui_docs.c", "docs_nodes.c", "ui_docs_nodes.c", "app_mirror.c", "ui_mirror.c", "app_pick.c", "ui_pick.c", "rig.c", "rig_eval.c", "rig_expr.c",
    "ui_rig_props.c", "ui_bbone.c", "armature_bbone.c", "app_bbone.c", "app_rigperf.c", "ui_rigperf.c", "rig_check.c", "scene_eval.c", "script.c", "ui_script.c", "extension.c", "ui_extensions.c", "recovery.c", "cli.c", "text_doc.c", "ui_text_editor.c", "ui_console.c",
    "autorig.c", "autorig_tools.c", "app_autorig.c", "autorig_face.inc", "autorig_face_meta.inc", "rig_panel.c", "face_rig.c",
    "app_face.c", "ui_face.c", "ui_rigpanel.c",
    "ui_autorig.c", "app_io.c", "app_clipboard.c", "clipboard.c", "duplicate.c", "ui_clip.c", "ui_io.c", "io_formats.c", "blend_read.c", "blend_import.c", "blend_import_nodes.c",
    "blend_import_anim.c", "blend_export.c", "blend_export_anim.c", "blend_write.c", "io_common.c",
    // FBX
    "io_fbx.c", "io_fbx_read.c", "io_fbx_write.c", "io_fbx_import.c", "io_fbx_export.c", "io_face_anim.c",
    // glTF
    "io_gltf.c", "io_gltf_import.c", "io_gltf_export.c", "io_gltf_vrm.c", "image_jpeg.c",
    // USD
    "io_usd.c", "io_usd_data.c", "io_usd_import.c", "io_usd_export.c", "io_usd_mtlx.c", "usd_layers.c", "mtlx.c", "app_usd.c", "usd_cache.c", "nanovdb.c",
    // Alembic
    "io_abc.c", "io_abc_ogawa.c", "io_abc_import.c", "io_abc_cache.c", "io_abc_export.c", "ui_abc.c",
    // OBJ, PLY, STL
    "io_obj.c", "io_obj_export.c", "io_obj_mtl.c", "io_obj_util.c", "io_ply.c", "io_stl.c",
    // render output (view transforms, image writers, video)
    "colormgmt.c", "imageout.c", "imageout_exr.c", "imageout_jp2.c", "imageout_webp.c", "videoout.c", "app_output.c",
    "ui_output.c", "easy_flow.c", "armature.c", "ui_realtime.c", "rt_engine.c", "rt_vol.c", "ui_volumetrics.c", "volumetrics.c", "render_fog.c", "rt_scene.c", "dlss.c", "dlss_view.c", "ui_dlss.c",
    "ui_motion.c",
    // curve objects
    "curve.c", "curve_edit.c", "app_curve.c", "ui_curve.c", "ui_view3d_menus.c",
    "hair.c", "hair_scene.c", "hair_dynamics.c", "hair_shade.c", "material_presets.c", "hair_sculpt.c", "hair_render.c", "app_hair.c", "ui_hair.c", "gpencil_draw.c", "gpencil_ux.c", "gpencil_shape.c", "ui_touchbar.c", "app_gpencil.c", "ui_gpencil.c",
    "texpaint.c", "texcomp.c", "texbrush.c", "texgeom.c", "texio.c", "texexport.c", "texlib.c", "texlib_alpha.c", "texlib_thumbs.c", "texthumb.c",
    "texasset.c", "app_texpaint.c", "ui_texpaint.c", "texdrop.c", "texpbr.c",
    // particles and physics
    "particles.c", "physics.c", "ui_particles.c", "particles_collide.c",
    // collections
    "collection.c", "app_collections.c", "ui_collections.c",
    // scenes and view layers (cenas e View Layers)
    "scene_set.c", "scene_embed.c", "scene_layers.c", "app_scenes.c", "ui_scenes.c",
    "sim.c", "app_sim.c", "ui_sim.c", "rigidbody_data.c", "rigidbody.c", "rigidbody_ops.c", "ui_rigidbody.c",
    // liquids
    "liquid.c", "liquid_io.c", "liquid_presets.c", "ui_liquid.c", "liquid_gpu.c",
    "voxel_fluid.c", "voxel_fluid_presets.c", "ui_voxel_fluid.c",
    "granular.c", "granular_scene.c", "granular_build.c", "granular_draw.c", "ui_granular.c", "grass.c", "grass_render.c", "grass_gpu.c", "ui_grass.c", "burn.c", "ui_burn.c", "surface_layers.c", "sky.c", "sky_clouds.c", "rain.c", "rain_gpu.c", "ui_sky.c", "nodes_sky.inc",
    "fracture.c", "destruction.c", "foliage.c", "app_destruction.c", "ui_destruction.c",
    // fire and smoke
    "vdb.c", "smoke_settings.c", "smoke_solver.c", "smoke_emit.c", "smoke_gpu.c", "smoke_sim.c", "volume_object.c", "render_volume.c",
    "smoke_presets.c", "ui_smoke.c", "renderer_volume.c", "io_vdb.c",
    // cloth, soft bodies and ropes
    "cloth.c", "cloth_settings.c", "rope.c", "app_cloth.c", "ui_cloth.c",
    // rig physics (A3)
    "rigphys_settings.c", "rigphys_dyn.c", "rigphys_tissue.c", "rigphys_scene.c", "ui_rigphys.c", "rigphys_bonesim.c", "ui_bonesim.c",
    // lighting
    "light.c", "light_ies.c", "light_gobo.c", "light_rigs.c", "render_light.c", "app_lighting.c", "ui_lighting.c",
    "blend_import_light.c", "blend_export_light.c",
    // compositor
    "compositor.c", "comp_nodes.c", "comp_filter.c", "comp_glare.c", "comp_defocus.c", "comp_transform.c", "comp_matte.c",
    "app_compositor.c",
    // simulation nodes (the Simulation workspace)
    "simnodes.c", "app_simnodes.c", "ui_simnodes.c",
    // crowds (the Crowd workspace, wave 0.10)
    "crowd_nodes.c", "crowd_anim.c", "crowd_sim.c", "crowd_render.c", "crowd_demo.c", "crowd_gpu.c", "app_crowd.c", "ui_crowd.c",
    // crash and bug reports
    "crashlog.c", "bugreport.c", "app_report.c", "ui_bugreport.c", "pipeline.c", "pipeline_transfer.c", "app_pipeline.c", "ui_pipeline.c",
    "app_update.c", "ui_splash.c", "ui_release_notes.c", "ui_update.c", "release_notes.c", // P1
    "app_mcp.c", "ui_mcp.c", "mcp.c", "mcp_tools.c", "api_ref.c", // the MCP server for AI clients
    // audio and the sequencer
    "audio.c", "audio_mf.c", "audio_mix.c", "audio_device.c", "sequencer.c", "sequencer_io.c", "app_audio.c", "ui_sequencer.c",
    "mask.c", "mask_raster.c", "mask_io.c", "roto_track.c", "roto_auto.c", "roto_sam.c", "ui_roto.c", // rotoscoping (T2)
    "keyplane.c", "ui_keyplane.c", // the key's image plane in front of the tracking camera (A4)
    "key_pbr.c", // the key's PBR maps (A5)
    "ui_cryptomatte.c", "cryptomatte.c", "deep_exr.c", // Cryptomatte (M5b), deep EXR (P5)
    "blend_import_seq.c", "blend_export_seq.c",
    // camera
    "camera.c", "camera_view.c", "app_camera.c", "ui_camera.c", "renderer_camera.c",
    // the Animation Timeline (A1)
    "animtools.c", "posethumb.c", "app_animtl.c", "ui_anim_timeline.c", "playblast.c",
    // motion tracking and render layers (T1)
    "movieclip.c", "movieclip_cache.c", "track_klt.c", "track_detect.c", "track_solve.c", "track_scene.c", "track_recon.c",
    "track_light.c", "render_layers.c", "clip_io.c", "comp_tracking.c", "app_tracking.c", "clip_editor.c", "artake.c", "artake_rec.c", "ui_artake.c", "artake_scene.c",
    // animation of the plan's phase F1 (I11, I12, I10)
    "channel_set.c", "fcurve_studio.c", "app_trail.c",
    "nla.c", "ui_nla.c", "sim_bake.c",
    // pose and motion of the plan's phase F2 (block F2-4: AM1, AM2, AM3)
    "charmap.c", "charmap_analyze.c", "ui_charmap.c", "pose_ref.c", "joint_limits.c", "pose_drag.c", "ui_pose_drag.c", "ui_pose_modes.c", "charmap_check.c", "charmap_edit.c", "ui_charmap_screen.c", "retarget.c", "ui_retarget.c", "retarget_job.c", "ui_retarget_window.c", "retarget_face.c", "retarget_profile.c", "ui_retarget_face.c", "ui_retarget_profile.c", "io_bvh.c", "ui_bvh.c", "skeleton_lib.c", "motion_check.c", "ui_motion_check.c", "pose_lock.c", "ui_pose_time.c", "trail_tools.c", "ui_trail_tools.c",
    // the Maya mode's data items of phase F2 (block F2-11 part B: MI31, MI29)
    "object_pivot.c", "ui_object_history.c", "hs_exec.c", "history.c", "app_history.c",
    // I15: live capture
    "livecap.c", "livecap_scene.c", "ui_livecap.c",
    // the Maya mode of the plan's phase F2 (block F2-11 part A: MI7, MI7a, MI13, MI18, MI19)
    "icons.c", "icon_pack.c", "svg_raster.c", "attr_editor.c", "ui_attr_editor.c", "hotbox.c", "ui_hotbox.c", "op_material.c", "ui_hypershade.c",
    "material_layers.c", "material_instance.c", "ui_matlib.c", "ui_matlayers.c", "ui_node_tips.c", // the materials wave of 2026-11-14
    // simulation and VFX of the plan's phase F2, part C (S15 the ocean)
    "ocean.c", "vfx_recipes.c", "ui_vfx_recipes.c",
    // block F4-8 of the plan (I26-I44, I38): sculpt layers, lookdev, tension, sound baking
    "sculpt_layers.c", "lookdev.c", "ui_lookdev.c", "mod_tension.c", "sound_bake.c", "ui_soundbake.c", "io_aejsx.c", "io_otio.c",
    // MC11: the Mocap tab (and the take's labels it shows)
    "ui_mocap.c", "mocap_wizard.c", "mocap_wizard_ext.c", "mocap_engine.c", "mocap_engine_scene.c", "io_npy.c", "mocap_session.c", "ui_mocap_engine.c", "mocap_people.c", "ui_mocap_people.c", "mocap_take.c",
    // RG3: Preferences > AI > Mocap (the installation, the model manager, the installer)
    "mocap_manager.c", "ui_mocap_manager.c",
    // RG4 (onda 2): the Mocap tab's contacts timeline, face and export
    "mocap_contacts.c", "mocap_face_capture.c", "mocap_export.c", "ui_mocap_rg4.c",
    // the Mocap tab: turning the video and the progress bar with the time left
    "mocap_rotate.c", "mocap_progress.c", "mocap_session_progress.c", "ui_mocap_progress.c", "mocap_preview.c",
    // RG4: "Ajustar à imagem" and the camera preview
    "mocap_engine_fit.c", "mocap_engine_view.c", "ui_mocap_engine_view.c",
    // RG: the "Boneco 3D" of the mocap result
    "mocap_engine_body.c", "ui_mocap_engine_body.c",
    // several videos on the Mocap tab: the list, the angles fused
    "mocap_videos.c", "mocap_fuse.c", "ui_mocap_videos.c",
};

static int g_i18n_missing;

// Like tr(): the whole msgid, or the text before an ImGui ID suffix ("Exposição##window" -> "Exposição").
static void i18n_require(const char* msgid, const char* where) {
    if (!msgid || !msgid[0] || i18n_has(msgid)) return;
    char text[1024];
    const char* hash = strstr(msgid, "##");
    if (hash == msgid) return;
    snprintf(text, sizeof text, "%.*s", hash ? (int)(hash - msgid) : (int)strlen(msgid), msgid);
    if (i18n_has(text)) return;
    if (g_i18n_missing++ >= 400) return;
    printf("    sem tradução (%s): \"", where); // as a C literal, ready for i18n_table.c
    for (const char* c = text; *c; c++) {
        if (*c == '\n') fputs("\\n", stdout);
        else if (*c == '"' || *c == '\\') printf("\\%c", *c);
        else putchar(*c);
    }
    puts("\"");
}

// Reads the C string literal at *p (with adjacent literals concatenated) into out. Returns false if *p isn't one.
static bool read_c_literal(const char** p, char* out, size_t cap) {
    const char* s = *p;
    size_t n = 0;
    if (*s != '"') return false;
    while (*s == '"') {
        s++;
        while (*s && *s != '"') {
            char c = *s++;
            if (c == '\\') {
                char e = *s++;
                c = e == 'n' ? '\n' : (e == 't' ? '\t' : e); // \" \\ \n \t are all the code uses
            }
            if (n + 1 < cap) out[n++] = c;
        }
        if (*s != '"') return false;
        s++;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    }
    out[n] = '\0';
    *p = s;
    return true;
}

static void i18n_scan_file(const char* name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/src/%s", TLENDER_SOURCE_DIR, name);
    FILE* f = fopen(path, "rb");
    if (!f) {
        CHECK(false, "abrir %s\n", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = malloc((size_t)size + 1);
    size_t got = text ? fread(text, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!text) return;
    text[got] = '\0';
    static const char* const marks[] = { "TR(", "TR_ID(", "N_(" };
    for (const char* s = text; *s; s++) {
        for (int m = 0; m < 3; m++) {
            size_t len = strlen(marks[m]);
            if (strncmp(s, marks[m], len) != 0) continue;
            if (s > text && (isalnum((unsigned char)s[-1]) || s[-1] == '_')) continue; // e.g. "STR(" or "ui_TR("
            const char* q = s + len;
            while (isspace((unsigned char)*q)) q++; // TR( on one line, the text on the next
            char lit[1024];
            if (read_c_literal(&q, lit, sizeof lit)) i18n_require(lit, name);
        }
    }
    free(text);
}

// printf conversions in order ("%d", "%.2f" -> "d", "f"), so a translation can't take other arguments.
static void conversions(const char* s, char* out, size_t cap) {
    size_t n = 0;
    for (; *s; s++) {
        if (*s != '%') continue;
        s++;
        if (*s == '%') continue;
        while (*s && strchr("-+ #0123456789.*hlzjtL", *s)) s++;
        if (!*s) break;
        if (n + 1 < cap) out[n++] = *s;
    }
    out[n] = '\0';
}

static void test_i18n(void) {
    printf("idiomas (i18n)\n");
    i18n_set_language(LANG_PT_BR);

    // Every msgid of the code: literals in the sources, then the labels kept in tables (nodes, keymap).
    g_i18n_missing = 0;
    for (size_t i = 0; i < sizeof I18N_SOURCES / sizeof I18N_SOURCES[0]; i++) i18n_scan_file(I18N_SOURCES[i]);
    const NodeDef* defs[NODE_TYPE_COUNT];
    int nd = node_def_list(defs, NODE_TYPE_COUNT);
    for (int c = 0; c < NODECAT_ALL_COUNT; c++) i18n_require(node_category_label(c), "nodes");
    const NodeDef* cdefs[CMP_NODE_TYPE_COUNT + NODE_TYPE_COUNT]; // the compositor's too (comp_nodes.c)
    int ncd = cmp_node_add_list(cdefs, CMP_NODE_TYPE_COUNT + NODE_TYPE_COUNT);
    ncd += simnode_add_list(cdefs + ncd, CMP_NODE_TYPE_COUNT + NODE_TYPE_COUNT - ncd); // and the simulation nodes
    for (int i = 0; i < SIM_NODE_TYPE_COUNT; i++) i18n_require(simnode_description(SIM_NODE_FIRST + i), "nodes");
    for (int i = 0; i < simtemplate_count(); i++) {
        i18n_require(simtemplate_at(i)->category, "nodes");
        i18n_require(simtemplate_at(i)->name, "nodes");
        if (simtemplate_at(i)->hint) i18n_require(simtemplate_at(i)->hint, "nodes");
    }
    for (int i = 0; i < nd + ncd; i++) {
        const NodeDef* d = i < nd ? defs[i] : cdefs[i - nd];
        for (int k = 0; k < d->nin; k++)
            for (int j = 0; d->in[k].items && j < d->in[k].nitems; j++) i18n_require(d->in[k].items[j], "nodes");
        i18n_require(d->label, "nodes");
        for (int k = 0; k < d->nin; k++) i18n_require(d->in[k].label, "nodes");
        for (int k = 0; k < d->nout; k++) i18n_require(d->out[k].label, "nodes");
        for (int k = 0; k < d->npanels; k++) i18n_require(d->panels[k], "nodes");
        for (int k = 0; k < d->nprops; k++) {
            i18n_require(d->props[k].label, "nodes");
            for (int j = 0; d->props[k].items && j < d->props[k].count; j++) i18n_require(d->props[k].items[j], "nodes");
        }
    }
    for (int a = 0; a < KM_ACTION_COUNT; a++) i18n_require(keymap_action_label((KmAction)a), "keymap");
    for (int c = 0; c < KMC_COUNT; c++) i18n_require(keymap_context_label((KmContext)c), "keymap");
    for (int i = 0; i < texgen_count(); i++) { // generators, procedurals, filters: names, categories, parameters, items
        const TexGenDef* td = texgen_def(i);
        i18n_require(td->name_msgid, "texgen");
        i18n_require(td->category, "texgen");
        for (int k = 0; k < td->param_count; k++) {
            i18n_require(td->params[k].label_msgid, "texgen");
            for (const char* it = td->params[k].items; it && *it;) {
                const char* bar = strchr(it, (int)'|');
                char item[128];
                size_t len = bar ? (size_t)(bar - it) : strlen(it);
                if (len >= sizeof item) len = sizeof item - 1;
                memcpy(item, it, len);
                item[len] = 0;
                i18n_require(item, "texgen");
                it = bar ? bar + 1 : NULL;
            }
        }
    }
    CHECK(g_i18n_missing == 0, "todos os textos têm tradução (%d sem)\n", g_i18n_missing);

    // The table: unique msgids, every language filled in, the same printf conversions and no ImGui IDs.
    int count = 0;
    const I18nEntry* t = i18n_table(&count);
    int bad = 0, dups = 0;
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++)
            if (strcmp(t[i].msgid, t[j].msgid) == 0 && dups++ < 20) printf("    repetido: \"%s\"\n", t[i].msgid);
        char want[32], got[32];
        conversions(t[i].msgid, want, sizeof want);
        for (int l = 0; l < LANG_COUNT - 1; l++) {
            const char* x = t[i].text[l];
            bool ok = x && x[0] && !strstr(x, "##");
            if (ok) {
                conversions(x, got, sizeof got);
                ok = strcmp(want, got) == 0;
            }
            if (!ok && bad++ < 20) printf("    tradução %s inválida: \"%s\"\n", i18n_language_code(l + 1), t[i].msgid);
        }
    }
    CHECK(dups == 0, "msgids únicos (%d repetidos)\n", dups);
    CHECK(bad == 0, "traduções completas e com os mesmos %%d/%%s (%d com problema)\n", bad);

    // Switching while running.
    const char* msg = "Arquivo";
    CHECK(tr(msg) == msg, "português devolve o próprio msgid\n");
    i18n_set_language(LANG_EN);
    CHECK(strcmp(tr("Arquivo"), "File") == 0, "inglês: Arquivo -> \"%s\"\n", tr("Arquivo"));
    CHECK(strcmp(tr("Exposição##window"), "Exposure##window") == 0, "sufixo de ID mantido: \"%s\"\n",
          tr("Exposição##window"));
    CHECK(strcmp(tr_id("Propriedades"), "Properties###Propriedades") == 0, "ID estável: \"%s\"\n", tr_id("Propriedades"));
    CHECK(strcmp(tr("texto que não existe"), "texto que não existe") == 0, "sem tradução: o msgid\n");
    char shown[64];
    Keymap km;
    keymap_default(&km);
    keymap_display_action(&km, KM_PLAY, shown, sizeof shown);
    CHECK(strcmp(shown, "Space") == 0 && strcmp(keymap_action_label(KM_UNDO), "Undo") == 0,
          "atalhos em inglês (\"%s\", \"%s\")\n", shown, keymap_action_label(KM_UNDO));
    i18n_set_language(LANG_ES);
    CHECK(strcmp(tr("Arquivo"), "Archivo") == 0 && strcmp(tr_id("Propriedades"), "Propiedades###Propriedades") == 0,
          "espanhol: \"%s\", \"%s\"\n", tr("Arquivo"), tr_id("Propriedades"));
    i18n_set_language(LANG_PT_BR);
    CHECK(strcmp(tr("Exposição##window"), "Exposição##window") == 0 && strcmp(tr_id("Cena"), "Cena###Cena") == 0,
          "de volta ao português\n");

    // userpref.ini keeps the language by its code; an unknown code falls back to Portuguese.
    Prefs a, b;
    prefs_default(&a);
    CHECK(a.language == LANG_PT_BR, "padrão: português\n");
    a.language = LANG_ES;
    const char* path = "tlender_test_lang.ini";
    CHECK(prefs_save(&a, path) && prefs_load((prefs_default(&b), &b), path) && b.language == LANG_ES,
          "idioma salvo e lido (%d)\n", b.language);
    FILE* f = fopen(path, "wb");
    if (f) {
        fputs("language = xx_YY\n", f);
        fclose(f);
    }
    prefs_default(&b);
    b.language = LANG_EN;
    CHECK(prefs_load(&b, path) && b.language == LANG_PT_BR, "código desconhecido: português\n");
    remove(path);
}
