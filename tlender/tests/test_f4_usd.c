// Block F4-4 of the plan (USD, materials and caches). Included by test_core.c after test_io_usd.c (whose usd_data_dir it
// uses); mode "f4usd" runs every item, "f4usd-p6"... one of them.
//
// P6: a stage of three layers (a shot over a dressing layer over the base) imported, edited (moved, hidden, deleted,
// rebound, a material's values, a new object) and saved as a layer over it: the three source files stay byte for byte,
// the edit layer has only `over`s and subLayers (no geometry), and importing it gives the edited scene; a second edit
// merges into the same layer; .usdc too; the link survives a .tlend. MaterialX: every Principled socket of the Standard
// Surface table goes out to a .mtlx and comes back, with textures (a channel, the normal map, a UV transform), a
// hand-written document with a nodegraph and the model's defaults, MaterialX inside USD (exported, and a stage whose
// materials only have outputs:mtlx:surface), damaged documents.
#include "fileio.h"
#include "mtlx.h"
#include "usd_layers.h"
#include "io_abc.h"
#include "mesh_attr.h"
#include "shapekey.h"
#include "nanovdb.h"
#include "vdb.h"

static const char* const F4_DIR = "f4usd_tmp";

static bool f4_write(const char* name, const char* text) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", F4_DIR, name);
    FILE* f = tl_fopen(p, "wb");
    if (!f) return false;
    fputs(text, f);
    fclose(f);
    return true;
}

static char* f4_read(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    if (b) b[n] = '\0';
    if (len) *len = (size_t)n;
    return b;
}

static int f4_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int f4_mat(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static int f4_sock(const char* name) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static float* f4_principled(Scene* s, int mi, const char* socket) {
    NodeTree* t = s->materials[mi].tree;
    int b = nodetree_surface_principled(t);
    int k = f4_sock(socket);
    return b >= 0 && k >= 0 ? t->nodes[b].in[k] : NULL;
}

static vec3 f4_world_pos(const Scene* s, int oi) {
    mat4 m = object_matrix(&s->objects[oi]);
    return v3(m.m[12], m.m[13], m.m[14]);
}

// --- P6: the stage in layers -----------------------------------------------------------------------------------------

static const char* const BASE_USDA =
    "#usda 1.0\n(\n    defaultPrim = \"World\"\n    metersPerUnit = 1\n    upAxis = \"Z\"\n)\n\n"
    "def Xform \"World\"\n{\n"
    "    def Mesh \"Cube\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
    "        int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
    "        int[] faceVertexIndices = [0, 1, 3, 2, 2, 3, 7, 6, 6, 7, 5, 4, 4, 5, 1, 0, 2, 6, 4, 0, 7, 3, 1, 5]\n"
    "        point3f[] points = [(-1, -1, -1), (-1, -1, 1), (-1, 1, -1), (-1, 1, 1), (1, -1, -1), (1, -1, 1), (1, 1, -1), (1, 1, 1)]\n"
    "        rel material:binding = </World/Looks/Red>\n"
    "        double3 xformOp:translate = (1, 0, 0)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n\n"
    "    def Mesh \"Plate\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
    "        int[] faceVertexCounts = [4]\n        int[] faceVertexIndices = [0, 1, 2, 3]\n"
    "        point3f[] points = [(-2, -2, 0), (2, -2, 0), (2, 2, 0), (-2, 2, 0)]\n"
    "        rel material:binding = </World/Looks/Red>\n"
    "        double3 xformOp:translate = (0, 0, -1)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n\n"
    "    def Sphere \"Ball\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
    "        double radius = 0.5\n        rel material:binding = </World/Looks/Red>\n    }\n\n"
    "    def Scope \"Looks\"\n    {\n"
    "        def Material \"Red\"\n        {\n            token outputs:surface.connect = </World/Looks/Red/Surf.outputs:surface>\n"
    "            def Shader \"Surf\"\n            {\n                uniform token info:id = \"UsdPreviewSurface\"\n"
    "                color3f inputs:diffuseColor = (0.8, 0.1, 0.1)\n                float inputs:roughness = 0.4\n"
    "                token outputs:surface\n            }\n        }\n"
    "        def Material \"Blue\"\n        {\n            token outputs:surface.connect = </World/Looks/Blue/Surf.outputs:surface>\n"
    "            def Shader \"Surf\"\n            {\n                uniform token info:id = \"UsdPreviewSurface\"\n"
    "                color3f inputs:diffuseColor = (0.1, 0.1, 0.8)\n                token outputs:surface\n            }\n        }\n"
    "    }\n}\n";

static const char* const DRESS_USDA =
    "#usda 1.0\n(\n    metersPerUnit = 1\n    upAxis = \"Z\"\n)\n\n"
    "over \"World\"\n{\n"
    "    over \"Ball\"\n    {\n        double3 xformOp:translate = (0, 0, 2)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n\n"
    "    def Cube \"Box\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
    "        double size = 1\n        rel material:binding = </World/Looks/Blue>\n"
    "        double3 xformOp:translate = (-3, 0, 0)\n        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n}\n";

static const char* const SHOT_USDA =
    "#usda 1.0\n(\n    defaultPrim = \"World\"\n    metersPerUnit = 1\n    upAxis = \"Z\"\n"
    "    subLayers = [\n        @./dress.usda@,\n        @./base.usda@\n    ]\n)\n\n"
    "over \"World\"\n{\n    over \"Cube\"\n    {\n        double3 xformOp:translate = (2, 0, 0)\n    }\n}\n";

static bool f4_import(Scene* s, const char* file) {
    scene_init_empty(s);
    char p[512], err[256] = "";
    snprintf(p, sizeof p, "%s/%s", F4_DIR, file);
    IoReport rep;
    bool ok = usd_import_file(s, p, NULL, &rep, err, sizeof err);
    if (!ok) printf("  importar %s: %s\n", file, err);
    return ok;
}

static bool f4_same_file(const char* name, const char* text) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", F4_DIR, name);
    char* b = f4_read(p, NULL);
    bool same = b && strcmp(b, text) == 0;
    free(b);
    return same;
}

static bool f4_save_layer(Scene* s, const char* name, int variant, char* err, size_t cap) {
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.usd_edit_layer = true;
    o.variant = variant;
    char p[512];
    snprintf(p, sizeof p, "%s/%s", F4_DIR, name);
    IoReport rep;
    return usd_export_file(s, p, &o, &rep, err, cap);
}

// Prims of a layer that carry geometry (points), counted down the tree.
static int f4_geometry_specs(const UsdPrim* p) {
    int n = usd_prop(p, "points") || usd_prop(p, "faceVertexIndices") ? 1 : 0;
    for (int i = 0; i < p->nkids; i++) n += f4_geometry_specs(p->kids[i]);
    return n;
}

static int f4_specs(const UsdPrim* p, int spec) {
    int n = p->parent && p->spec == spec ? 1 : 0;
    for (int i = 0; i < p->nkids; i++) n += f4_specs(p->kids[i], spec);
    return n;
}

static void test_f4_p6_layers(void) {
    printf("P6: USD em camadas\n");
    io_make_dir(F4_DIR);
    CHECK(f4_write("base.usda", BASE_USDA) && f4_write("dress.usda", DRESS_USDA) && f4_write("shot.usda", SHOT_USDA),
          "P6: as 3 camadas do estágio gravadas");
    Scene* s = calloc(1, sizeof *s);
    CHECK(f4_import(s, "shot.usda"), "P6: shot.usda (2 sublayers) importado");
    CHECK(s->usd_link != NULL, "P6: a cena ficou ligada ao estágio");
    int cube = f4_obj(s, "Cube"), plate = f4_obj(s, "Plate"), ball = f4_obj(s, "Ball"), box = f4_obj(s, "Box");
    CHECK(cube >= 0 && plate >= 0 && ball >= 0 && box >= 0, "P6: Cube, Plate, Ball (dress) e Box (dress) vieram");
    if (cube < 0 || plate < 0 || ball < 0 || box < 0) {
        scene_clear(s);
        free(s);
        return;
    }
    vec3 cp = f4_world_pos(s, cube), bp = f4_world_pos(s, ball);
    CHECK(fabsf(cp.x - 2.0f) < 1e-5f && fabsf(bp.z - 2.0f) < 1e-5f, "P6: a opinião mais forte de cada camada valeu (Cube x=%.3f, Ball z=%.3f)", cp.x, bp.z);
    CHECK(s->usd_link->nobj >= 4 && s->usd_link->nmat >= 2, "P6: vínculo com %d objetos e %d materiais", s->usd_link->nobj, s->usd_link->nmat);
    UsdEditCounts c0;
    usd_link_count_edits(s, &c0);
    CHECK(c0.moved + c0.hidden + c0.deleted + c0.rebound + c0.materials + c0.added == 0, "P6: logo depois de importar não há edições");
    // The edits
    s->objects[cube].loc = v3_add(s->objects[cube].loc, v3(0.5f, 1.0f, 1.5f));
    s->objects[ball].hide = true;
    int blue = f4_mat(s, "Blue"), red = f4_mat(s, "Red");
    CHECK(blue >= 0 && red >= 0, "P6: materiais Red e Blue importados");
    object_set_material(&s->objects[cube], blue);
    float* bc = red >= 0 ? f4_principled(s, red, "Base Color") : NULL;
    if (bc) bc[0] = 0.2f, bc[1] = 0.7f, bc[2] = 0.3f;
    float* rough = red >= 0 ? f4_principled(s, red, "Roughness") : NULL;
    if (rough) rough[0] = 0.9f;
    int nova = scene_add_primitive(s, PRIM_CUBE, v3(5, 6, 7));
    snprintf(s->objects[nova].name, sizeof s->objects[nova].name, "Novo");
    scene_update_world(s);
    vec3 cube_after = f4_world_pos(s, cube);
    scene_select_only(s, box);
    int freed[8];
    scene_delete_selected(s, freed, 8);
    scene_update_world(s);
    cube = f4_obj(s, "Cube"); // the indices after the deleted one moved
    plate = f4_obj(s, "Plate");
    UsdEditCounts c;
    usd_link_count_edits(s, &c);
    CHECK(c.moved == 1 && c.hidden == 1 && c.deleted == 1 && c.rebound == 1 && c.materials == 1 && c.added == 1,
          "P6: edições contadas (movidos %d, ocultos %d, apagados %d, outro material %d, materiais %d, novos %d)", c.moved,
          c.hidden, c.deleted, c.rebound, c.materials, c.added);
    // Saving over the source is refused
    char err[256] = "";
    CHECK(!f4_save_layer(s, "shot.usda", 1, err, sizeof err) && err[0], "P6: gravar por cima do arquivo de origem é recusado (%s)", err);
    CHECK(f4_save_layer(s, "shot_edit.usda", 1, err, sizeof err), "P6: camada de edições gravada (%s)", err);
    CHECK(f4_same_file("base.usda", BASE_USDA) && f4_same_file("dress.usda", DRESS_USDA) && f4_same_file("shot.usda", SHOT_USDA),
          "P6: as 3 camadas de origem ficaram iguais byte a byte");
    // The layer: subLayers, overs, no geometry
    UsdStage st;
    usd_stage_init(&st);
    char lp[512];
    snprintf(lp, sizeof lp, "%s/shot_edit.usda", F4_DIR);
    UsdLayer* L = usd_load_layer_alone(&st, lp);
    CHECK(L && L->nsub == 2 && strstr(L->sublayers[1], "shot.usda") && strstr(L->sublayers[0], "novos1"),
          "P6: subLayers = [novos1, shot.usda] (%d)", L ? L->nsub : -1);
    CHECK(L && f4_geometry_specs(L->root) == 0, "P6: a camada não tem geometria (não foi achatada)");
    CHECK(L && f4_specs(L->root, USD_SPEC_OVER) >= 5 && f4_specs(L->root, USD_SPEC_DEF) == 0, "P6: só overs (%d)",
          L ? f4_specs(L->root, USD_SPEC_OVER) : 0);
    UsdPrim* boxp = L ? usd_find_prim(&st, L->root, "/World/Box") : NULL;
    CHECK(boxp && boxp->has_active && !boxp->active, "P6: Box apagado = active false");
    usd_stage_free(&st);
    // Reopened: the edited scene
    Scene* s2 = calloc(1, sizeof *s2);
    CHECK(f4_import(s2, "shot_edit.usda"), "P6: shot_edit.usda importado");
    int c2 = f4_obj(s2, "Cube"), p2 = f4_obj(s2, "Plate"), n2 = f4_obj(s2, "Novo");
    CHECK(c2 >= 0 && p2 >= 0 && n2 >= 0 && f4_obj(s2, "Ball") < 0 && f4_obj(s2, "Box") < 0,
          "P6: Cube, Plate e Novo; Ball (invisível) e Box (inativo) fora");
    if (c2 >= 0) {
        vec3 w = f4_world_pos(s2, c2);
        CHECK(v3_len(v3_sub(w, cube_after)) < 1e-4f, "P6: Cube no lugar editado (%.3f %.3f %.3f)", w.x, w.y, w.z);
        int m = s2->objects[c2].slot_count ? s2->objects[c2].mat_slots[0] : -1;
        CHECK(m >= 0 && strcmp(s2->materials[m].name, "Blue") == 0, "P6: Cube com o material Blue");
    }
    if (p2 >= 0) {
        int m = s2->objects[p2].slot_count ? s2->objects[p2].mat_slots[0] : -1;
        float* b2 = m >= 0 ? f4_principled(s2, m, "Base Color") : NULL;
        float* r2 = m >= 0 ? f4_principled(s2, m, "Roughness") : NULL;
        CHECK(b2 && fabsf(b2[0] - 0.2f) < 1e-5f && fabsf(b2[1] - 0.7f) < 1e-5f && r2 && fabsf(r2[0] - 0.9f) < 1e-5f,
              "P6: Plate com o Red editado (cor e rugosidade)");
    }
    if (n2 >= 0) {
        vec3 w = f4_world_pos(s2, n2);
        CHECK(v3_len(v3_sub(w, v3(5, 6, 7))) < 1e-4f, "P6: Novo no lugar (%.3f %.3f %.3f)", w.x, w.y, w.z);
    }
    // A second session: move the plate, save into the same layer (merged)
    if (p2 >= 0) {
        s2->objects[p2].loc.z += 0.25f;
        scene_update_world(s2);
        vec3 plate_after = f4_world_pos(s2, p2);
        CHECK(f4_save_layer(s2, "shot_edit.usda", 1, err, sizeof err), "P6: segunda edição gravada na mesma camada (%s)", err);
        Scene* s3 = calloc(1, sizeof *s3);
        CHECK(f4_import(s3, "shot_edit.usda"), "P6: camada reaberta");
        int c3 = f4_obj(s3, "Cube"), p3 = f4_obj(s3, "Plate");
        CHECK(c3 >= 0 && p3 >= 0 && v3_len(v3_sub(f4_world_pos(s3, c3), cube_after)) < 1e-4f &&
                  v3_len(v3_sub(f4_world_pos(s3, p3), plate_after)) < 1e-4f,
              "P6: as edições das duas sessões estão na camada");
        CHECK(f4_same_file("base.usda", BASE_USDA) && f4_same_file("shot.usda", SHOT_USDA), "P6: origem intacta depois da segunda");
        scene_clear(s3);
        free(s3);
    }
    // .usdc and the .tlend
    s->objects[cube].scale = v3(2, 2, 2);
    scene_update_world(s);
    CHECK(f4_save_layer(s, "shot_edit2.usdc", 0, err, sizeof err), "P6: camada .usdc gravada (%s)", err);
    Scene* s4 = calloc(1, sizeof *s4);
    CHECK(f4_import(s4, "shot_edit2.usdc"), "P6: camada .usdc importada");
    int c4 = f4_obj(s4, "Cube");
    CHECK(c4 >= 0 && fabsf(s4->objects[c4].scale.x - 2.0f) < 1e-4f, "P6: escala editada pela camada binária");
    scene_clear(s4);
    free(s4);
    char tp[512];
    snprintf(tp, sizeof tp, "%s/ligado.tlend", F4_DIR);
    View3D view;
    view3d_init(&view);
    CHECK(scene_save_file(s, &view, tp, err, sizeof err), "P6: .tlend com o vínculo gravado");
    Scene* s5 = calloc(1, sizeof *s5);
    CHECK(scene_load_file(s5, &view, tp, err, sizeof err) && s5->usd_link, "P6: .tlend reaberto com o vínculo (%s)", err);
    if (s5->usd_link && s->usd_link) {
        bool same = s5->usd_link->nobj == s->usd_link->nobj && s5->usd_link->nmat == s->usd_link->nmat &&
                    strcmp(s5->usd_link->root, s->usd_link->root) == 0;
        for (int i = 0; same && i < s->usd_link->nobj; i++)
            same = strcmp(s5->usd_link->objs[i].xf, s->usd_link->objs[i].xf) == 0 &&
                   memcmp(s5->usd_link->objs[i].local, s->usd_link->objs[i].local, sizeof s->usd_link->objs[i].local) == 0;
        CHECK(same, "P6: o vínculo voltou igual do .tlend");
        UsdEditCounts c5;
        usd_link_count_edits(s5, &c5);
        CHECK(c5.moved == 0 && c5.added == 0, "P6: o .tlend reaberto não tem edições novas");
    }
    scene_clear(s5);
    free(s5);
    scene_clear(s2);
    free(s2);
    scene_clear(s);
    free(s);
}

// --- P6: MaterialX ---------------------------------------------------------------------------------------------------

static const char* const MTLX_SOCKS[] = { "Base Color", "Metallic", "Diffuse Roughness", "Roughness", "IOR", "Specular IOR Level",
                                          "Specular Tint", "Anisotropic", "Anisotropic Rotation", "Transmission Weight",
                                          "Subsurface Weight", "Subsurface Radius", "Subsurface Scale", "Subsurface Anisotropy",
                                          "Sheen Weight", "Sheen Tint", "Sheen Roughness", "Coat Weight", "Coat Tint",
                                          "Coat Roughness", "Coat IOR", "Emission Strength", "Emission Color",
                                          "Thin Film Thickness", "Thin Film IOR", "Alpha" };

// A material whose every socket of the table has a value apart from the defaults (seeded).
static int f4_rich_material(Scene* s, const char* name, unsigned seed) {
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "%s", name);
    int mi = io_material_from_pbr(s, &p);
    for (size_t i = 0; i < sizeof MTLX_SOCKS / sizeof MTLX_SOCKS[0]; i++) {
        float* v = f4_principled(s, mi, MTLX_SOCKS[i]);
        if (!v) continue;
        for (int k = 0; k < 3; k++) {
            seed = seed * 1664525u + 1013904223u;
            float r = (float)((seed >> 8) & 0xffff) / 65535.0f;
            v[k] = 0.05f + 0.9f * r;
        }
        if (strcmp(MTLX_SOCKS[i], "IOR") == 0 || strcmp(MTLX_SOCKS[i], "Coat IOR") == 0 || strcmp(MTLX_SOCKS[i], "Thin Film IOR") == 0) v[0] += 1.0f;
        if (strcmp(MTLX_SOCKS[i], "Thin Film Thickness") == 0) v[0] *= 500.0f;
        if (strcmp(MTLX_SOCKS[i], "Emission Strength") == 0) v[0] *= 4.0f;
    }
    return mi;
}

static int f4_compare_materials(Scene* a, int ma, Scene* b, int mb, float tol, char* worst, size_t cap) {
    int bad = 0;
    float wd = 0;
    for (size_t i = 0; i < sizeof MTLX_SOCKS / sizeof MTLX_SOCKS[0]; i++) {
        const char* sk = MTLX_SOCKS[i];
        float* ar = f4_principled(a, ma, "Anisotropic Rotation");
        if (strcmp(sk, "Anisotropic Rotation") == 0 && ar && ar[0] == 0.0f) continue; // OpenPBR has no input for it
        float* x = f4_principled(a, ma, sk);
        float* y = f4_principled(b, mb, sk);
        if (!x || !y) {
            bad++;
            continue;
        }
        int nc = node_def(NODE_BSDF_PRINCIPLED)->in[f4_sock(sk)].type == SOCK_FLOAT ? 1 : 3;
        for (int k = 0; k < nc; k++) {
            float d = fabsf(x[k] - y[k]);
            if (d > wd) {
                wd = d;
                snprintf(worst, cap, "%s[%d] %.6g x %.6g", sk, k, x[k], y[k]);
            }
            if (d > tol * fmaxf(1.0f, fabsf(x[k]))) bad++;
        }
    }
    return bad;
}

static void test_f4_p6_mtlx(void) {
    printf("P6: MaterialX\n");
    io_make_dir(F4_DIR);
    Scene* s = calloc(1, sizeof *s);
    scene_init_empty(s);
    // 1. values: every socket of the table
    int mi = f4_rich_material(s, "Rico", 7u);
    char path[512], err[256] = "", worst[128] = "";
    snprintf(path, sizeof path, "%s/rico.mtlx", F4_DIR);
    bool approx = true;
    CHECK(mtlx_export_material(s, mi, MTLX_STANDARD_SURFACE, path, &approx, err, sizeof err), "P6: .mtlx gravado (%s)", err);
    CHECK(!approx, "P6: um Principled só com valores não é aproximado");
    Scene* t = calloc(1, sizeof *t);
    scene_init_empty(t);
    int first = -1;
    int n = mtlx_import_file(t, path, &first, err, sizeof err);
    CHECK(n == 1 && first >= 0, "P6: .mtlx lido de volta (%d, %s)", n, err);
    if (first >= 0) {
        int bad = f4_compare_materials(s, mi, t, first, 1e-6f, worst, sizeof worst);
        CHECK(bad == 0, "P6: os %d sockets da tabela voltaram iguais (pior: %s)", (int)(sizeof MTLX_SOCKS / sizeof MTLX_SOCKS[0]), worst);
        CHECK(strcmp(t->materials[first].name, "Rico") == 0, "P6: nome do material mantido");
    }
    // 2. textures: base color, roughness from the green channel, the normal map, a UV transform
    char tex[600];
    snprintf(tex, sizeof tex, "%s/checker.png", usd_data_dir());
    char abs_tex[1024];
#ifdef _WIN32
    if (!_fullpath(abs_tex, tex, sizeof abs_tex)) snprintf(abs_tex, sizeof abs_tex, "%s", tex);
    for (char* c = abs_tex; *c; c++)
        if (*c == '\\') *c = '/';
#else
    if (!realpath(tex, abs_tex)) snprintf(abs_tex, sizeof abs_tex, "%s", tex);
#endif
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Texturizado");
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "%s", abs_tex);
    p.base_color_tex.channel = -1;
    p.base_color_tex.scale[0] = 2.0f, p.base_color_tex.scale[1] = 3.0f;
    p.base_color_tex.offset[0] = 0.25f;
    p.base_color_tex.rotation = 0.5f;
    p.roughness_tex = p.base_color_tex;
    p.roughness_tex.channel = 1;
    p.roughness_tex.non_color = true;
    p.roughness_tex.scale[0] = p.roughness_tex.scale[1] = 1.0f, p.roughness_tex.offset[0] = 0.0f, p.roughness_tex.rotation = 0.0f;
    p.normal_tex = p.roughness_tex;
    p.normal_tex.channel = -1;
    p.normal_strength = 0.7f;
    p.metallic = 0.3f;
    int mt = io_material_from_pbr(s, &p);
    snprintf(path, sizeof path, "%s/texturizado.mtlx", F4_DIR);
    CHECK(mtlx_export_material(s, mt, MTLX_STANDARD_SURFACE, path, &approx, err, sizeof err), "P6: material com texturas gravado");
    int ft = -1;
    CHECK(mtlx_import_file(t, path, &ft, err, sizeof err) == 1, "P6: material com texturas lido (%s)", err);
    if (ft >= 0) {
        IoPbr a, b;
        io_pbr_from_material(&s->materials[mt], &a);
        io_pbr_from_material(&t->materials[ft], &b);
        CHECK(strcmp(b.base_color_tex.path, abs_tex) == 0 && !b.base_color_tex.non_color, "P6: a textura de cor voltou (sRGB)");
        CHECK(fabsf(b.base_color_tex.scale[0] - 2.0f) < 1e-5f && fabsf(b.base_color_tex.scale[1] - 3.0f) < 1e-5f &&
                  fabsf(b.base_color_tex.offset[0] - 0.25f) < 1e-5f && fabsf(b.base_color_tex.rotation - 0.5f) < 1e-5f,
              "P6: a transformação de UV voltou pelo place2d");
        CHECK(b.roughness_tex.channel == 1 && b.roughness_tex.non_color, "P6: a rugosidade pelo canal verde (extract)");
        CHECK(b.normal_tex.path[0] && fabsf(b.normal_strength - 0.7f) < 1e-6f, "P6: o mapa de normal e a força");
        CHECK(fabsf(b.metallic - 0.3f) < 1e-6f, "P6: metálico com textura nos outros");
    }
    // 3. a hand-written document: a nodegraph, inputs left out take the model's defaults, comments
    const char* doc =
        "<?xml version=\"1.0\"?>\n<!-- escrito à mão -->\n<materialx version=\"1.38\" colorspace=\"lin_rec709\">\n"
        "  <nodegraph name=\"NG_madeira\">\n"
        "    <image name=\"img\" type=\"color3\"><input name=\"file\" type=\"filename\" value=\"madeira.png\" colorspace=\"srgb_texture\"/></image>\n"
        "    <output name=\"cor\" type=\"color3\" nodename=\"img\"/>\n  </nodegraph>\n"
        "  <standard_surface name=\"SR_madeira\" type=\"surfaceshader\">\n"
        "    <input name=\"base\" type=\"float\" value=\"0.5\"/>\n"
        "    <input name=\"base_color\" type=\"color3\" nodegraph=\"NG_madeira\" output=\"cor\"/>\n"
        "    <input name=\"metalness\" type=\"float\" value=\"0.25\"/>\n  </standard_surface>\n"
        "  <surfacematerial name=\"Madeira\" type=\"material\">\n"
        "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"SR_madeira\"/>\n  </surfacematerial>\n</materialx>\n";
    MtlxGraph* gs = NULL;
    int ng = 0;
    CHECK(mtlx_read_text(doc, strlen(doc), &gs, &ng, err, sizeof err) && ng == 1, "P6: documento à mão com nodegraph lido");
    if (ng == 1) {
        float v[4];
        CHECK(mtlx_principled_value(&gs[0], "Roughness", v) && fabsf(v[0] - 0.2f) < 1e-6f, "P6: specular_roughness ausente = 0,2 (o padrão do modelo)");
        CHECK(mtlx_principled_value(&gs[0], "Metallic", v) && fabsf(v[0] - 0.25f) < 1e-6f, "P6: metalness 0,25");
        int md = mtlx_material_from_graph(t, &gs[0], "C:/pasta", NULL, 0);
        IoPbr q;
        if (md >= 0) io_pbr_from_material(&t->materials[md], &q);
        CHECK(md >= 0 && strstr(q.base_color_tex.path, "madeira.png") && strstr(q.base_color_tex.path, "pasta"),
              "P6: a imagem do nodegraph, relativa à pasta do documento");
    }
    mtlx_graphs_free(gs, ng);
    // 4. damaged documents: no crash, a clear answer
    int crashes = 0, refused = 0;
    size_t dl = strlen(doc);
    char* buf = malloc(dl + 1);
    unsigned seed = 99;
    for (int it = 0; it < 300 && buf; it++) {
        memcpy(buf, doc, dl + 1);
        size_t len = dl;
        seed = seed * 1103515245u + 12345u;
        if (it % 3 == 0) len = seed % dl; // truncated
        else
            for (int k = 0; k < 4; k++) {
                seed = seed * 1103515245u + 12345u;
                buf[seed % dl] = (char)(seed >> 16);
            }
        buf[len] = '\0';
        MtlxGraph* g2 = NULL;
        int n2 = 0;
        bool ok = mtlx_read_text(buf, len, &g2, &n2, err, sizeof err);
        refused += !ok;
        if (ok)
            for (int k = 0; k < n2; k++) mtlx_material_from_graph(t, &g2[k], ".", NULL, 0);
        mtlx_graphs_free(g2, n2);
    }
    free(buf);
    CHECK(crashes == 0, "P6: 300 documentos danificados sem falha (%d recusados)", refused);
    // 5. MaterialX inside USD: exported next to the preview surface, read back from a stage that only has it
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    object_set_material(&s->objects[cube], mi);
    scene_select_only(s, cube);
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.variant = 1;
    o.materialx = true;
    o.selected_only = true;
    char up[512];
    snprintf(up, sizeof up, "%s/mtlx.usda", F4_DIR);
    IoReport rep;
    CHECK(usd_export_file(s, up, &o, &rep, err, sizeof err), "P6: USD com MaterialX exportado (%s)", err);
    char* text = f4_read(up, NULL);
    CHECK(text && strstr(text, "outputs:mtlx:surface.connect") && strstr(text, "ND_standard_surface_surfaceshader") &&
              strstr(text, "UsdPreviewSurface"),
          "P6: o Material leva outputs:mtlx:surface e o UsdPreviewSurface");
    // the same file without the preview surface: the importer takes the MaterialX network
    if (text) {
        char* q = strstr(text, "token outputs:surface.connect");
        if (q) memcpy(q, "token outputs:unused_.connect", 29);
        FILE* f = tl_fopen(up, "wb");
        if (f) fputs(text, f), fclose(f);
        // the preview shader itself stays but nothing points at it; make it unrecognizable too
        free(text);
        text = f4_read(up, NULL);
        char* id = text ? strstr(text, "\"UsdPreviewSurface\"") : NULL;
        if (id) memcpy(id, "\"UsdPreviewXXXXXXX\"", 19);
        f = tl_fopen(up, "wb");
        if (f && text) fputs(text, f), fclose(f);
    }
    free(text);
    Scene* u = calloc(1, sizeof *u);
    scene_init_empty(u);
    CHECK(usd_import_file(u, up, NULL, &rep, err, sizeof err), "P6: USD só com MaterialX importado (%s)", err);
    int um = -1;
    for (int i = 0; i < u->object_count; i++)
        if (u->objects[i].slot_count && u->objects[i].mat_slots[0] >= 0) um = u->objects[i].mat_slots[0];
    if (um >= 0) {
        int bad = f4_compare_materials(s, mi, u, um, 1e-5f, worst, sizeof worst);
        CHECK(bad == 0, "P6: o material veio da rede MaterialX do USD igual (pior: %s)", worst);
        CHECK(u->usd_link && u->usd_link->nmat == 1 && u->usd_link->mats[0].shader_kind == USD_SHADER_MTLX_SS,
              "P6: o vínculo sabe que o material é MaterialX");
    } else CHECK(false, "P6: o cubo importado tem material");
    scene_clear(u);
    free(u);
    scene_clear(t);
    free(t);
    scene_clear(s);
    free(s);
}

// --- I35: OpenPBR ---------------------------------------------------------------------------------------------------

static RenderCamera f4_camera(int res) {
    RenderCamera c;
    memset(&c, 0, sizeof c);
    c.pos = v3(0, -4, 0.6f);
    c.fwd = v3_norm(v3(0, 4, -0.6f));
    c.up = v3(0, 0, 1);
    c.right = v3_norm(v3_cross(c.fwd, c.up));
    c.up = v3_cross(c.right, c.fwd);
    c.half_w = c.half_h = 1.3f;
    c.ortho = true;
    c.width = c.height = res;
    return c;
}

// A smooth sphere with material mi (a copy) in a gray world with a sun, rendered by the CPU path tracer.
static float* f4_render_material(Scene* src, int mi, int res, int spp) {
    static Scene s;
    scene_init_empty(&s);
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.6f;
    s.render.world_strength = 1.0f;
    int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    scene_add_light_type(&s, v3(2, -2, 3), LIGHT_SUN);
    if (!scene_reserve_materials(&s, s.material_count + 1)) return NULL;
    Material m;
    if (!material_copy(&m, &src->materials[mi])) return NULL;
    s.materials[s.material_count++] = m;
    s.objects[sp].slot_count = 1;
    s.objects[sp].mat_slots[0] = s.material_count - 1;
    mesh_set_smooth(&s.meshes[s.objects[sp].mesh], true);
    scene_update_world(&s);
    RenderCamera cam = f4_camera(res);
    float* img = cpu_image(&s, &cam, spp);
    scene_clear(&s);
    return img;
}

static void test_f4_i35_openpbr(void) {
    printf("I35: OpenPBR\n");
    io_make_dir(F4_DIR);
    Scene* s = calloc(1, sizeof *s);
    scene_init_empty(s);
    int mi = f4_rich_material(s, "Ouro", 11u);
    float* ar = f4_principled(s, mi, "Anisotropic Rotation");
    if (ar) ar[0] = 0.0f; // OpenPBR turns the anisotropy by the tangent: no input for the rotation
    char path[512], err[256] = "", worst[128] = "";
    snprintf(path, sizeof path, "%s/ouro_openpbr.mtlx", F4_DIR);
    bool approx = true;
    CHECK(mtlx_export_material(s, mi, MTLX_OPEN_PBR, path, &approx, err, sizeof err) && !approx, "I35: .mtlx OpenPBR gravado sem aproximação (%s)", err);
    char* text = f4_read(path, NULL);
    CHECK(text && strstr(text, "<open_pbr_surface") && strstr(text, "thin_film_weight") && strstr(text, "fuzz_weight"),
          "I35: o documento usa open_pbr_surface (fuzz, thin film)");
    free(text);
    Scene* t = calloc(1, sizeof *t);
    scene_init_empty(t);
    int first = -1;
    CHECK(mtlx_import_file(t, path, &first, err, sizeof err) == 1, "I35: OpenPBR lido de volta (%s)", err);
    if (first >= 0) {
        int bad = f4_compare_materials(s, mi, t, first, 1e-6f, worst, sizeof worst);
        CHECK(bad == 0, "I35: os sockets voltaram iguais pelo OpenPBR (pior: %s)", worst);
        // The acceptance: the same render within the limit (CPU path tracer, 48 x 48, 64 samples)
        float* a = f4_render_material(s, mi, 48, 64);
        float* b = f4_render_material(t, first, 48, 64);
        double mean = 0.0, mx = 0.0, lum = 0.0;
        for (int i = 0; a && b && i < 48 * 48 * 3; i++) {
            double d = fabs((double)a[i] - b[i]);
            mean += d;
            lum += a[i];
            if (d > mx) mx = d;
        }
        mean /= 48.0 * 48.0 * 3.0;
        lum /= 48.0 * 48.0 * 3.0;
        CHECK(a && b && lum > 0.05 && mean <= 1e-4,
              "I35: render do material original x o que voltou do OpenPBR: diferença média %.6f, máxima %.6f (média da imagem %.3f)", mean,
              mx, lum);
        printf("  render OpenPBR ida e volta: diferença média %.6f, máxima %.6f (média da imagem %.3f)\n", mean, mx, lum);
        free(a);
        free(b);
    }
    // The thin film: in the file with its weight; a document that leaves the weight out has none
    float* tk = f4_principled(s, mi, "Thin Film Thickness");
    CHECK(tk && tk[0] > 0, "I35: o material de teste tem película fina");
    const char* doc =
        "<?xml version=\"1.0\"?>\n<materialx version=\"1.39\">\n"
        "  <open_pbr_surface name=\"SR\" type=\"surfaceshader\">\n"
        "    <input name=\"base_color\" type=\"color3\" value=\"0.2, 0.4, 0.6\" />\n"
        "    <input name=\"thin_film_thickness\" type=\"float\" value=\"0.7\" />\n  </open_pbr_surface>\n"
        "  <surfacematerial name=\"Azul\" type=\"material\">\n"
        "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"SR\" />\n  </surfacematerial>\n</materialx>\n";
    MtlxGraph* gs = NULL;
    int ng = 0;
    CHECK(mtlx_read_text(doc, strlen(doc), &gs, &ng, err, sizeof err) && ng == 1, "I35: documento OpenPBR à mão lido");
    if (ng == 1) {
        float v[4];
        CHECK(mtlx_principled_value(&gs[0], "Thin Film Thickness", v) && v[0] == 0.0f, "I35: sem thin_film_weight a película fica desligada");
        CHECK(mtlx_principled_value(&gs[0], "Roughness", v) && fabsf(v[0] - 0.3f) < 1e-6f, "I35: specular_roughness ausente = 0,3 (padrão do OpenPBR)");
        CHECK(mtlx_principled_value(&gs[0], "Coat IOR", v) && fabsf(v[0] - 1.6f) < 1e-6f, "I35: coat_ior ausente = 1,6");
        CHECK(mtlx_principled_value(&gs[0], "Subsurface Radius", v) && fabsf(v[1] - 0.5f) < 1e-6f && fabsf(v[2] - 0.25f) < 1e-6f,
              "I35: subsurface_radius_scale ausente = (1, 0,5, 0,25)");
        CHECK(mtlx_principled_value(&gs[0], "Base Color", v) && fabsf(v[2] - 0.6f) < 1e-6f, "I35: base_color com base_weight ausente = 1");
    }
    mtlx_graphs_free(gs, ng);
    // A rotation of the anisotropy is reported
    if (ar) ar[0] = 0.25f;
    CHECK(mtlx_export_material(s, mi, MTLX_OPEN_PBR, path, &approx, err, sizeof err) && approx, "I35: rotação anisotrópica = aproximado");
    if (ar) ar[0] = 0.0f;
    // OpenPBR inside USD (.usdc)
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    s->objects[cube].slot_count = 1;
    s->objects[cube].mat_slots[0] = mi;
    scene_select_only(s, cube);
    IoExportOptions o;
    io_format_defaults(&g_io_usd, NULL, &o);
    o.variant = 0;
    o.materialx = true;
    o.materialx_model = MTLX_OPEN_PBR;
    o.selected_only = true;
    char up[512];
    snprintf(up, sizeof up, "%s/openpbr.usdc", F4_DIR);
    IoReport rep;
    CHECK(usd_export_file(s, up, &o, &rep, err, sizeof err), "I35: USD .usdc com OpenPBR exportado (%s)", err);
    UsdStage st;
    usd_stage_init(&st);
    bool found = false;
    if (usd_open_stage(&st, up)) {
        usd_assign_paths(&st);
        UsdPrim* mat = NULL;
        UsdPrim* stack[256];
        int n = 0;
        stack[n++] = st.root;
        while (n && !mat) {
            UsdPrim* p = stack[--n];
            if (strcmp(p->type_name, "Material") == 0) mat = p;
            for (int i = 0; i < p->nkids && n < 256; i++) stack[n++] = p->kids[i];
        }
        MtlxGraph g;
        mtlx_graph_init(&g);
        if (mat && usd_mtlx_read(&st, mat, &g)) {
            float v[4], w[4];
            float* ci = f4_principled(s, mi, "Coat IOR");
            found = strcmp(g.nodes[g.surface].cat, "open_pbr_surface") == 0 && mtlx_principled_value(&g, "Coat IOR", v) && ci &&
                    fabsf(v[0] - ci[0]) < 1e-6f && mtlx_principled_value(&g, "Thin Film Thickness", w) && fabsf(w[0] - tk[0]) < 1e-3f;
        }
        mtlx_graph_free(&g);
    }
    usd_stage_free(&st);
    CHECK(found, "I35: o .usdc tem a rede ND_open_pbr_surface_surfaceshader com os valores");
    scene_clear(t);
    free(t);
    scene_clear(s);
    free(s);
}

// --- M6c: Alembic and USD keep the mesh data ------------------------------------------------------------------------

// A cube with a material, four attributes (a corner color, a point color, a face float, a second UV map) and two shape
// keys; two more cubes sharing one mesh (Alt+D). Returns the first cube; *shared_a / *shared_b the pair.
static int f4_m6c_scene(Scene* s, int* shared_a, int* shared_b) {
    scene_init_empty(s);
    int c = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    snprintf(s->objects[c].name, sizeof s->objects[c].name, "Rico");
    Mesh* m = &s->meshes[s->objects[c].mesh];
    float* col = mesh_attr_ensure(m, "Col", MESH_ATTR_CORNER, 4, true);
    for (uint32_t l = 0; col && l < m->loop_count; l++)
        col[4 * l] = (float)l / m->loop_count, col[4 * l + 1] = 0.25f, col[4 * l + 2] = 1.0f - (float)l / m->loop_count, col[4 * l + 3] = 0.5f;
    float* tint = mesh_attr_ensure(m, "Tint", MESH_ATTR_POINT, 3, true);
    for (uint32_t v = 0; tint && v < m->vert_count; v++) tint[3 * v] = 0.1f * v, tint[3 * v + 1] = 0.5f, tint[3 * v + 2] = 0.05f * v;
    float* peso = mesh_attr_ensure(m, "Peso", MESH_ATTR_FACE, 1, false);
    for (uint32_t f = 0; peso && f < m->face_count; f++) peso[f] = 0.125f * f;
    float* uv2 = mesh_attr_ensure(m, "UVMap2", MESH_ATTR_CORNER, 2, false);
    for (uint32_t l = 0; uv2 && l < m->loop_count; l++) uv2[2 * l] = 0.5f * m->uv[l][0] + 0.25f, uv2[2 * l + 1] = 0.5f * m->uv[l][1];
    mesh_attr_changed(m, "Col"), mesh_attr_changed(m, "Tint"), mesh_attr_changed(m, "Peso"), mesh_attr_changed(m, "UVMap2");
    shapekey_add(m, "Basis", false);
    int k1 = shapekey_add(m, "Sorriso", false), k2 = shapekey_add(m, "Piscar", false);
    vec3* d = calloc(m->vert_count, sizeof *d);
    for (uint32_t v = 0; d && v < m->vert_count; v++) d[v] = v < 4 ? v3(0.1f * (v + 1), 0, 0.2f) : v3(0, 0, 0);
    if (d) shapekey_set_offsets(m, k1, d);
    for (uint32_t v = 0; d && v < m->vert_count; v++) d[v] = v >= 4 ? v3(0, -0.3f, 0) : v3(0, 0, 0);
    if (d) shapekey_set_offsets(m, k2, d);
    free(d);
    shapekey_set_value(m, k1, 0.3f);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Vermelho");
    p.base_color[0] = 0.9f, p.base_color[1] = 0.1f, p.base_color[2] = 0.05f;
    p.roughness = 0.35f;
    p.metallic = 0.2f;
    int mi = io_material_from_pbr(s, &p);
    object_set_material(&s->objects[c], mi);
    int a = scene_add_primitive(s, PRIM_CUBE, v3(4, 0, 0));
    int b = scene_add_primitive(s, PRIM_CUBE, v3(8, 0, 0));
    snprintf(s->objects[a].name, sizeof s->objects[a].name, "Inst_A");
    snprintf(s->objects[b].name, sizeof s->objects[b].name, "Inst_B");
    s->meshes[s->objects[b].mesh].refcount--;
    s->objects[b].mesh = s->objects[a].mesh; // Alt+D
    s->meshes[s->objects[a].mesh].refcount++;
    object_set_material(&s->objects[a], mi);
    object_set_material(&s->objects[b], mi);
    scene_update_world(s);
    scene_evaluate(s, -1);
    *shared_a = a, *shared_b = b;
    return c;
}

static float f4_attr_diff(const Mesh* a, const Mesh* b, const char* name, int* comps) {
    const MeshAttr* x = mesh_attr_find(a, name);
    const MeshAttr* y = mesh_attr_find(b, name);
    if (!x || !y || x->comps != y->comps || x->domain != y->domain || x->count != y->count) return 1e9f;
    if (comps) *comps = y->comps;
    float d = 0;
    for (uint32_t i = 0; i < x->count * x->comps; i++) d = fmaxf(d, fabsf(x->data[i] - y->data[i]));
    return d;
}

static void f4_m6c_check(const char* fmt, Scene* s, int rico, Scene* t, bool usd) {
    int r = f4_obj(t, "Rico");
    CHECK(r >= 0, "M6c %s: Rico voltou", fmt);
    if (r < 0) return;
    const Mesh* a = &s->meshes[s->objects[rico].mesh];
    const Mesh* b = &t->meshes[t->objects[r].mesh];
    static const char* const names[4] = { "Col", "Tint", "Peso", "UVMap2" };
    for (int i = 0; i < 4; i++) {
        int c = 0;
        float d = f4_attr_diff(a, b, names[i], &c);
        CHECK(d < 1e-6f, "M6c %s: atributo %s volta igual (%d componentes, diferença %g)", fmt, names[i], c, d);
    }
    const MeshAttr* col = mesh_attr_find(b, "Col");
    CHECK(col && col->is_color && mesh_attr_first_color(b), "M6c %s: Col continua um atributo de cor", fmt);
    // shape keys: names, shapes and the value
    bool keys = b->sk && b->sk->count == 3;
    float worst = 0;
    for (int k = 1; keys && k < 3; k++) {
        keys = strcmp(b->sk->keys[k].name, a->sk->keys[k].name) == 0;
        vec3* pa = malloc(sizeof(vec3) * a->vert_count);
        vec3* pb = malloc(sizeof(vec3) * b->vert_count);
        if (pa && pb && a->vert_count == b->vert_count) {
            shapekey_positions(a, k, pa);
            shapekey_positions(b, k, pb);
            for (uint32_t v = 0; v < a->vert_count; v++) worst = fmaxf(worst, v3_len(v3_sub(pa[v], pb[v])));
        } else keys = false;
        free(pa), free(pb);
    }
    CHECK(keys && worst < 1e-5f, "M6c %s: shape keys Sorriso e Piscar com as formas (erro %g)", fmt, worst);
    CHECK(keys && fabsf(b->sk->keys[1].value - 0.3f) < 1e-5f, "M6c %s: o valor da shape key (0,3) voltou", fmt);
    if (usd) {
        int mi = t->objects[r].slot_count ? t->objects[r].mat_slots[0] : -1;
        IoPbr q;
        if (mi >= 0) io_pbr_from_material(&t->materials[mi], &q);
        CHECK(mi >= 0 && fabsf(q.base_color[0] - 0.9f) < 1e-5f && fabsf(q.roughness - 0.35f) < 1e-5f && fabsf(q.metallic - 0.2f) < 1e-5f,
              "M6c %s: material UsdPreviewSurface com cor, rugosidade e metálico", fmt);
        int ia = f4_obj(t, "Inst_A"), ib = f4_obj(t, "Inst_B");
        CHECK(ia >= 0 && ib >= 0 && t->objects[ia].mesh == t->objects[ib].mesh, "M6c %s: Inst_A e Inst_B dividem a malha", fmt);
        if (ib >= 0) {
            vec3 w = f4_world_pos(t, ib);
            CHECK(fabsf(w.x - 8.0f) < 1e-4f, "M6c %s: a instância no lugar dela (x=%.3f)", fmt, w.x);
        }
    }
}

static void test_f4_m6c(void) {
    printf("M6c: Alembic e USD mais completos\n");
    io_make_dir(F4_DIR);
    Scene* s = calloc(1, sizeof *s);
    int ia, ib;
    int rico = f4_m6c_scene(s, &ia, &ib);
    char err[256] = "", path[512];
    static const char* const ext[3] = { "usda", "usdc", "abc" };
    for (int v = 0; v < 3; v++) {
        IoExportOptions o;
        IoReport rep;
        snprintf(path, sizeof path, "%s/m6c.%s", F4_DIR, ext[v]);
        bool ok;
        if (v < 2) {
            io_format_defaults(&g_io_usd, NULL, &o);
            o.variant = v == 0 ? 1 : 0;
            ok = usd_export_file(s, path, &o, &rep, err, sizeof err);
        } else {
            io_format_defaults(&g_io_abc, NULL, &o);
            ok = abc_export_file(s, path, &o, &rep, err, sizeof err);
        }
        CHECK(ok, "M6c: .%s gravado (%s)", ext[v], err);
        if (v == 0) {
            char* text = f4_read(path, NULL);
            CHECK(text && strstr(text, "color4f[] primvars:Col") && strstr(text, "texCoord2f[] primvars:UVMap2") &&
                      strstr(text, "prepend references = [</"),
                  "M6c: o .usda tem primvars de cor e de UV e a referência da instância");
            free(text);
        }
        Scene* t = calloc(1, sizeof *t);
        scene_init_empty(t);
        IoImportOptions io;
        io_format_defaults(v < 2 ? &g_io_usd : &g_io_abc, &io, NULL);
        ok = v < 2 ? usd_import_file(t, path, &io, &rep, err, sizeof err) : abc_import_file(t, path, &io, &rep, err, sizeof err);
        CHECK(ok, "M6c: .%s importado (%s)", ext[v], err);
        if (ok) f4_m6c_check(ext[v], s, rico, t, v < 2);
        scene_clear(t);
        free(t);
    }
    scene_clear(s);
    free(s);
}

// --- S41: every cache through Alembic and USD ------------------------------------------------------------------------

// The world positions of an object's evaluated mesh at a frame (the cache modifier reads its file).
static vec3* f4_eval_world(Scene* s, int obj, int f, uint32_t* n) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_evaluate(s, -1);
    const Mesh* m = object_eval_mesh(s, &s->objects[obj]);
    mat4 w = object_matrix(&s->objects[obj]);
    *n = m ? m->vert_count : 0;
    vec3* out = malloc(sizeof(vec3) * (*n ? *n : 1));
    for (uint32_t i = 0; out && i < *n; i++) out[i] = mat4_mul_point(w, m->co[i]);
    return out;
}

static bool f4_cache_export(Scene* s, const char* file, int f0, int f1, char* err, size_t cap) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", F4_DIR, file);
    IoExportOptions o;
    IoReport rep;
    bool usd = strstr(file, ".usd") != NULL;
    io_format_defaults(usd ? &g_io_usd : &g_io_abc, NULL, &o);
    o.animation = true;
    o.apply_deform = true;
    o.frame_start = f0, o.frame_end = f1, o.frame_step = 1;
    if (usd) o.variant = strstr(file, ".usda") ? 1 : 0;
    return usd ? usd_export_file(s, path, &o, &rep, err, cap) : abc_export_file(s, path, &o, &rep, err, cap);
}

static bool f4_cache_import(Scene* t, const char* file, char* err, size_t cap) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", F4_DIR, file);
    scene_init_empty(t);
    IoImportOptions o;
    IoReport rep;
    bool usd = strstr(file, ".usd") != NULL;
    io_format_defaults(usd ? &g_io_usd : &g_io_abc, &o, NULL);
    o.animation = true;
    return usd ? usd_import_file(t, path, &o, &rep, err, cap) : abc_import_file(t, path, &o, &rep, err, cap);
}

static int f4_obj_prefix(const Scene* s, const char* prefix) {
    for (int i = 0; i < s->object_count; i++)
        if (strncmp(s->objects[i].name, prefix, strlen(prefix)) == 0) return i;
    return -1;
}

static void test_f4_s41(void) {
    printf("S41: Alembic e USD para todos os caches\n");
    io_make_dir(F4_DIR);
    static const char* const files[3] = { "s41.usdc", "s41.usda", "s41.abc" };
    char err[256] = "";
    // 1. Cloth (the same for soft bodies and ropes: a deformed mesh): a plane falling on a sphere, 20 frames simulated
    {
        Scene* s = calloc(1, sizeof *s);
        scene_init_empty(s);
        s->frame_start = 1, s->frame_end = 20;
        int sph = scene_add_uv_sphere(s, 24, 12, 0.5f, v3(0, 0, 0));
        s->objects[sph].collision.use = true;
        int cl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0.8f));
        snprintf(s->objects[cl].name, sizeof s->objects[cl].name, "Tecido");
        cloth_scene_grid(s, cl, 11, 1.6f);
        int mi = mods_add(s, cl, MOD_CLOTH);
        s->mods.items[mi].cloth.frame_end = 20;
        s->mods.items[mi].cloth.use_gpu = false;
        const int nv = 121;
        vec3* played = malloc(sizeof *played * nv * 21);
        for (int f = 1; f <= 20; f++) {
            cloth_scene_frame(s, f);
            cloth_scene_world(s, cl, played + (size_t)nv * f, nv);
        }
        float fall = played[(size_t)nv * 1].z - played[(size_t)nv * 20].z;
        CHECK(fall > 0.1f, "S41 tecido: simulado (caiu %.3f)", fall);
        for (int v = 0; v < 3; v++) {
            CHECK(f4_cache_export(s, files[v], 1, 20, err, sizeof err), "S41 tecido: %s gravado (%s)", files[v], err);
            Scene* t = calloc(1, sizeof *t);
            bool ok = f4_cache_import(t, files[v], err, sizeof err);
            int o = ok ? f4_obj(t, "Tecido") : -1;
            CHECK(o >= 0 && t->objects[o].cache_modifier, "S41 tecido: %s importado com o Mesh Sequence Cache (%s)", files[v], err);
            float worst = 0;
            static const int fr[3] = { 1, 10, 20 };
            for (int q = 0; o >= 0 && q < 3; q++) {
                int f = fr[q];
                uint32_t n;
                vec3* w = f4_eval_world(t, o, f, &n);
                if (!w || n != (uint32_t)nv) worst = 1e9f;
                for (uint32_t i = 0; w && i < n && n == (uint32_t)nv; i++)
                    worst = fmaxf(worst, v3_len(v3_sub(w[i], played[(size_t)nv * f + i])));
                free(w);
            }
            CHECK(o >= 0 && worst < 1e-4f, "S41 tecido %s: quadros 1, 10 e 20 iguais à simulação (erro %.2g)", files[v], worst);
            scene_clear(t);
            free(t);
        }
        free(played);
        scene_clear(s);
        free(s);
    }
    // 2. A topology that changes every frame (a liquid's surface): Blender's topo.abc read by the cache, out again
    {
        char src[600];
        snprintf(src, sizeof src, "%s/../abc/v501/topo.abc", usd_data_dir());
        Scene* s = calloc(1, sizeof *s);
        scene_init_empty(s);
        IoImportOptions io;
        IoReport rep;
        io_format_defaults(&g_io_abc, &io, NULL);
        bool ok = abc_import_file(s, src, &io, &rep, err, sizeof err);
        int o = -1;
        for (int i = 0; ok && i < s->object_count; i++)
            if (s->objects[i].cache_modifier) o = i;
        CHECK(o >= 0, "S41 topologia: topo.abc (Blender 5.1) com cache (%s)", err);
        if (o >= 0) {
            char name[TL_NAME_LEN];
            snprintf(name, sizeof name, "%s", s->objects[o].name);
            int f0 = s->frame_start, f1 = s->frame_end;
            uint32_t counts[3];
            int frames[3] = { f0, (f0 + f1) / 2, f1 };
            vec3* ref[3];
            for (int k = 0; k < 3; k++) ref[k] = f4_eval_world(s, o, frames[k], &counts[k]);
            CHECK(counts[0] != counts[2] || counts[0] != counts[1], "S41 topologia: o número de vértices muda (%u, %u, %u)", counts[0],
                  counts[1], counts[2]);
            for (int v = 0; v < 3; v++) {
                CHECK(f4_cache_export(s, files[v], f0, f1, err, sizeof err), "S41 topologia: %s gravado (%s)", files[v], err);
                Scene* t = calloc(1, sizeof *t);
                bool ok2 = f4_cache_import(t, files[v], err, sizeof err);
                int to = ok2 ? f4_obj(t, name) : -1;
                float worst = 0;
                bool same_counts = to >= 0;
                for (int k = 0; to >= 0 && k < 3; k++) {
                    uint32_t n;
                    vec3* w = f4_eval_world(t, to, frames[k], &n);
                    same_counts &= n == counts[k];
                    for (uint32_t i = 0; w && ref[k] && n == counts[k] && i < n; i++) worst = fmaxf(worst, v3_len(v3_sub(w[i], ref[k][i])));
                    free(w);
                }
                CHECK(same_counts && worst < 1e-4f, "S41 topologia %s: os 3 quadros com os mesmos vértices (erro %.2g)", files[v], worst);
                scene_clear(t);
                free(t);
            }
            for (int k = 0; k < 3; k++) free(ref[k]);
        }
        scene_clear(s);
        free(s);
    }
    // 3. Particles: the points of an emitter, frame by frame
    {
        Scene* s = calloc(1, sizeof *s);
        scene_init_empty(s);
        s->frame_start = 1, s->frame_end = 12;
        vec3 v0 = v3(0, 0, 0);
        int em = pt_mesh_object(s, "Emissor", &v0, 1, NULL, 0, v3(0, 0, 1));
        int sys = particles_add_system(s, em);
        ParticleSettings* ps = pt_settings(s, sys);
        ps->count = 30;
        ps->frame_start = 1;
        ps->frame_end = 10;
        ps->lifetime = 50;
        ps->emit_from = PART_FROM_VERT;
        ps->normal_factor = 0.0f;
        ps->object_align_factor = v3(1.0f, 0.5f, 2.0f);
        int frames[2] = { 6, 12 };
        ParticleSpheres ref[2];
        for (int k = 0; k < 2; k++) {
            s->frame_current = frames[k];
            scene_evaluate(s, -1);
            memset(&ref[k], 0, sizeof ref[k]);
            particles_render_spheres(s, true, &ref[k]);
        }
        CHECK(ref[0].count > 0 && ref[1].count > ref[0].count, "S41 partículas: %d e %d no ar nos quadros 6 e 12", ref[0].count, ref[1].count);
        for (int v = 0; v < 3; v++) {
            CHECK(f4_cache_export(s, files[v], 1, 12, err, sizeof err), "S41 partículas: %s gravado (%s)", files[v], err);
            Scene* t = calloc(1, sizeof *t);
            bool ok = f4_cache_import(t, files[v], err, sizeof err);
            int po = ok ? f4_obj_prefix(t, "Emissor_particulas") : -1;
            CHECK(po >= 0 && t->objects[po].type == OBJ_MESH, "S41 partículas: %s importado como nuvem de pontos (%s)", files[v], err);
            float worst = 0, rworst = 0;
            bool counts = po >= 0;
            for (int k = 0; po >= 0 && k < 2; k++) {
                uint32_t n;
                vec3* w = f4_eval_world(t, po, frames[k], &n);
                counts &= (int)n == ref[k].count;
                const Mesh* m = object_eval_mesh(t, &t->objects[po]);
                const MeshAttr* r = m ? mesh_attr_find(m, "radius") : NULL;
                for (int i = 0; w && i < ref[k].count && (int)n == ref[k].count; i++) {
                    worst = fmaxf(worst, v3_len(v3_sub(w[i], v3(ref[k].data[4 * i], ref[k].data[4 * i + 1], ref[k].data[4 * i + 2]))));
                    if (r && (uint32_t)i < r->count) rworst = fmaxf(rworst, fabsf(r->data[i] - ref[k].data[4 * i + 3]));
                    else rworst = 1e9f;
                }
                free(w);
            }
            CHECK(counts && worst < 1e-4f && rworst < 1e-6f, "S41 partículas %s: quadros 6 e 12 com as mesmas posições (erro %.2g) e raios (%.2g)",
                  files[v], worst, rworst);
            scene_clear(t);
            free(t);
        }
        for (int k = 0; k < 2; k++) particles_spheres_free(&ref[k]);
        scene_clear(s);
        free(s);
    }
}

// --- S40: OpenVDB 13 and NanoVDB ------------------------------------------------------------------------------------

// Every active voxel of a's grids, by name, in b with the same value and active; the same transform. Returns the worst
// difference (1e9 when something is missing).
static double f4_vdb_diff(const VolumeGridSet* a, const VolumeGridSet* b, long* voxels) {
    double worst = 0;
    *voxels = 0;
    for (int gi = 0; gi < a->count; gi++) {
        const VolumeGrid* g = &a->grids[gi];
        const VolumeGrid* h = volume_set_find(b, g->name);
        if (!h || h->type != g->type || h->grid_class != g->grid_class) return 1e9;
        for (int k = 0; k < 16; k++) worst = fmax(worst, fabs((double)g->xform.m[k] - h->xform.m[k]));
        int c = volume_grid_components(g);
        for (int li = 0; li < g->leaf_count; li++) {
            const VolumeLeaf* f = &g->leaves[li];
            const VolumeLeaf* f2 = volume_grid_leaf(h, f->origin[0], f->origin[1], f->origin[2]);
            for (int o = 0; o < VG_LEAF_VOXELS; o++) {
                if (!((f->active[o >> 6] >> (o & 63)) & 1)) continue;
                (*voxels)++;
                if (!f2 || !((f2->active[o >> 6] >> (o & 63)) & 1)) return 1e9;
                for (int k = 0; k < c; k++) worst = fmax(worst, fabs((double)f->values[o * c + k] - f2->values[o * c + k]));
            }
        }
    }
    return worst;
}

static void test_f4_s40(void) {
    printf("S40: NanoVDB e OpenVDB 13\n");
    io_make_dir(F4_DIR);
    char path[1024], err[256] = "";
    // OpenVDB 13: the files of Blender 5.3's OpenVDB 13.0.0 (format 225); the whole comparison is in the "vdb" mode
    static const char* const v13[] = { "ovdb13_py_fog_full", "ovdb13_py_half", "ovdb13_py_levelset", "blender53_smoke_blosc_16" };
    for (size_t i = 0; i < sizeof v13 / sizeof v13[0]; i++) {
        snprintf(path, sizeof path, "%s/tests/data/vdb/%s.vdb", TLENDER_SOURCE_DIR, v13[i]);
        VdbInfo info;
        bool ok = vdb_probe(path, &info, err, sizeof err);
        CHECK(ok && info.file_version == 225, "S40: %s é do OpenVDB 13 (formato %d)", v13[i], ok ? info.file_version : -1);
    }
    // NanoVDB: the OpenVDB 13 files (float, half, vec3, a level set, transforms with rotation) out to .nvdb and back
    static const char* const src[] = { "ovdb13_py_fog_full", "ovdb13_py_levelset", "blender53_smoke_blosc_32" };
    for (size_t i = 0; i < sizeof src / sizeof src[0]; i++) {
        snprintf(path, sizeof path, "%s/tests/data/vdb/%s.vdb", TLENDER_SOURCE_DIR, src[i]);
        VolumeGridSet a, b;
        bool ok = vdb_read(path, &a, NULL, 0, err, sizeof err);
        CHECK(ok, "S40: %s lido (%s)", src[i], err);
        if (!ok) continue;
        char out[512];
        snprintf(out, sizeof out, "%s/%s.nvdb", F4_DIR, src[i]);
        ok = nanovdb_write(out, &a, err, sizeof err);
        CHECK(ok, "S40: %s gravado em NanoVDB (%s)", src[i], err);
        // the file: "NanoVDB2" header, the grid buffers "NanoVDB1", version 32.11, 32-byte sizes
        size_t len = 0;
        char* raw = ok ? f4_read(out, &len) : NULL;
        bool head = raw && len > 16 + 176 && memcmp(raw, "NanoVDB2", 8) == 0;
        size_t at = 0;
        int grids = 0;
        bool sizes = head;
        while (raw && head && at + 16 + 176 <= len) {
            uint64_t gsize;
            uint32_t ns;
            memcpy(&gsize, raw + at + 16, 8);
            memcpy(&ns, raw + at + 16 + 136, 4);
            size_t buf = at + 16 + 176 + ns;
            sizes &= gsize % 32 == 0 && buf + gsize <= len && memcmp(raw + buf, "NanoVDB1", 8) == 0;
            uint32_t ver;
            memcpy(&ver, raw + buf + 16, 4);
            sizes &= ver >> 21 == 32;
            at = buf + gsize;
            grids++;
        }
        CHECK(sizes && at == len && grids > 0, "S40: %s: %d grades, cabeçalho NanoVDB2, buffers NanoVDB1 32.x alinhados", src[i], grids);
        free(raw);
        ok = ok && nanovdb_read(out, &b, err, sizeof err);
        CHECK(ok, "S40: %s.nvdb lido de volta (%s)", src[i], err);
        if (ok) {
            long voxels;
            double d = f4_vdb_diff(&a, &b, &voxels);
            CHECK(d < 1e-6, "S40: %s: %ld voxels ativos iguais pelo NanoVDB (diferença %.2g)", src[i], voxels, d);
            volume_set_free(&b);
        }
        volume_set_free(&a);
    }
    // Damaged NanoVDB files: no crash
    snprintf(path, sizeof path, "%s/ovdb13_py_fog_full.nvdb", F4_DIR);
    size_t len = 0;
    char* raw = f4_read(path, &len);
    int refused = 0;
    unsigned seed = 7;
    for (int it = 0; raw && it < 150; it++) {
        char* m = malloc(len);
        memcpy(m, raw, len);
        size_t n = len;
        seed = seed * 1103515245u + 12345u;
        if (it % 3 == 0) n = seed % len;
        else
            for (int k = 0; k < 8; k++) {
                seed = seed * 1103515245u + 12345u;
                m[seed % len] = (char)(seed >> 16);
            }
        char dp[512];
        snprintf(dp, sizeof dp, "%s/danificado.nvdb", F4_DIR);
        FILE* f = tl_fopen(dp, "wb");
        if (f) fwrite(m, 1, n, f), fclose(f);
        VolumeGridSet b;
        if (!nanovdb_read(dp, &b, err, sizeof err)) refused++;
        else volume_set_free(&b);
        free(m);
    }
    free(raw);
    CHECK(raw != NULL, "S40: 150 NanoVDB danificados sem falha (%d recusados)", refused);
}

static void test_f4_usd_all(void) {
    test_f4_p6_layers();
    test_f4_p6_mtlx();
    test_f4_i35_openpbr();
    test_f4_m6c();
    test_f4_s41();
    test_f4_s40();
}

static int test_f4_usd_main(int argc, char** argv) {
    const char* m = argv[1];
    if (strcmp(m, "f4usd") == 0) test_f4_usd_all();
    else if (strcmp(m, "f4usd-p6") == 0) {
        test_f4_p6_layers();
        test_f4_p6_mtlx();
    } else if (strcmp(m, "f4usd-i35") == 0) test_f4_i35_openpbr();
    else if (strcmp(m, "f4usd-m6c") == 0) test_f4_m6c();
    else if (strcmp(m, "f4usd-s41") == 0) test_f4_s41();
    else if (strcmp(m, "f4usd-s40") == 0) test_f4_s40();
    else {
        printf("modos: f4usd, f4usd-p6, f4usd-i35, f4usd-m6c, f4usd-s41, f4usd-s40\n");
        return 2;
    }
    (void)argc;
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
