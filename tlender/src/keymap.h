// Keymap: every keyboard action goes through this table, so users can rebind it in Preferences.
// Pure data (no ImGui calls): keys are ImGuiKey values, matching against live input happens in input.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where an action is active. Actions in overlapping contexts may not share a chord (see keymap_conflict).
typedef enum KmContext {
    KMC_WINDOW = 0, // everywhere (file, undo, render, playback)
    KMC_VIEW3D,     // 3D viewport, every mode
    KMC_OBJECT,     // 3D viewport, object mode
    KMC_EDIT,       // 3D viewport, edit mode (meshes and armatures)
    KMC_POSE,       // 3D viewport, Pose Mode
    KMC_PAINT,      // 3D viewport, Weight Paint
    KMC_TIMELINE,   // mouse over the timeline (takes precedence over the viewport keys)
    KMC_OUTLINER,   // mouse over the Outliner
    KMC_UV,         // mouse over the UV Editor
    KMC_ANIM_EDITOR, // mouse over the Dope Sheet or the Graph Editor
    KMC_ANIMGRAPH,  // mouse over the AnimGraph editor
    KMC_MANUAL,     // mouse over the Manual
    KMC_IMAGE,      // mouse over the Image Editor
    KMC_NODE,       // mouse over the Shader Editor (Node Wrangler's shortcuts too)
    KMC_PROPERTIES, // mouse over the Properties editor
    KMC_PICKER,     // mouse over the character picker while editing its layout
    KMC_MESH,       // 3D viewport, Edit Mode of a mesh (the modeling tools)
    KMC_ARMATURE,   // 3D viewport, Edit Mode of an armature
    KMC_CURVE,      // 3D viewport, Edit Mode of a curve
    KMC_SCULPT,     // 3D viewport, Sculpt Mode (its brushes replace G / R / S, A, X...)
    KMC_ASSETS,     // mouse over the Asset Browser
    KMC_TEXPAINT,   // 3D viewport and the 2D view, Texture Paint mode (the Texturing tools)
    KMC_MODAL,      // during G/R/S
    KMC_SEQUENCER,  // mouse over the Sequencer
    KMC_CLIP,       // mouse over the Movie Clip Editor
    KMC_ROTO,       // mouse over the Rotoscoping editor (ui_roto.c)
    KMC_GPENCIL,    // 3D viewport, Grease Pencil Draw Mode
    KMC_GPENCIL_EDIT, // 3D viewport, Grease Pencil Edit Mode
    KMC_COUNT
} KmContext;

#define TL_KM_ACTIONS(X)                                                                         \
    /* id                 context        label (msgid, pt-BR)             defaults */          \
    X(FILE_NEW,           KMC_WINDOW,   "Novo arquivo",                  "Ctrl+N", "")          \
    X(FILE_OPEN,          KMC_WINDOW,   "Abrir arquivo",                 "Ctrl+O", "")          \
    X(FILE_SAVE,          KMC_WINDOW,   "Salvar",                        "Ctrl+S", "")          \
    X(FILE_SAVE_AS,       KMC_WINDOW,   "Salvar como",                   "Ctrl+Shift+S", "")    \
    X(FILE_SAVE_INCREMENT, KMC_WINDOW,  "Salvar incremental",            "", "")                \
    X(QUIT,               KMC_WINDOW,   "Sair",                          "Ctrl+Q", "")          \
    X(UNDO,               KMC_WINDOW,   "Desfazer",                      "Ctrl+Z", "")          \
    X(REDO,               KMC_WINDOW,   "Refazer",                       "Ctrl+Shift+Z", "Ctrl+Y") \
    X(PREFERENCES,        KMC_WINDOW,   "Preferências",                  "Ctrl+Comma", "")      \
    X(RENDER_IMAGE,       KMC_WINDOW,   "Renderizar imagem",             "F12", "")             \
    X(RENDER_ANIMATION,   KMC_WINDOW,   "Renderizar animação",           "Ctrl+F12", "")        \
    X(RENDER_VIEW,        KMC_WINDOW,   "Ver resultado da renderização", "F11", "")             \
    X(WORKSPACE_NEXT,     KMC_WINDOW,   "Próximo espaço de trabalho",    "Ctrl+PageDown", "")   \
    X(WORKSPACE_PREV,     KMC_WINDOW,   "Espaço de trabalho anterior",   "Ctrl+PageUp", "")     \
    X(AREA_MAXIMIZE,      KMC_WINDOW,   "Maximizar área",                "Ctrl+Space", "")      \
    X(RENAME,             KMC_WINDOW,   "Renomear item ativo",           "F2", "")              \
    X(HELP,               KMC_WINDOW,   "Manual (ajuda do editor sob o mouse)", "F1", "")       \
    X(QUICK_FAVORITES,    KMC_WINDOW,   "Favoritos rápidos (editor sob o mouse)", "Q", "")      \
    X(SEARCH_MENU,        KMC_WINDOW,   "Pesquisar comandos (menus e atalhos)", "F3", "")       \
    X(AREA_TYPE_VIEW3D,   KMC_WINDOW,   "Área: Viewport 3D",             "Shift+F5", "")        \
    X(AREA_TYPE_SHADER,   KMC_WINDOW,   "Área: Editor de shader",        "Shift+F3", "")        \
    X(AREA_TYPE_GRAPH,    KMC_WINDOW,   "Área: Editor de gráficos",      "Shift+F6", "")        \
    X(AREA_TYPE_PROPERTIES, KMC_WINDOW, "Área: Propriedades",            "Shift+F7", "")        \
    X(AREA_TYPE_OUTLINER, KMC_WINDOW,   "Área: Outliner",                "Shift+F9", "")        \
    X(AREA_TYPE_IMAGE,    KMC_WINDOW,   "Área: Editor de imagem / UV",   "Shift+F10", "")       \
    X(AREA_TYPE_DOPESHEET, KMC_WINDOW,  "Área: Dope Sheet / Linha do tempo", "Shift+F12", "")   \
    X(AREA_TYPE_ASSETS,   KMC_WINDOW,   "Área: Navegador de assets",     "Shift+F1", "")        \
    X(ASSET_DRAWER,       KMC_WINDOW,   "Gaveta de assets (Content Drawer)", "Ctrl+Shift+Space", "") \
    X(PLAY,               KMC_WINDOW,   "Reproduzir / pausar",           "Space", "")           \
    X(FRAME_PREV,         KMC_WINDOW,   "Quadro anterior",               "LeftArrow", "")       \
    X(FRAME_NEXT,         KMC_WINDOW,   "Próximo quadro",                "RightArrow", "")      \
    X(FRAME_START,        KMC_WINDOW,   "Ir para o início",              "Shift+LeftArrow", "") \
    X(FRAME_END,          KMC_WINDOW,   "Ir para o fim",                 "Shift+RightArrow", "")\
    X(KEY_NEXT,           KMC_WINDOW,   "Próximo keyframe",              "UpArrow", "")         \
    X(KEY_PREV,           KMC_WINDOW,   "Keyframe anterior",             "DownArrow", "")       \
    X(TOGGLE_EDIT,        KMC_VIEW3D,   "Alternar modo de edição",       "Tab", "")             \
    X(GRAB,               KMC_VIEW3D,   "Mover",                         "G", "")               \
    X(ROTATE,             KMC_VIEW3D,   "Rotacionar",                    "R", "")               \
    X(SCALE,              KMC_VIEW3D,   "Escalar",                       "S", "")               \
    X(ADD_MENU,           KMC_VIEW3D,   "Menu Adicionar",                "Shift+A", "")         \
    X(SELECT_ALL,         KMC_VIEW3D,   "Selecionar tudo",               "A", "")               \
    X(DESELECT_ALL,       KMC_VIEW3D,   "Desmarcar tudo",                "Alt+A", "")           \
    X(SELECT_INVERT,      KMC_VIEW3D,   "Inverter seleção",              "Ctrl+I", "")          \
    X(SELECT_CIRCLE,      KMC_VIEW3D,   "Seleção circular",              "C", "")               \
    X(SELECT_BOX,         KMC_VIEW3D,   "Seleção por caixa",             "B", "")               \
    X(SELECT_LASSO,       KMC_VIEW3D,   "Seleção por laço",              "", "")                \
    X(DELETE,             KMC_VIEW3D,   "Excluir",                       "X", "Delete")         \
    X(CONTEXT_MENU,       KMC_VIEW3D,   "Menu de contexto",              "", "")                \
    X(XRAY,               KMC_VIEW3D,   "Alternar raio X",               "Alt+Z", "")           \
    X(SHADING_PIE,        KMC_VIEW3D,   "Menu de sombreamento (pie)",    "Z", "")               \
    X(SHADING_WIRE_TOGGLE, KMC_VIEW3D,  "Alternar aramado",              "Shift+Z", "")         \
    X(OVERLAYS_TOGGLE,    KMC_VIEW3D,   "Alternar sobreposições",        "Shift+Alt+Z", "")     \
    X(SIDEBAR,            KMC_VIEW3D,   "Painel lateral",                "N", "")               \
    X(TOOLBAR,            KMC_VIEW3D,   "Barra de ferramentas",          "T", "")               \
    X(MODE_POSE_TOGGLE,   KMC_VIEW3D,   "Roda de modos",                 "Ctrl+Tab", "") \
    X(CLEAR_LOCATION,     KMC_OBJECT,   "Limpar localização",            "Alt+G", "")           \
    X(CLEAR_ROTATION,     KMC_OBJECT,   "Limpar rotação",                "Alt+R", "")           \
    X(CLEAR_SCALE,        KMC_OBJECT,   "Limpar escala",                 "Alt+S", "")           \
    X(VIEW_CAMERA,        KMC_VIEW3D,   "Vista: câmera",                 "Keypad0", "")         \
    X(CAMERA_TO_VIEW,     KMC_VIEW3D,   "Alinhar câmera à vista",        "Ctrl+Alt+Keypad0", "")    X(OBJECT_AS_CAMERA,   KMC_VIEW3D,   "Definir objeto ativo como câmera", "Ctrl+Keypad0", "")\
    X(VIEW_FRONT,         KMC_VIEW3D,   "Vista: frente",                 "Keypad1", "")         \
    X(VIEW_BACK,          KMC_VIEW3D,   "Vista: trás",                   "Ctrl+Keypad1", "")    \
    X(VIEW_RIGHT,         KMC_VIEW3D,   "Vista: direita",                "Keypad3", "")         \
    X(VIEW_LEFT,          KMC_VIEW3D,   "Vista: esquerda",               "Ctrl+Keypad3", "")    \
    X(VIEW_TOP,           KMC_VIEW3D,   "Vista: topo",                   "Keypad7", "")         \
    X(VIEW_BOTTOM,        KMC_VIEW3D,   "Vista: baixo",                  "Ctrl+Keypad7", "")    \
    X(VIEW_PERSP_ORTHO,   KMC_VIEW3D,   "Perspectiva / ortográfica",     "Keypad5", "")         \
    X(VIEW_ORBIT_LEFT,    KMC_VIEW3D,   "Orbitar para a esquerda",       "Keypad4", "")         \
    X(VIEW_ORBIT_RIGHT,   KMC_VIEW3D,   "Orbitar para a direita",        "Keypad6", "")         \
    X(VIEW_ORBIT_UP,      KMC_VIEW3D,   "Orbitar para cima",             "Keypad8", "")         \
    X(VIEW_ORBIT_DOWN,    KMC_VIEW3D,   "Orbitar para baixo",            "Keypad2", "")         \
    X(VIEW_SELECTED,      KMC_VIEW3D,   "Enquadrar seleção",             "KeypadDecimal", "")   \
    X(VIEW_ALL,           KMC_VIEW3D,   "Enquadrar tudo",                "Home", "")            \
    X(SNAP_MENU,          KMC_VIEW3D,   "Menu Encaixar (cursor 3D)",     "Shift+S", "")         \
    X(PIVOT_MENU,         KMC_VIEW3D,   "Menu Ponto de pivô",            "Period", "")          \
    X(ORIENT_MENU,        KMC_VIEW3D,   "Menu Orientação da transformação", "Comma", "")       \
    X(WALK,               KMC_VIEW3D,   "Navegação em primeira pessoa (WASD)", "Shift+GraveAccent", "Shift+Apostrophe") \
    X(CURSOR_RESET,       KMC_VIEW3D,   "Cursor 3D na origem e enquadrar tudo", "Shift+C", "")  \
    X(SNAP_TOGGLE,        KMC_VIEW3D,   "Alternar snapping (encaixe)",   "Shift+Tab", "")       \
    X(REPEAT_LAST,        KMC_VIEW3D,   "Repetir o último comando",      "Shift+R", "")         \
    X(VIEW_UNDO,          KMC_VIEW3D,   "Vista: voltar à anterior",      "", "")                \
    X(VIEW_REDO,          KMC_VIEW3D,   "Vista: avançar",                "", "")                \
    X(MENU_SET_1,         KMC_WINDOW,   "Conjunto de menus 1",           "", "")                \
    X(MENU_SET_2,         KMC_WINDOW,   "Conjunto de menus 2",           "", "")                \
    X(MENU_SET_3,         KMC_WINDOW,   "Conjunto de menus 3",           "", "")                \
    X(MENU_SET_4,         KMC_WINDOW,   "Conjunto de menus 4",           "", "")                \
    X(MENU_SET_5,         KMC_WINDOW,   "Conjunto de menus 5",           "", "")                \
    X(HOLD_SNAP_GRID,     KMC_VIEW3D,   "Segurar: encaixar na grade",    "", "")                \
    X(HOLD_SNAP_VERTEX,   KMC_VIEW3D,   "Segurar: encaixar em vértices", "", "")                \
    X(HOLD_SNAP_EDGE,     KMC_VIEW3D,   "Segurar: encaixar em arestas",  "", "")                \
    X(TOOL_LAST,          KMC_VIEW3D,   "Ferramenta: a anterior",        "", "")                \
    X(GIZMO_BIGGER,       KMC_VIEW3D,   "Manipulador: maior",            "", "")                \
    X(GIZMO_SMALLER,      KMC_VIEW3D,   "Manipulador: menor",            "", "")                \
    X(INSERT_KEY_LOC,     KMC_OBJECT,   "Inserir keyframe: só localização", "", "")             \
    X(INSERT_KEY_ROT,     KMC_OBJECT,   "Inserir keyframe: só rotação",  "", "")                \
    X(INSERT_KEY_SCALE,   KMC_OBJECT,   "Inserir keyframe: só escala",   "", "")                \
    X(KEY_SELECTED,       KMC_OBJECT,   "Keyframe nos canais selecionados", "", "")             \
    X(DUPLICATE,          KMC_OBJECT,   "Duplicar",                      "Shift+D", "")         \
    X(DUPLICATE_LINKED,   KMC_OBJECT,   "Duplicar ligado (compartilha os dados)", "Alt+D", "")  \
    X(COPY_OBJECTS,       KMC_OBJECT,   "Copiar objetos",                "Ctrl+C", "")          \
    X(PASTE_OBJECTS,      KMC_OBJECT,   "Colar objetos",                 "Ctrl+V", "")          \
    X(BOOL_DIFFERENCE,    KMC_OBJECT,   "Booleano: diferença (pincel)",  "Ctrl+Shift+KeypadSubtract", "") \
    X(BOOL_UNION,         KMC_OBJECT,   "Booleano: união (pincel)",      "Ctrl+Shift+KeypadAdd", "") \
    X(BOOL_INTERSECT,     KMC_OBJECT,   "Booleano: interseção (pincel)", "Ctrl+Shift+KeypadMultiply", "") \
    X(BOOL_SLICE,         KMC_OBJECT,   "Booleano: fatiar (pincel)",     "Ctrl+Shift+KeypadDivide", "") \
    X(BOOL_AUTO_DIFFERENCE, KMC_OBJECT, "Booleano: diferença (aplicar)", "Ctrl+KeypadSubtract", "") \
    X(BOOL_AUTO_UNION,    KMC_OBJECT,   "Booleano: união (aplicar)",     "Ctrl+KeypadAdd", "")  \
    X(BOOL_AUTO_INTERSECT, KMC_OBJECT,  "Booleano: interseção (aplicar)", "Ctrl+KeypadMultiply", "") \
    X(BOOL_AUTO_SLICE,    KMC_OBJECT,   "Booleano: fatiar (aplicar)",    "Ctrl+KeypadDivide", "") \
    X(BOXCUT,             KMC_OBJECT,   "Corte desenhado (BoxCutter)",   "Ctrl+Shift+B", "")    \
    X(INSERT_KEY,         KMC_OBJECT,   "Inserir keyframe",              "I", "")               \
    X(DELETE_KEY,         KMC_OBJECT,   "Remover keyframe",              "Alt+I", "")           \
    X(KEY_MENU,           KMC_OBJECT,   "Menu Inserir keyframe",         "K", "")               \
    X(HIDE,               KMC_OBJECT,   "Ocultar selecionados",          "H", "")               \
    X(UNHIDE,             KMC_OBJECT,   "Reexibir ocultos",              "Alt+H", "")           \
    X(PARENT_SET,         KMC_OBJECT,   "Definir pai",                   "Ctrl+P", "")          \
    X(PARENT_CLEAR,       KMC_OBJECT,   "Limpar pai",                    "Alt+P", "")           \
    X(APPLY_MENU,         KMC_OBJECT,   "Aplicar transformação",         "Ctrl+A", "")          \
    X(GROUP,              KMC_OBJECT,   "Agrupar objetos",               "", "")                \
    X(UNGROUP,            KMC_OBJECT,   "Desagrupar objetos",            "", "")                \
    X(DELETE_HISTORY,     KMC_OBJECT,   "Excluir histórico",             "", "")                \
    X(DELETE_HISTORY_KEEP, KMC_OBJECT,  "Excluir histórico (manter deformadores)", "", "")      \
    X(CLEAR_ALL_TRANSFORMS, KMC_OBJECT, "Limpar todas as transformações", "", "")               \
    X(ORIGIN_CENTER,      KMC_OBJECT,   "Origem para a geometria (centro da caixa)", "", "")    \
    X(AFFECT_ORIGINS,     KMC_OBJECT,   "Afetar só as origens",          "", "")                \
    X(HOLD_AFFECT_ORIGINS, KMC_VIEW3D,  "Segurar: afetar só as origens", "", "")                \
    X(JOIN,               KMC_OBJECT,   "Unir objetos",                  "Ctrl+J", "")          \
    X(MERGE_MESHES,       KMC_OBJECT,   "Mesclar malhas",                "", "")                \
    X(COLL_MOVE,          KMC_OBJECT,   "Mover para coleção",            "M", "")               \
    X(COLL_LINK,          KMC_OBJECT,   "Ligar à coleção",               "Shift+M", "")         \
    X(COLL_NEW,           KMC_OBJECT,   "Criar nova coleção",            "Ctrl+G", "")          \
    X(EXTRUDE,            KMC_EDIT,     "Extrudar",                      "E", "")               \
    X(EDIT_DUPLICATE,     KMC_EDIT,     "Duplicar (Modo Edição)",        "Shift+D", "")         \
    X(SELECT_VERTEX,      KMC_EDIT,     "Modo de seleção: vértice",      "1", "")               \
    X(SELECT_EDGE,        KMC_EDIT,     "Modo de seleção: aresta",       "2", "")               \
    X(SELECT_FACE,        KMC_EDIT,     "Modo de seleção: face",         "3", "")               \
    X(BONE_PARENT_SET,    KMC_ARMATURE,   "Definir osso pai",              "Ctrl+P", "")          \
    X(BONE_PARENT_CLEAR,  KMC_ARMATURE,   "Limpar osso pai",               "Alt+P", "")           \
    X(BONE_EXTRUDE_FORKED, KMC_ARMATURE,   "Extrudar espelhado (bifurcado)", "Shift+E", "")        \
    X(ARM_MIRROR_X,       KMC_ARMATURE,   "Armature: espelho X",           "", "")                \
    X(ARM_SYMMETRIZE,     KMC_ARMATURE,   "Armature: simetrizar",          "", "")                \
    X(EDGE_MENU,          KMC_MESH,     "Menu Aresta (seams)",           "Ctrl+E", "")          \
    X(UV_MENU,            KMC_MESH,     "Menu UV (desembrulhar)",        "U", "")               \
    X(BONE_BBONE_SIZE,    KMC_ARMATURE,   "Tamanho do B-Bone",             "Ctrl+Alt+S", "")      \
    X(MESH_BEVEL,         KMC_MESH,     "Bevel (chanfro) das arestas",   "Ctrl+B", "")          \
    X(MESH_BEVEL_VERTS,   KMC_MESH,     "Bevel dos vértices",            "Ctrl+Shift+B", "")    \
    X(MESH_INSET,         KMC_MESH,     "Inset (inserir faces)",         "I", "")               \
    X(MESH_LOOPCUT,       KMC_MESH,     "Loop Cut e deslizar",           "Ctrl+R", "")          \
    X(MESH_KNIFE,         KMC_MESH,     "Faca (Knife)",                  "K", "")               \
    X(MESH_FILL,          KMC_MESH,     "Preencher (criar face / aresta)", "F", "")             \
    X(MESH_CONNECT,       KMC_MESH,     "Conectar caminho de vértices",  "J", "")               \
    X(MESH_RIP,           KMC_MESH,     "Rasgar (Rip)",                  "V", "")               \
    X(MESH_RIP_EDGE,      KMC_MESH,     "Estender vértices (Rip Edge)",  "Alt+D", "")           \
    X(MESH_SPLIT,         KMC_MESH,     "Separar faces (Split)",         "Y", "")               \
    X(MESH_SEPARATE,      KMC_MESH,     "Separar em objeto (menu)",      "P", "")               \
    X(MESH_EXTRUDE_MENU,  KMC_MESH,     "Menu Extrudar",                 "Alt+E", "")           \
    X(MESH_SHRINK_FATTEN, KMC_MESH,     "Encolher / inflar",             "Alt+S", "")           \
    X(MESH_TRIANGULATE,   KMC_MESH,     "Triangular faces",              "Ctrl+T", "")          \
    X(MESH_TRIS_TO_QUADS, KMC_MESH,     "Triângulos em quads",           "Alt+J", "")           \
    X(MESH_DISSOLVE,      KMC_MESH,     "Dissolver (pelo modo de seleção)", "Ctrl+X", "")       \
    X(MESH_CREASE,        KMC_MESH,     "Crease das arestas",            "Shift+E", "")         \
    X(MESH_BWEIGHT,       KMC_MESH,     "Peso de bevel das arestas",     "", "")                \
    X(MESH_VERTEX_MENU,   KMC_MESH,     "Menu Vértice",                  "Ctrl+V", "")          \
    X(MESH_FACE_MENU,     KMC_MESH,     "Menu Face",                     "Ctrl+F", "")          \
    X(MESH_NORMALS,       KMC_MESH,     "Recalcular normais para fora",  "Shift+N", "")         \
    X(MESH_NORMALS_INSIDE, KMC_MESH,    "Recalcular normais para dentro", "Ctrl+Shift+N", "")   \
    X(MESH_NORMALS_MENU,  KMC_MESH,     "Menu Normais",                  "Alt+N", "")           \
    X(MESH_SELECT_SIMILAR, KMC_MESH,    "Menu Selecionar semelhantes",   "Shift+G", "")         \
    X(MESH_SELECT_MORE,   KMC_MESH,     "Aumentar seleção",              "Ctrl+KeypadAdd", "")  \
    X(MESH_SELECT_LESS,   KMC_MESH,     "Diminuir seleção",              "Ctrl+KeypadSubtract", "") \
    X(MESH_REDO_PANEL,    KMC_MESH,     "Ajustar última operação",       "F9", "")              \
    X(MESH_PIE,           KMC_MESH,     "Menu de modelagem (pizza)",     "Shift+Q", "")          \
    X(SELECT_LINKED,      KMC_EDIT,     "Selecionar ligados",            "Ctrl+L", "")          \
    X(SELECT_LINKED_PICK, KMC_EDIT,     "Selecionar ligados sob o mouse", "L", "")              \
    X(DESELECT_LINKED_PICK, KMC_EDIT,   "Desmarcar ligados sob o mouse", "Shift+L", "")         \
    X(MERGE_MENU,         KMC_MESH,     "Menu Mesclar",                  "M", "")               \
    X(MERGE_DISTANCE,     KMC_MESH,     "Mesclar por distância (interativo)", "", "")           \
    X(TARGET_WELD,        KMC_MESH,     "Solda no alvo",                 "", "")                \
    X(MESH_PROPORTIONAL,  KMC_MESH,     "Falloff radial (edição proporcional)", "O", "")       \
    X(MESH_PRESS_PULL,    KMC_MESH,     "Press Pull",                    "", "")                \
    X(MESH_UNBEVEL,       KMC_MESH,     "Desfazer bevel (Unchamfer)",    "", "")                \
    X(MESH_REBEVEL,       KMC_MESH,     "Mudar bevel (largura, chanfro / filete)", "", "")     \
    X(CURVE_HANDLE_MENU,  KMC_CURVE,    "Curva: menu tipo de alça",      "V", "")               \
    X(CURVE_CYCLIC,       KMC_CURVE,    "Curva: alternar cíclica",       "Alt+C", "")           \
    X(CURVE_MAKE_SEGMENT, KMC_CURVE,    "Curva: fazer segmento",         "F", "")               \
    X(CURVE_TILT,         KMC_CURVE,    "Curva: inclinação",             "Ctrl+T", "")          \
    X(POSE_INSERT_KEY,    KMC_POSE,     "Pose: inserir keyframe",        "I", "")               \
    X(POSE_DELETE_KEY,    KMC_POSE,     "Pose: remover keyframe",        "Alt+I", "")           \
    X(POSE_KEY_MENU,      KMC_POSE,     "Pose: menu Inserir keyframe",   "K", "")               \
    X(POSE_COPY,          KMC_POSE,     "Pose: copiar pose",             "Ctrl+C", "")          \
    X(POSE_PASTE,         KMC_POSE,     "Pose: colar pose",              "Ctrl+V", "")          \
    X(POSE_PASTE_FLIPPED, KMC_POSE,     "Pose: colar pose espelhada",    "Ctrl+Shift+V", "")    \
    X(POSE_BREAKDOWN,     KMC_POSE,     "Pose: breakdown (entre keys)",  "Shift+E", "")         \
    X(POSE_PUSH,          KMC_POSE,     "Pose: empurrar (exagerar)",     "Ctrl+E", "")          \
    X(POSE_RELAX,         KMC_POSE,     "Pose: relaxar (suavizar)",      "Alt+E", "")           \
    X(POSE_SELECT_MIRROR, KMC_POSE,     "Pose: selecionar espelho",      "Ctrl+Shift+M", "")    \
    X(POSE_HIDE,          KMC_POSE,     "Pose: ocultar ossos",           "H", "")               \
    X(POSE_HIDE_OTHERS,   KMC_POSE,     "Pose: ocultar não selecionados", "Shift+H", "")        \
    X(POSE_UNHIDE,        KMC_POSE,     "Pose: reexibir ossos",          "Alt+H", "")           \
    X(POSE_MIRROR_X,      KMC_POSE,     "Pose: espelho X",               "", "")                \
    X(POSE_MESH_PICK,     KMC_POSE,     "Pose: alternar seleção pela malha", "Alt+M", "")       \
    X(POSE_BBONE_SIZE,    KMC_POSE,     "Pose: tamanho do B-Bone",       "Ctrl+Alt+S", "")      \
    X(POSE_CLEAR_LOCATION, KMC_POSE,    "Pose: limpar localização",      "Alt+G", "")           \
    X(POSE_CLEAR_ROTATION, KMC_POSE,    "Pose: limpar rotação",          "Alt+R", "")           \
    X(POSE_CLEAR_SCALE,   KMC_POSE,     "Pose: limpar escala",           "Alt+S", "")           \
    X(BRUSH_RADIUS,      KMC_PAINT,    "Pincel: raio",                  "F", "")               \
    X(BRUSH_STRENGTH,     KMC_PAINT,    "Pincel: força",                 "Shift+F", "")         \
    X(PAINT_SAMPLE,       KMC_PAINT,    "Pintura: amostrar peso ou cor", "S", "")               \
    X(VPAINT_SET_COLOR,   KMC_PAINT,    "Pintura de vértices: preencher com a cor", "Shift+K", "") \
    X(SCULPT_DRAW,        KMC_SCULPT,   "Sculpt: pincel Desenhar",       "X", "")               \
    X(SCULPT_CLAY_STRIPS, KMC_SCULPT,   "Sculpt: pincel Tiras de argila", "C", "")               \
    X(SCULPT_CREASE,      KMC_SCULPT,   "Sculpt: pincel Vinco",          "Shift+C", "")         \
    X(SCULPT_LAYER,       KMC_SCULPT,   "Sculpt: pincel Camada",         "L", "")               \
    X(SCULPT_INFLATE,     KMC_SCULPT,   "Sculpt: pincel Inflar",         "I", "")               \
    X(SCULPT_PINCH,       KMC_SCULPT,   "Sculpt: pincel Beliscar",       "P", "")               \
    X(SCULPT_GRAB,        KMC_SCULPT,   "Sculpt: pincel Agarrar",        "G", "")               \
    X(SCULPT_SNAKE_HOOK,  KMC_SCULPT,   "Sculpt: pincel Gancho de cobra", "K", "")              \
    X(SCULPT_SMOOTH,      KMC_SCULPT,   "Sculpt: pincel Suavizar",       "S", "")               \
    X(SCULPT_MASK,        KMC_SCULPT,   "Sculpt: pincel Máscara",        "M", "")               \
    X(SCULPT_FLATTEN,     KMC_SCULPT,   "Sculpt: pincel Achatar",        "Shift+T", "")         \
    X(SCULPT_FACE_SETS,   KMC_SCULPT,   "Sculpt: pincel Desenhar face sets", "", "")            \
    X(SCULPT_RADIUS,      KMC_SCULPT,   "Sculpt: raio do pincel",        "F", "")               \
    X(SCULPT_STRENGTH,    KMC_SCULPT,   "Sculpt: força do pincel",       "Shift+F", "")         \
    X(SCULPT_VOXEL_SIZE,  KMC_SCULPT,   "Sculpt: tamanho do voxel",      "R", "")               \
    X(SCULPT_DETAIL_SIZE, KMC_SCULPT,   "Sculpt: tamanho do detalhe (dyntopo)", "Shift+R", "")   \
    X(SCULPT_REMESH,      KMC_SCULPT,   "Sculpt: remesh por voxels",     "Ctrl+R", "")          \
    X(SCULPT_DYNTOPO,     KMC_SCULPT,   "Sculpt: topologia dinâmica",    "Ctrl+D", "")          \
    X(SCULPT_MASK_INVERT, KMC_SCULPT,   "Sculpt: inverter máscara",      "Ctrl+I", "")          \
    X(SCULPT_MASK_CLEAR,  KMC_SCULPT,   "Sculpt: limpar máscara",        "Alt+M", "")           \
    X(SCULPT_MASK_MENU,   KMC_SCULPT,   "Sculpt: menu Máscara",          "A", "")               \
    X(SCULPT_FSET_MENU,   KMC_SCULPT,   "Sculpt: menu Face sets",        "W", "")               \
    X(SCULPT_MASK_EXPAND, KMC_SCULPT,   "Sculpt: expandir máscara",      "Shift+A", "")         \
    X(SCULPT_FSET_EXPAND, KMC_SCULPT,   "Sculpt: expandir face set",     "Shift+W", "")         \
    X(SCULPT_FSET_FROM_MASK, KMC_SCULPT, "Sculpt: face set pela máscara", "Ctrl+W", "")         \
    X(SCULPT_HIDE_FSET,   KMC_SCULPT,   "Sculpt: ocultar face set",      "H", "")               \
    X(SCULPT_ISOLATE_FSET, KMC_SCULPT,  "Sculpt: isolar face set",       "Shift+H", "")         \
    X(SCULPT_SHOW_ALL,    KMC_SCULPT,   "Sculpt: mostrar tudo",          "Alt+H", "")           \
    X(SCULPT_MULTIRES_UP, KMC_SCULPT,   "Sculpt: subir nível do multires", "PageUp", "")        \
    X(SCULPT_MULTIRES_DOWN, KMC_SCULPT, "Sculpt: descer nível do multires", "PageDown", "")     \
    X(SCULPT_BOX_MASK,    KMC_SCULPT,   "Sculpt: máscara em caixa",      "B", "")               \
    X(SCULPT_FILTER_MENU, KMC_SCULPT,   "Sculpt: menu Filtro de malha",  "", "")                \
    X(TP_TOOL_PAINT,      KMC_TEXPAINT, "Textura: pincel",               "1", "")               \
    X(TP_TOOL_ERASER,     KMC_TEXPAINT, "Textura: borracha",             "2", "")               \
    X(TP_TOOL_PROJECTION, KMC_TEXPAINT, "Textura: projeção",             "3", "")               \
    X(TP_TOOL_POLYFILL,   KMC_TEXPAINT, "Textura: preenchimento de polígonos", "4", "")         \
    X(TP_TOOL_SMUDGE,     KMC_TEXPAINT, "Textura: borrar",               "5", "")               \
    X(TP_TOOL_CLONE,      KMC_TEXPAINT, "Textura: clonar",               "6", "")               \
    X(TP_TOOL_PICKER,     KMC_TEXPAINT, "Textura: conta-gotas",          "P", "")               \
    X(TP_CHANNEL_CYCLE,   KMC_TEXPAINT, "Textura: ver o próximo canal",  "C", "")               \
    X(TP_MATERIAL_VIEW,   KMC_TEXPAINT, "Textura: ver o material",       "Shift+C", "")         \
    X(TP_MASK_VIEW,       KMC_TEXPAINT, "Textura: ver a máscara",        "M", "")               \
    X(TP_SYMMETRY,        KMC_TEXPAINT, "Textura: simetria X",           "L", "")               \
    X(TP_SIZE_DOWN,       KMC_TEXPAINT, "Textura: pincel menor",         "LeftBracket", "")     \
    X(TP_SIZE_UP,         KMC_TEXPAINT, "Textura: pincel maior",         "RightBracket", "")    \
    X(TP_SIZE,            KMC_TEXPAINT, "Textura: tamanho do pincel",    "F", "")               \
    X(TP_FLOW,            KMC_TEXPAINT, "Textura: fluxo do pincel",      "Shift+F", "")         \
    X(TP_ADD_PAINT_LAYER, KMC_TEXPAINT, "Textura: nova camada de pintura", "Ctrl+Shift+N", "")  \
    X(TP_ADD_FILL_LAYER,  KMC_TEXPAINT, "Textura: nova camada de preenchimento", "Ctrl+Shift+F", "") \
    X(TP_DELETE_LAYER,    KMC_TEXPAINT, "Textura: excluir camada",       "Delete", "")          \
    X(TP_DUPLICATE_LAYER, KMC_TEXPAINT, "Textura: duplicar camada",      "Ctrl+D", "")          \
    X(TP_GROUP_LAYERS,    KMC_TEXPAINT, "Textura: agrupar em pasta",     "Ctrl+G", "")          \
    X(TP_EXPORT,          KMC_TEXPAINT, "Textura: exportar texturas",    "Ctrl+Shift+E", "")    \
    X(TL_DELETE_KEYS,     KMC_TIMELINE, "Linha do tempo: excluir keyframes", "X", "Delete")     \
    X(TL_SELECT_ALL,      KMC_TIMELINE, "Linha do tempo: selecionar tudo",   "A", "")           \
    X(TL_DESELECT_ALL,    KMC_TIMELINE, "Linha do tempo: desmarcar tudo",    "Alt+A", "")       \
    X(TL_INSERT_KEY,      KMC_TIMELINE, "Linha do tempo: inserir keyframe",  "I", "")           \
    X(TL_DELETE_KEY,      KMC_TIMELINE, "Linha do tempo: remover keyframe",  "Alt+I", "")       \
    X(TL_MARKER_ADD,      KMC_TIMELINE, "Linha do tempo: adicionar marcador", "M", "")          \
    X(ATL_NUDGE_LEFT,     KMC_TIMELINE, "Animação: empurrar keys para trás", "Alt+LeftArrow", "") \
    X(ATL_NUDGE_RIGHT,    KMC_TIMELINE, "Animação: empurrar keys para frente", "Alt+RightArrow", "") \
    X(ATL_INBETWEEN_ADD,  KMC_TIMELINE, "Animação: inserir intervalo",   "Ctrl+Alt+RightArrow", "") \
    X(ATL_INBETWEEN_REMOVE, KMC_TIMELINE, "Animação: remover intervalo", "Ctrl+Alt+LeftArrow", "") \
    X(ATL_SMART_KEY,      KMC_TIMELINE, "Animação: smart key",           "Shift+I", "")         \
    X(OUTLINER_DELETE,    KMC_OUTLINER, "Outliner: excluir",                 "X", "Delete")     \
    X(OUTLINER_SELECT_ALL, KMC_OUTLINER, "Outliner: selecionar tudo",        "A", "")           \
    X(OUTLINER_DESELECT_ALL, KMC_OUTLINER, "Outliner: desmarcar tudo",       "Alt+A", "")       \
    X(OUTLINER_HIDE,      KMC_OUTLINER, "Outliner: ocultar selecionados", "H", "")              \
    X(OUTLINER_UNHIDE,    KMC_OUTLINER, "Outliner: reexibir tudo",       "Alt+H", "")           \
    X(OUTLINER_SHOW_ACTIVE, KMC_OUTLINER, "Outliner: mostrar o ativo",   "KeypadDecimal", "")   \
    X(OUTLINER_SHOW_ALL,  KMC_OUTLINER, "Outliner: ir para o topo",      "Home", "")            \
    X(OUTLINER_COPY,      KMC_OUTLINER, "Outliner: copiar objetos",      "Ctrl+C", "")          \
    X(OUTLINER_PASTE,     KMC_OUTLINER, "Outliner: colar objetos",       "Ctrl+V", "")          \
    X(OUTLINER_COLL_NEW,  KMC_OUTLINER, "Outliner: nova coleção",        "C", "")               \
    X(OUTLINER_BOX_SELECT, KMC_OUTLINER, "Outliner: seleção por caixa",  "B", "")               \
    X(PROPS_TAB_NEXT,     KMC_PROPERTIES, "Propriedades: próxima aba",   "Ctrl+Tab", "")        \
    X(PROPS_TAB_PREV,     KMC_PROPERTIES, "Propriedades: aba anterior",  "Ctrl+Shift+Tab", "")  \
    X(PROPS_CON_DUPLICATE, KMC_PROPERTIES, "Propriedades: duplicar a restrição ou o modificador sob o mouse", "Shift+D", "") \
    X(MOD_APPLY,          KMC_PROPERTIES, "Modificador ou restrição: aplicar", "Ctrl+A", "")          \
    X(MOD_DELETE,         KMC_PROPERTIES, "Modificador ou restrição: remover", "Ctrl+X", "Delete")    \
    X(MOD_COPY,           KMC_PROPERTIES, "Modificador ou restrição: copiar", "Ctrl+C", "")          \
    X(MOD_PASTE,          KMC_PROPERTIES, "Modificador ou restrição: colar", "Ctrl+V", "")          \
    X(UVE_SIDEBAR,        KMC_UV,       "UV: painel lateral",            "N", "")               \
    X(UVE_SELECT_ALL,    KMC_UV,       "UV: selecionar tudo",           "A", "")               \
    X(UVE_DESELECT_ALL,   KMC_UV,       "UV: desmarcar tudo",            "Alt+A", "")           \
    X(UVE_SELECT_INVERT,  KMC_UV,       "UV: inverter seleção",          "Ctrl+I", "")          \
    X(UVE_SELECT_LINKED_PICK, KMC_UV,   "UV: selecionar ilha sob o mouse", "L", "")             \
    X(UVE_SELECT_LINKED,  KMC_UV,       "UV: selecionar ilhas ligadas",  "Ctrl+L", "")          \
    X(UVE_GRAB,           KMC_UV,       "UV: mover",                     "G", "")               \
    X(UVE_ROTATE,         KMC_UV,       "UV: rotacionar",                "R", "")               \
    X(UVE_SCALE,          KMC_UV,       "UV: escalar",                   "S", "")               \
    X(UVE_PIN,            KMC_UV,       "UV: fixar (pin)",               "P", "")               \
    X(UVE_UNPIN,          KMC_UV,       "UV: soltar (pin)",              "Alt+P", "")           \
    X(UVE_PACK,           KMC_UV,       "UV: empacotar ilhas",           "Ctrl+P", "")          \
    X(UVE_AVERAGE,        KMC_UV,       "UV: média de escala das ilhas", "Ctrl+A", "")          \
    X(UVE_MINIMIZE,       KMC_UV,       "UV: minimizar estique",         "", "")          \
    X(UVE_UNWRAP_MENU,    KMC_UV,       "UV: menu desembrulhar",         "U", "")               \
    X(UVE_COPY,           KMC_UV,       "UV: copiar UVs",                "Ctrl+C", "")          \
    X(UVE_PASTE,          KMC_UV,       "UV: colar UVs",                 "Ctrl+V", "")          \
    X(UVE_FRAME_ALL,      KMC_UV,       "UV: enquadrar tudo",            "Home", "")            \
    X(UVE_FRAME_SELECTED, KMC_UV,       "UV: enquadrar seleção",         "KeypadDecimal", "")   \
    X(UVE_MARK_SEAM,      KMC_UV,       "UV: marcar seam",               "Ctrl+E", "")          \
    X(UVE_SELECT_PINNED,  KMC_UV,       "UV: selecionar fixados",        "Shift+P", "")         \
    X(UVE_DESELECT_LINKED_PICK, KMC_UV, "UV: desmarcar ilha sob o mouse", "Shift+L", "")        \
    X(UVE_MODE_VERTEX,    KMC_UV,       "UV: modo de seleção vértice",   "1", "")               \
    X(UVE_MODE_EDGE,      KMC_UV,       "UV: modo de seleção aresta",    "2", "")               \
    X(UVE_MODE_FACE,      KMC_UV,       "UV: modo de seleção face",      "3", "")               \
    X(UVE_MODE_ISLAND,    KMC_UV,       "UV: modo de seleção ilha",      "4", "")               \
    X(UVE_MERGE_MENU,     KMC_UV,       "UV: menu mesclar",              "M", "")               \
    X(UVE_ALIGN_MENU,     KMC_UV,       "UV: menu alinhar",              "Shift+W", "")         \
    X(UVE_MIRROR_MENU,    KMC_UV,       "UV: menu espelhar",             "Ctrl+M", "")          \
    X(UVE_LIVE_UNWRAP,    KMC_UV,       "UV: Live Unwrap (ligar/desligar)", "", "")             \
    X(IME_FRAME_ALL,      KMC_IMAGE,    "Imagem: enquadrar tudo",        "Home", "")            \
    X(IME_ZOOM_1_1,       KMC_IMAGE,    "Imagem: zoom 1:1",              "Keypad1", "")         \
    X(IME_NEW,            KMC_IMAGE,    "Imagem: nova",                  "Alt+N", "")           \
    X(IME_OPEN,           KMC_IMAGE,    "Imagem: abrir",                 "Alt+O", "")           \
    X(IME_RELOAD,         KMC_IMAGE,    "Imagem: recarregar",            "Alt+R", "")           \
    X(IME_SIDEBAR,        KMC_IMAGE,    "Imagem: painel lateral",        "N", "")               \
    X(IME_SAVE_AS,        KMC_IMAGE,    "Imagem: salvar como",           "Shift+Alt+S", "")     \
    X(AE_SIDEBAR,         KMC_ANIM_EDITOR, "Graph Editor: painel lateral", "N", "")             \
    X(AE_SELECT_ALL,      KMC_ANIM_EDITOR, "Animação: selecionar tudo",   "A", "")               \
    X(AE_DESELECT_ALL,    KMC_ANIM_EDITOR, "Animação: desmarcar tudo",    "Alt+A", "")           \
    X(AE_SELECT_INVERT,   KMC_ANIM_EDITOR, "Animação: inverter seleção",  "Ctrl+I", "")          \
    X(AE_DELETE,          KMC_ANIM_EDITOR, "Animação: excluir keyframes", "X", "Delete")         \
    X(AE_GRAB,            KMC_ANIM_EDITOR, "Animação: mover keyframes",   "G", "")               \
    X(AE_SCALE,           KMC_ANIM_EDITOR, "Animação: escalar keyframes", "S", "")               \
    X(AE_ROTATE,          KMC_ANIM_EDITOR, "Animação: girar keyframes e alças", "R", "")         \
    X(AE_DUPLICATE,       KMC_ANIM_EDITOR, "Animação: duplicar keyframes", "Shift+D", "")        \
    X(AE_COPY,            KMC_ANIM_EDITOR, "Animação: copiar keyframes",  "Ctrl+C", "")          \
    X(AE_PASTE,           KMC_ANIM_EDITOR, "Animação: colar keyframes",   "Ctrl+V", "")          \
    X(AE_PASTE_FLIPPED,   KMC_ANIM_EDITOR, "Animação: colar espelhado",   "Ctrl+Shift+V", "")    \
    X(AE_MIRROR,          KMC_ANIM_EDITOR, "Animação: espelhar no quadro atual", "M", "")        \
    X(AE_INTERP_MENU,     KMC_ANIM_EDITOR, "Animação: menu interpolação", "T", "")               \
    X(AE_HANDLE_MENU,     KMC_ANIM_EDITOR, "Animação: menu tipo de alça", "V", "")               \
    X(AE_KEYTYPE_MENU,    KMC_ANIM_EDITOR, "Animação: menu tipo de keyframe", "R", "")           \
    X(AE_EASING_MENU,     KMC_ANIM_EDITOR, "Animação: menu easing",       "Ctrl+E", "")          \
    X(AE_EXTRAP_MENU,     KMC_ANIM_EDITOR, "Animação: menu extrapolação", "Shift+E", "")         \
    X(AE_SNAP,            KMC_ANIM_EDITOR, "Animação: encaixar no quadro", "Shift+S", "")        \
    X(AE_INSERT_KEY,      KMC_ANIM_EDITOR, "Animação: inserir keyframe",  "I", "")               \
    X(AE_FRAME_ALL,       KMC_ANIM_EDITOR, "Animação: enquadrar tudo",    "Home", "")            \
    X(AE_FRAME_SELECTED,  KMC_ANIM_EDITOR, "Animação: enquadrar seleção", "KeypadDecimal", "")   \
    X(AE_SMOOTH,          KMC_ANIM_EDITOR, "Animação: suavizar keyframes", "Alt+O", "")          \
    X(AE_CLEAN,           KMC_ANIM_EDITOR, "Animação: limpar canais",     "Ctrl+X", "")          \
    X(AE_SELECT_LEFT,     KMC_ANIM_EDITOR, "Animação: selecionar antes do quadro atual", "LeftBracket", "") \
    X(AE_SELECT_RIGHT,    KMC_ANIM_EDITOR, "Animação: selecionar depois do quadro atual", "RightBracket", "") \
    X(AE_TOGGLE_SECONDS,  KMC_ANIM_EDITOR, "Animação: mostrar segundos",  "Ctrl+T", "")          \
    X(AE_HIDE,            KMC_ANIM_EDITOR, "Gráficos: ocultar curvas selecionadas", "H", "")    \
    X(AE_HIDE_UNSELECTED, KMC_ANIM_EDITOR, "Gráficos: ocultar curvas não selecionadas", "Shift+H", "") \
    X(AE_REVEAL,          KMC_ANIM_EDITOR, "Gráficos: mostrar curvas ocultas", "Alt+H", "")      \
    X(AE_MARKER_CAMERA,   KMC_ANIM_EDITOR, "Marcadores: ligar câmera aos marcadores", "Ctrl+B", "") \
    X(AGE_ADD,            KMC_ANIMGRAPH, "AnimGraph: adicionar node",     "Shift+A", "")         \
    X(AGE_DELETE,         KMC_ANIMGRAPH, "AnimGraph: excluir",            "X", "Delete")         \
    X(AGE_DUPLICATE,      KMC_ANIMGRAPH, "AnimGraph: duplicar",           "Shift+D", "")         \
    X(AGE_COPY,           KMC_ANIMGRAPH, "AnimGraph: copiar nodes",      "Ctrl+C", "")          \
    X(AGE_PASTE,          KMC_ANIMGRAPH, "AnimGraph: colar nodes",       "Ctrl+V", "")          \
    X(AGE_SELECT_ALL,     KMC_ANIMGRAPH, "AnimGraph: selecionar tudo",    "A", "")               \
    X(AGE_FRAME_ALL,      KMC_ANIMGRAPH, "AnimGraph: enquadrar tudo",     "Home", "")            \
    X(AGE_ENTER,          KMC_ANIMGRAPH, "AnimGraph: entrar ou sair da máquina de estados", "Tab", "") \
    X(NODE_SIDEBAR,       KMC_NODE,     "Nodes: painel lateral",         "N", "")               \
    X(NODE_ADD,           KMC_NODE,     "Nodes: menu Adicionar",         "Shift+A", "")         \
    X(NODE_DELETE,        KMC_NODE,     "Nodes: excluir",                "X", "Delete")         \
    X(NODE_DELETE_RECONNECT, KMC_NODE,  "Nodes: excluir e religar",      "Ctrl+X", "")          \
    X(NODE_DUPLICATE,     KMC_NODE,     "Nodes: duplicar",               "Shift+D", "")         \
    X(NODE_DUPLICATE_KEEP_INPUTS, KMC_NODE, "Nodes: duplicar mantendo as entradas", "Ctrl+Shift+D", "") \
    X(NODE_COPY,          KMC_NODE,     "Nodes: copiar",                 "Ctrl+C", "")          \
    X(NODE_PASTE,         KMC_NODE,     "Nodes: colar",                  "Ctrl+V", "")          \
    X(NODE_GRAB,          KMC_NODE,     "Nodes: mover",                  "G", "")               \
    X(NODE_SELECT_ALL,    KMC_NODE,     "Nodes: selecionar tudo",        "A", "")               \
    X(NODE_DESELECT_ALL,  KMC_NODE,     "Nodes: desmarcar tudo",         "Alt+A", "")           \
    X(NODE_FRAME_ALL,     KMC_NODE,     "Nodes: enquadrar tudo",         "Home", "")            \
    X(NODE_FRAME_SELECTED, KMC_NODE,    "Nodes: enquadrar seleção",      "KeypadDecimal", "")   \
    X(NODE_ZOOM_IN,       KMC_NODE,     "Nodes: aproximar",              "KeypadAdd", "")       \
    X(NODE_ZOOM_OUT,      KMC_NODE,     "Nodes: afastar",                "KeypadSubtract", "")  \
    X(NODE_ARRANGE_ALL,   KMC_NODE,     "Nodes: organizar o gráfico",    "Shift+O", "")         \
    X(NODE_ARRANGE_SELECTED, KMC_NODE,  "Nodes: organizar os selecionados", "Ctrl+Shift+O", "")  \
    X(NODE_ALIGN_ROW,     KMC_NODE,     "Nodes: alinhar em linha",       "Shift+Alt+H", "")     \
    X(NODE_ALIGN_COLUMN,  KMC_NODE,     "Nodes: alinhar em coluna",      "Shift+Alt+V", "")     \
    X(NODE_DISTRIBUTE_X,  KMC_NODE,     "Nodes: distribuir na horizontal", "Ctrl+Alt+H", "")    \
    X(NODE_DISTRIBUTE_Y,  KMC_NODE,     "Nodes: distribuir na vertical", "Ctrl+Alt+V", "")      \
    X(NODE_STACK,         KMC_NODE,     "Nodes: encostar uns nos outros", "Shift+Alt+J", "")    \
    X(NW_MENU,            KMC_NODE,     "Node Wrangler: menu",           "Shift+W", "")         \
    X(NW_TEXTURE_SETUP,   KMC_NODE,     "Node Wrangler: textura com mapeamento", "Ctrl+T", "")  \
    X(NW_PRINCIPLED_SETUP, KMC_NODE,    "Node Wrangler: texturas do Principled", "Ctrl+Shift+T", "") \
    X(NW_MERGE_MIX,       KMC_NODE,     "Node Wrangler: juntar (automático)", "Ctrl+Keypad0", "Ctrl+0") \
    X(NW_MERGE_ADD,       KMC_NODE,     "Node Wrangler: juntar (somar)", "Ctrl+KeypadAdd", "Ctrl+Equal") \
    X(NW_MERGE_MULTIPLY,  KMC_NODE,     "Node Wrangler: juntar (multiplicar)", "Ctrl+KeypadMultiply", "Ctrl+8") \
    X(NW_MERGE_SUBTRACT,  KMC_NODE,     "Node Wrangler: juntar (subtrair)", "Ctrl+KeypadSubtract", "Ctrl+Minus") \
    X(NW_MERGE_DIVIDE,    KMC_NODE,     "Node Wrangler: juntar (dividir)", "Ctrl+KeypadDivide", "Ctrl+Slash") \
    X(NW_MERGE_LESS,      KMC_NODE,     "Node Wrangler: juntar (menor que)", "", "")            \
    X(NW_MERGE_GREATER,   KMC_NODE,     "Node Wrangler: juntar (maior que)", "Ctrl+Period", "") \
    X(NW_MERGE_COLOR_MIX, KMC_NODE,     "Node Wrangler: juntar cores (mistura)", "Ctrl+Alt+Keypad0", "Ctrl+Alt+0") \
    X(NW_MERGE_COLOR_ADD, KMC_NODE,     "Node Wrangler: juntar cores (somar)", "Ctrl+Alt+KeypadAdd", "Ctrl+Alt+Equal") \
    X(NW_MERGE_COLOR_MULTIPLY, KMC_NODE, "Node Wrangler: juntar cores (multiplicar)", "Ctrl+Alt+KeypadMultiply", "Ctrl+Alt+8") \
    X(NW_MERGE_COLOR_SUBTRACT, KMC_NODE, "Node Wrangler: juntar cores (subtrair)", "Ctrl+Alt+KeypadSubtract", "Ctrl+Alt+Minus") \
    X(NW_MERGE_COLOR_DIVIDE, KMC_NODE,  "Node Wrangler: juntar cores (dividir)", "Ctrl+Alt+KeypadDivide", "Ctrl+Alt+Slash") \
    X(NW_MERGE_MATH_ADD,  KMC_NODE,     "Node Wrangler: juntar valores (somar)", "Ctrl+Shift+KeypadAdd", "Ctrl+Shift+Equal") \
    X(NW_MERGE_MATH_MULTIPLY, KMC_NODE, "Node Wrangler: juntar valores (multiplicar)", "Ctrl+Shift+KeypadMultiply", "Ctrl+Shift+8") \
    X(NW_MERGE_MATH_SUBTRACT, KMC_NODE, "Node Wrangler: juntar valores (subtrair)", "Ctrl+Shift+KeypadSubtract", "Ctrl+Shift+Minus") \
    X(NW_MERGE_MATH_DIVIDE, KMC_NODE,   "Node Wrangler: juntar valores (dividir)", "Ctrl+Shift+KeypadDivide", "Ctrl+Shift+Slash") \
    X(NW_MERGE_MATH_LESS, KMC_NODE,     "Node Wrangler: juntar valores (menor que)", "Ctrl+Shift+Comma", "") \
    X(NW_MERGE_MATH_GREATER, KMC_NODE,  "Node Wrangler: juntar valores (maior que)", "Ctrl+Shift+Period", "") \
    X(NW_SWAP_LINKS,      KMC_NODE,     "Node Wrangler: trocar ligações", "Alt+S", "")          \
    X(NW_DETACH_OUTPUTS,  KMC_NODE,     "Node Wrangler: separar saídas", "Shift+Alt+D", "")     \
    X(NW_DELETE_UNUSED,   KMC_NODE,     "Node Wrangler: excluir nodes sem uso", "Alt+X", "")    \
    X(NW_LINK_ACTIVE,     KMC_NODE,     "Node Wrangler: ligar ativo aos selecionados", "K", "") \
    X(NW_LINK_ACTIVE_REPLACE, KMC_NODE, "Node Wrangler: ligar ativo aos selecionados (substituir)", "Shift+K", "") \
    X(NW_FACTOR_DOWN,     KMC_NODE,     "Node Wrangler: fator da mistura -0,1", "Alt+LeftArrow", "") \
    X(NW_FACTOR_UP,       KMC_NODE,     "Node Wrangler: fator da mistura +0,1", "Alt+RightArrow", "") \
    X(NW_FACTOR_DOWN_FINE, KMC_NODE,    "Node Wrangler: fator da mistura -0,01", "Shift+Alt+LeftArrow", "") \
    X(NW_FACTOR_UP_FINE,  KMC_NODE,     "Node Wrangler: fator da mistura +0,01", "Shift+Alt+RightArrow", "") \
    X(NW_FACTOR_ZERO,     KMC_NODE,     "Node Wrangler: fator da mistura 0", "Ctrl+Shift+Alt+LeftArrow", "Ctrl+Shift+Alt+0") \
    X(NW_FACTOR_ONE,      KMC_NODE,     "Node Wrangler: fator da mistura 1", "Ctrl+Shift+Alt+RightArrow", "Ctrl+Shift+Alt+1") \
    X(NW_CLEAR_LABEL,     KMC_NODE,     "Node Wrangler: limpar rótulos", "Alt+L", "")           \
    X(NW_RESET_NODES,     KMC_NODE,     "Node Wrangler: restaurar nodes", "Backspace", "")      \
    X(PKR_DELETE,         KMC_PICKER,   "Seletor: excluir botões",       "X", "Delete")         \
    X(PKR_SELECT_ALL,     KMC_PICKER,   "Seletor: selecionar todos os botões", "A", "")         \
    X(PKR_DESELECT_ALL,   KMC_PICKER,   "Seletor: desmarcar os botões",  "Alt+A", "")           \
    X(PKR_DUPLICATE,      KMC_PICKER,   "Seletor: duplicar botões",      "Shift+D", "")         \
    X(PKR_MIRROR,         KMC_PICKER,   "Seletor: espelhar botões (L/R)", "Ctrl+M", "")         \
    X(AST_SEARCH,         KMC_ASSETS,   "Assets: pesquisar",             "Ctrl+F", "")          \
    X(AST_DELETE,         KMC_ASSETS,   "Assets: apagar",                "Delete", "X")         \
    X(AST_SELECT_ALL,     KMC_ASSETS,   "Assets: selecionar tudo",       "Ctrl+A", "A")         \
    X(AST_DESELECT_ALL,   KMC_ASSETS,   "Assets: desmarcar tudo",        "Escape", "Alt+A")     \
    X(AST_UP,             KMC_ASSETS,   "Assets: pasta de cima",         "Backspace", "Alt+UpArrow") \
    X(AST_BACK,           KMC_ASSETS,   "Assets: voltar",                "Alt+LeftArrow", "")   \
    X(AST_FORWARD,        KMC_ASSETS,   "Assets: avançar",               "Alt+RightArrow", "")  \
    X(AST_APPLY,          KMC_ASSETS,   "Assets: aplicar / abrir",       "Enter", "")           \
    X(AST_NEW_FOLDER,     KMC_ASSETS,   "Assets: nova pasta",            "Ctrl+Shift+N", "")    \
    X(AST_IMPORT,         KMC_ASSETS,   "Assets: importar arquivos",     "Ctrl+I", "")          \
    X(AST_FAVORITE,       KMC_ASSETS,   "Assets: favorito",              "F", "")               \
    X(AST_SAVE,           KMC_ASSETS,   "Assets: salvar tudo",           "", "")                \
    X(AREA_TYPE_SEQUENCER, KMC_WINDOW,  "Área: Sequenciador",            "Shift+F8", "")        \
    X(SEQ_GRAB,           KMC_SEQUENCER, "Sequenciador: mover strips",   "G", "")               \
    X(SEQ_CUT,            KMC_SEQUENCER, "Sequenciador: cortar (suave)", "K", "")               \
    X(SEQ_CUT_HARD,       KMC_SEQUENCER, "Sequenciador: cortar (duro)",  "Shift+K", "")         \
    X(SEQ_DUPLICATE,      KMC_SEQUENCER, "Sequenciador: duplicar",       "Shift+D", "")         \
    X(SEQ_DELETE,         KMC_SEQUENCER, "Sequenciador: excluir",        "X", "Delete")         \
    X(SEQ_MUTE,           KMC_SEQUENCER, "Sequenciador: silenciar",      "H", "")               \
    X(SEQ_UNMUTE,         KMC_SEQUENCER, "Sequenciador: tirar o silêncio", "Alt+H", "")         \
    X(SEQ_MUTE_UNSELECTED, KMC_SEQUENCER, "Sequenciador: silenciar as não selecionadas", "Shift+H", "") \
    X(SEQ_LOCK,           KMC_SEQUENCER, "Sequenciador: travar",         "Shift+L", "")         \
    X(SEQ_UNLOCK,         KMC_SEQUENCER, "Sequenciador: destravar",      "Shift+Alt+L", "")     \
    X(SEQ_SELECT_ALL,     KMC_SEQUENCER, "Sequenciador: selecionar tudo", "A", "")              \
    X(SEQ_DESELECT_ALL,   KMC_SEQUENCER, "Sequenciador: desmarcar tudo", "Alt+A", "")           \
    X(SEQ_SELECT_INVERT,  KMC_SEQUENCER, "Sequenciador: inverter seleção", "Ctrl+I", "")        \
    X(SEQ_BOX_SELECT,     KMC_SEQUENCER, "Sequenciador: seleção por caixa", "B", "")            \
    X(SEQ_FRAME_ALL,      KMC_SEQUENCER, "Sequenciador: enquadrar tudo", "Home", "")            \
    X(SEQ_FRAME_SELECTED, KMC_SEQUENCER, "Sequenciador: enquadrar as selecionadas", "KeypadDecimal", "") \
    X(SEQ_ADD_SOUND,      KMC_SEQUENCER, "Sequenciador: adicionar som", "Shift+A", "")          \
    X(SEQ_SIDEBAR,        KMC_SEQUENCER, "Sequenciador: painel lateral", "N", "")               \
    X(SEQ_SNAP_TOGGLE,    KMC_SEQUENCER, "Sequenciador: encaixe",        "Shift+Tab", "")       \
    X(SEQ_INSERT_KEY,     KMC_SEQUENCER, "Sequenciador: keyframe do volume", "I", "")          \
    X(SEQ_FADE,           KMC_SEQUENCER, "Sequenciador: fades de entrada e saída", "Ctrl+F", "") \
    X(AREA_TYPE_CLIP,     KMC_WINDOW,   "Área: Editor de clipe",         "Shift+F2", "")        \
    X(CLIP_TRACK_FORWARD, KMC_CLIP,     "Clipe: rastrear para a frente", "Ctrl+T", "")          \
    X(CLIP_TRACK_BACKWARD, KMC_CLIP,    "Clipe: rastrear para trás",     "Ctrl+Shift+T", "")    \
    X(CLIP_TRACK_STEP_FWD, KMC_CLIP,    "Clipe: rastrear um quadro para a frente", "Alt+RightArrow", "") \
    X(CLIP_TRACK_STEP_BACK, KMC_CLIP,   "Clipe: rastrear um quadro para trás", "Alt+LeftArrow", "") \
    X(CLIP_GRAB,          KMC_CLIP,     "Clipe: mover marcadores",       "G", "")               \
    X(CLIP_SELECT_ALL,    KMC_CLIP,     "Clipe: selecionar tudo",        "A", "")               \
    X(CLIP_DESELECT_ALL,  KMC_CLIP,     "Clipe: desmarcar tudo",         "Alt+A", "")           \
    X(CLIP_SELECT_INVERT, KMC_CLIP,     "Clipe: inverter seleção",       "Ctrl+I", "")          \
    X(CLIP_BOX_SELECT,    KMC_CLIP,     "Clipe: seleção por caixa",      "B", "")               \
    X(CLIP_DELETE,        KMC_CLIP,     "Clipe: excluir trackers",       "X", "Delete")         \
    X(CLIP_HIDE,          KMC_CLIP,     "Clipe: ocultar trackers",       "H", "")               \
    X(CLIP_REVEAL,        KMC_CLIP,     "Clipe: mostrar trackers",       "Alt+H", "")           \
    X(CLIP_LOCK,          KMC_CLIP,     "Clipe: travar trackers",        "Ctrl+L", "")          \
    X(CLIP_JOIN,          KMC_CLIP,     "Clipe: juntar trackers",        "Ctrl+J", "")          \
    X(CLIP_CLEAR_AFTER,   KMC_CLIP,     "Clipe: limpar o caminho depois", "Alt+T", "")          \
    X(CLIP_CLEAR_BEFORE,  KMC_CLIP,     "Clipe: limpar o caminho antes", "Shift+Alt+T", "")     \
    X(CLIP_FRAME_ALL,     KMC_CLIP,     "Clipe: enquadrar o clipe",      "Home", "")            \
    X(CLIP_FRAME_SELECTED, KMC_CLIP,    "Clipe: enquadrar os selecionados", "KeypadDecimal", "") \
    X(CLIP_SIDEBAR,       KMC_CLIP,     "Clipe: painel lateral",         "N", "")               \
    X(CLIP_DETECT,        KMC_CLIP,     "Clipe: detectar pontos",        "", "")                \
    X(CLIP_SOLVE,         KMC_CLIP,     "Clipe: resolver a câmera",      "Shift+S", "")         \
    X(CLIP_OPEN,          KMC_CLIP,     "Clipe: abrir clipe",            "Alt+O", "")           \
    X(ROTO_SELECT_ALL,    KMC_ROTO,     "Rotoscopia: selecionar tudo",  "A", "")               \
    X(ROTO_DESELECT_ALL,  KMC_ROTO,     "Rotoscopia: desmarcar tudo",   "Alt+A", "")           \
    X(ROTO_SELECT_INVERT, KMC_ROTO,     "Rotoscopia: inverter seleção", "Ctrl+I", "")          \
    X(ROTO_SELECT_LINKED, KMC_ROTO,     "Rotoscopia: selecionar a forma", "L", "Ctrl+L")       \
    X(ROTO_BOX_SELECT,    KMC_ROTO,     "Rotoscopia: seleção por caixa", "B", "")              \
    X(ROTO_DELETE,        KMC_ROTO,     "Rotoscopia: excluir pontos",   "X", "Delete")         \
    X(ROTO_GRAB,          KMC_ROTO,     "Rotoscopia: mover",            "G", "")               \
    X(ROTO_ROTATE,        KMC_ROTO,     "Rotoscopia: girar",            "R", "")               \
    X(ROTO_SCALE,         KMC_ROTO,     "Rotoscopia: escalar",          "S", "")               \
    X(ROTO_FEATHER_SCALE, KMC_ROTO,     "Rotoscopia: escalar a pluma",  "Alt+S", "")           \
    X(ROTO_KEY_SHAPE,     KMC_ROTO,     "Rotoscopia: keyframe da forma", "I", "")              \
    X(ROTO_KEY_POINTS,    KMC_ROTO,     "Rotoscopia: keyframe dos pontos selecionados", "Shift+I", "") \
    X(ROTO_KEY_CLEAR,     KMC_ROTO,     "Rotoscopia: apagar o keyframe", "Alt+I", "")          \
    X(ROTO_CYCLIC,        KMC_ROTO,     "Rotoscopia: fechar / abrir a forma", "Alt+C", "")     \
    X(ROTO_HANDLE_TYPE,   KMC_ROTO,     "Rotoscopia: tipo de alça",     "V", "")               \
    X(ROTO_TOOL_SELECT,   KMC_ROTO,     "Rotoscopia: ferramenta Selecionar", "W", "")          \
    X(ROTO_TOOL_BEZIER,   KMC_ROTO,     "Rotoscopia: desenhar Bézier",  "P", "")               \
    X(ROTO_TOOL_BSPLINE,  KMC_ROTO,     "Rotoscopia: desenhar B-spline", "Shift+P", "")        \
    X(ROTO_TOOL_FEATHER,  KMC_ROTO,     "Rotoscopia: ferramenta Pluma", "E", "")               \
    X(ROTO_TOOL_AUTO,     KMC_ROTO,     "Rotoscopia: rotoscopia automática", "Alt+W", "")          \
    X(ROTO_TRACK_FWD,     KMC_ROTO,     "Rotoscopia: rastrear para a frente", "Ctrl+T", "")    \
    X(ROTO_TRACK_BACK,    KMC_ROTO,     "Rotoscopia: rastrear para trás", "Shift+Ctrl+T", "") \
    X(ROTO_TRACK_STEP,    KMC_ROTO,     "Rotoscopia: rastrear um quadro", "Alt+T", "")         \
    X(ROTO_AUTO_FWD,      KMC_ROTO,     "Rotoscopia: propagar para a frente", "Ctrl+P", "")    \
    X(ROTO_AUTO_BACK,     KMC_ROTO,     "Rotoscopia: propagar para trás", "Shift+Ctrl+P", "") \
    X(ROTO_FRAME_ALL,     KMC_ROTO,     "Rotoscopia: enquadrar o clipe", "Home", "")           \
    X(ROTO_FRAME_SELECTED, KMC_ROTO,    "Rotoscopia: enquadrar a seleção", "KeypadDecimal", "") \
    X(ROTO_SIDEBAR,       KMC_ROTO,     "Rotoscopia: painel lateral",   "N", "")               \
    X(ROTO_OVERLAY,       KMC_ROTO,     "Rotoscopia: alternar a exibição da máscara", "Z", "") \
    X(DOC_SEARCH,         KMC_MANUAL,   "Manual: pesquisar",             "Ctrl+F", "")          \
    X(DOC_BACK,           KMC_MANUAL,   "Manual: voltar",                "Alt+LeftArrow", "")   \
    X(DOC_FORWARD,        KMC_MANUAL,   "Manual: avançar",               "Alt+RightArrow", "")  \
    X(MODAL_CONFIRM,      KMC_MODAL,    "Transformar: confirmar",        "Enter", "Space")      \
    X(MODAL_CANCEL,       KMC_MODAL,    "Transformar: cancelar",         "Escape", "")          \
    X(MODAL_AXIS_X,       KMC_MODAL,    "Transformar: eixo X",           "X", "")               \
    X(MODAL_AXIS_Y,       KMC_MODAL,    "Transformar: eixo Y",           "Y", "")               \
    X(MODAL_AXIS_Z,       KMC_MODAL,    "Transformar: eixo Z",           "Z", "")               \
    X(MODAL_PLANE_X,      KMC_MODAL,    "Transformar: plano YZ (sem X)", "Shift+X", "")         \
    X(MODAL_PLANE_Y,      KMC_MODAL,    "Transformar: plano ZX (sem Y)", "Shift+Y", "")         \
    X(MODAL_PLANE_Z,      KMC_MODAL,    "Transformar: plano XY (sem Z)", "Shift+Z", "")         \
    X(LOCAL_VIEW,         KMC_VIEW3D,   "Vista local (isolar a seleção)", "KeypadDivide", "")   \
    X(HIDE_UNSELECTED,    KMC_OBJECT,   "Ocultar não selecionados",      "Shift+H", "")         \
    X(EDIT_HIDE,          KMC_EDIT,     "Ocultar selecionados (Modo Edição)", "H", "")          \
    X(EDIT_HIDE_UNSELECTED, KMC_EDIT,   "Ocultar não selecionados (Modo Edição)", "Shift+H", "") \
    X(EDIT_REVEAL,        KMC_EDIT,     "Reexibir ocultos (Modo Edição)", "Alt+H", "")          \
    X(FILE_LINK,          KMC_WINDOW,   "Ligar arquivo (pipeline)",      "Ctrl+Alt+O", "")      \
    X(FILE_APPEND,        KMC_WINDOW,   "Anexar arquivo",                "", "")                \
    /* U3: the tools and shading modes the keymaps of other programs bind (Q/W/E/R, Maya's 4/5/6/7...) */ \
    X(TOOL_SELECT,        KMC_VIEW3D,   "Ferramenta: selecionar",        "", "")                \
    X(TOOL_MOVE,          KMC_VIEW3D,   "Ferramenta: mover",             "", "")                \
    X(TOOL_ROTATE,        KMC_VIEW3D,   "Ferramenta: rotacionar",        "", "")                \
    X(TOOL_SCALE,         KMC_VIEW3D,   "Ferramenta: escalar",           "", "")                \
    X(TOOL_TRANSFORM,     KMC_VIEW3D,   "Ferramenta: transformar",       "", "")                \
    X(SHADING_WIREFRAME,  KMC_VIEW3D,   "Sombreamento: aramado",         "", "")                \
    X(SHADING_SOLID,      KMC_VIEW3D,   "Sombreamento: sólido",          "", "")                \
    X(SHADING_MATERIAL,   KMC_VIEW3D,   "Sombreamento: prévia do material", "", "")             \
    X(SHADING_RENDERED,   KMC_VIEW3D,   "Sombreamento: renderizado",     "", "")                \
    X(ANIM_PIE,          KMC_WINDOW,   "Animação: menu de pizza do animador", "Alt+K", "")    \
    /* Blender 4.5.2's "Grease Pencil Paint Mode" keys. B is its Box Erase: Draw has no key. E erases here \
       as an extra (and E again draws) */                                                      \
    X(GP_DRAW,           KMC_GPENCIL,  "Grease Pencil: desenhar",       "", "")                \
    X(GP_ERASE,          KMC_GPENCIL,  "Grease Pencil: apagar",         "E", "")               \
    X(GP_RADIUS,         KMC_GPENCIL,  "Grease Pencil: raio",           "F", "")               \
    X(GP_BLANK_FRAME,    KMC_GPENCIL,  "Grease Pencil: inserir chave em branco", "Shift+I", "") \
    X(GP_STRENGTH,       KMC_GPENCIL,  "Grease Pencil: força",          "Shift+F", "")         \
    X(GP_KEY_MENU,       KMC_GPENCIL,  "Grease Pencil: menu de chaves", "I", "")               \
    X(GP_MATERIAL_MENU,  KMC_GPENCIL,  "Grease Pencil: menu de materiais", "U", "")            \
    X(GP_LAYER_MENU,     KMC_GPENCIL,  "Grease Pencil: menu de camadas", "Y", "")              \
    X(GP_SMALLER,        KMC_GPENCIL,  "Grease Pencil: diminuir o raio", "LeftBracket", "")    \
    X(GP_BIGGER,         KMC_GPENCIL,  "Grease Pencil: aumentar o raio", "RightBracket", "")   \
    X(GP_BOX_ERASE,      KMC_GPENCIL,  "Grease Pencil: apagar em caixa", "B", "")              \
    X(GPE_DUPLICATE,     KMC_GPENCIL_EDIT, "Grease Pencil: duplicar traços", "Shift+D", "")   \
    X(GPE_DELETE_MENU,   KMC_GPENCIL_EDIT, "Grease Pencil: menu Excluir",   "X", "Delete")    \
    X(GP_INTERPOLATE,    KMC_GPENCIL,  "Grease Pencil: interpolar",     "Ctrl+E", "")          \
    X(GPE_INTERPOLATE,   KMC_GPENCIL_EDIT, "Grease Pencil: interpolar",     "Ctrl+E", "")      \
    X(GP_INTERP_SEQ,     KMC_GPENCIL,  "Grease Pencil: interpolar sequência", "Ctrl+Shift+E", "") \
    X(GPE_INTERP_SEQ,    KMC_GPENCIL_EDIT, "Grease Pencil: interpolar sequência", "Ctrl+Shift+E", "")

#define TL_KM_ENUM(id, ctx, label, d0, d1) KM_##id,
typedef enum KmAction { TL_KM_ACTIONS(TL_KM_ENUM) KM_ACTION_COUNT } KmAction;
#undef TL_KM_ENUM

enum { KM_MOD_CTRL = 1, KM_MOD_SHIFT = 2, KM_MOD_ALT = 4 };
#define KM_SLOTS 2

typedef struct KmChord {
    int key;      // ImGuiKey, 0 = unbound
    uint8_t mods; // KM_MOD_*
} KmChord;

typedef struct Keymap {
    KmChord chord[KM_ACTION_COUNT][KM_SLOTS];
} Keymap;

const char* keymap_action_id(KmAction a);    // stable name used in the config file
const char* keymap_action_label(KmAction a); // UI name, in the current language
KmContext keymap_action_context(KmAction a);
const char* keymap_context_label(KmContext c);
bool keymap_action_repeats(KmAction a);      // fires again while held (frame stepping)

void keymap_default(Keymap* km);
void keymap_reset_action(Keymap* km, KmAction a);
bool keymap_is_default(const Keymap* km, KmAction a);
bool keymap_contexts_overlap(KmContext a, KmContext b);
// Another action (and slot) that uses the same chord in an overlapping context, or -1.
int keymap_conflict(const Keymap* km, KmAction a, int slot, int* other_slot);
// A viewport action that Sculpt Mode doesn't run (its keys go to the brushes, as in Blender)
bool keymap_sculpt_replaces(KmAction a);
bool keymap_texpaint_replaces(KmAction a); // the same for Texture Paint mode (Delete, G / R / S, A...)
// Keymap action whose binding emulates numpad key 0-9 (used by Emulate Numpad), or the key itself.
int keymap_emulated_numpad(int key);

// "Ctrl+Shift+Z" <-> chord. Key names are ImGui's (A, F12, Keypad1, LeftArrow...). Returns false on unknown names.
bool keymap_parse_chord(const char* text, KmChord* out);
void keymap_format_chord(KmChord c, char* out, size_t cap);         // config text
void keymap_display_chord(KmChord c, char* out, size_t cap);        // UI text (key names in the current language)
void keymap_display_action(const Keymap* km, KmAction a, char* out, size_t cap); // both slots, for menus
bool keymap_is_modifier_key(int key);
// The shortcuts of the held modifiers (KM_MOD_*, the status bar shows them as Blender does): the actions bound to a chord
// with exactly those modifiers whose context `applies` accepts, the most specific contexts first (the editor's or mode's,
// then KMC_VIEW3D, then KMC_WINDOW), each chord once (the first wins); KMC_MODAL never. Fills the actions and the slot
// with the chord; returns how many.
int keymap_modifier_actions(const Keymap* km, uint8_t mods, bool (*applies)(void* user, int action), void* user, int* actions,
                            int* slots, int cap);
