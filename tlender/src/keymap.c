#include "keymap.h"

#include "i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

typedef struct ActionInfo {
    const char* id;
    KmContext ctx;
    const char* label;
    const char* def[KM_SLOTS];
} ActionInfo;

#define TL_KM_INFO(id, ctx, label, d0, d1) { #id, ctx, label, { d0, d1 } },
static const ActionInfo ACTIONS[KM_ACTION_COUNT] = { TL_KM_ACTIONS(TL_KM_INFO) };
#undef TL_KM_INFO

const char* keymap_action_id(KmAction a) { return (a >= 0 && a < KM_ACTION_COUNT) ? ACTIONS[a].id : "?"; }
const char* keymap_action_label(KmAction a) { return (a >= 0 && a < KM_ACTION_COUNT) ? tr(ACTIONS[a].label) : "?"; }
KmContext keymap_action_context(KmAction a) { return (a >= 0 && a < KM_ACTION_COUNT) ? ACTIONS[a].ctx : KMC_WINDOW; }

const char* keymap_context_label(KmContext c) {
    static const char* const names[] = { N_("Janela"),         N_("Viewport 3D"), N_("Modo Objeto"),
                                            N_("Modo Edição"),    N_("Modo Pose"),   N_("Pintura de pesos"),
                                            N_("Linha do tempo"), N_("Outliner"),    N_("Editor de UV"),
                                            N_("Dope Sheet / Editor de gráficos"), N_("AnimGraph"), N_("Manual"),
                                            N_("Editor de imagem"), N_("Editor de shader"), N_("Propriedades"),
                                            N_("Seletor de personagem"), N_("Modo Edição (malha)"),
                                            N_("Modo Edição (armature)"), N_("Modo Edição (curva)"), N_("Modo Sculpt"),
                                            N_("Navegador de assets"), N_("Pintura de textura"),
                                            N_("Transformação (G/R/S)"), N_("Sequenciador"),
                                            N_("Editor de clipe"), N_("Rotoscopia"), N_("Modo Desenho"),
                                            N_("Modo Edição (Grease Pencil)") };
    _Static_assert(sizeof names / sizeof names[0] == KMC_COUNT, "one name per keymap context");
    return (c >= 0 && c < KMC_COUNT) ? tr(names[c]) : "?";
}

bool keymap_action_repeats(KmAction a) { return a == KM_FRAME_PREV || a == KM_FRAME_NEXT; }

// --- Key names ----------------------------------------------------------------------------------

typedef struct KeyName {
    int key;
    const char* id;      // config / ImGui name
    const char* display; // interface (msgid)
} KeyName;

static const KeyName SPECIAL[] = {
    { ImGuiKey_Tab, "Tab", "Tab" },
    { ImGuiKey_LeftArrow, "LeftArrow", N_("Seta esquerda") },
    { ImGuiKey_RightArrow, "RightArrow", N_("Seta direita") },
    { ImGuiKey_UpArrow, "UpArrow", N_("Seta para cima") },
    { ImGuiKey_DownArrow, "DownArrow", N_("Seta para baixo") },
    { ImGuiKey_PageUp, "PageUp", "Page Up" },
    { ImGuiKey_PageDown, "PageDown", "Page Down" },
    { ImGuiKey_Home, "Home", "Home" },
    { ImGuiKey_End, "End", "End" },
    { ImGuiKey_Insert, "Insert", "Insert" },
    { ImGuiKey_Delete, "Delete", "Delete" },
    { ImGuiKey_Backspace, "Backspace", "Backspace" },
    { ImGuiKey_Space, "Space", N_("Espaço") },
    { ImGuiKey_Enter, "Enter", "Enter" },
    { ImGuiKey_Escape, "Escape", "Esc" },
    { ImGuiKey_Apostrophe, "Apostrophe", "'" },
    { ImGuiKey_Comma, "Comma", "," },
    { ImGuiKey_Minus, "Minus", "-" },
    { ImGuiKey_Period, "Period", "." },
    { ImGuiKey_Slash, "Slash", "/" },
    { ImGuiKey_Semicolon, "Semicolon", ";" },
    { ImGuiKey_Equal, "Equal", "=" },
    { ImGuiKey_LeftBracket, "LeftBracket", "[" },
    { ImGuiKey_Backslash, "Backslash", "\\" },
    { ImGuiKey_RightBracket, "RightBracket", "]" },
    { ImGuiKey_GraveAccent, "GraveAccent", "`" },
    { ImGuiKey_KeypadDecimal, "KeypadDecimal", "Numpad ." },
    { ImGuiKey_KeypadDivide, "KeypadDivide", "Numpad /" },
    { ImGuiKey_KeypadMultiply, "KeypadMultiply", "Numpad *" },
    { ImGuiKey_KeypadSubtract, "KeypadSubtract", "Numpad -" },
    { ImGuiKey_KeypadAdd, "KeypadAdd", "Numpad +" },
    { ImGuiKey_KeypadEnter, "KeypadEnter", "Numpad Enter" },
};

static bool key_name(int key, char* id, size_t id_cap, char* display, size_t disp_cap) {
    char a[32] = "", b[32] = "";
    if (key >= ImGuiKey_A && key <= ImGuiKey_Z) {
        snprintf(a, sizeof a, "%c", 'A' + (key - ImGuiKey_A));
        snprintf(b, sizeof b, "%s", a);
    } else if (key >= ImGuiKey_0 && key <= ImGuiKey_9) {
        snprintf(a, sizeof a, "%d", key - ImGuiKey_0);
        snprintf(b, sizeof b, "%s", a);
    } else if (key >= ImGuiKey_F1 && key <= ImGuiKey_F12) {
        snprintf(a, sizeof a, "F%d", key - ImGuiKey_F1 + 1);
        snprintf(b, sizeof b, "%s", a);
    } else if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) {
        snprintf(a, sizeof a, "Keypad%d", key - ImGuiKey_Keypad0);
        snprintf(b, sizeof b, "Numpad %d", key - ImGuiKey_Keypad0);
    } else {
        for (size_t i = 0; i < sizeof SPECIAL / sizeof SPECIAL[0]; i++)
            if (SPECIAL[i].key == key) {
                snprintf(a, sizeof a, "%s", SPECIAL[i].id);
                snprintf(b, sizeof b, "%s", tr(SPECIAL[i].display));
            }
        if (!a[0]) return false;
    }
    if (id) snprintf(id, id_cap, "%s", a);
    if (display) snprintf(display, disp_cap, "%s", b);
    return true;
}

static int key_from_name(const char* s) {
    size_t n = strlen(s);
    if (n == 1 && isalpha((unsigned char)s[0])) return ImGuiKey_A + (toupper((unsigned char)s[0]) - 'A');
    if (n == 1 && isdigit((unsigned char)s[0])) return ImGuiKey_0 + (s[0] - '0');
    if ((s[0] == 'F' || s[0] == 'f') && n >= 2 && n <= 3 && isdigit((unsigned char)s[1])) {
        int f = 0;
        if (sscanf(s + 1, "%d", &f) == 1 && f >= 1 && f <= 12) return ImGuiKey_F1 + f - 1;
    }
    if (strncmp(s, "Keypad", 6) == 0 && n == 7 && isdigit((unsigned char)s[6])) return ImGuiKey_Keypad0 + (s[6] - '0');
    for (size_t i = 0; i < sizeof SPECIAL / sizeof SPECIAL[0]; i++)
        if (strcmp(SPECIAL[i].id, s) == 0) return SPECIAL[i].key;
    return 0;
}

bool keymap_is_modifier_key(int key) {
    return key == ImGuiKey_LeftCtrl || key == ImGuiKey_RightCtrl || key == ImGuiKey_LeftShift || key == ImGuiKey_RightShift ||
           key == ImGuiKey_LeftAlt || key == ImGuiKey_RightAlt || key == ImGuiKey_LeftSuper || key == ImGuiKey_RightSuper ||
           key == ImGuiMod_Ctrl || key == ImGuiMod_Shift || key == ImGuiMod_Alt || key == ImGuiMod_Super;
}

bool keymap_parse_chord(const char* text, KmChord* out) {
    KmChord c = { 0, 0 };
    char buf[96];
    snprintf(buf, sizeof buf, "%s", text ? text : "");
    // trim
    char* s = buf;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    if (!*s) {
        *out = c;
        return true; // empty = unbound
    }
    char* tok = s;
    for (;;) {
        char* plus = strchr(tok, '+');
        if (plus && plus[1] == '\0') plus = NULL; // a trailing '+' cannot be a separator
        if (plus) *plus = '\0';
        if (strcmp(tok, "Ctrl") == 0) c.mods |= KM_MOD_CTRL;
        else if (strcmp(tok, "Shift") == 0) c.mods |= KM_MOD_SHIFT;
        else if (strcmp(tok, "Alt") == 0) c.mods |= KM_MOD_ALT;
        else {
            if (plus) return false; // the key must come last
            c.key = key_from_name(tok);
            if (!c.key) return false;
        }
        if (!plus) break;
        tok = plus + 1;
    }
    if (!c.key) return false;
    *out = c;
    return true;
}

static void format(KmChord c, char* out, size_t cap, bool display) {
    out[0] = '\0';
    if (!c.key) {
        if (display) snprintf(out, cap, "—");
        return;
    }
    char id[32], disp[32];
    if (!key_name(c.key, id, sizeof id, disp, sizeof disp)) snprintf(id, sizeof id, "?%d", c.key), snprintf(disp, sizeof disp, "?");
    snprintf(out, cap, "%s%s%s%s", (c.mods & KM_MOD_CTRL) ? "Ctrl+" : "", (c.mods & KM_MOD_SHIFT) ? "Shift+" : "",
             (c.mods & KM_MOD_ALT) ? "Alt+" : "", display ? disp : id);
}

void keymap_format_chord(KmChord c, char* out, size_t cap) { format(c, out, cap, false); }
void keymap_display_chord(KmChord c, char* out, size_t cap) { format(c, out, cap, true); }

void keymap_display_action(const Keymap* km, KmAction a, char* out, size_t cap) {
    out[0] = '\0';
    size_t len = 0;
    for (int s = 0; s < KM_SLOTS; s++) {
        KmChord c = km->chord[a][s];
        if (!c.key) continue;
        char t[48];
        keymap_display_chord(c, t, sizeof t);
        len += (size_t)snprintf(out + len, len < cap ? cap - len : 0, "%s%s", len ? " / " : "", t);
        if (len >= cap) break;
    }
}

void keymap_reset_action(Keymap* km, KmAction a) {
    for (int s = 0; s < KM_SLOTS; s++) {
        KmChord c = { 0, 0 };
        keymap_parse_chord(ACTIONS[a].def[s], &c);
        km->chord[a][s] = c;
    }
}

void keymap_default(Keymap* km) {
    memset(km, 0, sizeof *km);
    for (int a = 0; a < KM_ACTION_COUNT; a++) keymap_reset_action(km, (KmAction)a);
}

bool keymap_is_default(const Keymap* km, KmAction a) {
    for (int s = 0; s < KM_SLOTS; s++) {
        KmChord c = { 0, 0 };
        keymap_parse_chord(ACTIONS[a].def[s], &c);
        if (c.key != km->chord[a][s].key || c.mods != km->chord[a][s].mods) return false;
    }
    return true;
}

bool keymap_contexts_overlap(KmContext a, KmContext b) {
    if (a == b) return true;
    if (a == KMC_MODAL || b == KMC_MODAL) return false; // the modal transform owns the keyboard
    if (a == KMC_WINDOW || b == KMC_WINDOW) return true;
    // The timeline, the Outliner, Properties, the UV and Image Editors replace the viewport keys while the mouse is over them.
    if (a == KMC_TIMELINE || b == KMC_TIMELINE || a == KMC_OUTLINER || b == KMC_OUTLINER || a == KMC_UV || b == KMC_UV ||
        a == KMC_ANIM_EDITOR || b == KMC_ANIM_EDITOR || a == KMC_ANIMGRAPH || b == KMC_ANIMGRAPH || a == KMC_MANUAL ||
        b == KMC_MANUAL || a == KMC_IMAGE || b == KMC_IMAGE || a == KMC_NODE || b == KMC_NODE || a == KMC_PROPERTIES ||
        b == KMC_PROPERTIES || a == KMC_PICKER || b == KMC_PICKER || a == KMC_ASSETS || b == KMC_ASSETS || a == KMC_SEQUENCER || a == KMC_CLIP || b == KMC_CLIP || a == KMC_ROTO || b == KMC_ROTO ||
        b == KMC_SEQUENCER)
        return false;
    if (a == KMC_VIEW3D || b == KMC_VIEW3D) return true;
    // the mesh, armature and curve tools are Edit Mode tools too (but never at once)
    if (a == KMC_EDIT && (b == KMC_MESH || b == KMC_ARMATURE || b == KMC_CURVE)) return true;
    if (b == KMC_EDIT && (a == KMC_MESH || a == KMC_ARMATURE || a == KMC_CURVE))
        return true;
    return false; // two modes (object, edit, pose, paint) never run at once
}

// The viewport actions Sculpt Mode doesn't run (its brushes and menus take their keys, as in Blender)
static bool sculpt_replaces(int a, int b) {
    // Sculpt Mode, Texture Paint and the paint modes (Weight Paint, hair) win over every generic viewport key (input_action skips the viewport one there)
    return (ACTIONS[a].ctx == KMC_SCULPT || ACTIONS[a].ctx == KMC_TEXPAINT || ACTIONS[a].ctx == KMC_PAINT ||
            ACTIONS[a].ctx == KMC_GPENCIL || ACTIONS[a].ctx == KMC_GPENCIL_EDIT) && ACTIONS[b].ctx == KMC_VIEW3D;
}

bool keymap_sculpt_replaces(KmAction a) { return sculpt_replaces(KM_SCULPT_DRAW, a); }
bool keymap_texpaint_replaces(KmAction a) { return sculpt_replaces(KM_TP_TOOL_PAINT, a); }

// Animation-editor actions that only one of the editors runs, so they may share a key (Blender: R is the keyframe type
// menu in the Dope Sheet and rotate in the Graph Editor; anim_editor_keys checks the editor).
static bool editor_exclusive(int a, int b) {
    return (a == KM_AE_ROTATE && b == KM_AE_KEYTYPE_MENU) || (a == KM_AE_KEYTYPE_MENU && b == KM_AE_ROTATE);
}

int keymap_conflict(const Keymap* km, KmAction a, int slot, int* other_slot) {
    KmChord c = km->chord[a][slot];
    if (!c.key) return -1;
    for (int b = 0; b < KM_ACTION_COUNT; b++) {
        if (!keymap_contexts_overlap(ACTIONS[a].ctx, ACTIONS[b].ctx)) continue;
        if (sculpt_replaces(a, b) || sculpt_replaces(b, a) || editor_exclusive(a, b)) continue;
        for (int s = 0; s < KM_SLOTS; s++) {
            if (b == (int)a && s == slot) continue;
            KmChord d = km->chord[b][s];
            if (d.key == c.key && d.mods == c.mods) {
                if (other_slot) *other_slot = s;
                return b;
            }
        }
    }
    return -1;
}

int keymap_emulated_numpad(int key) {
    if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return ImGuiKey_Keypad0 + (key - ImGuiKey_0);
    return key;
}

int keymap_modifier_actions(const Keymap* km, uint8_t mods, bool (*applies)(void* user, int action), void* user, int* actions,
                            int* slots, int cap) {
    int n = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int a = 0; a < KM_ACTION_COUNT && n < cap; a++) {
            KmContext ctx = keymap_action_context((KmAction)a);
            int rank = ctx == KMC_WINDOW ? 2 : ctx == KMC_VIEW3D ? 1 : 0;
            if (rank != pass || ctx == KMC_MODAL || (applies && !applies(user, a))) continue;
            for (int sl = 0; sl < KM_SLOTS; sl++) {
                KmChord c = km->chord[a][sl];
                if (!c.key || c.mods != mods || keymap_is_modifier_key(c.key)) continue;
                bool dup = false;
                for (int k = 0; k < n && !dup; k++) {
                    KmChord o = km->chord[actions[k]][slots[k]];
                    dup = o.key == c.key && o.mods == c.mods;
                }
                if (!dup) {
                    actions[n] = a;
                    slots[n] = sl;
                    n++;
                }
                break;
            }
        }
    return n;
}
