// Texturing (tlender_tests texturing): the block planes and copy on write, the blending modes against their formulas,
// projects and texture sets on a mesh, the layer stack (fill, paint, folders, masks, effects) composited on the CPU, the
// brushes (paint, eraser, symmetry, occlusion, projection, polygon fill, smudge, clone, picker), the undo of a stroke,
// the GPU composite against the CPU, the library, smart materials on another mesh, the .tlend v39 and the export.
#include "texbrush.h"
#include "texgpu.h"
#include "texexport.h"
#include "texio.h"
#include "texlib.h"
#include "texasset.h"
#include "texthumb.h"
#include "asset.h"
#include "texcomp.h"
#include "texpaint.h"
#include "texstore.h"
#include "texgen.h"
#include "fileio.h"

// --- helpers ---

static float tt_absmax3(const float* a, const float* b) {
    float m = 0;
    for (int i = 0; i < 3; i++) m = fmaxf(m, fabsf(a[i] - b[i]));
    return m;
}

// A cube object (Blender's, with its UVs) and a project on it at res x res.
static TexProject* tt_cube_project(Scene* s, int res, int* obj) {
    scene_init_empty(s);
    int o = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    if (obj) *obj = o;
    scene_evaluate(s, 0);
    return texproject_create(s, o, "pbr_metal_rough", res, false);
}

// The view of a camera at `eye` looking at the origin, w x h pixels (object = world: identity model).
static TexView tt_view(vec3 eye, int w, int h) {
    TexView v;
    memset(&v, 0, sizeof v);
    mat4 proj = mat4_perspective(0.8f, (float)w / h, 0.1f, 100.0f);
    mat4 view = mat4_look_at(eye, v3(0, 0, 0), v3(0, 0, 1));
    v.mvp = mat4_mul(proj, view);
    v.width = w;
    v.height = h;
    v.eye = eye;
    return v;
}

static void tt_composite_texel(Scene* s, TexProject* p, TexSet* t, int ch, int x, int y, float out[3]) {
    const TexPlane* pl = texcomp_channel(s, p, t, ch);
    float v[4] = { 0 };
    if (pl) texplane_fetch(pl, 0, x, y, v);
    memcpy(out, v, sizeof(float) * 3);
}

// --- planes ---

static void test_tex_planes(void) {
    printf("texturing: planos e blocos\n");
    float def[4] = { 0.25f, 0.5f, 0.75f, 0.0f };
    TexPlane* p = texplane_create(TPF_RGBA8, 512, 256, 2, def);
    CHECK(p && p->bw == 4 && p->bh == 2 && texplane_block_count(p) == 0, "plano 512x256 com 2 tiles: 4x2 blocos vazios");
    float v[4];
    texplane_fetch(p, 1, 300, 100, v);
    CHECK(fabsf(v[0] - 0.25f) < 1e-6f && fabsf(v[2] - 0.75f) < 1e-6f, "bloco vazio lê o valor padrão");
    float w[4] = { 1.0f, 0.0f, 0.5f, 1.0f };
    CHECK(texplane_store(p, 1, 300, 100, w) && texplane_block_count(p) == 1, "escrever um texel cria só o seu bloco");
    texplane_fetch(p, 1, 300, 100, v);
    CHECK(fabsf(v[0] - 1.0f) < 1e-6f && fabsf(v[2] - 128.0f / 255.0f) < 1e-6f && v[3] == 1.0f, "RGBA8 relido (0,5 -> 128)");
    texplane_fetch(p, 1, 301, 100, v);
    CHECK(fabsf(v[0] - 64.0f / 255.0f) < 1e-6f, "o resto do bloco novo tem o padrão");
    TexPlane* c = texplane_copy(p);
    CHECK(c && c->blocks[texplane_block_index(c, 1, 2, 0)] == p->blocks[texplane_block_index(p, 1, 2, 0)] &&
              p->blocks[texplane_block_index(p, 1, 2, 0)]->refs == 2,
          "a cópia compartilha o bloco");
    float z[4] = { 0, 0, 0, 1 };
    texplane_store(c, 1, 300, 100, z);
    texplane_fetch(p, 1, 300, 100, v);
    float vc[4];
    texplane_fetch(c, 1, 300, 100, vc);
    CHECK(v[0] == 1.0f && vc[0] == 0.0f && p->blocks[texplane_block_index(p, 1, 2, 0)]->refs == 1,
          "escrever na cópia não muda o original (cópia na escrita)");
    texplane_free(c);
    texplane_free(p);
    // every format keeps what it can hold
    int fmts[] = { TPF_R8, TPF_RG8, TPF_RGBA8, TPF_R16F, TPF_RG16F, TPF_RGBA16F, TPF_R32F };
    bool ok = true;
    for (int f = 0; f < 7; f++) {
        TexPlane* q = texplane_create(fmts[f], 128, 128, 1, def);
        float in[4] = { 0.3f, 0.6f, 0.9f, 0.4f };
        texplane_store(q, 0, 5, 7, in);
        float out[4];
        texplane_fetch(q, 0, 5, 7, out);
        float tol = texfmt_bytes(fmts[f]) <= 4 && fmts[f] != TPF_R16F && fmts[f] != TPF_RG16F && fmts[f] != TPF_R32F
                        ? 1.0f / 255.0f
                        : 1e-3f;
        int nc = texfmt_channels(fmts[f]);
        bool good = fabsf(out[0] - 0.3f) <= tol;
        if (nc == 4) good = good && fabsf(out[1] - 0.6f) <= tol && fabsf(out[2] - 0.9f) <= tol;
        if (nc >= 2) good = good && fabsf(out[3] - 0.4f) <= tol;
        texplane_fetch(q, 0, 6, 7, out); // its neighbour in the same word keeps the default
        good = good && fabsf(out[0] - 0.25f) <= tol;
        if (!good) printf("    formato %d: %g %g %g %g\n", fmts[f], out[0], out[1], out[2], out[3]);
        ok = ok && good;
        texplane_free(q);
    }
    CHECK(ok, "os 7 formatos guardam e leem o texel sem tocar o vizinho da mesma palavra");
    // half floats round trip
    bool hok = true;
    float hv[] = { 0.0f, 1.0f, -2.5f, 0.333333f, 65504.0f, 1e-5f, 3.14159f };
    for (int i = 0; i < 7; i++) {
        float r = tex_f16_to_f32(tex_f32_to_f16(hv[i]));
        if (fabsf(r - hv[i]) > fabsf(hv[i]) * 1e-3f + 1e-7f) hok = false;
    }
    CHECK(hok, "meia precisão ida e volta");
}

// --- blending ---

static float tt_ref_blend(int mode, float b, float s) {
    switch (mode) {
    case TBM_MULTIPLY: return b * s;
    case TBM_SCREEN: return 1 - (1 - b) * (1 - s);
    case TBM_OVERLAY: return b < 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
    case TBM_LINEAR_DODGE: return b + s;
    case TBM_SUBTRACT: return b - s;
    case TBM_DIFFERENCE: return fabsf(b - s);
    case TBM_DARKEN: return fminf(b, s);
    case TBM_LIGHTEN: return fmaxf(b, s);
    case TBM_LINEAR_BURN: return b + s - 1;
    case TBM_DIVIDE: return b / fmaxf(s, 1e-6f);
    case TBM_HARD_LIGHT: return s < 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
    case TBM_EXCLUSION: return b + s - 2 * b * s;
    case TBM_LINEAR_LIGHT: return b + 2 * s - 1;
    case TBM_PIN_LIGHT: return s < 0.5f ? fminf(b, 2 * s) : fmaxf(b, 2 * s - 1);
    case TBM_COLOR_DODGE: return b <= 0 ? 0 : s >= 1 ? 1 : fminf(1, b / (1 - s));
    case TBM_COLOR_BURN: return b >= 1 ? 1 : s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s);
    case TBM_SIGNED_ADD: return b + (s - 0.5f) * 2;
    case TBM_INV_SUBTRACT: return s - b;
    case TBM_INV_DIVIDE: return s / fmaxf(b, 1e-6f);
    default: return s;
    }
}

static void test_tex_blend(void) {
    printf("texturing: modos de mistura\n");
    int modes[] = { TBM_MULTIPLY, TBM_SCREEN, TBM_OVERLAY, TBM_LINEAR_DODGE, TBM_SUBTRACT, TBM_DIFFERENCE, TBM_DARKEN,
                    TBM_LIGHTEN, TBM_LINEAR_BURN, TBM_DIVIDE, TBM_HARD_LIGHT, TBM_EXCLUSION, TBM_LINEAR_LIGHT,
                    TBM_PIN_LIGHT, TBM_COLOR_DODGE, TBM_COLOR_BURN, TBM_SIGNED_ADD, TBM_INV_SUBTRACT, TBM_INV_DIVIDE };
    float samples[] = { 0.0f, 0.1f, 0.3f, 0.5f, 0.7f, 0.95f, 1.0f };
    int bad = 0;
    for (int m = 0; m < (int)(sizeof modes / sizeof modes[0]); m++)
        for (int i = 0; i < 7; i++)
            for (int j = 0; j < 7; j++) {
                float b[3] = { samples[i], samples[i], samples[i] }, s[3] = { samples[j], samples[j], samples[j] }, o[3];
                texblend_eval(modes[m], b, s, TCK_COLOR, o);
                float r = tt_ref_blend(modes[m], samples[i], samples[j]);
                if (fabsf(o[0] - r) > 1e-5f) {
                    if (bad++ < 5) printf("    %s b=%g s=%g: %g (esperado %g)\n", texblend_id(modes[m]), samples[i], samples[j], o[0], r);
                }
            }
    CHECK(bad == 0, "19 modos separáveis iguais às fórmulas em 49 pares (%d diferentes)", bad);
    float b[3] = { 0.2f, 0.5f, 0.8f }, s[3] = { 0.9f, 0.1f, 0.3f }, o[3];
    texblend_eval(TBM_SOFT_LIGHT, b, s, TCK_COLOR, o);
    float d0 = 0.2f + (2 * 0.9f - 1) * (((16 * 0.2f - 12) * 0.2f + 4) * 0.2f - 0.2f);
    CHECK(fabsf(o[0] - d0) < 1e-5f && fabsf(o[1] - (0.5f - (1 - 0.2f) * 0.5f * 0.5f)) < 1e-5f, "Luz suave (W3C)");
    // HSV modes: hue of the top with the bottom's saturation and value
    float red[3] = { 1.0f, 0.0f, 0.0f }, gray[3] = { 0.5f, 0.5f, 0.5f }, blue[3] = { 0.0f, 0.0f, 0.8f };
    texblend_eval(TBM_VALUE, red, gray, TCK_COLOR, o);
    CHECK(fabsf(o[0] - 0.5f) < 1e-5f && o[1] < 1e-5f, "Valor: o valor de cima com o matiz e a saturação de baixo");
    texblend_eval(TBM_TINT, blue, red, TCK_COLOR, o);
    CHECK(fabsf(o[0] - 0.8f) < 1e-5f && o[1] < 1e-5f && o[2] < 1e-5f, "Matiz: o matiz de cima");
    texblend_eval(TBM_SATURATION, red, gray, TCK_COLOR, o);
    CHECK(fabsf(o[0] - 1.0f) < 1e-5f && fabsf(o[1] - 1.0f) < 1e-5f, "Saturação: sem saturação em cima, cinza");
    texblend_eval(TBM_COLOR, gray, blue, TCK_COLOR, o);
    CHECK(fabsf(o[2] - 0.5f) < 1e-5f && o[0] < 1e-5f, "Cor: matiz e saturação de cima, valor de baixo");
    // normals: combining with a flat normal keeps the other one
    float flat[3] = { 0.5f, 0.5f, 1.0f }, tilt[3] = { 0.8f, 0.5f, 0.9f };
    texblend_eval(TBM_NORMAL_COMBINE, flat, tilt, TCK_NORMAL, o);
    float nx = 0.6f, nz = 0.8f, l = sqrtf(nx * nx + nz * nz);
    CHECK(fabsf(o[0] - (nx / l * 0.5f + 0.5f)) < 1e-4f && fabsf(o[1] - 0.5f) < 1e-4f, "Combinar normais: sobre a plana fica a de cima");
    texblend_eval(TBM_NORMAL_DETAIL, flat, tilt, TCK_NORMAL, o);
    CHECK(fabsf(o[0] - (nx / l * 0.5f + 0.5f)) < 1e-4f, "Detalhe de normal (RNM): sobre a plana fica a de cima");
    texblend_eval(TBM_NORMAL_DETAIL, tilt, flat, TCK_NORMAL, o);
    CHECK(fabsf(o[0] - (nx / l * 0.5f + 0.5f)) < 1e-4f, "RNM com detalhe plano mantém a base");
    for (int m = 0; m < TBM_COUNT; m++) CHECK(texblend_find(texblend_id(m)) == m, "id do modo %s", texblend_id(m));
}

// --- projects and the stack ---

static void test_tex_project(void) {
    printf("texturing: projeto e texture sets\n");
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 256, &obj);
    CHECK(p && p->set_count == 1 && p->sets[0].width == 256, "projeto num cubo: um texture set de 256");
    if (!p) return;
    TexSet* t = &p->sets[0];
    CHECK(t->ch[TCH_BASE_COLOR].on && t->ch[TCH_ROUGHNESS].on && t->ch[TCH_NORMAL].on && t->ch[TCH_HEIGHT].on &&
              !t->ch[TCH_EMISSIVE].on,
          "canais do modelo PBR Metálico/Rugosidade");
    CHECK(t->layer_count == 1 && t->layers[0].type == TLT_FILL, "começa com uma camada de preenchimento");
    // the material got its nodes
    int mi = object_material(&s.objects[obj], 0);
    const NodeTree* nt = mi >= 0 ? s.materials[mi].tree : NULL;
    int images = 0, normal_map = 0;
    for (int i = 0; nt && i < nt->node_count; i++) {
        if (nt->nodes[i].type == NODE_TEX_IMAGE && strncmp(nt->nodes[i].image, TEX_KEY_PREFIX, 7) == 0) images++;
        if (nt->nodes[i].type == NODE_NORMAL_MAP) normal_map++;
    }
    CHECK(images == 4 && normal_map == 1, "material com 4 Image Texture do texture set e um Normal Map (%d, %d)", images, normal_map);
    float c[3];
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 10, 10, c);
    CHECK(fabsf(c[0] - 128.0f / 255.0f) < 1.5f / 255.0f, "cor base do preenchimento (0,5)");
    tt_composite_texel(&s, p, t, TCH_ROUGHNESS, 10, 10, c);
    CHECK(fabsf(c[0] - 0.3f) < 1.5f / 255.0f, "rugosidade do preenchimento (0,3)");
    // the image cache serves the set
    texpaint_image_provider_install();
    texpaint_set_provider_scene(&s);
    char key[TL_IMAGE_PATH_LEN];
    texpaint_image_key(p, t, TCH_BASE_COLOR, key, sizeof key);
    const TlImage* im = image_cache_get(key);
    CHECK(im && im->texels && im->width == 256 && (im->texels[0] & 255) == 128, "a imagem do canal vem do texture set");
    // a paint layer above with multiply over half the texels, a folder, a mask
    TexPaintData* d = texpaint_data(&s);
    int pl = texset_add_layer(d, t, TLT_PAINT, NULL);
    CHECK(pl == 0 && t->layer_count == 2, "camada de pintura em cima");
    TexPlane* bc = texlayer_paint_plane(&t->layers[pl], t, false, -1, TCH_BASE_COLOR);
    float red[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 128; x++) texplane_store(bc, 0, x, y, red);
    texlayer_set_blend(&t->layers[pl], TCH_BASE_COLOR, TBM_MULTIPLY);
    texlayer_touch(&t->layers[pl]);
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 10, 10, c);
    float e1[3] = { 128.0f / 255.0f, 0, 0 };
    CHECK(tt_absmax3(c, e1) < 1.5f / 255.0f, "multiplicar vermelho sobre o cinza");
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 200, 10, c);
    CHECK(fabsf(c[0] - 128.0f / 255.0f) < 1.5f / 255.0f && fabsf(c[1] - 128.0f / 255.0f) < 1.5f / 255.0f,
          "onde não pintou fica o de baixo");
    texlayer_set_opacity(&t->layers[pl], TCH_BASE_COLOR, 0.5f);
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 10, 10, c);
    CHECK(fabsf(c[1] - 64.0f / 255.0f) < 1.5f / 255.0f, "opacidade 0,5 por canal");
    // mask: black with a white square
    texlayer_set_opacity(&t->layers[pl], TCH_BASE_COLOR, 1.0f);
    texlayer_add_mask(d, &t->layers[pl], 0);
    TexPlane* mk = texlayer_paint_plane(&t->layers[pl], t, true, -1, 0);
    float one[4] = { 1, 1, 1, 1 };
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) texplane_store(mk, 0, x, y, one);
    texlayer_touch(&t->layers[pl]);
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 5, 5, c);
    float c2[3];
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 50, 50, c2);
    CHECK(c[1] < 2.0f / 255.0f && fabsf(c2[1] - 128.0f / 255.0f) < 1.5f / 255.0f, "máscara preta com um quadrado branco");
    // folder (pass-through) holding the paint layer, then an isolated folder at half opacity
    int f = texset_group_layers(d, t, 0, 0);
    CHECK(f == 0 && t->layers[0].type == TLT_FOLDER && t->layers[1].depth == 1, "agrupar numa pasta");
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 5, 5, c);
    CHECK(c[1] < 2.0f / 255.0f, "pasta atravessar: igual a sem pasta");
    texlayer_set_blend(&t->layers[0], TCH_BASE_COLOR, TBM_NORMAL);
    texlayer_set_opacity(&t->layers[0], TCH_BASE_COLOR, 0.5f);
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, 5, 5, c);
    // the folder's content alone is red over transparency (multiply over nothing = red), at 0.5 over gray
    CHECK(fabsf(c[0] - (0.5f * 1.0f + 0.5f * 128.0f / 255.0f)) < 2.0f / 255.0f && fabsf(c[1] - 64.0f / 255.0f) < 2.0f / 255.0f,
          "pasta isolada: o conteúdo composto sozinho e misturado a 50%% (%g %g)", c[0], c[1]);
    // the program on CPU is deterministic and the composite cache follows the revisions
    double t0 = texcomp_last_ms;
    const TexPlane* a1 = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    const TexPlane* a2 = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    CHECK(a1 == a2, "composição em cache sem mudanças (%.2f ms)", t0);
    // undo copy: shares the texels
    TexPaintData* copy = texpaint_data_copy(s.tex);
    CHECK(copy && copy->count == 1 && copy->projects[0].sets[0].layer_count == t->layer_count, "cópia para o desfazer");
    texset_delete_layer(t, 0);
    CHECK(t->layer_count == 1, "apagar a pasta leva a camada");
    texpaint_data_restore(&s, copy);
    p = texproject_find(&s, s.objects[obj].name);
    CHECK(p && p->sets[0].layer_count == 3, "restaurar volta as camadas");
    scene_clear(&s);
}

// --- brushes ---

// Painted texels of a plane (coverage > 0.01) and how many of them lie on the surface where pred(p) holds.
typedef bool (*TtPred)(vec3 p);
static bool tt_on_px(vec3 p) { return p.x > 0.99f; }
static bool tt_on_nx(vec3 p) { return p.x < -0.99f; }
static int tt_painted(const TexPlane* pl, const TexPosMap* pm, TtPred pred, int* match, float* max_cov) {
    int n = 0, m = 0;
    float mc = 0;
    for (int y = 0; pl && y < pl->height; y++)
        for (int x = 0; x < pl->width; x++) {
            float v[4];
            texplane_fetch(pl, 0, x, y, v);
            if (v[3] <= 0.01f) continue;
            n++;
            if (v[3] > mc) mc = v[3];
            vec3 p;
            if (pred && texposmap_point(pm, 0, x, y, &p, NULL) && pred(p)) m++;
        }
    if (match) *match = m;
    if (max_cov) *max_cov = mc;
    return n;
}

static void test_tex_brush(void) {
    printf("texturing: pincéis\n");
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 256, &obj);
    if (!p) return;
    TexSet* t = &p->sets[0];
    TexPaintData* d = texpaint_data(&s);
    int li = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = li;
    TexView v = tt_view(v3(6, 0, 0), 200, 200); // looking at the +X face
    TexDepth depth;
    memset(&depth, 0, sizeof depth);
    const Mesh* m = texcomp_mesh(&s, p, NULL);
    CHECK(m && texdepth_build(&depth, m, v.mvp, v.width, v.height), "buffer de oclusão da vista");
    uint32_t tri;
    float b1, b2;
    CHECK(texdepth_pick(&depth, m, 100, 100, &tri, &b1, &b2) && texgeom_tri_point(m, tri, b1, b2).x > 0.99f,
          "o centro da vista é a face +X");
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    CHECK(pm && pm->texels > 6 * 50 * 50, "mapa de posições cobre as 6 faces (%lld texels, %.1f ms)",
          pm ? (long long)pm->texels : 0, pm ? pm->build_ms : 0.0);
    TexBrush b;
    texbrush_default(&b);
    b.size = 20.0f;
    b.hardness = 1.0f;
    b.ch[TCH_BASE_COLOR].value[0] = 1.0f;
    b.ch[TCH_BASE_COLOR].value[1] = 0.0f;
    b.ch[TCH_BASE_COLOR].value[2] = 0.0f;
    TexStroke st;
    TexPaintData* before_undo = texpaint_data_copy(s.tex);
    CHECK(texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth), "começa o traço");
    texstroke_dab(&st, 100, 100, 1.0f);
    int written = texstroke_end(&st);
    const TexPlane* bc = t->layers[li].content[0].paint[TCH_BASE_COLOR];
    int on_px = 0;
    float cov = 0;
    int n = tt_painted(bc, pm, tt_on_px, &on_px, &cov);
    CHECK(n > 100 && on_px == n && written > 0, "um toque pinta só a face vista (%d texels, %d na +X, %d blocos)", n, on_px,
          written);
    CHECK(fabsf(cov - 1.0f) < 1e-3f, "pincel duro com fluxo 1 chega à opacidade 1");
    // undo
    TexPaintData* after = texpaint_data_copy(s.tex);
    texpaint_data_restore(&s, before_undo);
    p = texproject_find(&s, s.objects[obj].name);
    t = &p->sets[0];
    const TexPlane* bc0 = t->layers[li].content[0].paint[TCH_BASE_COLOR];
    CHECK(!bc0 || texplane_block_count(bc0) == 0, "desfazer o traço: a camada volta vazia");
    texpaint_data_restore(&s, after);
    d = s.tex; // the restores freed the data `d` pointed to
    p = texproject_find(&s, s.objects[obj].name);
    t = &p->sets[0];
    pm = texcomp_posmap(&s, p, t);
    float c[3];
    int tile = 0, tx = 0, ty = 0;
    CHECK(texpaint_texel_at(&s, p, t, &depth, 100, 100, &tile, &tx, &ty), "texel sob o centro");
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, tx, ty, c);
    CHECK(c[0] > 0.99f && c[1] < 0.01f, "a composição mostra o vermelho");
    // symmetry X: the -X face too
    b.symmetry = 1;
    b.ch[TCH_BASE_COLOR].value[1] = 1.0f;
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    texstroke_dab(&st, 140, 80, 1.0f);
    texstroke_end(&st);
    int on_nx = 0;
    tt_painted(t->layers[li].content[0].paint[TCH_BASE_COLOR], pm, tt_on_nx, &on_nx, NULL);
    CHECK(on_nx > 50, "simetria X pinta a face -X escondida (%d texels)", on_nx);
    b.symmetry = 0;
    int before_nx = on_nx;
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    for (int i = 0; i < 10; i++) texstroke_dab(&st, 60.0f + i * 8, 60.0f + i * 8, 1.0f);
    texstroke_end(&st);
    tt_painted(t->layers[li].content[0].paint[TCH_BASE_COLOR], pm, tt_on_nx, &on_nx, NULL);
    CHECK(on_nx == before_nx, "sem simetria a face de trás não é pintada");
    // stroke opacity caps the flow's build up
    int l2 = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = l2;
    b.flow = 0.5f;
    b.opacity = 0.6f;
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    for (int i = 0; i < 6; i++) texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    tt_painted(t->layers[l2].content[0].paint[TCH_BASE_COLOR], pm, NULL, NULL, &cov);
    CHECK(fabsf(cov - 0.6f) < 0.02f, "fluxo 0,5 em 6 toques para na opacidade do traço 0,6 (%g)", cov);
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    for (int i = 0; i < 4; i++) texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    tt_painted(t->layers[l2].content[0].paint[TCH_BASE_COLOR], pm, NULL, NULL, &cov);
    CHECK(fabsf(cov - (0.6f + 0.6f * 0.4f)) < 0.03f, "outro traço soma por cima (%g)", cov);
    // eraser
    b.flow = 1.0f;
    b.opacity = 1.0f;
    texstroke_begin(&st, &s, p, t, TT_ERASER, &b, &v, &depth);
    texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    float ce[4];
    texplane_fetch(t->layers[l2].content[0].paint[TCH_BASE_COLOR], tile, tx, ty, ce);
    CHECK(ce[3] < 0.01f, "borracha tira a cobertura");
    // unchanged candidate blocks are shared back: a stroke off the mesh costs nothing
    int64_t blocks0, blocks1;
    texstore_stats(&blocks0, NULL);
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    texstroke_dab(&st, 2, 2, 1.0f);
    texstroke_end(&st);
    texstore_stats(&blocks1, NULL);
    CHECK(blocks1 == blocks0, "traço fora da malha não guarda blocos novos (%lld -> %lld)", (long long)blocks0,
          (long long)blocks1);
    // polygon fill: the whole face under the mouse
    int l3 = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = l3;
    b.fill_mode = TFM_POLYGON;
    b.ch[TCH_BASE_COLOR].value[0] = 0.0f;
    b.ch[TCH_BASE_COLOR].value[1] = 0.0f;
    b.ch[TCH_BASE_COLOR].value[2] = 1.0f;
    CHECK(texpaint_polyfill(&s, p, t, &b, &v, &depth, 100, 100), "preenchimento de polígono");
    int face_px = 0;
    int face_n = tt_painted(t->layers[l3].content[0].paint[TCH_BASE_COLOR], pm, tt_on_px, &face_px, NULL);
    CHECK(face_n > 2000 && face_px >= face_n - face_n / 20, "o polígono inteiro da +X (%d texels, %d nela)", face_n, face_px);
    b.fill_mode = TFM_OBJECT;
    int l4 = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = l4;
    texpaint_polyfill(&s, p, t, &b, &v, &depth, 100, 100);
    int all_n = tt_painted(t->layers[l4].content[0].paint[TCH_BASE_COLOR], pm, NULL, NULL, NULL);
    CHECK(all_n >= 5 * face_n, "preenchimento do objeto: as 6 faces (%d)", all_n);
    TexBrushChannel ch[TCH_COUNT];
    memset(ch, 0, sizeof ch);
    CHECK(texpaint_pick(&s, p, t, &depth, 100, 100, ch) && ch[TCH_BASE_COLOR].value[2] > 0.99f &&
              ch[TCH_BASE_COLOR].value[0] < 0.01f,
          "conta-gotas lê o azul da composição");
    // mask painting reveals a fill on top
    int l5 = texset_add_layer(d, t, TLT_FILL, NULL);
    t->active = l5;
    texlayer_add_mask(d, &t->layers[l5], 0);
    t->active_mask = true;
    b.mask_value = 1.0f;
    CHECK(texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth), "pintar a máscara");
    texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    const TexPlane* mk = t->layers[l5].mask[0].paint[0];
    float mv[4] = { 0 };
    if (mk) texplane_fetch(mk, tile, tx, ty, mv);
    CHECK(mk && mk->fmt == TPF_R8 && mv[0] > 0.99f, "a máscara fica branca sob o toque");
    tt_composite_texel(&s, p, t, TCH_BASE_COLOR, tx, ty, c);
    CHECK(fabsf(c[0] - 128.0f / 255.0f) < 2.0f / 255.0f && fabsf(c[2] - 128.0f / 255.0f) < 2.0f / 255.0f,
          "a máscara revela o preenchimento cinza por cima");
    t->active_mask = false;
    // smudge, clone, projection
    t->active = l3;
    CHECK(texstroke_begin(&st, &s, p, t, TT_SMUDGE, &b, &v, &depth), "borrar");
    texstroke_to(&st, 90, 100, 1.0f);
    texstroke_to(&st, 110, 100, 1.0f);
    texstroke_end(&st);
    b.clone_dx = -30;
    b.clone_dy = 0;
    CHECK(texstroke_begin(&st, &s, p, t, TT_CLONE, &b, &v, &depth), "clonar");
    texstroke_dab(&st, 130, 100, 1.0f);
    texstroke_end(&st);
    char key[TL_IMAGE_PATH_LEN];
    ImageGen g;
    imagegen_default(&g);
    g.type = IMAGE_GEN_COLOR_GRID;
    g.width = g.height = 64;
    imagelib_generated_key(&g, key, sizeof key);
    snprintf(b.stencil, sizeof b.stencil, "%s", key);
    b.stencil_x = 100;
    b.stencil_y = 100;
    b.stencil_scale = 100;
    int l6 = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = l6;
    texstroke_begin(&st, &s, p, t, TT_PROJECTION, &b, &v, &depth);
    texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    int pn = tt_painted(t->layers[l6].content[0].paint[TCH_BASE_COLOR], pm, NULL, NULL, NULL);
    CHECK(pn > 100, "projeção do estêncil pinta (%d texels)", pn);
    texdepth_free(&depth);
    scene_clear(&s);
}

// --- file, export, library ---

// A cube project with a painted layer (base color, height), a masked fill and baked (stub) maps.
static TexProject* tt_painted_cube(Scene* s, int res, int* obj, TexDepth* depth) {
    TexProject* p = tt_cube_project(s, res, obj);
    if (!p) return NULL;
    TexSet* t = &p->sets[0];
    TexPaintData* d = texpaint_data(s);
    int li = texset_add_layer(d, t, TLT_PAINT, "Pintura");
    t->active = li;
    TexView v = tt_view(v3(6, 0, 0), 200, 200);
    memset(depth, 0, sizeof *depth);
    texdepth_build(depth, texcomp_mesh(s, p, NULL), v.mvp, v.width, v.height);
    TexBrush b;
    texbrush_default(&b);
    b.size = 25;
    b.ch[TCH_BASE_COLOR].value[0] = 0.9f;
    b.ch[TCH_BASE_COLOR].value[1] = 0.3f;
    b.ch[TCH_BASE_COLOR].value[2] = 0.1f;
    b.ch[TCH_HEIGHT].value[0] = 0.4f;
    TexStroke st;
    texstroke_begin(&st, s, p, t, TT_PAINT, &b, &v, depth);
    texstroke_to(&st, 80, 100, 1);
    texstroke_to(&st, 120, 100, 1);
    texstroke_end(&st);
    int fl = texset_add_layer(d, t, TLT_FILL, "Preenchimento");
    TexFill* f = &t->layers[fl].content[0].fill;
    f->src[TCH_BASE_COLOR].kind = TSRC_PROCEDURAL;
    snprintf(f->src[TCH_BASE_COLOR].gen, sizeof f->src[TCH_BASE_COLOR].gen, "cellular");
    f->src[TCH_BASE_COLOR].ramp = true;
    f->src[TCH_BASE_COLOR].value2[2] = 1.0f;
    texlayer_add_mask(d, &t->layers[fl], 0);
    t->active = fl;
    t->active_mask = true;
    texstroke_begin(&st, s, p, t, TT_PAINT, &b, &v, depth);
    texstroke_dab(&st, 100, 70, 1);
    texstroke_end(&st);
    t->active_mask = false;
    MeshMapSettings ms;
    meshmaps_settings_default(&ms);
    ms.width = ms.height = 64;
    TexMaps* m = calloc(1, sizeof *m);
    m->refs = 1;
    m->serial = 1;
    m->tile_count = 1;
    m->tiles = calloc(1, sizeof *m->tiles);
    char err[128];
    meshmaps_bake(s, *obj, &ms, &m->tiles[0], 0, err, sizeof err);
    t->maps = m;
    return p;
}

static float tt_set_diff(Scene* sa, TexProject* pa, TexSet* ta, Scene* sb, TexProject* pb, TexSet* tb, int ch) {
    const TexPlane* a = ch == TCH_NORMAL ? texcomp_normal_final(sa, pa, ta) : texcomp_channel(sa, pa, ta, ch);
    const TexPlane* b = ch == TCH_NORMAL ? texcomp_normal_final(sb, pb, tb) : texcomp_channel(sb, pb, tb, ch);
    if (!a || !b || a->width != b->width) return 1e9f;
    float worst = 0;
    for (int y = 0; y < a->height; y++)
        for (int x = 0; x < a->width; x++) {
            float va[4], vb[4];
            texplane_fetch(a, 0, x, y, va);
            texplane_fetch(b, 0, x, y, vb);
            float d = tt_absmax3(va, vb);
            if (d > worst) worst = d;
        }
    return worst;
}

static void test_tex_file(const char* dir) {
    printf("texturing: arquivo .tlend v39\n");
    Scene s;
    int obj;
    TexDepth depth;
    TexProject* p = tt_painted_cube(&s, 256, &obj, &depth);
    if (!p) return;
    char path[1024], side[1100];
    snprintf(path, sizeof path, "%s\\tex_v39.tlend", dir);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar com texturização (%s)", err);
    texio_sidecar_path(path, side, sizeof side);
    FILE* f = tl_fopen(side, "rb");
    long size = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fclose(f);
    }
    CHECK(size > 64, "arquivo .tltex ao lado (%ld bytes, %.1f ms)", size, texio_last_ms);
    Scene r;
    scene_init_empty(&r);
    View3D v2;
    view3d_init(&v2);
    CHECK(scene_load_file(&r, &v2, path, err, sizeof err), "abrir de novo (%s)", err);
    TexProject* q = texproject_find(&r, s.objects[obj].name);
    CHECK(q && q->set_count == 1 && q->sets[0].layer_count == p->sets[0].layer_count && q->uid == p->uid &&
              q->sets[0].uid == p->sets[0].uid,
          "projeto, set e camadas voltam com os mesmos uids");
    if (q) {
        TexSet* tq = &q->sets[0];
        CHECK(tq->maps && tq->maps->tile_count == 1 && tq->maps->tiles[0].map[MESHMAP_AO].data, "mapas assados voltam do .tltex");
        const TexLayer* l0 = &tq->layers[1];
        CHECK(l0->content_count == 1 && l0->content[0].paint[TCH_BASE_COLOR] &&
                  texplane_block_count(l0->content[0].paint[TCH_BASE_COLOR]) ==
                      texplane_block_count(p->sets[0].layers[1].content[0].paint[TCH_BASE_COLOR]),
              "os blocos pintados voltam");
        CHECK(tq->layers[0].has_mask && tq->layers[0].mask[0].paint[0], "a máscara pintada volta");
        CHECK(tq->layers[0].content[0].fill.src[TCH_BASE_COLOR].ramp &&
                  strcmp(tq->layers[0].content[0].fill.src[TCH_BASE_COLOR].gen, "cellular") == 0,
              "o preenchimento procedural com rampa volta");
        int chs[] = { TCH_BASE_COLOR, TCH_ROUGHNESS, TCH_HEIGHT, TCH_NORMAL };
        for (int i = 0; i < 4; i++) {
            float dd = tt_set_diff(&s, p, &p->sets[0], &r, q, tq, chs[i]);
            CHECK(dd < 1e-6f, "composição igual depois de abrir (canal %s: %g)", texchannel_def(chs[i])->id, dd);
        }
    }
    // a file without the block (v38) opens without texturing; a missing .tltex opens empty layers with the structure
    scene_clear(&r);
    tl_remove_file(side);
    scene_init_empty(&r);
    CHECK(scene_load_file(&r, &v2, path, err, sizeof err), "sem o .tltex o arquivo ainda abre");
    q = texproject_find(&r, s.objects[obj].name);
    CHECK(q && q->sets[0].layer_count == p->sets[0].layer_count && !q->sets[0].layers[1].content[0].paint[TCH_BASE_COLOR],
          "sem o .tltex: a estrutura volta, as camadas sem pintura");
    scene_clear(&r);
    tl_remove_file(path);
    texdepth_free(&depth);
    scene_clear(&s);
}

static void test_tex_export(const char* dir) {
    printf("texturing: exportar texturas\n");
    char name[256];
    texexport_name("$mesh_$textureSet_BaseColor(.$udim)", "Cubo", "Mat", 0, name, sizeof name);
    CHECK(strcmp(name, "Cubo_Mat_BaseColor") == 0, "nome sem UDIM: o grupo opcional some (%s)", name);
    texexport_name("$mesh_$textureSet_BaseColor(.$udim)", "Cubo", "Mat", 1002, name, sizeof name);
    CHECK(strcmp(name, "Cubo_Mat_BaseColor.1002") == 0, "nome com UDIM (%s)", name);
    CHECK(texexport_preset_count() >= 12 && texexport_preset_find("unreal_packed"), "%d presets de exportação",
          texexport_preset_count());
    Scene s;
    int obj;
    TexDepth depth;
    TexProject* p = tt_painted_cube(&s, 256, &obj, &depth);
    if (!p) return;
    TexSet* t = &p->sets[0];
    texset_channel_add(t, TCH_AO, -1);
    TexExportOptions o;
    texexport_options_default(&o);
    snprintf(o.folder, sizeof o.folder, "%s", dir);
    int files = 0;
    char err[256] = "";
    const TexExportPreset* ue = texexport_preset_find("unreal_packed");
    CHECK(texexport_project(&s, p, ue, &o, &files, err, sizeof err) && files == 3, "Unreal empacotado sem emissão: %d arquivos (%s)",
          files, err);
    // ORM read back: G = roughness, B = metallic, R = AO (1 here)
    char path[1400];
    texexport_name(ue->maps[1].pattern, p->object, t->name, 0, name, sizeof name);
    snprintf(path, sizeof path, "%s\\%s.png", dir, name);
    int w = 0, h = 0;
    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    CHECK(rgba && w == 256 && h == 256, "ORM relido (%s)", rgba ? "" : err);
    if (rgba) {
        // a texel of the fill only (top-left corner of the image is UV v=1)
        float rough[4];
        texplane_fetch(texcomp_channel(&s, p, t, TCH_ROUGHNESS), 0, 10, 255 - 10, rough);
        const uint8_t* px = rgba + ((size_t)10 * w + 10) * 4;
        CHECK(px[0] == 255 && abs((int)px[1] - (int)(rough[0] * 255 + 0.5f)) <= 1 && px[2] == 0,
              "ORM: R oclusão 1, G rugosidade, B metálico 0 (%d %d %d)", px[0], px[1], px[2]);
        free(rgba);
    }
    // DirectX normal: green flipped against OpenGL
    texexport_name(ue->maps[2].pattern, p->object, t->name, 0, name, sizeof name);
    snprintf(path, sizeof path, "%s\\%s.png", dir, name);
    rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    if (rgba) {
        float n[4];
        texplane_fetch(texcomp_normal_final(&s, p, t), 0, 40, 255 - 40, n);
        const uint8_t* px = rgba + ((size_t)40 * w + 40) * 4;
        CHECK(abs((int)px[1] - (int)((1.0f - n[1]) * 255 + 0.5f)) <= 1, "normal DirectX com o verde invertido");
        free(rgba);
    }
    // EXR 32-bit of every channel, and dilation fills the texels between the islands
    const TexExportPreset* ex = texexport_preset_find("exr_linear");
    CHECK(texexport_project(&s, p, ex, &o, &files, err, sizeof err) && files >= 5, "OpenEXR de 32 bits: %d arquivos (%s)", files, err);
    float* img = NULL;
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    int empty = -1;
    for (int i = 0; pm && i < 256 * 256 && empty < 0; i++)
        if (!texposmap_point(pm, 0, i % 256, i / 256, NULL, NULL)) empty = i;
    CHECK(empty >= 0, "há texels fora das ilhas na cruz do cubo");
    texexport_map_image(&s, p, t, 0, &texexport_preset_find("pbr_metal_rough")->maps[0], -1, 0, &img, &w, &h);
    float* none = NULL;
    texexport_map_image(&s, p, t, 0, &texexport_preset_find("pbr_metal_rough")->maps[0], 0, 0, &none, &w, &h);
    CHECK(img && none, "mapas com e sem dilatação");
    if (img && none && empty >= 0) {
        // with infinite dilation every empty texel takes the value of a covered texel at the nearest distance
        int bad = 0, checked = 0;
        for (int e = 0; e < 256 * 256; e += 97) {
            if (texposmap_point(pm, 0, e % 256, e / 256, NULL, NULL)) continue;
            int best = -1, bd = 1 << 30;
            for (int k = 0; k < 256 * 256; k++) {
                if (!texposmap_point(pm, 0, k % 256, k / 256, NULL, NULL)) continue;
                int dx = k % 256 - e % 256, dy = k / 256 - e / 256, dd = dx * dx + dy * dy;
                if (dd < bd) bd = dd, best = k;
            }
            if (best < 0) continue;
            checked++;
            // jump flooding can pick another texel at about the same distance: compare against every one within 2 px
            bool found = false;
            for (int k = 0; k < 256 * 256 && !found; k++) {
                if (!texposmap_point(pm, 0, k % 256, k / 256, NULL, NULL)) continue;
                int dx = k % 256 - e % 256, dy = k / 256 - e / 256;
                if (sqrtf((float)(dx * dx + dy * dy)) > sqrtf((float)bd) + 2.0f) continue;
                found = tt_absmax3(img + 3 * (size_t)e, none + 3 * (size_t)k) < 1e-6f;
            }
            if (!found) bad++;
        }
        CHECK(checked > 10 && bad == 0, "dilatação infinita: %d texels fora das ilhas com o valor da ilha mais perto (%d errados)",
              checked, bad);
    }
    free(img);
    free(none);
    texdepth_free(&depth);
    scene_clear(&s);
}

static void test_tex_library(const char* dir) {
    printf("texturing: biblioteca\n");
    char udir[1100];
    snprintf(udir, sizeof udir, "%s\\texlib", dir);
    texlib_set_user_dir(udir);
    int mats = texlib_builtin_count(TAT_MATERIAL), smart = texlib_builtin_count(TAT_SMART_MATERIAL);
    int masks = texlib_builtin_count(TAT_SMART_MASK), alphas = texlib_builtin_count(TAT_ALPHA), brushes = texlib_builtin_count(TAT_BRUSH);
    CHECK(mats >= 90 && smart >= 55 && masks >= 40 && alphas >= 55 && brushes >= 20,
          "biblioteca embutida: %d materiais, %d inteligentes, %d máscaras, %d alphas, %d pincéis", mats, smart, masks, alphas,
          brushes);
    printf("  biblioteca: %d materiais, %d materiais inteligentes, %d máscaras inteligentes, %d alphas, %d pincéis, %d geradores, "
           "%d procedurais, %d filtros\n", mats, smart, masks, alphas, brushes, texlib_builtin_count(TAT_GENERATOR),
           texlib_builtin_count(TAT_PROCEDURAL), texlib_builtin_count(TAT_FILTER));
    CHECK(texlib_builtin_count(TAT_PROCEDURAL) > 10 && texlib_builtin_count(TAT_GENERATOR) > 5 && texlib_builtin_count(TAT_FILTER) > 5,
          "geradores, procedurais e filtros do texgen na lista");
    // search folds case and accents
    int i = texlib_find("builtin:wood_oak");
    CHECK(i >= 0 && texlib_match(texlib_get(i), "CARVALHO", -1, NULL) && texlib_match(texlib_get(i), "madeira oak", TAT_MATERIAL, NULL) &&
              !texlib_match(texlib_get(i), "aço", -1, NULL),
          "busca por nome, tags, sem caixa e acentos");
    const char* cats[32];
    int nc = texlib_categories(TAT_MATERIAL, cats, 32);
    CHECK(nc >= 8, "categorias de materiais (%d)", nc);
    // every alpha is made, not empty
    int bad = 0;
    for (int k = 0; k < texlib_count(); k++) {
        const TexAsset* a = texlib_get(k);
        if (a->type != TAT_ALPHA || !a->builtin) continue;
        const TexImage* im = texlib_alpha_image(a);
        double sum = 0;
        for (int q = 0; im && q < im->width * im->height; q++) sum += im->data[q];
        if (!im || sum < 50 || sum > (double)im->width * im->height * 0.999) bad++;
    }
    CHECK(bad == 0, "todos os alphas feitos e com forma (%d vazios ou cheios)", bad);
    // a material on a cube, a smart material on a sphere (another mesh): it composites and its generators adapt
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 256, &obj);
    TexPaintData* d = texpaint_data(&s);
    TexSet* t = &p->sets[0];
    int ml = texlib_apply_material(d, t, texlib_get(texlib_find("builtin:bricks_red")));
    CHECK(ml >= 0 && t->layers[ml].content[0].fill.src[TCH_BASE_COLOR].kind == TSRC_PROCEDURAL, "material de tijolos aplicado");
    float lo = 1, hi = 0;
    const TexPlane* bc = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    for (int y = 0; bc && y < 256; y += 3)
        for (int x = 0; x < 256; x += 3) {
            float v[4];
            texplane_fetch(bc, 0, x, y, v);
            lo = fminf(lo, v[0]);
            hi = fmaxf(hi, v[0]);
        }
    CHECK(hi - lo > 0.05f, "tijolos e argamassa variam na composição (%g..%g)", lo, hi);
    scene_clear(&s);
    scene_init_empty(&s);
    int sph = scene_add_uv_sphere(&s, 32, 16, 1.0f, v3(0, 0, 0));
    scene_evaluate(&s, 0);
    p = texproject_create(&s, sph, "pbr_metal_rough", 256, false);
    d = texpaint_data(&s);
    t = &p->sets[0];
    int sm = texlib_apply_smart_material(d, t, texlib_get(texlib_find("builtin:steel_painted_worn")));
    CHECK(sm >= 0 && t->layers[sm].type == TLT_FOLDER && texset_layer_end(t, sm) - sm == 5,
          "material inteligente vira pasta com 4 camadas (%d)", texset_layer_end(t, sm) - sm);
    bool has_gen = false;
    for (int l = sm; l < texset_layer_end(t, sm); l++)
        for (int e = 0; e < t->layers[l].mask_count; e++) has_gen |= t->layers[l].mask[e].type == TFX_GENERATOR;
    CHECK(has_gen, "as máscaras do material inteligente usam geradores (se adaptam aos mapas da malha)");
    const TexPlane* sb = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    const TexPlane* sr = texcomp_channel(&s, p, t, TCH_ROUGHNESS);
    CHECK(sb && sr, "material inteligente composto na esfera");
    // save the folder as a user smart material and read it back
    char err[256] = "";
    CHECK(texlib_save_smart_material(t, sm, "Teste inteligente", err, sizeof err), "criar material inteligente (%s)", err);
    int ui = -1;
    for (int k = 0; k < texlib_count(); k++)
        if (!texlib_get(k)->builtin && texlib_get(k)->type == TAT_SMART_MATERIAL) ui = k;
    CHECK(ui >= 0, "o material inteligente do usuário aparece na lista");
    if (ui >= 0) {
        int again = texlib_apply_smart_material(d, t, texlib_get(ui));
        CHECK(again >= 0 && texset_layer_end(t, again) - again == 5, "e é aplicado de volta com as mesmas camadas");
        bool fresh = again >= 0 && t->layers[again].uid != t->layers[sm + 5].uid;
        CHECK(fresh, "com uids novos");
    }
    // a smart mask on a fill, a user material, a brush, an imported alpha
    int fl = texset_add_layer(d, t, TLT_FILL, NULL);
    CHECK(texlib_apply_smart_mask(d, t, fl, texlib_get(texlib_find("builtin:edges_worn"))) && t->layers[fl].mask_count >= 2,
          "máscara inteligente aplicada (%d efeitos)", t->layers[fl].mask_count);
    CHECK(texlib_save_smart_mask(&t->layers[fl], "Teste máscara", err, sizeof err), "criar máscara inteligente");
    CHECK(texlib_save_material(&t->layers[fl].content[0].fill, "Teste material", err, sizeof err), "salvar material");
    TexBrush b;
    texbrush_default(&b);
    CHECK(texlib_load_brush(texlib_get(texlib_find("builtin:splatter")), &b) && b.alpha_img, "pincel com alpha");
    CHECK(texlib_save_brush(&b, "Teste pincel", err, sizeof err), "salvar pincel");
    int umat = -1, umask = -1, ubrush = -1;
    for (int k = 0; k < texlib_count(); k++) {
        const TexAsset* a = texlib_get(k);
        if (a->builtin) continue;
        if (a->type == TAT_MATERIAL) umat = k;
        if (a->type == TAT_SMART_MASK) umask = k;
        if (a->type == TAT_BRUSH) ubrush = k;
    }
    TexFill uf;
    CHECK(umat >= 0 && texlib_load_fill(texlib_get(umat), &uf), "material do usuário lido");
    CHECK(umask >= 0 && texlib_apply_smart_mask(d, t, fl, texlib_get(umask)), "máscara do usuário aplicada");
    TexBrush ub;
    texbrush_default(&ub);
    CHECK(ubrush >= 0 && texlib_load_brush(texlib_get(ubrush), &ub) && fabsf(ub.spacing - b.spacing) < 1e-6f, "pincel do usuário lido");
    if (umat >= 0) CHECK(texlib_delete(texlib_get(umat)), "apagar da biblioteca");
    // thumbnails: one material sphere (texthumb.h) and one alpha
    int ti = texlib_find("builtin:gold"), ta = texlib_find("builtin:star_5");
    texlib_thumbnail(ti);
    texlib_thumbnail(ta);
    double t0 = tl_time_seconds();
    while (texlib_thumbs_tick(50) > 0 && tl_time_seconds() - t0 < 60) tl_sleep_seconds(0.01);
    const uint8_t* th = texlib_thumbnail(ti);
    const uint8_t* tha = texlib_thumbnail(ta);
    CHECK(th && tha, "miniaturas feitas (%.0f ms)", (tl_time_seconds() - t0) * 1000);
    if (th) {
        const uint8_t* mid = th + ((size_t)(TEXLIB_THUMB / 2) * TEXLIB_THUMB + TEXLIB_THUMB / 2) * 4;
        const uint8_t* corner = th;
        CHECK(mid[0] > mid[2] + 10, "a esfera de ouro é amarelada no meio (%d %d %d)", mid[0], mid[1], mid[2]);
        CHECK(abs(mid[0] - corner[0]) > 5 || abs(mid[2] - corner[2]) > 5, "esfera diferente do fundo");
    }
    scene_clear(&s);
    texlib_set_user_dir("");
}

// --- The asset database: the shelf's types, the built-in library, applying and saving ---

static void test_tex_assets(const char* dir) {
    printf("texturing: banco de assets\n");
    asset_types_register_builtin();
    texasset_register();
    char root[1100], cache[1200], ulib[1200];
    snprintf(root, sizeof root, "%s\\assetdb", dir);
    tl_remove_tree(root);
    io_make_dir(root);
    snprintf(cache, sizeof cache, "%s\\cache", root);
    snprintf(ulib, sizeof ulib, "%s\\lib", root);
    io_make_dir(cache);
    io_make_dir(ulib);
    AssetDB db;
    asset_db_init(&db, cache, NULL);
    int bi = texasset_add_builtin_library(&db);
    int lib = asset_db_add_library(&db, "Usuário", ulib, ASSET_LIB_USER);
    asset_db_index(&db);
    // every texlib built-in is an entry of the right type, ids the same every run
    int per[TAT_COUNT] = { 0 }, total = 0;
    for (int e = 0; e < db.entry_count; e++) {
        int lt = texasset_lib_type(db.entries[e].type);
        if (db.entries[e].library != bi || lt < 0) continue;
        per[lt]++;
        total++;
    }
    int want = 0;
    for (int k = 0; k < TAT_COUNT; k++)
        if (k != TAT_TEXTURE) want += texlib_builtin_count(k); // textures: the database's images
    CHECK(bi >= 0 && total == want && per[TAT_SMART_MATERIAL] == texlib_builtin_count(TAT_SMART_MATERIAL) &&
              per[TAT_ALPHA] == texlib_builtin_count(TAT_ALPHA) && per[TAT_GENERATOR] == texlib_builtin_count(TAT_GENERATOR),
          "biblioteca embutida no banco: %d de %d assets (%d %d %d %d %d %d %d %d)", total, want, per[0], per[1], per[2], per[3], per[4],
          per[5], per[6], per[7]);
    uint64_t mask = texasset_type_mask();
    CHECK(mask != 0 && (mask & (1ull << asset_type_find(TEXASSET_SMART_MATERIAL))) && (mask & (1ull << asset_type_find("image"))),
          "máscara de tipos da prateleira");
    AssetDB db2;
    asset_db_init(&db2, cache, NULL);
    int bi2 = texasset_add_builtin_library(&db2);
    asset_db_index(&db2);
    int same = 0;
    for (int e = 0; e < db.entry_count; e++)
        if (db.entries[e].library == bi && asset_db_find(&db2, db.entries[e].id) >= 0) same++;
    CHECK(bi2 >= 0 && same == total, "ids iguais a cada execução (%d de %d)", same, total);
    asset_db_free(&db2);
    // a smart material and a procedural applied to the object's texture set by asset_apply
    int smart = -1, proc = -1, alpha = -1;
    for (int e = 0; e < db.entry_count; e++) {
        TexAsset a;
        char err[160];
        if (db.entries[e].library != bi) continue;
        int lt = texasset_lib_type(db.entries[e].type);
        if (lt == TAT_SMART_MATERIAL && smart < 0 && texasset_resolve(&db, e, &a, err, sizeof err) &&
            strcmp(a.id, "builtin:steel_painted_worn") == 0)
            smart = e;
        if (lt == TAT_PROCEDURAL && proc < 0) proc = e;
        if (lt == TAT_ALPHA && alpha < 0) alpha = e;
    }
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 128, &obj);
    TexSet* t = &p->sets[0];
    int before = t->layer_count;
    char err[256] = "";
    AssetApplyCtx c;
    memset(&c, 0, sizeof c);
    c.scene = &s;
    c.target = ASSET_TARGET_OBJECT;
    c.object = obj;
    c.slot = -1;
    AssetApplyResult r;
    memset(&r, 0, sizeof r);
    CHECK(smart >= 0 && asset_apply(&db, smart, &c, &r, err, sizeof err) && t->layer_count == before + 5,
          "material inteligente pelo banco: pasta com 4 camadas (%d -> %d, %s)", before, t->layer_count, err);
    int folder = t->active;
    int effects = folder >= 0 ? t->layers[folder].mask_count : 0;
    memset(&r, 0, sizeof r);
    CHECK(proc >= 0 && folder >= 0 && asset_apply(&db, proc, &c, &r, err, sizeof err) && t->layers[folder].mask_count > effects &&
              t->layers[folder].mask[t->layers[folder].mask_count - 1].type == TFX_FILL &&
              t->layers[folder].mask[t->layers[folder].mask_count - 1].fill.src[0].kind == TSRC_PROCEDURAL,
          "procedural pelo banco: um efeito na máscara da camada ativa (%d -> %d, ativa %d de %d, %s)", effects,
          folder >= 0 ? t->layers[folder].mask_count : -1, t->active, folder, err);
    // an alpha into a brush (the custom target)
    TexBrush b;
    texbrush_default(&b);
    TexAssetTarget tg = { &b };
    AssetApplyCtx cb;
    memset(&cb, 0, sizeof cb);
    cb.scene = &s;
    cb.target = ASSET_TARGET_CUSTOM;
    cb.custom = &tg;
    cb.object = -1;
    memset(&r, 0, sizeof r);
    CHECK(alpha >= 0 && asset_apply(&db, alpha, &cb, &r, err, sizeof err) && b.alpha[0] && texasset_alpha_image(&db, b.alpha),
          "alpha no pincel (%s)", err);
    // saving to the user library: the folder as a smart material, read back and applied; a brush; an imported alpha
    int se = texasset_save_smart_material(&db, lib, t, folder, "Pelo banco", "Teste", err, sizeof err);
    CHECK(se >= 0 && db.entries[se].library == lib && texasset_lib_type(db.entries[se].type) == TAT_SMART_MATERIAL,
          "material inteligente gravado na biblioteca do usuário (%s)", err);
    before = t->layer_count;
    memset(&r, 0, sizeof r);
    CHECK(se >= 0 && asset_apply(&db, se, &c, &r, err, sizeof err) && t->layer_count == before + 5,
          "e aplicado de volta com as mesmas camadas (%s)", err);
    int be = texasset_save_brush(&db, lib, &b, "Pincel do banco", "", err, sizeof err);
    TexBrush b2;
    texbrush_default(&b2);
    TexAssetTarget tg2 = { &b2 };
    cb.custom = &tg2;
    memset(&r, 0, sizeof r);
    CHECK(be >= 0 && asset_apply(&db, be, &cb, &r, err, sizeof err) && fabsf(b2.spacing - b.spacing) < 1e-6f,
          "pincel gravado e lido (%s)", err);
    char png[1200];
    snprintf(png, sizeof png, "%s\\alpha.png", root);
    uint8_t px[32 * 32 * 4];
    for (int i = 0; i < 32 * 32; i++) {
        int x = i % 32 - 16, y = i / 32 - 16;
        uint8_t v = x * x + y * y < 100 ? 255 : 0;
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = v;
        px[i * 4 + 3] = 255;
    }
    bool wrote = png_write_rgba(png, px, 32, 32);
    int ae = wrote ? texasset_import_alpha(&db, lib, png, "", err, sizeof err) : -1;
    TexAsset ua;
    CHECK(ae >= 0 && texasset_resolve(&db, ae, &ua, err, sizeof err) && strncmp(ua.id, "asset:", 6) == 0 &&
              texasset_alpha_image(&db, ua.id) && texasset_alpha_name(&db, ua.id),
          "alpha importado: imagem e nome pela chave do asset (%s)", err);
    // thumbnails: an alpha (gray image) and a material sphere (rendered on the CPU)
    uint8_t* th = malloc((size_t)ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4);
    CHECK(th && alpha >= 0 && asset_thumb_make(&db, alpha, 4, th, err, sizeof err), "miniatura do alpha (%s)", err);
    int gold = -1;
    for (int e = 0; e < db.entry_count && gold < 0; e++) {
        TexAsset a;
        char e2[160];
        if (db.entries[e].library == bi && texasset_lib_type(db.entries[e].type) == TAT_MATERIAL &&
            texasset_resolve(&db, e, &a, e2, sizeof e2) && strcmp(a.id, "builtin:gold") == 0)
            gold = e;
    }
    double t0 = tl_time_seconds();
    bool made = th && gold >= 0 && asset_thumb_make(&db, gold, 8, th, err, sizeof err);
    CHECK(made, "miniatura da esfera de ouro (%.0f ms, %s)", (tl_time_seconds() - t0) * 1000, err);
    if (made) {
        const uint8_t* mid = th + ((size_t)(ASSET_THUMB_SIZE / 2) * ASSET_THUMB_SIZE + ASSET_THUMB_SIZE / 2) * 4;
        CHECK(mid[0] > mid[2] + 10, "a esfera de ouro é amarelada no meio (%d %d %d)", mid[0], mid[1], mid[2]);
    }
    free(th);
    scene_clear(&s);
    asset_db_free(&db);
    tl_remove_tree(root);
}

// --- GPU composite against the CPU ---

// Largest difference between the GPU output and the CPU composite of a channel (TCH_NORMAL: with the height).
static float tt_gpu_diff(TexGpu* g, Scene* s, TexProject* p, TexSet* t, int ch, int* where) {
    const TexPlane* cpu = ch == TCH_NORMAL ? texcomp_normal_final(s, p, t) : texcomp_channel(s, p, t, ch);
    float* gpu = malloc(sizeof(float) * 4 * (size_t)t->width * t->height);
    if (!gpu || !cpu || !texgpu_read_output(g, t->uid, ch, 0, gpu)) {
        free(gpu);
        return 1e9f;
    }
    int nc = texchannel_def(ch)->kind == TCK_GRAY ? 1 : 3;
    float worst = 0;
    for (int y = 0; y < t->height; y++)
        for (int x = 0; x < t->width; x++) {
            float c[4];
            texplane_fetch(cpu, 0, x, y, c);
            const float* gv = gpu + ((size_t)y * t->width + x) * 4;
            for (int k = 0; k < nc; k++) {
                float d = fabsf(c[k] - gv[k]);
                if (d > worst) {
                    worst = d;
                    if (where) *where = y * t->width + x;
                }
            }
        }
    free(gpu);
    return worst;
}

static void test_tex_gpu(GpuDevice* dev) {
    printf("texturing: composição na GPU contra a CPU\n");
    TexGpu* g = texgpu_create(dev->gpu, dev->device, dev->queue, dev->family);
    CHECK(texgpu_ok(g), "dispositivo da texturização na GPU (%s)", texgpu_error(g));
    if (!texgpu_ok(g)) {
        texgpu_destroy(g);
        return;
    }
    Scene s;
    int obj;
    TexProject* p = tt_cube_project(&s, 1024, &obj);
    TexSet* t = &p->sets[0];
    TexPaintData* d = texpaint_data(&s);
    texset_channel_add(t, TCH_EMISSIVE, -1);
    // a procedural roughness fill under a generator mask, then a paint layer multiplied, then a folder with levels
    int fl = texset_add_layer(d, t, TLT_FILL, NULL);
    TexFill* f = &t->layers[fl].content[0].fill;
    f->src[TCH_BASE_COLOR].kind = TSRC_NONE;
    f->src[TCH_METALLIC].kind = TSRC_NONE;
    f->src[TCH_ROUGHNESS].kind = TSRC_PROCEDURAL;
    snprintf(f->src[TCH_ROUGHNESS].gen, sizeof f->src[TCH_ROUGHNESS].gen, "fractal_sum");
    f->src[TCH_ROUGHNESS].value[0] = f->src[TCH_ROUGHNESS].value[1] = f->src[TCH_ROUGHNESS].value[2] = 1.0f;
    f->scale[0] = f->scale[1] = 2.0f;
    TexEffect* gen = texlayer_add_effect(d, &t->layers[fl], true, TFX_GENERATOR);
    snprintf(gen->gen, sizeof gen->gen, "position_gradient");
    texlayer_touch(&t->layers[fl]);
    int pl = texset_add_layer(d, t, TLT_PAINT, NULL);
    t->active = pl;
    texlayer_set_blend(&t->layers[pl], TCH_BASE_COLOR, TBM_MULTIPLY);
    TexView v = tt_view(v3(6, 0, 0), 200, 200);
    TexDepth depth;
    memset(&depth, 0, sizeof depth);
    texdepth_build(&depth, texcomp_mesh(&s, p, NULL), v.mvp, v.width, v.height);
    TexBrush b;
    texbrush_default(&b);
    b.size = 30;
    b.ch[TCH_BASE_COLOR].value[0] = 1.0f;
    b.ch[TCH_BASE_COLOR].value[1] = 0.2f;
    b.ch[TCH_BASE_COLOR].value[2] = 0.1f;
    b.ch[TCH_HEIGHT].on = true;
    b.ch[TCH_HEIGHT].value[0] = 0.5f;
    b.ch[TCH_EMISSIVE].on = true;
    b.ch[TCH_EMISSIVE].value[1] = 1.0f;
    TexStroke st;
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    texstroke_to(&st, 70, 90, 1.0f);
    texstroke_to(&st, 130, 110, 1.0f);
    texstroke_end(&st);
    int fo = texset_group_layers(d, t, t->active, t->active);
    texlayer_set_blend(&t->layers[fo], -1, TBM_NORMAL);
    texlayer_set_opacity(&t->layers[fo], -1, 0.8f);
    TexEffect* lv = texlayer_add_effect(d, &t->layers[fo + 1], false, TFX_LEVELS);
    lv->levels[2] = 2.0f;
    texlayer_touch(&t->layers[fo + 1]);
    double gms = 0;
    CHECK(texgpu_composite_now(g, &s, p, true, &gms), "composição inteira na GPU (%.2f ms)", gms);
    int chs[] = { TCH_BASE_COLOR, TCH_METALLIC, TCH_ROUGHNESS, TCH_HEIGHT, TCH_EMISSIVE, TCH_NORMAL };
    const char* names[] = { "cor base", "metálico", "rugosidade", "altura", "emissão", "normal + altura" };
    float tol[] = { 1.01f / 255, 1.01f / 255, 1.01f / 255, 1e-3f, 1.01f / 255, 4e-3f };
    for (int i = 0; i < 6; i++) {
        int at = -1;
        float dd = tt_gpu_diff(g, &s, p, t, chs[i], &at);
        CHECK(dd <= tol[i], "GPU = CPU em %s (diferença %g no texel %d)", names[i], dd, at);
    }
    int up, comp;
    int64_t pool;
    texgpu_stats(g, &up, &comp, &pool, NULL);
    CHECK(up > 0 && pool > 0, "blocos subidos para o pool (%d, %lld KB)", up, (long long)(pool / 1024));
    // a dab: only the blocks it touched are composited again
    t->active = fo + 1;
    texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    texstroke_dab(&st, 100, 100, 1.0f);
    texstroke_end(&st);
    CHECK(texgpu_composite_now(g, &s, p, false, &gms), "atualização depois de um toque (%.2f ms)", gms);
    texgpu_stats(g, &up, &comp, NULL, NULL);
    int total = (t->width / TEX_BLOCK) * (t->height / TEX_BLOCK);
    CHECK(comp > 0 && comp < total * 4, "só os blocos do toque foram compostos (%d de %d por canal, %d subidos)", comp, total, up);
    for (int i = 0; i < 6; i++) {
        int at = -1;
        float dd = tt_gpu_diff(g, &s, p, t, chs[i], &at);
        CHECK(dd <= tol[i], "depois do toque: GPU = CPU em %s (%g no texel %d, bloco %d,%d)", names[i], dd, at, (at % t->width) / 128,
              (at / t->width) / 128);
    }
    // opacity: the program changes, the channel is done whole
    texlayer_set_opacity(&t->layers[fo + 1], TCH_BASE_COLOR, 0.3f);
    texgpu_composite_now(g, &s, p, false, &gms);
    texgpu_stats(g, &up, &comp, NULL, NULL);
    CHECK(comp == total && up == 0, "trocar a opacidade refaz só a cor base, sem subir nada (%d blocos, %d subidos)", comp, up);
    CHECK(tt_gpu_diff(g, &s, p, t, TCH_BASE_COLOR, NULL) <= tol[0], "depois da opacidade: GPU = CPU");
    // nothing changed: nothing done
    texgpu_composite_now(g, &s, p, false, &gms);
    texgpu_stats(g, &up, &comp, NULL, NULL);
    CHECK(comp == 0 && up == 0, "sem mudanças a GPU não faz nada");
    // the mask view: the program of the active layer's mask alone
    t->active = fl;
    TexGpuView view;
    memset(&view, 0, sizeof view);
    view.project = p;
    view.display = TDM_MASK;
    CHECK(texgpu_composite_now(g, &s, p, false, NULL), "vista da máscara");
    texdepth_free(&depth);
    texgpu_destroy(g);
    scene_clear(&s);
}

// Painting in the 2D view: the dab covers the texels around the UV point under it, nothing else.
static void test_tex_uv2d(void) {
    printf("texturing: pintura na vista 2D (espaço UV)\n");
    Scene s;
    int obj = 0;
    TexProject* p = tt_cube_project(&s, 256, &obj);
    TexSet* t = p ? &p->sets[0] : NULL;
    CHECK(t != NULL, "projeto no cubo");
    if (!t) {
        scene_clear(&s);
        return;
    }
    int l = texset_add_layer(texpaint_data(&s), t, TLT_PAINT, "uv");
    t->active = l;
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    int tx = -1, ty = -1;
    for (int y = 100; y < 156 && tx < 0; y++) // a covered texel near the middle
        for (int x = 100; x < 156 && tx < 0; x++) {
            vec3 pos;
            if (texposmap_point(pm, 0, x, y, &pos, NULL) && texposmap_point(pm, 0, x + 3, y, &pos, NULL) &&
                texposmap_point(pm, 0, x - 3, y, &pos, NULL) && texposmap_point(pm, 0, x, y + 3, &pos, NULL) &&
                texposmap_point(pm, 0, x, y - 3, &pos, NULL)) {
                tx = x;
                ty = y;
            }
        }
    CHECK(tx >= 0, "um texel coberto no meio do UV");
    TexBrush b;
    texbrush_default(&b);
    b.size = 2.0f;
    b.hardness = 1.0f;
    b.ch[TCH_BASE_COLOR].value[0] = 1.0f;
    b.ch[TCH_BASE_COLOR].value[1] = 0.0f;
    b.ch[TCH_BASE_COLOR].value[2] = 0.0f;
    TexView v = tt_view(v3(4, -4, 3), 64, 64);
    TexStroke st;
    bool ok = tx >= 0 && texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, NULL);
    CHECK(ok, "traço na camada");
    if (ok) {
        texstroke_set_uv_view(&st, 0.0f, 256.0f, 256.0f); // 1 pixel per texel, v up
        float sx, sy;
        texstroke_uv_screen(&st, 0, tx, ty, &sx, &sy);
        CHECK(fabsf(sx - (tx + 0.5f)) < 1e-3f && fabsf(sy - (256.0f - (ty + 0.5f))) < 1e-3f, "texel -> tela da vista 2D");
        texstroke_dab(&st, sx, sy, 1.0f);
        CHECK(texstroke_end(&st) > 0, "o toque escreveu blocos");
        float c[3], far[3];
        tt_composite_texel(&s, p, t, TCH_BASE_COLOR, tx, ty, c);
        tt_composite_texel(&s, p, t, TCH_BASE_COLOR, tx + 3, ty, far);
        CHECK(c[0] > 0.99f && c[1] < 0.01f && c[2] < 0.01f, "o texel sob o toque ficou vermelho");
        CHECK(far[1] > 0.1f, "o texel a 3 px ficou como estava (raio 2)");
    }
    scene_clear(&s);
}

// --- bench and scene --------------------------------------------------------------------------------------------------

// A project of `layers` layers on o: fills of procedurals with generator masks, paint layers, a folder.
static void tt_heavy_stack(Scene* s, TexProject* p, int layers) {
    TexPaintData* d = texpaint_data(s);
    TexSet* t = &p->sets[0];
    int procs[64], np = 0, gens[64], ng = 0;
    for (int i = 0; i < texgen_count() && (np < 64 || ng < 64); i++) {
        const TexGenDef* g = texgen_def(i);
        if (g->kind == TEXGEN_PROCEDURAL && np < 64) procs[np++] = i;
        if (g->kind == TEXGEN_GENERATOR && ng < 64) gens[ng++] = i;
    }
    for (int i = 1; i < layers; i++) {
        if (i % 3 == 2) {
            int l = texset_add_layer(d, t, TLT_PAINT, "paint");
            t->active = l;
            continue;
        }
        TexFill f;
        texfill_default(&f);
        texsource_uniform(&f.src[TCH_BASE_COLOR], 0.2f + 0.03f * i, 0.4f, 0.6f - 0.02f * i);
        texsource_uniform(&f.src[TCH_ROUGHNESS], 0.3f + 0.02f * i, 0, 0);
        if (np) {
            TexSource* src = &f.src[TCH_HEIGHT];
            src->kind = TSRC_PROCEDURAL;
            snprintf(src->gen, sizeof src->gen, "%s", texgen_def(procs[i % np])->id);
            texgen_params_default(texgen_def(procs[i % np]), &src->params[0][0]);
            src->value[0] = src->value[1] = src->value[2] = 0.3f;
        }
        int l = texset_add_fill(d, t, &f, "fill");
        if (l < 0) continue;
        t->active = l;
        texlayer_add_mask(d, &t->layers[l], 0);
        if (ng) {
            TexEffect* e = texlayer_add_effect(d, &t->layers[l], true, TFX_GENERATOR);
            if (e) {
                snprintf(e->gen, sizeof e->gen, "%s", texgen_def(gens[i % ng])->id);
                texgen_params_default(texgen_def(gens[i % ng]), &e->params[0][0]);
            }
        }
        texlayer_set_blend(&t->layers[l], -1, i % 4 == 0 ? TBM_MULTIPLY : i % 4 == 1 ? TBM_OVERLAY : TBM_NORMAL);
    }
}

static int tt_bench(int argc, char** argv) {
    int res = argc > 2 ? atoi(argv[2]) : 4096;
    int segs = argc > 3 ? atoi(argv[3]) : 1024; // a UV sphere of segs x segs / 2: ~segs^2 triangles
    if (res < 128) res = 4096;
    char err[256] = "";
    texpaint_image_provider_install();
    Scene s;
    scene_init_empty(&s);
    int o = scene_add_uv_sphere(&s, segs, segs / 2, 1.0f, v3(0, 0, 0));
    scene_evaluate(&s, 0);
    texpaint_set_provider_scene(&s);
    const Mesh* m = &s.meshes[s.objects[o].mesh];
    printf("bench-texturing: esfera de %u triângulos, texture set de %d px, 20 camadas\n", m->rindex_count / 3, res);
    double t0 = tl_time_seconds();
    TexProject* p = texproject_create(&s, o, "pbr_metal_rough", res, false);
    if (!p) return 1;
    printf("  criar o projeto: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    TexSet* t = &p->sets[0];
    t0 = tl_time_seconds();
    TexPosMap* pm = texcomp_posmap(&s, p, t);
    printf("  mapa de posições (%d px): %.1f ms\n", res, (tl_time_seconds() - t0) * 1000.0);
    tt_heavy_stack(&s, p, 20);
    TexView v = tt_view(v3(0, -3.0f, 0.4f), 1920, 1080);
    TexDepth depth;
    memset(&depth, 0, sizeof depth);
    t0 = tl_time_seconds();
    texdepth_build(&depth, texcomp_mesh(&s, p, NULL), v.mvp, v.width, v.height);
    printf("  buffer de oclusão 1920x1080: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    // a paint layer on top
    int pl = texset_add_layer(texpaint_data(&s), t, TLT_PAINT, "top");
    t->active = pl;
    TexBrush b;
    texbrush_default(&b);
    b.size = 50.0f;
    TexStroke st;
    double dab_best = 1e9, dab_sum = 0;
    int dabs = 0;
    if (texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth)) {
        for (int i = 0; i < 60; i++) {
            float x = 760.0f + i * 6.0f, y = 540.0f + 40.0f * sinf(i * 0.2f);
            double d0 = tl_time_seconds();
            texstroke_dab(&st, x, y, 1.0f);
            double ms = (tl_time_seconds() - d0) * 1000.0;
            dab_sum += ms;
            dab_best = fmin(dab_best, ms);
            dabs++;
        }
        int blocks = texstroke_end(&st);
        printf("  toque de 50 px (4K, oclusão, 4 canais): média %.2f ms, melhor %.2f ms; %d bloco(s) no traço\n", dab_sum / dabs,
               dab_best, blocks);
    }
    (void)pm;
    // the CPU composite of one channel (the image provider's path)
    t0 = tl_time_seconds();
    const TexPlane* bc = texcomp_channel(&s, p, t, TCH_BASE_COLOR);
    printf("  composição na CPU, Base Color (inclui geradores e procedurais): %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    (void)bc;
    // the GPU composite
    if (test_gpu_device(err, sizeof err)) {
        TexGpu* g = texgpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
        if (g && texgpu_ok(g)) {
            double ms = 0, best = 1e9;
            t0 = tl_time_seconds();
            texgpu_composite_now(g, &s, p, true, &ms);
            printf("  GPU, primeira composição (envio dos blocos + todos os canais): %.1f ms (GPU %.2f ms)\n",
                   (tl_time_seconds() - t0) * 1000.0, ms);
            for (int k = 0; k < 5; k++) {
                texgpu_composite_now(g, &s, p, true, &ms);
                best = fmin(best, ms);
            }
            printf("  GPU, composição inteira (20 camadas, todos os canais): %.2f ms de GPU\n", best);
            // a dab, then only its blocks
            if (texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth)) {
                texstroke_dab(&st, 960.0f, 540.0f, 1.0f);
                texstroke_end(&st);
            }
            int up = 0, comp = 0;
            t0 = tl_time_seconds();
            texgpu_composite_now(g, &s, p, false, &ms);
            texgpu_stats(g, &up, &comp, NULL, NULL);
            printf("  GPU, depois de um toque: %.2f ms de GPU (%d bloco(s) enviados, %d compostos; %.1f ms no total)\n", ms, up, comp,
                   (tl_time_seconds() - t0) * 1000.0);
            // the opacity of a layer in the middle
            texlayer_set_opacity(&t->layers[t->layer_count / 2], TCH_BASE_COLOR, 0.37f);
            texset_touch(t);
            t0 = tl_time_seconds();
            texgpu_composite_now(g, &s, p, false, &ms);
            texgpu_stats(g, &up, &comp, NULL, NULL);
            printf("  GPU, opacidade de uma camada do meio: %.2f ms de GPU (%d bloco(s) compostos; %.1f ms no total)\n", ms, comp,
                   (tl_time_seconds() - t0) * 1000.0);
        }
        texgpu_destroy(g);
        gpu_device_destroy(&g_gpu);
    } else {
        printf("  (sem GPU: %s)\n", err);
    }
    // saving and opening
    char path[1024];
    snprintf(path, sizeof path, "%s\\tlender_bench_texturing.tlend", getenv("TEMP") ? getenv("TEMP") : ".");
    t0 = tl_time_seconds();
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    printf("  salvar o .tlend + .tltex: %.1f ms%s\n", (tl_time_seconds() - t0) * 1000.0, saved ? "" : " (falhou)");
    Scene r;
    memset(&r, 0, sizeof r);
    t0 = tl_time_seconds();
    bool opened = saved && scene_load_file(&r, NULL, path, err, sizeof err);
    printf("  abrir: %.1f ms%s\n", (tl_time_seconds() - t0) * 1000.0, opened ? "" : " (falhou)");
    if (opened) scene_clear(&r);
    texdepth_free(&depth);
    texpaint_set_provider_scene(NULL);
    scene_clear(&s);
    return 0;
}

// A scene to try the Texturing workspace: a UV sphere and a cube with projects (a smart material on the cube).
static int tt_scene(const char* path) {
    char err[256] = "";
    texpaint_image_provider_install();
    Scene s;
    scene_init_empty(&s);
    int sp = scene_add_uv_sphere(&s, 64, 32, 1.0f, v3(-1.4f, 0, 1.0f));
    int cu = scene_add_primitive(&s, PRIM_CUBE, v3(1.4f, 0, 1.0f));
    scene_evaluate(&s, 0);
    texpaint_set_provider_scene(&s);
    TexProject* a = texproject_create(&s, sp, "pbr_metal_rough", 2048, false);
    TexProject* b = texproject_create(&s, cu, "pbr_metal_rough", 2048, false);
    if (a) tt_heavy_stack(&s, a, 6);
    if (b) {
        int k = -1;
        for (int i = 0; i < texlib_count() && k < 0; i++)
            if (texlib_get(i)->type == TAT_SMART_MATERIAL) k = i;
        if (k >= 0) texlib_apply_smart_material(texpaint_data(&s), &b->sets[0], texlib_get(k));
    }
    s.active = sp;
    View3D view;
    view3d_init(&view);
    bool ok = scene_save_file(&s, &view, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    texpaint_set_provider_scene(NULL);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// --- The shelf's previews (texthumb.h) ---

// A library material or smart material on its preview shape, rendered size x size; the time of the composite + render.
static bool tt_thumb_of(const char* id, uint8_t* rgba, int size, double* ms) {
    int i = texlib_find(id);
    const TexAsset* a = i >= 0 ? texlib_get(i) : NULL;
    if (!a) return false;
    TexThumb th;
    char err[160];
    if (!texthumb_begin(&th, texthumb_shape_for(a->type), TEXTHUMB_RES, err, sizeof err)) {
        texthumb_end(&th);
        return false;
    }
    TexPaintData* d = texpaint_data(&th.scene);
    if (a->type == TAT_MATERIAL) texlib_apply_material(d, th.set, a);
    else texlib_apply_smart_material(d, th.set, a);
    bool images = texthumb_reads_images(&th);
    double t0 = tl_time_seconds();
    bool ok = !images && texthumb_render(&th, size, rgba);
    if (ms) *ms = (tl_time_seconds() - t0) * 1000.0;
    texthumb_end(&th);
    return ok;
}

// A thumbnail prepared here and rendered on a worker thread (the asset jobs' split).
typedef struct TtThumbJob {
    TexThumb th;
    bool begun, ok;
    int size;
    uint8_t* rgba;
} TtThumbJob;

static bool tt_thumb_prepare(TtThumbJob* j, const char* id, int size) {
    memset(j, 0, sizeof *j);
    int i = texlib_find(id);
    const TexAsset* a = i >= 0 ? texlib_get(i) : NULL;
    char err[160];
    j->size = size;
    j->rgba = malloc((size_t)size * size * 4);
    if (!a || !j->rgba || !texthumb_begin(&j->th, texthumb_shape_for(a->type), TEXTHUMB_RES, err, sizeof err)) return false;
    j->begun = true;
    TexPaintData* d = texpaint_data(&j->th.scene);
    if (a->type == TAT_MATERIAL) texlib_apply_material(d, j->th.set, a);
    else texlib_apply_smart_material(d, j->th.set, a);
    return true;
}

static int tt_thumb_worker(void* arg) {
    TtThumbJob* j = arg;
    j->ok = texthumb_render(&j->th, j->size, j->rgba);
    return 0;
}

static void tt_thumb_job_free(TtThumbJob* j) {
    if (j->begun) texthumb_end(&j->th);
    free(j->rgba);
    memset(j, 0, sizeof *j);
}

static float tt_mean_diff(const uint8_t* a, const uint8_t* b, int n) {
    double s = 0;
    for (int i = 0; i < n * 4; i++)
        if (i % 4 != 3) s += abs(a[i] - b[i]);
    return (float)(s / (n * 3.0));
}

// How sharp the reflections are: the largest luminance step between neighbors in the middle of the image (a mirror shows
// the softboxes' and the horizon's edges, a rough surface only soft gradients).
static int tt_sharpness(const uint8_t* a, int size) {
    int m = 0;
    for (int y = size / 4; y < size * 3 / 4; y++)
        for (int x = size / 4; x < size * 3 / 4; x++) {
            const uint8_t* p = a + ((size_t)y * size + x) * 4;
            int l0 = p[0] + p[1] + p[2], l1 = p[4] + p[5] + p[6], l2 = p[size * 4] + p[size * 4 + 1] + p[size * 4 + 2];
            int d = abs(l1 - l0) > abs(l2 - l0) ? abs(l1 - l0) : abs(l2 - l0);
            if (d > m) m = d;
        }
    return m / 3;
}

static void test_tex_thumbs(void) {
    printf("texturing: miniaturas da prateleira\n");
    const int S = ASSET_THUMB_SIZE, N = S * S;
    uint8_t* a = malloc((size_t)N * 4), *b = malloc((size_t)N * 4);
    if (!a || !b) {
        free(a);
        free(b);
        CHECK(false, "memória");
        return;
    }
    CHECK(texthumb_shape_for(TAT_MATERIAL) == TEXTHUMB_SPHERE && texthumb_shape_for(TAT_SMART_MATERIAL) == TEXTHUMB_CUBE &&
              texthumb_shape_for(TAT_SMART_MASK) == TEXTHUMB_CUBE,
          "esfera para materiais, cubo arredondado para materiais e máscaras inteligentes");
    double ms = 0, total = 0;
    bool ok = tt_thumb_of("builtin:gold", a, S, &ms) && tt_thumb_of("builtin:gold", b, S, NULL);
    total += ms;
    CHECK(ok && !memcmp(a, b, (size_t)N * 4), "a mesma miniatura duas vezes, bit a bit (%.0f ms)", ms);
    bool opaque = ok;
    for (int i = 0; ok && i < N; i++) opaque &= a[i * 4 + 3] == 255;
    CHECK(opaque, "opaca (sem fundo transparente)");
    const uint8_t* mid = a + ((size_t)(S / 2) * S + S / 2) * 4;
    CHECK(ok && mid[0] > mid[2] + 20, "ouro amarelado no meio da esfera (%d %d %d)", mid[0], mid[1], mid[2]);
    // materials that look alike apart: metal against plastic, chrome against polished steel, roughness in the highlight
    uint8_t* c = malloc((size_t)N * 4), *e = malloc((size_t)N * 4);
    bool ok2 = c && e && tt_thumb_of("builtin:chrome", a, S, &ms) && tt_thumb_of("builtin:plastic_glossy_white", b, S, NULL) &&
               tt_thumb_of("builtin:steel_polished", c, S, NULL) && tt_thumb_of("builtin:plastic_matte", e, S, NULL);
    total += ms;
    float d_metal = ok2 ? tt_mean_diff(a, b, N) : 0, d_chrome = ok2 ? tt_mean_diff(a, c, N) : 0;
    CHECK(ok2 && d_metal > 25.0f, "cromo e plástico branco brilhante diferentes (média %.1f níveis)", d_metal);
    CHECK(ok2 && d_chrome > 2.5f, "cromo e aço polido diferentes (média %.1f níveis)", d_chrome);
    int p_gloss = ok2 ? tt_sharpness(b, S) : 0, p_matte = ok2 ? tt_sharpness(e, S) : 0;
    CHECK(ok2 && p_gloss > p_matte * 2, "o reflexo do plástico brilhante é nítido, o do fosco difuso (%d contra %d)", p_gloss, p_matte);
    // a smart material shows its effect on the cube: rust over the brushed steel (orange in the cavities and patches)
    bool ok3 = tt_thumb_of("builtin:steel_rusty", a, S, &ms) && tt_thumb_of("builtin:steel_brushed", b, S, NULL);
    total += ms;
    int rust = 0;
    for (int i = 0; ok3 && i < N; i++)
        if (a[i * 4] > a[i * 4 + 1] + 12 && a[i * 4] > a[i * 4 + 2] + 22) rust++;
    CHECK(ok3 && rust > N / 100, "aço enferrujado: ferrugem visível no cubo (%.1f%% dos pixels, %.0f ms)", 100.0 * rust / N, ms);
    CHECK(ok3 && tt_mean_diff(a, b, N) > 4.0f, "aço enferrujado diferente do aço escovado (média %.1f)", ok3 ? tt_mean_diff(a, b, N) : 0);
    printf("  miniaturas: %.0f ms em média (composição + desenho)\n", total / 3.0);
    // as the shelf makes them: prepared on this thread, finished on two worker threads at once while this thread
    // composites another scene; the same pixels as one at a time
    static const char* const ids[4] = { "builtin:steel_painted_worn", "builtin:copper_oxidized", "builtin:wood_oak", "builtin:gold_rough" };
    TtThumbJob jobs[4];
    bool prepared = true;
    for (int k = 0; k < 4; k++) prepared &= tt_thumb_prepare(&jobs[k], ids[k], S);
    TlThread* th[4] = { 0 };
    for (int k = 0; prepared && k < 4; k += 2) {
        th[k] = tl_thread_start(tt_thumb_worker, &jobs[k]);
        th[k + 1] = tl_thread_start(tt_thumb_worker, &jobs[k + 1]);
        Scene other;
        int ob;
        TexProject* op = tt_cube_project(&other, 256, &ob);
        if (op) texcomp_channel(&other, op, &op->sets[0], TCH_BASE_COLOR);
        scene_clear(&other);
        tl_thread_join(th[k]);
        tl_thread_join(th[k + 1]);
    }
    bool same = prepared;
    for (int k = 0; prepared && k < 4; k++) {
        uint8_t* one = malloc((size_t)N * 4);
        same &= jobs[k].ok && one && tt_thumb_of(ids[k], one, S, NULL) && !memcmp(one, jobs[k].rgba, (size_t)N * 4);
        free(one);
    }
    for (int k = 0; k < 4; k++) tt_thumb_job_free(&jobs[k]);
    CHECK(same, "duas miniaturas em threads ao mesmo tempo = uma por vez, bit a bit");
    free(a);
    free(b);
    free(c);
    free(e);
}

#include "test_texsubstance.c"

void test_texturing_all(void) {
    test_tex_planes();
    test_tex_blend();
    test_tex_project();
    test_tex_brush();
    test_tex_uv2d();
    char dir[1024];
    snprintf(dir, sizeof dir, "%s\\tlender_test_texturing", getenv("TEMP") ? getenv("TEMP") : ".");
    io_make_dir(dir);
    texpaint_image_provider_install();
    test_tex_file(dir);
    test_tex_export(dir);
    test_tex_library(dir);
    test_tex_assets(dir);
    test_tex_thumbs();
    test_texsubstance_all();
}

// texthumbs-sheet <out.png> [samples] [id filter...]: the shelf's material thumbnails (materials and smart materials of
// the built-in library whose texlib id contains one of the filters; none: all) side by side, 2x, with the time of each.
static int tt_thumb_sheet(int argc, char** argv) {
    asset_types_register_builtin();
    texasset_register();
    texpaint_image_provider_install();
    char root[1100], cache[1200];
    snprintf(root, sizeof root, "%s\\tlender_thumb_sheet", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_remove_tree(root);
    io_make_dir(root);
    snprintf(cache, sizeof cache, "%s\\cache", root);
    io_make_dir(cache);
    AssetDB db;
    asset_db_init(&db, cache, NULL);
    int bi = texasset_add_builtin_library(&db);
    asset_db_index(&db);
    int samples = argc > 3 ? atoi(argv[3]) : 0;
    int pick[512], n = 0;
    for (int e = 0; e < db.entry_count && n < 512; e++) {
        TexAsset a;
        char err[160];
        int lt = texasset_lib_type(db.entries[e].type);
        if (db.entries[e].library != bi || (lt != TAT_MATERIAL && lt != TAT_SMART_MATERIAL && lt != TAT_SMART_MASK) ||
            !texasset_resolve(&db, e, &a, err, sizeof err))
            continue;
        bool want = argc <= 4;
        for (int k = 4; k < argc && !want; k++) want = strstr(a.id, argv[k]) != NULL;
        if (want) pick[n++] = e;
    }
    const int S = ASSET_THUMB_SIZE, cols = n < 8 ? (n ? n : 1) : 8, rows = (n + cols - 1) / cols;
    uint8_t* sheet = calloc((size_t)S * cols * S * (rows ? rows : 1), 4);
    uint8_t* th = malloc((size_t)ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4);
    double total = 0, worst = 0;
    for (int i = 0; i < n && sheet && th; i++) {
        char err[160] = "";
        TexAsset a;
        texasset_resolve(&db, pick[i], &a, err, sizeof err);
        double t0 = tl_time_seconds();
        bool ok = asset_thumb_make(&db, pick[i], samples, th, err, sizeof err);
        double dt = tl_time_seconds() - t0;
        total += dt;
        if (dt > worst) worst = dt;
        printf("  %2d %-34s %6.0f ms %s\n", i, a.id, dt * 1000, ok ? "" : err);
        if (!ok) continue;
        int cx = (i % cols) * S, cy = (i / cols) * S;
        for (int y = 0; y < S; y++)
            for (int x = 0; x < S; x++) {
                const uint8_t* s = th + ((size_t)y * ASSET_THUMB_SIZE + x) * 4;
                uint8_t* o = sheet + ((size_t)(cy + y) * S * cols + cx + x) * 4;
                memcpy(o, s, 4);
                o[3] = 255;
            }
    }
    printf("texthumbs-sheet: %d miniatura(s), média %.0f ms, pior %.0f ms, total %.2f s\n", n, n ? total * 1000 / n : 0,
           worst * 1000, total);
    bool ok = sheet && n && png_write_rgba(argc > 2 ? argv[2] : "thumbs.png", sheet, S * cols, S * rows);
    free(sheet);
    free(th);
    asset_db_free(&db);
    tl_remove_tree(root);
    return ok ? 0 : 1;
}

static int test_texturing_main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "texturing-x1") == 0) {
        test_texsubstance_all();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (argc > 1 && strcmp(argv[1], "texthumbs-sheet") == 0) return tt_thumb_sheet(argc, argv);
    if (argc > 1 && strcmp(argv[1], "bench-texturing") == 0) return tt_bench(argc, argv);
    if (argc > 2 && strcmp(argv[1], "texturing-scene") == 0) return tt_scene(argv[2]);
    test_texturing_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (g_gpu_ok) {
        test_tex_gpu(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    } else {
        printf("  (sem GPU: %s)\n", err);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
