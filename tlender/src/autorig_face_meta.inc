// The face modules' bones in the meta-rig (included by autorig.c before the validation; autorig_face.inc builds them).

#include <string.h>

// The connected chain from a bone (the bone itself first). Returns how many.
static int connected_chain(const Armature* a, int bone, int* out, int cap) {
    int n = 0;
    for (int cur = bone; cur >= 0 && n < cap;) {
        out[n++] = cur;
        int next = -1, count = 0;
        for (int c = 0; c < a->bone_count; c++)
            if (a->bones[c].parent == cur && a->bones[c].connected) {
                if (next < 0) next = c;
                count++;
            }
        if (count != 1 || a->bones[next].rigmod.type != RMOD_NONE) break;
        cur = next;
    }
    return n;
}

// "lid.T.L" <-> "lid.B.L": the other lid's name (false when the name has no ".T" / ".B" part).
static bool lid_partner(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s", name);
    for (char* p = out; p[0] && p[1]; p++)
        if (p[0] == '.' && (p[1] == 'T' || p[1] == 'B') && (p[2] == '.' || p[2] == '\0')) {
            p[1] = p[1] == 'T' ? 'B' : 'T';
            return true;
        }
    return false;
}

static bool starts_with(const char* s, const char* prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

// The lip chains of a lips module: children of the mouth bone named lip.T / lip.B, by side (0 left / center, 1 right).
typedef struct LipChains {
    int start[2][2]; // [top / bottom][left, right], -1
} LipChains;

static void lip_chains(const Armature* a, int mouth, LipChains* lc) {
    for (int i = 0; i < 2; i++) lc->start[i][0] = lc->start[i][1] = -1;
    for (int c = 0; c < a->bone_count; c++) {
        const Bone* b = &a->bones[c];
        if (b->parent != mouth || b->connected || b->rigmod.type != RMOD_NONE) continue;
        int tb = starts_with(b->name, "lip.T") ? 0 : starts_with(b->name, "lip.B") ? 1 : -1;
        if (tb < 0) continue;
        size_t ln = strlen(b->name);
        int side = ln > 2 && (b->name[ln - 2] == '.' || b->name[ln - 2] == '_') && b->name[ln - 1] == 'R' ? 1 : 0;
        if (lc->start[tb][side] < 0) lc->start[tb][side] = c;
    }
}

// The bones a face module covers beside its own chain (the lower lid, the lip chains). Returns how many.
int autorig_module_extra(const Armature* a, int bone, int* out, int cap) {
    if (bone < 0 || bone >= a->bone_count) return 0;
    int type = a->bones[bone].rigmod.type, n = 0;
    if (type == RMOD_EYELID) {
        char pn[TL_BONE_NAME_LEN];
        int p = lid_partner(a->bones[bone].name, pn, sizeof pn) ? armature_find_bone(a, pn) : -1;
        if (p >= 0 && p != bone && a->bones[p].rigmod.type == RMOD_NONE) n = connected_chain(a, p, out, cap);
    } else if (type == RMOD_LIPS) {
        LipChains lc;
        lip_chains(a, bone, &lc);
        for (int i = 0; i < 2; i++)
            for (int s = 0; s < 2; s++)
                if (lc.start[i][s] >= 0 && n < cap) n += connected_chain(a, lc.start[i][s], out + n, cap - n);
    }
    return n;
}


// The eye bone a lid module turns about: its target, or the mirrored name when the target is of the other side.
static int face_eye_bone(const Armature* a, int lid) {
    const char* t = a->bones[lid].rigmod.target;
    size_t ln = strlen(a->bones[lid].name), lt = strlen(t);
    bool lid_r = ln > 2 && a->bones[lid].name[ln - 1] == 'R', t_l = lt > 2 && t[lt - 1] == 'L';
    if (lid_r && t_l) { // a right lid with the left eye named: its own side's eye first
        char mr[TL_BONE_NAME_LEN];
        bone_mirror_name(t, mr, sizeof mr);
        int er = armature_find_bone(a, mr);
        if (er >= 0) return er;
    }
    int e = t[0] ? armature_find_bone(a, t) : -1;
    if (e >= 0) return e;
    char mn[TL_BONE_NAME_LEN];
    bone_mirror_name(t, mn, sizeof mn);
    return strcmp(mn, t) ? armature_find_bone(a, mn) : -1;
}
