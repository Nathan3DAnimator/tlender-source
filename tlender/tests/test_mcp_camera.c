// MCP tests of the camera, light and render settings (tlender_tests mcp-render): the Data API's round trip, the undo
// step as the app restores it, and renders that change with the depth of field and the lights. Included by test_core.c
// after test_mcp.c and test_mcp_view.c (mcp_t_picture).

// What an undo step of the app keeps of what these paths write (app.c's UndoState: the objects, the lighting, the
// World's render settings and the scene's view settings).
typedef struct McpCamKeep {
    Object* objects;
    int count;
    SceneLighting lighting;
    WorldRenderState world;
    SceneViewState view;
} McpCamKeep;

static McpCamKeep mcp_t_cam_keep(const Scene* s) {
    McpCamKeep k;
    memset(&k, 0, sizeof k);
    k.count = s->object_count;
    k.objects = malloc(sizeof *k.objects * (size_t)(k.count ? k.count : 1));
    if (k.objects) memcpy(k.objects, s->objects, sizeof *k.objects * (size_t)k.count);
    k.lighting = s->lighting;
    world_render_capture(&k.world, &s->render);
    scene_view_capture(&k.view, s);
    return k;
}

static void mcp_t_cam_restore(Scene* s, McpCamKeep* k) {
    if (k->objects && k->count == s->object_count) memcpy(s->objects, k->objects, sizeof *k->objects * (size_t)k->count);
    s->lighting = k->lighting;
    world_render_restore(&s->render, &k->world);
    scene_view_restore(s, &k->view);
    free(k->objects);
}

// set_data of every pair "path":value (JSON text), one call: all "ok", one undo step; then get_data must show `expect`
// of each, and the app's undo must bring back the objects, the lighting and the render settings bit for bit.
typedef struct McpCamPath {
    const char* path; // JSON-escaped
    const char* value;
    const char* expect; // in get_data's answer (NULL: the value)
} McpCamPath;

static void mcp_t_cam_paths(McpHost* h, const char* what, const McpCamPath* p, int n) {
    Scene* s = h->scene;
    McpCamKeep keep = mcp_t_cam_keep(s);
    RenderSettings before = s->render;
    size_t cap = 256;
    for (int i = 0; i < n; i++) cap += strlen(p[i].path) + strlen(p[i].value) + 8;
    char* args = malloc(cap);
    size_t at = (size_t)snprintf(args, cap, "{\"values\":{");
    for (int i = 0; i < n; i++) at += (size_t)snprintf(args + at, cap - at, "%s\"%s\":%s", i ? "," : "", p[i].path, p[i].value);
    snprintf(args + at, cap - at, "}}");
    bool e = false;
    g_mcp_undos = 0;
    char* t = mcp_t_tool(h, "set_data", args, &e);
    CHECK(!e && !strstr(t, "error") && g_mcp_undos == 1, "%s: set_data grava os %d caminhos num passo: %.900s", what, n, t);
    free(t);
    free(args);
    int wrong = 0;
    for (int i = 0; i < n; i++) {
        char q[300];
        snprintf(q, sizeof q, "{\"paths\":[\"%s\"]}", p[i].path);
        t = mcp_t_tool(h, "get_data", q, &e);
        const char* want = p[i].expect ? p[i].expect : p[i].value;
        if (e || !strstr(t, want)) {
            wrong++;
            printf("      %s: esperado %s, veio %.200s\n", p[i].path, want, t);
        }
        free(t);
    }
    CHECK(!wrong, "%s: get_data lê de volta (%d errados)", what, wrong);
    mcp_t_cam_restore(s, &keep);
    CHECK(memcmp(&before, &s->render, sizeof before) == 0, "%s: o desfazer do app volta os ajustes de render", what);
}

#define CAMP(x) "objects[\\\"Cam\\\"].data." x
#define LAMP(x) "objects[\\\"Lamp\\\"].data." x
#define REN(x) "scene.render." x

static void mcp_t_cam_scene(McpHost* h) {
    bool e = false;
    free(mcp_t_tool(h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\",\"location\":[0,-6,0],\"look_at\":[0,0,0]}", &e));
    free(mcp_t_tool(h, "create_object", "{\"type\":\"light\",\"name\":\"Lamp\",\"light_type\":\"AREA\",\"location\":[2,-3,3],\"energy\":200}", &e));
    free(mcp_t_tool(h, "create_object", "{\"type\":\"cube\",\"name\":\"Alvo\",\"location\":[0,0,0],\"size\":0.5}", &e));
}

static void test_mcp_camera_data(void) {
    printf("MCP: câmera, luzes e render pela Data API\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_cam_scene(&h);
    bool e = false;
    free(mcp_t_tool(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Palco\"}", &e));
    static const McpCamPath cam[] = {
        { CAMP("lens"), "85", NULL },
        { CAMP("type"), "\"ORTHO\"", NULL },
        { CAMP("ortho_scale"), "3.5", NULL },
        { CAMP("panorama_type"), "\"MIRRORBALL\"", NULL },
        { CAMP("sensor_width"), "23.5", NULL },
        { CAMP("sensor_height"), "15.6", NULL },
        { CAMP("sensor_fit"), "\"VERTICAL\"", NULL },
        { CAMP("shift_x"), "0.125", NULL },
        { CAMP("shift_y"), "-0.25", NULL },
        { CAMP("clip_start"), "0.5", NULL },
        { CAMP("clip_end"), "250", NULL },
        { CAMP("fisheye_fov"), "2.5", NULL },
        { CAMP("fisheye_lens"), "8", NULL },
        { CAMP("dof.use_dof"), "true", NULL },
        { CAMP("dof.focus_object"), "\"Alvo\"", NULL },
        { CAMP("dof.focus_distance"), "4.25", NULL },
        { CAMP("dof.aperture_fstop"), "1.4", NULL },
        { CAMP("dof.aperture_blades"), "7", NULL },
        { CAMP("dof.aperture_rotation"), "0.5", NULL },
        { CAMP("dof.aperture_ratio"), "1.5", NULL },
    };
    mcp_t_cam_paths(&h, "câmera", cam, (int)(sizeof cam / sizeof cam[0]));
    char* t = mcp_t_tool(&h, "set_data", "{\"values\":{\"" CAMP("dof.focus_object") "\":\"Alvo\"}}", &e);
    free(t);
    t = mcp_t_tool(&h, "get_data", "{\"paths\":[\"" CAMP("dof.focus") "\"]}", &e);
    CHECK(!e && strstr(t, "6"), "dof.focus: a distância que o render usa (o objeto de foco está a 6 m): %s", t);
    free(t);
    static const McpCamPath light[] = {
        { LAMP("energy"), "350", NULL },
        { LAMP("light_color"), "[1,0.5,0.25]", NULL },
        { LAMP("exposure"), "1.5", NULL },
        { LAMP("use_temperature"), "true", NULL },
        { LAMP("temperature"), "3200", NULL },
        { LAMP("normalize"), "false", NULL },
        { LAMP("use_shadow"), "false", NULL },
        { LAMP("use_portal"), "true", NULL },
        { LAMP("spread"), "1.25", NULL },
        { LAMP("shape"), "\"ELLIPSE\"", NULL },
        { LAMP("size"), "1.5", NULL },
        { LAMP("size_y"), "0.75", NULL },
        { LAMP("light_group"), "\"Chave\"", NULL },
        { LAMP("receiver_collection"), "\"Palco\"", NULL },
        { LAMP("receiver_exclude"), "true", NULL },
        { LAMP("blocker_collection"), "\"Palco\"", NULL },
        { LAMP("blocker_exclude"), "true", NULL },
        { LAMP("gobo"), "\"BLINDS\"", "\"BLINDS:4:0.1\"" },
        { LAMP("gobo_scale"), "2", NULL },
        { LAMP("gobo_rotation"), "0.75", NULL },
        { LAMP("ies_normalize"), "false", NULL },
        { LAMP("solo"), "true", NULL },
        { LAMP("volumetric.scatter"), "2", NULL },
        { LAMP("volumetric.enabled"), "true", NULL },
        { LAMP("volumetric.density"), "0.25", NULL },
        { LAMP("volumetric.range"), "5", NULL },
        { LAMP("volumetric.anisotropy"), "0.5", NULL },
        { LAMP("volumetric.noise"), "0.5", NULL },
        { LAMP("volumetric.noise_scale"), "0.25", NULL },
        { LAMP("volumetric.shadows"), "false", NULL },
        { LAMP("volumetric.soft"), "0.5", NULL },
    };
    mcp_t_cam_paths(&h, "luz", light, (int)(sizeof light / sizeof light[0]));
    CHECK(s.lighting.group_count == 0 && s.lighting.file_count == 0, "o desfazer tira o grupo de luz e o gobo criados (%d, %d)",
          s.lighting.group_count, s.lighting.file_count);
    // an IES profile the scene already has, by its file name (never a path from the AI)
    lighting_file_add(&s.lighting, "C:/dados/estreito.ies", LIGHT_FILE_IES);
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"" LAMP("ies") "\":\"estreito.ies\"}}", &e);
    int lamp = mcp_t_find(&s, "Lamp");
    CHECK(!e && lamp >= 0 && s.objects[lamp].lx.ies == 1, "data.ies escolhe um perfil da cena pelo nome: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_data", "{\"paths\":[\"" LAMP("ies") "\"]}", &e);
    CHECK(!e && strstr(t, "\"estreito.ies\"") && !strstr(t, "dados"), "data.ies lê só o nome, sem a pasta: %s", t);
    free(t);
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" LAMP("ies") "\":\"C:/Windows/outro.ies\"}}", "estreito.ies");
    static const McpCamPath render[] = {
        { REN("resolution_x"), "3840", NULL },
        { REN("resolution_y"), "2160", NULL },
        { REN("resolution_percentage"), "75", NULL },
        { REN("samples"), "321", NULL },
        { REN("engine"), "\"RENDER_X\"", NULL },
        { REN("device"), "\"CPU\"", "\"CPU\"" },
        { REN("max_bounces"), "9", NULL },
        { REN("diffuse_bounces"), "3", NULL },
        { REN("glossy_bounces"), "5", NULL },
        { REN("transmission_bounces"), "11", NULL },
        { REN("volume_bounces"), "2", NULL },
        { REN("transparent_max_bounces"), "17", NULL },
        { REN("use_denoising"), "true", NULL },
        { REN("denoising_prefilter"), "\"FAST\"", NULL },
        { REN("use_adaptive_sampling"), "true", NULL },
        { REN("adaptive_min_samples"), "33", NULL },
        { REN("adaptive_threshold"), "0.025", NULL },
        { REN("filter_type"), "\"GAUSSIAN\"", NULL },
        { REN("filter_width"), "2.25", NULL },
        { REN("use_light_tree"), "false", NULL },
        { REN("volume_step"), "0.25", NULL },
        { REN("volume_max_steps"), "512", NULL },
        { REN("gamma"), "1.25", NULL },
        { REN("use_motion_blur"), "true", NULL },
        { REN("motion_blur_shutter"), "0.75", NULL },
        { REN("motion_blur_position"), "\"START\"", NULL },
        { REN("use_irradiance_cache"), "false", NULL },
        { REN("irradiance_cache_radius"), "12", NULL },
        { REN("irradiance_cache_passes"), "7", NULL },
    };
    mcp_t_cam_paths(&h, "render", render, (int)(sizeof render / sizeof render[0]));
    // refusals change nothing
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" CAMP("dof.aperture_fstop") "\":0}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" CAMP("dof.focus_object") "\":\"Fantasma\"}}", "Fantasma");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" CAMP("dof.focus_bone") "\":\"Osso\"}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" CAMP("type") "\":\"FISH\"}}", "PERSP");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" LAMP("temperature") "\":100}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" LAMP("receiver_collection") "\":\"Nada\"}}", "Nada");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" LAMP("gobo") "\":\"foto.png\"}}", "BLINDS");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" REN("max_bounces") "\":100000}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"" REN("samples") "\":0}}", "error");
    // the active camera, and which one the render uses
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Outra\"}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.camera\":\"Outra\"}}", &e));
    t = mcp_t_tool(&h, "get_data", "{\"paths\":[\"scene.render_camera\"]}", &e);
    CHECK(!e && strstr(t, "\"Outra\""), "scene.render_camera: a que o render usa: %s", t);
    free(t);
    t = mcp_t_tool(&h, "search_api", "{\"query\":\"aperture fstop\",\"kind\":\"property\"}", &e);
    CHECK(!e && strstr(t, "dof.aperture_fstop"), "search_api acha o desfoque: %s", t);
    free(t);
    scene_clear(&s);
}

// --- render_image ----------------------------------------------------------------------------------------------------

typedef struct McpShot {
    uint8_t* rgba;
    int w, h;
    char text[1024];
} McpShot;

static McpShot mcp_t_shoot(McpHost* h, const char* args) {
    McpShot r;
    memset(&r, 0, sizeof r);
    r.rgba = mcp_t_picture(h, "render_image", args, &r.w, &r.h, r.text, sizeof r.text);
    return r;
}

// How sharp the vertical edges are in the window: neighbouring columns, each averaged over the rows (noise cancels).
static double mcp_t_detail(const McpShot* a, int x0, int y0, int x1, int y1) {
    if (!a->rgba || x1 > a->w || y1 > a->h) return -1;
    double sum = 0, before = 0;
    for (int x = x0; x < x1; x++) {
        double col = 0;
        for (int y = y0; y < y1; y++) col += a->rgba[4 * (y * a->w + x)];
        col /= y1 - y0;
        if (x > x0) sum += fabs(col - before);
        before = col;
    }
    return sum / (x1 - x0 - 1);
}

static double mcp_t_mean(const McpShot* a, int ch) {
    double sum = 0;
    for (int i = 0; a->rgba && i < a->w * a->h; i++) sum += a->rgba[4 * i + ch];
    return a->rgba ? sum / (a->w * a->h) : -1;
}

// Mean difference between `a` and the window of `b` at (ox, oy).
static double mcp_t_window_diff(const McpShot* a, const McpShot* b, int ox, int oy) {
    if (!a->rgba || !b->rgba || ox + a->w > b->w || oy + a->h > b->h) return 1e9;
    double sum = 0;
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++)
            for (int k = 0; k < 3; k++) sum += abs((int)a->rgba[4 * (y * a->w + x) + k] - (int)b->rgba[4 * ((y + oy) * b->w + x + ox) + k]);
    return sum / (a->w * a->h * 3.0);
}

static void mcp_t_render_refused(McpHost* h, const char* args, const char* words) {
    bool e = false;
    int undos = g_mcp_undos;
    RenderSettings before = h->scene->render;
    int frame = h->scene->frame_current;
    char* t = mcp_t_tool(h, "render_image", args, &e);
    CHECK(e && strstr(t, words) && g_mcp_undos == undos && h->scene->frame_current == frame &&
              memcmp(&before, &h->scene->render, sizeof before) == 0,
          "render_image %s recusada: %.300s", args, t);
    free(t);
}

static void test_mcp_render_image(void) {
    printf("MCP: render_image (câmera, quadro, resolução, recorte, denoise, limites)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    // thin bars far behind, a camera looking along +Y
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\",\"location\":[0,-6,0],\"look_at\":[0,0,0]}", &e));
    for (int i = -4; i <= 4; i++) {
        char a[200];
        snprintf(a, sizeof a, "{\"type\":\"cube\",\"name\":\"Barra%d\",\"location\":[%g,4,0],\"size\":1,\"scale\":[0.2,0.2,3]}", i + 4, i * 0.55);
        free(mcp_t_tool(&h, "create_object", a, &e));
    }
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Preto\",\"base_color\":[0.02,0.02,0.02],\"roughness\":1}", &e));
    for (int i = 0; i < 9; i++) {
        char a[120];
        snprintf(a, sizeof a, "{\"material\":\"Preto\",\"objects\":[\"Barra%d\"]}", i);
        free(mcp_t_tool(&h, "assign_material", a, &e));
    }
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_color\":[0.8,0.8,0.8],\"scene.render.view_transform\":\"Standard\"}}", &e));
    McpShot full = mcp_t_shoot(&h, "{\"resolution\":[320,240],\"percent\":100,\"samples\":16,\"max_size\":320}");
    CHECK(full.rgba && full.w == 320 && full.h == 240, "resolution [320,240]: a imagem pedida: %d x %d %s", full.w, full.h, full.text);
    // a region is that window of the full picture, 1:1
    McpShot part = mcp_t_shoot(&h, "{\"resolution\":[320,240],\"percent\":100,\"region\":[40,30,128,96],\"samples\":16}");
    double here = mcp_t_window_diff(&part, &full, 40, 30), there = mcp_t_window_diff(&part, &full, 62, 30);
    CHECK(part.w == 128 && part.h == 96 && here < 5 && there > 3 * here, "region: o recorte em 1:1 (%d x %d, diferença %.2f; deslocado %.2f) %s",
          part.w, part.h, here, there, part.text);
    McpShot big = mcp_t_shoot(&h, "{\"resolution\":[16000,12000],\"percent\":100,\"region\":[7900,5900,200,150],\"samples\":2}");
    CHECK(big.w == 200 && big.h == 150, "region numa imagem de 192 MP: só o recorte (%d x %d) %s", big.w, big.h, big.text);
    free(big.rgba);
    // depth of field, written through the Data API
    free(mcp_t_tool(&h, "set_data",
                    "{\"values\":{\"" CAMP("dof.use_dof") "\":true,\"" CAMP("dof.focus_distance") "\":1,\"" CAMP("dof.aperture_fstop") "\":0.1}}", &e));
    McpShot soft = mcp_t_shoot(&h, "{\"resolution\":[320,240],\"percent\":100,\"samples\":16,\"max_size\":320}");
    double sharp_d = mcp_t_detail(&full, 40, 60, 280, 180), soft_d = mcp_t_detail(&soft, 40, 60, 280, 180);
    CHECK(sharp_d > 0 && soft_d >= 0 && soft_d < 0.4 * sharp_d, "o desfoque muda o render: detalhe %.2f sem, %.2f com f/0.1 focado a 1 m", sharp_d,
          soft_d);
    free(soft.rgba);
    free(part.rgba);
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"" CAMP("dof.use_dof") "\":false}}", &e));
    // another camera, chosen for this render only
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Lado\",\"location\":[0,-6,0],\"rotation\":[90,0,90]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.camera\":\"Cam\"}}", &e));
    McpShot other = mcp_t_shoot(&h, "{\"resolution\":[320,240],\"percent\":100,\"camera\":\"Lado\",\"samples\":4,\"max_size\":320}");
    CHECK(other.rgba && mcp_t_window_diff(&other, &full, 0, 0) > 8 && strstr(other.text, "Lado") && strcmp(s.camera, "Cam") == 0,
          "camera: renderiza por outra sem trocar a da cena (%.2f) %s", mcp_t_window_diff(&other, &full, 0, 0), other.text);
    free(other.rgba);
    // a frame: the camera keyed away, the scene left as it was
    free(mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Cam\",\"frame\":1,\"location\":[0,-6,0]}", &e));
    free(mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Cam\",\"frame\":20,\"location\":[0,-6,20]}", &e));
    free(mcp_t_tool(&h, "set_frame", "{\"frame\":1}", &e));
    int cam = mcp_t_find(&s, "Cam"), undos = g_mcp_undos;
    s.objects[cam].loc.x = 0.001f; // a change not keyed: it stays
    vec3 loc = s.objects[cam].loc;
    McpShot late = mcp_t_shoot(&h, "{\"resolution\":[320,240],\"percent\":100,\"frame\":20,\"samples\":4,\"max_size\":320}");
    CHECK(late.rgba && mcp_t_window_diff(&late, &full, 0, 0) > 8 && s.frame_current == 1 && memcmp(&loc, &s.objects[cam].loc, sizeof loc) == 0 &&
              g_mcp_undos == undos,
          "frame: renderiza o quadro 20; a cena fica no 1, como estava (%.2f) %s", mcp_t_window_diff(&late, &full, 0, 0), late.text);
    free(late.rgba);
    // the light: energy and temperature change the picture
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"light\",\"name\":\"Lamp\",\"light_type\":\"AREA\",\"location\":[0,0,0],"
                                         "\"rotation\":[90,0,0],\"energy\":100}",
                    &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_color\":[0,0,0],\"" LAMP("size") "\":3}}", &e));
    const char* lit = "{\"resolution\":[96,72],\"percent\":100,\"samples\":8,\"max_size\":96}";
    McpShot l1 = mcp_t_shoot(&h, lit);
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"" LAMP("exposure") "\":-3}}", &e));
    McpShot l2 = mcp_t_shoot(&h, lit);
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"" LAMP("exposure") "\":0,\"" LAMP("use_temperature") "\":true,\"" LAMP("temperature") "\":2000}}", &e));
    McpShot l3 = mcp_t_shoot(&h, lit);
    CHECK(mcp_t_mean(&l1, 0) > 1.6 * mcp_t_mean(&l2, 0) && mcp_t_mean(&l2, 0) >= 0 &&
              mcp_t_mean(&l3, 0) > 1.5 * mcp_t_mean(&l3, 2) && mcp_t_mean(&l1, 0) < 1.1 * mcp_t_mean(&l1, 2),
          "a luz muda o render: exposição (%.1f -> %.1f) e temperatura (R %.1f, B %.1f)", mcp_t_mean(&l1, 0), mcp_t_mean(&l2, 0),
          mcp_t_mean(&l3, 0), mcp_t_mean(&l3, 2));
    // denoise: closer to the converged picture than the same samples without it (where the denoiser exists)
    McpShot ref = mcp_t_shoot(&h, "{\"resolution\":[160,120],\"percent\":100,\"max_size\":160,\"samples\":512}");
    McpShot noisy = mcp_t_shoot(&h, "{\"resolution\":[160,120],\"percent\":100,\"max_size\":160,\"samples\":2}");
    McpShot clean = mcp_t_shoot(&h, "{\"resolution\":[160,120],\"percent\":100,\"max_size\":160,\"samples\":2,\"denoise\":true,\"time_limit\":300}");
    double dn = mcp_t_window_diff(&noisy, &ref, 0, 0), dc = mcp_t_window_diff(&clean, &ref, 0, 0);
    bool unavailable = strstr(clean.text, "denoise failed") != NULL;
    CHECK(clean.rgba && (unavailable || (strstr(clean.text, "denoised") && dc < 0.7 * dn)), "denoise: perto do render convergido (%.2f -> %.2f) %s",
          dn, dc, clean.text);
    CHECK(strstr(clean.text, "window blocked"), "a resposta diz quanto a janela parou: %s", clean.text);
    free(ref.rgba);
    free(noisy.rgba);
    free(clean.rgba);
    free(l1.rgba);
    free(l2.rgba);
    free(l3.rgba);
    free(full.rgba);
    // the largest picture of one call (4K) over a scene of ~0.3 million triangles: it renders, and says what it cost
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"sphere\",\"name\":\"Densa\",\"segments\":512,\"rings\":320}", &e));
    CHECK(mcp_t_find(&s, "Densa") >= 0, "a esfera densa");
    McpShot uhd = mcp_t_shoot(&h, "{\"resolution\":[3840,2160],\"percent\":100,\"samples\":1,\"max_size\":256}");
    printf("    4K: %s\n", uhd.text);
    CHECK(uhd.rgba && uhd.w == 256 && uhd.h == 144 && strstr(uhd.text, "3840 x 2160"), "4K numa chamada: %s", uhd.text);
    free(uhd.rgba);
    // limits and refusals: nothing rendered, nothing changed
    mcp_t_render_refused(&h, "{\"resolution\":[8000,8000],\"percent\":100}", "region");
    mcp_t_render_refused(&h, "{\"resolution\":[3000,2000],\"percent\":100,\"denoise\":true}", "region");
    mcp_t_render_refused(&h, "{\"resolution\":[320,240],\"percent\":100,\"region\":[300,0,64,64]}", "region");
    mcp_t_render_refused(&h, "{\"region\":[0,0,64]}", "region");
    mcp_t_render_refused(&h, "{\"resolution\":[20000,100]}", "resolution");
    mcp_t_render_refused(&h, "{\"samples\":100000}", "samples");
    mcp_t_render_refused(&h, "{\"percent\":0}", "percent");
    mcp_t_render_refused(&h, "{\"max_size\":100000}", "max_size");
    mcp_t_render_refused(&h, "{\"time_limit\":100000}", "time_limit");
    mcp_t_render_refused(&h, "{\"frame\":1.5}", "frame");
    mcp_t_render_refused(&h, "{\"camera\":\"Barra0\"}", "camera");
    mcp_t_render_refused(&h, "{\"camera\":\"Nada\"}", "camera");
    scene_clear(&s);
}

void test_mcp_camera_all(void) {
    test_mcp_camera_data();
    test_mcp_render_image();
}
