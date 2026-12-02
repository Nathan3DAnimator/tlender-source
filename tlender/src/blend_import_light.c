// Importing Blender's lighting settings (light.h): the Light's temperature, exposure, Normalize, shadows and spread
// (Lamp.mode bits measured in Blender 4.0 - 5.1 files: LA_SHADOW 1, LA_USE_TEMPERATURE 1 << 24, LA_UNNORMALIZED 1 << 25),
// Cycles' portal (the light's "cycles" ID property group), the objects' and the World's light groups with the view
// layer's lightgroups, and light / shadow linking (Object.light_linking with each CollectionObject's link state).
#include <stdio.h>
#include <string.h>

#include "blend_import_internal.h"
#include "collection.h"
#include "light.h"

#define LA_SHADOW 1
#define LA_USE_TEMPERATURE (1 << 24)
#define LA_UNNORMALIZED (1 << 25)

// The light group of a LightgroupMembership (find or add); 0: none.
static int group_of(Ctx* c, BlendRef owner) {
    BlendRef m = blend_deref(owner, "lightgroup");
    if (!blend_ok(m)) return 0;
    char name[TL_LIGHT_NAME_LEN];
    blend_str(m, "name", name, sizeof name);
    if (!name[0]) return 0;
    SceneLighting* L = &c->s->lighting;
    int g = lighting_group_find(L, name);
    if (g < 0) g = lighting_group_add(L, name);
    return g >= 0 ? g + 1 : 0;
}

// The Tlender collection (+ 1) a linking collection maps to and whether its objects are excluded: every link state
// Exclude = the collection is excluded; any Include = only the included ones are linked (the excluded ones of a mixed
// collection are counted as approximated).
static int linked_coll(Ctx* c, BlendRef coll, bool* exclude) {
    *exclude = false;
    if (!blend_ok(coll)) return 0;
    int k = ptrmap_get(&c->coll_map, coll.p);
    if (k < 0 || !c->coll_tl) return 0;
    int inc = 0, exc = 0;
    for (BlendRef it = blend_list_first(coll, "gobject"); blend_ok(it); it = blend_list_next(it)) {
        int state = blend_int(blend_member(it, "light_linking"), "link_state", 0);
        if (state == 1) exc++;
        else inc++;
    }
    *exclude = exc > 0 && inc == 0;
    if (exc > 0 && inc > 0) c->imp->approx_lights++;
    return c->coll_tl[k] + 1;
}

void bi_light_settings(Ctx* c, BlendRef la, Object* t) {
    LightSettings* lx = &t->lx;
    int mode = blend_int(la, "mode", LA_SHADOW);
    lx->cast_shadow = (mode & LA_SHADOW) != 0;
    lx->use_temperature = (mode & LA_USE_TEMPERATURE) != 0;
    lx->normalize = (mode & LA_UNNORMALIZED) == 0;
    lx->temperature = blend_float(la, "temperature", 6500.0f);
    lx->spread = blend_float(la, "area_spread", TL_PI);
    if (!(lx->spread > 0.0f) || lx->spread > TL_PI) lx->spread = TL_PI;
    // the importer folds the exposure into the power (Light.energy x 2^exposure); keep it apart instead
    float exposure = blend_float(la, "exposure", 0.0f);
    if (exposure != 0.0f) {
        t->light_power_w /= exp2f(exposure);
        lx->exposure = exposure;
    }
    BlendRef id = blend_member(la, "id");
    BlendRef cycles = bi_idprop_child(blend_deref(id, "system_properties"), "cycles");
    if (!blend_ok(cycles)) cycles = bi_idprop_child(blend_deref(id, "properties"), "cycles");
    BlendRef portal = bi_idprop_child(cycles, "is_portal");
    if (blend_ok(portal)) lx->portal = blend_int(blend_member(portal, "data"), "val", 0) != 0;
}

void bi_lighting(Ctx* c) {
    Scene* s = c->s;
    // the view layer's light groups first (their order), then whatever the objects name
    if (blend_ok(c->view_layer))
        for (BlendRef it = blend_list_first(c->view_layer, "lightgroups"); blend_ok(it); it = blend_list_next(it)) {
            char name[TL_LIGHT_NAME_LEN];
            blend_str(it, "name", name, sizeof name);
            if (name[0] && lighting_group_find(&s->lighting, name) < 0) lighting_group_add(&s->lighting, name);
        }
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0) continue;
        Object* t = &s->objects[o->tl];
        t->lx.group = group_of(c, o->ob);
        BlendRef ll = blend_deref(o->ob, "light_linking");
        if (!blend_ok(ll)) continue;
        bool ex = false;
        t->lx.receivers = linked_coll(c, blend_deref(ll, "receiver_collection"), &ex);
        t->lx.receivers_exclude = ex;
        t->lx.blockers = linked_coll(c, blend_deref(ll, "blocker_collection"), &ex);
        t->lx.blockers_exclude = ex;
    }
    BlendRef world = blend_deref(c->scene, "world");
    if (blend_ok(world)) s->lighting.world_group = group_of(c, world);
    // a file with light groups renders them as channels (Blender makes a pass per light group)
    if (s->lighting.group_count > 0) s->lighting.mix_mode = LMIX_GROUPS;
}

void bi_walk_linking_collections(Ctx* c) {
    for (int i = 0; i < c->ob_count; i++) {
        BlendRef ll = blend_deref(c->obs[i].ob, "light_linking");
        if (!blend_ok(ll)) continue;
        static const char* const members[2] = { "receiver_collection", "blocker_collection" };
        for (int k = 0; k < 2; k++) {
            BlendRef coll = blend_deref(ll, members[k]);
            if (blend_is(coll, "Collection")) bi_walk_collection_orphan(c, coll);
        }
    }
}
