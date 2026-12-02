// Defaults and presets of the rig physics settings (rigphys_settings.h).
#include "rigphys_settings.h"

#include <string.h>

#include "i18n.h"
#include "math3d.h"

void bone_dynamics_defaults(BoneDynamics* d) {
    memset(d, 0, sizeof *d);
    d->collide_bones = true;
    d->collide_mesh = true;
    d->stiffness = 0.15f;
    d->damping = 0.1f;
    d->gravity = 1.0f;
    d->inertia = 1.0f;
    d->drag = 0.02f;
    d->angle_limit = TL_PI * 0.5f;
    d->radius = 0.05f;
    d->wind = 1.0f;
    d->mode = BSIM_CHAIN;
    d->jiggle_freq = 3.0f;
    d->jiggle_damping = 0.3f;
    d->jiggle_range = 0.2f;
    d->jiggle_gravity = 0.5f;
    d->influence = 1.0f;
}

void bone_tissue_defaults(BoneTissue* t) {
    memset(t, 0, sizeof *t);
    t->flex = 1.0f;
    t->volume = 0.5f;
    t->slide = 0.3f;
    t->center = 0.5f;
    t->length = 0.7f;
    t->spread = 0.5f;
    t->fat_center = 0.5f;
    t->fat_radius = 0.5f;
    t->fat_freq = 3.0f;
    t->fat_damping = 0.3f;
    t->fat_gravity = 0.3f;
    t->fat_max = 0.5f;
}

void arm_dynamics_defaults(ArmDynamics* d) {
    memset(d, 0, sizeof *d);
    d->enabled = true;
    d->collide_own = true;
    d->collide_others = true;
    d->show_capsules = false;
    d->substeps = 8;
    d->iterations = 2;
    d->gravity = 1.0f;
    d->wind = 1.0f;
    d->margin = 0.005f;
    d->exclude_weight = 0.05f;
    d->time_scale = 1.0f;
    d->influence = 1.0f;
}

void tissue_settings_defaults(TissueSettings* t) {
    memset(t, 0, sizeof *t);
    t->muscle = 1.0f;
    t->fat = 1.0f;
    t->slide = 1.0f;
    t->time_scale = 1.0f;
    t->substeps = 4;
}

void bone_dynamics_preset(BoneDynamics* d, int preset, float len) {
    bool on = d->enabled;
    float influence = d->influence; // of the animation layers, not of the material
    bone_dynamics_defaults(d);
    d->enabled = on;
    d->influence = influence;
    d->mode = bone_dynamics_preset_mode(preset);
    if (len <= 0) len = 0.2f;
    switch (preset) {
    case DYN_PRESET_SOFT: // a soft jiggle that comes back
        d->stiffness = 0.12f, d->damping = 0.12f, d->gravity = 0.5f, d->angle_limit = TL_DEG2RAD(60), d->radius = 0.08f * len;
        break;
    case DYN_PRESET_CAPE: // cloth-like: hangs, swings far and slides over the body
        d->stiffness = 0.02f, d->damping = 0.08f, d->gravity = 1.0f, d->drag = 0.05f, d->angle_limit = TL_DEG2RAD(120);
        d->radius = 0.12f * len;
        break;
    case DYN_PRESET_HAIR:
        d->stiffness = 0.05f, d->damping = 0.15f, d->gravity = 1.0f, d->inertia = 0.9f, d->angle_limit = TL_DEG2RAD(90);
        d->radius = 0.1f * len;
        break;
    case DYN_PRESET_TAIL: // keeps its shape, lags behind
        d->stiffness = 0.25f, d->damping = 0.15f, d->gravity = 0.3f, d->angle_limit = TL_DEG2RAD(60), d->radius = 0.2f * len;
        break;
    case DYN_PRESET_ANTENNA: // springy, rings
        d->stiffness = 0.4f, d->damping = 0.03f, d->gravity = 0.1f, d->drag = 0.0f, d->angle_limit = TL_DEG2RAD(45);
        d->radius = 0.05f * len;
        break;
    case DYN_PRESET_CHAIN: // no pull back: a heavy chain
        d->stiffness = 0.0f, d->damping = 0.02f, d->gravity = 1.0f, d->drag = 0.01f, d->angle_limit = TL_PI, d->radius = 0.1f * len;
        break;
    // jiggle: the head on a spring too (the soft parts of a body), a small cone for the tail
    case DYN_PRESET_JIGGLE_FAT:
        d->stiffness = 0.2f, d->damping = 0.1f, d->gravity = 0.4f, d->angle_limit = TL_DEG2RAD(25), d->radius = 0.2f * len;
        d->jiggle_freq = 2.5f, d->jiggle_damping = 0.25f, d->jiggle_range = 0.15f, d->jiggle_gravity = 0.5f;
        break;
    case DYN_PRESET_JIGGLE_BELLY:
        d->stiffness = 0.25f, d->damping = 0.12f, d->gravity = 0.5f, d->angle_limit = TL_DEG2RAD(20), d->radius = 0.3f * len;
        d->jiggle_freq = 2.0f, d->jiggle_damping = 0.3f, d->jiggle_range = 0.2f, d->jiggle_gravity = 0.6f;
        break;
    case DYN_PRESET_JIGGLE_BREAST:
        d->stiffness = 0.3f, d->damping = 0.1f, d->gravity = 0.6f, d->angle_limit = TL_DEG2RAD(20), d->radius = 0.25f * len;
        d->jiggle_freq = 2.6f, d->jiggle_damping = 0.2f, d->jiggle_range = 0.18f, d->jiggle_gravity = 0.6f;
        break;
    case DYN_PRESET_JIGGLE_FIRM: // a muscle's quick, short shake
        d->stiffness = 0.6f, d->damping = 0.2f, d->gravity = 0.1f, d->angle_limit = TL_DEG2RAD(10), d->radius = 0.15f * len;
        d->jiggle_freq = 5.0f, d->jiggle_damping = 0.45f, d->jiggle_range = 0.05f, d->jiggle_gravity = 0.1f;
        break;
    // chains
    case DYN_PRESET_ROPE:
        d->stiffness = 0.0f, d->damping = 0.04f, d->gravity = 1.0f, d->drag = 0.03f, d->angle_limit = TL_PI, d->radius = 0.06f * len;
        break;
    case DYN_PRESET_EARS:
        d->stiffness = 0.35f, d->damping = 0.12f, d->gravity = 0.3f, d->angle_limit = TL_DEG2RAD(35), d->radius = 0.15f * len;
        break;
    // hanging accessories: no pull back, they swing under gravity and hit the body
    case DYN_PRESET_EARRING:
        d->stiffness = 0.0f, d->damping = 0.06f, d->gravity = 1.0f, d->drag = 0.01f, d->angle_limit = TL_DEG2RAD(100);
        d->radius = 0.15f * len;
        break;
    case DYN_PRESET_BAG:
        d->stiffness = 0.02f, d->damping = 0.1f, d->gravity = 1.0f, d->drag = 0.05f, d->angle_limit = TL_DEG2RAD(75);
        d->radius = 0.25f * len;
        break;
    case DYN_PRESET_PENDANT:
        d->stiffness = 0.0f, d->damping = 0.05f, d->gravity = 1.0f, d->drag = 0.02f, d->angle_limit = TL_DEG2RAD(120);
        d->radius = 0.1f * len;
        break;
    default: break;
    }
}

int bone_dynamics_preset_mode(int p) {
    switch (p) {
    case DYN_PRESET_JIGGLE_FAT: case DYN_PRESET_JIGGLE_BELLY: case DYN_PRESET_JIGGLE_BREAST: case DYN_PRESET_JIGGLE_FIRM:
        return BSIM_JIGGLE;
    case DYN_PRESET_EARRING: case DYN_PRESET_BAG: case DYN_PRESET_PENDANT: return BSIM_HANG;
    default: return BSIM_CHAIN;
    }
}

const char* bone_sim_mode_name(int m) {
    static const char* const n[BSIM_MODE_COUNT] = { N_("Cadeia dinâmica"), N_("Mola (jiggle)"), N_("Pendurado") };
    return m >= 0 && m < BSIM_MODE_COUNT ? n[m] : "?";
}

void bone_tissue_preset(BoneTissue* t, int preset) {
    float act = t->activation;
    bone_tissue_defaults(t);
    t->activation = act;
    switch (preset) {
    case TISSUE_PRESET_ATHLETE:
        t->muscle = 0.35f, t->flex = 1.2f, t->volume = 0.6f, t->slide = 0.3f;
        t->fat = 0.15f, t->fat_freq = 5.0f, t->fat_damping = 0.5f, t->fat_gravity = 0.1f, t->fat_max = 0.2f, t->fat_radius = 0.4f;
        break;
    case TISSUE_PRESET_FAT:
        t->muscle = 0.05f;
        t->fat = 0.7f, t->fat_freq = 2.2f, t->fat_damping = 0.25f, t->fat_gravity = 0.4f, t->fat_max = 0.6f, t->fat_radius = 0.6f;
        t->spread = 1.0f;
        break;
    case TISSUE_PRESET_FLABBY:
        t->muscle = 0.02f;
        t->fat = 0.9f, t->fat_freq = 1.5f, t->fat_damping = 0.12f, t->fat_gravity = 0.7f, t->fat_max = 0.8f, t->fat_radius = 0.6f;
        t->spread = 1.0f;
        break;
    case TISSUE_PRESET_BREAST:
        t->fat = 0.8f, t->fat_freq = 2.6f, t->fat_damping = 0.22f, t->fat_gravity = 0.5f, t->fat_max = 0.6f;
        t->fat_center = 0.5f, t->fat_radius = 0.45f, t->fat_offset = 0.35f, t->spread = 0.35f;
        break;
    case TISSUE_PRESET_BELLY:
        t->fat = 0.75f, t->fat_freq = 2.0f, t->fat_damping = 0.25f, t->fat_gravity = 0.45f, t->fat_max = 0.6f;
        t->fat_center = 0.4f, t->fat_radius = 0.8f, t->fat_offset = 0.4f, t->spread = 0.5f;
        break;
    case TISSUE_PRESET_MUSCLE_ONLY:
        t->muscle = 0.4f, t->flex = 1.5f, t->volume = 0.8f, t->slide = 0.4f;
        break;
    default: break;
    }
}

const char* bone_dynamics_preset_name(int p) {
    static const char* const n[DYN_PRESET_COUNT] = { N_("Suave"), N_("Capa"), N_("Cabelo"), N_("Cauda"), N_("Antena (mola)"),
                                                     N_("Corrente pesada"), N_("Gordura"), N_("Barriga"), N_("Peito"),
                                                     N_("Mola firme"), N_("Corda"), N_("Orelhas"), N_("Brinco"), N_("Bolsa"),
                                                     N_("Pingente") };
    return p >= 0 && p < DYN_PRESET_COUNT ? n[p] : "?";
}

const char* bone_tissue_preset_name(int p) {
    static const char* const n[TISSUE_PRESET_COUNT] = { N_("Nenhum"), N_("Atleta"), N_("Gordura"), N_("Flácido"), N_("Seios"),
                                                        N_("Barriga"), N_("Só músculo") };
    return p >= 0 && p < TISSUE_PRESET_COUNT ? n[p] : "?";
}
