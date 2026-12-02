// The Cryptomatte passes as EXR channels (app_crypto.h).
#include "app_crypto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deep_exr.h"
#include "render.h"
#include "render_layers.h"
#include "scene.h"

unsigned scene_crypto_kinds(const Scene* s) {
    const ViewLayers* v = s->view_layers;
    return v ? (unsigned)v->crypto & ((1u << CRYPTO_KIND_COUNT) - 1u) : 0u;
}

int scene_crypto_levels(const Scene* s) {
    const ViewLayers* v = s->view_layers;
    int l = v && v->crypto_levels > 0 ? v->crypto_levels : 6;
    if (l < 2) l = 2;
    if (l > 10) l = 10; // 5 EXR layers of 4 channels per kind: the three kinds fit OUT_EXTRA_MAX
    return l;
}

CryptoOut* crypto_out_new(Scene* s, int w, int h, const char* layer, unsigned kinds) {
    if (!kinds) kinds = scene_crypto_kinds(s);
    int cam = render_find_camera(s);
    if (!kinds || cam < 0 || w <= 0 || h <= 0) return NULL;
    CryptoOut* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    RenderCamera rc;
    render_camera_from_scene(s, cam, w, h, &rc);
    // the objects of the active render layer, as the render saw them
    const ViewLayers* vl = s->view_layers;
    view_layer_apply(s, vl && vl->active >= 0 && vl->active < vl->count ? &vl->layers[vl->active] : NULL);
    int levels = scene_crypto_levels(s);
    if (!layer || !layer[0]) layer = "ViewLayer";
    for (int k = 0; k < CRYPTO_KIND_COUNT; k++) {
        if (!(kinds & (1u << k))) continue;
        if (!crypto_render(s, &rc, k, levels, vl && vl->matte_aa > 0 ? vl->matte_aa : 4, NULL, &c->pass[k])) continue;
        c->has[k] = true;
        const CryptoPass* p = &c->pass[k];
        char full[96];
        snprintf(full, sizeof full, "%s.%s", layer, crypto_kind_name(k));
        static const char* const COMP[4] = { "r", "g", "b", "a" };
        for (int l = 0; l < (p->levels + 1) / 2 && c->nch + 4 <= OUT_EXTRA_MAX; l++)
            for (int q = 0; q < 4; q++) {
                int rank = l * 2 + q / 2;
                if (rank >= p->levels) continue;
                OutChannel* ch = &c->ch[c->nch++];
                snprintf(ch->name, sizeof ch->name, "%s%02d.%s", full, l, COMP[q]);
                ch->data = p->ranks + rank * 2 + (q & 1); // the id (r, b) or the coverage (g, a) of the rank
                ch->stride = p->levels * 2;
            }
        // the metadata the readers find the layer by
        char key[8];
        crypto_layer_key(full, key);
        c->manifest[k] = crypto_manifest_json(p);
        static const char* const FIELD[4] = { "name", "hash", "conversion", "manifest" };
        char* name_copy = malloc(strlen(full) + 1); // kept with the manifests' lifetime: freed below
        if (name_copy) strcpy(name_copy, full);
        const char* value[4] = { name_copy, "MurmurHash3_32", "uint32_to_float32", c->manifest[k] };
        for (int f = 0; f < 4; f++) {
            if (!value[f]) continue;
            OutAttr* a = &c->attrs[c->nattr++];
            snprintf(a->name, sizeof a->name, "cryptomatte/%s/%s", key, FIELD[f]);
            a->value = value[f];
        }
    }
    view_layer_apply(s, NULL);
    if (!c->nch) {
        crypto_out_free(c);
        return NULL;
    }
    return c;
}

bool scene_deep_enabled(const Scene* s) { return s->view_layers && s->view_layers->deep_exr; }

DeepImage* scene_deep_new(Scene* s, int w, int h, const float* rgb, const float* alpha) {
    int cam = render_find_camera(s);
    if (!scene_deep_enabled(s) || cam < 0 || w <= 0 || h <= 0 || !rgb) return NULL;
    DeepImage* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    RenderCamera rc;
    render_camera_from_scene(s, cam, w, h, &rc);
    const ViewLayers* vl = s->view_layers;
    view_layer_apply(s, vl->active >= 0 && vl->active < vl->count ? &vl->layers[vl->active] : NULL);
    bool ok = deep_from_scene(s, &rc, vl->matte_aa > 0 ? vl->matte_aa : 4, NULL, d) && deep_shade(d, rgb, alpha);
    view_layer_apply(s, NULL);
    if (!ok) {
        deep_free(d);
        free(d);
        return NULL;
    }
    return d;
}

void scene_deep_free(DeepImage* d) {
    if (!d) return;
    deep_free(d);
    free(d);
}

void deep_path_beside(const char* image_path, char* out, size_t cap) {
    const char* dot = strrchr(image_path, '.');
    const char* sep = strrchr(image_path, '/');
    const char* sep2 = strrchr(image_path, '\\');
    if (sep2 && (!sep || sep2 > sep)) sep = sep2;
    size_t stem = dot && (!sep || dot > sep) ? (size_t)(dot - image_path) : strlen(image_path);
    snprintf(out, cap, "%.*s_deep.exr", (int)stem, image_path);
}

void crypto_out_attach(const CryptoOut* c, OutImage* im) {
    if (!c) return;
    im->extra = c->ch;
    im->extra_count = c->nch;
    im->attrs = c->attrs;
    im->attr_count = c->nattr;
}

void crypto_out_free(CryptoOut* c) {
    if (!c) return;
    for (int i = 0; i < c->nattr; i++) { // the layer names (the "name" fields) were allocated here
        size_t n = strlen(c->attrs[i].name);
        if (n > 5 && strcmp(c->attrs[i].name + n - 5, "/name") == 0) free((char*)c->attrs[i].value);
    }
    for (int k = 0; k < CRYPTO_KIND_COUNT; k++) {
        crypto_pass_free(&c->pass[k]);
        free(c->manifest[k]);
    }
    free(c);
}
