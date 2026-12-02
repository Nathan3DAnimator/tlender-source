// Motion blur (render_motion.c, kernel/kernel_motion.h) and the Vector pass: the decomposed transforms and the shutter
// table, the capture of the scene's motion (sub-frames, the scene put back as it was), renders on the CPU and the GPU
// (a moving square's streak against the analytic one, energy kept by translation, rotation, deformation and the camera,
// the rolling shutter, the shutter curve), the Vector pass, .tlend v53. Included by test_core.c after test_simnodes.c
// (its kfetch) and test_shading.c (cam_down, cpu_image, gpu_image, mat_new, nadd, nlink, empty_scene).
#include "render_motion.h"
// The kernel's motion math reads no scene data here
static inline float ktime(const KernelGlobals* kg) {
    (void)kg;
    return 0.5f;
}
static inline void kset_time(const KernelGlobals* kg, float t) { (void)kg, (void)t; }
#include "kernel/kernel_motion.h"

static void mb_key(Scene* s, int obj, int channel, float frame, float value) {
    Action* a = anim_object_action(s, obj, 0, true);
    FCurve* c = a ? action_ensure_curve(a, "", channel, NULL) : NULL;
    if (c) fcurve_insert_ex(c, frame, value, INTERP_LINEAR, KEYTYPE_KEYFRAME);
}

static int mb_emissive(Scene* s, float strength) {
    int m = mat_new(s, "Luz");
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION);
    t->nodes[em].in[1][0] = strength;
    nlink(t, em, 0, o, 0);
    return m;
}

static bool mb_close_mat(MbXform x, mat4 m, float eps) {
    vec3 c[4] = { x.c0, x.c1, x.c2, x.t };
    for (int k = 0; k < 4; k++)
        if (fabsf(c[k].x - m.m[k * 4]) > eps || fabsf(c[k].y - m.m[k * 4 + 1]) > eps || fabsf(c[k].z - m.m[k * 4 + 2]) > eps)
            return false;
    return true;
}

static MbXform mb_compose(const float* d) {
    KQuat q = { d[KMO_ROT], d[KMO_ROT + 1], d[KMO_ROT + 2], d[KMO_ROT + 3] };
    return mb_xform_from(q, v3(d[KMO_POS], d[KMO_POS + 1], d[KMO_POS + 2]), v3(d[KMO_SCALE], d[KMO_SCALE + 1], d[KMO_SCALE + 2]),
                         v3(d[KMO_SCALE + 3], d[KMO_SCALE + 4], d[KMO_SCALE + 5]),
                         v3(d[KMO_SCALE + 6], d[KMO_SCALE + 7], d[KMO_SCALE + 8]));
}

static void test_motion_math(void) {
    printf("motion blur: transformações decompostas, slerp, tabela do obturador\n");
    mat4 ms[4] = {
        mat4_mul(mat4_translate(v3(1, 2, 3)), mat4_mul(mat4_rot_z(0.7f), mat4_scale(v3(2, 2, 2)))),
        mat4_mul(mat4_rot_x(-2.5f), mat4_mul(mat4_rot_y(1.1f), mat4_scale(v3(0.5f, 3, 1)))),
        mat4_mul(mat4_translate(v3(-4, 0, 1)), mat4_mul(mat4_rot_y(3.0f), mat4_scale(v3(-1, 1, 1)))), // mirrored
        mat4_mul(mat4_rot_z(1.2f), mat4_mul(mat4_rot_x(0.3f), mat4_scale(v3(1, 1, 4)))),
    };
    bool all = true;
    for (int i = 0; i < 4; i++) {
        float d[KMO_SIZE];
        render_motion_decompose(ms[i], d);
        all = all && mb_close_mat(mb_compose(d), ms[i], 2e-5f);
    }
    CHECK(all, "decompor (T, quatérnio, escala) e compor de volta dá a matriz (espelhada também)");
    float a[KMO_SIZE], b[KMO_SIZE];
    render_motion_decompose(mat4_identity(), a);
    render_motion_decompose(mat4_rot_z(TL_PI * 0.5f), b);
    KQuat qa = { a[KMO_ROT], a[KMO_ROT + 1], a[KMO_ROT + 2], a[KMO_ROT + 3] }, qb = { b[KMO_ROT], b[KMO_ROT + 1], b[KMO_ROT + 2], b[KMO_ROT + 3] };
    KQuat qm = kquat_slerp(qa, qb, 0.5f);
    MbXform xm = mb_xform_from(qm, v3_zero(), v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1));
    CHECK(mb_close_mat(xm, mat4_rot_z(TL_PI * 0.25f), 1e-5f), "slerp no meio de 0 e 90 graus = 45 graus (o raio não encolhe)");
    // The shutter: flat needs no table; a ramp (openness = x) samples t = sqrt(u); Blender's Linear preset is symmetric
    float curve[MB_CURVE_POINTS], table[SHUTTER_TABLE_SIZE];
    for (int i = 0; i < MB_CURVE_POINTS; i++) curve[i] = 1.0f;
    CHECK(!render_motion_shutter_table(curve, table), "obturador plano: sem tabela");
    for (int i = 0; i < MB_CURVE_POINTS; i++) curve[i] = (float)i / (MB_CURVE_POINTS - 1);
    bool ramp = render_motion_shutter_table(curve, table);
    float worst = 0.0f;
    for (int i = 0; i < SHUTTER_TABLE_SIZE; i++) {
        float u = (float)i / (SHUTTER_TABLE_SIZE - 1);
        worst = fmaxf(worst, fabsf(table[i] - sqrtf(u)));
    }
    CHECK(ramp && worst < 3e-3f, "obturador em rampa: t = raiz(u) (erro %.4f)", worst);
    for (int i = 0; i < MB_CURVE_POINTS; i++) curve[i] = 1.0f - fabsf(2.0f * (float)i / (MB_CURVE_POINTS - 1) - 1.0f);
    render_motion_shutter_table(curve, table);
    CHECK(fabsf(table[SHUTTER_TABLE_SIZE / 2] - 0.5f) < 3e-3f && table[0] == 0.0f && fabsf(table[SHUTTER_TABLE_SIZE - 1] - 1.0f) < 1e-6f,
          "obturador triangular: simétrico, 0 a 1");
}

// A square plane (0.5 m) of emission moving along X at 1 m per frame: x = frame - 2.
static int mb_square_scene(Scene* s) {
    empty_scene(s);
    s->render.motion_blur = true;
    s->render.mb_shutter = 1.0f;
    int pl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[pl].scale = v3(0.25f, 0.25f, 1); // the default plane is 2 m
    object_set_material(&s->objects[pl], mb_emissive(s, 1.0f));
    mb_key(s, pl, CH_LOC_X, 1.0f, -1.0f);
    mb_key(s, pl, CH_LOC_X, 3.0f, 1.0f);
    s->frame_current = 2;
    anim_evaluate_scene(s, 2.0f);
    scene_evaluate(s, -1);
    return pl;
}

static void test_motion_capture(void) {
    printf("motion blur: captura do movimento nos subquadros, a cena volta como estava\n");
    static Scene s;
    int pl = mb_square_scene(&s);
    int cam = scene_add_camera(&s, v3(0, -5, 0), v3(TL_PI * 0.5f, 0, 0));
    mb_key(&s, cam, CH_LOC_Z, 1.0f, 0.0f);
    mb_key(&s, cam, CH_LOC_Z, 3.0f, 2.0f);
    anim_evaluate_scene(&s, 2.0f);
    scene_evaluate(&s, -1);
    s.objects[pl].scale = v3(0.3f, 0.3f, 1); // not keyed: stays after the capture
    scene_update_world(&s);
    s.render.mb_shutter = 0.5f;
    const Mesh* rm[64] = { 0 };
    for (int i = 0; i < s.object_count; i++) rm[i] = object_has_mesh(&s.objects[i]) ? object_eval_mesh(&s, &s.objects[i]) : NULL;
    RenderMotion mo;
    CHECK(render_motion_capture(&s, rm, true, cam, 64, 64, &mo), "captura");
    CHECK(mo.steps == 3 && mo.blur && fabsf(mo.frames[0] - 1.75f) < 1e-6f && fabsf(mo.frames[2] - 2.25f) < 1e-6f,
          "3 posições em 1,75 / 2 / 2,25 (obturador 0,5 no centro)");
    CHECK((mo.kind[pl] & MOT_XFORM) && !(mo.kind[pl] & MOT_DEFORM), "o quadrado se move (transformação)");
    float x0 = mo.m[(size_t)pl * 3].m[12], x2 = mo.m[(size_t)pl * 3 + 2].m[12];
    CHECK(fabsf(x0 + 0.25f) < 1e-5f && fabsf(x2 - 0.25f) < 1e-5f, "x nas pontas do obturador %.3f / %.3f", x0, x2);
    CHECK(mo.cam_moves && fabsf(mo.cam[0].pos.z - 0.75f) < 1e-5f && fabsf(mo.cam[2].pos.z - 1.25f) < 1e-5f, "a câmera se move");
    CHECK(fabsf(s.objects[pl].loc.x) < 1e-6f && fabsf(s.objects[pl].scale.x - 0.3f) < 1e-7f,
          "a cena volta: x %.3f, a escala sem key (%.2f) fica", s.objects[pl].loc.x, s.objects[pl].scale.x);
    render_motion_free(&mo);
    s.render.mb_position = MB_POSITION_START;
    s.render.mb_steps = 2;
    render_motion_capture(&s, rm, true, cam, 64, 64, &mo);
    CHECK(mo.steps == 5 && fabsf(mo.frames[0] - 2.0f) < 1e-6f && fabsf(mo.frames[4] - 2.5f) < 1e-6f, "início, 2 passos: 5 posições de 2 a 2,5");
    render_motion_free(&mo);
    s.render.mb_position = MB_POSITION_END;
    render_motion_capture(&s, rm, true, cam, 64, 64, &mo);
    CHECK(fabsf(mo.frames[0] - 1.5f) < 1e-6f && fabsf(mo.frames[4] - 2.0f) < 1e-6f, "fim: de 1,5 a 2");
    render_motion_free(&mo);
    s.render.motion_blur = false;
    s.render.pass_vector = true;
    render_motion_capture(&s, rm, true, cam, 64, 64, &mo);
    CHECK(mo.steps == 3 && !mo.blur && fabsf(mo.frames[0] - 1.0f) < 1e-6f && fabsf(mo.frames[2] - 3.0f) < 1e-6f && mo.interval == 2.0f,
          "só o passe Vector: o quadro anterior e o seguinte");
    render_motion_free(&mo);
    s.render.pass_vector = false;
    render_motion_capture(&s, rm, true, cam, 64, 64, &mo);
    CHECK(mo.steps == 0, "sem motion blur nem passe Vector: nada capturado");
    render_motion_free(&mo);
    scene_clear(&s);

    // Deformation: a column bent by an animated bone; the positions at each step are the scene's at that sub-frame
    scene_init_empty(&s);
    int col = add_column(&s, 8);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 2);
    int b1 = armature_add_bone(a, "Upper", v3(0, 0, 2), v3(0, 0, 4));
    armature_set_bone_parent(a, b1, 0, true);
    armature_update(a);
    s.active = arm;
    Mesh* m = &s.meshes[s.objects[col].mesh];
    scene_set_parent(&s, col, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[col].deform_modifier = true;
    s.objects[col].deform_armature = arm;
    armature_create_weights(a, object_matrix(&s.objects[arm]), m, WEIGHTS_AUTO);
    Bone* bu = &a->bones[b1];
    quat_identity(bu->quat);
    anim_key_bone(&s, arm, b1, 1.0f, KEY_ROT, 0, 0);
    float q[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(bu->quat, q, sizeof q);
    anim_key_bone(&s, arm, b1, 11.0f, KEY_ROT, 0, 0);
    s.frame_current = 6;
    anim_evaluate_scene(&s, 6.0f);
    scene_evaluate(&s, -1);
    s.render.motion_blur = true;
    for (int i = 0; i < s.object_count; i++) rm[i] = object_has_mesh(&s.objects[i]) ? object_eval_mesh(&s, &s.objects[i]) : NULL;
    uint32_t top = 8 * 4;
    vec3 before = rm[col]->co[top];
    CHECK(render_motion_capture(&s, rm, true, -1, 64, 64, &mo) && (mo.kind[col] & MOT_DEFORM), "a coluna se deforma");
    vec3 cap0 = mo.co[col] ? mo.co[col][top] : v3(0, 0, 0);
    CHECK(fabsf(object_eval_mesh(&s, &s.objects[col])->co[top].y - before.y) < 1e-6f, "a malha deformada fica como estava");
    render_motion_free(&mo);
    anim_evaluate_scene(&s, 5.75f); // the scene itself at the first sub-frame
    scene_evaluate(&s, -1);
    vec3 ref = object_eval_mesh(&s, &s.objects[col])->co[top];
    CHECK(fabsf(cap0.x - ref.x) < 1e-5f && fabsf(cap0.y - ref.y) < 1e-5f && fabsf(cap0.z - ref.z) < 1e-5f,
          "o topo no subquadro 5,75 = o da cena avaliada nele (%.4f, %.4f, %.4f / %.4f, %.4f, %.4f)", cap0.x, cap0.y, cap0.z,
          ref.x, ref.y, ref.z);
    scene_clear(&s);
}

#define MB_RES 64

// Row profile of a render (mean over rows y0..y1, first channel).
static void mb_profile(const float* img, int y0, int y1, float* out) {
    for (int x = 0; x < MB_RES; x++) {
        double sum = 0.0;
        for (int y = y0; y < y1; y++) sum += img[((size_t)y * MB_RES + x) * 3];
        out[x] = (float)(sum / (y1 - y0));
    }
}

// The streak of a 0.5 m square moving 1 m in the shutter, seen 16 px per m: the box (8 px) convolved with the motion
// (16 px): 0.5 in the middle, ramps to 0 at 0.75 m from the center.
static float mb_streak(float xm) {
    float a = fabsf(xm);
    if (a <= 0.25f) return 0.5f;
    if (a >= 0.75f) return 0.0f;
    return 0.5f * (0.75f - a) / 0.5f;
}

static void test_motion_render(void) {
    printf("motion blur: render (rastro, energia, rotação, deformação, câmera, rolling shutter, curva; CPU x GPU)\n");
    static Scene s;
    int pl = mb_square_scene(&s);
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.0f, MB_RES, MB_RES); // 16 px per m
    float* still_c = NULL;
    {
        s.render.motion_blur = false;
        still_c = cpu_image(&s, &cam, 64);
        s.render.motion_blur = true;
    }
    float* a = cpu_image(&s, &cam, 256);
    float* b = gpu_image(&s, &cam, 256, NULL);
    const float* imgs[2] = { a, b };
    for (int k = 0; k < 2; k++) {
        if (!imgs[k]) continue;
        float prof[MB_RES];
        mb_profile(imgs[k], 28, 36, prof);
        float worst = 0.0f;
        for (int x = 0; x < MB_RES; x++) {
            float xm = ((float)x + 0.5f) / 16.0f - 2.0f;
            float e = mb_streak(xm);
            if (fabsf(fabsf(xm) - 0.75f) < 0.07f || fabsf(fabsf(xm) - 0.25f) < 0.07f) continue; // pixels across a corner
            worst = fmaxf(worst, fabsf(prof[x] - e));
        }
        CHECK(worst < 0.04f, "%s: o rastro segue o analítico (0,5 no meio, rampas de 16 px; pior %.3f)", k ? "GPU" : "CPU", worst);
        if (still_c) {
            float ms = image_mean(still_c, MB_RES, MB_RES), mm = image_mean(imgs[k], MB_RES, MB_RES);
            CHECK(fabsf(mm - ms) < 0.02f * ms, "%s: a energia se mantém (%.5f, parado %.5f)", k ? "GPU" : "CPU", mm, ms);
        }
    }
    if (a && b) {
        float ma = image_mean(a, MB_RES, MB_RES), mbm = image_mean(b, MB_RES, MB_RES);
        CHECK(fabsf(ma - mbm) < 0.01f * ma, "CPU x GPU: %.5f / %.5f", ma, mbm);
    }
    free(a);
    free(b);

    // A triangular shutter (Blender's Linear preset) opens slowly: the ends of the streak are dimmer than with a flat one
    for (int i = 0; i < MB_CURVE_POINTS; i++) s.render.mb_curve[i] = 1.0f - fabsf(2.0f * (float)i / (MB_CURVE_POINTS - 1) - 1.0f);
    float* c = cpu_image(&s, &cam, 256);
    if (c) {
        float prof[MB_RES];
        mb_profile(c, 28, 36, prof);
        float edge = prof[(int)((0.6f + 2.0f) * 16.0f)], mid = prof[32];
        CHECK(edge < 0.6f * mb_streak(0.6f + 1.0f / 32.0f) && mid > 0.45f, "obturador triangular: pontas mais escuras (%.3f), meio %.3f",
              edge, mid);
        if (still_c) CHECK(fabsf(image_mean(c, MB_RES, MB_RES) - image_mean(still_c, MB_RES, MB_RES)) < 0.02f * image_mean(still_c, MB_RES, MB_RES),
                           "a curva não muda a energia");
        free(c);
    }
    for (int i = 0; i < MB_CURVE_POINTS; i++) s.render.mb_curve[i] = 1.0f;

    // Rolling shutter (duration 0: each row is read at its own time, top first): the square leans, its rows shifted along
    // the motion
    s.render.mb_rolling = MB_ROLLING_TOP;
    s.render.mb_rolling_duration = 0.0f;
    c = cpu_image(&s, &cam, 64);
    if (c) {
        float top[MB_RES], bot[MB_RES];
        mb_profile(c, 28, 29, top); // the square's first and last rows (y 28..35)
        mb_profile(c, 35, 36, bot);
        double ct = 0, cb = 0, wt = 0, wb = 0;
        for (int x = 0; x < MB_RES; x++) {
            ct += top[x] * x;
            wt += top[x];
            cb += bot[x] * x;
            wb += bot[x];
        }
        float shift = wt > 0 && wb > 0 ? (float)(cb / wb - ct / wt) : 0.0f;
        // rows 28.5 and 35.5 of 64 are read 7 / 64 of the shutter apart: the bottom one 1.75 px further along
        CHECK(fabsf(shift - 7.0f / 64.0f * 16.0f) < 0.4f, "rolling shutter: a linha de baixo %.2f px adiante (esperado 1,75)", shift);
        free(c);
    }
    s.render.mb_rolling = MB_ROLLING_NONE;

    // The footage's rolling shutter without Motion Blur (R5): the read-out takes half a frame (8 px of the square's
    // motion), each sensor line sees the square where it was when the line was read, and nothing is blurred.
    s.render.motion_blur = false;
    s.render.rolling_readout = 0.5f;
    for (int dev = 0; dev < 2; dev++) {
        const char* dn = dev ? "GPU" : "CPU";
        float width[4] = { 0, 0, 0, 0 }, lean = 0.0f, peak = 0.0f;
        bool have = true;
        for (int ax = 0; ax < 4 && have; ax++) {
            s.render.rolling_axis = ax;
            c = dev ? gpu_image(&s, &cam, 64, NULL) : cpu_image(&s, &cam, 64);
            if (!c) {
                have = false;
                break;
            }
            float mid[MB_RES], top[MB_RES], bot[MB_RES];
            mb_profile(c, 30, 34, mid);
            double area = 0.0;
            float mx = 0.0f;
            for (int x = 0; x < MB_RES; x++) {
                area += mid[x];
                if (mid[x] > mx) mx = mid[x];
            }
            width[ax] = mx > 0.0f ? (float)(area / mx) : 0.0f; // how wide the square is on its middle rows
            if (ax == ROLL_ROWS_TOP) {
                peak = mx;
                mb_profile(c, 28, 29, top);
                mb_profile(c, 35, 36, bot);
                double ct = 0, cb = 0, wt = 0, wb = 0;
                for (int x = 0; x < MB_RES; x++) ct += top[x] * x, wt += top[x], cb += bot[x] * x, wb += bot[x];
                lean = wt > 0 && wb > 0 ? (float)(cb / wb - ct / wt) : 0.0f;
            }
            free(c);
        }
        if (!have) continue;
        // rows read top first: rows 28.5 and 35.5 are 7 / 64 of the read-out apart: 7 / 64 x 0.5 frame x 16 px = 0.875 px;
        // the square keeps its 8 px and its full brightness (no blur)
        CHECK(fabsf(lean - 0.875f) < 0.3f && fabsf(width[ROLL_ROWS_TOP] - 8.0f) < 0.6f && peak > 0.9f,
              "rolling shutter do clipe (%s), linhas: a de baixo %.2f px adiante (esperado 0,875), largura %.2f px, pico %.2f", dn, lean,
              width[ROLL_ROWS_TOP], peak);
        // columns: the square moves along the reading: read from the left it is caught for longer (8 / (1 - 8/64) = 9.14 px),
        // from the right for less (8 / (1 + 8/64) = 7.11 px)
        CHECK(fabsf(width[ROLL_COLS_LEFT] - 9.14f) < 0.6f && fabsf(width[ROLL_COLS_RIGHT] - 7.11f) < 0.6f,
              "rolling shutter do clipe (%s), colunas: largura %.2f px lendo da esquerda (9,14) e %.2f px da direita (7,11)", dn,
              width[ROLL_COLS_LEFT], width[ROLL_COLS_RIGHT]);
    }
    s.render.rolling_readout = 0.0f;
    s.render.rolling_axis = 0;
    s.render.motion_blur = true;

    // Rotation: a quarter turn in the shutter keeps the corners on their circle (a transform interpolation, not a chord)
    scene_clear(&s);
    empty_scene(&s);
    s.render.motion_blur = true;
    pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(0.5f, 0.5f, 1); // 1 m square: corners at 0.707 m
    object_set_material(&s.objects[pl], mb_emissive(&s, 1.0f));
    s.frame_current = 2;
    mb_key(&s, pl, CH_ROT_Z, 1.0f, 0.0f);
    mb_key(&s, pl, CH_ROT_Z, 3.0f, TL_PI);
    anim_evaluate_scene(&s, 2.0f);
    scene_evaluate(&s, -1);
    s.render.mb_shutter = 0.5f; // 45 degrees
    float* r0 = cpu_image(&s, &cam, 256);
    float* r1 = gpu_image(&s, &cam, 256, NULL);
    const float* rimgs[2] = { r0, r1 };
    for (int k = 0; k < 2; k++) {
        if (!rimgs[k]) continue;
        int ring = 0, lit = 0;
        for (int y = 0; y < MB_RES; y++)
            for (int x = 0; x < MB_RES; x++) {
                float px = ((float)x + 0.5f) / 16.0f - 2.0f, py = 2.0f - ((float)y + 0.5f) / 16.0f;
                float r = sqrtf(px * px + py * py);
                if (r < 0.66f || r > 0.69f) continue;
                ring++;
                lit += rimgs[k][((size_t)y * MB_RES + x) * 3] > 0.02f;
            }
        // corners sweep 45 of the ring's 90 degrees between them: about half of it lit (a chord would leave none at 0.66)
        CHECK(ring > 0 && lit * 10 > ring * 3, "%s: os cantos varrem o círculo (%d de %d pixels perto de 0,68 m)", k ? "GPU" : "CPU", lit, ring);
        if (still_c) CHECK(fabsf(image_mean(rimgs[k], MB_RES, MB_RES) - 4.0f * image_mean(still_c, MB_RES, MB_RES)) <
                               0.03f * 4.0f * image_mean(still_c, MB_RES, MB_RES),
                           "%s: girar mantém a energia (quadrado de 1 m = 4x o de 0,5 m)", k ? "GPU" : "CPU");
    }
    if (r0 && r1)
        CHECK(fabsf(image_mean(r0, MB_RES, MB_RES) - image_mean(r1, MB_RES, MB_RES)) < 0.01f * image_mean(r0, MB_RES, MB_RES),
              "rotação: CPU x GPU");
    free(r0);
    free(r1);
    free(still_c);
    scene_clear(&s);

    // Deformation: an emissive column bent by its bone during the shutter, seen from the side
    empty_scene(&s);
    s.render.motion_blur = true;
    s.render.mb_shutter = 1.0f;
    int col = add_column(&s, 16);
    object_set_material(&s.objects[col], mb_emissive(&s, 1.0f));
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* am = object_armature(&s, &s.objects[arm]);
    am->bones[0].tail = v3(0, 0, 2);
    int b1 = armature_add_bone(am, "Upper", v3(0, 0, 2), v3(0, 0, 4));
    armature_set_bone_parent(am, b1, 0, true);
    armature_update(am);
    s.active = arm;
    scene_set_parent(&s, col, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[col].deform_modifier = true;
    s.objects[col].deform_armature = arm;
    armature_create_weights(am, object_matrix(&s.objects[arm]), &s.meshes[s.objects[col].mesh], WEIGHTS_AUTO);
    quat_identity(am->bones[b1].quat);
    anim_key_bone(&s, arm, b1, 1.0f, KEY_ROT, 0, 0);
    float q[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(am->bones[b1].quat, q, sizeof q);
    anim_key_bone(&s, arm, b1, 3.0f, KEY_ROT, 0, 0);
    s.frame_current = 2;
    anim_evaluate_scene(&s, 2.0f);
    scene_evaluate(&s, -1);
    RenderCamera side;
    memset(&side, 0, sizeof side);
    side.pos = v3(6, 0, 2.5f);
    side.fwd = v3(-1, 0, 0);
    side.right = v3(0, -1, 0);
    side.up = v3(0, 0, 1);
    side.half_w = side.half_h = 3.0f;
    side.ortho = true;
    side.width = side.height = MB_RES;
    s.render.motion_blur = false;
    float* still = cpu_image(&s, &side, 64);
    s.render.motion_blur = true;
    float* d0 = cpu_image(&s, &side, 128);
    float* d1 = gpu_image(&s, &side, 128, NULL);
    if (still && d0) {
        double diff = 0.0;
        for (int i = 0; i < MB_RES * MB_RES * 3; i++) diff += fabsf(still[i] - d0[i]);
        CHECK(diff > 20.0, "deformação: o topo da coluna se borra (diferença %.1f)", diff);
    }
    if (d0 && d1)
        CHECK(fabsf(image_mean(d0, MB_RES, MB_RES) - image_mean(d1, MB_RES, MB_RES)) < 0.015f * image_mean(d0, MB_RES, MB_RES),
              "deformação: CPU %.5f x GPU %.5f", image_mean(d0, MB_RES, MB_RES), image_mean(d1, MB_RES, MB_RES));
    free(still);
    free(d0);
    free(d1);
    scene_clear(&s);
}

// The Vector pass: the square moving 1 m per frame, 16 px per m: (-16, 0, 16, 0) on it, with and without motion blur.
static void test_motion_vectors(void) {
    printf("passe Vector: o movimento em pixels por quadro (com e sem motion blur, CPU e GPU)\n");
    static Scene s;
    mb_square_scene(&s);
    RenderCamera cam = cam_down(v3(0, 0, 5), 2.0f, MB_RES, MB_RES);
    for (int pass = 0; pass < 2; pass++) {
        s.render.motion_blur = pass == 1;
        s.render.pass_vector = true;
        char err[256] = "";
        RenderJob* job = render_start_ex(&s, &cam, 16, 0, err, sizeof err);
        float* vec = malloc(sizeof(float) * 4 * MB_RES * MB_RES);
        if (job && vec) {
            RenderStatus st;
            wait_render(job, &st);
            render_read_vectors(job, vec);
            const float* v = vec + ((size_t)32 * MB_RES + 32) * 4;
            // with motion blur the pass is empty, as Cycles' (the pixels see the object only part of the time)
            float e = pass ? 0.0f : 16.0f;
            CHECK(fabsf(v[0] + e) < 0.05f && fabsf(v[1]) < 0.05f && fabsf(v[2] - e) < 0.05f && fabsf(v[3]) < 0.05f,
                  "CPU %s: (%.2f, %.2f, %.2f, %.2f) no quadrado", pass ? "com motion blur" : "sem motion blur", v[0], v[1], v[2], v[3]);
            const float* bg = vec + ((size_t)4 * MB_RES + 4) * 4;
            CHECK(bg[0] == 0.0f && bg[2] == 0.0f, "fundo parado: 0");
        }
        render_free(job);
        if (g_gpu_ok && vec) {
            GpuRenderJob* gj = gpu_render_start_ex(&g_gpu, &s, &cam, 16, err, sizeof err);
            if (gj) {
                gpu_render_wait(gj);
                gpu_render_read_vectors(gj, vec);
                const float* v = vec + ((size_t)32 * MB_RES + 32) * 4;
                float e = pass ? 0.0f : 16.0f;
                CHECK(fabsf(v[0] + e) < 0.05f && fabsf(v[2] - e) < 0.05f, "GPU %s: (%.2f, %.2f, %.2f, %.2f)",
                      pass ? "com motion blur" : "sem motion blur", v[0], v[1], v[2], v[3]);
                gpu_render_free(gj);
            }
        }
        free(vec);
    }
    // The Vector pass alone does not change the image: the triangles stay where they are at the frame
    s.render.motion_blur = false;
    s.render.pass_vector = false;
    float* plain = cpu_image(&s, &cam, 8);
    s.render.pass_vector = true;
    float* with = cpu_image(&s, &cam, 8);
    if (plain && with) CHECK(memcmp(plain, with, sizeof(float) * 3 * MB_RES * MB_RES) == 0, "só o passe Vector: a imagem igual bit a bit");
    free(plain);
    free(with);
    scene_clear(&s);
}

static void test_motion_file(void) {
    printf("motion blur: .tlend v53\n");
    static Scene s, t;
    scene_init_empty(&s);
    RenderSettings* r = &s.render;
    r->motion_blur = true;
    r->mb_shutter = 0.75f;
    r->mb_position = MB_POSITION_END;
    r->mb_steps = 2;
    r->mb_rolling = MB_ROLLING_TOP;
    r->mb_rolling_duration = 0.25f;
    r->pass_vector = true;
    for (int i = 0; i < MB_CURVE_POINTS; i++) r->mb_curve[i] = (float)i / 16.0f;
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, "mblur_v53.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&t, &v, "mblur_v53.tlend", err, sizeof err), "abrir: %s", err);
    const RenderSettings* q = &t.render;
    bool curve = true;
    for (int i = 0; i < MB_CURVE_POINTS; i++) curve = curve && fabsf(q->mb_curve[i] - (float)i / 16.0f) < 1e-7f;
    CHECK(q->motion_blur && q->mb_shutter == 0.75f && q->mb_position == MB_POSITION_END && q->mb_steps == 2 &&
              q->mb_rolling == MB_ROLLING_TOP && q->mb_rolling_duration == 0.25f && q->pass_vector && curve,
          "ida e volta de todos os ajustes");
    scene_clear(&t);
    scene_clear(&s);
    tl_remove_file("mblur_v53.tlend");
}

// The scene of tools/cycles_mblur.py through the scene's camera (96 x 64).
static void mb_cycles_scene(Scene* s) {
    empty_scene(s);
    s->render.res_x = 96;
    s->render.res_y = 64;
    s->render.res_percent = 100;
    scene_add_camera(s, v3(0, -6, 0), v3(TL_PI * 0.5f, 0, 0)); // 50 mm
    int mv = scene_add_primitive(s, PRIM_PLANE, v3(-1, 0, 0.7f));
    s->objects[mv].rot = v3(TL_PI * 0.5f, 0, 0);
    s->objects[mv].scale = v3(0.25f, 0.25f, 1);
    object_set_material(&s->objects[mv], mb_emissive(s, 1.0f));
    mb_key(s, mv, CH_LOC_X, 1.0f, -1.0f);
    mb_key(s, mv, CH_LOC_X, 3.0f, 1.0f);
    int sp = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -0.6f));
    s->objects[sp].rot = v3(TL_PI * 0.5f, 0, 0);
    s->objects[sp].scale = v3(0.5f, 0.5f, 1);
    object_set_material(&s->objects[sp], mb_emissive(s, 1.0f));
    mb_key(s, sp, CH_ROT_Y, 1.0f, 0.0f);
    mb_key(s, sp, CH_ROT_Y, 3.0f, TL_PI);
    s->frame_current = 2;
    anim_evaluate_scene(s, 2.0f);
    scene_evaluate(s, -1);
}

static float* mb_scene_image(Scene* s, int spp, bool gpu) {
    char err[256] = "";
    int w = s->render.res_x, h = s->render.res_y;
    float* img = malloc(sizeof(float) * 3 * (size_t)w * h);
    if (!gpu) {
        RenderJob* job = render_start_ex(s, NULL, spp, 0, err, sizeof err);
        CHECK(job != NULL, "render CPU: %s", err);
        if (!job) return free(img), NULL;
        RenderStatus st;
        wait_render(job, &st);
        render_read(job, img, NULL, NULL);
        render_free(job);
        return img;
    }
    if (!g_gpu_ok) return free(img), NULL;
    GpuRenderJob* job = gpu_render_start_ex(&g_gpu, s, NULL, spp, err, sizeof err);
    CHECK(job != NULL, "render GPU: %s", err);
    if (!job) return free(img), NULL;
    gpu_render_wait(job);
    gpu_render_read(job, img, NULL, NULL);
    gpu_render_free(job);
    return img;
}

static void test_motion_cycles(void) {
    printf("motion blur: contra o Cycles 5.1 (quadrado andando, quadrado girando; obturador, rolling shutter, curva)\n");
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/mblur/cycles_mblur.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(path);
    CHECK(j && (int)jnum(jget(j, "w"), 0) == 96 && jlen(jget(j, "configs")) == 3, "referência do Cycles %s", path);
    if (!j) return;
    static Scene s;
    mb_cycles_scene(&s);
    int n = 96 * 64;
    for (int c = 0; c < jlen(jget(j, "configs")); c++) {
        const JV* cfg = jat(jget(j, "configs"), c);
        const JV* lum = jget(cfg, "lum");
        if (jlen(lum) != n) continue;
        RenderSettings* r = &s.render;
        r->motion_blur = c > 0;
        r->mb_shutter = c == 2 ? 1.0f : 0.5f;
        r->mb_position = c == 2 ? MB_POSITION_START : MB_POSITION_CENTER;
        r->mb_rolling = c == 2 ? MB_ROLLING_TOP : MB_ROLLING_NONE;
        r->mb_rolling_duration = 0.3f;
        for (int i = 0; i < MB_CURVE_POINTS; i++) r->mb_curve[i] = (float)jnum(jat(jget(cfg, "curve"), i), 1.0);
        double total = 0.0;
        for (int i = 0; i < n; i++) total += jnum(jat(lum, i), 0.0);
        for (int dev = 0; dev < 2; dev++) {
            float* img = mb_scene_image(&s, 256, dev == 1);
            if (!img) continue;
            double diff = 0.0, sum = 0.0;
            for (int i = 0; i < n; i++) {
                double l = 0.2126 * img[i * 3] + 0.7152 * img[i * 3 + 1] + 0.0722 * img[i * 3 + 2];
                sum += l;
                diff += fabs(l - jnum(jat(lum, i), 0.0));
            }
            printf("  %s %s: energia %.2f (Cycles %.2f), diferença média %.2f%%\n", dev ? "GPU" : "CPU",
                   jstr(jget(cfg, "name")), sum, total, 100.0 * diff / total);
            CHECK(fabs(sum - total) < 0.01 * total, "%s %s: energia dentro de 1%% do Cycles", dev ? "GPU" : "CPU", jstr(jget(cfg, "name")));
            CHECK(diff < 0.05 * total, "%s %s: imagem dentro de 5%% do Cycles (%.2f%%)", dev ? "GPU" : "CPU", jstr(jget(cfg, "name")),
                  100.0 * diff / total);
            free(img);
        }
    }
    j_free(j);
    scene_clear(&s);
}

// The settings of a file against what Blender's RNA showed (tools/mblur_blend_ref.py: tests/data/mblur/mblur_vNNN.txt)
static bool mb_settings_match(const RenderSettings* r, const char* txt_path, const char* tag) {
    FILE* f = fopen(txt_path, "r");
    CHECK(f != NULL, "%s: %s", tag, txt_path);
    if (!f) return false;
    static const char* const POS[3] = { "START", "CENTER", "END" };
    char line[512];
    bool all = true;
    while (fgets(line, sizeof line, f)) {
        char key[32], word[32];
        float a;
        int i;
        if (sscanf(line, "%31s", key) != 1) continue;
        bool ok = true;
        if (strcmp(key, "use_motion_blur") == 0 && sscanf(line, "%*s %d", &i) == 1) ok = r->motion_blur == (i != 0);
        else if (strcmp(key, "shutter") == 0 && sscanf(line, "%*s %f", &a) == 1) ok = fabsf(r->mb_shutter - a) < 1e-4f;
        else if (strcmp(key, "position") == 0 && sscanf(line, "%*s %31s", word) == 1)
            ok = strcmp(POS[r->mb_position == MB_POSITION_START ? 0 : r->mb_position == MB_POSITION_END ? 2 : 1], word) == 0;
        else if (strcmp(key, "steps") == 0 && sscanf(line, "%*s %d", &i) == 1) ok = r->mb_steps == i;
        else if (strcmp(key, "pass_vector") == 0 && sscanf(line, "%*s %d", &i) == 1) ok = r->pass_vector == (i != 0);
        else if (strcmp(key, "rolling") == 0 && sscanf(line, "%*s %31s %f", word, &a) == 2)
            ok = (r->mb_rolling == MB_ROLLING_TOP) == (strcmp(word, "TOP") == 0) && fabsf(r->mb_rolling_duration - a) < 1e-4f;
        else if (strcmp(key, "curve") == 0) {
            const char* p = line + 5;
            for (int k = 0; k < MB_CURVE_POINTS; k++) {
                char* end;
                float y = strtof(p, &end);
                if (end == p) break;
                p = end;
                if (fabsf(r->mb_curve[k] - y) > 0.03f) ok = false;
            }
            if (!ok) {
                printf("    lido:");
                for (int k = 0; k < MB_CURVE_POINTS; k++) printf(" %.3f", r->mb_curve[k]);
                printf("\n");
            }
        }
        CHECK(ok, "%s: %s", tag, strtok(line, "\r\n"));
        all = all && ok;
    }
    fclose(f);
    return all;
}

// .blend: the files of Blender 4.0 and 5.1 (every setting changed: tools/mblur_blend_ref.py), then exported to every
// version and read back (tools/mblur_blend_ref.py -- check confirms them in Blender: TLENDER_MBLUR_KEEP=1 keeps them)
static void test_motion_blend(void) {
    printf("motion blur: .blend do Blender 4.0 e 5.1, exportar para as 6 versões e ler de volta\n");
    static const char* const tags[2] = { "v400", "v510" };
    char err[256];
    for (int k = 0; k < 2; k++) {
        char bp[512], tp[512];
        snprintf(bp, sizeof bp, "%s/tests/data/mblur/mblur_%s.blend", TLENDER_SOURCE_DIR, tags[k]);
        snprintf(tp, sizeof tp, "%s/tests/data/mblur/mblur_%s.txt", TLENDER_SOURCE_DIR, tags[k]);
        static Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        bool ok = blend_import_file(&s, bp, &opt, &imp, err, sizeof err);
        CHECK(ok, "%s: importar: %s", tags[k], err);
        if (!ok) continue;
        mb_settings_match(&imp.render, tp, tags[k]);
        s.render = imp.render;
        blend_import_free(&imp);
        static const int targets[] = { 400, 402, 405, 500, 501, 503 };
        for (int tv = 0; k == 1 && tv < 6; tv++) {
            BlendExportOptions eo;
            blend_export_options_default(&eo);
            eo.target_version = targets[tv];
            BlendExportReport rep;
            char xp[64], tag[32];
            snprintf(xp, sizeof xp, "tlender_test_mblur_%d.blend", targets[tv]);
            snprintf(tag, sizeof tag, "exportado %d", targets[tv]);
            bool ex = blend_export_file(&s, xp, &eo, &rep, err, sizeof err);
            CHECK(ex, "%s: %s", tag, err);
            static Scene r;
            scene_init_empty(&r);
            BlendImport ri;
            if (ex && blend_import_file(&r, xp, &opt, &ri, err, sizeof err)) {
                mb_settings_match(&ri.render, tp, tag);
                blend_import_free(&ri);
            } else {
                CHECK(false, "%s: ler de volta: %s", tag, err);
            }
            scene_clear(&r);
            if (!getenv("TLENDER_MBLUR_KEEP")) remove(xp);
        }
        scene_clear(&s);
    }
}

// `tlender_tests bench-mblur [cpu]`: the heavy scene (1.59 M triangles, 1080p) with a quarter of the spheres moving
// (1.3 m and a quarter turn per frame): GPU 256 spp without motion blur, with it (3 and 7 positions) and, with "cpu", CPU
// 16 spp without and with it. The time includes the scene's conversion (the capture of the motion: sub-frames).
static int bench_mblur(bool with_cpu) {
    static Scene s;
    build_heavy_scene(&s);
    int moving = 0, every = getenv("TLENDER_MB_EVERY") ? atoi(getenv("TLENDER_MB_EVERY")) : 4; // 1 in every N spheres moves
    if (every < 1) every = 4;
    for (int o = 0; o < s.object_count; o++) {
        if (s.objects[o].type != OBJ_MESH || o % every != 1) continue;
        vec3 p = s.objects[o].loc;
        float amp = getenv("TLENDER_MB_AMP") ? (float)atof(getenv("TLENDER_MB_AMP")) : 1.3f; // measurements
        mb_key(&s, o, CH_LOC_X, 1.0f, p.x - amp);
        mb_key(&s, o, CH_LOC_X, 3.0f, p.x + amp);
        if (!getenv("TLENDER_MB_NOROT")) {
            mb_key(&s, o, CH_ROT_Z, 1.0f, 0.0f);
            mb_key(&s, o, CH_ROT_Z, 3.0f, TL_PI);
        }
        moving++;
    }
    s.frame_current = 2;
    anim_evaluate_scene(&s, 2.0f);
    SceneStats st0 = scene_stats(&s);
    printf("cena: %d objetos (%d se movendo), %u triângulos\n", st0.objects, moving, st0.tris);
    char err[256] = "";
    GpuDevice dev;
    if (!gpu_device_create_headless(&dev, err, sizeof err)) {
        printf("sem GPU: %s\n", err);
        return 1;
    }
    gpu_device_set_pipeline_cache(&dev, "tlender_tests_pipelines.bin");
    struct { bool on; int steps; const char* name; } cfg[3] = { { false, 1, "sem motion blur" },
                                                              { true, 1, "motion blur, 3 posições" },
                                                              { true, 3, "motion blur, 7 posições" } };
    s.render.samples = 256;
    for (int k = 0; k < 3; k++) {
        s.render.motion_blur = cfg[k].on;
        s.render.mb_steps = cfg[k].steps;
        for (int run = 1; run <= 2; run++) {
            double t0 = tl_time_seconds();
            GpuRenderJob* job = gpu_render_start(&dev, &s, err, sizeof err);
            if (!job) {
                printf("erro: %s\n", err);
                return 1;
            }
            double tb = tl_time_seconds() - t0;
            gpu_render_wait(job);
            RenderStatus st;
            gpu_render_get_status(job, &st);
            printf("BENCH GPU 256 spp, %-24s run %d: %.2f s (montagem %.2f s)\n", cfg[k].name, run, st.elapsed, tb);
            gpu_render_free(job);
        }
    }
    for (int k = 0; with_cpu && k < 2; k++) {
        s.render.motion_blur = cfg[k].on;
        s.render.mb_steps = 1;
        s.render.samples = 16;
        RenderJob* job = render_start(&s, 0, err, sizeof err);
        RenderStatus st;
        wait_render(job, &st);
        printf("BENCH CPU  16 spp, %-24s: %.2f s\n", cfg[k].name, st.elapsed);
        render_free(job);
    }
    gpu_device_destroy(&dev);
    scene_clear(&s);
    return 0;
}

// `tlender_tests mblur-scene <file>`: a scene for the app (the default one without its cube): a cube crossing the view,
// a torus spinning, a cone going up, colored, on a floor, with motion blur on, frames 1-48.
static int mblur_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    int fl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -1.0f));
    s.objects[fl].scale = v3(8.0f, 8.0f, 1.0f);
    struct { PrimitiveType p; vec3 at, col; } P[3] = { { PRIM_CUBE, { -3.0f, 0, 0 }, { 0.8f, 0.2f, 0.1f } },
                                                       { PRIM_TORUS, { 0, 2.0f, 0 }, { 0.1f, 0.5f, 0.9f } },
                                                       { PRIM_CONE, { 2.5f, -1.0f, 0 }, { 0.9f, 0.8f, 0.1f } } };
    int ob[3];
    for (int k = 0; k < 3; k++) {
        ob[k] = scene_add_primitive(&s, P[k].p, P[k].at);
        int m = mat_new(&s, k == 0 ? "Vermelho" : k == 1 ? "Azul" : "Amarelo");
        NodeTree* t = s.materials[m].tree;
        int o = nadd(t, NODE_OUTPUT_MATERIAL), b = nadd(t, NODE_BSDF_PRINCIPLED);
        t->nodes[b].in[0][0] = P[k].col.x, t->nodes[b].in[0][1] = P[k].col.y, t->nodes[b].in[0][2] = P[k].col.z;
        nlink(t, b, 0, o, 0);
        object_set_material(&s.objects[ob[k]], m);
    }
    mesh_set_smooth(&s.meshes[s.objects[ob[1]].mesh], true);
    mb_key(&s, ob[0], CH_LOC_X, 1.0f, -6.0f); // 0.25 m per frame
    mb_key(&s, ob[0], CH_LOC_X, 48.0f, 6.0f);
    mb_key(&s, ob[1], CH_ROT_X, 1.0f, 0.0f); // a turn every 8 frames
    mb_key(&s, ob[1], CH_ROT_X, 48.0f, 47.0f * TL_PI / 4.0f);
    mb_key(&s, ob[2], CH_LOC_Z, 1.0f, -0.5f);
    mb_key(&s, ob[2], CH_LOC_Z, 48.0f, 3.0f);
    s.frame_start = 1;
    s.frame_end = 48;
    s.frame_current = 12;
    s.render.motion_blur = true;
    s.render.mb_steps = 2;
    s.render.samples = 64;
    s.render.res_x = 960;
    s.render.res_y = 540;
    anim_evaluate_scene(&s, 12.0f);
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s %s\n", ok ? "cena gravada em" : err, path);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_motion_all(void) {
    test_motion_math();
    test_motion_capture();
    test_motion_render();
    test_motion_vectors();
    test_motion_file();
    test_motion_cycles();
    test_motion_blend();
}
