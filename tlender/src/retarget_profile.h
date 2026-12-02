// Retarget profiles (onda RG 3, the user's request of 20/11/2026: "criei um rig diferente, aí eu conecto as partes dele
// com a do mocap, salvo e depois eu posso já usar ele para poder adaptar o outro mocap"). PC and Mobile; pure (no
// ImGui, no App): the Retarget window (ui_retarget_profile.c) and the tests (tlender_tests rg-rosto) call it.
//
// A profile keeps everything that ties the mocap to a character's RIG: the body's map (roles -> bones, the control of
// each role, the chains), the options (mode, scale, in place, the feet, the hands, the fingers, the floor, the rest,
// FK first, where the bake goes) with the adjustment per bone, and the face's map (retarget_face.h: the 52
// expressions onto shape keys / bone channels, the gain and the smoothing). It belongs to the rig, not to a file:
// it is recognized by the names of the rig's bones and of its face's shape keys (its signature), so another character
// on the same rig, or the same one in another scene, takes it. The library lives in <settings>/retarget/perfis (one
// .tlrtp per profile); "Export / Import" copies a profile to a file to carry it to another PC.
//
// The .tlrtp is text, one thing per line: "tlrtp 1", "name\t<name>", "bone\t<name>" and "key\t<name>" (the signature),
// the character definition as the .tlend writes it (charmap_write_lines), "param <name> <value>" lines, "offset
// <role code> x y z", "face <on> <gain> <smooth>" and the face map's "map ..." lines (mocap_retarget.h), and "Configurar
// rig" as "rig <limb> mode <n>", "rig <limb> ik", "rig <limb> pole", "rig <limb> switch" and "rig body" lines, each name
// after a tab (bone, or bone, property, FK value, IK value; limbs arm_l, arm_r, leg_l, leg_r; only what is not
// automatic). A line this version does
// not know is skipped.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_retarget.h"
#include "pose_rigout.h"
#include "retarget.h"

typedef struct Scene Scene;
struct RetargetJob;
struct RtFace;
struct CharMap;

#define RTPROF_EXT "tlrtp"

typedef struct RtProfile {
    char name[64];
    // the signature: the rig's bone names and its face's shape key names
    int bone_count, key_count;
    char (*bones)[TL_BONE_NAME_LEN];
    char (*keys)[64];
    // the body
    struct CharMap* map;    // NULL: none (a face alone)
    RetargetParams params;
    bool rig_to_fk;
    PoseRigSetup rig;       // "Configurar rig": each limb's mode, IK control, pole and switch; the body control
    int bake_to;            // RtjBakeTo
    // the face
    bool has_face, face_on;
    float face_gain, face_smooth;
    int face_count;
    MrtMapEntry* face_map;
} RtProfile;

void rtprof_init(RtProfile* p);
void rtprof_free(RtProfile* p);

// The profile of what the job ties now: the target's map, the options and the face (face may be NULL). The target is
// the job's dst, or the face's target when the job has none. false when there is no target.
bool rtprof_capture(RtProfile* p, const char* name, const Scene* s, const struct RetargetJob* j, const struct RtFace* face);
bool rtprof_save(const RtProfile* p, const char* path, char* err, size_t cap);
bool rtprof_load(RtProfile* p, const char* path, char* err, size_t cap); // replaces p

// How well a profile fits an object (an armature, or a mesh for a face alone): 0 when it does not (most of its bone
// names missing, or a role's / a face target's bone gone), up to 1 for the same rig. A different rig never passes
// RTPROF_MATCH.
#define RTPROF_MATCH 0.75f
float rtprof_match(const RtProfile* p, const Scene* s, int object);
// The profile onto an object and the job (and the face, may be NULL): the map copied onto the armature (the bones it
// lacks dropped), the options and the adjustments, the face map kept for this target. Returns the roles mapped (0 for
// a face alone); -1 when nothing could be applied.
int rtprof_apply(const RtProfile* p, Scene* s, int object, struct RetargetJob* j, struct RtFace* face);

// --- The library ---------------------------------------------------------------------------------------------------
// <settings>/retarget/perfis (made). false without a settings folder.
bool rtprof_library_dir(char* out, size_t cap);
// The file of a profile named `name` in a folder (the name made safe for a file name).
void rtprof_path(const char* dir, const char* name, char* out, size_t cap);
typedef struct RtProfInfo {
    char name[64];
    char path[1024];
    float score; // rtprof_list with an object: how well it fits (0: not)
} RtProfInfo;
// The profiles of a folder, by name; with object >= 0 each gets its rtprof_match. Returns how many (at most cap).
int rtprof_list(const char* dir, const Scene* s, int object, RtProfInfo* out, int cap);
// The profile of a folder that fits the object best (score >= RTPROF_MATCH). false: none.
bool rtprof_find(const char* dir, const Scene* s, int object, RtProfInfo* out);
bool rtprof_delete(const char* path); // the profile file removed
