// Generators, procedurals and filters of the texture layers (Substance Painter's): the table of definitions with
// stable ids, and the per-pixel evaluation of the generators (masks from the mesh maps) and procedurals (UV, tileable,
// or triplanar on the baked position / normal). The filters are in texgen_filters.c; the noise and pattern functions
// in kernel/texgen_kernel.h (C/GLSL dialect, so a compute shader can run them). Rows on the thread pool.
#include "texgen.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "kernel/texgen_kernel.h"
#include "platform.h"
#include "texgen_internal.h"

// --- Loops on the calling thread's own threads -------------------------------------------------------------------------
static __declspec(thread) int t_private; // 0: the shared pool; 1: serial; n: n threads (the caller and n - 1 more)

void texgen_private_threads(int n) { t_private = n < 0 ? 0 : n; }

typedef struct TgJob {
    void (*fn)(void* arg, int index);
    void* arg;
    int count;
    volatile int32_t next;
} TgJob;

static void tg_take(TgJob* j) {
    for (;;) {
        int i = tl_atomic_add(&j->next, 1) - 1;
        if (i >= j->count) return;
        j->fn(j->arg, i);
    }
}

static int tg_worker(void* a) {
    t_private = 1; // nested loops serial
    tl_thread_set_low_priority(true);
    tg_take(a);
    return 0;
}

void tg_parallel_for(int count, void (*fn)(void* arg, int index), void* arg) {
    if (t_private == 0) {
        tl_parallel_for(count, fn, arg);
        return;
    }
    TgJob j = { fn, arg, count, 0 };
    TlThread* th[64];
    int n = t_private - 1 < 64 ? t_private - 1 : 64, made = 0;
    if (count < 2) n = 0;
    for (int i = 0; i < n; i++)
        if ((th[made] = tl_thread_start(tg_worker, &j)) != NULL) made++;
    tg_take(&j);
    for (int i = 0; i < made; i++) tl_thread_join(th[i]);
}

#define COUNTOF(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define PF(id, label, d, lo, hi) { id, label, TGP_FLOAT, { d, 0, 0, 0 }, lo, hi, NULL }
#define PI(id, label, d, lo, hi) { id, label, TGP_INT, { d, 0, 0, 0 }, lo, hi, NULL }
#define PB(id, label, d) { id, label, TGP_BOOL, { d, 0, 0, 0 }, 0, 1, NULL }
#define PE(id, label, d, items) { id, label, TGP_ENUM, { d, 0, 0, 0 }, 0, 0, items }
#define PV(id, label, x, y, lo, hi) { id, label, TGP_VEC2, { x, y, 0, 0 }, lo, hi, NULL }
#define P_CONTRAST PF("contrast", N_("Contraste"), 0.0f, -1.0f, 1.0f)
#define P_BALANCE PF("balance", N_("Equilíbrio"), 0.0f, -1.0f, 1.0f)
#define P_SCALE(d) PF("scale", N_("Escala"), d, 1.0f, 64.0f)

#define I_(s) s // an enum item (msgid inside the "a|b" list)
#define M(t) (1u << (t))
#define AXES6 I_("X+") "|" I_("X-") "|" I_("Y+") "|" I_("Y-") "|" I_("Z+") "|" I_("Z-")

// --- Parameters ---------------------------------------------------------------------------------------------------

static const TexGenParam P_perlin[] = { P_SCALE(8), PI("octaves", N_("Oitavas"), 4, 1, 10),
                                        PF("roughness", N_("Rugosidade"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_fractal[] = { P_SCALE(4), PI("octaves", N_("Oitavas"), 8, 1, 10),
                                         PF("roughness", N_("Rugosidade"), 0.6f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_clouds[] = { P_SCALE(2), PI("octaves", N_("Oitavas"), 6, 1, 10),
                                        PF("roughness", N_("Rugosidade"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_cellular[] = {
    P_SCALE(8), PE("mode", N_("Modo"), 0, I_("Distância") "|" I_("Segunda distância") "|" I_("Bordas") "|" I_("Células") "|" I_("Cristal")),
    PF("jitter", N_("Desordem"), 1.0f, 0, 1), P_CONTRAST, P_BALANCE
};
static const TexGenParam P_voronoi[] = { P_SCALE(8), PF("jitter", N_("Desordem"), 1.0f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_gaussian[] = { P_SCALE(8), PF("size", N_("Tamanho"), 0.5f, 0.05f, 1.5f), P_CONTRAST, P_BALANCE };
static const TexGenParam P_white[] = { PF("scale", N_("Escala"), 256, 1, 4096), P_CONTRAST, P_BALANCE };
static const TexGenParam P_bnw[] = { P_SCALE(6), PI("octaves", N_("Oitavas"), 6, 1, 10),
                                     PF("threshold", N_("Limiar"), 0.5f, 0, 1), PF("softness", N_("Suavidade"), 0.1f, 0, 1),
                                     P_CONTRAST, P_BALANCE };
static const TexGenParam P_aniso[] = { P_SCALE(4), PI("ratio", N_("Alongamento"), 8, 1, 64),
                                       PI("octaves", N_("Oitavas"), 4, 1, 10), P_CONTRAST, P_BALANCE };
static const TexGenParam P_turb[] = { P_SCALE(4), PI("octaves", N_("Oitavas"), 6, 1, 10),
                                      PF("roughness", N_("Rugosidade"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };

static const TexGenParam P_scratches[] = {
    P_SCALE(4), PF("density", N_("Densidade"), 0.5f, 0, 1), PF("length", N_("Comprimento"), 0.6f, 0.05f, 2.0f),
    PF("width", N_("Largura"), 0.5f, 0.05f, 3.0f), PF("angle", N_("Ângulo"), 0.0f, -180, 180),
    PF("angle_random", N_("Ângulo aleatório"), 1.0f, 0, 1), P_CONTRAST, P_BALANCE
};
static const TexGenParam P_stains[] = { P_SCALE(3), PF("coverage", N_("Cobertura"), 0.4f, 0, 1),
                                        PF("softness", N_("Suavidade"), 0.3f, 0, 1), PF("ring", N_("Borda"), 0.5f, 0, 1),
                                        P_CONTRAST, P_BALANCE };
static const TexGenParam P_concrete[] = { P_SCALE(6), PF("roughness", N_("Rugosidade"), 0.5f, 0, 1),
                                          PF("pits", N_("Furos"), 0.3f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_rust[] = { P_SCALE(4), PF("coverage", N_("Cobertura"), 0.5f, 0, 1),
                                      PI("octaves", N_("Oitavas"), 6, 1, 10), P_CONTRAST, P_BALANCE };
static const TexGenParam P_leaks[] = { P_SCALE(2), PF("density", N_("Densidade"), 0.5f, 0, 1),
                                       PF("length", N_("Comprimento"), 0.6f, 0.05f, 1.0f), P_CONTRAST, P_BALANCE };
static const TexGenParam P_dirt[] = { P_SCALE(6), PF("coverage", N_("Cobertura"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_spots[] = { P_SCALE(6), PF("density", N_("Densidade"), 0.5f, 0, 1),
                                       PF("size", N_("Tamanho"), 0.5f, 0.05f, 1.0f), P_CONTRAST, P_BALANCE };
static const TexGenParam P_cracks[] = { P_SCALE(4), PF("width", N_("Largura"), 0.3f, 0, 1),
                                        PF("warp", N_("Distorção"), 0.5f, 0, 2), P_CONTRAST, P_BALANCE };
static const TexGenParam P_leaves[] = { P_SCALE(3), PF("density", N_("Densidade"), 0.7f, 0, 1),
                                        PF("size", N_("Tamanho"), 0.6f, 0.1f, 1.5f), P_CONTRAST, P_BALANCE };
static const TexGenParam P_fingerprints[] = { P_SCALE(3), PF("density", N_("Densidade"), 0.4f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_chipped[] = { P_SCALE(4), PF("coverage", N_("Cobertura"), 0.4f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_galvanic[] = { P_SCALE(6), P_CONTRAST, P_BALANCE };

static const TexGenParam P_bricks[] = {
    P_SCALE(4), PF("offset", N_("Deslocamento"), 0.5f, 0, 1), PF("gap", N_("Junta"), 0.04f, 0, 0.5f),
    PF("bevel", N_("Chanfro"), 0.04f, 0, 0.5f), PF("random_gray", N_("Cinza aleatório"), 0.3f, 0, 1), P_CONTRAST, P_BALANCE
};
static const TexGenParam P_tiles[] = { P_SCALE(4), PF("gap", N_("Junta"), 0.04f, 0, 0.5f),
                                       PF("bevel", N_("Chanfro"), 0.04f, 0, 0.5f),
                                       PF("random_gray", N_("Cinza aleatório"), 0.2f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_checker[] = { P_SCALE(8), P_CONTRAST, P_BALANCE };
static const TexGenParam P_waves[] = {
    P_SCALE(8), PE("direction", N_("Direção"), 0, I_("Horizontal") "|" I_("Vertical") "|" I_("Diagonal") "|" I_("Anéis")),
    PE("profile", N_("Perfil"), 0, I_("Seno") "|" I_("Serra") "|" I_("Triângulo")),
    PF("distortion", N_("Distorção"), 0.0f, 0, 4), P_CONTRAST, P_BALANCE
};
static const TexGenParam P_hexagon[] = { P_SCALE(8), PF("gap", N_("Junta"), 0.06f, 0, 0.5f),
                                         PF("bevel", N_("Chanfro"), 0.06f, 0, 0.5f), P_CONTRAST, P_BALANCE };
static const TexGenParam P_weave[] = { P_SCALE(16), PF("width", N_("Largura do fio"), 0.8f, 0.1f, 1),
                                       PF("bend", N_("Curvatura do fio"), 0.6f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_leather[] = { P_SCALE(8), PF("pores", N_("Poros"), 0.3f, 0, 1),
                                         PF("wrinkles", N_("Rugas"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_wood[] = { P_SCALE(6), PE("direction", N_("Direção"), 0, I_("Horizontal") "|" I_("Vertical")),
                                      PF("distortion", N_("Distorção"), 0.5f, 0, 2), PF("grain", N_("Veio"), 0.5f, 0, 1),
                                      P_CONTRAST, P_BALANCE };
static const TexGenParam P_marble[] = { P_SCALE(3), PF("turbulence", N_("Turbulência"), 1.0f, 0, 4),
                                        PF("veins", N_("Veias"), 0.5f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_stripes[] = { P_SCALE(8), PE("direction", N_("Direção"), 0, I_("Horizontal") "|" I_("Vertical")),
                                         PF("width", N_("Largura"), 0.5f, 0, 1), PF("softness", N_("Suavidade"), 0.1f, 0, 1),
                                         P_CONTRAST, P_BALANCE };
static const TexGenParam P_dots[] = { P_SCALE(8), PF("radius", N_("Raio"), 0.6f, 0, 1.4f),
                                      PF("softness", N_("Suavidade"), 0.1f, 0, 1), P_CONTRAST, P_BALANCE };
static const TexGenParam P_grad_linear[] = { PF("angle", N_("Ângulo"), 0.0f, -180, 180), PI("repeat", N_("Repetições"), 1, 1, 64),
                                             P_CONTRAST, P_BALANCE };
static const TexGenParam P_grad_radial[] = { PV("center", N_("Centro"), 0.5f, 0.5f, 0, 1), PF("radius", N_("Raio"), 0.5f, 0.01f, 2),
                                             P_CONTRAST, P_BALANCE };
static const TexGenParam P_grad_angular[] = { PV("center", N_("Centro"), 0.5f, 0.5f, 0, 1),
                                              PF("angle", N_("Ângulo"), 0.0f, -180, 180), P_CONTRAST, P_BALANCE };
static const TexGenParam P_grad_mirror[] = { PF("angle", N_("Ângulo"), 0.0f, -180, 180), PI("repeat", N_("Repetições"), 1, 1, 64),
                                             P_CONTRAST, P_BALANCE };

// Generators
#define P_GRUNGE PF("grunge_amount", N_("Quantidade de grunge"), 0.5f, 0, 1), PF("grunge_scale", N_("Escala do grunge"), 8, 1, 64)
static const TexGenParam P_edge_wear[] = { PF("level", N_("Nível"), 0.35f, 0, 1), PF("contrast", N_("Contraste"), 0.6f, 0, 1),
                                           PF("edge_width", N_("Largura da borda"), 0.5f, 0, 1),
                                           PF("ao_protect", N_("Proteção da oclusão"), 0.5f, 0, 1), P_GRUNGE };
static const TexGenParam P_fiber_wear[] = { PF("level", N_("Nível"), 0.35f, 0, 1), PF("contrast", N_("Contraste"), 0.5f, 0, 1),
                                            PF("edge_width", N_("Largura da borda"), 0.5f, 0, 1),
                                            PF("fiber_amount", N_("Quantidade de fibras"), 0.6f, 0, 1),
                                            PF("fiber_scale", N_("Escala das fibras"), 12, 1, 64) };
static const TexGenParam P_dirt_gen[] = { PF("level", N_("Nível"), 0.5f, 0, 1), PF("contrast", N_("Contraste"), 0.4f, 0, 1),
                                          PF("ao_weight", N_("Peso da oclusão"), 0.8f, 0, 1),
                                          PF("cavity_weight", N_("Peso das cavidades"), 0.5f, 0, 1), P_GRUNGE };
static const TexGenParam P_dust[] = { PE("direction", N_("Direção"), 4, AXES6), PF("level", N_("Nível"), 0.5f, 0, 1),
                                      PF("contrast", N_("Contraste"), 0.4f, 0, 1), PF("spread", N_("Abertura"), 0.5f, 0, 1),
                                      PF("ao_weight", N_("Peso da oclusão"), 0.5f, 0, 1), P_GRUNGE };
static const TexGenParam P_drip_rust[] = { PF("level", N_("Nível"), 0.4f, 0, 1), PF("contrast", N_("Contraste"), 0.5f, 0, 1),
                                           PF("drips", N_("Escorridos"), 0.5f, 0, 1),
                                           PF("drip_length", N_("Comprimento dos escorridos"), 0.6f, 0, 1),
                                           PF("scale", N_("Escala"), 8, 1, 64) };
static const TexGenParam P_leaks_gen[] = { PF("level", N_("Nível"), 0.4f, 0, 1), PF("contrast", N_("Contraste"), 0.5f, 0, 1),
                                           PF("length", N_("Comprimento"), 0.6f, 0, 1), PF("scale", N_("Escala"), 6, 1, 64) };
static const TexGenParam P_pos_grad[] = { PE("axis", N_("Eixo"), 2, I_("X") "|" I_("Y") "|" I_("Z")),
                                          PF("start", N_("Início"), 0.0f, -1, 2), PF("end", N_("Fim"), 1.0f, -1, 2),
                                          PB("invert", N_("Inverter"), 0), P_CONTRAST };
static const TexGenParam P_dist3d[] = { PF("x", N_("X"), 0.5f, -1, 2), PF("y", N_("Y"), 0.5f, -1, 2), PF("z", N_("Z"), 0.5f, -1, 2),
                                        PF("radius", N_("Raio"), 0.5f, 0.001f, 2), PF("falloff", N_("Queda"), 0.5f, 0, 1),
                                        PB("invert", N_("Inverter"), 0) };
static const TexGenParam P_curv_gen[] = { PE("mode", N_("Modo"), 0, I_("Convexo") "|" I_("Côncavo") "|" I_("Ambos")),
                                          PF("intensity", N_("Intensidade"), 0.5f, 0, 1), P_CONTRAST };
static const TexGenParam P_ao_gen[] = { PF("level", N_("Nível"), 0.5f, 0, 1), PF("contrast", N_("Contraste"), 0.3f, 0, 1),
                                        PB("invert", N_("Inverter"), 0) };
static const TexGenParam P_wn_gen[] = { PE("direction", N_("Direção"), 4, AXES6), PF("spread", N_("Abertura"), 0.5f, 0, 1),
                                        PF("contrast", N_("Contraste"), 0.5f, 0, 1) };
static const TexGenParam P_uv_border[] = { PF("width", N_("Largura (px)"), 8, 0.5f, 256), PF("falloff", N_("Queda"), 1.0f, 0.1f, 4),
                                           PB("invert", N_("Inverter"), 0) };
static const TexGenParam P_mask_builder[] = {
    PF("level", N_("Nível"), 0.5f, 0, 1), PF("contrast", N_("Contraste"), 0.5f, 0, 1),
    PF("ao_weight", N_("Peso da oclusão"), 1.0f, 0, 1),
    PF("curvature_weight", N_("Peso da curvatura"), 0.5f, 0, 1),
    PE("curvature_mode", N_("Curvatura"), 1, I_("Convexo") "|" I_("Côncavo") "|" I_("Ambos")),
    PF("normal_weight", N_("Peso da normal"), 0.0f, 0, 1), PE("normal_direction", N_("Direção da normal"), 4, AXES6),
    PF("gradient_weight", N_("Peso do gradiente"), 0.0f, 0, 1), PE("gradient_axis", N_("Eixo do gradiente"), 2, I_("X") "|" I_("Y") "|" I_("Z")),
    PF("grunge_weight", N_("Peso do grunge"), 0.3f, 0, 1), PF("grunge_scale", N_("Escala do grunge"), 8, 1, 64),
    PB("invert", N_("Inverter"), 0)
};
static const TexGenParam P_light[] = { PF("azimuth", N_("Azimute"), 45, -180, 180), PF("elevation", N_("Elevação"), 45, -90, 90),
                                       PF("wrap", N_("Envolvimento"), 0.0f, 0, 1), PF("ao_weight", N_("Peso da oclusão"), 0.5f, 0, 1),
                                       P_CONTRAST };
static const TexGenParam P_thick_gen[] = { PF("level", N_("Nível"), 0.5f, 0, 1), PF("contrast", N_("Contraste"), 0.3f, 0, 1),
                                           PB("invert", N_("Inverter"), 0) };

// Filters
static const TexGenParam P_blur[] = { PF("radius", N_("Raio (px)"), 4, 0, 256) };
static const TexGenParam P_dirblur[] = { PF("angle", N_("Ângulo"), 0, -180, 180), PF("length", N_("Comprimento (px)"), 16, 0, 512) };
static const TexGenParam P_sharpen[] = { PF("amount", N_("Intensidade"), 1.0f, 0, 5), PF("radius", N_("Raio (px)"), 1.5f, 0.5f, 32) };
static const TexGenParam P_hsl[] = { PF("hue", N_("Matiz"), 0, -0.5f, 0.5f), PF("saturation", N_("Saturação"), 0, -1, 1),
                                     PF("lightness", N_("Luminosidade"), 0, -1, 1) };
static const TexGenParam P_levels[] = { PF("in_low", N_("Entrada mín."), 0, 0, 1), PF("in_high", N_("Entrada máx."), 1, 0, 1),
                                        PF("gamma", N_("Gama"), 1, 0.05f, 10), PF("out_low", N_("Saída mín."), 0, 0, 1),
                                        PF("out_high", N_("Saída máx."), 1, 0, 1) };
static const TexGenParam P_curves[] = { PV("p1", N_("Ponto 1"), 0.25f, 0.25f, 0, 1), PV("p2", N_("Ponto 2"), 0.5f, 0.5f, 0, 1),
                                        PV("p3", N_("Ponto 3"), 0.75f, 0.75f, 0, 1) };
static const TexGenParam P_clamp[] = { PF("min", N_("Mínimo"), 0, 0, 1), PF("max", N_("Máximo"), 1, 0, 1) };
static const TexGenParam P_warp[] = { PF("intensity", N_("Intensidade (px)"), 8, 0, 256), PF("scale", N_("Escala"), 4, 1, 64),
                                      PI("octaves", N_("Oitavas"), 3, 1, 8) };
static const TexGenParam P_slope[] = { PF("intensity", N_("Intensidade (px)"), 8, 0, 256), PI("samples", N_("Amostras"), 8, 1, 64),
                                       PF("scale", N_("Escala"), 4, 1, 64),
                                       PE("source", N_("Inclinação de"), 0, I_("Ruído") "|" I_("Imagem")),
                                       PE("mode", N_("Mistura"), 0, I_("Desfoque") "|" I_("Mín.") "|" I_("Máx.")) };
static const TexGenParam P_n_from_h[] = { PF("strength", N_("Intensidade"), 1.0f, 0, 32), PB("directx", N_("DirectX"), 0) };
static const TexGenParam P_h_from_n[] = { PF("intensity", N_("Intensidade"), 1.0f, 0, 8), PB("directx", N_("DirectX"), 0) };
static const TexGenParam P_combine_n[] = { PF("strength", N_("Intensidade"), 1.0f, 0, 2) };
static const TexGenParam P_mask_blur[] = { PF("radius", N_("Raio (px)"), 8, 0, 256),
                                           PE("mask", N_("Máscara"), 0, I_("Oclusão") "|" I_("Curvatura") "|" I_("Espessura") "|" I_("Altura")),
                                           PB("invert", N_("Inverter"), 0) };
static const TexGenParam P_posterize[] = { PI("steps", N_("Níveis"), 4, 2, 64) };
static const TexGenParam P_matfx_edge[] = { PF("amount", N_("Intensidade"), 0.5f, 0, 1), PF("width", N_("Largura"), 0.5f, 0, 1) };
static const TexGenParam P_matfx_cavity[] = { PF("amount", N_("Intensidade"), 0.5f, 0, 1), PF("width", N_("Largura"), 0.5f, 0, 1) };
static const TexGenParam P_threshold[] = { PF("level", N_("Nível"), 0.5f, 0, 1), PF("softness", N_("Suavidade"), 0.02f, 0, 1) };

// --- The table --------------------------------------------------------------------------------------------------

#include "kernel/texgen_impl.h" // TG_* (procedurals, generators, TG_FILTER_BASE + TGF_* for the filters)

typedef struct TgEntry {
    TexGenDef def;
    int impl;
} TgEntry;

#define PROC(id, name, cat, params, impl) { { id, name, cat, TEXGEN_PROCEDURAL, 1, params, COUNTOF(params), 0 }, impl }
#define PROC_TRI(id, name, cat, params, impl)                                                                           \
    { { id, name, cat, TEXGEN_PROCEDURAL, 1, params, COUNTOF(params), 0 }, impl }
#define GEN(id, name, params, maps, impl) { { id, name, N_("Geradores"), TEXGEN_GENERATOR, 1, params, COUNTOF(params), maps }, impl }
#define FILT(id, name, ch, params, maps, impl)                                                                          \
    { { id, name, N_("Filtros"), TEXGEN_FILTER, ch, params, COUNTOF(params), maps }, TG_FILTER_BASE + impl }
#define FILT0(id, name, ch, maps, impl) { { id, name, N_("Filtros"), TEXGEN_FILTER, ch, NULL, 0, maps }, TG_FILTER_BASE + impl }

#define CAT_NOISE N_("Ruídos")
#define CAT_GRUNGE N_("Grunges")
#define CAT_PATTERN N_("Padrões")
#define CAT_GRADIENT N_("Gradientes")
#define GEN_MAPS_POS (M(MESHMAP_POSITION) | M(MESHMAP_WORLD_NORMAL))

static const TgEntry g_entries[] = {
    PROC("perlin_noise", N_("Ruído Perlin"), CAT_NOISE, P_perlin, TG_PERLIN),
    PROC("fractal_sum", N_("Soma fractal"), CAT_NOISE, P_fractal, TG_FRACTAL),
    PROC("clouds", N_("Nuvens"), CAT_NOISE, P_clouds, TG_CLOUDS),
    PROC("cellular", N_("Celular"), CAT_NOISE, P_cellular, TG_CELLULAR),
    PROC("voronoi", N_("Voronoi"), CAT_NOISE, P_voronoi, TG_VORONOI),
    PROC("gaussian_noise", N_("Ruído gaussiano"), CAT_NOISE, P_gaussian, TG_GAUSSIAN),
    PROC("white_noise", N_("Ruído branco"), CAT_NOISE, P_white, TG_WHITE),
    PROC("bnw_spots", N_("Manchas preto e branco"), CAT_NOISE, P_bnw, TG_BNW),
    PROC("anisotropic_noise", N_("Ruído anisotrópico"), CAT_NOISE, P_aniso, TG_ANISO),
    PROC("turbulence", N_("Turbulência"), CAT_NOISE, P_turb, TG_TURB),
    PROC("grunge_scratches", N_("Arranhões"), CAT_GRUNGE, P_scratches, TG_SCRATCHES),
    PROC("grunge_stains", N_("Manchas"), CAT_GRUNGE, P_stains, TG_STAINS),
    PROC("grunge_concrete", N_("Concreto"), CAT_GRUNGE, P_concrete, TG_CONCRETE),
    PROC("grunge_rust", N_("Ferrugem"), CAT_GRUNGE, P_rust, TG_RUST),
    PROC("grunge_leaks", N_("Vazamentos"), CAT_GRUNGE, P_leaks, TG_LEAKS),
    PROC("grunge_dirt", N_("Sujeira"), CAT_GRUNGE, P_dirt, TG_DIRT),
    PROC("grunge_spots", N_("Respingos"), CAT_GRUNGE, P_spots, TG_SPOTS),
    PROC("grunge_cracks", N_("Rachaduras"), CAT_GRUNGE, P_cracks, TG_CRACKS),
    PROC("grunge_leaves", N_("Folhas"), CAT_GRUNGE, P_leaves, TG_LEAVES),
    PROC("grunge_fingerprints", N_("Impressões digitais"), CAT_GRUNGE, P_fingerprints, TG_FINGERPRINTS),
    PROC("grunge_chipped_paint", N_("Tinta lascada"), CAT_GRUNGE, P_chipped, TG_CHIPPED),
    PROC("grunge_galvanized", N_("Galvanizado"), CAT_GRUNGE, P_galvanic, TG_GALVANIC),
    PROC("pattern_bricks", N_("Tijolos"), CAT_PATTERN, P_bricks, TG_BRICKS),
    PROC("pattern_tiles", N_("Ladrilhos"), CAT_PATTERN, P_tiles, TG_TILES),
    PROC("pattern_checker", N_("Xadrez"), CAT_PATTERN, P_checker, TG_CHECKER),
    PROC("pattern_waves", N_("Ondas"), CAT_PATTERN, P_waves, TG_WAVES),
    PROC("pattern_hexagon", N_("Hexágonos"), CAT_PATTERN, P_hexagon, TG_HEXAGON),
    PROC("pattern_weave", N_("Trama"), CAT_PATTERN, P_weave, TG_WEAVE),
    PROC("pattern_leather", N_("Couro"), CAT_PATTERN, P_leather, TG_LEATHER),
    PROC("pattern_wood", N_("Madeira"), CAT_PATTERN, P_wood, TG_WOOD),
    PROC("pattern_marble", N_("Mármore"), CAT_PATTERN, P_marble, TG_MARBLE),
    PROC("pattern_stripes", N_("Listras"), CAT_PATTERN, P_stripes, TG_STRIPES),
    PROC("pattern_dots", N_("Bolinhas"), CAT_PATTERN, P_dots, TG_DOTS),
    PROC("gradient_linear", N_("Gradiente linear"), CAT_GRADIENT, P_grad_linear, TG_GRAD_LINEAR),
    PROC("gradient_radial", N_("Gradiente radial"), CAT_GRADIENT, P_grad_radial, TG_GRAD_RADIAL),
    PROC("gradient_angular", N_("Gradiente angular"), CAT_GRADIENT, P_grad_angular, TG_GRAD_ANGULAR),
    PROC("gradient_mirror", N_("Gradiente espelhado"), CAT_GRADIENT, P_grad_mirror, TG_GRAD_MIRROR),

    GEN("metal_edge_wear", N_("Desgaste de borda (metal)"), P_edge_wear,
        M(MESHMAP_CURVATURE) | M(MESHMAP_AO) | GEN_MAPS_POS, TG_EDGE_WEAR),
    GEN("fiberglass_edge_wear", N_("Desgaste de borda (fibra de vidro)"), P_fiber_wear,
        M(MESHMAP_CURVATURE) | GEN_MAPS_POS, TG_FIBER_WEAR),
    GEN("dirt", N_("Sujeira"), P_dirt_gen, M(MESHMAP_AO) | M(MESHMAP_CURVATURE) | GEN_MAPS_POS, TG_DIRT_GEN),
    GEN("dust", N_("Poeira"), P_dust, M(MESHMAP_AO) | GEN_MAPS_POS, TG_DUST),
    GEN("dripping_rust", N_("Ferrugem escorrendo"), P_drip_rust,
        M(MESHMAP_AO) | M(MESHMAP_CURVATURE) | GEN_MAPS_POS, TG_DRIP_RUST),
    GEN("leaks", N_("Vazamentos"), P_leaks_gen, M(MESHMAP_AO) | GEN_MAPS_POS, TG_LEAKS_GEN),
    GEN("position_gradient", N_("Gradiente 3D linear"), P_pos_grad, M(MESHMAP_POSITION), TG_POS_GRAD),
    GEN("distance_3d", N_("Distância 3D"), P_dist3d, M(MESHMAP_POSITION), TG_DIST3D),
    GEN("curvature", N_("Curvatura"), P_curv_gen, M(MESHMAP_CURVATURE), TG_CURV_GEN),
    GEN("ambient_occlusion", N_("Oclusão de ambiente"), P_ao_gen, M(MESHMAP_AO), TG_AO_GEN),
    GEN("world_normal", N_("Normal do mundo"), P_wn_gen, M(MESHMAP_WORLD_NORMAL), TG_WN_GEN),
    GEN("uv_border", N_("Distância da borda de UV"), P_uv_border, M(MESHMAP_OPACITY), TG_UV_BORDER),
    GEN("mask_builder", N_("Construtor de máscara"), P_mask_builder,
        M(MESHMAP_AO) | M(MESHMAP_CURVATURE) | GEN_MAPS_POS, TG_MASK_BUILDER),
    GEN("light", N_("Luz"), P_light, M(MESHMAP_WORLD_NORMAL) | M(MESHMAP_AO), TG_LIGHT),
    GEN("thickness", N_("Espessura"), P_thick_gen, M(MESHMAP_THICKNESS), TG_THICK_GEN),

    FILT("blur", N_("Desfoque"), 4, P_blur, 0, TGF_BLUR),
    FILT("directional_blur", N_("Desfoque direcional"), 4, P_dirblur, 0, TGF_DIRBLUR),
    FILT("sharpen", N_("Nitidez"), 4, P_sharpen, 0, TGF_SHARPEN),
    FILT("hsl", N_("HSL"), 4, P_hsl, 0, TGF_HSL),
    FILT("levels", N_("Níveis"), 4, P_levels, 0, TGF_LEVELS),
    FILT("curves", N_("Curvas"), 4, P_curves, 0, TGF_CURVES),
    FILT0("invert", N_("Inverter"), 4, 0, TGF_INVERT),
    FILT("clamp", N_("Limitar"), 4, P_clamp, 0, TGF_CLAMP),
    FILT("warp", N_("Distorcer"), 4, P_warp, 0, TGF_WARP),
    FILT("slope_blur", N_("Desfoque por inclinação"), 4, P_slope, 0, TGF_SLOPE_BLUR),
    FILT("normal_from_height", N_("Normal a partir da altura"), 3, P_n_from_h, 0, TGF_NORMAL_FROM_HEIGHT),
    FILT("height_from_normal", N_("Altura a partir da normal"), 1, P_h_from_n, 0, TGF_HEIGHT_FROM_NORMAL),
    FILT("combine_normals", N_("Combinar com a normal assada"), 3, P_combine_n, M(MESHMAP_NORMAL), TGF_COMBINE_NORMALS),
    FILT("mask_blur", N_("Desfoque por máscara"), 4, P_mask_blur, M(MESHMAP_AO) | M(MESHMAP_CURVATURE) | M(MESHMAP_THICKNESS) | M(MESHMAP_HEIGHT), TGF_MASK_BLUR),
    FILT("posterize", N_("Posterizar"), 4, P_posterize, 0, TGF_POSTERIZE),
    FILT("matfx_edge", N_("MatFX: borda"), 4, P_matfx_edge, M(MESHMAP_CURVATURE), TGF_MATFX_EDGE),
    FILT("matfx_cavity", N_("MatFX: cavidade"), 4, P_matfx_cavity, M(MESHMAP_AO) | M(MESHMAP_CURVATURE), TGF_MATFX_CAVITY),
    FILT0("grayscale", N_("Escala de cinza"), 1, 0, TGF_GRAYSCALE),
    FILT("threshold", N_("Limiar"), 4, P_threshold, 0, TGF_THRESHOLD),
};

int texgen_count(void) { return COUNTOF(g_entries); }
const TexGenDef* texgen_def(int i) { return i >= 0 && i < COUNTOF(g_entries) ? &g_entries[i].def : NULL; }
const TexGenDef* texgen_find(const char* id) {
    if (!id) return NULL;
    for (int i = 0; i < COUNTOF(g_entries); i++)
        if (strcmp(g_entries[i].def.id, id) == 0) return &g_entries[i].def;
    return NULL;
}
void texgen_params_default(const TexGenDef* d, float* params) {
    if (!d || !params) return;
    for (int i = 0; i < d->param_count; i++) memcpy(params + 4 * i, d->params[i].def, sizeof(float) * 4);
}
int texgen_param_index(const TexGenDef* d, const char* id) {
    if (!d || !id) return -1;
    for (int i = 0; i < d->param_count; i++)
        if (strcmp(d->params[i].id, id) == 0) return i;
    return -1;
}
static int impl_of(const TexGenDef* d) {
    const TgEntry* e = (const TgEntry*)d;
    if (e < g_entries || e >= g_entries + COUNTOF(g_entries)) {
        const TexGenDef* f = texgen_find(d->id);
        if (!f) return -1;
        e = (const TgEntry*)f;
    }
    return e->impl;
}
int texgen_impl(const TexGenDef* d) { return d ? impl_of(d) : -1; }

// --- Maps ---------------------------------------------------------------------------------------------------------

void tg_map_sample(const TexImage* im, float u, float v, float* out) {
    int W = im->width, H = im->height, ch = im->channels;
    float x = u * (float)W - 0.5f, y = v * (float)H - 0.5f;
    int x0 = (int)tg_floor(x), y0 = (int)tg_floor(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int xa = x0 < 0 ? 0 : (x0 >= W ? W - 1 : x0), xb = x0 + 1 < 0 ? 0 : (x0 + 1 >= W ? W - 1 : x0 + 1);
    int ya = y0 < 0 ? 0 : (y0 >= H ? H - 1 : y0), yb = y0 + 1 < 0 ? 0 : (y0 + 1 >= H ? H - 1 : y0 + 1);
    const float* a = im->data + ((size_t)ya * W + xa) * ch;
    const float* b = im->data + ((size_t)ya * W + xb) * ch;
    const float* c = im->data + ((size_t)yb * W + xa) * ch;
    const float* d = im->data + ((size_t)yb * W + xb) * ch;
    for (int k = 0; k < ch; k++) out[k] = (a[k] + (b[k] - a[k]) * fx) * (1 - fy) + (c[k] + (d[k] - c[k]) * fx) * fy;
}

// A map's value at the pixel (direct when it has the output's size), or the neutral value.
typedef struct PixMaps {
    float ao, curv, thick, height, opac;
    vec3 pos, wn; // position 0..1, world (object) normal -1..1
} PixMaps;

static float map1(const TgEval* e, MeshMapType t, size_t pix, float u, float v, float def) {
    const TexImage* im = e->map[t];
    if (!im) return def;
    if (im->width == e->W && im->height == e->H) return im->data[pix * im->channels];
    float o[4];
    tg_map_sample(im, u, v, o);
    return o[0];
}
static vec3 map3(const TgEval* e, MeshMapType t, size_t pix, float u, float v, vec3 def) {
    const TexImage* im = e->map[t];
    if (!im || im->channels < 3) return def;
    if (im->width == e->W && im->height == e->H) {
        const float* o = im->data + pix * im->channels;
        return v3(o[0], o[1], o[2]);
    }
    float o[4];
    tg_map_sample(im, u, v, o);
    return v3(o[0], o[1], o[2]);
}

static PixMaps pix_maps(const TgEval* e, size_t pix, float u, float v) {
    PixMaps m;
    unsigned need = e->d->needs_maps;
    m.ao = need & M(MESHMAP_AO) ? map1(e, MESHMAP_AO, pix, u, v, 1.0f) : 1.0f;
    m.curv = need & M(MESHMAP_CURVATURE) ? map1(e, MESHMAP_CURVATURE, pix, u, v, 0.5f) : 0.5f;
    m.thick = need & M(MESHMAP_THICKNESS) ? map1(e, MESHMAP_THICKNESS, pix, u, v, 1.0f) : 1.0f;
    m.opac = need & M(MESHMAP_OPACITY) ? map1(e, MESHMAP_OPACITY, pix, u, v, 1.0f) : 1.0f;
    m.height = 0.5f;
    m.pos = map3(e, MESHMAP_POSITION, pix, u, v, v3(u, v, 0.5f));
    vec3 n = map3(e, MESHMAP_WORLD_NORMAL, pix, u, v, v3(0.5f, 0.5f, 1.0f));
    m.wn = v3_norm(v3(n.x * 2 - 1, n.y * 2 - 1, n.z * 2 - 1));
    if (v3_dot(m.wn, m.wn) < 0.5f) m.wn = v3(0, 0, 1);
    return m;
}

static vec3 axis_dir(int a) {
    static const float d[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    a = a < 0 ? 0 : (a > 5 ? 5 : a);
    return v3(d[a][0], d[a][1], d[a][2]);
}

// --- Procedurals --------------------------------------------------------------------------------------------------

// Cells per UV unit: an integer when tiling (wrap), so the lattice repeats exactly on the square.
static int cells_i(float scale, float uv_scale) {
    float c = scale * (uv_scale > 0.0f ? uv_scale : 1.0f);
    int n = (int)tg_floor(c + 0.5f);
    return n < 1 ? 1 : n;
}

// The procedural at (u, v) (UV square, or a triplanar plane's coordinates), before contrast/balance.
static float proc_at(const TgEval* e, float u, float v, bool wrap) {
    float us = e->in->uv_scale > 0.0f ? e->in->uv_scale : 1.0f;
    float sc = TGF(e, 0);
    int n = cells_i(sc, us);
    float fn = wrap ? (float)n : sc * us;
    int P = wrap ? n : 0;
    float x = u * fn, y = v * fn;
    uint32_t s = e->seed;
    switch (e->impl) {
    case TG_PERLIN:
    case TG_FRACTAL: return tg_proc_perlin(x, y, P, P, TGI(e, 1), TGF(e, 2), s);
    case TG_CLOUDS: return tg_proc_clouds(x, y, P, P, TGI(e, 1), TGF(e, 2), s);
    case TG_CELLULAR: return tg_proc_cellular(x, y, P, P, TGI(e, 1), TGF(e, 2), s);
    case TG_VORONOI: return tg_proc_cellular(x, y, P, P, 3, TGF(e, 1), s);
    case TG_GAUSSIAN: return tg_proc_gaussian(x, y, P, P, TGF(e, 1), s);
    case TG_WHITE: return tg_proc_white(x, y, P, P, s);
    case TG_BNW: return tg_proc_bnw_spots(x, y, P, P, TGI(e, 1), TGF(e, 2), TGF(e, 3), s);
    case TG_ANISO: return tg_proc_aniso(x, y, P, P, TGI(e, 1), TGI(e, 2), s);
    case TG_TURB: return tg_saturate(tg_turb2(x, y, P, P, TGI(e, 1), TGF(e, 2), s) * 1.6f);
    case TG_SCRATCHES:
        return tg_grunge_scratches(x, y, P, P, TGF(e, 1), TGF(e, 2), TGF(e, 3), TGF(e, 4) * 0.01745329f, TGF(e, 5), s);
    case TG_STAINS: return tg_grunge_stains(x, y, P, P, TGF(e, 1), TGF(e, 2), TGF(e, 3), s);
    case TG_CONCRETE: return tg_grunge_concrete(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_RUST: return tg_grunge_rust(x, y, P, P, TGF(e, 1), TGI(e, 2), s);
    case TG_LEAKS: return tg_grunge_leaks(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_DIRT: return tg_grunge_dirt(x, y, P, P, TGF(e, 1), s);
    case TG_SPOTS: return tg_grunge_spots(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_CRACKS: return tg_grunge_cracks(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_LEAVES: return tg_grunge_leaves(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_FINGERPRINTS: return tg_grunge_fingerprints(x, y, P, P, TGF(e, 1), s);
    case TG_CHIPPED: return tg_grunge_chipped(x, y, P, P, TGF(e, 1), s);
    case TG_GALVANIC: return tg_grunge_galvanic(x, y, P, P, s);
    case TG_BRICKS: { // bricks twice as wide as tall: n columns, 2n rows
        float yy = v * fn * 2.0f;
        return tg_pattern_bricks(x, yy, P, P * 2, TGF(e, 1), TGF(e, 2), TGF(e, 3), TGF(e, 4), s);
    }
    case TG_TILES: return tg_pattern_bricks(x, y, P, P, 0.0f, TGF(e, 1), TGF(e, 2), TGF(e, 3), s);
    case TG_CHECKER: return tg_pattern_checker(x, y);
    case TG_WAVES: return tg_pattern_waves(x, y, TGI(e, 1), TGI(e, 2), TGF(e, 3), P, P, s);
    case TG_HEXAGON: { // y in units of sqrt(3): an integer count of rows near n / sqrt(3)
        float ny = wrap ? (float)cells_i(sc / 1.7320508f, us) : fn / 1.7320508f;
        return tg_pattern_hexagon(x, v * ny, TGF(e, 1), TGF(e, 2));
    }
    case TG_WEAVE: return tg_pattern_weave(x, y, TGF(e, 1), TGF(e, 2));
    case TG_LEATHER: return tg_pattern_leather(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_WOOD: return tg_pattern_wood(x, y, P, P, TGI(e, 1), TGF(e, 2), TGF(e, 3), s);
    case TG_MARBLE: return tg_pattern_marble(x, y, P, P, TGF(e, 1), TGF(e, 2), s);
    case TG_STRIPES: return tg_pattern_stripes(TGI(e, 1) == 0 ? y : x, TGF(e, 2), TGF(e, 3));
    case TG_DOTS: return tg_pattern_dots(x, y, TGF(e, 1), TGF(e, 2));
    case TG_GRAD_LINEAR:
    case TG_GRAD_MIRROR: {
        float a = TGF(e, 0) * 0.01745329f, ca = cosf(a), sa = sinf(a);
        // the projection on the direction, 0..1 over the square's extent in that direction
        float lo = tg_min(0.0f, ca) + tg_min(0.0f, sa), hi = tg_max(0.0f, ca) + tg_max(0.0f, sa);
        float t = ((u * ca + v * sa) - lo) / tg_max(hi - lo, 1e-6f) * (float)(TGI(e, 1) < 1 ? 1 : TGI(e, 1));
        if (e->impl == TG_GRAD_MIRROR) return 1.0f - fabsf(tg_fract(t * 0.5f) * 2.0f - 1.0f);
        int rep = TGI(e, 1) < 1 ? 1 : TGI(e, 1);
        return rep == 1 ? tg_saturate(t) : tg_fract(t);
    }
    case TG_GRAD_RADIAL: {
        float dx = u - TGF(e, 0), dy = v - e->p[1];
        return tg_saturate(1.0f - sqrtf(dx * dx + dy * dy) / tg_max(TGF(e, 1), 1e-4f));
    }
    case TG_GRAD_ANGULAR: {
        float dx = u - TGF(e, 0), dy = v - e->p[1];
        float a = atan2f(dy, dx) - TGF(e, 1) * 0.01745329f;
        return tg_fract(a / 6.2831853f);
    }
    default: return 0.0f;
    }
}

static bool impl_is_gradient(int impl) { return impl >= TG_GRAD_LINEAR && impl <= TG_GRAD_MIRROR; }

// Contrast and balance are the last two parameters of every procedural.
static float proc_post(const TgEval* e, float v) {
    int n = e->d->param_count;
    return tg_contrast(v, TGF(e, n - 2), TGF(e, n - 1));
}

static float proc_pixel(const TgEval* e, size_t pix, float u, float v) {
    if (e->in->triplanar && e->map[MESHMAP_POSITION] && e->map[MESHMAP_WORLD_NORMAL] && !impl_is_gradient(e->impl)) {
        vec3 p = map3(e, MESHMAP_POSITION, pix, u, v, v3(0.5f, 0.5f, 0.5f));
        vec3 n = map3(e, MESHMAP_WORLD_NORMAL, pix, u, v, v3(0.5f, 0.5f, 1.0f));
        float nx = fabsf(n.x * 2 - 1), ny = fabsf(n.y * 2 - 1), nz = fabsf(n.z * 2 - 1);
        float wx = nx * nx * nx * nx, wy = ny * ny * ny * ny, wz = nz * nz * nz * nz, ws = wx + wy + wz;
        if (!(ws > 1e-12f)) wz = ws = 1.0f;
        float r = 0.0f;
        if (wx > 1e-4f * ws) r += wx * proc_at(e, p.y, p.z, false);
        if (wy > 1e-4f * ws) r += wy * proc_at(e, p.x, p.z, false);
        if (wz > 1e-4f * ws) r += wz * proc_at(e, p.x, p.y, false);
        return proc_post(e, r / ws);
    }
    return proc_post(e, proc_at(e, u, v, !impl_is_gradient(e->impl)));
}

// --- Generators ---------------------------------------------------------------------------------------------------

// Seamless noise for the generators: 3D on the baked position (no UV seams), -1..1.
static float gen_noise(const TgEval* e, vec3 pos, float scale, int octaves, uint32_t salt) {
    return tg_fbm3(v3_scale(pos, scale), octaves, 0.55f, e->seed ^ salt);
}

static float curvature_term(float curv, int mode, float gain) {
    float c = (curv - 0.5f) * 2.0f * (1.0f + gain * 9.0f);
    if (mode == 0) return tg_saturate(c);
    if (mode == 1) return tg_saturate(-c);
    return tg_saturate(fabsf(c));
}

static float gen_pixel(const TgEval* e, PixMaps m, size_t pix) {
    (void)pix;
    switch (e->impl) {
    case TG_EDGE_WEAR: {
        float edge = curvature_term(m.curv, 0, TGF(e, 2));
        float g = 0.5f + 0.5f * gen_noise(e, m.pos, TGF(e, 5), 5, 0x1u);
        float v = edge * (1.0f - TGF(e, 4) + TGF(e, 4) * 2.0f * g) * kmix(1.0f, m.ao, TGF(e, 3));
        return tg_level(tg_saturate(v), TGF(e, 0), TGF(e, 1));
    }
    case TG_FIBER_WEAR: {
        float edge = curvature_term(m.curv, 0, TGF(e, 2));
        float s = TGF(e, 4);
        // fibers: turbulence stretched along the object's X (glass mat weave), crossed with Y
        float f1 = fabsf(tg_fbm3(v3(m.pos.x * s * 0.2f, m.pos.y * s * 3.0f, m.pos.z * s * 3.0f), 4, 0.5f, e->seed ^ 2u));
        float f2 = fabsf(tg_fbm3(v3(m.pos.x * s * 3.0f, m.pos.y * s * 0.2f, m.pos.z * s * 3.0f), 4, 0.5f, e->seed ^ 3u));
        float fib = tg_saturate(1.0f - tg_min(f1, f2) * 4.0f);
        float v = edge * (1.0f - TGF(e, 3) + TGF(e, 3) * 2.0f * fib);
        return tg_level(tg_saturate(v), TGF(e, 0), TGF(e, 1));
    }
    case TG_DIRT_GEN: {
        float occ = 1.0f - m.ao, cav = curvature_term(m.curv, 1, 0.5f);
        float wsum = TGF(e, 2) + TGF(e, 3);
        float base = wsum > 0 ? (TGF(e, 2) * occ + TGF(e, 3) * cav) / wsum : 0.0f;
        float g = 0.5f + 0.5f * gen_noise(e, m.pos, TGF(e, 5), 5, 0x4u);
        float v = base * (1.0f - TGF(e, 4) + TGF(e, 4) * 2.0f * g);
        return tg_level(tg_saturate(v), TGF(e, 0), TGF(e, 1));
    }
    case TG_DUST: {
        float up = v3_dot(m.wn, axis_dir(TGI(e, 0)));
        float spread = TGF(e, 3);
        float facing = tg_smooth(1.0f - spread * 2.0f - 0.05f, 1.0f - spread * 2.0f + 0.3f, up);
        float g = 0.5f + 0.5f * gen_noise(e, m.pos, TGF(e, 6), 5, 0x5u);
        float v = facing * kmix(1.0f, tg_saturate(0.5f + (1.0f - m.ao)), TGF(e, 4)); // more in the occluded parts
        v *= 1.0f - TGF(e, 5) + TGF(e, 5) * 2.0f * g;
        return tg_level(tg_saturate(v), TGF(e, 1), TGF(e, 2));
    }
    case TG_DRIP_RUST:
    case TG_LEAKS_GEN: {
        bool rust = e->impl == TG_DRIP_RUST;
        float s = rust ? TGF(e, 4) : TGF(e, 3), len = rust ? TGF(e, 3) : TGF(e, 2);
        float src = rust ? 0.6f * (1.0f - m.ao) + 0.6f * curvature_term(m.curv, 1, 0.5f) : 0.0f;
        float spots = rust ? 0.5f + 0.5f * gen_noise(e, m.pos, s, 5, 0x6u) : 0.5f;
        src *= 0.5f + spots;
        // vertical streaks in object space: noise squeezed along Z
        float stretch = kmix(1.0f, 0.04f, len);
        float n = tg_fbm3(v3(m.pos.x * s * 4.0f, m.pos.y * s * 4.0f, m.pos.z * s * 4.0f * stretch), 4, 0.5f, e->seed ^ 0x7u);
        float streak = tg_smooth(0.15f, 0.45f, n);
        float side = 1.0f - fabsf(m.wn.z); // streaks run on the walls, not on the floor or ceiling
        float amount = rust ? TGF(e, 2) : 1.0f;
        float v = tg_max(src, streak * side * amount * (rust ? 0.9f : kmix(0.5f, 1.0f, m.ao)));
        return tg_level(tg_saturate(v), TGF(e, 0), TGF(e, 1));
    }
    case TG_POS_GRAD: {
        int a = TGI(e, 0);
        float x = a == 0 ? m.pos.x : (a == 1 ? m.pos.y : m.pos.z);
        float d = TGF(e, 2) - TGF(e, 1);
        float v = tg_saturate(fabsf(d) > 1e-6f ? (x - TGF(e, 1)) / d : (x >= TGF(e, 1) ? 1.0f : 0.0f));
        if (TGB(e, 3)) v = 1.0f - v;
        return tg_contrast(v, TGF(e, 4), 0.0f);
    }
    case TG_DIST3D: {
        vec3 c = v3(TGF(e, 0), TGF(e, 1), TGF(e, 2));
        float d = v3_len(v3_sub(m.pos, c)), r = TGF(e, 3), f = TGF(e, 4);
        float v = 1.0f - tg_smooth(r * (1.0f - f), r + 1e-5f, d);
        return TGB(e, 5) ? 1.0f - v : v;
    }
    case TG_CURV_GEN: return tg_contrast(curvature_term(m.curv, TGI(e, 0), TGF(e, 1)), TGF(e, 2), 0.0f);
    case TG_AO_GEN: {
        float v = tg_level(1.0f - m.ao, TGF(e, 0), TGF(e, 1));
        return TGB(e, 2) ? 1.0f - v : v;
    }
    case TG_WN_GEN: {
        float d = v3_dot(m.wn, axis_dir(TGI(e, 0)));
        return tg_level(d * 0.5f + 0.5f, TGF(e, 1), TGF(e, 2));
    }
    case TG_MASK_BUILDER: {
        float w[5] = { TGF(e, 2), TGF(e, 3), TGF(e, 5), TGF(e, 7), TGF(e, 9) };
        float t[5];
        t[0] = 1.0f - m.ao;
        t[1] = curvature_term(m.curv, TGI(e, 4), 0.5f);
        t[2] = v3_dot(m.wn, axis_dir(TGI(e, 6))) * 0.5f + 0.5f;
        int a = TGI(e, 8);
        t[3] = a == 0 ? m.pos.x : (a == 1 ? m.pos.y : m.pos.z);
        t[4] = 0.5f + 0.5f * gen_noise(e, m.pos, TGF(e, 10), 5, 0x8u);
        float s = 0.0f, ws = 0.0f;
        for (int i = 0; i < 4; i++) s += w[i] * t[i], ws += w[i];
        float v = ws > 0 ? s / ws : 0.5f;
        v = v * (1.0f - w[4] + w[4] * 2.0f * t[4]);
        v = tg_level(tg_saturate(v), TGF(e, 0), TGF(e, 1));
        return TGB(e, 11) ? 1.0f - v : v;
    }
    case TG_LIGHT: {
        float az = TGF(e, 0) * 0.01745329f, el = TGF(e, 1) * 0.01745329f;
        vec3 L = v3(cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
        float wrap = TGF(e, 2);
        float v = tg_saturate((v3_dot(m.wn, L) + wrap) / (1.0f + wrap)) * kmix(1.0f, m.ao, TGF(e, 3));
        return tg_contrast(v, TGF(e, 4), 0.0f);
    }
    case TG_THICK_GEN: {
        float v = tg_level(m.thick, TGF(e, 0), TGF(e, 1));
        return TGB(e, 2) ? 1.0f - v : v;
    }
    default: return 0.0f;
    }
}

// UV border distance: the distance (px) from each covered pixel to the nearest uncovered one, by an exact
// 2-pass Euclidean distance transform (Felzenszwalb and Huttenlocher) on the coverage.
static void edt_1d(const double* f, int n, double* d, int* v, double* z) {
    int k = 0;
    v[0] = 0;
    z[0] = -1e300, z[1] = 1e300;
    for (int q = 1; q < n; q++) {
        double s = ((f[q] + (double)q * q) - (f[v[k]] + (double)v[k] * v[k])) / (2.0 * (q - v[k]));
        while (s <= z[k]) {
            k--;
            s = ((f[q] + (double)q * q) - (f[v[k]] + (double)v[k] * v[k])) / (2.0 * (q - v[k]));
        }
        k++;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e300;
    }
    k = 0;
    for (int q = 0; q < n; q++) {
        while (z[k + 1] < (double)q) k++;
        double dq = (double)(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

typedef struct EdtJob {
    double* g; // W x H squared distances
    int W, H;
    bool cols;
} EdtJob;

static void edt_job(void* arg, int i) {
    EdtJob* j = arg;
    int n = j->cols ? j->H : j->W;
    double* f = malloc(sizeof(double) * (size_t)n * 3 + sizeof(double));
    int* v = malloc(sizeof(int) * n);
    if (!f || !v) {
        free(f), free(v);
        return;
    }
    double *d = f + n, *z = f + 2 * n;
    for (int q = 0; q < n; q++) f[q] = j->cols ? j->g[(size_t)q * j->W + i] : j->g[(size_t)i * j->W + q];
    edt_1d(f, n, d, v, z);
    for (int q = 0; q < n; q++) {
        if (j->cols) j->g[(size_t)q * j->W + i] = d[q];
        else j->g[(size_t)i * j->W + q] = d[q];
    }
    free(f), free(v);
}

static bool uv_border(TgEval* e) {
    int W = e->W, H = e->H;
    double* g = malloc(sizeof(double) * (size_t)W * H);
    if (!g) return false;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t p = (size_t)y * W + x;
            float c = map1(e, MESHMAP_OPACITY, p, ((float)x + 0.5f) / W, ((float)y + 0.5f) / H, 1.0f);
            g[p] = c > 0.0f ? 1e20 : 0.0;
        }
    EdtJob j = { g, W, H, true };
    tg_parallel_for(W, edt_job, &j);
    j.cols = false;
    tg_parallel_for(H, edt_job, &j);
    float width = TGF(e, 0), fall = TGF(e, 1);
    bool inv = TGB(e, 2);
    for (size_t p = 0; p < (size_t)W * H; p++) {
        float d = (float)sqrt(g[p]); // 0 outside the islands, then 1, 2... px inside
        float v = g[p] <= 0.0 ? 1.0f : powf(1.0f - tg_saturate((d - 0.5f) / width), fall);
        e->out->data[p] = inv ? 1.0f - v : v;
    }
    free(g);
    return true;
}

// --- Evaluation -------------------------------------------------------------------------------------------------

static void row_job(void* arg, int y) {
    TgEval* e = arg;
    int W = e->W;
    float v = ((float)y + 0.5f) / (float)e->H;
    float* o = e->out->data + (size_t)y * W;
    bool gen = e->d->kind == TEXGEN_GENERATOR;
    for (int x = 0; x < W; x++) {
        size_t pix = (size_t)y * W + x;
        float u = ((float)x + 0.5f) / (float)W;
        if (gen) o[x] = gen_pixel(e, pix_maps(e, pix, u, v), pix);
        else o[x] = proc_pixel(e, pix, u, v);
    }
}

static bool err_out(char* err, size_t cap, const char* msgid) {
    if (err && cap) snprintf(err, cap, "%s", TR(msgid));
    return false;
}

bool texgen_eval(const TexGenDef* d, const float* params, const TexGenInput* in, TexImage* out, char* err,
                 size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!d || !in || !out) return err_out(err, err_cap, N_("Parâmetros inválidos."));
    int impl = impl_of(d);
    if (impl < 0) return err_out(err, err_cap, N_("Gerador desconhecido."));
    TgEval e;
    memset(&e, 0, sizeof e);
    e.d = d, e.impl = impl, e.in = in;
    float defaults[4 * 32];
    if (!params) {
        memset(defaults, 0, sizeof defaults);
        texgen_params_default(d, defaults);
        params = defaults;
    }
    e.p = params;
    e.seed = (uint32_t)tg_hash1(in->seed * 0x9e3779b9u + 0x632be5abu);
    e.W = in->width, e.H = in->height;
    if (d->kind == TEXGEN_FILTER && in->src && in->src->data && (e.W <= 0 || e.H <= 0))
        e.W = in->src->width, e.H = in->src->height;
    if (e.W <= 0 || e.H <= 0 || e.W > 16384 || e.H > 16384) return err_out(err, err_cap, N_("Tamanho inválido."));
    if (in->maps)
        for (int m = 0; m < MESHMAP_COUNT; m++)
            if (in->maps->map[m].data && in->maps->map[m].width > 0) e.map[m] = &in->maps->map[m];
    int ch = d->out_channels;
    if (d->kind == TEXGEN_FILTER) {
        if (!in->src || !in->src->data) return err_out(err, err_cap, N_("O filtro precisa de uma imagem de entrada."));
        if (ch == 4) ch = in->src->channels; // color filters keep the source's channels
    }
    if (!out->data || out->width != e.W || out->height != e.H || out->channels != ch) {
        if (out == in->src) return err_out(err, err_cap, N_("A saída não pode ser a entrada com outro tamanho."));
        if (!teximage_alloc(out, e.W, e.H, ch)) return err_out(err, err_cap, N_("Memória insuficiente."));
    }
    e.out = out;
    if (d->kind == TEXGEN_FILTER) {
        e.impl = impl - TG_FILTER_BASE;
        return tg_filter_eval(&e, err, err_cap);
    }
    if (impl == TG_UV_BORDER) {
        if (!uv_border(&e)) return err_out(err, err_cap, N_("Memória insuficiente."));
        return true;
    }
    tg_parallel_for(e.H, row_job, &e);
    return true;
}

float texgen_sample(const TexGenDef* d, const float* params, const TexGenInput* in, float u, float v) {
    if (!d || !in || d->kind == TEXGEN_FILTER || d->id == NULL) return 0.0f;
    int impl = impl_of(d);
    if (impl < 0 || impl == TG_UV_BORDER) return 0.0f;
    TgEval e;
    memset(&e, 0, sizeof e);
    float defaults[4 * 32];
    if (!params) {
        memset(defaults, 0, sizeof defaults);
        texgen_params_default(d, defaults);
        params = defaults;
    }
    e.d = d, e.impl = impl, e.in = in, e.p = params;
    e.seed = (uint32_t)tg_hash1(in->seed * 0x9e3779b9u + 0x632be5abu);
    e.W = e.H = 0; // never the maps' size: they are sampled
    if (in->maps)
        for (int m = 0; m < MESHMAP_COUNT; m++)
            if (in->maps->map[m].data && in->maps->map[m].width > 0) e.map[m] = &in->maps->map[m];
    float mu = u - tg_floor(u), mv = v - tg_floor(v);
    if (d->kind == TEXGEN_GENERATOR) return gen_pixel(&e, pix_maps(&e, 0, mu, mv), 0);
    if (in->triplanar) return proc_pixel(&e, 0, mu, mv);
    return proc_post(&e, proc_at(&e, u, v, !impl_is_gradient(impl)));
}
