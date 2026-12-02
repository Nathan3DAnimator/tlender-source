// OBJ, PLY and STL import/export tests (tlender_tests obj...; included by test_core.c). test_io_obj_all runs in the whole suite;
// test_io_obj_main gets every mode starting with the format's prefix (see test_core.c), for benches and file dumps.
//
// The reference files in tests/data/obj come from Blender's own exporters (blender_*) or were written by hand (edge*),
// and each has a JSON with what Blender's importer makes of it (tools/obj_ref.py): the import is compared with it
// (objects, transforms, vertices, faces, UVs, shading, material slots and Principled values, textures).
#include <direct.h>

// Most faces of the object's mesh are smooth.
#define OT_SMOOTH(s, o) (mesh_smooth_face_count(&(s)->meshes[(o)->mesh]) * 2 > (s)->meshes[(o)->mesh].face_count)

#include "io_obj.h"
#include "io_obj_internal.h"
#include "mesh_attr.h"

static char g_ot_dir[600];
static int g_ot_merge = -1; // >= 0: the Merge Vertices option of the next imports

static const char* ot_path(const char* name) {
    static char buf[4][700];
    static int k = 0;
    k = (k + 1) & 3;
    snprintf(buf[k], sizeof buf[k], "%s/tests/data/obj/%s", TLENDER_SOURCE_DIR, name);
    return buf[k];
}

static const char* ot_tmp(const char* name) {
    static char buf[4][700];
    static int k = 0;
    k = (k + 1) & 3;
    if (!g_ot_dir[0]) {
        snprintf(g_ot_dir, sizeof g_ot_dir, "tlender_io_obj_tmp");
        _mkdir(g_ot_dir);
    }
    snprintf(buf[k], sizeof buf[k], "%s/%s", g_ot_dir, name);
    return buf[k];
}

static const IoFormat* ot_format(const char* path) { return io_format_for_path(path); }

// Imports into s (an empty scene) with the format's defaults (+ an import variant); false shows the error.
static bool ot_import(Scene* s, const char* path, int variant, IoReport* rep) {
    const IoFormat* f = ot_format(path);
    IoImportOptions o;
    io_format_defaults(f, &o, NULL);
    o.variant = variant;
    if (g_ot_merge >= 0) o.merge_vertices = g_ot_merge;
    char err[512] = "";
    IoReport local;
    bool ok = f && f->import_file(s, path, &o, rep ? rep : &local, err, sizeof err);
    if (!ok) printf("  importar %s: %s\n", path, err);
    return ok;
}

static int ot_find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static const Node* ot_principled(const Material* m) {
    int b = m->tree ? nodetree_surface_principled(m->tree) : -1;
    return b >= 0 ? &m->tree->nodes[b] : NULL;
}

static int ot_sock(const char* name) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static const char* ot_base(const char* p) {
    const char* b = p;
    for (; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

// The image node feeding a Principled input (directly or through Separate Color), NULL if none; *out the socket.
static const Node* ot_input_image(const NodeTree* t, int bsdf, int in, int* from_sock) {
    int l = nodetree_input_link(t, bsdf, in);
    if (l < 0) return NULL;
    const Node* n = &t->nodes[t->links[l].from];
    *from_sock = t->links[l].from_sock;
    if (n->type == NODE_SEPARATE_COLOR || n->type == NODE_NORMAL_MAP) { // a channel, or the normal map's Color
        int l2 = nodetree_input_link(t, t->links[l].from, n->type == NODE_NORMAL_MAP ? 1 : 0);
        if (l2 < 0) return NULL;
        n = &t->nodes[t->links[l2].from];
    }
    return n->type == NODE_TEX_IMAGE ? n : NULL;
}

static void ot_check_material(const char* tag, const Scene* s, const JV* jm, bool ignore_colorspace) {
    const char* name = jstr(jget(jm, "name"));
    int mi = -1;
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) mi = i;
    CHECK(mi >= 0, "%s: material %s", tag, name);
    if (mi < 0) return;
    const Material* m = &s->materials[mi];
    const Node* b = ot_principled(m);
    CHECK(b != NULL, "%s %s: Principled", tag, name);
    if (!b) return;
    const JV* in = jget(jm, "inputs");
    static const char* const scalars[] = { "Metallic", "Roughness", "IOR", "Alpha", "Specular IOR Level",
                                           "Emission Strength", "Transmission Weight", "Coat Weight",
                                           "Coat Roughness", "Sheen Weight", "Anisotropic", "Anisotropic Rotation" };
    for (size_t i = 0; i < sizeof scalars / sizeof scalars[0]; i++) {
        const JV* v = jget(in, scalars[i]);
        int k = ot_sock(scalars[i]);
        if (!v || k < 0) continue;
        CHECK(fabsf(b->in[k][0] - (float)jnum(v, 0)) < 1e-5f, "%s %s: %s %.6f (Blender %.6f)", tag, name, scalars[i],
              b->in[k][0], jnum(v, 0));
    }
    static const char* const colors[] = { "Base Color", "Emission Color" };
    for (int i = 0; i < 2; i++) {
        const JV* v = jget(in, colors[i]);
        int k = ot_sock(colors[i]);
        if (!v || k < 0) continue;
        bool same = true;
        for (int c = 0; c < 3; c++) same &= fabsf(b->in[k][c] - (float)jnum(jat(v, c), 0)) < 1e-5f;
        CHECK(same, "%s %s: %s (%.3f %.3f %.3f)", tag, name, colors[i], b->in[k][0], b->in[k][1], b->in[k][2]);
    }
    // Textures
    const JV* tx = jget(jm, "textures");
    const NodeTree* t = m->tree;
    int bi = nodetree_surface_principled(t);
    for (int i = 0; i < jlen(tx); i++) {
        const char* input = tx->keys[i];
        const JV* jt = tx->items[i];
        const char* file = jstr(jget(jt, "path"));
        int sock = 0;
        const Node* img = ot_input_image(t, bi, ot_sock(input), &sock);
        CHECK(img && strcmp(ot_base(img->image), file) == 0, "%s %s: textura em %s (%s)", tag, name, input, file);
        if (!img) continue;
        if (strcmp(jstr(jget(jt, "output")), "Alpha") == 0) CHECK(sock == 1, "%s %s: saída Alpha", tag, name);
        if (!ignore_colorspace && (strcmp(input, "Base Color") == 0 || strcmp(input, "Emission Color") == 0))
            CHECK(img->prop[2] == IMAGE_COLORSPACE_SRGB, "%s %s: %s em sRGB", tag, name, input);
        const JV* map = jget(jt, "mapping");
        if (map) {
            int lv = nodetree_input_link(t, (int)(img - t->nodes), node_def(NODE_TEX_IMAGE) ? 0 : 0);
            const Node* mp = lv >= 0 ? &t->nodes[t->links[lv].from] : NULL;
            CHECK(mp && mp->type == NODE_MAPPING, "%s %s: Mapping", tag, name);
            if (mp && mp->type == NODE_MAPPING) {
                const JV* loc = jget(map, "location");
                const JV* sc = jget(map, "scale");
                CHECK(fabsf(mp->in[1][0] - (float)jnum(jat(loc, 0), 0)) < 1e-5f && fabsf(mp->in[1][1] - (float)jnum(jat(loc, 1), 0)) < 1e-5f &&
                          fabsf(mp->in[3][0] - (float)jnum(jat(sc, 0), 0)) < 1e-5f && fabsf(mp->in[3][1] - (float)jnum(jat(sc, 1), 0)) < 1e-5f,
                      "%s %s: Mapping loc (%.3f %.3f) escala (%.3f %.3f)", tag, name, mp->in[1][0], mp->in[1][1], mp->in[3][0], mp->in[3][1]);
            }
        }
    }
}

// Face f of the Tlender mesh against face fi of the JSON: the same positions in cyclic order (and UVs); returns the
// rotation that matches, -1 if none.
static int ot_face_match(const Mesh* m, uint32_t f, const JV* jverts, const JV* jface) {
    uint32_t n = m->face_size[f];
    if ((uint32_t)jlen(jface) != n) return -1;
    for (uint32_t r = 0; r < n; r++) {
        bool same = true;
        for (uint32_t i = 0; i < n && same; i++) {
            vec3 p = m->co[m->loops[m->face_start[f] + (i + r) % n]];
            int jv = (int)jnum(jat(jface, (int)i), 0);
            same = fabsf(p.x - (float)jnum(jat(jverts, 3 * jv), 0)) < 2e-5f && fabsf(p.y - (float)jnum(jat(jverts, 3 * jv + 1), 0)) < 2e-5f &&
                   fabsf(p.z - (float)jnum(jat(jverts, 3 * jv + 2), 0)) < 2e-5f;
        }
        if (same) return (int)r;
    }
    return -1;
}

enum { OT_NO_UV = 1, OT_NO_SHADING = 2, OT_NO_MATERIALS = 4 };

static void ot_check_json(const char* tag, const Scene* s, const char* jpath, int flags) {
    JV* j = j_load(jpath);
    CHECK(j != NULL, "%s: JSON %s", tag, jpath);
    if (!j) return;
    const JV* objs = jget(j, "objects");
    int meshes = 0;
    for (int i = 0; i < jlen(objs); i++) meshes += jget(jat(objs, i), "mesh") != NULL;
    CHECK(s->object_count == meshes, "%s: %d objetos (Blender %d)", tag, s->object_count, meshes);
    for (int i = 0; i < jlen(objs); i++) {
        const JV* jo = jat(objs, i);
        const char* name = jstr(jget(jo, "name"));
        int oi = ot_find_object(s, name);
        CHECK(oi >= 0, "%s: objeto %s", tag, name);
        if (oi < 0) continue;
        const Object* o = &s->objects[oi];
        CHECK(bi_near3(o->rot, jget(jo, "rotation"), 1e-5f) && bi_near3(o->scale, jget(jo, "scale"), 1e-5f) &&
                  bi_near3(o->loc, jget(jo, "location"), 1e-5f),
              "%s %s: transformação rot (%.4f %.4f %.4f)", tag, name, o->rot.x, o->rot.y, o->rot.z);
        const JV* jm = jget(jo, "mesh");
        if (!jm || o->mesh < 0) continue;
        const Mesh* m = &s->meshes[o->mesh];
        const JV* jv = jget(jm, "verts");
        const JV* jf = jget(jm, "faces");
        CHECK((int)m->vert_count * 3 == jlen(jv), "%s %s: %u vértices (Blender %d)", tag, name, m->vert_count, jlen(jv) / 3);
        CHECK((int)m->face_count == jlen(jf), "%s %s: %u faces (Blender %d)", tag, name, m->face_count, jlen(jf));
        if ((int)m->vert_count * 3 == jlen(jv)) {
            float worst = 0;
            for (uint32_t v = 0; v < m->vert_count; v++) {
                vec3 p = m->co[v];
                worst = fmaxf(worst, fabsf(p.x - (float)jnum(jat(jv, 3 * (int)v), 0)));
                worst = fmaxf(worst, fabsf(p.y - (float)jnum(jat(jv, 3 * (int)v + 1), 0)));
                worst = fmaxf(worst, fabsf(p.z - (float)jnum(jat(jv, 3 * (int)v + 2), 0)));
            }
            CHECK(worst < 2e-5f, "%s %s: vértices na ordem do Blender (desvio %g)", tag, name, worst);
        }
        if ((int)m->face_count != jlen(jf)) continue;
        const JV* juv = jget(jm, "uv");
        const JV* jmats = jget(jm, "materials");
        const JV* jmi = jget(jm, "mat");
        const JV* jsh = jget(jm, "shading");
        int bad_face = 0, bad_uv = 0, bad_mat = 0, smooth = 0, uv_loop = 0, bad_shade = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            const JV* face = jat(jf, (int)f);
            int r = ot_face_match(m, f, jv, face);
            if (r < 0) {
                if (bad_face++ < 3) printf("    face %u diferente\n", f);
                uv_loop += jlen(face);
                continue;
            }
            uint32_t n = m->face_size[f];
            if (juv && !(flags & OT_NO_UV))
                for (uint32_t c = 0; c < n; c++) {
                    const float* uv = m->uv[m->face_start[f] + (c + (uint32_t)r) % n];
                    int k = uv_loop + (int)c;
                    if (fabsf(uv[0] - (float)jnum(jat(juv, 2 * k), 0)) > 2e-5f || fabsf(uv[1] - (float)jnum(jat(juv, 2 * k + 1), 0)) > 2e-5f)
                        bad_uv++;
                }
            uv_loop += (int)n;
            if (!(flags & OT_NO_MATERIALS) && jlen(jmats)) {
                int slot = m->face_mat[f];
                int mi = slot < o->slot_count ? o->mat_slots[slot] : -1;
                const char* want = jstr(jat(jmats, (int)jnum(jat(jmi, (int)f), 0)));
                if (mi < 0 || strcmp(s->materials[mi].name, want) != 0) bad_mat++;
            }
            smooth += jbool(jat(jsh, (int)f));
            bad_shade += jsh && mesh_face_smooth(m, f) != jbool(jat(jsh, (int)f));
        }
        CHECK(bad_face == 0, "%s %s: %d faces diferentes", tag, name, bad_face);
        CHECK(bad_uv == 0, "%s %s: %d UVs diferentes", tag, name, bad_uv);
        CHECK(bad_mat == 0, "%s %s: %d faces com outro material", tag, name, bad_mat);
        if (!(flags & OT_NO_MATERIALS)) CHECK(o->slot_count == jlen(jmats), "%s %s: %d slots (Blender %d)", tag, name, o->slot_count, jlen(jmats));
        if (!(flags & OT_NO_SHADING) && jsh) {
            CHECK(bad_shade == 0, "%s %s: %d faces com outro sombreamento (Blender %d de %u faces suaves)", tag, name, bad_shade, smooth,
                  m->face_count);
        }
    }
    if (!(flags & OT_NO_MATERIALS)) {
        const JV* mats = jget(j, "materials");
        CHECK(s->material_count == jlen(mats), "%s: %d materiais (Blender %d)", tag, s->material_count, jlen(mats));
        for (int i = 0; i < jlen(mats); i++) ot_check_material(tag, s, jat(mats, i), false);
    }
    j_free(j);
}

static void ot_check_file(const char* file, const char* json, int variant, int flags) {
    Scene s;
    scene_init_empty(&s);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (ot_import(&s, ot_path(file), variant, &rep)) ot_check_json(file, &s, ot_path(json), flags);
    else CHECK(false, "%s: importar", file);
    scene_clear(&s);
}

// --- Hand-written cases ----------------------------------------------------------------------

static void test_obj_edge(void) {
    Scene s;
    scene_init_empty(&s);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (!ot_import(&s, ot_path("edge.obj"), 0, &rep)) {
        CHECK(false, "edge.obj");
        return;
    }
    // The report says what Tlender could not keep
    // (the report in the current language: the tests run in Portuguese)
    CHECK(strstr(rep.warnings, "1 faces com vértices repetidos") && strstr(rep.warnings, "1 faces duplicadas") &&
              strstr(rep.warnings, "3 arestas soltas") && strstr(rep.warnings, "Cores por vértice ignoradas (4 vértices)") &&
              !strstr(rep.warnings, "mapas normais"), // the normal maps are Normal Map nodes now
          "relatório:\n%s", rep.warnings);
    CHECK(rep.faces == 6 && rep.vertices == 20, "contagens %d faces %d vértices", rep.faces, rep.vertices);
    int hex = ot_find_object(&s, "Hexagon"), quad = ot_find_object(&s, "Neg Quad"), groups = ot_find_object(&s, "Groups");
    CHECK(hex >= 0 && OT_SMOOTH(&s, &s.objects[hex]), "Hexagon suave (s 1)");
    CHECK(quad >= 0 && !OT_SMOOTH(&s, &s.objects[quad]), "Neg Quad plano (normais = a da face)");
    CHECK(ot_find_object(&s, "Points") < 0, "objeto só com vértices não entra (como no Blender)");
    // `norm` is a normal map here (Blender ignores the keyword)
    int glass = -1;
    for (int i = 0; i < s.material_count; i++)
        if (strcmp(s.materials[i].name, "Glass") == 0) glass = i;
    bool nm = false;
    for (int i = 0; glass >= 0 && i < s.materials[glass].tree->node_count; i++)
        nm |= s.materials[glass].tree->nodes[i].type == NODE_NORMAL_MAP;
    CHECK(nm, "Glass: norm vira mapa normal");
    // Roughness/metallic maps are data (Non-Color), unlike Blender
    if (glass >= 0) {
        const NodeTree* t = s.materials[glass].tree;
        int sock = 0;
        const Node* img = ot_input_image(t, nodetree_surface_principled(t), ot_sock("Roughness"), &sock);
        CHECK(img && img->prop[2] == IMAGE_COLORSPACE_NONCOLOR, "Glass: rugosidade Não-cor");
    }
    (void)groups;
    scene_clear(&s);

    // Variants: one object; groups as vertex groups
    scene_init_empty(&s);
    if (ot_import(&s, ot_path("edge.obj"), 2, NULL)) {
        CHECK(s.object_count == 1 && s.meshes[s.objects[0].mesh].face_count == 6, "um objeto só: %d objetos", s.object_count);
        CHECK(s.object_count == 1 && strcmp(s.objects[0].name, "edge") == 0, "um objeto só: nome do arquivo");
    }
    scene_clear(&s);
    scene_init_empty(&s);
    if (ot_import(&s, ot_path("edge.obj"), 3, NULL)) {
        int g = ot_find_object(&s, "Groups");
        const Mesh* m = g >= 0 ? &s.meshes[s.objects[g].mesh] : NULL;
        int left = m ? mesh_vgroup_find(m, "left") : -1, right = m ? mesh_vgroup_find(m, "right") : -1;
        CHECK(left >= 0 && right >= 0, "grupos de vértices left/right");
        if (left >= 0 && right >= 0) {
            CHECK(mesh_vgroup_vert_count(m, left) == 4 && mesh_vgroup_vert_count(m, right) == 4,
                  "pesos dos grupos (%u, %u)", mesh_vgroup_vert_count(m, left), mesh_vgroup_vert_count(m, right));
        }
    }
    scene_clear(&s);

    // CRLF line ends, no final line break, and tabs: the same result
    IomFile f;
    if (iom_read_file(ot_path("edge.obj"), &f)) {
        FILE* out = fopen(ot_tmp("edge crlf.obj"), "wb");
        for (size_t i = 0; out && i + 1 < f.size; i++) { // the last '\n' dropped
            if (f.data[i] == '\n') fputc('\r', out);
            fputc(f.data[i] == ' ' && i % 7 == 0 ? '\t' : f.data[i], out);
        }
        if (out) fclose(out);
        iom_file_free(&f);
        // the MTL next to it
        IomFile mf;
        if (iom_read_file(ot_path("edge materials.mtl"), &mf)) {
            FILE* mo = fopen(ot_tmp("edge materials.mtl"), "wb");
            if (mo) {
                fwrite(mf.data, 1, mf.size, mo);
                fclose(mo);
            }
            iom_file_free(&mf);
        }
        scene_init_empty(&s);
        IoReport r2;
        memset(&r2, 0, sizeof r2);
        if (ot_import(&s, ot_tmp("edge crlf.obj"), 0, &r2))
            CHECK(r2.faces == 6 && r2.vertices == 20 && s.object_count == 4, "CRLF e tabs: %d faces %d vértices", r2.faces, r2.vertices);
        scene_clear(&s);
    }
}

static void test_obj_reference(void) {
    ot_check_file("edge.obj", "edge_obj.json", 0, OT_NO_SHADING);
    ot_check_file("edge.obj", "edge_obj_groups.json", 1, OT_NO_SHADING);
    ot_check_file("blender_scene.obj", "blender_scene_obj.json", 0, 0);
    ot_check_file("blender_pbr.obj", "blender_pbr_obj.json", 0, 0);
    ot_check_file("blender_scene.ply", "blender_scene_ply.json", 0, 0);
    ot_check_file("blender_ascii.ply", "blender_ascii_ply.json", 0, 0);
    // Blender reads UVs only from s/t: texture_u/v and u/v are UVs here
    ot_check_file("edge_ascii.ply", "edge_ascii_ply.json", 0, OT_NO_UV);
    ot_check_file("edge_be.ply", "edge_be_ply.json", 0, OT_NO_UV);
    g_ot_merge = 1;
    ot_check_file("edge_be.ply", "edge_be_ply_merge.json", 0, OT_NO_UV);
    g_ot_merge = -1;
    ot_check_file("blender_scene.stl", "blender_scene_stl.json", 0, 0);
    ot_check_file("blender_ascii.stl", "blender_ascii_stl.json", 0, 0);
    ot_check_file("edge_ascii.stl", "edge_ascii_stl.json", 0, 0);
    ot_check_file("solid_binary.stl", "solid_binary_stl.json", 0, 0);
}

// --- Round trips: Tlender -> file -> Tlender ----------------------------------------------------

// The default scene (cube, camera, light) + a smooth UV sphere with a textured metallic material (rotated, scaled) +
// a mirrored cylinder with n-gon caps; the cube has two material slots.
static void ot_build_scene(Scene* s) {
    scene_init_default(s);
    int sp = scene_add_uv_sphere(s, 16, 8, 1.0f, v3(3, 0, 0));
    mesh_set_smooth(&s->meshes[s->objects[sp].mesh], true);
    s->objects[sp].rot = v3(0.3f, 0.2f, 0.1f);
    s->objects[sp].scale = v3(1, 1.5f, 1);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Metal Tex");
    p.metallic = 0.6f;
    p.roughness = 0.3f;
    p.alpha = 0.8f;
    p.emission_color[0] = 0.5f;
    p.emission_color[1] = 0.25f;
    p.emission_color[2] = 0.125f;
    p.emission_strength = 2.0f;
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "%s", ot_path("tex dir/checker map.png"));
    p.base_color_tex.offset[0] = 0.25f;
    p.base_color_tex.scale[1] = 2.0f;
    int mi = io_material_from_pbr(s, &p);
    object_set_material(&s->objects[sp], mi);
    int cy = scene_add_primitive(s, PRIM_CYLINDER, v3(0, 4, 0));
    s->objects[cy].scale = v3(-1, 1, 0.5f);
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "Second");
    p.base_color[0] = 0.1f;
    p.roughness = 0.9f;
    int m2 = io_material_from_pbr(s, &p);
    object_set_material(&s->objects[cy], m2);
    int cube = ot_find_object(s, "Cube");
    Object* o = &s->objects[cube];
    object_add_slot(o);
    o->mat_slots[o->active_slot] = m2;
    Mesh* m = &s->meshes[o->mesh];
    m->face_mat[1] = m->face_mat[4] = 1;
    scene_update_world(s);
    scene_evaluate(s, -1);
}

// Face f of a (in its world) equals face g of b: positions in cyclic order, forward or reversed; UVs follow.
static bool ot_same_face(const Mesh* a, mat4 wa, uint32_t f, const Mesh* b, mat4 wb, uint32_t g, bool uvs, float tol) {
    uint32_t n = a->face_size[f];
    if (b->face_size[g] != n) return false;
    for (int dir = 0; dir < 2; dir++)
        for (uint32_t r = 0; r < n; r++) {
            bool same = true;
            for (uint32_t i = 0; i < n && same; i++) {
                uint32_t j = dir ? (r + n - i) % n : (r + i) % n;
                uint32_t la = a->face_start[f] + i, lb = b->face_start[g] + j;
                vec3 pa = mat4_mul_point(wa, a->co[a->loops[la]]), pb = mat4_mul_point(wb, b->co[b->loops[lb]]);
                same = v3_len(v3_sub(pa, pb)) < tol;
                if (same && uvs) same = fabsf(a->uv[la][0] - b->uv[lb][0]) < 1e-5f && fabsf(a->uv[la][1] - b->uv[lb][1]) < 1e-5f;
            }
            if (same) return true;
        }
    return false;
}

static float ot_in(const Material* m, const char* name, int c) {
    const Node* b = ot_principled(m);
    int k = ot_sock(name);
    return b && k >= 0 ? b->in[k][c] : -1.0f;
}

static const Material* ot_slot_material(const Scene* s, const Object* o, int slot) {
    int mi = slot < o->slot_count ? o->mat_slots[slot] : -1;
    return mi >= 0 ? &s->materials[mi] : NULL;
}

static bool ot_export(Scene* s, const char* path, IoExportOptions* o, IoReport* rep) {
    const IoFormat* f = ot_format(path);
    char err[512] = "";
    IoReport local;
    bool ok = f && f->export_file(s, path, o, rep ? rep : &local, err, sizeof err);
    if (!ok) printf("  exportar %s: %s\n", path, err);
    return ok;
}

static void test_obj_roundtrip(void) {
    Scene src;
    ot_build_scene(&src);
    for (int variant = 0; variant < 3; variant++) { // standard MTL, PBR MTL, triangulated
        const char* name = variant == 0 ? "round.obj" : variant == 1 ? "round pbr.obj" : "round tri.obj";
        IoExportOptions eo;
        io_format_defaults(&g_io_obj, NULL, &eo);
        eo.variant = variant == 1;
        eo.triangulate = variant == 2;
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        if (!ot_export(&src, ot_tmp(name), &eo, &rep)) {
            CHECK(false, "%s: exportar", name);
            continue;
        }
        CHECK(rep.objects == 3 && rep.materials == 3, "%s: %d objetos, %d materiais", name, rep.objects, rep.materials);
        Scene s;
        scene_init_empty(&s);
        if (!ot_import(&s, ot_tmp(name), 0, NULL)) {
            CHECK(false, "%s: importar", name);
            continue;
        }
        CHECK(s.object_count == 3, "%s: 3 malhas (%d)", name, s.object_count);
        for (int i = 0; i < src.object_count; i++) {
            const Object* a = &src.objects[i];
            if (a->type != OBJ_MESH) continue;
            int bi = ot_find_object(&s, a->name);
            CHECK(bi >= 0, "%s: objeto %s", name, a->name);
            if (bi < 0) continue;
            const Object* b = &s.objects[bi];
            const Mesh* ma = &src.meshes[a->mesh];
            const Mesh* mb = &s.meshes[b->mesh];
            mat4 wa = object_matrix(a), wb = object_matrix(b);
            CHECK(ma->vert_count == mb->vert_count, "%s %s: vértices %u/%u", name, a->name, ma->vert_count, mb->vert_count);
            CHECK(OT_SMOOTH(&src, a) == OT_SMOOTH(&s, b), "%s %s: suave", name, a->name);
            uint32_t want = 0;
            for (uint32_t f = 0; f < ma->face_count; f++) want += variant == 2 ? ma->face_size[f] - 2 : 1;
            CHECK(mb->face_count == want, "%s %s: %u faces (esperadas %u)", name, a->name, mb->face_count, want);
            if (variant != 2 && mb->face_count == ma->face_count) {
                // Faces come grouped by slot: find each one among the faces of the same slot
                int bad = 0, badmat = 0;
                for (uint32_t f = 0; f < ma->face_count; f++) {
                    bool found = false;
                    for (uint32_t g = 0; g < mb->face_count && !found; g++)
                        found = ot_same_face(ma, wa, f, mb, wb, g, true, 1e-4f);
                    bad += !found;
                }
                for (uint32_t f = 0; f < ma->face_count; f++) {
                    const Material* x = ot_slot_material(&src, a, ma->face_mat[f]);
                    bool found = false;
                    for (uint32_t g = 0; g < mb->face_count && !found; g++)
                        if (ot_same_face(ma, wa, f, mb, wb, g, false, 1e-4f)) {
                            const Material* y = ot_slot_material(&s, b, mb->face_mat[g]);
                            found = x && y && strcmp(x->name, y->name) == 0;
                        }
                    badmat += !found;
                }
                CHECK(bad == 0, "%s %s: %d faces/UVs diferentes", name, a->name, bad);
                CHECK(badmat == 0, "%s %s: %d faces com outro material", name, a->name, badmat);
            }
        }
        // Materials: what the MTL keeps
        for (int i = 0; i < src.material_count; i++) {
            const Material* x = &src.materials[i];
            const Material* y = NULL;
            for (int k = 0; k < s.material_count; k++)
                if (strcmp(s.materials[k].name, x->name) == 0) y = &s.materials[k];
            CHECK(y != NULL, "%s: material %s", name, x->name);
            if (!y) continue;
            IoPbr px, py;
            io_pbr_from_material(x, &px);
            io_pbr_from_material(y, &py);
            CHECK(fabsf(px.roughness - py.roughness) < 1e-4f && fabsf(px.metallic - py.metallic) < 1e-5f &&
                      fabsf(px.alpha - py.alpha) < 1e-5f && fabsf(px.ior - py.ior) < 1e-5f,
                  "%s %s: rugosidade %.4f/%.4f metálico %.3f/%.3f alfa %.3f/%.3f", name, x->name, px.roughness,
                  py.roughness, px.metallic, py.metallic, px.alpha, py.alpha);
            bool same_e = true;
            for (int c = 0; c < 3; c++)
                same_e &= fabsf(px.emission_color[c] * px.emission_strength - py.emission_color[c] * py.emission_strength) < 1e-5f;
            CHECK(same_e, "%s %s: emissão", name, x->name);
            CHECK(strcmp(ot_base(px.base_color_tex.path), ot_base(py.base_color_tex.path)) == 0 &&
                      fabsf(px.base_color_tex.offset[0] - py.base_color_tex.offset[0]) < 1e-5f &&
                      fabsf(px.base_color_tex.scale[1] - py.base_color_tex.scale[1]) < 1e-5f,
                  "%s %s: textura '%s' / '%s'", name, x->name, ot_base(px.base_color_tex.path), ot_base(py.base_color_tex.path));
            if (!px.base_color_tex.path[0])
                CHECK(fabsf(px.base_color[0] - py.base_color[0]) < 1e-5f, "%s %s: cor", name, x->name);
            if (px.base_color_tex.path[0]) CHECK(iom_file_exists(py.base_color_tex.path), "%s %s: imagem achada %s", name, x->name, py.base_color_tex.path);
        }
        scene_clear(&s);
    }
    // Scale, other axes, selected only
    IoExportOptions eo;
    io_format_defaults(&g_io_obj, NULL, &eo);
    eo.scale = 2.0f;
    eo.forward = IO_AXIS_X;
    eo.up = IO_AXIS_NEG_Y;
    eo.selected_only = true;
    scene_deselect_all(&src);
    int sp = ot_find_object(&src, "Sphere");
    src.objects[sp].selected = true;
    if (ot_export(&src, ot_tmp("scaled.obj"), &eo, NULL)) {
        Scene s;
        scene_init_empty(&s);
        IoImportOptions io;
        io_format_defaults(&g_io_obj, &io, NULL);
        io.forward = IO_AXIS_X;
        io.up = IO_AXIS_NEG_Y;
        char err[256];
        IoReport rep;
        if (obj_import_file(&s, ot_tmp("scaled.obj"), &io, &rep, err, sizeof err)) {
            CHECK(s.object_count == 1, "só selecionados: %d objetos", s.object_count);
            const Mesh* ma = &src.meshes[src.objects[sp].mesh];
            const Mesh* mb = s.object_count ? &s.meshes[s.objects[0].mesh] : NULL;
            mat4 wa = mat4_mul(mat4_scale(v3(2, 2, 2)), object_matrix(&src.objects[sp]));
            int bad = 0;
            for (uint32_t f = 0; mb && f < ma->face_count; f++) bad += !ot_same_face(ma, wa, f, mb, object_matrix(&s.objects[0]), f, true, 1e-4f);
            CHECK(mb && bad == 0, "escala 2 e eixos X/-Y: %d faces diferentes", bad);
        }
        scene_clear(&s);
    }
    // One file per frame
    eo.selected_only = false;
    eo.scale = 1.0f;
    eo.animation = true;
    eo.frame_start = 3;
    eo.frame_end = 5;
    eo.frame_step = 2;
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (ot_export(&src, ot_tmp("anim.obj"), &eo, &rep))
        CHECK(rep.frames == 2 && iom_file_exists(ot_tmp("anim3.obj")) && iom_file_exists(ot_tmp("anim5.obj")) && !iom_file_exists(ot_tmp("anim4.obj")),
              "animação: %d arquivos (anim3, anim5)", rep.frames);
    scene_clear(&src);
}

static void test_ply_stl_roundtrip(void) {
    Scene src;
    ot_build_scene(&src);
    const char* names[] = { "round.ply", "round ascii.ply", "round.stl", "round ascii.stl" };
    for (int k = 0; k < 4; k++) {
        const IoFormat* fmt = ot_format(names[k]);
        IoExportOptions eo;
        io_format_defaults(fmt, NULL, &eo);
        eo.variant = k & 1;
        eo.normals = true;
        if (!ot_export(&src, ot_tmp(names[k]), &eo, NULL)) {
            CHECK(false, "%s: exportar", names[k]);
            continue;
        }
        Scene s;
        scene_init_empty(&s);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        if (!ot_import(&s, ot_tmp(names[k]), 0, &rep) || s.object_count != 1) {
            CHECK(false, "%s: importar um objeto", names[k]);
            scene_clear(&s);
            continue;
        }
        const Mesh* mb = &s.meshes[s.objects[0].mesh];
        mat4 wb = object_matrix(&s.objects[0]);
        bool stl = k >= 2;
        // The faces in order: object by object, fanned into triangles for STL
        uint32_t g = 0;
        int bad = 0, total = 0;
        uint32_t verts = 0;
        for (int i = 0; i < src.object_count; i++) {
            const Object* a = &src.objects[i];
            if (a->type != OBJ_MESH) continue;
            const Mesh* ma = &src.meshes[a->mesh];
            mat4 wa = object_matrix(a);
            verts += ma->vert_count;
            for (uint32_t f = 0; f < ma->face_count; f++) {
                if (!stl) {
                    bad += g >= mb->face_count || !ot_same_face(ma, wa, f, mb, wb, g, true, 1e-4f);
                    g++;
                    total++;
                    continue;
                }
                uint32_t n = ma->face_size[f], s0 = ma->face_start[f];
                for (uint32_t t = 1; t + 1 < n; t++, g++, total++) {
                    vec3 p[3] = { mat4_mul_point(wa, ma->co[ma->loops[s0]]), mat4_mul_point(wa, ma->co[ma->loops[s0 + t]]),
                                  mat4_mul_point(wa, ma->co[ma->loops[s0 + t + 1]]) };
                    bool found = false;
                    if (g < mb->face_count && mb->face_size[g] == 3)
                        for (int r = 0; r < 3 && !found; r++) {
                            bool fw = true, bw = true;
                            for (int c = 0; c < 3; c++) {
                                vec3 q = mat4_mul_point(wb, mb->co[mb->loops[mb->face_start[g] + (uint32_t)((r + c) % 3)]]);
                                fw &= v3_len(v3_sub(q, p[c])) < 1e-4f;
                                bw &= v3_len(v3_sub(q, p[(3 - c) % 3])) < 1e-4f;
                            }
                            found = fw || bw;
                        }
                    bad += !found;
                }
            }
        }
        CHECK(bad == 0 && (int)mb->face_count == total, "%s: %d faces diferentes de %d (lidas %u)", names[k], bad, total, mb->face_count);
        if (stl) CHECK(mb->vert_count == verts, "%s: vértices soldados %u (esperados %u)", names[k], mb->vert_count, verts);
        else CHECK(OT_SMOOTH(&s, &s.objects[0]), "%s: suave pelas normais (a esfera tem a maioria das faces)", names[k]);
        scene_clear(&s);
    }
    scene_clear(&src);
}

// --- Robustness ----------------------------------------------------------------------------

static void ot_write(const char* path, const void* data, size_t n) {
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

static void test_obj_damaged(void) {
    // Every reference file cut short and with bytes changed: imported or refused, never a crash
    const char* files[] = { "blender_scene.obj", "edge.obj", "blender_scene.ply", "blender_ascii.ply", "edge_be.ply",
                            "blender_scene.stl", "blender_ascii.stl", "solid_binary.stl" };
    int tries = 0, imported = 0;
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        IomFile f;
        if (!iom_read_file(ot_path(files[i]), &f)) continue;
        const char* ext = strrchr(files[i], '.');
        char out[64];
        snprintf(out, sizeof out, "damaged%s", ext);
        uint32_t seed = 12345u + (uint32_t)i;
        for (int k = 0; k < 12; k++) {
            size_t n = f.size * (size_t)(k + 1) / 13;
            char* d = malloc(f.size + 1);
            memcpy(d, f.data, f.size);
            if (k >= 6)
                for (int q = 0; q < 20; q++) {
                    seed = seed * 1664525u + 1013904223u;
                    d[(seed >> 8) % f.size] = (char)(seed >> 3);
                }
            ot_write(ot_tmp(out), d, k >= 6 ? f.size : n);
            free(d);
            Scene s;
            scene_init_empty(&s);
            const IoFormat* fmt = ot_format(out);
            IoImportOptions o;
            io_format_defaults(fmt, &o, NULL);
            char err[256];
            IoReport rep;
            imported += fmt->import_file(&s, ot_tmp(out), &o, &rep, err, sizeof err);
            tries++;
            scene_clear(&s);
        }
        iom_file_free(&f);
    }
    CHECK(tries == 96, "arquivos danificados sem falha (%d de %d importados)", imported, tries);
    // Not a PLY, empty files, a missing file
    ot_write(ot_tmp("empty.ply"), "", 0);
    ot_write(ot_tmp("empty.obj"), "", 0);
    ot_write(ot_tmp("empty.stl"), "", 0);
    Scene s;
    scene_init_empty(&s);
    char err[256];
    IoReport rep;
    IoImportOptions o;
    io_format_defaults(&g_io_ply, &o, NULL);
    CHECK(!ply_import_file(&s, ot_tmp("empty.ply"), &o, &rep, err, sizeof err) && s.object_count == 0, "PLY vazio recusado");
    io_format_defaults(&g_io_obj, &o, NULL);
    CHECK(obj_import_file(&s, ot_tmp("empty.obj"), &o, &rep, err, sizeof err) && s.object_count == 0, "OBJ vazio: nada");
    CHECK(!obj_import_file(&s, ot_tmp("nao existe.obj"), &o, &rep, err, sizeof err) && err[0], "arquivo que não existe: '%s'", err);
    io_format_defaults(&g_io_stl, &o, NULL);
    stl_import_file(&s, ot_tmp("empty.stl"), &o, &rep, err, sizeof err);
    CHECK(s.object_count <= 1, "STL vazio");
    scene_clear(&s);
}

// A big generated OBJ (several objects, negative indices, continued lines, comments) read in many parallel blocks
// gives the same meshes as one block.
static void test_obj_blocks(void) {
    IomBuf b = { 0 };
    uint32_t seed = 7;
    int nv = 0;
    for (int o = 0; o < 5; o++) {
        iom_buf_printf(&b, "o Part %d\n# a comment line\n", o);
        int base = nv;
        for (int y = 0; y <= 40; y++)
            for (int x = 0; x <= 40; x++) {
                seed = seed * 1664525u + 1013904223u;
                if ((seed >> 20) % 97 == 0) iom_buf_printf(&b, "v %d %d \\\n %g\n", x, y, (double)o);
                else iom_buf_printf(&b, "v %d %d %g\n", x, y, (double)o + 0.25 * ((seed >> 9) % 5));
                iom_buf_printf(&b, "vt %g %g\n", x / 40.0, y / 40.0);
                nv++;
            }
        iom_buf_printf(&b, "usemtl M%d\ns %d\n", o % 2, o % 2);
        for (int y = 0; y < 40; y++)
            for (int x = 0; x < 40; x++) {
                int a = base + y * 41 + x + 1;
                seed = seed * 1664525u + 1013904223u;
                if (seed % 3 == 0) { // negative indices relative to the end
                    int r = a - nv - 1;
                    iom_buf_printf(&b, "f %d/%d %d/%d %d/%d %d/%d\n", r, r, r + 1, r + 1, r + 42, r + 42, r + 41, r + 41);
                } else {
                    iom_buf_printf(&b, "f %d/%d %d/%d %d/%d %d/%d\n", a, a, a + 1, a + 1, a + 42, a + 42, a + 41, a + 41);
                }
            }
    }
    ot_write(ot_tmp("blocks.obj"), b.data, b.len);
    iom_buf_free(&b);
    Scene one, many;
    scene_init_empty(&one);
    scene_init_empty(&many);
    g_iom_text_blocks = 1;
    bool a = ot_import(&one, ot_tmp("blocks.obj"), 0, NULL);
    g_iom_text_blocks = 37;
    bool c = ot_import(&many, ot_tmp("blocks.obj"), 0, NULL);
    g_iom_text_blocks = 0;
    CHECK(a && c && one.object_count == 5 && many.object_count == 5, "blocos: 5 objetos (%d, %d)", one.object_count, many.object_count);
    bool same = a && c && one.object_count == many.object_count;
    for (int i = 0; same && i < one.object_count; i++) {
        const Mesh* x = &one.meshes[one.objects[i].mesh];
        const Mesh* y = &many.meshes[many.objects[i].mesh];
        same = x->vert_count == y->vert_count && x->face_count == y->face_count && x->loop_count == y->loop_count &&
               memcmp(x->co, y->co, sizeof *x->co * x->vert_count) == 0 &&
               memcmp(x->loops, y->loops, sizeof *x->loops * x->loop_count) == 0 &&
               memcmp(x->uv, y->uv, sizeof *x->uv * x->loop_count) == 0 &&
               memcmp(x->fflag, y->fflag, x->face_count) == 0 && x->face_count == 1600 && x->vert_count == 41 * 41;
    }
    CHECK(same, "blocos: 37 blocos = 1 bloco, bit a bit");
    scene_clear(&one);
    scene_clear(&many);
    // The number helpers
    float v;
    CHECK(iom_parse_float(" -1.5e-3", &v) && v == -1.5e-3f, "número com expoente");
    CHECK(iom_parse_float("0.100000001490116", &v) && v == 0.1f, "número longo");
    CHECK(iom_parse_float("12345678901234567890123", &v) && fabsf(v - 1.2345679e22f) < 1e15f, "número enorme");
    CHECK(!iom_parse_float("abc", &v), "não é número");
    char buf[64];
    *iom_put_fixed(buf, -0.0000004f, 6) = 0;
    CHECK(strcmp(buf, "-0.000000") == 0, "fixo: %s", buf);
    *iom_put_fixed(buf, 2.5f, 4) = 0;
    CHECK(strcmp(buf, "2.5000") == 0, "fixo: %s", buf);
    *iom_put_g(buf, 0.1f) = 0;
    CHECK(strcmp(buf, "0.1") == 0, "curto: %s", buf);
    int exact = 0;
    for (int i = 0; i < 20000; i++) {
        seed = seed * 1664525u + 1013904223u;
        float x;
        uint32_t bits = seed & 0x7f7fffffu;
        memcpy(&x, &bits, 4);
        if (x != x) continue;
        *iom_put_g(buf, x) = 0;
        float back = 0;
        iom_parse_float(buf, &back);
        exact += back == x;
    }
    CHECK(exact == 20000, "curto: %d de 20000 floats voltam iguais", exact);
}

// mesh_rebuild of a large mesh over the thread pool = the serial one, array by array (quads, triangles, n-gons,
// seams kept by vertex pair).
static void test_mesh_rebuild_parallel(void) {
    Mesh a;
    mesh_reset(&a);
    uint32_t side = 400, n1 = side + 1;
    for (uint32_t y = 0; y < n1; y++)
        for (uint32_t x = 0; x < n1; x++) mesh_add_vert(&a, v3((float)x, (float)y, (float)((x * 7 + y * 3) % 5) * 0.1f));
    for (uint32_t y = 0; y < side; y++)
        for (uint32_t x = 0; x < side; x++) {
            uint32_t v[4] = { y * n1 + x, y * n1 + x + 1, (y + 1) * n1 + x + 1, (y + 1) * n1 + x };
            if ((x + y) % 7 == 0) {
                uint32_t t1[3] = { v[0], v[1], v[2] }, t2[3] = { v[0], v[2], v[3] };
                mesh_add_face(&a, t1, 3);
                mesh_add_face(&a, t2, 3);
            } else {
                mesh_add_face(&a, v, 4);
            }
        }
    uint32_t big[6] = { 0, 1, 2, 3, 4, 5 }; // an n-gon over the first row (overlapping edges are shared)
    mesh_add_face(&a, big, 6);
    g_mesh_rebuild_parallel = false;
    mesh_rebuild(&a);
    uint32_t pairs[3][2] = { { 0, 1 }, { 5, 6 }, { n1 * 3 + 2, n1 * 3 + 3 } };
    mesh_set_seam_pairs(&a, (const uint32_t(*)[2])pairs, 3, true);
    Mesh b;
    mesh_copy(&b, &a);
    mesh_rebuild(&a); // serial
    g_mesh_rebuild_parallel = true;
    double t0 = tl_time_seconds();
    mesh_rebuild(&b);
    double tp = tl_time_seconds() - t0;
    bool same = a.edge_count == b.edge_count && a.rvert_count == b.rvert_count && a.rindex_count == b.rindex_count &&
                a.tri_count == b.tri_count && a.loop_count >= (1u << 18) &&
                memcmp(a.edges, b.edges, sizeof *a.edges * a.edge_count) == 0 &&
                memcmp(a.eflag, b.eflag, a.edge_count) == 0 &&
                memcmp(a.rverts, b.rverts, sizeof *a.rverts * a.rvert_count) == 0 &&
                memcmp(a.rindices, b.rindices, sizeof *a.rindices * a.rindex_count) == 0 &&
                memcmp(a.tri_face, b.tri_face, sizeof *a.tri_face * a.tri_count) == 0 &&
                memcmp(&a.bmin, &b.bmin, sizeof a.bmin) == 0 && memcmp(&a.bmax, &b.bmax, sizeof a.bmax) == 0;
    CHECK(same, "mesh_rebuild em paralelo = serial (%u arestas, %u loops, %.1f ms)", b.edge_count, b.loop_count, tp * 1000.0);
    CHECK(mesh_seam_count(&b) == 3, "seams mantidas (%u)", mesh_seam_count(&b));
    mesh_free(&a);
    mesh_free(&b);
}

// A 3DGS .ply (sugestão #73): three splats, binary little endian with the columns of the format (normals and three
// f_rest that are left out). The points get splat_color (0.5 + SH0 dc, the opacity's sigmoid), splat_scale (exp) and
// splat_rot (normalized), the object shows them; the .tlend keeps it (v90 "psplat").
static void test_ply_splats(void) {
    printf("PLY: Gaussian splats (3DGS)\n");
    const char* path = ot_tmp("splats.ply");
    FILE* f = fopen(path, "wb");
    if (!f) return;
    static const char* const props[] = { "x", "y", "z", "nx", "ny", "nz", "f_dc_0", "f_dc_1", "f_dc_2", "f_rest_0", "f_rest_1",
                                         "f_rest_2", "opacity", "scale_0", "scale_1", "scale_2", "rot_0", "rot_1", "rot_2", "rot_3" };
    int np = (int)(sizeof props / sizeof *props);
    fprintf(f, "ply\nformat binary_little_endian 1.0\nelement vertex 3\n");
    for (int i = 0; i < np; i++) fprintf(f, "property float %s\n", props[i]);
    fprintf(f, "end_header\n");
    for (int v = 0; v < 3; v++) {
        float rec[20] = { (float)v, 1.0f, 2.0f, 0, 0, 1, 1.0f, 0.0f, -1.0f, 9, 9, 9, (float)(v - 1), logf(0.5f), logf(0.25f), logf(2.0f),
                          2.0f, 0.0f, 0.0f, 0.0f };
        fwrite(rec, sizeof(float), 20, f);
    }
    fclose(f);
    static Scene s;
    scene_init_empty(&s);
    IoImportOptions o;
    io_import_options_default(&o);
    IoReport rep;
    char err[256] = "";
    bool ok = ply_import_file(&s, path, &o, &rep, err, sizeof err);
    CHECK(ok && s.object_count == 1, "importar: %s", err);
    const Mesh* m = ok ? &s.meshes[s.objects[0].mesh] : NULL;
    const MeshAttr* c = m ? mesh_attr_find(m, "splat_color") : NULL;
    const MeshAttr* sc = m ? mesh_attr_find(m, "splat_scale") : NULL;
    const MeshAttr* r = m ? mesh_attr_find(m, "splat_rot") : NULL;
    CHECK(m && m->vert_count == 3 && m->face_count == 0 && c && sc && r && s.objects[0].show_splats, "3 pontos com os atributos dos splats");
    if (c && sc && r) {
        float sh0 = 0.28209479f;
        CHECK(fabsf(c->data[0] - (0.5f + sh0)) < 1e-5f && fabsf(c->data[2] - (0.5f - sh0)) < 1e-5f &&
                  fabsf(c->data[3] - 1.0f / (1.0f + expf(1.0f))) < 1e-5f && fabsf(c->data[4 + 3] - 0.5f) < 1e-5f,
              "cor: 0.5 + SH0 da base, alfa a sigmoide da opacidade");
        CHECK(fabsf(sc->data[0] - 0.5f) < 1e-5f && fabsf(sc->data[1] - 0.25f) < 1e-5f && fabsf(sc->data[2] - 2.0f) < 1e-5f &&
                  fabsf(r->data[0] - 1.0f) < 1e-6f && r->data[1] == 0.0f,
              "escala exp e rotação normalizada");
        CHECK(m->co[2].x == 2.0f && m->co[2].z == 2.0f, "posições");
    }
    // the .tlend keeps the splats' display and their attributes
    s.objects[0].splat_scale = 1.5f;
    View3D v;
    view3d_init(&v);
    static Scene t;
    ok = ok && scene_save_file(&s, &v, ot_tmp("splats.tlend"), err, sizeof err) &&
         scene_load_file(&t, NULL, ot_tmp("splats.tlend"), err, sizeof err);
    CHECK(ok && t.objects[0].show_splats && t.objects[0].splat_scale == 1.5f && mesh_attr_find(&t.meshes[t.objects[0].mesh], "splat_rot"),
          ".tlend v90: os splats e o tamanho (%s)", err);
    if (ok) scene_clear(&t);
    scene_clear(&s);
}

static void test_io_obj_all(void) {
    printf("== OBJ, PLY and STL ==\n");
    test_ply_splats();
    test_obj_reference();
    test_obj_edge();
    test_obj_roundtrip();
    test_ply_stl_roundtrip();
    test_obj_damaged();
    test_obj_blocks();
    test_mesh_rebuild_parallel();
}

static int obj_dump(const char* path) {
    Scene s;
    scene_init_empty(&s);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (!ot_import(&s, path, 0, &rep)) return 1;
    char sum[512];
    io_report_summary(&rep, sum, sizeof sum);
    printf("%s\n%s\n", sum, rep.warnings);
    for (int i = 0; i < s.object_count; i++) {
        const Object* o = &s.objects[i];
        const Mesh* m = o->mesh >= 0 ? &s.meshes[o->mesh] : NULL;
        printf("%s rot (%.3f %.3f %.3f) smooth %d slots %d: %u v %u f\n", o->name, o->rot.x, o->rot.y, o->rot.z,
               m ? (int)mesh_smooth_face_count(m) : 0, o->slot_count, m ? m->vert_count : 0, m ? m->face_count : 0);
    }
    for (int i = 0; i < s.material_count; i++) printf("material %s\n", s.materials[i].name);
    scene_clear(&s);
    return 0;
}

// tlender_tests obj-export <folder>: the round-trip scene in every format and variant + expected.json with what
// Blender should see when it imports them (tools/obj_verify.py): per file the objects (faces, vertices, world-space
// bounds, smooth, slots) and the materials.
static void ot_json_vec(FILE* f, vec3 v) { fprintf(f, "[%.6f,%.6f,%.6f]", v.x, v.y, v.z); }

static int obj_export_files(const char* dir) {
    _mkdir(dir);
    Scene s;
    ot_build_scene(&s);
    char path[700];
    snprintf(path, sizeof path, "%s/expected.json", dir);
    FILE* j = fopen(path, "w");
    if (!j) return 1;
    fprintf(j, "{\"files\":[");
    struct { const char* name; int variant; bool tri; } files[] = {
        { "tl_scene.obj", 0, false }, { "tl_pbr.obj", 1, false }, { "tl_tri.obj", 0, true }, { "tl_scene.ply", 0, false },
        { "tl_ascii.ply", 1, false }, { "tl_scene.stl", 0, false }, { "tl_ascii.stl", 1, false },
    };
    int failed = 0;
    for (size_t k = 0; k < sizeof files / sizeof files[0]; k++) {
        const IoFormat* fmt = ot_format(files[k].name);
        IoExportOptions eo;
        io_format_defaults(fmt, NULL, &eo);
        eo.variant = files[k].variant;
        eo.triangulate = files[k].tri;
        eo.normals = true;
        snprintf(path, sizeof path, "%s/%s", dir, files[k].name);
        if (!ot_export(&s, path, &eo, NULL)) {
            failed++;
            continue;
        }
        bool joined = fmt != &g_io_obj, stl = fmt == &g_io_stl;
        fprintf(j, "%s{\"file\":\"%s\",\"objects\":[", k ? "," : "", files[k].name);
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        uint32_t faces = 0, verts = 0;
        int first = 1;
        for (int i = 0; i < s.object_count; i++) {
            const Object* o = &s.objects[i];
            if (o->type != OBJ_MESH) continue;
            const Mesh* m = &s.meshes[o->mesh];
            mat4 w = object_matrix(o);
            vec3 olo = v3(1e30f, 1e30f, 1e30f), ohi = v3(-1e30f, -1e30f, -1e30f);
            for (uint32_t v = 0; v < m->vert_count; v++) {
                vec3 p = mat4_mul_point(w, m->co[v]);
                olo = v3_min(olo, p);
                ohi = v3_max(ohi, p);
            }
            uint32_t nf = 0;
            for (uint32_t f = 0; f < m->face_count; f++) nf += stl || files[k].tri ? m->face_size[f] - 2 : 1;
            lo = v3_min(lo, olo);
            hi = v3_max(hi, ohi);
            faces += nf;
            verts += m->vert_count;
            if (joined) continue;
            fprintf(j, "%s{\"name\":\"%s\",\"faces\":%u,\"verts\":%u,\"smooth\":%s,\"min\":", first ? "" : ",", o->name, nf,
                    m->vert_count, mesh_smooth_face_count(m) * 2 > m->face_count ? "true" : "false");
            ot_json_vec(j, olo);
            fprintf(j, ",\"max\":");
            ot_json_vec(j, ohi);
            fprintf(j, ",\"slots\":[");
            for (int k2 = 0; k2 < o->slot_count; k2++)
                fprintf(j, "%s\"%s\"", k2 ? "," : "", o->mat_slots[k2] >= 0 ? s.materials[o->mat_slots[k2]].name : "");
            fprintf(j, "]}");
            first = 0;
        }
        if (joined) {
            fprintf(j, "{\"name\":\"%.*s\",\"faces\":%u,\"verts\":%u,\"smooth\":%s,\"min\":", (int)(strrchr(files[k].name, '.') - files[k].name),
                    files[k].name, faces, stl ? verts : 0, stl ? "false" : "true");
            ot_json_vec(j, lo);
            fprintf(j, ",\"max\":");
            ot_json_vec(j, hi);
            fprintf(j, ",\"slots\":[]}");
        }
        fprintf(j, "],\"materials\":[");
        for (int i = 0; !joined && i < s.material_count; i++) {
            IoPbr p;
            io_pbr_from_material(&s.materials[i], &p);
            fprintf(j, "%s{\"name\":\"%s\",\"roughness\":%.6f,\"metallic\":%.6f,\"alpha\":%.6f,\"ior\":%.6f,\"base_color\":[%.6f,%.6f,%.6f],"
                       "\"emission\":[%.6f,%.6f,%.6f],\"texture\":\"%s\"}",
                    i ? "," : "", p.name, p.roughness, p.metallic, p.alpha, p.ior, p.base_color[0], p.base_color[1], p.base_color[2],
                    p.emission_color[0] * p.emission_strength, p.emission_color[1] * p.emission_strength,
                    p.emission_color[2] * p.emission_strength, ot_base(p.base_color_tex.path));
        }
        fprintf(j, "]}");
    }
    fprintf(j, "]}\n");
    fclose(j);
    scene_clear(&s);
    printf("%s: %d falha(s)\n", dir, failed);
    return failed ? 1 : 0;
}

// tlender_tests obj-bench | ply-bench | stl-bench [quads per side] [folder]: a wavy grid with UVs (side x side quads,
// 1000 = 2 M triangles) exported and imported 3 times each (best time); the files stay in the folder for
// tools/obj_bench.py (Blender's times on the same files).
static int obj_bench(const char* mode, int side, const char* dir) {
    _mkdir(dir);
    Scene s;
    scene_init_empty(&s);
    Mesh m;
    uint32_t n1 = (uint32_t)side + 1;
    if (!iom_mesh_alloc(&m, n1 * n1, (uint32_t)side * (uint32_t)side, 4u * (uint32_t)side * (uint32_t)side)) return 1;
    for (uint32_t y = 0; y < n1; y++)
        for (uint32_t x = 0; x < n1; x++)
            m.co[y * n1 + x] = v3((float)x / side * 10.0f, (float)y / side * 10.0f, 0.3f * sinf(x * 0.05f) * cosf(y * 0.07f));
    for (uint32_t y = 0, f = 0; y < (uint32_t)side; y++)
        for (uint32_t x = 0; x < (uint32_t)side; x++, f++) {
            uint32_t v[4] = { y * n1 + x, y * n1 + x + 1, (y + 1) * n1 + x + 1, (y + 1) * n1 + x };
            m.face_start[f] = 4 * f;
            m.face_size[f] = 4;
            for (int c = 0; c < 4; c++) {
                m.loops[4 * f + c] = v[c];
                m.uv[4 * f + c][0] = (float)(v[c] % n1) / side;
                m.uv[4 * f + c][1] = (float)(v[c] / n1) / side;
            }
        }
    mesh_rebuild(&m);
    IoImportOptions none;
    io_import_options_default(&none);
    none.forward = IO_AXIS_Y;
    none.up = IO_AXIS_Z;
    int o = iom_add_mesh_object(&s, "Grid", &m, &none);
    mesh_set_smooth(&s.meshes[s.objects[o].mesh], true);
    const char* ext = strncmp(mode, "ply", 3) == 0 ? "ply" : strncmp(mode, "stl", 3) == 0 ? "stl" : "obj";
    char path[700];
    snprintf(path, sizeof path, "%s/grid_%d.%s", dir, side, ext);
    const IoFormat* fmt = ot_format(path);
    IoExportOptions eo;
    IoImportOptions io;
    io_format_defaults(fmt, &io, &eo);
    double best_e = 1e9, best_i = 1e9;
    IoReport rep;
    for (int k = 0; k < 3; k++) {
        char err[256];
        double t0 = tl_time_seconds();
        if (!fmt->export_file(&s, path, &eo, &rep, err, sizeof err)) {
            printf("exportar: %s\n", err);
            return 1;
        }
        best_e = fmin(best_e, tl_time_seconds() - t0);
    }
    FILE* f = fopen(path, "rb");
    long long size = 0;
    if (f) {
        _fseeki64(f, 0, SEEK_END);
        size = _ftelli64(f);
        fclose(f);
    }
    for (int k = 0; k < 3; k++) {
        Scene t;
        scene_init_empty(&t);
        char err[256];
        double t0 = tl_time_seconds();
        if (!fmt->import_file(&t, path, &io, &rep, err, sizeof err)) {
            printf("importar: %s\n", err);
            return 1;
        }
        best_i = fmin(best_i, tl_time_seconds() - t0);
        scene_clear(&t);
    }
    printf("%s: %d x %d quads (%u triângulos), %.1f MB: exportar %.0f ms, importar %.0f ms (%d vértices, %d faces)\n",
           path, side, side, 2u * (uint32_t)side * (uint32_t)side, size / 1048576.0, best_e * 1000.0, best_i * 1000.0,
           rep.vertices, rep.faces);
    scene_clear(&s);
    return 0;
}

static int test_io_obj_main(int argc, char** argv) {
    if (strstr(argv[1], "-bench")) return obj_bench(argv[1], argc > 2 ? atoi(argv[2]) : 1000, argc > 3 ? argv[3] : "bench_obj");
    if (argc > 2 && strcmp(argv[1], "obj-dump") == 0) return obj_dump(argv[2]);
    if (argc > 2 && strcmp(argv[1], "obj-export") == 0) return obj_export_files(argv[2]);
    test_io_obj_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
