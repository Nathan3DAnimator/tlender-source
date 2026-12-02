// Physical sky (sky.h): the atmosphere of Blender's Sky Texture (Nishita's single scattering, the same constants and
// integration as Blender's intern/sky so the result matches Cycles), Hillaire's multiple scattering on top of it
// (2020, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique": the second order and the
// infinite-bounce transfer of an isotropic phase in a 2D table), the moon as a second light of the atmosphere, the
// night glow, and the bakes the kernel reads (kernel/kernel_sky.h).
#include "sky.h"

#ifndef v3_zero
#define v3_zero() v3(0.0f, 0.0f, 0.0f)
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "kernel/kernel_sky_types.h"
#include "light.h"
#include "nodes.h"
#include "platform.h"
#include "rain.h"
#include "render.h"
#include "scene.h"
#include "shgroup.h"
#include "world.h"

#define SKY_PI 3.14159265358979323846f

// --- Blender's atmosphere (intern/sky: sky_nishita.cpp, the tables of Blender 5.1) ---------------------------------
#define NUM_WL 21 // 380..780 nm every 20 nm
#define STEP_LAMBDA 20.0f
#define EARTH_R 6360e3f
#define ATMOS_R 6420e3f
#define RAYLEIGH_SCALE 8e3f
#define MIE_SCALE 1.2e3f
#define MIE_COEFF 2e-5f
#define MIE_G 0.76f
#define SS_STEPS 32
#define ATM_W 512 // Blender's sky texture: 512 x 128 over the upper hemisphere
#define ATM_H 128

static const float IRRADIANCE[NUM_WL] = { 1.45756829f, 1.56596303f, 1.65148449f, 1.71496248f, 1.75797987f, 1.78256404f,
                                          1.79095113f, 1.78541553f, 1.76815557f, 1.74122071f, 1.70647132f, 1.66556084f,
                                          1.61993432f, 1.57083595f, 1.51932335f, 1.46628499f, 1.41245854f, 1.35844958f,
                                          1.30474913f, 1.25174963f, 1.19975996f };
static const float RAYLEIGH[NUM_WL] = { 5.42482012e-05f, 4.41854972e-05f, 3.63515173e-05f, 3.01792898e-05f,
                                        2.52632017e-05f, 2.13085932e-05f, 1.80983807e-05f, 1.54705722e-05f,
                                        1.33028498e-05f, 1.15018474e-05f, 9.99557415e-06f, 8.72799956e-06f,
                                        7.65513687e-06f, 6.74217199e-06f, 5.96134123e-06f, 5.29034605e-06f,
                                        4.71115709e-06f, 4.20910465e-06f, 3.77218385e-06f, 3.39051257e-06f,
                                        3.05591539e-06f };
static const float OZONE[NUM_WL] = { 3.25126859e-09f, 5.85395377e-09f, 1.97719121e-08f, 7.30956842e-08f, 2.00845619e-07f,
                                     4.03839579e-07f, 6.35513345e-07f, 9.67070378e-07f, 1.54797397e-06f, 2.09038649e-06f,
                                     2.46128047e-06f, 2.73551291e-06f, 2.15125874e-06f, 1.59051842e-06f, 1.12356201e-06f,
                                     7.35275535e-07f, 4.64501312e-07f, 3.30960802e-07f, 2.25126129e-07f, 1.48791287e-07f,
                                     1.68286235e-07f };
// CIE 1931 2-degree color matching functions every 20 nm
static const float CMF[NUM_WL][3] = {
    { 0.001368f, 0.000039f, 0.006450f }, { 0.014310f, 0.000396f, 0.067850f }, { 0.134380f, 0.004000f, 0.645600f },
    { 0.348280f, 0.023000f, 1.747060f }, { 0.290800f, 0.060000f, 1.669200f }, { 0.095640f, 0.139020f, 0.812950f },
    { 0.004900f, 0.323000f, 0.272000f }, { 0.063270f, 0.710000f, 0.078250f }, { 0.290400f, 0.954000f, 0.020300f },
    { 0.594500f, 0.995000f, 0.003900f }, { 0.916300f, 0.870000f, 0.001650f }, { 1.062200f, 0.631000f, 0.000800f },
    { 0.854450f, 0.381000f, 0.000190f }, { 0.447900f, 0.175000f, 0.000020f }, { 0.164900f, 0.061000f, 0.000000f },
    { 0.046770f, 0.017000f, 0.000000f }, { 0.011359f, 0.004102f, 0.000000f }, { 0.002899f, 0.001047f, 0.000000f },
    { 0.000690f, 0.000249f, 0.000000f }, { 0.000166f, 0.000060f, 0.000000f }, { 0.000042f, 0.000015f, 0.000000f },
};
// Gauss-Laguerre quadrature of the optical depth towards the light
static const float QNODES[8] = { 0.006811185292f, 0.03614807107f, 0.09004346519f, 0.1706680068f,
                                 0.2818362161f,   0.4303406404f,  0.6296271457f,  0.9145252695f };
static const float QWEIGHTS[8] = { 0.01750893642f, 0.04135477391f, 0.06678839063f, 0.09507698807f,
                                   0.1283416365f,  0.1707430204f,  0.2327233347f,  0.3562490486f };

typedef struct D3 { double x, y, z; } D3;

static float density_rayleigh(float h) { return expf(-h / RAYLEIGH_SCALE); }
static float density_mie(float h) { return expf(-h / MIE_SCALE); }
static float density_ozone(float h) {
    if (h >= 10000.0f && h < 25000.0f) return 1.0f / 15000.0f * h - 2.0f / 3.0f;
    if (h >= 25000.0f && h < 40000.0f) return -(1.0f / 15000.0f * h - 8.0f / 3.0f);
    return 0.0f;
}
static float phase_rayleigh(float mu) { return 3.0f / (16.0f * SKY_PI) * (1.0f + mu * mu); }
static float phase_mie(float mu) {
    const float g2 = MIE_G * MIE_G;
    return (3.0f * (1.0f - g2) * (1.0f + mu * mu)) / (8.0f * SKY_PI * (2.0f + g2) * powf(1.0f + g2 - 2.0f * MIE_G * mu, 1.5f));
}

static vec3 geo_dir(float lat, float lon) { return v3(cosf(lat) * cosf(lon), cosf(lat) * sinf(lon), sinf(lat)); }

static float atmosphere_intersection(vec3 pos, vec3 dir) {
    float b = -2.0f * v3_dot(dir, v3_scale(pos, -1.0f));
    float c = v3_dot(pos, pos) - ATMOS_R * ATMOS_R;
    float disc = b * b - 4.0f * c;
    return (-b + sqrtf(fmaxf(disc, 0.0f))) / 2.0f;
}
static bool surface_intersection(vec3 pos, vec3 dir) {
    if (dir.z >= 0.0f) return false;
    float b = -2.0f * v3_dot(dir, v3_scale(pos, -1.0f));
    float c = v3_dot(pos, pos) - EARTH_R * EARTH_R;
    return b * b - 4.0f * c >= 0.0f;
}
// Distance to the ground along dir (inf when it misses).
static float ground_distance(vec3 pos, vec3 dir) {
    float b = v3_dot(pos, dir), c = v3_dot(pos, pos) - EARTH_R * EARTH_R;
    float disc = b * b - c;
    if (disc < 0.0f || b > 0.0f) return INFINITY;
    float t = -b - sqrtf(disc);
    return t > 0.0f ? t : INFINITY;
}

// Optical depth (rayleigh, mie, ozone densities integrated) from pos along dir to the top of the atmosphere.
static vec3 ray_optical_depth(vec3 pos, vec3 dir) {
    float len = atmosphere_intersection(pos, dir);
    vec3 od = v3_zero();
    for (int i = 0; i < 8; i++) {
        vec3 P = v3_add(pos, v3_scale(dir, QNODES[i] * len));
        float h = v3_len(P) - EARTH_R;
        od = v3_add(od, v3_scale(v3(density_rayleigh(h), density_mie(h), density_ozone(h)), QWEIGHTS[i]));
    }
    return v3_scale(od, len);
}

static vec3 spec_to_xyz(const float* s) {
    double x = 0, y = 0, z = 0;
    for (int i = 0; i < NUM_WL; i++) {
        x += CMF[i][0] * s[i];
        y += CMF[i][1] * s[i];
        z += CMF[i][2] * s[i];
    }
    return v3((float)x * STEP_LAMBDA, (float)y * STEP_LAMBDA, (float)z * STEP_LAMBDA);
}

// XYZ to linear Rec.709: Cycles applies the XYZ -> Rec.709 matrix straight to the sky model's XYZ (no white point
// adaptation; measured against Blender 5.1: a Bradford adaptation from the E white made the sky 13% less red).
static float g_xyz2rgb[9];
static void xyz_matrix_init(void) {
    static const float M709[9] = { 3.2404542f, -1.5371385f, -0.4985314f, -0.9692660f, 1.8760108f, 0.0415560f,
                                   0.0556434f, -0.2040259f, 1.0572252f };
    memcpy(g_xyz2rgb, M709, sizeof M709);
}
static vec3 xyz_to_rgb(vec3 x) {
    const float* m = g_xyz2rgb;
    return v3(fmaxf(m[0] * x.x + m[1] * x.y + m[2] * x.z, 0.0f), fmaxf(m[3] * x.x + m[4] * x.y + m[5] * x.z, 0.0f),
              fmaxf(m[6] * x.x + m[7] * x.y + m[8] * x.z, 0.0f));
}
static vec3 spec_to_rgb(const float* s) { return xyz_to_rgb(spec_to_xyz(s)); }

static float cam_altitude(const SkyParams* p) { return fminf(fmaxf(p->altitude, 1.0f), 59999.0f); }

// --- Hillaire's multiple scattering table: Psi_ms(height, cos sun zenith) per wavelength, per unit irradiance -------
#define MS_N 32  // heights and sun angles
#define MS_DIRS 64
#define MS_STEPS 20
typedef struct MsLut {
    float air, aerosol, ozone, albedo;
    float v[MS_N][MS_N][NUM_WL];
    bool ready;
} MsLut;
static MsLut g_ms;
static volatile int32_t g_ms_lock;

typedef struct MsJob {
    MsLut* lut;
} MsJob;

static void ms_cell(void* arg, int index) {
    MsLut* L = ((MsJob*)arg)->lut;
    int hi = index / MS_N, mi = index % MS_N;
    float h = ((float)hi + 0.5f) / MS_N;
    h = h * h * (ATMOS_R - EARTH_R) * 0.999f + 10.0f;
    float mu_s = -1.0f + 2.0f * ((float)mi + 0.5f) / MS_N;
    vec3 x = v3(0.0f, 0.0f, EARTH_R + h);
    vec3 sun = v3(sqrtf(fmaxf(1.0f - mu_s * mu_s, 0.0f)), 0.0f, mu_s);
    double L2[NUM_WL] = { 0 }, F[NUM_WL] = { 0 };
    for (int k = 0; k < MS_DIRS; k++) { // uniform directions on the sphere (a spherical Fibonacci set)
        float z = 1.0f - 2.0f * ((float)k + 0.5f) / MS_DIRS, r = sqrtf(fmaxf(1.0f - z * z, 0.0f));
        float phi = (float)k * 2.39996323f;
        vec3 d = v3(r * cosf(phi), r * sinf(phi), z);
        float tg = ground_distance(x, d), ta = atmosphere_intersection(x, d);
        float tmax = fminf(tg, ta);
        float dt = tmax / MS_STEPS;
        vec3 od = v3_zero();
        for (int s = 0; s < MS_STEPS; s++) {
            vec3 P = v3_add(x, v3_scale(d, ((float)s + 0.5f) * dt));
            float ph = v3_len(P) - EARTH_R;
            vec3 dens = v3(density_rayleigh(ph) * L->air, density_mie(ph) * L->aerosol, density_ozone(ph) * L->ozone);
            vec3 od_mid = v3_add(od, v3_scale(dens, 0.5f * dt));
            od = v3_add(od, v3_scale(dens, dt));
            vec3 up = v3_scale(P, 1.0f / v3_len(P));
            bool shadow = surface_intersection(P, sun) && v3_dot(up, sun) < 0.0f;
            vec3 lod = shadow ? v3_zero() : ray_optical_depth(P, sun);
            lod = v3_mul(lod, v3(L->air, L->aerosol, L->ozone));
            for (int w = 0; w < NUM_WL; w++) {
                float ss = dens.x * RAYLEIGH[w] + dens.y * MIE_COEFF;
                float tv = expf(-(od_mid.x * RAYLEIGH[w] + od_mid.y * 1.11f * MIE_COEFF + od_mid.z * OZONE[w]));
                float ts = shadow ? 0.0f : expf(-(lod.x * RAYLEIGH[w] + lod.y * 1.11f * MIE_COEFF + lod.z * OZONE[w]));
                L2[w] += tv * ss * ts * (1.0f / (4.0f * SKY_PI)) * dt;
                F[w] += tv * ss * dt;
            }
        }
        if (tg < ta && L->albedo > 0.0f) { // the ground's diffuse bounce of the sun
            vec3 G = v3_add(x, v3_scale(d, tg));
            vec3 n = v3_scale(G, 1.0f / v3_len(G));
            float cs = v3_dot(n, sun);
            if (cs > 0.0f) {
                vec3 lod = v3_mul(ray_optical_depth(G, sun), v3(L->air, L->aerosol, L->ozone));
                for (int w = 0; w < NUM_WL; w++) {
                    float tv = expf(-(od.x * RAYLEIGH[w] + od.y * 1.11f * MIE_COEFF + od.z * OZONE[w]));
                    float ts = expf(-(lod.x * RAYLEIGH[w] + lod.y * 1.11f * MIE_COEFF + lod.z * OZONE[w]));
                    L2[w] += tv * ts * cs * L->albedo / SKY_PI;
                }
            }
        }
    }
    for (int w = 0; w < NUM_WL; w++) {
        // Hillaire's eq. 8-9: f_ms (the transfer of an isotropic phase) is the mean over the sphere of the scattering
        // integrated along each ray; the infinite bounces sum to L2 / (1 - f_ms)
        double l2 = L2[w] / MS_DIRS, f = F[w] / MS_DIRS;
        L->v[hi][mi][w] = (float)(l2 / (1.0 - fmin(f, 0.99)));
    }
}

static const MsLut* ms_lut(float air, float aerosol, float ozone, float albedo) {
    while (!tl_atomic_cas(&g_ms_lock, 0, 1)) tl_yield();
    if (!g_ms.ready || g_ms.air != air || g_ms.aerosol != aerosol || g_ms.ozone != ozone || g_ms.albedo != albedo) {
        g_ms.air = air, g_ms.aerosol = aerosol, g_ms.ozone = ozone, g_ms.albedo = albedo;
        MsJob j = { &g_ms };
        tl_parallel_for(MS_N * MS_N, ms_cell, &j);
        g_ms.ready = true;
    }
    tl_atomic_store(&g_ms_lock, 0);
    return &g_ms;
}

static void ms_fetch(const MsLut* L, float h, float mu_s, float* out) {
    float hu = sqrtf(fmaxf((h - 10.0f) / ((ATMOS_R - EARTH_R) * 0.999f), 0.0f)) * MS_N - 0.5f;
    float mu = (mu_s + 1.0f) * 0.5f * MS_N - 0.5f;
    hu = fminf(fmaxf(hu, 0.0f), MS_N - 1.001f);
    mu = fminf(fmaxf(mu, 0.0f), MS_N - 1.001f);
    int h0 = (int)hu, m0 = (int)mu;
    float th = hu - h0, tm = mu - m0;
    for (int w = 0; w < NUM_WL; w++) {
        float a = L->v[h0][m0][w] * (1 - tm) + L->v[h0][m0 + 1][w] * tm;
        float b = L->v[h0 + 1][m0][w] * (1 - tm) + L->v[h0 + 1][m0 + 1][w] * tm;
        out[w] = a * (1 - th) + b * th;
    }
}

// Blender's single_scattering (and Hillaire's multiple scattering on top when ms is set): the spectrum seen along dir.
static void scattering(vec3 dir, vec3 sun, vec3 cam, float air, float aerosol, float ozone, const MsLut* ms, float* spec) {
    float len = atmosphere_intersection(cam, dir);
    float mu = v3_dot(dir, sun);
    float pr = phase_rayleigh(mu), pm = phase_mie(mu);
    for (int w = 0; w < NUM_WL; w++) spec[w] = 0.0f;
    float seg = len / SS_STEPS;
    vec3 P = v3_add(cam, v3_scale(dir, 0.5f * seg));
    vec3 od = v3_zero();
    float msv[NUM_WL];
    for (int i = 0; i < SS_STEPS; i++) {
        float h = v3_len(P) - EARTH_R;
        vec3 dens = v3(density_rayleigh(h) * air, density_mie(h) * aerosol, density_ozone(h) * ozone);
        od = v3_add(od, v3_scale(dens, seg));
        if (ms) {
            vec3 up = v3_scale(P, 1.0f / v3_len(P));
            ms_fetch(ms, h, v3_dot(up, sun), msv);
            for (int w = 0; w < NUM_WL; w++) {
                float ext = od.x * RAYLEIGH[w] + od.y * 1.11f * MIE_COEFF + od.z * OZONE[w];
                spec[w] += expf(-ext) * (dens.x * RAYLEIGH[w] + dens.y * MIE_COEFF) * msv[w] * IRRADIANCE[w] * seg;
            }
        }
        if (!surface_intersection(P, sun)) {
            vec3 lod = v3_mul(ray_optical_depth(P, sun), v3(air, aerosol, ozone));
            vec3 tot = v3_add(od, lod);
            for (int w = 0; w < NUM_WL; w++) {
                float att = expf(-(tot.x * RAYLEIGH[w] + tot.y * 1.11f * MIE_COEFF + tot.z * OZONE[w]));
                float scat = pr * dens.x * RAYLEIGH[w] + pm * dens.y * MIE_COEFF;
                spec[w] += att * scat * IRRADIANCE[w] * seg;
            }
        }
        P = v3_add(P, v3_scale(dir, seg));
    }
}

// Blender's sun_radiation: the disc's radiance seen along cam_dir (no ozone, as Blender).
static vec3 sun_radiation(vec3 cam_dir, float altitude, float air, float aerosol, float solid_angle) {
    vec3 cam = v3(0.0f, 0.0f, EARTH_R + altitude);
    vec3 od = ray_optical_depth(cam, cam_dir);
    float spec[NUM_WL];
    for (int i = 0; i < NUM_WL; i++) {
        float t = RAYLEIGH[i] * od.x * air + 1.11f * MIE_COEFF * od.y * aerosol;
        spec[i] = IRRADIANCE[i] / solid_angle * expf(-t);
    }
    return spec_to_rgb(spec);
}

// The transmittance of the atmosphere from a height towards an elevation, as RGB (the irradiance it lets through over
// the irradiance above the atmosphere).
static vec3 transmittance_rgb(float height, float elevation, const SkyParams* p) {
    vec3 cam = v3(0.0f, 0.0f, EARTH_R + height);
    vec3 dir = geo_dir(elevation, 0.0f);
    float spec[NUM_WL], ref[NUM_WL];
    bool blocked = surface_intersection(cam, dir);
    vec3 od = blocked ? v3_zero() : v3_mul(ray_optical_depth(cam, dir), v3(p->air, p->aerosol, p->ozone));
    for (int i = 0; i < NUM_WL; i++) {
        spec[i] = blocked ? 0.0f : IRRADIANCE[i] * expf(-(od.x * RAYLEIGH[i] + od.y * 1.11f * MIE_COEFF + od.z * OZONE[i]));
        ref[i] = IRRADIANCE[i];
    }
    vec3 a = spec_to_rgb(spec), b = spec_to_rgb(ref);
    return v3(b.x > 0 ? a.x / b.x : 0, b.y > 0 ? a.y / b.y : 0, b.z > 0 ? a.z / b.z : 0);
}

// The sun's irradiance (in the sky's units) after the atmosphere, from a height.
static vec3 irradiance_at(float height, vec3 light_dir, const SkyParams* p) {
    vec3 cam = v3(0.0f, 0.0f, EARTH_R + height);
    float spec[NUM_WL];
    if (surface_intersection(cam, light_dir)) return v3_zero();
    vec3 od = v3_mul(ray_optical_depth(cam, light_dir), v3(p->air, p->aerosol, p->ozone));
    for (int i = 0; i < NUM_WL; i++) spec[i] = IRRADIANCE[i] * expf(-(od.x * RAYLEIGH[i] + od.y * 1.11f * MIE_COEFF + od.z * OZONE[i]));
    return spec_to_rgb(spec);
}

// --- Parameters ---------------------------------------------------------------------------------------------------
static void identity9(float* m) {
    memset(m, 0, sizeof(float) * 9);
    m[0] = m[4] = m[8] = 1.0f;
}

void sky_params_default(SkyParams* p) {
    memset(p, 0, sizeof *p);
    p->model = SKY_MODEL_MULTIPLE;
    p->sun_elevation = 15.0f * SKY_PI / 180.0f;
    p->sun_rotation = 0.0f;
    p->sun_disc = true;
    p->sun_size = 0.009512044f;
    p->sun_intensity = 1.0f;
    p->altitude = 100.0f;
    p->air = p->aerosol = p->ozone = 1.0f;
    p->ground_albedo = 0.3f;
    p->moon_size = 0.0175f;
    p->moon_intensity = 1.0f;
    p->star_density = 0.5f;
    p->night = 1.0f;
    identity9(p->star_rotation);
    p->cloud_coverage = 0.45f;
    p->cloud_density = 1.0f;
    p->cloud_bottom = 1500.0f;
    p->cloud_thickness = 2500.0f;
    p->cloud_scale = 1.0f;
    p->cloud_detail = 0.6f;
    p->cloud_wind_speed = 10.0f;
    p->cloud_albedo = 0.9f;
    p->cloud_quality = SKY_CLOUDS_MEDIUM;
}

vec3 sky_dir_from_angles(float elevation, float rotation) { return geo_dir(elevation, 0.5f * SKY_PI - rotation); }

void sky_angles_from_dir(vec3 d, float* elevation, float* rotation) {
    float l = v3_len(d);
    if (!(l > 0.0f)) d = v3(0, 0, 1), l = 1.0f;
    d = v3_scale(d, 1.0f / l);
    *elevation = asinf(fminf(fmaxf(d.z, -1.0f), 1.0f));
    *rotation = 0.5f * SKY_PI - atan2f(d.y, d.x);
}

// Solar position (NOAA's simple formulas): declination from the day, hour angle from the solar time.
void sky_sun_position(float hours, float day, float latitude, float north_offset, float* elevation, float* rotation) {
    float decl = -23.44f * SKY_PI / 180.0f * cosf(2.0f * SKY_PI / 365.0f * (day + 10.0f));
    float H = (hours - 12.0f) * (SKY_PI / 12.0f);
    float se = sinf(latitude) * sinf(decl) + cosf(latitude) * cosf(decl) * cosf(H);
    float el = asinf(fminf(fmaxf(se, -1.0f), 1.0f));
    // azimuth from the north, clockwise (east = 90 degrees)
    float az = atan2f(-sinf(H) * cosf(decl), cosf(latitude) * sinf(decl) - sinf(latitude) * cosf(decl) * cosf(H));
    // north along +Y: direction (sin az, cos az), as Blender's rotation r puts the sun at (sin r, cos r)
    *elevation = el;
    *rotation = az - north_offset;
}

void sky_star_rotation(float hours, float latitude, float north_offset, float m[9]) {
    // world -> sky: undo the north offset, tilt the pole (+Y towards the zenith by the latitude), turn with the hours
    float a = -north_offset, t = 0.5f * SKY_PI - latitude, h = hours * (SKY_PI / 12.0f);
    float Rz[9] = { cosf(a), -sinf(a), 0, sinf(a), cosf(a), 0, 0, 0, 1 };
    float Rx[9] = { 1, 0, 0, 0, cosf(t), -sinf(t), 0, sinf(t), cosf(t) };
    float Rh[9] = { cosf(h), -sinf(h), 0, sinf(h), cosf(h), 0, 0, 0, 1 };
    float A[9], B[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) A[r * 3 + c] = Rx[r * 3] * Rz[c] + Rx[r * 3 + 1] * Rz[3 + c] + Rx[r * 3 + 2] * Rz[6 + c];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) B[r * 3 + c] = Rh[r * 3] * A[c] + Rh[r * 3 + 1] * A[3 + c] + Rh[r * 3 + 2] * A[6 + c];
    memcpy(m, B, sizeof B);
}

int sky_menu_from_dna(int dna) {
    switch (dna) {
    case SKY_DNA_SINGLE: return 0;
    case SKY_DNA_MULTIPLE: return 1;
    case SKY_DNA_PREETHAM: return 2;
    case SKY_DNA_HOSEK: return 3;
    default: return 1;
    }
}
int sky_dna_from_menu(int menu) {
    static const int dna[4] = { SKY_DNA_SINGLE, SKY_DNA_MULTIPLE, SKY_DNA_PREETHAM, SKY_DNA_HOSEK };
    return menu >= 0 && menu < 4 ? dna[menu] : SKY_DNA_MULTIPLE;
}

// --- The sky context ----------------------------------------------------------------------------------------------
static __declspec(thread) const Scene* g_ctx;

void sky_context_set(const Scene* s) { g_ctx = s; }
void sky_context_clear(void) { g_ctx = NULL; }

static int g_time_mode = SKY_TIME_EXACT; // the process' (the app sets it; renders and tests: exact)

void sky_set_time_mode(int mode) { g_time_mode = mode; }
int sky_time_mode(void) { return g_time_mode; }

static float ctx_time(void) {
    if (!g_ctx) return 0.0f;
    float fps = g_ctx->fps > 0.0f ? g_ctx->fps : 24.0f;
    return (float)(g_ctx->frame_current - 1) / fps;
}

static int find_object(const Scene* s, const char* name) {
    if (!s || !name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// The direction a light object shines from (its -Z axis reversed: towards the light).
static bool object_light_dir(const Scene* s, int o, vec3* d) {
    if (o < 0) return false;
    mat4 m = object_matrix(&s->objects[o]);
    vec3 z = v3(m.m[8], m.m[9], m.m[10]);
    float l = v3_len(z);
    if (!(l > 0.0f)) return false;
    *d = v3_scale(z, 1.0f / l);
    return true;
}

static float nin(const Node* n, int i) { return n->in[i][0]; }

bool sky_params_from_node(const Node* n, SkyParams* p) {
    sky_params_default(p);
    if (n->type == NODE_TEX_SKY) {
        int menu = n->prop[0];
        p->model = menu == 0 ? SKY_MODEL_SINGLE : SKY_MODEL_MULTIPLE;
        p->sun_disc = nin(n, TSKY_SUN_DISC) != 0.0f;
        p->sun_size = nin(n, TSKY_SUN_SIZE);
        p->sun_intensity = nin(n, TSKY_SUN_INTENSITY);
        p->sun_elevation = nin(n, TSKY_SUN_ELEVATION);
        p->sun_rotation = nin(n, TSKY_SUN_ROTATION);
        p->altitude = nin(n, TSKY_ALTITUDE);
        p->air = nin(n, TSKY_AIR);
        p->aerosol = nin(n, TSKY_AEROSOL);
        p->ozone = nin(n, TSKY_OZONE);
        p->ground_albedo = nin(n, TSKY_GROUND_ALBEDO);
        if (menu >= 2) p->aerosol *= fmaxf(nin(n, TSKY_TURBIDITY), 1.0f) / 2.2f; // Preetham / Hosek: turbidity as haze
        return true;
    }
    if (n->type != NODE_SKY) return false;
    float t = ctx_time();
    p->model = n->prop[0] == SKY_MODEL_SINGLE ? SKY_MODEL_SINGLE : SKY_MODEL_MULTIPLE;
    p->sun_disc = nin(n, SKYIN_SUN_DISC) != 0.0f;
    p->sun_size = nin(n, SKYIN_SUN_SIZE);
    p->sun_intensity = nin(n, SKYIN_SUN_INTENSITY);
    p->altitude = nin(n, SKYIN_ALTITUDE);
    p->air = nin(n, SKYIN_AIR);
    p->aerosol = nin(n, SKYIN_AEROSOL);
    p->ozone = nin(n, SKYIN_OZONE);
    float lat = nin(n, SKYIN_LATITUDE), north = nin(n, SKYIN_NORTH);
    float hours = nin(n, SKYIN_HOURS) + t * nin(n, SKYIN_TIME_SPEED);
    hours = fmodf(hours, 24.0f);
    if (hours < 0.0f) hours += 24.0f;
    float phase = nin(n, SKYIN_MOON_PHASE);
    int mode = n->prop[1];
    if (mode == SKY_SUN_TIME) {
        sky_sun_position(hours, nin(n, SKYIN_DAY), lat, north, &p->sun_elevation, &p->sun_rotation);
        sky_sun_position(fmodf(hours - phase * 24.0f + 48.0f, 24.0f), nin(n, SKYIN_DAY), lat, north, &p->moon_elevation,
                         &p->moon_rotation);
        sky_star_rotation(hours, lat, north, p->star_rotation);
    } else {
        p->sun_elevation = nin(n, SKYIN_SUN_ELEVATION);
        p->sun_rotation = nin(n, SKYIN_SUN_ROTATION);
        vec3 sd;
        if (mode == SKY_SUN_OBJECT && object_light_dir(g_ctx, find_object(g_ctx, n->image), &sd)) {
            sky_angles_from_dir(sd, &p->sun_elevation, &p->sun_rotation);
            p->sun_disc_camera_only = true;
        }
        // the moon: phase * 360 degrees around the sun's path, mirrored (opposite at full moon)
        float a = phase * 2.0f * SKY_PI;
        vec3 s = sky_dir_from_angles(p->sun_elevation, p->sun_rotation);
        vec3 axis = v3_norm(v3_cross(v3(0, 0, 1), s));
        if (v3_len(axis) < 0.5f) axis = v3(1, 0, 0);
        // rotate s around axis by a (Rodrigues)
        vec3 m = v3_add(v3_add(v3_scale(s, cosf(a)), v3_scale(v3_cross(axis, s), sinf(a))), v3_scale(axis, v3_dot(axis, s) * (1 - cosf(a))));
        sky_angles_from_dir(m, &p->moon_elevation, &p->moon_rotation);
        float ang = p->sun_rotation; // the stars turn with the sun
        float m9[9] = { cosf(ang), -sinf(ang), 0, sinf(ang), cosf(ang), 0, 0, 0, 1 };
        memcpy(p->star_rotation, m9, sizeof m9);
    }
    p->moon = nin(n, SKYIN_MOON) != 0.0f;
    p->moon_size = nin(n, SKYIN_MOON_SIZE);
    p->moon_intensity = nin(n, SKYIN_MOON_INTENSITY);
    p->stars = nin(n, SKYIN_STARS);
    p->star_density = nin(n, SKYIN_STAR_DENSITY);
    p->night = nin(n, SKYIN_NIGHT);
    p->clouds = nin(n, SKYIN_CLOUDS) != 0.0f;
    p->cloud_coverage = nin(n, SKYIN_COVERAGE);
    p->cloud_density = nin(n, SKYIN_CLOUD_DENSITY);
    p->cloud_bottom = nin(n, SKYIN_CLOUD_ALTITUDE);
    p->cloud_thickness = fmaxf(nin(n, SKYIN_CLOUD_THICKNESS), 10.0f);
    p->cloud_scale = fmaxf(nin(n, SKYIN_CLOUD_SCALE), 0.01f);
    p->cloud_detail = nin(n, SKYIN_CLOUD_DETAIL);
    p->cloud_wind_dir = nin(n, SKYIN_WIND_DIR);
    p->cloud_wind_speed = nin(n, SKYIN_WIND_SPEED);
    p->cloud_albedo = nin(n, SKYIN_CLOUD_ALBEDO);
    // the clouds' time: exact for the final renders; the viewport bakes them at a time bucket and the kernel moves them
    // with the wind from there (sky_time_mode)
    p->cloud_time = t;
    if (g_time_mode != SKY_TIME_EXACT && p->clouds && p->cloud_wind_speed > 0.0f) {
        p->cloud_time = floorf(t / SKY_TIME_BUCKET) * SKY_TIME_BUCKET; // playing from the start: none for 20 s
        p->cloud_warp = g_time_mode == SKY_TIME_VIEW;
    }
    p->cloud_quality = n->prop[2];
    // the World's weather (storm.h): the cells where they are at the clouds' time, the strikes whose flashes overlap the
    // frame (exact) or the viewport's time bucket (its program then holds the bucket's strikes and the kernel times
    // them: playing the timeline compiles nothing)
    if (g_ctx) {
        const StormSettings* st = &g_ctx->world.storm;
        p->wind_shear = st->shear;
        p->wind_veer = st->veer;
        double w0 = t, w1 = t;
        if (g_time_mode == SKY_TIME_VIEW) {
            w0 = floor(t / SKY_TIME_BUCKET) * SKY_TIME_BUCKET;
            w1 = w0 + SKY_TIME_BUCKET + 0.5;
        }
        storm_resolve(g_ctx, st, p->cloud_wind_dir, p->cloud_wind_speed, p->cloud_time, w0, w1, &p->storm);
        if (g_time_mode == SKY_TIME_STILL) p->storm.strike_count = 0;
        if (p->storm.cell_count > 0 && !p->clouds) { // storm cells without the layer
            p->clouds = true;
            p->cloud_coverage = 0.0f;
        }
    }
    return true;
}

// --- The moon and the night -----------------------------------------------------------------------------------------
#define MOON_IRRADIANCE 0.004f // the moon's light over the sun's at full moon (artistic: the real one is ~2.5e-6)

static float moon_lit_fraction(const SkyParams* p) {
    vec3 s = sky_dir_from_angles(p->sun_elevation, p->sun_rotation), m = sky_dir_from_angles(p->moon_elevation, p->moon_rotation);
    return 0.5f * (1.0f - v3_dot(s, m));
}
static float moon_scale(const SkyParams* p) {
    return p->moon ? MOON_IRRADIANCE * p->moon_intensity * p->night * moon_lit_fraction(p) : 0.0f;
}
// The airglow of the night sky (Tlender's: a faint blue-green, brighter towards the horizon)
static vec3 night_glow(const SkyParams* p, float elevation) {
    float k = p->night * 0.0006f * (1.0f + 2.0f * expf(-fmaxf(elevation, 0.0f) * 6.0f));
    return v3(0.55f * k, 0.75f * k, 1.0f * k);
}

// --- The atmosphere image (relative to its light: symmetric around it, Blender's layout) ---------------------------
typedef struct AtmJob {
    float* xyz; // ATM_W x ATM_H RGB
    float elevation, air, aerosol, ozone, altitude;
    const MsLut* ms;
} AtmJob;

static void atm_row(void* arg, int y) {
    AtmJob* j = arg;
    vec3 cam = v3(0.0f, 0.0f, EARTH_R + j->altitude);
    vec3 sun = geo_dir(j->elevation, 0.0f);
    float lat_step = 0.5f * SKY_PI / ATM_H, lon_step = 2.0f * SKY_PI / ATM_W;
    float yy = (float)y / ATM_H;
    float lat = (0.5f * SKY_PI + 0.5f * lat_step) * yy * yy;
    float spec[NUM_WL];
    for (int x = 0; x < ATM_W / 2; x++) {
        float lon = lon_step * x - SKY_PI;
        scattering(geo_dir(lat, lon), sun, cam, j->air, j->aerosol, j->ozone, j->ms, spec);
        vec3 c = spec_to_rgb(spec);
        float* a = j->xyz + ((size_t)y * ATM_W + x) * 3;
        float* b = j->xyz + ((size_t)y * ATM_W + (ATM_W - x - 1)) * 3;
        a[0] = b[0] = c.x, a[1] = b[1] = c.y, a[2] = b[2] = c.z;
    }
}

static void atm_bake(const SkyParams* p, float elevation, float* out) {
    AtmJob j = { out, elevation, p->air, p->aerosol, p->ozone, cam_altitude(p), NULL };
    if (p->model == SKY_MODEL_MULTIPLE) j.ms = ms_lut(p->air, p->aerosol, p->ozone, p->ground_albedo);
    tl_parallel_for(ATM_H, atm_row, &j);
}

// Blender's lookup (Cycles' sky_radiance_nishita), rel = azimuth of d minus the light's.
static vec3 atm_lookup(const float* img, float rel, float elevation) {
    float x = (-rel + SKY_PI) / (2.0f * SKY_PI); // Cycles: x = (phi + pi + rotation) / 2pi with phi from +Y clockwise
    x -= floorf(x);
    float y = sqrtf(fmaxf(elevation, 0.0f) / (0.5f * SKY_PI));
    float fx = x * ATM_W - 0.5f, fy = fminf(fmaxf(y * ATM_H - 0.5f, 0.0f), ATM_H - 1.0f);
    int x0 = (int)floorf(fx), y0 = (int)fy;
    float tx = fx - x0, ty = fy - y0;
    int y1 = y0 + 1 < ATM_H ? y0 + 1 : y0;
    int xa = ((x0 % ATM_W) + ATM_W) % ATM_W, xb = (xa + 1) % ATM_W;
    vec3 r = v3_zero();
    const int xs[2] = { xa, xb }, ys[2] = { y0, y1 };
    for (int k = 0; k < 4; k++) {
        const float* c = img + ((size_t)ys[k >> 1] * ATM_W + xs[k & 1]) * 3;
        float w = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? ty : 1 - ty);
        r = v3_add(r, v3_scale(v3(c[0], c[1], c[2]), w));
    }
    return r;
}

// --- Bakes ---------------------------------------------------------------------------------------------------------
static void sky_init_once(void) {
    static bool done;
    if (done) return;
    xyz_matrix_init();
    sky_install();
    done = true;
}

static float azimuth(vec3 d) { return atan2f(d.y, d.x); }

// kernel_world.h's equirectangular_to_direction (Blender's: u = 0.5 at +X, growing clockwise seen from above)
static vec3 equirectangular_to_direction(float u, float v) {
    float phi = SKY_PI * (1.0f - 2.0f * u), theta = SKY_PI * (v - 0.5f);
    return v3(cosf(theta) * cosf(phi), cosf(theta) * sinf(phi), sinf(theta));
}

static uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

typedef struct BakeJob {
    const SkyParams* p;
    SkyBake* b;
    const float* atm_sun;
    const float* atm_moon;
    float sun_az, moon_az, mscale;
    SkyLight light;
} BakeJob;

static float wrap_pi(float a) {
    a = fmodf(a + SKY_PI, 2.0f * SKY_PI);
    if (a < 0) a += 2.0f * SKY_PI;
    return a - SKY_PI;
}

static vec3 atm_at(const BakeJob* j, vec3 d) {
    float el = asinf(fminf(fmaxf(d.z, -1.0f), 1.0f)), az = azimuth(d);
    vec3 L = atm_lookup(j->atm_sun, wrap_pi(az - j->sun_az), el);
    if (j->atm_moon && j->mscale > 0.0f) L = v3_add(L, v3_scale(atm_lookup(j->atm_moon, wrap_pi(az - j->moon_az), el), j->mscale));
    return v3_add(L, night_glow(j->p, el));
}

static void bake_row(void* arg, int y) {
    BakeJob* j = arg;
    SkyBake* b = j->b;
    float v = ((float)y + 0.5f) / b->height;
    float el = 0.5f * SKY_PI * v * v;
    for (int x = 0; x < b->width; x++) {
        float u = ((float)x + 0.5f) / b->width;
        vec3 d = equirectangular_to_direction(u, 0.5f);
        d = v3(d.x * cosf(el), d.y * cosf(el), sinf(el));
        vec3 L = atm_at(j, d);
        float* o = b->radiance + ((size_t)y * b->width + x) * 3;
        if (b->cloud_trans) {
            float T = 1.0f;
            float jit = (float)((hash_u32((uint32_t)x * 0x9e3779b9u ^ hash_u32((uint32_t)y)) & 0xffff) / 65536.0);
            vec3 S = sky_cloud_march(j->p, &j->light, d, jit, &T);
            L = v3_add(v3_scale(L, T), S);
            b->cloud_trans[(size_t)y * b->width + x] = T;
        }
        o[0] = L.x, o[1] = L.y, o[2] = L.z;
    }
}

static void cloud_size(int q, int* w, int* h) {
    static const int W[4] = { 768, 1024, 2048, 4096 };
    q = q < 0 ? 0 : q > 3 ? 3 : q;
    *w = W[q];
    *h = W[q] / 4;
}

bool sky_bake(const SkyParams* p, SkyBake* out) {
    sky_init_once();
    memset(out, 0, sizeof *out);
    double t0 = tl_time_seconds();
    float* atm = malloc(sizeof(float) * 3 * ATM_W * ATM_H);
    float* moon = NULL;
    if (!atm) return false;
    atm_bake(p, p->sun_elevation, atm);
    BakeJob j;
    memset(&j, 0, sizeof j);
    j.p = p;
    j.b = out;
    j.atm_sun = atm;
    j.sun_az = azimuth(sky_dir_from_angles(p->sun_elevation, p->sun_rotation));
    j.mscale = moon_scale(p);
    if (j.mscale > 0.0f && p->moon_elevation > -0.2f) {
        moon = malloc(sizeof(float) * 3 * ATM_W * ATM_H);
        if (moon) {
            atm_bake(p, p->moon_elevation, moon);
            j.atm_moon = moon;
            j.moon_az = azimuth(sky_dir_from_angles(p->moon_elevation, p->moon_rotation));
        }
    }
    if (p->clouds) cloud_size(p->cloud_quality, &out->width, &out->height);
    else out->width = 1024, out->height = 256;
    size_t n = (size_t)out->width * out->height;
    out->radiance = malloc(sizeof(float) * 3 * n);
    if (p->clouds) out->cloud_trans = malloc(sizeof(float) * n);
    if (!out->radiance || (p->clouds && !out->cloud_trans)) {
        free(atm), free(moon);
        sky_bake_free(out);
        return false;
    }
    if (p->clouds) { // the light of the clouds
        sky_clouds_init();
        SkyLight* l = &j.light;
        float mid = cam_altitude(p) + p->cloud_bottom + 0.5f * p->cloud_thickness;
        l->sun_dir = sky_dir_from_angles(p->sun_elevation, p->sun_rotation);
        l->moon_dir = sky_dir_from_angles(p->moon_elevation, p->moon_rotation);
        // the sun seen from the clouds' height (lights them after it set on the ground)
        vec3 sd_local = geo_dir(p->sun_elevation, 0.0f), md_local = geo_dir(p->moon_elevation, 0.0f);
        l->sun_rgb = irradiance_at(fminf(mid, 59000.0f), sd_local, p);
        l->moon_rgb = v3_scale(irradiance_at(fminf(mid, 59000.0f), md_local, p), j.mscale);
        vec3 top = v3_zero(), hz = v3_zero();
        int na = 0, nh = 0;
        for (int a = 0; a < 16; a++)
            for (int e = 0; e < 6; e++) {
                float el = (float)(e + 0.5f) / 6.0f * 0.5f * SKY_PI, az = (float)a / 16.0f * 2.0f * SKY_PI;
                vec3 d = v3(cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
                top = v3_add(top, v3_scale(atm_at(&j, d), sinf(el)));
                na++;
                (void)na;
            }
        top = v3_scale(top, 1.0f / (16.0f * 6.0f) * 1.6f);
        for (int a = 0; a < 32; a++) {
            float az = (float)a / 32.0f * 2.0f * SKY_PI, el = 0.03f;
            hz = v3_add(hz, atm_at(&j, v3(cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el))));
            nh++;
        }
        // below a covered sky the ground and the haze get only what comes through the clouds (sunlit, they lit an
        // overcast or stormy underside brighter than a clear sky)
        float deck = sky_cloud_deck_transmittance(p);
        l->haze_rgb = v3_scale(hz, (0.3f + 0.7f * deck) / nh);
        l->ambient_top = top;
        vec3 ground_e = v3_add(v3_scale(irradiance_at(cam_altitude(p), sd_local, p), fmaxf(sinf(p->sun_elevation), 0.0f)),
                               v3_scale(top, SKY_PI));
        ground_e = v3_scale(ground_e, deck);
        l->ambient_bottom = v3_scale(ground_e, p->ground_albedo / SKY_PI * 0.6f);
        l->haze_distance = 60000.0f / fmaxf(p->air + 2.0f * p->aerosol, 0.1f);
    }
    tl_parallel_for(out->height, bake_row, &j);
    free(atm);
    free(moon);
    out->seconds = tl_time_seconds() - t0;
    return true;
}

void sky_bake_free(SkyBake* b) {
    free(b->radiance);
    free(b->cloud_trans);
    b->radiance = b->cloud_trans = NULL;
}

vec3 sky_atmosphere_radiance(const SkyParams* p, vec3 d) {
    sky_init_once();
    float* atm = malloc(sizeof(float) * 3 * ATM_W * ATM_H);
    if (!atm) return v3_zero();
    atm_bake(p, p->sun_elevation, atm);
    float l = v3_len(d);
    d = v3_scale(d, 1.0f / l);
    float el = asinf(d.z), sun_az = azimuth(sky_dir_from_angles(p->sun_elevation, p->sun_rotation));
    vec3 r = atm_lookup(atm, wrap_pi(azimuth(d) - sun_az), el);
    free(atm);
    return r;
}

static float disc_solid_angle(float size) { return 2.0f * SKY_PI * (1.0f - cosf(0.5f * size)); }

vec3 sky_sun_radiance(const SkyParams* p) {
    sky_init_once();
    float sa = disc_solid_angle(fmaxf(p->sun_size, 1e-5f));
    vec3 c = sun_radiation(geo_dir(fmaxf(p->sun_elevation, 0.0f), 0.0f), cam_altitude(p), p->air, p->aerosol, sa);
    return v3_scale(c, p->sun_intensity);
}

vec3 sky_sun_transmittance(const SkyParams* p, float elevation) {
    sky_init_once();
    return transmittance_rgb(cam_altitude(p), elevation, p);
}

// --- The instruction's data and the image keys ------------------------------------------------------------------------
static uint64_t hash_bytes(uint64_t h, const void* d, size_t n) {
    const uint8_t* b = d;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// What the bake reads (not the discs and the stars, which the kernel draws).
static uint64_t bake_key(const SkyParams* p) {
    SkyParams q = *p;
    q.sun_disc = false, q.sun_size = 0, q.sun_intensity = 0, q.sun_disc_camera_only = false;
    q.cloud_warp = false; // the kernel's, not the bake's
    q.storm.strike_count = 0; // the lightning too
    memset(q.storm.strike, 0, sizeof q.storm.strike);
    memset(q.storm.l_rgb, 0, sizeof q.storm.l_rgb);
    q.storm.l_glow = q.storm.l_width = q.storm.l_radius = q.storm.l_branching = q.storm.l_duration = q.storm.l_frame_dt = 0.0f;
    q.storm.l_strokes = 0;
    if (!q.storm.cell_count) memset(&q.storm, 0, sizeof q.storm); // no cells: nothing of the storm is baked
    q.moon_size = 0, q.stars = 0, q.star_density = 0;
    memset(q.star_rotation, 0, sizeof q.star_rotation);
    if (!q.moon) q.moon_elevation = q.moon_rotation = q.moon_intensity = 0;
    if (!q.clouds) {
        q.cloud_coverage = q.cloud_density = q.cloud_bottom = q.cloud_thickness = q.cloud_scale = q.cloud_detail = 0;
        q.cloud_wind_dir = q.cloud_wind_speed = q.cloud_albedo = q.cloud_time = 0;
        q.cloud_quality = 0;
    } else if (q.cloud_wind_speed == 0.0f) {
        q.cloud_time = 0.0f; // no wind: the same clouds every frame
    }
    // quantize what jitters between frames for nothing (a sun object's matrix)
    q.sun_elevation = roundf(q.sun_elevation * 1e5f) / 1e5f;
    q.sun_rotation = roundf(q.sun_rotation * 1e5f) / 1e5f;
    return hash_bytes(1469598103934665603ull, &q, sizeof q);
}

#define SKY_REGISTRY 6
typedef struct SkyEntry {
    uint64_t key;
    SkyParams p;
    SkyBake bake;
    bool baked;
    uint64_t used;
} SkyEntry;
static SkyEntry g_reg[SKY_REGISTRY];
static uint64_t g_use_clock;
static SkyStats g_stats;

static void key_string(uint64_t k, char part, char* out, size_t cap) {
    snprintf(out, cap, "sky:%016llx:%c", (unsigned long long)k, part);
}

static SkyEntry* registry_entry(const SkyParams* p, uint64_t k) {
    SkyEntry* oldest = &g_reg[0];
    for (int i = 0; i < SKY_REGISTRY; i++) {
        if (g_reg[i].used && g_reg[i].key == k) {
            g_reg[i].used = ++g_use_clock;
            return &g_reg[i];
        }
        if (g_reg[i].used < oldest->used) oldest = &g_reg[i];
    }
    if (oldest->used) { // forget the oldest sky and its images
        char key[64];
        key_string(oldest->key, 'r', key, sizeof key);
        image_cache_drop_prefix(key);
        key_string(oldest->key, 'c', key, sizeof key);
        image_cache_drop_prefix(key);
        sky_bake_free(&oldest->bake);
    }
    memset(oldest, 0, sizeof *oldest);
    oldest->key = k;
    oldest->p = *p;
    oldest->used = ++g_use_clock;
    return oldest;
}

static SkyEntry* registry_find(uint64_t k) {
    for (int i = 0; i < SKY_REGISTRY; i++)
        if (g_reg[i].used && g_reg[i].key == k) return &g_reg[i];
    return NULL;
}

void sky_instr_make(const SkyParams* p, SkyInstr* out) {
    sky_init_once();
    memset(out, 0, sizeof *out);
    uint64_t k = bake_key(p);
    registry_entry(p, k);
    key_string(k, 'r', out->key_sky, sizeof out->key_sky);
    if (p->clouds) key_string(k, 'c', out->key_clouds, sizeof out->key_clouds);
    int w, h;
    if (p->clouds) cloud_size(p->cloud_quality, &w, &h);
    else w = 1024;
    out->width = w;
    float* d = out->data;
    vec3 sun = sky_dir_from_angles(p->sun_elevation, p->sun_rotation);
    d[SKYD_SUN_DIR] = sun.x, d[SKYD_SUN_DIR + 1] = sun.y, d[SKYD_SUN_DIR + 2] = sun.z;
    float hs = 0.5f * p->sun_size;
    d[SKYD_SUN_HALF] = hs;
    d[SKYD_SUN_ELEV] = p->sun_elevation;
    if (p->sun_disc && p->sun_size > 0.0f) {
        out->flags |= SKYF_DISC;
        if (p->sun_disc_camera_only) out->flags |= SKYF_DISC_CAMERA;
        float sa = disc_solid_angle(p->sun_size);
        float eb = fmaxf(p->sun_elevation - hs, 0.0f), et = fmaxf(p->sun_elevation + hs, 0.0f);
        vec3 b = v3_scale(sun_radiation(geo_dir(eb, 0), cam_altitude(p), p->air, p->aerosol, sa), p->sun_intensity);
        vec3 t = v3_scale(sun_radiation(geo_dir(et, 0), cam_altitude(p), p->air, p->aerosol, sa), p->sun_intensity);
        d[SKYD_SUN_BOTTOM] = b.x, d[SKYD_SUN_BOTTOM + 1] = b.y, d[SKYD_SUN_BOTTOM + 2] = b.z;
        d[SKYD_SUN_TOP] = t.x, d[SKYD_SUN_TOP + 1] = t.y, d[SKYD_SUN_TOP + 2] = t.z;
    }
    if (p->moon && p->moon_size > 0.0f && p->moon_intensity > 0.0f) {
        out->flags |= SKYF_MOON;
        vec3 m = sky_dir_from_angles(p->moon_elevation, p->moon_rotation);
        d[SKYD_MOON_DIR] = m.x, d[SKYD_MOON_DIR + 1] = m.y, d[SKYD_MOON_DIR + 2] = m.z;
        d[SKYD_MOON_HALF] = 0.5f * p->moon_size;
        // the moon's face: the sun's light reflected (albedo ~0.12), as bright as the sun's disc over the moon's
        // irradiance factor, dimmed by the atmosphere at the moon's elevation; kept visible by day (a pale moon)
        float sa = disc_solid_angle(p->moon_size);
        vec3 c = sun_radiation(geo_dir(fmaxf(p->moon_elevation, 0.0f), 0), cam_altitude(p), p->air, p->aerosol, sa);
        float k = MOON_IRRADIANCE * p->moon_intensity * p->night * disc_solid_angle(0.009512044f) / sa * 0.12f * 40.0f;
        if (p->moon_elevation < -0.5f * p->moon_size) k = 0.0f;
        d[SKYD_MOON_RGB] = c.x * k, d[SKYD_MOON_RGB + 1] = c.y * k, d[SKYD_MOON_RGB + 2] = c.z * k;
    }
    if (p->stars > 0.0f && p->star_density > 0.0f) {
        out->flags |= SKYF_STARS;
        // the stars fade in as the sun goes down (by day the sky outshines them)
        float night = 1.0f - fminf(fmaxf((p->sun_elevation + 0.12f) / 0.15f, 0.0f), 1.0f);
        d[SKYD_STARS] = p->stars * p->night * night * 0.06f;
        d[SKYD_STAR_ROWS] = 360.0f;
        d[SKYD_STAR_SIZE] = 0.0007f;
        d[SKYD_STAR_PROB] = 0.03f + 0.37f * fminf(fmaxf(p->star_density, 0.0f), 1.0f);
        memcpy(d + SKYD_STAR_ROT, p->star_rotation, sizeof(float) * 9);
        if (!(d[SKYD_STARS] > 0.0f)) out->flags &= ~SKYF_STARS;
    }
    if (p->clouds) out->flags |= SKYF_CLOUDS;
    if (p->clouds && p->cloud_warp && p->cloud_wind_speed > 0.0f) { // moved by the kernel from the bake's time (the viewport)
        out->flags |= SKYF_WARP;
        // the coverage moves with the wind, the shapes at 0.6 of it, the detail at 0.9 (sky_clouds.c): the silhouettes
        float v = SKY_WARP_SPEED * p->cloud_wind_speed;
        d[SKYD_WIND] = cosf(p->cloud_wind_dir) * v, d[SKYD_WIND + 1] = sinf(p->cloud_wind_dir) * v;
        d[SKYD_BAKE_TIME] = p->cloud_time;
        d[SKYD_CLOUD_H] = p->cloud_bottom + 0.3f * p->cloud_thickness; // where most of what is seen of them is
    }
    // the lightning (kernel_storm.h): its channels and flashes, timed by the kernel
    out->lightning_n = storm_kernel_block(&p->storm, 60000.0f / fmaxf(p->air + 2.0f * p->aerosol, 0.1f), out->lightning,
                                          (int)(sizeof out->lightning / sizeof out->lightning[0]));
}

// The next time bucket of moving clouds baked ahead on a thread of its own (sky_view_tick), taken by the provider.
static struct {
    SkyParams p;
    uint64_t key;
    SkyBake bake;
    volatile int32_t state; // 0 idle, 1 baking, 2 done
    TlThread* thread;
    bool ok;
} g_pf;

static int prefetch_run(void* arg) {
    (void)arg;
    g_pf.ok = sky_bake(&g_pf.p, &g_pf.bake);
    tl_atomic_store(&g_pf.state, 2);
    return 0;
}

static void prefetch_join(void) {
    if (g_pf.thread) tl_thread_join(g_pf.thread);
    g_pf.thread = NULL;
}

// The prefetched bake of key k (waits for it when still baking): moved into out.
static bool prefetch_take(uint64_t k, SkyBake* out) {
    if (tl_atomic_load(&g_pf.state) == 0 || g_pf.key != k) return false;
    prefetch_join();
    bool ok = g_pf.ok;
    if (ok) *out = g_pf.bake;
    else sky_bake_free(&g_pf.bake);
    memset(&g_pf.bake, 0, sizeof g_pf.bake);
    tl_atomic_store(&g_pf.state, 0);
    return ok;
}

static void view_tick(const Scene* s, const NodeTree* t);

void sky_view_tick(const Scene* s) {
    if (!s || !s->world.tree || g_time_mode != SKY_TIME_VIEW) return;
    NodeTree* flat = NULL; // a Sky inside a node group of the World counts too (also below)
    view_tick(s, shgroup_view(s->world.tree, &flat));
    free(flat);
}

static void view_tick(const Scene* s, const NodeTree* t) {
    const Scene* saved = g_ctx;
    g_ctx = s;
    float now = ctx_time();
    if (tl_atomic_load(&g_pf.state) == 2 && fabsf(now - g_pf.p.cloud_time) > SKY_TIME_BUCKET) { // not asked: the time moved away
        prefetch_join();
        sky_bake_free(&g_pf.bake);
        tl_atomic_store(&g_pf.state, 0);
    }
    if (tl_atomic_load(&g_pf.state) != 0) { // one at a time (a finished one waits to be taken)
        g_ctx = saved;
        return;
    }
    for (int i = 0; i < t->node_count; i++) {
        SkyParams p;
        if (t->nodes[i].type != NODE_SKY || !sky_params_from_node(&t->nodes[i], &p) || !p.cloud_warp) continue;
        if (now - p.cloud_time < 0.6f * SKY_TIME_BUCKET) continue; // the next bucket is still far
        p.cloud_time += SKY_TIME_BUCKET;
        uint64_t k = bake_key(&p);
        SkyEntry* e = registry_find(k);
        if (e && e->baked) continue;
        g_pf.p = p;
        g_pf.key = k;
        g_pf.ok = false;
        tl_atomic_store(&g_pf.state, 1);
        g_pf.thread = tl_thread_start(prefetch_run, NULL);
        if (!g_pf.thread) tl_atomic_store(&g_pf.state, 0);
        break;
    }
    g_ctx = saved;
}

// The "sky:" images: the bake of the registry entry their key names (made on the first request).
static float* sky_image_provider(const char* key, int* w, int* h, char* err, size_t cap) {
    unsigned long long k = 0;
    char part = 0;
    if (sscanf(key, "sky:%16llx:%c", &k, &part) != 2) {
        snprintf(err, cap, "%s", TR("Céu inválido."));
        return NULL;
    }
    SkyEntry* e = registry_find((uint64_t)k);
    if (!e) {
        snprintf(err, cap, "%s", TR("O céu não está mais na memória."));
        return NULL;
    }
    if (!e->baked && prefetch_take((uint64_t)k, &e->bake)) { // baked ahead on the prefetch thread (sky_view_tick)
        e->baked = true;
        g_stats.prefetched++;
    }
    if (!e->baked) {
        if (!sky_bake(&e->p, &e->bake)) {
            snprintf(err, cap, "%s", TR("Memória insuficiente para o céu."));
            return NULL;
        }
        e->baked = true;
        g_stats.bakes++;
        g_stats.last_seconds = e->bake.seconds;
        g_stats.last_width = e->bake.width, g_stats.last_height = e->bake.height;
        g_stats.last_clouds = e->bake.cloud_trans != NULL;
    }
    const SkyBake* b = &e->bake;
    if (part == 'c' && !b->cloud_trans) {
        snprintf(err, cap, "%s", TR("O céu não tem nuvens."));
        return NULL;
    }
    float* f = malloc(sizeof(float) * 4 * (size_t)b->width * b->height);
    if (!f) return NULL;
    for (int y = 0; y < b->height; y++) { // top row first
        int src = b->height - 1 - y;
        for (int x = 0; x < b->width; x++) {
            size_t i = (size_t)src * b->width + x;
            float* o = f + ((size_t)y * b->width + x) * 4;
            if (part == 'c') o[0] = o[1] = o[2] = b->cloud_trans[i];
            else o[0] = b->radiance[i * 3], o[1] = b->radiance[i * 3 + 1], o[2] = b->radiance[i * 3 + 2];
            o[3] = 1.0f;
        }
    }
    *w = b->width;
    *h = b->height;
    return f;
}

void sky_install(void) { image_set_float_provider("sky:", sky_image_provider); }

SkyStats sky_stats(void) { return g_stats; }

// --- The scene ----------------------------------------------------------------------------------------------------
int sky_world_node(const NodeTree* t) {
    if (!t) return -1;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_SKY || t->nodes[i].type == NODE_TEX_SKY) return i;
    return -1;
}

uint64_t sky_scene_key(const Scene* s) {
    if (!s || !s->world.tree) return 0;
    NodeTree* flat = NULL;
    const NodeTree* t = shgroup_view(s->world.tree, &flat);
    const Scene* saved = g_ctx;
    g_ctx = s;
    uint64_t h = 0;
    for (int i = 0; i < t->node_count; i++) {
        SkyParams p;
        if (t->nodes[i].type != NODE_SKY || !sky_params_from_node(&t->nodes[i], &p)) continue;
        // what the tree's hash does not see: the time (clouds, time speed) and the sun object
        h = hash_bytes(h ^ (uint64_t)(i + 1), &p, sizeof p);
    }
    g_ctx = saved;
    free(flat);
    return h;
}

static bool lamp_tint(const Scene* s, const NodeTree* t, int object, float rgb[3]);

bool sky_lamp_tint(const Scene* s, int object, float rgb[3]) {
    if (!s || !s->world.tree || object < 0 || object >= s->object_count) return false;
    NodeTree* flat = NULL;
    bool ok = lamp_tint(s, shgroup_view(s->world.tree, &flat), object, rgb);
    free(flat);
    return ok;
}

static bool lamp_tint(const Scene* s, const NodeTree* t, int object, float rgb[3]) {
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        if (n->type != NODE_SKY || n->prop[1] != SKY_SUN_OBJECT || strcmp(n->image, s->objects[object].name) != 0) continue;
        const Scene* saved = g_ctx;
        g_ctx = s;
        SkyParams p;
        sky_params_from_node(n, &p);
        g_ctx = saved;
        sky_init_once();
        vec3 tr = transmittance_rgb(cam_altitude(&p), p.sun_elevation, &p);
        vec3 z = transmittance_rgb(cam_altitude(&p), 0.5f * SKY_PI, &p);
        rgb[0] = z.x > 0 ? tr.x / z.x : 0, rgb[1] = z.y > 0 ? tr.y / z.y : 0, rgb[2] = z.z > 0 ? tr.z / z.z : 0;
        // the disc's lower half below the horizon fades the light out (the earth's shadow at sunset)
        float hs = 0.5f * p.sun_size, f = fminf(fmaxf((p.sun_elevation + hs) / fmaxf(2.0f * hs, 1e-4f), 0.0f), 1.0f);
        for (int c = 0; c < 3; c++) rgb[c] *= f;
        // the clouds in front of the sun (the sky hides the disc the same way): an overcast sky has no direct sun
        if (p.clouds && f > 0.0f) {
            sky_clouds_init();
            SkyLight l;
            memset(&l, 0, sizeof l);
            l.haze_distance = 1e9f;
            float T = 1.0f;
            sky_cloud_march(&p, &l, sky_dir_from_angles(fmaxf(p.sun_elevation, 0.0f), p.sun_rotation), 0.5f, &T);
            for (int c = 0; c < 3; c++) rgb[c] *= T;
        }
        return true;
    }
    return false;
}

// --- Presets -------------------------------------------------------------------------------------------------------
static const char* const PRESET_NAMES[SKY_PRESET_COUNT] = {
    N_("Amanhecer"), N_("Manhã"), N_("Meio-dia"), N_("Tarde"), N_("Pôr do sol"), N_("Crepúsculo"), N_("Noite estrelada"),
    N_("Lua cheia"), N_("Parcialmente nublado"), N_("Nublado"), N_("Tempestade"), N_("Chuva"), N_("Ciclo de dia e noite"),
    N_("Céu limpo"), N_("Tempestade de dia"), N_("Tempestade à noite"), N_("Tempestade ao pôr do sol"), N_("Supercélula ao longe"),
    N_("Linha de tempestade"),
};
static const char* const PRESET_TIPS[SKY_PRESET_COUNT] = {
    N_("O sol nascendo: céu rosado e laranja, nuvens iluminadas por baixo."),
    N_("Sol baixo da manhã, céu azul claro e poucas nuvens."),
    N_("Sol alto, céu azul profundo, cúmulos de bom tempo."),
    N_("Sol da tarde, luz quente, nuvens espalhadas."),
    N_("O sol no horizonte: céu laranja e vermelho, nuvens douradas."),
    N_("Depois do pôr do sol: céu azul e púrpura, as primeiras estrelas."),
    N_("Noite sem lua com muitas estrelas."),
    N_("Noite clara de lua cheia: o céu azulado pela luz da lua."),
    N_("Céu azul com muitas nuvens grandes."),
    N_("Céu coberto por nuvens cinzentas e luz difusa."),
    N_("Nuvens de tempestade escuras e densas, luz baixa e dramática."),
    N_("Céu de chuva: nuvens escuras cobrindo tudo, ar úmido."),
    N_("Um dia inteiro durante a animação: amanhecer, meio-dia, pôr do sol, noite com lua e estrelas."),
    N_("Sem nuvens: céu azul e sol forte."),
    N_("Uma tempestade chegando: cumulonimbos escuros de base reta, nuvem prateleira, cortinas de chuva, raios e chuva."),
    N_("Tempestade de noite: nuvens só vistas no clarão dos raios, chuva."),
    N_("Tempestade com o sol baixo: as torres douradas e a base escura, raios e chuva."),
    N_("Uma supercélula isolada ao longe: torre, bigorna larga, mammatus e cortinas de chuva; céu limpo em volta."),
    N_("Uma linha de tempestades vindo com a nuvem prateleira e rajadas de vento, raios e chuva."),
};
const char* sky_preset_name(int i) { return i >= 0 && i < SKY_PRESET_COUNT ? PRESET_NAMES[i] : ""; }
const char* sky_preset_tip(int i) { return i >= 0 && i < SKY_PRESET_COUNT ? PRESET_TIPS[i] : ""; }

typedef struct PresetDef {
    float hours, clouds, coverage, density, albedo, aerosol, wind, moon_phase, stars, thickness, bottom;
    float strength;
    float elevation, rotation; // degrees: the sun is placed by them (Manual), not by the hour (latitude and day vary)
    float exposure;            // the scene's exposure (stops): the physical sky is as bright as Blender's, like a camera
                               // set for the light (Unreal's auto exposure)
} PresetDef;

static const PresetDef PRESETS[SKY_PRESET_COUNT] = {
    //           hours  cl  cov   dens alb  aero wind phase stars thick bottom strength elevation rotation exposure
    /* Sunrise */ { 6.1f, 1, 0.35f, 0.8f, 0.9f, 1.5f, 6, 0.2f, 1, 1800, 1800, 1.0f, 3, 95, -1.0f },
    /* Morning */ { 8.5f, 1, 0.25f, 0.9f, 0.9f, 1.0f, 8, 0.3f, 0, 2000, 1500, 1.0f, 20, 110, -2.5f },
    /* Noon */ { 12.5f, 1, 0.3f, 1.0f, 0.92f, 1.0f, 10, 0.5f, 0, 2200, 1500, 1.0f, 62, 170, -3.0f },
    /* Afternoon */ { 15.5f, 1, 0.35f, 1.0f, 0.9f, 1.2f, 10, 0.5f, 0, 2200, 1600, 1.0f, 32, 235, -2.7f },
    /* Sunset */ { 17.85f, 1, 0.38f, 0.8f, 0.9f, 1.8f, 6, 0.6f, 1, 1600, 2000, 1.0f, 2, 265, -1.0f },
    /* Dusk */ { 18.6f, 1, 0.25f, 0.7f, 0.9f, 1.3f, 5, 0.65f, 1, 1500, 2200, 1.0f, -4, 268, 0.5f },
    /* Night */ { 23.5f, 0, 0.2f, 0.7f, 0.9f, 1.0f, 3, 0.02f, 2, 1500, 2000, 1.0f, -35, 270, 4.0f },
    /* Full moon */ { 22.0f, 1, 0.15f, 0.6f, 0.9f, 1.0f, 3, 0.5f, 1, 1500, 2000, 1.0f, -28, 270, 1.5f },
    /* Cloudy */ { 13.0f, 1, 0.62f, 1.1f, 0.9f, 1.3f, 12, 0.5f, 0, 2600, 1300, 1.0f, 48, 200, -2.5f },
    /* Overcast */ { 13.0f, 1, 0.92f, 1.2f, 0.82f, 2.0f, 8, 0.5f, 0, 2400, 1000, 1.0f, 50, 190, -2.6f },
    /* Storm */ { 15.0f, 1, 0.97f, 2.5f, 0.55f, 3.0f, 18, 0.5f, 0, 4500, 700, 1.0f, 28, 230, -1.0f },
    /* Rain */ { 14.0f, 1, 0.99f, 1.8f, 0.62f, 3.5f, 10, 0.5f, 0, 3200, 600, 1.0f, 35, 210, -1.5f },
    /* Day cycle */ { 8.0f, 1, 0.35f, 0.9f, 0.9f, 1.2f, 8, 0.45f, 1, 2000, 1600, 1.0f, 0, 0, -2.5f },
    /* Clear */ { 12.0f, 0, 0.0f, 1.0f, 0.92f, 0.8f, 4, 0.5f, 0, 2200, 1500, 1.0f, 55, 170, -3.0f },
    /* Storm day */ { 15.0f, 1, 0.0f, 1.2f, 0.8f, 1.3f, 9, 0.5f, 0, 2600, 1400, 1.0f, 42, 0, -3.2f },
    /* Storm night */ { 23.0f, 1, 0.0f, 1.2f, 0.8f, 1.3f, 9, 0.25f, 0, 2600, 1400, 1.0f, -30, 0, 1.5f },
    /* Storm sunset */ { 18.0f, 1, 0.0f, 1.1f, 0.85f, 1.5f, 8, 0.5f, 0, 2400, 1500, 1.0f, 5, 290, -1.6f },
    /* Supercell */ { 16.0f, 1, 0.04f, 1.0f, 0.9f, 1.0f, 7, 0.5f, 0, 1800, 1600, 1.0f, 28, 125, -2.8f },
    /* Squall */ { 15.5f, 1, 0.0f, 1.2f, 0.8f, 1.3f, 12, 0.5f, 0, 2600, 1400, 1.0f, 45, 10, -2.6f },
};

bool sky_preset_apply(Scene* s, int preset) {
    if (preset < 0 || preset >= SKY_PRESET_COUNT) return false;
    if (!world_ensure_tree(&s->world, &s->render)) return false;
    NodeTree* t = s->world.tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_WORLD, 300, 0);
    int bg = nodetree_add_node(t, NODE_BACKGROUND, 100, 0);
    int sky = nodetree_add_node(t, NODE_SKY, -200, 0);
    if (out < 0 || bg < 0 || sky < 0) return false;
    nodetree_link(t, sky, 0, bg, 0);
    nodetree_link(t, bg, 0, out, 0);
    t->active = sky;
    const PresetDef* d = &PRESETS[preset];
    Node* n = &t->nodes[sky];
    // the sun by its elevation and rotation (the hour depends on the latitude and the day); the day cycle by the hour
    n->prop[1] = preset == SKY_PRESET_DAY_CYCLE ? SKY_SUN_TIME : SKY_SUN_MANUAL;
    n->in[SKYIN_HOURS][0] = d->hours;
    n->in[SKYIN_SUN_ELEVATION][0] = d->elevation * (SKY_PI / 180.0f);
    n->in[SKYIN_SUN_ROTATION][0] = d->rotation * (SKY_PI / 180.0f);
    n->in[SKYIN_CLOUDS][0] = d->clouds;
    n->in[SKYIN_COVERAGE][0] = d->coverage;
    n->in[SKYIN_CLOUD_DENSITY][0] = d->density;
    n->in[SKYIN_CLOUD_ALBEDO][0] = d->albedo;
    n->in[SKYIN_AEROSOL][0] = d->aerosol;
    n->in[SKYIN_WIND_SPEED][0] = d->wind;
    n->in[SKYIN_MOON_PHASE][0] = d->moon_phase;
    n->in[SKYIN_STARS][0] = d->stars;
    n->in[SKYIN_CLOUD_THICKNESS][0] = d->thickness;
    n->in[SKYIN_CLOUD_ALTITUDE][0] = d->bottom;
    t->nodes[bg].in[1][0] = d->strength;
    s->render.exposure = d->exposure;
    if (preset == SKY_PRESET_DAY_CYCLE) {
        // a day in the scene's frame range (Blender's 250 frames at 24 fps: about 10 s)
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        float seconds = (float)(s->frame_end - s->frame_start + 1) / fps;
        n->in[SKYIN_TIME_SPEED][0] = seconds > 0.0f ? 24.0f / seconds : 2.0f;
    }
    // the weather (storm.h): the storm presets put storm cells and lightning, the others clear the storm. A storm coming
    // towards the origin (the wind blows from it: its shelf cloud faces the camera); the rain turned on for the storms
    // near enough (the Rain panel's API: rain.h)
    StormSettings* st = &s->world.storm;
    bool rain = false;
    switch (preset) {
    case SKY_PRESET_STORM: // the storm overhead (the rain preset "Rain storm" uses it, with its own rain)
        storm_preset_day(st);
        st->distance = 3000.0f;
        st->shelf = false;
        st->cell_count = 2;
        break;
    case SKY_PRESET_STORM_DAY:
    case SKY_PRESET_STORM_SUNSET: storm_preset_day(st), rain = true; break;
    case SKY_PRESET_STORM_NIGHT: storm_preset_night(st), rain = true; break;
    case SKY_PRESET_SUPERCELL: storm_preset_supercell(st); break;
    case SKY_PRESET_SQUALL: storm_preset_squall(st), rain = true; break;
    default: storm_preset_clear(st); break;
    }
    if (st->cells && preset != SKY_PRESET_SUPERCELL) n->in[SKYIN_WIND_DIR][0] = st->azimuth + SKY_PI;
    if (preset == SKY_PRESET_SUPERCELL) n->in[SKYIN_WIND_DIR][0] = st->azimuth + 0.5f * SKY_PI; // it passes by: the anvil sideways
    if (rain) {
        RainSettings r;
        rain_preset_settings(preset == SKY_PRESET_STORM_NIGHT || preset == SKY_PRESET_SQUALL ? RAIN_PRESET_STORM : RAIN_PRESET_HEAVY, &r);
        r.start_frame = (float)s->frame_start;
        r.wind_dir = n->in[SKYIN_WIND_DIR][0];
        s->rain = r;
        rain_map_invalidate(s);
    }
    storm_ensure_lamps(s);
    return true;
}

int sky_preset_group(int preset) { return preset >= SKY_PRESET_CLOUDY && preset != SKY_PRESET_DAY_CYCLE ? 1 : 0; }

int sky_node_width(const Node* n) {
    if (n->type == NODE_TEX_SKY) return 1024;
    if (n->type != NODE_SKY) return 0;
    if (n->in[SKYIN_CLOUDS][0] == 0.0f) return 1024;
    int w, h;
    cloud_size(n->prop[2], &w, &h);
    return w;
}

static bool scene_moving(const Scene* s, const NodeTree* t);

bool sky_scene_moving(const Scene* s) {
    if (!s || !s->world.tree || g_time_mode != SKY_TIME_VIEW) return false;
    NodeTree* flat = NULL;
    bool moving = scene_moving(s, shgroup_view(s->world.tree, &flat));
    free(flat);
    return moving;
}

static bool scene_moving(const Scene* s, const NodeTree* t) {
    if (s->world.storm.lightning && sky_world_node(t) >= 0) return true; // the flashes follow the scene's time
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        if (n->type == NODE_SKY && nin(n, SKYIN_CLOUDS) != 0.0f && nin(n, SKYIN_WIND_SPEED) > 0.0f) return true;
    }
    return false;
}
