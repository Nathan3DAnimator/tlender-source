// TLENDER_SMOKE=matux (the materials wave, 2026-11-14): in the running program, with the mouse given to ImGui (never the
// system's): an image dropped from Windows on the Shader Editor becomes an Image Texture on the Base Color; hovering the
// Principled BSDF's header shows the manual's tip; the material library opens, its spheres get rendered, the search
// finds "ouro" and a click on the cell puts Gold on the cube; the search ignores accents ("ceramica"), empty shows every
// material; opened for a layer, a click on Marble adds it as a layer that the Material tab lists; a parameter exposed
// shows in the tab; an instance follows its parent's parameter. TLENDER_SMOKE_HOLD=<frames> keeps the library (every
// material) on screen at the end (a screenshot). Ends "matux: OK" or "matux: FALHOU".
#include "material_instance.h"
#include "material_layers.h"
#include "material_presets.h"
#include "ui_matlib.h"
#include "ui_node_tips.h"
#include "node_wrangler.h"
#include "app_assets.h"

static int mxs_bad, mxs_wait;
static char mxs_image[1024];

static void mxs_expect(bool ok, const char* what) {
    if (!ok) mxs_bad++;
    sm_log("matux: %s%s", what, ok ? "" : "  ERRADO");
}

static int mxs_area(App* app, int editor) {
    Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == editor) return i;
    return -1;
}

static bool mxs_over(App* app, int editor, float fx, float fy, float* x, float* y) {
    int n = mxs_area(app, editor);
    if (n < 0) return false;
    Screen* sc = app_screen(app);
    *x = sc->n[n].x + sc->n[n].w * fx;
    *y = sc->n[n].y + sc->n[n].h * fy;
    app_smoke_hold_mouse(true, *x, *y);
    return true;
}

static Material* mxs_active_material(App* app) {
    Scene* s = &app->scene;
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    int m = o ? object_active_material(s, o) : -1;
    return m >= 0 ? &s->materials[m] : NULL;
}

// A 2 x 2 BMP in the temp folder (the drop needs a real file to read)
static bool mxs_write_bmp(const char* path) {
    static const unsigned char bmp[] = {
        'B', 'M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 16, 0, 0, 0,
        0x13, 0x0B, 0, 0, 0x13, 0x0B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0 };
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(bmp, 1, sizeof bmp, f) == sizeof bmp;
    fclose(f);
    return ok;
}

// Waits on the library's sphere of preset p (or gives up after ~8 s); true while still waiting
static bool mxs_wait_thumb(int p) {
    if (ui_matlib_thumb_ready(p) || ++mxs_wait > 500) return false;
    g_sm.step--;
    return true;
}

static bool matux_step(App* app, int step) {
    ImGuiIO* io = igGetIO_Nil();
    static float hx, hy;
    switch (step) {
    case 0: {
        mxs_bad = 0;
        app_set_workspace(app, WS_SHADING);
        sm_back_to_object(app);
        sm_select_mesh(app);
        app_material_preset(app, MATPRESET_PLASTIC_MATTE); // a fresh material on the cube
        ui_properties_show_tab("material");
        return true;
    }
    case 1: return true;
    case 2: { // an image from Windows dropped on the Shader Editor
        const char* tmp = getenv("TEMP");
        snprintf(mxs_image, sizeof mxs_image, "%s/matux_parede.bmp", tmp ? tmp : ".");
        for (char* c = mxs_image; *c; c++)
            if (*c == '\\') *c = '/';
        mxs_expect(mxs_write_bmp(mxs_image), "imagem de teste gravada");
        float x, y;
        mxs_expect(mxs_over(app, ED_SHADER, 0.3f, 0.5f, &x, &y), "Editor de shader na tela");
        const char* p = mxs_image;
        app_assets_os_drop(app, 1, &p, x, y);
        return true;
    }
    case 3: return true;
    case 4: return true;
    case 5: {
        Material* m = mxs_active_material(app);
        NodeTree* t = m ? m->tree : NULL;
        int img = -1, pr = t ? nodetree_surface_principled(t) : -1;
        for (int i = 0; t && i < t->node_count; i++)
            if (t->nodes[i].type == NODE_TEX_IMAGE && strstr(t->nodes[i].image, "matux_parede")) img = i;
        sm_log("matux: depois de soltar: %d nodes, imagem no node %d (%s)", t ? t->node_count : 0, img, img >= 0 ? t->nodes[img].image : "-");
        int l = pr >= 0 ? nodetree_input_link(t, pr, 0) : -1;
        mxs_expect(img >= 0 && l >= 0 && t->links[l].from == img, "soltar a imagem: Textura de imagem na Cor base");
        // the Principled's header under the mouse: the manual's tip
        bool at = pr >= 0 && node_editor_node_header(pr, &hx, &hy);
        mxs_expect(at, "o cabeçalho do BSDF Principled foi desenhado");
        if (at) app_smoke_hold_mouse(true, hx, hy);
        mxs_wait = 0;
        return true;
    }
    case 6: { // ~0.5 s over it
        int type, kind, frame;
        if (++mxs_wait < 50 && !(ui_node_tip_last(&type, &kind, &frame) && frame >= igGetFrameCount() - 1)) {
            g_sm.step--;
            return true;
        }
        bool shown = ui_node_tip_last(&type, &kind, &frame) && type == NODE_BSDF_PRINCIPLED && kind == NODE_TIP_SUMMARY;
        char what[160];
        snprintf(what, sizeof what, "dica do manual sobre o cabeçalho do Principled (%d quadros)", mxs_wait);
        mxs_expect(shown, what);
        ui_matlib_open(app, MATLIB_APPLY);
        ui_matlib_set_query("ouro");
        mxs_wait = 0;
        return true;
    }
    case 7: return mxs_wait_thumb(MATPRESET_GOLD) || true;
    case 8: {
        char what[160];
        snprintf(what, sizeof what, "biblioteca: \"ouro\" mostra %d material(is), a esfera feita em %d quadros", ui_matlib_shown(), mxs_wait);
        mxs_expect(ui_matlib_is_open() && ui_matlib_shown() == 1 && ui_matlib_thumb_ready(MATPRESET_GOLD), what);
        float x, y;
        bool at = ui_matlib_cell_center(MATPRESET_GOLD, &x, &y);
        mxs_expect(at, "a célula do Ouro desenhada");
        if (at) app_smoke_hold_mouse(true, x, y);
        return true;
    }
    case 9: {
        ImGuiContext* g = igGetCurrentContext();
        sm_log("matux: mouse %.0f %.0f sobre a janela %s, ativo %u", io->MousePos.x, io->MousePos.y,
               g->HoveredWindow ? g->HoveredWindow->Name : "-", (unsigned)igGetActiveID());
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
        return true;
    }
    case 10: {
        ImGuiContext* g = igGetCurrentContext();
        sm_log("matux: pressionado: ativo %u, janela %s, foco %s", (unsigned)igGetActiveID(), g->HoveredWindow ? g->HoveredWindow->Name : "-",
               g->NavWindow ? g->NavWindow->Name : "-");
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
        return true;
    }
    case 11: {
        Material* m = mxs_active_material(app);
        sm_log("matux: escolhido %d, material ativo %s", ui_matlib_last_pick(), m ? m->name : "-");
        mxs_expect(ui_matlib_last_pick() == MATPRESET_GOLD && m && !strncmp(m->name, TR("Ouro"), strlen(TR("Ouro"))),
                   "clicar no Ouro: o cubo ganha o material Ouro");
        ui_matlib_set_query("");
        return true;
    }
    case 12: {
        char what[96];
        snprintf(what, sizeof what, "busca vazia: todos os %d materiais (%d)", MATPRESET_COUNT, ui_matlib_shown());
        mxs_expect(ui_matlib_shown() == MATPRESET_COUNT, what);
        mxs_expect(ui_matlib_matches(MATPRESET_CERAMIC, "ceramica") && ui_matlib_matches(MATPRESET_SKIN_DARK, "pele") &&
                       !ui_matlib_matches(MATPRESET_GOLD, "vidro"),
                   "a busca ignora acentos e acha pelas palavras");
        ui_matlib_set_query("pele");
        return true;
    }
    case 13: {
        mxs_expect(ui_matlib_shown() >= 2, "\"pele\": as duas peles");
        ui_matlib_close();
        ui_matlib_open(app, MATLIB_LAYER); // a layer over the Gold
        ui_matlib_set_query("marmore");
        mxs_wait = 0;
        return true;
    }
    case 14: return mxs_wait_thumb(MATPRESET_MARBLE) || true;
    case 15: {
        float x, y;
        bool at = ui_matlib_cell_center(MATPRESET_MARBLE, &x, &y);
        mxs_expect(at && ui_matlib_shown() == 1, "camada da biblioteca: o Mármore na busca");
        if (at) app_smoke_hold_mouse(true, x, y);
        return true;
    }
    case 16: ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true); return true;
    case 17: ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false); return true;
    case 18: return true;
    case 19: {
        Material* m = mxs_active_material(app);
        MatLayer ls[MATLAYER_MAX];
        int n = m ? matlayer_list(m->tree, ls, MATLAYER_MAX) : 0;
        mxs_expect(n == 2 && !strcmp(m->tree->nodes[ls[1].mix].label, TR("Mármore")) && !ui_matlib_is_open(),
                   "clicar no Mármore: uma camada nova por cima do Ouro, a janela fecha");
        char what[96];
        snprintf(what, sizeof what, "a aba Material lista as camadas (%d)", ui_matlayers_drawn());
        mxs_expect(ui_matlayers_drawn() == 2, what);
        if (n == 2) {
            matlayer_set_mask(m->tree, 1, MATMASK_TOP);
            int p = nodetree_surface_principled(m->tree); // none: the surface is a mix now; the base's shader
            (void)p;
            int expo = matparam_expose(m->tree, ls[0].shader, nw_input(NODE_BSDF_PRINCIPLED, "Roughness"));
            mxs_expect(expo >= 0, "expor a Rugosidade do Ouro");
            undo_push(app, N_("Expor como parâmetro"));
        }
        return true;
    }
    case 20: return true;
    case 21: {
        char what[96];
        snprintf(what, sizeof what, "a aba Material mostra o parâmetro (%d)", ui_matparams_drawn());
        mxs_expect(ui_matparams_drawn() == 1, what);
        Scene* s = &app->scene;
        Object* o = &s->objects[s->active];
        int base = object_active_material(s, o);
        int inst = scene_add_material_instance(s, base);
        if (inst >= 0) object_set_material(o, inst);
        undo_push(app, N_("Criar instância de material"));
        // the parent's roughness changes: the instance follows (the sync in the main loop)
        NodeTree* bt = s->materials[base].tree;
        int ps[MATPARAM_MAX];
        if (matparam_list(bt, ps, MATPARAM_MAX) == 1) bt->nodes[ps[0]].value[0] = 0.77f;
        return true;
    }
    case 22: return true;
    case 23: {
        Material* m = mxs_active_material(app);
        int ps[MATPARAM_MAX];
        bool follows = m && m->instance_of && matparam_list(m->tree, ps, MATPARAM_MAX) == 1 && fabsf(m->tree->nodes[ps[0]].value[0] - 0.77f) < 1e-6f;
        mxs_expect(follows, "a instância segue a rugosidade do material base");
        mxs_expect(ui_matparams_drawn() == 1, "a aba Material da instância mostra só o parâmetro");
        ui_matlib_open(app, MATLIB_APPLY); // every material, for the screenshot
        ui_matlib_set_query("");
        app_smoke_hold_mouse(false, 0, 0);
        return true;
    }
    case 24: { // TLENDER_SMOKE_HOLD=<frames>: the library stays on screen (a screenshot)
        static int hold = -1;
        if (hold < 0) {
            const char* e = getenv("TLENDER_SMOKE_HOLD");
            hold = e ? atoi(e) / 9 : 0;
        }
        if (hold > 0) {
            hold--;
            g_sm.step--;
        }
        return true;
    }
    case 25:
        ui_matlib_close();
        remove(mxs_image);
        app_set_workspace(app, WS_LAYOUT);
        sm_log(mxs_bad ? "matux: FALHOU (%d coisa(s) fora do esperado)" : "matux: OK (%d coisa(s) fora do esperado)", mxs_bad);
        return false;
    }
    return false;
}
