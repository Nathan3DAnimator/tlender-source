// The sky and the rain (sky.h, rain.h): the sky's nodes and parameters, the sun's position by the time of day, the
// atmosphere against Cycles 5.1's Sky Texture (tests/data/sky/cycles_sky.txt from tools/cycles_sky.py: Single and
// Multiple Scattering seen along many directions, the sun's disc), the moon, the stars, the clouds (coverage, density,
// wind), the presets, CPU x GPU; the rain's map (covered and open ground, puddles in the depressions only, the drips at
// the valleys of a corrugated roof), the wetness on the surfaces in the renders (Rain Info, "wet every material"),
// CPU x GPU, the drops in the final render, .tlend v85. Included by test_core.c after test_world.c.
#include "rain.h"
#include "sky.h"

// --- Helpers ---

static NodeTree* sky_world(Scene* s, int type) {
    world_free(&s->world);
    s->world.tree = malloc(sizeof *s->world.tree);
    NodeTree* t = s->world.tree;
    nodetree_init(t);
    int sky = nadd(t, type), bg = nadd(t, NODE_BACKGROUND), o = nadd(t, NODE_OUTPUT_WORLD);
    nlink(t, sky, 0, bg, 0);
    nlink(t, bg, 0, o, 0);
    return t;
}

static void world_eval(const NodeTree* t, vec3 d, float rgb[3]) {
    RenderShaderEval* e = render_shader_eval_new(t, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    rgb[0] = rgb[1] = rgb[2] = -1.0f;
    if (e) render_shader_eval_world(e, d, rgb);
    render_shader_eval_free(e);
}

// A perspective camera at pos looking along fwd (a narrow field of view: the sky along one direction).
static RenderCamera cam_look(vec3 pos, vec3 fwd, float half, int w, int h) {
    RenderCamera c;
    memset(&c, 0, sizeof c);
    c.pos = pos;
    c.fwd = v3_norm(fwd);
    vec3 up = fabsf(c.fwd.z) > 0.99f ? v3(0, 1, 0) : v3(0, 0, 1);
    c.right = v3_norm(v3_cross(c.fwd, up));
    c.up = v3_cross(c.right, c.fwd);
    c.half_w = half;
    c.half_h = half * (float)h / (float)w;
    c.width = w;
    c.height = h;
    return c;
}

// --- Nodes and parameters ---

static void test_sky_nodes(void) {
    printf("sky: nodes Textura de céu e Céu, parâmetros, posição do sol\n");
    const NodeDef* a = node_def(NODE_TEX_SKY);
    const NodeDef* b = node_def(NODE_SKY);
    CHECK(a && strcmp(a->idname, "ShaderNodeTexSky") == 0 && a->nin == TSKY_COUNT && a->nout == 1, "Textura de céu (Blender)");
    CHECK(b && strcmp(b->idname, "TlShaderNodeSky") == 0 && b->nin == SKYIN_COUNT && b->nout == 1, "Céu (Tlender): %d entradas", b ? b->nin : -1);
    CHECK(node_def_by_idname("TlShaderNodeRainInfo") && node_def_by_idname("TlShaderNodeWetSurface") &&
              node_def_by_idname("TlShaderNodeTexRainRipples"),
          "nodes da chuva");
    CHECK(node_type_in_world(NODE_TEX_SKY) && node_type_in_world(NODE_SKY) && !node_type_in_world(NODE_WET_SURFACE), "nodes do mundo");
    NodeTree t;
    nodetree_init(&t);
    int n = nodetree_add_node(&t, NODE_TEX_SKY, 0, 0);
    SkyParams p;
    CHECK(sky_params_from_node(&t.nodes[n], &p) && p.model == SKY_MODEL_MULTIPLE && fabsf(p.sun_elevation - 0.2617994f) < 1e-5f &&
              p.sun_disc && fabsf(p.altitude - 100.0f) < 1e-3f,
          "padrões do Blender 5.1 (Espalhamento múltiplo, sol a 15°, altitude 100 m)");
    CHECK(sky_menu_from_dna(SKY_DNA_SINGLE) == 0 && sky_dna_from_menu(1) == SKY_DNA_MULTIPLE && sky_dna_from_menu(sky_menu_from_dna(SKY_DNA_HOSEK)) == SKY_DNA_HOSEK,
          "tipos do DNA");
    // the sun's position: equinox at the equator, noon overhead; 6 h on the horizon to the east; the tropics' winter
    float el, rot;
    sky_sun_position(12.0f, 80.0f, 0.0f, 0.0f, &el, &rot);
    CHECK(el > 1.50f, "equinócio, equador, meio-dia: sol a %.1f°", el * 57.3f);
    sky_sun_position(6.0f, 80.0f, 0.0f, 0.0f, &el, &rot);
    vec3 d = sky_dir_from_angles(el, rot);
    CHECK(fabsf(el) < 0.03f && d.x > 0.95f, "6 h: no horizonte a leste (+X): elevação %.2f°, dir %.2f %.2f", el * 57.3f, d.x, d.y);
    sky_sun_position(18.0f, 80.0f, 0.0f, 0.0f, &el, &rot);
    d = sky_dir_from_angles(el, rot);
    CHECK(fabsf(el) < 0.03f && d.x < -0.95f, "18 h: no horizonte a oeste");
    float el_s, el_w, r2;
    sky_sun_position(12.0f, 172.0f, -0.4110f, 0.0f, &el_w, &r2); // São Paulo, June: winter
    sky_sun_position(12.0f, 355.0f, -0.4110f, 0.0f, &el_s, &r2); // December: summer
    CHECK(el_s > 1.5f && el_w < 0.8f && el_w > 0.6f, "São Paulo ao meio-dia: verão %.1f°, inverno %.1f°", el_s * 57.3f, el_w * 57.3f);
    sky_sun_position(12.0f, 172.0f, -0.4110f, 0.0f, &el, &rot);
    d = sky_dir_from_angles(el, rot);
    CHECK(d.y > 0.5f, "no hemisfério sul o sol do meio-dia fica ao norte (+Y): %.2f", d.y);
    float e2, r3;
    sky_angles_from_dir(d, &e2, &r3);
    vec3 d2 = sky_dir_from_angles(e2, r3);
    CHECK(v3_len(v3_sub(d, d2)) < 1e-4f, "direção -> ângulos -> direção");
}

// --- Against Cycles ---

static void test_sky_cycles(void) {
    printf("sky: a atmosfera contra a Textura de céu do Cycles 5.1\n");
    char path[700];
    snprintf(path, sizeof path, "%s/tests/data/sky/cycles_sky.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "referência %s", path);
    if (!f) return;
    static Scene s;
    empty_scene(&s);
    NodeTree* t = sky_world(&s, NODE_TEX_SKY);
    int node = sky_world_node(t);
    char line[512], name[64] = "", type[64];
    int cases = 0, single_ok = 0, multi_ok = 0, nsingle = 0, nmulti = 0;
    double err_sum = 0;
    int err_n = 0;
    bool disc = false, single = true;
    double case_err = 0, case_worst = 0;
    int case_n = 0;
#define FLUSH_CASE()                                                                                                      \
    if (case_n) {                                                                                                         \
        double m = case_err / case_n;                                                                                     \
        printf("  %-13s erro médio %.3f, pior %.3f (%d direções)\n", name, m, case_worst, case_n);                        \
        if (disc) CHECK(m < 0.05, "%s: o disco do sol a %.1f%% do Cycles", name, 100 * m);                                \
        else if (single) CHECK(m < 0.035 && case_worst < 0.15, "%s: espalhamento único a %.1f%% (pior %.1f%%)", name, 100 * m, 100 * case_worst); \
        else CHECK(m < 0.2 && case_worst < 0.6, "%s: espalhamento múltiplo (acima do horizonte) a %.1f%% (pior %.1f%%)", name, 100 * m, 100 * case_worst); \
        if (single) nsingle++, single_ok += m < 0.035; else nmulti++, multi_ok += m < 0.2;                                 \
    }
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "case ", 5) == 0) {
            FLUSH_CASE();
            float el, rot, alt, air, aer, oz;
            int dsc;
            sscanf(line, "case %63s %63s %f %f %f %f %f %f %d", name, type, &el, &rot, &alt, &air, &aer, &oz, &dsc);
            Node* nd = &t->nodes[node];
            single = strcmp(type, "SINGLE_SCATTERING") == 0;
            nd->prop[0] = single ? 0 : 1;
            nd->in[TSKY_SUN_ELEVATION][0] = el / 57.29578f;
            nd->in[TSKY_SUN_ROTATION][0] = rot / 57.29578f;
            nd->in[TSKY_ALTITUDE][0] = alt;
            nd->in[TSKY_AIR][0] = air;
            nd->in[TSKY_AEROSOL][0] = aer;
            nd->in[TSKY_OZONE][0] = oz;
            nd->in[TSKY_SUN_DISC][0] = (float)dsc;
            nd->in[TSKY_SUN_SIZE][0] = 0.545f / 57.29578f;
            disc = dsc != 0;
            cases++;
            case_err = case_worst = 0;
            case_n = 0;
        } else if (strncmp(line, "dir ", 4) == 0) {
            float x, y, z, r, g, b;
            sscanf(line, "dir %f %f %f %f %f %f", &x, &y, &z, &r, &g, &b);
            float rgb[3];
            world_eval(t, v3(x, y, z), rgb);
            float ref[3] = { r, g, b };
            double e = 0;
            for (int k = 0; k < 3; k++) e += fabs(rgb[k] - ref[k]) / fmax(fabs(ref[k]), disc ? 1.0 : 0.02);
            e /= 3.0;
            if (getenv("TLENDER_SKY_VERBOSE"))
                printf("    %6.3f %6.3f %6.3f: %.4f %.4f %.4f x %.4f %.4f %.4f\n", x, y, z, rgb[0], rgb[1], rgb[2], r, g, b);
            // multiple scattering: only above the horizon (below it Cycles darkens the "ground" its own way)
            if (!single && !disc && z < 0.0f) continue;
            case_err += e;
            case_worst = fmax(case_worst, e);
            case_n++;
            err_sum += e, err_n++;
        }
    }
    FLUSH_CASE();
#undef FLUSH_CASE
    fclose(f);
    CHECK(cases >= 9, "%d casos (único %d/%d, múltiplo %d/%d)", cases, single_ok, nsingle, multi_ok, nmulti);
    scene_clear(&s);
}

// --- The moon, the stars, the night, the clouds ---

static void sky_node_set(NodeTree* t, int i, float v) { t->nodes[sky_world_node(t)].in[i][0] = v; }

static float lum(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static void test_sky_features(void) {
    printf("sky: lua, estrelas, noite, nuvens, predefinições\n");
    static Scene s;
    empty_scene(&s);
    NodeTree* t = sky_world(&s, NODE_SKY);
    int n = sky_world_node(t);
    t->nodes[n].prop[1] = SKY_SUN_MANUAL;
    sky_node_set(t, SKYIN_SUN_ELEVATION, 0.6f);
    float zen[3], hor[3], toward[3], away[3];
    world_eval(t, v3(0, 0, 1), zen);
    world_eval(t, v3(1, 0, 0.02f), hor);
    CHECK(zen[2] > zen[0] * 1.3f, "dia: o zênite é azul (r %.3f, b %.3f)", zen[0], zen[2]);
    CHECK(lum(hor) > lum(zen) * 0.6f, "o horizonte é claro (%.3f, zênite %.3f)", lum(hor), lum(zen));
    // a low sun: the sky near it is warmer than opposite (sunset)
    sky_node_set(t, SKYIN_SUN_ELEVATION, 0.03f);
    sky_node_set(t, SKYIN_SUN_DISC, 0.0f);
    vec3 sd = sky_dir_from_angles(0.03f, 0.0f);
    world_eval(t, v3(sd.x, sd.y, 0.06f), toward);
    world_eval(t, v3(-sd.x, -sd.y, 0.06f), away);
    CHECK(toward[0] / fmaxf(toward[2], 1e-6f) > away[0] / fmaxf(away[2], 1e-6f) * 1.4f && lum(toward) > lum(away),
          "pôr do sol: perto do sol mais quente (r/b %.2f) que do lado oposto (%.2f)", toward[0] / fmaxf(toward[2], 1e-6f),
          away[0] / fmaxf(away[2], 1e-6f));
    // night: the moon (full, opposite the sun) lights the sky; the stars only at night
    sky_node_set(t, SKYIN_SUN_ELEVATION, -0.5f);
    sky_node_set(t, SKYIN_MOON_PHASE, 0.5f);
    sky_node_set(t, SKYIN_STARS, 0.0f);
    float night[3], night_nomoon[3];
    world_eval(t, v3(0.3f, 0.2f, 0.9f), night);
    sky_node_set(t, SKYIN_MOON, 0.0f);
    world_eval(t, v3(0.3f, 0.2f, 0.9f), night_nomoon);
    CHECK(lum(night) > lum(night_nomoon) * 1.5f && lum(night) < lum(zen) * 0.05f, "a lua ilumina o céu da noite (%.5f, sem lua %.5f)",
          lum(night), lum(night_nomoon));
    sky_node_set(t, SKYIN_MOON, 1.0f);
    SkyParams p;
    sky_params_from_node(&t->nodes[n], &p);
    vec3 md = sky_dir_from_angles(p.moon_elevation, p.moon_rotation);
    vec3 sun = sky_dir_from_angles(p.sun_elevation, p.sun_rotation);
    CHECK(v3_dot(md, sun) < -0.99f && p.moon_elevation > 0.4f, "lua cheia oposta ao sol (%.3f), acima do horizonte", v3_dot(md, sun));
    float face[3], beside[3];
    world_eval(t, md, face);
    vec3 off = v3_norm(v3_add(md, v3(0.05f, 0.0f, 0.0f)));
    world_eval(t, off, beside);
    CHECK(lum(face) > lum(beside) * 20.0f, "o disco da lua (%.4f) brilha sobre o céu (%.5f)", lum(face), lum(beside));
    // a quarter moon (the last quarter: above the horizon while the sun is below it): the side towards the sun lit
    sky_node_set(t, SKYIN_MOON_PHASE, 0.75f);
    sky_params_from_node(&t->nodes[n], &p);
    md = sky_dir_from_angles(p.moon_elevation, p.moon_rotation);
    sun = sky_dir_from_angles(p.sun_elevation, p.sun_rotation);
    vec3 towards_sun = v3_norm(v3_sub(sun, v3_scale(md, v3_dot(sun, md))));
    float lit[3], dark[3];
    float hs = 0.5f * p.moon_size * 0.6f;
    world_eval(t, v3_norm(v3_add(md, v3_scale(towards_sun, hs))), lit);
    world_eval(t, v3_norm(v3_sub(md, v3_scale(towards_sun, hs))), dark);
    CHECK(lum(lit) > lum(dark) * 8.0f, "lua em quarto: lado do sol %.4f, lado oposto %.5f", lum(lit), lum(dark));
    // stars: many bright points at night (a grid of directions), none by day
    sky_node_set(t, SKYIN_STARS, 1.0f);
    sky_node_set(t, SKYIN_MOON, 0.0f);
    sky_node_set(t, SKYIN_SUN_ELEVATION, -0.6f);
    RenderShaderEval* e = render_shader_eval_new(t, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    int bright = 0, total = 0;
    float base[3];
    world_eval(t, v3(0, 0, 1), base);
    for (int i = 0; e && i < 400; i++)
        for (int j = 0; j < 100; j++) {
            float az = (float)i / 400.0f * 6.2832f, elv = 0.3f + (float)j / 100.0f * 1.2f;
            float c[3];
            render_shader_eval_world(e, v3(cosf(elv) * cosf(az), cosf(elv) * sinf(az), sinf(elv)), c);
            if (lum(c) > lum(base) * 3.0f + 1e-4f) bright++;
            total++;
        }
    render_shader_eval_free(e);
    CHECK(bright > 20 && bright < total / 10, "estrelas: %d de %d direções acertam uma estrela", bright, total);
    sky_node_set(t, SKYIN_SUN_ELEVATION, 0.6f);
    e = render_shader_eval_new(t, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    sky_node_set(t, SKYIN_STARS, 0.0f);
    RenderShaderEval* e0 = render_shader_eval_new(t, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    sky_node_set(t, SKYIN_STARS, 1.0f);
    int day_bright = 0;
    for (int i = 0; e && e0 && i < 400; i++) // by day the stars add nothing anywhere
        for (int j = 0; j < 100; j++) {
            float az = (float)i / 400.0f * 6.2832f, elv = 0.3f + (float)j / 100.0f * 1.2f;
            vec3 d = v3(cosf(elv) * cosf(az), cosf(elv) * sinf(az), sinf(elv));
            float c[3], c0[3];
            render_shader_eval_world(e, d, c);
            render_shader_eval_world(e0, d, c0);
            if (lum(c) > lum(c0) * 1.01f + 1e-6f) day_bright++;
        }
    render_shader_eval_free(e);
    render_shader_eval_free(e0);
    CHECK(day_bright == 0, "de dia nenhuma estrela (%d direções)", day_bright);
    // clouds: transmittance and coverage
    sky_node_set(t, SKYIN_CLOUDS, 1.0f);
    sky_node_set(t, SKYIN_COVERAGE, 0.0f);
    t->nodes[n].prop[2] = SKY_CLOUDS_LOW;
    sky_params_from_node(&t->nodes[n], &p);
    SkyBake b;
    bool ok = sky_bake(&p, &b);
    double tsum = 0;
    for (int i = 0; ok && i < b.width * b.height; i++) tsum += b.cloud_trans[i];
    double clear = ok ? tsum / (b.width * b.height) : 0;
    sky_bake_free(&b);
    sky_node_set(t, SKYIN_COVERAGE, 1.0f);
    sky_params_from_node(&t->nodes[n], &p);
    ok = sky_bake(&p, &b);
    tsum = 0;
    int above = 0;
    double tzen = 0;
    for (int y = 0; ok && y < b.height; y++)
        for (int x = 0; x < b.width; x++) {
            float tr = b.cloud_trans[(size_t)y * b.width + x];
            tsum += tr;
            if (y > b.height * 3 / 4) tzen += tr, above++;
        }
    double overcast = ok ? tsum / (b.width * b.height) : 1, zen_t = above ? tzen / above : 1;
    printf("  nuvens: cobertura 0 transmitância média %.3f, cobertura 1 %.3f (perto do zênite %.3f), %.0f ms (%d x %d)\n", clear,
           overcast, zen_t, b.seconds * 1000.0, b.width, b.height);
    CHECK(clear > 0.999 && overcast < 0.5 && zen_t < 0.2, "nuvens: sem cobertura o céu limpo (%.3f), coberto (%.3f, zênite %.3f)", clear,
          overcast, zen_t);
    sky_bake_free(&b);
    // partly cloudy: the wind moves them (another time, another sky), the same time the same sky
    sky_node_set(t, SKYIN_COVERAGE, 0.5f);
    sky_params_from_node(&t->nodes[n], &p);
    SkyBake b1, b2, b3;
    p.cloud_time = 0.0f;
    sky_bake(&p, &b1);
    sky_bake(&p, &b2);
    p.cloud_time = 60.0f;
    sky_bake(&p, &b3);
    double same = 0, diff = 0;
    for (int i = 0; b1.radiance && b2.radiance && b3.radiance && i < b1.width * b1.height * 3; i++) {
        same += fabs(b1.radiance[i] - b2.radiance[i]);
        diff += fabs(b1.radiance[i] - b3.radiance[i]);
    }
    CHECK(same == 0.0 && diff > 1.0, "vento: o mesmo tempo dá o mesmo céu, um minuto depois as nuvens andaram (%.2f)", diff);
    sky_bake_free(&b1), sky_bake_free(&b2), sky_bake_free(&b3);
    // the presets make a Sky node of the right kind
    for (int i = 0; i < SKY_PRESET_COUNT; i++) {
        CHECK(sky_preset_apply(&s, i) && sky_world_node(s.world.tree) >= 0, "predefinição %s", sky_preset_name(i));
    }
    sky_preset_apply(&s, SKY_PRESET_DAY_CYCLE);
    n = sky_world_node(s.world.tree);
    CHECK(s.world.tree->nodes[n].in[SKYIN_TIME_SPEED][0] > 1.0f, "ciclo de dia e noite: %.2f h/s",
          s.world.tree->nodes[n].in[SKYIN_TIME_SPEED][0]);
    // with time speed, the sky changes along the timeline (the viewport and the real-time engine see it)
    uint64_t k1 = sky_scene_key(&s);
    s.frame_current += 24;
    uint64_t k2 = sky_scene_key(&s);
    CHECK(k1 != k2 && k1 != 0, "a chave do céu muda com o quadro");
    scene_clear(&s);
}

// The sun object: the sky follows a sun lamp; the lamp gets the atmosphere's color.
static void test_sky_sun_object(void) {
    printf("sky: o sol que segue uma luz\n");
    static Scene s;
    empty_scene(&s);
    NodeTree* t = sky_world(&s, NODE_SKY);
    int n = sky_world_node(t);
    int o = scene_add_light_type(&s, v3(0, 0, 5), LIGHT_SUN);
    snprintf(s.objects[o].name, sizeof s.objects[o].name, "Sol");
    snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "Sol");
    t->nodes[n].prop[1] = SKY_SUN_OBJECT;
    s.objects[o].rot = v3(0.3f, 0.0f, 0.0f); // +Z tilted: the sun high
    scene_update_world(&s);
    sky_context_set(&s);
    SkyParams p;
    sky_params_from_node(&t->nodes[n], &p);
    sky_context_clear();
    vec3 d = sky_dir_from_angles(p.sun_elevation, p.sun_rotation);
    mat4 m = object_matrix(&s.objects[o]);
    vec3 z = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
    CHECK(v3_len(v3_sub(d, z)) < 1e-3f && p.sun_disc_camera_only, "o sol do céu na direção da luz (o disco só para a câmera)");
    float high[3], low[3];
    CHECK(sky_lamp_tint(&s, o, high), "a luz segue o céu");
    s.objects[o].rot = v3(1.52f, 0.0f, 0.0f); // near the horizon
    scene_update_world(&s);
    sky_lamp_tint(&s, o, low);
    CHECK(high[0] > 0.9f && low[0] / fmaxf(low[2], 1e-6f) > 2.0f * high[0] / fmaxf(high[2], 1e-6f) && lum(low) < lum(high),
          "a luz fica laranja perto do horizonte (alto %.2f %.2f %.2f, baixo %.2f %.2f %.2f)", high[0], high[1], high[2], low[0], low[1],
          low[2]);
    s.objects[o].rot = v3(2.2f, 0.0f, 0.0f); // below the horizon
    scene_update_world(&s);
    float night[3];
    sky_lamp_tint(&s, o, night);
    CHECK(lum(night) < 1e-4f, "abaixo do horizonte a luz apaga");
    uint64_t k1 = sky_scene_key(&s);
    s.objects[o].rot = v3(0.5f, 0.0f, 0.4f);
    scene_update_world(&s);
    CHECK(sky_scene_key(&s) != k1, "girar a luz muda o céu");
    scene_clear(&s);
}

// The sky in the renderers: CPU x GPU (the sky seen by the camera with its sun disc, and a plane lit by it)
static void test_sky_render(void) {
    printf("sky: render CPU x GPU com nuvens, lua e estrelas\n");
    static Scene s;
    empty_scene(&s);
    sky_preset_apply(&s, SKY_PRESET_SUNSET);
    int n = sky_world_node(s.world.tree);
    s.world.tree->nodes[n].prop[2] = SKY_CLOUDS_LOW;
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(10, 10, 1);
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_look(v3(0, -6, 1.5f), v3(0, 1, 0.12f), 0.9f, 64, 40);
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    if (a) {
        bool finite = true;
        for (int i = 0; i < 64 * 40 * 3; i++) finite = finite && isfinite(a[i]) && a[i] >= 0.0f;
        CHECK(finite && image_mean(a, 64, 40) > 0.0f, "CPU: imagem finita (média %.4f)", image_mean(a, 64, 40));
    }
    if (a && b) {
        float ma = image_mean(a, 64, 40), mb = image_mean(b, 64, 40);
        CHECK(fabsf(ma - mb) < 0.03f * fmaxf(ma, 1e-3f), "CPU %.4f x GPU %.4f", ma, mb);
    }
    free(a), free(b);
    scene_clear(&s);
}

// --- The rain ---

// A rectangle (x0..x1, y0..y1) at height z, made of a grid of nx x ny quads; heights by fn(x, y) when given.
static int rain_grid(Scene* s, float x0, float y0, float x1, float y1, float z, int nx, int ny, float (*fn)(float, float)) {
    int o = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[o].mesh];
    mesh_reset(m);
    for (int j = 0; j <= ny; j++)
        for (int i = 0; i <= nx; i++) {
            float x = x0 + (x1 - x0) * i / nx, y = y0 + (y1 - y0) * j / ny;
            mesh_add_vert(m, v3(x, y, z + (fn ? fn(x, y) : 0.0f)));
        }
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            uint32_t q[4] = { (uint32_t)(j * (nx + 1) + i), (uint32_t)(j * (nx + 1) + i + 1), (uint32_t)((j + 1) * (nx + 1) + i + 1),
                              (uint32_t)((j + 1) * (nx + 1) + i) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    return o;
}

static float dip(float x, float y) { // a bowl 4 cm deep at (3, 3), radius 1.2 m
    float r2 = (x - 3) * (x - 3) + (y - 3) * (y - 3);
    return -0.04f * expf(-r2 / 0.5f);
}
static float corrugated(float x, float y) { // a fiber cement sheet: waves along X (period 0.18 m), sloping down to -Y
    return 0.025f * cosf(x * 6.2832f / 0.18f) + 0.15f * y;
}

static void test_rain_map(void) {
    printf("rain: mapa da chuva (coberto, poças, goteiras)\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    s.rain.area = 16.0f;
    s.rain.resolution = 512;
    s.rain.puddle_depth = 0.02f;
    rain_grid(&s, -8, -8, 8, 8, 0.0f, 128, 128, dip);
    int roof = rain_grid(&s, -2, -2, 2, 2, 3.0f, 2, 2, NULL);
    (void)roof;
    scene_evaluate(&s, -1);
    const RainMap* m = rain_map_get(&s);
    CHECK(m && m->w == 512, "mapa feito (%d células, %.1f ms)", m ? m->w : 0, m ? m->seconds * 1000.0 : 0.0);
    if (!m) {
        scene_clear(&s);
        return;
    }
    CHECK(!rain_map_exposed(m, v3(0, 0, 0)) && rain_map_exposed(m, v3(0, 0, 3.0f)) && rain_map_exposed(m, v3(5, -5, 0)),
          "embaixo do telhado seco, o telhado e o chão aberto molham");
    // puddles: in the bowl, not on the open flat ground's rim (some relief puddles may form there: less deep)
    int cx = (int)((3.0f - m->x0) / m->cell), cy = (int)((3.0f - m->y0) / m->cell);
    float at_dip = m->puddle[(size_t)cy * m->w + cx];
    double flat = 0;
    int nflat = 0;
    for (int y = 10; y < m->h - 10; y += 7)
        for (int x = 10; x < m->w - 10; x += 7) {
            float wx = m->x0 + (x + 0.5f) * m->cell, wy = m->y0 + (y + 0.5f) * m->cell;
            if (fabsf(wx - 3) < 2 && fabsf(wy - 3) < 2) continue;
            if (fabsf(wx) < 2.5f && fabsf(wy) < 2.5f) continue;
            flat += m->puddle[(size_t)y * m->w + x];
            nflat++;
        }
    flat /= nflat ? nflat : 1;
    CHECK(at_dip > 0.015f && at_dip > 4.0 * flat, "a poça na cavidade (%.3f m), o chão plano em média %.4f m", at_dip, flat);
    // the map is cached: the same scene, the same map
    int rev = m->revision;
    CHECK(rain_map_get(&s)->revision == rev, "o mapa não é refeito sem mudanças");
    s.objects[roof].loc.x += 1.0f;
    scene_evaluate(&s, -1);
    CHECK(rain_map_get(&s)->revision != rev, "mover o telhado refaz o mapa");
    scene_clear(&s);

    // a corrugated roof sloping down to -Y above the ground: drips at its lower edge, at the valleys of the waves
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    s.rain.area = 4.0f;
    s.rain.resolution = 1024;
    rain_grid(&s, -2, -2, 2, 2, 0.0f, 4, 4, NULL);
    rain_grid(&s, -0.9f, -0.5f, 0.9f, 1.0f, 2.0f, 200, 30, corrugated);
    scene_evaluate(&s, -1);
    m = rain_map_get(&s);
    int at_edge = 0, valley = 0;
    for (int i = 0; m && i < m->drip_count; i++) {
        const RainDrip* d = &m->drips[i];
        if (fabsf(d->y + 0.5f) < 0.06f && d->z > 1.8f && d->ground < 0.1f) at_edge++;
        float ph = fmodf(d->x / 0.18f + 100.5f, 1.0f); // distance to a valley (crest at x = k * 0.18, valley halfway)
        if (getenv("TLENDER_SKY_VERBOSE")) printf("    goteira x %.3f y %.3f z %.3f fase %.2f taxa %.2f\n", d->x, d->y, d->z, ph, d->rate);
        if (fabsf(ph - 0.0f) < 0.2f || fabsf(ph - 1.0f) < 0.2f) valley++;
    }
    printf("  telhado ondulado: %d goteiras, %d na beirada de baixo, %d nos vales\n", m ? m->drip_count : 0, at_edge, valley);
    CHECK(m && m->drip_count >= 6 && at_edge >= m->drip_count * 3 / 4, "as goteiras na beirada de baixo do telhado (%d de %d)", at_edge,
          m ? m->drip_count : 0);
    CHECK(m && valley >= m->drip_count * 3 / 4, "as goteiras nos vales das ondas (%d de %d)", valley, m ? m->drip_count : 0);
    scene_clear(&s);
}

// Wetness in the renders: the ground's emission is Rain Info's Wetness (the roof is invisible: transparent)
static void test_rain_render(void) {
    printf("rain: molhado nos renders (Informações da chuva, molhar todos os materiais), CPU x GPU\n");
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    s.rain.wind_speed = 0.0f;
    s.rain.area = 12.0f;
    s.rain.resolution = 256;
    s.rain.wet_time = 0.0f;
    s.rain.wetness = 1.0f;
    s.rain.intensity = 20.0f;
    s.rain.streaks = 0.0f;
    s.rain.puddles = 0.0f;
    s.rain.wet_all = false;
    int ground = rain_grid(&s, -6, -6, 6, 6, 0.0f, 4, 4, NULL);
    int roof = rain_grid(&s, -6, -1, 0, 3, 2.5f, 2, 2, NULL);
    int mg = mat_new(&s, "Chão");
    NodeTree* t = s.materials[mg].tree;
    int ri = nadd(t, NODE_RAIN_INFO), em = nadd(t, NODE_EMISSION), o = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, ri, 0, em, 0);
    nlink(t, em, 0, o, 0);
    object_set_material(&s.objects[ground], mg);
    int mr = mat_new(&s, "Telhado invisível");
    t = s.materials[mr].tree;
    int tr = nadd(t, NODE_BSDF_TRANSPARENT), o2 = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, tr, 0, o2, 0);
    object_set_material(&s.objects[roof], mr);
    s.frame_current = 48;
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 20), 6.0f, 48, 48);
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev == 0 ? cpu_image(&s, &cam, 16) : gpu_image(&s, &cam, 16, NULL);
        if (!img) continue;
        float covered[3], open[3];
        // the roof covers x in -6..0, y in -1..3: pixels x 0..24, rows 12..28 from the top; the open side x 30..48
        region_mean(img, 48, 4, 14, 20, 26, covered); // (x0, y0, x1, y1), 0.25 m per pixel, row 0 at y = +6
        region_mean(img, 48, 30, 4, 44, 44, open);
        CHECK(open[0] > 0.9f && covered[0] < 0.1f, "%s: Molhado no chão aberto %.3f, embaixo do telhado %.3f", dev ? "GPU" : "CPU",
              open[0], covered[0]);
        free(img);
    }
    // "wet every material": a gray diffuse ground under a sun gets darker where the rain reaches it
    s.rain.wet_all = true;
    int md = mat_new(&s, "Cinza");
    nodetree_default_material(s.materials[md].tree);
    object_set_material(&s.objects[ground], md);
    int sun = scene_add_light_type(&s, v3(0, 0, 10), LIGHT_SUN);
    s.objects[sun].light_power_w = 3.0f;
    s.objects[sun].rot = v3(0.8f, 0.0f, 0.0f); // tilted: the water coat doesn't mirror the sun into the camera
    scene_evaluate(&s, -1);
    float m_cpu[2] = { 0, 0 }, m_gpu[2] = { -1, -1 };
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev == 0 ? cpu_image(&s, &cam, 64) : gpu_image(&s, &cam, 64, NULL);
        if (!img) continue;
        float covered[3], open[3];
        region_mean(img, 48, 4, 14, 20, 26, covered);
        region_mean(img, 48, 30, 4, 44, 44, open);
        float* mm = dev ? m_gpu : m_cpu;
        mm[0] = lum(covered), mm[1] = lum(open);
        free(img);
    }
    printf("  molhar todos: chão seco (embaixo do telhado) %.4f, molhado %.4f; GPU %.4f, %.4f\n", m_cpu[0], m_cpu[1], m_gpu[0], m_gpu[1]);
    CHECK(m_cpu[1] < m_cpu[0] * 0.85f && m_cpu[1] > 0.0f, "o chão molhado é mais escuro (difuso) que o seco");
    if (m_gpu[0] >= 0) CHECK(fabsf(m_gpu[1] - m_cpu[1]) < 0.05f * fmaxf(m_cpu[1], 1e-3f) && fabsf(m_gpu[0] - m_cpu[0]) < 0.05f * m_cpu[0], "CPU x GPU");
    // before the rain started: dry everywhere
    s.rain.start_frame = 100.0f;
    CHECK(rain_wet_level(&s) == 0.0f, "antes do quadro inicial nada está molhado");
    s.rain.start_frame = 1.0f;
    s.rain.wet_time = 4.0f;
    s.frame_current = 1 + 48; // 2 s at 24 fps
    CHECK(fabsf(rain_wet_level(&s) - 0.5f) < 0.01f, "molhando pela metade depois de 2 de 4 s (%.3f)", rain_wet_level(&s));
    // the drops in the final render: the camera sees some; the same frame, the same drops
    RenderCamera c2 = cam_look(v3(0, -10, 1.6f), v3(0, 1, 0), 0.7f, 64, 40);
    int nd = rain_drop_count(&s.rain);
    int t1 = rain_render_count(&s, &c2, nd), t2 = rain_render_count(&s, &c2, nd);
    CHECK(t1 > 100 && t1 == t2 && t1 < 2 * nd, "gotas no render final: %d triângulos de %d gotas (determinístico)", t1, nd);
    scene_clear(&s);
}

static void test_rain_file(void) {
    printf("rain: .tlend v85 (chuva e o objeto do sol do céu)\n");
    static Scene s, r;
    empty_scene(&s);
    rain_preset_apply(&s, RAIN_PRESET_HEAVY);
    s.rain.puddle_scale = 3.25f;
    s.rain.static_map = true;
    int n = sky_world_node(s.world.tree);
    snprintf(s.world.tree->nodes[n].image, sizeof s.world.tree->nodes[n].image, "Sol");
    s.world.tree->nodes[n].prop[1] = SKY_SUN_OBJECT;
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s", "tlender_test_rain.tlend");
    static View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    CHECK(ok, "gravar: %s", err);
    ok = ok && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        int rn = sky_world_node(r.world.tree);
        CHECK(r.rain.enabled && fabsf(r.rain.intensity - s.rain.intensity) < 1e-4f && fabsf(r.rain.puddle_scale - 3.25f) < 1e-5f &&
                  r.rain.static_map && r.rain.wet_all == s.rain.wet_all,
              "a chuva volta igual");
        CHECK(rn >= 0 && strcmp(r.world.tree->nodes[rn].image, "Sol") == 0 && r.world.tree->nodes[rn].prop[1] == SKY_SUN_OBJECT &&
                  fabsf(r.world.tree->nodes[rn].in[SKYIN_COVERAGE][0] - s.world.tree->nodes[n].in[SKYIN_COVERAGE][0]) < 1e-6f,
              "o céu volta igual (objeto do sol, cobertura)");
        scene_clear(&r);
    }
    remove(path);
    scene_clear(&s);
}

static void test_sky_all(void) {
    test_sky_nodes();
    test_sky_cycles();
    test_sky_features();
    test_sky_sun_object();
    test_rain_map();
    test_rain_file();
}

static void test_sky_gpu(void) {
    test_sky_render();
    test_rain_render();
}

static int test_sky_main(void) {
    test_sky_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_sky_gpu();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// --- Benchmarks and scenes for the app ---

// bench-sky: bakes of each quality, with and without clouds; the rain's map of a heavy scene.
static int bench_sky(void) {
    SkyParams p;
    sky_params_default(&p);
    for (int pass = 0; pass < 2; pass++) {
        SkyBake b;
        double t0 = tl_time_seconds();
        sky_bake(&p, &b);
        printf("céu sem nuvens (%s): %.1f ms (%d x %d)\n", p.model == SKY_MODEL_MULTIPLE ? "múltiplo" : "único",
               (tl_time_seconds() - t0) * 1000.0, b.width, b.height);
        sky_bake_free(&b);
        p.model = SKY_MODEL_SINGLE;
    }
    p.model = SKY_MODEL_MULTIPLE;
    p.clouds = true;
    p.cloud_coverage = 0.5f;
    for (int q = 0; q < 4; q++) {
        p.cloud_quality = q;
        SkyBake b;
        sky_bake(&p, &b);
        printf("céu com nuvens, qualidade %d: %.1f ms (%d x %d)\n", q, b.seconds * 1000.0, b.width, b.height);
        sky_bake_free(&b);
    }
    static Scene s;
    empty_scene(&s);
    rain_settings_default(&s.rain);
    s.rain.enabled = true;
    for (int i = 0; i < 6; i++) { // a "city": a big ground of 2 M triangles and buildings
        int o = scene_add_primitive(&s, PRIM_UV_SPHERE, v3((float)(i % 3) * 12.0f - 12.0f, (float)(i / 3) * 12.0f - 6.0f, 2.0f));
        s.objects[o].scale = v3(3, 3, 3);
    }
    rain_grid(&s, -40, -40, 40, 40, 0.0f, 1000, 1000, dip);
    scene_evaluate(&s, -1);
    for (int res = 512; res <= 2048; res *= 2) {
        s.rain.resolution = res;
        rain_map_invalidate(&s);
        const RainMap* m = rain_map_get(&s);
        printf("mapa da chuva %d x %d de %d triângulos: %.1f ms, %d goteiras\n", res, res, m ? m->triangles : 0, m ? m->seconds * 1000.0 : 0.0,
               m ? m->drip_count : 0);
    }
    scene_clear(&s);
    return 0;
}

// sky-scene <file>: a street under the rain: a sky of rain, the ground with a dip, a house with a corrugated roof, a
// sun lamp that follows the sky, the rain materials.
static int sky_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--)
        if (s.objects[i].type == OBJ_MESH) s.objects[i].selected = true;
        else s.objects[i].selected = false;
    { int fm[8]; scene_delete_selected(&s, fm, 8); }
    rain_preset_apply(&s, RAIN_PRESET_MODERATE);
    int ground = rain_grid(&s, -12, -12, 12, 12, 0.0f, 200, 200, dip);
    int mg = scene_add_material_preset(&s, MATPRESET_RAIN_ASPHALT);
    object_set_material(&s.objects[ground], mg);
    snprintf(s.objects[ground].name, sizeof s.objects[ground].name, "Rua");
    int house = scene_add_primitive(&s, PRIM_CUBE, v3(-3, 2, 1.2f));
    s.objects[house].scale = v3(2.0f, 1.5f, 1.2f);
    snprintf(s.objects[house].name, sizeof s.objects[house].name, "Casa");
    int roof = rain_grid(&s, -5.4f, 0.1f, -0.6f, 3.9f, 2.55f, 160, 30, corrugated);
    int mr = scene_add_material_preset(&s, MATPRESET_RAIN_ROOF);
    object_set_material(&s.objects[roof], mr);
    snprintf(s.objects[roof].name, sizeof s.objects[roof].name, "Telhado");
    int sun = scene_add_light_type(&s, v3(0, 0, 10), LIGHT_SUN);
    snprintf(s.objects[sun].name, sizeof s.objects[sun].name, "Sol");
    s.objects[sun].rot = v3(0.9f, 0.0f, 0.6f);
    s.objects[sun].light_power_w = 1.5f;
    int n = sky_world_node(s.world.tree);
    if (n >= 0) {
        snprintf(s.world.tree->nodes[n].image, sizeof s.world.tree->nodes[n].image, "Sol");
        s.world.tree->nodes[n].prop[1] = SKY_SUN_OBJECT;
    }
    s.frame_current = 120;
    scene_evaluate(&s, -1);
    static View3D view;
    view3d_init(&view);
    char err[256] = "";
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    printf(ok ? "cena gravada: %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
