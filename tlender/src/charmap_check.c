// The report of a character definition (plan item AM10, charmap.h): what is missing and why, what is in doubt, and
// what the class of the rig means. Shown with Check Rig (ui_charmap.c). Pure (no ImGui, no Scene).
#include <stdio.h>
#include <string.h>

#include "charmap.h"
#include "i18n.h"

static const char* const REASON_NAME[CCR_COUNT] = {
    "",
    N_("tem todos os papéis principais, proporções de pessoa e nenhum membro a mais"),
    N_("é um bípede, mas faltam papéis principais"),
    N_("é um bípede com membros a mais (braços, pernas, cauda ou asas)"),
    N_("é um bípede com braços e pernas fora das proporções de uma pessoa"),
    N_("tem a coluna na horizontal e pernas na frente e atrás"),
    N_("tem três ou mais pares de pernas"),
    N_("não tem corpo de pessoa, só cadeias de ossos"),
    N_("os ossos têm nomes de peças de máquina"),
    N_("nada foi reconhecido"),
};
const char* charmap_class_reason_name(int r) { return r > 0 && r < CCR_COUNT ? REASON_NAME[r] : REASON_NAME[CCR_NOTHING]; }

const char* charmap_class_path(int rig_class) {
    switch (rig_class) {
    case CRC_HUMANOID: return N_("Movimento de pessoa serve direto (retarget e movimento gerado)");
    case CRC_NEAR_HUMAN: return N_("Movimento de pessoa serve com ajustes (o que falta ou sobra fica de fora)");
    case CRC_QUADRUPED: return N_("Movimento de pessoa não serve: movimento de quadrúpede ou procedural");
    case CRC_NON_HUMAN: return N_("Movimento de pessoa não serve: movimento procedural pelas cadeias");
    case CRC_MECHANICAL: return N_("Rig mecânico: animado pelos seus controles e drivers");
    default: return N_("Sem caminho definido: analise o rig ou escolha os papéis na tela de correspondência");
    }
}

static const char* const KIND_NAME[CCHK_COUNT] = {
    N_("Falta"), N_("Osso que não existe mais"), N_("Em dúvida"), N_("Só de um lado"), N_("Pose de descanso"), N_("Sem dedos"),
    N_("Membro a mais"), N_("Sem limites de junta"),
};
const char* charmap_check_kind_name(int k) { return k >= 0 && k < CCHK_COUNT ? KIND_NAME[k] : ""; }

static const char* const WHY_NAME[CCW_COUNT] = {
    "",
    N_("o papel acima dele também não tem osso"),
    N_("o osso do papel acima não tem nenhum osso livre abaixo"),
    N_("há mais de um osso livre abaixo do papel acima; escolha na tela de correspondência"),
};
const char* charmap_check_why_name(int w) { return w >= 0 && w < CCW_COUNT ? WHY_NAME[w] : ""; }

static bool bone_in_chain(const Armature* a, const CharMap* m, int b) {
    for (int i = 0; i < m->chain_count; i++) {
        int first = armature_find_bone(a, m->chains[i].first), last = armature_find_bone(a, m->chains[i].last);
        if (first >= 0 && last >= 0 && armature_bone_is_ancestor(a, first, b) && (b == last || armature_bone_is_ancestor(a, b, last))) return true;
    }
    return false;
}

static void add(CharCheckItem* out, int cap, int* n, int kind, int role, int chain, int why, int bone, bool error, bool fixable) {
    if (out && *n < cap) {
        CharCheckItem* it = &out[*n];
        it->kind = kind, it->role = role, it->chain = chain, it->why = why, it->bone = bone, it->error = error, it->fixable = fixable;
    }
    (*n)++;
}

int charmap_check(const Armature* a, const CharMap* m, CharCheckItem* out, int cap) {
    if (!a || !m) return 0;
    int n = 0;
    bool person = m->rig_class == CRC_HUMANOID || m->rig_class == CRC_NEAR_HUMAN || m->rig_class == CRC_UNKNOWN;
    // errors: bones that are gone, main roles missing
    for (int r = CR_NONE + 1; r < CR_COUNT; r++)
        if (m->roles[r].bone[0] && armature_find_bone(a, m->roles[r].bone) < 0) add(out, cap, &n, CCHK_BONE_GONE, r, -1, CCW_NONE, -1, true, true);
    for (int i = 0; i < m->chain_count; i++)
        if (armature_find_bone(a, m->chains[i].first) < 0 || armature_find_bone(a, m->chains[i].last) < 0)
            add(out, cap, &n, CCHK_BONE_GONE, CR_NONE, i, CCW_NONE, -1, true, true);
    for (int r = CR_NONE + 1; person && r < CR_COUNT; r++) {
        if (!charrole_main(r) || m->roles[r].bone[0]) continue;
        int up = charmap_parent_role(m, r), pb = up != CR_NONE ? charmap_bone(a, m, up) : -1;
        int why = CCW_NO_PARENT, bone = -1;
        if (pb >= 0) {
            int free_kids = 0, first = -1;
            for (int b = 0; b < a->bone_count; b++) {
                if (a->bones[b].parent != pb || charmap_role_of_bone(m, a->bones[b].name) != CR_NONE || bone_in_chain(a, m, b)) continue;
                if (first < 0) first = b;
                free_kids++;
            }
            why = free_kids == 0 ? CCW_NO_CANDIDATE : free_kids > 1 ? CCW_AMBIGUOUS : CCW_NONE;
            bone = free_kids == 1 ? first : pb;
        }
        add(out, cap, &n, CCHK_MISSING_MAIN, r, -1, why, bone, true, false);
    }
    // warnings
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const CharRoleMap* rm = &m->roles[r];
        int b = rm->bone[0] ? armature_find_bone(a, rm->bone) : -1;
        if (b < 0) continue;
        if (rm->confidence < 0.6f && rm->source != CSRC_MANUAL) add(out, cap, &n, CCHK_LOW_CONFIDENCE, r, -1, CCW_NONE, b, false, false);
        int mr = charrole_mirror(r);
        if (mr != r && !m->roles[mr].bone[0] && !charrole_main(mr)) add(out, cap, &n, CCHK_ONE_SIDED, r, -1, CCW_NONE, b, false, false);
    }
    if (person && (m->rest_pose == CRP_OTHER)) add(out, cap, &n, CCHK_REST_POSE, CR_NONE, -1, CCW_NONE, charmap_bone(a, m, CR_UPPER_ARM_L), false, false);
    // notes
    if (person) {
        for (int side = 0; side < 2; side++) {
            int d = side ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
            if (!m->roles[CR_HAND_L + d].bone[0]) continue;
            bool fingers = false;
            for (int r = CR_THUMB1_L; r <= CR_PINKY3_L; r++) fingers = fingers || m->roles[r + d].bone[0];
            if (!fingers) add(out, cap, &n, CCHK_NO_FINGERS, CR_HAND_L + d, -1, CCW_NONE, charmap_bone(a, m, CR_HAND_L + d), false, false);
        }
        for (int i = 0; i < m->chain_count; i++) {
            int k = m->chains[i].kind;
            if (k != CCK_LEG && k != CCK_ARM && k != CCK_WING && k != CCK_TENTACLE && k != CCK_TAIL) continue;
            int b = armature_find_bone(a, m->chains[i].first);
            if (b >= 0) add(out, cap, &n, CCHK_EXTRA_LIMB, CR_NONE, i, CCW_NONE, b, false, false);
        }
        bool limits = false;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) limits = limits || m->roles[r].has_limit;
        if (!limits && charmap_mapped_count(m) > 0) add(out, cap, &n, CCHK_NO_LIMITS, CR_NONE, -1, CCW_NONE, -1, false, false);
    }
    return n;
}

void charmap_check_text(const Armature* a, const CharMap* m, const CharCheckItem* it, char* out, size_t cap) {
    char label[80] = "";
    if (it->role != CR_NONE) charrole_label(it->role, label, sizeof label);
    else if (it->chain >= 0 && it->chain < m->chain_count) snprintf(label, sizeof label, "%s", m->chains[it->chain].name);
    const char* kind = tr(charmap_check_kind_name(it->kind));
    switch (it->kind) {
    case CCHK_MISSING_MAIN:
        if (it->why != CCW_NONE) snprintf(out, cap, "%s: %s (%s)", kind, label, tr(charmap_check_why_name(it->why)));
        else if (it->bone >= 0 && it->bone < a->bone_count) snprintf(out, cap, tr("%s: %s (candidato: %s)"), kind, label, a->bones[it->bone].name);
        else snprintf(out, cap, "%s: %s", kind, label);
        break;
    case CCHK_BONE_GONE:
        snprintf(out, cap, "%s: %s > %s", kind, label, it->role != CR_NONE ? m->roles[it->role].bone : m->chains[it->chain].first);
        break;
    case CCHK_LOW_CONFIDENCE:
        snprintf(out, cap, "%s: %s = %s (%.0f%%)", kind, label, m->roles[it->role].bone, 100.0 * (double)m->roles[it->role].confidence);
        break;
    case CCHK_REST_POSE: snprintf(out, cap, "%s: %s", kind, tr("o rig não descansa em T nem em A; use Pôr em T-pose antes de retargetar")); break;
    case CCHK_NO_LIMITS: snprintf(out, cap, "%s: %s", kind, tr("as ferramentas de pose dobram as juntas para qualquer lado")); break;
    default: snprintf(out, cap, "%s: %s", kind, label); break;
    }
}
