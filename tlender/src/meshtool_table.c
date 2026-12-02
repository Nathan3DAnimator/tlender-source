// The Edit Mode tools of a mesh (app_meshtool.h): their icons, names, toolbar slots and gizmos, as Blender 5.1's
// EDIT_MESH toolbar (space_toolsystem_toolbar.py: the slots in its order, each tool's widget). No UI (also in the tests).
#include "app_meshtool.h"
#include "i18n.h"
#include "icons_raster.h"

static const MeshToolInfo TOOLS[MTOOL_COUNT] = {
    [MTOOL_EXTRUDE] = { ICON_TOOL_EXTRUDE, N_("Extrudar região"),
                     N_("Arraste o + para extrudar a seleção ao longo da normal (vértices viram arestas, arestas viram "
                        "faces)"), 0, MTG_EXTRUDE },
    [MTOOL_EXTRUDE_NORMALS] = { ICON_MT_EXTRUDE_NORMALS, N_("Extrudar ao longo das normais"),
                             N_("Arraste a alça para extrudar a região e empurrá-la pelas normais"), 0, MTG_HANDLE_NORMAL },
    [MTOOL_EXTRUDE_INDIV] = { ICON_MT_EXTRUDE_INDIV, N_("Extrudar individual"),
                           N_("Arraste a alça para extrudar cada face por si, pela sua normal"), 0, MTG_HANDLE_NORMAL },
    [MTOOL_EXTRUDE_CURSOR] = { ICON_MT_EXTRUDE_CURSOR, N_("Extrudar até o cursor"),
                            N_("Clique: a seleção é extrudada até o mouse (sem seleção: um vértice novo)"), 0, MTG_NONE },
    [MTOOL_INSET] = { ICON_HS_INSET, N_("Inset de faces"), N_("Arraste o anel para inserir faces dentro das selecionadas"), 1,
                   MTG_HANDLE_FREE },
    [MTOOL_BEVEL] = { ICON_HS_BEVEL, N_("Bevel"), N_("Arraste a alça para chanfrar as arestas selecionadas (a roda muda os "
                                                  "segmentos)"), 2, MTG_HANDLE_NORMAL },
    [MTOOL_LOOPCUT] = { ICON_HS_LOOPCUT, N_("Loop Cut"), N_("Passe o mouse para ver o anel; clique para cortar e arraste para "
                                                         "deslizar"), 3, MTG_EDGERING },
    [MTOOL_OFFSET_LOOP] = { ICON_MT_OFFSET_LOOP, N_("Corte de loop deslocado"),
                         N_("Arraste: um loop novo de cada lado das arestas selecionadas"), 3, MTG_NONE },
    [MTOOL_KNIFE] = { ICON_HS_KNIFE, N_("Faca"), N_("Clique para cortar ponto a ponto (Enter corta, Z através, C ângulo)"), 4,
                   MTG_NONE },
    [MTOOL_BISECT] = { ICON_HS_BISECT, N_("Bisseção"), N_("Arraste uma linha: as faces selecionadas são cortadas pelo plano "
                                                       "dela"), 4, MTG_NONE },
    [MTOOL_POLYBUILD] = { ICON_MT_POLYBUILD, N_("Poly Build"),
                       N_("Arraste um vértice para movê-lo ou uma aresta para extrudá-la; Ctrl+clique cria faces e "
                          "vértices, Shift+clique apaga"), 5, MTG_ELEMENT },
    [MTOOL_SPIN] = { ICON_HS_SPIN, N_("Girar (Spin)"), N_("Arraste um + do disco para girar a seleção em volta do cursor 3D, "
                                                       "criando faces"), 6, MTG_SPIN },
    [MTOOL_SMOOTH] = { ICON_MT_SMOOTH, N_("Suavizar"), N_("Arraste a alça para a direita para suavizar os vértices selecionados"),
                    7, MTG_HANDLE_NORMAL },
    [MTOOL_RANDOMIZE] = { ICON_MT_RANDOMIZE, N_("Aleatorizar"),
                       N_("Arraste a alça para a direita para deslocar os vértices ao acaso"), 7, MTG_HANDLE_NORMAL },
    [MTOOL_EDGE_SLIDE] = { ICON_HS_SLIDE, N_("Deslizar arestas"), N_("Arraste a alça para deslizar as arestas selecionadas"),
                        8, MTG_HANDLE_NORMAL },
    [MTOOL_VERT_SLIDE] = { ICON_MT_VERT_SLIDE, N_("Deslizar vértice"),
                        N_("Arraste o anel na direção de uma aresta para deslizar o vértice nela"), 8, MTG_HANDLE_FREE },
    [MTOOL_SHRINK] = { ICON_HS_SHRINK, N_("Encolher / inflar"), N_("Arraste a alça para mover a seleção pelas normais"), 9,
                    MTG_HANDLE_NORMAL },
    [MTOOL_PUSH_PULL] = { ICON_MT_PUSH_PULL, N_("Empurrar / puxar"),
                       N_("Arraste a alça para aproximar ou afastar os vértices do centro"), 9, MTG_HANDLE_NORMAL },
    [MTOOL_SHEAR] = { ICON_MT_SHEAR, N_("Cisalhar"), N_("Arraste uma das barras para cisalhar a seleção na vista"), 10,
                   MTG_SHEAR },
    [MTOOL_TO_SPHERE] = { ICON_MT_TO_SPHERE, N_("Para esfera"), N_("Arraste para a direita: a seleção vira uma esfera"), 10,
                       MTG_NONE },
    [MTOOL_RIP_REGION] = { ICON_HS_RIP, N_("Rasgar região"), N_("Arraste o anel: as faces do lado do mouse se soltam e "
                                                             "seguem o mouse"), 11, MTG_HANDLE_FREE },
    [MTOOL_RIP_EDGE] = { ICON_MT_RIP_EDGE, N_("Rasgar aresta"),
                      N_("Arraste o anel: os vértices se estendem pela aresta mais próxima do mouse (Alt+D)"), 11,
                      MTG_HANDLE_FREE },
    // MR-C: the cut and topology tools of the market (app_mrcut.c)
    [MTOOL_MULTICUT] = { ICON_MT_MULTICUT, N_("Multi-Cut"),
                      N_("Corta faces ponto a ponto: clique em arestas, vértices ou dentro das faces, Enter ou clique "
                         "direito termina. Encaixa a cada 1/4 da aresta (Shift: livre). Ctrl+clique insere um loop "
                         "inteiro, Ctrl+Shift+clique no meio. Clicar só vértices liga os vértices (Connect)"),
                      4, MTG_NONE },
    [MTOOL_CONNECT] = { ICON_MT_CONNECT, N_("Connect"),
                     N_("Liga a seleção: arestas ganham arestas novas entre elas (pelo anel), vértices de uma face são "
                        "ligados por ela. Arraste o anel: para os lados desliza, a roda muda os segmentos, Ctrl: pinça"),
                     4, MTG_HANDLE_FREE },
    [MTOOL_SMART_EXTRUDE] = { ICON_MT_SMART_EXTRUDE, N_("Smart Extrude"),
                           N_("Arraste a alça para extrudar as faces: para fora se funde com o que encosta, para dentro "
                              "corta o que atravessa (um booleano na extrusão), ao vivo"),
                           0, MTG_HANDLE_NORMAL },
    [MTOOL_CLOSE_HOLE] = { ICON_MT_CLOSE_HOLE, N_("Fechar furo"),
                        N_("Passe o mouse sobre um furo (borda aberta): a tampa aparece em destaque; clique para fechar. "
                           "N-gon, leque de triângulos ou grade de quads na faixa da ferramenta"),
                        MTOOL_GROUP_JOIN, MTG_NONE },
    [MTOOL_STITCH] = { ICON_MT_STITCH, N_("Costurar bordas"),
                    N_("Arraste de uma borda aberta até outra: os vértices pareados se soldam no destino (Ctrl: no "
                       "meio). As ligações aparecem antes de soltar"),
                    MTOOL_GROUP_JOIN, MTG_NONE },
    [MTOOL_TARGET_WELD] = { ICON_MT_TARGET_WELD, N_("Solda no alvo"),
                         N_("Arraste um vértice sobre outro (ou uma aresta sobre outra) e solte para juntá-los no alvo "
                            "(Ctrl: no meio)"),
                         MTOOL_GROUP_JOIN, MTG_NONE },
    // MR-D (chamfers and deformation)
    [MTOOL_PRESS_PULL] = { ICON_MT_PRESS_PULL, N_("Press Pull"),
                           N_("Uma ferramenta que muda pela seleção: faces = extrudar pela normal, arestas = filete, "
                              "vértices = chanfro de vértice. Arraste a alça (a dica mostra a ação)"), 0, MTG_HANDLE_NORMAL },
    [MTOOL_REBEVEL] = { ICON_MT_FILLET, N_("Mudar bevel"),
                        N_("Selecione as faces de um bevel já feito e arraste a alça: muda a largura (a roda muda os "
                           "segmentos: 1 = chanfro, mais = filete; Q = Quad Chamfer)"), 2, MTG_HANDLE_NORMAL },
    [MTOOL_FALLOFF_LINEAR] = { ICON_MT_FALLOFF_LINEAR, N_("Falloff linear"),
                               N_("Arraste na vista do começo (efeito inteiro) ao fim (nenhum): Mover, Rotacionar e Escalar "
                                  "passam a agir em degradê"), 10, MTG_NONE },
    [MTOOL_TWIST] = { ICON_MT_TWIST, N_("Twist (torcer)"),
                      N_("Arraste o anel: gira em torno do eixo do falloff linear, inteiro no começo e nada no fim"), 10,
                      MTG_HANDLE_FREE },
    [MTOOL_TAPER] = { ICON_MT_TAPER, N_("Taper (afunilar)"),
                      N_("Arraste o anel: escala de través do falloff linear, inteiro no começo e nada no fim"), 10,
                      MTG_HANDLE_FREE },
};

const MeshToolInfo* mesh_tool_info(int tool) { return tool > MTOOL_NONE && tool < MTOOL_COUNT ? &TOOLS[tool] : NULL; }
