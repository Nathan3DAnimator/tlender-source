// Geometry Nodes (geonodes.h): the node types of a geometry tree and the scene's node groups. The evaluation is in
// geonodes_eval.c.
#include "geonodes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "geometry.h"
#include "i18n.h"
#include "modifier.h"
#include "modifier_types.h"
#include "scene.h"

// ======================================================================================================================
// Node types
// ======================================================================================================================

static NodeDef g_gdefs[GEO_NODE_TYPE_COUNT];
static const char* g_desc[GEO_NODE_TYPE_COUNT];
static bool g_ready;

static NodeDef* def_begin(int type, const char* idname, const char* label, int category, float width, const char* desc) {
    NodeDef* d = &g_gdefs[type - GEO_NODE_FIRST];
    memset(d, 0, sizeof *d);
    d->type = type;
    d->idname = idname;
    d->label = label;
    d->category = category;
    d->width = width;
    g_desc[type - GEO_NODE_FIRST] = desc;
    return d;
}
static SocketDef* geo_in(NodeDef* d, const char* name, const char* label) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->flags = SOCKF_HIDE_VALUE;
    s->kind = GEOF_GEOMETRY;
    return s;
}
static SocketDef* geo_out(NodeDef* d, const char* name, const char* label) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->kind = GEOF_GEOMETRY;
    return s;
}

static SocketDef* vec_in(NodeDef* d, const char* name, const char* label, float x, float y, float z, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_VECTOR;
    s->flags = (uint16_t)flags;
    s->def[0] = x, s->def[1] = y, s->def[2] = z;
    s->min = -1e6f;
    s->max = 1e6f;
    return s;
}
static void prop_bool(NodeDef* d, const char* label, int def) {
    PropDef* p = &d->props[d->nprops++];
    p->label = label;
    p->items = NULL;
    p->count = 2;
    p->def = def;
}

static void out_sock(NodeDef* d, const char* name, const char* label, int type) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
}
static SocketDef* float_in(NodeDef* d, const char* name, const char* label, float v) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_FLOAT;
    s->def[0] = v;
    s->min = -1e6f;
    s->max = 1e6f;
    return s;
}
// A boolean field input (Blender's Selection): a linkable 0 / 1 value, true when > 0.
static void flag_in(NodeDef* d, const char* name, const char* label, float v) {
    SocketDef* s = float_in(d, name, label, v);
    s->flags = SOCKF_INT;
    s->min = 0.0f;
    s->max = 1.0f;
}
static void prop_menu(NodeDef* d, const char* label, const char* const* items, int count, int def) {
    PropDef* p = &d->props[d->nprops++];
    p->label = label;
    p->items = items;
    p->count = count;
    p->def = def;
}
static SocketDef* int_in(NodeDef* d, const char* name, const char* label, float v, float lo, float hi) {
    SocketDef* s = float_in(d, name, label, v);
    s->flags = SOCKF_INT;
    s->min = lo;
    s->max = hi;
    return s;
}
static SocketDef* dist_in(NodeDef* d, const char* name, const char* label, float v) { // a length (not below zero)
    SocketDef* s = float_in(d, name, label, v);
    s->min = 0.0f;
    return s;
}
// A boolean setting shown as a checkbox (Blender's boolean sockets that are not fields here)
static void check_in(NodeDef* d, const char* name, const char* label, float v) {
    SocketDef* s = float_in(d, name, label, v);
    s->flags = SOCKF_BOOL;
    s->min = 0.0f;
    s->max = 1.0f;
}
static const char* const FILL_TYPES[] = { N_("Nenhum"), N_("N-gono"), N_("Leque de triângulos") };
static const char* const EXTRUDE_MODES[] = { N_("Vértices"), N_("Arestas"), N_("Faces") };
static const char* const BOOL_OPS[] = { N_("Interseção"), N_("União"), N_("Diferença") };
static const char* const SWITCH_TYPES[] = { N_("Float"), N_("Vetor"), N_("Geometria") };
static const char* const CAPTURE_TYPES[] = { N_("Float"), N_("Vetor") };
static const char* const DISTRIBUTE_METHODS[] = { N_("Aleatório") };
static const char* const ATTR_TYPES[] = { N_("Float"), N_("Inteiro"), N_("Booleano"), N_("Vetor"), N_("Cor") };
static const char* const ATTR_DOMAINS[] = { N_("Ponto"), N_("Aresta"), N_("Face"), N_("Canto da face"), N_("Spline"), N_("Instância") };

static void build(void) {
    NodeDef* d;
    d = def_begin(GEO_NODE_GROUP_INPUT, "NodeGroupInput", N_("Entrada do grupo"), NODECAT_GEO_INPUT, 140,
                  N_("A geometria que chega ao modificador (a malha do objeto depois dos modificadores de cima)"));
    geo_out(d, "Geometry", N_("Geometria"));
    d = def_begin(GEO_NODE_GROUP_OUTPUT, "NodeGroupOutput", N_("Saída do grupo"), NODECAT_GEO_OUTPUT, 140,
                  N_("A geometria que o modificador devolve"));
    geo_in(d, "Geometry", N_("Geometria"));
    d = def_begin(GEO_NODE_VIEWER, "GeometryNodeViewer", N_("Visualizador"), NODECAT_GEO_OUTPUT, 160,
                  N_("Mostra a geometria ligada nele na viewport e na Planilha, no lugar do resultado (Ctrl+Shift+clique num node liga)"));
    geo_in(d, "Geometry", N_("Geometria"));
    prop_bool(d, N_("Mostrar na viewport"), 1);
    d = def_begin(GEO_NODE_TRANSFORM, "GeometryNodeTransform", N_("Transformar geometria"), NODECAT_GEO_GEOMETRY, 160,
                  N_("Move, gira e escala a geometria inteira (malha, curvas, pontos, instâncias e volume)"));
    geo_in(d, "Geometry", N_("Geometria"));
    vec_in(d, "Translation", N_("Translação"), 0, 0, 0, 0);
    vec_in(d, "Rotation", N_("Rotação"), 0, 0, 0, SOCKF_ANGLE);
    vec_in(d, "Scale", N_("Escala"), 1, 1, 1, 0);
    geo_out(d, "Geometry", N_("Geometria"));
    d = def_begin(GEO_NODE_JOIN, "GeometryNodeJoinGeometry", N_("Juntar geometria"), NODECAT_GEO_GEOMETRY, 140,
                  N_("Junta as geometrias ligadas na entrada (na ordem das ligações) numa só"));
    geo_in(d, "Geometry", N_("Geometria"))->flags |= SOCKF_MULTI;
    geo_out(d, "Geometry", N_("Geometria"));

    // Fields (M2c)
    d = def_begin(GEO_NODE_POSITION, "GeometryNodeInputPosition", N_("Posição"), NODECAT_GEO_INPUT, 140,
                  N_("A posição de cada elemento (pontos; centros de arestas e faces) da geometria que lê o campo"));
    out_sock(d, "Position", N_("Posição"), SOCK_VECTOR);
    d = def_begin(GEO_NODE_INDEX, "GeometryNodeInputIndex", N_("Índice"), NODECAT_GEO_INPUT, 140,
                  N_("O número de cada elemento no seu domínio, a partir de zero"));
    out_sock(d, "Index", N_("Índice"), SOCK_FLOAT);
    d = def_begin(GEO_NODE_NORMAL, "GeometryNodeInputNormal", N_("Normal"), NODECAT_GEO_INPUT, 140,
                  N_("A normal de cada elemento: das faces, dos vértices (média das faces pelo ângulo), dos cantos e das arestas"));
    out_sock(d, "Normal", N_("Normal"), SOCK_VECTOR);
    d = def_begin(GEO_NODE_NAMED_ATTRIBUTE, "GeometryNodeInputNamedAttribute", N_("Atributo com nome"), NODECAT_GEO_ATTRIBUTE, 160,
                  N_("Lê um atributo da geometria pelo nome, no domínio de quem pede o campo"));
    prop_menu(d, N_("Tipo de dado"), ATTR_TYPES, 5, 0);
    out_sock(d, "Attribute", N_("Atributo"), SOCK_FLOAT);
    out_sock(d, "Attribute_001", N_("Atributo"), SOCK_VECTOR);
    out_sock(d, "Exists", N_("Existe"), SOCK_FLOAT);
    d = def_begin(GEO_NODE_SET_POSITION, "GeometryNodeSetPosition", N_("Definir posição"), NODECAT_GEO_GEOMETRY, 160,
                  N_("Muda a posição dos pontos selecionados: Posição (o campo; sem ligação, a atual) mais o Deslocamento"));
    geo_in(d, "Geometry", N_("Geometria"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    vec_in(d, "Position", N_("Posição"), 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_POSITION);
    vec_in(d, "Offset", N_("Deslocamento"), 0, 0, 0, 0);
    geo_out(d, "Geometry", N_("Geometria"));
    d = def_begin(GEO_NODE_STORE_ATTRIBUTE, "GeometryNodeStoreNamedAttribute", N_("Guardar atributo com nome"), NODECAT_GEO_ATTRIBUTE, 180,
                  N_("Guarda um campo como atributo da geometria, com o nome, o tipo e o domínio escolhidos"));
    prop_menu(d, N_("Tipo de dado"), ATTR_TYPES, 5, 0);
    prop_menu(d, N_("Domínio"), ATTR_DOMAINS, 6, 0);
    geo_in(d, "Geometry", N_("Geometria"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    float_in(d, "Value", N_("Valor"), 0.0f);
    vec_in(d, "Value_001", N_("Valor"), 0, 0, 0, 0);
    geo_out(d, "Geometry", N_("Geometria"));

    // P2: the Wrangle (an expression per element, geowrangle.h; Blender has no such node: Tlender's own idname)
    d = def_begin(GEO_NODE_WRANGLE, "TlenderGeometryNodeWrangle", N_("Wrangle (expressão)"), NODECAT_GEO_UTILITIES, 220,
                  N_("Roda uma expressão em cada elemento do domínio escolhido: lê e escreve @P e atributos (@nome), com as entradas A, B e V"));
    prop_menu(d, N_("Domínio"), ATTR_DOMAINS, 6, 0);
    geo_in(d, "Geometry", N_("Geometria"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    float_in(d, "A", "A", 0.0f);
    float_in(d, "B", "B", 0.0f);
    vec_in(d, "V", "V", 0, 0, 0, 0);
    geo_out(d, "Geometry", N_("Geometria"));

    // --- M2d: the initial set ---
    d = def_begin(GEO_NODE_INSTANCE_ON_POINTS, "GeometryNodeInstanceOnPoints", N_("Instanciar nos pontos"), NODECAT_GEO_INSTANCES, 180,
                  N_("Põe uma instância da geometria Instância em cada ponto selecionado, com rotação e escala por ponto"));
    geo_in(d, "Points", N_("Pontos"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    geo_in(d, "Instance", N_("Instância"));
    vec_in(d, "Rotation", N_("Rotação"), 0, 0, 0, SOCKF_ANGLE);
    vec_in(d, "Scale", N_("Escala"), 1, 1, 1, 0);
    geo_out(d, "Instances", N_("Instâncias"));
    d = def_begin(GEO_NODE_DISTRIBUTE_POINTS, "GeometryNodeDistributePointsOnFaces", N_("Distribuir pontos nas faces"), NODECAT_GEO_POINT, 180,
                  N_("Espalha pontos ao acaso sobre as faces selecionadas, tantos por metro quadrado quanto a Densidade"));
    prop_menu(d, N_("Método"), DISTRIBUTE_METHODS, 1, 0);
    geo_in(d, "Mesh", N_("Malha"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    dist_in(d, "Density", N_("Densidade"), 10.0f);
    int_in(d, "Seed", N_("Semente"), 0, -100000, 100000);
    geo_out(d, "Points", N_("Pontos"));
    out_sock(d, "Normal", N_("Normal"), SOCK_VECTOR);
    out_sock(d, "Rotation", N_("Rotação"), SOCK_VECTOR);
    d = def_begin(GEO_NODE_MESH_GRID, "GeometryNodeMeshGrid", N_("Grade"), NODECAT_GEO_MESH, 150, N_("Uma grade plana de quadriláteros no plano XY"));
    dist_in(d, "Size X", N_("Tamanho X"), 1.0f);
    dist_in(d, "Size Y", N_("Tamanho Y"), 1.0f);
    int_in(d, "Vertices X", N_("Vértices X"), 3, 2, 10000);
    int_in(d, "Vertices Y", N_("Vértices Y"), 3, 2, 10000);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_CUBE, "GeometryNodeMeshCube", N_("Cubo"), NODECAT_GEO_MESH, 150, N_("Uma caixa centrada na origem, com os vértices por lado"));
    vec_in(d, "Size", N_("Tamanho"), 1, 1, 1, 0);
    int_in(d, "Vertices X", N_("Vértices X"), 2, 2, 1000);
    int_in(d, "Vertices Y", N_("Vértices Y"), 2, 2, 1000);
    int_in(d, "Vertices Z", N_("Vértices Z"), 2, 2, 1000);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_UV_SPHERE, "GeometryNodeMeshUVSphere", N_("Esfera UV"), NODECAT_GEO_MESH, 150, N_("Uma esfera de segmentos e anéis"));
    int_in(d, "Segments", N_("Segmentos"), 32, 3, 1024);
    int_in(d, "Rings", N_("Anéis"), 16, 2, 1024);
    dist_in(d, "Radius", N_("Raio"), 1.0f);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_ICO_SPHERE, "GeometryNodeMeshIcoSphere", N_("Icoesfera"), NODECAT_GEO_MESH, 150,
                  N_("Uma esfera de triângulos a partir do icosaedro (Subdivisões 1: o icosaedro)"));
    dist_in(d, "Radius", N_("Raio"), 1.0f);
    int_in(d, "Subdivisions", N_("Subdivisões"), 1, 1, 7);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_CYLINDER, "GeometryNodeMeshCylinder", N_("Cilindro"), NODECAT_GEO_MESH, 160, N_("Um cilindro em pé no eixo Z, centrado na origem"));
    prop_menu(d, N_("Tipo de tampa"), FILL_TYPES, 3, 1);
    int_in(d, "Vertices", N_("Vértices"), 32, 3, 4096);
    int_in(d, "Side Segments", N_("Segmentos do lado"), 1, 1, 1024);
    dist_in(d, "Radius", N_("Raio"), 1.0f);
    dist_in(d, "Depth", N_("Profundidade"), 2.0f);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_CONE, "GeometryNodeMeshCone", N_("Cone"), NODECAT_GEO_MESH, 160,
                  N_("Um cone (ou tronco) em pé no eixo Z: com o Raio do topo zero, uma ponta"));
    prop_menu(d, N_("Tipo de tampa"), FILL_TYPES, 3, 1);
    int_in(d, "Vertices", N_("Vértices"), 32, 3, 4096);
    int_in(d, "Side Segments", N_("Segmentos do lado"), 1, 1, 1024);
    dist_in(d, "Radius Top", N_("Raio do topo"), 0.0f);
    dist_in(d, "Radius Bottom", N_("Raio da base"), 1.0f);
    dist_in(d, "Depth", N_("Profundidade"), 2.0f);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_LINE, "GeometryNodeMeshLine", N_("Linha de malha"), NODECAT_GEO_MESH, 160,
                  N_("Vértices em linha, ligados por arestas: o primeiro no Início, cada um o Deslocamento depois do anterior"));
    int_in(d, "Count", N_("Quantidade"), 10, 1, 1000000);
    vec_in(d, "Start Location", N_("Início"), 0, 0, 0, 0);
    vec_in(d, "Offset", N_("Deslocamento"), 0, 0, 1, 0);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_CIRCLE, "GeometryNodeMeshCircle", N_("Círculo de malha"), NODECAT_GEO_MESH, 160, N_("Um anel de vértices no plano XY"));
    prop_menu(d, N_("Tipo de tampa"), FILL_TYPES, 3, 0);
    int_in(d, "Vertices", N_("Vértices"), 32, 3, 100000);
    dist_in(d, "Radius", N_("Raio"), 1.0f);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_CURVE_LINE, "GeometryNodeCurvePrimitiveLine", N_("Linha de curva"), NODECAT_GEO_CURVE, 150, N_("Uma curva reta do Início ao Fim"));
    vec_in(d, "Start", N_("Início"), 0, 0, 0, 0);
    vec_in(d, "End", N_("Fim"), 0, 0, 1, 0);
    geo_out(d, "Curve", N_("Curva"));
    d = def_begin(GEO_NODE_CURVE_CIRCLE, "GeometryNodeCurvePrimitiveCircle", N_("Círculo de curva"), NODECAT_GEO_CURVE, 150,
                  N_("Uma curva fechada em círculo no plano XY"));
    int_in(d, "Resolution", N_("Resolução"), 32, 3, 100000);
    dist_in(d, "Radius", N_("Raio"), 1.0f);
    geo_out(d, "Curve", N_("Curva"));
    d = def_begin(GEO_NODE_CURVE_TO_MESH, "GeometryNodeCurveToMesh", N_("Curva para malha"), NODECAT_GEO_CURVE, 160,
                  N_("Varre o perfil ao longo de cada curva e faz uma malha (sem perfil: as arestas da curva)"));
    geo_in(d, "Curve", N_("Curva"));
    geo_in(d, "Profile Curve", N_("Curva de perfil"));
    float_in(d, "Scale", N_("Escala"), 1.0f);
    check_in(d, "Fill Caps", N_("Fechar as pontas"), 0.0f);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_EXTRUDE_MESH, "GeometryNodeExtrudeMesh", N_("Extrudar malha"), NODECAT_GEO_MESH, 170,
                  N_("Extruda os vértices, arestas ou faces selecionados pelo Deslocamento (sem ligação, a normal) vezes a Escala"));
    prop_menu(d, N_("Modo"), EXTRUDE_MODES, 3, 2);
    geo_in(d, "Mesh", N_("Malha"));
    flag_in(d, "Selection", N_("Seleção"), 1.0f);
    vec_in(d, "Offset", N_("Deslocamento"), 0, 0, 0, SOCKF_HIDE_VALUE | SOCKF_IMPLICIT_NORMAL);
    float_in(d, "Offset Scale", N_("Escala do deslocamento"), 1.0f);
    check_in(d, "Individual", N_("Individual"), 1.0f);
    geo_out(d, "Mesh", N_("Malha"));
    out_sock(d, "Top", N_("Topo"), SOCK_FLOAT);
    out_sock(d, "Side", N_("Lado"), SOCK_FLOAT);
    d = def_begin(GEO_NODE_SUBDIVIDE_MESH, "GeometryNodeSubdivideMesh", N_("Subdividir malha"), NODECAT_GEO_MESH, 150,
                  N_("Divide cada face em quatro (por nível) sem suavizar"));
    geo_in(d, "Mesh", N_("Malha"));
    int_in(d, "Level", N_("Nível"), 1, 0, 6);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_SUBDIVISION_SURFACE, "GeometryNodeSubdivisionSurface", N_("Superfície de subdivisão"), NODECAT_GEO_MESH, 160,
                  N_("Subdivide e suaviza (Catmull-Clark, a do modificador Subdivision Surface)"));
    geo_in(d, "Mesh", N_("Malha"));
    int_in(d, "Level", N_("Nível"), 1, 0, 6);
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_MESH_BOOLEAN, "GeometryNodeMeshBoolean", N_("Booleano de malha"), NODECAT_GEO_MESH, 160,
                  N_("Interseção, união ou diferença das malhas (o solucionador do modificador Booleano)"));
    prop_menu(d, N_("Operação"), BOOL_OPS, 3, 2);
    geo_in(d, "Mesh 1", N_("Malha 1"));
    geo_in(d, "Mesh 2", N_("Malha 2"))->flags |= SOCKF_MULTI;
    geo_out(d, "Mesh", N_("Malha"));
    d = def_begin(GEO_NODE_SWITCH, "GeometryNodeSwitch", N_("Chave"), NODECAT_GEO_UTILITIES, 150,
                  N_("Passa adiante a entrada Verdadeiro quando a Chave está ligada, senão a Falso"));
    prop_menu(d, N_("Tipo"), SWITCH_TYPES, 3, 0);
    flag_in(d, "Switch", N_("Chave"), 0.0f);
    float_in(d, "False", N_("Falso"), 0.0f);
    float_in(d, "True", N_("Verdadeiro"), 0.0f);
    vec_in(d, "False_001", N_("Falso"), 0, 0, 0, 0);
    vec_in(d, "True_001", N_("Verdadeiro"), 0, 0, 0, 0);
    geo_in(d, "False_002", N_("Falso"));
    geo_in(d, "True_002", N_("Verdadeiro"));
    out_sock(d, "Output", N_("Saída"), SOCK_FLOAT);
    out_sock(d, "Output_001", N_("Saída"), SOCK_VECTOR);
    geo_out(d, "Output_002", N_("Saída"));
    d = def_begin(GEO_NODE_CAPTURE_ATTRIBUTE, "GeometryNodeCaptureAttribute", N_("Capturar atributo"), NODECAT_GEO_ATTRIBUTE, 170,
                  N_("Guarda o valor de um campo na geometria (no domínio escolhido) para ser lido depois, mesmo que a geometria mude"));
    prop_menu(d, N_("Tipo de dado"), CAPTURE_TYPES, 2, 0);
    prop_menu(d, N_("Domínio"), ATTR_DOMAINS, 6, 0);
    geo_in(d, "Geometry", N_("Geometria"));
    float_in(d, "Value", N_("Valor"), 0.0f);
    vec_in(d, "Value_001", N_("Valor"), 0, 0, 0, 0);
    geo_out(d, "Geometry", N_("Geometria"));
    out_sock(d, "Attribute", N_("Atributo"), SOCK_FLOAT);
    out_sock(d, "Attribute_001", N_("Atributo"), SOCK_VECTOR);
    d = def_begin(GEO_NODE_REALIZE_INSTANCES, "GeometryNodeRealizeInstances", N_("Realizar instâncias"), NODECAT_GEO_INSTANCES, 160,
                  N_("Troca as instâncias por cópias reais das geometrias delas (malha, curvas, pontos)"));
    geo_in(d, "Geometry", N_("Geometria"));
    geo_out(d, "Geometry", N_("Geometria"));
    d = def_begin(GEO_NODE_REPEAT_INPUT, "GeometryNodeRepeatInput", N_("Entrada da repetição"), NODECAT_GEO_UTILITIES, 150,
                  N_("Começo de uma zona de repetição: os nodes entre ela e a Saída da repetição rodam Iterações vezes"));
    int_in(d, "Iterations", N_("Iterações"), 1, 0, 100000);
    geo_in(d, "Item_0", N_("Geometria"));
    out_sock(d, "Iteration", N_("Iteração"), SOCK_FLOAT);
    geo_out(d, "Item_0", N_("Geometria"));
    d = def_begin(GEO_NODE_REPEAT_OUTPUT, "GeometryNodeRepeatOutput", N_("Saída da repetição"), NODECAT_GEO_UTILITIES, 150,
                  N_("Fim de uma zona de repetição: a geometria de cada volta entra na seguinte"));
    geo_in(d, "Item_0", N_("Geometria"));
    geo_out(d, "Item_0", N_("Geometria"));
    d = def_begin(GEO_NODE_SIM_INPUT, "GeometryNodeSimulationInput", N_("Entrada da simulação"), NODECAT_GEO_UTILITIES, 150,
                  N_("Começo de uma zona de simulação: no primeiro quadro a geometria que entra, depois a do quadro anterior"));
    geo_in(d, "Item_0", N_("Geometria"));
    out_sock(d, "Delta Time", N_("Tempo delta"), SOCK_FLOAT);
    geo_out(d, "Item_0", N_("Geometria"));
    d = def_begin(GEO_NODE_SIM_OUTPUT, "GeometryNodeSimulationOutput", N_("Saída da simulação"), NODECAT_GEO_UTILITIES, 150,
                  N_("Fim de uma zona de simulação: o estado deste quadro, guardado para o próximo (aba Simulação)"));
    flag_in(d, "Skip", N_("Pular"), 0.0f);
    geo_in(d, "Item_0", N_("Geometria"));
    geo_out(d, "Item_0", N_("Geometria"));
    g_ready = true;
}

static void ensure(void) {
    if (!g_ready) build();
}

const NodeDef* geonode_def(int type) {
    ensure();
    if (type < GEO_NODE_FIRST || type >= GEO_NODE_END) return NULL;
    const NodeDef* d = &g_gdefs[type - GEO_NODE_FIRST];
    return d->idname ? d : NULL;
}

const NodeDef* geonode_def_by_idname(const char* idname) {
    ensure();
    for (int i = 0; idname && i < GEO_NODE_TYPE_COUNT; i++)
        if (g_gdefs[i].idname && strcmp(g_gdefs[i].idname, idname) == 0) return &g_gdefs[i];
    return NULL;
}

// The shader's own types a geometry tree takes (Blender's geometry trees use them with the same idnames); the evaluator
// (geonodes_eval.c) knows each of them.
static const int SHARED[] = { NODE_VALUE, NODE_MATH, NODE_VECTOR_MATH, NODE_TEX_NOISE, NODE_COMBINE_XYZ, NODE_SEPARATE_XYZ };
#define SHARED_COUNT ((int)(sizeof SHARED / sizeof SHARED[0]))

bool geonode_type_supported(int type) {
    if (type >= GEO_NODE_FIRST && type < GEO_NODE_END) return geonode_def(type) != NULL;
    for (int i = 0; i < SHARED_COUNT; i++)
        if (SHARED[i] == type) return true;
    return false;
}

int geonode_add_list(const NodeDef** out, int cap) {
    ensure();
    int n = 0;
    for (int i = 0; i < GEO_NODE_TYPE_COUNT && n < cap; i++)
        if (g_gdefs[i].idname) out[n++] = &g_gdefs[i];
    for (int i = 0; i < SHARED_COUNT && n < cap; i++) {
        const NodeDef* d = node_def(SHARED[i]);
        if (d) out[n++] = d;
    }
    return n;
}

void geonode_init_defaults(Node* n) { (void)n; }

bool geonode_output_available(const Node* n, int sock) {
    if (n->type == GEO_NODE_SWITCH) return sock == (n->prop[0] >= 0 && n->prop[0] <= 2 ? n->prop[0] : 0);
    if (n->type == GEO_NODE_CAPTURE_ATTRIBUTE && sock > 0) return (sock == 2) == (n->prop[0] == 1);
    return true;
}

static int new_pair_id(const NodeTree* t) {
    int id = 1;
    for (int i = 0; i < t->node_count; i++)
        if ((t->nodes[i].type == GEO_NODE_REPEAT_INPUT || t->nodes[i].type == GEO_NODE_REPEAT_OUTPUT || t->nodes[i].type == GEO_NODE_SIM_INPUT ||
             t->nodes[i].type == GEO_NODE_SIM_OUTPUT) &&
            t->nodes[i].prop[0] >= id)
            id = t->nodes[i].prop[0] + 1;
    return id;
}

int geonode_after_add(NodeTree* t, int node) {
    if (!t || node < 0 || node >= t->node_count) return -1;
    Node* n = &t->nodes[node];
    int out_type = n->type == GEO_NODE_REPEAT_INPUT ? GEO_NODE_REPEAT_OUTPUT : n->type == GEO_NODE_SIM_INPUT ? GEO_NODE_SIM_OUTPUT : -1;
    if (out_type < 0) return -1;
    int id = new_pair_id(t);
    float x = n->x + 300.0f, y = n->y;
    int o = nodetree_add_node(t, out_type, x, y);
    if (o < 0) return -1;
    t->nodes[node].prop[0] = id;
    t->nodes[o].prop[0] = id;
    nodetree_link(t, node, 1, o, n->type == GEO_NODE_REPEAT_INPUT ? 0 : 1); // the Inputs' Geometry (output 1) into the Output's
    return o;
}

int geonode_zone_partner(const NodeTree* t, int node) {
    if (!t || node < 0 || node >= t->node_count) return -1;
    int type = t->nodes[node].type, want;
    switch (type) {
    case GEO_NODE_REPEAT_INPUT: want = GEO_NODE_REPEAT_OUTPUT; break;
    case GEO_NODE_REPEAT_OUTPUT: want = GEO_NODE_REPEAT_INPUT; break;
    case GEO_NODE_SIM_INPUT: want = GEO_NODE_SIM_OUTPUT; break;
    case GEO_NODE_SIM_OUTPUT: want = GEO_NODE_SIM_INPUT; break;
    default: return -1;
    }
    for (int i = 0; i < t->node_count; i++)
        if (i != node && t->nodes[i].type == want && t->nodes[i].prop[0] == t->nodes[node].prop[0]) return i;
    return -1;
}

bool geonode_input_available(const Node* n, int sock) {
    if (n->type == GEO_NODE_STORE_ATTRIBUTE) { // Value (a number) or Value (a vector / color) by the data type
        bool vec = n->prop[0] == 3 || n->prop[0] == 4;
        if (sock == 2) return !vec;
        if (sock == 3) return vec;
    }
    if (n->type == GEO_NODE_SWITCH && sock > 0) { // False / True of the Switch's type
        int ty = n->prop[0] >= 0 && n->prop[0] <= 2 ? n->prop[0] : 0;
        return (sock - 1) / 2 == ty;
    }
    if (n->type == GEO_NODE_CAPTURE_ATTRIBUTE && sock > 0) return (sock == 2) == (n->prop[0] == 1);
    return true;
}

const char* geonode_description(int type) {
    ensure();
    if (type < GEO_NODE_FIRST || type >= GEO_NODE_END) return "";
    const char* d = g_desc[type - GEO_NODE_FIRST];
    return d ? d : "";
}

uint32_t geonode_flow_color(int kind) { return kind == GEOF_GEOMETRY ? GEO_SOCKET_COLOR : 0xFFA1A1A1u; }

// ======================================================================================================================
// Trees
// ======================================================================================================================

void geotree_default(NodeTree* t) {
    nodetree_init(t);
    int a = nodetree_add_node(t, GEO_NODE_GROUP_INPUT, -260.0f, 0.0f);
    int b = nodetree_add_node(t, GEO_NODE_GROUP_OUTPUT, 80.0f, 0.0f);
    if (a >= 0 && b >= 0) nodetree_link(t, a, 0, b, 0);
    t->view_x = -400.0f;
    t->view_y = -200.0f;
}

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t geotree_hash(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
    if (!t) return h;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        h = fnv(h, &n->type, sizeof n->type);
        h = fnv(h, n->prop, sizeof n->prop);
        if (d) h = fnv(h, n->in, sizeof(float) * 4 * (size_t)d->nin);
        h = fnv(h, n->value, sizeof n->value);
        h = fnv(h, &n->ramp_count, sizeof n->ramp_count);
        h = fnv(h, n->ramp, sizeof(float) * 5 * (size_t)n->ramp_count);
        h = fnv(h, n->image, strlen(n->image));
    }
    h = fnv(h, &t->link_count, sizeof t->link_count);
    for (int i = 0; i < t->link_count; i++) h = fnv(h, &t->links[i], sizeof t->links[i]);
    return h;
}

// ======================================================================================================================
// The scene's node groups
// ======================================================================================================================

int geogroup_count(const Scene* s) { return s->geo_groups ? s->geo_groups->count : 0; }

GeoGroup* geogroup_at(Scene* s, int i) {
    return s->geo_groups && i >= 0 && i < s->geo_groups->count ? &s->geo_groups->items[i] : NULL;
}

int geogroup_find(const Scene* s, const char* name) {
    if (!s->geo_groups || !name || !name[0]) return -1;
    for (int i = 0; i < s->geo_groups->count; i++)
        if (strcmp(s->geo_groups->items[i].name, name) == 0) return i;
    return -1;
}

static bool reserve(Scene* s) {
    if (!s->geo_groups) {
        s->geo_groups = calloc(1, sizeof *s->geo_groups);
        if (!s->geo_groups) return false;
    }
    GeoGroups* g = s->geo_groups;
    if (g->count < g->cap) return true;
    int cap = g->cap ? g->cap * 2 : 4;
    GeoGroup* items = realloc(g->items, sizeof *items * (size_t)cap);
    if (!items) return false;
    g->items = items;
    g->cap = cap;
    return true;
}

// Blender's unique names: "Name", then "Name.001", "Name.002"... (an existing ".NNN" suffix is dropped first)
static void unique_name(const Scene* s, const char* want, int skip, char* out, size_t cap) {
    char base[GEO_GROUP_NAME_LEN];
    snprintf(base, sizeof base, "%s", want && want[0] ? want : "Geometry Nodes");
    size_t len = strlen(base);
    if (len > 4 && base[len - 4] == '.' && base[len - 3] >= '0' && base[len - 3] <= '9' && base[len - 2] >= '0' &&
        base[len - 2] <= '9' && base[len - 1] >= '0' && base[len - 1] <= '9')
        base[len - 4] = 0;
    for (int k = 0; k < 10000; k++) {
        if (k == 0) snprintf(out, cap, "%s", want && want[0] ? want : base);
        else snprintf(out, cap, "%.*s.%03d", GEO_GROUP_NAME_LEN - 6, base, k);
        int f = geogroup_find(s, out);
        if (f < 0 || f == skip) return;
    }
}

int geogroup_new(Scene* s, const char* name) {
    NodeTree* t = malloc(sizeof *t);
    if (!t) return -1;
    geotree_default(t);
    char nm[GEO_GROUP_NAME_LEN];
    unique_name(s, name, -1, nm, sizeof nm);
    if (!geogroup_append_loaded(s, nm, t)) {
        free(t);
        return -1;
    }
    return s->geo_groups->count - 1;
}

int geogroup_duplicate(Scene* s, int index) {
    GeoGroup* g = geogroup_at(s, index);
    if (!g) return -1;
    NodeTree* t = malloc(sizeof *t);
    if (!t) return -1;
    *t = *g->tree;
    char nm[GEO_GROUP_NAME_LEN];
    char want[GEO_GROUP_NAME_LEN];
    snprintf(want, sizeof want, "%s", g->name);
    unique_name(s, want, -1, nm, sizeof nm);
    if (strcmp(nm, want) == 0) { // the name itself is taken by the original: the next free suffix
        char w2[GEO_GROUP_NAME_LEN + 8];
        snprintf(w2, sizeof w2, "%s.001", want);
        unique_name(s, w2, -1, nm, sizeof nm);
    }
    if (!geogroup_append_loaded(s, nm, t)) {
        free(t);
        return -1;
    }
    return s->geo_groups->count - 1;
}

bool geogroup_append_loaded(Scene* s, const char* name, NodeTree* tree) {
    if (!tree || !reserve(s)) return false;
    GeoGroup* g = &s->geo_groups->items[s->geo_groups->count++];
    memset(g, 0, sizeof *g);
    snprintf(g->name, sizeof g->name, "%s", name ? name : "");
    g->tree = tree;
    return true;
}

void geogroup_rename(Scene* s, int index, const char* name) {
    GeoGroup* g = geogroup_at(s, index);
    if (!g || !name || !name[0] || strcmp(g->name, name) == 0) return;
    char nm[GEO_GROUP_NAME_LEN], old[GEO_GROUP_NAME_LEN];
    unique_name(s, name, index, nm, sizeof nm);
    snprintf(old, sizeof old, "%s", g->name);
    snprintf(g->name, sizeof g->name, "%s", nm);
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type == MOD_GEOMETRY_NODES && strcmp(md->nodes.group, old) == 0) snprintf(md->nodes.group, sizeof md->nodes.group, "%s", nm);
    }
    mods_touch(s);
}

void geogroup_remove(Scene* s, int index) {
    GeoGroup* g = geogroup_at(s, index);
    if (!g) return;
    for (int i = 0; i < s->mods.count; i++) {
        Modifier* md = &s->mods.items[i];
        if (md->type == MOD_GEOMETRY_NODES && strcmp(md->nodes.group, g->name) == 0) md->nodes.group[0] = 0;
    }
    free(g->tree);
    GeoGroups* gs = s->geo_groups;
    memmove(&gs->items[index], &gs->items[index + 1], sizeof *gs->items * (size_t)(gs->count - index - 1));
    gs->count--;
    mods_touch(s);
}

int geogroup_users(const Scene* s, int index) {
    if (!s->geo_groups || index < 0 || index >= s->geo_groups->count) return 0;
    int n = 0;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_GEOMETRY_NODES && strcmp(s->mods.items[i].nodes.group, s->geo_groups->items[index].name) == 0) n++;
    return n;
}

void geogroups_free(Scene* s) {
    GeoGroups* g = s->geo_groups;
    if (!g) return;
    for (int i = 0; i < g->count; i++) free(g->items[i].tree);
    for (int i = 0; i < g->bake_count; i++) geometry_unref(g->bakes[i].geo);
    free(g->bakes);
    free(g->items);
    free(g);
    s->geo_groups = NULL;
}

// ======================================================================================================================
// Bakes
// ======================================================================================================================

Geometry* geobake_get(Scene* s, int id) {
    GeoGroups* g = s->geo_groups;
    for (int i = 0; g && id > 0 && i < g->bake_count; i++)
        if (g->bakes[i].id == id) return g->bakes[i].geo;
    return NULL;
}

int geobake_store(Scene* s, Geometry* geo, int id) {
    if (!geo || !reserve(s)) return 0;
    GeoGroups* g = s->geo_groups;
    if (id > 0) geobake_remove(s, id);
    if (g->bake_count >= g->bake_cap) {
        int cap = g->bake_cap ? g->bake_cap * 2 : 4;
        GeoBake* b = realloc(g->bakes, sizeof *b * (size_t)cap);
        if (!b) return 0;
        g->bakes = b;
        g->bake_cap = cap;
    }
    if (id <= 0) id = g->bake_next > 0 ? g->bake_next : 1;
    if (g->bake_next <= id) g->bake_next = id + 1;
    g->bakes[g->bake_count].id = id;
    g->bakes[g->bake_count].geo = geometry_ref(geo);
    g->bake_count++;
    return id;
}

void geobake_remove(Scene* s, int id) {
    GeoGroups* g = s->geo_groups;
    for (int i = 0; g && i < g->bake_count; i++)
        if (g->bakes[i].id == id) {
            geometry_unref(g->bakes[i].geo);
            g->bakes[i] = g->bakes[--g->bake_count];
            return;
        }
}

NodeTree* geonodes_modifier_tree(Scene* s, const Modifier* md) {
    if (!md || md->type != MOD_GEOMETRY_NODES) return NULL;
    GeoGroup* g = geogroup_at(s, geogroup_find(s, md->nodes.group));
    return g ? g->tree : NULL;
}

// ======================================================================================================================
// Undo snapshots
// ======================================================================================================================

typedef struct PackedGroups {
    int count;
    char (*names)[GEO_GROUP_NAME_LEN];
    void** trees;
    GeoBake* bakes; // shared references (a bake is never changed in place)
    int bake_count, bake_next;
} PackedGroups;

void* geogroups_pack(const Scene* s) {
    const GeoGroups* g = s->geo_groups;
    int n = geogroup_count(s);
    if (!g || (!n && !g->bake_count)) return NULL;
    PackedGroups* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->names = calloc((size_t)(n ? n : 1), sizeof *p->names);
    p->trees = calloc((size_t)(n ? n : 1), sizeof *p->trees);
    p->bakes = calloc((size_t)(g->bake_count ? g->bake_count : 1), sizeof *p->bakes);
    if (!p->names || !p->trees || !p->bakes) {
        geogroups_pack_free(p);
        return NULL;
    }
    for (int i = 0; i < n; i++) {
        memcpy(p->names[i], g->items[i].name, GEO_GROUP_NAME_LEN);
        p->trees[i] = nodetree_pack(g->items[i].tree);
        if (!p->trees[i]) {
            p->count = i;
            geogroups_pack_free(p);
            return NULL;
        }
        p->count = i + 1;
    }
    for (int i = 0; i < g->bake_count; i++) {
        p->bakes[i].id = g->bakes[i].id;
        p->bakes[i].geo = geometry_ref(g->bakes[i].geo);
    }
    p->bake_count = g->bake_count;
    p->bake_next = g->bake_next;
    return p;
}

void geogroups_pack_free(void* packed) {
    PackedGroups* p = packed;
    if (!p) return;
    for (int i = 0; i < p->count && p->trees; i++) free(p->trees[i]);
    for (int i = 0; i < p->bake_count && p->bakes; i++) geometry_unref(p->bakes[i].geo);
    free(p->bakes);
    free(p->trees);
    free(p->names);
    free(p);
}

void geogroups_unpack(Scene* s, const void* packed) {
    const PackedGroups* p = packed;
    geogroups_free(s);
    for (int i = 0; p && i < p->count; i++) {
        NodeTree* t = malloc(sizeof *t);
        if (!t) break;
        nodetree_unpack(p->trees[i], t);
        if (!geogroup_append_loaded(s, p->names[i], t)) {
            free(t);
            break;
        }
    }
    for (int i = 0; p && i < p->bake_count; i++) geobake_store(s, p->bakes[i].geo, p->bakes[i].id);
    if (p && s->geo_groups && s->geo_groups->bake_next < p->bake_next) s->geo_groups->bake_next = p->bake_next;
}

// Ctrl+Shift+click on a node (Blender's Link to Viewer): the node's first geometry output goes into the Viewer (made right
// of the node when the tree has none) and the Viewer is shown; clicking the Viewer itself turns it on and off.
bool geonodes_link_viewer(NodeTree* t, int node) {
    if (!t || node < 0 || node >= t->node_count) return false;
    if (t->nodes[node].type == GEO_NODE_VIEWER) {
        t->nodes[node].prop[0] = !t->nodes[node].prop[0];
        return true;
    }
    const NodeDef* d = node_def(t->nodes[node].type);
    int sock = -1;
    for (int k = 0; d && k < d->nout && sock < 0; k++)
        if (d->out[k].kind == GEOF_GEOMETRY) sock = k;
    if (sock < 0) return false;
    int vw = -1;
    for (int i = 0; i < t->node_count && vw < 0; i++)
        if (t->nodes[i].type == GEO_NODE_VIEWER) vw = i;
    if (vw < 0) {
        vw = nodetree_add_node(t, GEO_NODE_VIEWER, t->nodes[node].x + 220.0f, t->nodes[node].y - 60.0f);
        if (vw < 0) return false;
    }
    t->nodes[vw].prop[0] = 1;
    return nodetree_link(t, node, sock, vw, 0);
}
