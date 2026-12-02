// The modeling toolbars as data (edit_toolbar.h): the Edit Mode bar by categories and the Object Mode group.
#include "edit_toolbar.h"

#include <stddef.h>

#include "app_hs.h"
#include "app_meshtool.h"
#include "i18n.h"
#include "icons_raster.h"
#include "keymap.h"
#include "modeling_icons.h"
#include "modifier_types.h"

// Slots (one button each), in the bar's order. The category of each slot is in SLOT_CATEGORY.
enum {
    // Extrudar e criar
    S_EXTRUDE = 0, S_PRESSPULL, S_INSET, S_BRIDGE, S_POLYBUILD,
    // Cortar
    S_LOOPCUT, S_KNIFE, S_MULTICUT, S_SUBDIV,
    // Arestas e bordas
    S_BEVEL, S_CREASE, S_SLIDE,
    // Deformar
    S_SMOOTH, S_SHRINK, S_SHEAR, S_FALLOFF, S_LOOPTOOLS,
    // Limpar e juntar
    S_MERGE, S_CLOSE, S_DISSOLVE, S_RIP,
    S_EDIT_END,
    // Object Mode
    S_OBJ_BOOL = S_EDIT_END, S_OBJ_MODIFIER, S_OBJ_JOIN,
    S_END
};

static const int SLOT_CATEGORY[S_END] = {
    [S_EXTRUDE] = ETC_CREATE, [S_PRESSPULL] = ETC_CREATE, [S_INSET] = ETC_CREATE, [S_BRIDGE] = ETC_CREATE, [S_POLYBUILD] = ETC_CREATE,
    [S_LOOPCUT] = ETC_CUT, [S_KNIFE] = ETC_CUT, [S_MULTICUT] = ETC_CUT, [S_SUBDIV] = ETC_CUT,
    [S_BEVEL] = ETC_EDGES, [S_CREASE] = ETC_EDGES, [S_SLIDE] = ETC_EDGES,
    [S_SMOOTH] = ETC_DEFORM, [S_SHRINK] = ETC_DEFORM, [S_SHEAR] = ETC_DEFORM, [S_FALLOFF] = ETC_DEFORM, [S_LOOPTOOLS] = ETC_DEFORM,
    [S_MERGE] = ETC_CLEAN, [S_CLOSE] = ETC_CLEAN, [S_DISSOLVE] = ETC_CLEAN, [S_RIP] = ETC_CLEAN,
    [S_OBJ_BOOL] = ETC_OBJ_CUT, [S_OBJ_MODIFIER] = ETC_OBJ_MODIFIERS, [S_OBJ_JOIN] = ETC_OBJ_JOIN,
};

#define TOOL(t, tip, how, act, slot) { ET_TOOL, t, 0, NULL, tip, how, act, slot }
#define OP(o, icon, label, tip, how, act, slot) { ET_OP, o, icon, label, tip, how, act, slot }

static const EditToolEntry EDIT[] = {
    // --- Extrudar e criar ---
    TOOL(MTOOL_EXTRUDE, N_("Puxa a seleção para fora criando faces novas ligadas a ela."),
         N_("Arraste um dos botões + (normal ou eixos X/Y/Z). Atalho de teclado: E e mova o mouse."), KM_EXTRUDE, S_EXTRUDE),
    TOOL(MTOOL_EXTRUDE_NORMALS, N_("Extruda a região e empurra cada parte pela sua própria normal (como inflar)."),
         N_("Arraste a alça para fora ou para dentro."), -1, S_EXTRUDE),
    TOOL(MTOOL_EXTRUDE_INDIV, N_("Extruda cada face separada, cada uma pela sua normal."),
         N_("Arraste a alça; cada face vira um bloco próprio."), -1, S_EXTRUDE),
    TOOL(MTOOL_EXTRUDE_CURSOR, N_("Extruda a seleção até o ponto clicado (sem seleção: cria um vértice ali)."),
         N_("Clique onde a extrusão deve chegar; clique de novo para continuar. Ctrl + botão direito faz o mesmo."), -1,
         S_EXTRUDE),
    TOOL(MTOOL_SMART_EXTRUDE, N_("Extruda as faces e resolve o encontro: para fora se funde com o que encosta, para dentro corta."),
         N_("Arraste a alça. Ao atravessar outra parte da malha, ela é cortada ou unida ao vivo (3ds Max)."), -1, S_EXTRUDE),
    TOOL(MTOOL_SPIN, N_("Gira a seleção em volta do cursor 3D criando faces, como num torno."),
         N_("Arraste um + do disco; os passos ficam na faixa da ferramenta em cima da vista."), -1, S_EXTRUDE),
    TOOL(MTOOL_PRESS_PULL, N_("Uma ferramenta que muda pela seleção: faces extrudam, arestas viram filete, vértices chanfro."),
         N_("Selecione e arraste a alça; a dica ao lado do mouse diz a ação (Plasticity / Fusion)."), -1, S_PRESSPULL),
    TOOL(MTOOL_INSET, N_("Cria uma borda de faces dentro das faces selecionadas."),
         N_("Arraste o anel para dentro. Durante o arraste: I individual, B borda, O para fora, Ctrl profundidade."),
         KM_MESH_INSET, S_INSET),
    OP(HSOP_BRIDGE, ICON_HS_BRIDGE, N_("Bridge de loops de arestas"),
       N_("Liga dois loops de arestas (ou os furos de duas faces) com um tubo de faces."),
       N_("Selecione os dois loops e clique. Cortes e torção em Ajustar última operação (F9)."), -1, S_BRIDGE),
    OP(HSOP_FILL, ICON_FACE_SEL, N_("Preencher"), N_("Cria uma face (ou aresta) com os vértices ou a borda selecionados."),
       N_("Selecione a borda do furo e clique."), KM_MESH_FILL, S_BRIDGE),
    OP(HSOP_GRID_FILL, ICON_HS_GRIDFILL, N_("Preenchimento em grade"), N_("Fecha um loop de arestas com uma grade de quads."),
       N_("Selecione o loop fechado e clique; colunas e deslocamento em F9."), -1, S_BRIDGE),
    TOOL(MTOOL_POLYBUILD, N_("Desenha a malha à mão: move vértices, extruda arestas e cria faces."),
         N_("Arraste um vértice ou aresta. Ctrl + clique cria face/vértice, Shift + clique apaga."), -1, S_POLYBUILD),
    // --- Cortar ---
    TOOL(MTOOL_LOOPCUT, N_("Corta um anel de arestas atravessando as faces."),
         N_("Passe o mouse para ver o anel, clique para cortar e arraste para deslizar. A roda muda os cortes."),
         KM_MESH_LOOPCUT, S_LOOPCUT),
    TOOL(MTOOL_OFFSET_LOOP, N_("Cria um loop de cada lado das arestas selecionadas."),
         N_("Selecione o loop e arraste para afastar os novos loops."), -1, S_LOOPCUT),
    OP(HSOP_RING_CONNECT, ICON_HS_LOOPCUT, N_("Conectar anel"), N_("Divide o anel das arestas selecionadas com cortes novos."),
       N_("Selecione arestas de um anel e clique; o número de cortes em F9."), -1, S_LOOPCUT),
    TOOL(MTOOL_KNIFE, N_("Corta as faces ponto a ponto por onde você clicar."),
         N_("Clique para marcar os pontos e Enter para cortar. Z corta através, C trava o ângulo, Esc cancela."),
         KM_MESH_KNIFE, S_KNIFE),
    TOOL(MTOOL_BISECT, N_("Corta as faces selecionadas por um plano desenhado como linha."),
         N_("Arraste uma linha na vista: o plano passa por ela, de frente para você."), -1, S_KNIFE),
    TOOL(MTOOL_MULTICUT, N_("Corta as faces ponto a ponto e insere loops, tudo numa ferramenta (Maya)."),
         N_("Clique em arestas, vértices ou faces; Enter ou botão direito termina. Encaixa a cada 1/4 (Shift: livre). "
            "Ctrl+clique: um loop inteiro; Ctrl+Shift+clique: no meio."), -1, S_MULTICUT),
    TOOL(MTOOL_CONNECT, N_("Liga a seleção com arestas novas: arestas pelo anel, vértices pela face."),
         N_("Selecione e arraste o anel: para os lados desliza, a roda muda os segmentos, Ctrl aperta."), -1, S_MULTICUT),
    OP(HSOP_SUBDIVIDE, ICON_HS_SUBDIV, N_("Subdividir"), N_("Divide as arestas selecionadas ao meio (quads viram grades)."),
       N_("Selecione e clique; cortes e suavidade em F9."), -1, S_SUBDIV),
    OP(HSOP_POKE, ICON_HS_POKE, N_("Furar faces (Poke)"), N_("Põe um vértice no meio de cada face, ligado aos cantos."),
       N_("Selecione faces e clique; o deslocamento do centro em F9."), -1, S_SUBDIV),
    OP(HSOP_CONNECT, ICON_VERTEX_SEL, N_("Conectar caminho de vértices"),
       N_("Liga os vértices selecionados com arestas cortando as faces entre eles."),
       N_("Selecione dois ou mais vértices na ordem e clique."), KM_MESH_CONNECT, S_SUBDIV),
    // --- Arestas e bordas ---
    TOOL(MTOOL_BEVEL, N_("Chanfra (arredonda) as arestas selecionadas."),
         N_("Arraste a alça. A roda muda os segmentos; P perfil, C limita a sobreposição, V só vértices."), KM_MESH_BEVEL,
         S_BEVEL),
    TOOL(MTOOL_REBEVEL, N_("Muda um bevel já feito: a largura, chanfro (1 segmento) ou filete (mais), Quad Chamfer."),
         N_("Selecione as faces do bevel e arraste a alça. A roda muda os segmentos, Q liga o Quad Chamfer."), -1, S_BEVEL),
    OP(HSOP_UNBEVEL, ICON_MT_UNBEVEL, N_("Desfazer bevel (Unchamfer)"),
       N_("Tira o bevel das faces selecionadas e devolve a quina viva (MESHmachine)."),
       N_("Selecione as faces do chanfro ou do filete e clique."), KM_MESH_UNBEVEL, S_BEVEL),
    { ET_MODAL, HSM_CREASE, ICON_HS_CREASE, N_("Crease das arestas"),
      N_("Endurece as arestas para a Subdivision Surface (a quina fica viva)."),
      N_("Selecione arestas, clique e mova o mouse: longe do centro aumenta. Ctrl de 0,1 em 0,1."), KM_MESH_CREASE,
      S_CREASE },
    { ET_MODAL, HSM_BWEIGHT, ICON_HS_BEVEL, N_("Peso de bevel das arestas"),
      N_("Diz quanto do modificador Bevel cada aresta recebe."),
      N_("Selecione arestas, clique e mova o mouse para o valor."), KM_MESH_BWEIGHT, S_CREASE },
    TOOL(MTOOL_EDGE_SLIDE, N_("Desliza as arestas selecionadas pelas faces vizinhas, sem mudar a forma."),
         N_("Arraste a alça. Atalho: G G. Durante o arraste: E uniforme, F inverte o lado."), -1, S_SLIDE),
    TOOL(MTOOL_VERT_SLIDE, N_("Desliza um vértice por uma das arestas ligadas a ele."),
         N_("Arraste na direção da aresta desejada."), -1, S_SLIDE),
    // --- Deformar ---
    TOOL(MTOOL_SMOOTH, N_("Suaviza a posição dos vértices selecionados (tira os calombos)."),
         N_("Arraste a alça para a direita; repetições na faixa da ferramenta."), -1, S_SMOOTH),
    TOOL(MTOOL_RANDOMIZE, N_("Desloca os vértices ao acaso, para quebrar a regularidade."),
         N_("Arraste a alça para a direita; semente e direção na faixa da ferramenta."), -1, S_SMOOTH),
    TOOL(MTOOL_SHRINK, N_("Move a seleção pelas normais: encolhe ou incha."),
         N_("Arraste a alça; Alt deixa a espessura não uniforme."), KM_MESH_SHRINK_FATTEN, S_SHRINK),
    TOOL(MTOOL_PUSH_PULL, N_("Aproxima ou afasta os vértices do centro da seleção."),
         N_("Arraste a alça para fora ou para dentro."), -1, S_SHRINK),
    TOOL(MTOOL_SHEAR, N_("Inclina a seleção na vista (cisalhamento)."),
         N_("Arraste uma das quatro barras em volta da seleção."), -1, S_SHEAR),
    TOOL(MTOOL_TO_SPHERE, N_("Arredonda a seleção até virar uma esfera."),
         N_("Arraste para a direita: mais longe, mais redondo."), -1, S_SHEAR),
    TOOL(MTOOL_FALLOFF_LINEAR, N_("Faz Mover, Rotacionar e Escalar agirem em degradê ao longo de uma linha (Modo)."),
         N_("Arraste na vista do começo (efeito inteiro) até o fim (nenhum); depois use G, R ou S."), -1, S_FALLOFF),
    TOOL(MTOOL_TWIST, N_("Torce a seleção em volta do eixo do falloff linear."),
         N_("Arraste o anel: o começo gira inteiro, o fim fica parado."), -1, S_FALLOFF),
    TOOL(MTOOL_TAPER, N_("Afunila a seleção ao longo do falloff linear."),
         N_("Arraste o anel: o começo escala inteiro, o fim fica igual."), -1, S_FALLOFF),
    OP(HSOP_LT_CIRCLE, ICON_HS_CIRCLE, N_("LoopTools: círculo"), N_("Põe cada loop selecionado num círculo regular."),
       N_("Selecione o loop e clique."), -1, S_LOOPTOOLS),
    OP(HSOP_LT_RELAX, ICON_LOOP, N_("LoopTools: relaxar"), N_("Alisa o loop selecionado sem encolhê-lo."),
       N_("Selecione o loop e clique."), -1, S_LOOPTOOLS),
    OP(HSOP_LT_SPACE, ICON_LOOP, N_("LoopTools: espaçar"), N_("Deixa os vértices do loop à mesma distância."),
       N_("Selecione o loop e clique."), -1, S_LOOPTOOLS),
    OP(HSOP_LT_FLATTEN, ICON_LOOP, N_("LoopTools: achatar"), N_("Põe os vértices selecionados num plano."),
       N_("Selecione e clique."), -1, S_LOOPTOOLS),
    OP(HSOP_EDGE_FLOW, ICON_LOOP, N_("Fluxo das arestas"), N_("Curva os loops selecionados seguindo os loops vizinhos."),
       N_("Selecione os loops e clique."), -1, S_LOOPTOOLS),
    // --- Limpar e juntar ---
    { ET_MERGE, 0, ICON_MERGE, N_("Mesclar"),
      N_("Junta os vértices selecionados num só: no centro, no cursor, no primeiro, no último ou por distância."),
      N_("Selecione e clique: o menu pergunta onde."), KM_MERGE_MENU, S_MERGE },
    { ET_MERGE, 1, ICON_MT_MERGE_DIST_LIVE, N_("Mesclar por distância (interativo)"),
      N_("Junta os vértices mais próximos que uma distância; a prévia mostra o que se junta."),
      N_("Clique e arraste para mudar a distância; clique confirma."), KM_MERGE_DISTANCE, S_MERGE },
    { ET_MERGE, 3, ICON_AUTOMERGE, N_("Auto Merge"), N_("Depois de mover, os vértices que ficam juntos se fundem"),
      N_("Clique para ligar ou desligar."), -1, S_MERGE },
    TOOL(MTOOL_CLOSE_HOLE, N_("Fecha um furo da malha passando o mouse sobre ele (Cinema 4D)."),
         N_("Passe o mouse sobre a borda aberta: a tampa aparece em laranja; clique para fechar. N-gon, triângulos ou "
            "grade de quads na faixa da ferramenta."), -1, S_CLOSE),
    TOOL(MTOOL_STITCH, N_("Costura duas bordas abertas soldando os vértices em pares."),
         N_("Arraste de uma borda até a outra; as ligações aparecem antes de soltar. Ctrl: solda no meio."), -1, S_CLOSE),
    TOOL(MTOOL_TARGET_WELD, N_("Junta um vértice (ou aresta) em outro arrastando um sobre o outro (Maya)."),
         N_("Arraste o vértice até o alvo e solte. Ctrl: junta no meio."), KM_TARGET_WELD, S_CLOSE),
    OP(HSOP_DISSOLVE_LIMITED, ICON_HS_DISSOLVE, N_("Dissolver limitado"),
       N_("Junta faces coplanares e apaga arestas retas, sem abrir furos."),
       N_("Selecione e clique; o ângulo em F9 (5° por padrão)."), -1, S_DISSOLVE),
    OP(HSOP_DISSOLVE_VERTS, ICON_HS_DISSOLVE, N_("Dissolver vértices"), N_("Apaga os vértices sem abrir furo na malha."),
       N_("Selecione vértices e clique."), -1, S_DISSOLVE),
    OP(HSOP_DISSOLVE_EDGES, ICON_HS_DISSOLVE, N_("Dissolver arestas"), N_("Apaga as arestas juntando as faces dos lados."),
       N_("Selecione arestas e clique."), -1, S_DISSOLVE),
    OP(HSOP_DISSOLVE_FACES, ICON_HS_DISSOLVE, N_("Dissolver faces"), N_("Junta as faces selecionadas numa só."),
       N_("Selecione faces vizinhas e clique."), -1, S_DISSOLVE),
    OP(HSOP_TRIS_TO_QUADS, ICON_FACE_SEL, N_("Triângulos em quads"), N_("Junta pares de triângulos em quads."),
       N_("Selecione e clique; os limites de ângulo em F9."), KM_MESH_TRIS_TO_QUADS, S_DISSOLVE),
    OP(HSOP_TRIANGULATE, ICON_FACE_SEL, N_("Triangular faces"), N_("Divide as faces selecionadas em triângulos."),
       N_("Selecione e clique."), KM_MESH_TRIANGULATE, S_DISSOLVE),
    TOOL(MTOOL_RIP_REGION, N_("Solta as faces de um lado da seleção e move as soltas."),
         N_("Arraste o anel para o lado que deve se soltar. Atalho: V."), KM_MESH_RIP, S_RIP),
    TOOL(MTOOL_RIP_EDGE, N_("Estende os vértices selecionados por uma aresta nova."),
         N_("Arraste o anel na direção da aresta mais próxima do mouse."), KM_MESH_RIP_EDGE, S_RIP),
    OP(HSOP_SPLIT, ICON_FACE_SEL, N_("Separar faces (Split)"), N_("Descola as faces selecionadas do resto (mesmo objeto)."),
       N_("Selecione faces e clique."), KM_MESH_SPLIT, S_RIP),
};

// The Object Mode "Modelagem" group.
static const EditToolEntry OBJECT[] = {
    { ET_BOOL, 0 /* BOOLTOOL_DIFFERENCE */, ICON_MT_BOOL_DIFF, N_("Booleano: diferença"),
      N_("Os objetos selecionados cortam o ativo e ficam como cortadores (não destrutivo)."),
      N_("Selecione os cortadores, depois o objeto a cortar (o ativo), e clique."), KM_BOOL_DIFFERENCE, S_OBJ_BOOL },
    { ET_BOOL, 1 /* BOOLTOOL_UNION */, ICON_MT_BOOL_UNION, N_("Booleano: união"),
      N_("Os objetos selecionados se somam ao ativo (não destrutivo)."),
      N_("Selecione as peças, por último a principal, e clique."), KM_BOOL_UNION, S_OBJ_BOOL },
    { ET_BOOL, 2 /* BOOLTOOL_INTERSECT */, ICON_MT_BOOL_INTERSECT, N_("Booleano: interseção"),
      N_("Fica só o que o ativo e os selecionados têm em comum (não destrutivo)."),
      N_("Selecione os objetos, por último o principal, e clique."), KM_BOOL_INTERSECT, S_OBJ_BOOL },
    { ET_BOXCUT, 0, ICON_MT_BOXCUT, N_("Corte desenhado (BoxCutter)"),
      N_("Desenha um retângulo, círculo ou polígono sobre a superfície e corta com a profundidade do mouse."),
      N_("Clique, arraste a forma na superfície e solte; mova o mouse para a profundidade e clique."), KM_BOXCUT,
      S_OBJ_BOOL },
    { ET_MODIFIER, MOD_MIRROR, ICON_MT_MOD_MIRROR, N_("Espelhar (modificador Mirror)"),
      N_("Espelha o objeto ativo no eixo X, sem duplicar a malha."), N_("Selecione o objeto e clique."), -1, S_OBJ_MODIFIER },
    { ET_MODIFIER, MOD_BEVEL, ICON_MT_MOD_BEVEL, N_("Bevel (modificador)"),
      N_("Chanfra as quinas do objeto ativo pelo ângulo, sem mudar a malha."), N_("Selecione o objeto e clique."), -1,
      S_OBJ_MODIFIER },
    { ET_MODIFIER, MOD_SOLIDIFY, ICON_MT_MOD_SOLIDIFY, N_("Solidificar (modificador)"), N_("Dá espessura às faces do objeto ativo."),
      N_("Selecione o objeto e clique."), -1, S_OBJ_MODIFIER },
    { ET_MODIFIER, MOD_ARRAY, ICON_MT_MOD_ARRAY, N_("Array (modificador)"), N_("Repete o objeto ativo em fila."),
      N_("Selecione o objeto e clique."), -1, S_OBJ_MODIFIER },
    { ET_MODIFIER, MOD_SUBSURF, ICON_MT_MOD_SUBSURF, N_("Subdivision Surface (modificador)"),
      N_("Suaviza o objeto ativo subdividindo as faces."), N_("Selecione o objeto e clique."), -1, S_OBJ_MODIFIER },
    { ET_MODIFIER, MOD_WEIGHTED_NORMAL, ICON_MT_MOD_WNORMAL, N_("Weighted Normal (modificador)"),
      N_("Normais pela área das faces grandes: superfícies planas limpas"), N_("Selecione o objeto e clique."), -1,
      S_OBJ_MODIFIER },
    { ET_OBJECTS, 0, ICON_MT_JOIN, N_("Unir objetos"), N_("Junta os objetos selecionados no ativo, num objeto só."),
      N_("Selecione os objetos, por último o que fica, e clique."), KM_JOIN, S_OBJ_JOIN },
    { ET_OBJECTS, 1, ICON_MT_MERGE_MESHES, N_("Mesclar malhas"), N_("Junta os objetos selecionados soldando as costuras, com prévia"),
      N_("Selecione os objetos e clique; arraste para a distância da solda."), KM_MERGE_MESHES, S_OBJ_JOIN },
};

_Static_assert(S_END <= ET_SLOT_MAX, "more toolbar slots than MeshToolState.slot_pick holds");

#define EDIT_COUNT ((int)(sizeof EDIT / sizeof EDIT[0]))
#define OBJECT_COUNT ((int)(sizeof OBJECT / sizeof OBJECT[0]))

int edit_toolbar_count(void) { return EDIT_COUNT; }
const EditToolEntry* edit_toolbar_entry(int i) { return i >= 0 && i < EDIT_COUNT ? &EDIT[i] : NULL; }
int object_toolbar_count(void) { return OBJECT_COUNT; }
const EditToolEntry* object_toolbar_entry(int i) { return i >= 0 && i < OBJECT_COUNT ? &OBJECT[i] : NULL; }

int edit_toolbar_slot_count(void) { return S_END; }
int edit_toolbar_slot_category(int slot) { return slot >= 0 && slot < S_END ? SLOT_CATEGORY[slot] : -1; }
bool edit_toolbar_slot_object(int slot) { return slot >= S_EDIT_END; }

int edit_toolbar_slot_first(int slot) {
    const EditToolEntry* t = slot >= S_EDIT_END ? OBJECT : EDIT;
    int n = slot >= S_EDIT_END ? OBJECT_COUNT : EDIT_COUNT;
    for (int i = 0; i < n; i++)
        if (t[i].slot == slot) return i;
    return -1;
}

const char* edit_toolbar_category_name(int c) {
    static const char* const names[ETC_COUNT] = { N_("Extrudar e criar"), N_("Cortar"), N_("Arestas e bordas"),
                                                  N_("Deformar"), N_("Limpar e juntar"), N_("Booleanos e cortes"),
                                                  N_("Modificadores rápidos"), N_("Unir e mesclar") };
    return c >= 0 && c < ETC_COUNT ? names[c] : "";
}

int edit_toolbar_find_tool(int mesh_tool) {
    for (int i = 0; i < EDIT_COUNT; i++)
        if (EDIT[i].kind == ET_TOOL && EDIT[i].what == mesh_tool) return i;
    return -1;
}

const char* edit_toolbar_label(const EditToolEntry* e) {
    if (!e) return "";
    if (e->kind == ET_TOOL) {
        const MeshToolInfo* ti = mesh_tool_info(e->what);
        return ti ? ti->label : "";
    }
    return e->label ? e->label : "";
}

int edit_toolbar_icon(const EditToolEntry* e) {
    if (!e) return 0;
    if (e->kind == ET_TOOL) {
        const MeshToolInfo* ti = mesh_tool_info(e->what);
        return ti ? ti->icon : 0;
    }
    // Operators and modal tools take the two-tone icon of their operation (MR-A), the same as in the menus.
    if (e->kind == ET_OP && icon_hs_op(e->what) != ICON_NONE) return icon_hs_op(e->what);
    if (e->kind == ET_MODAL && icon_hs_modal(e->what) != ICON_NONE) return icon_hs_modal(e->what);
    return e->icon;
}

bool edit_toolbar_object_default(int workspace_kind) {
    return workspace_kind == 0 /* WS_LAYOUT */ || workspace_kind == 5 /* WS_HARDSURFACE */ || workspace_kind == 7 /* WS_RETOPO */;
}
