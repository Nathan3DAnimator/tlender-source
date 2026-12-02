// Thin film of the Principled BSDF (A4): the interference color against Cycles 5.1
// (tests/data/thinfilm/cycles_thinfilm.txt, tools/cycles_thinfilm.py) on the CPU and on the GPU, and a soap bubble.
// Included by test_core.c (shares CHECK, cpu_image, gpu_image, region_mean, rt_sock).

typedef struct TfRef {
    char name[64];
    float angle;
    float rgb[3];
} TfRef;

static int tf_read_refs(TfRef* refs, int cap) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/data/thinfilm/cycles_thinfilm.txt", TLENDER_SOURCE_DIR);
    FILE* f = tl_fopen(path, "r");
    CHECK(f != NULL, "referências do Cycles: %s", path);
    if (!f) return 0;
    char line[256];
    int n = 0;
    while (fgets(line, sizeof line, f) && n < cap) {
        if (line[0] == '#') continue;
        TfRef* r = &refs[n];
        char key[96];
        if (sscanf(line, "%95s %f %f %f", key, &r->rgb[0], &r->rgb[1], &r->rgb[2]) != 4) continue;
        char* at = strchr(key, '@');
        if (!at) continue;
        *at = '\0';
        snprintf(r->name, sizeof r->name, "%s", key);
        r->angle = (float)atof(at + 1);
        n++;
    }
    fclose(f);
    return n;
}

// The scene of tools/cycles_thinfilm.py: a white World, a black floor 1 m below and `bounces` of every kind.
static void tf_scene(Scene* s, int bounces) {
    empty_scene(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 1.0f;
    s->render.world_strength = 1.0f;
    s->render.max_bounces = s->render.diffuse_bounces = s->render.glossy_bounces = s->render.transmission_bounces = bounces;
    s->render.transparent_bounces = bounces;
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, -1));
    s->objects[fl].scale = v3(500, 500, 1);
    int m = scene_add_material(s, "Preto");
    NodeTree* t = s->materials[m].tree;
    int out = nodetree_output_node(t), dif = nadd(t, NODE_BSDF_DIFFUSE);
    nset(t, dif, 0, 0.0f, 0.0f, 0.0f);
    nlink(t, dif, 0, out, 0); // instead of the Principled: nothing comes back from the floor
    rt_slot(s, fl, m);
}

// kind: 0 opaque (the specular layer over black), 1 glass (IOR 1.5), 2 bubble (IOR 1)
static int tf_material(Scene* s, int kind, float thickness, float film_ior) {
    int m = scene_add_material(s, "Filme");
    NodeTree* t = s->materials[m].tree;
    int p = nodetree_surface_principled(t);
    CHECK(p >= 0, "thin film: material Principled");
    if (p < 0) return m;
    Node* n = &t->nodes[p];
    float base = kind == 0 ? 0.0f : 1.0f;
    int k = rt_sock(n->type, "Base Color");
    n->in[k][0] = n->in[k][1] = n->in[k][2] = base;
    n->in[rt_sock(n->type, "Roughness")][0] = 0.0f;
    n->in[rt_sock(n->type, "Transmission Weight")][0] = kind == 0 ? 0.0f : 1.0f;
    n->in[rt_sock(n->type, "IOR")][0] = kind == 2 ? 1.0f : 1.5f;
    n->in[rt_sock(n->type, "Thin Film Thickness")][0] = thickness;
    n->in[rt_sock(n->type, "Thin Film IOR")][0] = film_ior;
    return m;
}

// The orthographic camera of the script: `angle` degrees from the normal in the XZ plane, looking at target.
static RenderCamera tf_camera(float angle_deg, bool below, float half, float dist, vec3 target, int res) {
    RenderCamera c;
    memset(&c, 0, sizeof c);
    float a = TL_DEG2RAD(angle_deg), sn = sinf(a), cs = cosf(a);
    float up = below ? -1.0f : 1.0f;
    c.pos = v3(target.x + sn * dist, target.y, target.z + up * cs * dist);
    c.fwd = v3(-sn, 0, -up * cs);
    c.up = v3(0, 1, 0);
    c.right = v3_cross(c.fwd, c.up);
    c.half_w = c.half_h = half;
    c.ortho = true;
    c.width = c.height = res;
    return c;
}

static const char* k_tf_kind[3] = { "opaque", "glass", "bubble" };

typedef struct TfStats {
    double sum[2];
    double worst[2];
    int n[2];
} TfStats;

static void tf_case(const TfRef* refs, int nref, int kind, float thickness, float film_ior, float angle, bool below, TfStats* st) {
    char name[64];
    snprintf(name, sizeof name, "film_%s%s_t%d_n%g", k_tf_kind[kind], below ? "_below" : "", (int)thickness, film_ior);
    const TfRef* r = NULL;
    for (int i = 0; i < nref && !r; i++)
        if (strcmp(refs[i].name, name) == 0 && fabsf(refs[i].angle - angle) < 1e-3f) r = &refs[i];
    CHECK(r != NULL, "thin film: referência %s@%g", name, angle);
    if (!r) return;
    static Scene s;
    tf_scene(&s, 8);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(50, 50, 1);
    rt_slot(&s, pl, tf_material(&s, kind, thickness, film_ior));
    RenderCamera cam = tf_camera(angle, below, 0.05f, 0.5f, v3(0, 0, 0), 8);
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev ? gpu_image(&s, &cam, 64, NULL) : cpu_image(&s, &cam, 64);
        if (!img) continue;
        float m[3];
        region_mean(img, 8, 0, 0, 8, 8, m);
        free(img);
        double e = 0.0;
        for (int k = 0; k < 3; k++) e = fmax(e, fabs((double)m[k] - r->rgb[k]));
        st->sum[dev] += e;
        st->n[dev]++;
        if (e > st->worst[dev]) st->worst[dev] = e;
        // without a film the Fresnel is the plain one: tight; with it, the limit of the spectral fit (see the note)
        double tol = thickness <= 0.1f ? 0.003 : 0.025;
        CHECK(e <= tol, "thin film: %s@%g (%s): %.4f %.4f %.4f, Cycles %.4f %.4f %.4f (erro %.4f)", name, angle, dev ? "GPU" : "CPU",
              m[0], m[1], m[2], r->rgb[0], r->rgb[1], r->rgb[2], e);
    }
    scene_clear(&s);
}

static void tf_bubble(const TfRef* refs, int nref, float thickness) {
    char name[64];
    snprintf(name, sizeof name, "bubble_sphere_t%d", (int)thickness);
    const TfRef* r = NULL;
    for (int i = 0; i < nref && !r; i++)
        if (strcmp(refs[i].name, name) == 0) r = &refs[i];
    CHECK(r != NULL, "thin film: referência %s", name);
    if (!r) return;
    static Scene s;
    tf_scene(&s, 12);
    int sp = scene_add_uv_sphere(&s, 64, 32, 1.0f, v3(0, 0, 1.5f));
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    rt_slot(&s, sp, tf_material(&s, 2, thickness, 1.33f));
    RenderCamera cam = tf_camera(0.0f, false, 1.25f, 2.5f, v3(0, 0, 1.5f), 64);
    float m[2][3] = { { 0 } };
    bool have[2] = { false, false };
    for (int dev = 0; dev < 2; dev++) {
        float* img = dev ? gpu_image(&s, &cam, 256, NULL) : cpu_image(&s, &cam, 256);
        if (!img) continue;
        region_mean(img, 64, 0, 0, 64, 64, m[dev]);
        free(img);
        have[dev] = true;
        double e = 0.0;
        for (int k = 0; k < 3; k++) e = fmax(e, fabs((double)m[dev][k] - r->rgb[k]));
        printf("  bolha de sabão %d nm (%s): %.4f %.4f %.4f, Cycles %.4f %.4f %.4f (erro %.4f)\n", (int)thickness, dev ? "GPU" : "CPU",
               m[dev][0], m[dev][1], m[dev][2], r->rgb[0], r->rgb[1], r->rgb[2], e);
        CHECK(e <= 0.004, "thin film: bolha de sabão %d nm (%s) a até 0,004 do Cycles (erro %.4f)", (int)thickness, dev ? "GPU" : "CPU", e);
    }
    if (have[0] && have[1]) {
        double d = 0.0;
        for (int k = 0; k < 3; k++) d = fmax(d, fabs((double)m[0][k] - m[1][k]));
        CHECK(d <= 0.0015, "thin film: bolha de sabão %d nm, CPU x GPU (diferença %.5f)", (int)thickness, d);
    }
    scene_clear(&s);
}

static void test_thinfilm_all(void) {
    printf("== Thin film do Principled contra o Cycles 5.1 (A4) ==\n");
    static TfRef refs[128];
    int n = tf_read_refs(refs, 128);
    if (!n) return;
    TfStats st;
    memset(&st, 0, sizeof st);
    const float thick[5] = { 0, 150, 300, 450, 600 }, ang[3] = { 0, 45, 70 };
    for (int kind = 0; kind < 3; kind++)
        for (int t = 0; t < 5; t++)
            for (int a = 0; a < 3; a++) tf_case(refs, n, kind, thick[t], 1.33f, ang[a], false, &st);
    for (int a = 0; a < 3; a++) {
        tf_case(refs, n, 1, 400, 1.8f, ang[a], false, &st);
        tf_case(refs, n, 2, 400, 1.8f, ang[a], false, &st);
        tf_case(refs, n, 2, 300, 1.33f, ang[a], true, &st);
        tf_case(refs, n, 1, 300, 1.33f, ang[a], true, &st);
    }
    for (int dev = 0; dev < 2; dev++)
        if (st.n[dev]) {
            double mean = st.sum[dev] / st.n[dev];
            printf("  %s: %d casos, erro médio %.4f, pior %.4f\n", dev ? "GPU" : "CPU", st.n[dev], mean, st.worst[dev]);
            CHECK(mean <= 0.006, "thin film: erro médio contra o Cycles (%s) %.4f", dev ? "GPU" : "CPU", mean);
        }
    tf_bubble(refs, n, 300);
    tf_bubble(refs, n, 500);
}
