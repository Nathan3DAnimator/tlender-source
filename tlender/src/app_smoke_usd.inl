// The in-app test phases of the F4-4 block (USD, materials and caches), included at the end of app_smoke.c.
//
// TLENDER_SMOKE=f4usd (P6): a USD stage of two layers imported by File > Import (app_import_format), the cube moved by the
// transform the modal runs, the sphere hidden, the box deleted, then File > Export > USD with "Só as edições": the source
// files stay as they were and the layer, read back, has the moved cube without the box. The MaterialX row of the
// Material properties is drawn; the cube's material goes out to a .mtlx and comes back. Undo returns to the scene
// before the import (without the link). Ends "f4usd: OK" or "f4usd: FALHOU".
// TLENDER_SMOKE=f4pbr (I35): further down.
#include "app_usd.h"
#include "io_formats.h"
#include "io_usd.h"
#include "mtlx.h"
#include "usd_layers.h"
#include "mesh_attr.h"
#include "shapekey.h"
#include "particles.h"
#include "nanovdb.h"
#include "vdb.h"

static const char* const SMU_BASE =
    "#usda 1.0\n(\n    metersPerUnit = 1\n    upAxis = \"Z\"\n)\n\n"
    "def Xform \"Set\"\n{\n"
    "    def Cube \"Caixa\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
    "        double size = 2\n        rel material:binding = </Set/Looks/Tinta>\n"
    "        double3 xformOp:translate = (0, 0, 1)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n"
    "    def Sphere \"Bola\"\n    {\n        double radius = 0.5\n"
    "        double3 xformOp:translate = (3, 0, 0.5)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n"
    "    def Scope \"Looks\"\n    {\n        def Material \"Tinta\"\n        {\n"
    "            token outputs:surface.connect = </Set/Looks/Tinta/S.outputs:surface>\n"
    "            def Shader \"S\"\n            {\n                uniform token info:id = \"UsdPreviewSurface\"\n"
    "                color3f inputs:diffuseColor = (0.7, 0.3, 0.1)\n                token outputs:surface\n            }\n        }\n    }\n}\n";

static const char* const SMU_SHOT =
    "#usda 1.0\n(\n    metersPerUnit = 1\n    upAxis = \"Z\"\n    subLayers = [\n        @./set.usda@\n    ]\n)\n\n"
    "over \"Set\"\n{\n    def Cone \"Cone\"\n    {\n        double3 xformOp:translate = (-3, 0, 0)\n"
    "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n}\n";

static void smu_dir(char* out, size_t cap) {
    const char* t = getenv("TEMP");
    snprintf(out, cap, "%s/tlender_smoke_f4usd", t && t[0] ? t : ".");
}

static bool smu_write(const char* dir, const char* name, const char* text) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = tl_fopen(p, "wb");
    if (!f) return false;
    fputs(text, f);
    return fclose(f) == 0;
}

static bool smu_same(const char* dir, const char* name, const char* text) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = tl_fopen(p, "rb");
    if (!f) return false;
    size_t n = strlen(text);
    char* b = malloc(n + 2);
    size_t got = b ? fread(b, 1, n + 1, f) : 0;
    fclose(f);
    bool same = b && got == n && memcmp(b, text, n) == 0;
    free(b);
    return same;
}

static int smu_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static bool f4usd_step(App* app, int step) {
    static int stage, bad, base_pos, before_import;
    static char dir[1024];
    static vec3 caixa_after;
    Scene* s = &app->scene;
    (void)step;
    if (stage == 0) { // File > Import > USD of the shot over the set
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        before_import = s->object_count; // the scene's own objects: not in the stage, they count as new ones
        smu_dir(dir, sizeof dir);
        io_make_dir(dir);
        bool files = smu_write(dir, "set.usda", SMU_BASE) && smu_write(dir, "shot.usda", SMU_SHOT);
        char p[1100], rep[512];
        snprintf(p, sizeof p, "%s/shot.usda", dir);
        bool ok = files && app_import_format(app, IO_FMT_USD, p, NULL, NULL, rep, sizeof rep);
        ok = ok && s->usd_link && smu_obj(s, "Caixa") >= 0 && smu_obj(s, "Bola") >= 0 && smu_obj(s, "Cone") >= 0;
        if (!ok) bad++;
        sm_log("f4usd: Arquivo > Importar > USD do shot (sublayer set.usda): Caixa, Bola e Cone, cena ligada ao estágio%s", ok ? "" : "  ERRADO");
        if (!ok) {
            sm_log("f4usd: FALHOU (%d coisa(s) fora do esperado)", bad);
            return false;
        }
        stage = 1;
        return true;
    }
    if (stage == 1) { // the edits: G 1.5 in Y on the box, the ball hidden, the cone deleted
        int caixa = smu_obj(s, "Caixa");
        scene_select_only(s, caixa);
        s->active = caixa;
        smh_transform(app, MODAL_GRAB, v3(0, 1, 0), 1.5f);
        mat4 w = object_matrix(&s->objects[caixa]);
        caixa_after = v3(w.m[12], w.m[13], w.m[14]);
        int bola = smu_obj(s, "Bola");
        s->objects[bola].hide = true;
        undo_push(app, "smoke: ocultar a bola");
        int cone = smu_obj(s, "Cone");
        scene_select_only(s, cone);
        s->active = cone;
        app_delete_selected_objects(app);
        UsdEditCounts c;
        usd_link_count_edits(s, &c);
        bool ok = c.moved == 1 && c.hidden == 1 && c.deleted == 1 && c.added == before_import;
        if (!ok) bad++;
        sm_log("f4usd: G 1,5 na Caixa, Bola oculta, Cone apagado: %d movido, %d oculto, %d apagado, %d novos (os da cena de antes)%s",
               c.moved, c.hidden, c.deleted, c.added, ok ? "" : "  ERRADO");
        stage = 2;
        return true;
    }
    if (stage == 2) { // File > Export > USD, only the edits; the MaterialX row drawn
        int caixa = smu_obj(s, "Caixa");
        scene_select_only(s, caixa);
        s->active = caixa;
        igSetNextWindowPos((ImVec2_c){ 40, 80 }, ImGuiCond_Always, (ImVec2_c){ 0, 0 });
        if (igBegin("smoke f4usd", NULL, ImGuiWindowFlags_AlwaysAutoResize)) ui_material_mtlx_row(app);
        igEnd();
        IoExportOptions o;
        io_format_defaults(io_format(IO_FMT_USD), NULL, &o);
        o.usd_edit_layer = true;
        o.variant = 1;
        char p[1100], rep[512];
        snprintf(p, sizeof p, "%s/shot_edicoes.usda", dir);
        bool ok = app_export_format(app, IO_FMT_USD, p, &o, NULL, rep, sizeof rep);
        bool same = smu_same(dir, "set.usda", SMU_BASE) && smu_same(dir, "shot.usda", SMU_SHOT);
        // read back into a scene of its own
        Scene* t = calloc(1, sizeof *t);
        bool back = false;
        if (t && ok) {
            scene_init_empty(t);
            IoReport r;
            char err[256];
            if (usd_import_file(t, p, NULL, &r, err, sizeof err)) {
                int c = smu_obj(t, "Caixa");
                mat4 w = c >= 0 ? object_matrix(&t->objects[c]) : mat4_identity();
                back = c >= 0 && smu_obj(t, "Cone") < 0 && smu_obj(t, "Bola") < 0 && v3_len(v3_sub(v3(w.m[12], w.m[13], w.m[14]), caixa_after)) < 1e-4f;
            }
            scene_clear(t);
        }
        free(t);
        ok = ok && same && back;
        if (!ok) bad++;
        sm_log("f4usd: Exportar > USD só com as edições: origem intacta, a camada reaberta tem a Caixa movida e não tem o Cone nem a Bola%s",
               ok ? "" : "  ERRADO");
        stage = 3;
        return true;
    }
    if (stage == 3) { // MaterialX: the box's material out and back in
        int caixa = smu_obj(s, "Caixa");
        int mi = caixa >= 0 ? object_active_material(s, &s->objects[caixa]) : -1;
        char p[1100], msg[320];
        snprintf(p, sizeof p, "%s/tinta.mtlx", dir);
        int before = s->material_count;
        bool ok = mi >= 0 && app_material_mtlx_export(app, p, MTLX_STANDARD_SURFACE, msg, sizeof msg) &&
                  app_material_mtlx_import(app, p, msg, sizeof msg) && s->material_count == before + 1;
        int now = caixa >= 0 ? object_active_material(s, &s->objects[caixa]) : -1;
        float a[3], b[3];
        if (ok && now >= 0) {
            material_viewport_color(&s->materials[mi], a);
            material_viewport_color(&s->materials[now], b);
            ok = now != mi && fabsf(a[0] - b[0]) < 1e-6f && fabsf(a[1] - b[1]) < 1e-6f && fabsf(a[2] - b[2]) < 1e-6f;
        } else ok = false;
        if (!ok) bad++;
        sm_log("f4usd: Material > Exportar .mtlx e Importar .mtlx: o material voltou igual para o slot ativo%s", ok ? "" : "  ERRADO");
        stage = 4;
        return true;
    }
    app_undo_goto(app, base_pos);
    bool ok = s->usd_link == NULL && smu_obj(s, "Caixa") < 0;
    if (!ok) bad++;
    sm_log("f4usd: desfazer até antes da importação tira os objetos e o vínculo%s", ok ? "" : "  ERRADO");
    sm_log(bad ? "f4usd: FALHOU (%d coisa(s) fora do esperado)" : "f4usd: OK (%d coisa(s) fora do esperado)", bad);
    stage = 0;
    return false;
}

// TLENDER_SMOKE=f4pbr (I35): a cube with a new material whose Principled BSDF has coat, sheen, subsurface and a thin film;
// the MaterialX row drawn with OpenPBR available; the material exported as OpenPBR (app_material_mtlx_export) and
// imported back to the active slot: every socket of the model comes back. Undo returns to the scene before.
static bool f4pbr_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    int bad = 0;
    sm_back_to_object(app);
    int base_pos = app->undo_pos, objs0 = s->object_count, mats0 = s->material_count;
    app_add_primitive(app, PRIM_CUBE);
    app_material_new(app);
    int cube = s->active;
    int mi = cube >= 0 ? object_active_material(s, &s->objects[cube]) : -1;
    NodeTree* t = mi >= 0 ? s->materials[mi].tree : NULL;
    int b = t ? nodetree_surface_principled(t) : -1;
    static const struct { const char* sock; float v; } SET[] = {
        { "Metallic", 0.4f },         { "Roughness", 0.35f },    { "Coat Weight", 0.6f },          { "Coat IOR", 1.7f },
        { "Sheen Weight", 0.3f },     { "Subsurface Weight", 0.2f }, { "Thin Film Thickness", 420.0f }, { "Specular IOR Level", 0.7f },
    };
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (size_t i = 0; b >= 0 && i < sizeof SET / sizeof SET[0]; i++)
        for (int k = 0; k < d->nin; k++)
            if (strcmp(d->in[k].name, SET[i].sock) == 0) t->nodes[b].in[k][0] = SET[i].v;
    igSetNextWindowPos((ImVec2_c){ 40, 80 }, ImGuiCond_Always, (ImVec2_c){ 0, 0 });
    if (igBegin("smoke f4pbr", NULL, ImGuiWindowFlags_AlwaysAutoResize)) ui_material_mtlx_row(app);
    igEnd();
    bool avail = mtlx_model_available(MTLX_OPEN_PBR);
    char dir[1024], p[1100], msg[320];
    smu_dir(dir, sizeof dir);
    io_make_dir(dir);
    snprintf(p, sizeof p, "%s/principled_openpbr.mtlx", dir);
    int before = s->material_count;
    bool ok = avail && b >= 0 && app_material_mtlx_export(app, p, MTLX_OPEN_PBR, msg, sizeof msg) &&
              app_material_mtlx_import(app, p, msg, sizeof msg) && s->material_count == before + 1;
    int now = cube >= 0 ? object_active_material(s, &s->objects[cube]) : -1;
    float worst = 0.0f;
    if (ok && now >= 0 && now != mi) {
        NodeTree* t2 = s->materials[now].tree;
        int b2 = nodetree_surface_principled(t2);
        t = s->materials[mi].tree;
        for (size_t i = 0; b2 >= 0 && i < sizeof SET / sizeof SET[0]; i++)
            for (int k = 0; k < d->nin; k++)
                if (strcmp(d->in[k].name, SET[i].sock) == 0)
                    worst = fmaxf(worst, fabsf(t2->nodes[b2].in[k][0] - t->nodes[b].in[k][0]) / fmaxf(1.0f, fabsf(t->nodes[b].in[k][0])));
        ok = b2 >= 0 && worst < 1e-5f;
    } else ok = false;
    if (!ok) bad++;
    sm_log("f4pbr: Material > Exportar .mtlx (OpenPBR) e Importar .mtlx: revestimento, aveludado, subsuperfície e película fina voltaram (erro %.2g)%s",
           worst, ok ? "" : "  ERRADO");
    app_undo_goto(app, base_pos);
    bool back = s->object_count == objs0 && s->material_count == mats0;
    if (!back) bad++;
    sm_log(bad ? "f4pbr: FALHOU (%d coisa(s) fora do esperado)" : "f4pbr: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f4m6c (M6c): a cube added from the menu's function gets a color attribute, a second UV map and a shape key,
// and a linked duplicate shares its mesh; File > Export > USD (.usdc) and Alembic, then File > Import of each: the
// attributes, the shape key and (USD) the shared mesh come back. Undo returns to the scene before.
static bool f4m6c_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    int bad = 0;
    sm_back_to_object(app);
    int base_pos = app->undo_pos, objs0 = s->object_count;
    app_add_primitive(app, PRIM_CUBE);
    int c = s->active;
    snprintf(s->objects[c].name, sizeof s->objects[c].name, "SmokeM6c");
    Mesh* m = &s->meshes[s->objects[c].mesh];
    float* col = mesh_attr_ensure(m, "Pintura", MESH_ATTR_CORNER, 4, true);
    for (uint32_t l = 0; col && l < m->loop_count; l++) col[4 * l] = 0.2f, col[4 * l + 1] = (float)(l % 4) * 0.25f, col[4 * l + 2] = 0.7f, col[4 * l + 3] = 1.0f;
    float* uv2 = mesh_attr_ensure(m, "UVMap2", MESH_ATTR_CORNER, 2, false);
    for (uint32_t l = 0; uv2 && l < m->loop_count; l++) uv2[2 * l] = 1.0f - m->uv[l][0], uv2[2 * l + 1] = m->uv[l][1];
    mesh_attr_changed(m, "Pintura");
    mesh_attr_changed(m, "UVMap2");
    shapekey_add(m, "Basis", false);
    int k = shapekey_add(m, "Alto", false);
    vec3* d = calloc(m->vert_count, sizeof *d);
    for (uint32_t v = 0; d && v < m->vert_count; v++) d[v] = m->co[v].z > 0 ? v3(0, 0, 0.5f) : v3(0, 0, 0);
    if (d) shapekey_set_offsets(m, k, d);
    free(d);
    shapekey_set_value(m, k, 0.4f);
    uint32_t nl = m->loop_count; // m moves when more meshes are added
    undo_push(app, "smoke: atributos e shape key");
    app_add_primitive(app, PRIM_CUBE);
    int b = s->active;
    snprintf(s->objects[b].name, sizeof s->objects[b].name, "SmokeM6cLig");
    s->objects[b].loc = v3(3, 0, 0);
    app_add_primitive(app, PRIM_CUBE);
    int b2 = s->active;
    snprintf(s->objects[b2].name, sizeof s->objects[b2].name, "SmokeM6cLig2");
    s->meshes[s->objects[b2].mesh].refcount--;
    s->objects[b2].mesh = s->objects[b].mesh;
    s->meshes[s->objects[b].mesh].refcount++;
    s->objects[b2].loc = v3(6, 0, 0);
    scene_update_world(s);
    undo_push(app, "smoke: duplicata ligada");
    char dir[1024];
    smu_dir(dir, sizeof dir);
    io_make_dir(dir);
    static const int fmts[2] = { IO_FMT_USD, IO_FMT_ABC };
    static const char* const ext[2] = { "usdc", "abc" };
    for (int f = 0; f < 2; f++) {
        char p[1100], rep[512];
        snprintf(p, sizeof p, "%s/m6c.%s", dir, ext[f]);
        IoExportOptions o;
        io_format_defaults(io_format((IoFormatId)fmts[f]), NULL, &o);
        o.selected_only = false;
        int before = s->object_count;
        bool ok = app_export_format(app, fmts[f], p, &o, NULL, rep, sizeof rep) && app_import_format(app, fmts[f], p, NULL, NULL, rep, sizeof rep) &&
                  s->object_count > before;
        int r = -1, l1 = -1, l2 = -1;
        for (int i = before; ok && i < s->object_count; i++) {
            if (strncmp(s->objects[i].name, "SmokeM6c", 8) != 0) continue;
            if (strncmp(s->objects[i].name, "SmokeM6cLig2", 12) == 0) l2 = i;
            else if (strncmp(s->objects[i].name, "SmokeM6cLig", 11) == 0) l1 = i;
            else r = i;
        }
        const Mesh* rm = r >= 0 ? &s->meshes[s->objects[r].mesh] : NULL;
        const MeshAttr* a = rm ? mesh_attr_find(rm, "Pintura") : NULL;
        const MeshAttr* u = rm ? mesh_attr_find(rm, "UVMap2") : NULL;
        bool attrs = a && a->comps == 4 && a->is_color && u && u->comps == 2 && u->count == nl;
        bool keys = rm && rm->sk && rm->sk->count == 2 && fabsf(rm->sk->keys[1].value - 0.4f) < 1e-5f;
        bool shared = f == 1 || (l1 >= 0 && l2 >= 0 && s->objects[l1].mesh == s->objects[l2].mesh);
        ok = ok && attrs && keys && shared;
        if (!ok) bad++;
        sm_log("f4m6c: Exportar e Importar .%s: atributo de cor, segunda UV, shape key (0,4)%s%s", ext[f],
               f == 0 ? " e a malha dividida" : "", ok ? "" : "  ERRADO");
    }
    app_undo_goto(app, base_pos);
    if (s->object_count != objs0) bad++;
    sm_log(bad ? "f4m6c: FALHOU (%d coisa(s) fora do esperado)" : "f4m6c: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f4s41 (S41): a cube emits particles (frames 1-10); File > Export > USD (.usdc) and Alembic with the
// animation, File > Import of each: the emitter's particles come back as a point cloud with the Mesh Sequence Cache,
// and at frame 10 it has as many points, in the same places, as the particles. Undo returns to the scene before.
static bool f4s41_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    int bad = 0;
    sm_back_to_object(app);
    int base_pos = app->undo_pos, objs0 = s->object_count, fs = s->frame_start, fe = s->frame_end, fc = s->frame_current;
    app_add_primitive(app, PRIM_CUBE);
    int em = s->active;
    snprintf(s->objects[em].name, sizeof s->objects[em].name, "SmokeS41");
    int sys = particles_add_system(s, em);
    ParticleSettings* ps = sys >= 0 ? &s->particles.settings[s->particles.systems[sys].settings] : NULL;
    if (ps) ps->count = 40, ps->frame_start = 1, ps->frame_end = 8, ps->lifetime = 60;
    undo_push(app, "smoke: partículas");
    s->frame_start = 1, s->frame_end = 10;
    app_set_frame(app, 10);
    app_evaluate(app);
    ParticleSpheres ref;
    memset(&ref, 0, sizeof ref);
    particles_render_spheres(s, true, &ref);
    int nref = 0;
    for (int i = 0; i < ref.count; i++) nref += ref.object[i] == em;
    char dir[1024];
    smu_dir(dir, sizeof dir);
    io_make_dir(dir);
    static const int fmts[2] = { IO_FMT_USD, IO_FMT_ABC };
    static const char* const ext[2] = { "usdc", "abc" };
    for (int f = 0; f < 2; f++) {
        char p[1100], rep[512];
        snprintf(p, sizeof p, "%s/s41.%s", dir, ext[f]);
        IoExportOptions o;
        io_format_defaults(io_format((IoFormatId)fmts[f]), NULL, &o);
        o.animation = true;
        o.apply_deform = true;
        o.frame_start = 1, o.frame_end = 10, o.frame_step = 1;
        IoImportOptions io;
        io_format_defaults(io_format((IoFormatId)fmts[f]), &io, NULL);
        io.animation = true;
        int before = s->object_count;
        bool ok = app_export_format(app, fmts[f], p, &o, NULL, rep, sizeof rep) && app_import_format(app, fmts[f], p, &io, NULL, rep, sizeof rep);
        int po = -1;
        for (int i = before; ok && i < s->object_count; i++)
            if (strncmp(s->objects[i].name, "SmokeS41_particulas", 19) == 0) po = i;
        float worst = 0;
        uint32_t n = 0;
        if (po >= 0) {
            app_set_frame(app, 10);
            app_evaluate(app);
            const Mesh* m = object_eval_mesh(s, &s->objects[po]);
            mat4 w = object_matrix(&s->objects[po]);
            n = m ? m->vert_count : 0;
            for (int i = 0, j = 0; m && i < ref.count && j < (int)n; i++) {
                if (ref.object[i] != em) continue;
                vec3 a = mat4_mul_point(w, m->co[j++]);
                worst = fmaxf(worst, v3_len(v3_sub(a, v3(ref.data[4 * i], ref.data[4 * i + 1], ref.data[4 * i + 2]))));
            }
        }
        ok = ok && po >= 0 && s->objects[po].cache_modifier && (int)n == nref && nref > 0 && worst < 1e-3f;
        if (!ok) bad++;
        sm_log("f4s41: Exportar e Importar .%s com animação: %u pontos no quadro 10 (partículas %d), erro %.2g, com o Mesh Sequence Cache%s",
               ext[f], n, nref, worst, ok ? "" : "  ERRADO");
    }
    particles_spheres_free(&ref);
    app_undo_goto(app, base_pos);
    s->frame_start = fs, s->frame_end = fe;
    app_set_frame(app, fc);
    if (s->object_count != objs0) bad++;
    sm_log(bad ? "f4s41: FALHOU (%d coisa(s) fora do esperado)" : "f4s41: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f4s40 (S40): File > Import > OpenVDB of a file of OpenVDB 13 (Blender 5.3's: format 225) makes a Volume
// object; File > Export > OpenVDB with the NanoVDB variant writes a .nvdb whose grids, read back, have the voxels of the
// file. Undo returns to the scene before.
static bool f4s40_step(App* app, int step) {
    Scene* s = &app->scene;
    (void)step;
    int bad = 0;
    sm_back_to_object(app);
    int base_pos = app->undo_pos, objs0 = s->object_count;
    char src[1024], rep[512], err[256] = "";
    snprintf(src, sizeof src, "tests/data/vdb/ovdb13_py_fog_full.vdb"); // found from the current folder up
    for (int up = 0; up < 6; up++) {
        FILE* f = tl_fopen(src, "rb");
        if (f) {
            fclose(f);
            break;
        }
        char next[1024];
        snprintf(next, sizeof next, "../%.1000s", src);
        snprintf(src, sizeof src, "%s", next);
    }
    bool ok = app_import_format(app, IO_FMT_VDB, src, NULL, NULL, rep, sizeof rep) && s->object_count == objs0 + 1;
    if (!ok) bad++;
    sm_log("f4s40: Arquivo > Importar > OpenVDB de um arquivo do OpenVDB 13: objeto Volume%s", ok ? "" : "  ERRADO");
    if (ok) {
        char dir[1024], out[1100];
        smu_dir(dir, sizeof dir);
        io_make_dir(dir);
        snprintf(out, sizeof out, "%s/volume13.nvdb", dir);
        scene_select_only(s, s->object_count - 1);
        s->active = s->object_count - 1;
        IoExportOptions o;
        io_format_defaults(io_format(IO_FMT_VDB), NULL, &o);
        o.variant = 3;
        o.animation = false;
        o.selected_only = true;
        VolumeGridSet a, b;
        long voxels = 0;
        double d = 1e9;
        bool wrote = app_export_format(app, IO_FMT_VDB, out, &o, NULL, rep, sizeof rep);
        if (wrote && vdb_read(src, &a, NULL, 0, err, sizeof err)) {
            if (nanovdb_read(out, &b, err, sizeof err)) {
                d = 0;
                // the export is in world space (the object's matrix): compare the voxels, not the transforms
                for (int gi = 0; gi < a.count; gi++) {
                    const VolumeGrid* g = &a.grids[gi];
                    const VolumeGrid* h = volume_set_find(&b, g->name);
                    if (!h) {
                        d = 1e9;
                        break;
                    }
                    int c = volume_grid_components(g);
                    for (int li = 0; li < g->leaf_count; li++)
                        for (int v = 0; v < VG_LEAF_VOXELS; v++) {
                            const VolumeLeaf* f = &g->leaves[li];
                            if (!((f->active[v >> 6] >> (v & 63)) & 1)) continue;
                            voxels++;
                            float val[3];
                            volume_grid_get(h, f->origin[0] + v % 8, f->origin[1] + (v / 8) % 8, f->origin[2] + v / 64, val);
                            for (int k = 0; k < c; k++) d = fmax(d, fabs((double)val[k] - f->values[v * c + k]));
                        }
                }
                volume_set_free(&b);
            }
            volume_set_free(&a);
        }
        bool ok2 = wrote && d < 1e-6 && voxels > 0;
        if (!ok2) bad++;
        sm_log("f4s40: Exportar > OpenVDB, variante NanoVDB: %ld voxels iguais no .nvdb (diferença %.2g)%s", voxels, d, ok2 ? "" : "  ERRADO");
    }
    app_undo_goto(app, base_pos);
    if (s->object_count != objs0) bad++;
    sm_log(bad ? "f4s40: FALHOU (%d coisa(s) fora do esperado)" : "f4s40: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
