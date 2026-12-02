// Pipeline (pipeline.h): .tlend files linked by department. A model file, a rig file that links it (weights, the
// Armature modifier, a custom property), an animation file that links the rig (pose, transform, property value), a
// texturing file (UVs, materials) and a lighting file that links the animation and puts the texturing on top as a layer.
// The model changes (a little, a lot, another topology) and the files open again: the overrides stay, the department's
// data follows the new mesh, a large change is a conflict. Also: stubs (the animation file without the meshes),
// in-session reload, revert, permissions, the light proxy, file watching, relative paths, a missing library, cycles,
// make local. Included by test_core.c (`tlender_tests pipeline`).
#include "pipeline.h"
#include "platform_files.h"

static char g_pd[512]; // the test's folder

static void pp(char* out, size_t cap, const char* name) { snprintf(out, cap, "%s\\%s", g_pd, name); }

static int find_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static Mesh* obj_mesh_of(Scene* s, const char* name) {
    int i = find_obj(s, name);
    return i >= 0 && s->objects[i].mesh >= 0 ? &s->meshes[s->objects[i].mesh] : NULL;
}

static uint64_t file_size_of(const char* path) {
    uint64_t sz = 0;
    int64_t mt = 0;
    bool dir;
    tl_file_stat(path, &sz, &mt, &dir);
    return sz;
}

// The model: a sphere "Body" (segments x rings) with its UVs and material Skin, a cube "Prop". jitter moves the
// vertices a little (a modeler's small change).
static void pt_model(const char* path, int seg, int rings, float jitter, bool cube_body) {
    Scene s;
    scene_init_empty(&s);
    int b = cube_body ? scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1)) : scene_add_uv_sphere(&s, seg, rings, 1.0f, v3(0, 0, 1));
    scene_rename_object(&s, b, "Body");
    int skin = scene_add_material(&s, "Skin");
    object_set_material(&s.objects[b], skin);
    Mesh* m = &s.meshes[s.objects[b].mesh];
    for (uint32_t v = 0; v < m->vert_count && jitter > 0; v++)
        m->co[v] = v3_add(m->co[v], v3(jitter * sinf((float)v * 1.3f), jitter * cosf((float)v * 0.7f), 0.0f));
    mesh_rebuild(m);
    int c = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0.5f));
    scene_rename_object(&s, c, "Prop");
    pipeline_set_department(&s, PIPE_ROLE_MODEL);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "modelo gravado (%s)", err);
    scene_clear(&s);
}

static PipeEnv pt_env(const char* scene_path) {
    PipeEnv e = { .scene_path = scene_path };
    return e;
}

static bool pt_save(Scene* s, const char* path) {
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(s, &v, path, err, sizeof err);
    if (!ok) printf("  salvar %s: %s\n", path, err);
    return ok;
}

static bool pt_load(Scene* s, const char* path) {
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_load_file(s, &v, path, err, sizeof err);
    if (!ok) printf("  abrir %s: %s\n", path, err);
    return ok;
}

// Weight of the group at the vertex nearest to p
static float weight_near(const Mesh* m, int g, vec3 p) {
    float best = 1e30f, w = -1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float d = v3_len(v3_sub(m->co[v], p));
        if (d < best) {
            best = d;
            w = m->vgroups[g].w[v];
        }
    }
    return w;
}

// The rig: links the model, an armature "Rig" with two bones, Body parented to it with an Armature modifier and
// weights by height (Lower: below z = 1, Upper above), a custom property IK_FK on the rig.
static void pt_rig(const char* path, const char* model) {
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_RIG);
    PipeEnv e = pt_env(path);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_RIG, PIPE_ROLE_MODEL);
    char err[256] = "";
    int lib = pipeline_link(&s, &e, model, &o, err, sizeof err);
    CHECK(lib == 0, "rig: o modelo ligado (%s)", err);
    int ri = scene_add_armature(&s, v3(0, 0, 0));
    scene_rename_object(&s, ri, "Rig");
    Armature* a = object_armature(&s, &s.objects[ri]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Lower");
    a->bones[0].head = v3(0, 0, 0);
    a->bones[0].tail = v3(0, 0, 1);
    int up = armature_add_bone(a, "Upper", v3(0, 0, 1), v3(0, 0, 2));
    a->bones[up].parent = 0;
    a->bones[up].connected = true;
    armature_update(a);
    int bi = find_obj(&s, "Body");
    Mesh* m = obj_mesh_of(&s, "Body");
    CHECK(bi >= 0 && m && m->vert_count > 0, "rig: Body veio do modelo");
    if (!m) return;
    int gl = mesh_vgroup_add(m, "Lower"), gu = mesh_vgroup_add(m, "Upper");
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float t = fminf(fmaxf((m->co[v].z + 1.0f) * 0.5f, 0.0f), 1.0f); // mesh space: 0 at the bottom, 1 at the top
        m->vgroups[gl].w[v] = 1.0f - t;
        m->vgroups[gu].w[v] = t;
    }
    mesh_weights_changed(m);
    scene_set_parent(&s, bi, ri, PARENT_OBJECT, NULL, 0);
    mods_add(&s, bi, MOD_ARMATURE);
    s.objects[bi].deform_armature = ri;
    s.objects[bi].deform_modifier = true;
    mods_sync(&s);
    int pr = rig_prop_add(&s, ri, "", "IK_FK", 0);
    if (pr >= 0) s.rig.props[pr].value = 0.0f;
    uint32_t ov = pipeline_object_changes(&s, bi) & pipeline_allowed(&s);
    CHECK(ov & PIPE_BIT(PIPE_CAT_WEIGHTS), "rig: os pesos são uma sobrescrita do rig (0x%x)", ov);
    CHECK(pt_save(&s, path), "rig gravado");
    scene_clear(&s);
}

static void test_pipeline_chain(void) {
    printf("pipeline: modelo > rig > animação, gravar e abrir\n");
    char model[600], rig[600], anim[600];
    pp(model, sizeof model, "model.tlend");
    pp(rig, sizeof rig, "rig.tlend");
    pp(anim, sizeof anim, "anim.tlend");
    pt_model(model, 96, 48, 0.0f, false);
    pt_rig(rig, model);
    // the rig file opens with the model's mesh and its own weights
    Scene s;
    CHECK(pt_load(&s, rig), "rig aberto");
    Mesh* m = obj_mesh_of(&s, "Body");
    CHECK(m && m->vgroup_count == 2 && m->vert_count > 4000, "rig: Body com os pesos do rig (%d grupos)", m ? m->vgroup_count : -1);
    CHECK(s.pipe && s.pipe->lib_count == 1 && s.pipe->libs[0].status == PIPE_STATUS_OK, "rig: o link atualizado");
    int bi = find_obj(&s, "Body");
    CHECK(bi >= 0 && s.objects[bi].parent == find_obj(&s, "Rig") && s.objects[bi].deform_armature == find_obj(&s, "Rig"),
          "rig: parentesco e modificador Armature mantidos");
    CHECK(m && fabsf(weight_near(m, 1, v3(0, 0, 1)) - 1.0f) < 1e-4f, "rig: peso do Upper no topo = 1");
    scene_clear(&s);

    // The animation file: links the rig, poses Upper, moves the rig, sets the property
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    PipeEnv e = pt_env(anim);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    o.proxy = false;
    char err[256] = "";
    CHECK(pipeline_link(&s, &e, rig, &o, err, sizeof err) == 0, "animação: rig ligado (%s)", err);
    int ri = find_obj(&s, "Rig");
    m = obj_mesh_of(&s, "Body");
    CHECK(ri >= 0 && m && m->vgroup_count == 2, "animação: o rig e a malha com os pesos (aninhado: rig > modelo)");
    if (ri < 0) return;
    CHECK(s.pipe->libs[0].dep_count == 2, "animação: o link vigia o rig e o modelo (%d arquivos)", s.pipe->libs[0].dep_count);
    Armature* a = object_armature(&s, &s.objects[ri]);
    a->bones[1].quat[0] = 0.7071068f;
    a->bones[1].quat[1] = 0.7071068f;
    s.objects[ri].loc = v3(0.5f, 0, 0);
    for (int i = 0; i < s.rig.prop_count; i++)
        if (strcmp(s.rig.props[i].name, "IK_FK") == 0) s.rig.props[i].value = 1.0f;
    // a UV change is not the animator's: it goes back on reload
    Mesh* bm = obj_mesh_of(&s, "Body");
    float uv0 = bm->uv[0][0];
    bm->uv[0][0] = uv0 + 0.25f;
    uint32_t ov = pipeline_object_changes(&s, ri) & pipeline_allowed(&s);
    CHECK((ov & PIPE_BIT(PIPE_CAT_POSE)) && (ov & PIPE_BIT(PIPE_CAT_TRANSFORM)) && (ov & PIPE_BIT(PIPE_CAT_PROPS)),
          "animação: pose, transformação e propriedade sobrescritas (0x%x)", ov);
    CHECK(pt_save(&s, anim), "animação gravada");
    scene_clear(&s);
    uint64_t sa = file_size_of(anim), sr = file_size_of(rig), sm = file_size_of(model);
    CHECK(sa * 4 < sm, "animação: a malha não vai no arquivo (%llu bytes; modelo %llu, rig %llu)", (unsigned long long)sa,
          (unsigned long long)sm, (unsigned long long)sr);

    CHECK(pt_load(&s, anim), "animação aberta");
    ri = find_obj(&s, "Rig");
    m = obj_mesh_of(&s, "Body");
    a = ri >= 0 ? object_armature(&s, &s.objects[ri]) : NULL;
    CHECK(m && m->vert_count > 4000 && m->vgroup_count == 2, "animação: a malha volta da biblioteca, com os pesos do rig");
    CHECK(a && fabsf(a->bones[1].quat[1] - 0.7071068f) < 1e-5f && fabsf(s.objects[ri].loc.x - 0.5f) < 1e-6f, "animação: pose e transformação mantidas");
    float prop = -1;
    for (int i = 0; i < s.rig.prop_count; i++)
        if (strcmp(s.rig.props[i].name, "IK_FK") == 0) prop = s.rig.props[i].value;
    CHECK(prop == 1.0f, "animação: o valor da propriedade do rigger mantido (%g)", prop);
    CHECK(m && fabsf(m->uv[0][0] - uv0) < 1e-6f, "animação: a UV mudada (não é do departamento) voltou à da biblioteca");
    scene_clear(&s);

    // The model changes a little (same topology): the rig's weights stay exactly, the animation's pose stays
    pt_model(model, 96, 48, 0.004f, false);
    CHECK(pt_load(&s, anim), "animação aberta depois de o modelo mudar");
    m = obj_mesh_of(&s, "Body");
    ri = find_obj(&s, "Rig");
    a = ri >= 0 ? object_armature(&s, &s.objects[ri]) : NULL;
    CHECK(m && m->vgroup_count == 2 && fabsf(weight_near(m, 1, v3(0, 0, 1)) - 1.0f) < 1e-3f, "mudança pequena: pesos seguem");
    CHECK(m && fabsf(m->co[5].x - (0.0f)) >= 0.0f, "mudança pequena: a malha nova");
    CHECK(a && fabsf(a->bones[1].quat[1] - 0.7071068f) < 1e-5f, "mudança pequena: a pose do animador mantida");
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_OK, "mudança pequena: sem conflito");
    scene_clear(&s);

    // Another topology (more segments): the weights go over by the nearest point
    pt_model(model, 120, 60, 0.0f, false);
    CHECK(pt_load(&s, rig), "rig aberto com outra topologia do modelo");
    m = obj_mesh_of(&s, "Body");
    CHECK(m && m->vert_count > 6000 && m->vgroup_count == 2, "topologia nova: %u vértices, %d grupos", m ? m->vert_count : 0,
          m ? m->vgroup_count : 0);
    float wt = m ? weight_near(m, 1, v3(0, 0, 1)) : 0, wb = m ? weight_near(m, 1, v3(0, 0, -1)) : 1;
    float wm = m ? weight_near(m, 1, v3(1, 0, 0)) : 0; // the equator: t = 0.5
    CHECK(fabsf(wt - 1.0f) < 0.02f && fabsf(wb) < 0.02f && fabsf(wm - 0.5f) < 0.03f, "topologia nova: pesos transferidos (%.3f %.3f %.3f)", wt,
          wb, wm);
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_OK, "topologia nova parecida: sem conflito");
    scene_clear(&s);

    // A large change (the body becomes a cube): conflict to review
    pt_model(model, 96, 48, 0.0f, true);
    CHECK(pt_load(&s, rig), "rig aberto com o modelo muito mudado");
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_CONFLICT, "mudança grande: conflito (%s)", s.pipe->libs[0].message);
    int it = pipeline_object_item(&s, find_obj(&s, "Body"));
    CHECK(it >= 0 && (s.pipe->items[it].flags & PIPE_ITEM_CHANGED), "mudança grande: o objeto marcado para revisar");
    scene_clear(&s);
    pt_model(model, 96, 48, 0.0f, false); // back for the next tests
}

static void test_pipeline_session(void) {
    printf("pipeline: recarregar na sessão, devolver, vigiar, proxy\n");
    char model[600], rig[600], anim[600];
    pp(model, sizeof model, "model.tlend");
    pp(rig, sizeof rig, "rig.tlend");
    pp(anim, sizeof anim, "anim2.tlend");
    pt_rig(rig, model);
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    PipeEnv e = pt_env(anim);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    CHECK(o.proxy, "animação ligando um rig: proxy leve por padrão");
    o.proxy = false;
    char err[256] = "";
    CHECK(pipeline_link(&s, &e, rig, &o, err, sizeof err) == 0, "ligado (%s)", err);
    int ri = find_obj(&s, "Rig");
    s.objects[ri].loc = v3(0, 2, 0);
    // a local object parented to the linked rig keeps its place across reloads
    int pi = scene_add_empty(&s, v3(0, 0, 3));
    scene_rename_object(&s, pi, "Hat");
    scene_set_parent(&s, pi, ri, PARENT_OBJECT, NULL, 0);
    scene_update_world(&s);
    scene_deselect_all(&s);
    s.objects[ri].selected = true;
    s.active = ri;
    vec3 hat0 = object_world_pos(&s.objects[pi]);
    // the file watch: the model saved again makes the link out of date (a library of the library)
    CHECK(pipeline_check_files(&s, anim) == 0, "vigiar: nada mudou");
    pt_model(model, 96, 48, 0.003f, false);
    CHECK(pipeline_check_files(&s, anim) == 1 && s.pipe->libs[0].status == PIPE_STATUS_OUTDATED, "vigiar: o modelo mudou -> desatualizado");
    CHECK(pipeline_reload(&s, &e, 0, err, sizeof err), "recarregado (%s)", err);
    ri = find_obj(&s, "Rig");
    pi = find_obj(&s, "Hat");
    scene_update_world(&s);
    CHECK(ri >= 0 && fabsf(s.objects[ri].loc.y - 2.0f) < 1e-6f, "recarregar: a transformação do animador mantida");
    CHECK(s.objects[ri].selected && s.active == ri, "recarregar: seleção e objeto ativo mantidos");
    CHECK(pi >= 0 && s.objects[pi].parent == ri && v3_len(v3_sub(object_world_pos(&s.objects[pi]), hat0)) < 1e-4f,
          "recarregar: o objeto local preso ao rig continua no lugar");
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_OK && s.pipe->libs[0].version == 1, "recarregar: atualizado, versão 1");
    int nobj = s.object_count;
    CHECK(pipeline_reload(&s, &e, 0, err, sizeof err) && s.object_count == nobj && s.material_count == 1,
          "recarregar de novo: nada duplicado (%d objetos, %d materiais)", s.object_count, s.material_count);
    // revert: the transform back to the library's
    CHECK(pipeline_revert(&s, &e, find_obj(&s, "Rig"), PIPE_BIT(PIPE_CAT_TRANSFORM), err, sizeof err), "devolver");
    ri = find_obj(&s, "Rig");
    CHECK(ri >= 0 && fabsf(s.objects[ri].loc.y) < 1e-6f, "devolver: a transformação é a da biblioteca");
    // make local: the objects stay, the link goes
    pipeline_unlink(&s, &e, 0, true);
    CHECK(s.pipe->lib_count == 0 && s.pipe->item_count == 0 && find_obj(&s, "Body") >= 0, "tornar local: os objetos ficam");
    scene_clear(&s);

    // the light proxy
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    CHECK(pipeline_link(&s, &e, rig, &o, err, sizeof err) == 0, "proxy: ligado (%s)", err);
    Mesh* m = obj_mesh_of(&s, "Body");
    CHECK(m && m->vert_count > 100 && m->vert_count < 96 * 47 / 2 && m->vgroup_count == 2,
          "proxy: malha reduzida (%u vértices) com os pesos", m ? m->vert_count : 0);
    CHECK(m && fabsf(weight_near(m, 1, v3(0, 0, 1)) - 1.0f) < 0.05f, "proxy: pesos médios por grupo");
    CHECK(s.material_count == 1 && s.materials[0].tree && s.materials[0].tree->node_count == 2, "proxy: material simples");
    CHECK(pt_save(&s, anim), "proxy: gravado");
    uint64_t sz = file_size_of(anim);
    scene_clear(&s);
    CHECK(pt_load(&s, anim), "proxy: aberto");
    m = obj_mesh_of(&s, "Body");
    CHECK(m && m->vert_count > 100 && m->vert_count < 96 * 47 / 2, "proxy: volta reduzido da biblioteca");
    CHECK(sz < 120000, "proxy: arquivo leve (%llu bytes)", (unsigned long long)sz);
    scene_clear(&s);
    // the full mesh of the proxy's file stays in the rig file
    CHECK(pt_load(&s, rig) && obj_mesh_of(&s, "Body") && obj_mesh_of(&s, "Body")->vert_count > 4000, "proxy: o rig continua cheio");
    scene_clear(&s);
}

static void test_pipeline_layers(void) {
    printf("pipeline: textura e camadas no lighting\n");
    char model[600], rig[600], anim[600], tex[600], light[600];
    pp(model, sizeof model, "model.tlend");
    pp(rig, sizeof rig, "rig.tlend");
    pp(anim, sizeof anim, "anim3.tlend");
    pp(tex, sizeof tex, "tex.tlend");
    pp(light, sizeof light, "light.tlend");
    pt_model(model, 96, 48, 0.0f, false);
    pt_rig(rig, model);
    // texturing: UVs and a material of its own
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_TEXTURE);
    PipeEnv e = pt_env(tex);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_TEXTURE, PIPE_ROLE_MODEL);
    char err[256] = "";
    CHECK(pipeline_link(&s, &e, model, &o, err, sizeof err) == 0, "textura: modelo ligado (%s)", err);
    Mesh* m = obj_mesh_of(&s, "Body");
    for (uint32_t l = 0; m && l < m->loop_count; l++) m->uv[l][0] *= 0.5f;
    mesh_uv_changed(m);
    int paint = scene_add_material(&s, "Paint");
    int bi = find_obj(&s, "Body");
    s.objects[bi].mat_slots[0] = paint;
    float uvl10 = m->uv[10][0];
    CHECK(pt_save(&s, tex), "textura gravada");
    scene_clear(&s);
    // the model changes a little: the UVs stay exactly
    pt_model(model, 96, 48, 0.003f, false);
    CHECK(pt_load(&s, tex), "textura aberta com o modelo mudado");
    m = obj_mesh_of(&s, "Body");
    bi = find_obj(&s, "Body");
    CHECK(m && fabsf(m->uv[10][0] - uvl10) < 1e-6f, "textura: UVs mantidas");
    CHECK(bi >= 0 && s.objects[bi].mat_slots[0] >= 0 && strcmp(s.materials[s.objects[bi].mat_slots[0]].name, "Paint") == 0,
          "textura: o material do texturizador mantido");
    scene_clear(&s);

    // animation, then lighting: the animation as the base, the texturing on top as a layer
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    e = pt_env(anim);
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    o.proxy = false;
    CHECK(pipeline_link(&s, &e, rig, &o, err, sizeof err) == 0, "camadas: animação liga o rig (%s)", err);
    int ri = find_obj(&s, "Rig");
    object_armature(&s, &s.objects[ri])->bones[1].quat[0] = 0.7071068f;
    object_armature(&s, &s.objects[ri])->bones[1].quat[3] = 0.7071068f;
    CHECK(pt_save(&s, anim), "camadas: animação gravada");
    scene_clear(&s);

    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_LIGHTING);
    e = pt_env(light);
    pipe_link_options_default(&o, PIPE_ROLE_LIGHTING, PIPE_ROLE_ANIM);
    CHECK(pipeline_link(&s, &e, anim, &o, err, sizeof err) == 0, "lighting: animação ligada (%s)", err);
    pipe_link_options_default(&o, PIPE_ROLE_LIGHTING, PIPE_ROLE_TEXTURE);
    CHECK(o.layer, "lighting ligando textura: como camada por padrão");
    CHECK(pipeline_link(&s, &e, tex, &o, err, sizeof err) == 1, "lighting: textura como camada (%s)", err);
    int bodies = 0;
    for (int i = 0; i < s.object_count; i++) bodies += strncmp(s.objects[i].name, "Body", 4) == 0;
    CHECK(bodies == 1, "camadas: um Body só (%d)", bodies);
    m = obj_mesh_of(&s, "Body");
    bi = find_obj(&s, "Body");
    ri = find_obj(&s, "Rig");
    CHECK(m && fabsf(m->uv[10][0] - uvl10) < 1e-3f, "camadas: as UVs da textura");
    CHECK(m && m->vgroup_count == 2, "camadas: os pesos do rig");
    CHECK(bi >= 0 && s.objects[bi].mat_slots[0] >= 0 && strncmp(s.materials[s.objects[bi].mat_slots[0]].name, "Paint", 5) == 0,
          "camadas: o material da textura");
    CHECK(ri >= 0 && fabsf(object_armature(&s, &s.objects[ri])->bones[1].quat[3] - 0.7071068f) < 1e-5f, "camadas: a pose da animação");
    // a light of the lighting file, saved and opened: the same
    int li = scene_add_light(&s, v3(2, -2, 3));
    scene_rename_object(&s, li, "Key");
    CHECK(pt_save(&s, light), "lighting gravado");
    scene_clear(&s);
    CHECK(pt_load(&s, light), "lighting aberto");
    m = obj_mesh_of(&s, "Body");
    bi = find_obj(&s, "Body");
    ri = find_obj(&s, "Rig");
    CHECK(m && fabsf(m->uv[10][0] - uvl10) < 1e-3f && m->vgroup_count == 2, "lighting aberto: UVs e pesos");
    CHECK(bi >= 0 && s.objects[bi].mat_slots[0] >= 0 && strncmp(s.materials[s.objects[bi].mat_slots[0]].name, "Paint", 5) == 0,
          "lighting aberto: o material da textura");
    CHECK(ri >= 0 && fabsf(object_armature(&s, &s.objects[ri])->bones[1].quat[3] - 0.7071068f) < 1e-5f, "lighting aberto: a pose");
    CHECK(find_obj(&s, "Key") >= 0 && pipeline_object_item(&s, find_obj(&s, "Key")) < 0, "lighting aberto: a luz local");
    scene_clear(&s);
}

static void test_pipeline_files(void) {
    printf("pipeline: caminhos relativos, biblioteca ausente, ciclos, arquivo antigo\n");
    char model[600], rig[600], anim[600];
    pp(model, sizeof model, "model.tlend");
    pp(rig, sizeof rig, "rig.tlend");
    pp(anim, sizeof anim, "anim4.tlend");
    pt_model(model, 64, 32, 0.0f, false);
    pt_rig(rig, model);
    // relative paths: the project folder moves
    char rel[600];
    pipe_rel_path(anim, rig, rel, sizeof rel);
    CHECK(strcmp(rel, "//rig.tlend") == 0, "relativo: %s", rel);
    char sub[600], up[600], back[600];
    snprintf(sub, sizeof sub, "%s\\shots\\s010\\anim.tlend", g_pd);
    pipe_rel_path(sub, rig, up, sizeof up);
    pipe_abs_path(sub, up, back, sizeof back);
    CHECK(strcmp(up, "//..\\..\\rig.tlend") == 0 && strcmp(back, rig) == 0, "relativo subindo pastas: %s -> %s", up, back);
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    PipeEnv e = pt_env(anim);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    o.proxy = false;
    char err[256] = "";
    CHECK(pipeline_link(&s, &e, rig, &o, err, sizeof err) == 0, "ligado (%s)", err);
    CHECK(strcmp(s.pipe->libs[0].path, "//rig.tlend") == 0, "o caminho guardado é relativo (%s)", s.pipe->libs[0].path);
    int ri = find_obj(&s, "Rig");
    object_armature(&s, &s.objects[ri])->bones[1].loc = v3(0.1f, 0.2f, 0.3f);
    CHECK(pt_save(&s, anim), "gravado");
    scene_clear(&s);
    // the library missing: the objects stay as saved, the overrides too; saving again keeps them
    char moved[600];
    snprintf(moved, sizeof moved, "%s.moved", rig);
    tl_remove_file(moved);
    CHECK(tl_move_path(rig, moved), "rig movido");
    CHECK(pt_load(&s, anim), "aberto sem a biblioteca");
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_MISSING && find_obj(&s, "Rig") >= 0, "ausente: estado e objetos mantidos");
    CHECK(pt_save(&s, anim), "ausente: gravado de novo");
    scene_clear(&s);
    tl_move_path(moved, rig);
    CHECK(pt_load(&s, anim), "aberto com a biblioteca de volta");
    ri = find_obj(&s, "Rig");
    Mesh* m = obj_mesh_of(&s, "Body");
    CHECK(s.pipe->libs[0].status == PIPE_STATUS_OK && m && m->vert_count > 1000, "de volta: a malha da biblioteca");
    CHECK(ri >= 0 && fabsf(object_armature(&s, &s.objects[ri])->bones[1].loc.z - 0.3f) < 1e-6f, "de volta: a pose mantida");
    scene_clear(&s);
    // a cycle: a links b, b links a
    char fa[600], fb[600];
    pp(fa, sizeof fa, "cycle_a.tlend");
    pp(fb, sizeof fb, "cycle_b.tlend");
    scene_init_empty(&s);
    scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    pt_save(&s, fb);
    scene_clear(&s);
    scene_init_empty(&s);
    e = pt_env(fa);
    pipe_link_options_default(&o, 0, PIPE_ROLE_MODEL);
    pipeline_link(&s, &e, fb, &o, err, sizeof err);
    pt_save(&s, fa);
    scene_clear(&s);
    CHECK(pt_load(&s, fb), "ciclo: b aberto");
    e = pt_env(fb);
    CHECK(pipeline_link(&s, &e, fa, &o, err, sizeof err) < 0 && strstr(err, TR("Ciclo")) != NULL, "ciclo recusado (%s)", err);
    scene_clear(&s);
    // a file without a pipeline opens as before
    CHECK(pt_load(&s, fb) && s.pipe == NULL, "arquivo sem pipeline: nada muda");
    scene_clear(&s);
    // the block's round trip and the undo copy
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_FX);
    s.pipe->allow &= ~PIPE_BIT(PIPE_CAT_PHYSICS);
    s.pipe->auto_reload = true;
    pp(fa, sizeof fa, "dep.tlend");
    pt_save(&s, fa);
    PipelineData* copy = pipeline_copy(s.pipe);
    scene_clear(&s);
    CHECK(pt_load(&s, fa) && s.pipe && s.pipe->department == PIPE_ROLE_FX && s.pipe->auto_reload &&
              !(s.pipe->allow & PIPE_BIT(PIPE_CAT_PHYSICS)),
          "o departamento e as permissões no arquivo");
    CHECK(copy && copy->department == PIPE_ROLE_FX && copy->allow == s.pipe->allow, "cópia do desfazer");
    pipeline_free(copy);
    scene_clear(&s);
}

static void test_pipeline_transfer(void) {
    printf("pipeline: transferência de dados da malha\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_uv_sphere(&s, 48, 24, 1.0f, v3(0, 0, 0));
    int b = scene_add_uv_sphere(&s, 64, 32, 1.0f, v3(0, 0, 0));
    Mesh* ma = &s.meshes[s.objects[a].mesh];
    Mesh* mb = &s.meshes[s.objects[b].mesh];
    int g = mesh_vgroup_add(ma, "G");
    for (uint32_t v = 0; v < ma->vert_count; v++) ma->vgroups[g].w[v] = 0.5f + 0.5f * ma->co[v].x;
    int k0 = shapekey_add(ma, "", false), k1 = shapekey_add(ma, "Bulge", false);
    vec3* pos = malloc(sizeof *pos * ma->vert_count);
    for (uint32_t v = 0; v < ma->vert_count; v++) pos[v] = v3_scale(ma->co[v], 1.2f);
    shapekey_set_positions(ma, k1, pos);
    free(pos);
    (void)k0;
    PipeTransfer tr;
    CHECK(pipe_transfer_mesh(mb, ma, PIPE_BIT(PIPE_CAT_UV) | PIPE_BIT(PIPE_CAT_WEIGHTS) | PIPE_BIT(PIPE_CAT_SHAPEKEYS), &tr),
          "transferir");
    CHECK(!tr.exact && !pipe_change_is_large(&tr), "outra topologia, mudança pequena (%.3f %.3f)", tr.moved, tr.max_dist);
    float err = 0;
    for (uint32_t v = 0; v < mb->vert_count; v++) err = fmaxf(err, fabsf(mb->vgroups[0].w[v] - (0.5f + 0.5f * mb->co[v].x)));
    CHECK(err < 0.03f, "pesos interpolados (erro %.4f)", err);
    CHECK(mb->sk && mb->sk->count == 2, "shape keys transferidas");
    vec3* off = malloc(sizeof *off * mb->vert_count);
    shapekey_offsets(mb, 1, off);
    float e2 = 0;
    for (uint32_t v = 0; v < mb->vert_count; v++) e2 = fmaxf(e2, v3_len(v3_sub(off[v], v3_scale(mb->co[v], 0.2f))));
    free(off);
    CHECK(e2 < 0.02f, "forma da shape key (erro %.4f)", e2);
    // UVs: the u of each corner follows the longitude of the source (away from the seam and the poles)
    float ue = 0;
    int n = 0;
    for (uint32_t f = 0; f < mb->face_count; f++) {
        vec3 c = mesh_face_center(mb, f);
        if (fabsf(c.z) > 0.7f) continue;
        float lon = atan2f(c.y, c.x);
        if (fabsf(lon) > 2.8f) continue;
        for (uint32_t i = 0; i < mb->face_size[f]; i++) {
            uint32_t l = mb->face_start[f] + i;
            float ua = 0; // the source's UV at the nearest corner of a source face near this one
            float best = 1e30f;
            vec3 p = mb->co[mb->loops[l]];
            for (uint32_t la = 0; la < ma->loop_count; la++) {
                float d = v3_len(v3_sub(ma->co[ma->loops[la]], p));
                if (d < best) {
                    best = d;
                    ua = ma->uv[la][0];
                }
            }
            if (best < 0.02f) {
                ue = fmaxf(ue, fabsf(ua - mb->uv[l][0]));
                n++;
            }
        }
    }
    CHECK(n > 0 && ue < 0.02f, "UVs pelo ponto mais próximo (erro %.4f em %d cantos)", ue, n);
    // the proxy: about the ratio, shape keys and weights along
    Mesh px;
    memset(&px, 0, sizeof px);
    CHECK(pipe_proxy_mesh(&px, ma, 0.25f), "proxy");
    CHECK(px.vert_count > ma->vert_count / 8 && px.vert_count < ma->vert_count / 2 && px.vgroup_count == 1 && px.sk && px.sk->count == 2,
          "proxy: %u de %u vértices, pesos e shape keys", px.vert_count, ma->vert_count);
    mesh_free(&px);
    scene_clear(&s);
}

static void test_pipeline_bench(void) {
    // the cost of saving a file with a heavy linked mesh (hashes and the stub) and of reloading it
    char model[600], anim[600];
    pp(model, sizeof model, "bench_model.tlend");
    pp(anim, sizeof anim, "bench_anim.tlend");
    pt_model(model, 1024, 512, 0.0f, false);
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    PipeEnv e = pt_env(anim);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_MODEL);
    o.proxy = false;
    char err[256] = "";
    double t0 = tl_time_seconds();
    int lib = pipeline_link(&s, &e, model, &o, err, sizeof err);
    double t1 = tl_time_seconds();
    pt_save(&s, anim);
    double t2 = tl_time_seconds();
    pipeline_reload(&s, &e, lib, err, sizeof err);
    double t3 = tl_time_seconds();
    Mesh* m = obj_mesh_of(&s, "Body");
    printf("  %u vértices: ligar %.0f ms, salvar %.0f ms (%llu bytes), recarregar %.0f ms\n", m ? m->vert_count : 0,
           (t1 - t0) * 1000, (t2 - t1) * 1000, (unsigned long long)file_size_of(anim), (t3 - t2) * 1000);
    scene_clear(&s);
}

// I46: the same file referenced twice under namespaces (two of the same character); the local edits of each reference
// survive the update of the file.
static void test_pipeline_namespaces(void) {
    printf("pipeline: o mesmo personagem referenciado 2 vezes com namespaces (I46)\n");
    char model[600], rig[600], shot[600], err[256] = "";
    pp(model, sizeof model, "ns_model.tlend");
    pp(rig, sizeof rig, "ns_rig.tlend");
    pp(shot, sizeof shot, "ns_shot.tlend");
    pt_model(model, 32, 16, 0.0f, false);
    pt_rig(rig, model);
    Scene s;
    scene_init_empty(&s);
    pipeline_set_department(&s, PIPE_ROLE_ANIM);
    PipeEnv e = pt_env(shot);
    PipeLinkOptions o;
    pipe_link_options_default(&o, PIPE_ROLE_ANIM, PIPE_ROLE_RIG);
    o.proxy = false;
    char free_ns[TL_PIPE_NS_LEN];
    pipeline_free_namespace(&s, shot, rig, "", free_ns, sizeof free_ns);
    snprintf(o.ns, sizeof o.ns, "heroi");
    int l1 = pipeline_link(&s, &e, rig, &o, err, sizeof err);
    o.ns[0] = 0;
    int refused = pipeline_link(&s, &e, rig, &o, err, sizeof err);
    bool said = err[0] != 0;
    snprintf(o.ns, sizeof o.ns, "heroi");
    int same = pipeline_link(&s, &e, rig, &o, err, sizeof err);
    snprintf(o.ns, sizeof o.ns, "vil-o 2!"); // cleaned to "vilo2"
    int l2 = pipeline_link(&s, &e, rig, &o, err, sizeof err);
    char free2[TL_PIPE_NS_LEN];
    pipeline_free_namespace(&s, shot, rig, "heroi", free2, sizeof free2);
    CHECK(l1 == 0 && refused < 0 && said && same < 0 && l2 == 1 && s.pipe->lib_count == 2 && strcmp(s.pipe->libs[0].ns, "heroi") == 0 && strcmp(s.pipe->libs[1].ns, "vilo2") == 0 &&
              strcmp(free_ns, "ns_rig") == 0 && strcmp(free2, "heroi2") == 0,
          "o arquivo entra duas vezes, cada uma com o seu namespace (%s, %s); sem namespace ou com o mesmo, a segunda é recusada; namespace livre sugerido: %s, %s",
          s.pipe->libs[0].ns, s.pipe->lib_count > 1 ? s.pipe->libs[1].ns : "?", free_ns, free2);
    int b1 = find_obj(&s, "heroi:Body"), r1 = find_obj(&s, "heroi:Rig"), p1 = find_obj(&s, "heroi:Prop");
    int b2 = find_obj(&s, "vilo2:Body"), r2 = find_obj(&s, "vilo2:Rig"), p2 = find_obj(&s, "vilo2:Prop");
    CHECK(b1 >= 0 && r1 >= 0 && p1 >= 0 && b2 >= 0 && r2 >= 0 && p2 >= 0 && find_obj(&s, "Body") < 0 && s.object_count == 6,
          "cada referência traz os seus objetos com o prefixo dela (%d objetos; nenhum sem prefixo)", s.object_count);
    if (b1 < 0 || b2 < 0 || r1 < 0 || r2 < 0) {
        scene_clear(&s);
        return;
    }
    CHECK(s.objects[b1].deform_armature == r1 && s.objects[b1].parent == r1 && s.objects[b2].deform_armature == r2 && s.objects[b2].parent == r2 &&
              s.objects[b1].mesh != s.objects[b2].mesh && s.objects[r1].armature != s.objects[r2].armature,
          "cada corpo é deformado e é filho do rig da própria referência, com malha e armature próprias");
    int it1 = pipeline_object_item(&s, b1), it2 = pipeline_object_item(&s, b2);
    CHECK(it1 >= 0 && it2 >= 0 && s.pipe->items[it1].lib == 0 && s.pipe->items[it2].lib == 1 && strcmp(s.pipe->items[it1].lib_name, "Body") == 0 &&
              strcmp(s.pipe->items[it2].lib_name, "Body") == 0 && rig_prop_find(&s, r1, "", "IK_FK") >= 0 && rig_prop_find(&s, r2, "", "IK_FK") >= 0,
          "os dois apontam para o mesmo objeto do arquivo (Body) e cada rig tem a propriedade dele");
    // local edits: the villain moved away, the hero posed
    s.objects[r2].loc = v3(5.0f, 0.0f, 0.0f);
    Armature* a1 = object_armature(&s, &s.objects[r1]);
    a1->bones[1].quat[0] = 0.7071068f;
    a1->bones[1].quat[1] = 0.7071068f;
    a1->bones[1].quat[2] = a1->bones[1].quat[3] = 0.0f;
    a1->revision++;
    scene_evaluate(&s, -1);
    uint32_t n_before = obj_mesh_of(&s, "heroi:Body")->vert_count;
    CHECK(pt_save(&s, shot), "cena com as duas referências gravada");
    FILE* f = tl_fopen(shot, "rb");
    int ns_lines = 0;
    char line[700];
    while (f && fgets(line, sizeof line, f)) ns_lines += strncmp(line, "plib ", 5) == 0 && strstr(line, " ns ") ? 1 : 0;
    if (f) fclose(f);
    scene_clear(&s);
    // the character changes: a denser body in the model file
    pt_model(model, 48, 24, 0.0f, false);
    CHECK(pt_load(&s, shot), "cena reaberta depois de o modelo mudar");
    b1 = find_obj(&s, "heroi:Body"), r1 = find_obj(&s, "heroi:Rig"), b2 = find_obj(&s, "vilo2:Body"), r2 = find_obj(&s, "vilo2:Rig");
    const Mesh* m1 = b1 >= 0 ? obj_mesh_of(&s, "heroi:Body") : NULL;
    const Mesh* m2 = b2 >= 0 ? obj_mesh_of(&s, "vilo2:Body") : NULL;
    CHECK(ns_lines == 2 && s.pipe && s.pipe->lib_count == 2 && strcmp(s.pipe->libs[0].ns, "heroi") == 0 && strcmp(s.pipe->libs[1].ns, "vilo2") == 0 && b1 >= 0 && b2 >= 0 &&
              r1 >= 0 && r2 >= 0 && s.object_count == 6,
          "os namespaces estão no arquivo (%d linhas) e voltam ao abrir, com os mesmos nomes", ns_lines);
    if (m1 && m2 && r1 >= 0 && r2 >= 0) {
        CHECK(m1->vert_count > n_before && m2->vert_count == m1->vert_count && m1->vgroup_count == 2 && m2->vgroup_count == 2,
              "a atualização chegou às duas referências: o corpo novo (%u vértices, eram %u) com os pesos do rig", m1->vert_count, n_before);
        const Armature* h = object_armature(&s, &s.objects[r1]);
        const Armature* v = object_armature(&s, &s.objects[r2]);
        CHECK(fabsf(s.objects[r2].loc.x - 5.0f) < 1e-5f && fabsf(s.objects[r1].loc.x) < 1e-5f && fabsf(h->bones[1].quat[1] - 0.7071068f) < 1e-5f &&
                  fabsf(v->bones[1].quat[1]) < 1e-5f && fabsf(v->bones[1].quat[0] - 1.0f) < 1e-5f,
              "as edições locais sobrevivem, cada uma na sua referência: o vilão segue em x = %.1f e o herói em x = %.1f; a pose do herói ficou (%.3f) e a do vilão é a do "
              "arquivo (%.3f)",
              s.objects[r2].loc.x, s.objects[r1].loc.x, h->bones[1].quat[1], v->bones[1].quat[1]);
        CHECK(s.objects[b1].deform_armature == r1 && s.objects[b2].deform_armature == r2, "depois da atualização cada corpo segue no rig dele");
    }
    // one reference reloaded by hand, then removed: the other stays
    e = pt_env(shot);
    bool rel = pipeline_reload(&s, &e, 1, err, sizeof err);
    pipeline_unlink(&s, &e, 0, false);
    CHECK(rel && s.pipe->lib_count == 1 && find_obj(&s, "heroi:Body") < 0 && find_obj(&s, "vilo2:Body") >= 0 && find_obj(&s, "vilo2:Rig") >= 0 &&
              fabsf(s.objects[find_obj(&s, "vilo2:Rig")].loc.x - 5.0f) < 1e-5f,
          "recarregar uma referência e remover a outra: a que fica continua inteira, com a edição dela (%s)", err);
    scene_clear(&s);
}

static void test_pipeline_all(void) {
    snprintf(g_pd, sizeof g_pd, "tlender_pipeline_test");
    tl_remove_tree(g_pd);
    io_make_dir(g_pd);
    char cwd[400] = "";
    if (_fullpath(cwd, g_pd, sizeof cwd)) snprintf(g_pd, sizeof g_pd, "%s", cwd);
    test_pipeline_transfer();
    test_pipeline_chain();
    test_pipeline_session();
    test_pipeline_layers();
    test_pipeline_files();
    test_pipeline_namespaces();
    if (!getenv("TLENDER_PIPELINE_KEEP")) tl_remove_tree(g_pd);
}
