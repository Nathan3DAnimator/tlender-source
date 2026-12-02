// Crowds (crowd.h, the Crowd workspace): the node types and their flows, the pose cache of a character (its clips in
// place, the root motion taken out and kept), the crowd anim graph (states, transitions, the blend space by speed),
// root motion that never snaps back at a loop, the playback following the speed (the feet), the spreading (spacing,
// on the ground, no spawn in a repeller), avoidance, walls and repellers, determinism and the cache, .tlend v86, the
// render's instances (CPU x GPU) and the demo.
// tlender_tests crowd | bench-crowd [agents...] | crowd-scene <file>
#include "animgraph.h"
#include "crowd.h"
#include "crowd_internal.h"
#include "fileio.h"
#include "io_abc.h"
#include "io_usd.h"
#include "rt_engine.h"
#include "sim.h"

static View3D cw_view; // the view the .tlend files keep

static int cw_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int cw_find(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static int cw_add(NodeTree* t, int type, const char* image) {
    int n = nodetree_add_node(t, type, 0, 0);
    if (n >= 0 && image) snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", image);
    return n;
}

static bool cw_link(NodeTree* t, int from, int to, const char* sock) {
    return nodetree_link(t, from, 0, to, crowdnode_input(t->nodes[to].type, sock));
}

static void cw_set(NodeTree* t, int n, const char* name, float v) { crowdnode_set_value(&t->nodes[n], name, v); }

static void cw_setv(NodeTree* t, int n, const char* name, vec3 v) {
    int i = crowdnode_input(t->nodes[n].type, name);
    if (i >= 0) t->nodes[n].in[i][0] = v.x, t->nodes[n].in[i][1] = v.y, t->nodes[n].in[i][2] = v.z;
}

// An empty scene with the demo character "Pessoa" (at -50, 0: out of the way) and a crowd tree with one agent type
// (its locomotion graph), a distribution and a simulation; returns the simulation node.
typedef struct CwRig {
    int arm, agent, graph_node, dist, sim, move, avoid;
} CwRig;

static CwRig cw_scene(Scene* s, int count, vec3 center, vec3 size) {
    CwRig r;
    memset(&r, 0, sizeof r);
    scene_init_empty(s);
    s->fps = 24.0f;
    s->frame_start = 1;
    s->frame_end = 250;
    static const float BLUE[3] = { 0.1f, 0.3f, 0.7f };
    r.arm = crowd_demo_character(s, "Pessoa", v3(-50, 0, 0), BLUE);
    NodeTree* t = crowdtree_ensure(s);
    int g = crowd_graph_template(s, r.arm, NULL);
    r.agent = cw_add(t, CROWD_NODE_AGENT, "Pessoa");
    r.graph_node = cw_add(t, CROWD_NODE_ANIMGRAPH, scene_graph(s, g)->name);
    cw_link(t, r.graph_node, r.agent, "Anim Graph");
    cw_set(t, r.agent, "time_offset", 0.0f);
    cw_set(t, r.agent, "scale_min", 1.0f);
    cw_set(t, r.agent, "scale_max", 1.0f);
    r.dist = cw_add(t, CROWD_NODE_DISTRIBUTE, NULL);
    cw_set(t, r.dist, "count", (float)count);
    cw_setv(t, r.dist, "center", center);
    cw_setv(t, r.dist, "size", size);
    r.sim = cw_add(t, CROWD_NODE_SIM, NULL);
    cw_set(t, r.sim, "end", 1000.0f);
    cw_link(t, r.agent, r.sim, "Agents");
    cw_link(t, r.dist, r.sim, "Distribution");
    r.move = r.avoid = -1;
    return r;
}

static int cw_move(Scene* s, CwRig* r, int mode, const char* object, float speed) {
    NodeTree* t = s->crowd_tree;
    r->move = cw_add(t, CROWD_NODE_MOVE, object);
    cw_set(t, r->move, "mode", (float)mode);
    cw_set(t, r->move, "speed", speed);
    cw_set(t, r->move, "speed_var", 0.0f);
    cw_set(t, r->move, "run_share", 0.0f);
    cw_set(t, r->move, "wander", 0.0f);
    cw_link(t, r->move, r->sim, "Behaviors");
    return r->move;
}

// The frames start..end of crowd 0 (every agent), as the timeline plays them.
static CrowdAgentFrame* cw_play(Scene* s, int start, int end, int* n) {
    *n = 0;
    CrowdAgentFrame* all = NULL;
    for (int f = start; f <= end; f++) {
        s->frame_current = f;
        int k = 0;
        const CrowdAgentFrame* fr = crowd_frame(s, 0, f, &k);
        if (!fr) break;
        if (!all) {
            *n = k;
            all = malloc(sizeof *all * (size_t)k * (size_t)(end - start + 1));
            if (!all) return NULL;
        }
        memcpy(all + (size_t)(f - start) * (size_t)k, fr, sizeof *fr * (size_t)k);
    }
    return all;
}

// --- Node types and flows ---

static void test_crowd_defs(void) {
    printf("multidão: tipos de node e fluxos\n");
    const NodeDef* defs[32];
    int n = crowdnode_add_list(defs, 32);
    CHECK(n == CROWD_NODE_TYPE_COUNT, "todos os tipos no menu Adicionar (%d de %d)", n, CROWD_NODE_TYPE_COUNT);
    for (int i = 0; i < n; i++) {
        const NodeDef* d = defs[i];
        CHECK(node_def(d->type) == d && node_def_by_idname(d->idname) == d, "%s: node_def e por idname", d->idname);
        CHECK(crowdnode_description(d->type) && crowdnode_description(d->type)[0], "%s: descrição", d->idname);
        CHECK(d->category >= NODECAT_CROWD_AGENT && d->category <= NODECAT_CROWD_SOLVER, "%s: categoria", d->idname);
        for (int k = 0; k < d->nout; k++) CHECK(d->out[k].kind >= CROWDF_AGENT, "%s: saída com tipo de fluxo", d->idname);
        for (int k = 0; k < d->nin; k++)
            if (d->in[k].type == SOCK_SHADER) CHECK(d->in[k].kind >= CROWDF_AGENT, "%s: entrada de fluxo com tipo", d->idname);
            else CHECK(!socket_linkable(&d->in[k]), "%s: ajuste %s sem socket", d->idname, d->in[k].name);
        for (int j = 0; j < i; j++) CHECK(strcmp(defs[j]->idname, d->idname) != 0, "idname único %s", d->idname);
        Node nd;
        node_init(&nd, d->type);
        CHECK(nd.type == d->type && nd.image[0] == 0, "%s: node_init", d->idname);
        for (int k = 0; k < d->nin; k++)
            if (d->in[k].type != SOCK_SHADER) CHECK(nd.in[k][0] == d->in[k].def[0], "%s: padrão de %s", d->idname, d->in[k].name);
    }
    // the flows: only the same kind; many agents and behaviors into one simulation
    NodeTree* t = malloc(sizeof *t);
    nodetree_init(t);
    int a1 = nodetree_add_node(t, CROWD_NODE_AGENT, 0, 0), a2 = nodetree_add_node(t, CROWD_NODE_AGENT, 0, 0);
    int ag = nodetree_add_node(t, CROWD_NODE_ANIMGRAPH, 0, 0), di = nodetree_add_node(t, CROWD_NODE_DISTRIBUTE, 0, 0);
    int mv = nodetree_add_node(t, CROWD_NODE_MOVE, 0, 0), av = nodetree_add_node(t, CROWD_NODE_AVOID, 0, 0);
    int sim = nodetree_add_node(t, CROWD_NODE_SIM, 0, 0);
    CHECK(cw_link(t, a1, sim, "Agents") && cw_link(t, a2, sim, "Agents"), "dois tipos de agente na mesma simulação");
    CHECK(!cw_link(t, a1, sim, "Distribution") && !cw_link(t, di, sim, "Agents") && !cw_link(t, ag, sim, "Behaviors"),
          "fluxos de tipos diferentes não ligam");
    CHECK(cw_link(t, mv, sim, "Behaviors") && cw_link(t, av, sim, "Behaviors"), "dois comportamentos");
    CHECK(cw_link(t, ag, a1, "Anim Graph") && cw_link(t, di, sim, "Distribution"), "anim graph no agente, distribuição");
    int links = 0;
    for (int i = 0; i < t->link_count; i++) links += t->links[i].to == sim;
    CHECK(links == 5, "5 ligações na simulação (%d)", links);
    uint64_t h = crowdtree_hash(t);
    t->nodes[mv].x += 50.0f;
    t->nodes[mv].selected = true;
    CHECK(crowdtree_hash(t) == h, "mover / selecionar um node não muda o hash");
    crowdnode_set_value(&t->nodes[mv], "speed", 2.0f);
    CHECK(crowdtree_hash(t) != h, "um valor muda o hash");
    // availability: the area's fields only for the area, the direction only for that mode
    int ci = crowdnode_input(CROWD_NODE_DISTRIBUTE, "center"), wi = crowdnode_input(CROWD_NODE_DISTRIBUTE, "width");
    CHECK(node_input_available(&t->nodes[di], ci) && !node_input_available(&t->nodes[di], wi), "Distribuir: área mostra o centro");
    crowdnode_set_value(&t->nodes[di], "mode", CROWD_DIST_CURVE);
    CHECK(!node_input_available(&t->nodes[di], ci) && node_input_available(&t->nodes[di], wi), "Distribuir: curva mostra a largura");
    free(t);
}

// --- The pose cache ---

static void test_crowd_pose_cache(void) {
    printf("multidão: cache de poses (clipes no lugar, root motion)\n");
    Scene s;
    CwRig r = cw_scene(&s, 1, v3(0, 0, 0), v3(0, 0, 0));
    int idle = crowd_find_action(&s, r.arm, 0), walk = crowd_find_action(&s, r.arm, 1), run = crowd_find_action(&s, r.arm, 2);
    CHECK(idle >= 0 && walk >= 0 && run >= 0, "parado, andando e correndo achados pelo nome");
    CrowdTypeDesc ty;
    memset(&ty, 0, sizeof ty);
    ty.object = r.arm;
    ty.forward = CROWD_AXIS_PX;
    ty.up = CROWD_AXIS_PZ;
    int acts[3] = { idle, walk, run };
    CrowdTypeCache c;
    memset(&c, 0, sizeof c);
    CHECK(crowd_type_build(&s, &ty, acts, 3, &c), "o cache do personagem");
    CHECK(c.part_count == 4 && c.clip_count == 3, "4 partes (pele, camisa, calça, sapatos) e 3 clipes (%d, %d)", c.part_count, c.clip_count);
    int ci = crowd_type_clip(&c, idle), cw = crowd_type_clip(&c, walk), cr = crowd_type_clip(&c, run);
    CHECK(ci >= 0 && !c.clips[ci].root_motion, "parado: sem root motion");
    CHECK(cw >= 0 && c.clips[cw].root_motion && fabsf(c.clips[cw].speed - 1.4f) < 0.03f, "andando: root motion a 1,4 m/s (%.3f)",
          cw >= 0 ? c.clips[cw].speed : 0.0f);
    CHECK(cr >= 0 && c.clips[cr].root_motion && fabsf(c.clips[cr].speed - 3.6f) < 0.05f, "correndo: 3,6 m/s (%.3f)",
          cr >= 0 ? c.clips[cr].speed : 0.0f);
    CHECK(c.samples == 1 + c.clips[0].count + c.clips[1].count + c.clips[2].count, "amostras: repouso + um quadro de cada clipe");
    CHECK(c.bmax.z > 1.7f && c.bmax.z < 1.9f && c.bmin.z > -0.1f && c.bmax.x > 0.12f, "o personagem em pé, olhando para +X (%.2f, %.2f)",
          c.bmax.z, c.bmax.x);
    // in place: the first and the last frame of the walk are the same pose (the root's motion is out of the vertices)
    float worst = 0.0f;
    for (int p = 0; p < c.part_count && cw >= 0; p++) {
        const CrowdPart* pt = &c.parts[p];
        const float* a = pt->vat + (size_t)c.clips[cw].first * pt->corners * 6;
        const float* b = pt->vat + (size_t)(c.clips[cw].first + c.clips[cw].count - 1) * pt->corners * 6;
        for (uint32_t v = 0; v < pt->corners; v++)
            for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(a[v * 6 + k] - b[v * 6 + k]));
    }
    CHECK(worst < 2e-3f, "andando no lugar: o fim do ciclo = o começo (%.2e m)", worst);
    // the root unwrapped: 2.5 cycles further = 2.5 cycles of motion
    if (cw >= 0) {
        const CrowdClip* cl = &c.clips[cw];
        float len = cl->end - cl->start;
        vec3 r0 = crowd_clip_root(&c, cw, cl->start), r1 = crowd_clip_root(&c, cw, cl->start + 2.5f * len);
        CHECK(fabsf((r1.x - r0.x) - 2.5f * 1.4f * len / 24.0f) < 0.02f, "a raiz contínua entre os ciclos (%.3f m)", r1.x - r0.x);
        bool mono = true;
        for (int k = 1; k < 200; k++)
            mono = mono && crowd_clip_root(&c, cw, cl->start + 0.03f * k).x > crowd_clip_root(&c, cw, cl->start + 0.03f * (k - 1)).x;
        CHECK(mono, "a raiz só anda para a frente, também ao repetir o ciclo");
    }
    // the pose blend: one sample = the cache; two halves = the mean
    CrowdPose pose = { 1, { (int16_t)cw }, { c.clips[cw].start + 3.0f }, { 1.0f } };
    const CrowdPart* p0 = &c.parts[0];
    float* pos = malloc(sizeof(float) * 3 * p0->corners), *nrm = malloc(sizeof(float) * 3 * p0->corners);
    crowd_part_pose(&c, 0, &pose, pos, nrm);
    const float* src = p0->vat + (size_t)(c.clips[cw].first + 3) * p0->corners * 6;
    float d = 0.0f;
    for (uint32_t v = 0; v < p0->corners; v++)
        for (int k = 0; k < 3; k++) d = fmaxf(d, fabsf(pos[v * 3 + k] - src[v * 6 + k]));
    CHECK(d < 1e-5f, "uma amostra num quadro inteiro = o cache (%.1e)", d);
    float nl = sqrtf(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
    CHECK(fabsf(nl - 1.0f) < 1e-3f, "normais unitárias");
    free(pos);
    free(nrm);
    crowd_type_free(&c);
    // another forward axis: a character facing -Y said so turns its toes to +Y of the agent space (left of +X)
    ty.forward = CROWD_AXIS_NY;
    memset(&c, 0, sizeof c);
    crowd_type_build(&s, &ty, acts, 0, &c);
    CHECK(c.valid && c.bmax.y > 0.12f && c.bmin.y > -0.25f, "eixo para frente -Y: os pés para +Y (%.2f, %.2f)", c.bmax.y, c.bmin.y);
    crowd_type_free(&c);
    // a prop: a mesh, one part, only the rest pose
    int box = scene_add_primitive(&s, PRIM_CUBE, v3(5, 0, 1));
    ty.object = box;
    ty.forward = CROWD_AXIS_PX;
    memset(&c, 0, sizeof c);
    CHECK(crowd_type_build(&s, &ty, NULL, 0, &c) && c.part_count == 1 && c.clip_count == 0 && c.samples == 1, "um objeto: uma parte, o repouso");
    CHECK(fabsf(c.bmin.z + 1.0f) < 1e-4f && fabsf(c.bmax.z - 1.0f) < 1e-4f, "o objeto em torno da sua origem");
    crowd_type_free(&c);
    scene_clear(&s);
}

// --- The crowd anim graph ---

static void test_crowd_graph(void) {
    printf("multidão: anim graph (estados, transições, blend space pela velocidade)\n");
    Scene s;
    CwRig r = cw_scene(&s, 1, v3(0, 0, 0), v3(0, 0, 0));
    int g = crowd_graph_template(&s, r.arm, "Teste");
    const AnimGraph* gr = scene_graph(&s, g);
    CHECK(gr && animgraph_find_param(gr, CROWD_PARAM_SPEED) >= 0, "o template tem o parâmetro speed");
    int acts[CROWD_MAX_CLIPS];
    int na = crowd_graph_actions(&s, g, acts, CROWD_MAX_CLIPS);
    CHECK(na == 3, "o grafo toca 3 actions (%d)", na);
    CrowdTypeDesc ty;
    memset(&ty, 0, sizeof ty);
    ty.object = r.arm;
    ty.forward = CROWD_AXIS_PX;
    ty.up = CROWD_AXIS_PZ;
    CrowdTypeCache c;
    memset(&c, 0, sizeof c);
    crowd_type_build(&s, &ty, acts, na, &c);
    CrowdGraphPlan* p = crowd_graph_plan(&s, g, &c);
    CHECK(p != NULL, "o plano do grafo");
    int walk = crowd_type_clip(&c, crowd_find_action(&s, r.arm, 1)), run = crowd_type_clip(&c, crowd_find_action(&s, r.arm, 2));
    int idle = crowd_type_clip(&c, crowd_find_action(&s, r.arm, 0));
    CHECK(fabsf(crowd_graph_natural_speed(p, &c, 1.4f) - 1.4f) < 0.05f && fabsf(crowd_graph_natural_speed(p, &c, 2.5f) - 2.5f) < 0.05f,
          "a velocidade natural do blend space segue a velocidade dentro dele");
    CHECK(fabsf(crowd_graph_natural_speed(p, &c, 0.7f) - 1.4f) < 0.05f, "abaixo da caminhada: a da caminhada (a taxa diminui)");
    CrowdAnimState st;
    crowd_anim_init(p, &st, 0.3f, 0.0f);
    CrowdAnimIn in = { 0.0f, 0.0f, 0.3f, 1.0f / 24.0f, 1.0f };
    CrowdPose pose;
    vec3 root;
    for (int k = 0; k < 24; k++) crowd_anim_step(p, &s, &c, &st, &in, &pose, &root);
    CHECK(pose.n == 1 && pose.clip[0] == idle && fabsf(root.x) < 1e-6f, "parado: o clipe parado, sem mover");
    in.speed = 1.4f;
    int blended = 0;
    float moved = 0.0f;
    for (int k = 0; k < 24; k++) {
        crowd_anim_step(p, &s, &c, &st, &in, &pose, &root);
        if (k < 6 && pose.n == 2) blended++; // the 0.3 s crossfade (7 frames)
        moved += root.x;
    }
    CHECK(blended >= 5, "parado -> andando: mistura durante a transição (%d quadros)", blended);
    CHECK(pose.n == 1 && pose.clip[0] == walk && pose.w[0] > 0.99f, "andando: só a caminhada depois da transição");
    CHECK(moved > 0.9f && moved < 1.45f, "a raiz andou ~1,4 m em 1 s (com a transição) (%.2f)", moved);
    in.speed = 2.5f;
    for (int k = 0; k < 12; k++) crowd_anim_step(p, &s, &c, &st, &in, &pose, &root);
    bool has_w = false, has_r = false;
    for (int k = 0; k < pose.n; k++) has_w |= pose.clip[k] == walk && pose.w[k] > 0.4f, has_r |= pose.clip[k] == run && pose.w[k] > 0.4f;
    CHECK(pose.n == 2 && has_w && has_r, "2,5 m/s: metade andando, metade correndo (blend space 1D)");
    CHECK(fabsf(root.x - 2.5f / 24.0f) < 0.03f, "e a raiz anda a 2,5 m/s (%.3f m no quadro)", root.x * 24.0f);
    in.speed = 0.0f;
    for (int k = 0; k < 24; k++) crowd_anim_step(p, &s, &c, &st, &in, &pose, &root);
    CHECK(pose.n == 1 && pose.clip[0] == idle, "parando: volta ao clipe parado");
    // a value changed in the graph makes the plan outdated
    CHECK(crowd_graph_plan_valid(p, &s, g, &c), "plano em dia");
    AnimGraph* gw = scene_graph(&s, g);
    gw->sms[0].trans[0].conds[0].value = 0.5f;
    CHECK(!crowd_graph_plan_valid(p, &s, g, &c), "mudar uma condição desatualiza o plano");
    crowd_graph_plan_free(p);
    crowd_type_free(&c);
    scene_clear(&s);
}

// --- Root motion over many cycles, the feet ---

// The world position of the lowest corner of the shoes (the planted foot) of agent 0 at each frame, and how far it
// slid between frames while it stayed the lowest, against how far the agent moved.
static float cw_foot_slide(Scene* s, const CrowdAgentFrame* all, int frames, int n) {
    const CrowdTypeCache* c = crowd_type_cache(s, 0, 0);
    if (!c) return 1e9f;
    int shoes = -1;
    for (int p = 0; p < c->part_count; p++)
        if (strstr(s->objects[c->parts[p].object].name, "sapatos")) shoes = p;
    if (shoes < 0) return 1e9f;
    const CrowdPart* pt = &c->parts[shoes];
    float* pos = malloc(sizeof(float) * 3 * pt->corners), *nrm = malloc(sizeof(float) * 3 * pt->corners);
    int prev_v = -1;
    vec3 prev_w = v3(0, 0, 0);
    double slide = 0.0, moved = 0.0;
    for (int f = 0; f < frames; f++) {
        const CrowdAgentFrame* a = &all[(size_t)f * n];
        crowd_part_pose(c, shoes, &a->pose, pos, nrm);
        int lo = 0;
        for (uint32_t v = 1; v < pt->corners; v++)
            if (pos[v * 3 + 2] < pos[lo * 3 + 2]) lo = (int)v;
        float ch = cosf(a->heading), sh = sinf(a->heading);
        vec3 w = v3(a->pos.x + (pos[lo * 3] * ch - pos[lo * 3 + 1] * sh) * a->scale, a->pos.y + (pos[lo * 3] * sh + pos[lo * 3 + 1] * ch) * a->scale, 0);
        if (f > 0) {
            vec3 pp = all[(size_t)(f - 1) * n].pos;
            float dm = hypotf(a->pos.x - pp.x, a->pos.y - pp.y);
            if (prev_v == lo) { // the same point on the ground: it should stay
                // the same corner of the previous frame, where it is now
                slide += hypotf(w.x - prev_w.x, w.y - prev_w.y);
                moved += dm;
            }
        }
        prev_v = lo;
        prev_w = w;
    }
    free(pos);
    free(nrm);
    return moved > 1e-6 ? (float)(slide / moved) : 1e9f;
}

static void test_crowd_root_motion(void) {
    printf("multidão: root motion sem teletransporte, a reprodução segue a velocidade (os pés)\n");
    for (int pass = 0; pass < 3; pass++) {
        // 0: root motion, the playback following the speed; 1: in place (the speed moves it); 2: in place, no fitting,
        // slower than the clip (the feet slide)
        Scene s;
        CwRig r = cw_scene(&s, 1, v3(0, 0, 0), v3(0, 0, 0));
        float speed = pass == 2 ? 0.9f : 1.4f;
        cw_move(&s, &r, CROWD_MOVE_DIRECTION, NULL, speed);
        cw_set(s.crowd_tree, r.agent, "root_motion", pass == 0 ? 1.0f : 0.0f);
        if (pass == 2) cw_set(s.crowd_tree, r.graph_node, "fit_speed", 0.0f);
        int n = 0, frames = 145; // 6 s: 6 walk cycles
        CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
        CHECK(all && n == 1, "um agente");
        if (!all) {
            scene_clear(&s);
            continue;
        }
        float dmax = 0.0f, dmin = 1e9f;
        bool back = false;
        for (int f = 30; f < frames; f++) { // after the start (speeding up)
            float dx = all[f].pos.x - all[f - 1].pos.x;
            dmax = fmaxf(dmax, dx);
            dmin = fminf(dmin, dx);
            back |= dx < 0.0f || fabsf(all[f].pos.y - all[f - 1].pos.y) > 0.05f;
        }
        float total = all[frames - 1].pos.x - all[0].pos.x;
        const char* what = pass == 0 ? "root motion" : pass == 1 ? "no lugar" : "no lugar, sem ajuste";
        CHECK(!back && dmin > 0.0f, "%s: nunca volta para trás (menor passo %.4f m)", what, dmin);
        CHECK(dmax < 2.0f * speed / 24.0f, "%s: sem saltos (maior passo %.4f m, ~%.4f esperado)", what, dmax, speed / 24.0f);
        CHECK(total > speed * 6.0f * 0.85f && total < speed * 6.0f * 1.1f, "%s: %.2f m em 6 s (~%.1f)", what, total, speed * 6.0f);
        float slide = cw_foot_slide(&s, all, frames, n);
        printf("  %s: passo %.4f..%.4f m, %.2f m em 6 s, o pé desliza %.0f%% do passo\n", pass == 0 ? "root motion" : pass == 1 ? "no lugar" : "no lugar sem ajuste", dmin, dmax, total, slide * 100.0f);
        if (pass < 2) CHECK(slide < 0.3f, "%s: o pé no chão quase não desliza (%.0f%% do passo)", what, slide * 100.0f);
        else CHECK(slide > 0.3f, "sem ajustar a reprodução à velocidade o pé desliza (%.0f%% do passo)", slide * 100.0f);
        free(all);
        scene_clear(&s);
    }
}

// --- Spreading the agents ---

static void test_crowd_spawn(void) {
    printf("multidão: distribuição (espaçamento, chão, repelente)\n");
    Scene s;
    CwRig r = cw_scene(&s, 80, v3(0, 0, 0), v3(12, 12, 0));
    NodeTree* t = s.crowd_tree;
    cw_set(t, r.dist, "spacing", 1.0f);
    // rolling ground under the area
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    for (int j = 0; j <= 20; j++)
        for (int i = 0; i <= 20; i++) {
            float x = -10.0f + i, y = -10.0f + j;
            mesh_add_vert(m, v3(x, y, 0.4f * sinf(x * 0.5f) + 0.2f * y));
        }
    for (int j = 0; j < 20; j++)
        for (int i = 0; i < 20; i++) {
            uint32_t a = (uint32_t)(j * 21 + i), q[4] = { a, a + 1, a + 22, a + 21 };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    Object* go = scene_new_object(&s, OBJ_MESH, "Chão", v3(0, 0, 0));
    go->mesh = mi;
    int gn = cw_add(t, CROWD_NODE_GROUND, "Chão");
    cw_link(t, gn, r.sim, "Ground");
    // a repeller no agent starts in
    int e = scene_add_empty(&s, v3(0, 0, 0));
    scene_rename_object(&s, e, "Fonte");
    int rp = cw_add(t, CROWD_NODE_REPELLER, "Fonte");
    cw_set(t, rp, "radius", 2.5f);
    cw_link(t, rp, r.sim, "Behaviors");
    scene_evaluate(&s, -1);
    int n = 0;
    const CrowdAgentFrame* f = crowd_frame(&s, 0, 1, &n);
    CHECK(f && n == 80, "80 agentes (%d)", n);
    float dmin = 1e9f, zerr = 0.0f, rmin = 1e9f;
    bool inside = true;
    for (int i = 0; f && i < n; i++) {
        inside &= fabsf(f[i].pos.x) <= 6.001f && fabsf(f[i].pos.y) <= 6.001f;
        for (int j = 0; j < i; j++) dmin = fminf(dmin, hypotf(f[i].pos.x - f[j].pos.x, f[i].pos.y - f[j].pos.y));
        // the ground is bilinear between the grid's points: compare with its triangles' plane near the agent
        float x = f[i].pos.x, y = f[i].pos.y;
        float zx0 = 0.4f * sinf(floorf(x) * 0.5f), zx1 = 0.4f * sinf((floorf(x) + 1.0f) * 0.5f);
        float zexp = zx0 + (zx1 - zx0) * (x - floorf(x)) + 0.2f * y;
        zerr = fmaxf(zerr, fabsf(f[i].pos.z - zexp));
        rmin = fminf(rmin, hypotf(x, y));
    }
    CHECK(inside, "todos na área");
    CHECK(dmin >= 0.999f, "espaçamento mínimo de 1 m (%.3f)", dmin);
    CHECK(zerr < 0.06f, "presos ao chão (%.3f m)", zerr);
    CHECK(rmin >= 2.5f, "nenhum nasce no repelente (mais perto: %.2f m)", rmin);
    // the same tree, the same agents (deterministic); another seed, others
    float x0 = f ? f[0].pos.x : 0.0f;
    crowd_runtime_reset(&s);
    f = crowd_frame(&s, 0, 1, &n);
    CHECK(f && f[0].pos.x == x0, "a mesma árvore: os mesmos agentes");
    cw_set(t, r.dist, "seed", 5.0f);
    f = crowd_frame(&s, 0, 1, &n);
    CHECK(f && f[0].pos.x != x0, "outra semente: outros lugares");
    // the types by weight
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(30, 0, 0));
    int ab = cw_add(t, CROWD_NODE_AGENT, s.objects[b].name);
    cw_set(t, ab, "weight", 3.0f);
    cw_link(t, ab, r.sim, "Agents");
    cw_set(t, r.dist, "count", 400.0f);
    cw_setv(t, r.dist, "size", v3(40, 40, 0));
    crowd_frame(&s, 0, 1, &n); // (the area outside the ground keeps z 0)
    f = crowd_frame(&s, 0, 1, &n);
    int nb = 0;
    for (int i = 0; f && i < n; i++) nb += f[i].type == 1;
    CHECK(n > 300 && nb > n * 0.65f && nb < n * 0.85f, "pesos 1 : 3 entre os tipos (%d de %d)", nb, n);
    scene_clear(&s);
}

// --- Avoidance, walls, repellers ---

static float cw_min_gap(const CrowdAgentFrame* all, int frames, int n, float radius) {
    float worst = 1e9f;
    for (int f = 0; f < frames; f++) {
        const CrowdAgentFrame* a = all + (size_t)f * n;
        for (int i = 0; i < n; i++)
            for (int j = 0; j < i; j++) worst = fminf(worst, hypotf(a[i].pos.x - a[j].pos.x, a[i].pos.y - a[j].pos.y) - 2.0f * radius);
    }
    return worst;
}

static void test_crowd_avoid(void) {
    printf("multidão: desvio dos outros\n");
    float gaps[2];
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        CwRig r = cw_scene(&s, 40, v3(0, 0, 0), v3(24, 24, 0));
        int e = scene_add_empty(&s, v3(0, 0, 0));
        scene_rename_object(&s, e, "Alvo");
        cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
        cw_set(s.crowd_tree, r.move, "arrive", 0.5f);
        cw_set(s.crowd_tree, r.dist, "spacing", 2.0f);
        if (pass == 1) {
            r.avoid = cw_add(s.crowd_tree, CROWD_NODE_AVOID, NULL);
            cw_link(s.crowd_tree, r.avoid, r.sim, "Behaviors");
        }
        int n = 0, frames = 240;
        CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
        gaps[pass] = all ? cw_min_gap(all, frames, n, 0.35f) : -1e9f;
        free(all);
        scene_clear(&s);
    }
    printf("  desvio: folga mínima sem %.2f m, com %.2f m\n", gaps[0], gaps[1]);
    CHECK(gaps[0] < -0.4f, "sem desvio eles se atravessam no alvo (folga %.2f m)", gaps[0]);
    CHECK(gaps[1] > -0.25f, "com desvio quase não se tocam (folga %.2f m)", gaps[1]);
}

static void test_crowd_walls(void) {
    printf("multidão: paredes e repelentes\n");
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        CwRig r = cw_scene(&s, 30, v3(-7, 0, 0), v3(5, 5, 0));
        int e = scene_add_empty(&s, v3(9, 0, 0));
        scene_rename_object(&s, e, "Alvo");
        cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
        cw_set(s.crowd_tree, r.move, "arrive", 1.0f);
        r.avoid = cw_add(s.crowd_tree, CROWD_NODE_AVOID, NULL);
        cw_link(s.crowd_tree, r.avoid, r.sim, "Behaviors");
        int wall = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1));
        scene_rename_object(&s, wall, "Parede");
        s.objects[wall].scale = v3(0.25f, 4.0f, 1.0f);
        if (pass == 1) {
            int wn = cw_add(s.crowd_tree, CROWD_NODE_OBSTACLES, NULL);
            cw_link(s.crowd_tree, wn, r.sim, "Behaviors");
        }
        int n = 0, frames = 720;
        CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
        int inside = 0, through = 0, arrived = 0;
        for (int f = 1; all && f < frames; f++)
            for (int i = 0; i < n; i++) {
                vec3 p = all[(size_t)f * n + i].pos, q = all[(size_t)(f - 1) * n + i].pos;
                if (fabsf(p.x) < 0.25f && fabsf(p.y) < 4.0f) inside++;
                if (q.x < 0.0f && p.x >= 0.0f && fabsf(p.y) < 4.0f) through++; // crossed the wall's plane on it
            }
        for (int i = 0; all && i < n; i++) arrived += all[(size_t)(frames - 1) * n + i].pos.x > 4.0f;
        if (pass == 0) CHECK(through > n / 2, "sem o node Paredes eles atravessam a parede (%d)", through);
        else {
            CHECK(inside == 0 && through == 0, "com o node Paredes ninguém entra nem atravessa (%d, %d)", inside, through);
            CHECK(arrived > n * 0.6f, "e contornam a parede até o alvo (%d de %d)", arrived, n);
            printf("  paredes: %d de %d contornaram até o alvo\n", arrived, n);
        }
        free(all);
        scene_clear(&s);
    }
    // a repeller on the way
    Scene s;
    CwRig r = cw_scene(&s, 25, v3(-8, 0, 0), v3(3, 3, 0));
    cw_move(&s, &r, CROWD_MOVE_DIRECTION, NULL, 1.4f);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    scene_rename_object(&s, e, "Fonte");
    int rp = cw_add(s.crowd_tree, CROWD_NODE_REPELLER, "Fonte");
    cw_set(s.crowd_tree, rp, "radius", 2.0f);
    cw_link(s.crowd_tree, rp, r.sim, "Behaviors");
    int n = 0, frames = 360;
    CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
    float rmin = 1e9f;
    int past = 0;
    for (int f = 0; all && f < frames; f++)
        for (int i = 0; i < n; i++) rmin = fminf(rmin, hypotf(all[(size_t)f * n + i].pos.x, all[(size_t)f * n + i].pos.y));
    for (int i = 0; all && i < n; i++) past += all[(size_t)(frames - 1) * n + i].pos.x > 4.0f;
    CHECK(rmin >= 2.0f + 0.35f - 0.02f, "ninguém entra no repelente (mais perto do centro: %.2f m)", rmin);
    printf("  repelente: mais perto do centro %.2f m, passaram %d de %d\n", rmin, past, n);
    CHECK(past == n, "e todos passam por ele (%d de %d)", past, n);
    free(all);
    scene_clear(&s);
}

// An animated object crossing the crowd's way (relatório #76: "the crowd doesn't react to animated objects"): a 2 m box
// sliding across their path along Y as they walk along X. They go round it, slow down or wait (ORCA with its velocity),
// with no Avoid nor Walls node, and keep going.
static void test_crowd_moving_obstacle(void) {
    printf("multidão: um objeto animado atravessando o caminho\n");
    {   // ORCA alone: an object faster than the agent can get away from (no velocity is free): as a hard line (a static
        // obstacle's) the program gave up and kept the wanted velocity, straight into it; a moving one is a soft line
        CrowdOrcaNb ob = { 0.0f, -2.85f, 0.0f, 3.82f, 1.56f, false, true };
        float ox = 0, oy = 0;
        crowd_orca_velocity(-1.16f, 1.41f, 1.51f, 0.20f, 0.35f, 2.12f, 1.4f, 0.0f, &ob, 1, 3.0f, 1.0f / 24.0f, &ox, &oy);
        CHECK(fabsf(ox - 1.4f) > 0.1f || fabsf(oy) > 0.1f, "ORCA: um objeto rápido demais para fugir ainda muda a velocidade (%.2f, %.2f)", ox, oy);
    }
    Scene s;
    CwRig r = cw_scene(&s, 16, v3(-8, 0, 0), v3(3, 3, 0));
    cw_move(&s, &r, CROWD_MOVE_DIRECTION, NULL, 1.4f);
    int box = scene_add_primitive(&s, PRIM_CUBE, v3(0, -12, 1));
    scene_rename_object(&s, box, "Carro");
    anim_key_object(&s, box, 1, KEY_LOC, 0, 0);
    s.objects[box].loc = v3(0, 12, 1);
    anim_key_object(&s, box, 240, KEY_LOC, 0, 0);
    // played as the timeline does: the scene evaluated at each frame (the box where its keys put it), then the crowd
    int n = 0, frames = 360, near = 0;
    float gap = 1e9f;
    bool ok = true;
    for (int f = 1; f <= frames && ok; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        vec3 c = object_world_pos(&s.objects[box]);
        const CrowdAgentFrame* fr = crowd_frame(&s, 0, f, &n);
        ok = fr != NULL;
        for (int i = 0; ok && i < n; i++) {
            float g = fmaxf(fabsf(fr[i].pos.x - c.x), fabsf(fr[i].pos.y - c.y)) - 1.0f; // outside the 2 m box (square distance)
            gap = fminf(gap, g);
            near += g < 1.5f;
        }
    }
    int past = 0;
    const CrowdAgentFrame* last = ok ? crowd_frame(&s, 0, frames, &n) : NULL;
    for (int i = 0; last && i < n; i++) past += last[i].pos.x > 4.0f;
    printf("  objeto animado: folga mínima %.2f m (%d vezes a menos de 1,5 m), passaram %d de %d\n", gap, near, past, n);
    CHECK(ok && near > 0, "o objeto passa perto da multidão (o teste cruza os caminhos: %d)", near);
    CHECK(ok && gap > 0.15f, "ninguém entra no objeto que passa (folga mínima %.2f m)", gap);
    CHECK(past >= n * 3 / 4, "e seguem depois que ele passa (%d de %d)", past, n);
    scene_clear(&s);
}

// --- Determinism, the cache, jumps, .tlend ---

static void test_crowd_cache(void) {
    printf("multidão: determinismo, cache, saltos, bake, .tlend v86\n");
    Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8);
    int added = crowd_demo_build(&s);
    CHECK(added >= 20 && crowd_count(&s) == 2, "a demonstração: %d nodes, 2 multidões", added);
    scene_evaluate(&s, -1);
    CrowdStats st;
    crowd_stats(&s, 0, &st);
    CHECK(st.agents > 100 && st.types == 3 && !st.warning[0], "praça: %d agentes, 3 tipos, sem avisos (%s)", st.agents, st.warning);
    crowd_stats(&s, 1, &st);
    CHECK(st.agents > 30 && st.types == 2 && !st.warning[0], "caminho: %d agentes (%s)", st.agents, st.warning);
    // a jump to 40 = playing to 40
    int n1 = 0, n2 = 0;
    const CrowdAgentFrame* f = crowd_frame(&s, 0, 40, &n1);
    CrowdAgentFrame* jump = f ? malloc(sizeof *f * (size_t)n1) : NULL;
    if (jump) memcpy(jump, f, sizeof *f * (size_t)n1);
    crowd_runtime_reset(&s);
    for (int fr = 1; fr <= 40; fr++) {
        s.frame_current = fr;
        crowd_evaluate(&s);
    }
    f = crowd_current(&s, 0, &n2, NULL);
    CHECK(jump && f && n1 == n2 && memcmp(jump, f, sizeof *f * (size_t)n1) == 0, "saltar para o quadro 40 = tocar até ele");
    uint8_t states[60];
    const SimType* tp = sim_type_find("CROWD");
    CHECK(tp != NULL, "o tipo de simulação CROWD registrado");
    if (tp) {
        tp->frame_states(&s, 0, 1, 60, states);
        CHECK(states[0] == SIM_FRAME_CACHED && states[39] == SIM_FRAME_CACHED && states[40] == SIM_FRAME_NONE, "quadros 1-40 no cache");
        char err[128] = "";
        CHECK(tp->bake(&s, 0, 0, err, sizeof err), "bake");
        tp->frame_states(&s, 0, 200, 50, states);
        CHECK(states[0] == SIM_FRAME_BAKED && states[49] == SIM_FRAME_BAKED, "bake: o intervalo inteiro");
        // a baked crowd keeps its frames when a setting changes
        int sim = cw_find(s.crowd_tree, CROWD_NODE_SIM);
        crowdnode_set_value(&s.crowd_tree->nodes[sim], "seed", 99.0f);
        f = crowd_frame(&s, 0, 40, &n2);
        CHECK(f && jump && memcmp(jump, f, sizeof *f * (size_t)n1) == 0, "com bake, mudar um ajuste não refaz");
        tp->free_bake(&s, 0);
        f = crowd_frame(&s, 0, 40, &n2);
        CHECK(f && jump && memcmp(jump, f, sizeof *f * (size_t)n1) != 0, "liberado o bake, a semente nova vale");
        crowdnode_set_value(&s.crowd_tree->nodes[sim], "seed", 0.0f);
    }
    // .tlend v86: the tree and the same crowd
    view3d_init(&cw_view);
    const char* path = "crowd_roundtrip.tlend";
    char err[256] = "";
    CHECK(scene_save_file(&s, &cw_view, path, err, sizeof err), "salvar: %s", err);
    Scene* l = calloc(1, sizeof *l);
    CHECK(l && scene_load_file(l, &cw_view, path, err, sizeof err), "abrir: %s", err);
    if (l && l->crowd_tree) {
        const NodeTree* a = s.crowd_tree, * b = l->crowd_tree;
        bool same = a->node_count == b->node_count && a->link_count == b->link_count;
        for (int i = 0; same && i < a->node_count; i++)
            same = a->nodes[i].type == b->nodes[i].type && strcmp(a->nodes[i].image, b->nodes[i].image) == 0 &&
                   strcmp(a->nodes[i].label, b->nodes[i].label) == 0 &&
                   memcmp(a->nodes[i].in, b->nodes[i].in, sizeof(float) * 4 * (size_t)node_def(a->nodes[i].type)->nin) == 0;
        for (int i = 0; same && i < a->link_count; i++) same = memcmp(&a->links[i], &b->links[i], sizeof a->links[i]) == 0;
        CHECK(same, "a árvore volta igual (%d nodes, %d ligações)", b->node_count, b->link_count);
        scene_evaluate(l, -1);
        int n3 = 0;
        crowd_runtime_reset(&s);
        f = crowd_frame(&s, 0, 30, &n1);
        CrowdAgentFrame* a30 = f ? malloc(sizeof *f * (size_t)n1) : NULL;
        if (a30) memcpy(a30, f, sizeof *f * (size_t)n1);
        const CrowdAgentFrame* g30 = crowd_frame(l, 0, 30, &n3);
        float worst = a30 && g30 && n1 == n3 ? 0.0f : 1e9f;
        for (int i = 0; a30 && g30 && n1 == n3 && i < n1; i++) worst = fmaxf(worst, v3_len(v3_sub(a30[i].pos, g30[i].pos)));
        CHECK(worst < 1e-3f, "aberta, a multidão é a mesma no quadro 30 (%.1e m)", worst);
        free(a30);
    } else {
        CHECK(false, "a árvore de multidões no arquivo");
    }
    if (l) {
        crowd_runtime_reset(l);
        scene_clear(l);
        free(l);
    }
    remove(path);
    free(jump);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- The render ---

static void test_crowd_render_tints(void);
static void test_crowd_realtime(void);

static void test_crowd_render(void) {
    printf("multidão: render (instâncias, poses compartilhadas, CPU × GPU)\n");
    Scene s;
    CwRig r = cw_scene(&s, 6, v3(0, 0, 0), v3(4, 4, 0));
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    cw_set(s.crowd_tree, r.dist, "spacing", 1.2f);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(4, 4, 1);
    s.frame_current = 12;
    scene_evaluate(&s, -1);
    struct ParticleInstance* inst = NULL;
    int ninst = 0;
    int added = crowd_render_instances(&s, true, &inst, &ninst);
    CHECK(added == 6 * 4 && ninst == 24, "6 agentes × 4 partes (%d)", added);
    CHECK(crowd_render_mesh_count() <= 24 && crowd_render_mesh_count() >= 4, "as poses em malhas (%d)", crowd_render_mesh_count());
    free(inst);
    crowd_render_free();
    // standing still in the same pose: one mesh per part for everyone
    cw_set(s.crowd_tree, r.agent, "time_offset", 0.0f);
    inst = NULL;
    ninst = 0;
    crowd_render_instances(&s, true, &inst, &ninst);
    CHECK(crowd_render_mesh_count() == 4, "parados na mesma pose: uma malha por parte (%d)", crowd_render_mesh_count());
    free(inst);
    crowd_render_free();
    RenderCamera cam = cam_down(v3(0, 0, 6), 3.0f, 96, 96);
    RenderScene rs;
    char err[256] = "";
    bool ok = render_scene_build_ex(&s, &cam, 4, &rs, err, sizeof err);
    uint32_t with = ok ? rs.ntris : 0;
    if (ok) render_scene_free(&rs);
    cw_set(s.crowd_tree, r.sim, "show_render", 0.0f);
    cw_set(s.crowd_tree, r.sim, "show_viewport", 0.0f);
    ok = render_scene_build_ex(&s, &cam, 4, &rs, err, sizeof err);
    uint32_t without = ok ? rs.ntris : 0;
    if (ok) render_scene_free(&rs);
    const CrowdTypeCache* c = crowd_type_cache(&s, 0, 0);
    uint32_t per = 0;
    for (int p = 0; c && p < c->part_count; p++) per += c->parts[p].index_count / 3;
    CHECK(with == without + 6 * per, "os triângulos dos agentes no render (%u = %u + 6 × %u)", with, without, per);
    cw_set(s.crowd_tree, r.sim, "show_render", 1.0f);
    cw_set(s.crowd_tree, r.sim, "show_viewport", 1.0f);
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    cw_set(s.crowd_tree, r.sim, "show_render", 0.0f);
    cw_set(s.crowd_tree, r.sim, "show_viewport", 0.0f);
    float* e = cpu_image(&s, &cam, 64);
    float ma = a ? image_mean(a, 96, 96) : -1, mb = b ? image_mean(b, 96, 96) : -1, me = e ? image_mean(e, 96, 96) : -1;
    printf("  render: média com agentes %.4f (GPU %.4f), sem %.4f\n", ma, mb, me);
    CHECK(a && e && fabsf(ma - me) > 0.01f * me, "os agentes aparecem no render (média %.4f, sem eles %.4f)", ma, me);
    if (a && b) CHECK(fabsf(ma - mb) <= 0.02f * ma, "CPU %.4f × GPU %.4f", ma, mb);
    free(a), free(b), free(e);
    crowd_runtime_reset(&s);
    scene_clear(&s);
    test_crowd_render_tints();
    test_crowd_realtime();
}

// --- The templates ---

// --- Smoothness: no agent trembles (heading or place going back and forth, idle <-> walk flipping) ---

typedef struct CwJitter {
    int turn_flips;  // the heading turning one way, then the other, by more than 1 degree a frame each
    int move_flips;  // the step going back against the one before (both over 2 mm)
    int pose_flips;  // the main clip changing and back within half a second
    long samples;    // agent-frames looked at
} CwJitter;

static CwJitter cw_jitter(const CrowdAgentFrame* all, int frames, int n) {
    CwJitter j;
    memset(&j, 0, sizeof j);
    const float deg = TL_PI / 180.0f;
    for (int i = 0; i < n; i++) {
        // stopped (under the template's 0.15 m/s) or walking (over its 0.3 m/s): the idle / locomotion states
        int last_change = -100, prev_clip = all[i].speed > 0.3f, before_clip = prev_clip;
        for (int f = 2; f < frames; f++) {
            const CrowdAgentFrame *a = &all[(size_t)f * n + i], *b = &all[(size_t)(f - 1) * n + i], *c = &all[(size_t)(f - 2) * n + i];
            float h1 = a->heading - b->heading, h0 = b->heading - c->heading;
            while (h1 > TL_PI) h1 -= 2 * TL_PI;
            while (h1 < -TL_PI) h1 += 2 * TL_PI;
            while (h0 > TL_PI) h0 -= 2 * TL_PI;
            while (h0 < -TL_PI) h0 += 2 * TL_PI;
            if (fabsf(h1) > deg && fabsf(h0) > deg && h1 * h0 < 0.0f) j.turn_flips++;
            vec3 d1 = v3_sub(a->pos, b->pos), d0 = v3_sub(b->pos, c->pos);
            d1.z = d0.z = 0.0f;
            if (v3_len(d1) > 0.002f && v3_len(d0) > 0.002f && v3_dot(d1, d0) < 0.0f) j.move_flips++;
            int clip = a->speed > 0.3f ? 1 : a->speed < 0.15f ? 0 : prev_clip;
            if (clip != prev_clip) {
                if (clip == before_clip && f - last_change < 12) j.pose_flips++;
                before_clip = prev_clip;
                prev_clip = clip;
                last_change = f;
            }
            j.samples++;
        }
    }
    return j;
}

static void test_crowd_smooth(void) {
    printf("multidão: sem tremor (rumo, passo e troca parado / andando)\n");
    Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8);
    crowd_demo_build(&s);
    for (int ci = 0; ci < 2; ci++) {
        int frames = 250, n = 0;
        CrowdAgentFrame* all = NULL;
        for (int f = 1; f <= frames; f++) {
            int k = 0;
            const CrowdAgentFrame* fr = crowd_frame(&s, ci, f, &k);
            if (!fr) break;
            if (!all) all = malloc(sizeof *all * (size_t)k * (size_t)frames), n = k;
            if (all) memcpy(all + (size_t)(f - 1) * n, fr, sizeof *fr * (size_t)n);
        }
        if (!all) continue;
        CwJitter j = cw_jitter(all, frames, n);
        double per = 1000.0 / (double)(j.samples ? j.samples : 1); // per 1000 agent-frames
        printf("  %s: %d agentes · rumo vai e volta %.2f, passo vai e volta %.2f, parado <-> andando %.2f (por 1000 agente-quadros)\n",
               ci ? "caminho" : "praça", n, j.turn_flips * per, j.move_flips * per, j.pose_flips * per);
        CHECK(j.turn_flips * per < 1.0, "%s: o rumo não treme (%.2f)", ci ? "caminho" : "praça", j.turn_flips * per);
        CHECK(j.move_flips * per < 0.5, "%s: o passo não treme (%.2f)", ci ? "caminho" : "praça", j.move_flips * per);
        CHECK(j.pose_flips * per < 0.2, "%s: parado / andando não pisca (%.2f)", ci ? "caminho" : "praça", j.pose_flips * per);
        free(all);
    }
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

static void test_crowd_templates(void) {
    printf("multidão: templates\n");
    for (int i = 0; i < crowd_template_count(); i++) {
        Scene s;
        scene_init_default(&s);
        static const float GREEN[3] = { 0.2f, 0.6f, 0.2f };
        int arm = i > 0 ? crowd_demo_character(&s, "Ator", v3(0, 0, 0), GREEN) : -1;
        if (arm >= 0) s.active = arm;
        NodeTree* t = crowdtree_ensure(&s);
        int n = crowd_template_apply(&s, t, i, v3(0, 0, 0));
        const CrowdTemplate* tp = crowd_template_at(i);
        CHECK(n >= 5, "%s: %d nodes", tp->name, n);
        int sims = 0;
        for (int k = 0; k < t->node_count; k++) sims += t->nodes[k].type == CROWD_NODE_SIM;
        CHECK(sims >= 1, "%s: uma simulação", tp->name);
        if (i > 0) {
            CrowdDesc d;
            crowd_compile(&s, t, cw_find(t, CROWD_NODE_SIM), &d);
            CHECK(d.type_count == 1 && d.types[0].object == arm && d.types[0].graph >= 0, "%s: o personagem ativo como agente, com o seu grafo",
                  tp->name);
        }
        crowd_runtime_reset(&s);
        scene_clear(&s);
    }
}

// ======================================================================================================================
// 0.11: ORCA, the navmesh, the foot IK, the colors per material, the LODs and impostors, the disk cache, the export
// ======================================================================================================================

// A ground mesh of segs x segs quads over size x size m centered at the origin, its height from h(x, y).
static int cw_ground(Scene* s, const char* name, float size, int segs, float (*h)(float, float)) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Mesh* m = &s->meshes[mi];
    for (int j = 0; j <= segs; j++)
        for (int i = 0; i <= segs; i++) {
            float x = -0.5f * size + size * (float)i / (float)segs, y = -0.5f * size + size * (float)j / (float)segs;
            mesh_add_vert(m, v3(x, y, h(x, y)));
        }
    for (int j = 0; j < segs; j++)
        for (int i = 0; i < segs; i++) {
            uint32_t a = (uint32_t)(j * (segs + 1) + i);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)(segs + 1), a + (uint32_t)(segs + 1) };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mi;
    scene_update_world(s);
    return s->object_count - 1;
}

static float cw_flat(float x, float y) { (void)x, (void)y; return 0.0f; }

// --- ORCA: the linear programs ---

static void test_crowd_orca(void) {
    printf("multidão: ORCA (RVO2, programação linear)\n");
    float vx, vy;
    int lines = crowd_orca_velocity(0, 0, 1, 0, 0.4f, 2.0f, 1.3f, 0.0f, NULL, 0, 2.5f, 1.0f / 24.0f, &vx, &vy);
    CHECK(lines == 0 && fabsf(vx - 1.3f) < 1e-5f && fabsf(vy) < 1e-5f, "sem vizinhos: a velocidade preferida (%.3f, %.3f)", vx, vy);
    crowd_orca_velocity(0, 0, 0, 0, 0.4f, 2.0f, 5.0f, 0.0f, NULL, 0, 2.5f, 1.0f / 24.0f, &vx, &vy);
    CHECK(fabsf(hypotf(vx, vy) - 2.0f) < 1e-4f, "presa à velocidade máxima (%.3f)", hypotf(vx, vy));
    // head-on: both take their ORCA velocity (reciprocal); over the horizon they never touch
    float worst = 1e9f;
    for (int off = 0; off < 3; off++) {
        float y = off * 0.05f; // straight at each other, and a little off
        CrowdOrcaNb nb = { 3.0f, y, -1.0f, 0.0f, 0.4f, false };
        float ax, ay, bx, by;
        crowd_orca_velocity(0, 0, 1, 0, 0.4f, 2.0f, 1.0f, 0.0f, &nb, 1, 2.5f, 1.0f / 24.0f, &ax, &ay);
        CrowdOrcaNb na = { 0, 0, 1.0f, 0.0f, 0.4f, false };
        crowd_orca_velocity(3.0f, y, -1, 0, 0.4f, 2.0f, -1.0f, 0.0f, &na, 1, 2.5f, 1.0f / 24.0f, &bx, &by);
        for (int k = 0; k <= 100; k++) {
            float t = 2.5f * (float)k / 100.0f;
            worst = fminf(worst, hypotf(3.0f + bx * t - ax * t, y + by * t - ay * t) - 0.8f);
        }
        CHECK(ax > 0.3f && fabsf(ay) > 0.05f, "de frente: desvia para o lado e segue (%.2f, %.2f)", ax, ay);
    }
    CHECK(worst > -0.02f, "as duas velocidades novas não colidem no horizonte (folga %.3f m)", worst);
    // a static obstacle in the way: this agent takes all of it
    CrowdOrcaNb ob = { 2.0f, 0.0f, 0.0f, 0.0f, 1.0f, true };
    crowd_orca_velocity(0, 0, 1, 0, 0.4f, 2.0f, 1.0f, 0.0f, &ob, 1, 2.5f, 1.0f / 24.0f, &vx, &vy);
    float tmin = 1e9f;
    for (int k = 0; k <= 100; k++) tmin = fminf(tmin, hypotf(2.0f - vx * 2.5f * k / 100.0f, -vy * 2.5f * k / 100.0f) - 1.4f);
    CHECK(tmin > -0.02f, "um obstáculo parado: contorna sozinho (folga %.3f m)", tmin);
    // surrounded (no velocity is free: linear program 3): the least bad one, never faster than the maximum
    CrowdOrcaNb ring[8];
    for (int k = 0; k < 8; k++) {
        float a = (float)k * TL_PI / 4.0f;
        ring[k] = (CrowdOrcaNb){ cosf(a) * 0.75f, sinf(a) * 0.75f, -cosf(a) * 0.5f, -sinf(a) * 0.5f, 0.4f, false };
    }
    crowd_orca_velocity(0, 0, 0, 0, 0.4f, 2.0f, 1.0f, 0.0f, ring, 8, 2.5f, 1.0f / 24.0f, &vx, &vy);
    CHECK(isfinite(vx) && isfinite(vy) && hypotf(vx, vy) <= 2.0f + 1e-3f, "cercado: a menos ruim, dentro da velocidade máxima (%.2f)",
          hypotf(vx, vy));
}

// Two streams crossing each other, each agent walking to one of two goals on the far sides (navigation goals).
static float cw_counterflow(int method, int* arrived, int* n_out) {
    Scene s;
    CwRig r = cw_scene(&s, 60, v3(0, 0, 0), v3(8, 6, 0));
    cw_set(s.crowd_tree, r.dist, "spacing", 0.9f);
    NodeTree* t = s.crowd_tree;
    int e = scene_add_empty(&s, v3(-12, 0, 0)), w = scene_add_empty(&s, v3(12, 0, 0));
    scene_rename_object(&s, e, "Oeste");
    scene_rename_object(&s, w, "Leste");
    int nav = cw_add(t, CROWD_NODE_NAVMESH, NULL);
    cw_set(t, nav, "choice", CROWD_GOAL_WEIGHT);
    int g1 = cw_add(t, CROWD_NODE_NAVGOAL, "Oeste"), g2 = cw_add(t, CROWD_NODE_NAVGOAL, "Leste");
    cw_set(t, g1, "radius", 1.5f);
    cw_set(t, g2, "radius", 1.5f);
    r.avoid = cw_add(t, CROWD_NODE_AVOID, NULL);
    cw_set(t, r.avoid, "method", (float)method);
    cw_move(&s, &r, CROWD_MOVE_TARGET, NULL, 1.3f);
    cw_link(t, nav, r.sim, "Behaviors");
    cw_link(t, g1, r.sim, "Behaviors");
    cw_link(t, g2, r.sim, "Behaviors");
    cw_link(t, r.avoid, r.sim, "Behaviors");
    int n = 0, frames = 360;
    CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
    float gap = all ? cw_min_gap(all + (size_t)24 * n, frames - 24, n, 0.35f) : -1e9f; // after the first second
    *arrived = 0;
    for (int i = 0; all && i < n; i++) *arrived += fabsf(all[(size_t)(frames - 1) * n + i].pos.x) > 9.0f;
    *n_out = n;
    free(all);
    crowd_runtime_reset(&s);
    scene_clear(&s);
    return gap;
}

static void test_crowd_orca_crowd(void) {
    printf("multidão: ORCA na multidão (dois fluxos se cruzando)\n");
    int arr_o = 0, arr_f = 0, n = 0;
    float g_orca = cw_counterflow(CROWD_AVOID_ORCA, &arr_o, &n);
    float g_force = cw_counterflow(CROWD_AVOID_FORCES, &arr_f, &n);
    printf("  fluxo cruzado: folga mínima ORCA %.3f m (forças %.3f m), chegaram %d e %d de %d\n", g_orca, g_force, arr_o, arr_f, n);
    CHECK(g_orca > -0.12f, "ORCA: quase não se tocam ao cruzar (folga %.3f m)", g_orca);
    CHECK(g_orca >= g_force - 0.02f, "ORCA se toca menos que as forças (%.3f x %.3f)", g_orca, g_force);
    CHECK(arr_o >= n * 0.8f, "ORCA: atravessam até o outro lado (%d de %d)", arr_o, n);
}

// --- The navmesh ---

static void test_crowd_navmesh(void) {
    printf("multidão: navmesh e campos de fluxo\n");
    // a pocket: walls on three sides of the start, open away from the target; the target beyond its back wall
    int results[2][3];
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        CwRig r = cw_scene(&s, 24, v3(-2, 0, 0), v3(3, 4, 0));
        cw_set(s.crowd_tree, r.dist, "spacing", 0.8f);
        int g = cw_ground(&s, "Piso", 40.0f, 8, cw_flat);
        int gn = cw_add(s.crowd_tree, CROWD_NODE_GROUND, s.objects[g].name);
        cw_link(s.crowd_tree, gn, r.sim, "Ground");
        struct {
            vec3 at, half;
        } W[3] = { { { 1.0f, 0, 1 }, { 0.2f, 4.0f, 1 } }, { { -2.5f, 4.0f, 1 }, { 3.7f, 0.2f, 1 } }, { { -2.5f, -4.0f, 1 }, { 3.7f, 0.2f, 1 } } };
        for (int k = 0; k < 3; k++) {
            int wo = scene_add_primitive(&s, PRIM_CUBE, W[k].at);
            s.objects[wo].scale = W[k].half;
        }
        int e = scene_add_empty(&s, v3(10, 0, 0));
        scene_rename_object(&s, e, "Alvo");
        cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
        cw_set(s.crowd_tree, r.move, "arrive", 1.5f);
        r.avoid = cw_add(s.crowd_tree, CROWD_NODE_AVOID, NULL);
        cw_link(s.crowd_tree, r.avoid, r.sim, "Behaviors");
        int wl = cw_add(s.crowd_tree, CROWD_NODE_OBSTACLES, NULL);
        cw_link(s.crowd_tree, wl, r.sim, "Behaviors");
        int nav = -1;
        if (pass == 1) {
            nav = cw_add(s.crowd_tree, CROWD_NODE_NAVMESH, NULL);
            cw_link(s.crowd_tree, nav, r.sim, "Behaviors");
        }
        int n = 0, frames = 720;
        CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
        int arrived = 0, inside = 0;
        for (int i = 0; all && i < n; i++)
            arrived += hypotf(all[(size_t)(frames - 1) * n + i].pos.x - 10.0f, all[(size_t)(frames - 1) * n + i].pos.y) < 4.0f;
        for (int f = 0; all && f < frames; f++)
            for (int i = 0; i < n; i++) {
                vec3 p = all[(size_t)f * n + i].pos;
                inside += fabsf(p.x - 1.0f) < 0.2f && fabsf(p.y) < 4.0f;
            }
        results[pass][0] = arrived, results[pass][1] = inside, results[pass][2] = n;
        if (pass == 1) {
            CrowdNavStats st;
            crowd_nav_stats(&s, 0, &st);
            CHECK(st.built && st.walkable > 1000 && st.blocked > 50 && st.goals == 1, "a navmesh feita (%d x %d, %d andáveis, %d bloqueadas)",
                  st.nx, st.ny, st.walkable, st.blocked);
            printf("  navmesh: %d x %d células de %.2f m, %d andáveis, %d bloqueadas, %.1f ms\n", st.nx, st.ny, st.cell, st.walkable,
                   st.blocked, st.build_ms);
            CHECK(!crowd_nav_walkable(&s, 0, v3(1.0f, 0, 0)) && crowd_nav_walkable(&s, 0, v3(5, 0, 0)), "a parede bloqueada, o campo aberto andável");
            vec3 d = crowd_nav_direction(&s, 0, 0, v3(-2, 0, 0)); // inside the pocket: out of its open side first
            CHECK(d.x < -0.5f, "dentro do bolso o fluxo sai pela abertura, longe do alvo (%.2f, %.2f)", d.x, d.y);
            vec3 d2 = crowd_nav_direction(&s, 0, 0, v3(6, 3, 0)); // in the open: straight at the target
            float want = atan2f(-3.0f, 4.0f), got = atan2f(d2.y, d2.x);
            CHECK(fabsf(got - want) < 0.12f, "em campo aberto o fluxo vai reto ao alvo (%.1f°, quer %.1f°)", got * 57.3f, want * 57.3f);
            float dist_in = crowd_nav_distance(&s, 0, 0, v3(-2, 0, 0));
            CHECK(dist_in > 16.0f, "o custo de dentro do bolso dá a volta (%.1f m, em linha reta 12)", dist_in);
            const CrowdDebugVert *tri, *lin;
            int nt = 0, nl = 0;
            cw_set(s.crowd_tree, nav, "show", 1.0f);
            crowd_evaluate(&s);
            crowd_nav_debug(&s, &tri, &nt, &lin, &nl);
            CHECK(nt > 600 && nt % 3 == 0 && nl > 20 && nl % 2 == 0, "a navmesh e o fluxo desenhados (%d triângulos, %d linhas)", nt / 3, nl / 2);
            CrowdStats cs;
            crowd_stats(&s, 0, &cs);
            CHECK(cs.frames_cached >= frames, "mostrar a navmesh não refaz a simulação (%d quadros)", cs.frames_cached);
        }
        free(all);
        crowd_runtime_reset(&s);
        scene_clear(&s);
    }
    printf("  bolso: chegaram ao alvo %d de %d sem navmesh, %d de %d com ela\n", results[0][0], results[0][2], results[1][0], results[1][2]);
    CHECK(results[0][0] < results[0][2] / 2, "sem navmesh a maioria fica presa no bolso (%d de %d chegaram)", results[0][0], results[0][2]);
    CHECK(results[1][0] >= results[1][2] * 0.9f, "com a navmesh saem do bolso e chegam (%d de %d)", results[1][0], results[1][2]);
    CHECK(results[1][1] == 0, "e ninguém entra na parede (%d)", results[1][1]);
    // regions: a forbidden one is never entered; a costly one is crossed by fewer than an ordinary floor
    int crossed[2];
    for (int pass = 0; pass < 2; pass++) {
        Scene s;
        CwRig r = cw_scene(&s, 20, v3(-8, 0, 0), v3(3, 3, 0));
        int e = scene_add_empty(&s, v3(8, 0, 0));
        scene_rename_object(&s, e, "Alvo");
        cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
        int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
        scene_rename_object(&s, pl, "Zona");
        s.objects[pl].scale = v3(1.5f, 3.0f, 1.0f);
        scene_update_world(&s);
        int nav = cw_add(s.crowd_tree, CROWD_NODE_NAVMESH, NULL);
        int reg = cw_add(s.crowd_tree, CROWD_NODE_NAVREGION, "Zona");
        cw_set(s.crowd_tree, reg, "mode", pass == 0 ? CROWD_REGION_BLOCK : CROWD_REGION_COST);
        cw_set(s.crowd_tree, reg, "cost", 6.0f);
        cw_link(s.crowd_tree, nav, r.sim, "Behaviors");
        cw_link(s.crowd_tree, reg, r.sim, "Behaviors");
        r.avoid = cw_add(s.crowd_tree, CROWD_NODE_AVOID, NULL);
        cw_link(s.crowd_tree, r.avoid, r.sim, "Behaviors");
        int n = 0, frames = 480;
        CrowdAgentFrame* all = cw_play(&s, 1, frames, &n);
        int in = 0, arrived = 0;
        for (int i = 0; all && i < n; i++) {
            bool was = false;
            for (int f = 0; f < frames; f++) {
                vec3 p = all[(size_t)f * n + i].pos;
                was = was || (fabsf(p.x) < 1.3f && fabsf(p.y) < 2.8f);
            }
            in += was;
            arrived += all[(size_t)(frames - 1) * n + i].pos.x > 5.0f;
        }
        crossed[pass] = in;
        if (pass == 0) {
            CHECK(in == 0, "região proibida: ninguém entra (%d)", in);
            CHECK(arrived >= n * 0.9f, "e contornam até o alvo (%d de %d)", arrived, n);
        }
        free(all);
        crowd_runtime_reset(&s);
        scene_clear(&s);
    }
    printf("  região de custo 6: %d atravessaram\n", crossed[1]);
    CHECK(crossed[1] <= 4, "região de custo 6: quase todos dão a volta (%d atravessaram)", crossed[1]);
    // goals without a Movement node: they walk to them
    Scene s;
    CwRig r = cw_scene(&s, 10, v3(0, 0, 0), v3(3, 3, 0));
    int e = scene_add_empty(&s, v3(10, 0, 0));
    scene_rename_object(&s, e, "Alvo");
    int nav = cw_add(s.crowd_tree, CROWD_NODE_NAVMESH, NULL);
    int g = cw_add(s.crowd_tree, CROWD_NODE_NAVGOAL, "Alvo");
    cw_link(s.crowd_tree, nav, r.sim, "Behaviors");
    cw_link(s.crowd_tree, g, r.sim, "Behaviors");
    int n = 0;
    CrowdAgentFrame* all = cw_play(&s, 1, 120, &n);
    vec3 d0 = crowd_nav_direction(&s, 0, 0, v3(0, 0, 0));
    float mx = 0.0f;
    for (int i = 0; all && i < n; i++) mx += all[(size_t)119 * n + i].pos.x / (float)n;
    CHECK(d0.x > 0.9f && mx > 2.5f, "o alvo de navegação sem node Movimento: andam até ele (%.2f, x médio %.1f m)", d0.x, mx);
    free(all);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- Foot IK ---

static float cw_step_ground(float x, float y) { (void)x; return y > 0.03f ? 0.2f : 0.0f; }  // a 20 cm step to the left
static float cw_hole_ground(float x, float y) { (void)x; return y > 0.03f ? -0.2f : 0.0f; } // 20 cm down to the left
static float cw_slope_ground(float x, float y) { (void)x; return y * 0.4663f; }              // 25 degrees across

// The lowest point of each shoe (agent's left, right) against the ground under it: the gaps (m, positive: above).
static void cw_feet_gap(Scene* s, const CrowdAgentFrame* a, bool ik, float (*h)(float, float), float gap[2]) {
    const CrowdTypeCache* c = crowd_type_cache(s, 0, 0);
    const CrowdDesc* d = NULL;
    int n2;
    crowd_current(s, 0, &n2, &d);
    gap[0] = gap[1] = 1e9f;
    if (!c || !d) return;
    int shoes = -1;
    for (int p = 0; p < c->part_count; p++)
        if (strstr(s->objects[c->parts[p].object].name, "sapatos")) shoes = p;
    if (shoes < 0) return;
    const CrowdPart* pt = &c->parts[shoes];
    float* pos = malloc(sizeof(float) * 3 * pt->corners);
    float* nrm = malloc(sizeof(float) * 3 * pt->corners);
    crowd_part_pose(c, shoes, &a->pose, pos, nrm);
    CrowdLegIK lik;
    if (ik) {
        crowd_leg_ik(c, d, a, 1.0f, &lik);
        crowd_part_apply_ik(c, shoes, &lik, pos, nrm);
    }
    float ch = cosf(a->heading), sh = sinf(a->heading);
    // the ground under the middle of each shoe (its sole is flat: the lowest corner can be on either edge)
    float low[2] = { 1e9f, 1e9f }, mx[2] = { 0, 0 }, my[2] = { 0, 0 }, cnt[2] = { 0, 0 };
    for (uint32_t v = 0; v < pt->corners; v++) {
        int side = pos[v * 3 + 1] > 0.0f ? 0 : 1;
        float wx = a->pos.x + (pos[v * 3] * ch - pos[v * 3 + 1] * sh) * a->scale;
        float wy = a->pos.y + (pos[v * 3] * sh + pos[v * 3 + 1] * ch) * a->scale;
        float wz = a->pos.z + pos[v * 3 + 2] * a->scale;
        low[side] = fminf(low[side], wz);
        mx[side] += wx, my[side] += wy, cnt[side] += 1.0f;
    }
    for (int k = 0; k < 2; k++) gap[k] = low[k] - (cnt[k] > 0 ? h(mx[k] / cnt[k], my[k] / cnt[k]) : 0.0f);
    free(pos), free(nrm);
}

static void test_crowd_foot_ik(void) {
    printf("multidão: IK dos pés (degrau, buraco, rampa)\n");
    struct {
        const char* name;
        float (*h)(float, float);
    } G[3] = { { "degrau", cw_step_ground }, { "buraco", cw_hole_ground }, { "rampa", cw_slope_ground } };
    for (int k = 0; k < 3; k++) {
        Scene s;
        CwRig r = cw_scene(&s, 1, v3(0, -0.04f, 0), v3(0, 0, 0)); // standing, the origin on the low (or 0) side
        cw_set(s.crowd_tree, r.dist, "facing", CROWD_FACE_AXIS);
        int g = cw_ground(&s, "Piso", 4.0f, k == 2 ? 8 : 200, G[k].h);
        int gn = cw_add(s.crowd_tree, CROWD_NODE_GROUND, s.objects[g].name);
        cw_set(s.crowd_tree, gn, "step", 0.1f);
        cw_link(s.crowd_tree, gn, r.sim, "Ground");
        int ik = cw_add(s.crowd_tree, CROWD_NODE_FOOTIK, NULL);
        cw_link(s.crowd_tree, ik, r.sim, "Behaviors");
        int n = 0;
        const CrowdAgentFrame* f = crowd_frame(&s, 0, 3, &n);
        const CrowdTypeCache* c = crowd_type_cache(&s, 0, 0);
        if (k == 0) CHECK(c && c->legs, "as pernas do personagem achadas (coxa, canela, pé dos dois lados)");
        if (!f || n != 1 || !c) {
            CHECK(false, "%s: o agente", G[k].name);
            crowd_runtime_reset(&s);
            scene_clear(&s);
            continue;
        }
        float off[2], on[2];
        cw_feet_gap(&s, &f[0], false, G[k].h, off);
        cw_feet_gap(&s, &f[0], true, G[k].h, on);
        printf("  %s: os pés esquerdo / direito a %+.3f / %+.3f m do chão sem IK, %+.3f / %+.3f com\n", G[k].name, off[0], off[1], on[0], on[1]);
        float worst_off = fmaxf(fabsf(off[0]), fabsf(off[1])), worst_on = fmaxf(fabsf(on[0]), fabsf(on[1]));
        CHECK(worst_off > 0.045f,"%s: sem IK um pé fica fora do chão (%.3f m)", G[k].name, worst_off);
        CHECK(worst_on < 0.035f, "%s: com IK os dois pés no chão (%.3f m)", G[k].name, worst_on);
        const CrowdDesc* d = NULL;
        int n2;
        crowd_current(&s, 0, &n2, &d);
        CrowdLegIK lik;
        crowd_leg_ik(c, d, &f[0], 1.0f, &lik);
        if (k == 1) CHECK(lik.on && lik.t[CROWD_SEG_BODY][2] < -0.12f, "buraco: o quadril desce até o pé mais baixo (%.3f m)", lik.t[CROWD_SEG_BODY][2]);
        if (k == 0) CHECK(lik.on && fabsf(lik.t[CROWD_SEG_BODY][2]) < 0.01f, "degrau: o quadril fica (%.3f m)", lik.t[CROWD_SEG_BODY][2]);
        crowd_runtime_reset(&s);
        scene_clear(&s);
    }
    // flat ground: nothing moves (the shared poses stay shared in the render)
    Scene s;
    CwRig r = cw_scene(&s, 4, v3(0, 0, 0), v3(3, 3, 0));
    int g = cw_ground(&s, "Piso", 10.0f, 4, cw_flat);
    int gn = cw_add(s.crowd_tree, CROWD_NODE_GROUND, s.objects[g].name);
    cw_link(s.crowd_tree, gn, r.sim, "Ground");
    int ik = cw_add(s.crowd_tree, CROWD_NODE_FOOTIK, NULL);
    cw_link(s.crowd_tree, ik, r.sim, "Behaviors");
    int n = 0;
    const CrowdAgentFrame* f = crowd_frame(&s, 0, 2, &n);
    const CrowdDesc* d = NULL;
    int n2;
    crowd_current(&s, 0, &n2, &d);
    int moved = 0;
    for (int i = 0; f && i < n; i++) {
        CrowdLegIK lik;
        crowd_leg_ik(crowd_type_cache(&s, 0, 0), d, &f[i], 1.0f, &lik);
        moved += lik.on;
    }
    CHECK(f && moved == 0, "no chão plano o IK não mexe em nada (%d)", moved);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- Colors per material ---

static float cw_luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static void test_crowd_tints(void) {
    printf("multidão: variação de cor por material\n");
    Scene s;
    CwRig r = cw_scene(&s, 40, v3(0, 0, 0), v3(12, 12, 0));
    NodeTree* t = s.crowd_tree;
    int skin = cw_add(t, CROWD_NODE_MATVAR, "Pessoa pele");
    cw_set(t, skin, "mode", CROWD_MV_SKIN);
    int shirt = cw_add(t, CROWD_NODE_MATVAR, "Pessoa camisa");
    cw_set(t, shirt, "hue", 1.0f);
    cw_link(t, skin, r.agent, "Materials");
    cw_link(t, shirt, r.agent, "Materials");
    int n = 0;
    crowd_frame(&s, 0, 1, &n);
    const CrowdTypeCache* c = crowd_type_cache(&s, 0, 0);
    const CrowdDesc* d = NULL;
    int n2;
    const CrowdAgentFrame* f = crowd_current(&s, 0, &n2, &d);
    CHECK(c && c->tint_count == 4, "uma cor por material do personagem (%d)", c ? c->tint_count : -1);
    int ts = -1, tc = -1;
    for (int k = 0; c && k < c->tint_count; k++) {
        int m = c->tint_mat[k];
        const char* nm = m >= 0 ? s.materials[m].name : "";
        if (strstr(nm, "pele")) ts = k;
        if (strstr(nm, "camisa")) tc = k;
    }
    CHECK(ts >= 0 && tc >= 0, "pele e camisa entre as cores");
    if (!f || !c || ts < 0 || tc < 0) {
        crowd_runtime_reset(&s);
        scene_clear(&s);
        return;
    }
    float lo = 1e9f, hi = -1e9f, hue_lo = 1e9f, hue_hi = -1e9f, worst_pack = 0.0f;
    bool skin_ok = true;
    for (int i = 0; i < n; i++) {
        float col[3], cs[3];
        crowd_tint_of(&d->types[0], c, ts, f[i].seed, col);
        crowd_tint_of(&d->types[0], c, tc, f[i].seed, cs);
        lo = fminf(lo, cw_luma(col)), hi = fmaxf(hi, cw_luma(col));
        skin_ok = skin_ok && col[0] >= col[1] * 0.98f && col[1] >= col[2] * 0.9f; // skin: red over green over blue
        float hh = atan2f(sqrtf(3.0f) * (cs[1] - cs[2]), 2.0f * cs[0] - cs[1] - cs[2]);
        hue_lo = fminf(hue_lo, hh), hue_hi = fmaxf(hue_hi, hh);
        const uint32_t* pk = crowd_agent_tints(&s, 0, i);
        float back[3] = { 0, 0, 0 };
        if (pk) crowd_unpack_color(pk[ts], back);
        for (int k = 0; k < 3; k++) worst_pack = fmaxf(worst_pack, fabsf(back[k] - col[k]));
    }
    printf("  pele: luminância %.3f..%.3f · camisa: matizes por %.0f° · cor empacotada da viewport: erro %.4f\n", lo, hi,
           (hue_hi - hue_lo) * 57.3f, worst_pack);
    CHECK(hi - lo > 0.15f && skin_ok, "tons de pele variados entre agentes, sempre tons de pele (%.3f..%.3f)", lo, hi);
    CHECK(hue_hi - hue_lo > 3.0f, "camisas de matizes de todo o círculo (%.0f°)", (hue_hi - hue_lo) * 57.3f);
    CHECK(worst_pack < 0.004f, "a cor da viewport (10 bits) = a do render (%.4f)", worst_pack);
    // the same seed, the same colors; another seed, others; the simulation stays
    float a0[3], a1[3], b0[3];
    uint32_t seed0 = f[0].seed;
    crowd_tint_of(&d->types[0], c, ts, seed0, a0);
    crowd_tint_of(&d->types[0], c, ts, seed0, a1);
    CrowdStats st0;
    crowd_stats(&s, 0, &st0);
    cw_set(t, skin, "seed", 5.0f);
    crowd_evaluate(&s);
    crowd_current(&s, 0, &n2, &d);
    crowd_tint_of(&d->types[0], c, ts, seed0, b0);
    CHECK(memcmp(a0, a1, sizeof a0) == 0 && fabsf(a0[0] - b0[0]) + fabsf(a0[1] - b0[1]) > 1e-4f, "determinística pela semente; outra semente, outras cores");
    CrowdStats st;
    crowd_stats(&s, 0, &st);
    CHECK(st.frames_cached == st0.frames_cached && st.frames_cached >= 1, "mudar as cores não refaz a simulação (%d quadros)", st.frames_cached);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- LOD and impostors ---

static void test_crowd_lods(void) {
    printf("multidão: LOD e impostores\n");
    Scene s;
    cw_scene(&s, 1, v3(0, 0, 0), v3(0, 0, 0));
    int n = 0;
    crowd_frame(&s, 0, 1, &n);
    CrowdTypeCache* c = (CrowdTypeCache*)crowd_type_cache(&s, 0, 0);
    uint32_t full = 0, l1 = 0, l2 = 0;
    for (int p = 0; c && p < c->part_count; p++) {
        full += c->parts[p].index_count / 3;
        l1 += c->parts[p].lod_indices[0] ? c->parts[p].lod_count[0] / 3 : c->parts[p].index_count / 3;
        l2 += c->parts[p].lod_indices[1] ? c->parts[p].lod_count[1] / 3 : c->parts[p].index_count / 3;
    }
    printf("  triângulos: %u completo, %u no LOD 1, %u no LOD 2\n", full, l1, l2);
    CHECK(c && l1 < full * 0.8f && l2 < l1 && l2 > 30, "LOD 1 e 2 mais leves (%u, %u, %u)", full, l1, l2);
    const CrowdImpostor* imp = c ? crowd_impostor(c) : NULL;
    CHECK(imp && imp->rows == 1 + c->clip_count * CROWD_IMP_FRAMES && imp->cols == CROWD_IMP_YAWS, "o atlas: %d linhas x %d ângulos",
          imp ? imp->rows : 0, imp ? imp->cols : 0);
    int empty = 0;
    for (int ty = 0; imp && ty < imp->rows; ty++)
        for (int tx = 0; tx < imp->cols; tx++) {
            int cov = 0;
            for (int y = 0; y < imp->tile_h; y++)
                for (int x = 0; x < imp->tile_w; x++) cov += (imp->px[(size_t)(ty * imp->tile_h + y) * imp->w + tx * imp->tile_w + x] >> 24) > 0;
            empty += cov < imp->tile_w * imp->tile_h / 20;
        }
    CHECK(imp && empty == 0, "toda vista do atlas tem o personagem (%d vazias)", empty);
    if (imp) printf("  impostores: %d x %d px (%d x %d por vista), %.0f ms\n", imp->w, imp->h, imp->tile_w, imp->tile_h, imp->build_ms);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- Bake on disk ---

static int cw_files_n;
static void cw_count_file(void* user, const char* name) {
    (void)user;
    if (strstr(name, ".tlcc")) cw_files_n++;
}

static void test_crowd_disk(void) {
    printf("multidão: bake em disco (arquivos, ler sem simular)\n");
    crowd_set_base_dir(".");
    Scene s;
    CwRig r = cw_scene(&s, 40, v3(0, 0, 0), v3(14, 14, 0));
    int e = scene_add_empty(&s, v3(15, 0, 0));
    scene_rename_object(&s, e, "Alvo");
    cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
    NodeTree* t = s.crowd_tree;
    cw_set(t, r.sim, "end", 30.0f);
    cw_set(t, r.sim, "disk", 1.0f);
    snprintf(t->nodes[r.sim].image, sizeof t->nodes[r.sim].image, "//crowd_disk_test");
    snprintf(t->nodes[r.sim].label, sizeof t->nodes[r.sim].label, "Teste");
    char path[1024] = "";
    int n = 0;
    crowd_frame(&s, 0, 1, &n);
    crowd_cache_path(&s, 0, path, sizeof path);
    crowd_cache_delete(path);
    char err[256] = "";
    CHECK(crowd_bake(&s, 0, 0, err, sizeof err), "o bake em disco (%s)", err);
    cw_files_n = 0;
    tl_list_dir(path, cw_count_file, NULL);
    CHECK(cw_files_n == 31, "um arquivo por quadro (30) e o cabeçalho em %s (%d)", path, cw_files_n);
    CrowdAgentFrame* mem = cw_play(&s, 1, 30, &n);
    char fp[1100];
    snprintf(fp, sizeof fp, "%s/frame_000015.tlcc", path);
    FILE* fh = tl_fopen(fp, "rb");
    long fsz = 0;
    if (fh) fseek(fh, 0, SEEK_END), fsz = ftell(fh), fclose(fh);
    printf("  bake em disco: %d agentes, um quadro em %ld bytes (os registros: %zu)\n", n, fsz, sizeof(CrowdAgentFrame) * (size_t)n);
    CHECK(fsz > 0 && (size_t)fsz < sizeof(CrowdAgentFrame) * (size_t)n * 8 / 10, "comprimido (%ld bytes)", fsz);
    // a new session: read from the files, not simulated
    crowd_runtime_reset(&s);
    int n2 = 0;
    const CrowdAgentFrame* f30 = crowd_frame(&s, 0, 30, &n2);
    CHECK(crowd_from_disk(&s, 0), "aberto de novo: a multidão vem dos arquivos");
    CrowdStats st;
    crowd_stats(&s, 0, &st);
    CHECK(st.baked && st.ms_step == 0.0, "sem simular (passo %.2f ms)", st.ms_step);
    CHECK(f30 && mem && n2 == n && memcmp(f30, mem + (size_t)29 * n, sizeof *f30 * (size_t)n) == 0, "os quadros lidos = os simulados, byte a byte");
    // the .tlend keeps it: opened, it reads the files
    const char* tl = "crowd_disk_test.tlend";
    CHECK(scene_save_file(&s, &cw_view, tl, err, sizeof err), "salvo (%s)", err);
    Scene* l = calloc(1, sizeof *l);
    View3D v;
    if (l && scene_load_file(l, &v, tl, err, sizeof err)) {
        int n3 = 0;
        const CrowdAgentFrame* g = crowd_frame(l, 0, 30, &n3);
        CHECK(crowd_from_disk(l, 0) && g && n3 == n && memcmp(g, mem + (size_t)29 * n, sizeof *g * (size_t)n) == 0,
              "o .tlend aberto lê o cache em disco (os mesmos agentes no quadro 30)");
        crowd_runtime_reset(l);
        scene_clear(l);
    } else CHECK(false, "abrir o .tlend (%s)", err);
    free(l);
    remove(tl);
    // Free Bake: the files go, the crowd simulates again
    crowd_free_bake(&s, 0);
    cw_files_n = 0;
    tl_list_dir(path, cw_count_file, NULL);
    CHECK(cw_files_n == 0, "Liberar apaga os arquivos (%d)", cw_files_n);
    crowd_frame(&s, 0, 5, &n2);
    CHECK(!crowd_from_disk(&s, 0), "e a multidão volta a ser simulada");
    free(mem);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- Export ---

static void test_crowd_export(void) {
    printf("multidão: exportar Alembic e USD\n");
    Scene s;
    CwRig r = cw_scene(&s, 6, v3(0, 0, 0), v3(5, 5, 0));
    cw_set(s.crowd_tree, r.dist, "spacing", 1.2f);
    cw_move(&s, &r, CROWD_MOVE_DIRECTION, NULL, 1.4f);
    cw_set(s.crowd_tree, r.sim, "end", 12.0f);
    int n = 0;
    crowd_frame(&s, 0, 1, &n);
    const CrowdTypeCache* c = crowd_type_cache(&s, 0, 0);
    uint32_t verts = 0;
    for (int p = 0; c && p < c->part_count; p++) verts += s.meshes[s.objects[c->parts[p].object].mesh].vert_count;
    const char* paths[2] = { "crowd_export_test.abc", "crowd_export_test.usda" };
    for (int k = 0; k < 2; k++) {
        CrowdExportOptions opt;
        crowd_export_defaults(&opt, k == 0);
        char err[256] = "";
        int meshes = 0, frames = 0;
        double t0 = tl_time_seconds();
        bool ok = crowd_export(&s, paths[k], &opt, &meshes, &frames, err, sizeof err);
        CHECK(ok && meshes == 4 && frames == 12, "%s: 4 malhas, 12 quadros (%d, %d; %s)", paths[k], meshes, frames, err);
        printf("  %s em %.0f ms\n", paths[k], (tl_time_seconds() - t0) * 1e3);
        // read back with the Tlender's importers: the meshes with every agent's vertices
        Scene* in = calloc(1, sizeof *in);
        scene_init_empty(in);
        ok = ok && (k == 0 ? abc_import_file(in, paths[k], NULL, NULL, err, sizeof err) : usd_import_file(in, paths[k], NULL, NULL, err, sizeof err));
        uint32_t got = 0;
        int nm = 0;
        for (int i = 0; ok && i < in->object_count; i++) {
            const Object* o = &in->objects[i];
            if (o->type != OBJ_MESH || o->mesh < 0 || !strstr(o->name, "Pessoa")) continue;
            bool proto = false; // the PointInstancer's prototypes (USD)
            for (int p = o->parent; p >= 0 && !proto; p = in->objects[p].parent) proto = strstr(in->objects[p].name, "type_") != NULL;
            if (proto) continue;
            got += in->meshes[o->mesh].vert_count;
            nm++;
        }
        CHECK(ok && nm == 4 && got == verts * (uint32_t)n, "%s lido de volta: 4 malhas com os vértices dos %d agentes (%u = %u x %d; %s)",
              paths[k], n, got, verts, n, err);
        scene_clear(in);
        free(in);
    }
    // the USD's PointInstancer, read as text
    FILE* f = tl_fopen(paths[1], "rb");
    char* text = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = calloc((size_t)sz + 1, 1);
        if (text && fread(text, 1, (size_t)sz, f) != (size_t)sz) text[0] = 0;
        fclose(f);
    }
    CHECK(text && strstr(text, "PointInstancer") && strstr(text, "protoIndices") && strstr(text, "orientations") && strstr(text, "prototypes"),
          "USD: o PointInstancer com os protótipos, os índices e as orientações");
    free(text);
    remove(paths[0]);
    remove(paths[1]);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- The Real-Time engine: the agents move with the frames (bug of the 0.11 wave: they stood still in its viewport) ---

// The view's image after `frames` frames (HDR, w x h x 3).
static float* cw_rt_image(RtView* v, const Scene* s, const RenderCamera* cam, int frames) {
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = *cam;
    fp.set = s->render.rt;
    fp.view = render_color_view(&s->render);
    fp.final = true;
    for (int i = 0; i < frames; i++) rt_view_frame(v, &fp);
    rt_view_wait(v);
    float* img = malloc(sizeof(float) * 3 * (size_t)cam->width * (size_t)cam->height);
    if (img) rt_view_read_hdr(v, img);
    return img;
}

static double cw_img_diff(const float* a, const float* b, size_t n) {
    double d = 0.0;
    for (size_t i = 0; i < n * 3; i++) d += fabs((double)a[i] - (double)b[i]);
    return d / (double)(n * 3);
}

static void test_crowd_realtime(void) {
    printf("multidão: Tempo real (os agentes andam com os quadros: sync = conversão nova da simulação)\n");
    if (!g_gpu_ok) return;
    Scene s;
    CwRig r = cw_scene(&s, 6, v3(-3, 0, 0), v3(3, 3, 0));
    cw_set(s.crowd_tree, r.dist, "spacing", 1.2f);
    cw_set(s.crowd_tree, r.dist, "facing", CROWD_FACE_AXIS);
    cw_move(&s, &r, CROWD_MOVE_DIRECTION, NULL, 1.4f);
    s.render.engine = RENDER_ENGINE_REALTIME;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(8, 8, 1);
    RenderCamera cam = cam_down(v3(0, 0, 9), 5.0f, 96, 96);
    rt_device_set_pipeline_cache(&g_gpu, "tlender_tests_rt_pipelines.bin");
    rt_device_warm(&g_gpu);
    while (rt_device_compiling(&g_gpu)) tl_sleep_seconds(0.01);
    char err[256] = "";
    // the frames as the timeline plays them: the scene evaluated (the crowd shows the frame), the view synced
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    crowd_evaluate(&s);
    RtView* v = rt_view_create(&g_gpu, err, sizeof err);
    bool ok = v && rt_view_set_scene(v, &s, &cam, err, sizeof err);
    CHECK(ok, "a vista do Tempo real (%s)", err);
    if (!ok) {
        if (v) rt_view_free(v);
        rt_device_release(&g_gpu);
        crowd_runtime_reset(&s);
        scene_clear(&s);
        return;
    }
    float* f1 = cw_rt_image(v, &s, &cam, 6);
    int rebuilt = 0;
    for (int f = 2; f <= 48; f++) {
        s.frame_current = f;
        scene_evaluate(&s, -1);
        crowd_evaluate(&s);
        RtSyncInfo si;
        rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        rebuilt += si.rebuilt;
    }
    float* synced = cw_rt_image(v, &s, &cam, 48); // the temporal histories settled on the still frame
    // the same frame converted from scratch: what the simulation has at frame 48
    RtView* w = rt_view_create(&g_gpu, err, sizeof err);
    bool ok2 = w && rt_view_set_scene(w, &s, &cam, err, sizeof err);
    float* fresh = ok2 ? cw_rt_image(w, &s, &cam, 48) : NULL;
    size_t px = (size_t)cam.width * (size_t)cam.height;
    double d_moved = f1 && fresh ? cw_img_diff(f1, fresh, px) : 0.0, d_sync = synced && fresh ? cw_img_diff(synced, fresh, px) : 1e9;
    printf("  Tempo real: %d conversões em 47 quadros; diferença sincronizada × nova %.5f, quadro 1 × 48 %.5f\n", rebuilt, d_sync, d_moved);
    CHECK(rebuilt >= 40, "cada quadro novo da multidão chega ao Tempo real (%d conversões em 47 quadros)", rebuilt);
    CHECK(d_moved > 0.002, "os agentes andaram entre o quadro 1 e o 48 (%.5f)", d_moved);
    CHECK(d_sync < d_moved * 0.15, "a vista que tocou os quadros = a cena do quadro 48 convertida de novo (%.5f, andaram %.5f)", d_sync, d_moved);
    // the same frame again: nothing to convert (the crowd shows the same thing)
    RtSyncInfo si;
    rt_view_sync(v, &s, &cam, &si, err, sizeof err);
    CHECK(!si.rebuilt, "o mesmo quadro de novo não converte a cena");
    free(f1), free(synced), free(fresh);
    if (w) rt_view_free(w);
    rt_view_free(v);
    rt_device_release(&g_gpu);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

// --- The render: the colors per material in the path tracers (CPU x GPU) ---

static void test_crowd_render_tints(void) {
    printf("multidão: cores por material no render (CPU × GPU)\n");
    Scene s;
    CwRig r = cw_scene(&s, 6, v3(0, 0, 0), v3(4, 4, 0));
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
    s.render.world_strength = 1.0f;
    cw_set(s.crowd_tree, r.dist, "spacing", 1.2f);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(4, 4, 1);
    s.frame_current = 12;
    scene_evaluate(&s, -1);
    RenderCamera cam = cam_down(v3(0, 0, 6), 3.0f, 96, 96);
    float* plain = cpu_image(&s, &cam, 32);
    int shirt = cw_add(s.crowd_tree, CROWD_NODE_MATVAR, "Pessoa camisa");
    cw_set(s.crowd_tree, shirt, "mode", CROWD_MV_PALETTE);
    cw_set(s.crowd_tree, shirt, "count", 1.0f);
    int ci = crowdnode_input(CROWD_NODE_MATVAR, "color1");
    s.crowd_tree->nodes[shirt].in[ci][0] = 0.9f, s.crowd_tree->nodes[shirt].in[ci][1] = 0.85f, s.crowd_tree->nodes[shirt].in[ci][2] = 0.05f;
    cw_link(s.crowd_tree, shirt, r.agent, "Materials");
    crowd_evaluate(&s);
    float* a = cpu_image(&s, &cam, 32);
    float* b = g_gpu_ok ? gpu_image(&s, &cam, 32, NULL) : NULL;
    // yellow shirts: the image gets more red + green than blue against the plain one
    double dy = 0.0;
    for (int i = 0; a && plain && i < 96 * 96; i++)
        dy += (a[i * 3] + a[i * 3 + 1] - 2.0f * a[i * 3 + 2]) - (plain[i * 3] + plain[i * 3 + 1] - 2.0f * plain[i * 3 + 2]);
    float ma = a ? image_mean(a, 96, 96) : -1, mb = b ? image_mean(b, 96, 96) : -1;
    printf("  camisas amarelas: amarelo a mais %.1f · média CPU %.4f GPU %.4f\n", dy, ma, mb);
    CHECK(dy > 20.0, "a cor da variação aparece no render (o material da camisa tingido: %.1f)", dy);
    if (a && b) CHECK(fabsf(ma - mb) <= 0.02f * ma, "CPU %.4f × GPU %.4f", ma, mb);
    free(plain), free(a), free(b);
    crowd_runtime_reset(&s);
    scene_clear(&s);
}

static void test_crowd_all(void) {
    test_crowd_defs();
    test_crowd_pose_cache();
    test_crowd_graph();
    test_crowd_root_motion();
    test_crowd_spawn();
    test_crowd_avoid();
    test_crowd_walls();
    test_crowd_moving_obstacle();
    test_crowd_cache();
    test_crowd_smooth();
    test_crowd_templates();
    test_crowd_orca();
    test_crowd_orca_crowd();
    test_crowd_navmesh();
    test_crowd_foot_ik();
    test_crowd_tints();
    test_crowd_lods();
    test_crowd_disk();
    test_crowd_export();
}

// --- tlender_tests bench-crowd [agents...]: the demo's character in a crowd of N toward a target, avoiding each other,
// on rolling ground with walls ---

static int bench_crowd(int argc, char** argv) {
    int counts[8] = { 1000, 5000, 10000 }, nc = 3;
    if (argc > 2) {
        nc = 0;
        for (int i = 2; i < argc && nc < 8; i++) counts[nc++] = atoi(argv[i]);
    }
    printf("bench-crowd: %d threads\n", tl_pool_threads());
    for (int k = 0; k < nc; k++) {
        int n = counts[k];
        float side = sqrtf((float)n * 4.0f); // 4 m² per agent
        Scene s;
        CwRig r = cw_scene(&s, n, v3(-side * 0.5f - 5.0f, 0, 0), v3(side, side, 0));
        cw_set(s.crowd_tree, r.dist, "spacing", 1.0f);
        int e = scene_add_empty(&s, v3(side, 0, 0));
        scene_rename_object(&s, e, "Alvo");
        cw_move(&s, &r, CROWD_MOVE_TARGET, "Alvo", 1.4f);
        cw_set(s.crowd_tree, r.move, "run_share", 0.25f);
        cw_set(s.crowd_tree, r.move, "speed_var", 0.15f);
        r.avoid = cw_add(s.crowd_tree, CROWD_NODE_AVOID, NULL);
        cw_link(s.crowd_tree, r.avoid, r.sim, "Behaviors");
        cw_set(s.crowd_tree, r.agent, "time_offset", 2.0f);
        double t0 = tl_time_seconds();
        int got = 0;
        crowd_frame(&s, 0, 1, &got);
        double t_spawn = tl_time_seconds() - t0;
        CrowdStats st;
        crowd_stats(&s, 0, &st);
        t0 = tl_time_seconds();
        int frames = 48;
        crowd_frame(&s, 0, 1 + frames, &got);
        double t_sim = (tl_time_seconds() - t0) / frames;
        s.frame_current = 1 + frames;
        crowd_evaluate(&s);
        struct ParticleInstance* inst = NULL;
        int ninst = 0;
        t0 = tl_time_seconds();
        crowd_render_instances(&s, true, &inst, &ninst);
        double t_render = tl_time_seconds() - t0;
        int meshes = crowd_render_mesh_count();
        free(inst);
        crowd_render_free();
        crowd_stats(&s, 0, &st);
        printf("  %6d agentes: espalhar + poses %.0f ms (poses %.0f ms) · passo %.2f ms/quadro · render: %d instâncias, %d malhas em %.0f ms · cache %.1f MB (%d quadros)\n",
               got, t_spawn * 1e3, st.ms_poses, t_sim * 1e3, ninst, meshes, t_render * 1e3, (double)st.memory / 1048576.0, st.frames_cached);
        crowd_runtime_reset(&s);
        scene_clear(&s);
    }
    return 0;
}

// tlender_tests crowd-scene <file>: the demonstration in a file (to open in the app)
static int make_crowd_scene(const char* path, bool vis) {
    static Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8); // no default cube
    crowd_demo_build(&s);
    // the camera over the square, looking at the crowds
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) {
            s.objects[i].loc = v3(-30, -38, 22);
            s.objects[i].rot = v3(TL_DEG2RAD(62.0f), 0, TL_DEG2RAD(-38.0f));
        }
    char err[256] = "";
    view3d_init(&cw_view);
    if (vis) { // crowd-scene <file> vis: the Solid shadow on, the navmesh shown, the view over the square
        cw_view.shade.shadow = true;
        cw_view.target = v3(8, 0, 0);
        cw_view.dist = 42.0f;
        cw_view.pitch = TL_DEG2RAD(38.0f);
        for (int i = 0; i < s.crowd_tree->node_count; i++)
            if (s.crowd_tree->nodes[i].type == CROWD_NODE_NAVMESH) crowdnode_set_value(&s.crowd_tree->nodes[i], "show", 1.0f);
    }
    bool ok = scene_save_file(&s, &cw_view, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    crowd_runtime_reset(&s);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// tlender_tests crowd-big <file> <agents> [lod]: a big crowd to measure the viewport (lod 0: every agent at its full
// mesh, no impostors — as 0.10 drew them), the view over it
static int make_big_scene(const char* path, int count, bool lod) {
    static Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8);
    float side = sqrtf((float)count * 1.6f);
    int g = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    scene_rename_object(&s, g, "Chão");
    s.objects[g].scale = v3(side * 0.6f + 20.0f, side * 0.6f + 20.0f, 1.0f);
    static const float BLUE[3] = { 0.12f, 0.3f, 0.65f }, RED[3] = { 0.7f, 0.16f, 0.12f };
    int a = crowd_demo_character(&s, "Pessoa A", v3(-side, 0, 0), BLUE);
    int b = crowd_demo_character(&s, "Pessoa B", v3(-side, 3, 0), RED);
    NodeTree* t = crowdtree_ensure(&s);
    int ga = crowd_graph_template(&s, a, NULL), gb = crowd_graph_template(&s, b, NULL);
    int na = cw_add(t, CROWD_NODE_AGENT, "Pessoa A"), nb = cw_add(t, CROWD_NODE_AGENT, "Pessoa B");
    int an = cw_add(t, CROWD_NODE_ANIMGRAPH, scene_graph(&s, ga)->name), bn = cw_add(t, CROWD_NODE_ANIMGRAPH, scene_graph(&s, gb)->name);
    cw_link(t, an, na, "Anim Graph");
    cw_link(t, bn, nb, "Anim Graph");
    int dist = cw_add(t, CROWD_NODE_DISTRIBUTE, NULL);
    cw_set(t, dist, "count", (float)count);
    cw_set(t, dist, "spacing", 0.9f);
    cw_setv(t, dist, "size", v3(side, side, 0));
    int gn = cw_add(t, CROWD_NODE_GROUND, "Chão");
    int mv = cw_add(t, CROWD_NODE_MOVE, NULL);
    cw_set(t, mv, "mode", CROWD_MOVE_WANDER);
    int av = cw_add(t, CROWD_NODE_AVOID, NULL);
    int sim = cw_add(t, CROWD_NODE_SIM, NULL);
    cw_link(t, na, sim, "Agents");
    cw_link(t, nb, sim, "Agents");
    cw_link(t, dist, sim, "Distribution");
    cw_link(t, gn, sim, "Ground");
    cw_link(t, mv, sim, "Behaviors");
    cw_link(t, av, sim, "Behaviors");
    if (!lod) {
        cw_set(t, sim, "lod1", 0.0f);
        cw_set(t, sim, "lod2", 0.0f);
        cw_set(t, sim, "impostors", 0.0f);
    }
    view3d_init(&cw_view);
    cw_view.target = v3(0, 0, 0);
    cw_view.dist = side * 0.75f;
    cw_view.pitch = TL_DEG2RAD(30.0f);
    char err[256] = "";
    bool ok = scene_save_file(&s, &cw_view, path, err, sizeof err);
    printf("%s: %d agentes, %s\n", path, count, ok ? "ok" : err);
    crowd_runtime_reset(&s);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static int test_crowd_main(int argc, char** argv) {
    if (argc > 3 && strcmp(argv[1], "crowd-big") == 0) return make_big_scene(argv[2], atoi(argv[3]), argc > 4 ? atoi(argv[4]) != 0 : true);
    if (argc > 1 && strcmp(argv[1], "bench-crowd") == 0) return bench_crowd(argc, argv);
    if (argc > 2 && strcmp(argv[1], "crowd-scene") == 0) return make_crowd_scene(argv[2], argc > 3 && strcmp(argv[3], "vis") == 0);
    test_crowd_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_crowd_render();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
