// The .blend templates of the exporter (data/blend_templates/tpl_<version>.blend, written by tools/blend_template.py),
// embedded as byte arrays (the build makes the .inc files with tools/embed_text.cmake, which ends each with a 0).
#include <stddef.h>

static const unsigned char tpl_503[] = {
#include "tpl_503.blend.inc"
};
static const unsigned char tpl_501[] = {
#include "tpl_501.blend.inc"
};
static const unsigned char tpl_500[] = {
#include "tpl_500.blend.inc"
};
static const unsigned char tpl_405[] = {
#include "tpl_405.blend.inc"
};
static const unsigned char tpl_402[] = {
#include "tpl_402.blend.inc"
};
static const unsigned char tpl_400[] = {
#include "tpl_400.blend.inc"
};

const unsigned char* blend_template_data(int version, size_t* size);
const unsigned char* blend_template_data(int version, size_t* size) {
#define TPL(v)                                                                                                         \
    case v: *size = sizeof tpl_##v - 1; return tpl_##v;
    switch (version) {
        TPL(503)
        TPL(501)
        TPL(500)
        TPL(405)
        TPL(402)
        TPL(400)
    default: *size = 0; return NULL;
    }
#undef TPL
}
