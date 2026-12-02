// Which two-tone icon each animation choice shows (anim_icons.h).
#include "anim_icons.h"

#include "action.h"

static const IconId INTERP[INTERP_COUNT] = {
    [INTERP_BEZIER] = ICON_AN_IP_BEZIER, [INTERP_LINEAR] = ICON_AN_IP_LINEAR, [INTERP_CONSTANT] = ICON_AN_IP_CONSTANT,
    [INTERP_SINE] = ICON_AN_IP_SINE,     [INTERP_QUAD] = ICON_AN_IP_QUAD,     [INTERP_CUBIC] = ICON_AN_IP_CUBIC,
    [INTERP_QUART] = ICON_AN_IP_QUART,   [INTERP_QUINT] = ICON_AN_IP_QUINT,   [INTERP_EXPO] = ICON_AN_IP_EXPO,
    [INTERP_CIRC] = ICON_AN_IP_CIRC,     [INTERP_BACK] = ICON_AN_IP_BACK,     [INTERP_BOUNCE] = ICON_AN_IP_BOUNCE,
    [INTERP_ELASTIC] = ICON_AN_IP_ELASTIC,
};
static const IconId EASING[EASE_COUNT] = { [EASE_AUTO] = ICON_AN_EASE_AUTO, [EASE_IN] = ICON_AN_EASE_IN,
                                           [EASE_OUT] = ICON_AN_EASE_OUT, [EASE_IN_OUT] = ICON_AN_EASE_INOUT };
static const IconId HANDLES[HANDLE_COUNT] = {
    [HANDLE_AUTO_CLAMPED] = ICON_AN_HD_AUTO_CLAMPED, [HANDLE_AUTO] = ICON_AN_HD_AUTO, [HANDLE_VECTOR] = ICON_AN_HD_VECTOR,
    [HANDLE_ALIGNED] = ICON_AN_HD_ALIGNED,           [HANDLE_FREE] = ICON_AN_HD_FREE, [HANDLE_PLATEAU] = ICON_AN_HD_PLATEAU,
};
static const IconId KEYTYPES[KEYTYPE_COUNT] = {
    [KEYTYPE_KEYFRAME] = ICON_AN_KT_KEYFRAME, [KEYTYPE_BREAKDOWN] = ICON_AN_KT_BREAKDOWN,
    [KEYTYPE_MOVING_HOLD] = ICON_AN_KT_MOVING_HOLD, [KEYTYPE_EXTREME] = ICON_AN_KT_EXTREME,
    [KEYTYPE_JITTER] = ICON_AN_KT_JITTER, [KEYTYPE_GENERATED] = ICON_AN_KT_GENERATED,
};
static const IconId EXTRAP[EXTRAP_COUNT] = {
    [EXTRAP_CONSTANT] = ICON_AN_EX_CONSTANT, [EXTRAP_LINEAR] = ICON_AN_EX_LINEAR, [EXTRAP_CYCLE] = ICON_AN_EX_CYCLE,
    [EXTRAP_CYCLE_OFFSET] = ICON_AN_EX_CYCLE_OFFSET, [EXTRAP_PINGPONG] = ICON_AN_EX_PINGPONG,
};

IconId icon_interp(int i) { return i >= 0 && i < INTERP_COUNT ? INTERP[i] : ICON_NONE; }
IconId icon_easing(int i) { return i >= 0 && i < EASE_COUNT ? EASING[i] : ICON_NONE; }
IconId icon_handle_type(int i) { return i >= 0 && i < HANDLE_COUNT ? HANDLES[i] : ICON_NONE; }
IconId icon_key_type(int i) { return i >= 0 && i < KEYTYPE_COUNT ? KEYTYPES[i] : ICON_NONE; }
IconId icon_extrapolation(int i) { return i >= 0 && i < EXTRAP_COUNT ? EXTRAP[i] : ICON_NONE; }

static const ModelingIcon LIST[] = {
    // transport
    { ICON_AN_PLAY, "Reproduzir" }, { ICON_AN_PAUSE, "Pausar" }, { ICON_AN_JUMP_START, "Ir ao início" }, { ICON_AN_JUMP_END, "Ir ao fim" },
    { ICON_AN_KEY_PREV, "Key anterior" }, { ICON_AN_KEY_NEXT, "Próxima key" }, { ICON_AN_AUTOKEY, "Auto key" },
    { ICON_AN_PREVIEW_RANGE, "Intervalo de prévia" },
    // keys and their types
    { ICON_AN_KEY_INSERT, "Inserir keyframe" }, { ICON_AN_KEY_DELETE, "Remover keyframe" }, { ICON_AN_KT_KEYFRAME, "Keyframe" },
    { ICON_AN_KT_BREAKDOWN, "Breakdown" }, { ICON_AN_KT_MOVING_HOLD, "Hold em movimento" }, { ICON_AN_KT_EXTREME, "Extremo" },
    { ICON_AN_KT_JITTER, "Tremor (jitter)" }, { ICON_AN_KT_GENERATED, "Gerado" },
    // interpolations
    { ICON_AN_IP_BEZIER, "Bézier" }, { ICON_AN_IP_LINEAR, "Linear" }, { ICON_AN_IP_CONSTANT, "Constante" }, { ICON_AN_IP_SINE, "Seno" },
    { ICON_AN_IP_QUAD, "Quadrática" }, { ICON_AN_IP_CUBIC, "Cúbica" }, { ICON_AN_IP_QUART, "Quártica" }, { ICON_AN_IP_QUINT, "Quíntica" },
    { ICON_AN_IP_EXPO, "Exponencial" }, { ICON_AN_IP_CIRC, "Circular" }, { ICON_AN_IP_BACK, "Recuo (back)" },
    { ICON_AN_IP_BOUNCE, "Quique (bounce)" }, { ICON_AN_IP_ELASTIC, "Elástica" },
    // easing, handles, extrapolation
    { ICON_AN_EASE_AUTO, "Easing automático" }, { ICON_AN_EASE_IN, "Ease in" }, { ICON_AN_EASE_OUT, "Ease out" },
    { ICON_AN_EASE_INOUT, "Ease in e out" }, { ICON_AN_HD_AUTO_CLAMPED, "Alça auto travada" }, { ICON_AN_HD_AUTO, "Alça automática" },
    { ICON_AN_HD_VECTOR, "Alça vetor" }, { ICON_AN_HD_ALIGNED, "Alça alinhada" }, { ICON_AN_HD_FREE, "Alça livre" },
    { ICON_AN_HD_PLATEAU, "Alça plateau" }, { ICON_AN_EX_CONSTANT, "Extrap. constante" }, { ICON_AN_EX_LINEAR, "Extrap. linear" },
    { ICON_AN_EX_CYCLE, "Ciclo" }, { ICON_AN_EX_CYCLE_OFFSET, "Ciclo com deslocamento" }, { ICON_AN_EX_PINGPONG, "Ping-pong" },
    // the Animation Timeline's tools and the tweeners
    { ICON_ATL_NUDGE_L, "Empurrar para trás" }, { ICON_ATL_NUDGE_R, "Empurrar para frente" }, { ICON_ATL_SMART_KEY, "Smart key" },
    { ICON_ATL_INB_ADD, "Inserir intervalo" }, { ICON_ATL_INB_REMOVE, "Remover intervalo" }, { ICON_ATL_REDUCE, "Redutor de keys" },
    { ICON_ATL_STEPS, "Keys a cada N" }, { ICON_ATL_EULER, "Filtro de Euler" }, { ICON_ATL_RETIME, "Retime" },
    { ICON_ATL_STAGGER, "Escalonar" }, { ICON_ATL_OVERLAP, "Overlap" }, { ICON_AN_TWEEN, "Tween" },
    { ICON_AN_BLEND_NEIGHBOR, "Misturar ao vizinho" }, { ICON_AN_PUSH_POSE, "Empurrar a pose" }, { ICON_AN_EASE_SLIDER, "Ease (slider)" },
    { ICON_AN_TIME_OFFSET, "Deslocar no tempo" },
    // pose, locators, markers
    { ICON_AN_POSE_COPY, "Copiar pose" }, { ICON_POSE_PASTE, "Colar pose" }, { ICON_POSE_PASTE_MIRROR, "Colar espelhada" },
    { ICON_AN_MIRROR_ANIM, "Espelhar animação" }, { ICON_AN_POSE_MIRROR, "Aplicar espelhada" }, { ICON_AN_POSE_LIB, "Biblioteca de poses" },
    { ICON_AN_TEMP_PIVOT, "Pivô temporário" }, { ICON_AN_LOCATOR, "Locator" }, { ICON_AN_AIM_LOCATOR, "Locator de mira" },
    { ICON_LOC_BAKE, "Assar de volta" }, { ICON_MARKER, "Marcador" }, { ICON_MARKER_CHAR, "Marcador do personagem" },
    { ICON_AN_MARKER_FILTER, "Só do personagem" },
    // viewing the motion, editors
    { ICON_ONION, "Onion skin" }, { ICON_MOTION_PATH, "Caminho de movimento" }, { ICON_PLAYBLAST, "Playblast" },
    { ICON_EDITOR_TIMELINE, "Timeline" }, { ICON_EDITOR_DOPESHEET, "Dope Sheet" }, { ICON_EDITOR_GRAPH, "Editor de gráficos" },
    { ICON_EDITOR_NLA, "NLA" }, { ICON_EDITOR_ANIMGRAPH, "AnimGraph" }, { ICON_ANIM_LAYERS, "Camadas" },
    { ICON_ANIM_TIMELINE, "Animation Timeline" }, { ICON_PICKER, "Seletor de personagem" }, { ICON_AN_CHANNEL_SET, "Conjuntos de canais" },
    // reserved for the animation review's subchats
    { ICON_AN_SPACE_SWITCH, "Troca de espaço" }, { ICON_AN_TEMP_SPACE, "Espaço temporário" }, { ICON_AN_COPY_WORLD, "Copiar no mundo" },
    { ICON_AN_PASTE_WORLD, "Colar no mundo" }, { ICON_AN_STICKY, "Travar no mundo" }, { ICON_AN_KEYING_GROUP, "Keying group" },
    { ICON_AN_SMART_BAKE, "Smart bake" }, { ICON_AN_DRAWOVER, "Desenho sobre a vista" }, { ICON_AN_GHOST, "Fantasmas" },
    { ICON_AN_ARC, "Rastreador de arcos" }, { ICON_AN_SPACING, "Espaçamento" }, { ICON_AN_COM, "Centro de massa" },
    { ICON_AN_BALLISTIC, "Trajetória balística" }, { ICON_AN_PIE, "Pizza do animador" },
};

int anim_icons(const ModelingIcon** list) {
    *list = LIST;
    return (int)(sizeof LIST / sizeof LIST[0]);
}
