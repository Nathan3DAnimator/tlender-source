// TLENDER_SMOKE=geom2e (plan item M2e: the geometry node trees through the .blend) in the running program, by the File
// menu's functions: a cube gets a Geometry Nodes group (an ico sphere extruded as one region, and a Wrangle that is
// Tlender's own); Export .blend (Blender 5.3) writes it and warns about the Wrangle; Import .blend brings the file back
// into the same scene: the group comes as "<name>.001" with its modifier following it, the same mesh evaluated; the
// Geometry Node Editor draws the imported group; undo takes everything away. Ends "geom2e: OK" or "geom2e: FALHOU".
#include "blend_export.h"
#include "blend_import.h"

static bool geom2e_step(App* app, int step) {
    static int bad, base_pos, cube, flt, objects0;
    static char path[512];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        int mod = app_geonodes_add(app);
        NodeTree* t = app_geonodes_tree(app, NULL);
        int out = -1;
        for (int i = 0; t && i < t->node_count; i++)
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
        int ico = t ? nodetree_add_node(t, GEO_NODE_MESH_ICO_SPHERE, -400, 0) : -1;
        int ex = t ? nodetree_add_node(t, GEO_NODE_EXTRUDE_MESH, -150, 0) : -1;
        int wr = t ? nodetree_add_node(t, GEO_NODE_WRANGLE, -150, 300) : -1; // not linked: only the export's warning
        bool ok = mod >= 0 && out >= 0 && ico >= 0 && ex >= 0 && wr >= 0;
        if (ok) {
            t->nodes[ico].in[1][0] = 2;
            t->nodes[ex].in[3][0] = 0.25f, t->nodes[ex].in[4][0] = 0.0f;
            nodetree_unlink_input(t, out, 0);
            ok = nodetree_link(t, ico, 0, ex, 0) && nodetree_link(t, ex, 0, out, 0);
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        undo_push(app, "geom2e: grupo");
        objects0 = s->object_count;
        snprintf(path, sizeof path, "tlender_smoke_geom2e.blend");
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = 503;
        BlendExportReport rep;
        memset(&rep, 0, sizeof rep);
        bool ex_ok = ok && app_export_blend(app, path, &eo, &rep);
        ok = ex_ok && strstr(rep.warnings, "Wrangle") != NULL;
        if (!ok) bad++;
        sm_log("geom2e: Exportar .blend (Blender 5.3) com o grupo: %s; aviso: \"%s\"%s", ex_ok ? "gravado" : "falhou", rep.warnings, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) { // Import .blend into the same scene: the group comes again as ".001", its modifier with it
        BlendImportOptions io;
        blend_import_options_default(&io);
        char report[1024] = "";
        bool imp = app_import_blend(app, path, &io, report, sizeof report);
        remove(path);
        int g = geogroup_find(s, "Geometry Nodes.001");
        int obj = -1, md = -1; // the imported copy of the cube (the file holds the whole scene)
        for (int o = objects0; o < s->object_count && obj < 0; o++)
            if ((md = mods_find(s, o, MOD_GEOMETRY_NODES)) >= 0) obj = o;
        app_evaluate(app);
        const Mesh* a = object_eval_mesh(s, &s->objects[cube]);
        const Mesh* b = obj >= 0 ? object_eval_mesh(s, &s->objects[obj]) : NULL;
        bool ok = imp && s->object_count > objects0 && g >= 0 && md >= 0 && strcmp(s->mods.items[md].nodes.group, "Geometry Nodes.001") == 0 && a && b &&
                  a->vert_count == b->vert_count && a->face_count == b->face_count && a->vert_count == 42;
        if (!ok) bad++;
        sm_log("geom2e: Importar .blend de volta: grupo \"%s\", modificador no grupo novo, %u e %u vértices (%s)%s", g >= 0 ? s->geo_groups->items[g].name : "?",
               a ? a->vert_count : 0, b ? b->vert_count : 0, report, ok ? "" : "  ERRADO");
        if (obj >= 0) {
            s->active = obj; // its group in the editor
            float r[4] = { 60, 90, 1100, 460 };
            flt = app_float_open(app, ED_GEONODES, NULL, r); // the imported group drawn
            if (flt < 0) bad++;
        }
        return true;
    }
    if (step < 6) return true;
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    app_undo_goto(app, base_pos);
    bool gone = geogroup_count(s) == 0;
    if (!gone) bad++;
    sm_log("geom2e: desfazer tira os grupos%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "geom2e: FALHOU (%d coisa(s) fora do esperado)" : "geom2e: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
