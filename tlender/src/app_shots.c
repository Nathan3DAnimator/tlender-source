// The shots in the app (app_shots.h; plan item P4).
#include "app_shots.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "seq_render.h"
#include "sequencer.h"
#include "shots.h"

bool app_shots_launch_queue(const char* queue_utf8); // app_shots_launch.c

static void shots_done(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

void app_shot_add(App* app) {
    Scene* s = &app->scene;
    const ShotList* l = s->shots;
    int start = s->frame_start, end = s->frame_end;
    if (l && l->count) {
        int last = l->shots[0].end;
        for (int i = 1; i < l->count; i++)
            if (l->shots[i].end > last) last = l->shots[i].end;
        start = last + 1, end = last + 48;
    }
    int cam = s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CAMERA ? s->active : render_find_camera(s);
    int idx = shot_add(s, "", start, end, cam);
    if (idx < 0) {
        app_set_status(app, TR("Shots: a lista está cheia (%d)"), TL_MAX_SHOTS);
        return;
    }
    if (end > s->frame_end) s->frame_end = end; // the timeline reaches the new shot
    app_set_status(app, TR("Shot %s: quadros %d a %d, câmera %s"), s->shots->shots[idx].name, start, end, cam >= 0 ? s->objects[cam].name : TR("(a da cena)"));
    shots_done(app, N_("Novo shot"));
}

void app_shot_remove(App* app, int index) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count) return;
    shot_remove(s, index);
    shots_done(app, N_("Remover shot"));
}

void app_shot_rename(App* app, int index, const char* name) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count || !name || !name[0]) return;
    shot_rename(s, index, name);
    undo_push(app, N_("Renomear shot"));
}

void app_shot_set_range(App* app, int index, int start, int end, bool done) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count) return;
    Shot* sh = &s->shots->shots[index];
    if (sh->start != start || sh->end != end) {
        sh->start = start;
        sh->end = end < start ? start : end;
        app_evaluate(app);
    }
    if (done) {
        shot_set_range(s, index, sh->start, sh->end); // the list back in order of start
        undo_push(app, N_("Intervalo do shot"));
    }
}

void app_shot_set_camera(App* app, int index, int camera) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count) return;
    shot_set_camera(s, index, camera);
    shots_done(app, N_("Câmera do shot"));
}

void app_shot_set_enabled(App* app, int index, bool enabled) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count) return;
    s->shots->shots[index].enabled = enabled;
    undo_push(app, enabled ? N_("Ligar shot") : N_("Desligar shot"));
}

void app_shots_set_use(App* app, bool use) {
    Scene* s = &app->scene;
    if (!s->shots || s->shots->use == use) return;
    s->shots->use = use;
    shots_done(app, use ? N_("Corte pelos shots") : N_("Corte pelos shots desligado"));
}

void app_shot_goto(App* app, int index) {
    Scene* s = &app->scene;
    if (!s->shots || index < 0 || index >= s->shots->count) return;
    s->shots->active = index;
    app_set_frame(app, s->shots->shots[index].start);
}

void app_shots_fit_range(App* app) {
    Scene* s = &app->scene;
    const ShotList* l = s->shots;
    if (!l || !l->count) return;
    int a = l->shots[0].start, b = l->shots[0].end;
    for (int i = 1; i < l->count; i++) {
        if (l->shots[i].start < a) a = l->shots[i].start;
        if (l->shots[i].end > b) b = l->shots[i].end;
    }
    s->frame_start = a, s->frame_end = b;
    undo_push(app, N_("Intervalo da cena pelos shots"));
}

bool app_shots_write_queue(App* app, int accum, bool video, char* out_path, size_t cap) {
    Scene* s = &app->scene;
    if (cap) out_path[0] = '\0';
    if (!s->shots || !s->shots->count) {
        app_set_status(app, TR("Fila de render: a cena não tem shots"));
        return false;
    }
    if (!app->filepath[0]) {
        app_set_status(app, TR("Fila de render: salve a cena primeiro (a fila roda sobre o arquivo salvo)"));
        return false;
    }
    char base[TL_PATH_MAX];
    snprintf(base, sizeof base, "%s", app->filepath);
    char* dot = strrchr(base, '.');
    if (dot && dot > strrchr(base, '/') && dot > strrchr(base, '\\')) *dot = '\0';
    const char* slash = strrchr(base, '/');
    const char* back = strrchr(base, '\\');
    const char* name = slash > back ? slash + 1 : back ? back + 1 : base;
    snprintf(out_path, cap, "%s.fila.txt", base);
    FILE* f = tl_fopen(out_path, "w");
    if (!f) {
        app_set_status(app, TR("Fila de render: não foi possível gravar %s"), out_path);
        return false;
    }
    fprintf(f, "# Tlender: fila de render do episodio (tlender.exe --queue \"este arquivo\"). Rodar de novo continua de onde parou.\n");
    fprintf(f, "--render \"%s\" --shots", app->filepath);
    if (accum > 1) fprintf(f, " --accum %d", accum);
    if (video) fprintf(f, " --video \"//%s.mp4\"", name);
    fprintf(f, "\n");
    fclose(f);
    return true;
}

bool app_shots_render_queue(App* app, int accum, bool video) {
    char queue[TL_PATH_MAX + 32];
    if (!app_shots_write_queue(app, accum, video, queue, sizeof queue)) return false;
    if (!app_shots_launch_queue(queue)) {
        app_set_status(app, TR("Fila de render: não foi possível iniciar o processo; rode: tlender.exe --queue \"%s\""), queue);
        return false;
    }
    app_set_status(app, TR("Fila de render iniciada em outro processo (progresso em %s.log); o programa fica livre"), queue);
    return true;
}

int app_shots_to_sequencer(App* app) {
    Scene* s = &app->scene;
    const ShotList* l = s->shots;
    if (!l || !l->count) return 0;
    char dir[TL_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", app->filepath);
    char* a = strrchr(dir, '\\');
    char* b = strrchr(dir, '/');
    char* cut = a > b ? a : b;
    if (cut) *cut = '\0';
    else snprintf(dir, sizeof dir, ".");
    OutputSettings o = s->render.out;
    char base[TL_OUTPUT_PATH_LEN];
    snprintf(base, sizeof base, "%s", o.filepath);
    a = strrchr(base, '\\');
    b = strrchr(base, '/');
    cut = a > b ? a : b;
    if (cut) cut[1] = '\0';
    else base[0] = '\0';
    int added = 0, missing = 0;
    for (int i = 0; i < l->count; i++) {
        const Shot* sh = &l->shots[i];
        if (!sh->enabled) continue;
        char fname[TL_SHOT_NAME_LEN], path[1400], err[200] = "";
        shot_file_name(sh, fname, sizeof fname);
        snprintf(o.filepath, sizeof o.filepath, "%s%s/%s_####", base, fname, fname);
        output_frame_path(&o, dir, sh->start, path, sizeof path);
        if (!tl_file_stat(path, NULL, NULL, NULL)) {
            missing++;
            continue;
        }
        if (seq_add_image(s, path, 1, (double)sh->start, true, SEQ_FIT_FIT, err, sizeof err) >= 0) added++;
        else missing++;
    }
    if (added) {
        app_set_status(app, missing ? TR("%d shots viraram faixas no sequenciador; %d sem quadros renderizados") : TR("%d shots viraram faixas no sequenciador"), added,
                       missing);
        shots_done(app, N_("Shots para o sequenciador"));
    } else app_set_status(app, TR("Shots para o sequenciador: nenhum shot tem quadros renderizados ainda (rode a fila de render)"));
    return added;
}
