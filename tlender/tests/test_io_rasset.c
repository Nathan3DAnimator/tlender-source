// .rasset (Rivora Engine exchange format, plan item A9): every shared test scene is exported, read back by the format's
// reader (rasset_view) and rebuilt from the file alone: the world matrix of every node and the skinned vertices at
// several frames must match the Tlender's own evaluation; the materials, lights and cameras keep their values; a
// damaged file is refused without crashing. Mode "rasset".
#include "../src/io_rasset.h"

static bool g_ra_verbose;

typedef struct RaFile {
    uint8_t* data;
    size_t size;
} RaFile;

static bool ra_read(const char* path, RaFile* f) {
    f->data = NULL;
    f->size = 0;
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    f->data = n > 0 ? malloc((size_t)n) : NULL;
    bool ok = f->data && fread(f->data, 1, (size_t)n, fp) == (size_t)n;
    fclose(fp);
    if (!ok) {
        free(f->data);
        f->data = NULL;
        return false;
    }
    f->size = (size_t)n;
    return true;
}

static mat4 ra_mat(const float t[3], const float r[4], const float s[3]) {
    mat4 m;
    rasset_trs_matrix(t, r, s, m.m);
    return m;
}

// The sample of a track at frame index fi (the node's / bone's own TRS when no animation has it)
static const float* ra_sample(const RAssetView* v, uint32_t kind, uint32_t node, uint32_t bone, int fi) {
    if (!v->anim_count) return NULL;
    const RAnim* a = &v->anims[0];
    const RTrack* t = rasset_at(v, a->tracks);
    for (uint32_t k = 0; k < a->track_count; k++) {
        if (t[k].kind != kind || t[k].node != node || (kind == RTRACK_BONE && t[k].bone != bone)) continue;
        const float* s = rasset_at(v, t[k].samples);
        return s + 10 * (size_t)(t[k].sample_count == 1 ? 0 : fi);
    }
    return NULL;
}

static mat4 ra_node_world(const RAssetView* v, uint32_t ni, int fi) {
    const RNode* n = &v->nodes[ni];
    const float* s = ra_sample(v, RTRACK_NODE, ni, 0, fi);
    mat4 l = s ? ra_mat(s, s + 3, s + 7) : ra_mat(n->t, n->r, n->s);
    return n->parent >= 0 ? mat4_mul(ra_node_world(v, (uint32_t)n->parent, fi), l) : l;
}

static float ra_matdiff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

// The Tlender's local matrix of a node (or one of its ancestors) has shear now: the TRS cannot hold it
static bool ra_tl_sheared(Scene* s, const RAssetView* v, uint32_t ni) {
    const RNode* n = &v->nodes[ni];
    const Object* o = gt_object(s, rasset_str(v, n->name));
    const Object* p = n->parent >= 0 ? gt_object(s, rasset_str(v, v->nodes[n->parent].name)) : NULL;
    if (!o) return false;
    mat4 l = object_matrix(o), inv;
    if (p && mat4_inverse(object_matrix(p), &inv)) l = mat4_mul(inv, l);
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(l, &loc, &rot, &sc);
    float q[4], r[4], tt[3] = { loc.x, loc.y, loc.z }, ss[3] = { sc.x, sc.y, sc.z };
    quat_from_mat4(rot, q);
    r[0] = q[1], r[1] = q[2], r[2] = q[3], r[3] = q[0];
    float d = ra_matdiff(ra_mat(tt, r, ss), l);
    if (d > 1e-4f * fmaxf(1.0f, fabsf(l.m[12]) + fabsf(l.m[13]) + fabsf(l.m[14]))) return true;
    return n->parent >= 0 && ra_tl_sheared(s, v, (uint32_t)n->parent);
}

static int ra_node_of(const RAssetView* v, const char* name) {
    for (uint32_t i = 0; i < v->node_count; i++)
        if (strcmp(rasset_str(v, v->nodes[i].name), name) == 0) return (int)i;
    return -1;
}

// Rebuilds the skinned world positions of a mesh node from the file and compares them with the Tlender's deformed mesh.
static void ra_check_skin(Scene* s, const RAssetView* v, int ni, const Object* o, int fi, const char* tag, int* checked) {
    const RMesh* m = &v->meshes[v->nodes[ni].ref];
    const Mesh* ev = object_eval_mesh(s, o);
    const Mesh* rest = &s->meshes[o->mesh];
    if (!ev || ev->vert_count != rest->vert_count) { // other modifiers change the vertices
        if (g_ra_verbose) printf("  %s: %s com outros modificadores fica fora da comparação da pele\n", tag, o->name);
        return;
    }
    int sn = -1;
    for (uint32_t i = 0; i < v->node_count; i++)
        if (v->nodes[i].kind == RNODE_SKELETON && v->nodes[i].ref == m->skeleton) sn = (int)i;
    if (sn < 0) return;
    const RSkeleton* k = &v->skeletons[m->skeleton];
    const RBone* bones = rasset_at(v, k->bones);
    mat4* pose = malloc(sizeof(mat4) * ((size_t)k->bone_count + 1));
    if (!pose) return;
    for (uint32_t b = 0; b < k->bone_count; b++) { // parents come first in the Tlender's bone order
        const float* sm = ra_sample(v, RTRACK_BONE, (uint32_t)sn, b, fi);
        mat4 l = sm ? ra_mat(sm, sm + 3, sm + 7) : ra_mat(bones[b].t, bones[b].r, bones[b].s);
        pose[b] = bones[b].parent >= 0 ? mat4_mul(pose[bones[b].parent], l) : l;
    }
    mat4 sw = ra_node_world(v, (uint32_t)sn, fi), bind, ow = object_matrix(o);
    memcpy(bind.m, m->bind, sizeof bind.m);
    const float* pos = rasset_at(v, m->positions);
    const float* w = rasset_at(v, m->weights);
    const uint16_t* j = rasset_at(v, m->joints);
    const uint32_t* src = rasset_at(v, m->source);
    float worst = 0.0f, ext = 1.0f;
    for (int c = 0; c < 3; c++) ext = fmaxf(ext, m->bounds_max[c] - m->bounds_min[c]);
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        // vertices with more than 4 deform weights are the format's approximation: left out of the comparison
        int nw = 0;
        for (int g = 0; g < rest->vgroup_count; g++) nw += rest->vgroups[g].w && rest->vgroups[g].w[src[i]] > 0.0f;
        if (nw > 4) continue;
        vec3 p = mat4_mul_point(bind, v3(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]));
        vec3 acc = v3(0, 0, 0);
        float sum = 0.0f;
        for (int q = 0; q < 4; q++) {
            if (w[4 * i + q] <= 0.0f) continue;
            mat4 inv;
            memcpy(inv.m, bones[j[4 * i + q]].inv_bind, sizeof inv.m);
            acc = v3_add(acc, v3_scale(mat4_mul_point(mat4_mul(pose[j[4 * i + q]], inv), p), w[4 * i + q]));
            sum += w[4 * i + q];
        }
        vec3 fw = mat4_mul_point(sw, sum > 0.0f ? acc : p);
        vec3 tw = mat4_mul_point(ow, ev->co[src[i]]);
        worst = fmaxf(worst, v3_len(v3_sub(fw, tw)));
    }
    free(pose);
    CHECK(worst < 1e-3f * ext, "%s: pele de %s no quadro %d igual à do Tlender (erro %.2g m)", tag, o->name, fi, worst);
    (*checked)++;
}

static bool ra_bbones(const Scene* s, const Object* o) {
    int ao = o->deform_armature;
    const Armature* a = ao >= 0 ? object_armature_c(s, &s->objects[ao]) : NULL;
    for (int b = 0; a && b < a->bone_count; b++)
        if (a->bones[b].bbone_segments > 1) return true;
    return false;
}

// An object the export leaves out: a mesh off in render or a bone's custom shape (a rig's widget)
static bool ra_left_out(const Scene* s, const Object* o) {
    if (!object_has_mesh(o)) return false;
    if (o->hide_render || o->coll_hide_render || o->rl_excluded) return true;
    for (int a = 0; a < s->armature_cap; a++)
        for (int b = 0; s->armatures[a].used && b < s->armatures[a].bone_count; b++)
            if (s->armatures[a].bones[b].shape_object[0] && strcmp(s->armatures[a].bones[b].shape_object, o->name) == 0) return true;
    return false;
}

static void ra_scene(Scene* s, const char* tag) {
    char path[256], err[256] = "";
    snprintf(path, sizeof path, "tlender_test_rasset_%s.rasset", tag);
    IoExportOptions eo;
    io_format_defaults(&g_io_rasset, NULL, &eo);
    IoReport rep;
    gt_eval(s, (float)s->frame_current);
    int last = s->object_count - 1;
    mat4 before = last >= 0 ? object_matrix(&s->objects[last]) : mat4_identity();
    bool ok = rasset_export_file(s, path, &eo, &rep, err, sizeof err);
    CHECK(ok, "%s: exportado (%s)", tag, err);
    if (!ok) return;
    gt_eval(s, (float)s->frame_current);
    if (last >= 0) CHECK(ra_matdiff(before, object_matrix(&s->objects[last])) < 1e-6f, "%s: cena intacta", tag);
    RaFile f;
    CHECK(ra_read(path, &f), "%s: lido", tag);
    if (!f.data) return;
    RAssetView v;
    ok = rasset_view(f.data, f.size, &v, err, sizeof err);
    CHECK(ok, "%s: leitor aceita (%s)", tag, err);
    if (ok) {
        CHECK(v.hdr->version == RASSET_VERSION && v.hdr->file_size == f.size, "%s: cabeçalho", tag);
        // Every object is a node, with its name
        int named = 0, shown = 0, out = 0;
        for (int i = 0; i < s->object_count; i++) {
            bool left = ra_left_out(s, &s->objects[i]);
            shown += !left, out += left && ra_node_of(&v, s->objects[i].name) >= 0;
            named += !left && ra_node_of(&v, s->objects[i].name) >= 0;
        }
        CHECK(named == shown && (int)v.node_count == shown && !out, "%s: %d de %d objetos como nós (%d de fora do render no arquivo)", tag, named,
              shown, out);
        // Materials: the PBR values of each one
        int mats_ok = 0;
        for (uint32_t i = 0; i < v.material_count; i++) {
            const RMaterial* rm = &v.materials[i];
            for (int mi = 0; mi < s->material_count; mi++) {
                if (strcmp(s->materials[mi].name, rasset_str(&v, rm->name)) != 0) continue;
                IoPbr p;
                io_pbr_from_material(&s->materials[mi], &p);
                mats_ok += fabsf(p.base_color[0] - rm->base_color[0]) < 1e-6f && fabsf(p.roughness - rm->roughness) < 1e-6f &&
                           fabsf(p.metallic - rm->metallic) < 1e-6f;
            }
        }
        CHECK(mats_ok == (int)v.material_count, "%s: %u materiais com os valores do PBR", tag, v.material_count);
        // Lights and cameras
        for (uint32_t i = 0; i < v.node_count; i++) {
            const RNode* n = &v.nodes[i];
            const Object* o = gt_object(s, rasset_str(&v, n->name));
            if (!o) continue;
            if (n->kind == RNODE_LIGHT)
                CHECK(v.lights[n->ref].power == o->light_power_w && v.lights[n->ref].color[1] == o->light_color[1], "%s: luz %s", tag, o->name);
            if (n->kind == RNODE_CAMERA)
                CHECK(v.cameras[n->ref].lens_mm == o->cam_lens_mm && v.cameras[n->ref].clip_end == o->cam.clip_end, "%s: câmera %s", tag, o->name);
        }
        // Frames: the first, the middle and the last of the animation; nodes and skin from the file alone
        int nf = v.anim_count ? (int)v.anims[0].frame_count : 1;
        int frames[3] = { 0, nf / 2, nf - 1 }, skins = 0, done = -1;
        for (int k = 0; k < 3; k++) {
            int fi = frames[k];
            float frame = v.anim_count ? (float)(v.anims[0].frame_start + fi * v.anims[0].frame_step) : (float)s->frame_current;
            // played in order, as the export samples (an AnimGraph spring depends on the frames before)
            for (int q = done + 1; v.anim_count && q < fi; q++) {
                anim_evaluate_scene(s, (float)(v.anims[0].frame_start + q * v.anims[0].frame_step));
                scene_update_world(s);
            }
            done = fi;
            gt_eval(s, frame);
            float worst = 0.0f;
            const char* worst_name = "";
            int shear = 0;
            for (uint32_t i = 0; i < v.node_count; i++) {
                const Object* o = gt_object(s, rasset_str(&v, v.nodes[i].name));
                if (!o) continue;
                if (ra_tl_sheared(s, &v, i)) { // the format's approximation (reported on export)
                    shear++;
                    continue;
                }
                mat4 fw = ra_node_world(&v, i, v.anim_count ? fi : 0), tw = object_matrix(o);
                float d = ra_matdiff(fw, tw) / fmaxf(1.0f, fabsf(tw.m[12]) + fabsf(tw.m[13]) + fabsf(tw.m[14]));
                if (d > worst) worst = d, worst_name = o->name;
            }
            CHECK(worst < 1e-4f, "%s: quadro %g: nós iguais aos objetos (pior %s, %.2g; %d com cisalhamento)", tag, frame, worst_name, worst, shear);
            if (shear) CHECK(strstr(rep.warnings, "cisalhamento") != NULL, "%s: cisalhamento avisado", tag);
            for (uint32_t i = 0; i < v.node_count; i++) {
                if (v.nodes[i].kind != RNODE_MESH || !(v.meshes[v.nodes[i].ref].flags & RMESH_SKIN)) continue;
                const Object* o = gt_object(s, rasset_str(&v, v.nodes[i].name));
                if (o && ra_bbones(s, o)) {
                    if (g_ra_verbose && k == 0) printf("  %s: %s com B-Bones fica fora da comparação da pele\n", tag, o->name);
                    continue;
                }
                if (o) ra_check_skin(s, &v, (int)i, o, v.anim_count ? fi : 0, tag, &skins);
            }
        }
        if (g_ra_verbose) printf("  %s: %zu bytes, %u nós, %u malhas, %u materiais, %u esqueletos, %d peles, %d quadros\n", tag, f.size,
                              v.node_count, v.mesh_count, v.material_count, v.skeleton_count, skins, nf);
        gt_eval(s, (float)s->frame_current);
    }
    free(f.data);
    tl_remove_file(path);
}

// Damaged files: truncated at every size of the header and table, and with bytes changed at random, never crash
static void ra_damaged(void) {
    static Scene s;
    if (!be_make_scene(&s, &g_be_scenes[3])) return; // "rig"
    char err[256];
    bool ok = rasset_export_file(&s, "tlender_test_rasset_dano.rasset", NULL, NULL, err, sizeof err);
    scene_clear(&s);
    RaFile f;
    if (!ok || !ra_read("tlender_test_rasset_dano.rasset", &f)) {
        CHECK(false, "dano: arquivo base");
        return;
    }
    tl_remove_file("tlender_test_rasset_dano.rasset");
    RAssetView v;
    int refused = 0;
    for (size_t n = 0; n < 400 && n < f.size; n++) refused += !rasset_view(f.data, n, &v, err, sizeof err);
    CHECK(refused == (int)(f.size < 400 ? f.size : 400), "dano: %d arquivos cortados recusados", refused);
    uint8_t* d = malloc(f.size);
    uint32_t seed = 12345;
    int accepted = 0;
    for (int it = 0; d && it < 3000; it++) {
        memcpy(d, f.data, f.size);
        for (int k = 0; k < 4; k++) {
            seed = seed * 1664525u + 1013904223u;
            // half of the changes in the header, table and records, where they matter
            size_t at = (seed >> 8) % (it & 1 ? f.size : (f.size < 4096 ? f.size : 4096));
            seed = seed * 1664525u + 1013904223u;
            d[at] ^= (uint8_t)(1u << ((seed >> 16) & 7));
        }
        if (!rasset_view(d, f.size, &v, err, sizeof err)) continue;
        accepted++;
        // an accepted file is safe to walk
        for (uint32_t i = 0; i < v.mesh_count; i++) {
            const uint32_t* idx = rasset_at(&v, v.meshes[i].indices);
            const float* p = rasset_at(&v, v.meshes[i].positions);
            volatile float sum = 0;
            for (uint32_t q = 0; q < v.meshes[i].index_count; q++) sum += p[3 * idx[q]];
        }
    }
    free(d);
    free(f.data);
    CHECK(true, "dano: 3000 arquivos alterados lidos sem falha (%d aceitos)", accepted);
    unsigned char bad[64] = "RASSET";
    CHECK(!rasset_view(bad, sizeof bad, &v, err, sizeof err), "dano: cabeçalho vazio recusado");
    RAssetHeader h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, RASSET_MAGIC, 8);
    h.version = RASSET_VERSION + 1;
    CHECK(!rasset_view(&h, sizeof h, &v, err, sizeof err) && strstr(err, "2"), "versão mais nova recusada com a mensagem (%s)", err);
}

// A rigid rig (the Rivora Engine's report #164: a capsule, a robot): a cube parented to the bone "Arm" (Parent > Bone, no
// Armature modifier) and a cube parented to that cube, "Arm" turning between frames 1 and 11, exported at frame 6 (the
// bone posed). Both go out skinned to "Arm" with weight 1; ra_scene compares their skin with the Tlender's pieces.
static void ra_rigid(void) {
    static Scene s;
    scene_init_empty(&s);
    s.frame_end = 11, s.frame_current = 6;
    int arm = scene_add_armature(&s, v3(0.5f, 0, 0));
    Armature* a = arm >= 0 ? object_armature(&s, &s.objects[arm]) : NULL;
    int b = a ? armature_add_bone(a, "Arm", v3(0, 0, 1), v3(0, 0, 2)) : -1;
    if (b < 0) {
        CHECK(false, "rasset ossos rígidos: armature");
        return;
    }
    armature_set_bone_parent(a, b, 0, true);
    armature_update(a);
    int piece = scene_add_primitive(&s, PRIM_CUBE, v3(0.8f, 0, 2.3f));
    int sub = scene_add_primitive(&s, PRIM_CUBE, v3(1.4f, 0.2f, 2.6f));
    int widget = scene_add_primitive(&s, PRIM_CUBE, v3(3.0f, 0, 0)); // (the bone's custom shape: left out)
    snprintf(s.objects[widget].name, sizeof s.objects[widget].name, "WGT-Arm");
    snprintf(a->bones[b].shape_object, sizeof a->bones[b].shape_object, "WGT-Arm");
    snprintf(s.objects[piece].name, sizeof s.objects[piece].name, "Peca");
    snprintf(s.objects[sub].name, sizeof s.objects[sub].name, "SubPeca");
    bool parented = scene_set_parent(&s, piece, arm, PARENT_BONE, "Arm", PARENT_SET_OBJECT) &&
                    scene_set_parent(&s, sub, piece, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    CHECK(parented, "rasset ossos rígidos: peças presas ao osso");
    for (int f = 1; f <= 11; f += 10) {
        quat_from_axis_angle(v3(1, 0, 0), f == 1 ? 0.0f : 1.2f, a->bones[b].quat);
        anim_key_bone(&s, arm, b, (float)f, KEY_ROT, 0, 0);
    }
    ra_scene(&s, "rasset ossos rígidos");
    // the file: both pieces skinned to "Arm" with weight 1
    char err[256] = "";
    gt_eval(&s, (float)s.frame_current);
    bool ok = rasset_export_file(&s, "tlender_test_rasset_rigido.rasset", NULL, NULL, err, sizeof err);
    RaFile f;
    memset(&f, 0, sizeof f);
    RAssetView v;
    if (ok && ra_read("tlender_test_rasset_rigido.rasset", &f) && rasset_view(f.data, f.size, &v, err, sizeof err)) {
        int rigid = 0;
        for (uint32_t i = 0; i < v.node_count; i++) {
            if (v.nodes[i].kind != RNODE_MESH) continue;
            const RMesh* m = &v.meshes[v.nodes[i].ref];
            const uint16_t* j = rasset_at(&v, m->joints);
            const float* w = rasset_at(&v, m->weights);
            bool all = (m->flags & RMESH_SKIN) && j && w;
            for (uint32_t q = 0; all && q < m->vertex_count; q++) all = j[4 * q] == (uint16_t)b && w[4 * q] == 1.0f;
            rigid += all;
        }
        CHECK(rigid == 2, "rasset ossos rígidos: %d de 2 peças com pele de peso 1 no osso Arm", rigid);
    } else
        CHECK(false, "rasset ossos rígidos: arquivo (%s)", err);
    free(f.data);
    tl_remove_file("tlender_test_rasset_rigido.rasset");
    scene_clear(&s);
}

static void test_io_rasset_all(void) {
    CHECK(io_format_for_path("x.rasset") == &g_io_rasset && g_io_rasset.can_export && !g_io_rasset.can_import, "formato registrado");
    for (int i = 0; i < BE_SCENES; i++) {
        static Scene s;
        if (!be_make_scene(&s, &g_be_scenes[i])) {
            CHECK(false, "rasset: cena %s", g_be_scenes[i].tag);
            continue;
        }
        char tag[64];
        snprintf(tag, sizeof tag, "rasset %s", g_be_scenes[i].tag);
        ra_scene(&s, tag);
        // The auto-rig with plain bones: a skinned character the comparison of the skin covers
        if (strcmp(g_be_scenes[i].tag, "autorig") == 0) {
            for (int a = 0; a < s.armature_cap; a++) {
                if (!s.armatures[a].used) continue;
                for (int b = 0; b < s.armatures[a].bone_count; b++) s.armatures[a].bones[b].bbone_segments = 1;
                armature_update(&s.armatures[a]);
            }
            ra_scene(&s, "rasset autorig sem B-Bones");
        }
        scene_clear(&s);
    }
    ra_rigid();
    ra_damaged();
}

static int test_io_rasset_main(void) {
    // A scene of the user's exported as File > Export > Rivora Engine (.rasset) does (the round trip into the Engine):
    // TLENDER_RASSET_IN=<scene.tlend> TLENDER_RASSET_OUT=<file.rasset> tlender_tests rasset
    const char* in = getenv("TLENDER_RASSET_IN");
    const char* out = getenv("TLENDER_RASSET_OUT");
    if (in && in[0] && out && out[0]) {
        static Scene s;
        View3D view;
        view3d_init(&view);
        char err[256] = "";
        if (!scene_load_file(&s, &view, in, err, sizeof err)) {
            printf("rasset: abrir %s: %s\n", in, err);
            return 1;
        }
        IoReport rep;
        bool ok = rasset_export_file(&s, out, NULL, &rep, err, sizeof err);
        printf("rasset: %s -> %s: %s (%d malhas, %d armatures, %d quadros) %s %s\n", in, out, ok ? "OK" : "FALHOU", rep.meshes,
               rep.armatures, rep.frames, err, rep.warnings);
        scene_clear(&s);
        return ok ? 0 : 1;
    }
    g_ra_verbose = true;
    test_io_rasset_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
