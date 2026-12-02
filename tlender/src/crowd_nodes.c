// Crowd nodes (crowd.h): the node types of the Crowd workspace and the tree read as crowds (crowd_compile).
#include "crowd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animgraph.h"
#include "collection.h"
#include "i18n.h"
#include "scene.h"

// ======================================================================================================================
// Node types
// ======================================================================================================================

static NodeDef g_cdefs[CROWD_NODE_TYPE_COUNT];
static const char* g_desc[CROWD_NODE_TYPE_COUNT];
static bool g_ready;

#define N_ITEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static NodeDef* def_begin(int type, const char* idname, const char* label, int category, float width, const char* desc) {
    NodeDef* d = &g_cdefs[type - CROWD_NODE_FIRST];
    memset(d, 0, sizeof *d);
    d->type = type;
    d->idname = idname;
    d->label = label;
    d->category = category;
    d->width = width;
    g_desc[type - CROWD_NODE_FIRST] = desc;
    return d;
}
// A setting (a field, no socket), read by its name (crowdnode_value).
static SocketDef* setting(NodeDef* d, const char* name, const char* label, int type, float v, float lo, float hi, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
    s->flags = (uint16_t)(flags | SOCKF_NO_LINK);
    s->def[0] = s->def[1] = s->def[2] = v;
    s->def[3] = 1.0f;
    s->min = lo;
    s->max = hi;
    s->panel = (uint8_t)d->npanels;
    return s;
}
static void s_float(NodeDef* d, const char* n, const char* l, float v, float lo, float hi) { setting(d, n, l, SOCK_FLOAT, v, lo, hi, 0); }
static void s_fac(NodeDef* d, const char* n, const char* l, float v) { setting(d, n, l, SOCK_FLOAT, v, 0, 1, SOCKF_FACTOR); }
static void s_int(NodeDef* d, const char* n, const char* l, int v, int lo, int hi) { setting(d, n, l, SOCK_FLOAT, (float)v, (float)lo, (float)hi, SOCKF_INT); }
static void s_bool(NodeDef* d, const char* n, const char* l, bool v) { setting(d, n, l, SOCK_FLOAT, v ? 1.0f : 0.0f, 0, 1, SOCKF_BOOL); }
static void s_angle(NodeDef* d, const char* n, const char* l, float v, float hi) { setting(d, n, l, SOCK_FLOAT, v, 0, hi, SOCKF_ANGLE); }
static SocketDef* s_vec(NodeDef* d, const char* n, const char* l, float x, float y, float z) {
    SocketDef* s = setting(d, n, l, SOCK_VECTOR, 0, -1e6f, 1e6f, 0);
    s->def[0] = x, s->def[1] = y, s->def[2] = z;
    return s;
}
static void s_menu(NodeDef* d, const char* n, const char* l, const char* const* items, int count, int def) {
    SocketDef* s = setting(d, n, l, SOCK_FLOAT, (float)def, 0, 0, SOCKF_MENU);
    s->items = items;
    s->nitems = count;
}
static void flow_in(NodeDef* d, const char* name, const char* label, int kind, bool multi) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->flags = (uint16_t)(SOCKF_HIDE_VALUE | (multi ? SOCKF_MULTI : 0));
    s->kind = (uint8_t)kind;
    s->panel = (uint8_t)d->npanels;
}
static void flow_out(NodeDef* d, const char* name, const char* label, int kind) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->kind = (uint8_t)kind;
}
static void panel(NodeDef* d, const char* label) { d->panels[d->npanels++] = label; }

static const char* const AXES[] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
static const char* const DIST_MODES[] = { N_("Área"), N_("Superfície de malha"), N_("Ao longo de curva") };
static const char* const FACINGS[] = { N_("Aleatória"), N_("Pelo movimento"), N_("Ângulo fixo"), N_("Ao longo da curva") };
static const char* const MOVE_MODES[] = { N_("Direção"), N_("Alvo"), N_("Caminho"), N_("Vagar") };
static const char* const SHAPES[] = { N_("Esfera"), N_("Caixa") };
static const char* const AVOID_METHODS[] = { N_("ORCA (RVO2)"), N_("Forças preditivas") };
static const char* const GOAL_CHOICES[] = { N_("O mais perto"), N_("Sorteado pelo peso") };
static const char* const ARRIVALS[] = { N_("Parar"), N_("Vagar por ali") };
static const char* const REGION_MODES[] = { N_("Custo maior"), N_("Proibida") };
static const char* const MV_MODES[] = { N_("Matiz, saturação e valor"), N_("Tons de pele"), N_("Cores de cabelo"), N_("Paleta") };

static SocketDef* s_color(NodeDef* d, const char* n, const char* l, float r, float g, float b) {
    SocketDef* s = setting(d, n, l, SOCK_COLOR, 0, 0, 1, 0);
    s->def[0] = r, s->def[1] = g, s->def[2] = b, s->def[3] = 1.0f;
    return s;
}

static void build(void) {
    NodeDef* d;
    // --- Agents ---
    d = def_begin(CROWD_NODE_AGENT, "TlCrowdNodeAgent", N_("Tipo de agente"), NODECAT_CROWD_AGENT, 220,
                  N_("Um personagem (armature com malhas e actions) ou objeto da multidão, com a sua parte e variação"));
    flow_in(d, "Anim Graph", N_("Anim graph"), CROWDF_ANIM, false);
    s_float(d, "weight", N_("Peso"), 1.0f, 0.0f, 1000.0f);
    s_float(d, "radius", N_("Raio"), 0.35f, 0.05f, 10.0f);
    s_bool(d, "root_motion", N_("Root motion"), true);
    panel(d, N_("Variação"));
    s_float(d, "scale_min", N_("Escala mín."), 0.92f, 0.01f, 100.0f);
    s_float(d, "scale_max", N_("Escala máx."), 1.08f, 0.01f, 100.0f);
    s_float(d, "speed_mult", N_("Velocidade ×"), 1.0f, 0.05f, 10.0f);
    s_fac(d, "color_var", N_("Variação de cor"), 0.2f);
    s_fac(d, "hue_var", N_("Variação de matiz"), 0.04f);
    s_float(d, "time_offset", N_("Tempo aleatório (s)"), 2.0f, 0.0f, 60.0f);
    panel(d, N_("Orientação"));
    s_menu(d, "forward", N_("Eixo para frente"), AXES, N_ITEMS(AXES), CROWD_AXIS_PX);
    s_menu(d, "up", N_("Eixo para cima"), AXES, N_ITEMS(AXES), CROWD_AXIS_PZ);
    panel(d, N_("Materiais"));
    flow_in(d, "Materials", N_("Variações de material"), CROWDF_MATVAR, true); // 0.11: appended (saved trees by index)
    flow_out(d, "Agent", N_("Agente"), CROWDF_AGENT);

    d = def_begin(CROWD_NODE_ANIMGRAPH, "TlCrowdNodeAnimGraph", N_("Anim graph de multidão"), NODECAT_CROWD_AGENT, 220,
                  N_("O AnimGraph de um tipo de agente: estados parado / andando / correndo, transições e blends pela velocidade"));
    s_bool(d, "fit_speed", N_("Seguir a velocidade"), true);
    s_float(d, "rate_min", N_("Taxa mín."), 0.6f, 0.05f, 10.0f);
    s_float(d, "rate_max", N_("Taxa máx."), 1.6f, 0.05f, 10.0f);
    flow_out(d, "Anim Graph", N_("Anim graph"), CROWDF_ANIM);

    // --- Placement ---
    d = def_begin(CROWD_NODE_DISTRIBUTE, "TlCrowdNodeDistribute", N_("Distribuir"), NODECAT_CROWD_PLACE, 220,
                  N_("Onde os agentes nascem: numa área, na superfície de uma malha ou ao longo de uma curva, com espaçamento mínimo"));
    s_menu(d, "mode", N_("Fonte"), DIST_MODES, N_ITEMS(DIST_MODES), CROWD_DIST_AREA);
    s_int(d, "count", N_("Quantidade"), 120, 0, 200000);
    s_float(d, "spacing", N_("Espaçamento mín."), 1.0f, 0.0f, 100.0f);
    s_int(d, "seed", N_("Semente"), 0, 0, 1000000);
    s_vec(d, "center", N_("Centro"), 0, 0, 0);
    s_vec(d, "size", N_("Tamanho"), 20, 20, 0);
    s_float(d, "width", N_("Largura da faixa"), 3.0f, 0.0f, 1000.0f);
    s_menu(d, "facing", N_("Orientação"), FACINGS, N_ITEMS(FACINGS), CROWD_FACE_MOVE);
    s_angle(d, "angle", N_("Ângulo"), 0.0f, 6.2831853f);
    flow_out(d, "Distribution", N_("Distribuição"), CROWDF_DIST);

    d = def_begin(CROWD_NODE_GROUND, "TlCrowdNodeGround", N_("Chão"), NODECAT_CROWD_PLACE, 200,
                  N_("O terreno: os agentes ficam presos a ele e seguem o relevo"));
    s_fac(d, "align", N_("Alinhar à normal"), 0.0f);
    s_float(d, "offset", N_("Altura"), 0.0f, -100.0f, 100.0f);
    s_float(d, "step", N_("Degrau máx."), 0.6f, 0.0f, 100.0f);
    flow_out(d, "Ground", N_("Chão"), CROWDF_GROUND);

    // --- Behaviors ---
    d = def_begin(CROWD_NODE_MOVE, "TlCrowdNodeMove", N_("Movimento"), NODECAT_CROWD_BEHAVIOR, 220,
                  N_("Para onde andam: uma direção, um alvo, um caminho ou vagando; velocidades de andar e correr"));
    s_menu(d, "mode", N_("Modo"), MOVE_MODES, N_ITEMS(MOVE_MODES), CROWD_MOVE_DIRECTION);
    s_vec(d, "direction", N_("Direção"), 1, 0, 0);
    s_float(d, "speed", N_("Velocidade"), 1.3f, 0.0f, 100.0f);
    s_fac(d, "speed_var", N_("Variação"), 0.15f);
    s_fac(d, "run_share", N_("Correndo"), 0.25f);
    s_float(d, "run_speed", N_("Velocidade correndo"), 3.4f, 0.0f, 100.0f);
    panel(d, N_("Direção"));
    s_float(d, "accel", N_("Aceleração"), 2.5f, 0.01f, 100.0f);
    s_angle(d, "turn", N_("Giro por segundo"), 3.1415927f, 31.415927f);
    s_float(d, "arrive", N_("Raio de chegada"), 2.0f, 0.0f, 1000.0f);
    s_fac(d, "wander", N_("Vaguear"), 0.15f);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    d = def_begin(CROWD_NODE_AVOID, "TlCrowdNodeAvoid", N_("Desviar dos outros"), NODECAT_CROWD_BEHAVIOR, 210,
                  N_("Os agentes antecipam as colisões entre si e desviam, mantendo uma distância"));
    s_float(d, "neighbor_dist", N_("Distância dos vizinhos"), 5.0f, 0.1f, 100.0f);
    s_float(d, "horizon", N_("Antecipação (s)"), 2.5f, 0.05f, 30.0f);
    s_float(d, "strength", N_("Força"), 1.0f, 0.0f, 10.0f);
    s_float(d, "separation", N_("Separação"), 1.0f, 0.0f, 10.0f);
    s_int(d, "max_neighbors", N_("Vizinhos máx."), 10, 1, 64);
    s_menu(d, "method", N_("Método"), AVOID_METHODS, N_ITEMS(AVOID_METHODS), CROWD_AVOID_ORCA);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    d = def_begin(CROWD_NODE_REPELLER, "TlCrowdNodeRepeller", N_("Repelente"), NODECAT_CROWD_BEHAVIOR, 210,
                  N_("Um objeto onde nenhum agente nasce e de onde todos desviam ao andar ou correr"));
    s_menu(d, "shape", N_("Forma"), SHAPES, N_ITEMS(SHAPES), CROWD_SHAPE_SPHERE);
    s_float(d, "radius", N_("Raio"), 0.0f, 0.0f, 1000.0f);
    s_float(d, "margin", N_("Margem"), 1.5f, 0.0f, 100.0f);
    s_float(d, "strength", N_("Força"), 3.0f, 0.0f, 100.0f);
    s_bool(d, "no_spawn", N_("Não nascer dentro"), true);
    s_bool(d, "steer", N_("Desviar"), true);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    d = def_begin(CROWD_NODE_OBSTACLES, "TlCrowdNodeObstacles", N_("Paredes e obstáculos"), NODECAT_CROWD_BEHAVIOR, 220,
                  N_("Raios na cena à frente de cada agente: desvia das paredes e não as atravessa"));
    s_float(d, "look_ahead", N_("Antecipação"), 2.0f, 0.1f, 100.0f);
    s_float(d, "margin", N_("Distância da parede"), 0.4f, 0.0f, 10.0f);
    s_float(d, "strength", N_("Força"), 2.0f, 0.0f, 100.0f);
    s_float(d, "height", N_("Altura dos raios"), 0.8f, 0.0f, 10.0f);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    // --- The crowd ---
    d = def_begin(CROWD_NODE_SIM, "TlCrowdNodeSimulation", N_("Simulação de multidão"), NODECAT_CROWD_SOLVER, 240,
                  N_("Uma multidão: os tipos de agente, onde nascem, o chão e os comportamentos; play, cache e bake"));
    flow_in(d, "Agents", N_("Agentes"), CROWDF_AGENT, true);
    flow_in(d, "Distribution", N_("Distribuição"), CROWDF_DIST, false);
    flow_in(d, "Ground", N_("Chão"), CROWDF_GROUND, false);
    flow_in(d, "Behaviors", N_("Comportamentos"), CROWDF_BEHAVIOR, true);
    s_int(d, "start", N_("Início"), 1, -100000, 1000000);
    s_int(d, "end", N_("Fim"), 250, -100000, 1000000);
    s_int(d, "substeps", N_("Subpassos"), 1, 1, 8);
    s_int(d, "seed", N_("Semente"), 0, 0, 1000000);
    s_bool(d, "show_viewport", N_("Na viewport"), true);
    s_bool(d, "show_render", N_("No render"), true);
    s_fac(d, "display", N_("Agentes na viewport"), 1.0f);
    // 0.11 (appended): the levels of detail of the viewport and the disk cache
    panel(d, N_("Níveis de detalhe"));
    s_float(d, "lod1", N_("LOD 1 a partir de"), 25.0f, 0.0f, 100000.0f);
    s_float(d, "lod2", N_("LOD 2 a partir de"), 60.0f, 0.0f, 100000.0f);
    s_bool(d, "impostors", N_("Impostores"), true);
    s_float(d, "impostor_dist", N_("Impostores a partir de"), 120.0f, 0.0f, 100000.0f);
    panel(d, N_("Cache em disco"));
    s_bool(d, "disk", N_("Bake em disco"), false);

    // --- Navigation ---
    d = def_begin(CROWD_NODE_NAVMESH, "TlCrowdNodeNavmesh", N_("Navmesh"), NODECAT_CROWD_BEHAVIOR, 230,
                  N_("O chão andável como uma grade: os agentes chegam aos alvos contornando paredes e relevo por campos de fluxo"));
    s_float(d, "cell", N_("Célula"), 0.5f, 0.05f, 50.0f);
    s_float(d, "agent_radius", N_("Raio do agente"), 0.35f, 0.0f, 10.0f);
    s_angle(d, "slope", N_("Inclinação máx."), 0.7853982f, 1.5707963f);
    s_float(d, "step", N_("Degrau máx."), 0.45f, 0.0f, 100.0f);
    s_float(d, "height", N_("Altura livre"), 1.8f, 0.1f, 100.0f);
    s_menu(d, "choice", N_("Alvo de cada agente"), GOAL_CHOICES, N_ITEMS(GOAL_CHOICES), CROWD_GOAL_NEAREST);
    panel(d, N_("Avançado"));
    s_float(d, "wall_cost", N_("Custo perto das paredes"), 1.5f, 0.0f, 100.0f);
    s_float(d, "wall_dist", N_("Distância das paredes"), 1.0f, 0.01f, 100.0f);
    s_float(d, "padding", N_("Margem da área"), 4.0f, 0.0f, 1000.0f);
    s_bool(d, "repellers", N_("Repelentes bloqueiam"), true);
    panel(d, N_("Exibir"));
    s_bool(d, "show", N_("Mostrar na viewport"), false);
    s_bool(d, "show_flow", N_("Mostrar o fluxo"), true);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    d = def_begin(CROWD_NODE_NAVGOAL, "TlCrowdNodeNavGoal", N_("Alvo de navegação"), NODECAT_CROWD_BEHAVIOR, 210,
                  N_("Um ponto ou região (a malha vista de cima) aonde os agentes vão pela navmesh"));
    s_float(d, "weight", N_("Peso"), 1.0f, 0.0f, 1000.0f);
    s_float(d, "radius", N_("Raio"), 2.0f, 0.0f, 1000.0f);
    s_menu(d, "arrive", N_("Ao chegar"), ARRIVALS, N_ITEMS(ARRIVALS), CROWD_ARRIVE_STOP);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    d = def_begin(CROWD_NODE_NAVREGION, "TlCrowdNodeNavRegion", N_("Região de navegação"), NODECAT_CROWD_BEHAVIOR, 210,
                  N_("Uma área (a malha vista de cima) que custa mais atravessar, ou onde nenhum agente entra"));
    s_menu(d, "mode", N_("Modo"), REGION_MODES, N_ITEMS(REGION_MODES), CROWD_REGION_COST);
    s_float(d, "cost", N_("Custo"), 4.0f, 0.05f, 1000.0f);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    // --- Animation on the ground ---
    d = def_begin(CROWD_NODE_FOOTIK, "TlCrowdNodeFootIK", N_("IK dos pés"), NODECAT_CROWD_BEHAVIOR, 210,
                  N_("Os pés plantados no chão inclinado e nos degraus, com o quadril abaixado até o pé mais baixo"));
    s_fac(d, "weight", N_("Peso"), 1.0f);
    s_float(d, "pelvis", N_("Quadril máx."), 0.35f, 0.0f, 10.0f);
    s_fac(d, "align", N_("Alinhar o pé ao chão"), 0.8f);
    s_float(d, "lift", N_("Subida máx. do pé"), 0.5f, 0.0f, 10.0f);
    s_float(d, "distance", N_("Distância na viewport"), 80.0f, 0.0f, 100000.0f);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    // --- Danger (S28a) ---
    d = def_begin(CROWD_NODE_FLEE, "TlCrowdNodeFlee", N_("Fugir do perigo"), NODECAT_CROWD_BEHAVIOR, 220,
                  N_("Os agentes fogem do fogo e da água das simulações da cena: leem a temperatura da fumaça e o nível do líquido, contornam o perigo pela navmesh e correm para longe quando ele chega perto"));
    s_bool(d, "fire", N_("Fogo e fumaça quente"), true);
    s_float(d, "temperature", N_("Temperatura perigosa"), 0.25f, 0.001f, 100.0f);
    s_bool(d, "water", N_("Água"), true);
    s_float(d, "depth", N_("Profundidade perigosa"), 0.25f, 0.01f, 100.0f);
    s_float(d, "distance", N_("Distância de reação"), 4.0f, 0.1f, 1000.0f);
    s_fac(d, "sense", N_("Sensibilidade"), 0.7f);
    s_float(d, "speed", N_("Velocidade de fuga"), 3.5f, 0.0f, 50.0f);
    s_float(d, "calm", N_("Tempo para acalmar"), 2.0f, 0.0f, 600.0f);
    s_float(d, "cost", N_("Custo na navmesh"), 8.0f, 0.0f, 1000.0f);
    flow_out(d, "Behavior", N_("Comportamento"), CROWDF_BEHAVIOR);

    // --- Look ---
    d = def_begin(CROWD_NODE_MATVAR, "TlCrowdNodeMatVar", N_("Variação de material"), NODECAT_CROWD_AGENT, 230,
                  N_("As cores de um material variando por agente (pele, roupa, cabelo), com semente, em todos os renderizadores"));
    s_menu(d, "mode", N_("Modo"), MV_MODES, N_ITEMS(MV_MODES), CROWD_MV_HSV);
    s_fac(d, "hue", N_("Variação de matiz"), 0.08f);
    s_fac(d, "saturation", N_("Variação de saturação"), 0.2f);
    s_fac(d, "value", N_("Variação de valor"), 0.25f);
    s_fac(d, "mix", N_("Mistura"), 1.0f);
    s_int(d, "seed", N_("Semente"), 0, 0, 1000000);
    panel(d, N_("Paleta"));
    s_int(d, "count", N_("Cores"), 4, 1, 4);
    s_color(d, "color1", N_("Cor 1"), 0.6f, 0.05f, 0.05f);
    s_color(d, "color2", N_("Cor 2"), 0.05f, 0.15f, 0.5f);
    s_color(d, "color3", N_("Cor 3"), 0.08f, 0.3f, 0.08f);
    s_color(d, "color4", N_("Cor 4"), 0.7f, 0.6f, 0.4f);
    flow_out(d, "Variation", N_("Variação"), CROWDF_MATVAR);
}

static void ensure(void) {
    if (g_ready) return;
    build();
    g_ready = true;
}

const NodeDef* crowdnode_def(int type) {
    ensure();
    if (type < CROWD_NODE_FIRST || type >= CROWD_NODE_END) return NULL;
    const NodeDef* d = &g_cdefs[type - CROWD_NODE_FIRST];
    return d->idname ? d : NULL;
}

const NodeDef* crowdnode_def_by_idname(const char* idname) {
    ensure();
    for (int i = 0; idname && i < CROWD_NODE_TYPE_COUNT; i++)
        if (g_cdefs[i].idname && strcmp(g_cdefs[i].idname, idname) == 0) return &g_cdefs[i];
    return NULL;
}

int crowdnode_add_list(const NodeDef** out, int cap) {
    ensure();
    static const int order[] = { CROWD_NODE_AGENT, CROWD_NODE_ANIMGRAPH, CROWD_NODE_MATVAR, CROWD_NODE_DISTRIBUTE, CROWD_NODE_GROUND,
                                 CROWD_NODE_MOVE, CROWD_NODE_AVOID, CROWD_NODE_REPELLER, CROWD_NODE_OBSTACLES, CROWD_NODE_NAVMESH,
                                 CROWD_NODE_NAVGOAL, CROWD_NODE_NAVREGION, CROWD_NODE_FLEE, CROWD_NODE_FOOTIK, CROWD_NODE_SIM };
    int n = 0;
    for (int i = 0; i < N_ITEMS(order) && n < cap; i++) out[n++] = &g_cdefs[order[i] - CROWD_NODE_FIRST];
    return n;
}

void crowdnode_init_defaults(Node* n) {
    const NodeDef* d = crowdnode_def(n->type);
    if (!d) return;
    for (int i = 0; i < d->nin; i++) memcpy(n->in[i], d->in[i].def, sizeof n->in[i]);
    n->image[0] = 0;
}

bool crowdnode_input_available(const Node* n, int sock) {
    const NodeDef* d = crowdnode_def(n->type);
    if (!d || sock < 0 || sock >= d->nin) return false;
    const char* name = d->in[sock].name;
    if (n->type == CROWD_NODE_DISTRIBUTE) {
        int mode = (int)n->in[crowdnode_input(n->type, "mode")][0];
        if (!strcmp(name, "center") || !strcmp(name, "size")) return mode == CROWD_DIST_AREA;
        if (!strcmp(name, "width")) return mode == CROWD_DIST_CURVE;
        if (!strcmp(name, "angle")) return (int)n->in[crowdnode_input(n->type, "facing")][0] == CROWD_FACE_AXIS;
    }
    if (n->type == CROWD_NODE_MOVE) {
        int mode = (int)n->in[crowdnode_input(n->type, "mode")][0];
        if (!strcmp(name, "direction")) return mode == CROWD_MOVE_DIRECTION;
        if (!strcmp(name, "arrive")) return mode == CROWD_MOVE_TARGET || mode == CROWD_MOVE_PATH;
    }
    if (n->type == CROWD_NODE_AVOID && strcmp(name, "method") != 0 && strcmp(name, "neighbor_dist") != 0 &&
        strcmp(name, "max_neighbors") != 0 && strcmp(name, "horizon") != 0) // ORCA: no force settings
        return (int)n->in[crowdnode_input(n->type, "method")][0] == CROWD_AVOID_FORCES || !strcmp(name, "separation");
    if (n->type == CROWD_NODE_SIM && !strcmp(name, "impostor_dist")) return n->in[crowdnode_input(n->type, "impostors")][0] > 0.5f;
    if (n->type == CROWD_NODE_NAVMESH && !strcmp(name, "show_flow")) return n->in[crowdnode_input(n->type, "show")][0] > 0.5f;
    if (n->type == CROWD_NODE_NAVREGION && !strcmp(name, "cost")) return (int)n->in[crowdnode_input(n->type, "mode")][0] == CROWD_REGION_COST;
    if (n->type == CROWD_NODE_MATVAR) {
        int mode = (int)n->in[crowdnode_input(n->type, "mode")][0];
        int count = (int)n->in[crowdnode_input(n->type, "count")][0];
        if (!strcmp(name, "mix")) return mode != CROWD_MV_HSV;
        if (!strcmp(name, "count")) return mode == CROWD_MV_PALETTE;
        if (!strncmp(name, "color", 5)) return mode == CROWD_MV_PALETTE && name[5] - '0' <= count;
    }
    return true;
}

bool crowdnode_type_supported(int type) { return type >= CROWD_NODE_FIRST && type < CROWD_NODE_END; }

const char* crowdnode_description(int type) {
    ensure();
    return crowdnode_type_supported(type) ? g_desc[type - CROWD_NODE_FIRST] : NULL;
}

int crowdnode_name_kind(int type) {
    switch (type) {
    case CROWD_NODE_AGENT:
    case CROWD_NODE_DISTRIBUTE:
    case CROWD_NODE_GROUND:
    case CROWD_NODE_MOVE:
    case CROWD_NODE_REPELLER:
    case CROWD_NODE_NAVGOAL:
    case CROWD_NODE_NAVREGION: return CROWDN_OBJECT;
    case CROWD_NODE_ANIMGRAPH: return CROWDN_GRAPH;
    case CROWD_NODE_OBSTACLES: return CROWDN_COLLECTION;
    case CROWD_NODE_MATVAR: return CROWDN_MATERIAL;
    case CROWD_NODE_SIM: return CROWDN_PATH;
    default: return CROWDN_NONE;
    }
}

uint32_t crowdnode_flow_color(int kind) {
#define C32(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xFF000000u)
    switch (kind) {
    case CROWDF_AGENT: return C32(90, 170, 240);
    case CROWDF_ANIM: return C32(80, 220, 200); // the AnimGraph's pose color
    case CROWDF_DIST: return C32(230, 190, 90);
    case CROWDF_GROUND: return C32(170, 140, 100);
    case CROWDF_BEHAVIOR: return C32(130, 210, 100);
    case CROWDF_MATVAR: return C32(230, 120, 170);
    default: return C32(99, 199, 99);
    }
#undef C32
}

int crowdnode_input(int type, const char* name) {
    const NodeDef* d = crowdnode_def(type);
    for (int i = 0; d && name && i < d->nin; i++)
        if (d->in[i].name && strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

float crowdnode_value(const Node* n, const char* name, float def) {
    int i = crowdnode_input(n->type, name);
    return i >= 0 ? n->in[i][0] : def;
}

bool crowdnode_set_value(Node* n, const char* name, float v) {
    int i = crowdnode_input(n->type, name);
    if (i < 0) return false;
    n->in[i][0] = v;
    return true;
}

static vec3 node_vec(const Node* n, const char* name, vec3 def) {
    int i = crowdnode_input(n->type, name);
    return i >= 0 ? v3(n->in[i][0], n->in[i][1], n->in[i][2]) : def;
}

NodeTree* crowdtree_ensure(Scene* s) {
    if (s->crowd_tree) return s->crowd_tree;
    s->crowd_tree = malloc(sizeof *s->crowd_tree);
    if (s->crowd_tree) nodetree_init(s->crowd_tree);
    return s->crowd_tree;
}

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t crowdtree_hash(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
    if (!t) return h;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        h = fnv(h, &n->type, sizeof n->type);
        if (d) h = fnv(h, n->in, sizeof(float) * 4 * (size_t)d->nin);
        h = fnv(h, n->image, strlen(n->image));
    }
    for (int i = 0; i < t->link_count; i++) h = fnv(h, &t->links[i], sizeof t->links[i]);
    return h;
}

void crowdtree_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    NodeTree* t = s->crowd_tree;
    if (!t || !old_name || !new_name || strcmp(old_name, new_name) == 0) return;
    for (int i = 0; i < t->node_count; i++)
        if (crowdnode_name_kind(t->nodes[i].type) == CROWDN_OBJECT && strcmp(t->nodes[i].image, old_name) == 0)
            snprintf(t->nodes[i].image, sizeof t->nodes[i].image, "%s", new_name);
}

// ======================================================================================================================
// The tree read as crowds
// ======================================================================================================================

int crowd_sim_nodes(const NodeTree* t, int* out, int cap) {
    int n = 0;
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == CROWD_NODE_SIM) {
            if (n < cap) out[n] = i;
            n++;
        }
    return n < cap ? n : cap;
}

static int find_object(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int find_graph(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->graph_cap; i++)
        if (s->graphs[i].used && strcmp(s->graphs[i].name, name) == 0) return i;
    return -1;
}

// The node linked into input `sock` of node `to` (the first link), -1.
static int linked_from(const NodeTree* t, int to, int sock) {
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].to == to && t->links[i].to_sock == sock) return t->links[i].from;
    return -1;
}

static void warn(CrowdDesc* d, const char* msg) {
    if (!d->warning[0]) snprintf(d->warning, sizeof d->warning, "%s", msg);
}

static void read_type(const Scene* s, const NodeTree* t, int node, CrowdTypeDesc* ty) {
    const Node* n = &t->nodes[node];
    memset(ty, 0, sizeof *ty);
    ty->node = node;
    ty->object = find_object(s, n->image);
    ty->weight = fmaxf(crowdnode_value(n, "weight", 1.0f), 0.0f);
    ty->scale_min = fmaxf(crowdnode_value(n, "scale_min", 1.0f), 0.001f);
    ty->scale_max = fmaxf(crowdnode_value(n, "scale_max", 1.0f), ty->scale_min);
    ty->speed_mult = fmaxf(crowdnode_value(n, "speed_mult", 1.0f), 0.01f);
    ty->color_var = clampf(crowdnode_value(n, "color_var", 0.0f), 0.0f, 1.0f);
    ty->hue_var = clampf(crowdnode_value(n, "hue_var", 0.0f), 0.0f, 1.0f);
    ty->time_offset = fmaxf(crowdnode_value(n, "time_offset", 0.0f), 0.0f);
    ty->forward = (int)crowdnode_value(n, "forward", CROWD_AXIS_PX);
    ty->up = (int)crowdnode_value(n, "up", CROWD_AXIS_PZ);
    if (ty->forward / 2 == ty->up / 2) ty->up = ty->forward / 2 == 2 ? CROWD_AXIS_PY : CROWD_AXIS_PZ; // never the same axis
    ty->radius = fmaxf(crowdnode_value(n, "radius", 0.35f), 0.01f);
    ty->root_motion = crowdnode_value(n, "root_motion", 1.0f) > 0.5f;
    ty->graph = -1;
    ty->rate_min = 0.6f;
    ty->rate_max = 1.6f;
    ty->fit_speed = true;
    int ag = linked_from(t, node, crowdnode_input(CROWD_NODE_AGENT, "Anim Graph"));
    if (ag >= 0 && t->nodes[ag].type == CROWD_NODE_ANIMGRAPH) {
        const Node* g = &t->nodes[ag];
        ty->graph = find_graph(s, g->image);
        ty->fit_speed = crowdnode_value(g, "fit_speed", 1.0f) > 0.5f;
        ty->rate_min = fmaxf(crowdnode_value(g, "rate_min", 0.6f), 0.01f);
        ty->rate_max = fmaxf(crowdnode_value(g, "rate_max", 1.6f), ty->rate_min);
    }
    // its material variations (one per material; a node without a material: every other slot)
    int s_mats = crowdnode_input(CROWD_NODE_AGENT, "Materials");
    for (int i = 0; i < t->link_count && ty->mv_count < CROWD_MAX_MATVARS; i++) {
        const NodeLink* l = &t->links[i];
        if (l->to != node || l->to_sock != s_mats || l->from < 0 || l->from >= t->node_count) continue;
        const Node* m = &t->nodes[l->from];
        if (m->type != CROWD_NODE_MATVAR) continue;
        CrowdMatVarDesc* v = &ty->mv[ty->mv_count++];
        v->material = -1;
        for (int k = 0; m->image[0] && k < s->material_count; k++)
            if (strcmp(s->materials[k].name, m->image) == 0) v->material = k;
        v->mode = (int)crowdnode_value(m, "mode", CROWD_MV_HSV);
        v->hue = clampf(crowdnode_value(m, "hue", 0.0f), 0.0f, 1.0f) * 0.5f; // up to half the circle each way
        v->sat = clampf(crowdnode_value(m, "saturation", 0.0f), 0.0f, 1.0f);
        v->val = clampf(crowdnode_value(m, "value", 0.0f), 0.0f, 1.0f);
        v->mix = clampf(crowdnode_value(m, "mix", 1.0f), 0.0f, 1.0f);
        v->seed = (uint32_t)crowdnode_value(m, "seed", 0) * 2654435761u + (uint32_t)l->from * 40503u;
        v->ncolors = (int)crowdnode_value(m, "count", 4);
        if (v->ncolors < 1) v->ncolors = 1;
        if (v->ncolors > 4) v->ncolors = 4;
        for (int k = 0; k < 4; k++) {
            char nm[8] = "color1";
            nm[5] = (char)('1' + k);
            int si = crowdnode_input(CROWD_NODE_MATVAR, nm);
            for (int c = 0; c < 3; c++) v->colors[k][c] = si >= 0 ? fmaxf(m->in[si][c], 0.0f) : 0.5f;
        }
    }
}

bool crowd_compile(const Scene* s, const NodeTree* t, int sim_node, CrowdDesc* d) {
    memset(d, 0, sizeof *d);
    if (!t || sim_node < 0 || sim_node >= t->node_count || t->nodes[sim_node].type != CROWD_NODE_SIM) return false;
    const Node* sn = &t->nodes[sim_node];
    d->sim_node = sim_node;
    d->start = (int)lroundf(crowdnode_value(sn, "start", 1));
    d->end = (int)lroundf(crowdnode_value(sn, "end", 250));
    if (d->end < d->start) d->end = d->start;
    d->substeps = (int)crowdnode_value(sn, "substeps", 1);
    if (d->substeps < 1) d->substeps = 1;
    if (d->substeps > 8) d->substeps = 8;
    d->seed = (uint32_t)crowdnode_value(sn, "seed", 0);
    d->show_viewport = crowdnode_value(sn, "show_viewport", 1) > 0.5f;
    d->show_render = crowdnode_value(sn, "show_render", 1) > 0.5f;
    d->display = clampf(crowdnode_value(sn, "display", 1), 0.0f, 1.0f);
    d->lod1 = fmaxf(crowdnode_value(sn, "lod1", 25.0f), 0.0f);
    d->lod2 = fmaxf(crowdnode_value(sn, "lod2", 60.0f), d->lod1);
    d->imp_dist = crowdnode_value(sn, "impostors", 1.0f) > 0.5f ? fmaxf(crowdnode_value(sn, "impostor_dist", 120.0f), 0.0f) : 0.0f;
    d->disk = crowdnode_value(sn, "disk", 0.0f) > 0.5f;
    snprintf(d->cache_dir, sizeof d->cache_dir, "%s", sn->image);
    d->ik_dist = 80.0f;
    // the navmesh's defaults (a Navmesh node sets them)
    d->nav_cell = 0.5f, d->nav_radius = 0.35f, d->nav_slope = 0.785f, d->nav_step = 0.45f, d->nav_height = 1.8f;
    d->nav_wall_cost = 1.5f, d->nav_wall_dist = 1.0f, d->nav_pad = 4.0f, d->nav_repellers = true;
    d->ground = -1;
    d->dist_object = -1;
    d->move_object = -1;
    d->count = 0;
    d->spacing = 1.0f;
    d->size = v3(20, 20, 0);
    d->facing = CROWD_FACE_MOVE;
    d->step_height = 0.6f;
    // the defaults of a crowd without behaviors: standing (speed 0)
    d->speed = 0.0f;
    d->accel = 2.5f;
    d->turn = TL_PI;
    d->direction = v3(1, 0, 0);
    int s_agents = crowdnode_input(CROWD_NODE_SIM, "Agents"), s_dist = crowdnode_input(CROWD_NODE_SIM, "Distribution");
    int s_ground = crowdnode_input(CROWD_NODE_SIM, "Ground"), s_beh = crowdnode_input(CROWD_NODE_SIM, "Behaviors");
    for (int i = 0; i < t->link_count; i++) {
        const NodeLink* l = &t->links[i];
        if (l->to != sim_node || l->from < 0 || l->from >= t->node_count) continue;
        const Node* n = &t->nodes[l->from];
        if (l->to_sock == s_agents && n->type == CROWD_NODE_AGENT && d->type_count < CROWD_MAX_TYPES) {
            CrowdTypeDesc* ty = &d->types[d->type_count++];
            read_type(s, t, l->from, ty);
            if (ty->object < 0) warn(d, N_("Um tipo de agente não tem objeto."));
        } else if (l->to_sock == s_dist && n->type == CROWD_NODE_DISTRIBUTE) {
            d->dist_mode = (int)crowdnode_value(n, "mode", 0);
            d->count = (int)crowdnode_value(n, "count", 0);
            d->spacing = fmaxf(crowdnode_value(n, "spacing", 1.0f), 0.0f);
            d->seed ^= (uint32_t)crowdnode_value(n, "seed", 0) * 2654435761u;
            d->center = node_vec(n, "center", v3(0, 0, 0));
            d->size = node_vec(n, "size", v3(20, 20, 0));
            d->width = fmaxf(crowdnode_value(n, "width", 3.0f), 0.0f);
            d->facing = (int)crowdnode_value(n, "facing", CROWD_FACE_MOVE);
            d->facing_angle = crowdnode_value(n, "angle", 0.0f);
            d->dist_object = find_object(s, n->image);
            if (d->dist_mode != CROWD_DIST_AREA && d->dist_object < 0) warn(d, N_("A distribuição precisa de um objeto."));
        } else if (l->to_sock == s_ground && n->type == CROWD_NODE_GROUND) {
            d->ground = find_object(s, n->image);
            d->ground_align = clampf(crowdnode_value(n, "align", 0.0f), 0.0f, 1.0f);
            d->ground_offset = crowdnode_value(n, "offset", 0.0f);
            d->step_height = fmaxf(crowdnode_value(n, "step", 0.6f), 0.0f);
            if (d->ground < 0) warn(d, N_("O chão não tem objeto."));
        } else if (l->to_sock == s_beh) {
            if (n->type == CROWD_NODE_MOVE) {
                d->has_move = true;
                d->move_mode = (int)crowdnode_value(n, "mode", 0);
                d->move_object = find_object(s, n->image);
                d->direction = node_vec(n, "direction", v3(1, 0, 0));
                d->speed = fmaxf(crowdnode_value(n, "speed", 1.3f), 0.0f);
                d->speed_var = clampf(crowdnode_value(n, "speed_var", 0.0f), 0.0f, 1.0f);
                d->run_share = clampf(crowdnode_value(n, "run_share", 0.0f), 0.0f, 1.0f);
                d->run_speed = fmaxf(crowdnode_value(n, "run_speed", 3.4f), 0.0f);
                d->accel = fmaxf(crowdnode_value(n, "accel", 2.5f), 0.01f);
                d->turn = fmaxf(crowdnode_value(n, "turn", TL_PI), 0.01f);
                d->arrive = fmaxf(crowdnode_value(n, "arrive", 2.0f), 0.0f);
                d->wander = clampf(crowdnode_value(n, "wander", 0.0f), 0.0f, 1.0f);
                if ((d->move_mode == CROWD_MOVE_TARGET || d->move_mode == CROWD_MOVE_PATH) && d->move_object < 0)
                    warn(d, N_("O movimento precisa de um alvo ou caminho."));
            } else if (n->type == CROWD_NODE_AVOID) {
                d->has_avoid = true;
                d->neighbor_dist = fmaxf(crowdnode_value(n, "neighbor_dist", 5.0f), 0.1f);
                d->horizon = fmaxf(crowdnode_value(n, "horizon", 2.5f), 0.05f);
                d->avoid_strength = fmaxf(crowdnode_value(n, "strength", 1.0f), 0.0f);
                d->separation = fmaxf(crowdnode_value(n, "separation", 1.0f), 0.0f);
                d->max_neighbors = (int)crowdnode_value(n, "max_neighbors", 10);
                if (d->max_neighbors < 1) d->max_neighbors = 1;
                d->avoid_method = (int)crowdnode_value(n, "method", CROWD_AVOID_ORCA);
            } else if (n->type == CROWD_NODE_NAVMESH) {
                d->has_nav = true;
                d->nav_cell = fmaxf(crowdnode_value(n, "cell", 0.5f), 0.05f);
                d->nav_radius = fmaxf(crowdnode_value(n, "agent_radius", 0.35f), 0.0f);
                d->nav_slope = clampf(crowdnode_value(n, "slope", 0.785f), 0.0f, 1.5707f);
                d->nav_step = fmaxf(crowdnode_value(n, "step", 0.45f), 0.0f);
                d->nav_height = fmaxf(crowdnode_value(n, "height", 1.8f), 0.1f);
                d->goal_choice = (int)crowdnode_value(n, "choice", CROWD_GOAL_NEAREST);
                d->nav_wall_cost = fmaxf(crowdnode_value(n, "wall_cost", 1.5f), 0.0f);
                d->nav_wall_dist = fmaxf(crowdnode_value(n, "wall_dist", 1.0f), 0.01f);
                d->nav_pad = fmaxf(crowdnode_value(n, "padding", 4.0f), 0.0f);
                d->nav_repellers = crowdnode_value(n, "repellers", 1.0f) > 0.5f;
                d->nav_show = crowdnode_value(n, "show", 0.0f) > 0.5f;
                d->nav_flow = crowdnode_value(n, "show_flow", 1.0f) > 0.5f;
            } else if (n->type == CROWD_NODE_NAVGOAL && d->goal_count < CROWD_MAX_GOALS) {
                CrowdGoalDesc* g = &d->goals[d->goal_count];
                g->object = find_object(s, n->image);
                if (g->object < 0) {
                    warn(d, N_("Um alvo de navegação não tem objeto."));
                    continue;
                }
                g->weight = fmaxf(crowdnode_value(n, "weight", 1.0f), 0.0f);
                g->radius = fmaxf(crowdnode_value(n, "radius", 2.0f), 0.0f);
                g->arrive = (int)crowdnode_value(n, "arrive", CROWD_ARRIVE_STOP);
                d->goal_count++;
            } else if (n->type == CROWD_NODE_NAVREGION && d->region_count < CROWD_MAX_REGIONS) {
                CrowdRegionDesc* r = &d->regions[d->region_count];
                r->object = find_object(s, n->image);
                if (r->object < 0) {
                    warn(d, N_("Uma região de navegação não tem objeto."));
                    continue;
                }
                r->mode = (int)crowdnode_value(n, "mode", CROWD_REGION_COST);
                r->cost = fmaxf(crowdnode_value(n, "cost", 4.0f), 0.05f);
                d->region_count++;
            } else if (n->type == CROWD_NODE_FLEE) {
                d->has_flee = true;
                d->flee_fire = crowdnode_value(n, "fire", 1.0f) > 0.5f;
                d->flee_water = crowdnode_value(n, "water", 1.0f) > 0.5f;
                d->flee_temperature = fmaxf(crowdnode_value(n, "temperature", 0.25f), 0.001f);
                d->flee_depth = fmaxf(crowdnode_value(n, "depth", 0.25f), 0.01f);
                d->flee_distance = fmaxf(crowdnode_value(n, "distance", 4.0f), 0.1f);
                // the sensitivity is how early they react: the danger (1 at the fire, 0 at the distance) that starts it
                d->flee_sense = 1.0f - clampf(crowdnode_value(n, "sense", 0.7f), 0.0f, 0.98f);
                d->flee_speed = fmaxf(crowdnode_value(n, "speed", 3.5f), 0.0f);
                d->flee_calm = fmaxf(crowdnode_value(n, "calm", 2.0f), 0.0f);
                d->flee_cost = fmaxf(crowdnode_value(n, "cost", 8.0f), 0.0f);
            } else if (n->type == CROWD_NODE_FOOTIK) {
                d->has_ik = true;
                d->ik_weight = clampf(crowdnode_value(n, "weight", 1.0f), 0.0f, 1.0f);
                d->ik_pelvis = fmaxf(crowdnode_value(n, "pelvis", 0.35f), 0.0f);
                d->ik_align = clampf(crowdnode_value(n, "align", 0.8f), 0.0f, 1.0f);
                d->ik_lift = fmaxf(crowdnode_value(n, "lift", 0.5f), 0.0f);
                d->ik_dist = fmaxf(crowdnode_value(n, "distance", 80.0f), 0.0f);
            } else if (n->type == CROWD_NODE_REPELLER && d->repel_count < CROWD_MAX_REPELLERS) {
                CrowdRepelDesc* r = &d->repel[d->repel_count];
                r->object = find_object(s, n->image);
                if (r->object < 0) {
                    warn(d, N_("Um repelente não tem objeto."));
                    continue;
                }
                r->shape = (int)crowdnode_value(n, "shape", 0);
                r->radius = fmaxf(crowdnode_value(n, "radius", 0.0f), 0.0f);
                r->margin = fmaxf(crowdnode_value(n, "margin", 1.5f), 0.0f);
                r->strength = fmaxf(crowdnode_value(n, "strength", 3.0f), 0.0f);
                r->no_spawn = crowdnode_value(n, "no_spawn", 1) > 0.5f;
                r->steer = crowdnode_value(n, "steer", 1) > 0.5f;
                d->repel_count++;
            } else if (n->type == CROWD_NODE_OBSTACLES) {
                d->has_walls = true;
                snprintf(d->wall_coll, sizeof d->wall_coll, "%s", n->image);
                d->look_ahead = fmaxf(crowdnode_value(n, "look_ahead", 2.0f), 0.1f);
                d->wall_margin = fmaxf(crowdnode_value(n, "margin", 0.4f), 0.0f);
                d->wall_strength = fmaxf(crowdnode_value(n, "strength", 2.0f), 0.0f);
                d->ray_height = fmaxf(crowdnode_value(n, "height", 0.8f), 0.0f);
            }
        }
    }
    // the navmesh: the Movement's target is its first goal; goals or regions without a Navmesh node get one with the
    // defaults
    if ((d->goal_count || d->region_count) && !d->has_nav) d->has_nav = true;
    if (d->goal_count && !d->has_move) { // goals without a Movement node: they walk to them at the Movement's defaults
        d->has_move = true;
        d->move_mode = CROWD_MOVE_TARGET;
        d->speed = 1.3f, d->speed_var = 0.15f, d->run_share = 0.0f, d->run_speed = 3.4f, d->arrive = 2.0f;
    }
    if (d->has_nav && d->has_move && d->move_mode == CROWD_MOVE_TARGET && d->move_object >= 0 && d->goal_count < CROWD_MAX_GOALS) {
        bool listed = false;
        for (int g = 0; g < d->goal_count; g++) listed = listed || d->goals[g].object == d->move_object;
        if (!listed) {
            memmove(&d->goals[1], &d->goals[0], sizeof d->goals[0] * (size_t)d->goal_count);
            d->goals[0] = (CrowdGoalDesc){ d->move_object, 1.0f, fmaxf(d->arrive, 0.5f), CROWD_ARRIVE_STOP };
            d->goal_count++;
        }
    }
    if (d->type_count == 0) warn(d, N_("Ligue um Tipo de agente à simulação."));
    if (d->count <= 0 && d->type_count > 0) warn(d, N_("Ligue um Distribuir com quantidade à simulação."));
    return true;
}
