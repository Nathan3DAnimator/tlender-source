// In-app test phase of the F4-5 block (Rivora Engine), included at the end of app_smoke.c.
//
// TLENDER_SMOKE=f4rasset (A9): File > Export lists Rivora Engine (.rasset) among the special exporters; a mesh of the
// scene keyed at two frames goes out by app_export_format (the window's path) and the file, read back by the format's
// reader, has every object as a node and the mesh's animation track ending 2 m further on X. The scene and the undo
// history are left as they were. Ends "f4rasset: OK" or "f4rasset: FALHOU".
#include "io_rasset.h"

static bool f4rasset_step(App* app, int step) {
    (void)step;
    Scene* s = &app->scene;
    int bad = 0;
    sm_back_to_object(app);
    // The menu: the format is listed among the special exporters
    bool listed = false;
    for (int i = 0; i < io_format_count(IO_CAT_SPECIAL); i++) {
        const IoFormat* f = io_format_at(IO_CAT_SPECIAL, i);
        listed |= f->id == IO_FMT_RASSET && f->can_export;
    }
    if (!listed) bad++;
    sm_log("f4rasset: Arquivo > Exportar > Exportadores especiais tem \"Rivora Engine (.rasset)\"%s", listed ? "" : "  ERRADO");
    // A mesh keyed at frames 1 and 11, 2 m apart on X
    int mesh = -1;
    for (int i = 0; i < s->object_count && mesh < 0; i++)
        if (object_has_mesh(&s->objects[i])) mesh = i;
    if (mesh < 0) {
        sm_log("f4rasset: a cena inicial não tem malha  ERRADO");
        sm_log("f4rasset: FALHOU (1 coisa(s) fora do esperado)");
        return false;
    }
    Object* o = &s->objects[mesh];
    vec3 at = o->loc;
    anim_key_object(s, mesh, 1.0f, KEY_LOC, 0, 0);
    o->loc.x += 2.0f;
    anim_key_object(s, mesh, 11.0f, KEY_LOC, 0, 0);
    o->loc = at;
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    int undo_before = app->undo_pos, frame_before = s->frame_current;
    vec3 loc_before = s->objects[mesh].loc;
    char dir[1024], p[1100], rep[512];
    const char* t = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_smoke_f4rasset", t && t[0] ? t : ".");
    io_make_dir(dir);
    snprintf(p, sizeof p, "%s/cena.rasset", dir);
    IoExportOptions eo;
    io_format_defaults(io_format(IO_FMT_RASSET), NULL, &eo);
    eo.frame_start = 1, eo.frame_end = 11, eo.frame_step = 1;
    bool ok = app_export_format(app, IO_FMT_RASSET, p, &eo, NULL, rep, sizeof rep);
    bool same = app->undo_pos == undo_before && s->frame_current == frame_before && v3_len(v3_sub(s->objects[mesh].loc, loc_before)) < 1e-6f;
    if (!ok || !same) bad++;
    sm_log("f4rasset: exportado para %s (%s); cena e histórico intactos: %s%s", p, rep, same ? "sim" : "não", ok && same ? "" : "  ERRADO");
    // Read back
    FILE* f = tl_fopen(p, "rb");
    uint8_t* data = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        data = n > 0 ? malloc((size_t)n) : NULL;
        if (data && fread(data, 1, (size_t)n, f) != (size_t)n) {
            free(data);
            data = NULL;
        }
        fclose(f);
    }
    RAssetView v;
    char err[256] = "";
    bool view = data && rasset_view(data, (size_t)n, &v, err, sizeof err);
    int node = -1;
    float end_dx = 0.0f;
    if (view) {
        for (uint32_t i = 0; i < v.node_count; i++)
            if (strcmp(rasset_str(&v, v.nodes[i].name), s->objects[mesh].name) == 0) node = (int)i;
        if (node >= 0 && v.anim_count) {
            const RTrack* tr = rasset_at(&v, v.anims[0].tracks);
            for (uint32_t k = 0; k < v.anims[0].track_count; k++) {
                if (tr[k].kind != RTRACK_NODE || tr[k].node != (uint32_t)node) continue;
                const float* sm = rasset_at(&v, tr[k].samples);
                end_dx = sm[10 * (tr[k].sample_count - 1)] - sm[0];
            }
        }
    }
    bool back = view && (int)v.node_count == s->object_count && node >= 0 && v.anim_count == 1 && v.anims[0].frame_count == 11 &&
                fabsf(end_dx - 2.0f) < 1e-4f;
    if (!back) bad++;
    sm_log("f4rasset: lido de volta (%s): %u nós de %d objetos, %u quadros, a malha andou %.3f m em X%s", view ? "válido" : err,
           view ? v.node_count : 0, s->object_count, view && v.anim_count ? v.anims[0].frame_count : 0, end_dx, back ? "" : "  ERRADO");
    free(data);
    tl_remove_file(p);
    tl_remove_empty_dir(dir);
    sm_log(bad ? "f4rasset: FALHOU (%d coisa(s) fora do esperado)" : "f4rasset: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
