// Tests of the non-linear animation items of the plan's phase F2 (included by test_core.c; `tlender_tests f2-nla` runs
// only these): M4a the NLA below the animation layers (nla.h) and I13 studio clips. The reference of the comparison
// with Blender is tests/data/nla (tools/nla_ref.py writes the .blend and what Blender 5.3 evaluates from it).
#include "nla.h"
#include "blend_export.h"
#include "pipeline.h"
#include "audio.h"
#include "audio_mix.h"

static int nla_find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

typedef struct NlaCompare {
    int values, frames;
    float worst;
    char worst_at[160];
} NlaCompare;

static void nla_cmp(NlaCompare* c, float got, float want, int frame, const char* who, const char* what) {
    float d = fabsf(got - want);
    c->values++;
    if (d > c->worst) {
        c->worst = d;
        snprintf(c->worst_at, sizeof c->worst_at, "quadro %d %s %s: %.6f x %.6f", frame, who, what, got, want);
    }
}

// Evaluates the scene at every frame of the reference and compares the channels of every object and pose bone with
// what Blender gave. only: an object name to compare alone (NULL: all).
static bool nla_compare_ref(Scene* s, const char* ref_path, const char* only, NlaCompare* c) {
    memset(c, 0, sizeof *c);
    FILE* f = fopen(ref_path, "rb");
    if (!f) return false;
    char line[1024];
    int frame = 0;
    static const char* names[10] = { "loc.x", "loc.y", "loc.z", "rot.w/x", "rot.x/y", "rot.y/z", "rot.z", "scale.x", "scale.y", "scale.z" };
    while (fgets(line, sizeof line, f)) {
        char ob[128], bone[128];
        float v[10];
        if (sscanf(line, "frame %d", &frame) == 1) {
            anim_evaluate_scene(s, (float)frame);
            c->frames++;
        } else if (sscanf(line, "obj %127s %f %f %f %f %f %f %f %f %f", ob, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7],
                          &v[8]) == 10) {
            int oi = nla_find_object(s, ob);
            if (oi < 0 || (only && strcmp(only, ob) != 0)) continue;
            const Object* o = &s->objects[oi];
            float got[9] = { o->loc.x, o->loc.y, o->loc.z, o->rot.x, o->rot.y, o->rot.z, o->scale.x, o->scale.y, o->scale.z };
            for (int k = 0; k < 9; k++) nla_cmp(c, got[k], v[k], frame, ob, names[k < 3 ? k : k < 6 ? k + 1 : k + 1]);
        } else if (sscanf(line, "bone %127s %127s %f %f %f %f %f %f %f %f %f %f", ob, bone, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                          &v[6], &v[7], &v[8], &v[9]) == 12) {
            int oi = nla_find_object(s, ob);
            if (oi < 0 || (only && strcmp(only, ob) != 0)) continue;
            Armature* a = object_armature(s, &s->objects[oi]);
            int b = a ? armature_find_bone(a, bone) : -1;
            if (b < 0) {
                c->worst = 1e9f;
                snprintf(c->worst_at, sizeof c->worst_at, "osso %s.%s não existe", ob, bone);
                continue;
            }
            const Bone* bn = &a->bones[b];
            float got[10] = { bn->loc.x, bn->loc.y, bn->loc.z, bn->quat[0], bn->quat[1], bn->quat[2], bn->quat[3],
                              bn->scale.x, bn->scale.y, bn->scale.z };
            char who[280];
            snprintf(who, sizeof who, "%s.%s", ob, bone);
            for (int k = 0; k < 10; k++) nla_cmp(c, got[k], v[k], frame, who, names[k]);
        }
    }
    fclose(f);
    return c->frames > 0;
}

// The largest difference between two scenes with the same objects, evaluated on every frame of [f0, f1]: object
// transforms and pose channels.
static float nla_scene_diff(Scene* a, Scene* b, int f0, int f1) {
    float worst = 0.0f;
    if (a->object_count != b->object_count) return 1e9f;
    for (int f = f0; f <= f1; f++) {
        anim_evaluate_scene(a, (float)f);
        anim_evaluate_scene(b, (float)f);
        for (int i = 0; i < a->object_count; i++) {
            const Object* x = &a->objects[i];
            const Object* y = &b->objects[i];
            float d = v3_len(v3_sub(x->loc, y->loc)) + v3_len(v3_sub(x->rot, y->rot)) + v3_len(v3_sub(x->scale, y->scale));
            Armature* ax = object_armature(a, &a->objects[i]);
            Armature* ay = object_armature(b, &b->objects[i]);
            if ((ax != NULL) != (ay != NULL) || (ax && ax->bone_count != ay->bone_count)) return 1e9f;
            for (int k = 0; ax && k < ax->bone_count; k++) {
                const Bone* p = &ax->bones[k];
                const Bone* q = &ay->bones[k];
                d += v3_len(v3_sub(p->loc, q->loc)) + v3_len(v3_sub(p->scale, q->scale));
                for (int c = 0; c < 4; c++) d += fabsf(p->quat[c] - q->quat[c]);
            }
            if (d > worst) worst = d;
        }
    }
    return worst;
}

// M4a acceptance: three strips mixed match Blender, pose per bone.
static void test_nla_blender(void) {
    printf("F2 M4a: NLA do .blend contra o Blender (pose por osso)\n");
    char path[600], ref[600], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/nla/nla.blend", TLENDER_SOURCE_DIR);
    snprintf(ref, sizeof ref, "%s/tests/data/nla/nla_ref.txt", TLENDER_SOURCE_DIR);
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    memset(&imp, 0, sizeof imp);
    bool ok = blend_import_file(&s, path, NULL, &imp, err, sizeof err);
    CHECK(ok, "importar nla.blend: %s", err);
    if (!ok) {
        scene_clear(&s);
        return;
    }
    CHECK(imp.ignored_nla == 0, "nenhuma faixa NLA ignorada (%d)", imp.ignored_nla);
    CHECK(imp.nla_strips == 18, "18 strips lidas (%d)", imp.nla_strips);
    int rig = nla_find_object(&s, "Rig"), rig2 = nla_find_object(&s, "Rig2"), cube = nla_find_object(&s, "Cube");
    int solo = nla_find_object(&s, "Solo");
    CHECK(rig >= 0 && rig2 >= 0 && cube >= 0 && solo >= 0, "os quatro objetos animados");
    CHECK(nla_object_track_count(&s, rig) == 3 && nla_object_track_count(&s, rig2) == 6 &&
              nla_object_track_count(&s, cube) == 3 && nla_object_track_count(&s, solo) == 2,
          "faixas por objeto: %d %d %d %d", nla_object_track_count(&s, rig), nla_object_track_count(&s, rig2),
          nla_object_track_count(&s, cube), nla_object_track_count(&s, solo));
    // The strips as Blender's RNA gives them
    const NlaTrack* wave = nla_track_c(&s, nla_object_track(&s, rig, 1));
    CHECK(wave && wave->count == 1 && strcmp(wave->name, "Wave") == 0, "faixa Wave");
    if (wave && wave->count == 1) {
        const NlaStrip* st = &wave->strips[0];
        CHECK(st->blend == NLA_BLEND_COMBINE && fabsf(st->start - 5.0f) < 1e-5f && fabsf(st->end - 18.5f) < 1e-5f &&
                  fabsf(st->scale - 1.5f) < 1e-6f && fabsf(st->blend_in - 3.0f) < 1e-6f && fabsf(st->blend_out - 4.0f) < 1e-6f &&
                  st->extend == NLA_EXTEND_HOLD && !st->use_influence,
              "strip Wave: Combinar, 5 a 18,5, escala 1,5, entrada 3, saída 4");
    }
    const NlaTrack* lean = nla_track_c(&s, nla_object_track(&s, rig, 2));
    CHECK(lean && lean->count == 1 && lean->strips[0].blend == NLA_BLEND_ADD && lean->strips[0].use_influence &&
              lean->strips[0].influence_curve.count == 3,
          "strip Lean: Somar com influência animada (3 keys)");
    const NlaTrack* t0 = nla_track_c(&s, nla_object_track(&s, rig2, 0));
    CHECK(t0 && t0->count == 2 && t0->strips[1].reversed && t0->strips[1].extend == NLA_EXTEND_NOTHING, "strip invertida sem extensão");
    const NlaTrack* t5 = nla_track_c(&s, nla_object_track(&s, rig2, 5));
    CHECK(t5 && t5->mute, "faixa muda");
    CHECK(nla_track_c(&s, nla_object_track(&s, solo, 0))->solo, "faixa solo");
    CHECK(scene_action_c(&s, s.objects[rig2].layer_action[0]) != NULL, "a ação ativa do Rig2 na camada base");

    NlaCompare c;
    bool read = nla_compare_ref(&s, ref, "Rig", &c);
    printf("  Rig (3 strips: Substituir repetida, Combinar escalada, Somar com influência): %d valores em %d quadros, "
           "maior diferença %.2e (%s)\n", c.values, c.frames, c.worst, c.worst_at);
    CHECK(read && c.values > 400 && c.worst < 2e-4f, "3 strips misturadas batem com o Blender: %.2e (%s)", c.worst, c.worst_at);
    read = nla_compare_ref(&s, ref, "Rig2", &c);
    printf("  Rig2 (influência animada, Multiplicar, Subtrair, invertida, extensões, mudas, ação ativa): maior diferença %.2e (%s)\n",
           c.worst, c.worst_at);
    CHECK(read && c.worst < 2e-4f, "as outras opções batem com o Blender: %.2e (%s)", c.worst, c.worst_at);
    read = nla_compare_ref(&s, ref, "Cube", &c);
    printf("  Cube (objeto em Euler): maior diferença %.2e (%s)\n", c.worst, c.worst_at);
    CHECK(read && c.worst < 2e-4f, "objeto em Euler bate com o Blender: %.2e (%s)", c.worst, c.worst_at);
    read = nla_compare_ref(&s, ref, "Solo", &c);
    CHECK(read && c.worst < 2e-4f, "faixa solo bate com o Blender: %.2e (%s)", c.worst, c.worst_at);
    // I13, Time Warp: the strip's time from a curve (forward, back and forward again over a repeated strip) and a
    // cyclic one on a scaled strip
    int warp = nla_find_object(&s, "Warp");
    const NlaTrack* w1 = warp >= 0 ? nla_track_c(&s, nla_object_track(&s, warp, 0)) : NULL;
    const NlaTrack* w2 = warp >= 0 ? nla_track_c(&s, nla_object_track(&s, warp, 1)) : NULL;
    CHECK(w1 && w2 && w1->strips[0].use_time && !w1->strips[0].time_cyclic && w1->strips[0].time_curve.count == 4 &&
              w2->strips[0].use_time && w2->strips[0].time_cyclic && w2->strips[0].time_curve.count == 2,
          "Time Warp lido: curva de 4 keys e curva cíclica de 2 keys");
    read = nla_compare_ref(&s, ref, "Warp", &c);
    printf("  Warp (Time Warp simples e cíclico): maior diferença %.2e (%s)\n", c.worst, c.worst_at);
    CHECK(read && c.worst < 2e-4f, "Time Warp bate com o Blender: %.2e (%s)", c.worst, c.worst_at);
    blend_import_free(&imp);
    scene_clear(&s);
}

static bool nla_import(Scene* s, const char* path, BlendImport* imp, char* err, size_t err_cap) {
    scene_init_empty(s);
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = false;
    return blend_import_file(s, path, &io, imp, err, err_cap);
}

// M4a acceptance: a .blend with NLA makes the round trip without the "ignored tracks" warning, and the .tlend keeps it.
static void test_nla_roundtrip(void) {
    printf("F2 M4a: ida e volta do NLA (.tlend e .blend de cada versão)\n");
    char path[600], ref[600], err[256] = "";
    snprintf(path, sizeof path, "%s/tests/data/nla/nla.blend", TLENDER_SOURCE_DIR);
    snprintf(ref, sizeof ref, "%s/tests/data/nla/nla_ref.txt", TLENDER_SOURCE_DIR);
    static Scene s, b;
    BlendImport imp;
    if (!nla_import(&s, path, &imp, err, sizeof err)) {
        CHECK(false, "importar nla.blend: %s", err);
        return;
    }
    blend_import_free(&imp);
    NlaCompare c;

    View3D v;
    view3d_init(&v);
    const char* tl = "tlender_test_nla.tlend";
    bool ok = true;
    // .blend of every target version: no ignored strips, the same evaluation
    for (int t = 0; t < blend_export_target_count(); t++) {
        int version = blend_export_target(t)->version;
        char out[256];
        snprintf(out, sizeof out, "tlender_test_nla_%d.blend", version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = version;
        BlendExportReport rep;
        ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
        CHECK(ok && rep.nla_strips == 18, "exportar %d: 18 strips (%d) %s", version, rep.nla_strips, err);
        if (!ok) continue;
        CHECK(strstr(rep.warnings, "NLA") == NULL, "exportar %d: sem aviso de NLA (%s)", version, rep.warnings);
        if (nla_import(&b, out, &imp, err, sizeof err)) {
            CHECK(imp.ignored_nla == 0 && imp.nla_strips == 18, "ida e volta %d: nenhuma faixa ignorada (%d ignoradas, %d lidas)", version,
                  imp.ignored_nla, imp.nla_strips);
            bool read = nla_compare_ref(&b, ref, NULL, &c);
            CHECK(read && c.worst < 2e-4f, "ida e volta %d: bate com o Blender: %.2e (%s)", version, c.worst, c.worst_at);
            blend_import_free(&imp);
            scene_clear(&b);
        } else {
            CHECK(false, "ida e volta %d: importar: %s", version, err);
        }
        if (!getenv("TLENDER_NLA_KEEP")) tl_remove_file(out); // kept to open in Blender (tools/nla_ref.py --dump)
    }
    // .tlend (v92, optional "nla" block)
    ok = scene_save_file(&s, &v, tl, err, sizeof err) && scene_load_file(&b, NULL, tl, err, sizeof err);
    CHECK(ok, ".tlend com NLA: %s", err);
    if (ok) {
        CHECK(nla_track_total(&b) == nla_track_total(&s) && nla_track_total(&b) == 16, "16 faixas no .tlend (%d)", nla_track_total(&b));
        bool same = true;
        for (int i = 0; i < nla_track_total(&s) && i < nla_track_total(&b); i++) {
            const NlaTrack* x = nla_track_c(&s, i);
            const NlaTrack* y = nla_track_c(&b, i);
            same = same && x->count == y->count && x->mute == y->mute && x->solo == y->solo && strcmp(x->name, y->name) == 0 &&
                   strcmp(s.objects[x->object].name, b.objects[y->object].name) == 0;
            for (int k = 0; same && k < x->count; k++) {
                const NlaStrip* p = &x->strips[k];
                const NlaStrip* q = &y->strips[k];
                same = p->start == q->start && p->end == q->end && p->act_start == q->act_start && p->act_end == q->act_end &&
                       p->scale == q->scale && p->repeat == q->repeat && p->blend_in == q->blend_in && p->blend_out == q->blend_out &&
                       p->blend == q->blend && p->extend == q->extend && p->mute == q->mute && p->reversed == q->reversed &&
                       p->use_influence == q->use_influence && p->influence_curve.count == q->influence_curve.count &&
                       strcmp(p->name, q->name) == 0 && scene_action_c(&b, q->action) &&
                       strcmp(scene_action_c(&s, p->action)->name, scene_action_c(&b, q->action)->name) == 0;
            }
        }
        CHECK(same, "faixas e strips iguais depois de salvar e abrir");
        // The handles come back as saved (fileio.c load_keys keeps Blender's "continuous acceleration" lengths since v95):
        // the opened scene is compared with the saved one as it is
        float worst = nla_scene_diff(&s, &b, 1, 55);
        CHECK(worst < 1e-5f, ".tlend: a cena aberta avalia igual à salva nos quadros 1 a 55 (%.2e)", worst);
        scene_clear(&b);
    }
    tl_remove_file(tl);

    // A file without tracks has no "nla" line (older builds open it) and loads with none
    {
        Scene e, e2;
        int emp, arm;
        ae_scene(&e, &emp, &arm);
        ok = scene_save_file(&e, &v, tl, err, sizeof err);
        bool has_line = false;
        FILE* f = fopen(tl, "rb");
        char line[512];
        while (f && fgets(line, sizeof line, f)) has_line = has_line || strncmp(line, "nla ", 4) == 0;
        if (f) fclose(f);
        CHECK(ok && !has_line && scene_load_file(&e2, NULL, tl, err, sizeof err) && nla_track_total(&e2) == 0,
              "cena sem NLA: o .tlend não ganha linha nova");
        scene_clear(&e);
        if (ok) scene_clear(&e2);
        tl_remove_file(tl);
    }

    scene_clear(&s);
}

// A character for the stack tests: an empty and an armature (bones "Bone" and "hand.L") with location keys on the base
// layer, plus rotation and scale keys so every kind of channel is in play.
static void nla_scene(Scene* s, int* emp, int* arm) {
    ae_scene(s, emp, arm);
    Armature* a = object_armature(s, &s->objects[*arm]);
    for (int f = 1; f <= 21; f += 10) {
        float t = (float)(f - 1) / 20.0f;
        s->objects[*emp].rot = v3(0.3f * t, -0.2f * t, 0.5f * t);
        s->objects[*emp].scale = v3(1.0f + t, 1.0f, 1.0f - 0.4f * t);
        anim_key_object(s, *emp, (float)f, KEY_ROT | KEY_SCALE, 0, 0);
        for (int b = 0; b < 2; b++) {
            a->bones[b].loc = v3(0.1f * t * (float)(b + 1), 0.2f * t, 0);
            quat_from_axis_angle(b ? v3(1, 0, 0) : v3(0, 0, 1), 0.8f * t, a->bones[b].quat);
            a->bones[b].scale = v3(1.0f + 0.5f * t, 1.0f, 1.0f);
            anim_key_bone(s, *arm, b, (float)f, KEY_ALL, 0, 0);
        }
    }
}

// The channels of the two animated objects at a frame: 9 of the empty, then 10 per bone.
static void nla_sample(Scene* s, int emp, int arm, float frame, float* out) {
    anim_evaluate_scene(s, frame);
    const Object* o = &s->objects[emp];
    float e[9] = { o->loc.x, o->loc.y, o->loc.z, o->rot.x, o->rot.y, o->rot.z, o->scale.x, o->scale.y, o->scale.z };
    memcpy(out, e, sizeof e);
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int b = 0; b < 2; b++) {
        const Bone* bn = &a->bones[b];
        float v[10] = { bn->loc.x, bn->loc.y, bn->loc.z, bn->quat[0], bn->quat[1], bn->quat[2], bn->quat[3], bn->scale.x, bn->scale.y, bn->scale.z };
        memcpy(out + 9 + b * 10, v, sizeof v);
    }
}

#define NLA_NV 29
static float nla_sample_diff(Scene* s, int emp, int arm, float (*want)[NLA_NV], int f0, int f1) {
    float worst = 0.0f;
    for (int f = f0; f <= f1; f++) {
        float got[NLA_NV];
        nla_sample(s, emp, arm, (float)f, got);
        for (int k = 0; k < NLA_NV; k++) worst = fmaxf(worst, fabsf(got[k] - want[f - f0][k]));
    }
    return worst;
}

// M4a: the stack below the layers. An object without tracks evaluates as before; Push Down keeps the result; the
// strip operators; keys on a layer over the stack.
static void test_nla_stack(void) {
    printf("F2 M4a: a pilha NLA abaixo das camadas (empurrar para baixo, operadores de strip, keys por cima)\n");
    static Scene s;
    int emp, arm;
    nla_scene(&s, &emp, &arm);
    static float before[40][NLA_NV];

    // The conventional animation (no tracks): the scene has no NLA data and evaluates the curves
    CHECK(s.nla == NULL && nla_track_total(&s) == 0 && !nla_object_has(&s, emp), "cena sem faixas não tem dados de NLA");
    nla_sample(&s, emp, arm, 6.0f, before[0]);
    const Action* ea = anim_object_action(&s, emp, 0, false);
    CHECK(fabsf(before[0][0] - fcurve_eval(action_find_curve_c(ea, "", CH_LOC_X, NULL), 6.0f)) < 1e-6f,
          "sem NLA a animação convencional é a curva da ação (%.4f)", before[0][0]);

    // Two layers over the base: an additive one that rotates and scales (Combine as a strip) and an override at 0.6
    int add = anim_layer_add(&s, "Aditiva", LAYER_ADDITIVE);
    s.layers[add].rot_mode = LAYER_ROT_QUATERNION;
    int ovr = anim_layer_add(&s, "Override", LAYER_OVERRIDE);
    s.layers[ovr].weight = 0.6f;
    Armature* a = object_armature(&s, &s.objects[arm]);
    for (int f = 4; f <= 16; f += 12) {
        anim_evaluate_scene(&s, (float)f);
        s.objects[emp].loc.z += 0.5f + 0.05f * (float)f;
        s.objects[emp].scale.y *= 1.5f;
        anim_key_object(&s, emp, (float)f, KEY_LOC | KEY_SCALE, add, 0);
        float turn[4], q[4];
        quat_from_axis_angle(v3(0, 1, 0), 0.3f + 0.02f * (float)f, turn);
        quat_mul(a->bones[1].quat, turn, q);
        memcpy(a->bones[1].quat, q, sizeof q);
        anim_key_bone(&s, arm, 1, (float)f, KEY_ROT, add, 0);
    }
    for (int f = 8; f <= 14; f += 6) {
        anim_evaluate_scene(&s, (float)f);
        s.objects[emp].loc.x = 3.0f;
        anim_key_object(&s, emp, (float)f, KEY_LOC, ovr, 0);
        a->bones[0].loc = v3(0.5f, 0.5f, 0.5f);
        anim_key_bone(&s, arm, 0, (float)f, KEY_LOC, ovr, 0);
    }
    for (int f = 1; f <= 30; f++) nla_sample(&s, emp, arm, (float)f, before[f - 1]);

    // Push Down, bottom to top: the base, then each layer. The result is the same on every frame.
    int e0 = nla_push_down(&s, emp, 0), a0 = nla_push_down(&s, arm, 0);
    CHECK(e0 >= 0 && a0 >= 0 && s.objects[emp].layer_action[0] < 0 && nla_object_track_count(&s, emp) == 1,
          "empurrar a base: a ação vira strip e a camada fica livre");
    float d = nla_sample_diff(&s, emp, arm, before, 1, 30);
    CHECK(d < 1e-5f, "base empurrada, camadas por cima: igual em 30 quadros (%.2e)", d);
    int e1 = nla_push_down(&s, emp, add), a1 = nla_push_down(&s, arm, add);
    int e2 = nla_push_down(&s, emp, ovr), a2 = nla_push_down(&s, arm, ovr);
    CHECK(e1 >= 0 && a1 >= 0 && e2 >= 0 && a2 >= 0 && nla_object_track_count(&s, emp) == 3 && nla_object_track_count(&s, arm) == 3,
          "as três camadas viram três faixas por objeto");
    const NlaTrack* te1 = nla_track_c(&s, nla_object_track(&s, emp, 1));
    const NlaTrack* te2 = nla_track_c(&s, nla_object_track(&s, emp, 2));
    CHECK(te1 && te1->strips[0].blend == NLA_BLEND_COMBINE && strcmp(te1->name, "Aditiva") == 0 && te2 &&
              te2->strips[0].blend == NLA_BLEND_REPLACE && te2->strips[0].use_influence && fabsf(te2->strips[0].influence - 0.6f) < 1e-6f,
          "aditiva vira Combinar, override vira Substituir com influência 0,6");
    d = nla_sample_diff(&s, emp, arm, before, 1, 30);
    CHECK(d < 1e-5f, "tudo empurrado: igual em 30 quadros (%.2e)", d);
    CHECK(nla_push_down(&s, emp, 0) < 0, "sem ação na camada não há o que empurrar");

    // Keys on a layer over the stack are solved against it: the object stays where it was put
    anim_evaluate_scene(&s, 10.0f);
    s.objects[emp].loc = v3(7.0f, -2.0f, 1.25f);
    int keyed = anim_key_object(&s, emp, 10.0f, KEY_LOC, add, 0);
    anim_evaluate_scene(&s, 10.0f);
    CHECK(keyed == 3 && v3_len(v3_sub(s.objects[emp].loc, v3(7.0f, -2.0f, 1.25f))) < 1e-4f,
          "key na camada aditiva por cima do NLA: o objeto fica onde foi posto (%.3f %.3f %.3f)", s.objects[emp].loc.x,
          s.objects[emp].loc.y, s.objects[emp].loc.z);
    anim_unkey_object(&s, emp, 10.0f, add);
    s.objects[emp].layer_action[add] = -1;

    // Strip operators
    int tr = nla_object_track(&s, emp, 0);
    NlaTrack* t = nla_track(&s, tr);
    float len = t->strips[0].end - t->strips[0].start;
    CHECK(fabsf(len - 20.0f) < 1e-5f, "a strip dura o trecho da ação (%.1f quadros)", len);
    int second = nla_strip_add(&s, tr, t->strips[0].action, 30.0f);
    t = nla_track(&s, tr);
    CHECK(second == 1 && t->count == 2 && nla_strip_add(&s, tr, t->strips[0].action, 10.0f) < 0, "strips não se sobrepõem na faixa");
    CHECK(nla_strip_move(&s, tr, 0, 25.0f) == 10.0f, "mover para na vizinha (até o quadro 10)");
    nla_strip_move(&s, tr, 0, 1.0f);
    CHECK(fabsf(nla_strip_set_repeat(&s, tr, 0, 3.0f) - 1.45f) < 1e-5f && fabsf(t->strips[0].end - 30.0f) < 1e-4f,
          "repetir para na vizinha (1,45 vezes, até o quadro 30)");
    nla_strip_set_repeat(&s, tr, 0, 1.0f);
    CHECK(fabsf(nla_strip_set_scale(&s, tr, 0, 0.5f) - 0.5f) < 1e-6f && fabsf(t->strips[0].end - 11.0f) < 1e-5f, "escala 0,5: a strip dura 10 quadros");
    CHECK(fabsf(nla_strip_time(&t->strips[0], 6.0f) - 11.0f) < 1e-5f, "escala 0,5: no quadro 6 toca o quadro 11 da ação");
    nla_strip_set_scale(&s, tr, 0, 1.0f);
    t->strips[0].reversed = true;
    CHECK(fabsf(nla_strip_time(&t->strips[0], 6.0f) - 16.0f) < 1e-5f, "invertida: no quadro 6 toca o quadro 16");
    t->strips[0].reversed = false;
    nla_strip_remove(&s, tr, 1);
    // A split plays the same on every frame
    static float whole[30][NLA_NV];
    for (int f = 1; f <= 30; f++) nla_sample(&s, emp, arm, (float)f, whole[f - 1]);
    CHECK(nla_strip_split(&s, tr, 0, 9.0f) && nla_track(&s, tr)->count == 2, "dividir no quadro 9: duas strips");
    d = nla_sample_diff(&s, emp, arm, whole, 1, 30);
    CHECK(d < 1e-5f, "dividida: igual em 30 quadros (%.2e)", d);
    CHECK(!nla_strip_split(&s, tr, 0, 40.0f), "dividir fora da strip não faz nada");
    // Duplicate goes to a new track right above; a strip changes tracks only where there is room
    int dup = nla_strip_duplicate(&s, tr, 0);
    CHECK(dup >= 0 && nla_object_track(&s, emp, 1) == dup && nla_track_c(&s, dup)->count == 1, "duplicar: faixa nova logo acima");
    CHECK(nla_strip_to_track(&s, dup, 0, tr) < 0, "trocar de faixa sem espaço é recusado");
    nla_strip_move(&s, dup, 0, 40.0f);
    CHECK(nla_strip_to_track(&s, dup, 0, tr) == 2 && nla_track_c(&s, dup)->count == 0, "com espaço a strip troca de faixa");
    nla_track_remove(&s, dup);
    // Mute and solo
    int top = nla_object_track(&s, emp, 2), mid = nla_object_track(&s, emp, 1);
    nla_track(&s, mid)->solo = true;
    CHECK(nla_track_enabled(&s, mid) && !nla_track_enabled(&s, top) && !nla_track_enabled(&s, tr) && nla_track_enabled(&s, nla_object_track(&s, arm, 0)),
          "solo: só a faixa solo do objeto vale, as dos outros objetos continuam");
    nla_track(&s, mid)->solo = false;
    nla_track(&s, top)->mute = true;
    CHECK(!nla_track_enabled(&s, top) && nla_track_enabled(&s, mid), "faixa muda fica de fora");
    nla_track(&s, top)->mute = false;
    // The stack order
    int moved = nla_track_move(&s, tr, 1);
    CHECK(moved == mid && nla_object_track(&s, emp, 1) == moved && strcmp(nla_track_c(&s, nla_object_track(&s, emp, 0))->name, "Aditiva") == 0,
          "subir a faixa troca com a de cima");
    nla_track_move(&s, moved, -1);
    CHECK(nla_track_move(&s, nla_object_track(&s, emp, 0), -1) < 0, "a faixa de baixo não desce");
    // Back to the base layer to edit the keys
    int base_act = nla_track_c(&s, nla_object_track(&s, emp, 0))->strips[0].action;
    nla_strip_remove(&s, nla_object_track(&s, emp, 0), 1);
    nla_strip_remove(&s, nla_object_track(&s, emp, 0), 1);
    CHECK(nla_strip_to_base(&s, nla_object_track(&s, emp, 0), 0) && s.objects[emp].layer_action[0] == base_act &&
              nla_object_track_count(&s, emp) == 2,
          "Editar na camada base: a ação volta a ser a ativa e a faixa vazia some");
    // An action removed leaves its strips empty (and the evaluation alive)
    int users = scene_action_users(&s, nla_track_c(&s, nla_object_track(&s, arm, 0))->strips[0].action);
    CHECK(users == 1, "a strip conta como usuária da ação (%d)", users);
    scene_remove_action(&s, nla_track_c(&s, nla_object_track(&s, arm, 0))->strips[0].action);
    CHECK(nla_track_c(&s, nla_object_track(&s, arm, 0))->strips[0].action == -1, "ação removida: a strip fica sem ação");
    anim_evaluate_scene(&s, 5.0f);
    // Deleting an object takes its tracks; the others keep theirs under the new index
    int arm_tracks = nla_object_track_count(&s, arm);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == emp;
    scene_delete_selected(&s, NULL, 0);
    int arm_now = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_ARMATURE) arm_now = i;
    CHECK(arm_now >= 0 && nla_track_total(&s) == arm_tracks && nla_object_track_count(&s, arm_now) == arm_tracks,
          "excluir o objeto leva as faixas dele; as do outro seguem no índice novo (%d)", nla_track_total(&s));
    // A duplicate gets copies of the tracks
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == arm_now;
    scene_duplicate_selected(&s);
    CHECK(nla_track_total(&s) == arm_tracks * 2, "duplicar o objeto copia as faixas (%d)", nla_track_total(&s));
    scene_clear(&s);
}

// M4a: animation layers written to the .blend as NLA strips when they are not baked.
static void test_nla_layers_export(void) {
    printf("F2 M4a: camadas de animação exportadas como strips NLA\n");
    static Scene s, b;
    int emp, arm;
    nla_scene(&s, &emp, &arm);
    int add = anim_layer_add(&s, "Aditiva", LAYER_ADDITIVE);
    s.layers[add].rot_mode = LAYER_ROT_QUATERNION;
    int ovr = anim_layer_add(&s, "Override", LAYER_OVERRIDE);
    s.layers[ovr].weight = 0.6f;
    Armature* a = object_armature(&s, &s.objects[arm]);
    for (int f = 4; f <= 16; f += 12) {
        anim_evaluate_scene(&s, (float)f);
        s.objects[emp].loc.z += 0.5f + 0.05f * (float)f;
        anim_key_object(&s, emp, (float)f, KEY_LOC, add, 0);
        float turn[4], q[4];
        quat_from_axis_angle(v3(0, 1, 0), 0.3f + 0.02f * (float)f, turn);
        quat_mul(a->bones[1].quat, turn, q);
        memcpy(a->bones[1].quat, q, sizeof q);
        anim_key_bone(&s, arm, 1, (float)f, KEY_ROT, add, 0);
        s.objects[emp].loc.x = 3.0f;
        anim_key_object(&s, emp, (float)f, KEY_LOC, ovr, 0);
    }
    s.frame_start = 1;
    s.frame_end = 30;
    static float before[30][NLA_NV];
    for (int f = 1; f <= 30; f++) nla_sample(&s, emp, arm, (float)f, before[f - 1]);
    char err[256] = "";
    const char* out = "tlender_test_nla_layers.blend";
    BlendExportOptions eo;
    BlendExportReport rep;
    BlendImport imp;
    // Baked (the default): one action per object, no strips; as before this item
    blend_export_options_default(&eo);
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && eo.bake_layers && rep.baked_objects == 2 && rep.nla_strips == 0, "padrão: as camadas continuam assadas (%d objetos, %d strips) %s",
          rep.baked_objects, rep.nla_strips, err);
    // Not baked: the base and each layer as a track
    eo.bake_layers = false;
    ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && rep.baked_objects == 0 && rep.nla_strips == 5, "sem bake: 5 strips (3 do vazio, 2 da armature), nada assado (%d, %d) %s",
          rep.nla_strips, rep.baked_objects, err);
    CHECK(strstr(rep.warnings, TR("só a camada base foi exportada")) == NULL && rep.warnings[0] == 0, "sem bake: nenhum aviso (%s)", rep.warnings);
    if (ok && nla_import(&b, out, &imp, err, sizeof err)) {
        int be = nla_find_object(&b, s.objects[emp].name), ba = nla_find_object(&b, s.objects[arm].name);
        CHECK(be >= 0 && ba >= 0 && nla_object_track_count(&b, be) == 3 && nla_object_track_count(&b, ba) == 2 &&
                  b.objects[be].layer_action[0] < 0 && imp.ignored_nla == 0,
              "de volta: 3 e 2 faixas, a base numa strip (%d, %d)", be >= 0 ? nla_object_track_count(&b, be) : -1,
              ba >= 0 ? nla_object_track_count(&b, ba) : -1);
        float d = be >= 0 && ba >= 0 ? nla_sample_diff(&b, be, ba, before, 1, 30) : 1e9f;
        CHECK(d < 1e-4f, "de volta: avalia igual às camadas em 30 quadros (%.2e)", d);
        blend_import_free(&imp);
        scene_clear(&b);
    } else {
        CHECK(false, "camadas como strips: importar: %s", err);
    }
    // A layer a strip can't say exactly is counted
    s.layers[ovr].mode = LAYER_OVERRIDE_REST;
    ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && strstr(rep.warnings, "NLA") != NULL, "Override sobre o repouso: aviso de strip aproximada (%s)", rep.warnings);
    tl_remove_file(out);
    scene_clear(&s);
}

// M4a: the layers above the base and the NLA come through a link between files.
static void test_nla_links(void) {
    printf("F2 M4a: camadas e NLA pelos links entre arquivos\n");
    char dir[512] = "tlender_nla_link_test", full[400] = "", lib[600], shot[600], err[256] = "";
    tl_remove_tree(dir);
    io_make_dir(dir);
    if (_fullpath(full, dir, sizeof full)) snprintf(dir, sizeof dir, "%s", full);
    snprintf(lib, sizeof lib, "%s\\anim_lib.tlend", dir);
    snprintf(shot, sizeof shot, "%s\\shot.tlend", dir);
    static Scene s, b;
    int emp, arm;
    nla_scene(&s, &emp, &arm);
    int add = anim_layer_add(&s, "Aditiva", LAYER_ADDITIVE);
    s.layers[add].weight = 0.75f;
    for (int f = 4; f <= 16; f += 12) {
        anim_evaluate_scene(&s, (float)f);
        s.objects[emp].loc.z += 0.5f + 0.05f * (float)f;
        anim_key_object(&s, emp, (float)f, KEY_LOC, add, 0);
    }
    int at = nla_push_down(&s, arm, 0); // the armature plays its action from the stack, twice
    nla_strip_set_repeat(&s, at, 0, 2.0f);
    static float before[45][NLA_NV];
    for (int f = 1; f <= 45; f++) nla_sample(&s, emp, arm, (float)f, before[f - 1]);
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, lib, err, sizeof err);
    CHECK(ok, "arquivo da animação salvo: %s", err);
    char ename[TL_NAME_LEN], aname[TL_NAME_LEN];
    snprintf(ename, sizeof ename, "%s", s.objects[emp].name);
    snprintf(aname, sizeof aname, "%s", s.objects[arm].name);
    scene_clear(&s);
    if (!ok) return;

    scene_init_empty(&b);
    pipeline_set_department(&b, PIPE_ROLE_LIGHTING);
    PipeEnv e = { .scene_path = shot };
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_LIGHTING, PIPE_ROLE_ANIM);
    o.proxy = false;
    int li = pipeline_link(&b, &e, lib, &o, err, sizeof err);
    CHECK(li == 0, "arquivo ligado (%s)", err);
    int be = nla_find_object(&b, ename), ba = nla_find_object(&b, aname);
    CHECK(be >= 0 && ba >= 0, "os dois objetos vieram pelo link");
    if (li == 0 && be >= 0 && ba >= 0) {
        CHECK(b.layer_count == 2 && strcmp(b.layers[1].name, "Aditiva") == 0 && b.layers[1].mode == LAYER_ADDITIVE &&
                  fabsf(b.layers[1].weight - 0.75f) < 1e-6f && scene_action_c(&b, b.objects[be].layer_action[1]) != NULL,
              "a camada acima da base veio com a ação do objeto (%d camadas)", b.layer_count);
        CHECK(b.layer_active == 0, "o link não muda a camada ativa");
        CHECK(nla_object_track_count(&b, ba) == 1 && nla_track_c(&b, nla_object_track(&b, ba, 0))->count == 1 &&
                  fabsf(nla_track_c(&b, nla_object_track(&b, ba, 0))->strips[0].repeat - 2.0f) < 1e-6f,
              "a faixa NLA veio com a strip repetida");
        float d = nla_sample_diff(&b, be, ba, before, 1, 45);
        CHECK(d < 1e-5f, "pelo link: avalia igual ao arquivo ligado em 45 quadros (%.2e)", d);
        // Saved and opened again, the link is read back with the layer and the track
        ok = scene_save_file(&b, &v, shot, err, sizeof err);
        scene_clear(&b);
        Scene c;
        ok = ok && scene_load_file(&c, NULL, shot, err, sizeof err);
        CHECK(ok, "cena com o link salva e aberta: %s", err);
        if (ok) {
            be = nla_find_object(&c, ename);
            ba = nla_find_object(&c, aname);
            d = be >= 0 && ba >= 0 ? nla_sample_diff(&c, be, ba, before, 1, 45) : 1e9f;
            CHECK(d < 1e-5f && c.layer_count == 2 && ba >= 0 && nla_object_track_count(&c, ba) == 1,
                  "aberta de novo: a camada, a faixa e a mesma avaliação (%.2e, %d camadas, %d faixas)", d, c.layer_count,
                  ba >= 0 ? nla_object_track_count(&c, ba) : -1);
            scene_clear(&c);
        }
    } else {
        scene_clear(&b);
    }
    tl_remove_tree(dir);
}

// --- I13: studio clips ------------------------------------------------------------------------------------------------

// A character for the clip tests: an armature with a root bone ("Bone") and a "Foot" under it, and two clips on one
// track, one after the other: "Andar" (frames 1 to 21, the root goes 2 m) and "Correr" (21 to 36, starting over from
// the origin, as a clip made on its own does). Returns the track; the strips are 0 and 1.
static int nla_clips_scene(Scene* s, int* arm_out) {
    scene_init_empty(s);
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    int foot = armature_add_bone(a, "Foot", v3(0.3f, 0, 0.2f), v3(0.3f, 0.2f, 0.2f));
    a->bones[foot].parent = 0;
    armature_update(a);
    for (int f = 1; f <= 21; f += 10) { // Andar
        float t = (float)(f - 1) / 20.0f;
        a->bones[0].loc = v3(0.5f * t, 2.0f * t, 0.1f * sinf(t * 6.0f));
        quat_from_axis_angle(v3(0, 1, 0), 0.4f * t, a->bones[0].quat);
        quat_from_axis_angle(v3(1, 0, 0), 0.6f * sinf(t * 3.0f), a->bones[foot].quat);
        anim_key_bone(s, arm, 0, (float)f, KEY_LOC | KEY_ROT, 0, 0);
        anim_key_bone(s, arm, foot, (float)f, KEY_ROT, 0, 0);
    }
    int ta = nla_push_down(s, arm, 0);
    for (int f = 1; f <= 16; f += 5) { // Correr
        float t = (float)(f - 1) / 15.0f;
        a->bones[0].loc = v3(0.2f * t, 3.0f * t, 0);
        quat_from_axis_angle(v3(0, 1, 0), 0.4f + 0.2f * t, a->bones[0].quat);
        quat_from_axis_angle(v3(1, 0, 0), -0.5f * sinf(t * 4.0f), a->bones[foot].quat);
        anim_key_bone(s, arm, 0, (float)f, KEY_LOC | KEY_ROT, 0, 0);
        anim_key_bone(s, arm, foot, (float)f, KEY_ROT, 0, 0);
    }
    int tb = nla_push_down(s, arm, 0);
    nla_strip_move(s, tb, 0, 21.0f);
    nla_strip_to_track(s, tb, 0, ta);
    nla_track_remove(s, tb);
    snprintf(nla_track(s, ta)->strips[0].name, TL_NLA_NAME_LEN, "Andar");
    snprintf(nla_track(s, ta)->strips[1].name, TL_NLA_NAME_LEN, "Correr");
    *arm_out = arm;
    return ta;
}

// Where a bone's head is at a frame (armature space), through the whole evaluation.
static vec3 nla_bone_at(Scene* s, int arm, const char* bone, float frame) {
    Armature* a = object_armature(s, &s->objects[arm]);
    anim_evaluate_object(s, arm, frame);
    armature_update(a);
    return bone_pose_head(&a->bones[armature_find_bone(a, bone)]);
}

// I13 acceptance: two clips matched by the foot, no jump of position (measured).
static void test_nla_match_bone(void) {
    printf("F2 I13: dois clipes casados pelo pé (salto de posição medido)\n");
    static Scene s;
    int arm;
    int tr = nla_clips_scene(&s, &arm);
    const NlaTrack* t = nla_track_c(&s, tr);
    CHECK(t && t->count == 2 && t->strips[0].end == 21.0f && t->strips[1].start == 21.0f, "dois clipes seguidos na mesma faixa (corte no quadro 21)");
    // The cut: frame 21 is the first clip's last frame; a thousandth of a frame later the second clip plays
    const float eps = 0.001f;
    vec3 end_a = nla_bone_at(&s, arm, "Foot", 21.0f);
    vec3 b0 = nla_bone_at(&s, arm, "Foot", 21.0f + eps);
    vec3 b1 = nla_bone_at(&s, arm, "Foot", 21.0f + 2 * eps);
    float own = v3_len(v3_sub(b1, b0)); // what the clip itself moves in that time
    float jump = v3_len(v3_sub(b0, end_a));
    vec3 far0 = nla_bone_at(&s, arm, "Foot", 30.0f), near0 = nla_bone_at(&s, arm, "Foot", 23.0f);

    float fixed = nla_strip_match_bone(&s, tr, 1, "Foot");
    vec3 m0 = nla_bone_at(&s, arm, "Foot", 21.0f + eps);
    float jump_matched = v3_len(v3_sub(m0, end_a));
    vec3 far1 = nla_bone_at(&s, arm, "Foot", 30.0f), near1 = nla_bone_at(&s, arm, "Foot", 23.0f);
    float motion = v3_len(v3_sub(v3_sub(far1, near1), v3_sub(far0, near0)));
    printf("  salto do pé no corte: %.4f m sem casar, %.2e m casado (o clipe anda %.2e m nesse milésimo de quadro); "
           "deslocamento aplicado %.4f m\n", jump, jump_matched, own, fixed);
    CHECK(jump > 1.5f, "sem casar o pé salta no corte (%.3f m)", jump);
    CHECK(fabsf(fixed - jump) < 0.01f, "o casamento mede o salto que corrige (%.4f m)", fixed);
    CHECK(jump_matched < own + 1e-5f && jump_matched < 1e-3f, "casado: o pé não salta (%.6f m, o movimento do próprio clipe é %.6f m)",
          jump_matched, own);
    CHECK(motion < 1e-5f, "o clipe casado mantém o próprio movimento (diferença %.2e m entre os quadros 23 e 30)", motion);
    CHECK(strcmp(nla_track_c(&s, tr)->strips[1].match_bone, "Foot") == 0, "o osso casado fica na strip");
    // The first clip is untouched; matching again gives the same offset; a missing bone is refused
    CHECK(v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 10.0f), nla_bone_at(&s, arm, "Foot", 10.0f))) == 0.0f &&
              v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 21.0f), end_a)) < 1e-6f,
          "o primeiro clipe não muda");
    float off0[3];
    memcpy(off0, nla_track_c(&s, tr)->strips[1].match_offset, sizeof off0);
    float again = nla_strip_match_bone(&s, tr, 1, "Foot");
    const float* off1 = nla_track_c(&s, tr)->strips[1].match_offset;
    CHECK(fabsf(again - fixed) < 1e-5f && fabsf(off0[0] - off1[0]) + fabsf(off0[1] - off1[1]) + fabsf(off0[2] - off1[2]) < 1e-5f,
          "casar de novo dá o mesmo deslocamento");
    CHECK(nla_strip_match_bone(&s, tr, 1, "NaoExiste") < 0.0f && !nla_track_c(&s, tr)->strips[1].match_bone[0], "osso que não existe é recusado");
    nla_strip_match_bone(&s, tr, 1, "Foot");
    // The pose channels the user sees are left as they were by the measurement
    Armature* a = object_armature(&s, &s.objects[arm]);
    anim_evaluate_object(&s, arm, 5.0f);
    vec3 loc5 = a->bones[0].loc;
    nla_strip_match_bone(&s, tr, 1, "Foot");
    CHECK(v3_len(v3_sub(a->bones[0].loc, loc5)) == 0.0f, "casar não mexe na pose mostrada");
    // Moving the matched clip keeps the offset it has; renaming the bone follows
    nla_bone_renamed(&s, arm, "Foot", "Pe");
    CHECK(strcmp(nla_track_c(&s, tr)->strips[1].match_bone, "Pe") == 0, "renomear o osso acompanha");
    nla_bone_renamed(&s, arm, "Pe", "Foot");

    // .tlend round trip: the match, and the same evaluation
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_nla_match.tlend";
    static Scene b;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err);
    CHECK(ok, ".tlend com clipe casado: %s", err);
    if (ok) {
        int ba = nla_find_object(&b, s.objects[arm].name);
        const NlaTrack* bt = ba >= 0 ? nla_track_c(&b, nla_object_track(&b, ba, 0)) : NULL;
        bool same = bt && bt->count == 2 && strcmp(bt->strips[1].match_bone, "Foot") == 0;
        for (int k = 0; same && k < 3; k++) same = fabsf(bt->strips[1].match_offset[k] - off1[k]) < 1e-6f;
        CHECK(same, ".tlend guarda o osso casado e o deslocamento");
        vec3 p = ba >= 0 ? nla_bone_at(&b, ba, "Foot", 21.0f + eps) : v3(9, 9, 9);
        CHECK(v3_len(v3_sub(p, m0)) < 1e-5f, "aberta de novo: o pé no mesmo lugar depois do corte (%.2e m)", v3_len(v3_sub(p, m0)));
        scene_clear(&b);
    }
    tl_remove_file(path);
    // The .blend has no place for the match: the export says so
    BlendExportOptions eo;
    BlendExportReport rep;
    blend_export_options_default(&eo);
    ok = blend_export_file(&s, "tlender_test_nla_match.blend", &eo, &rep, err, sizeof err);
    CHECK(ok && rep.nla_strips == 2 && strstr(rep.warnings, "NLA") != NULL, "exportar .blend avisa do osso casado que não vai (%s)", rep.warnings);
    tl_remove_file("tlender_test_nla_match.blend");
    scene_clear(&s);
}

// I13: Time Warp made here, inertialization between clips, a sound in the clip.
static void test_nla_studio(void) {
    printf("F2 I13: Time Warp, inercialização entre clipes e som no clipe\n");
    static Scene s;
    int arm;
    int tr = nla_clips_scene(&s, &arm);
    Armature* a = object_armature(&s, &s.objects[arm]);

    // Time Warp: the curve a strip gets plays it as before; keys then bend the time
    NlaStrip* st = &nla_track(&s, tr)->strips[0];
    vec3 plain[4];
    for (int k = 0; k < 4; k++) plain[k] = nla_bone_at(&s, arm, "Foot", 3.0f + 5.0f * (float)k);
    st->use_time = true;
    nla_strip_time_warp_init(st);
    float d = 0.0f;
    for (int k = 0; k < 4; k++) d = fmaxf(d, v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 3.0f + 5.0f * (float)k), plain[k])));
    CHECK(st->time_curve.count == 2 && d < 1e-5f, "Time Warp novo toca igual (2 keys lineares, diferença %.2e)", d);
    fcurve_insert_ex(&st->time_curve, 8.0f, 13.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);  // runs ahead...
    fcurve_insert_ex(&st->time_curve, 14.0f, 13.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME); // ...and freezes
    CHECK(fabsf(nla_strip_time(st, 8.0f) - 13.0f) < 1e-5f && fabsf(nla_strip_time(st, 11.0f) - 13.0f) < 1e-5f &&
              fabsf(nla_strip_time(st, 4.5f) - 7.0f) < 1e-4f,
          "Time Warp: adianta (quadro 4,5 toca o 7) e congela (quadros 8 a 14 tocam o 13)");
    vec3 f9 = nla_bone_at(&s, arm, "Foot", 9.0f), f13 = nla_bone_at(&s, arm, "Foot", 13.0f);
    CHECK(v3_len(v3_sub(f9, f13)) < 1e-6f && v3_len(v3_sub(f9, plain[2])) < 1e-5f, "congelado: a pose do quadro 13 da ação dos quadros 8 a 14");
    st->use_time = false;

    // Inertialization: the second clip enters whole, and the difference to the pose before fades over 6 frames
    st = &nla_track(&s, tr)->strips[1];
    const float eps = 0.001f;
    vec3 end_a = nla_bone_at(&s, arm, "Foot", 21.0f);
    vec3 cut[3];
    float quat_cut[3][4];
    for (int k = 0; k < 3; k++) {
        cut[k] = nla_bone_at(&s, arm, "Foot", 23.0f + 2.0f * (float)k); // the hard cut: the clip alone
        memcpy(quat_cut[k], a->bones[1].quat, sizeof quat_cut[k]);
    }
    float hard = v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 21.0f + eps), end_a));
    st->enter = NLA_ENTER_INERTIAL;
    st->blend_in = 6.0f;
    float soft = v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 21.0f + eps), end_a));
    float gap[3];
    for (int k = 0; k < 3; k++) gap[k] = v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 23.0f + 2.0f * (float)k), cut[k]));
    float rest = v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 27.0f), nla_bone_at(&s, arm, "Foot", 27.0f)));
    st->enter = NLA_ENTER_BLEND;
    st->blend_in = 0.0f;
    vec3 after_plain = nla_bone_at(&s, arm, "Foot", 28.0f);
    st->enter = NLA_ENTER_INERTIAL;
    st->blend_in = 6.0f;
    float after = v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", 28.0f), after_plain));
    printf("  no corte: %.4f m de salto seco, %.2e m com inercialização; distância para o clipe puro nos quadros 23, 25, 27: "
           "%.4f, %.4f, %.6f m\n", hard, soft, gap[0], gap[1], gap[2]);
    CHECK(hard > 1.5f && soft < 5e-3f, "inercialização: a pose não salta no corte (%.5f m contra %.3f m)", soft, hard);
    CHECK(gap[0] > gap[1] && gap[1] > gap[2] && gap[2] < 1e-5f && rest == 0.0f, "a diferença some ao longo da entrada (%.4f > %.4f > %.6f)",
          gap[0], gap[1], gap[2]);
    CHECK(after < 1e-6f, "depois da entrada o clipe toca puro (%.2e m)", after);
    CHECK(fabsf(nla_strip_influence(st, 22.0f) - 1.0f) < 1e-6f, "com inercialização a influência é inteira desde o começo (sem misturar duas poses)");
    // The rotation is carried too: the foot's quaternion at the cut is the first clip's last
    nla_bone_at(&s, arm, "Foot", 21.0f);
    float qa[4], qb[4];
    memcpy(qa, a->bones[1].quat, sizeof qa);
    nla_bone_at(&s, arm, "Foot", 21.0f + eps);
    memcpy(qb, a->bones[1].quat, sizeof qb);
    float dq = 0.0f;
    for (int k = 0; k < 4; k++) dq = fmaxf(dq, fabsf(qa[k] - qb[k]));
    CHECK(dq < 5e-3f, "a rotação do osso também não salta (%.5f)", dq);
    st->enter = NLA_ENTER_BLEND;
    st->blend_in = 0.0f;

    // A sound in the clip: it plays with the strip, from its first frame, at its volume
    const int rate = 48000;
    if (audio_engine_rate() != rate) audio_set_engine_rate(rate);
    const int64_t n = rate; // a second of a 440 Hz tone
    float* tone = malloc(sizeof(float) * (size_t)n * 2);
    for (int64_t i = 0; tone && i < n; i++) tone[i * 2] = tone[i * 2 + 1] = (float)(0.5 * sin(2.0 * 3.14159265358979 * 440.0 * (double)i / rate));
    AudioSound* snd = tone ? audio_sound_from_samples("gen:nla-clip", tone, n, 2, rate) : NULL;
    CHECK(snd != NULL, "som de teste gerado");
    CHECK(mix_plan_key_scene(&s, 24.0, rate) == 0 && mix_plan_build_scene(&s, 24.0, rate) == NULL, "sem som nos clipes não há plano de áudio");
    snprintf(st->sound, sizeof st->sound, "gen:nla-clip");
    NlaSound playing[4];
    CHECK(nla_sounds_at(&s, 20.0f, 24.0f, playing, 4) == 0 && nla_sounds_at(&s, 27.0f, 24.0f, playing, 4) == 1 &&
              fabsf(playing[0].seconds - 0.25f) < 1e-6f && playing[0].start_frame == 21.0f,
          "no quadro 27 o som do clipe está a 0,25 s (começa no quadro 21)");
    uint64_t key = mix_plan_key_scene(&s, 24.0, rate);
    MixPlan* p = mix_plan_build_scene(&s, 24.0, rate);
    CHECK(key != 0 && p && p->count == 1 && p->strips[0].vis0 == 21 * 2000 && p->strips[0].vis1 == 36 * 2000 && p->strips[0].origin == 21 * 2000,
          "plano de áudio com o som do clipe dos quadros 21 a 36");
    if (p) {
        float buf[2 * 512];
        audio_mix(p, 20 * 2000, 512, buf); // before the clip
        float before = 0.0f, during = 0.0f, half = 0.0f;
        for (int i = 0; i < 1024; i++) before = fmaxf(before, fabsf(buf[i]));
        audio_mix(p, 22 * 2000, 512, buf);
        for (int i = 0; i < 1024; i++) during = fmaxf(during, fabsf(buf[i]));
        mix_plan_free(p);
        st->sound_volume = 0.5f;
        CHECK(mix_plan_key_scene(&s, 24.0, rate) != key, "mudar o volume refaz o plano");
        p = mix_plan_build_scene(&s, 24.0, rate);
        if (p) audio_mix(p, 22 * 2000, 512, buf);
        for (int i = 0; p && i < 1024; i++) half = fmaxf(half, fabsf(buf[i]));
        mix_plan_free(p);
        CHECK(before == 0.0f && fabsf(during - 0.5f) < 0.01f && fabsf(half - 0.25f) < 0.01f,
              "silêncio antes do clipe, o som durante (pico %.3f) e a metade com volume 0,5 (%.3f)", during, half);
    }
    st->mute = true;
    CHECK(mix_plan_key_scene(&s, 24.0, rate) == 0, "strip muda não toca o som");
    st->mute = false;
    nla_track(&s, tr)->mute = true;
    CHECK(mix_plan_key_scene(&s, 24.0, rate) == 0, "faixa muda não toca o som");
    nla_track(&s, tr)->mute = false;

    // .tlend round trip of every studio option
    st->enter = NLA_ENTER_INERTIAL;
    st->blend_in = 6.0f;
    NlaStrip* first = &nla_track(&s, tr)->strips[0];
    first->use_time = true;
    first->time_cyclic = true;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_nla_studio.tlend";
    static Scene b;
    bool ok = scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err);
    CHECK(ok, ".tlend com clipes de estúdio: %s", err);
    if (ok) {
        int ba = nla_find_object(&b, s.objects[arm].name);
        const NlaTrack* bt = ba >= 0 ? nla_track_c(&b, nla_object_track(&b, ba, 0)) : NULL;
        CHECK(bt && bt->count == 2 && bt->strips[0].use_time && bt->strips[0].time_cyclic && bt->strips[0].time_curve.count == 4 &&
                  bt->strips[1].enter == NLA_ENTER_INERTIAL && bt->strips[1].blend_in == 6.0f &&
                  strcmp(bt->strips[1].sound, "gen:nla-clip") == 0 && bt->strips[1].sound_volume == 0.5f,
              ".tlend guarda o Time Warp cíclico (4 keys), a inercialização, o som e o volume");
        float worst = 0.0f;
        for (int f = 1; f <= 36; f++)
            worst = fmaxf(worst, v3_len(v3_sub(nla_bone_at(&s, arm, "Foot", (float)f), nla_bone_at(&b, ba, "Foot", (float)f))));
        CHECK(worst < 1e-5f, "aberta de novo: avalia igual nos quadros 1 a 36 (%.2e m)", worst);
        scene_clear(&b);
    }
    tl_remove_file(path);
    audio_sound_release(snd);
    free(tone);
    scene_clear(&s);
}

static void test_f2_nla_all(void) {
    test_nla_blender();
    test_nla_roundtrip();
    test_nla_stack();
    test_nla_layers_export();
    test_nla_links();
    test_nla_match_bone();
    test_nla_studio();
}
