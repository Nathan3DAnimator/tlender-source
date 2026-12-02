// TLENDER_SMOKE=texgpu in the running program: the Texture Graph's wall (10 nodes: Perlin, bricks, levels, blur,
// multiply, normal from height, uniform color, blend by a mask, two outputs) at 8192 x 8192 (TLENDER_TEXGPU_SIZE)
// live in a cube's material (base color and, through a Normal Map, the normal), the 3D view in Material Preview. The
// frame time is measured with the graph still, then with Perlin's contrast changing every frame on the GPU (Perlin
// and everything after it made again: texgraph_live_gpu.h); then one update on the CPU (the GPU hooks off,
// texgraph_live_sync). The GPU frames read nothing back (image_gpu_sync_count); the texels the GPU made for one value
// equal the CPU's for it.
// Ends "texgpu: OK" or "texgpu: FALHOU".
#include "texgraph_gpu.h"
#include "texgraph_live_gpu.h"

#define TGS_WARM 150   // frames for the Material Preview's pipelines and the first loads
#define TGS_STILL 90
#define TGS_ANIM 120

static void tgs_wall(NodeTree* t, int* oc, int* on, int* perlin_out) {
    nodetree_init(t);
    int perlin = nodetree_add_node(t, texnode_kernel_type("perlin_noise"), -800, 0);
    int bricks = nodetree_add_node(t, texnode_kernel_type("pattern_bricks"), -800, 300);
    int levels = nodetree_add_node(t, texnode_kernel_type("levels"), -550, 0);
    int blur = nodetree_add_node(t, texnode_kernel_type("blur"), -550, 300);
    int mul = nodetree_add_node(t, TEXG_NODE_BLEND, -300, 150);
    int nrm = nodetree_add_node(t, texnode_kernel_type("normal_from_height"), -50, 300);
    int uni = nodetree_add_node(t, TEXG_NODE_UNIFORM, -300, -200);
    int mix = nodetree_add_node(t, TEXG_NODE_BLEND, -50, 0);
    *oc = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 0);
    *on = nodetree_add_node(t, TEXG_NODE_OUTPUT, 200, 300);
    *perlin_out = perlin;
    t->nodes[perlin].in[texnode_param_socket(t->nodes[perlin].type, "scale")][0] = 6.0f;
    t->nodes[levels].in[texnode_param_socket(t->nodes[levels].type, "in_low")][0] = 0.2f;
    t->nodes[levels].in[texnode_param_socket(t->nodes[levels].type, "in_high")][0] = 0.8f;
    t->nodes[blur].in[texnode_param_socket(t->nodes[blur].type, "radius")][0] = 2.0f;
    t->nodes[mul].in[3][0] = TGBL_MULTIPLY, t->nodes[mul].in[4][0] = 0.8f;
    t->nodes[uni].in[0][0] = 1.0f;
    t->nodes[uni].in[1][0] = 0.55f, t->nodes[uni].in[1][1] = 0.30f, t->nodes[uni].in[1][2] = 0.20f, t->nodes[uni].in[1][3] = 1.0f;
    t->nodes[mix].in[3][0] = TGBL_COPY, t->nodes[mix].in[4][0] = 1.0f;
    t->nodes[*oc].in[1][0] = TEXG_USE_BASECOLOR;
    t->nodes[*on].in[1][0] = TEXG_USE_NORMAL;
    nodetree_link(t, perlin, 0, levels, 0), nodetree_link(t, bricks, 0, blur, 0), nodetree_link(t, levels, 0, mul, 0);
    nodetree_link(t, blur, 0, mul, 1), nodetree_link(t, mul, 0, nrm, 0), nodetree_link(t, uni, 0, mix, 0);
    nodetree_link(t, mul, 0, mix, 1), nodetree_link(t, levels, 0, mix, 2), nodetree_link(t, mix, 0, *oc, 0);
    nodetree_link(t, nrm, 0, *on, 0);
}

static int tgs_cmp(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static bool texgpu_step(App* app, int step) {
    static int bad, perlin, csock, size, syncs0, phase_start;
    static double last, ms[TGS_ANIM + 8], gpu_sum, still_ms, anim_ms, cpu_ms;
    static char key_c[TL_IMAGE_PATH_LEN], key_n[TL_IMAGE_PATH_LEN];
    static uint32_t sample[1024], sample_n[1024];
    Scene* s = &app->scene;
    double now = tl_time_seconds();
    double dt = (now - last) * 1000.0;
    last = now;
    TexGraph* g = texgraph_at(s, texgraph_find(s, "SmokeGpu"));
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        const char* env = getenv("TLENDER_TEXGPU_SIZE");
        size = env && atoi(env) >= 64 ? atoi(env) : 8192;
        if (!texgraph_live_gpu()) {
            sm_log("texgpu: o grafo de texturas na GPU não está instalado (sem GPU ou TLENDER_TEXGRAPH_GPU=0)");
            bad++;
        }
        app_add_primitive(app, PRIM_CUBE);
        int cube = s->object_count - 1;
        int mi = scene_add_material(s, "SmokeTexGpu");
        if (mi >= 0) object_set_material(&s->objects[cube], mi);
        int gi = texgraph_new(s, "SmokeGpu");
        g = texgraph_at(s, gi);
        int oc = -1, on = -1;
        if (g) {
            tgs_wall(g->tree, &oc, &on, &perlin);
            g->size = size;
            g->view_size = -1; // the viewport shows it at its size ("igual")
            csock = texnode_param_socket(g->tree->nodes[perlin].type, "contrast");
            char id[64];
            texgraph_output_id(g->tree, oc, id, sizeof id);
            texgraph_image_key(g->name, id, key_c, sizeof key_c);
            texgraph_output_id(g->tree, on, id, sizeof id);
            texgraph_image_key(g->name, id, key_n, sizeof key_n);
        }
        NodeTree* mt = mi >= 0 ? s->materials[mi].tree : NULL;
        int bsdf = -1;
        for (int i = 0; mt && i < mt->node_count; i++)
            if (mt->nodes[i].type == NODE_BSDF_PRINCIPLED) bsdf = i;
        int tc = mt ? nodetree_add_node(mt, NODE_TEX_IMAGE, -500, 200) : -1;
        int tn = mt ? nodetree_add_node(mt, NODE_TEX_IMAGE, -500, -200) : -1;
        int nm = mt ? nodetree_add_node(mt, NODE_NORMAL_MAP, -250, -200) : -1;
        if (tc >= 0 && tn >= 0 && nm >= 0 && bsdf >= 0) {
            snprintf(mt->nodes[tc].image, sizeof mt->nodes[tc].image, "%s", key_c);
            snprintf(mt->nodes[tn].image, sizeof mt->nodes[tn].image, "%s", key_n);
            nodetree_link(mt, tc, 0, bsdf, 0);
            nodetree_link(mt, tn, 0, nm, 1);
            int nsock = -1;
            const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
            for (int k = 0; d && k < d->nin; k++)
                if (strcmp(d->in[k].name, "Normal") == 0) nsock = k;
            if (nsock >= 0) nodetree_link(mt, nm, 0, bsdf, nsock);
        } else
            bad++;
        imagelib_sync(s);
        double t0 = tl_time_seconds();
        const TlImage* a = image_cache_get(key_c);
        const TlImage* b = image_cache_get(key_n);
        sm_log("texgpu: grafo %dx%d no material (cor e normal), primeira carga %.0f ms (%s, %s)", size, size, (tl_time_seconds() - t0) * 1000.0,
               a && a->texels ? "ok" : (a ? a->error : "-"), b && b->texels ? "ok" : (b ? b->error : "-"));
        if (!a || !a->texels || !b || !b->texels) bad++;
        app->view.shading = VP_MATERIAL;
        return true;
    }
    if (!g) {
        sm_log("texgpu: FALHOU (o grafo sumiu)");
        return false;
    }
    int at = step - 1;
    if (at < TGS_WARM) return true;
    at -= TGS_WARM;
    if (at < TGS_STILL) { // the graph still
        if (at > 0) ms[at - 1] = dt;
        if (at == TGS_STILL - 1) {
            qsort(ms, TGS_STILL - 1, sizeof ms[0], tgs_cmp);
            still_ms = ms[(TGS_STILL - 1) / 2];
            sm_log("texgpu: grafo parado: quadro mediano %.2f ms (%.0f FPS)", still_ms, 1000.0 / still_ms);
            syncs0 = image_gpu_sync_count();
            gpu_sum = 0;
        }
        return true;
    }
    at -= TGS_STILL;
    if (at < TGS_ANIM) { // animated on the GPU: Perlin's contrast every frame (and what comes after it)
        if (at > 0) ms[at - 1] = dt;
        g->tree->nodes[perlin].in[csock][0] = 0.3f * sinf((float)at * 0.21f);
        TexGraphGpuStats st;
        texgraph_gpu_stats(texgraph_live_gpu(), &st);
        if (at > 1) gpu_sum += st.gpu_ms;
        if (at == TGS_ANIM - 1) {
            qsort(ms, TGS_ANIM - 1, sizeof ms[0], tgs_cmp);
            anim_ms = ms[(TGS_ANIM - 1) / 2];
            int syncs = image_gpu_sync_count() - syncs0;
            TexGraphLiveGpuStats ls;
            texgraph_live_gpu_stats(&ls);
            bool ok = syncs == 0 && ls.touched > 0 && ls.failed == 0 && ls.touched >= 2 * (ls.graphs - 1); // both outputs, every time
            if (!ok) bad++;
            sm_log("texgpu: animado na GPU: quadro mediano %.2f ms (%.0f FPS; parado %.0f FPS), avaliação na GPU %.2f ms por quadro, %d leituras "
                   "de volta para a CPU, %d imagens atualizadas na GPU (%d com tamanho novo, %d avaliações recusadas, %d avaliações, %.1f nodes refeitos por avaliação)%s",
                   anim_ms, 1000.0 / anim_ms, 1000.0 / still_ms, gpu_sum / (TGS_ANIM - 2), syncs, ls.touched, ls.reloaded, ls.failed, ls.graphs, ls.graphs ? (double)ls.nodes_run / ls.graphs : 0.0, ok ? "" : "  ERRADO");
            // the texels the GPU made for the last frame's value (this frame's was set just now), read back once (as a
            // CPU renderer reads them)
            const TlImage* im = image_cache_get(key_c);
            const uint32_t* tx = im && im->width == size && im->height == size ? image_texels(im, IMAGE_TEXELS_ASSOCIATED) : NULL;
            for (int k = 0; k < 1024; k++) sample[k] = tx ? tx[((size_t)k * 2654435761u) % ((size_t)size * size)] : 0;
            const TlImage* imn = image_cache_get(key_n);
            const uint32_t* txn = imn && imn->width == size && imn->height == size ? image_texels(imn, IMAGE_TEXELS_ASSOCIATED) : NULL; // of that size only
            for (int k = 0; k < 1024; k++) sample_n[k] = txn ? txn[((size_t)k * 2654435761u) % ((size_t)size * size)] : 0;
            texgraph_live_set_gpu(NULL, NULL); // the CPU's way now (the renderers read the cache's texels again)
            image_set_gpu_hooks(NULL, NULL);
            phase_start = step;
        }
        return true;
    }
    at -= TGS_ANIM;
    if (at == 0) { // the CPU's way (as before): one update of the image, inline at the graph's size (texgraph_live_sync)
        g->tree->nodes[perlin].in[csock][0] = 0.3f * sinf((float)(TGS_ANIM - 2) * 0.21f); // the sampled GPU value
        double t0 = tl_time_seconds();
        texgraph_live_sync(s);
        cpu_ms = (tl_time_seconds() - t0) * 1000.0;
        const TlImage* im = image_cache_get(key_c);
        const uint32_t* tx = im && im->width == size && im->height == size ? image_texels(im, IMAGE_TEXELS_ASSOCIATED) : NULL;
        int worst = 0;
        for (int k = 0; tx && k < 1024; k++) {
            uint32_t c = tx[((size_t)k * 2654435761u) % ((size_t)size * size)];
            for (int ch = 0; ch < 4; ch++) {
                int d = abs((int)((c >> (8 * ch)) & 255u) - (int)((sample[k] >> (8 * ch)) & 255u));
                worst = d > worst ? d : worst;
            }
        }
        const TlImage* imn = image_cache_get(key_n);
        const uint32_t* txn = imn && imn->width == size && imn->height == size ? image_texels(imn, IMAGE_TEXELS_ASSOCIATED) : NULL; // of that size only
        int worst_n = 0;
        for (int k = 0; txn && k < 1024; k++) {
            uint32_t c = txn[((size_t)k * 2654435761u) % ((size_t)size * size)];
            for (int ch = 0; ch < 4; ch++) {
                int d = abs((int)((c >> (8 * ch)) & 255u) - (int)((sample_n[k] >> (8 * ch)) & 255u));
                worst_n = d > worst_n ? d : worst_n;
            }
        }
        bool ok = tx && txn && worst <= 1 && worst_n <= 1;
        if (!ok) bad++;
        sm_log("texgpu: na CPU uma atualização da imagem leva %.0f ms (a GPU refaz o grafo a cada quadro: %.0fx)", cpu_ms, cpu_ms / (gpu_sum / (TGS_ANIM - 2)));
        sm_log("texgpu: texels da GPU x da CPU no mesmo valor: diferença máxima %d/255 (cor) e %d/255 (normal) em 1024 pixels%s", worst, worst_n, ok ? "" : "  ERRADO");
        texgraph_live_gpu_shutdown(); // the GPU's way back (installed again: its hooks too)
        texgraph_live_gpu_install(app->vk.gpu, app->vk.device, app->vk.queue, app->vk.queue_family);
        (void)phase_start;
        (void)anim_ms;
    }
    app->view.shading = VP_SOLID;
    sm_log(bad ? "texgpu: FALHOU (%d coisa(s) fora do esperado)" : "texgpu: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
