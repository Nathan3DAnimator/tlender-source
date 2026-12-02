// The simulation nodes (simnodes.h, the Simulation workspace): node types, flow links, the sync of the tree with the
// scene's simulation objects (gas, liquid, terrain, particles), the way back (Properties -> nodes), the templates (the
// presets as trees: the same objects and settings as the presets), .tlend v76, and the cost of the sync.
// tlender_tests simulation | bench-simnodes | simulation-scene <file>
#include "granular.h"
#include "liquid.h"
#include "liquid_presets.h"
#include "particles.h"
#include "physics.h"
#include "sim.h"
#include "simnodes.h"
#include "smoke_presets.h"
#include "smoke_sim.h"
#include "volume_object.h"

static int sn_find(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}
static int sn_in(const NodeTree* t, int n, const char* name) {
    const NodeDef* d = node_def(t->nodes[n].type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}
static int sn_count_links_into(const NodeTree* t, int n, int sock) {
    int c = 0;
    for (int i = 0; i < t->link_count; i++) c += t->links[i].to == n && t->links[i].to_sock == sock;
    return c;
}
static int sn_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}
static bool sn_sync(Scene* s) {
    SimSyncResult r;
    bool ch = simtree_sync(s, s->sim_tree, s->cursor, &r);
    for (int i = 0; i < r.freed_count; i++) mesh_free(&s->meshes[r.freed[i]]);
    return ch;
}

static void test_simtree_defs(void) {
    const NodeDef* defs[64];
    int n = simnode_add_list(defs, 64);
    CHECK(n == SIM_NODE_TYPE_COUNT, "todos os tipos no menu Adicionar (%d de %d)", n, SIM_NODE_TYPE_COUNT);
    for (int i = 0; i < n; i++) {
        const NodeDef* d = defs[i];
        CHECK(node_def(d->type) == d && node_def_by_idname(d->idname) == d, "%s: node_def e por idname", d->idname);
        CHECK(simnode_description(d->type) && simnode_description(d->type)[0], "%s: descrição", d->idname);
        CHECK(d->category >= NODECAT_SIM_SHAPE && d->category <= NODECAT_SIM_OUTPUT, "%s: categoria", d->idname);
        for (int k = 0; k < d->nout; k++) CHECK(d->out[k].kind != SIMF_NONE, "%s: saída com tipo de fluxo", d->idname);
        for (int k = 0; k < d->nin; k++)
            if (d->in[k].type == SOCK_SHADER) CHECK(d->in[k].kind != SIMF_NONE, "%s: entrada de fluxo com tipo", d->idname);
            else CHECK(!socket_linkable(&d->in[k]), "%s: ajuste %s sem socket", d->idname, d->in[k].name);
        for (int j = 0; j < i; j++) CHECK(strcmp(defs[j]->idname, d->idname) != 0, "idname único %s", d->idname);
        Node nd;
        node_init(&nd, d->type);
        CHECK(nd.type == d->type, "%s: node_init", d->idname);
    }
    // the defaults come from the solvers' own defaults
    Node g;
    node_init(&g, SIM_NODE_GAS);
    SmokeDomain sd;
    smoke_domain_defaults(&sd);
    NodeTree tmp;
    nodetree_init(&tmp);
    int gi = nodetree_add_node(&tmp, SIM_NODE_GAS, 0, 0);
    CHECK(gi >= 0 && fabsf(tmp.nodes[gi].in[sn_in(&tmp, gi, "voxel_size")][0] - sd.voxel_size) < 1e-6f, "padrão do voxel = o do gás");
    int li = nodetree_add_node(&tmp, SIM_NODE_LIQUID, 0, 0);
    LiquidSettings ls;
    liquid_settings_defaults(&ls, LIQ_DOMAIN);
    CHECK(li >= 0 && (int)tmp.nodes[li].in[sn_in(&tmp, li, "resolution")][0] == ls.resolution, "padrão da resolução = o do líquido");
}

static void test_simtree_links(void) {
    NodeTree t;
    nodetree_init(&t);
    int sh = nodetree_add_node(&t, SIM_NODE_SHAPE_PRIMITIVE, 0, 0), sh2 = nodetree_add_node(&t, SIM_NODE_SHAPE_OBJECT, 0, 200);
    int ge = nodetree_add_node(&t, SIM_NODE_GAS_EMITTER, 200, 0), le = nodetree_add_node(&t, SIM_NODE_LIQUID_EMITTER, 200, 300);
    int gas = nodetree_add_node(&t, SIM_NODE_GAS, 450, 0), liq = nodetree_add_node(&t, SIM_NODE_LIQUID, 450, 400);
    int ww = nodetree_add_node(&t, SIM_NODE_WHITEWATER, 200, 600), fo = nodetree_add_node(&t, SIM_NODE_FORCE_WIND, 200, 800);
    int shapes = sn_in(&t, ge, "Shapes"), emitters = sn_in(&t, gas, "Emitters"), mods = sn_in(&t, gas, "Modifiers");
    CHECK(nodetree_link(&t, sh, 0, ge, shapes) && nodetree_link(&t, sh2, 0, ge, shapes), "duas formas no mesmo emissor");
    CHECK(sn_count_links_into(&t, ge, shapes) == 2, "a entrada múltipla guarda as duas ligações");
    CHECK(nodetree_link(&t, sh, 0, ge, shapes) && sn_count_links_into(&t, ge, shapes) == 2, "a mesma ligação de novo não duplica");
    CHECK(nodetree_link(&t, ge, 0, gas, emitters), "emissor de gás -> simulação de gás");
    CHECK(!nodetree_link(&t, le, 0, gas, emitters), "emissor de líquido não entra no gás");
    CHECK(!nodetree_link(&t, ww, 0, gas, mods), "whitewater não entra no gás");
    CHECK(nodetree_link(&t, ww, 0, liq, sn_in(&t, liq, "Modifiers")), "whitewater -> líquido");
    CHECK(!nodetree_link(&t, sh, 0, gas, sn_in(&t, gas, "Forces")), "uma forma não é uma força");
    CHECK(nodetree_link(&t, fo, 0, gas, sn_in(&t, gas, "Forces")) && nodetree_link(&t, fo, 0, liq, sn_in(&t, liq, "Forces")),
          "uma força em duas simulações");
    CHECK(simnode_solver_of(&t, sh) == gas && simnode_solver_of(&t, ww) == liq, "o solver de um node, seguindo as ligações");
    int before = t.link_count;
    for (int i = 0; i < t.link_count; i++)
        if (t.links[i].from == sh2) {
            nodetree_remove_link(&t, i);
            break;
        }
    CHECK(t.link_count == before - 1 && sn_count_links_into(&t, ge, shapes) == 1, "remover uma ligação mantém as outras");
}

// The fire template made of nodes: the objects and their settings, a change of a node, the way back, unlinking and
// deleting nodes.
static void test_simtree_gas(void) {
    Scene s;
    scene_init_empty(&s);
    NodeTree* t = simtree_ensure(&s);
    int added = simtemplate_apply(&s, t, 0, v3(0, 0, 0));
    CHECK(added >= 5, "template de fogo: %d nodes", added);
    int gn = sn_find(t, SIM_NODE_GAS), en = sn_find(t, SIM_NODE_GAS_EMITTER), sh = sn_find(t, SIM_NODE_SHAPE_PRIMITIVE);
    int fo = sn_find(t, SIM_NODE_FORCE_NOISE), ma = sn_find(t, SIM_NODE_MATERIAL);
    int dom = gn >= 0 ? simnode_object(&s, &t->nodes[gn]) : -1, emo = sh >= 0 ? simnode_object(&s, &t->nodes[sh]) : -1;
    CHECK(dom >= 0 && s.objects[dom].type == OBJ_VOLUME, "o node de gás fez um domínio (Volume)");
    VolumeData* v = dom >= 0 ? object_volume(&s, &s.objects[dom]) : NULL;
    CHECK(v && v->source == VOL_SOURCE_SIM, "o domínio simula");
    CHECK(emo >= 0 && s.objects[emo].smoke.emit && s.objects[emo].smoke.shape == SMOKE_SHAPE_SPHERE, "a forma emite (esfera exata)");
    CHECK(emo >= 0 && fabsf(s.objects[emo].smoke.fuel - 2.0f) < 1e-6f && s.objects[emo].smoke.density == 0.0f,
          "o emissor de gás escreveu combustível 2, densidade 0");
    int fob = fo >= 0 ? simnode_object(&s, &t->nodes[fo]) : -1;
    CHECK(fob >= 0 && s.objects[fob].field.type == FIELD_TURBULENCE, "o ruído é um campo de turbulência");
    CHECK(ma >= 0 && t->nodes[ma].image[0] && object_material(&s.objects[dom], 0) >= 0, "o material do domínio no node Material");
    // nothing changed: no write, the caches stay
    uint32_t rev = v ? v->revision : 0;
    CHECK(!simtree_needs_sync(&s, t), "em dia depois do template");
    CHECK(!sn_sync(&s) && v && v->revision == rev, "sincronizar de novo não muda nada");
    // a node's value changes the domain
    t->nodes[gn].in[sn_in(t, gn, "voxel_size")][0] = 0.08f;
    CHECK(simtree_needs_sync(&s, t), "mudar um valor pede a sincronização");
    CHECK(sn_sync(&s) && v && fabsf(v->smoke.voxel_size - 0.08f) < 1e-6f && v->revision != rev, "o voxel do domínio mudou");
    // Combustion: the modifier writes its settings
    int co = sn_find(t, SIM_NODE_COMBUSTION);
    if (co >= 0) {
        t->nodes[co].in[sn_in(t, co, "burn_rate")][0] = 3.5f;
        sn_sync(&s);
        CHECK(fabsf(v->smoke.burn_rate - 3.5f) < 1e-6f, "a combustão escreveu a taxa de queima");
    }
    // the way back: the Properties change the domain, the node follows
    v->smoke.voxel_size = 0.12f;
    v->smoke.burn_rate = 9.0f;
    CHECK(simtree_pull(&s, t), "uma mudança nas Propriedades volta ao node");
    CHECK(fabsf(t->nodes[gn].in[sn_in(t, gn, "voxel_size")][0] - 0.12f) < 1e-6f, "voxel no node");
    CHECK(co < 0 || fabsf(t->nodes[co].in[sn_in(t, co, "burn_rate")][0] - 9.0f) < 1e-6f, "taxa de queima no node Combustão");
    sn_sync(&s);
    CHECK(fabsf(v->smoke.voxel_size - 0.12f) < 1e-6f, "e a sincronização seguinte mantém o valor das Propriedades");
    // the primitive's menu: the object becomes the new primitive (same name)
    char shname[64];
    snprintf(shname, sizeof shname, "%s", t->nodes[sh].image);
    int verts_before = (int)s.meshes[s.objects[emo].mesh].vert_count;
    t->nodes[sh].in[sn_in(t, sh, "_shape")][0] = SMOKE_SHAPE_BOX;
    sn_sync(&s);
    emo = sn_obj(&s, shname);
    CHECK(emo >= 0 && s.objects[emo].smoke.shape == SMOKE_SHAPE_BOX && (int)s.meshes[s.objects[emo].mesh].vert_count != verts_before,
          "a forma virou uma caixa (malha e emissão)");
    // unlinking the emitter: the object stops emitting; the force unlinked stops pushing
    for (int i = t->link_count - 1; i >= 0; i--)
        if (t->links[i].from == en || t->links[i].from == fo) nodetree_remove_link(t, i);
    sn_sync(&s);
    emo = sn_obj(&s, shname);
    CHECK(emo >= 0 && !s.objects[emo].smoke.emit, "sem a ligação, a forma não emite mais");
    fob = simnode_object(&s, &t->nodes[fo]);
    CHECK(fob >= 0 && s.objects[fob].field.type == FIELD_NONE, "a força solta não empurra");
    // renaming the domain: the node follows
    scene_rename_object(&s, dom, "Fogueira teste");
    CHECK(strcmp(t->nodes[gn].image, "Fogueira teste") == 0 && !simtree_needs_sync(&s, t), "renomear o domínio: o node segue");
    // deleting the solver node: its domain goes at the next sync
    int objs = s.object_count;
    nodetree_remove_node(t, gn);
    sn_sync(&s);
    CHECK(sn_obj(&s, "Fogueira teste") < 0 && s.object_count == objs - 1, "apagar o node apaga o domínio");
    scene_clear(&s);
}

static void test_simtree_liquid_terrain_particles(void) {
    Scene s;
    scene_init_empty(&s);
    NodeTree* t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 1, v3(0, 0, 0)); // liquid from scratch
    int ln = sn_find(t, SIM_NODE_LIQUID), sh = sn_find(t, SIM_NODE_SHAPE_PRIMITIVE);
    int dom = ln >= 0 ? simnode_object(&s, &t->nodes[ln]) : -1, fl = sh >= 0 ? simnode_object(&s, &t->nodes[sh]) : -1;
    CHECK(dom >= 0 && liquid_is_domain(&s, dom), "o node de líquido fez um domínio");
    LiquidSettings* fs = fl >= 0 ? liquid_settings_of(&s, fl) : NULL;
    CHECK(fs && fs->role == LIQ_FLOW && fs->flow_behavior == LIQ_FLOW_GEOMETRY, "a forma enche o domínio uma vez");
    // a collider and whitewater
    int col = nodetree_add_node(t, SIM_NODE_COLLIDER, 0, 600), csh = nodetree_add_node(t, SIM_NODE_SHAPE_PRIMITIVE, -220, 600);
    int ww = nodetree_add_node(t, SIM_NODE_WHITEWATER, 0, 900);
    nodetree_link(t, csh, 0, col, sn_in(t, col, "Shapes"));
    t->nodes[col].in[sn_in(t, col, "_buoyancy")][0] = 1.0f;
    nodetree_link(t, col, 0, ln, sn_in(t, ln, "Colliders"));
    nodetree_link(t, ww, 0, ln, sn_in(t, ln, "Modifiers"));
    sn_sync(&s);
    int co = simnode_object(&s, &t->nodes[csh]);
    LiquidSettings* es = co >= 0 ? liquid_settings_of(&s, co) : NULL;
    CHECK(es && es->role == LIQ_EFFECTOR && es->effector_buoyancy, "o colisor é um efetor que flutua");
    LiquidSettings* ds = liquid_settings_of(&s, dom);
    CHECK(ds && ds->ww_spray && ds->ww_foam && ds->ww_bubbles, "o node Whitewater liga respingos, espuma e bolhas");
    // unlinking the collider takes the effector away
    for (int i = t->link_count - 1; i >= 0; i--)
        if (t->links[i].from == col) nodetree_remove_link(t, i);
    sn_sync(&s);
    CHECK(liquid_settings_of(&s, co) == NULL, "sem a ligação, o efetor sai");
    scene_clear(&s);

    // terrain: a sand plane, a sphere colliding
    scene_init_empty(&s);
    t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 2, v3(0, 0, 0));
    int tn = sn_find(t, SIM_NODE_TERRAIN), cs = sn_find(t, SIM_NODE_SHAPE_PRIMITIVE);
    dom = tn >= 0 ? simnode_object(&s, &t->nodes[tn]) : -1;
    GranularSettings* gs = dom >= 0 ? granular_terrain_settings(&s, dom) : NULL;
    CHECK(gs && gs->material == GRAN_SAND, "o node de terreno fez um terreno de areia");
    int ball = cs >= 0 ? simnode_object(&s, &t->nodes[cs]) : -1;
    CHECK(ball >= 0 && s.objects[ball].collision.use, "a esfera colide com o terreno");
    // another material: its defaults, on the node too
    t->nodes[tn].in[sn_in(t, tn, "material")][0] = GRAN_MUD;
    sn_sync(&s);
    gs = granular_terrain_settings(&s, dom);
    GranularSettings mud;
    granular_settings_defaults(&mud, GRAN_MUD);
    CHECK(gs && gs->material == GRAN_MUD && fabsf(gs->cohesion - mud.cohesion) < 1e-5f, "lama: os padrões da lama");
    CHECK(fabsf(t->nodes[tn].in[sn_in(t, tn, "cohesion")][0] - mud.cohesion) < 1e-5f, "e o node mostra a coesão da lama");
    t->nodes[tn].in[sn_in(t, tn, "mode")][0] = GRAN_MODE_TRAILS;
    sn_sync(&s);
    CHECK(granular_terrain_settings(&s, dom)->mode == GRAN_MODE_TRAILS, "modo rastros");
    scene_clear(&s);

    // particles: a system on the shape, named by the emitter node
    scene_init_empty(&s);
    t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 3, v3(0, 0, 0));
    int pe = sn_find(t, SIM_NODE_PARTICLE_EMITTER), ps = sn_find(t, SIM_NODE_PARTICLES);
    sh = sn_find(t, SIM_NODE_SHAPE_PRIMITIVE);
    int po = sh >= 0 ? simnode_object(&s, &t->nodes[sh]) : -1;
    CHECK(pe >= 0 && t->nodes[pe].image[0], "o emissor de partículas tem um nome");
    int systems[4];
    int ns = po >= 0 ? particles_systems_of(&s, po, systems, 4) : 0;
    CHECK(ns == 1 && strcmp(s.particles.systems[systems[0]].name, t->nodes[pe].image) == 0, "um sistema na forma");
    t->nodes[pe].in[sn_in(t, pe, "count")][0] = 5000;
    t->nodes[ps].in[sn_in(t, ps, "mass")][0] = 2.0f;
    sn_sync(&s);
    const ParticleSettings* pst = ns ? &s.particles.settings[s.particles.systems[systems[0]].settings] : NULL;
    CHECK(pst && pst->count == 5000 && fabsf(pst->mass - 2.0f) < 1e-6f, "quantidade do emissor e massa da simulação");
    for (int i = t->link_count - 1; i >= 0; i--)
        if (t->links[i].from == pe) nodetree_remove_link(t, i);
    sn_sync(&s);
    CHECK(particles_systems_of(&s, po, systems, 4) == 0, "sem a ligação, o sistema sai");
    scene_clear(&s);
}

// The presets as trees: the template gives the same domain and emitter settings as the preset itself.
static void test_simtree_templates(void) {
    int bad_gas = 0, bad_liq = 0, bad_ter = 0, nodes_min = 1000;
    for (int i = 0; i < simtemplate_count(); i++) {
        const SimTemplate* tp = simtemplate_at(i);
        CHECK(tp && tp->name && tp->category, "template %d com nome", i);
        if (i < 4) continue; // the from scratch ones are tested above
        Scene a, b;
        scene_init_empty(&a);
        scene_init_empty(&b);
        int k = i - 4;
        if (k < smoke_preset_count()) {
            int d = smoke_preset_apply(&a, k, v3(0, 0, 0), NULL);
            NodeTree* t = simtree_ensure(&b);
            int n = simtemplate_apply(&b, t, i, v3(0, 0, 0));
            nodes_min = n < nodes_min ? n : nodes_min;
            int g = sn_find(t, SIM_NODE_GAS);
            int db = g >= 0 ? simnode_object(&b, &t->nodes[g]) : -1;
            VolumeData* va = d >= 0 ? object_volume(&a, &a.objects[d]) : NULL;
            VolumeData* vb = db >= 0 ? object_volume(&b, &b.objects[db]) : NULL;
            bool same = va && vb && memcmp(&va->smoke, &vb->smoke, sizeof va->smoke) == 0 && a.object_count == b.object_count;
            for (int o = 0; same && o < a.object_count; o++)
                same = memcmp(&a.objects[o].smoke, &b.objects[o].smoke, sizeof a.objects[o].smoke) == 0;
            if (!same) {
                bad_gas++;
                printf("  template de gás %s difere do preset\n", tp->name);
            }
            CHECK(sn_find(t, SIM_NODE_GAS_EMITTER) >= 0 && sn_find(t, SIM_NODE_MATERIAL) >= 0, "%s: emissor e material", tp->name);
        } else if ((k -= smoke_preset_count()) < LQP_COUNT) {
            liquid_preset_build(&a, k, v3(0, 0, 0));
            NodeTree* t = simtree_ensure(&b);
            int n = simtemplate_apply(&b, t, i, v3(0, 0, 0));
            nodes_min = n < nodes_min ? n : nodes_min;
            bool same = a.object_count == b.object_count;
            for (int o = 0; same && o < a.object_count; o++) {
                LiquidSettings *la = liquid_settings_of(&a, o), *lb = liquid_settings_of(&b, o);
                if (!la != !lb) same = false;
                else if (la) {
                    LiquidSettings ca = *la, cb = *lb;
                    ca.uid = cb.uid = 0;
                    same = memcmp(&ca, &cb, sizeof ca) == 0;
                }
                same = same && a.objects[o].collision.use == b.objects[o].collision.use;
            }
            if (!same) {
                bad_liq++;
                printf("  template de líquido %s difere do preset\n", tp->name);
            }
            CHECK(sn_find(t, SIM_NODE_LIQUID) >= 0, "%s: simulação de líquido", tp->name);
        } else {
            NodeTree* t = simtree_ensure(&b);
            int n = simtemplate_apply(&b, t, i, v3(0, 0, 0));
            nodes_min = n < nodes_min ? n : nodes_min;
            int tn = sn_find(t, SIM_NODE_TERRAIN);
            int d = tn >= 0 ? simnode_object(&b, &t->nodes[tn]) : -1;
            if (d < 0 || !granular_terrain_settings(&b, d)) bad_ter++;
        }
        CHECK(!simtree_needs_sync(&b, b.sim_tree), "%s: em dia", tp->name);
        scene_clear(&a);
        scene_clear(&b);
    }
    CHECK(bad_gas == 0, "templates de gás iguais aos presets (%d diferentes)", bad_gas);
    CHECK(bad_liq == 0, "templates de líquido iguais aos presets (%d diferentes)", bad_liq);
    CHECK(bad_ter == 0, "templates de terreno com terreno (%d sem)", bad_ter);
    CHECK(nodes_min >= 3, "cada template faz nodes (mínimo %d)", nodes_min);
}

// A scene with simulations and no tree: Import from scene makes the nodes, once.
static void test_simtree_adopt(void) {
    Scene s;
    scene_init_empty(&s);
    smoke_preset_apply(&s, smoke_preset_find("campfire"), v3(0, 0, 0), NULL);
    liquid_preset_build(&s, LQP_DAM_BREAK, v3(10, 0, 0));
    NodeTree* t = simtree_ensure(&s);
    int n = simtree_adopt_scene(&s, t);
    CHECK(n > 0 && sn_find(t, SIM_NODE_GAS) >= 0 && sn_find(t, SIM_NODE_LIQUID) >= 0, "importar: gás e líquido (%d nodes)", n);
    CHECK(simtree_adopt_scene(&s, t) == 0, "importar de novo não repete");
    int objs = s.object_count;
    sn_sync(&s);
    CHECK(s.object_count == objs, "a sincronização não cria nem apaga nada");
    scene_clear(&s);
}

static void test_simtree_tlend(void) {
    Scene s;
    scene_init_empty(&s);
    NodeTree* t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 0, v3(0, 0, 0));
    simtemplate_apply(&s, t, 1, v3(5, 0, 0));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_simnodes.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    CHECK(ok, "salvar com os nodes de simulação: %s", err);
    Scene l;
    View3D lv;
    ok = ok && scene_load_file(&l, &lv, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        const NodeTree* a = s.sim_tree;
        const NodeTree* b = l.sim_tree;
        bool same = b && a->node_count == b->node_count && a->link_count == b->link_count;
        for (int i = 0; same && i < a->node_count; i++)
            same = a->nodes[i].type == b->nodes[i].type && strcmp(a->nodes[i].image, b->nodes[i].image) == 0 &&
                   memcmp(a->nodes[i].in, b->nodes[i].in, sizeof(float) * 4 * (size_t)node_def(a->nodes[i].type)->nin) == 0;
        CHECK(same, ".tlend v76: a árvore volta igual");
        int objs = l.object_count;
        bool changed = simtree_sync(&l, l.sim_tree, l.cursor, NULL);
        CHECK(!changed && l.object_count == objs, "depois de abrir, a sincronização não muda a cena");
        scene_clear(&l);
    }
    remove(path);
    // the undo's packed copy
    void* p = nodetree_pack(s.sim_tree);
    NodeTree* u = malloc(sizeof *u);
    if (p && u) {
        nodetree_unpack(p, u);
        CHECK(simtree_hash(u) == simtree_hash(s.sim_tree), "desfazer: a cópia compacta tem o mesmo hash");
    }
    free(p);
    free(u);
    scene_clear(&s);
}

// The live preview: a change of a node outdates the simulation's cache (the background tick simulates it again).
static void test_simtree_live(void) {
    Scene s;
    scene_init_empty(&s);
    smoke_sim_force_cpu(true);
    NodeTree* t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 0, v3(0, 0, 0));
    int gn = sn_find(t, SIM_NODE_GAS);
    t->nodes[gn].in[sn_in(t, gn, "voxel_size")][0] = 0.2f; // a coarse grid: quick on the CPU
    sn_sync(&s);
    for (int f = 1; f <= 4; f++) {
        s.frame_current = f;
        scene_evaluate(&s, 0);
    }
    const SimType* st = sim_type_find("SMOKE");
    uint8_t states[4] = { 0 };
    int n = st && st->frame_states ? st->frame_states(&s, 0, 1, 4, states) : 0;
    CHECK(n == 4 && states[3] == SIM_FRAME_CACHED, "4 quadros no cache");
    int dom = simnode_object(&s, &t->nodes[gn]);
    uint64_t k0 = smoke_sim_key(&s, dom);
    scene_evaluate(&s, 0);
    CHECK(smoke_sim_key(&s, dom) == k0, "nada mudou: o mesmo quadro do cache");
    int en = sn_find(t, SIM_NODE_GAS_EMITTER);
    t->nodes[en].in[sn_in(t, en, "temperature")][0] = 3.0f;
    sn_sync(&s);
    s.frame_current = 4;
    scene_evaluate(&s, 0); // the emitter changed: the cache is outdated and simulated again (no deferral in the tests)
    n = st && st->frame_states ? st->frame_states(&s, 0, 1, 4, states) : 0;
    CHECK(smoke_sim_key(&s, dom) != k0 && n == 4 && states[3] == SIM_FRAME_CACHED, "mudar o emissor refaz a simulação");
    smoke_sim_force_cpu(false);
    scene_clear(&s);
}

static void test_simtree_bench(void) {
    Scene s;
    scene_init_empty(&s);
    NodeTree* t = simtree_ensure(&s);
    for (int i = 0; i < 8; i++) simtemplate_apply(&s, t, i % 2, v3((float)i * 6.0f, 0, 0));
    for (int i = 0; i < 300; i++) scene_add_primitive(&s, PRIM_CUBE, v3((float)i, 20, 0)); // a busy scene
    printf("árvore: %d nodes, %d ligações, cena com %d objetos\n", t->node_count, t->link_count, s.object_count);
    double t0 = tl_time_seconds();
    int reps = 2000;
    for (int i = 0; i < reps; i++) (void)simtree_needs_sync(&s, t);
    double t1 = tl_time_seconds();
    for (int i = 0; i < 200; i++) simtree_pull(&s, t);
    double t2 = tl_time_seconds();
    int gn = sn_find(t, SIM_NODE_GAS);
    for (int i = 0; i < 100; i++) {
        t->nodes[gn].in[sn_in(t, gn, "voxel_size")][0] = 0.05f + 0.0001f * (float)i;
        simtree_sync(&s, t, s.cursor, NULL);
    }
    double t3 = tl_time_seconds();
    printf("ver se mudou (hash): %.4f ms; voltar das Propriedades (pull): %.3f ms; sincronizar uma mudança: %.3f ms\n",
           (t1 - t0) * 1000.0 / reps, (t2 - t1) * 1000.0 / 200, (t3 - t2) * 1000.0 / 100);
    scene_clear(&s);
}

static int make_simulation_scene(const char* path) {
    Scene s;
    scene_init_default(&s);
    NodeTree* t = simtree_ensure(&s);
    simtemplate_apply(&s, t, 4 + smoke_preset_find("campfire"), v3(-3, 0, 0));
    simtemplate_apply(&s, t, 4 + smoke_preset_count() + LQP_DAM_BREAK, v3(3, 0, 0));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_simtree_all(void) {
    test_simtree_defs();
    test_simtree_links();
    test_simtree_gas();
    test_simtree_liquid_terrain_particles();
    test_simtree_templates();
    test_simtree_adopt();
    test_simtree_tlend();
    test_simtree_live();
}

static int test_simtree_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "simulation-scene") == 0) return make_simulation_scene(argv[2]);
    if (strcmp(argv[1], "bench-simnodes") == 0) {
        test_simtree_bench();
        return 0;
    }
    test_simtree_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
