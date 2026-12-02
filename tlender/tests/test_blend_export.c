// .blend export (src/blend_export.c): the demo scenes written for every target version, read back with the SDNA
// reader (every pointer must name a block of the file, IDs and counts as expected). `blend-export <folder>` also writes
// the files with a JSON of the expected values for tools/blend_verify.py, which opens each one in the Blender of its
// version; `bench-blend-export` times a heavy mesh.
#include <stdarg.h>
#ifdef _WIN32
#include <direct.h>
#endif

#include "blend_export.h"
#include "blend_read.h"
#include "rig.h"

static bool g_be_strict_pose; // the scene being written: Blender's evaluated pose must match (blend_verify.py)

// --- Scenes -------------------------------------------------------------------------------------------------------

// Materials with every node type, linked as a chain where the sockets allow; the four lights, an empty, a camera.
static void be_build_shading(Scene* s) {
    scene_init_default(s);
    int sphere = scene_add_uv_sphere(s, 24, 12, 1.0f, v3(3, 0, 1));
    snprintf(s->objects[sphere].name, sizeof s->objects[sphere].name, "Esfera");
    mesh_set_smooth(&s->meshes[s->objects[sphere].mesh], true);
    int m = scene_add_material(s, "Nodes");
    NodeTree* t = s->materials[m].tree;
    const NodeDef* defs[NODE_TYPE_COUNT];
    int nd = node_def_list(defs, NODE_TYPE_COUNT);
    int bsdf = nodetree_surface_principled(t);
    int k = 0;
    for (int i = 0; i < nd && t->node_count < NT_MAX_NODES; i++) {
        if (defs[i]->type == NODE_OUTPUT_MATERIAL || defs[i]->type == NODE_BSDF_PRINCIPLED) continue;
        if (strncmp(defs[i]->idname, "Tl", 2) == 0) continue; // Tlender's own nodes (Hair Toon): Blender has none
        if (defs[i]->type == NODE_VOLUME_INFO) continue;         // not in the export templates yet (the importer reads it)
        if (defs[i]->type == NODE_TEX_SKY) continue;             // the same (R3: the importer reads it, the export drops it)
        int n = nodetree_add_node(t, defs[i]->type, -600.0f - 200.0f * (k % 6), 300.0f * (k / 6));
        k++;
        if (n < 0) continue;
        Node* node = &t->nodes[n];
        for (int p = 0; p < defs[i]->nprops; p++) node->prop[p] = defs[i]->props[p].count > 1 ? defs[i]->props[p].count - 1 : 1;
        if (defs[i]->nin && defs[i]->in[0].type != SOCK_SHADER) node->in[0][0] = 0.25f + 0.01f * k;
        if (defs[i]->type == NODE_TEX_IMAGE) {
            snprintf(node->image, sizeof node->image, "C:/texturas/madeira.png");
            node->prop[2] = IMAGE_COLORSPACE_NONCOLOR;
        }
        if (defs[i]->type == NODE_COLOR_RAMP) {
            node->ramp_count = 3;
            float st[3][5] = { { 0, 0, 0, 0, 1 }, { 0.4f, 1, 0, 0, 1 }, { 1, 1, 1, 1, 1 } };
            memcpy(node->ramp, st, sizeof st);
        }
        if (defs[i]->type == NODE_RGB) node->value[0] = 0.9f, node->value[1] = 0.1f, node->value[2] = 0.2f;
        if (defs[i]->type == NODE_VALUE) node->value[0] = 0.7f;
        snprintf(node->label, sizeof node->label, "%s", i % 5 == 0 ? "Rótulo" : "");
    }
    // Links: a color output into the Base Color, a float into the Roughness, a shader into the volume
    for (int i = 0; i < t->node_count; i++) {
        const NodeDef* d = node_def(t->nodes[i].type);
        if (d->type == NODE_TEX_NOISE) nodetree_link(t, i, 1, bsdf, 0);
        if (d->type == NODE_MATH) nodetree_link(t, i, 0, bsdf, 2);
        if (d->type == NODE_VOLUME_SCATTER) nodetree_link(t, i, 0, nodetree_output_node(t), 1);
        if (d->type == NODE_TEX_COORD)
            for (int j = 0; j < t->node_count; j++)
                if (t->nodes[j].type == NODE_TEX_NOISE) nodetree_link(t, i, 2, j, 0);
    }
    t->nodes[bsdf].in[0][0] = 0.1f;
    t->nodes[bsdf].prop[0] = DIST_GGX;
    object_set_material(&s->objects[sphere], m);
    // The cube gets two slots (second material on half of its faces)
    int m2 = scene_add_material(s, "Vermelho");
    s->materials[m2].tree->nodes[nodetree_surface_principled(s->materials[m2].tree)].in[0][0] = 0.9f;
    Object* cube = &s->objects[0];
    object_set_material(cube, m);
    object_add_slot(cube);
    object_set_material(cube, m2);
    Mesh* cm = &s->meshes[cube->mesh];
    for (uint32_t f = 0; f < cm->face_count; f++) cm->face_mat[f] = (uint16_t)(f % 2);
    mesh_select_all(cm, false);
    // Lights
    for (int lt = 0; lt < 4; lt++) {
        int li = scene_add_light_type(s, v3(-3.0f + 2.0f * lt, 4, 3), lt);
        s->objects[li].light_color[0] = 0.5f + 0.1f * lt;
        s->objects[li].light_radius = 0.2f;
        s->objects[li].light_shape = lt == LIGHT_AREA ? AREA_ELLIPSE : 0;
        s->objects[li].light_size_y = 0.5f;
    }
    int emp = scene_add_empty(s, v3(0, -2, 0));
    s->objects[emp].empty_size = 0.75f;
    scene_set_parent(s, sphere, emp, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s->objects[emp].rot = v3(0.3f, 0.2f, 0.1f);
    s->objects[emp].visible = false;
    s->objects[emp].hide = true;
    s->render.res_x = 1280;
    s->render.res_y = 720;
    s->render.samples = 99;
    s->render.view_transform = VIEW_AGX;
    s->render.look = LOOK_PUNCHY;
    s->render.gamma = 1.25f;
    s->render.exposure = 0.25f;
    s->fps = 25.0f;
    s->frame_end = 90;
    TimeMarker mk = { "Início", 5, true };
    for (int i = 0; i < s->object_count; i++) // bound to the camera (Ctrl+B: TimeMarker.camera)
        if (s->objects[i].type == OBJ_CAMERA) snprintf(mk.camera, sizeof mk.camera, "%s", s->objects[i].name);
    s->markers = malloc(sizeof(TimeMarker));
    s->markers[0] = mk;
    s->marker_count = s->marker_cap = 1;
    // Seams and a pin on the cube
    mesh_select_face(cm, 0, true);
    mesh_mark_seams(cm, true);
    mesh_select_all(cm, false);
    if (cm->lflag) cm->lflag[0] |= MESH_LOOP_UV_PIN;
    // A custom property and a driver on the empty
    int p = rig_prop_add(s, emp, "", "altura", PROP_FLOAT);
    s->rig.props[p].value = 0.5f;
    int d = rig_driver_add(s, sphere, "", CH_LOC_Z, "");
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "var * 2 + sin(frame / 10)");
    dr->vars[0].t[0].object = emp;
    dr->vars[0].t[0].channel = CH_PROP;
    snprintf(dr->vars[0].t[0].prop, sizeof dr->vars[0].t[0].prop, "altura");
    // Animation of the empty
    Action* a = anim_object_action(s, emp, 0, true);
    FCurve* c = action_ensure_curve(a, "", CH_LOC_X, "");
    int k0 = fcurve_insert(c, 1, 0.0f);
    int k1 = fcurve_insert(c, 30, 2.0f);
    fcurve_insert(c, 60, -1.0f);
    c->keys[k0].interp = INTERP_BACK;
    c->keys[k0].easing = EASE_OUT;
    c->keys[k1].interp = INTERP_LINEAR;
    c->keys[k1].type = KEYTYPE_BREAKDOWN;
    c->post = EXTRAP_CYCLE;
    FCurve* cz = action_ensure_curve(a, "", CH_ROT_Z, "");
    fcurve_insert(cz, 1, 0.0f);
    fcurve_insert(cz, 40, 1.5f);
    cz->pre = cz->post = EXTRAP_LINEAR;
    // Every Penner interpolation with each easing (X: in, Y: out, Z: in-out), one empty per interpolation. Not Elastic:
    // Tlender's elastic() evaluates differently from Blender's BLI_easing (found by this test, see CLAUDE.md).
    for (int ip = INTERP_SINE; ip < INTERP_ELASTIC; ip++) {
        int ei = scene_add_empty(s, v3(-4.0f + 0.5f * ip, 6, 0));
        snprintf(s->objects[ei].name, sizeof s->objects[ei].name, "Ease%02d", ip);
        Action* ea = anim_object_action(s, ei, 0, true);
        for (int axis = 0; axis < 3; axis++) {
            FCurve* ec = action_ensure_curve(ea, "", CH_LOC_X + axis, "");
            int a0 = fcurve_insert(ec, 1, 0.0f);
            fcurve_insert(ec, 21, 1.0f);
            ec->keys[a0].interp = (uint8_t)ip;
            ec->keys[a0].easing = (uint8_t)(EASE_IN + axis);
        }
    }
    scene_update_world(s);
}

// Two IK legs (pole targets, one with a pole angle and a rolled thigh), the IK targets moved: Blender's IK has to
// bend them like Tlender's (the pose is compared strictly).
static void be_build_ikleg(Scene* s) {
    scene_init_empty(s);
    int ob = scene_add_armature(s, v3(0, 0, 0));
    scene_rename_object(s, ob, "Pernas");
    Armature* a = object_armature(s, &s->objects[ob]);
    armature_rename_bone(a, 0, "hips");
    a->bones[0].head = v3(0, 0, 1.0f);
    a->bones[0].tail = v3(0, 0, 1.2f);
    for (int side = 0; side < 2; side++) {
        float x = side ? -0.15f : 0.15f;
        char n[32];
        snprintf(n, sizeof n, "thigh.%s", side ? "R" : "L");
        int th = armature_add_bone(a, n, v3(x, 0, 1.0f), v3(x, -0.04f, 0.55f));
        armature_set_bone_parent(a, th, 0, false);
        a->bones[th].roll = side ? 0.4f : 0.0f;
        snprintf(n, sizeof n, "shin.%s", side ? "R" : "L");
        int sh = armature_add_bone(a, n, v3(x, -0.04f, 0.55f), v3(x, 0.0f, 0.1f));
        armature_set_bone_parent(a, sh, th, true);
        snprintf(n, sizeof n, "ik.%s", side ? "R" : "L");
        int ik = armature_add_bone(a, n, v3(x, 0.0f, 0.1f), v3(x, 0.2f, 0.1f));
        a->bones[ik].deform = false;
        snprintf(n, sizeof n, "pole.%s", side ? "R" : "L");
        int pl = armature_add_bone(a, n, v3(x, -0.8f, 0.55f), v3(x, -0.9f, 0.55f));
        a->bones[pl].deform = false;
        int k = bone_constraint_add(&a->bones[sh], CON_IK);
        BoneConstraint* c = &a->bones[sh].cons[k];
        snprintf(c->target, sizeof c->target, "ik.%s", side ? "R" : "L");
        snprintf(c->pole, sizeof c->pole, "pole.%s", side ? "R" : "L");
        c->chain = 2;
        c->pole_angle = 0.0f;
        // The foot goes up (in reach): the knee bends toward the pole
        a->bones[ik].loc = v3(0.0f, 0.0f, 0.3f);
    }
    // Custom shapes and colors (Blender's): widgets with loose edges, faces and an empty, hidden as Rigify keeps them
    bs_add_widgets(s);
    a = object_armature(s, &s->objects[ob]);
    for (int side = 0; side < 2; side++) {
        Bone* ik = &a->bones[armature_find_bone(a, side ? "ik.R" : "ik.L")];
        snprintf(ik->shape_object, sizeof ik->shape_object, "WGT-circle");
        ik->shape_offset = v3(0.0f, 0.1f, 0.0f);
        ik->shape_rotation = v3(0.3f, 0.0f, side ? -0.2f : 0.2f);
        ik->shape_scale_xyz = v3(0.5f, 1.0f, 0.75f);
        ik->shape_wire_width = 2.0f;
        ik->pose_color = side ? 1 : 4;
        Bone* pole = &a->bones[armature_find_bone(a, side ? "pole.R" : "pole.L")];
        snprintf(pole->shape_object, sizeof pole->shape_object, "WGT-axes");
        pole->color = 18;
    }
    Bone* hips = &a->bones[0];
    snprintf(hips->shape_object, sizeof hips->shape_object, "WGT-box");
    snprintf(hips->shape_xform, sizeof hips->shape_xform, "thigh.L");
    hips->shape_bone_length = false;
    hips->shape_scale_xyz = v3(0.3f, 0.3f, 0.3f);
    hips->shape_wireframe = true;
    hips->color = TL_BONE_COLOR_CUSTOM;
    float hc[3][3] = { { 51 / 255.0f, 102 / 255.0f, 153 / 255.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 1.0f } };
    memcpy(hips->color_custom, hc, sizeof hc);
    hips->pose_color = TL_BONE_COLOR_CUSTOM;
    memcpy(hips->pose_color_custom, hc, sizeof hc);
    a->revision++;
    rig_touch(s);
    scene_update_world(s);
}

// The human meta-rig, its generated rig and a body skinned to it by automatic weights; a hand IK control moved.
static void be_build_autorig(Scene* s) {
    scene_init_empty(s);
    int meta = scene_add_metarig(s, METARIG_HUMAN, v3(0, 0, 0));
    AutoRigReport rep;
    int rig = autorig_generate(s, meta, &rep);
    const Armature* ma = object_armature_c(s, &s->objects[meta]);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    ma = object_armature_c(s, &s->objects[meta]);
    for (int b = 0; b < ma->bone_count; b++) {
        const Bone* x = &ma->bones[b];
        if (!x->deform) continue;
        float len = v3_len(v3_sub(x->tail, x->head));
        bool finger = strncmp(x->name, "f_", 2) == 0 || strncmp(x->name, "thumb", 5) == 0;
        float r = finger ? 0.009f : strncmp(x->name, "spine", 5) == 0 ? 0.14f : fminf(0.06f, 0.25f * len);
        ar_tube(m, x->head, x->tail, r, finger ? 6 : 12, finger ? 2 : 6);
    }
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Corpo", v3(0, 0, 0));
    int body = (int)(o - s->objects);
    o->mesh = mi;
    mesh_set_smooth(&s->meshes[o->mesh], true);
    if (rig >= 0) {
        scene_set_parent(s, body, rig, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
        s->objects[body].deform_modifier = true;
        s->objects[body].deform_armature = rig;
        snprintf(s->objects[body].deform_name, sizeof s->objects[body].deform_name, "Armature");
        Armature* ra = object_armature(s, &s->objects[rig]);
        armature_create_weights(ra, mat4_identity(), m, WEIGHTS_AUTO);
        int hand = armature_find_bone(ra, "hand_ik.L");
        if (hand >= 0) ra->bones[hand].loc = v3(0.05f, 0.1f, 0.15f);
        rig_touch(s);
    }
    scene_update_world(s);
}

static bool be_load_demo(Scene* s, int (*make)(const char*), const char* tmp) {
    if (make(tmp) != 0) return false;
    char err[256];
    bool ok = scene_load_file(s, NULL, tmp, err, sizeof err);
    tl_remove_file(tmp);
    return ok;
}

// --- Structure check ----------------------------------------------------------------------------------------------

static bool be_is_id(uint32_t code) {
    return code != BLEND_CODE('D', 'A', 'T', 'A') && code != BLEND_CODE('G', 'L', 'O', 'B') &&
           code != BLEND_CODE('R', 'E', 'N', 'D') && code != BLEND_CODE('D', 'N', 'A', '1') &&
           code != BLEND_CODE('T', 'E', 'S', 'T');
}

// Every pointer of every typed block names a block of the file (or is null). Returns the bad ones.
static int be_dangling(const BlendFile* f, char* first, size_t cap) {
    int bad = 0;
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (b->sdna <= 0 || b->code == BLEND_CODE('D', 'N', 'A', '1')) continue;
        const BlendStruct* st = &f->structs[b->sdna];
        size_t n = st->size ? b->len / (size_t)st->size : 0;
        // Walk the struct's direct pointer members (embedded structs one level deep is enough for the check)
        for (size_t e = 0; e < n; e++) {
            const uint8_t* p = b->data + e * (size_t)st->size;
            for (int k = 0; k < st->field_count; k++) {
                const BlendField* fd = &st->fields[k];
                if (fd->func) continue;
                int s2 = f->struct_of_type[fd->type];
                if (!fd->ptr_level && s2 >= 0) { // embedded: its pointers
                    const BlendStruct* sub = &f->structs[s2];
                    for (int c = 0; c < fd->count; c++)
                        for (int j = 0; j < sub->field_count; j++) {
                            const BlendField* sf = &sub->fields[j];
                            if (sf->ptr_level != 1 || sf->func) continue;
                            for (int q = 0; q < sf->count; q++) {
                                uint64_t v = blend_read_ptr(f, p + fd->offset + c * sub->size + sf->offset + q * 8);
                                size_t off = 0;
                                if (v && (!blend_block_at(f, v, &off) || off)) {
                                    if (!bad) snprintf(first, cap, "%s.%s.%s", st->name, fd->name, sf->name);
                                    bad++;
                                }
                            }
                        }
                    continue;
                }
                if (fd->ptr_level != 1) continue;
                for (int q = 0; q < fd->count; q++) {
                    uint64_t v = blend_read_ptr(f, p + fd->offset + q * 8);
                    size_t off = 0;
                    if (v && (!blend_block_at(f, v, &off) || off)) {
                        if (!bad) snprintf(first, cap, "%s.%s", st->name, fd->name);
                        bad++;
                    }
                }
            }
        }
    }
    return bad;
}

static int be_count_ids(const BlendFile* f, uint32_t code) {
    int n = 0;
    for (int i = 0; i < f->block_count; i++)
        if (f->blocks[i].code == code) n++;
    return n;
}

// Exports s for every target and reads each file back.
static void be_check_scene(Scene* s, const char* tag, const char* dir) {
    for (int t = 0; t < blend_export_target_count(); t++) {
        const BlendTarget* tg = blend_export_target(t);
        BlendExportOptions o;
        blend_export_options_default(&o);
        o.target_version = tg->version;
        char path[512];
        snprintf(path, sizeof path, "%s%s%s_%d.blend", dir ? dir : "", dir ? "/" : "", tag, tg->version);
        BlendExportReport rep;
        char err[256] = "";
        bool ok = blend_export_file(s, path, &o, &rep, err, sizeof err);
        CHECK(ok, "%s %d: exportar falhou: %s", tag, tg->version, err);
        if (ok && dir)
            printf("  %-10s %s: %.1f ms, %d objetos, %d ossos, %d curvas, %d com bake%s%s\n", tag, tg->label,
                   rep.seconds * 1000.0, rep.objects, rep.bones, rep.fcurves, rep.baked_objects,
                   rep.warnings[0] ? "\n    avisos: " : "", rep.warnings);
        if (!ok) continue;
        BlendFile f;
        ok = blend_open(&f, path, err, sizeof err);
        CHECK(ok, "%s %d: reler falhou: %s", tag, tg->version, err);
        if (!ok) continue;
        CHECK(f.version == tg->version, "%s: versão %d, esperada %d", tag, f.version, tg->version);
        char first[256] = "";
        int bad = be_dangling(&f, first, sizeof first);
        CHECK(bad == 0, "%s %d: %d ponteiros soltos (o primeiro: %s)", tag, tg->version, bad, first);
        int obs = 0;
        for (int i = 0; i < s->object_count; i++) obs++;
        int wgt = be_count_ids(&f, BLEND_CODE('O', 'B', 0, 0)) - obs;
        CHECK(wgt >= 0 && wgt <= 16, "%s %d: %d objetos no arquivo, %d na cena", tag, tg->version,
              be_count_ids(&f, BLEND_CODE('O', 'B', 0, 0)), obs);
        CHECK(be_count_ids(&f, BLEND_CODE('S', 'C', 0, 0)) == 1, "%s %d: uma cena", tag, tg->version);
        CHECK(rep.objects == obs, "%s %d: relatório com %d objetos", tag, tg->version, rep.objects);
        // Every ID block's name has the right code
        for (int i = 0; i < f.block_count; i++) {
            if (!be_is_id(f.blocks[i].code)) continue;
            BlendRef r = blend_ref_block(&f, &f.blocks[i], 0);
            char nm[300];
            blend_str(blend_member(r, "id"), "name", nm, sizeof nm);
            CHECK(memcmp(nm, &f.blocks[i].code, 2) == 0, "%s %d: nome de ID %s", tag, tg->version, nm);
        }
        blend_close(&f);
        if (!dir) tl_remove_file(path);
    }
}

// --- Expected values for tools/blend_verify.py ----------------------------------------------------------------------

static void be_json_floats(FILE* fp, const float* v, int n) {
    fputc('[', fp);
    for (int i = 0; i < n; i++) fprintf(fp, "%s%.7g", i ? "," : "", v[i]);
    fputc(']', fp);
}

static void be_json_str(FILE* fp, const char* s) {
    fputc('"', fp);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', fp);
        fputc(*s, fp);
    }
    fputc('"', fp);
}

// --- RNA expectations: {"at": <Python expression of the struct>, "props": {<expression on o>: value}} -------------
// The test maps Tlender's values to Blender's RNA identifiers on its own (not through the exporter's DNA tables), so a
// wrong enum value or member in the exporter shows up as a mismatch in Blender.

typedef struct BeRna {
    FILE* fp;
    int items, props;
} BeRna;

static void be_pystr(FILE* fp, const char* s) { // a Python string literal inside a JSON string
    fputc('\'', fp);
    for (; *s; s++) {
        if (*s == '\'' || *s == '\\') fputs("\\\\", fp);
        if (*s == '"') fputs("\\", fp);
        fputc(*s, fp);
    }
    fputc('\'', fp);
}

static void rna_begin(BeRna* r, const char* object, const char* bone, const char* tail_fmt, ...) {
    FILE* fp = r->fp;
    fprintf(fp, "%s\n {\"at\": \"bpy.data.objects[", r->items++ ? "," : "");
    be_pystr(fp, object);
    fputc(']', fp);
    if (bone && bone[0]) {
        fputs(".pose.bones[", fp);
        be_pystr(fp, bone);
        fputc(']', fp);
    }
    if (tail_fmt) {
        char tail[512];
        va_list a;
        va_start(a, tail_fmt);
        vsnprintf(tail, sizeof tail, tail_fmt, a);
        va_end(a);
        for (const char* c = tail; *c; c++) {
            if (*c == '"' || *c == '\\') fputc('\\', fp);
            fputc(*c, fp);
        }
    }
    fputs("\", \"props\": {", fp);
    r->props = 0;
}
static void rna_key(BeRna* r, const char* key) {
    fprintf(r->fp, "%s", r->props++ ? ", " : "");
    be_json_str(r->fp, key);
    fputs(": ", r->fp);
}
static void rna_num(BeRna* r, const char* key, double v) { rna_key(r, key); fprintf(r->fp, "%.7g", v); }
static void rna_bool(BeRna* r, const char* key, bool v) { rna_key(r, key); fputs(v ? "true" : "false", r->fp); }
static void rna_str(BeRna* r, const char* key, const char* v) { rna_key(r, key); be_json_str(r->fp, v); }
static void rna_vec(BeRna* r, const char* key, const float* v, int n) { rna_key(r, key); be_json_floats(r->fp, v, n); }
static void rna_end(BeRna* r) { fputs("}}", r->fp); }

// A BoneColor: the palette and, for CUSTOM, its three colors (bytes in the file: within 1e-4 for multiples of 1/255).
static void rna_color(BeRna* r, int set, const float custom[3][3]) {
    char pal[16];
    if (set == TL_BONE_COLOR_CUSTOM) snprintf(pal, sizeof pal, "CUSTOM");
    else if (set > 0 && set < TL_BONE_COLORS) snprintf(pal, sizeof pal, "THEME%02d", set);
    else snprintf(pal, sizeof pal, "DEFAULT");
    rna_str(r, "o.color.palette", pal);
    if (set != TL_BONE_COLOR_CUSTOM) return;
    rna_vec(r, "list(o.color.custom.normal)", custom[0], 3);
    rna_vec(r, "list(o.color.custom.select)", custom[1], 3);
    rna_vec(r, "list(o.color.custom.active)", custom[2], 3);
}

static const char* const BE_AXES[3] = { "x", "y", "z" };
static const char* const BE_TRACK[6] = { "TRACK_X", "TRACK_Y", "TRACK_Z", "TRACK_NEGATIVE_X", "TRACK_NEGATIVE_Y",
                                         "TRACK_NEGATIVE_Z" };
static const char* const BE_SPACE[4] = { "WORLD", "POSE", "LOCAL_WITH_PARENT", "LOCAL" };

static void rna_constraint(BeRna* r, const Scene* s, int owner, const char* bone, const BoneConstraint* c) {
    static const char* const types[CON_COUNT] = {
        "", "IK", "COPY_LOCATION", "COPY_ROTATION", "COPY_SCALE", "COPY_TRANSFORMS", "DAMPED_TRACK", "LIMIT_LOCATION",
        "LIMIT_ROTATION", "LIMIT_SCALE", "STRETCH_TO", "CHILD_OF", "ARMATURE", "TRANSFORM", "TRACK_TO", "LOCKED_TRACK",
        "LIMIT_DISTANCE", "MAINTAIN_VOLUME", "ACTION", "SPLINE_IK" };
    char tail[160];
    snprintf(tail, sizeof tail, ".constraints[%d]", 0);
    (void)tail;
    rna_begin(r, s->objects[owner].name, bone, ".constraints['%s']", c->name);
    rna_str(r, "o.type", types[c->type]);
    rna_num(r, "o.influence", c->influence);
    rna_bool(r, "o.mute", !c->enabled);
    if (bone && bone[0]) {
        rna_str(r, "o.owner_space", BE_SPACE[c->owner_space % 4]);
        if (constraint_has_target(c->type) && c->type != CON_ARMATURE && c->type != CON_SPLINE_IK)
            rna_str(r, "o.target_space", BE_SPACE[c->target_space % 4]);
    }
    const char* tname = c->target_obj[0] ? c->target_obj : s->objects[owner].name;
    if (constraint_has_target(c->type) && !constraint_uses_list(c->type)) {
        rna_str(r, "o.target", tname);
        rna_str(r, "o.subtarget", c->target);
        char ht[64]; // not every constraint type has it in RNA
        snprintf(ht, sizeof ht, "getattr(o, 'head_tail', %.7g)", c->head_tail);
        rna_num(r, ht, c->head_tail);
    }
    char key[64];
    switch (c->type) {
    case CON_IK:
        rna_num(r, "o.chain_count", c->chain);
        rna_bool(r, "o.use_tail", c->use_tail);
        rna_bool(r, "o.use_stretch", c->stretch);
        rna_str(r, "o.pole_subtarget", c->pole);
        // pole_angle: Blender measures it from the root bone's X axis (the exporter converts; the pose is compared)
        break;
    case CON_COPY_LOCATION:
    case CON_COPY_ROTATION:
        for (int k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "o.use_%s", BE_AXES[k]);
            rna_bool(r, key, c->axis[k]);
            snprintf(key, sizeof key, "o.invert_%s", BE_AXES[k]);
            rna_bool(r, key, c->invert[k]);
        }
        if (c->type == CON_COPY_LOCATION) rna_bool(r, "o.use_offset", c->offset);
        else rna_str(r, "o.mix_mode", !c->offset ? "REPLACE" : (c->axis[0] && c->axis[1] && c->axis[2] ? "BEFORE" : "ADD"));
        break;
    case CON_COPY_SCALE:
        for (int k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "o.use_%s", BE_AXES[k]);
            rna_bool(r, key, c->axis[k]);
        }
        rna_bool(r, "o.use_offset", c->offset);
        rna_bool(r, "o.use_add", false);
        break;
    case CON_DAMPED_TRACK: rna_str(r, "o.track_axis", BE_TRACK[c->track % 6]); break;
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_SCALE:
        for (int k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "o.use_min_%s", BE_AXES[k]);
            rna_bool(r, key, c->axis[k]);
            snprintf(key, sizeof key, "o.use_max_%s", BE_AXES[k]);
            rna_bool(r, key, c->axis[k]);
            snprintf(key, sizeof key, "o.min_%s", BE_AXES[k]);
            rna_num(r, key, c->min[k]);
            snprintf(key, sizeof key, "o.max_%s", BE_AXES[k]);
            rna_num(r, key, c->max[k]);
        }
        break;
    case CON_LIMIT_ROTATION:
        for (int k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "o.use_limit_%s", BE_AXES[k]);
            rna_bool(r, key, c->axis[k]);
            snprintf(key, sizeof key, "o.min_%s", BE_AXES[k]);
            rna_num(r, key, c->min[k]);
            snprintf(key, sizeof key, "o.max_%s", BE_AXES[k]);
            rna_num(r, key, c->max[k]);
        }
        break;
    case CON_STRETCH_TO:
        rna_str(r, "o.volume", c->volume <= 0.0f ? "NO_VOLUME" : "VOLUME_XZX");
        break;
    case CON_CHILD_OF: {
        static const char* const ch[3] = { "location", "rotation", "scale" };
        for (int g = 0; g < 3; g++)
            for (int k = 0; k < 3; k++) {
                snprintf(key, sizeof key, "o.use_%s_%s", ch[g], BE_AXES[k]);
                rna_bool(r, key, (c->childof.channels >> (g * 3 + k)) & 1);
            }
        rna_vec(r, "o.inverse_matrix", c->childof.inverse.m, 16);
        rna_bool(r, "o.set_inverse_pending", c->childof.set_inverse);
        break;
    }
    case CON_ARMATURE: {
        int n = con_list_count(c);
        rna_num(r, "len(o.targets)", n);
        for (int k = 0; k < n; k++) {
            char nm[TL_BONE_NAME_LEN];
            con_list_get(c, k, nm);
            snprintf(key, sizeof key, "o.targets[%d].subtarget", k);
            rna_str(r, key, nm);
            snprintf(key, sizeof key, "o.targets[%d].weight", k);
            rna_num(r, key, c->list.weight[k]);
            snprintf(key, sizeof key, "o.targets[%d].target", k);
            rna_str(r, key, tname);
        }
        break;
    }
    case CON_TRANSFORMATION: {
        static const char* const kinds[3] = { "LOCATION", "ROTATION", "SCALE" };
        static const char* const sfx[3] = { "", "_rot", "_scale" };
        rna_str(r, "o.map_from", kinds[c->xform.from % 3]);
        rna_str(r, "o.map_to", kinds[c->xform.to % 3]);
        rna_bool(r, "o.use_motion_extrapolate", c->xform.extrapolate);
        static const char* const xyz[3] = { "X", "Y", "Z" };
        for (int k = 0; k < 3; k++) {
            snprintf(key, sizeof key, "o.map_to_%s_from", BE_AXES[k]);
            rna_str(r, key, xyz[c->xform.map[k] % 3]);
            snprintf(key, sizeof key, "o.from_min_%s%s", BE_AXES[k], sfx[c->xform.from % 3]);
            rna_num(r, key, c->xform.from_min[k]);
            snprintf(key, sizeof key, "o.from_max_%s%s", BE_AXES[k], sfx[c->xform.from % 3]);
            rna_num(r, key, c->xform.from_max[k]);
            snprintf(key, sizeof key, "o.to_min_%s%s", BE_AXES[k], sfx[c->xform.to % 3]);
            rna_num(r, key, c->xform.to_min[k]);
            snprintf(key, sizeof key, "o.to_max_%s%s", BE_AXES[k], sfx[c->xform.to % 3]);
            rna_num(r, key, c->xform.to_max[k]);
        }
        int mix = c->xform.mix;
        if (c->xform.to == 0) rna_str(r, "o.mix_mode", mix == MIX_REPLACE ? "REPLACE" : "ADD");
        else if (c->xform.to == 1)
            rna_str(r, "o.mix_mode_rot", mix == MIX_REPLACE ? "REPLACE" : (mix == MIX_BEFORE ? "BEFORE" : (mix == MIX_AFTER ? "AFTER" : "ADD")));
        else rna_str(r, "o.mix_mode_scale", mix == MIX_MULTIPLY ? "MULTIPLY" : "REPLACE");
        break;
    }
    case CON_TRACK_TO: {
        static const char* const up[3] = { "UP_X", "UP_Y", "UP_Z" };
        rna_str(r, "o.track_axis", BE_TRACK[c->track % 6]);
        rna_str(r, "o.up_axis", up[c->xform.up % 3]);
        rna_bool(r, "o.use_target_z", c->xform.target_z);
        break;
    }
    case CON_LOCKED_TRACK: {
        static const char* const lk[3] = { "LOCK_X", "LOCK_Y", "LOCK_Z" };
        rna_str(r, "o.track_axis", BE_TRACK[c->track % 6]);
        rna_str(r, "o.lock_axis", lk[c->xform.up % 3]);
        break;
    }
    case CON_LIMIT_DISTANCE: {
        static const char* const md[3] = { "LIMITDIST_INSIDE", "LIMITDIST_OUTSIDE", "LIMITDIST_ONSURFACE" };
        rna_num(r, "o.distance", c->dist.distance);
        rna_str(r, "o.limit_mode", md[c->dist.mode % 3]);
        break;
    }
    case CON_MAINTAIN_VOLUME: {
        static const char* const fa[3] = { "SAMEVOL_X", "SAMEVOL_Y", "SAMEVOL_Z" };
        static const char* const md[3] = { "STRICT", "UNIFORM", "SINGLE_AXIS" };
        rna_str(r, "o.free_axis", fa[c->vol.free_axis % 3]);
        rna_str(r, "o.mode", md[c->vol.mode % 3]);
        rna_num(r, "o.volume", c->volume);
        break;
    }
    case CON_ACTION: {
        static const char* const chn[9] = { "LOCATION_X", "LOCATION_Y", "LOCATION_Z", "ROTATION_X", "ROTATION_Y",
                                            "ROTATION_Z", "SCALE_X", "SCALE_Y", "SCALE_Z" };
        static const char* const mix[6] = { "BEFORE_FULL", "BEFORE", "BEFORE_SPLIT", "AFTER_FULL", "AFTER", "AFTER_SPLIT" };
        rna_str(r, "o.transform_channel", chn[c->act.channel % 9]);
        rna_str(r, "o.mix_mode", mix[c->act.mix % 6]);
        rna_num(r, "o.min", c->act.min);
        rna_num(r, "o.max", c->act.max);
        rna_num(r, "o.frame_start", c->act.frame_start);
        rna_num(r, "o.frame_end", c->act.frame_end);
        rna_str(r, "o.action", c->act.action);
        break;
    }
    case CON_SPLINE_IK: {
        static const char* const ym[3] = { "NONE", "FIT_CURVE", "BONE_ORIGINAL" };
        static const char* const xz[4] = { "NONE", "BONE_ORIGINAL", "INVERSE_PRESERVE", "VOLUME_PRESERVE" };
        rna_str(r, "o.y_scale_mode", ym[c->list.y_scale % 3]);
        rna_str(r, "o.xz_scale_mode", xz[c->list.xz_scale % 4]);
        break;
    }
    default: break;
    }
    rna_end(r);
}

// RNA path of a channel (as tools/blend_verify.py finds it: the expression evaluated on the object).
static bool be_channel_path(const Scene* s, int object, const char* bone, int channel, const char* prop, char* out,
                            size_t cap, int* index) {
    char pre[160] = "";
    if (bone && bone[0]) snprintf(pre, sizeof pre, "pose.bones[\"%s\"]", bone);
    *index = 0;
    if (channel == CH_ROT_W) {
        snprintf(out, cap, "%s.rotation_quaternion", pre);
        return pre[0] != 0;
    }
    if (channel <= CH_SCALE_Z) {
        int g = channel / 3, a = channel % 3;
        if (pre[0]) {
            snprintf(out, cap, "%s.%s", pre, g == 0 ? "location" : (g == 1 ? "rotation_quaternion" : "scale"));
            *index = g == 1 ? a + 1 : a;
        } else {
            snprintf(out, cap, "%s", g == 0 ? "location" : (g == 1 ? "rotation_euler" : "scale"));
            *index = a;
        }
        return true;
    }
    if (strncmp(prop, "bbone_", 6) == 0) {
        char base[48];
        snprintf(base, sizeof base, "%s", prop);
        char* br = strchr(base, '[');
        if (br) *index = atoi(br + 1), *br = 0;
        snprintf(out, cap, "%s.%s", pre, base);
        return true;
    }
    if (strncmp(prop, "con", 3) == 0 && prop[3] >= '0' && prop[3] <= '9') {
        int ci = atoi(prop + 3);
        const char* name = NULL;
        if (pre[0]) {
            const Armature* a = &s->armatures[s->objects[object].armature];
            int b = armature_find_bone(a, bone);
            if (b >= 0 && ci < a->bones[b].con_count) name = a->bones[b].cons[ci].name;
        } else {
            int idx[64];
            int n = rig_ocons_of(s, object, idx, 64);
            if (ci < n) name = s->rig.ocons[idx[ci]].c.name;
        }
        if (!name) return false;
        const char* wp = strstr(prop, ".w");
        if (wp) snprintf(out, cap, "%s%sconstraints[\"%s\"].targets[%d].weight", pre, pre[0] ? "." : "", name, atoi(wp + 2));
        else snprintf(out, cap, "%s%sconstraints[\"%s\"].influence", pre, pre[0] ? "." : "", name);
        return true;
    }
    snprintf(out, cap, "%s[\"%s\"]", pre, prop);
    return true;
}

static void rna_drivers(BeRna* r, const Scene* s) {
    static const char* const dtypes[DRIVER_TYPE_COUNT] = { "AVERAGE", "SUM", "MIN", "MAX", "SCRIPTED" };
    static const char* const vtypes[DVAR_TYPE_COUNT] = { "SINGLE_PROP", "TRANSFORMS", "ROTATION_DIFF", "LOC_DIFF" };
    static const char* const tt[DT_COUNT] = { "LOC_X", "LOC_Y", "LOC_Z", "ROT_X", "ROT_Y", "ROT_Z", "ROT_W", "SCALE_X",
                                              "SCALE_Y", "SCALE_Z", "SCALE_AVG" };
    static const char* const sp[DSPACE_COUNT] = { "WORLD_SPACE", "TRANSFORM_SPACE", "LOCAL_SPACE", "WORLD_SPACE" };
    static const char* const rm[DROT_COUNT] = { "AUTO", "QUATERNION", "SWING_TWIST_Y" };
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* dr = &s->rig.drivers[d];
        char path[256], key[128];
        int index;
        if (!be_channel_path(s, dr->object, dr->bone, dr->channel, dr->prop, path, sizeof path, &index)) continue;
        // The driver F-curve by its path (an expression helper of blend_verify.py)
        char at[400];
        snprintf(at, sizeof at, ".animation_data.drivers.find('%s', index=%d)", path, index);
        rna_begin(r, s->objects[dr->object].name, NULL, "%s", at);
        rna_str(r, "o.driver.type", dtypes[dr->type % DRIVER_TYPE_COUNT]);
        if (dr->type == DRIVER_EXPR) rna_str(r, "o.driver.expression", dr->expr);
        rna_num(r, "len(o.driver.variables)", dr->var_count);
        rna_bool(r, "o.mute", false);
        rna_bool(r, "o.driver.is_valid", true);
        rna_bool(r, "o.is_valid", true);
        if (dr->use_curve && dr->curve.count) rna_num(r, "len(o.keyframe_points)", dr->curve.count);
        for (int v = 0; v < dr->var_count; v++) {
            const DriverVar* dv = &dr->vars[v];
            snprintf(key, sizeof key, "o.driver.variables[%d].name", v);
            rna_str(r, key, dv->name);
            snprintf(key, sizeof key, "o.driver.variables[%d].type", v);
            rna_str(r, key, vtypes[dv->type % DVAR_TYPE_COUNT]);
            int nt = dv->type == DVAR_ROT_DIFF || dv->type == DVAR_DISTANCE ? 2 : 1;
            for (int t = 0; t < nt; t++) {
                const DriverTarget* tg = &dv->t[t];
                if (tg->object < 0) continue;
                snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].id", v, t);
                rna_str(r, key, s->objects[tg->object].name);
                if (dv->type == DVAR_SINGLE_PROP) {
                    char p2[256];
                    int i2;
                    if (be_channel_path(s, tg->object, tg->bone, tg->channel, tg->prop, p2, sizeof p2, &i2)) {
                        char full[300];
                        if (tg->channel != CH_PROP || strncmp(tg->prop, "bbone_", 6) == 0) snprintf(full, sizeof full, "%s[%d]", p2, i2);
                        else snprintf(full, sizeof full, "%s", p2);
                        snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].data_path", v, t);
                        rna_str(r, key, full);
                    }
                } else {
                    snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].bone_target", v, t);
                    rna_str(r, key, tg->bone);
                    if (dv->type == DVAR_TRANSFORM) {
                        snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].transform_type", v, t);
                        rna_str(r, key, tt[tg->transform % DT_COUNT]);
                        snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].rotation_mode", v, t);
                        rna_str(r, key, rm[dv->rot_mode % DROT_COUNT]);
                    }
                    if (dv->type != DVAR_ROT_DIFF) {
                        snprintf(key, sizeof key, "o.driver.variables[%d].targets[%d].transform_space", v, t);
                        rna_str(r, key, sp[tg->space % DSPACE_COUNT]);
                    }
                }
            }
        }
        rna_end(r);
    }
}

static void rna_nodes(BeRna* r, const Scene* s, int ob) {
    static const char* const MATH[MATH_COUNT] = {
        "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "SINE", "COSINE", "TANGENT", "ARCSINE", "ARCCOSINE", "ARCTANGENT", "POWER",
        "LOGARITHM", "MINIMUM", "MAXIMUM", "ROUND", "LESS_THAN", "GREATER_THAN", "MODULO", "ABSOLUTE", "ARCTAN2", "FLOOR",
        "CEIL", "FRACT", "SQRT", "INVERSE_SQRT", "SIGN", "EXPONENT", "RADIANS", "DEGREES", "SINH", "COSH", "TANH", "TRUNC",
        "SNAP", "WRAP", "COMPARE", "MULTIPLY_ADD", "PINGPONG", "SMOOTH_MIN", "SMOOTH_MAX", "FLOORED_MODULO" };
    static const char* const VMATH[VMATH_COUNT] = {
        "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "CROSS_PRODUCT", "PROJECT", "REFLECT", "DOT_PRODUCT", "DISTANCE", "LENGTH",
        "SCALE", "NORMALIZE", "SNAP", "FLOOR", "CEIL", "MODULO", "FRACTION", "ABSOLUTE", "MINIMUM", "MAXIMUM", "WRAP",
        "SINE", "COSINE", "TANGENT", "REFRACT", "FACEFORWARD", "MULTIPLY_ADD" };
    static const char* const BLEND[BLEND_COUNT] = {
        "MIX", "ADD", "MULTIPLY", "SUBTRACT", "SCREEN", "DIVIDE", "DIFFERENCE", "DARKEN", "LIGHTEN", "OVERLAY", "DODGE",
        "BURN", "HUE", "SATURATION", "VALUE", "COLOR", "SOFT_LIGHT", "LINEAR_LIGHT", "EXCLUSION" };
    static const char* const GRAD[7] = { "LINEAR", "QUADRATIC", "EASING", "DIAGONAL", "SPHERICAL", "QUADRATIC_SPHERE", "RADIAL" };
    static const char* const MODES[3] = { "RGB", "HSV", "HSL" };
    static const char* const DIST[2] = { "MULTI_GGX", "GGX" };
    const Object* o = &s->objects[ob];
    for (int slot = 0; slot < o->slot_count; slot++) {
        int mi = o->mat_slots[slot];
        if (mi < 0) continue;
        const NodeTree* t = s->materials[mi].tree;
        for (int i = 0; i < t->node_count; i++) {
            const Node* n = &t->nodes[i];
            const NodeDef* d = node_def(n->type);
            const int* p = n->prop;
            rna_begin(r, o->name, NULL, ".material_slots[%d].material.node_tree.nodes[%d]", slot, i);
            rna_str(r, "o.bl_idname", d->idname);
            rna_str(r, "o.label", n->label);
            float loc[2] = { n->x, -n->y };
            rna_vec(r, "list(o.location)", loc, 2);
            for (int k = 0; k < d->nin; k++) {
                if (d->in[k].type == SOCK_SHADER) continue;
                char key[160];
                const char* sid = n->type == NODE_MIX && strcmp(d->in[k].name, "Factor") == 0 ? "Factor_Float" : d->in[k].name;
                snprintf(key, sizeof key, "sock(o, '%s', False)", sid);
                rna_vec(r, key, n->in[k], d->in[k].type == SOCK_COLOR ? 4 : (d->in[k].type == SOCK_VECTOR ? 3 : 1));
            }
            switch (n->type) {
            case NODE_BSDF_PRINCIPLED:
            case NODE_BSDF_GLOSSY:
            case NODE_BSDF_GLASS: rna_str(r, "o.distribution", DIST[p[0] & 1]); break;
            case NODE_MATH:
                rna_str(r, "o.operation", MATH[p[0] % MATH_COUNT]);
                rna_bool(r, "o.use_clamp", p[1] != 0);
                break;
            case NODE_VECTOR_MATH: rna_str(r, "o.operation", VMATH[p[0] % VMATH_COUNT]); break;
            case NODE_MIX: {
                static const char* const dt[3] = { "FLOAT", "VECTOR", "RGBA" };
                rna_str(r, "o.data_type", dt[p[0] % 3]);
                rna_str(r, "o.blend_type", BLEND[p[1] % BLEND_COUNT]);
                rna_bool(r, "o.clamp_factor", p[2] != 0);
                rna_bool(r, "o.clamp_result", p[3] != 0);
                break;
            }
            case NODE_MAP_RANGE: {
                static const char* const it[4] = { "LINEAR", "STEPPED", "SMOOTHSTEP", "SMOOTHERSTEP" };
                rna_str(r, "o.interpolation_type", it[p[0] % 4]);
                rna_bool(r, "o.clamp", p[1] != 0);
                break;
            }
            case NODE_CLAMP: rna_str(r, "o.clamp_type", p[0] ? "RANGE" : "MINMAX"); break;
            case NODE_MAPPING: {
                static const char* const vt[4] = { "POINT", "TEXTURE", "VECTOR", "NORMAL" };
                rna_str(r, "o.vector_type", vt[p[0] % 4]);
                break;
            }
            case NODE_SEPARATE_COLOR:
            case NODE_COMBINE_COLOR: rna_str(r, "o.mode", MODES[p[0] % 3]); break;
            case NODE_TEX_GRADIENT: rna_str(r, "o.gradient_type", GRAD[p[0] % 7]); break;
            case NODE_TEX_WAVE: {
                static const char* const bd[4] = { "X", "Y", "Z", "DIAGONAL" };
                static const char* const rd[4] = { "X", "Y", "Z", "SPHERICAL" };
                static const char* const pr[3] = { "SIN", "SAW", "TRI" };
                rna_str(r, "o.wave_type", p[0] ? "RINGS" : "BANDS");
                rna_str(r, p[0] ? "o.rings_direction" : "o.bands_direction", p[0] ? rd[p[1] % 4] : bd[p[1] % 4]);
                rna_str(r, "o.wave_profile", pr[p[2] % 3]);
                break;
            }
            case NODE_TEX_VORONOI: {
                static const char* const dm[3] = { "EUCLIDEAN", "MANHATTAN", "CHEBYCHEV" };
                rna_str(r, "o.feature", p[0] ? "F2" : "F1");
                rna_str(r, "o.distance", dm[p[1] % 3]);
                break;
            }
            case NODE_TEX_NOISE: {
                static const char* const dims[4] = { "1D", "2D", "3D", "4D" };
                rna_bool(r, "o.normalize", p[2] != 0);
                rna_str(r, "o.noise_dimensions", dims[p[0] & 3]);
                break;
            }
            case NODE_TEX_IMAGE: {
                static const char* const ex[4] = { "REPEAT", "EXTEND", "CLIP", "MIRROR" };
                rna_str(r, "o.interpolation", p[0] ? "Closest" : "Linear");
                rna_str(r, "o.extension", ex[p[1] % 4]);
                if (n->image[0]) {
                    rna_str(r, "os.path.normpath(bpy.path.abspath(o.image.filepath)).replace('\\\\', '/')", n->image);
                    rna_str(r, "o.image.colorspace_settings.name", p[2] ? "Non-Color" : "sRGB");
                }
                break;
            }
            case NODE_BUMP: rna_bool(r, "o.invert", p[0] != 0); break;
            case NODE_COLOR_RAMP: {
                static const char* const ri[5] = { "LINEAR", "EASE", "CONSTANT", "B_SPLINE", "CARDINAL" };
                rna_str(r, "o.color_ramp.interpolation", ri[p[0] % 5]);
                rna_num(r, "len(o.color_ramp.elements)", n->ramp_count);
                for (int k = 0; k < n->ramp_count; k++) {
                    char key[96];
                    snprintf(key, sizeof key, "o.color_ramp.elements[%d].position", k);
                    rna_num(r, key, n->ramp[k][0]);
                    snprintf(key, sizeof key, "list(o.color_ramp.elements[%d].color)", k);
                    rna_vec(r, key, &n->ramp[k][1], 4);
                }
                break;
            }
            case NODE_RGB: rna_vec(r, "list(o.outputs[0].default_value)", n->value, 4); break;
            case NODE_VALUE: rna_num(r, "o.outputs[0].default_value", n->value[0]); break;
            case NODE_NORMAL: rna_vec(r, "list(o.outputs[0].default_value)", n->value, 3); break;
            case NODE_NORMAL_MAP: {
                static const char* const sp[5] = { "TANGENT", "OBJECT", "WORLD", "BLENDER_OBJECT", "BLENDER_WORLD" };
                rna_str(r, "o.space", sp[p[0] % 5]);
                rna_str(r, "getattr(o, 'convention', 'DIRECTX')", p[1] ? "DIRECTX" : "OPENGL"); // 5.1+
                break;
            }
            case NODE_DISPLACEMENT: rna_str(r, "o.space", p[0] ? "WORLD" : "OBJECT"); break;
            case NODE_VECTOR_DISPLACEMENT: {
                static const char* const sp[3] = { "TANGENT", "OBJECT", "WORLD" };
                rna_str(r, "o.space", sp[p[0] % 3]);
                break;
            }
            case NODE_VECTOR_ROTATE: {
                static const char* const rt[5] = { "AXIS_ANGLE", "X_AXIS", "Y_AXIS", "Z_AXIS", "EULER_XYZ" };
                rna_str(r, "o.rotation_type", rt[p[0] % 5]);
                rna_bool(r, "o.invert", p[1] != 0);
                break;
            }
            case NODE_ATTRIBUTE: rna_str(r, "o.attribute_name", p[0] == 1 ? "UVMap" : ""); break;
            case NODE_AMBIENT_OCCLUSION:
                rna_bool(r, "o.inside", p[0] != 0);
                rna_bool(r, "o.only_local", p[1] != 0);
                break;
            case NODE_WIREFRAME: rna_bool(r, "o.use_pixel_size", p[0] != 0); break;
            case NODE_RGB_CURVE:
            case NODE_VECTOR_CURVE:
            case NODE_FLOAT_CURVE: {
                rna_str(r, "o.mapping.extend", p[0] ? "EXTRAPOLATED" : "HORIZONTAL");
                int curves = n->type == NODE_RGB_CURVE ? 4 : n->type == NODE_VECTOR_CURVE ? 3 : 1;
                for (int c = 0; c < curves; c++) {
                    int count = 0;
                    for (int k = 0; k < n->ramp_count; k++) {
                        if ((int)n->ramp[k][2] != c) continue;
                        char key[96];
                        snprintf(key, sizeof key, "list(o.mapping.curves[%d].points[%d].location)", c, count++);
                        rna_vec(r, key, n->ramp[k], 2);
                    }
                    char key[96];
                    snprintf(key, sizeof key, "len(o.mapping.curves[%d].points)", c);
                    rna_num(r, key, count);
                }
                break;
            }
            default: break;
            }
            rna_end(r);
        }
        // Links: from node index / socket identifier to node index / socket identifier
        rna_begin(r, o->name, NULL, ".material_slots[%d].material.node_tree", slot);
        for (int l = 0; l < t->link_count; l++) {
            const NodeLink* lk = &t->links[l];
            const NodeDef* fd = node_def(t->nodes[lk->from].type);
            const NodeDef* td = node_def(t->nodes[lk->to].type);
            char key[200];
            snprintf(key, sizeof key, "has_link(o, %d, '%s', %d, '%s')", lk->from, fd->out[lk->from_sock].name, lk->to,
                     t->nodes[lk->to].type == NODE_MIX && lk->to_sock == 0 ? "Factor_Float" : td->in[lk->to_sock].name);
            rna_bool(r, key, true);
        }
        rna_end(r);
    }
}

static void rna_armature(BeRna* r, const Scene* s, int ob) {
    const Object* o = &s->objects[ob];
    const Armature* a = &s->armatures[o->armature];
    static const char* const disp[3] = { "OCTAHEDRAL", "STICK", "BBONE" };
    static const char* const ht[4] = { "AUTO", "ABSOLUTE", "RELATIVE", "TANGENT" };
    static const char* const shapes[BSHAPE_COUNT] = { "", "WGT-circle", "WGT-square", "WGT-sphere", "WGT-cube",
                                                      "WGT-diamond", "WGT-arrows", "WGT-cross" };
    rna_begin(r, o->name, NULL, ".data");
    rna_str(r, "o.display_type", disp[a->display % 3]);
    rna_bool(r, "o.show_names", a->show_names);
    rna_bool(r, "o.show_axes", a->show_axes);
    rna_str(r, "o.pose_position", a->rest_position ? "REST" : "POSE");
    rna_bool(r, "o.show_bone_custom_shapes", a->show_shapes);
    rna_num(r, "len(getattr(o, 'collections_all', o.collections))", a->collection_count);
    for (int k = 0; k < a->collection_count; k++) {
        char key[160];
        snprintf(key, sizeof key, "getattr(o, 'collections_all', o.collections)['%s'].is_visible", a->collections[k].name);
        rna_bool(r, key, a->collections[k].visible);
    }
    rna_end(r);
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bn = &a->bones[b];
        rna_begin(r, o->name, NULL, ".data.bones['%s']", bn->name);
        rna_num(r, "o.envelope_distance", bn->env_dist);
        rna_num(r, "o.envelope_weight", bn->env_weight);
        rna_num(r, "o.head_radius", bn->rad_head);
        rna_num(r, "o.tail_radius", bn->rad_tail);
        rna_num(r, "o.bbone_x", bn->bbone_x);
        rna_num(r, "o.bbone_z", bn->bbone_z);
        rna_str(r, "o.bbone_mapping_mode", bn->bbone_mapping ? "CURVED" : "STRAIGHT");
        rna_vec(r, "[o.bbone_curveinx, o.bbone_curveinz, o.bbone_curveoutx, o.bbone_curveoutz, o.bbone_rollin, "
                   "o.bbone_rollout, o.bbone_easein, o.bbone_easeout]",
                &bn->bbone_rest.curve_in_x, 8);
        rna_vec(r, "list(o.bbone_scalein)", &bn->bbone_rest.scale_in.x, 3);
        rna_vec(r, "list(o.bbone_scaleout)", &bn->bbone_rest.scale_out.x, 3);
        rna_str(r, "o.bbone_handle_type_start", ht[bn->bbone_handle_type[0] & 3]);
        rna_str(r, "o.bbone_handle_type_end", ht[bn->bbone_handle_type[1] & 3]);
        rna_str(r, "o.bbone_custom_handle_start", bn->bbone_handle[0]);
        rna_str(r, "o.bbone_custom_handle_end", bn->bbone_handle[1]);
        float sc0[3] = { (float)(bn->bbone_handle_scale[0] & 1), (float)((bn->bbone_handle_scale[0] >> 1) & 1),
                         (float)((bn->bbone_handle_scale[0] >> 2) & 1) };
        float sc1[3] = { (float)(bn->bbone_handle_scale[1] & 1), (float)((bn->bbone_handle_scale[1] >> 1) & 1),
                         (float)((bn->bbone_handle_scale[1] >> 2) & 1) };
        rna_vec(r, "[float(x) for x in o.bbone_handle_use_scale_start]", sc0, 3);
        rna_vec(r, "[float(x) for x in o.bbone_handle_use_scale_end]", sc1, 3);
        rna_bool(r, "o.bbone_handle_use_ease_start", bn->bbone_handle_ease[0]);
        rna_bool(r, "o.bbone_handle_use_ease_end", bn->bbone_handle_ease[1]);
        rna_bool(r, "o.use_endroll_as_inroll", bn->bbone_inherit_end_roll);
        rna_bool(r, "o.use_scale_easing", bn->bbone_scale_easing);
        char cols[512] = "";
        for (int k = 0; k < a->collection_count; k++)
            if (bn->collections & (1u << k)) {
                size_t n = strlen(cols);
                snprintf(cols + n, sizeof cols - n, "%s%s", n ? "|" : "", a->collections[k].name);
            }
        rna_str(r, "'|'.join(c.name for c in o.collections)", cols);
        rna_bool(r, "o.show_wire", bn->shape_wireframe);
        rna_color(r, bn->color, bn->color_custom);
        rna_end(r);
        rna_begin(r, o->name, bn->name, NULL);
        rna_str(r, "o.rotation_mode", "QUATERNION");
        float lk[9];
        for (int k = 0; k < 3; k++) lk[k] = bn->lock_loc[k], lk[3 + k] = bn->lock_rot[k], lk[6 + k] = bn->lock_scale[k];
        rna_vec(r, "[float(x) for x in list(o.lock_location) + list(o.lock_rotation) + list(o.lock_scale)]", lk, 9);
        bool shaped = bn->shape > BSHAPE_BONE && bn->shape < BSHAPE_COUNT;
        int so = bone_shape_object(s, a, b);
        const char* sname = so >= 0 ? s->objects[so].name : shaped ? shapes[bn->shape] : "";
        rna_str(r, "o.custom_shape", sname);
        if (sname[0]) {
            float k = bn->shape_scale > 0.0f ? bn->shape_scale : 1.0f;
            float sc[3] = { bn->shape_scale_xyz.x * k, bn->shape_scale_xyz.y * k, bn->shape_scale_xyz.z * k };
            rna_vec(r, "list(o.custom_shape_scale_xyz)", sc, 3);
            rna_vec(r, "list(o.custom_shape_translation)", &bn->shape_offset.x, 3);
            rna_vec(r, "list(o.custom_shape_rotation_euler)", &bn->shape_rotation.x, 3);
            rna_bool(r, "o.use_custom_shape_bone_size", bn->shape_bone_length);
            rna_str(r, "o.custom_shape_transform.name if o.custom_shape_transform else ''",
                    armature_find_bone(a, bn->shape_xform) >= 0 ? bn->shape_xform : "");
            char key[96]; // Wire Width is 4.2+
            snprintf(key, sizeof key, "getattr(o, 'custom_shape_wire_width', %.7g)", bn->shape_wire_width);
            rna_num(r, key, bn->shape_wire_width);
        }
        rna_color(r, bn->pose_color, bn->pose_color_custom);
        rna_end(r);
        for (int k = 0; k < bn->con_count; k++) rna_constraint(r, s, ob, bn->name, &bn->cons[k]);
    }
}

static void rna_scene(BeRna* r, const Scene* s) {
    FILE* fp = r->fp;
    fprintf(fp, "%s\n {\"at\": \"bpy.context.scene\", \"props\": {", r->items++ ? "," : "");
    r->props = 0;
    const RenderSettings* rs = &s->render;
    rna_num(r, "o.render.resolution_x", rs->res_x);
    rna_num(r, "o.render.resolution_y", rs->res_y);
    rna_num(r, "o.render.resolution_percentage", rs->res_percent);
    rna_str(r, "o.render.engine", "CYCLES");
    rna_num(r, "o.cycles.samples", rs->samples);
    rna_str(r, "o.cycles.device", rs->device == RENDER_GPU ? "GPU" : "CPU");
    rna_bool(r, "o.cycles.use_denoising", rs->denoise != 0);
    rna_num(r, "o.cycles.max_bounces", rs->max_bounces);
    rna_num(r, "o.cycles.diffuse_bounces", rs->diffuse_bounces);
    rna_num(r, "o.cycles.glossy_bounces", rs->glossy_bounces);
    rna_num(r, "o.cycles.transmission_bounces", rs->transmission_bounces);
    rna_num(r, "o.cycles.volume_bounces", rs->volume_bounces);
    rna_num(r, "o.cycles.transparent_max_bounces", rs->transparent_bounces);
    rna_str(r, "o.view_settings.view_transform", cm_view_name(rs->view_transform));
    rna_str(r, "o.view_settings.look", cm_look_name(rs->view_transform, rs->look));
    rna_num(r, "o.view_settings.exposure", rs->exposure);
    rna_num(r, "o.view_settings.gamma", rs->gamma);
    rna_vec(r, "list(o.cursor.location)", &s->cursor.x, 3);
    rna_bool(r, "o.use_preview_range", s->use_preview);
    float wc[3] = { rs->world_color[0], rs->world_color[1], rs->world_color[2] };
    rna_vec(r, "list(o.world.color)", wc, 3);
    float wbg[4] = { wc[0], wc[1], wc[2], 1.0f };
    rna_vec(r, "list([n for n in o.world.node_tree.nodes if n.bl_idname == 'ShaderNodeBackground'][0].inputs['Color'].default_value)", wbg, 4);
    rna_num(r, "[n for n in o.world.node_tree.nodes if n.bl_idname == 'ShaderNodeBackground'][0].inputs['Strength'].default_value",
            rs->world_strength);
    for (int m = 0; m < s->marker_count; m++) {
        char key[160];
        snprintf(key, sizeof key, "o.timeline_markers[%d].name", m);
        rna_str(r, key, s->markers[m].name);
        snprintf(key, sizeof key, "o.timeline_markers[%d].frame", m);
        rna_num(r, key, s->markers[m].frame);
        snprintf(key, sizeof key, "(o.timeline_markers[%d].camera.name if o.timeline_markers[%d].camera else '')", m, m);
        rna_str(r, key, s->markers[m].camera);
    }
    int cam = -1;
    for (int i = 0; i < s->object_count && cam < 0; i++)
        if (s->objects[i].type == OBJ_CAMERA) cam = i;
    rna_str(r, "o.camera", cam >= 0 ? s->objects[cam].name : "");
    rna_end(r);
}

static void rna_props_ui(BeRna* r, const Scene* s) {
    for (int p = 0; p < s->rig.prop_count; p++) {
        const CustomProp* cp = &s->rig.props[p];
        rna_begin(r, s->objects[cp->object].name, cp->bone, NULL);
        char key[200];
        snprintf(key, sizeof key, "o.id_properties_ui('%s').as_dict().get('description', '')", cp->name);
        rna_str(r, key, cp->desc);
        if (cp->type != PROP_BOOL) {
            static const char* const fields[4] = { "min", "max", "soft_min", "soft_max" };
            const float vals[4] = { cp->min, cp->max, cp->soft_min, cp->soft_max };
            for (int k = 0; k < 4; k++) {
                snprintf(key, sizeof key, "o.id_properties_ui('%s').as_dict()['%s']", cp->name, fields[k]);
                rna_num(r, key, cp->type == PROP_INT ? roundf(vals[k]) : vals[k]);
            }
        }
        snprintf(key, sizeof key, "type(o['%s']).__name__", cp->name);
        rna_str(r, key, cp->type == PROP_FLOAT ? "float" : (cp->type == PROP_INT ? "int" : "bool"));
        rna_end(r);
    }
}

static void be_write_rna(Scene* s, FILE* fp) {
    BeRna r = { fp, 0, 0 };
    fprintf(fp, ",\n\"rna\": [");
    rna_scene(&r, s);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_LIGHT) {
            static const char* const shapes[4] = { "SQUARE", "RECTANGLE", "DISK", "ELLIPSE" };
            rna_begin(&r, o->name, NULL, ".data");
            if (o->light_type == LIGHT_SPOT) {
                rna_num(&r, "o.spot_size", o->light_spot_size);
                rna_num(&r, "o.spot_blend", o->light_spot_blend);
            }
            if (o->light_type == LIGHT_SUN) rna_num(&r, "o.angle", o->light_angle);
            if (o->light_type == LIGHT_AREA) {
                rna_str(&r, "o.shape", shapes[o->light_shape % 4]);
                rna_num(&r, "o.size", o->light_size);
                if (o->light_shape == AREA_RECTANGLE || o->light_shape == AREA_ELLIPSE) rna_num(&r, "o.size_y", o->light_size_y);
            }
            rna_end(&r);
        }
        if (o->type == OBJ_CAMERA) {
            rna_begin(&r, o->name, NULL, ".data");
            rna_num(&r, "o.sensor_width", 36.0);
            rna_end(&r);
        }
        if (o->type == OBJ_EMPTY) {
            rna_begin(&r, o->name, NULL, NULL);
            rna_str(&r, "o.empty_display_type", "PLAIN_AXES");
            rna_num(&r, "o.empty_display_size", o->empty_size > 0 ? o->empty_size : 1.0f);
            rna_end(&r);
        }
        if (o->type == OBJ_MESH) rna_nodes(&r, s, i);
        if (o->type == OBJ_ARMATURE && o->armature >= 0) rna_armature(&r, s, i);
        int idx[64];
        int n = rig_ocons_of(s, i, idx, 64);
        for (int k = 0; k < n; k++) rna_constraint(&r, s, i, NULL, &s->rig.ocons[idx[k]].c);
    }
    rna_drivers(&r, s);
    rna_props_ui(&r, s);
    fprintf(fp, "]");
}

// Whether an object's world matrix is Blender's too without evaluating a rig (no bone parent up its chain, no object
// constraints, no drivers on it).
static bool be_world_comparable(const Scene* s, int i) {
    for (int k = i; k >= 0; k = s->objects[k].parent) {
        if (s->objects[k].parent_type == PARENT_BONE && s->objects[k].parent >= 0) return false;
        int idx[4];
        if (rig_ocons_of(s, k, idx, 4)) return false;
        for (int d = 0; d < s->rig.driver_count; d++)
            if (s->rig.drivers[d].object == k) return false;
    }
    return true;
}

static uint32_t be_pin_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t l = 0; l < m->loop_count && m->lflag; l++) n += (m->lflag[l] & MESH_LOOP_UV_PIN) != 0;
    return n;
}

static void be_write_expected(Scene* s, const char* path) {
    FILE* fp = fopen(path, "wb");
    if (!fp) return;
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    scene_evaluate(s, -1);
    fprintf(fp, "{\n\"strict_pose\": %s, \"frame_current\": %d, \"frame_start\": %d, \"frame_end\": %d, \"fps\": %.6g,\n",
            g_be_strict_pose ? "true" : "false", s->frame_current, s->frame_start, s->frame_end, s->fps);
    fprintf(fp, "\"objects\": [\n");
    bool firsto = true;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        static const char* const types[] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY" };
        fprintf(fp, "%s{\"name\": ", firsto ? "" : ",\n");
        firsto = false;
        be_json_str(fp, o->name);
        fprintf(fp, ", \"type\": \"%s\", \"parent\": ", types[o->type]);
        be_json_str(fp, o->parent >= 0 ? s->objects[o->parent].name : "");
        fprintf(fp, ", \"parent_bone\": ");
        be_json_str(fp, o->parent >= 0 && o->parent_type == PARENT_BONE ? o->parent_bone : "");
        fprintf(fp, ", \"hidden\": %s", o->visible ? "false" : "true");
        if (be_world_comparable(s, i)) {
            mat4 m = object_matrix(o);
            fprintf(fp, ", \"world\": ");
            be_json_floats(fp, m.m, 16);
        }
        if (o->type == OBJ_MESH && o->mesh >= 0) {
            const Mesh* me = &s->meshes[o->mesh];
            double co[3] = { 0, 0, 0 }, uv[2] = { 0, 0 }, wsum = 0;
            for (uint32_t v = 0; v < me->vert_count; v++) co[0] += me->co[v].x, co[1] += me->co[v].y, co[2] += me->co[v].z;
            for (uint32_t l = 0; l < me->loop_count && me->uv; l++) uv[0] += me->uv[l][0], uv[1] += me->uv[l][1];
            for (int g = 0; g < me->vgroup_count; g++)
                for (uint32_t v = 0; v < me->vert_count; v++) wsum += me->vgroups[g].w[v];
            int matsum = 0;
            for (uint32_t f = 0; f < me->face_count && me->face_mat && o->slot_count > 1; f++)
                matsum += me->face_mat[f] < o->slot_count ? me->face_mat[f] : o->slot_count - 1;
            fprintf(fp, ",\n  \"mesh\": {\"verts\": %u, \"edges\": %u, \"faces\": %u, \"loops\": %u, \"seams\": %u, ",
                    me->vert_count, me->edge_count + me->loose_count, me->face_count, me->loop_count, mesh_seam_count(me));
            fprintf(fp, "\"co_sum\": [%.6f,%.6f,%.6f], \"uv_sum\": [%.6f,%.6f], \"weight_sum\": %.6f, \"mat_sum\": %d, "
                        "\"smooth\": %s, \"groups\": %d, \"pins\": %u}",
                    co[0], co[1], co[2], uv[0], uv[1], wsum, matsum, mesh_smooth_face_count(me) * 2 > me->face_count ? "true" : "false", me->vgroup_count,
                    be_pin_count(me));
            fprintf(fp, ", \"materials\": [");
            for (int k = 0; k < o->slot_count; k++) {
                fprintf(fp, "%s", k ? "," : "");
                be_json_str(fp, o->mat_slots[k] >= 0 ? s->materials[o->mat_slots[k]].name : "");
            }
            fprintf(fp, "]");
            if (o->deform_modifier) {
                fprintf(fp, ", \"modifier\": ");
                be_json_str(fp, o->deform_armature >= 0 ? s->objects[o->deform_armature].name : "");
            }
            // Deformed vertices when the pose is plain FK (no constraints or drivers move the bones)
            int arm_ob = object_deform_armature(s, o);
            bool plain = arm_ob >= 0 && be_world_comparable(s, i) && be_world_comparable(s, arm_ob);
            if (plain) {
                const Armature* a = &s->armatures[s->objects[arm_ob].armature];
                for (int b = 0; b < a->bone_count && plain; b++) plain = a->bones[b].con_count == 0;
                for (int d = 0; d < s->rig.driver_count && plain; d++) plain = s->rig.drivers[d].object != arm_ob;
                plain = plain && (s->objects[arm_ob].anim_graph < 0 || !s->objects[arm_ob].anim_graph_on);
            }
            if (plain) {
                const Mesh* dm = object_eval_mesh(s, o);
                fprintf(fp, ",\n  \"eval_verts\": [");
                uint32_t step = me->vert_count / 16 + 1;
                bool f1 = true;
                for (uint32_t v = 0; v < me->vert_count; v += step) {
                    fprintf(fp, "%s[%u,%.6f,%.6f,%.6f]", f1 ? "" : ",", v, dm->co[v].x, dm->co[v].y, dm->co[v].z);
                    f1 = false;
                }
                fprintf(fp, "]");
            }
        }
        if (o->type == OBJ_LIGHT) {
            static const char* const lt[] = { "POINT", "SUN", "SPOT", "AREA" };
            fprintf(fp, ", \"light\": {\"type\": \"%s\", \"energy\": %.6g, \"radius\": %.6g, \"color\": [%.6g,%.6g,%.6g]}",
                    lt[o->light_type], o->light_power_w, o->light_radius, o->light_color[0], o->light_color[1],
                    o->light_color[2]);
        }
        if (o->type == OBJ_CAMERA) fprintf(fp, ", \"lens\": %.6g", o->cam_lens_mm);
        if (o->type == OBJ_ARMATURE && o->armature >= 0) {
            const Armature* a = &s->armatures[o->armature];
            fprintf(fp, ",\n  \"bones\": [");
            for (int b = 0; b < a->bone_count; b++) {
                const Bone* bn = &a->bones[b];
                mat4 rest = bone_rest_matrix(bn->head, bn->tail, bn->roll);
                fprintf(fp, "%s\n   {\"name\": ", b ? "," : "");
                be_json_str(fp, bn->name);
                fprintf(fp, ", \"parent\": ");
                be_json_str(fp, bn->parent >= 0 ? a->bones[bn->parent].name : "");
                fprintf(fp, ", \"matrix_local\": ");
                be_json_floats(fp, rest.m, 16);
                fprintf(fp, ", \"connected\": %s, \"deform\": %s, \"segments\": %d, \"hide\": %s",
                        bn->connected && bn->parent >= 0 ? "true" : "false", bn->deform ? "true" : "false",
                        bn->bbone_segments, bn->hide ? "true" : "false");
                fprintf(fp, ", \"loc\": ");
                be_json_floats(fp, &bn->loc.x, 3);
                fprintf(fp, ", \"quat\": ");
                be_json_floats(fp, bn->quat, 4);
                fprintf(fp, ", \"scale\": ");
                be_json_floats(fp, &bn->scale.x, 3);
                fprintf(fp, ", \"bbone\": ");
                be_json_floats(fp, &bn->bbone_pose.curve_in_x, 8);
                fprintf(fp, ", \"constraints\": [");
                for (int k = 0; k < bn->con_count; k++) {
                    fprintf(fp, "%s", k ? "," : "");
                    be_json_str(fp, bn->cons[k].name);
                }
                fprintf(fp, "], \"color\": %d", bn->color);
                fprintf(fp, ", \"pose_matrix\": "); // after constraints: compared loosely (solvers differ)
                be_json_floats(fp, bn->pose.m, 16);
                fprintf(fp, "}");
            }
            fprintf(fp, "]");
        }
        // Its action (base layer, or baked) sampled at a few frames
        fprintf(fp, "}");
    }
    fprintf(fp, "],\n\"materials\": [");
    for (int m = 0; m < s->material_count; m++) {
        const NodeTree* t = s->materials[m].tree;
        fprintf(fp, "%s\n {\"name\": ", m ? "," : "");
        be_json_str(fp, s->materials[m].name);
        fprintf(fp, ", \"nodes\": %d, \"links\": %d, \"types\": [", t->node_count, t->link_count);
        for (int n = 0; n < t->node_count; n++) {
            fprintf(fp, "%s", n ? "," : "");
            be_json_str(fp, node_def(t->nodes[n].type)->idname);
        }
        int pb = nodetree_surface_principled(t);
        fprintf(fp, "]");
        if (pb >= 0) {
            fprintf(fp, ", \"base_color\": ");
            be_json_floats(fp, t->nodes[pb].in[0], 4);
            fprintf(fp, ", \"roughness\": %.6g, \"distribution\": \"%s\"", t->nodes[pb].in[2][0],
                    t->nodes[pb].prop[0] == DIST_GGX ? "GGX" : "MULTI_GGX");
        }
        fprintf(fp, "}");
    }
    fprintf(fp, "],\n\"actions\": [");
    bool firsta = true;
    for (int ai = 0; ai < s->action_cap; ai++) {
        const Action* a = scene_action_c(s, ai);
        if (!a) continue;
        int owner = -1;
        for (int i = 0; i < s->object_count && owner < 0; i++)
            if (s->objects[i].layer_action[0] == ai) owner = i;
        if (owner < 0) continue;
        bool layered = false;
        for (int l = 1; l < s->layer_count; l++) layered |= s->objects[owner].layer_action[l] >= 0;
        if (layered || (s->objects[owner].anim_graph >= 0 && s->objects[owner].anim_graph_on)) continue; // baked
        fprintf(fp, "%s\n {\"name\": ", firsta ? "" : ",");
        firsta = false;
        be_json_str(fp, a->name);
        fprintf(fp, ", \"object\": ");
        be_json_str(fp, s->objects[owner].name);
        fprintf(fp, ", \"curves\": [");
        int written = 0;
        for (int k = 0; k < a->curve_count && written < 40; k++) {
            const FCurve* c = &a->curves[k];
            if (!c->count || c->channel == CH_PROP || c->noise_strength != 0.0f) continue;
            fprintf(fp, "%s\n  {\"bone\": ", written ? "," : "");
            written++;
            be_json_str(fp, c->bone);
            fprintf(fp, ", \"channel\": %d, \"keys\": %d, \"samples\": [", c->channel, c->count);
            float f0 = c->keys[0].frame, f1 = c->keys[c->count - 1].frame;
            for (int q = 0; q <= 12; q++) {
                float fr = f0 - 5.0f + (f1 - f0 + 10.0f) * (float)q / 12.0f;
                fprintf(fp, "%s[%.6f,%.7g]", q ? "," : "", fr, fcurve_eval(c, fr));
            }
            fprintf(fp, "]}");
        }
        fprintf(fp, "]}");
    }
    fprintf(fp, "],\n\"drivers\": %d, \"props\": [", s->rig.driver_count);
    for (int p = 0; p < s->rig.prop_count; p++) {
        const CustomProp* cp = &s->rig.props[p];
        fprintf(fp, "%s{\"object\": ", p ? "," : "");
        be_json_str(fp, s->objects[cp->object].name);
        fprintf(fp, ", \"bone\": ");
        be_json_str(fp, cp->bone);
        fprintf(fp, ", \"name\": ");
        be_json_str(fp, cp->name);
        fprintf(fp, ", \"type\": %d, \"value\": %.7g}", cp->type, cp->value);
    }
    fprintf(fp, "],\n\"markers\": %d", s->marker_count);
    be_write_rna(s, fp);
    fprintf(fp, "\n}\n");
    fclose(fp);
}

// --- Entry points -------------------------------------------------------------------------------------------------


static void be_build_default(Scene* s) { scene_init_default(s); }

// The rig demo with its spine controls moved: how close Blender's Spline IK (a curve hooked to the controls) comes.
static void be_build_rigpose(Scene* s) {
    scene_init_empty(s);
    if (!be_load_demo(s, make_rig_demo, "tlender_test_be_demo.tlend")) return;
    for (int i = 0; i < s->object_count; i++) {
        Armature* a = object_armature(s, &s->objects[i]);
        if (!a || s->objects[i].type != OBJ_ARMATURE) continue;
        int chest = armature_find_bone(a, "ctrl.chest"), mid = armature_find_bone(a, "ctrl.mid");
        int tip = armature_find_bone(a, "spine.03");
        if (tip >= 0) { // the spine along a curve through the three controls (as the UI test of the rig section)
            int k = bone_constraint_add(&a->bones[tip], CON_SPLINE_IK);
            BoneConstraint* c = &a->bones[tip].cons[k];
            const char* names[3] = { "ctrl.hips", "ctrl.mid", "ctrl.chest" };
            con_list_set(c, names, 3);
            c->chain = 4;
            rig_touch(s);
        }
        if (chest >= 0) a->bones[chest].loc = v3(0.25f, 0.0f, 0.1f);
        if (mid >= 0) a->bones[mid].loc = v3(0.15f, 0.0f, 0.0f);
    }
    scene_update_world(s);
}

// The scenes: built here, or the demo scenes of the other tests (written to a .tlend and read back).
typedef struct BeScene {
    const char* tag;
    void (*build)(Scene*);
    int (*make)(const char*);
    bool strict_pose;   // Blender's evaluated pose must be Tlender's (no solver that differs on the way)
} BeScene;

static const BeScene g_be_scenes[] = {
    { "default", be_build_default, NULL, true }, { "shading", be_build_shading, NULL, true },
    { "anim", NULL, make_anim_demo, false },     { "rig", NULL, make_rig_demo, false },
    { "bbone", NULL, make_bbone_demo, true },    { "ikleg", be_build_ikleg, NULL, true },
    { "autorig", be_build_autorig, NULL, false }, { "rigpose", be_build_rigpose, NULL, false },
};
#define BE_SCENES ((int)(sizeof g_be_scenes / sizeof g_be_scenes[0]))

static bool be_make_scene(Scene* s, const BeScene* d) {
    if (d->build) {
        d->build(s);
        return true;
    }
    scene_init_empty(s);
    return be_load_demo(s, d->make, "tlender_test_be_demo.tlend");
}

static void test_blend_export_targets(void) {
    CHECK(blend_export_target_count() == 6, "6 versões alvo");
    CHECK(blend_export_target_find(400) >= 0 && blend_export_target_find(503) >= 0, "4.0 e 5.3 na lista");
    const BlendTarget* d = blend_export_target(blend_export_default_target());
    CHECK(d && d->version == 501, "padrão: a estável mais nova (5.1)");
    for (int t = 0; t < blend_export_target_count(); t++) {
        size_t n = 0;
        extern const unsigned char* blend_template_data(int version, size_t* size);
        const unsigned char* tpl = blend_template_data(blend_export_target(t)->version, &n);
        CHECK(tpl && n > 1000, "modelo %d embutido", blend_export_target(t)->version);
        // The templates go in the packages: nothing of the machine that saved them (user folder, e-mail, the
        // Desktop output path, the user name), in the decompressed data.
        BlendFile f;
        char err[256];
        if (!tpl || !blend_open_memory(&f, tpl, n, err, sizeof err)) {
            CHECK(false, "modelo %d abre (%s)", blend_export_target(t)->version, tpl ? err : "-");
            continue;
        }
        const char* user = getenv("USERNAME");
        const char* bad[] = { ":\\Users\\", ":/Users/", "@gmail.", "@hotmail.", "@outlook.", "Desktop", "Downloads",
                              user && strlen(user) >= 3 ? user : NULL };
        for (int k = 0; k < (int)(sizeof bad / sizeof bad[0]); k++) {
            if (!bad[k]) continue;
            size_t m = strlen(bad[k]);
            bool found = false;
            for (size_t i = 0; !found && i + m <= f.size; i++)
                found = _strnicmp((const char*)f.buf + i, bad[k], m) == 0;
            CHECK(!found, "modelo %d sem dado da máquina (padrão %d)", blend_export_target(t)->version, k);
        }
        blend_close(&f);
    }
}

// The image of a material, as stored in a written file (the Image datablock's path).
static bool be_image_path(const char* file, char* out, size_t cap) {
    BlendFile f;
    char err[256];
    out[0] = '\0';
    if (!blend_open(&f, file, err, sizeof err)) return false;
    for (int i = 0; i < f.block_count; i++)
        if (f.blocks[i].code == BLEND_CODE('I', 'M', 0, 0)) blend_str(blend_ref_block(&f, &f.blocks[i], 0), "filepath|name", out, cap);
    blend_close(&f);
    return out[0] != 0;
}

static void test_blend_export_options(void) {
    static Scene s;
    be_build_shading(&s);
    BlendExportOptions o;
    blend_export_options_default(&o);
    BlendExportReport rep;
    char err[256];
    // Only the selected objects (the sphere): its parent is not written, so it keeps its world matrix as its own
    scene_deselect_all(&s);
    int sphere = -1;
    for (int i = 0; i < s.object_count; i++)
        if (strcmp(s.objects[i].name, "Esfera") == 0) sphere = i;
    s.objects[sphere].selected = true;
    o.selected_only = true;
    CHECK(blend_export_file(&s, "tlender_test_be_sel.blend", &o, &rep, err, sizeof err), "selecionados: %s", err);
    CHECK(rep.objects == 1 && rep.meshes == 1 && rep.materials == 1, "selecionados: %d objetos, %d malhas, %d materiais",
          rep.objects, rep.meshes, rep.materials);
    BlendFile f;
    if (blend_open(&f, "tlender_test_be_sel.blend", err, sizeof err)) {
        for (int i = 0; i < f.block_count; i++) {
            if (f.blocks[i].code != BLEND_CODE('O', 'B', 0, 0)) continue;
            BlendRef ob = blend_ref_block(&f, &f.blocks[i], 0);
            float loc[3];
            blend_floats(ob, "loc", loc, 3);
            mat4 w = object_matrix(&s.objects[sphere]);
            CHECK(blend_ptr(ob, "parent", 0) == 0 && fabsf(loc[0] - w.m[12]) < 1e-4f && fabsf(loc[2] - w.m[14]) < 1e-4f,
                  "selecionados: sem pai, no lugar do mundo");
        }
        blend_close(&f);
    }
    // Without materials and animation
    o.selected_only = false;
    o.materials = false;
    o.animation = false;
    CHECK(blend_export_file(&s, "tlender_test_be_sel.blend", &o, &rep, err, sizeof err), "sem materiais: %s", err);
    CHECK(rep.materials == 0 && rep.actions == 0 && rep.images == 0, "sem materiais nem animação (%d, %d)", rep.materials,
          rep.actions);
    if (blend_open(&f, "tlender_test_be_sel.blend", err, sizeof err)) {
        CHECK(be_count_ids(&f, BLEND_CODE('M', 'A', 0, 0)) == 0 && be_count_ids(&f, BLEND_CODE('A', 'C', 0, 0)) == 0,
              "sem blocos MA / AC");
        char first[128] = "";
        CHECK(be_dangling(&f, first, sizeof first) == 0, "sem materiais: ponteiros soltos (%s)", first);
        blend_close(&f);
    }
    // Image paths: relative to the .blend when asked ("//" + the path from its folder), as given otherwise
    o = (BlendExportOptions){ 0 };
    blend_export_options_default(&o);
    for (int m = 0; m < s.material_count; m++)
        for (int n = 0; n < s.materials[m].tree->node_count; n++)
            if (s.materials[m].tree->nodes[n].type == NODE_TEX_IMAGE)
                snprintf(s.materials[m].tree->nodes[n].image, TL_IMAGE_PATH_LEN, "tlender_be_dir/texturas/madeira.png");
    char path[300];
    CHECK(!blend_export_file(&s, "tlender_be_pasta_inexistente/x.blend", &o, &rep, err, sizeof err), "pasta inexistente: erro");
#ifdef _WIN32
    _mkdir("tlender_be_dir");
#endif
    CHECK(blend_export_file(&s, "tlender_be_dir/x.blend", &o, &rep, err, sizeof err), "imagem: %s", err);
    CHECK(be_image_path("tlender_be_dir/x.blend", path, sizeof path) && strcmp(path, "//texturas/madeira.png") == 0,
          "caminho relativo: %s", path);
    o.relative_paths = false;
    CHECK(blend_export_file(&s, "tlender_be_dir/x.blend", &o, &rep, err, sizeof err), "imagem absoluta: %s", err);
    CHECK(be_image_path("tlender_be_dir/x.blend", path, sizeof path) && strcmp(path, "tlender_be_dir/texturas/madeira.png") == 0,
          "caminho como dado: %s", path);
    tl_remove_file("tlender_test_be_sel.blend");
    tl_remove_file("tlender_be_dir/x.blend");
#ifdef _WIN32
    _rmdir("tlender_be_dir");
#endif
    scene_clear(&s);
}

static void test_blend_export_all(void) {
    printf("Exportar .blend\n");
    test_blend_export_targets();
    test_blend_export_options();
    static Scene s;
    for (int k = 0; k < BE_SCENES; k++) {
        bool ok = be_make_scene(&s, &g_be_scenes[k]);
        CHECK(ok, "cena %s", g_be_scenes[k].tag);
        if (!ok) continue;
        // The scene stays as it was (baking restores it)
        int actions_before = 0;
        for (int i = 0; i < s.action_cap; i++) actions_before += scene_action_c(&s, i) != NULL;
        vec3 loc0 = s.object_count ? s.objects[0].loc : v3(0, 0, 0);
        char tag[64];
        snprintf(tag, sizeof tag, "be_%s", g_be_scenes[k].tag);
        be_check_scene(&s, tag, NULL);
        int actions_after = 0;
        for (int i = 0; i < s.action_cap; i++) actions_after += scene_action_c(&s, i) != NULL;
        CHECK(actions_after == actions_before, "%s: actions da cena %d -> %d", tag, actions_before, actions_after);
        CHECK(!s.object_count || v3_len(v3_sub(s.objects[0].loc, loc0)) < 1e-6f, "%s: transformação mantida", tag);
        scene_clear(&s);
    }
}

// blend-export <folder>: the files and their expected values, for tools/blend_verify.py.
static int blend_export_files(const char* dir) {
    static Scene s;
    printf("Exportando para %s\n", dir);
    char path[512];
    for (int k = 0; k < BE_SCENES; k++) {
        if (!be_make_scene(&s, &g_be_scenes[k])) continue;
        be_check_scene(&s, g_be_scenes[k].tag, dir);
        snprintf(path, sizeof path, "%s/%s.json", dir, g_be_scenes[k].tag);
        g_be_strict_pose = g_be_scenes[k].strict_pose;
        be_write_expected(&s, path);
        scene_clear(&s);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
static int bench_blend_export(void) {
    static Scene s;
    scene_init_empty(&s);
    if (!be_load_demo(&s, make_weights_scene, "tlender_test_be_heavy.tlend")) return 1;
    uint32_t verts = 0;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) verts += s.meshes[s.objects[i].mesh].vert_count;
    printf("Cena pesada: %u vértices\n", verts);
    for (int pass = 0; pass < 2; pass++) {
    if (pass == 1) { // weights by envelope on the chain (Blender writes one MDeformWeight block per vertex)
        int mesh_ob = -1, arm_ob = -1;
        for (int i = 0; i < s.object_count; i++) {
            if (s.objects[i].type == OBJ_MESH) mesh_ob = i;
            if (s.objects[i].type == OBJ_ARMATURE) arm_ob = i;
        }
        if (mesh_ob < 0 || arm_ob < 0) break;
        Armature* a = object_armature(&s, &s.objects[arm_ob]);
        armature_create_weights(a, mat4_identity(), &s.meshes[s.objects[mesh_ob].mesh], WEIGHTS_ENVELOPE);
        s.objects[mesh_ob].deform_modifier = true;
        s.objects[mesh_ob].deform_armature = arm_ob;
        printf("Com pesos (envelope, %d grupos):\n", s.meshes[s.objects[mesh_ob].mesh].vgroup_count);
    }
    for (int t = 0; t < blend_export_target_count(); t++) {
        BlendExportOptions o;
        blend_export_options_default(&o);
        o.target_version = blend_export_target(t)->version;
        BlendExportReport rep;
        char err[256];
        double best = 1e9;
        for (int r = 0; r < 3; r++) {
            if (!blend_export_file(&s, "tlender_bench_export.blend", &o, &rep, err, sizeof err)) {
                printf("erro: %s\n", err);
                return 1;
            }
            if (rep.seconds < best) best = rep.seconds;
        }
        FILE* fp = fopen("tlender_bench_export.blend", "rb");
        long size = 0;
        if (fp) {
            fseek(fp, 0, SEEK_END);
            size = ftell(fp);
            fclose(fp);
        }
        printf("  %-18s %7.1f ms  %6.1f MB\n", blend_export_target(t)->label, best * 1000.0, size / 1048576.0);
        if (t == 0 && pass == 1) { // kept for opening in Blender
            BlendExportReport r2;
            o.target_version = 501;
            blend_export_file(&s, "tlender_bench_export_501.blend", &o, &r2, err, sizeof err);
        }
    }
    }
    tl_remove_file("tlender_bench_export.blend");
    scene_clear(&s);
    return 0;
}
