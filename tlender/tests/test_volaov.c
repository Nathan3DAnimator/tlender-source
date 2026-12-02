// The Volume pass (S36): what the media seen from the camera emit and scatter, apart from the rest of the image, on the
// CPU and on the GPU; the image recomposed from the passes against a render of the changed scene.
// Included by test_core.c after test_lighting.c (shares lt_channels, mat_new, nadd, nlink, cam_down, region_mean).
#include "render_layers.h"

// A floor lit by a point light, and a cube of medium over its middle; the camera looks down at both.
static int va_scene(Scene* s, bool pass) {
    empty_scene(s);
    scene_colls_default(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.05f;
    s->render.max_bounces = 0; // direct light only: the surfaces get nothing from the medium
    s->render.volume_bounces = 0;
    int fl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[fl].scale = v3(6, 6, 1);
    int li = scene_add_light_type(s, v3(0, 0, 6), LIGHT_POINT);
    s->objects[li].light_power_w = 2000.0f;
    s->objects[li].light_radius = 0.0f;
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 1.5f));
    s->objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    int m = mat_new(s, "Meio");
    nadd(s->materials[m].tree, NODE_OUTPUT_MATERIAL);
    object_set_material(&s->objects[cube], m);
    ViewLayers* vl = view_layers_ensure(s);
    if (vl) vl->pass_volume = pass;
    return m;
}

typedef struct VaImg {
    float* img;
    float* ch;
    LightAovMap map;
    bool ok;
} VaImg;

static VaImg va_render(Scene* s, const RenderCamera* cam, int spp, bool gpu) {
    VaImg r;
    memset(&r, 0, sizeof r);
    r.ok = lt_channels(s, cam, spp, gpu, false, &r.img, &r.ch, &r.map);
    return r;
}
static void va_free(VaImg* r) {
    free(r->img), free(r->ch);
    memset(r, 0, sizeof *r);
}

static void test_volaov_all(void) {
    printf("== Passe de Volume (S36) ==\n");
    static Scene s;
    const int W = 48, H = 48;
    size_t px = (size_t)W * H;
    RenderCamera cam = cam_down(v3(0, 0, 5), 1.5f, W, H); // the cube covers the middle third
    const int C0 = 18, C1 = 30; // well inside the cube's footprint; the corners of the image see the floor only
    for (int dev = 0; dev < 2; dev++) {
        bool gpu = dev == 1;
        const char* dn = gpu ? "GPU" : "CPU";
        if (gpu && !g_gpu_ok) continue;
        // an emitting medium (the explosion): emission 0.5 per meter over 1 m
        int m = va_scene(&s, true);
        NodeTree* t = s.materials[m].tree;
        int em = nadd(t, NODE_EMISSION);
        nset(t, em, 0, 1.0f, 0.5f, 0.1f);
        t->nodes[em].in[1][0] = 0.5f;
        nlink(t, em, 0, 0, 1);
        VaImg a = va_render(&s, &cam, 64, gpu);
        CHECK(a.ok && a.ch && a.map.count == 0, "volaov (%s): render com o passe (canais de luz: %d)", dn, a.map.count);
        if (!a.ok || !a.ch) {
            va_free(&a);
            scene_clear(&s);
            continue;
        }
        const float* vol = a.ch; // no light channels: the Volume pass is the first
        float in_v[3], out_v[3], in_c[3], out_c[3];
        region_mean(vol, W, C0, C0, C1, C1, in_v);
        region_mean(vol, W, 0, 0, 8, 8, out_v);
        region_mean(a.img, W, C0, C0, C1, C1, in_c);
        region_mean(a.img, W, 0, 0, 8, 8, out_c);
        printf("  %s: emissão: no cubo imagem %.4f %.4f %.4f, volume %.4f %.4f %.4f; fora imagem %.4f, volume %.6f\n", dn, in_c[0], in_c[1], in_c[2],
               in_v[0], in_v[1], in_v[2], out_c[0], out_v[0]);
        CHECK(fabsf(in_v[0] - 0.5f) < 0.02f && fabsf(in_v[1] - 0.25f) < 0.01f && fabsf(in_v[2] - 0.05f) < 0.005f,
              "volaov (%s): o passe é a emissão do meio (0,5 0,25 0,05 em 1 m): %.4f %.4f %.4f", dn, in_v[0], in_v[1], in_v[2]);
        CHECK(out_v[0] == 0.0f && out_v[1] == 0.0f && out_v[2] == 0.0f && out_c[0] > 0.05f, "volaov (%s): fora do meio o passe é zero e a imagem não", dn);
        double under = 0.0;
        for (size_t i = 0; i < px * 3; i++) under = fmax(under, (double)vol[i] - a.img[i]);
        CHECK(under < 1e-4, "volaov (%s): o passe nunca passa da imagem (%.6f)", dn, under);
        // the same render without the pass: the same image
        ViewLayers* vl = view_layers_ensure(&s);
        vl->pass_volume = false;
        VaImg b = va_render(&s, &cam, 64, gpu);
        double same = 0.0;
        for (size_t i = 0; b.ok && i < px * 3; i++) same = fmax(same, fabs((double)a.img[i] - b.img[i]));
        CHECK(b.ok && !b.ch && same < 1e-5, "volaov (%s): sem o passe não há canal e a imagem é a mesma (diferença %.7f)", dn, same);
        va_free(&b);
        // recomposing: the emission twice as strong, from the passes, against rendering it again
        t->nodes[em].in[1][0] = 1.0f;
        VaImg c2 = va_render(&s, &cam, 64, gpu);
        float comp[3], ref[3];
        double sum[3] = { 0, 0, 0 };
        for (int y = C0; y < C1; y++)
            for (int x = C0; x < C1; x++)
                for (int k = 0; k < 3; k++) {
                    size_t i = ((size_t)y * W + x) * 3 + k;
                    sum[k] += (double)a.img[i] - vol[i] + 2.0 * vol[i];
                }
        for (int k = 0; k < 3; k++) comp[k] = (float)(sum[k] / ((double)(C1 - C0) * (C1 - C0)));
        if (c2.ok) region_mean(c2.img, W, C0, C0, C1, C1, ref);
        bool close = c2.ok;
        for (int k = 0; close && k < 3; k++) close = fabsf(comp[k] - ref[k]) <= 0.02f * fmaxf(ref[k], 0.05f);
        CHECK(close, "volaov (%s): explosão 2x mais forte pelos passes = renderizada de novo: %.4f %.4f %.4f x %.4f %.4f %.4f", dn, comp[0], comp[1],
              comp[2], ref[0], ref[1], ref[2]);
        va_free(&c2);
        va_free(&a);
        scene_clear(&s);
        // a scattering medium (smoke): the light it scatters toward the camera is in the pass
        m = va_scene(&s, true);
        t = s.materials[m].tree;
        int sc = nadd(t, NODE_VOLUME_SCATTER);
        nset(t, sc, 0, 1.0f, 1.0f, 1.0f);
        t->nodes[sc].in[1][0] = 1.0f;
        nlink(t, sc, 0, 0, 1);
        VaImg d = va_render(&s, &cam, 256, gpu);
        if (d.ok && d.ch) {
            region_mean(d.ch, W, C0, C0, C1, C1, in_v);
            region_mean(d.ch, W, 0, 0, 8, 8, out_v);
            region_mean(d.img, W, C0, C0, C1, C1, in_c);
            printf("  %s: fumaça: no cubo imagem %.4f, volume %.4f; fora volume %.6f\n", dn, in_c[0], in_v[0], out_v[0]);
            CHECK(in_v[0] > 0.01f && in_v[0] < in_c[0] && out_v[0] == 0.0f, "volaov (%s): a luz espalhada pela fumaça está no passe (%.4f de %.4f)", dn,
                  in_v[0], in_c[0]);
        } else {
            CHECK(false, "volaov (%s): render da fumaça", dn);
        }
        va_free(&d);
        scene_clear(&s);
    }
}
