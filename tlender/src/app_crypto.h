// The Cryptomatte passes of the app (cryptomatte.h): what the multilayer EXR carries when the render layers ask for
// them (Output > Cryptomatte), computed for the scene as it is at the frame being saved.
#pragma once
#include <stdbool.h>

#include "cryptomatte.h"
#include "imageout.h"

struct App;
struct Scene;

// The channels and metadata of the passes, owning their data (the animation's writer runs on a thread).
typedef struct CryptoOut {
    CryptoPass pass[CRYPTO_KIND_COUNT];
    bool has[CRYPTO_KIND_COUNT];
    OutChannel ch[OUT_EXTRA_MAX];
    int nch;
    OutAttr attrs[CRYPTO_KIND_COUNT * 4];
    int nattr;
    char* manifest[CRYPTO_KIND_COUNT];
} CryptoOut;

// The kinds the scene's render layers ask for (bit per CryptoKind; 0: none) and the levels.
unsigned scene_crypto_kinds(const struct Scene* s);
int scene_crypto_levels(const struct Scene* s);
// The passes of the scene through its render camera at w x h, as EXR channels of `layer` ("ViewLayer"). NULL: the
// scene asks for none, has no camera, or no memory. kinds 0: the scene's own setting.
CryptoOut* crypto_out_new(struct Scene* s, int w, int h, const char* layer, unsigned kinds);
void crypto_out_attach(const CryptoOut* c, OutImage* im); // c NULL: nothing
void crypto_out_free(CryptoOut* c);

// Deep EXR (P5, deep_exr.h): whether the scene asks for it, the samples of the scene with the render's color (rgb:
// w * h * 3 premultiplied scene linear; alpha: w * h or NULL; NULL result: off, no camera or no memory) and the file's
// name beside an image's ("render_0001.exr" -> "render_0001_deep.exr").
struct DeepImage;
bool scene_deep_enabled(const struct Scene* s);
struct DeepImage* scene_deep_new(struct Scene* s, int w, int h, const float* rgb, const float* alpha);
void scene_deep_free(struct DeepImage* d);
void deep_path_beside(const char* image_path, char* out, size_t cap);
