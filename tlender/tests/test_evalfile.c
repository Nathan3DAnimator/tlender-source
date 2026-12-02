// eval-file <file.tlend> [frames]: a user's scene measured without the interface (what playing it costs on the CPU,
// stage by stage; what saving it and one undo step cost). TLENDER_MOD_LOG=1 adds every modifier stage of the last
// frame to the log. Reads the file, writes only a temporary copy (or keeps the save at the third argument).
#include "action.h"
#include "modifier_eval.h"

static int eval_file(const char* path, int frames, const char* keep) {
    static Scene s;
    char err[256] = "";
    double t0 = tl_time_seconds();
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("abrir: %.0f ms, %d objetos, skinning na GPU %d\n", (tl_time_seconds() - t0) * 1000.0, s.object_count, s.gpu_skinning ? 1 : 0);
    s.gpu_skinning = true; // as the app (the Armature-only meshes are drawn by the GPU)
    int f0 = s.frame_start;
    double stage[SCENE_STAGE_COUNT] = { 0 }, anim = 0.0, eval = 0.0, worst = 0.0;
    int n = 0;
    bool log = getenv("TLENDER_MOD_LOG") != NULL;
    mods_set_stage_log(false);
    for (int i = 0; i < frames + 3; i++) {
        if (log && i == frames + 2) mods_set_stage_log(true); // the last frame, stage by stage
        double a = tl_time_seconds();
        anim_evaluate_scene(&s, (float)(f0 + i));
        s.frame_current = f0 + i;
        double b = tl_time_seconds();
        scene_evaluate(&s, -1);
        double c = tl_time_seconds();
        if (i < 3) continue; // the caches and stencils settle first
        SceneEvalStats es = scene_eval_stats(&s);
        for (int k = 0; k < SCENE_STAGE_COUNT; k++) stage[k] += es.stage_ms[k];
        anim += b - a, eval += c - b, worst = fmax(worst, c - b);
        n++;
    }
    if (!n) return 1;
    // The same frame evaluated from scratch with every stage in full (no templates, stencils nor positions paths): the
    // results must be the ones the fast paths gave
    {
        static Scene ref;
        int last = f0 + frames + 2;
        mods_set_stage_log(false);
        mods_set_templates(false);
        if (scene_load_file(&ref, NULL, path, err, sizeof err)) {
            ref.gpu_skinning = true;
            anim_evaluate_scene(&ref, (float)last);
            ref.frame_current = last;
            scene_evaluate(&ref, -1);
            float worst_d = 0.0f;
            int compared = 0, differ = 0;
            for (int i = 0; i < s.object_count && i < ref.object_count; i++) {
                const Object* o = &s.objects[i];
                if (o->type != OBJ_MESH || o->mesh < 0) continue;
                const Mesh* a = object_eval_mesh(&s, o);
                const Mesh* b = object_eval_mesh(&ref, &ref.objects[i]);
                if (!a || !b) continue;
                compared++;
                if (a->vert_count != b->vert_count) {
                    printf("  DIFERENTE %s: %u x %u vértices\n", o->name, a->vert_count, b->vert_count);
                    differ++;
                    continue;
                }
                float d = 0.0f;
                uint32_t dv = 0;
                for (uint32_t v = 0; v < a->vert_count; v++) {
                    float dd = v3_len(v3_sub(a->co[v], b->co[v]));
                    if (dd > d) d = dd, dv = v;
                }
                if (d > 1e-4f) {
                    printf("  DIFERENTE %s: %.6f no vértice %u de %u (%.3f %.3f %.3f)\n", o->name, d, dv, a->vert_count,
                           b->co[dv].x, b->co[dv].y, b->co[dv].z);
                    differ++;
                }
                worst_d = fmaxf(worst_d, d);
            }
            printf("conferência com a pilha inteira: %d malhas, %d diferentes, maior distância %.2e\n", compared, differ, worst_d);
        }
        mods_set_templates(true);
    }
    printf("%d quadros: animação %.2f ms, scene_evaluate %.2f ms (pior %.2f)\n", n, anim * 1000.0 / n, eval * 1000.0 / n, worst * 1000.0);
    for (int k = 0; k < SCENE_STAGE_COUNT; k++)
        if (stage[k] / n >= 0.05) printf("  etapa %s: %.2f ms\n", scene_stage_name(k), stage[k] / n);
    SceneProfItem items[24];
    int ni = scene_eval_profile_items(&s, items, 24);
    for (int k = 0; k < ni; k++)
        if (items[k].ms >= 0.2f) printf("  %s (%s): %.2f ms\n", s.objects[items[k].object].name, items[k].kind ? "modificadores" : "deformar", items[k].ms);
    // the animation's size and one undo step's copy of it (app.c's undo_capture copies the actions)
    size_t keys = 0;
    int curves = 0;
    for (int i = 0; i < s.action_cap; i++)
        for (int c = 0; s.actions[i].used && c < s.actions[i].curve_count; c++) keys += (size_t)s.actions[i].curves[c].count, curves++;
    double ta = tl_time_seconds();
    Action* copy = calloc(s.action_cap ? (size_t)s.action_cap : 1, sizeof *copy);
    for (int i = 0; copy && i < s.action_cap; i++)
        if (s.actions[i].used) action_copy(&copy[i], &s.actions[i]);
    double tb = tl_time_seconds();
    for (int i = 0; copy && i < s.action_cap; i++)
        if (copy[i].used) action_free(&copy[i]);
    free(copy);
    double tc = tl_time_seconds();
    printf("animação: %d curvas, %zu keys (%.1f MB); copiar %.1f ms, soltar %.1f ms\n", curves, keys,
           (double)(keys * sizeof(BezKey)) / (1024.0 * 1024.0), (tb - ta) * 1000.0, (tc - tb) * 1000.0);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", keep ? keep : "eval_file_salvo.tlend");
    View3D v;
    view3d_init(&v);
    double ts = tl_time_seconds();
    bool saved = scene_save_file(&s, &v, tmp, err, sizeof err);
    printf("salvar: %.0f ms (%s)\n", (tl_time_seconds() - ts) * 1000.0, saved ? "ok" : err);
    if (!keep) tl_remove_file(tmp);
    return 0;
}
