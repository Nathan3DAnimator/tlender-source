// TLENDER_SMOKE=f2simc (plan items S16, S15 and S32: simulation and VFX, part C), included at the end of app_smoke.c:
// in the running program by the functions the menus and the panels call (no system input). The last line says
// "f2simc: OK" or "f2simc: FALHOU".
// S15: Add > Simulation > Liquids > Boat on the Ocean played 60 frames (the mesh to the horizon, the wake), timed in
// Solid and in the Real-Time engine's rendered view.
// S32: Add > Simulation > VFX Recipes: the five recipes in the menu, the Fire Column made and played 24 frames.
// S16: Add > Simulation > Liquids > the dam break, "Whitewater na GPU" and the three kinds turned on as the panel's
// checkboxes do, the timeline played 30 frames: the whitewater must be made on the GPU (the panel's statistics), then
// the "Shader de espuma" button: the domain's water turns to foam by the attribute and the whitewater gets the foam.
#include "liquid.h"
#include "liquid_presets.h"
#include "material_presets.h"
#include "mesh_attr.h"
#include "ocean.h"
#include "vfx_recipes.h"
#include "volume_object.h"
#include "volume_grid.h"

// A preset of Add > Simulation by its category and name (msgids), applied as the menu item does
static bool f2sc_preset(App* app, const char* category, const char* name) {
    for (int i = 0; i < app_sim_preset_count(); i++) {
        const SimPreset* p = app_sim_preset_at(i);
        if (p && p->category && p->name && strcmp(p->category, category) == 0 && strcmp(p->name, name) == 0) {
            p->apply(app, p);
            return true;
        }
    }
    return false;
}

static bool f2simc_step(App* app, int step) {
    static int bad, base_pos, stage, s16_dom, s16_frame, s16_gpu_frames;
    static double s16_ms, s15_ms;
    static int s15_ocean, s15_frame, s15_n, s32_dom, s32_frame;
    static double s15_t0;
    static int s15_engine, s15_shading, s15_f0, s15_drawn[2];
    static double s15_wall[2];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0, stage = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        // --- S16 ---
        int before = s->object_count;
        bool made = f2sc_preset(app, "Líquidos", liquid_preset_name(LQP_DAM_BREAK));
        s16_dom = -1;
        for (int o = before; made && o < s->object_count; o++)
            if (liquid_is_domain(s, o)) s16_dom = o;
        if (s16_dom < 0) {
            bad++;
            sm_log("f2simc: S16: a represa não foi criada  ERRADO");
            stage = 2;
            return true;
        }
        LiquidSettings* ls = liquid_settings_of(s, s16_dom);
        ls->resolution = 48; // the panel's field: a quick test
        ls->frame_end = 40;
        ls->ww_spray = ls->ww_foam = ls->ww_bubbles = true;
        ls->ww_gpu = true; // the "Whitewater na GPU" checkbox
        liquid_touch(s, s16_dom);
        undo_push(app, "f2simc: whitewater na GPU");
        s16_frame = 1, s16_gpu_frames = 0, s16_ms = 0.0;
        app_sim_reset_all(app);
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = 1;
        return true;
    }
    if (stage == 1) { // the timeline plays
        if (s16_frame < 30) {
            app_set_frame(app, ++s16_frame);
            app_evaluate(app);
            LiquidStats st;
            if (liquid_stats(s, s16_dom, &st) && st.ww_on_gpu) s16_gpu_frames++, s16_ms += st.ms_ww;
            return true;
        }
        LiquidStats st;
        liquid_stats(s, s16_dom, &st);
        bool ok = st.gpu && s16_gpu_frames >= 25 && st.whitewater > 0;
        if (!ok) bad++;
        sm_log("f2simc: S16: represa de 48 células no quadro 30: solver na %s, whitewater na GPU em %d quadros (%.2f ms em média), %d partículas de whitewater%s",
               st.gpu ? "GPU" : "CPU", s16_gpu_frames, s16_gpu_frames ? s16_ms / s16_gpu_frames : 0.0, st.whitewater, ok ? "" : "  ERRADO");
        // the "Shader de espuma" button
        int foam = liquid_foam_shader(s, s16_dom);
        undo_push(app, "Shader de espuma");
        const Object* o = &s->objects[s16_dom];
        LiquidSettings* ls = liquid_settings_of(s, s16_dom);
        bool sh = foam >= 0 && ls && ls->ww_material_slot > 0 && o->mat_slots[ls->ww_material_slot] == foam &&
                  strcmp(s->materials[o->mat_slots[0]].name, TR(material_preset_name(MATPRESET_WATER_FOAM))) == 0;
        if (!sh) bad++;
        sm_log("f2simc: S16: shader de espuma: '%s' no slot 1 e '%s' no slot %d para o whitewater%s", s->materials[o->mat_slots[0]].name,
               foam >= 0 ? s->materials[foam].name : "?", ls ? ls->ww_material_slot + 1 : 0, sh ? "" : "  ERRADO");
        stage = 2;
        return true;
    }
    if (stage == 2) { // --- S15: Add > Simulation > Liquids > Boat on the Ocean, played to frame 60 ---
        int before = s->object_count;
        bool made = f2sc_preset(app, "Líquidos", "Barco no oceano");
        s15_ocean = -1;
        for (int o = before; made && o < s->object_count; o++) {
            int m = liquid_modifier_of(s, o);
            if (m >= 0 && s->mods.items[m].liquid.role == LIQ_OCEAN) s15_ocean = o;
        }
        if (s15_ocean < 0) {
            bad++;
            sm_log("f2simc: S15: o Barco no oceano não foi criado  ERRADO");
            stage = 4;
            return true;
        }
        s15_frame = 1, s15_ms = 0.0, s15_n = 0;
        s15_engine = s->render.engine, s15_shading = app->view.shading;
        app->view.shading = VP_SOLID;
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = 3;
        return true;
    }
    if (stage == 3) {
        // the program's whole timeline frames (evaluation + the view drawn): frames 10..30 in Solid, then the view in
        // Rendered with the Real-Time engine (as the shading menu sets it), frames 40..60 (30..40: its modules warm up)
        if (s15_frame == 10 || s15_frame == 40) s15_t0 = tl_time_seconds(), s15_f0 = g_sm.frames;
        if (s15_frame == 30 || s15_frame == 60) {
            int k = s15_frame == 30 ? 0 : 1;
            s15_wall[k] = (tl_time_seconds() - s15_t0) * 1000.0 / 20.0;
            s15_drawn[k] = g_sm.frames - s15_f0;
        }
        if (s15_frame == 30) {
            s->render.engine = RENDER_ENGINE_REALTIME;
            app->view.shading = VP_RENDERED;
        }
        if (s15_frame < 60) {
            app_set_frame(app, ++s15_frame);
            app_evaluate(app);
            OceanStats st;
            if (ocean_stats(s, s15_ocean, &st)) s15_ms += st.ms_total, s15_n++;
            return true;
        }
        OceanStats st;
        ocean_stats(s, s15_ocean, &st);
        const Mesh* m = object_eval_mesh(s, &s->objects[s15_ocean]);
        bool ok = m && m->vert_count > 50000 && st.wakes == 1 && st.hs > 0.5f && mesh_attr_find(m, "foam");
        if (!ok) bad++;
        sm_log("f2simc: S15: barco no oceano no quadro 60: %u vértices, %d rastro, Hs %.2f m, avaliação do oceano %.1f ms por quadro (%d quadros)%s",
               m ? m->vert_count : 0, st.wakes, st.hs, s15_n ? s15_ms / s15_n : 0.0, s15_n, ok ? "" : "  ERRADO");
        sm_log("f2simc: S15: quadro da linha do tempo no programa (avaliação + vista): Sólido %.1f ms (%d desenhos em 20 quadros), "
               "renderizada no Tempo real %.1f ms (%d desenhos em 20 quadros)", s15_wall[0], s15_drawn[0], s15_wall[1], s15_drawn[1]);
        s->render.engine = s15_engine, app->view.shading = s15_shading;
        stage = 4;
        return true;
    }
    if (stage == 4) { // --- S32: Add > Simulation > VFX Recipes: all five in the menu, the Fire Column made and played ---
        int listed = 0;
        for (int i = 0; i < app_sim_preset_count(); i++) {
            const SimPreset* p = app_sim_preset_at(i);
            listed += p && p->category && strcmp(p->category, "Receitas de VFX") == 0;
        }
        int before = s->object_count;
        bool made = f2sc_preset(app, "Receitas de VFX", vfx_recipe_name(VFX_FIRE_COLUMN));
        s32_dom = -1;
        for (int o = before; made && o < s->object_count; o++)
            if (s->objects[o].type == OBJ_VOLUME) s32_dom = o;
        bool ok = listed == VFX_RECIPE_COUNT && s32_dom >= 0 && s->frame_end == vfx_recipe_frames(VFX_FIRE_COLUMN);
        if (!ok) bad++;
        sm_log("f2simc: S32: %d receitas no menu; Coluna de fogo criada (domínio %d, intervalo 1..%d)%s", listed, s32_dom, s->frame_end, ok ? "" : "  ERRADO");
        s32_frame = 1;
        app_set_frame(app, 1);
        app_evaluate(app);
        stage = s32_dom >= 0 ? 5 : 6;
        return true;
    }
    if (stage == 5) {
        if (s32_frame < 24) {
            app_set_frame(app, ++s32_frame);
            app_evaluate(app);
            return true;
        }
        const VolumeGridSet* set = volume_object_grids(s, s32_dom);
        const VolumeGrid* g = set ? volume_set_find(set, "flame") : NULL;
        double flame = 0.0;
        for (int l = 0; g && l < g->leaf_count; l++)
            for (int v = 0; v < VG_LEAF_VOXELS; v++) flame += g->leaves[l].values[v];
        bool ok = flame > 1.0;
        if (!ok) bad++;
        sm_log("f2simc: S32: Coluna de fogo tocada até o quadro 24: chama %.0f%s", flame, ok ? "" : "  ERRADO");
        stage = 6;
        return true;
    }
    sm_back_to_object(app);
    int before = s->object_count;
    app_set_frame(app, 1);
    app_undo_goto(app, base_pos);
    sm_log("f2simc: desfeito até o começo: %d objetos (eram %d com os do teste)", s->object_count, before);
    sm_log(bad ? "f2simc: FALHOU (%d coisa(s) fora do esperado)" : "f2simc: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
