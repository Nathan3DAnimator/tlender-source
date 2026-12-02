// `tlender_tests mocap-video <vídeo> [pasta]`: the Mocap tab's steps on a real video (no truth), the way the user runs
// them: analyze, sync, calibrate, track, clean. Writes what came out for a look from outside (tools/mocap_video_view.py):
//   info.txt     each step's report, the mode, the presence of each body part
//   kp.csv       per source frame: the 23 body + feet points of the analysis (x y conf)
//   motion.csv   per motion frame: t, then per joint x y z conf (the cleaned motion when there is one)
//   face.csv     per face frame: ok, then the 52 ARKit values
// Included by test_core.c.
#include "mocap_face_preview.h"
#include "mocap_presence.h"
#include "mocap_claude.h"
#include "mocap_sync.h"
#include "io_json.h"
#include "mocap_tongue.h"
#include "video_in.h"
#include "mocap_wizard.h"
#include "mocap_retarget.h"
#include "render.h"
#include "material.h"
#include "nodes.h"
#include "anim.h"
#include "blend_import.h"
#include "charmap.h"
#include "scene.h"

// `tlender_tests mocap-tongue <vídeo>`: the tongue's measures of every frame (mocap_tongue.h), printed.
static void test_mocap_tongue_video(const char* video) {
    char err[512] = "";
    MocapNn* nn = mocap_nn_open(MOCAP_SET_HIGH, MOCAP_NN_FACE, NN_DEVICE_AUTO, err, sizeof err);
    if (!nn) {
        printf("sem as redes: %s\n", err);
        return;
    }
    const VideoInfo* vi = video_info(video, VIDEO_MOVIE);
    int n = vi ? vi->frame_count : 0;
    MfTongueFeat* ft = calloc((size_t)(n > 0 ? n : 1), sizeof *ft);
    MocapFace2D prev, cur;
    bool have = false;
    for (int k = 0; ft && k < n; k++) {
        int fw = 0, fh = 0;
        uint8_t* px = video_in_read_rgba(video, VIDEO_MOVIE, k + 1, &fw, &fh);
        if (!px) continue;
        MocapImage im = { px, fw, fh, fw * 4, 4 };
        MocapFaceRoi roi;
        if (mf_find_face(nn, &im, have ? &prev : NULL, NULL, &roi, NULL, err, sizeof err) && mocap_nn_face(nn, &im, NULL, &roi, 1, &cur, err, sizeof err) &&
            cur.presence > 0.5f) {
            mf_tongue_measure(&im, &cur, &ft[k]);
            if (getenv("TLENDER_TONGUE_LM")) { // the mouth's points of every frame (a look from outside)
                static FILE* lf;
                if (!lf) lf = tl_fopen(getenv("TLENDER_TONGUE_LM"), "wb");
                if (lf) {
                    fprintf(lf, "%d", k);
                    for (int p = 0; p < 478; p++) fprintf(lf, ",%.1f,%.1f", cur.lm[p][0], cur.lm[p][1]);
                    fputc(10, lf);
                }
            }
            prev = cur, have = true;
        } else {
            have = false;
        }
        free(px);
    }
    float* t = malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
    if (t && ft) mf_tongue_solve(ft, n, t);
    printf("t open inner_pink inner_area ring_pink tongueOut\n");
    for (int k = 0; ft && t && k < n; k++)
        printf("%.2f %.3f %.3f %.3f %.3f %.2f%s\n", k / 15.0, ft[k].open, ft[k].inner_pink, ft[k].inner_area, ft[k].ring_pink, t[k],
               ft[k].ok ? "" : " (sem)");
    free(ft), free(t);
    mocap_nn_close(nn);
}

// The character's deformed meshes drawn from the front (orthographic: X right, Z up; the viewer at -Y), flat grey with a
// light from the upper left: a clean look at a pose without the renderer (rgb: w * h * 3). c: the view's center, H: the
// height it shows (m).
static void mfp_raster(const Scene* s, int arm, vec3 c, float H, int w, int h, uint8_t* rgb) {
    float* zb = malloc(sizeof(float) * (size_t)w * h);
    if (!zb) return;
    for (int i = 0; i < w * h; i++) zb[i] = 1e30f, rgb[i * 3] = 28, rgb[i * 3 + 1] = 30, rgb[i * 3 + 2] = 34;
    float sc = (float)h / H;
    vec3 L = v3_norm(v3(-0.45f, -0.8f, 0.55f));
    for (int o = 0; o < s->object_count; o++) {
        const Object* ob = &s->objects[o];
        if (!object_has_mesh(ob) || !ob->visible) continue;
        bool mine = (ob->deform_modifier && ob->deform_armature == arm) || ob->parent == arm;
        if (!mine) continue;
        const Mesh* m = object_eval_mesh(s, ob);
        if (!m || !m->co) continue;
        mat4 M = object_matrix(ob);
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t a0 = m->face_start[f], n = m->face_size[f];
            for (uint32_t k = 1; k + 1 < n; k++) {
                vec3 P[3] = { mat4_mul_point(M, m->co[m->loops[a0]]), mat4_mul_point(M, m->co[m->loops[a0 + k]]),
                              mat4_mul_point(M, m->co[m->loops[a0 + k + 1]]) };
                vec3 nn = v3_norm(v3_cross(v3_sub(P[1], P[0]), v3_sub(P[2], P[0])));
                float lam = fabsf(v3_dot(nn, L)), shade = 0.25f + 0.75f * lam;
                float x[3], y[3];
                for (int e = 0; e < 3; e++) x[e] = w * 0.5f + (P[e].x - c.x) * sc, y[e] = h * 0.5f - (P[e].z - c.z) * sc;
                float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
                if (fabsf(area) < 1e-6f) continue;
                int x0 = (int)fmaxf(0, floorf(fminf(x[0], fminf(x[1], x[2])))), x1 = (int)fminf(w - 1.0f, ceilf(fmaxf(x[0], fmaxf(x[1], x[2]))));
                int y0 = (int)fmaxf(0, floorf(fminf(y[0], fminf(y[1], y[2])))), y1 = (int)fminf(h - 1.0f, ceilf(fmaxf(y[0], fmaxf(y[1], y[2]))));
                for (int py = y0; py <= y1; py++)
                    for (int px = x0; px <= x1; px++) {
                        float qx = px + 0.5f, qy = py + 0.5f;
                        float w0 = ((x[1] - qx) * (y[2] - qy) - (y[1] - qy) * (x[2] - qx)) / area;
                        float w1 = ((x[2] - qx) * (y[0] - qy) - (y[2] - qy) * (x[0] - qx)) / area;
                        float w2 = 1 - w0 - w1;
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        float depth = w0 * P[0].y + w1 * P[1].y + w2 * P[2].y;
                        size_t q = (size_t)py * w + px;
                        if (depth >= zb[q]) continue;
                        zb[q] = depth;
                        uint8_t g = (uint8_t)fminf(255.0f, 215.0f * shade);
                        rgb[q * 3] = g, rgb[q * 3 + 1] = g, rgb[q * 3 + 2] = (uint8_t)fminf(255.0f, g * 1.04f);
                    }
            }
        }
    }
    free(zb);
}

static void mfp_write_ppm(const char* path, const uint8_t* rgb, int w, int h) {
    FILE* pf = tl_fopen(path, "wb");
    if (!pf) return;
    fprintf(pf, "P6 %d %d 255%c", w, h, 10);
    fwrite(rgb, 1, (size_t)w * h * 3, pf);
    fclose(pf);
}

// `tlender_tests mocap-face-probe <personagem.blend> <pasta>`: what each face control of a rig does, one move at a time
// (armature axes: X the character's left, -Y its front, Z up), the head rendered close (probe_<n>.ppm).
static void mfp_set(Armature* a, const char* bone, int kind, int axis, float amount) {
    int b = armature_find_bone(a, bone);
    if (b < 0) {
        printf("  (sem o osso %s)\n", bone);
        return;
    }
    Bone* bn = &a->bones[b];
    float rest_q[4], inv[4], R[4], tmp[4];
    quat_from_mat4(bn->rest, rest_q);
    quat_normalize(rest_q);
    quat_conjugate(rest_q, inv);
    vec3 ax = axis == 0 ? v3(1, 0, 0) : (axis == 1 ? v3(0, 1, 0) : v3(0, 0, 1));
    if (kind == 1) {
        quat_from_axis_angle(ax, TL_DEG2RAD(amount), R);
        quat_mul(inv, R, tmp);
        quat_mul(tmp, rest_q, bn->quat);
        quat_normalize(bn->quat);
    } else {
        bn->loc = mat4_mul_dir(mat4_from_quat(inv), v3_scale(ax, amount));
    }
}

// Every mesh in a plain grey (the character's textures may be elsewhere): the shapes read in the render
static void mfp_gray(Scene* s) {
    int m = scene_add_material(s, "Cinza_sonda");
    if (m < 0) return;
    NodeTree* t = s->materials[m].tree;
    int pn = nodetree_surface_principled(t);
    const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
    for (int k = 0; pn >= 0 && pd && k < pd->nin; k++)
        if (strcmp(pd->in[k].name, "Base Color") == 0) t->nodes[pn].in[k][0] = t->nodes[pn].in[k][1] = t->nodes[pn].in[k][2] = 0.55f;
    for (int o = 0; o < s->object_count; o++) {
        Object* ob = &s->objects[o];
        if (!object_has_mesh(ob)) continue;
        if (ob->slot_count < 1) object_add_slot(ob);
        for (int k = 0; k < ob->slot_count; k++) ob->mat_slots[k] = m;
    }
}

static void test_mocap_face_probe(const char* character, const char* dir) {
    static const struct { const char* name; const char* bone; int kind, axis; float amount; const char* bone2; int kind2, axis2; float amount2; } probes[] = {
        { "neutro", "", 0, 0, 0, "", 0, 0, 0 },
        { "maxila_rotX-25", "c_jawbone.x", 1, 0, -25, "", 0, 0, 0 },
        { "maxila_rotX+35", "c_jawbone.x", 1, 0, 35, "", 0, 0, 0 },
        { "maxila_locZ-0.03", "c_jawbone.x", 0, 2, -0.03f, "", 0, 0, 0 },
        { "maxila_def_rotX+25", "jawbone.x", 1, 0, 25, "", 0, 0, 0 },
        { "palpebra_locZ-0.03", "c_eyelid_top.l", 0, 2, -0.03f, "c_eyelid_top.r", 0, 2, -0.03f },
        { "palpebra_rotX-40", "c_eyelid_top.l", 1, 0, -40, "c_eyelid_top.r", 1, 0, -40 },
        { "palpebra02_locZ-0.008", "c_eyelid_top_02.l", 0, 2, -0.008f, "c_eyelid_top_02.r", 0, 2, -0.008f },
        { "palpebra_def_rotX+30", "eyelid_top.l", 1, 0, 30, "eyelid_top.r", 1, 0, 30 },
        { "palpebra_def_rotX-30", "eyelid_top.l", 1, 0, -30, "eyelid_top.r", 1, 0, -30 },
    };
    printf("Sonda do rosto: %s\n", character);
    tl_make_dirs(dir);
    Scene* s = mf_scene_new();
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = true;
    BlendImport imp;
    char err[512] = "";
    if (!s || !blend_import_file(s, character, &io, &imp, err, sizeof err)) {
        printf("  não abriu: %s\n", err);
        mf_scene_free(s);
        return;
    }
    blend_import_free(&imp);
    int arm = -1;
    for (int o = 0; o < s->object_count && arm < 0; o++)
        if (s->objects[o].type == OBJ_ARMATURE) arm = o;
    Armature* a = arm >= 0 ? object_armature(s, &s->objects[arm]) : NULL;
    mwx_prepare_character(s, arm);
    mfp_gray(s);
    int sun = scene_add_light_type(s, v3(0, -3, 5), LIGHT_SUN);
    if (sun >= 0) s->objects[sun].rot = v3(TL_DEG2RAD(55.0f), 0, TL_DEG2RAD(-20.0f)), s->objects[sun].light_power_w = 0.7f;
    int fill = scene_add_light_type(s, v3(0, -3, 5), LIGHT_SUN);
    if (fill >= 0) s->objects[fill].rot = v3(TL_DEG2RAD(70.0f), 0, TL_DEG2RAD(60.0f)), s->objects[fill].light_power_w = 0.3f;
    s->render.samples = 24, s->render.max_bounces = 1;
    for (size_t p = 0; a && p < sizeof probes / sizeof probes[0]; p++) {
        for (int b = 0; b < a->bone_count; b++) a->bones[b].loc = v3(0, 0, 0), quat_identity(a->bones[b].quat);
        if (probes[p].bone[0]) mfp_set(a, probes[p].bone, probes[p].kind, probes[p].axis, probes[p].amount);
        if (probes[p].bone2[0]) mfp_set(a, probes[p].bone2, probes[p].kind2, probes[p].axis2, probes[p].amount2);
        armature_update(a);
        scene_update_world(s);
        scene_evaluate(s, -1);
        mat4 M = object_matrix(&s->objects[arm]);
        int hb = charmap_bone(a, a->charmap, CR_HEAD);
        if (hb < 0) break;
        vec3 c = mat4_mul_point(M, v3(a->bones[hb].pose.m[12], a->bones[hb].pose.m[13], a->bones[hb].pose.m[14]));
        float hl = v3_len(v3_sub(a->bones[hb].tail, a->bones[hb].head));
        c.z += 0.45f * hl;
        if (p == 0) printf("  cabeça %s: %.4f%c", a->bones[hb].name, hl, 10);
        float H = 1.6f * hl;
        uint8_t* img = malloc(300 * 300 * 3);
        char path[1200];
        if (img) {
            mfp_raster(s, arm, c, H, 300, 300, img);
            snprintf(path, sizeof path, "%s/probe_%02d_%s.ppm", dir, (int)p, probes[p].name);
            mfp_write_ppm(path, img, 300, 300);
        }
        free(img);
        printf("  %s\n", probes[p].name);
    }
    mf_scene_free(s);
}

// mocap_presence: a known motion with parts seen only for a while (no networks): `tlender_tests mocap-video` alone
static float mpres_qang(const float* a, const float* b) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2.0f * acosf(fminf(1.0f, d)) * 57.2958f;
}
static void test_mocap_presence(void) {
    printf("Mocap: o que o vídeo não mostra fica parado (mocap_presence)\n");
    const int n = 600;
    const double rate = 60.0;
    MocapActorProfile prof;
    mocap_skel_profile_default(&prof, 1.75f);
    float* rot = malloc(sizeof(float) * n * MBJ_COUNT * 4);
    float* jo = malloc(sizeof(float) * n * MBJ_COUNT * 3);
    float* conf = malloc(sizeof(float) * n * MBJ_COUNT);
    uint8_t* seen = malloc((size_t)n * MBJ_COUNT);
    float* rot0 = malloc(sizeof(float) * n * MBJ_COUNT * 4);
    const float bent[4] = { 0.8660254f, 0, 0.5f, 0 }, A[4] = { 0.9238795f, 0.3826834f, 0, 0 }, B[4] = { 0.9238795f, 0, 0, 0.3826834f };
    const float tilt[4] = { 0.9848078f, 0.1736482f, 0, 0 }; // the hips leaning 20 degrees about X
    for (int mode = 0; mode < 2; mode++) {
        for (int i = 0; i < n; i++) {
            float* q = &rot[(size_t)i * MBJ_COUNT * 4];
            for (int j = 0; j < MBJ_COUNT; j++) q[j * 4] = 1, q[j * 4 + 1] = q[j * 4 + 2] = q[j * 4 + 3] = 0;
            memcpy(&q[MBJ_HIPS * 4], tilt, sizeof tilt);
            memcpy(&q[MBJ_L_UPPER_ARM * 4], bent, sizeof bent);                     // the left arm: seen 250..349 only
            memcpy(&q[MBJ_R_LOWER_ARM * 4], i < 300 ? A : B, sizeof A);              // the right forearm: a gap 150..169
            memcpy(&q[MBJ_L_UPPER_LEG * 4], A, sizeof A), memcpy(&q[MBJ_R_LOWER_LEG * 4], B, sizeof B); // legs never seen
            float root[3] = { 0.3f * sinf(i * 0.05f), 0.2f, 0.4f + 0.1f * sinf(i * 0.03f) }; // a solve's wandering hips
            mocap_skel_fk(&prof, root, (const float (*)[4])q, &jo[(size_t)i * MBJ_COUNT * 3]);
            uint8_t* s = &seen[(size_t)i * MBJ_COUNT];
            for (int j = 0; j < MBJ_COUNT; j++) s[j] = 1, conf[(size_t)i * MBJ_COUNT + j] = 0.9f;
            s[MBJ_HIPS] = 0;
            if (i < 250 || i >= 350) s[MBJ_L_LOWER_ARM] = 0;
            if (i >= 150 && i < 170) s[MBJ_R_HAND] = 0;
            if (i >= 250 && i < 350) s[MBJ_R_HAND] = 1;
            for (int j = MBJ_L_UPPER_LEG; j < MBJ_COUNT; j++) s[j] = 0;
        }
        // the gap of the right forearm: A before it, B from frame 170 on (the pose it shows up in)
        for (int i = 170; i < n; i++) memcpy(&rot[((size_t)i * MBJ_COUNT + MBJ_R_LOWER_ARM) * 4], B, sizeof B);
        memcpy(rot0, rot, sizeof(float) * n * MBJ_COUNT * 4);
        float up0[3];
        for (int k = 0; k < 3; k++) up0[k] = jo[(100 * MBJ_COUNT + MBJ_NECK) * 3 + k] - jo[(100 * MBJ_COUNT + MBJ_SPINE) * 3 + k];
        MocapPresenceReport rep;
        bool ch = mocap_presence_apply(&prof, n, rate, jo, conf, rot, seen, mode ? MOCAP_PRESENCE_HOLD : MOCAP_PRESENCE_AUTO, &rep);
        const char* mn = mode ? "segurar" : "automático";
        const float* r0 = &rot[(size_t)0 * MBJ_COUNT * 4];
        const float* r599 = &rot[(size_t)599 * MBJ_COUNT * 4];
        static const float I[4] = { 1, 0, 0, 0 };
        float e0 = mpres_qang(&r0[MBJ_L_UPPER_ARM * 4], mode ? bent : I), e1 = mpres_qang(&r599[MBJ_L_UPPER_ARM * 4], mode ? bent : I);
        float e2 = mpres_qang(&rot[((size_t)300 * MBJ_COUNT + MBJ_L_UPPER_ARM) * 4], bent);
        CHECK(ch && e0 < 0.5f && e1 < 0.5f && e2 < 0.01f, "presença (%s): braço visto só 250..349: fora dele %s (%.2f°, %.2f°), dentro intocado (%.3f°)", mn,
              mode ? "segura a pose vista" : "em T-pose", e0, e1, e2);
        float g0 = mpres_qang(&rot[((size_t)152 * MBJ_COUNT + MBJ_R_LOWER_ARM) * 4], A), g1 = mpres_qang(&rot[((size_t)169 * MBJ_COUNT + MBJ_R_LOWER_ARM) * 4], B);
        CHECK(g0 < 0.5f && g1 < 25.0f, "presença (%s): falha curta do antebraço segura a pose (%.2f°) e entra na seguinte (%.1f° no fim)", mn, g0, g1);
        float lz = 1e9f, lzmax = -1e9f;
        float legs = mpres_qang(&rot[((size_t)50 * MBJ_COUNT + MBJ_L_UPPER_LEG) * 4], I) + mpres_qang(&rot[((size_t)50 * MBJ_COUNT + MBJ_R_LOWER_LEG) * 4], I);
        for (int i = 60; i < n - 60; i++) {
            float z = fminf(jo[((size_t)i * MBJ_COUNT + MBJ_L_TOE_TIP) * 3 + 2], jo[((size_t)i * MBJ_COUNT + MBJ_R_FOOT) * 3 + 2]);
            for (int f = 0; f < 2; f++) z = fminf(z, jo[((size_t)i * MBJ_COUNT + (f ? MBJ_R_TOE_TIP : MBJ_L_FOOT)) * 3 + 2]);
            lz = fminf(lz, z), lzmax = fmaxf(lzmax, z);
        }
        float hz = jo[(300 * MBJ_COUNT + MBJ_HIPS) * 3 + 2], hx0 = jo[(100 * MBJ_COUNT) * 3], hx1 = jo[(400 * MBJ_COUNT) * 3];
        CHECK(legs < 0.5f && fabsf(lz) < 0.01f && fabsf(lzmax) < 0.01f && hz > 0.8f && fabsf(hx0 - hx1) < 1e-4f,
              "presença (%s): pernas nunca vistas retas (%.2f°), pé no chão (%.3f..%.3f m), quadril de pé (%.2f m) e parado (%.4f m)", mn, legs, lz, lzmax, hz,
              fabsf(hx0 - hx1));
        float up1[3], c = 0, l0 = 0, l1 = 0;
        for (int k = 0; k < 3; k++) up1[k] = jo[(100 * MBJ_COUNT + MBJ_NECK) * 3 + k] - jo[(100 * MBJ_COUNT + MBJ_SPINE) * 3 + k];
        for (int k = 0; k < 3; k++) c += up0[k] * up1[k], l0 += up0[k] * up0[k], l1 += up1[k] * up1[k];
        float ang = acosf(fminf(1.0f, c / sqrtf(l0 * l1))) * 57.2958f;
        float hips_tilt = mpres_qang(&rot[(100 * MBJ_COUNT + MBJ_HIPS) * 4], I);
        CHECK(ang < 0.5f && hips_tilt < 0.5f, "presença (%s): o quadril fica só com o giro e a inclinação vai para a coluna (tronco %.2f° do vídeo, quadril %.2f°)", mn,
              ang, hips_tilt);
        CHECK(rep.rest_bones >= 6 && rep.held_bones >= 2 && rep.root_held, "presença (%s): relatório %d em T-pose, %d seguradas", mn, rep.rest_bones, rep.held_bones);
    }
    free(rot), free(jo), free(conf), free(seen), free(rot0);
}

// Claude's check (mocap_claude.h) without the network: the request a batch sends (a valid JSON with the model, the
// schema, one image per frame) and an answer read into the views (a refusal and an API error say why)
static void test_mocap_claude_offline(void) {
    MocapClaudeFrame f[2];
    uint8_t px[64 * 48 * 4];
    for (size_t i = 0; i < sizeof px; i++) px[i] = (uint8_t)(i * 7);
    bool fr = mocap_claude_frame(px, 64, 48, 64 * 4, 0.0f, &f[0]) && mocap_claude_frame(px, 64, 48, 64 * 4, 0.5f, &f[1]);
    size_t len = 0;
    char* body = fr ? mocap_claude_request(f, 0, 2, &len) : NULL;
    JsonDoc d;
    char err[256] = "";
    bool parsed = body && json_parse(body, len, &d, err, sizeof err);
    int images = 0;
    bool model = false, schema = false;
    if (parsed) {
        model = !strcmp(json_get_str(&d.root, "model", ""), MOCAP_CLAUDE_MODEL);
        schema = json_get(json_get(json_get(&d.root, "output_config"), "format"), "schema") != NULL;
        const JsonValue* c = json_get(json_at(json_get(&d.root, "messages"), 0), "content");
        for (size_t i = 0; i < json_len(c); i++) images += !strcmp(json_get_str(json_at(c, i), "type", ""), "image");
        json_free(&d);
    }
    CHECK(parsed && model && schema && images == 2, "Claude: o pedido é JSON com o modelo, o esquema e 2 imagens (%s)", err);
    free(body);
    const char* ans = "{\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"{\\\"frames\\\":[{\\\"index\\\":1,"
                      "\\\"facing\\\":\\\"away\\\",\\\"lean\\\":\\\"back\\\",\\\"head\\\":true,\\\"torso\\\":true,"
                      "\\\"left_arm\\\":false,\\\"right_arm\\\":true,\\\"left_leg\\\":false,\\\"right_leg\\\":false}]}\"}]}";
    MocapClaudeView v[2];
    memset(v, 0, sizeof v);
    bool ok = mocap_claude_parse(ans, strlen(ans), 0, 2, v, err, sizeof err);
    CHECK(ok && !v[0].ok && v[1].ok && v[1].facing == MCL_FACE_AWAY && v[1].lean == MCL_LEAN_BACK && v[1].seen[MCL_R_ARM] && !v[1].seen[MCL_L_ARM],
          "Claude: a resposta vira as vistas (quadro 1 de costas, reclinado, só o braço direito) (%s)", err);
    const char* refusal = "{\"stop_reason\":\"refusal\",\"content\":[]}";
    const char* apierr = "{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}";
    char e1[128] = "", e2[128] = "";
    bool r1 = mocap_claude_parse(refusal, strlen(refusal), 0, 2, v, e1, sizeof e1);
    bool r2 = mocap_claude_parse(apierr, strlen(apierr), 0, 2, v, e2, sizeof e2);
    CHECK(!r1 && !r2 && strstr(e1, "recusou") && strstr(e2, "invalid x-api-key"), "Claude: recusa (%s) e erro da API (%s) explicados", e1, e2);
    mocap_claude_frame_free(&f[0]), mocap_claude_frame_free(&f[1]);
}

static int mva_apply_once(MocapWizard* w, const char* character, bool reduce, bool face, float* pos, int cap_frames, MwxApplyReport* out,
                          double* secs) {
    Scene* s = mf_scene_new();
    if (!s) return 0;
    BlendImportOptions io;
    blend_import_options_default(&io);
    io.append = true;
    BlendImport imp;
    char err[512] = "";
    if (!blend_import_file(s, character, &io, &imp, err, sizeof err)) {
        printf("  personagem não abriu: %s\n", err);
        mf_scene_free(s);
        return 0;
    }
    blend_import_free(&imp);
    if (!(s->fps > 0)) s->fps = 24;
    MwxTarget bt[64], ft[64];
    int nb = mwx_targets(s, bt, 64), nf = mwx_face_targets(s, ft, 64), b = -1, fc = -1;
    for (int i = 0; i < nb && b < 0; i++)
        if (bt[i].kind == MWX_TARGET_CHARACTER) b = i;
    for (int i = 0; i < nf && b >= 0 && fc < 0; i++)
        if (ft[i].object == bt[b].object) fc = i;
    MwxApplyOptions o;
    memset(&o, 0, sizeof o);
    o.body_target = b, o.face_target = face ? fc : -1, o.frame_start = s->frame_start, o.fingers = true;
    o.polish_layer = true, o.reduce_keys = reduce;
    snprintf(o.layer_name, sizeof o.layer_name, "Mocap");
    double t1 = tl_time_seconds();
    bool ok = b >= 0 && mw_apply(w, s, &o, err, sizeof err);
    *secs = tl_time_seconds() - t1;
    *out = w->applied;
    if (!ok) printf("  aplicar FALHOU: %s\n", err);
    int n = 0;
    if (ok) {
        int arm = bt[b].object;
        Armature* a = object_armature(s, &s->objects[arm]);
        static const int roles[16] = { CR_HIPS, CR_CHEST, CR_NECK1, CR_HEAD, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, CR_UPPER_ARM_R,
                                       CR_FOREARM_R, CR_HAND_R, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, CR_THIGH_R, CR_SHIN_R, CR_FOOT_R };
        printf("  camadas:");
        for (int l = 0; l < s->layer_count; l++) printf(" [%d] %s (%s%s)", l, s->layers[l].name, s->layers[l].mode == LAYER_ADDITIVE ? "aditiva" : "override",
                                                        l == s->layer_active ? ", ativa" : "");
        printf("\n");
        if (fc >= 0) printf("  rosto em %s: %s\n", ft[fc].name, ft[fc].detail);
        MrtFaceInfo fi;
        int tb = a && mrt_face_detect(s, arm, &fi) && fi.tongue ? armature_find_bone(a, fi.tongue_bone) : -1;
        float tongue_max = 0;
        int tongue_at = -1;
        for (int fr = s->frame_start; a && n < cap_frames && fr < s->frame_start + w->applied.frames; fr += 2, n++) {
            anim_evaluate_scene(s, (float)fr);
            scene_update_world(s);
            scene_evaluate(s, -1);
            mat4 M = object_matrix(&s->objects[arm]);
            for (int r = 0; r < 16; r++) {
                int bi = charmap_bone(a, a->charmap, roles[r]);
                vec3 p = bi >= 0 ? mat4_mul_point(M, v3(a->bones[bi].pose.m[12], a->bones[bi].pose.m[13], a->bones[bi].pose.m[14])) : v3(0, 0, 0);
                float* q = &pos[((size_t)n * 16 + r) * 3];
                q[0] = p.x, q[1] = p.y, q[2] = p.z;
            }
            if (tb >= 0 && v3_len(a->bones[tb].loc) > tongue_max) tongue_max = v3_len(a->bones[tb].loc), tongue_at = fr;
        }
        if (tb >= 0)
            printf("  língua (%s, cadeia %.3f): avanço máximo %.3f no quadro %d (%.2f s)\n", fi.tongue_bone, fi.tongue_len, tongue_max, tongue_at,
                   tongue_at / (double)s->fps);
        // TLENDER_MV_RENDER="1,5,7.5" (seconds): the character rendered from the front at those moments, close (render_<t>.ppm)
        const char* rt = getenv("TLENDER_MV_RENDER");
        if (rt && reduce && a) {
            int sun = scene_add_light_type(s, v3(0, -3, 5), LIGHT_SUN);
            if (sun >= 0) s->objects[sun].rot = v3(TL_DEG2RAD(55.0f), 0, TL_DEG2RAD(-20.0f)), s->objects[sun].light_power_w = 12.0f;
            int fill = scene_add_light_type(s, v3(0, -3, 5), LIGHT_SUN);
            if (fill >= 0) s->objects[fill].rot = v3(TL_DEG2RAD(70.0f), 0, TL_DEG2RAD(60.0f)), s->objects[fill].light_power_w = 6.0f;
            s->render.samples = 24, s->render.max_bounces = 1;
            char list[256];
            snprintf(list, sizeof list, "%s", rt);
            for (char* tok = strtok(list, ","); tok; tok = strtok(NULL, ",")) {
                double T = atof(tok);
                int fr = s->frame_start + (int)floor(T * s->fps + 0.5);
                anim_evaluate_scene(s, (float)fr);
                scene_update_world(s);
                scene_evaluate(s, -1);
                mat4 M = object_matrix(&s->objects[arm]);
                if (getenv("TLENDER_MV_SPINE")) { // each spine bone's lean (its Y axis from the vertical), world
                    static const char* const names[] = { "c_root_master.x", "c_root.x", "root.x", "c_spine_01.x", "spine_01.x", "c_spine_02.x", "spine_02.x",
                                                         "c_spine_03.x", "spine_03.x", "c_spine_04.x", "spine_04.x", "c_spine_05.x", "spine_05.x",
                                                         "c_neck.x", "neck.x", "c_head.x", "head.x" };
                    printf("  %.1f s:", T);
                    for (size_t q = 0; q < sizeof names / sizeof names[0]; q++) {
                        int bi = armature_find_bone(a, names[q]);
                        if (bi < 0) continue;
                        vec3 y = v3_norm(mat4_mul_dir(M, mat4_mul_dir(a->bones[bi].pose, v3(0, 1, 0))));
                        printf(" %s %.0f", names[q], acosf(fminf(1.0f, fmaxf(-1.0f, y.z))) * 57.3f);
                    }
                    printf("%c", 10);
                }
                vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
                for (int bi = 0; bi < a->bone_count; bi++) {
                    if (!a->bones[bi].deform) continue;
                    vec3 p = mat4_mul_point(M, v3(a->bones[bi].pose.m[12], a->bones[bi].pose.m[13], a->bones[bi].pose.m[14]));
                    lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)), hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
                }
                float H = fmaxf(hi.z - lo.z, fmaxf(hi.x - lo.x, 0.5f)) * 1.15f;
                vec3 c = v3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), 0.5f * (lo.z + hi.z) + 0.04f * H);
                int hb = charmap_bone(a, a->charmap, CR_HEAD);
                if (getenv("TLENDER_MV_RENDER_HEAD") && hb >= 0) { // the face close
                    c = mat4_mul_point(M, v3(a->bones[hb].pose.m[12], a->bones[hb].pose.m[13], a->bones[hb].pose.m[14]));
                    float hl = v3_len(v3_sub(a->bones[hb].tail, a->bones[hb].head));
                    c.z += 0.5f * hl, H = 2.4f * hl;
                }
                uint8_t* img = malloc(300 * 400 * 3);
                char path[1200];
                if (img) {
                    mfp_raster(s, arm, c, H, 300, 400, img);
                    snprintf(path, sizeof path, "%s/render_%05.2f.ppm", getenv("TLENDER_MV_DIR") ? getenv("TLENDER_MV_DIR") : ".", T);
                    mfp_write_ppm(path, img, 300, 400);
                }
                free(img);
            }
        }
    }
    mf_scene_free(s);
    return n;
}

// TLENDER_MV_CHAR=<file.blend>: the result applied onto the user's character as the tab's Aplicar does (the body and
// the face on its rig, TLENDER_MV_NOFACE=1: the body only), with every key and with the keys reduced: the reduced
// one's main bones against the full one's (char.csv: per second scene frame the world heads of 16 roles, reduced).
static void test_mocap_video_apply(MocapWizard* w, const char* character, const char* dir) {
    bool face = !getenv("TLENDER_MV_NOFACE");
    const int cap = 4000;
    float* full = malloc(sizeof(float) * cap * 16 * 3);
    float* red = malloc(sizeof(float) * cap * 16 * 3);
    MwxApplyReport rf, rr;
    double sf = 0, sr = 0;
    int nf = full ? mva_apply_once(w, character, false, face, full, cap, &rf, &sf) : 0;
    int nr = red ? mva_apply_once(w, character, true, face, red, cap, &rr, &sr) : 0;
    double mx = 0, mean = 0;
    int cnt = 0;
    for (int i = 0; i < nf && i < nr; i++)
        for (int r = 0; r < 16; r++) {
            const float *a = &full[((size_t)i * 16 + r) * 3], *b = &red[((size_t)i * 16 + r) * 3];
            double d = sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
            mx = fmax(mx, d), mean += d, cnt++;
        }
    mean = cnt ? mean / cnt : 0;
    printf("  aplicar: todas as chaves %.1f s, reduzidas %.1f s; chaves %d de %d; ossos a %.1f mm em média (máx %.1f mm) do completo\n", sf, sr,
           rr.key_frames, rr.key_frames_before, mean * 1000, mx * 1000);
    CHECK(nf > 0 && nr == nf && (rr.body_keys > 0 || rr.face_keys > 0) && rr.polish_layer >= 0 && rr.key_frames > 0 && rr.key_frames < rr.key_frames_before * 0.6,
          "personagem: aplicado com a camada de ajustes (%d) e %d de %d chaves", rr.polish_layer, rr.key_frames, rr.key_frames_before);
    char path[1200];
    snprintf(path, sizeof path, "%s/char.csv", dir);
    FILE* f = nr ? tl_fopen(path, "wb") : NULL;
    for (int i = 0; f && i < nr; i++) {
        fprintf(f, "%d", i * 2);
        for (int k = 0; k < 16 * 3; k++) fprintf(f, ",%.4f", red[(size_t)i * 48 + k]);
        fprintf(f, "\n");
    }
    if (f) fclose(f);
    free(full), free(red);
}

static void test_mocap_video(const char* video, const char* dir) {
    printf("Mocap num vídeo: %s -> %s\n", video, dir);
    tl_make_dirs(dir);
    static MocapWizard w;
    mw_init(&w);
    snprintf(w.set.cache_dir, sizeof w.set.cache_dir, "mocap_video_cache");
    char err[512] = "", path[1200];
    // several videos of the same take: "a.mp4;b.mp4" (synced, calibrated and tracked together)
    char vids[2048];
    snprintf(vids, sizeof vids, "%s", video);
    for (char* v = strtok(vids, ";"); v; v = strtok(NULL, ";")) {
        if (mw_add_video(&w, v, err, sizeof err) < 0) {
            printf("  não abriu %s: %s\n", v, err);
            g_failed++;
            return;
        }
    }
    double t0 = tl_time_seconds();
    bool ok = mw_run(&w, MW_JOB_ANALYZE);
    printf("  [%.1f s] Fontes: %s (papel %d, rosto %.0f%%, pessoa %.0f%%)\n", tl_time_seconds() - t0, w.report[MW_STEP_SOURCES],
           w.take.sources[0].role, w.src[0].face_frac * 100, w.src[0].person_frac * 100);
    if (getenv("TLENDER_MV_ROLE")) mw_set_role(&w, 0, atoi(getenv("TLENDER_MV_ROLE")));
    if (getenv("TLENDER_MV_CLAUDE")) w.set.claude = true; // the key: ANTHROPIC_API_KEY or the saved one
    ok = ok && mw_run(&w, MW_JOB_SYNC);
    printf("  [%.1f s] Sincronizar: %s\n", tl_time_seconds() - t0, w.report[MW_STEP_SYNC]);
    for (int i = 0; i < w.take.source_count; i++)
        printf("    fonte %d %s: papel %d, %dx%d %.2f qps, %d quadros, deslocamento %.3f s, escala %.5f\n", i, w.take.sources[i].name,
               w.take.sources[i].role, w.take.sources[i].width, w.take.sources[i].height, w.take.sources[i].fps_nominal,
               w.take.sources[i].frame_count, w.take.sources[i].sync_offset, w.take.sources[i].sync_scale);
    for (int i = 0; i < w.take.source_count; i++) {
        printf("    fonte %d: pessoa %.0f%%, rosto %.0f%%, som %d, 2D %d quadros\n", i, w.src[i].person_frac * 100, w.src[i].face_frac * 100,
               w.take.sources[i].has_audio, w.src[i].frames);
        int fw = 0, fh = 0; // the frame as the networks see it (a phone's portrait video turned?)
        uint8_t* px = video_in_read_rgba(w.take.sources[i].path, VIDEO_MOVIE, 1 + w.take.sources[i].frame_count / 2, &fw, &fh);
        if (px) {
            snprintf(path, sizeof path, "%s/fonte%d_meio.png", dir, i);
            png_write_rgba(path, px, fw, fh);
            free(px);
        }
        float* mono = NULL;
        int64_t af = 0;
        int ar = 0;
        char aerr[256] = "";
        bool al = mocap_sync_load_audio(w.take.sources[i].path, &mono, &af, &ar, aerr, sizeof aerr);
        printf("    fonte %d: som %s (%lld amostras a %d Hz) %s\n", i, al ? "lido" : "NÃO lido", (long long)af, ar, aerr);
        free(mono);
    }
    for (int i = 0; w.sync && i < w.take.source_count; i++)
        for (int j = i + 1; j < w.take.source_count; j++)
            for (int k = 0; k < MOCAP_SYNC_METHOD_COUNT; k++) {
                const MocapSyncEstimate* e = &w.sync->pair[i][j][k];
                if (e->method == MOCAP_SYNC_NONE && !e->ok) continue;
                printf("    par %d-%d %s: ok %d, desloc %.3f s, escala %.5f, confiança %.2f, resíduo %.1f ms, %d de %d\n", i, j,
                       mocap_sync_method_id(e->method), e->ok, e->offset, e->scale, e->confidence, e->residual_ms, e->used, e->tried);
            }
    if (getenv("TLENDER_MV_SYNC_ONLY")) ok = false; // the sources and the sync only (kp*.csv are written)
    ok = ok && mw_run(&w, MW_JOB_CALIB);
    printf("  [%.1f s] Calibrar: modo %d: %s\n", tl_time_seconds() - t0, w.mode, w.report[MW_STEP_CALIB]);
    snprintf(path, sizeof path, "%s/cams.csv", dir); // the calibrated cameras: source, w, h, fps, frames, sync offset, scale, f, cx, cy, R (9), t (3)
    FILE* cf = ok ? tl_fopen(path, "wb") : NULL;
    for (int i = 0; cf && i < w.take.source_count; i++) {
        const MocapCamCalib* c = &w.cam[i];
        double R[9] = { 0 }, tt[3] = { 0 };
        bool posed = c->ok && mocap_cam_pose_at(c, 0.0, R, tt);
        fprintf(cf, "%d,%d,%d,%.4f,%d,%.4f,%.6f,%d,%.3f,%.3f,%.3f", i, w.take.sources[i].width, w.take.sources[i].height,
                w.take.sources[i].fps_nominal, w.take.sources[i].frame_count, w.take.sources[i].sync_offset, w.take.sources[i].sync_scale,
                posed, c->f, c->cx, c->cy);
        for (int k = 0; k < 9; k++) fprintf(cf, ",%.6f", R[k]);
        for (int k = 0; k < 3; k++) fprintf(cf, ",%.4f", tt[k]);
        fputc(10, cf);
    }
    if (cf) fclose(cf);
    if (getenv("TLENDER_MV_CALIB_ONLY")) ok = false; // up to the calibration
    ok = ok && mw_run(&w, MW_JOB_TRACK);
    printf("  [%.1f s] Rastrear: %s\n", tl_time_seconds() - t0, w.report[MW_STEP_TRACK]);
    if (ok && w.motion.frames > 0) {
        ok = mw_run(&w, MW_JOB_CLEAN);
        printf("  [%.1f s] Limpar: %s\n", tl_time_seconds() - t0, w.report[MW_STEP_CLEAN]);
    }
    snprintf(path, sizeof path, "%s/info.txt", dir);
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        for (int s = 0; s < MW_STEP_COUNT; s++) fprintf(f, "passo %d: %s\n", s, w.report[s]);
        fprintf(f, "modo %d largura %d altura %d qps %.3f quadros %d\n", w.mode, w.take.sources[0].width, w.take.sources[0].height,
                w.take.sources[0].fps_nominal, w.take.sources[0].frame_count);
        fclose(f);
    }
    for (int si = 0; si < w.take.source_count; si++) { // kp.csv: the first source; kp1.csv...: the others
        const MwSource* src = &w.src[si];
        if (si) snprintf(path, sizeof path, "%s/kp%d.csv", dir, si);
        else snprintf(path, sizeof path, "%s/kp.csv", dir);
        if (!(src->kp && (f = tl_fopen(path, "wb")) != NULL)) continue;
        for (int k = 0; k < src->frames; k++) {
            fprintf(f, "%d", k);
            for (int p = 0; p < 23; p++) {
                const float* q = &src->kp[((size_t)k * MBD_POINTS + p) * 3];
                fprintf(f, ",%.1f,%.1f,%.3f", q[0], q[1], q[2]);
            }
            fprintf(f, "\n");
        }
        fclose(f);
    }
    const MwMotion* m = NULL;
    for (int pass = 0; pass < 2; pass++) { // motion.csv: the result (cleaned), motion_track.csv: as tracked
        m = pass == 0 ? &w.motion : mw_result(&w);
        snprintf(path, sizeof path, "%s/%s", dir, pass == 0 ? "motion_track.csv" : "motion.csv");
        if (!(m && m->frames > 0 && (f = tl_fopen(path, "wb")) != NULL)) continue;
        for (int i = 0; i < m->frames; i++) {
            fprintf(f, "%.4f", m->t0 + i / m->rate);
            for (int j = 0; j < MBJ_COUNT; j++) {
                const float* p = &m->joints[((size_t)i * MBJ_COUNT + j) * 3];
                fprintf(f, ",%.4f,%.4f,%.4f,%.3f", p[0], p[1], p[2], m->conf[(size_t)i * MBJ_COUNT + j]);
            }
            fprintf(f, "\n");
        }
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/cam.csv", dir); // the camera the one-camera solve found, per motion frame (R cam->world, C)
    if (w.mono_cam && w.motion.frames > 0 && (f = tl_fopen(path, "wb")) != NULL) {
        fprintf(f, "%d,%d,%.3f%c", w.take.sources[0].width, w.take.sources[0].height, w.set.hfov_deg > 1 ? w.set.hfov_deg : 60.0f, 10);
        for (int i = 0; i < w.motion.frames; i++) {
            fprintf(f, "%.4f", w.motion.t0 + i / w.motion.rate);
            for (int k = 0; k < 12; k++) fprintf(f, ",%.5f", w.mono_cam[(size_t)i * 12 + k]);
            fputc(10, f);
        }
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/face.csv", dir);
    if (w.face.frames > 0 && (f = tl_fopen(path, "wb")) != NULL) {
        for (int i = 0; i < w.face.frames; i++) {
            fprintf(f, "%.4f,%d", w.face.t0 + i / w.face.rate, w.face.ok[i]);
            for (int c = 0; c < 52; c++) fprintf(f, ",%.3f", w.face.arkit[(size_t)i * 52 + c]);
            fprintf(f, "\n");
        }
        fclose(f);
    }
    // the face preview on frames every 2 s (face_<i>.ppm, over grey) and its speed
    if (w.face.frames > 0 && w.face.fr) {
        double tb = tl_time_seconds();
        MfPreview* pv = mf_preview_new(err, sizeof err);
        printf("  prévia do rosto: %s em %.2f s\n", pv ? "montada" : err, tl_time_seconds() - tb);
        uint8_t* img = malloc(256 * 256 * 4);
        double tr = 0;
        int nr = 0;
        for (int i = 0; pv && img && i < w.face.frames; i += (int)(2.0 * w.face.rate)) {
            int k = i;
            while (k < w.face.frames && !w.face.ok[k]) k++;
            if (k >= w.face.frames) break;
            double t1 = tl_time_seconds();
            mf_preview_render(pv, w.face.arkit + (size_t)k * 52, w.face.fr[k].R, 256, 256, img);
            tr += tl_time_seconds() - t1, nr++;
            snprintf(path, sizeof path, "%s/face_%05d.ppm", dir, k);
            FILE* pf = tl_fopen(path, "wb");
            if (!pf) continue;
            fprintf(pf, "P6 256 256 255\n");
            for (int q = 0; q < 256 * 256; q++) {
                uint8_t* c = &img[q * 4];
                for (int e = 0; e < 3; e++) fputc((c[e] * c[3] + 60 * (255 - c[3])) / 255, pf);
            }
            fclose(pf);
        }
        if (nr) printf("  prévia: %d quadros, %.1f ms cada\n", nr, 1000.0 * tr / nr);
        free(img);
        mf_preview_free(pv);
    }
    printf("  %s: corpo %d quadros, rosto %d quadros (%.1f s)\n", ok ? "pronto" : "FALHOU", m ? m->frames : 0, w.face.frames,
           tl_time_seconds() - t0);
    if (ok && getenv("TLENDER_MV_CHAR")) test_mocap_video_apply(&w, getenv("TLENDER_MV_CHAR"), dir);
    g_checks++;
    if (!ok) g_failed++;
    mw_free(&w);
}
