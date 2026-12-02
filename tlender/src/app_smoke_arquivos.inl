// TLENDER_SMOKE=f4arq (block F4-6 of the plan: files and video) in the running program, by the functions the interface
// calls. M6a: a .blend of Blender 2.7x on this machine (the user's: not in the repository; said and skipped when
// missing) is imported by File > Import > Blender (app_import_blend, appended): objects come in, the report says
// what of the 2.7x layout was converted or discarded. M6b: tests/data/blend_links/cena_solo.blend (found from the
// current folder up) is imported: the cube gets the material linked alone, the jumper the action linked alone, and the
// override's mesh (no parent) is deformed by the override's rig. M6d: File > Import of tests/data/blend/v503/scene.blend
// cancelled at its third step (the notice's button, through task_test_cancel_after) leaves the scene and the undo
// history as they were; File > Export > Blender runs with its progress bar and writes the file. M6e: the golden
// primitives.blend imported, its objects exported to glTF (selected only) and imported back: the same number of
// triangles. A8: the user's heavy TigerMother_V2.blend (skipped when not on this machine) imported by File > Import:
// its 1222 objects come in, the time is logged. M5d: two color strips and a cross made in the sequencer go into a meta
// by Strip > Make Meta (the frame drawn is the same), the edit exported to .blend and imported back keeps the meta.
// Undo takes everything away. Ends "f4arq: OK" or
// "f4arq: FALHOU".
#include "blend_export.h"
#include "blend_import.h"
#include "tasks.h"
#include "sequencer.h"
#include "io_formats.h"

// TLENDER_SMOKE_LEGACY_BLEND: a .blend saved by Blender 2.7x on this machine (M6a); TLENDER_A8_HEAVY: a heavy .blend (A8)

// A file of tests/data found from the current folder up (the app runs from build-release/Release); false when missing.
static bool sma_data(const char* rel, char* out, size_t cap) {
    snprintf(out, cap, "tests/data/%s", rel);
    for (int up = 0; up < 6; up++) {
        FILE* f = tl_fopen(out, "rb");
        if (f) {
            fclose(f);
            return true;
        }
        char next[1024];
        snprintf(next, sizeof next, "../%.1000s", out);
        snprintf(out, cap, "%s", next);
    }
    return false;
}

static int sma_find(const Scene* s, const char* name) {
    for (int i = s->object_count - 1; i >= 0; i--)
        if (!strncmp(s->objects[i].name, name, strlen(name))) return i;
    return -1;
}

static bool f4arq_step(App* app, int step) {
    static int bad, base_pos, base_objects;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        base_objects = s->object_count;
        static char path_env[4096]; // UTF-8 (paths with accents)
        const char* path = tl_getenv_utf8("TLENDER_SMOKE_LEGACY_BLEND", path_env, sizeof path_env) ? path_env : NULL;
        FILE* lf = path && path[0] ? tl_fopen(path, "rb") : NULL;
        if (lf) fclose(lf);
        else path = NULL;
        if (!path) {
            sm_log("f4arq: M6a: nenhum .blend 2.7x nesta máquina: importação pulada");
            return true;
        }
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        char rep[2048] = "";
        bool ok = app_import_blend(app, path, &opt, rep, sizeof rep);
        bool good = ok && s->object_count > base_objects && strstr(rep, "2.7x") != NULL;
        if (!good) bad++;
        sm_log("f4arq: M6a: .blend 2.7x importado (%d objetos novos), relatório: %s%s", s->object_count - base_objects,
               rep, good ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) { // M6b
        char path[1100], rep[2048] = "";
        if (!sma_data("blend_links/cena_solo.blend", path, sizeof path)) {
            bad++;
            sm_log("f4arq: M6b: tests/data/blend_links/cena_solo.blend não encontrado  ERRADO");
            return true;
        }
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        bool ok = app_import_blend(app, path, &opt, rep, sizeof rep);
        int caixa = sma_find(s, "Caixa"), salt = sma_find(s, "Saltador"), corpo = sma_find(s, "CorpoB"), rig = sma_find(s, "RigB");
        int mi = caixa >= 0 && s->objects[caixa].slot_count ? s->objects[caixa].mat_slots[0] : -1;
        bool good = ok && mi >= 0 && !strncmp(s->materials[mi].name, "Metal", 5) && salt >= 0 &&
                    s->objects[salt].layer_action[0] >= 0 && corpo >= 0 && rig >= 0 && s->objects[corpo].deform_armature == rig;
        if (!good) bad++;
        sm_log("f4arq: M6b: material e action linkados sozinhos e override sem pai armature importados; relatório: %s%s", rep,
               good ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) { // M6d
        char path[1100], rep[2048] = "";
        if (!sma_data("blend/v503/scene.blend", path, sizeof path)) {
            bad++;
            sm_log("f4arq: M6d: tests/data/blend/v503/scene.blend não encontrado  ERRADO");
            return true;
        }
        int objs = s->object_count, pos = app->undo_pos;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        task_test_cancel_after(3);
        bool ok = app_import_blend(app, path, &opt, rep, sizeof rep);
        task_test_cancel_after(0);
        bool good = !ok && s->object_count == objs && app->undo_pos == pos;
        if (!good) bad++;
        sm_log("f4arq: M6d: importação cancelada no 3º passo: cena como estava (%d objetos; %s)%s", s->object_count, rep,
               good ? "" : "  ERRADO");
        char out[1100];
        const char* t = getenv("TEMP");
        snprintf(out, sizeof out, "%s/tlender_f4arq_export.blend", t && t[0] ? t : ".");
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        BlendExportReport er;
        ok = app_export_blend(app, out, &eo, &er);
        FILE* f = ok ? tl_fopen(out, "rb") : NULL;
        if (f) fclose(f);
        if (!f) bad++;
        sm_log("f4arq: M6d: exportado para .blend com a barra de progresso%s", f ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) { // M6e
        char path[1100], rep[2048] = "";
        if (!sma_data("blend/primitives.blend", path, sizeof path)) {
            bad++;
            sm_log("f4arq: M6e: tests/data/blend/primitives.blend não encontrado  ERRADO");
            return true;
        }
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        int from = s->object_count;
        bool ok = app_import_blend(app, path, &opt, rep, sizeof rep);
        uint64_t tris_a = 0, tris_b = 0;
        for (int i = from; ok && i < s->object_count; i++)
            if (s->objects[i].type == OBJ_MESH && s->objects[i].visible) tris_a += object_eval_mesh(s, &s->objects[i])->tri_count;
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = i >= from && s->objects[i].visible;
        char out[1100];
        const char* t = getenv("TEMP");
        snprintf(out, sizeof out, "%s/tlender_f4arq_golden.glb", t && t[0] ? t : ".");
        IoExportOptions eo;
        io_format_defaults(io_format(IO_FMT_GLTF), NULL, &eo);
        eo.selected_only = true;
        ok = ok && app_export_format(app, IO_FMT_GLTF, out, &eo, NULL, rep, sizeof rep);
        int from2 = s->object_count;
        ok = ok && app_import_format(app, IO_FMT_GLTF, out, NULL, NULL, rep, sizeof rep);
        for (int i = from2; ok && i < s->object_count; i++)
            if (s->objects[i].type == OBJ_MESH) tris_b += s->meshes[s->objects[i].mesh].tri_count;
        bool good = ok && tris_a > 0 && tris_a == tris_b;
        if (!good) bad++;
        sm_log("f4arq: M6e: primitives.blend -> glTF -> Tlender: %llu / %llu triângulos%s", (unsigned long long)tris_b,
               (unsigned long long)tris_a, good ? "" : "  ERRADO");
        return true;
    }
    if (step == 4) { // A8
        static char heavy_env[4096]; // UTF-8 (paths with accents)
        const char* heavy = tl_getenv_utf8("TLENDER_A8_HEAVY", heavy_env, sizeof heavy_env) ? heavy_env : NULL;
        FILE* hf = heavy && heavy[0] ? tl_fopen(heavy, "rb") : NULL;
        if (!hf) {
            sm_log("f4arq: A8: TLENDER_A8_HEAVY não aponta para um .blend desta máquina: pulado");
            return true;
        }
        fclose(hf);
        char rep[2048] = "";
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        int from = s->object_count;
        double t0 = tl_time_seconds();
        bool ok = app_import_blend(app, heavy, &opt, rep, sizeof rep);
        double dt = tl_time_seconds() - t0;
        bool good = ok && s->object_count - from == 1222;
        if (!good) bad++;
        sm_log("f4arq: A8: TigerMother_V2.blend importado em %.2f s (%d objetos)%s", dt, s->object_count - from, good ? "" : "  ERRADO");
        return true;
    }
    if (step == 5) { // M5d
        Sequencer* q = scene_sequencer(s);
        int n0 = q ? q->strip_count : 0;
        int a = q ? seq_strip_add_visual(q, SEQ_TYPE_COLOR, 20, 1.0, 20.0, "SmA") : -1;
        int b = q ? seq_strip_add_visual(q, SEQ_TYPE_COLOR, 21, 10.0, 20.0, "SmB") : -1;
        int x = a >= 0 && b >= 0 ? seq_effect_add(q, SEQ_TYPE_CROSS, a, b) : -1;
        for (int k = 0; q && k < q->strip_count; k++) q->strips[k].select = k >= n0;
        int m = x >= 0 ? seq_meta_make(q) : -1;
        undo_push(app, N_("Fazer meta"));
        char out[1100], err[256] = "";
        const char* t = getenv("TEMP");
        snprintf(out, sizeof out, "%s/tlender_f4arq_meta.blend", t && t[0] ? t : ".");
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        BlendExportReport er;
        bool ok = m >= 0 && app_export_blend(app, out, &eo, &er);
        static Scene back;
        scene_init_empty(&back);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        int metas = 0, inside = 0;
        if (ok && blend_import_file(&back, out, &io, &imp, err, sizeof err)) {
            for (int k = 0; back.seq && k < back.seq->strip_count; k++)
                if (back.seq->strips[k].type == SEQ_TYPE_META && back.seq->strips[k].meta)
                    metas++, inside += back.seq->strips[k].meta->strip_count;
            blend_import_free(&imp);
        }
        scene_clear(&back);
        bool good = ok && metas == 1 && inside == 3;
        if (!good) bad++;
        sm_log("f4arq: M5d: Fazer meta com 3 strips, exportada e importada: %d meta com %d strips%s", metas, inside, good ? "" : "  ERRADO");
        return true;
    }
    if (step < 9) return true; // a few frames draw the imported scene
    app_undo_goto(app, base_pos);
    bool gone = s->object_count == base_objects;
    if (!gone) bad++;
    sm_log("f4arq: desfazer volta à cena de antes (%d objetos)%s", s->object_count, gone ? "" : "  ERRADO");
    sm_log(bad ? "f4arq: FALHOU (%d coisa(s) fora do esperado)" : "f4arq: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
