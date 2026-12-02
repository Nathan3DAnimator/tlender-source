// tlender_tests rig-inspect <file> (.blend, .fbx or .tlend; read only): what the Retarget finds in a character — each
// armature's rig system, the skeleton of the library it is, the roles mapped and the main ones missing, a control rig or
// not, the IK constraints of the limbs (owner, target, pole) and the IK/FK switch properties; each mesh's shape keys and
// the bones whose transforms drive shape keys (a face panel beside the head). The plan of 20/11/2026 (retarget on every
// auto-rig, the user's series characters) starts from it. Prints only.
#include "blend_import.h"
#include "io_fbx.h"
#include "pose_rigout.h"
#include "retarget_job.h"
#include "skeleton_lib.h"

static const char* rin_system(const Armature* a) {
    int arp = 0, rigify = 0, mixamo = 0, cc = 0, ue = 0, mh = 0, daz = 0, vrm = 0;
    for (int b = 0; b < a->bone_count; b++) {
        const char* n = a->bones[b].name;
        if (!strncmp(n, "c_", 2) || strstr(n, "_ref.") || !strncmp(n, "c_traj", 6)) arp++;
        if (!strncmp(n, "ORG-", 4) || !strncmp(n, "DEF-", 4) || !strncmp(n, "MCH-", 4)) rigify++;
        if (strstr(n, "mixamorig")) mixamo++;
        if (!strncmp(n, "CC_Base_", 8) || !strncmp(n, "RL_", 3)) cc++;
        if (!strcmp(n, "pelvis") || !strcmp(n, "spine_01") || !strcmp(n, "thigh_l") || !strcmp(n, "ik_foot_root")) ue++;
        if (!strncmp(n, "FACIAL_", 7) || strstr(n, "spine_04") || strstr(n, "_metacarpal_")) mh++;
        if (!strcmp(n, "lThighBend") || !strcmp(n, "rShldrBend") || !strcmp(n, "abdomenLower")) daz++;
        if (!strncmp(n, "J_Bip_", 6) || !strncmp(n, "J_Adj_", 6) || !strncmp(n, "J_Sec_", 6)) vrm++;
    }
    if (arp > 20) return "Auto-Rig Pro";
    if (rigify > 20) return "Rigify";
    if (mixamo > 10) return "Mixamo";
    if (cc > 10) return "Character Creator / iClone";
    if (mh > 10 && ue) return "MetaHuman";
    if (ue >= 3) return "Unreal (Mannequin)";
    if (daz >= 2) return "Daz Genesis";
    if (vrm > 5) return "VRoid / VRM";
    return "próprio (nenhum auto-rig conhecido)";
}

static int rig_inspect(const char* path) {
    static Scene s;
    char err[512] = "";
    scene_init_empty(&s);
    bool ok;
    if (strstr(path, ".tlend")) ok = scene_load_file(&s, NULL, path, err, sizeof err);
    else if (strstr(path, ".fbx") || strstr(path, ".FBX")) {
        IoImportOptions io;
        io_import_options_default(&io);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        ok = fbx_import_file(&s, path, &io, &rep, err, sizeof err);
    } else {
        BlendImportOptions o;
        blend_import_options_default(&o);
        // read only: the packed images go to a temporary folder, never next to the user's file
        static char texdir[600];
        snprintf(texdir, sizeof texdir, "%s/tlender_rig_inspect_textures", getenv("TEMP") ? getenv("TEMP") : ".");
        o.textures_dir = texdir;
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        blend_import_free(&imp);
    }
    if (!ok) {
        printf("não abriu %s: %s\n", path, err);
        return 1;
    }
    rig_touch(&s);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    printf("== %s: %d objetos\n", path, s.object_count);
    for (int i = 0; i < s.object_count; i++) {
        Armature* a = object_armature(&s, &s.objects[i]);
        if (!a || s.objects[i].type != OBJ_ARMATURE) continue;
        int how = -1;
        bool mapped = rtjob_map_armature(&s, i, &how);
        a = object_armature(&s, &s.objects[i]);
        int known = skellib_detect(a), miss[64], nm = a->charmap ? charmap_missing_main(a->charmap, miss, 64) : -1;
        printf("\n-- armature \"%s\": %d ossos; sistema: %s; esqueleto da biblioteca: %s\n", s.objects[i].name, a->bone_count, rin_system(a),
               known >= 0 ? skellib_code(known) : "-");
        printf("   mapa: %s (%s), %d papéis, %d principais faltando", mapped ? "ok" : "SEM QUADRIL", how == 0 ? "o do arquivo" : how == 1 ? "pela biblioteca" : how == 2 ? "analisado" : "-",
               a->charmap ? charmap_mapped_count(a->charmap) : 0, nm);
        for (int k = 0; k < nm && k < 12; k++) {
            char l[64];
            charrole_label(miss[k], l, sizeof l);
            printf("%s%s", k ? ", " : ": ", l);
        }
        printf("\n   classe: %s", a->charmap ? charmap_class_code(a->charmap->rig_class) : "-");
        printf("\n   rig de controles: %s; chave IK/FK própria em IK: %s\n", a->charmap && poserig_is_control_rig(a, a->charmap) ? "sim" : "não",
               poserig_own_switch(&s, i) ? "sim" : "não");
        static const int limbs[] = { CR_HAND_L, CR_HAND_R, CR_FOOT_L, CR_FOOT_R, CR_FOREARM_L, CR_FOREARM_R, CR_SHIN_L, CR_SHIN_R };
        for (int k = 0; a->charmap && k < 8; k++) {
            const CharRoleMap* rm = &a->charmap->roles[limbs[k]];
            char l[64];
            charrole_label(limbs[k], l, sizeof l);
            printf("   %-14s osso %-24s controle %-24s\n", l, rm->bone[0] ? rm->bone : "-", rm->control[0] ? rm->control : "-");
        }
        if (a->charmap) { // every role mapped, and the chains
            printf("   papéis (%s):", a->charmap->convention[0] ? a->charmap->convention : "sem convenção");
            for (int r = CR_NONE + 1; r < CR_COUNT; r++)
                if (a->charmap->roles[r].bone[0]) printf(" %s=%s", charrole_code(r), a->charmap->roles[r].bone);
            printf("\n   cadeias:");
            for (int c = 0; c < a->charmap->chain_count; c++)
                printf(" %s(%s..%s)", a->charmap->chains[c].name, a->charmap->chains[c].first, a->charmap->chains[c].last);
            printf("\n");
        }
        if (getenv("TLENDER_RIG_BONES")) { // the skin the map reads, and the meshes hung from bones
            unsigned char* skin = calloc((size_t)a->bone_count + 1, 1);
            bool use = skin && rtjob_skin_bones(&s, i, skin);
            int ns = 0, hung = 0, weighted = 0;
            for (int b = 0; b < a->bone_count; b++) ns += skin && skin[b];
            for (int o = 0; o < s.object_count; o++) {
                if (s.objects[o].type != OBJ_MESH || s.objects[o].parent != i) continue;
                if (s.objects[o].parent_type == PARENT_BONE) hung++;
                else if (s.objects[o].deform_armature == i || s.objects[o].deform_modifier) weighted++;
            }
            printf("   pele: %d ossos com pesos (usada pelo mapa: %s); malhas presas a um osso %d, com Armature %d%c", ns, use ? "sim" : "não", hung, weighted, 10);
            free(skin);
        }
        if (getenv("TLENDER_RIG_BONES")) { // the object's world matrix (its axes: a Y-up import is turned by it)
            mat4 w = object_matrix(&s.objects[i]);
            printf("   objeto: X (%.2f %.2f %.2f) Y (%.2f %.2f %.2f) Z (%.2f %.2f %.2f)%c", w.m[0], w.m[1], w.m[2], w.m[4], w.m[5], w.m[6],
                   w.m[8], w.m[9], w.m[10], 10);
        }
        if (getenv("TLENDER_RIG_BONES")) { // every bone: its parent, deform, weights, constraints (to see why a map is missing)
            unsigned char* skin = calloc((size_t)a->bone_count + 1, 1);
            bool use = skin && rtjob_skin_bones(&s, i, skin);
            for (int b = 0; b < a->bone_count; b++) {
                const Bone* bb = &a->bones[b];
                printf("   osso %-28s pai %-24s %s %s cons %d  cabeça %.3f %.3f %.3f  cauda %.3f %.3f %.3f%c", bb->name,
                       bb->parent >= 0 ? a->bones[bb->parent].name : "-", bb->deform ? "deforma" : "-      ",
                       use ? (skin[b] ? "pesos" : "-    ") : "", bb->con_count, bb->head.x, bb->head.y, bb->head.z, bb->tail.x, bb->tail.y,
                       bb->tail.z, 10);
            }
            free(skin);
        }
        int iks = 0;
        for (int b = 0; b < a->bone_count; b++)
            for (int c = 0; c < a->bones[b].con_count; c++) {
                const BoneConstraint* bc = &a->bones[b].cons[c];
                if (bc->type != CON_IK) continue;
                if (iks++ < 12)
                    printf("   IK em %-24s alvo %-24s polo %-24s cadeia %d %s\n", a->bones[b].name, bc->target, bc->pole[0] ? bc->pole : "-",
                           bc->chain, bc->enabled ? "" : "(desligado)");
            }
        printf("   %d restrições IK\n", iks);
        int np = 0;
        for (int p = 0; p < s.rig.prop_count; p++) {
            const CustomProp* cp = &s.rig.props[p];
            if (cp->object != i) continue;
            char low[96];
            snprintf(low, sizeof low, "%s", cp->name);
            for (char* c = low; *c; c++) *c = (char)tolower((unsigned char)*c);
            if (!strstr(low, "ik") && !strstr(low, "fk") && !strstr(low, "switch")) continue;
            if (np++ < 16) printf("   propriedade %s[%s] = %g\n", cp->bone[0] ? cp->bone : "(objeto)", cp->name, cp->value);
        }
        printf("   %d propriedades IK/FK\n", np);
        if (getenv("RIG_INSPECT_BONES"))
            for (int b = 0; b < a->bone_count; b++) {
                const Bone* bo = &a->bones[b];
                printf("     %-22s pai %-20s %s%s", bo->name, bo->parent >= 0 ? a->bones[bo->parent].name : "-", bo->deform ? "deforma" : "       ",
                       bo->connected ? " ligado" : "");
                for (int c = 0; c < bo->con_count; c++) printf(" [%s>%s]", constraint_type_name(bo->cons[c].type), bo->cons[c].target);
                if (atoi(getenv("RIG_INSPECT_BONES")) >= 2) // where it is (rest, armature space)
                    printf(" (%.3f %.3f %.3f)>(%.3f %.3f %.3f)", bo->head.x, bo->head.y, bo->head.z, bo->tail.x, bo->tail.y, bo->tail.z);
                printf("\n");
            }
    }
    // the faces: shape keys and what drives them
    for (int i = 0; i < s.object_count; i++) {
        const Object* o = &s.objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || !s.meshes[o->mesh].sk || s.meshes[o->mesh].sk->count <= 1) continue;
        const ShapeKeys* sk = s.meshes[o->mesh].sk;
        printf("\n-- malha \"%s\": %d shape keys:", o->name, sk->count - 1);
        for (int k = 1; k < sk->count && k <= 60; k++) printf(" %s", sk->keys[k].name);
        printf("%s\n", sk->count > 61 ? " ..." : "");
        // drivers on its shape keys and the bones they read
        char bones[64][TL_BONE_NAME_LEN];
        int nb = 0, nd = 0;
        for (int d = 0; d < s.rig.driver_count; d++) {
            const Driver* dr = &s.rig.drivers[d];
            if (dr->object != i || dr->channel != CH_PROP || !strstr(dr->prop, "key_blocks")) continue;
            nd++;
            for (int v = 0; v < dr->var_count; v++)
                for (int t = 0; t < 2; t++) {
                    const DriverTarget* tg = &dr->vars[v].t[t];
                    if (tg->object < 0 || !tg->bone[0]) continue;
                    bool seen = false;
                    for (int k = 0; k < nb && !seen; k++) seen = !strcmp(bones[k], tg->bone);
                    if (!seen && nb < 64) snprintf(bones[nb++], sizeof bones[0], "%s", tg->bone);
                }
        }
        printf("   %d shape keys com driver; ossos que movem: %d", nd, nb);
        for (int k = 0; k < nb && k < 40; k++) printf("%s%s", k ? ", " : ": ", bones[k]);
        printf("\n");
    }
    scene_clear(&s);
    return 0;
}
