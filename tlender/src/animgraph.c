// AnimGraph: graph data, editing and the runtime (see animgraph.h).
//
// Per-type node settings:
//   CLIP            action; ival[0] loop, ival[1] mirror, ival[2] in place (the root's horizontal motion removed);
//                   fval[0] rate, fval[1] start offset (frames). Input: rate multiplier.
//   CLIP_TIME       action; ival[0] normalized time (0..1 of the range) else frames, ival[1] mirror. Input: time.
//   BLEND_SPACE_*   samples (action, position); ival[0] loop; fval[0] rate. Inputs: X (and Y).
//   RANDOM          samples (action, weight in sample_pos[i][0]); fval[0] rate; ival[0] seed.
//   BLEND_BOOL/INT  fval[0] blend time (s).
//   LAYERED         bone: branch root ("" = every bone); ival[0] 0 override, 1 additive; ival[1] blend the root's
//                   ancestors' rotation in mesh space (0/1, unused: local).
//   STATE_MACHINE   ival[0] its slot in AnimGraph.sms; one input per state.
//   TWO_BONE_IK     bone: the lower bone (with its parent, the limb); bone2 target bone ("" = the X/Y/Z inputs, in
//                   armature space); bone3 pole bone; ival[0] reach with the tail.
//   LOOK_AT         bone; bone2 target ("" = X/Y/Z); ival[0] axis 0..5 (+X +Y +Z -X -Y -Z); fval[0] limit (degrees,
//                   0 = none).
//   TRANSFORM_BONE  bone; ival[0] 0 add (local), 1 replace. Inputs: rotation XYZ (degrees), location XYZ.
//   SPRING          bone: first of the chain; ival[0] chain length; fval[0] stiffness, fval[1] damping,
//                   fval[2] gravity (m/s^2, down -Z).
//   PARAM           ival[0] parameter. VALUE fval[0]. MATH / COMPARE / LOGIC ival[0] operation. MAP_RANGE ival[0]
//                   clamp. TIME ival[0] 0 seconds, 1 frames. OSCILLATOR ival[0] wave (sine, triangle, square).
#include "animgraph.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature_mirror.h"
#include "i18n.h"
#include "scene.h"

// ---------------------------------------------------------------------------
// Node types
// ---------------------------------------------------------------------------

#define P(l) { l, AGS_POSE, 0, 0, 0 }
#define V(l, d, lo, hi) { l, AGS_VALUE, d, lo, hi }

static const AgNodeDef DEFS[AGN_TYPE_COUNT] = {
    { AGN_OUTPUT, "Output", N_("Pose de saída"), AGC_OUTPUT, 150, 1, { P(N_("Pose")) }, -1, false },
    { AGN_CLIP, "Clip", N_("Tocar clipe"), AGC_SOURCE, 220, 1, { V(N_("Multiplicador"), 1, -10, 10) }, AGS_POSE, false },
    { AGN_CLIP_TIME, "ClipAtTime", N_("Clipe no tempo"), AGC_SOURCE, 210, 1, { V(N_("Tempo"), 0, -1e6f, 1e6f) }, AGS_POSE, false },
    { AGN_BLEND_SPACE_1D, "BlendSpace1D", N_("Blend space 1D"), AGC_SOURCE, 220, 1, { V("X", 0, -1e6f, 1e6f) }, AGS_POSE, false },
    { AGN_BLEND_SPACE_2D, "BlendSpace2D", N_("Blend space 2D"), AGC_SOURCE, 220, 2,
      { V("X", 0, -1e6f, 1e6f), V("Y", 0, -1e6f, 1e6f) }, AGS_POSE, false },
    { AGN_RANDOM, "RandomClip", N_("Clipe aleatório"), AGC_SOURCE, 210, 0, { { 0 } }, AGS_POSE, false },
    { AGN_KEYED, "Keyed", N_("Animação com keyframes"), AGC_SOURCE, 200, 0, { { 0 } }, AGS_POSE, false },
    { AGN_REST, "RestPose", N_("Pose de repouso"), AGC_SOURCE, 160, 0, { { 0 } }, AGS_POSE, false },
    { AGN_BLEND, "Blend", N_("Misturar poses"), AGC_BLEND, 180, 3, { P("A"), P("B"), V(N_("Alfa"), 0.5f, 0, 1) }, AGS_POSE, false },
    { AGN_BLEND_BOOL, "BlendByBool", N_("Misturar por booleano"), AGC_BLEND, 200, 3,
      { V(N_("Ativo"), 0, 0, 1), P(N_("Verdadeiro")), P(N_("Falso")) }, AGS_POSE, false },
    { AGN_BLEND_INT, "BlendByInt", N_("Misturar por índice"), AGC_BLEND, 200, 1, { V(N_("Índice"), 0, 0, 15) }, AGS_POSE, true },
    { AGN_LAYERED, "LayeredBlend", N_("Mistura por ossos"), AGC_BLEND, 220, 3,
      { P(N_("Base")), P(N_("Camada")), V(N_("Peso"), 1, 0, 1) }, AGS_POSE, false },
    { AGN_ADD_APPLY, "ApplyAdditive", N_("Aplicar aditivo"), AGC_BLEND, 190, 3,
      { P(N_("Base")), P(N_("Aditivo")), V(N_("Alfa"), 1, 0, 1) }, AGS_POSE, false },
    { AGN_ADD_MAKE, "MakeAdditive", N_("Criar aditivo"), AGC_BLEND, 190, 2, { P(N_("Pose")), P(N_("Referência")) }, AGS_POSE, false },
    { AGN_STATE_MACHINE, "StateMachine", N_("Máquina de estados"), AGC_BLEND, 220, 0, { { 0 } }, AGS_POSE, true },
    { AGN_MIRROR, "Mirror", N_("Espelhar pose"), AGC_BLEND, 160, 1, { P(N_("Pose")) }, AGS_POSE, false },
    { AGN_SPEED, "Speed", N_("Velocidade do tempo"), AGC_BLEND, 180, 2, { P(N_("Pose")), V(N_("Taxa"), 1, 0, 10) }, AGS_POSE, false },
    { AGN_TWO_BONE_IK, "TwoBoneIK", N_("IK de dois ossos"), AGC_PROCEDURAL, 230, 5,
      { P(N_("Pose")), V(N_("Alfa"), 1, 0, 1), V("X", 0, -1e6f, 1e6f), V("Y", 0, -1e6f, 1e6f), V("Z", 0, -1e6f, 1e6f) },
      AGS_POSE, false },
    { AGN_LOOK_AT, "LookAt", N_("Olhar para"), AGC_PROCEDURAL, 230, 5,
      { P(N_("Pose")), V(N_("Alfa"), 1, 0, 1), V("X", 0, -1e6f, 1e6f), V("Y", 0, -1e6f, 1e6f), V("Z", 0, -1e6f, 1e6f) },
      AGS_POSE, false },
    { AGN_TRANSFORM_BONE, "TransformBone", N_("Transformar osso"), AGC_PROCEDURAL, 230, 8,
      { P(N_("Pose")), V(N_("Alfa"), 1, 0, 1), V(N_("Rotação X"), 0, -1e4f, 1e4f), V(N_("Rotação Y"), 0, -1e4f, 1e4f),
        V(N_("Rotação Z"), 0, -1e4f, 1e4f), V(N_("Local X"), 0, -1e4f, 1e4f), V(N_("Local Y"), 0, -1e4f, 1e4f),
        V(N_("Local Z"), 0, -1e4f, 1e4f) },
      AGS_POSE, false },
    { AGN_SPRING, "Spring", N_("Mola (jiggle)"), AGC_PROCEDURAL, 220, 2, { P(N_("Pose")), V(N_("Alfa"), 1, 0, 1) }, AGS_POSE, false },
    { AGN_PARAM, "Parameter", N_("Parâmetro"), AGC_VALUE, 170, 0, { { 0 } }, AGS_VALUE, false },
    { AGN_VALUE, "Value", N_("Valor"), AGC_VALUE, 150, 0, { { 0 } }, AGS_VALUE, false },
    { AGN_MATH, "Math", N_("Matemática"), AGC_VALUE, 170, 2, { V("A", 0, -1e6f, 1e6f), V("B", 0, -1e6f, 1e6f) }, AGS_VALUE, false },
    { AGN_MAP_RANGE, "MapRange", N_("Mapear intervalo"), AGC_VALUE, 180, 5,
      { V(N_("Valor"), 0, -1e6f, 1e6f), V(N_("De mín."), 0, -1e6f, 1e6f), V(N_("De máx."), 1, -1e6f, 1e6f),
        V(N_("Para mín."), 0, -1e6f, 1e6f), V(N_("Para máx."), 1, -1e6f, 1e6f) },
      AGS_VALUE, false },
    { AGN_COMPARE, "Compare", N_("Comparar"), AGC_VALUE, 160, 2, { V("A", 0, -1e6f, 1e6f), V("B", 0, -1e6f, 1e6f) }, AGS_VALUE, false },
    { AGN_LOGIC, "Logic", N_("Lógica"), AGC_VALUE, 150, 2, { V("A", 0, 0, 1), V("B", 0, 0, 1) }, AGS_VALUE, false },
    { AGN_TIME, "Time", N_("Tempo do grafo"), AGC_VALUE, 160, 0, { { 0 } }, AGS_VALUE, false },
    { AGN_SMOOTH, "Smooth", N_("Suavizar valor"), AGC_VALUE, 170, 2,
      { V(N_("Valor"), 0, -1e6f, 1e6f), V(N_("Tempo (s)"), 0.25f, 0, 10) }, AGS_VALUE, false },
    { AGN_OSCILLATOR, "Oscillator", N_("Oscilador"), AGC_VALUE, 170, 3,
      { V(N_("Frequência"), 1, 0, 100), V(N_("Amplitude"), 1, -1e6f, 1e6f), V(N_("Fase"), 0, -1e6f, 1e6f) }, AGS_VALUE, false },
};

#undef P
#undef V

const AgNodeDef* ag_node_def(int type) { return type >= 0 && type < AGN_TYPE_COUNT ? &DEFS[type] : NULL; }

const AgNodeDef* ag_node_def_by_idname(const char* idname) {
    for (int i = 0; i < AGN_TYPE_COUNT; i++)
        if (strcmp(DEFS[i].idname, idname) == 0) return &DEFS[i];
    return NULL;
}

const char* ag_category_label(int c) {
    static const char* names[AGC_COUNT] = { N_("Saída"), N_("Fontes de pose"), N_("Misturas"), N_("Procedural"),
                                            N_("Valores") };
    return c >= 0 && c < AGC_COUNT ? names[c] : "";
}

#define RGBA32(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xFF000000u)

uint32_t ag_category_color(int c) {
    switch (c) {
    case AGC_OUTPUT: return RGBA32(120, 40, 50);
    case AGC_SOURCE: return RGBA32(40, 100, 70);
    case AGC_BLEND: return RGBA32(45, 80, 130);
    case AGC_PROCEDURAL: return RGBA32(120, 80, 30);
    default: return RGBA32(80, 80, 90);
    }
}

uint32_t ag_socket_color(int type) { return type == AGS_POSE ? RGBA32(80, 220, 200) : RGBA32(170, 170, 170); }

// ---------------------------------------------------------------------------
// Graphs of the scene
// ---------------------------------------------------------------------------

AnimGraph* scene_graph(Scene* s, int index) {
    return index >= 0 && index < s->graph_cap && s->graphs[index].used ? &s->graphs[index] : NULL;
}

static int graph_slot(Scene* s) {
    for (int i = 0; i < s->graph_cap; i++)
        if (!s->graphs[i].used) return i;
    int cap = s->graph_cap ? s->graph_cap * 2 : 4;
    AnimGraph* g = realloc(s->graphs, sizeof *g * (size_t)cap);
    if (!g) return -1;
    memset(g + s->graph_cap, 0, sizeof *g * (size_t)(cap - s->graph_cap));
    s->graphs = g;
    int slot = s->graph_cap;
    s->graph_cap = cap;
    return slot;
}

static void unique_graph_name(const Scene* s, const char* base, char* out, int except) {
    snprintf(out, AG_GRAPH_NAME_LEN, "%s", base && base[0] ? base : "AnimGraph");
    for (int n = 1; n < 10000; n++) {
        bool taken = false;
        for (int i = 0; i < s->graph_cap && !taken; i++)
            taken = i != except && s->graphs[i].used && strcmp(s->graphs[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, AG_GRAPH_NAME_LEN, "%.50s.%03d", base && base[0] ? base : "AnimGraph", n);
    }
}

void animgraph_init(AnimGraph* g, const char* name) {
    memset(g, 0, sizeof *g);
    g->used = true;
    snprintf(g->name, sizeof g->name, "%s", name && name[0] ? name : "AnimGraph");
    g->active = -1;
    g->zoom = 1.0f;
    g->view_x = -40.0f;
    g->view_y = -60.0f;
}

int scene_add_graph(Scene* s, const char* name) {
    int slot = graph_slot(s);
    if (slot < 0) return -1;
    char unique[AG_GRAPH_NAME_LEN];
    unique_graph_name(s, name, unique, -1);
    animgraph_init(&s->graphs[slot], unique);
    animgraph_add_node(&s->graphs[slot], AGN_OUTPUT, 420.0f, 60.0f);
    return slot;
}

int scene_copy_graph(Scene* s, int src) {
    if (!scene_graph(s, src)) return -1;
    int slot = graph_slot(s);
    if (slot < 0) return -1;
    char unique[AG_GRAPH_NAME_LEN];
    unique_graph_name(s, s->graphs[src].name, unique, -1);
    s->graphs[slot] = s->graphs[src];
    memcpy(s->graphs[slot].name, unique, sizeof unique);
    return slot;
}

void scene_remove_graph(Scene* s, int index) {
    AnimGraph* g = scene_graph(s, index);
    if (!g) return;
    memset(g, 0, sizeof *g);
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].anim_graph == index) {
            s->objects[i].anim_graph = -1;
            s->objects[i].anim_graph_on = false;
        }
    animgraph_runtime_reset(s);
}

int animgraph_action_users(const Scene* s, int action) {
    int n = 0;
    for (int gi = 0; gi < s->graph_cap; gi++) {
        const AnimGraph* g = &s->graphs[gi];
        if (!g->used) continue;
        for (int i = 0; i < g->node_count; i++) {
            const AgNode* nd = &g->nodes[i];
            if (nd->action == action && (nd->type == AGN_CLIP || nd->type == AGN_CLIP_TIME)) n++;
            for (int k = 0; k < nd->sample_count; k++) n += nd->sample_action[k] == action ? 1 : 0;
        }
    }
    return n;
}

void animgraph_forget_action(Scene* s, int action) {
    for (int gi = 0; gi < s->graph_cap; gi++) {
        AnimGraph* g = &s->graphs[gi];
        if (!g->used) continue;
        for (int i = 0; i < g->node_count; i++) {
            AgNode* nd = &g->nodes[i];
            if (nd->action == action) nd->action = -1;
            for (int k = 0; k < nd->sample_count; k++)
                if (nd->sample_action[k] == action) nd->sample_action[k] = -1;
        }
    }
}

// ---------------------------------------------------------------------------
// Editing
// ---------------------------------------------------------------------------

void animgraph_touch(AnimGraph* g) { g->revision++; }

static void sm_init(AgStateMachine* m) {
    memset(m, 0, sizeof *m);
    m->used = true;
    snprintf(m->name, sizeof m->name, "StateMachine");
    m->active_state = m->active_trans = -1;
    m->zoom = 1.0f;
    m->view_x = -60.0f;
    m->view_y = -80.0f;
}

int animgraph_add_node(AnimGraph* g, int type, float x, float y) {
    const AgNodeDef* d = ag_node_def(type);
    if (!d || g->node_count >= AG_MAX_NODES) return -1;
    if (type == AGN_OUTPUT && animgraph_output_node(g) >= 0) return -1; // one output
    int sm = -1;
    if (type == AGN_STATE_MACHINE) {
        for (int i = 0; i < AG_MAX_SM && sm < 0; i++)
            if (!g->sms[i].used) sm = i;
        if (sm < 0) return -1;
        sm_init(&g->sms[sm]);
    }
    AgNode* n = &g->nodes[g->node_count];
    memset(n, 0, sizeof *n);
    n->type = type;
    n->x = x;
    n->y = y;
    n->action = -1;
    n->nin = d->nin;
    for (int i = 0; i < d->nin; i++) n->in[i] = d->in[i].def;
    for (int i = 0; i < AG_MAX_SAMPLES; i++) n->sample_action[i] = -1;
    switch (type) {
    case AGN_CLIP:
        n->ival[0] = 1;   // loop
        n->fval[0] = 1.0f;
        break;
    case AGN_CLIP_TIME: n->ival[0] = 1; break;
    case AGN_BLEND_SPACE_1D:
    case AGN_BLEND_SPACE_2D:
        n->ival[0] = 1;
        n->fval[0] = 1.0f;
        break;
    case AGN_RANDOM: n->fval[0] = 1.0f; break;
    case AGN_BLEND_BOOL: n->fval[0] = 0.2f; break;
    case AGN_BLEND_INT:
        n->fval[0] = 0.2f;
        n->nin = 3; // index + two poses
        break;
    case AGN_STATE_MACHINE:
        n->ival[0] = sm;
        n->nin = 0;
        break;
    case AGN_TWO_BONE_IK: n->ival[0] = 1; break;
    case AGN_LOOK_AT: n->ival[0] = 1; break;
    case AGN_SPRING:
        n->ival[0] = 3;
        n->fval[0] = 60.0f;  // stiffness (1/s^2)
        n->fval[1] = 6.0f;   // damping (1/s)
        n->fval[2] = 0.0f;   // gravity
        break;
    case AGN_VALUE: n->fval[0] = 1.0f; break;
    case AGN_MAP_RANGE: n->ival[0] = 1; break;
    default: break;
    }
    g->active = g->node_count;
    g->revision++;
    int index = g->node_count++;
    if (type == AGN_STATE_MACHINE) { // starts with an idle state
        animgraph_add_state(g, index, "Idle", 40.0f, 60.0f);
    }
    return index;
}

void animgraph_remove_node(AnimGraph* g, int node) {
    if (node < 0 || node >= g->node_count) return;
    if (g->nodes[node].type == AGN_STATE_MACHINE) {
        int sm = g->nodes[node].ival[0];
        if (sm >= 0 && sm < AG_MAX_SM) memset(&g->sms[sm], 0, sizeof g->sms[sm]);
    }
    int w = 0;
    for (int i = 0; i < g->link_count; i++) {
        AgLink l = g->links[i];
        if (l.from == node || l.to == node) continue;
        if (l.from > node) l.from--;
        if (l.to > node) l.to--;
        g->links[w++] = l;
    }
    g->link_count = w;
    memmove(&g->nodes[node], &g->nodes[node + 1], sizeof g->nodes[0] * (size_t)(g->node_count - node - 1));
    g->node_count--;
    if (g->active == node) g->active = -1;
    else if (g->active > node) g->active--;
    g->revision++;
}

int animgraph_output_node(const AnimGraph* g) {
    for (int i = 0; i < g->node_count; i++)
        if (g->nodes[i].type == AGN_OUTPUT) return i;
    return -1;
}

int animgraph_input_link(const AnimGraph* g, int to, int to_sock) {
    for (int i = 0; i < g->link_count; i++)
        if (g->links[i].to == to && g->links[i].to_sock == to_sock) return i;
    return -1;
}

int animgraph_socket_type(const AnimGraph* g, int node, int sock) {
    const AgNode* n = &g->nodes[node];
    const AgNodeDef* d = ag_node_def(n->type);
    if (sock < d->nin) return d->in[sock].type;
    return AGS_POSE; // dynamic inputs are poses
}

const char* animgraph_socket_label(const AnimGraph* g, int node, int sock, char* buf, int cap) {
    const AgNode* n = &g->nodes[node];
    const AgNodeDef* d = ag_node_def(n->type);
    if (sock < d->nin) {
        snprintf(buf, (size_t)cap, "%s", TR(d->in[sock].label));
    } else if (n->type == AGN_STATE_MACHINE) {
        const AgStateMachine* m = n->ival[0] >= 0 && n->ival[0] < AG_MAX_SM ? &g->sms[n->ival[0]] : NULL;
        int st = sock - d->nin;
        snprintf(buf, (size_t)cap, "%s", m && st < m->state_count ? m->states[st].name : "?");
    } else {
        snprintf(buf, (size_t)cap, "%s %d", TR("Pose"), sock - d->nin);
    }
    return buf;
}

static bool depends_on(const AnimGraph* g, int node, int target, int depth) {
    if (node == target) return true;
    if (depth > AG_MAX_NODES) return true;
    for (int i = 0; i < g->link_count; i++)
        if (g->links[i].to == node && depends_on(g, g->links[i].from, target, depth + 1)) return true;
    return false;
}

bool animgraph_link(AnimGraph* g, int from, int to, int to_sock) {
    if (from < 0 || from >= g->node_count || to < 0 || to >= g->node_count || from == to) return false;
    const AgNodeDef* fd = ag_node_def(g->nodes[from].type);
    if (fd->out < 0 || to_sock < 0 || to_sock >= g->nodes[to].nin) return false;
    if (fd->out != animgraph_socket_type(g, to, to_sock)) return false;
    if (depends_on(g, from, to, 0)) return false; // to feeds from already: a cycle
    animgraph_unlink(g, to, to_sock);
    if (g->link_count >= AG_MAX_LINKS) return false;
    AgLink l = { (int16_t)from, (int16_t)to, (int16_t)to_sock };
    g->links[g->link_count++] = l;
    g->revision++;
    return true;
}

void animgraph_unlink(AnimGraph* g, int to, int to_sock) {
    int i = animgraph_input_link(g, to, to_sock);
    if (i < 0) return;
    g->links[i] = g->links[--g->link_count];
    g->revision++;
}

int animgraph_find_param(const AnimGraph* g, const char* name) {
    for (int i = 0; i < g->param_count; i++)
        if (strcmp(g->params[i].name, name) == 0) return i;
    return -1;
}

int animgraph_add_param(AnimGraph* g, const char* name, int type) {
    if (g->param_count >= AG_MAX_PARAMS) return -1;
    AgParam* p = &g->params[g->param_count];
    memset(p, 0, sizeof *p);
    const char* base = name && name[0] ? name : "Param";
    snprintf(p->name, sizeof p->name, "%s", base);
    for (int n = 1; animgraph_find_param(g, p->name) >= 0 && n < 1000; n++)
        snprintf(p->name, sizeof p->name, "%.24s.%03d", base, n);
    p->type = type;
    p->min = 0.0f;
    p->max = type == AGP_FLOAT ? 1.0f : type == AGP_INT ? 10.0f : 1.0f;
    p->rate = 2.0f;
    g->revision++;
    return g->param_count++;
}

void animgraph_remove_param(AnimGraph* g, int index) {
    if (index < 0 || index >= g->param_count) return;
    memmove(&g->params[index], &g->params[index + 1], sizeof g->params[0] * (size_t)(g->param_count - index - 1));
    g->param_count--;
    for (int i = 0; i < g->node_count; i++) {
        AgNode* n = &g->nodes[i];
        if (n->type != AGN_PARAM) continue;
        if (n->ival[0] == index) n->ival[0] = -1;
        else if (n->ival[0] > index) n->ival[0]--;
    }
    for (int m = 0; m < AG_MAX_SM; m++) {
        if (!g->sms[m].used) continue;
        for (int t = 0; t < g->sms[m].trans_count; t++)
            for (int c = 0; c < g->sms[m].trans[t].cond_count; c++) {
                AgCondition* cd = &g->sms[m].trans[t].conds[c];
                if (cd->param == index) cd->param = -1;
                else if (cd->param > index) cd->param--;
            }
    }
    g->revision++;
}

bool animgraph_add_input(AnimGraph* g, int node) {
    if (node < 0 || node >= g->node_count) return false;
    AgNode* n = &g->nodes[node];
    if (n->type != AGN_BLEND_INT || n->nin >= AG_MAX_IN) return false;
    n->in[n->nin++] = 0.0f;
    g->revision++;
    return true;
}

bool animgraph_remove_input(AnimGraph* g, int node) {
    if (node < 0 || node >= g->node_count) return false;
    AgNode* n = &g->nodes[node];
    if (n->type != AGN_BLEND_INT || n->nin <= 2) return false;
    animgraph_unlink(g, node, n->nin - 1);
    n->nin--;
    g->revision++;
    return true;
}

AgStateMachine* animgraph_node_sm(AnimGraph* g, int node) {
    if (node < 0 || node >= g->node_count || g->nodes[node].type != AGN_STATE_MACHINE) return NULL;
    int sm = g->nodes[node].ival[0];
    return sm >= 0 && sm < AG_MAX_SM && g->sms[sm].used ? &g->sms[sm] : NULL;
}

int animgraph_add_state(AnimGraph* g, int node, const char* name, float x, float y) {
    AgStateMachine* m = animgraph_node_sm(g, node);
    if (!m || m->state_count >= AG_MAX_STATES || g->nodes[node].nin >= AG_MAX_IN) return -1;
    AgState* st = &m->states[m->state_count];
    memset(st, 0, sizeof *st);
    const char* base = name && name[0] ? name : "State";
    snprintf(st->name, sizeof st->name, "%s", base);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < m->state_count && !taken; i++) taken = strcmp(m->states[i].name, st->name) == 0;
        if (!taken) break;
        snprintf(st->name, sizeof st->name, "%.24s.%03d", base, n);
    }
    st->x = x;
    st->y = y;
    st->speed = 1.0f;
    m->active_state = m->state_count;
    g->nodes[node].nin = m->state_count + 1;
    g->revision++;
    return m->state_count++;
}

void animgraph_remove_state(AnimGraph* g, int node, int state) {
    AgStateMachine* m = animgraph_node_sm(g, node);
    if (!m || state < 0 || state >= m->state_count) return;
    // Its input link goes; later inputs move down.
    animgraph_unlink(g, node, state);
    for (int i = 0; i < g->link_count; i++)
        if (g->links[i].to == node && g->links[i].to_sock > state) g->links[i].to_sock--;
    memmove(&m->states[state], &m->states[state + 1], sizeof m->states[0] * (size_t)(m->state_count - state - 1));
    m->state_count--;
    int w = 0;
    for (int t = 0; t < m->trans_count; t++) {
        AgTransition tr = m->trans[t];
        if (tr.from == state || tr.to == state) continue;
        if (tr.from > state) tr.from--;
        if (tr.to > state) tr.to--;
        m->trans[w++] = tr;
    }
    m->trans_count = w;
    if (m->entry == state) m->entry = 0;
    else if (m->entry > state) m->entry--;
    m->active_state = -1;
    m->active_trans = -1;
    g->nodes[node].nin = m->state_count;
    g->revision++;
}

int animgraph_add_transition(AnimGraph* g, int node, int from, int to) {
    AgStateMachine* m = animgraph_node_sm(g, node);
    if (!m || m->trans_count >= AG_MAX_TRANS || to < 0 || to >= m->state_count || from >= m->state_count || from == to)
        return -1;
    AgTransition* t = &m->trans[m->trans_count];
    memset(t, 0, sizeof *t);
    t->from = from;
    t->to = to;
    t->duration = 0.25f;
    t->blend = AGB_SMOOTH;
    t->exit_time = 1.0f;
    t->interruptible = true;
    m->active_trans = m->trans_count;
    g->revision++;
    return m->trans_count++;
}

void animgraph_remove_transition(AnimGraph* g, int node, int trans) {
    AgStateMachine* m = animgraph_node_sm(g, node);
    if (!m || trans < 0 || trans >= m->trans_count) return;
    memmove(&m->trans[trans], &m->trans[trans + 1], sizeof m->trans[0] * (size_t)(m->trans_count - trans - 1));
    m->trans_count--;
    m->active_trans = -1;
    g->revision++;
}

// ---------------------------------------------------------------------------
// Runtime: poses
// ---------------------------------------------------------------------------

typedef struct Pose {
    vec3* loc;
    float (*q)[4];
    vec3* sc;
} Pose;

static bool pose_alloc(Pose* p, int n) {
    p->loc = malloc(sizeof *p->loc * (size_t)(n ? n : 1));
    p->q = malloc(sizeof *p->q * (size_t)(n ? n : 1));
    p->sc = malloc(sizeof *p->sc * (size_t)(n ? n : 1));
    return p->loc && p->q && p->sc;
}

static void pose_free(Pose* p) {
    free(p->loc);
    free(p->q);
    free(p->sc);
    memset(p, 0, sizeof *p);
}

static void pose_rest(Pose* p, int n) {
    for (int b = 0; b < n; b++) {
        p->loc[b] = v3(0, 0, 0);
        quat_identity(p->q[b]);
        p->sc[b] = v3(1, 1, 1);
    }
}

static void pose_copy(Pose* d, const Pose* s, int n) {
    memcpy(d->loc, s->loc, sizeof *d->loc * (size_t)n);
    memcpy(d->q, s->q, sizeof *d->q * (size_t)n);
    memcpy(d->sc, s->sc, sizeof *d->sc * (size_t)n);
}

// a toward b by t (in place in a).
static void pose_blend(Pose* a, const Pose* b, float t, int n, const uint8_t* mask) {
    for (int i = 0; i < n; i++) {
        if (mask && !mask[i]) continue;
        a->loc[i] = v3_add(a->loc[i], v3_scale(v3_sub(b->loc[i], a->loc[i]), t));
        a->sc[i] = v3_add(a->sc[i], v3_scale(v3_sub(b->sc[i], a->sc[i]), t));
        quat_slerp(a->q[i], b->q[i], t, a->q[i]);
    }
}

// Accumulates w * b into a weighted sum (quaternions on the side of the first): finish with pose_normalize.
static void pose_accum(Pose* acc, const Pose* b, float w, int n, bool first) {
    for (int i = 0; i < n; i++) {
        if (first) {
            acc->loc[i] = v3_scale(b->loc[i], w);
            acc->sc[i] = v3_scale(b->sc[i], w);
            for (int k = 0; k < 4; k++) acc->q[i][k] = b->q[i][k] * w;
            continue;
        }
        acc->loc[i] = v3_add(acc->loc[i], v3_scale(b->loc[i], w));
        acc->sc[i] = v3_add(acc->sc[i], v3_scale(b->sc[i], w));
        float d = acc->q[i][0] * b->q[i][0] + acc->q[i][1] * b->q[i][1] + acc->q[i][2] * b->q[i][2] + acc->q[i][3] * b->q[i][3];
        float s = d < 0.0f ? -w : w;
        for (int k = 0; k < 4; k++) acc->q[i][k] += b->q[i][k] * s;
    }
}

static void pose_normalize(Pose* p, float total, int n) {
    float inv = total > 1e-9f ? 1.0f / total : 1.0f;
    for (int i = 0; i < n; i++) {
        p->loc[i] = v3_scale(p->loc[i], inv);
        p->sc[i] = v3_scale(p->sc[i], inv);
        quat_normalize(p->q[i]);
    }
}

// ---------------------------------------------------------------------------
// Runtime: instances
// ---------------------------------------------------------------------------

typedef struct AgNodeRt {
    uint32_t seen;          // last update that evaluated it
    float time;             // clips: the frame in the action
    float phase;            // blend spaces: 0..1
    float w[AG_MAX_IN];     // crossfading blends: the weight of each input
    int cur;                // random: current sample
    uint32_t rng;
    float sv, sdv;          // smooth: value and velocity
    vec3* sp;               // spring: particles (world) and velocities
    vec3* svel;
    int sn;
    float weight;           // contribution in the last update (debug)
    float value;            // value nodes: cached value of this update
    uint32_t value_seen;
    float bx, by;           // blend spaces: last position
    bool fresh_done;
} AgNodeRt;

typedef struct AgSmRt {
    bool init;
    int state, from, trans;
    float state_time, trans_time;
    bool in_trans;
    bool inertial;          // the running transition decays an offset instead of crossfading
    bool need_offset;       // the offset is taken on the next evaluation of the new state
    Pose last, offset;      // last output; inertialization offset (output minus new state)
    bool has_last;
} AgSmRt;

typedef struct ActionMap {
    int action;
    uint32_t rev, arm_rev;
    int* bone; // per curve: bone index, -1
    int count;
} ActionMap;

#define AG_MAX_MAPS 32

typedef struct AgInstance {
    bool used;
    int object, graph;
    uint32_t graph_rev, arm_rev;
    int nb;
    float last_frame;
    bool valid, live;
    double time;
    uint32_t update;
    float dt;
    float params[AG_MAX_PARAMS];
    bool param_live[AG_MAX_PARAMS];
    float param_prev_anim[AG_MAX_PARAMS];
    AgNodeRt nodes[AG_MAX_NODES];
    AgSmRt sms[AG_MAX_SM];
    Pose out, keyed;
    bool has_out;
    Pose* pool;
    int pool_cap, pool_used;
    int* order;             // bones, parents first
    int* mirror;            // each bone's mirror (itself when none)
    ArmMirrorMap mmap;      // pairs and the exact channel conversion (rests that aren't mirror images)
    mat4* mats;             // FK scratch
    mat4* rest_inv;
    ActionMap maps[AG_MAX_MAPS];
    int map_count;
    // During an update
    Scene* scene;
    const AnimGraph* g;
    Armature* arm;
    AgDebug dbg;
} AgInstance;

struct AnimRuntime {
    AgInstance* inst;
    int cap;
};

static void instance_clear(AgInstance* in) {
    for (int i = 0; i < AG_MAX_NODES; i++) {
        free(in->nodes[i].sp);
        free(in->nodes[i].svel);
    }
    for (int i = 0; i < AG_MAX_SM; i++) {
        pose_free(&in->sms[i].last);
        pose_free(&in->sms[i].offset);
    }
    for (int i = 0; i < in->pool_cap; i++) pose_free(&in->pool[i]);
    free(in->pool);
    pose_free(&in->out);
    pose_free(&in->keyed);
    free(in->order);
    free(in->mirror);
    free(in->mats);
    arm_mirror_map_free(&in->mmap);
    free(in->rest_inv);
    for (int i = 0; i < in->map_count; i++) free(in->maps[i].bone);
    memset(in, 0, sizeof *in);
}

void animgraph_runtime_free(Scene* s) {
    struct AnimRuntime* rt = s->anim_rt;
    if (!rt) return;
    for (int i = 0; i < rt->cap; i++) instance_clear(&rt->inst[i]);
    free(rt->inst);
    free(rt);
    s->anim_rt = NULL;
}

void animgraph_runtime_reset(Scene* s) { animgraph_runtime_free(s); }

static AgInstance* find_instance(const Scene* s, int object) {
    const struct AnimRuntime* rt = s->anim_rt;
    if (!rt) return NULL;
    for (int i = 0; i < rt->cap; i++)
        if (rt->inst[i].used && rt->inst[i].object == object) return &rt->inst[i];
    return NULL;
}

static AgInstance* get_instance(Scene* s, int object) {
    AgInstance* in = find_instance(s, object);
    if (in) return in;
    if (!s->anim_rt) {
        s->anim_rt = calloc(1, sizeof *s->anim_rt);
        if (!s->anim_rt) return NULL;
    }
    struct AnimRuntime* rt = s->anim_rt;
    for (int i = 0; i < rt->cap; i++)
        if (!rt->inst[i].used) {
            in = &rt->inst[i];
            break;
        }
    if (!in) {
        int cap = rt->cap ? rt->cap * 2 : 4;
        AgInstance* n = realloc(rt->inst, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        memset(n + rt->cap, 0, sizeof *n * (size_t)(cap - rt->cap));
        rt->inst = n;
        in = &rt->inst[rt->cap];
        rt->cap = cap;
    }
    memset(in, 0, sizeof *in);
    in->used = true;
    in->object = object;
    in->graph = -1;
    return in;
}

// Resets the simulation (keeps the slot, its object and live flag).
static void instance_restart(AgInstance* in) {
    int object = in->object;
    bool live = in->live;
    float params[AG_MAX_PARAMS];
    bool param_live[AG_MAX_PARAMS];
    memcpy(params, in->params, sizeof params);
    memcpy(param_live, in->param_live, sizeof param_live);
    instance_clear(in);
    in->used = true;
    in->object = object;
    in->graph = -1;
    in->live = live;
    if (live) { // live values survive a restart (the user is driving them)
        memcpy(in->params, params, sizeof params);
        memcpy(in->param_live, param_live, sizeof param_live);
    }
}

static bool instance_setup(AgInstance* in, Scene* s, int graph, Armature* a) {
    instance_restart(in);
    int n = a->bone_count;
    in->graph = graph;
    in->graph_rev = s->graphs[graph].revision;
    in->arm_rev = a->revision;
    in->nb = n;
    in->order = malloc(sizeof *in->order * (size_t)(n ? n : 1));
    in->mirror = malloc(sizeof *in->mirror * (size_t)(n ? n : 1));
    in->mats = malloc(sizeof *in->mats * (size_t)(n ? n : 1));
    in->rest_inv = malloc(sizeof *in->rest_inv * (size_t)(n ? n : 1));
    if (!in->order || !in->mirror || !in->mats || !in->rest_inv || !pose_alloc(&in->out, n) || !pose_alloc(&in->keyed, n))
        return false;
    // Parents first.
    uint8_t* mark = calloc((size_t)(n ? n : 1), 1);
    if (!mark) return false;
    int k = 0;
    for (int pass = 0; pass <= n && k < n; pass++)
        for (int b = 0; b < n; b++) {
            if (mark[b]) continue;
            int p = a->bones[b].parent;
            if (p >= 0 && p < n && !mark[p] && pass < n) continue;
            mark[b] = 1;
            in->order[k++] = b;
        }
    free(mark);
    arm_mirror_map_build(&in->mmap, a);
    for (int b = 0; b < n; b++) {
        int m = armature_mirror_bone(a, b);
        in->mirror[b] = m >= 0 ? m : b;
        mat4 inv;
        in->rest_inv[b] = mat4_inverse(a->bones[b].rest, &inv) ? inv : mat4_identity();
    }
    const AnimGraph* g = &s->graphs[graph];
    for (int p = 0; p < g->param_count; p++)
        if (!in->param_live[p]) in->params[p] = g->params[p].type == AGP_TRIGGER ? 0.0f : g->params[p].value;
    pose_rest(&in->out, n);
    return true;
}

static Pose* pose_acquire(AgInstance* in) {
    if (in->pool_used == in->pool_cap) {
        int cap = in->pool_cap ? in->pool_cap * 2 : 8;
        Pose* p = realloc(in->pool, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        memset(p + in->pool_cap, 0, sizeof *p * (size_t)(cap - in->pool_cap));
        for (int i = in->pool_cap; i < cap; i++)
            if (!pose_alloc(&p[i], in->nb)) {
                in->pool = p;
                in->pool_cap = i;
                return NULL;
            }
        in->pool = p;
        in->pool_cap = cap;
    }
    return &in->pool[in->pool_used++];
}

static void pose_release(AgInstance* in) {
    if (in->pool_used > 0) in->pool_used--;
}

// Curve -> bone mapping of an action for this armature (cached by revisions).
static const ActionMap* action_map(AgInstance* in, const Action* act, int action) {
    ActionMap* m = NULL;
    for (int i = 0; i < in->map_count && !m; i++)
        if (in->maps[i].action == action) m = &in->maps[i];
    if (m && m->bone && m->rev == act->revision && m->arm_rev == in->arm->revision && m->count == act->curve_count) return m;
    if (!m) {
        if (in->map_count == AG_MAX_MAPS) { // forget the oldest
            free(in->maps[0].bone);
            memmove(&in->maps[0], &in->maps[1], sizeof in->maps[0] * (AG_MAX_MAPS - 1));
            in->map_count--;
        }
        m = &in->maps[in->map_count++];
        memset(m, 0, sizeof *m);
        m->action = action;
    }
    free(m->bone);
    m->count = 0;
    m->bone = malloc(sizeof *m->bone * (size_t)(act->curve_count ? act->curve_count : 1));
    if (!m->bone) return NULL;
    for (int c = 0; c < act->curve_count; c++)
        m->bone[c] = act->curves[c].bone[0] ? armature_find_bone(in->arm, act->curves[c].bone) : -1;
    m->count = act->curve_count;
    m->rev = act->revision;
    m->arm_rev = in->arm->revision;
    return m;
}

// The pose of an action at frame t: its bone curves over the rest pose.
static void sample_action(AgInstance* in, int action, float t, Pose* out) {
    pose_rest(out, in->nb);
    const Action* act = scene_action_c(in->scene, action);
    if (!act) return;
    const ActionMap* m = action_map(in, act, action);
    if (!m) return;
    for (int c = 0; c < act->curve_count; c++) {
        int b = m->bone[c];
        const FCurve* cu = &act->curves[c];
        if (b < 0 || cu->mute || cu->count == 0 || cu->channel >= CH_PROP) continue;
        float v = fcurve_eval(cu, t);
        switch (cu->channel) {
        case CH_LOC_X: out->loc[b].x = v; break;
        case CH_LOC_Y: out->loc[b].y = v; break;
        case CH_LOC_Z: out->loc[b].z = v; break;
        case CH_ROT_X: out->q[b][1] = v; break;
        case CH_ROT_Y: out->q[b][2] = v; break;
        case CH_ROT_Z: out->q[b][3] = v; break;
        case CH_ROT_W: out->q[b][0] = v; break;
        case CH_SCALE_X: out->sc[b].x = v; break;
        case CH_SCALE_Y: out->sc[b].y = v; break;
        case CH_SCALE_Z: out->sc[b].z = v; break;
        default: break;
        }
    }
    for (int b = 0; b < in->nb; b++) quat_normalize(out->q[b]);
}

static void mirror_pose(AgInstance* in, Pose* p) {
    Pose* tmp = pose_acquire(in);
    if (!tmp) return;
    pose_copy(tmp, p, in->nb);
    for (int b = 0; b < in->nb; b++) {
        int m = in->mirror[b];
        p->loc[b] = tmp->loc[m];
        memcpy(p->q[b], tmp->q[m], sizeof p->q[b]);
        p->sc[b] = tmp->sc[m];
        if (m < in->mmap.count) arm_mirror_channel(&in->mmap, m, &p->loc[b], p->q[b], &p->sc[b], NULL);
        else anim_mirror_bone_values(&p->loc[b], p->q[b]);
    }
    pose_release(in);
}

// Removes the horizontal (armature X/Y) motion of the root bones.
static void root_in_place(AgInstance* in, Pose* p) {
    for (int b = 0; b < in->nb; b++) {
        const Bone* bone = &in->arm->bones[b];
        if (bone->parent >= 0) continue;
        vec3 d = mat4_mul_dir(bone->rest, p->loc[b]);
        d.x = d.y = 0.0f;
        p->loc[b] = mat4_mul_dir(in->rest_inv[b], d);
    }
}

// --- FK of a pose (for the procedural nodes) ---------------------------------------------------------------------------

static mat4 chan_mat(const Pose* p, int b) {
    float q[4];
    memcpy(q, p->q[b], sizeof q);
    quat_normalize(q);
    return mat4_mul(mat4_translate(p->loc[b]), mat4_mul(mat4_from_quat(q), mat4_scale(p->sc[b])));
}

static mat4 base_of(AgInstance* in, int b) {
    const Bone* bone = &in->arm->bones[b];
    if (bone->parent < 0) return bone->rest;
    return mat4_mul(in->mats[bone->parent], mat4_mul(in->rest_inv[bone->parent], bone->rest));
}

static void pose_fk(AgInstance* in, const Pose* p) {
    for (int k = 0; k < in->nb; k++) {
        int b = in->order[k];
        in->mats[b] = mat4_mul(base_of(in, b), chan_mat(p, b));
    }
}

// Channel of bone b that puts it at matrix m (its parent's matrix in mats is current).
static void set_from_matrix(AgInstance* in, Pose* p, int b, mat4 m) {
    mat4 inv, rot;
    if (!mat4_inverse(base_of(in, b), &inv)) return;
    vec3 loc, sc;
    mat4_decompose(mat4_mul(inv, m), &loc, &rot, &sc);
    float q[4];
    quat_from_mat4(rot, q);
    float d = q[0] * p->q[b][0] + q[1] * p->q[b][1] + q[2] * p->q[b][2] + q[3] * p->q[b][3];
    if (d < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    p->loc[b] = loc;
    memcpy(p->q[b], q, sizeof q);
    p->sc[b] = sc;
    in->mats[b] = m;
}

// The subtree of b in mats follows its new matrix.
static void refresh_children(AgInstance* in, const Pose* p, int b) {
    for (int k = 0; k < in->nb; k++) {
        int c = in->order[k];
        if (c == b) continue;
        bool below = false;
        for (int j = in->arm->bones[c].parent; j >= 0; j = in->arm->bones[j].parent)
            if (j == b) {
                below = true;
                break;
            }
        if (below) in->mats[c] = mat4_mul(base_of(in, c), chan_mat(p, c));
    }
}

static vec3 mpos(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }
static vec3 mtail(AgInstance* in, int b) { return mat4_mul_point(in->mats[b], v3(0, in->arm->bones[b].length, 0)); }

static mat4 rot_about(mat4 m, const float q[4], vec3 p) {
    mat4 r = mat4_mul(mat4_translate(p), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(p, -1.0f))));
    return mat4_mul(r, m);
}

// ---------------------------------------------------------------------------
// Runtime: evaluation
// ---------------------------------------------------------------------------

static void eval_pose(AgInstance* in, int node, float dt, float weight, Pose* out);
static float node_value(AgInstance* in, int node);

static float input_value(AgInstance* in, int node, int sock) {
    int l = animgraph_input_link(in->g, node, sock);
    if (l >= 0) return node_value(in, in->g->links[l].from);
    return in->g->nodes[node].in[sock];
}

// The pose plugged into an input (the rest pose when nothing is). Returns whether something was.
static bool input_pose(AgInstance* in, int node, int sock, float dt, float weight, Pose* out) {
    int l = animgraph_input_link(in->g, node, sock);
    if (l < 0) {
        pose_rest(out, in->nb);
        return false;
    }
    eval_pose(in, in->g->links[l].from, dt, weight, out);
    return true;
}

static float fps_of(const AgInstance* in) { return in->scene->fps > 0.0f ? in->scene->fps : 24.0f; }

// Seconds of a clip at rate 1.
static float action_seconds(AgInstance* in, int action) {
    const Action* act = scene_action_c(in->scene, action);
    if (!act) return 0.0f;
    float s0, s1;
    action_clip_range(act, &s0, &s1);
    return (s1 - s0) / fps_of(in);
}

static float wrap_time(float t, float start, float len) {
    if (len <= 0.0f) return start;
    float x = fmodf(t - start, len);
    if (x < 0.0f) x += len;
    return start + x;
}

static void eval_clip(AgInstance* in, int node, AgNodeRt* rt, bool fresh, float dt, Pose* out) {
    const AgNode* nd = &in->g->nodes[node];
    const Action* act = scene_action_c(in->scene, nd->action);
    if (!act) {
        pose_rest(out, in->nb);
        return;
    }
    float s0, s1;
    action_clip_range(act, &s0, &s1);
    float len = s1 - s0;
    if (fresh) {
        rt->time = s0 + nd->fval[1];
    } else {
        float rate = nd->fval[0] * input_value(in, node, 0);
        rt->time += dt * fps_of(in) * rate;
    }
    if (nd->ival[0] || act->cyclic) rt->time = wrap_time(rt->time, s0, len);
    else rt->time = clampf(rt->time, s0, s1);
    sample_action(in, nd->action, rt->time, out);
    if (nd->ival[1]) mirror_pose(in, out);
    if (nd->ival[2]) root_in_place(in, out);
    in->dbg.clip_phase[node] = len > 0.0f ? (rt->time - s0) / len : 0.0f;
}

static float bs_weights(const AgNode* nd, float x, float y, bool two_d, float* w) {
    int n = nd->sample_count;
    float total = 0.0f;
    for (int i = 0; i < n; i++) w[i] = 0.0f;
    if (n == 0) return 0.0f;
    if (!two_d) {
        // Neighbors along X: the two samples around x, linearly.
        int lo = -1, hi = -1;
        for (int i = 0; i < n; i++) {
            float px = nd->sample_pos[i][0];
            if (px <= x && (lo < 0 || px > nd->sample_pos[lo][0])) lo = i;
            if (px >= x && (hi < 0 || px < nd->sample_pos[hi][0])) hi = i;
        }
        if (lo < 0) lo = hi;
        if (hi < 0) hi = lo;
        float a = nd->sample_pos[lo][0], b = nd->sample_pos[hi][0];
        if (lo == hi || b - a < 1e-6f) {
            w[lo] = 1.0f;
        } else {
            float t = (x - a) / (b - a);
            w[lo] += 1.0f - t;
            w[hi] += t;
        }
        return 1.0f;
    }
    // Gradient band interpolation (Unity's Freeform Cartesian): each sample's weight falls off toward every other.
    for (int i = 0; i < n; i++) {
        float pix = nd->sample_pos[i][0], piy = nd->sample_pos[i][1], wi = 1.0f;
        for (int j = 0; j < n && wi > 0.0f; j++) {
            if (j == i) continue;
            float dx = nd->sample_pos[j][0] - pix, dy = nd->sample_pos[j][1] - piy;
            float len2 = dx * dx + dy * dy;
            if (len2 < 1e-12f) continue;
            float h = 1.0f - ((x - pix) * dx + (y - piy) * dy) / len2;
            wi = fminf(wi, clampf(h, 0.0f, 1.0f));
        }
        w[i] = wi;
        total += wi;
    }
    if (total < 1e-6f) { // outside every band: the nearest
        int best = 0;
        float bd = INFINITY;
        for (int i = 0; i < n; i++) {
            float dx = nd->sample_pos[i][0] - x, dy = nd->sample_pos[i][1] - y, d = dx * dx + dy * dy;
            if (d < bd) {
                bd = d;
                best = i;
            }
        }
        w[best] = 1.0f;
        total = 1.0f;
    }
    for (int i = 0; i < n; i++) w[i] /= total;
    return 1.0f;
}

static void eval_blend_space(AgInstance* in, int node, AgNodeRt* rt, bool fresh, float dt, Pose* out, bool two_d) {
    const AgNode* nd = &in->g->nodes[node];
    float x = input_value(in, node, 0), y = two_d ? input_value(in, node, 1) : 0.0f;
    rt->bx = x;
    rt->by = y;
    in->dbg.blend_pos[node][0] = x;
    in->dbg.blend_pos[node][1] = y;
    float w[AG_MAX_SAMPLES];
    bs_weights(nd, x, y, two_d, w);
    // Synced by phase: one cycle lasts the weighted mean of the samples' lengths.
    float dur = 0.0f;
    for (int i = 0; i < nd->sample_count; i++) dur += w[i] * action_seconds(in, nd->sample_action[i]);
    if (fresh) rt->phase = 0.0f;
    else if (dur > 1e-6f) rt->phase += dt * nd->fval[0] / dur;
    if (nd->ival[0]) rt->phase -= floorf(rt->phase);
    else rt->phase = clampf(rt->phase, 0.0f, 1.0f);
    Pose* tmp = pose_acquire(in);
    if (!tmp) {
        pose_rest(out, in->nb);
        return;
    }
    float total = 0.0f;
    bool first = true;
    for (int i = 0; i < nd->sample_count; i++) {
        if (w[i] < 1e-4f) continue;
        const Action* act = scene_action_c(in->scene, nd->sample_action[i]);
        if (!act) continue;
        float s0, s1;
        action_clip_range(act, &s0, &s1);
        sample_action(in, nd->sample_action[i], s0 + rt->phase * (s1 - s0), tmp);
        pose_accum(out, tmp, w[i], in->nb, first);
        first = false;
        total += w[i];
    }
    pose_release(in);
    if (first) pose_rest(out, in->nb);
    else pose_normalize(out, total, in->nb);
    in->dbg.clip_phase[node] = rt->phase;
}

static uint32_t rng_next(uint32_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static int pick_random(const AgNode* nd, uint32_t* rng, int avoid) {
    float total = 0.0f;
    for (int i = 0; i < nd->sample_count; i++)
        if (i != avoid || nd->sample_count == 1) total += fmaxf(nd->sample_pos[i][0], 0.0f) + 1e-6f;
    float r = (float)(rng_next(rng) & 0xFFFFFF) / (float)0x1000000 * total;
    for (int i = 0; i < nd->sample_count; i++) {
        if (i == avoid && nd->sample_count > 1) continue;
        r -= fmaxf(nd->sample_pos[i][0], 0.0f) + 1e-6f;
        if (r <= 0.0f) return i;
    }
    return nd->sample_count - 1;
}

static void eval_random(AgInstance* in, int node, AgNodeRt* rt, bool fresh, float dt, Pose* out) {
    const AgNode* nd = &in->g->nodes[node];
    if (nd->sample_count == 0) {
        pose_rest(out, in->nb);
        return;
    }
    if (fresh) {
        rt->rng = 0x9E3779B9u ^ (uint32_t)(nd->ival[0] * 7919 + node * 31 + 1);
        rt->cur = pick_random(nd, &rt->rng, -1);
        const Action* a = scene_action_c(in->scene, nd->sample_action[rt->cur]);
        float s0 = 0, s1 = 0;
        if (a) action_clip_range(a, &s0, &s1);
        rt->time = s0;
    } else {
        rt->time += dt * fps_of(in) * nd->fval[0];
    }
    const Action* a = scene_action_c(in->scene, nd->sample_action[rt->cur]);
    float s0 = 0, s1 = 0;
    if (a) action_clip_range(a, &s0, &s1);
    if (rt->time > s1) { // the clip ended: another one
        float over = rt->time - s1;
        rt->cur = pick_random(nd, &rt->rng, rt->cur);
        a = scene_action_c(in->scene, nd->sample_action[rt->cur]);
        s0 = s1 = 0;
        if (a) action_clip_range(a, &s0, &s1);
        rt->time = s0 + fminf(over, fmaxf(s1 - s0, 0.0f));
    }
    sample_action(in, nd->sample_action[rt->cur], rt->time, out);
    in->dbg.clip_phase[node] = s1 > s0 ? (rt->time - s0) / (s1 - s0) : 0.0f;
}

// Crossfading choice among pose inputs first..first+count-1: the chosen one's weight rises over blend_time.
static void eval_choice(AgInstance* in, int node, AgNodeRt* rt, bool fresh, float dt, float weight, int first, int count,
                        int chosen, float blend_time, Pose* out) {
    if (count <= 0) {
        pose_rest(out, in->nb);
        return;
    }
    if (chosen < 0) chosen = 0;
    if (chosen >= count) chosen = count - 1;
    float step = blend_time > 1e-4f ? dt / blend_time : 1.0f;
    for (int i = 0; i < count; i++) {
        if (fresh) rt->w[i] = i == chosen ? 1.0f : 0.0f;
        else if (i == chosen) rt->w[i] = fminf(1.0f, rt->w[i] + step);
        else rt->w[i] = fmaxf(0.0f, rt->w[i] - step);
    }
    float total = 0.0f;
    for (int i = 0; i < count; i++) total += rt->w[i];
    if (total < 1e-6f) {
        rt->w[chosen] = 1.0f;
        total = 1.0f;
    }
    Pose* tmp = pose_acquire(in);
    if (!tmp) {
        pose_rest(out, in->nb);
        return;
    }
    bool firstp = true;
    for (int i = 0; i < count; i++) {
        if (rt->w[i] < 1e-4f) continue;
        float wi = rt->w[i] / total;
        input_pose(in, node, first + i, dt, weight * wi, tmp);
        pose_accum(out, tmp, wi, in->nb, firstp);
        firstp = false;
    }
    pose_release(in);
    pose_normalize(out, 1.0f, in->nb);
}

static void bone_branch_mask(AgInstance* in, const char* bone, uint8_t* mask) {
    int root = armature_find_bone(in->arm, bone);
    for (int b = 0; b < in->nb; b++) {
        if (root < 0) {
            mask[b] = 1;
            continue;
        }
        mask[b] = b == root || armature_bone_is_ancestor(in->arm, root, b);
    }
}

// --- State machines -------------------------------------------------------------------------------------------------

static bool compare(int op, float v, float ref) {
    switch (op) {
    case AGCMP_GREATER: return v > ref;
    case AGCMP_LESS: return v < ref;
    case AGCMP_EQUAL: return fabsf(v - ref) < 1e-4f;
    case AGCMP_NOT_EQUAL: return fabsf(v - ref) >= 1e-4f;
    case AGCMP_GREATER_EQ: return v >= ref;
    case AGCMP_LESS_EQ: return v <= ref;
    case AGCMP_TRUE: return v > 0.5f;
    case AGCMP_FALSE: return v <= 0.5f;
    default: return false;
    }
}

static bool condition_true(AgInstance* in, const AgCondition* c) {
    if (c->param < 0 || c->param >= in->g->param_count) return false;
    return compare(c->op, in->params[c->param], c->value);
}

// Length (s) of a state when it plays a clip (directly, or a blend space / random clip), else 0.
static float state_length(AgInstance* in, int node, int state, float speed) {
    int l = animgraph_input_link(in->g, node, state);
    if (l < 0) return 0.0f;
    const AgNode* src = &in->g->nodes[in->g->links[l].from];
    float len = 0.0f;
    if (src->type == AGN_CLIP) len = action_seconds(in, src->action) / fmaxf(fabsf(src->fval[0]), 1e-3f);
    else if ((src->type == AGN_BLEND_SPACE_1D || src->type == AGN_BLEND_SPACE_2D || src->type == AGN_RANDOM) &&
             src->sample_count > 0)
        len = action_seconds(in, src->sample_action[0]);
    return len / fmaxf(fabsf(speed), 1e-3f);
}

static bool transition_ready(AgInstance* in, int node, const AgStateMachine* m, const AgSmRt* r, const AgTransition* t) {
    for (int c = 0; c < t->cond_count; c++)
        if (!condition_true(in, &t->conds[c])) return false;
    if (t->use_exit_time) {
        float len = state_length(in, node, r->state, m->states[r->state].speed);
        float progress = len > 1e-6f ? r->state_time / len : r->state_time;
        if (progress < t->exit_time) return false;
    } else if (t->cond_count == 0) {
        return false; // neither conditions nor exit time: never (it would fire every frame)
    }
    return true;
}

static void consume_triggers(AgInstance* in, const AgTransition* t) {
    for (int c = 0; c < t->cond_count; c++) {
        int p = t->conds[c].param;
        if (p >= 0 && p < in->g->param_count && in->g->params[p].type == AGP_TRIGGER) in->params[p] = 0.0f;
    }
}

static float blend_curve(int curve, float x) {
    x = clampf(x, 0.0f, 1.0f);
    return curve == AGB_LINEAR ? x : x * x * (3.0f - 2.0f * x);
}

static void eval_state_machine(AgInstance* in, int node, bool fresh, float dt, float weight, Pose* out) {
    const AgNode* nd = &in->g->nodes[node];
    int smi = nd->ival[0];
    if (smi < 0 || smi >= AG_MAX_SM || !in->g->sms[smi].used || in->g->sms[smi].state_count == 0) {
        pose_rest(out, in->nb);
        return;
    }
    const AgStateMachine* m = &in->g->sms[smi];
    AgSmRt* r = &in->sms[smi];
    if (fresh || !r->init) {
        r->init = true;
        r->state = m->entry >= 0 && m->entry < m->state_count ? m->entry : 0;
        r->from = -1;
        r->in_trans = false;
        r->state_time = 0.0f;
        r->has_last = false;
        if (!r->last.loc && !pose_alloc(&r->last, in->nb)) return;
        if (!r->offset.loc && !pose_alloc(&r->offset, in->nb)) return;
    }
    // A transition from the current state (or from any state), in list order; during an interruptible transition,
    // those leaving its target interrupt it (the pose then settles by inertialization).
    bool can_switch = !r->in_trans || m->trans[r->trans].interruptible;
    if (can_switch) {
        for (int t = 0; t < m->trans_count; t++) {
            const AgTransition* tr = &m->trans[t];
            if (tr->to == r->state || tr->to < 0 || tr->to >= m->state_count) continue;
            if (tr->from >= 0 && tr->from != r->state) continue;
            if (!transition_ready(in, node, m, r, tr)) continue;
            consume_triggers(in, tr);
            bool interrupt = r->in_trans;
            r->from = r->state;
            r->state = tr->to;
            r->trans = t;
            r->state_time = 0.0f;
            r->trans_time = 0.0f;
            r->in_trans = tr->duration > 1e-4f;
            r->inertial = r->in_trans && (tr->blend == AGB_INERTIAL || interrupt) && r->has_last;
            r->need_offset = r->inertial;
            break;
        }
    }
    float speed = m->states[r->state].speed;
    Pose* cur = pose_acquire(in);
    if (!cur) {
        pose_rest(out, in->nb);
        return;
    }
    if (r->in_trans) {
        const AgTransition* tr = &m->trans[r->trans];
        float x = blend_curve(tr->blend, r->trans_time / tr->duration);
        if (r->inertial) {
            input_pose(in, node, r->state, dt * speed, weight, out);
            if (r->need_offset) { // output before the switch minus the new state's pose
                for (int b = 0; b < in->nb; b++) {
                    r->offset.loc[b] = v3_sub(r->last.loc[b], out->loc[b]);
                    r->offset.sc[b] = v3_sub(r->last.sc[b], out->sc[b]);
                    float inv[4];
                    quat_conjugate(out->q[b], inv);
                    quat_mul(r->last.q[b], inv, r->offset.q[b]);
                    quat_normalize(r->offset.q[b]);
                }
                r->need_offset = false;
            }
            float k = 1.0f - x, id[4] = { 1, 0, 0, 0 };
            for (int b = 0; b < in->nb; b++) {
                out->loc[b] = v3_add(out->loc[b], v3_scale(r->offset.loc[b], k));
                out->sc[b] = v3_add(out->sc[b], v3_scale(r->offset.sc[b], k));
                float qo[4], q[4];
                quat_slerp(id, r->offset.q[b], k, qo);
                quat_mul(qo, out->q[b], q);
                memcpy(out->q[b], q, sizeof q);
            }
        } else {
            float from_speed = r->from >= 0 ? m->states[r->from].speed : 1.0f;
            input_pose(in, node, r->from, dt * from_speed, weight * (1.0f - x), cur);
            input_pose(in, node, r->state, dt * speed, weight * x, out);
            Pose* a = cur;
            pose_blend(a, out, x, in->nb, NULL);
            pose_copy(out, a, in->nb);
        }
        r->trans_time += dt;
        if (r->trans_time >= tr->duration) {
            r->in_trans = false;
            r->from = -1;
        }
    } else {
        input_pose(in, node, r->state, dt * speed, weight, out);
    }
    pose_release(in);
    r->state_time += dt * speed;
    pose_copy(&r->last, out, in->nb);
    r->has_last = true;
    in->dbg.state[smi] = r->state;
    in->dbg.from_state[smi] = r->in_trans ? r->from : -1;
    in->dbg.trans_progress[smi] = r->in_trans ? clampf(r->trans_time / m->trans[r->trans].duration, 0.0f, 1.0f) : 0.0f;
    in->dbg.state_time[smi] = r->state_time;
}

// --- Procedural nodes -------------------------------------------------------------------------------------------------

static vec3 point_or_bone(AgInstance* in, int node, const char* bone, int sock_x) {
    int t = armature_find_bone(in->arm, bone);
    if (t >= 0) return mpos(in->mats[t]);
    return v3(input_value(in, node, sock_x), input_value(in, node, sock_x + 1), input_value(in, node, sock_x + 2));
}

static void eval_two_bone_ik(AgInstance* in, int node, Pose* p, float alpha) {
    const AgNode* nd = &in->g->nodes[node];
    int lower = armature_find_bone(in->arm, nd->bone);
    if (lower < 0 || alpha <= 0.0f) return;
    int upper = in->arm->bones[lower].parent;
    if (upper < 0) return;
    pose_fk(in, p);
    vec3 T = point_or_bone(in, node, nd->bone2, 2);
    vec3 A = mpos(in->mats[upper]), B = mpos(in->mats[lower]), C = mtail(in, lower);
    float a = v3_len(v3_sub(B, A)), b = v3_len(v3_sub(C, B));
    if (a < 1e-6f || b < 1e-6f) return;
    vec3 AT = v3_sub(T, A);
    float d = clampf(v3_len(AT), fabsf(a - b) + 1e-4f, a + b - 1e-4f);
    vec3 dir = v3_len(AT) > 1e-8f ? v3_norm(AT) : v3_norm(v3_sub(C, A));
    // Bend direction: toward the pole, else the current bend.
    int pole = armature_find_bone(in->arm, nd->bone3);
    vec3 bend = pole >= 0 ? v3_sub(mpos(in->mats[pole]), A) : v3_sub(B, A);
    bend = v3_sub(bend, v3_scale(dir, v3_dot(bend, dir)));
    if (v3_len(bend) < 1e-6f) bend = v3_sub(v3(0, 0, 1), v3_scale(dir, dir.z));
    bend = v3_norm(bend);
    float cosA = clampf((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f), sinA = sqrtf(1.0f - cosA * cosA);
    vec3 B2 = v3_add(A, v3_add(v3_scale(dir, cosA * a), v3_scale(bend, sinA * a)));
    vec3 C2 = v3_add(A, v3_scale(dir, d));
    float q[4], qi[4], id[4] = { 1, 0, 0, 0 };
    quat_between(v3_sub(B, A), v3_sub(B2, A), q);
    quat_slerp(id, q, alpha, qi);
    set_from_matrix(in, p, upper, rot_about(in->mats[upper], qi, A));
    in->mats[lower] = mat4_mul(base_of(in, lower), chan_mat(p, lower));
    vec3 Bn = mpos(in->mats[lower]), Cn = mtail(in, lower);
    quat_between(v3_sub(Cn, Bn), v3_sub(C2, Bn), q);
    quat_slerp(id, q, alpha, qi);
    set_from_matrix(in, p, lower, rot_about(in->mats[lower], qi, Bn));
}

static void eval_look_at(AgInstance* in, int node, Pose* p, float alpha) {
    const AgNode* nd = &in->g->nodes[node];
    int b = armature_find_bone(in->arm, nd->bone);
    if (b < 0 || alpha <= 0.0f) return;
    pose_fk(in, p);
    vec3 T = point_or_bone(in, node, nd->bone2, 2), head = mpos(in->mats[b]);
    int ax = nd->ival[0] < 0 || nd->ival[0] > 5 ? 1 : nd->ival[0];
    vec3 axis = v3(in->mats[b].m[(ax % 3) * 4], in->mats[b].m[(ax % 3) * 4 + 1], in->mats[b].m[(ax % 3) * 4 + 2]);
    if (ax >= 3) axis = v3_scale(axis, -1.0f);
    vec3 want = v3_sub(T, head);
    if (v3_len(want) < 1e-6f || v3_len(axis) < 1e-6f) return;
    float q[4], qi[4], id[4] = { 1, 0, 0, 0 };
    quat_between(axis, want, q);
    float limit = nd->fval[0] > 0.0f ? TL_DEG2RAD(nd->fval[0]) : 0.0f;
    if (limit > 0.0f) { // clamp the turn
        float ang = 2.0f * acosf(clampf(fabsf(q[0]), 0.0f, 1.0f));
        if (ang > limit) {
            float t = limit / ang, lim[4];
            quat_slerp(id, q, t, lim);
            memcpy(q, lim, sizeof q);
        }
    }
    quat_slerp(id, q, alpha, qi);
    set_from_matrix(in, p, b, rot_about(in->mats[b], qi, head));
}

static void eval_transform_bone(AgInstance* in, int node, Pose* p, float alpha) {
    const AgNode* nd = &in->g->nodes[node];
    int b = armature_find_bone(in->arm, nd->bone);
    if (b < 0 || alpha <= 0.0f) return;
    vec3 e = v3(TL_DEG2RAD(input_value(in, node, 2)), TL_DEG2RAD(input_value(in, node, 3)), TL_DEG2RAD(input_value(in, node, 4)));
    vec3 l = v3(input_value(in, node, 5), input_value(in, node, 6), input_value(in, node, 7));
    float q[4], id[4] = { 1, 0, 0, 0 }, qa[4], r[4];
    quat_from_mat4(mat4_euler_xyz(e), q);
    if (nd->ival[0] == 1) { // replace
        float base[4];
        memcpy(base, p->q[b], sizeof base);
        quat_slerp(base, q, alpha, p->q[b]);
        p->loc[b] = v3_add(p->loc[b], v3_scale(v3_sub(l, p->loc[b]), alpha));
        return;
    }
    quat_slerp(id, q, alpha, qa);
    quat_mul(p->q[b], qa, r);
    memcpy(p->q[b], r, sizeof r);
    p->loc[b] = v3_add(p->loc[b], v3_scale(l, alpha));
}

// A chain from bone along its first children: each tail is a particle pulled toward the animated tail by a spring,
// kept at the bone's length from the previous one, simulated in world space (moving the object makes it swing).
static void eval_spring(AgInstance* in, int node, AgNodeRt* rt, bool fresh, float dt, Pose* p, float alpha) {
    const AgNode* nd = &in->g->nodes[node];
    int root = armature_find_bone(in->arm, nd->bone);
    if (root < 0 || alpha <= 0.0f) return;
    int chain[32], n = 0;
    for (int b = root; b >= 0 && n < nd->ival[0] && n < 32;) {
        chain[n++] = b;
        int next = -1;
        for (int c = 0; c < in->nb && next < 0; c++)
            if (in->arm->bones[c].parent == b) next = c;
        b = next;
    }
    if (n == 0) return;
    if (rt->sn != n || !rt->sp) {
        free(rt->sp);
        free(rt->svel);
        rt->sp = calloc((size_t)n, sizeof *rt->sp);
        rt->svel = calloc((size_t)n, sizeof *rt->svel);
        rt->sn = rt->sp && rt->svel ? n : 0;
        if (!rt->sn) return;
        fresh = true;
    }
    pose_fk(in, p);
    mat4 obj = object_matrix(&in->scene->objects[in->object]), inv;
    if (!mat4_inverse(obj, &inv)) return;
    vec3 target[32];
    for (int i = 0; i < n; i++) target[i] = mat4_mul_point(obj, mtail(in, chain[i]));
    if (fresh) {
        for (int i = 0; i < n; i++) {
            rt->sp[i] = target[i];
            rt->svel[i] = v3(0, 0, 0);
        }
    } else if (dt > 0.0f) {
        float k = fmaxf(nd->fval[0], 0.0f), c = fmaxf(nd->fval[1], 0.0f);
        int steps = (int)ceilf(dt / (1.0f / 240.0f));
        if (steps > 64) steps = 64;
        float h = dt / (float)steps;
        for (int s = 0; s < steps; s++) {
            vec3 head = mat4_mul_point(obj, mpos(in->mats[chain[0]]));
            for (int i = 0; i < n; i++) {
                vec3 acc = v3_sub(v3_scale(v3_sub(target[i], rt->sp[i]), k), v3_scale(rt->svel[i], c));
                acc.z -= nd->fval[2];
                rt->svel[i] = v3_add(rt->svel[i], v3_scale(acc, h));
                vec3 np = v3_add(rt->sp[i], v3_scale(rt->svel[i], h));
                float len = v3_len(v3_sub(target[i], i == 0 ? head : target[i - 1]));
                vec3 d = v3_sub(np, head);
                float dl = v3_len(d);
                if (dl > 1e-8f) np = v3_add(head, v3_scale(d, len / dl));
                rt->svel[i] = v3_scale(v3_sub(np, rt->sp[i]), 1.0f / h);
                rt->sp[i] = np;
                head = np;
            }
        }
    }
    // Aim each bone at its particle.
    float id[4] = { 1, 0, 0, 0 };
    for (int i = 0; i < n; i++) {
        int b = chain[i];
        if (i > 0) in->mats[b] = mat4_mul(base_of(in, b), chan_mat(p, b));
        vec3 head = mpos(in->mats[b]);
        vec3 want = v3_sub(mat4_mul_point(inv, rt->sp[i]), head), now = v3_sub(mtail(in, b), head);
        if (v3_len(want) < 1e-8f || v3_len(now) < 1e-8f) continue;
        float q[4], qi[4];
        quat_between(now, want, q);
        quat_slerp(id, q, alpha, qi);
        set_from_matrix(in, p, b, rot_about(in->mats[b], qi, head));
        refresh_children(in, p, b);
    }
}

// --- Values -----------------------------------------------------------------------------------------------------------

static float math_op(int op, float a, float b) {
    switch (op) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a * b;
    case 3: return fabsf(b) > 1e-12f ? a / b : 0.0f;
    case 4: return fminf(a, b);
    case 5: return fmaxf(a, b);
    case 6: return a >= 0.0f ? powf(a, b) : 0.0f;
    case 7: return fabsf(a);
    case 8: return sinf(a);
    case 9: return cosf(a);
    case 10: return clampf(a, 0.0f, 1.0f);
    case 11: return fabsf(b) > 1e-12f ? fmodf(a, b) : 0.0f;
    case 12: return roundf(a);
    default: return a;
    }
}

static float node_value(AgInstance* in, int node) {
    AgNodeRt* rt = &in->nodes[node];
    if (rt->value_seen == in->update) return rt->value;
    rt->value_seen = in->update;
    const AgNode* nd = &in->g->nodes[node];
    float v = 0.0f;
    switch (nd->type) {
    case AGN_PARAM: v = nd->ival[0] >= 0 && nd->ival[0] < in->g->param_count ? in->params[nd->ival[0]] : 0.0f; break;
    case AGN_VALUE: v = nd->fval[0]; break;
    case AGN_MATH: v = math_op(nd->ival[0], input_value(in, node, 0), input_value(in, node, 1)); break;
    case AGN_MAP_RANGE: {
        float x = input_value(in, node, 0), a = input_value(in, node, 1), b = input_value(in, node, 2);
        float c = input_value(in, node, 3), d = input_value(in, node, 4);
        float t = fabsf(b - a) > 1e-12f ? (x - a) / (b - a) : 0.0f;
        if (nd->ival[0]) t = clampf(t, 0.0f, 1.0f);
        v = c + (d - c) * t;
        break;
    }
    case AGN_COMPARE: v = compare(nd->ival[0], input_value(in, node, 0), input_value(in, node, 1)) ? 1.0f : 0.0f; break;
    case AGN_LOGIC: {
        bool a = input_value(in, node, 0) > 0.5f, b = input_value(in, node, 1) > 0.5f;
        v = (float)(nd->ival[0] == 0 ? (a && b) : nd->ival[0] == 1 ? (a || b) : nd->ival[0] == 2 ? !a : (a != b));
        break;
    }
    case AGN_TIME: v = nd->ival[0] ? (float)(in->time * fps_of(in)) : (float)in->time; break;
    case AGN_SMOOTH: {
        float x = input_value(in, node, 0), T = fmaxf(input_value(in, node, 1), 1e-4f);
        if (!rt->fresh_done) {
            rt->sv = x;
            rt->sdv = 0.0f;
            rt->fresh_done = true;
        } else if (in->dt > 0.0f) { // critically damped spring (Game Programming Gems 4, SmoothCD)
            float omega = 2.0f / T, xx = omega * in->dt;
            float e = 1.0f / (1.0f + xx + 0.48f * xx * xx + 0.235f * xx * xx * xx);
            float change = rt->sv - x, temp = (rt->sdv + omega * change) * in->dt;
            rt->sdv = (rt->sdv - omega * temp) * e;
            rt->sv = x + (change + temp) * e;
        }
        v = rt->sv;
        break;
    }
    case AGN_OSCILLATOR: {
        float f = input_value(in, node, 0), amp = input_value(in, node, 1), ph = input_value(in, node, 2);
        float x = (float)in->time * f + ph;
        if (nd->ival[0] == 1) v = amp * (4.0f * fabsf(x - floorf(x + 0.5f)) - 1.0f);
        else if (nd->ival[0] == 2) v = amp * (x - floorf(x) < 0.5f ? 1.0f : -1.0f);
        else v = amp * sinf(2.0f * TL_PI * x);
        break;
    }
    default: v = 0.0f; break;
    }
    rt->value = v;
    in->dbg.value[node] = v;
    return v;
}

static void eval_pose(AgInstance* in, int node, float dt, float weight, Pose* out) {
    const AgNode* nd = &in->g->nodes[node];
    AgNodeRt* rt = &in->nodes[node];
    // A node not evaluated in the previous update starts over (clips from their start, springs at rest).
    bool fresh = rt->seen + 1 < in->update || rt->seen == 0;
    if (rt->seen == in->update) fresh = false;
    rt->seen = in->update;
    rt->weight += weight;
    switch (nd->type) {
    case AGN_CLIP: eval_clip(in, node, rt, fresh, dt, out); break;
    case AGN_CLIP_TIME: {
        const Action* act = scene_action_c(in->scene, nd->action);
        float s0 = 0, s1 = 0;
        if (act) action_clip_range(act, &s0, &s1);
        float t = input_value(in, node, 0);
        float f = nd->ival[0] ? s0 + t * (s1 - s0) : t;
        sample_action(in, nd->action, f, out);
        if (nd->ival[1]) mirror_pose(in, out);
        in->dbg.clip_phase[node] = s1 > s0 ? (f - s0) / (s1 - s0) : 0.0f;
        break;
    }
    case AGN_BLEND_SPACE_1D: eval_blend_space(in, node, rt, fresh, dt, out, false); break;
    case AGN_BLEND_SPACE_2D: eval_blend_space(in, node, rt, fresh, dt, out, true); break;
    case AGN_RANDOM: eval_random(in, node, rt, fresh, dt, out); break;
    case AGN_KEYED: pose_copy(out, &in->keyed, in->nb); break;
    case AGN_REST: pose_rest(out, in->nb); break;
    case AGN_BLEND: {
        float a = clampf(input_value(in, node, 2), 0.0f, 1.0f);
        if (a <= 1e-4f) {
            input_pose(in, node, 0, dt, weight, out);
        } else if (a >= 1.0f - 1e-4f) {
            input_pose(in, node, 1, dt, weight, out);
        } else {
            Pose* b = pose_acquire(in);
            if (!b) break;
            input_pose(in, node, 0, dt, weight * (1.0f - a), out);
            input_pose(in, node, 1, dt, weight * a, b);
            pose_blend(out, b, a, in->nb, NULL);
            pose_release(in);
        }
        break;
    }
    case AGN_BLEND_BOOL: {
        bool on = input_value(in, node, 0) > 0.5f;
        eval_choice(in, node, rt, fresh, dt, weight, 1, 2, on ? 0 : 1, nd->fval[0], out);
        break;
    }
    case AGN_BLEND_INT: {
        int count = nd->nin - 1;
        int idx = (int)floorf(input_value(in, node, 0) + 0.5f);
        eval_choice(in, node, rt, fresh, dt, weight, 1, count, idx, nd->fval[0], out);
        break;
    }
    case AGN_LAYERED: {
        float w = clampf(input_value(in, node, 2), 0.0f, 1.0f);
        input_pose(in, node, 0, dt, weight, out);
        if (w <= 1e-4f) break;
        Pose* l = pose_acquire(in);
        if (!l) break;
        input_pose(in, node, 1, dt, weight * w, l);
        uint8_t mask_buf[256];
        uint8_t* mask = in->nb <= 256 ? mask_buf : malloc((size_t)in->nb);
        if (mask) {
            bone_branch_mask(in, nd->bone, mask);
            if (nd->ival[0] == 1) { // additive over the branch
                float id[4] = { 1, 0, 0, 0 };
                for (int b = 0; b < in->nb; b++) {
                    if (!mask[b]) continue;
                    out->loc[b] = v3_add(out->loc[b], v3_scale(l->loc[b], w));
                    float qa[4], r[4];
                    quat_slerp(id, l->q[b], w, qa);
                    quat_mul(out->q[b], qa, r);
                    memcpy(out->q[b], r, sizeof r);
                }
            } else {
                pose_blend(out, l, w, in->nb, mask);
            }
            if (mask != mask_buf) free(mask);
        }
        pose_release(in);
        break;
    }
    case AGN_ADD_APPLY: {
        float a = clampf(input_value(in, node, 2), 0.0f, 1.0f);
        input_pose(in, node, 0, dt, weight, out);
        if (a <= 1e-4f) break;
        Pose* d = pose_acquire(in);
        if (!d) break;
        input_pose(in, node, 1, dt, weight * a, d);
        float id[4] = { 1, 0, 0, 0 };
        for (int b = 0; b < in->nb; b++) {
            out->loc[b] = v3_add(out->loc[b], v3_scale(d->loc[b], a));
            out->sc[b] = v3_mul(out->sc[b], v3_add(v3(1, 1, 1), v3_scale(v3_sub(d->sc[b], v3(1, 1, 1)), a)));
            float qa[4], r[4];
            quat_slerp(id, d->q[b], a, qa);
            quat_mul(out->q[b], qa, r);
            memcpy(out->q[b], r, sizeof r);
        }
        pose_release(in);
        break;
    }
    case AGN_ADD_MAKE: {
        Pose* ref = pose_acquire(in);
        if (!ref) break;
        input_pose(in, node, 0, dt, weight, out);
        input_pose(in, node, 1, dt, weight, ref);
        for (int b = 0; b < in->nb; b++) { // the delta in the bone's local space: ref^-1 * pose
            out->loc[b] = v3_sub(out->loc[b], ref->loc[b]);
            vec3 rs = ref->sc[b];
            out->sc[b] = v3(fabsf(rs.x) > 1e-9f ? out->sc[b].x / rs.x : 1.0f, fabsf(rs.y) > 1e-9f ? out->sc[b].y / rs.y : 1.0f,
                            fabsf(rs.z) > 1e-9f ? out->sc[b].z / rs.z : 1.0f);
            float inv[4], r[4];
            quat_conjugate(ref->q[b], inv);
            quat_mul(inv, out->q[b], r);
            quat_normalize(r);
            memcpy(out->q[b], r, sizeof r);
        }
        pose_release(in);
        break;
    }
    case AGN_STATE_MACHINE: eval_state_machine(in, node, fresh, dt, weight, out); break;
    case AGN_MIRROR:
        input_pose(in, node, 0, dt, weight, out);
        mirror_pose(in, out);
        break;
    case AGN_SPEED: input_pose(in, node, 0, dt * fmaxf(input_value(in, node, 1), 0.0f), weight, out); break;
    case AGN_TWO_BONE_IK:
        input_pose(in, node, 0, dt, weight, out);
        eval_two_bone_ik(in, node, out, clampf(input_value(in, node, 1), 0.0f, 1.0f));
        break;
    case AGN_LOOK_AT:
        input_pose(in, node, 0, dt, weight, out);
        eval_look_at(in, node, out, clampf(input_value(in, node, 1), 0.0f, 1.0f));
        break;
    case AGN_TRANSFORM_BONE:
        input_pose(in, node, 0, dt, weight, out);
        eval_transform_bone(in, node, out, clampf(input_value(in, node, 1), 0.0f, 1.0f));
        break;
    case AGN_SPRING:
        input_pose(in, node, 0, dt, weight, out);
        eval_spring(in, node, rt, fresh, dt, out, clampf(input_value(in, node, 1), 0.0f, 1.0f));
        break;
    default: pose_rest(out, in->nb); break;
    }
}

static bool graph_has(const AnimGraph* g, int type) {
    for (int i = 0; i < g->node_count; i++)
        if (g->nodes[i].type == type) return true;
    return false;
}

// Parameters for this update: the live values, else the animated ones (keys on the object), else the defaults.
static void refresh_params(AgInstance* in, float frame) {
    const AnimGraph* g = in->g;
    for (int p = 0; p < g->param_count; p++) {
        if (in->live && in->param_live[p]) continue;
        const AgParam* par = &g->params[p];
        float fallback = par->type == AGP_TRIGGER ? 0.0f : par->value;
        float v = anim_prop_value(in->scene, in->object, "", par->name, frame, fallback);
        if (par->type == AGP_TRIGGER) { // fires on a rising key value; stays set until a transition takes it
            if (v > 0.5f && in->param_prev_anim[p] <= 0.5f) in->params[p] = 1.0f;
            in->param_prev_anim[p] = v;
        } else {
            if (par->type == AGP_INT) v = roundf(v);
            if (par->type == AGP_BOOL) v = v > 0.5f ? 1.0f : 0.0f;
            in->params[p] = v;
        }
    }
}

// One step of dt seconds at frame (the frame reads the keyed parameters and the keyed pose).
static void instance_update(AgInstance* in, float frame, float dt) {
    const AnimGraph* g = in->g;
    in->update++;
    in->dt = dt;
    in->time += dt;
    in->pool_used = 0;
    for (int i = 0; i < g->node_count; i++) in->nodes[i].weight = 0.0f;
    for (int i = 0; i < AG_MAX_SM; i++) {
        in->dbg.state[i] = -1;
        in->dbg.from_state[i] = -1;
    }
    refresh_params(in, frame);
    if (graph_has(g, AGN_KEYED)) {
        // The keyed pose: the layers over the rest pose (the bones hold the graph's last output otherwise).
        for (int b = 0; b < in->nb; b++) {
            Bone* bone = &in->arm->bones[b];
            bone->loc = v3(0, 0, 0);
            quat_identity(bone->quat);
            bone->scale = v3(1, 1, 1);
        }
        anim_evaluate_object(in->scene, in->object, frame);
        for (int b = 0; b < in->nb; b++) {
            const Bone* bone = &in->arm->bones[b];
            in->keyed.loc[b] = bone->loc;
            memcpy(in->keyed.q[b], bone->quat, sizeof in->keyed.q[b]);
            in->keyed.sc[b] = bone->scale;
        }
    }
    int outn = animgraph_output_node(g);
    int l = outn >= 0 ? animgraph_input_link(g, outn, 0) : -1;
    if (l < 0) {
        in->has_out = false;
        return;
    }
    in->nodes[outn].weight = 1.0f;
    in->nodes[outn].seen = in->update;
    eval_pose(in, g->links[l].from, dt, 1.0f, &in->out);
    in->has_out = true;
    for (int i = 0; i < g->node_count; i++) in->dbg.node_weight[i] = clampf(in->nodes[i].weight, 0.0f, 1.0f);
    in->dbg.time = in->time;
}

static void apply_output(AgInstance* in) {
    if (!in->has_out) return;
    for (int b = 0; b < in->nb && b < in->arm->bone_count; b++) {
        Bone* bone = &in->arm->bones[b];
        bone->loc = in->out.loc[b];
        memcpy(bone->quat, in->out.q[b], sizeof bone->quat);
        bone->scale = in->out.sc[b];
    }
}

// The instance for an object, set up for its current graph and armature (restarted when they changed).
static AgInstance* ready_instance(Scene* s, int object, bool* restarted) {
    Object* o = &s->objects[object];
    AnimGraph* g = scene_graph(s, o->anim_graph);
    Armature* a = anim_object_armature(s, object);
    if (!g || !a || a->bone_count == 0) return NULL;
    AgInstance* in = get_instance(s, object);
    if (!in) return NULL;
    *restarted = false;
    if (in->graph != o->anim_graph || in->graph_rev != g->revision || in->arm_rev != a->revision || in->nb != a->bone_count ||
        !in->out.loc) {
        if (!instance_setup(in, s, o->anim_graph, a)) {
            instance_restart(in);
            return NULL;
        }
        *restarted = true;
    }
    in->scene = s;
    in->g = g;
    in->arm = a;
    return in;
}

void animgraph_evaluate_scene(Scene* s, float frame) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->anim_graph_on || o->anim_graph < 0) {
            // Graph turned off: drop its pose (back to rest + the object's own keys).
            AgInstance* old = find_instance(s, i);
            if (old) {
                instance_clear(old);
                Armature* a = anim_object_armature(s, i);
                if (a) armature_pose_reset(a, false, KEY_ALL);
                anim_evaluate_object(s, i, frame);
            }
            continue;
        }
        bool restarted;
        AgInstance* in = ready_instance(s, i, &restarted);
        if (!in) continue;
        if (in->live && !restarted) { // live preview: the editor ticks it in real time
            apply_output(in);
            continue;
        }
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        float dtf = frame - in->last_frame;
        if (!in->valid || restarted || dtf < 0.0f || dtf > 120.0f) {
            // Replay from the start of the range (at most the last 2000 frames): the same result as playing.
            float start = (float)s->frame_start;
            if (frame < start) start = frame;
            if (frame - start > 2000.0f) start = frame - 2000.0f;
            if (!restarted) {
                bool live = in->live;
                if (!instance_setup(in, s, o->anim_graph, in->arm)) continue;
                in->live = live;
                in->scene = s;
                in->g = &s->graphs[o->anim_graph];
                in->arm = anim_object_armature(s, i);
            }
            for (float f = start; f <= frame + 1e-3f; f += 1.0f) instance_update(in, f, f == start ? 0.0f : 1.0f / fps);
        } else if (dtf > 0.0f) {
            int steps = (int)ceilf(dtf - 1e-3f);
            for (int k = 1; k <= steps; k++) {
                float f = fminf(in->last_frame + (float)k, frame);
                instance_update(in, f, (f - (in->last_frame + (float)(k - 1))) / fps);
            }
        }
        in->last_frame = frame;
        in->valid = true;
        apply_output(in);
    }
}

void animgraph_live_tick(Scene* s, int object, double dt) {
    if (object < 0 || object >= s->object_count) return;
    bool restarted;
    AgInstance* in = ready_instance(s, object, &restarted);
    if (!in || !in->live) return;
    if (dt > 0.1) dt = 0.1; // a hitch must not explode the springs
    instance_update(in, (float)s->frame_current, (float)dt);
    in->last_frame = (float)s->frame_current;
    apply_output(in);
}

void animgraph_set_live(Scene* s, int object, bool live) {
    if (object < 0 || object >= s->object_count) return;
    AgInstance* in = live ? get_instance(s, object) : find_instance(s, object);
    if (!in) return;
    in->live = live;
    if (!live) {
        memset(in->param_live, 0, sizeof in->param_live);
        in->valid = false; // back to the timeline: replayed from the start
    }
}

bool animgraph_is_live(const Scene* s, int object) {
    const AgInstance* in = find_instance(s, object);
    return in && in->live;
}

float animgraph_param_value(const Scene* s, int object, int param) {
    const AgInstance* in = find_instance(s, object);
    if (in && param >= 0 && param < AG_MAX_PARAMS && in->out.loc) return in->params[param];
    if (object < 0 || object >= s->object_count) return 0.0f;
    const AnimGraph* g = s->graphs && s->objects[object].anim_graph >= 0 && s->objects[object].anim_graph < s->graph_cap
                             ? &s->graphs[s->objects[object].anim_graph]
                             : NULL;
    return g && param >= 0 && param < g->param_count ? g->params[param].value : 0.0f;
}

void animgraph_set_param_value(Scene* s, int object, int param, float value) {
    if (param < 0 || param >= AG_MAX_PARAMS) return;
    AgInstance* in = get_instance(s, object);
    if (!in) return;
    in->params[param] = value;
    in->param_live[param] = true;
}

void animgraph_fire_trigger(Scene* s, int object, int param) { animgraph_set_param_value(s, object, param, 1.0f); }

bool animgraph_debug(const Scene* s, int object, AgDebug* out) {
    const AgInstance* in = find_instance(s, object);
    if (!in || (!in->valid && !in->live)) return false;
    *out = in->dbg;
    return true;
}
