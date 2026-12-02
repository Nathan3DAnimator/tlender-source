// Preferences > AI > "Mocap models" (mocap_models.h): the video mocap's networks, what each one does, its author and
// license, its size and SHA-256, whether it is installed; downloads the missing ones of a set in the background with a
// progress bar, removes one, opens the folder. The mocap tab (MC11) points here when a model is missing.
// Also "Key models" (25/11/2026): the rotoscoping's matting models (ViTMatte), the same catalog and downloader.
#include <stdio.h>
#include <string.h>

#include "crashlog.h"
#include "mocap_models.h"
#include "nn_runtime.h"
#include "platform.h"
#include "ui.h"

// The table of a list of models: name and what it does, license, size, state (installed / downloading / not).
static void models_table(const char* id, const MocapModelInfo* const* list, int n) {
    float s = ui_s();
    const MocapModelsJob* job = mocap_models_job();
    bool running = tl_atomic_load((volatile int32_t*)&job->running) != 0;
    if (!igBeginTable(id, 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0.0f)) return;
    igTableSetupColumn(TR("Modelo"), 0, 3.0f, 0);
    igTableSetupColumn(TR("Licença"), 0, 1.4f, 0);
    igTableSetupColumn(TR("Tamanho"), 0, 0.8f, 0);
    igTableSetupColumn("", 0, 1.2f, 0);
    igTableHeadersRow();
    for (int i = 0; i < n; i++) {
        const MocapModelInfo* m = list[i];
        igPushID_Str(m->id);
        igTableNextRow(0, 0.0f);
        igTableNextColumn();
        igTextUnformatted(m->name, NULL);
        if (igIsItemHovered(0))
            igSetTooltip("%s\n%s: %s\n%s\nSHA-256: %s", TR(m->what), TR("Autor"), m->author, m->url, m->sha256);
        igSameLine(0, 6 * s);
        igTextDisabled("%s", TR(m->what));
        igTableNextColumn();
        igTextUnformatted(m->license, NULL);
        if (igIsItemHovered(0)) igSetTooltip("%s", m->license_url);
        igTableNextColumn();
        igText("%.0f MB", (double)m->size / (1024.0 * 1024.0));
        igTableNextColumn();
        bool inst = mocap_model_installed(m);
        if (running && job->current == m) {
            float f = job->total ? (float)((double)job->done / (double)job->total) : 0.0f;
            igProgressBar(f, V2(-1, 0), NULL);
        } else if (inst) {
            igTextColored(V4(0.45f, 0.85f, 0.45f, 1.0f), "%s", TR("Instalado"));
            igSameLine(0, 6 * s);
            igBeginDisabled(running);
            if (igSmallButton(TR("Remover"))) mocap_model_remove(m);
            igEndDisabled();
        } else {
            igTextDisabled("%s", TR("Não baixado"));
        }
        igPopID();
    }
    igEndTable();
}

// Preferences > AI > the key's models: the matting of the rotoscoping (roto_matte.h).
void ui_matte_models_panel(App* app) {
    float s = ui_s();
    if (!ui_panel_begin("matte_models", TR("Modelos do recorte (key)"), false, NULL)) {
        ui_panel_end();
        return;
    }
    igTextWrapped("%s", TR("A rede que acha o alfa fino na borda do recorte da rotoscopia (cabelo, bordas suaves, sem tela verde). "
                           "Não vem no pacote: é baixada só da fonte oficial e conferida pelo SHA-256. Sem ela, o recorte "
                           "usa o caminho próprio (filtro guiado)."));
    char dir[1024];
    matte_models_dir(dir, sizeof dir);
    igTextDisabled("%s", dir);
    igSameLine(0, 8 * s);
    igPushID_Str("matte"); // (the same labels as the mocap panel's)
    if (igSmallButton(TR("Abrir pasta"))) crash_open_folder(dir, NULL);
    igPopID();
    char why[512];
    if (!nn_runtime_available(why, sizeof why)) igTextColored(V4(0.95f, 0.6f, 0.3f, 1.0f), "%s", why);
    igSpacing();
    const MocapModelInfo* list[8];
    int n = mocap_model_set(MOCAP_SET_KEY, list, 4);
    const MocapModelInfo* a[4];
    int na = mocap_model_set(MOCAP_SET_KEY_HQ, a, 4);
    for (int i = 0; i < na && n < 8; i++) list[n++] = a[i];
    models_table("##mattemodels", list, n);
    igSpacing();
    const MocapModelsJob* job = mocap_models_job();
    bool running = tl_atomic_load((volatile int32_t*)&job->running) != 0;
    if (running) {
        igText(TR("Baixando %d de %d: %s"), job->index + 1, job->count, job->current ? job->current->name : "");
        igSameLine(0, 8 * s);
        igPushID_Str("matte");
        if (igSmallButton(TR("Cancelar"))) mocap_models_cancel();
        igPopID();
    } else if (n > 0) {
        igBeginDisabled(mocap_models_ready(MOCAP_SET_KEY));
        if (igButton(TR("Baixar o modelo do recorte"), V2(0, 0))) mocap_models_start(MOCAP_SET_KEY);
        igEndDisabled();
        igSetItemTooltip("%s", TR("ViTMatte-S, cerca de 100 MB."));
        if (na > 0) {
            igSameLine(0, 8 * s);
            igBeginDisabled(mocap_models_ready(MOCAP_SET_KEY_HQ));
            if (igButton(TR("Baixar o de alta qualidade"), V2(0, 0))) mocap_models_start(MOCAP_SET_KEY_HQ);
            igEndDisabled();
            igSetItemTooltip("%s", TR("ViTMatte-B, cerca de 370 MB: usado no lugar do S quando instalado."));
        }
        if (job->error[0]) igTextColored(V4(0.95f, 0.45f, 0.4f, 1.0f), "%s", job->error);
    } else {
        igTextDisabled("%s", TR("No celular o recorte usa o caminho próprio."));
    }
    // the PBR maps of the key (key_pbr.h): MoGe-2's normals (downloaded), Marigold's material (PC, from its export)
    igSpacing();
    igSeparator();
    igTextWrapped("%s", TR("Mapas PBR do recorte: o MoGe-2 faz o mapa normal (baixado da fonte oficial, conferido pelo SHA-256); "
                           "o Marigold faz albedo, rugosidade e metálico (só no PC: rode tools/fetch_marigold.ps1, que baixa os "
                           "pesos oficiais e exporta, e instale a pasta abaixo). Sem eles, o caminho próprio."));
    char pdir[1024];
    pbr_models_dir(pdir, sizeof pdir);
    igTextDisabled("%s", pdir);
    igSameLine(0, 8 * s);
    igPushID_Str("pbr");
    if (igSmallButton(TR("Abrir pasta"))) crash_open_folder(pdir, NULL);
    igPopID();
    const MocapModelInfo* pl[8];
    int pn = mocap_model_set(MOCAP_SET_PBR, pl, 8);
    const MocapModelInfo* ph[8];
    int phn = mocap_model_set(MOCAP_SET_PBR_HQ, ph, 8);
    for (int i = 0; i < phn && pn < 8; i++) pl[pn++] = ph[i];
    int pm = mocap_model_set(MOCAP_SET_PBR_MAT, ph, 8);
    for (int i = 0; i < pm && pn < 8; i++) pl[pn++] = ph[i];
    models_table("##pbrmodels", pl, pn);
    if (!running && pn > 0) {
        igBeginDisabled(mocap_models_ready(MOCAP_SET_PBR));
        if (igButton(TR("Baixar o MoGe-2 (normal)"), V2(0, 0))) mocap_models_start(MOCAP_SET_PBR);
        igEndDisabled();
        igSetItemTooltip("%s", TR("MoGe-2 ViT-S, cerca de 140 MB."));
        if (phn > 0) {
            igSameLine(0, 8 * s);
            igBeginDisabled(mocap_models_ready(MOCAP_SET_PBR_HQ));
            if (igButton(TR("Baixar o ViT-B"), V2(0, 0))) mocap_models_start(MOCAP_SET_PBR_HQ);
            igEndDisabled();
            igSetItemTooltip("%s", TR("MoGe-2 ViT-B, cerca de 420 MB: usado no lugar do ViT-S quando instalado."));
        }
        if (pm > 0) {
            static char mdir[1024];
            igSetNextItemWidth(-1);
            igInputTextWithHint("##marigolddir", TR("Pasta do export do Marigold"), mdir, sizeof mdir, 0, NULL, NULL);
            igBeginDisabled(mdir[0] == 0 || mocap_models_ready(MOCAP_SET_PBR_MAT));
            if (igButton(TR("Instalar o Marigold desta pasta"), V2(0, 0))) {
                char err[512] = "";
                bool ok = true;
                for (int i = 0; i < pm && ok; i++)
                    if (!mocap_model_installed(ph[i])) ok = mocap_model_install(ph[i], mdir, NULL, NULL, err, sizeof err);
                if (!ok) app_set_status(app, "%s", err);
            }
            igEndDisabled();
        }
    }
    ui_panel_end();
}

void ui_mocap_models_panel(App* app) {
    (void)app;
    float s = ui_s();
    if (!ui_panel_begin("mocap_models", TR("Modelos do mocap por vídeo"), false, NULL)) {
        ui_panel_end();
        return;
    }
    igTextWrapped("%s", TR("As redes que acham o corpo (133 pontos, com mãos e pés) e o rosto (478 pontos e as formas ARKit) nos "
                           "vídeos. Não vêm no pacote: são baixadas no primeiro uso, só das fontes oficiais, conferidas pelo "
                           "SHA-256, e todas permitem uso comercial."));
    char dir[1024];
    mocap_models_dir(dir, sizeof dir);
    igTextDisabled("%s", dir);
    igSameLine(0, 8 * s);
    if (igSmallButton(TR("Abrir pasta"))) crash_open_folder(dir, NULL);
    char why[512];
    if (!nn_runtime_available(why, sizeof why)) igTextColored(V4(0.95f, 0.6f, 0.3f, 1.0f), "%s", why);
    igSpacing();
    const MocapModelsJob* job = mocap_models_job();
    bool running = tl_atomic_load((volatile int32_t*)&job->running) != 0;
    {
        const MocapModelInfo* list[8];
        int n = 0;
        // this platform's models: the two sets (the phone: the light one and its runtime)
        const MocapModelInfo* a[8];
        int na = mocap_model_set(MOCAP_SET_LIVE, a, 8);
        for (int i = 0; i < na; i++) list[n++] = a[i];
        na = mocap_model_set(MOCAP_SET_HIGH, a, 8);
        for (int i = 0; i < na; i++) {
            bool dup = false;
            for (int k = 0; k < n; k++) dup |= list[k] == a[i];
            if (!dup && n < 8) list[n++] = a[i];
        }
        models_table("##mocapmodels", list, n);
    }
    igSpacing();
    if (running) {
        igText(TR("Baixando %d de %d: %s"), job->index + 1, job->count, job->current ? job->current->name : "");
        igSameLine(0, 8 * s);
        if (igSmallButton(TR("Cancelar"))) mocap_models_cancel();
    } else {
        bool live = mocap_models_ready(MOCAP_SET_LIVE), high = mocap_models_ready(MOCAP_SET_HIGH);
        igBeginDisabled(live);
        if (igButton(TR("Baixar o conjunto ao vivo"), V2(0, 0))) mocap_models_start(MOCAP_SET_LIVE);
        igEndDisabled();
        igSetItemTooltip("%s", TR("Detector e corpo leves e o rosto: a webcam, o celular e a prévia (cerca de 140 MB)."));
#ifndef __ANDROID__
        igSameLine(0, 8 * s);
        igBeginDisabled(high);
        if (igButton(TR("Baixar o conjunto de alta qualidade"), V2(0, 0))) mocap_models_start(MOCAP_SET_HIGH);
        igEndDisabled();
        igSetItemTooltip("%s", TR("Detector e corpo maiores, para depois de gravar (cerca de 310 MB)."));
#else
        (void)high;
#endif
        if (job->error[0]) igTextColored(V4(0.95f, 0.45f, 0.4f, 1.0f), "%s", job->error);
    }
    ui_panel_end();
}
