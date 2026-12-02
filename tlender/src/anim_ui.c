// The animator's tools by workflow stage (anim_ui.h): the table the animation bars draw from, the stage the animator is
// in, the layout check and the record of what each bar drew.
#include "anim_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "icons.h"
#include "keymap.h"

#define T(id, bar, stage, kind, freq, icon, action, name, what, how) \
    { id, bar, -1, stage, kind, freq, icon, action, name, what, how }
#define TF(id, bar, fb, stage, kind, freq, icon, action, name, what, how) \
    { id, bar, fb, stage, kind, freq, icon, action, name, what, how }

// The order here is the order on the bars. Rare tools (frequent = false) go to their group's flyout (▾).
static const AnimUiTool k_tools[] = {
    // --- Animation Timeline: the header (stage chooser and the animator's pie) ---
    T("anim.pie", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_PIE, KM_ANIM_PIE, N_("Menu do animador"),
      N_("Um menu de pizza com o que o animador mais usa: inserir key, tipo de key, interpolação, tangentes, copiar e colar "
         "pose, espelhar a pose e selecionar o lado oposto."),
      N_("Aperte o atalho com o mouse na vista ou num editor de animação, aponte e solte; um toque rápido deixa o menu aberto "
         "para clicar (no celular, toque neste botão).")),

    // --- Block: poses, keys, the pose library, mirroring ---
    T("block.char_tools", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_ARMATURE, -1, N_("Ferramentas de personagem"),
      N_("Liga as ferramentas de pose e movimento: pose por arrasto, travas no tempo, Motion Check e retarget. As keys e as "
         "curvas que você já tem não mudam."),
      N_("Clique e confirme. Para desligar: menu ▾ do Bloquear ou Preferências > Animação.")),
    T("block.pose_drag", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_HAND, -1, N_("Pose por arrasto"),
      N_("Arraste mão, pé, quadril ou cabeça na vista e o corpo acompanha; o resultado são keys comuns nos controles do rig."),
      N_("No Modo Pose de um personagem: ligue e arraste as alças coloridas; Alt + clique prende um membro no lugar.")),
    T("block.pose_copy", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_POSE_COPY, KM_POSE_COPY, N_("Copiar pose"),
      N_("Guarda a pose dos ossos selecionados para colar em outro quadro ou no outro lado."),
      N_("No Modo Pose, selecione os ossos e clique.")),
    T("block.pose_paste", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_POSE_PASTE, KM_POSE_PASTE, N_("Colar pose"),
      N_("Põe a pose copiada nos mesmos ossos (só nos selecionados, quando há seleção)."),
      N_("Copie antes; com o Auto Key ligado a pose vira key no quadro atual.")),
    T("block.pose_paste_mirror", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_POSE_PASTE_MIRROR, KM_POSE_PASTE_FLIPPED,
      N_("Colar pose espelhada"), N_("Cola a pose copiada no lado oposto do personagem (.L ↔ .R)."),
      N_("Copie a pose de um lado e clique para pôr o espelho dela no outro.")),
    T("block.poselib", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_POSE_LIB, -1, N_("Biblioteca de poses"),
      N_("As poses guardadas, com miniaturas: um clique aplica a pose (ou espelhada), Guardar pose cria uma nova."),
      N_("Abre numa janela flutuante; arraste a mistura para aplicar só uma parte da pose.")),
    T("block.key_keyframe", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_KT_KEYFRAME, -1, N_("Key: keyframe"),
      N_("Marca as keys como Keyframe (as poses principais, em branco)."),
      N_("Clique: as keys selecionadas (ou as do quadro atual) ganham o tipo; Shift + clique seleciona as keys deste tipo.")),
    T("block.key_breakdown", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_KT_BREAKDOWN, -1, N_("Key: breakdown"),
      N_("Marca as keys como Breakdown (as poses de passagem entre as principais, em azul claro)."),
      N_("Clique: as keys selecionadas (ou as do quadro atual) ganham o tipo; Shift + clique seleciona as keys deste tipo.")),
    T("block.key_extreme", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_KT_EXTREME, -1, N_("Key: extremo"),
      N_("Marca as keys como Extremo (o ponto mais longe de um movimento, em rosa)."),
      N_("Clique: as keys selecionadas (ou as do quadro atual) ganham o tipo; Shift + clique seleciona as keys deste tipo.")),
    T("block.key_hold", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, false, ICON_AN_KT_MOVING_HOLD, -1, N_("Key: hold em movimento"),
      N_("Marca as keys como Hold em movimento (a pose quase parada que segura um momento, em cinza escuro)."),
      N_("Escolha no menu ▾: as keys selecionadas (ou as do quadro atual) ganham o tipo.")),
    T("block.key_jitter", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, false, ICON_AN_KT_JITTER, -1, N_("Key: tremor"),
      N_("Marca as keys como Tremor (jitter: keys pequenas de vibração, em verde)."),
      N_("Escolha no menu ▾: as keys selecionadas (ou as do quadro atual) ganham o tipo.")),
    T("block.steps", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, false, ICON_ATL_STEPS, -1, N_("Keys a cada N quadros"),
      N_("Grava keys de N em N quadros no intervalo de reprodução e tira as outras (bom para passar uma animação para o blocking)."),
      N_("Ajuste N e Degraus no menu ▾ e clique.")),
    T("block.mirror_anim", ABAR_ANIM_TIMELINE, ASTAGE_BLOCK, ATK_TOOL, false, ICON_AN_MIRROR_ANIM, -1, N_("Espelhar animação"),
      N_("A action ativa troca os lados .L ↔ .R, com meio ciclo de atraso opcional (um passo de caminhada vira o do outro pé)."),
      N_("Escolha no menu ▾: abre as opções antes de aplicar.")),

    // --- Spline: tween, interpolation, tangents, overlap, stagger ---
    TF("spline.blend", ABAR_ANIM_TIMELINE, ABAR_GRAPH, ASTAGE_SPLINE, ATK_TOOL, true, ICON_AN_TWEEN, -1, N_("Mistura (tween)"),
       N_("Leva as keys selecionadas (ou as do quadro atual) entre as vizinhas, para o padrão, empurra, faz ease ou desloca "
          "no tempo, conforme o modo à esquerda."),
       N_("Arraste na barra: a vista mostra a porcentagem e o modo; digite um número para o valor exato; Ctrl: passos de 10%; "
          "Esc ou botão direito cancela; botão direito na barra parada pede o valor exato.")),
    T("spline.interp", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, true, ICON_AN_IP_BEZIER, KM_AE_INTERP_MENU, N_("Interpolação"),
      N_("Como a curva vai de uma key à próxima: Constante (blocking em degraus), Linear ou Bézier (spline)."),
      N_("Clique e escolha: vale para as keys selecionadas (ou as do quadro atual).")),
    T("spline.handles", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, true, ICON_AN_HD_AUTO_CLAMPED, KM_AE_HANDLE_MENU, N_("Tangentes"),
      N_("O tipo das alças das keys: Auto clamped (sem passar do valor), Auto, Vetor, Alinhada ou Livre."),
      N_("Clique e escolha: vale para as keys selecionadas (ou as do quadro atual).")),
    T("spline.smart_key", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, true, ICON_ATL_SMART_KEY, KM_ATL_SMART_KEY, N_("Smart key"),
      N_("Uma key no quadro atual em cada curva animada sem mudar o formato da curva."),
      N_("Vá ao quadro e clique (ou o atalho com o mouse na linha do tempo).")),
    T("spline.overlap", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, true, ICON_ATL_OVERLAP, -1, N_("Overlap"),
      N_("Follow-through: a rotação de cada osso da cadeia atrasa N quadros em relação ao pai (caudas, cabelo, antenas)."),
      N_("Selecione a cadeia no Modo Pose e clique; os quadros por osso ficam no menu ▾.")),
    T("spline.stagger", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, true, ICON_ATL_STAGGER, -1, N_("Escalonar"),
      N_("Cada alvo selecionado (objeto ou osso) começa N quadros depois do anterior, para o movimento não sair junto."),
      N_("Selecione os alvos na ordem e clique; os quadros por alvo e o ciclo ficam no menu ▾.")),
    T("spline.inb_add", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, false, ICON_ATL_INB_ADD, KM_ATL_INBETWEEN_ADD,
      N_("Inserir intervalo"), N_("As keys depois do quadro atual andam N quadros para frente (mais tempo para a ação)."),
      N_("Vá ao quadro e escolha no menu ▾ (ou o atalho na linha do tempo).")),
    T("spline.inb_remove", ABAR_ANIM_TIMELINE, ASTAGE_SPLINE, ATK_TOOL, false, ICON_ATL_INB_REMOVE, KM_ATL_INBETWEEN_REMOVE,
      N_("Remover intervalo"), N_("As keys depois do quadro atual voltam N quadros (só onde os quadros estão livres)."),
      N_("Vá ao quadro e escolha no menu ▾ (ou o atalho na linha do tempo).")),

    // --- Polish: nudge, reduce, smooth, retime, Motion Check ---
    T("polish.nudge_l", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_ATL_NUDGE_L, KM_ATL_NUDGE_LEFT, N_("Empurrar para trás"),
      N_("As keys selecionadas (ou as do quadro atual) vão N quadros para trás: acerta o timing sem arrastar."),
      N_("Clique (ou o atalho com o mouse na linha do tempo); o número ao lado é N.")),
    T("polish.nudge_r", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_ATL_NUDGE_R, KM_ATL_NUDGE_RIGHT, N_("Empurrar para frente"),
      N_("As keys selecionadas (ou as do quadro atual) vão N quadros para frente: acerta o timing sem arrastar."),
      N_("Clique (ou o atalho com o mouse na linha do tempo); o número ao lado é N.")),
    T("polish.reduce", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_ATL_REDUCE, -1, N_("Redutor de keys"),
      N_("Tira as keys que a curva pode perder ficando dentro da tolerância (mocap e bakes ficam editáveis)."),
      N_("Clique; a tolerância e o \"só selecionadas\" ficam no menu ▾.")),
    T("polish.smooth", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_MT_SMOOTH, -1, N_("Suavizar keys"),
      N_("Cada key selecionada (ou do quadro atual) vai em direção à média das vizinhas: tira tremidos e picos."),
      N_("Clique de novo para suavizar mais; a força fica no menu ▾.")),
    T("polish.retime", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_ATL_RETIME, -1, N_("Retime"),
      N_("A faixa das keys selecionadas cresce (ou encolhe, negativo) N quadros; as keys depois acompanham."),
      N_("Selecione as keys do trecho e clique; os quadros e o ripple ficam no menu ▾.")),
    T("polish.motion_check", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, true, ICON_CHECK, -1, N_("Motion Check"),
      N_("Procura problemas no movimento do personagem: pé deslizando, junta fora do limite, salto de rotação, penetração "
         "no chão."),
      N_("Clique: a lista abre com os problemas; um clique vai ao quadro, Corrigir grava keys numa camada à parte.")),
    T("polish.euler", ABAR_ANIM_TIMELINE, ASTAGE_POLISH, ATK_TOOL, false, ICON_ATL_EULER, -1, N_("Filtro de Euler"),
      N_("Tira os saltos de 360° das rotações (o osso que gira ao contrário entre duas keys)."),
      N_("Escolha no menu ▾: vale para as curvas de rotação mostradas.")),

    // --- View: what helps to see ---
    T("view.onion", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_ONION, -1, N_("Onion skin"),
      N_("Fantasmas da pose antes e depois do quadro atual: mostra o espaçamento."), N_("Clique para ligar ou desligar.")),
    T("view.paths", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_MOTION_PATH, -1, N_("Caminhos de movimento"),
      N_("A trilha de cada osso ou objeto selecionado ao longo do tempo: mostra os arcos."), N_("Clique para ligar ou desligar.")),
    // AN-D: visualization and physics help (ui_anim_visual.c)
    T("view.drawover", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_AN_DRAWOVER, -1, N_("Desenho 2D sobre a vista"),
      N_("Lápis, setas e texto desenhados por quadro sobre a vista, com onion dos desenhos (como o Blue Pencil e o SyncSketch)."),
      N_("Clique e desenhe na vista; clique de novo para sair do desenho. Os desenhos podem sair no playblast.")),
    T("view.arc", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_AN_ARC, -1, N_("Rastreador de arcos"),
      N_("A trilha de um ponto qualquer da malha (nariz, ponta do dedo), uma marca por quadro: mostra se o arco está limpo."),
      N_("Clique para ligar e depois clique no ponto da malha.")),
    T("view.spacing", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_AN_SPACING, -1, N_("Gráfico de espaçamento"),
      N_("Os quadros entre as keys selecionadas como marcas numa régua, como no papel do animador."),
      N_("Selecione duas keys e arraste as marcas para mudar o espaçamento (ease in / out).")),
    T("view.physics", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_AN_COM, -1, N_("Ajuda de física"),
      N_("Centro de massa, a base de apoio e a parábola certa dos saltos (como o Cascadeur), para conferir o peso."),
      N_("Clique para ligar; as opções ficam em Sobreposições.")),
    T("view.pivot", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_OPTION, true, ICON_AN_TEMP_PIVOT, -1, N_("Pivô temporário"),
      N_("Gira e escala em volta do cursor 3D, posto na seleção, sem mexer no rig."),
      N_("Clique, mova o cursor 3D se quiser e gire; clique de novo para voltar o pivô de antes.")),
    T("view.locator", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, false, ICON_AN_LOCATOR, -1, N_("Locator"),
      N_("O osso ativo (ou objeto) passa a seguir um locator assado no mundo em todo o intervalo (troca de espaço temporária)."),
      N_("Escolha no menu ▾, anime o locator e use Assar de volta.")),
    T("view.aim", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, false, ICON_AN_AIM_LOCATOR, -1, N_("Locator de mira"),
      N_("O osso ativo aponta (eixo Y) para um locator assado à frente dele."),
      N_("Escolha no menu ▾, mova o locator e use Assar de volta.")),
    T("view.loc_bake", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, false, ICON_LOC_BAKE, -1, N_("Assar de volta"),
      N_("Grava o movimento final nas keys do próprio alvo e apaga o locator e a restrição."),
      N_("Escolha no menu ▾ depois de animar com o locator.")),
    // AN-C: spaces and world transforms (app_animspace.c)
    T("space.switch", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_SPACE_SWITCH, -1, N_("Trocar espaço sem pulo"),
      N_("Escolhe o espaço que o controle segue (pai, mundo, raiz, quadril, outro controle, objeto); as keys são compensadas e a pose no mundo não muda."),
      N_("Selecione o controle, clique e escolha o espaço. O intervalo fica nas opções ▾.")),
    T("space.temp", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_TEMP_SPACE, -1, N_("Espaço temporário"),
      N_("O controle passa a seguir um locator no mundo (ou no outro controle selecionado), para animar num espaço que o rig não tem."),
      N_("Clique, anime o locator e clique de novo para assar de volta no controle.")),
    T("space.copy", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_COPY_WORLD, -1, N_("Copiar no mundo"),
      N_("Copia onde o controle ativo está no mundo (no quadro atual ou no intervalo inteiro)."),
      N_("Selecione o controle e clique; depois use Colar no mundo.")),
    T("space.paste", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_PASTE_WORLD, -1, N_("Colar no mundo"),
      N_("Leva o controle ativo ao lugar copiado, no quadro ou no intervalo (todo quadro ou só nas keys)."),
      N_("Passe o mouse para ver a trilha do resultado e clique.")),
    T("space.paste_mirror", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_POSE_MIRROR, -1, N_("Colar no mundo espelhado"),
      N_("Cola a transformação copiada no lado oposto do X do personagem."), N_("Copie de um lado, selecione o controle do outro e clique.")),
    T("space.sticky", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_STICKY, -1, N_("Travar no mundo (sticky)"),
      N_("O controle fica parado no mundo no intervalo enquanto o corpo se mexe (pé no chão, mão na mesa), com entrada e saída suaves."),
      N_("Passe o mouse para ver a trilha e clique. Entrada e saída nas opções ▾.")),
    T("space.smart_bake", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_SMART_BAKE, -1, N_("Smart bake"),
      N_("As restrições do controle viram keys só nos quadros que já tinham key (ou a cada N quadros), em vez de uma por quadro."),
      N_("Selecione o controle com restrições e clique.")),
    T("space.keying", ABAR_ANIM_TIMELINE, ASTAGE_VIEW, ATK_TOOL, true, ICON_AN_KEYING_GROUP, -1, N_("Grupos de keys"),
      N_("Conjuntos de controles que levam key juntos (MotionBuilder): uma key em um membro põe key em todos."),
      N_("Selecione os controles, dê um nome e crie o grupo; depois é só pôr key em qualquer membro.")),

    // --- Review: markers and playblast ---
    T("review.marker", ABAR_ANIM_TIMELINE, ASTAGE_REVIEW, ATK_TOOL, true, ICON_MARKER, KM_TL_MARKER_ADD, N_("Marcador"),
      N_("Um marcador no quadro atual para todos os personagens."), N_("Vá ao quadro e clique.")),
    T("review.marker_char", ABAR_ANIM_TIMELINE, ASTAGE_REVIEW, ATK_TOOL, true, ICON_MARKER_CHAR, -1, N_("Marcador do personagem"),
      N_("Um marcador no quadro atual só do personagem ativo (verde)."), N_("Selecione o personagem, vá ao quadro e clique.")),
    T("review.marker_filter", ABAR_ANIM_TIMELINE, ASTAGE_REVIEW, ATK_OPTION, true, ICON_AN_MARKER_FILTER, -1, N_("Só do personagem"),
      N_("Mostra só os marcadores gerais e os do personagem ativo."), N_("Clique para ligar ou desligar.")),
    T("review.playblast", ABAR_ANIM_TIMELINE, ASTAGE_REVIEW, ATK_TOOL, true, ICON_PLAYBLAST, -1, N_("Playblast"),
      N_("Grava a vista (sem overlays) em vídeo ou imagens no caminho da Saída, para assistir no ritmo certo."),
      N_("Clique, confira o formato e Gravar; Esc cancela.")),

    // --- Graph Editor's header (its own view options and the curve buffer) ---
    T("graph.normalize", ABAR_GRAPH, ASTAGE_SPLINE, ATK_OPTION, true, ICON_EDITOR_GRAPH, -1, N_("Normalizar"),
      N_("Cada curva mostrada em -1..1 (a faixa dela, centrada): compara o timing de canais com valores diferentes."),
      N_("Ligue; Auto recalcula depois de cada edição.")),
    T("graph.handles_show", ABAR_GRAPH, ASTAGE_SPLINE, ATK_OPTION, true, ICON_AN_HD_ALIGNED, -1, N_("Mostrar alças"),
      N_("Mostra as alças das keys no gráfico."), N_("Clique para ligar ou desligar.")),
    T("graph.pivot", ABAR_GRAPH, ASTAGE_SPLINE, ATK_OPTION, true, ICON_PIVOT_MEDIAN, -1, N_("Pivô do gráfico"),
      N_("O ponto em volta do qual o Girar (R) e o Escalar (S) agem: o centro da seleção, o quadro atual no valor 0 ou cada key."),
      N_("Escolha antes de girar ou escalar.")),
    T("graph.only_sel_curves", ABAR_GRAPH, ASTAGE_SPLINE, ATK_OPTION, true, ICON_EYE_OPEN, -1, N_("Só curvas selecionadas"),
      N_("Mostra no gráfico só as curvas selecionadas; sem nenhuma selecionada, mostra todas."), N_("Clique para ligar ou desligar.")),
    T("graph.buffer_store", ABAR_GRAPH, ASTAGE_SPLINE, ATK_TOOL, true, ICON_FILE_SAVE, -1, N_("Guardar buffer"),
      N_("Guarda uma cópia das curvas selecionadas (buffer curves do Maya), mostrada em cinza para comparar."),
      N_("Clique antes de mexer; Trocar buffer volta.")),
    T("graph.buffer_swap", ABAR_GRAPH, ASTAGE_SPLINE, ATK_TOOL, true, ICON_LOOP, -1, N_("Trocar buffer"),
      N_("Troca as curvas atuais pelas guardadas no buffer (de novo: volta)."), N_("Clique para comparar o antes e o depois.")),

    // --- Dope Sheet's header ---
    T("ds.mode", ABAR_DOPESHEET, ASTAGE_BLOCK, ATK_OPTION, true, ICON_EDITOR_DOPESHEET, -1, N_("Modo do Dope Sheet"),
      N_("Dope Sheet (tudo), Editor de action (a action do objeto ativo) ou Editor de shape keys."), N_("Escolha na lista.")),
    T("ds.only_sel", ABAR_DOPESHEET, ASTAGE_BLOCK, ATK_OPTION, true, ICON_SELECT_ON, -1, N_("Só selecionados"),
      N_("Mostra só as keys dos objetos e ossos selecionados."), N_("Clique para ligar ou desligar.")),
    T("ds.all_layers", ABAR_DOPESHEET, ASTAGE_BLOCK, ATK_OPTION, true, ICON_ANIM_LAYERS, -1, N_("Todas as camadas"),
      N_("Mostra as keys de todas as camadas (desligado: só a camada ativa)."), N_("Clique para ligar ou desligar.")),

    // --- NLA's header ---
    T("nla.push_down", ABAR_NLA, ASTAGE_POLISH, ATK_TOOL, true, ICON_TRIA_DOWN, -1, N_("Empurrar para baixo"),
      N_("A action da camada ativa do objeto vira uma strip numa faixa nova no topo da pilha."),
      N_("Termine a action e clique; ela continua tocando como strip.")),
    T("nla.track_add", ABAR_NLA, ASTAGE_POLISH, ATK_TOOL, true, ICON_ADD, -1, N_("Nova faixa"),
      N_("Uma faixa vazia no topo da pilha do objeto ativo."), N_("Clique e ponha strips nela.")),
    T("nla.strip_add", ABAR_NLA, ASTAGE_POLISH, ATK_TOOL, true, ICON_FILM, -1, N_("Nova strip"),
      N_("Uma strip de uma action no quadro atual, na faixa ativa."), N_("Clique e escolha a action.")),
    T("nla.only_sel", ABAR_NLA, ASTAGE_POLISH, ATK_OPTION, true, ICON_SELECT_ON, -1, N_("Só selecionados"),
      N_("Mostra só as faixas dos objetos selecionados."), N_("Clique para ligar ou desligar.")),
    T("nla.frame_all", ABAR_NLA, ASTAGE_POLISH, ATK_OPTION, true, ICON_VIEW_SELECTED, -1, N_("Enquadrar strips"),
      N_("Enquadra todas as strips na largura do editor."), N_("Clique.")),

    // --- The animator's pie (also reaches the tools above: key type, interpolation, tangents, copy and paste) ---
    T("pie.insert_key", ABAR_PIE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_KEY_INSERT, KM_POSE_INSERT_KEY, N_("Inserir key"),
      N_("Uma key no quadro atual nos ossos ou objetos selecionados."), N_("No menu de pizza, aponte e solte.")),
    T("pie.flip_pose", ABAR_PIE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_AN_POSE_MIRROR, -1, N_("Espelhar pose"),
      N_("Troca os lados da pose: cada osso selecionado e o espelho dele ficam com a pose espelhada do outro."),
      N_("No Modo Pose, selecione um lado (ou os dois) e escolha no menu de pizza.")),
    T("pie.select_mirror", ABAR_PIE, ASTAGE_BLOCK, ATK_TOOL, true, ICON_SELECT_ON, KM_POSE_SELECT_MIRROR,
      N_("Selecionar o lado oposto"), N_("A seleção passa para os ossos do outro lado (.L ↔ .R)."),
      N_("No Modo Pose, escolha no menu de pizza.")),
};
#undef T
#undef TF

#define TOOL_COUNT ((int)(sizeof k_tools / sizeof k_tools[0]))

int anim_ui_tool_count(void) { return TOOL_COUNT; }
const AnimUiTool* anim_ui_tool(int i) { return i >= 0 && i < TOOL_COUNT ? &k_tools[i] : NULL; }

int anim_ui_index(const char* id) {
    if (!id) return -1;
    for (int i = 0; i < TOOL_COUNT; i++)
        if (strcmp(k_tools[i].id, id) == 0) return i;
    return -1;
}

const AnimUiTool* anim_ui_find(const char* id) { return anim_ui_tool(anim_ui_index(id)); }

const char* anim_ui_stage_name(int stage) {
    static const char* names[ASTAGE_COUNT] = { N_("Bloquear"), N_("Spline"), N_("Polir"), N_("Vista"), N_("Revisar") };
    return stage >= 0 && stage < ASTAGE_COUNT ? names[stage] : "";
}

const char* anim_ui_stage_hint(int stage) {
    static const char* hints[ASTAGE_COUNT] = {
        N_("poses principais com keys em degraus: copiar e colar pose, biblioteca, tipos de key, espelhar"),
        N_("o movimento entre as poses: mistura (tween), interpolação, tangentes, overlap, escalonar"),
        N_("os detalhes: empurrar keys, redutor, suavizar, retime, Motion Check"),
        N_("o que ajuda a ver: onion skin, caminhos, pivô, locators"),
        N_("marcadores e playblast"),
    };
    return stage >= 0 && stage < ASTAGE_COUNT ? hints[stage] : "";
}

#define RGBA(r, g, b) ((unsigned)(r) | ((unsigned)(g) << 8) | ((unsigned)(b) << 16) | 0xFF000000u)
unsigned anim_ui_stage_color(int stage) {
    static const unsigned col[ASTAGE_COUNT] = {
        RGBA(98, 196, 112),  // block: green
        RGBA(166, 132, 236), // spline: violet
        RGBA(236, 152, 70),  // polish: orange
        RGBA(70, 196, 196),  // view: teal
        RGBA(226, 196, 74),  // review: yellow
    };
    return stage >= 0 && stage < ASTAGE_COUNT ? col[stage] : RGBA(200, 200, 200);
}

const char* anim_ui_bar_name(int bar) {
    static const char* names[ABAR_COUNT] = { N_("Linha do tempo de animação"), N_("Editor de gráficos"), N_("Dope Sheet"),
                                             N_("NLA"), N_("Menu do animador") };
    return bar >= 0 && bar < ABAR_COUNT ? names[bar] : "";
}

static int s_stage = ASTAGE_BLOCK;

int anim_ui_stage(void) { return s_stage; }

void anim_ui_set_stage(int stage) {
    if (stage >= 0 && stage < ASTAGE_WORK_COUNT) s_stage = stage;
}

void anim_ui_used(const char* id) {
    const AnimUiTool* t = anim_ui_find(id);
    if (t && t->kind == ATK_TOOL) anim_ui_set_stage(t->stage);
}

// --- Layout check ----------------------------------------------------------------------------------------------------

static void errf(char* err, size_t cap, int* n, const char* fmt, const char* a, const char* b) {
    (*n)++;
    if (!err || !cap) return;
    size_t len = strlen(err);
    if (len + 2 >= cap) return;
    snprintf(err + len, cap - len, fmt, a, b ? b : "");
    len = strlen(err);
    if (len + 1 < cap) {
        err[len] = '\n';
        err[len + 1] = '\0';
    }
}

static const char* stage_prefix(int stage) {
    static const char* p[ASTAGE_COUNT] = { "block.", "spline.", "polish.", "view.", "review." };
    return stage >= 0 && stage < ASTAGE_COUNT ? p[stage] : "";
}

int anim_ui_layout_check(char* err, size_t cap) {
    int n = 0;
    if (err && cap) err[0] = '\0';
    int sight[ASTAGE_COUNT] = { 0 };
    for (int i = 0; i < TOOL_COUNT; i++) {
        const AnimUiTool* t = &k_tools[i];
        if (!t->id || !t->id[0]) {
            errf(err, cap, &n, "ferramenta %s sem id%s", "?", NULL);
            continue;
        }
        if (t->bar < 0 || t->bar >= ABAR_COUNT) errf(err, cap, &n, "%s: barra inválida%s", t->id, NULL);
        if (t->fallback_bar == t->bar || t->fallback_bar >= ABAR_COUNT || t->fallback_bar == ABAR_PIE)
            errf(err, cap, &n, "%s: barra de reserva inválida%s", t->id, NULL);
        if (t->stage < 0 || t->stage >= ASTAGE_COUNT) errf(err, cap, &n, "%s: etapa inválida%s", t->id, NULL);
        if (t->icon <= ICON_NONE || t->icon >= ICON_COUNT) errf(err, cap, &n, "%s: sem ícone%s", t->id, NULL);
        if (t->action < -1 || t->action >= KM_ACTION_COUNT) errf(err, cap, &n, "%s: atalho inválido%s", t->id, NULL);
        if (!t->name || !t->name[0]) errf(err, cap, &n, "%s: sem nome%s", t->id, NULL);
        if (!t->what || strlen(t->what) < 20) errf(err, cap, &n, "%s: dica sem o que faz%s", t->id, NULL);
        if (!t->how || strlen(t->how) < 6) errf(err, cap, &n, "%s: dica sem como usar%s", t->id, NULL);
        // the stage's tools carry its prefix (the editors' own and the pie's may be of any stage)
        for (int s = 0; s < ASTAGE_COUNT; s++) {
            const char* p = stage_prefix(s);
            if (strncmp(t->id, p, strlen(p)) == 0 && s != t->stage) errf(err, cap, &n, "%s: prefixo de outra etapa (%s)", t->id, p);
        }
        if (t->bar == ABAR_ANIM_TIMELINE && t->frequent && t->kind == ATK_TOOL && t->stage >= 0 && t->stage < ASTAGE_COUNT)
            sight[t->stage]++;
        for (int j = i + 1; j < TOOL_COUNT; j++) {
            const AnimUiTool* u = &k_tools[j];
            if (strcmp(t->id, u->id) == 0) errf(err, cap, &n, "id repetido: %s%s", t->id, NULL);
            // a tool lives on one bar: two tools with the same name on different bars are the same tool twice
            if (t->kind == ATK_TOOL && u->kind == ATK_TOOL && t->name && u->name && strcmp(t->name, u->name) == 0)
                errf(err, cap, &n, "ferramenta repetida: \"%s\" (%s)", t->name, u->id);
        }
    }
    for (int s = 0; s < ASTAGE_WORK_COUNT; s++)
        if (sight[s] < 2) errf(err, cap, &n, "etapa %s com menos de duas ferramentas à vista%s", anim_ui_stage_name(s), NULL);
    return n;
}

// --- What the bars drew ----------------------------------------------------------------------------------------------

#define DRAWN_MAX 128
static unsigned char s_drawn[2][DRAWN_MAX]; // bit per bar; [0] this frame, [1] the last finished one
static int s_drawn_frame = -1;

void anim_ui_frame_begin(int frame) {
    if (frame == s_drawn_frame) return;
    s_drawn_frame = frame;
    memcpy(s_drawn[1], s_drawn[0], sizeof s_drawn[0]);
    memset(s_drawn[0], 0, sizeof s_drawn[0]);
}

void anim_ui_drawn(const char* id, int bar) {
    int i = anim_ui_index(id);
    if (i < 0 || i >= DRAWN_MAX || bar < 0 || bar >= ABAR_COUNT) return;
    s_drawn[0][i] |= (unsigned char)(1u << bar);
}

bool anim_ui_drawn_last_frame(const char* id, int bar) {
    int i = anim_ui_index(id);
    if (i < 0 || i >= DRAWN_MAX || bar < 0 || bar >= ABAR_COUNT) return false;
    return (s_drawn[1][i] >> bar) & 1u;
}

int anim_ui_frame_duplicates(char* err, size_t cap) {
    int n = 0;
    if (err && cap) err[0] = '\0';
    for (int i = 0; i < TOOL_COUNT && i < DRAWN_MAX; i++) {
        unsigned bars = s_drawn[1][i] & (unsigned)~(1u << ABAR_PIE); // the pie only points at the bars' tools
        if (k_tools[i].kind == ATK_TOOL && bars & (bars - 1)) errf(err, cap, &n, "%s desenhada em duas barras%s", k_tools[i].id, NULL);
    }
    return n;
}

bool anim_ui_typed_percent(const char* buf, float* percent) {
    if (!buf) return false;
    char tmp[32];
    int n = 0, digits = 0;
    for (const char* p = buf; *p && n < (int)sizeof tmp - 1; p++) {
        char c = *p;
        if (c == ',') c = '.';
        if (isdigit((unsigned char)c)) digits++;
        else if (!(c == '.' || (c == '-' && n == 0))) return false;
        tmp[n++] = c;
    }
    tmp[n] = '\0';
    if (!digits) return false;
    char* end = NULL;
    float v = strtof(tmp, &end);
    if (!end || *end) return false;
    if (percent) *percent = v;
    return true;
}
