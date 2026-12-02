// Exporting the lighting settings to Blender (light.h, blend_import_light.c reads them back): the Lamp's mode bits
// (LA_SHADOW, LA_USE_TEMPERATURE, LA_UNNORMALIZED), temperature, exposure and spread where the target version has them
// (older ones: the exposure in the power), the objects' and the World's light groups with the view layer's lightgroups,
// and light / shadow linking (Object.light_linking, the CollectionObject link states of excluded collections).
// IES profiles and gobos are Tlender's (a Blender light would need a node tree): not written. Portals: Cycles keeps
// is_portal in an add-on property group the templates don't have (counted in the warnings).
#include <math.h>
#include <string.h>

#include "blend_export_internal.h"
#include "i18n.h"
#include "light.h"

#define LA_SHADOW 1
#define LA_USE_TEMPERATURE (1 << 24)
#define LA_UNNORMALIZED (1 << 25)

void exp_light_settings(Exp* e, BwRef la, const Object* o) {
    const LightSettings* lx = &o->lx;
    bw_set_flag(la, "mode", LA_SHADOW, lx->cast_shadow);
    bool modern = bw_has(la, "temperature"); // Blender 4.5+: temperature, exposure, Normalize
    if (modern) {
        bw_set_flag(la, "mode", LA_USE_TEMPERATURE, lx->use_temperature);
        bw_set_flag(la, "mode", LA_UNNORMALIZED, !lx->normalize);
        bw_set_f(la, "temperature", lx->temperature > 0.0f ? lx->temperature : 6500.0f);
    } else {
        if (lx->use_temperature) exp_warn(e, TR("%s: a temperatura de cor não existe nessa versão do Blender"), o->name);
        if (!lx->normalize) exp_warn(e, TR("%s: Normalizar desligado não existe nessa versão do Blender"), o->name);
    }
    if (bw_has(la, "exposure")) {
        bw_set_f(la, "exposure", lx->exposure);
    } else if (lx->exposure != 0.0f) { // the exposure goes into the power
        float p = o->light_power_w * exp2f(lx->exposure);
        bw_set_f(la, "energy", p);
        if (bw_has(la, "energy_new")) bw_set_f(la, "energy_new", p);
    }
    if (bw_has(la, "area_spread")) bw_set_f(la, "area_spread", lx->spread);
    if (lx->portal) exp_warn(e, TR("%s: o portal do mundo não vai para o arquivo (propriedade do Cycles)"), o->name);
    if (lx->ies > 0 || lx->gobo > 0) exp_warn(e, TR("%s: perfil IES e gobo são do Tlender e não vão para o arquivo"), o->name);
}

// A LightgroupMembership with the group's name (owner: an Object or the World).
static void set_lightgroup(Exp* e, BwRef owner, int group_plus_one) {
    const SceneLighting* L = &e->s->lighting;
    if (group_plus_one <= 0 || group_plus_one > L->group_count || !bw_has(owner, "lightgroup")) return;
    bw_set_group(&e->w, owner);
    BwRef m = bw_new(&e->w, "LightgroupMembership", 1);
    if (!bw_ok(m)) return;
    bw_set_str(m, "name", L->groups[group_plus_one - 1].name);
    bw_set_ptr(owner, "lightgroup", 0, m.addr);
}

bool exp_coll_excluded(const Exp* e, int coll) {
    const Scene* s = e->s;
    for (int i = 0; i < s->object_count; i++) {
        const LightSettings* lx = &s->objects[i].lx;
        if ((lx->receivers == coll + 1 && lx->receivers_exclude) || (lx->blockers == coll + 1 && lx->blockers_exclude)) return true;
    }
    return false;
}

void exp_write_lighting(Exp* e) {
    const Scene* s = e->s;
    const SceneLighting* L = &s->lighting;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!e->export_ob[i] || !e->ob_addr[i]) continue;
        BwRef ob = bw_at(&e->w, e->ob_addr[i], "Object");
        if (!bw_ok(ob)) continue;
        set_lightgroup(e, ob, o->lx.group);
        if ((o->lx.receivers <= 0 && o->lx.blockers <= 0) || !bw_has(ob, "light_linking")) continue;
        uint64_t rc = 0, bc = 0;
        int r = o->lx.receivers - 1, b = o->lx.blockers - 1;
        if (r >= 0 && r < e->coll_count && e->coll_addr) rc = e->coll_addr[r];
        if (b >= 0 && b < e->coll_count && e->coll_addr) bc = e->coll_addr[b];
        if ((r >= 0 && !rc) || (b >= 0 && !bc))
            exp_warn(e, TR("%s: o light linking com a Scene Collection não vai para o arquivo"), o->name);
        if (!rc && !bc) continue;
        bw_set_group(&e->w, ob);
        BwRef ll = bw_new(&e->w, "LightLinking", 1);
        if (!bw_ok(ll)) continue;
        bw_set_ptr(ll, "receiver_collection", 0, rc);
        bw_set_ptr(ll, "blocker_collection", 0, bc);
        bw_set_ptr(ob, "light_linking", 0, ll.addr);
    }
    if (e->world) {
        BwRef wo = bw_at(&e->w, e->world, "World");
        if (bw_ok(wo)) set_lightgroup(e, wo, L->world_group);
    }
    BwRef vl = bw_at(&e->w, e->view_layer, "ViewLayer");
    if (bw_ok(vl) && bw_has(vl, "lightgroups") && L->group_count > 0) {
        bw_set_group(&e->w, bw_at(&e->w, e->scene, "Scene")); // the view layer lives in the Scene's ID
        bw_list_clear(vl, "lightgroups");
        for (int g = 0; g < L->group_count; g++) {
            BwRef lg = bw_new(&e->w, "ViewLayerLightgroup", 1);
            if (!bw_ok(lg)) break;
            bw_set_str(lg, "name", L->groups[g].name);
            bw_list_append(vl, "lightgroups", lg);
        }
    }
}
