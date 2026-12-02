// The app's compositor (compositor.h): the scene's compositing tree evaluated on a thread whenever it or the render
// changes, its Viewer shown in the Compositor's backdrop and the Image Editor, its Composite becoming the render result
// (F12 and every frame of Ctrl+F12, so the saved images carry the composition).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "comp_nodes.h"
#include "compositor.h"
#include "cryptomatte.h"
#include "gpu_render.h"
#include "i18n.h"
#include "imagelib.h"
#include "imageout.h"
#include "io_common.h"
#include "platform.h"
#include "render.h"
#include "retopo.h"
#include "movieclip.h"
#include "render_layers.h"
#include "track_scene.h"
#include "mask.h"
#include "scene.h"

#define COMP_MAX_IMAGES 32

typedef struct CompImageSlot {
    char path[TL_IMAGE_PATH_LEN];
    int revision, colorspace;
    CompImagePixels px;
    float* data;
} CompImageSlot;

// A movie clip's frame for the Tracking nodes, prepared on the main thread (the jobs only read it)
#define COMP_MAX_CLIPS 8
typedef struct CompClipSlot {
    char name[64];
    int frame;
    uint32_t clip_rev;
    float* data; // premultiplied linear RGBA, bottom row first
    CompClip cc;
} CompClipSlot;

typedef struct AppComp {
    Compositor* comp;
    // The job: one evaluation on a thread
    TlThread* thread;
    volatile int done, cancel;
    NodeTree* tree;    // the copy the job evaluates
    CompInput in;
    CompPasses passes;
    CompImage composite, viewer;
    bool ok;
    char err[160];
    uint64_t job_hash;  // what the running / last job evaluated
    uint64_t shown_hash; // what the results show
    uint64_t job_render; // the render pass serial the job used
    // The render passes (copied when a render finishes; read by the jobs)
    float *combined, *noisy, *albedo, *normal, *depth, *vector;
    float* alpha;       // Film > Transparent: the render's alpha (NULL: opaque); the combined is premultiplied by it
    float* volume;      // S36: the Volume pass of the render (NULL: none)
    RlPasses rl;        // the render layers' passes (render_layers.h), computed when the tree reads them
    // Cryptomatte (M5b): the ID passes of the render the tree's Cryptomatte nodes and the eyedropper read
    CryptoPass crypto[CRYPTO_KIND_COUNT];
    uint64_t crypto_serial[CRYPTO_KIND_COUNT]; // the pass_serial each one was computed for (0: none)
    CompClipSlot clips[COMP_MAX_CLIPS];
    int clip_count;
    int pw, ph;
    uint64_t pass_serial; // 0: none
    uint64_t pass_render; // App.render_serial the passes come from
    // Images of the Image nodes, prepared on the main thread (scene linear, premultiplied, bottom row first)
    CompImageSlot images[COMP_MAX_IMAGES];
    int image_count;
    // Results kept for the UI
    float* result_rgb; // the composite as the render result (RGB, top row first)
    float* result_alpha;   // its alpha (M5a), top row first; the RGB is premultiplied by it
    bool result_has_alpha; // some pixel below 1: the saved image and the render window carry it
    int rw, rh;
    uint64_t result_render; // the render serial the composite belongs to
    bool render_update;     // a composite newer than the render window's image
    RenderTexture viewer_tex;
    int vw, vh;
    double last_ms;
    bool has_viewer;
    const char* write_dir;
    MaskSet masks;   // the rotoscoping masks the job reads (a copy: the main thread edits the scene's)
    bool has_masks;
} AppComp;

// The Viewer's display pixels (RGBA8, top row first) for the Image Editor's "Viewer" (COMP_VIEWER_IMAGE_KEY).
static uint8_t* g_viewer_px;
static int g_viewer_w, g_viewer_h;

static uint8_t* viewer_provider(const char* key, int* width, int* height, char* err, size_t err_cap) {
    (void)key;
    if (!g_viewer_px) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O Visualizador está vazio: ligue um node a ele e renderize (F12)"));
        return NULL;
    }
    uint8_t* px = malloc((size_t)g_viewer_w * g_viewer_h * 4);
    if (!px) return NULL;
    memcpy(px, g_viewer_px, (size_t)g_viewer_w * g_viewer_h * 4);
    *width = g_viewer_w;
    *height = g_viewer_h;
    return px;
}

static AppComp* comp_state(App* app) {
    static bool registered;
    if (!registered) {
        image_set_key_provider("compositor:", viewer_provider);
        registered = true;
    }
    if (!app->comp) app->comp = calloc(1, sizeof(AppComp));
    AppComp* c = app->comp;
    if (c && !c->comp) c->comp = comp_create();
    return c;
}

// --- Images -------------------------------------------------------------------------------------------------------------

static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

// The slot of an Image node's image, or -1 when it has none yet; *fresh: the slot holds this revision and color space.
static int image_slot(App* app, AppComp* c, const Node* n, const TlImage** im_out, int* cs_out, bool* fresh) {
    *fresh = true;
    const TlImage* im = image_cache_get(n->image);
    if (!im || !im->texels) return -2; // nothing to prepare
    int si = imagelib_find(&app->scene, n->image);
    int cs = si >= 0 ? app->scene.images[si].colorspace : 0;
    *im_out = im, *cs_out = cs;
    for (int k = 0; k < c->image_count; k++)
        if (strcmp(c->images[k].path, n->image) == 0) {
            *fresh = c->images[k].revision == im->revision && c->images[k].colorspace == cs;
            return k;
        }
    *fresh = false;
    return -1;
}

// Whether prepare_images would change a slot. A running job reads the slots: then the main thread only asks.
static bool images_stale(App* app, AppComp* c, const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        if (n->type != CMP_NODE_IMAGE || !n->image[0]) continue;
        const TlImage* im;
        int cs;
        bool fresh;
        int k = image_slot(app, c, n, &im, &cs, &fresh);
        if (k == -1 && c->image_count >= COMP_MAX_IMAGES) continue;
        if (k != -2 && !fresh) return true;
    }
    return false;
}

static void prepare_images(App* app, AppComp* c, const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        if (n->type != CMP_NODE_IMAGE || !n->image[0]) continue;
        const TlImage* im;
        int cs;
        bool fresh;
        int k = image_slot(app, c, n, &im, &cs, &fresh);
        if (k == -2 || fresh) continue;
        if (k < 0) k = c->image_count;
        if (k == c->image_count) {
            if (c->image_count >= COMP_MAX_IMAGES) continue;
            c->image_count++;
            memset(&c->images[k], 0, sizeof c->images[k]);
        }
        CompImageSlot* s = &c->images[k];
        free(s->data);
        snprintf(s->path, sizeof s->path, "%s", n->image);
        s->revision = im->revision;
        s->colorspace = cs;
        const uint32_t* tx = image_texels(im, IMAGE_TEXELS_RAW);
        size_t np = (size_t)im->width * im->height;
        s->data = malloc(sizeof(float) * 4 * np);
        if (!s->data) continue;
        for (size_t p = 0; p < np; p++) { // texels are bottom row first, like the compositor's images
            uint32_t v = tx[p];
            float r = (float)(v & 255) / 255.0f, g = (float)((v >> 8) & 255) / 255.0f, b = (float)((v >> 16) & 255) / 255.0f,
                  a = (float)(v >> 24) / 255.0f;
            if (cs == 0) r = srgb_to_linear(r), g = srgb_to_linear(g), b = srgb_to_linear(b);
            float* o = s->data + p * 4;
            o[0] = r * a, o[1] = g * a, o[2] = b * a, o[3] = a; // premultiplied, as Blender's compositor
        }
        s->px.width = im->width, s->px.height = im->height, s->px.rgba = s->data;
        s->px.revision = (uint64_t)im->revision * 2654435761u + (uint64_t)cs;
    }
}


static bool is_tracking_node(int type) {
    return type == CMP_NODE_MOVIECLIP || type == CMP_NODE_MOVIE_DISTORTION || type == CMP_NODE_STABILIZE ||
           type == CMP_NODE_TRACK_COMPOSITE;
}

// The clip a Tracking node names and its frame at the scene frame; NULL when there is none.
static MovieClip* node_clip_frame(Scene* s, const Node* n, int* frame) {
    if (!is_tracking_node(n->type) || !n->image[0]) return NULL;
    int ci = clip_find(s, n->image);
    if (ci < 0) return NULL;
    MovieClip* mc = &s->tracking->clips[ci];
    int f = clip_scene_to_clip_frame(mc, s->frame_current);
    if (f < 1) f = 1;
    if (mc->frames > 0 && f > mc->frames) f = mc->frames;
    *frame = f;
    return mc;
}

static int clip_slot(const AppComp* c, const char* name) {
    for (int k = 0; k < c->clip_count; k++)
        if (strcmp(c->clips[k].name, name) == 0) return k;
    return -1;
}

// Whether prepare_clips would change a slot (a new frame, an edited clip). Asked while a job reads the slots.
static bool clips_stale(App* app, AppComp* c, const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        int frame;
        MovieClip* mc = node_clip_frame(&app->scene, &t->nodes[i], &frame);
        if (!mc) continue;
        int k = clip_slot(c, t->nodes[i].image);
        if (k < 0 ? c->clip_count < COMP_MAX_CLIPS : c->clips[k].frame != frame || c->clips[k].clip_rev != mc->revision)
            return true;
    }
    return false;
}

// The frames of the clips the Tracking nodes name, at the scene frame, with their lens, stabilization and look.
// Only with no job running: a job reads the slots' pixels (clip_image).
static void prepare_clips(App* app, AppComp* c, const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        int frame;
        MovieClip* mc = node_clip_frame(&app->scene, n, &frame);
        if (!mc) continue;
        int k = clip_slot(c, n->image);
        if (k < 0) k = c->clip_count;
        if (k < c->clip_count && c->clips[k].frame == frame && c->clips[k].clip_rev == mc->revision) continue;
        if (k == c->clip_count) {
            if (c->clip_count >= COMP_MAX_CLIPS) continue;
            memset(&c->clips[k], 0, sizeof c->clips[k]);
            c->clip_count++;
        }
        CompClipSlot* sl = &c->clips[k];
        free(sl->data);
        sl->data = NULL;
        snprintf(sl->name, sizeof sl->name, "%s", n->image);
        sl->frame = frame;
        sl->clip_rev = mc->revision;
        CompClip* cc = &sl->cc;
        memset(cc, 0, sizeof *cc);
        int w = 0, h = 0;
        const float* lin = clip_linear_acquire(mc, frame, &w, &h);
        if (lin && (sl->data = malloc(sizeof(float) * 4 * (size_t)w * h)) != NULL) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const float* p = lin + ((size_t)(h - 1 - y) * w + x) * 3;
                    float* o = sl->data + ((size_t)y * w + x) * 4;
                    o[0] = p[0], o[1] = p[1], o[2] = p[2], o[3] = 1;
                }
            cc->width = w, cc->height = h, cc->rgba = sl->data;
        }
        if (lin) clip_linear_release(mc, lin);
        cc->revision = ((uint64_t)mc->revision << 32) ^ (uint64_t)frame * 2654435761u ^ (uint64_t)(uintptr_t)mc;
        cc->focal = clip_focal_px(mc);
        clip_principal(mc, &cc->cx, &cc->cy);
        cc->model = mc->camera.model;
        for (int q = 0; q < 3; q++) cc->k[q] = mc->camera.k[q];
        cc->p[0] = mc->camera.p[0], cc->p[1] = mc->camera.p[1];
        cc->stab = clip_stabilization(mc, frame, &cc->stab_tx, &cc->stab_ty, &cc->stab_angle, &cc->stab_scale);
        const ClipLook* L = &mc->look;
        for (int q = 0; q < 3; q++) {
            cc->grain[q] = L->valid ? L->grain[q] : 0;
            cc->white[q] = L->valid ? L->white[q] : 1;
        }
        cc->grain_size = L->valid ? L->grain_size : 1;
        cc->blur_px = L->valid ? L->blur_px : 0;
    }
}

static const CompClip* job_clip(void* user, const char* name, int frame) {
    (void)frame; // prepared for the scene frame the job evaluates
    AppComp* c = user;
    for (int k = 0; k < c->clip_count; k++)
        if (strcmp(c->clips[k].name, name) == 0) return &c->clips[k].cc;
    return NULL;
}
static const CompImagePixels* job_image(void* user, const char* path) {
    AppComp* c = user;
    for (int k = 0; k < c->image_count; k++)
        if (strcmp(c->images[k].path, path) == 0) return &c->images[k].px;
    return NULL;
}

// --- File Output: the scene's output format and view --------------------------------------------------------------------

typedef struct WriteCtx {
    OutputSettings out;
    ColorView view;
} WriteCtx;

static WriteCtx g_write; // set on the main thread before a job that writes

static bool job_write(void* user, const char* path, const float* rgba, int w, int h, char* err, size_t cap) {
    (void)user;
    size_t np = (size_t)w * h;
    float* lin = malloc(sizeof(float) * 3 * np);
    float* disp = malloc(sizeof(float) * 3 * np);
    float* alpha = malloc(sizeof(float) * np);
    if (!lin || !disp || !alpha) {
        free(lin), free(disp), free(alpha);
        snprintf(err, cap, "%s", TR("Memória insuficiente para salvar a imagem"));
        return false;
    }
    for (int y = 0; y < h; y++) // the writers take the top row first
        for (int x = 0; x < w; x++) {
            const float* s = rgba + ((size_t)(h - 1 - y) * w + x) * 4;
            size_t d = (size_t)y * w + x;
            lin[d * 3] = s[0], lin[d * 3 + 1] = s[1], lin[d * 3 + 2] = s[2];
            alpha[d] = s[3];
        }
    cm_display_image_f(&g_write.view, lin, w, h, disp);
    OutImage im = { w, h, lin, disp, alpha, "ViewLayer" };
    char full[TL_PATH_MAX];
    const char* ext = imf_extension(g_write.out.file_format, &g_write.out);
    snprintf(full, sizeof full, "%s%s", path, ext ? ext : "");
    char dir[TL_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", full);
    char* slash = strrchr(dir, '/');
    char* bslash = strrchr(dir, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        *slash = '\0';
        io_make_dir(dir);
    }
    char e[160] = "";
    bool ok = image_write(full, &im, &g_write.out, e, sizeof e);
    if (!ok) snprintf(err, cap, "%s", e);
    free(lin), free(disp), free(alpha);
    return ok;
}

// --- The job ------------------------------------------------------------------------------------------------------------

static int comp_job(void* arg) {
    AppComp* c = arg;
    free(c->composite.rgba), free(c->viewer.rgba);
    memset(&c->composite, 0, sizeof c->composite);
    memset(&c->viewer, 0, sizeof c->viewer);
    c->ok = comp_evaluate(c->comp, c->tree, &c->in, &c->composite, &c->viewer, c->err, sizeof c->err);
    c->done = 1;
    return 0;
}

static void job_join(AppComp* c) {
    if (!c->thread) return;
    tl_thread_join(c->thread);
    c->thread = NULL;
}

static bool comp_active(const App* app) { return app->scene.comp_tree && app->scene.use_compositing; }

// A hash of what the composition reads besides the tree: the passes, the render size, the camera, the images.
static const struct Mask* job_mask(void* user, const char* name) {
    AppComp* c = user;
    int i = c->has_masks ? mask_set_find(&c->masks, name) : -1;
    return i >= 0 ? &c->masks.masks[i] : NULL;
}

// The masks the tree's Mask nodes read, hashed at the frame (the evaluation runs when one changes).
static uint64_t masks_hash(App* app) {
    const NodeTree* t = app->scene.comp_tree;
    const MaskSet* s = app->scene.masks;
    uint64_t h = 0;
    for (int i = 0; t && s && i < t->node_count; i++) {
        if (t->nodes[i].type != CMP_NODE_MASK) continue;
        int k = mask_set_find(s, t->nodes[i].image);
        uint64_t mh = k >= 0 ? mask_hash(&s->masks[k], (float)app->scene.frame_current) : 7;
        h = (h ^ mh) * 1099511628211ull;
    }
    return h;
}

static uint64_t inputs_hash(App* app, AppComp* c, uint64_t tree_hash) {
    uint64_t h = tree_hash ^ (c->pass_serial * 0x9E3779B97F4A7C15ull);
    const RenderSettings* rs = &app->scene.render;
    h = (h ^ (uint64_t)rs->res_x) * 1099511628211ull;
    h = (h ^ (uint64_t)rs->res_y) * 1099511628211ull;
    for (int k = 0; k < c->image_count; k++) h = (h ^ c->images[k].px.revision) * 1099511628211ull;
    for (int k = 0; k < c->clip_count; k++) h = (h ^ c->clips[k].cc.revision) * 1099511628211ull;
    h = (h ^ masks_hash(app)) * 1099511628211ull;
    return h;
}

// The ID pass of a kind for the current passes, computed here (the main thread, no job running) when it is not there.
static const CryptoPass* crypto_ensure(App* app, AppComp* c, int kind) {
    if (kind < 0 || kind >= CRYPTO_KIND_COUNT || !c->pass_serial || c->pw <= 0 || c->ph <= 0) return NULL;
    if (c->crypto_serial[kind] == c->pass_serial) return c->crypto[kind].ranks ? &c->crypto[kind] : NULL;
    if (c->thread) return NULL; // a job reads the passes: the next one makes it
    crypto_pass_free(&c->crypto[kind]);
    c->crypto_serial[kind] = c->pass_serial;
    Scene* s = &app->scene;
    int cam = render_find_camera(s);
    if (cam < 0) return NULL;
    RenderCamera rc;
    render_camera_from_scene(s, cam, c->pw, c->ph, &rc);
    const ViewLayers* vl = s->view_layers;
    view_layer_apply(s, vl && vl->active < vl->count ? &vl->layers[vl->active] : NULL);
    bool ok = crypto_render(s, &rc, kind, vl && vl->crypto_levels >= 2 ? vl->crypto_levels : 6, vl && vl->matte_aa > 0 ? vl->matte_aa : 4, NULL,
                            &c->crypto[kind]);
    view_layer_apply(s, NULL);
    return ok ? &c->crypto[kind] : NULL;
}

static const struct CryptoPass* job_crypto(void* user, int kind) {
    AppComp* c = user;
    return kind >= 0 && kind < CRYPTO_KIND_COUNT && c->crypto_serial[kind] == c->pass_serial && c->crypto[kind].ranks ? &c->crypto[kind] : NULL;
}

const CryptoPass* app_comp_crypto(App* app, int kind) {
    if (!comp_active(app) || !app->comp) return NULL;
    return crypto_ensure(app, app->comp, kind);
}

static void start_job(App* app, AppComp* c, uint64_t hash, bool write_files) {
    const Scene* s = &app->scene;
    if (!c->tree) c->tree = malloc(sizeof *c->tree);
    if (!c->tree) return;
    memcpy(c->tree, s->comp_tree, sizeof *c->tree);
    for (int i = 0; i < c->tree->node_count; i++) // the ID passes the Cryptomatte nodes read
        if (c->tree->nodes[i].type == CMP_NODE_CRYPTOMATTE) crypto_ensure(app, c, (int)lrintf(c->tree->nodes[i].in[1][0]));
    memset(&c->in, 0, sizeof c->in);
    memset(&c->passes, 0, sizeof c->passes);
    if (c->pass_serial) {
        c->passes.width = c->pw, c->passes.height = c->ph;
        c->passes.combined = c->combined, c->passes.noisy = c->noisy;
        c->passes.alpha = c->alpha;
        c->passes.volume = c->volume;
        c->passes.albedo = c->albedo, c->passes.normal = c->normal;
        c->passes.depth = c->depth, c->passes.vector = c->vector;
        c->passes.ao = c->rl.ao, c->passes.shadow = c->rl.shadow;
        c->passes.object_matte = c->rl.object_matte, c->passes.catcher_matte = c->rl.catcher_matte;
        c->passes.revision = c->pass_serial;
        c->in.passes = &c->passes;
        c->in.render_w = c->pw, c->in.render_h = c->ph;
    } else {
        c->in.render_w = s->render.res_x, c->in.render_h = s->render.res_y;
    }
    c->in.frame = s->frame_current;
    int cam = render_find_camera(s);
    if (cam >= 0) c->in.camera_lens_mm = s->objects[cam].cam_lens_mm;
    c->in.camera_sensor_mm = 36.0f;
    c->in.image = job_image, c->in.image_user = c;
    c->in.clip = job_clip, c->in.clip_user = c;
    if (c->has_masks) mask_set_free(&c->masks); // the job before this one has ended (job_join)
    c->has_masks = app->scene.masks && mask_set_copy(&c->masks, app->scene.masks);
    c->in.mask = job_mask, c->in.mask_user = c;
    c->in.crypto = job_crypto, c->in.crypto_user = c;
    c->in.cancel = &c->cancel;
    c->in.write_files = write_files;
    c->in.write_image = job_write;
    if (write_files) {
        g_write.out = s->render.out;
        g_write.view = render_color_view(&s->render);
    }
    static char dir[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir); // "//" of the File Output nodes: the .tlend's folder
    c->in.blend_dir = dir;
    c->done = 0;
    c->cancel = 0;
    c->job_hash = hash;
    c->job_render = c->pass_render;
    c->thread = tl_thread_start(comp_job, c);
    if (!c->thread) comp_job(c); // no thread: right here
}

// Tonemaps the Viewer into its texture (the scene's view), the image row 0 at the top.
static void upload_viewer(App* app, AppComp* c) {
    if (!c->viewer.rgba || c->viewer.width <= 0) {
        c->has_viewer = false;
        if (g_viewer_px) {
            free(g_viewer_px);
            g_viewer_px = NULL;
            image_cache_reload_prefix("compositor:");
        }
        return;
    }
    int w = c->viewer.width, h = c->viewer.height;
    float* rgb = malloc(sizeof(float) * 3 * (size_t)w * h);
    uint8_t* px = malloc(4 * (size_t)w * h);
    if (rgb && px) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float* s = c->viewer.rgba + ((size_t)(h - 1 - y) * w + x) * 4;
                float* d = rgb + ((size_t)y * w + x) * 3;
                d[0] = s[0], d[1] = s[1], d[2] = s[2];
            }
        ColorView view = render_color_view(&app->scene.render);
        render_tonemap_view(rgb, w, h, &view, px, w, true);
        for (int y = 0; y < h; y++) // the alpha (premultiplied: shows over the backdrop's checker)
            for (int x = 0; x < w; x++) {
                float a = c->viewer.rgba[((size_t)(h - 1 - y) * w + x) * 4 + 3];
                px[((size_t)y * w + x) * 4 + 3] = (uint8_t)(fminf(fmaxf(a, 0.0f), 1.0f) * 255.0f + 0.5f);
            }
        render_texture_upload(&app->vk, &c->viewer_tex, px, (uint32_t)w, (uint32_t)h);
        uint8_t* keep = realloc(g_viewer_px, 4 * (size_t)w * h);
        if (keep) {
            memcpy(keep, px, 4 * (size_t)w * h);
            g_viewer_px = keep, g_viewer_w = w, g_viewer_h = h;
            image_cache_reload_prefix("compositor:");
        }
        c->vw = w, c->vh = h;
        c->has_viewer = true;
    }
    free(rgb), free(px);
}

static void take_results(App* app, AppComp* c) {
    job_join(c);
    c->done = 0;
    if (!c->ok) {
        if (c->err[0] && !c->cancel) app_set_status(app, TR("Composição: %s"), c->err);
        c->shown_hash = c->job_hash; // don't loop on a failing tree
        return;
    }
    c->last_ms = comp_stats(c->comp)->ms;
    c->shown_hash = c->job_hash;
    upload_viewer(app, c);
    // The composite as the render result (RGB, top row first) for the render it was made from
    if (c->composite.rgba && c->job_render) {
        int w = c->composite.width, h = c->composite.height;
        float* rgb = realloc(c->result_rgb, sizeof(float) * 3 * (size_t)w * h);
        float* al = realloc(c->result_alpha, sizeof(float) * (size_t)w * h);
        if (al) c->result_alpha = al;
        if (rgb) c->result_rgb = rgb;
        if (rgb && al) {
            bool any = false;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const float* s = c->composite.rgba + ((size_t)(h - 1 - y) * w + x) * 4;
                    float* d = rgb + ((size_t)y * w + x) * 3;
                    d[0] = s[0], d[1] = s[1], d[2] = s[2];
                    float a = s[3] < 0.0f ? 0.0f : s[3] > 1.0f ? 1.0f : s[3];
                    al[(size_t)y * w + x] = a;
                    any = any || a < 1.0f;
                }
            c->result_has_alpha = any;
            c->rw = w, c->rh = h;
            c->result_render = c->job_render;
            c->render_update = true;
        }
    }
    int files = comp_stats(c->comp)->files_written;
    if (files) app_set_status(app, TR("Composição: %d imagem(ns) salva(s) pelos nodes Saída de arquivo"), files);
}

void app_comp_tick(App* app) {
    if (!app->scene.comp_tree) {
        if (app->comp && app->comp->thread && app->comp->done) take_results(app, app->comp);
        return;
    }
    AppComp* c = comp_state(app);
    if (!c || !c->comp) return;
    if (c->thread && c->done) take_results(app, c);
    if (c->thread) { // running: a change cancels it (and starts again once it has ended). The job reads the image
                     // and clip slots, so they are only asked about here: refreshing them freed the pixels it read.
        if (images_stale(app, c, app->scene.comp_tree) || clips_stale(app, c, app->scene.comp_tree)) {
            c->cancel = 1;
            return;
        }
        uint64_t h = inputs_hash(app, c, comp_tree_hash(app->scene.comp_tree));
        if (h != c->job_hash) c->cancel = 1;
        return;
    }
    prepare_images(app, c, app->scene.comp_tree);
    prepare_clips(app, c, app->scene.comp_tree);
    uint64_t h = inputs_hash(app, c, comp_tree_hash(app->scene.comp_tree));
    if (h != c->shown_hash) start_job(app, c, h, false);
}

// --- The Vector pass (Render Layers > Vector) ---------------------------------------------------------------------------
// Written by the renderers when Output > Passes > Vector is on (render_read_vectors; only without motion blur, as in
// Cycles): 4 floats per pixel. NULL without it: Vector Blur leaves the image as it is.

static bool tree_reads_vector(const NodeTree* t) {
    for (int l = 0; l < t->link_count; l++)
        if (t->nodes[t->links[l].from].type == CMP_NODE_RLAYERS && t->links[l].from_sock == CMP_RL_VECTOR) return true;
    return false;
}

static float* read_vector_pass(App* app, int w, int h) {
    if (!app->scene.render.pass_vector || app->scene.render.motion_blur || (!app->gpu_job && !app->render_job)) return NULL;
    float* v = calloc((size_t)w * h * 4, sizeof(float));
    if (!v) return NULL;
    if (app->gpu_job) gpu_render_read_vectors(app->gpu_job, v);
    else render_read_vectors(app->render_job, v);
    return v;
}

// --- The Depth pass (Render Layers > Depth) ---------------------------------------------------------------------------
// The renderers keep no depth: when the tree reads it, camera rays through a BVH of the rendered meshes give Blender's
// Z pass (the distance along the camera's axis, 1e10 where nothing is hit).


// The render layers' passes the tree reads (AO, the catchers' shadow, the mattes): flags of render_layers.h.
static uint32_t tree_reads_rl(const NodeTree* t) {
    uint32_t w = 0;
    for (int l = 0; l < t->link_count; l++) {
        if (t->nodes[t->links[l].from].type != CMP_NODE_RLAYERS) continue;
        switch (t->links[l].from_sock) {
        case CMP_RL_AO: w |= RLP_AO; break;
        case CMP_RL_SHADOW: w |= RLP_SHADOW; break;
        case CMP_RL_OBJECT_MATTE: w |= RLP_OBJECT_MATTE; break;
        case CMP_RL_CATCHER_MATTE: w |= RLP_CATCHER_MATTE; break;
        default: break;
        }
    }
    return w;
}
static bool tree_reads_depth(const NodeTree* t) {
    for (int l = 0; l < t->link_count; l++)
        if (t->nodes[t->links[l].from].type == CMP_NODE_RLAYERS && t->links[l].from_sock == CMP_RL_DEPTH) return true;
    return false;
}

typedef struct DepthJob {
    const RetopoSurface* surf;
    RenderCamera cam;
    float* out;
} DepthJob;

static void depth_row(void* arg, int y) {
    DepthJob* j = arg;
    const RenderCamera* c = &j->cam;
    for (int x = 0; x < c->width; x++) {
        float sx = (2.0f * ((float)x + 0.5f) / (float)c->width - 1.0f) * c->half_w;
        float sy = (1.0f - 2.0f * ((float)y + 0.5f) / (float)c->height) * c->half_h;
        vec3 d = v3_norm(v3_add(c->fwd, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy))));
        vec3 hit, nrm;
        uint32_t tri;
        float t = retopo_surface_ray(j->surf, c->pos, d, &hit, &nrm, &tri);
        j->out[(size_t)y * c->width + x] = t >= 0.0f ? t * v3_dot(d, c->fwd) : 1e10f;
    }
}

static float* compute_depth(App* app, int w, int h) {
    Scene* s = &app->scene;
    int cam = render_find_camera(s);
    if (cam < 0) return NULL;
    const Mesh** meshes = malloc(sizeof *meshes * (size_t)(s->object_count + 1));
    mat4* worlds = malloc(sizeof *worlds * (size_t)(s->object_count + 1));
    float* out = malloc(sizeof(float) * (size_t)w * h);
    int n = 0;
    for (int i = 0; meshes && worlds && i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!object_has_mesh(o) || !object_renders(o)) continue;
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->face_count) continue;
        meshes[n] = m;
        worlds[n++] = object_matrix(o);
    }
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    bool ok = out && n > 0 && retopo_surface_build_many(&surf, meshes, worlds, n);
    if (ok) {
        DepthJob j = { &surf, { 0 }, out };
        render_camera_from_scene(s, cam, w, h, &j.cam);
        tl_parallel_for(h, depth_row, &j);
    } else if (out) {
        for (size_t p = 0; p < (size_t)w * h; p++) out[p] = 1e10f;
    }
    retopo_surface_free(&surf);
    free(meshes);
    free(worlds);
    return out;
}

// --- The render ---------------------------------------------------------------------------------------------------------

static float* dup_or_null(const float* src, size_t n, float* old) {
    free(old);
    if (!src) return NULL;
    float* d = malloc(sizeof(float) * n);
    if (d) memcpy(d, src, sizeof(float) * n);
    return d;
}

bool app_comp_render_active(const App* app) { return comp_active(app); }

const float* app_comp_render_result(App* app, const float* shown, const float* noisy, const float* albedo,
                                    const float* normal, int w, int h, bool* waiting) {
    *waiting = false;
    if (!comp_active(app)) return NULL;
    AppComp* c = comp_state(app);
    if (!c) return NULL;
    if (c->pass_render != app->render_serial) { // a new render: its passes, then a job
        if (c->thread) {
            c->cancel = 1;
            job_join(c);
            c->done = 0;
        }
        size_t np = (size_t)w * h;
        c->combined = dup_or_null(shown, np * 3, c->combined);
        // Film > Transparent (M5a): the render's alpha goes in with the image (the Render Layers' Image and Alpha)
        c->alpha = dup_or_null(app->scene.render.film_transparent && app->render_pixels == np ? app->render_alpha : NULL, np, c->alpha);
        c->volume = dup_or_null(app_lighting_render_volume(app), np * 3, c->volume);
        c->noisy = dup_or_null(noisy, np * 3, c->noisy);
        c->albedo = dup_or_null(albedo, np * 3, c->albedo);
        c->normal = dup_or_null(normal, np * 3, c->normal);
        free(c->depth), free(c->vector);
        c->depth = c->vector = NULL;
        if (tree_reads_depth(app->scene.comp_tree)) c->depth = compute_depth(app, w, h);
        if (tree_reads_vector(app->scene.comp_tree)) c->vector = read_vector_pass(app, w, h);
        rl_passes_free(&c->rl);
        uint32_t rlw = tree_reads_rl(app->scene.comp_tree);
        if (rlw) {
            const ViewLayers* vl = app->scene.view_layers;
            view_layer_apply(&app->scene, vl && vl->active < vl->count ? &vl->layers[vl->active] : NULL);
            render_layers_passes(&app->scene, w, h, rlw, vl, NULL, &c->rl);
            view_layer_apply(&app->scene, NULL);
        }
        c->pw = w, c->ph = h;
        c->pass_render = app->render_serial;
        c->pass_serial++;
        prepare_images(app, c, app->scene.comp_tree);
        prepare_clips(app, c, app->scene.comp_tree);
        uint64_t hh = inputs_hash(app, c, comp_tree_hash(app->scene.comp_tree));
        start_job(app, c, hh, true); // the render's own evaluation writes the File Outputs
    }
    if (c->thread && c->done) take_results(app, c);
    if (c->result_render == app->render_serial && c->result_rgb && c->rw == w && c->rh == h) return c->result_rgb;
    if (c->thread || c->pass_render == app->render_serial) *waiting = c->thread != NULL;
    return NULL;
}

bool app_comp_render_alpha(const App* app, const float** alpha) {
    *alpha = NULL;
    const AppComp* c = app->comp;
    if (!comp_active(app) || !c || !c->result_rgb || !c->result_alpha || c->result_render != app->render_serial) return false;
    if (c->result_has_alpha) *alpha = c->result_alpha;
    return true;
}

bool app_comp_take_render_update(App* app) {
    if (!app->comp || !app->comp->render_update) return false;
    app->comp->render_update = false;
    return app->comp->result_render == app->render_serial;
}

bool app_comp_viewer(App* app, void** texture, int* w, int* h) {
    AppComp* c = app->comp;
    if (!c || !c->has_viewer || !c->viewer_tex.set) return false;
    *texture = (void*)c->viewer_tex.set;
    *w = c->vw, *h = c->vh;
    return true;
}

double app_comp_last_ms(const App* app) { return app->comp ? app->comp->last_ms : 0.0; }
bool app_comp_busy(const App* app) { return app->comp && app->comp->thread != NULL; }

void app_comp_new_tree(App* app) {
    Scene* s = &app->scene;
    if (s->comp_tree) return;
    s->comp_tree = malloc(sizeof *s->comp_tree);
    if (!s->comp_tree) return;
    comp_tree_default(s->comp_tree);
    s->use_compositing = true;
    undo_push(app, N_("Nova árvore de composição"));
}

void app_comp_shutdown(App* app) {
    AppComp* c = app->comp;
    if (!c) return;
    c->cancel = 1;
    job_join(c);
    comp_free(c->comp);
    free(c->tree);
    free(c->composite.rgba), free(c->viewer.rgba);
    free(c->combined), free(c->noisy), free(c->albedo), free(c->normal), free(c->depth), free(c->vector);
    for (int k = 0; k < c->image_count; k++) free(c->images[k].data);
    for (int k = 0; k < c->clip_count; k++) free(c->clips[k].data);
    rl_passes_free(&c->rl);
    if (c->has_masks) mask_set_free(&c->masks);
    free(c->result_rgb);
    free(c->result_alpha);
    free(c->alpha);
    free(c->volume);
    for (int k = 0; k < CRYPTO_KIND_COUNT; k++) crypto_pass_free(&c->crypto[k]);
    render_texture_destroy(&app->vk, &c->viewer_tex);
    free(c);
    free(g_viewer_px);
    g_viewer_px = NULL;
    app->comp = NULL;
}
