#include "camera.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAM_PI 3.14159265358979f

void camera_settings_default(CameraSettings* c) {
    memset(c, 0, sizeof *c);
    c->type = CAM_PERSP;
    c->lens_unit = CAM_LENS_MM;
    c->sensor_fit = CAM_FIT_AUTO;
    c->pano_type = CAM_PANO_FISHEYE_EQUISOLID; // Blender's DNA default
    c->sensor_w = 36.0f;
    c->sensor_h = 24.0f;
    c->clip_start = 0.1f;
    c->clip_end = 1000.0f;
    c->ortho_scale = 6.0f;
    c->fisheye_fov = CAM_PI;
    // Blender's DNA defaults of the polynomial fisheye and the central cylindrical panorama
    c->poly_k[0] = -1.1735143743862864e-05f;
    c->poly_k[1] = -0.019988736137747765f;
    c->poly_k[2] = -3.3525323033245513e-06f;
    c->poly_k[3] = 3.0992753181635635e-06f;
    c->poly_k[4] = -2.60646473293491e-08f;
    c->cyl_u_min = -CAM_PI;
    c->cyl_u_max = CAM_PI;
    c->cyl_v_min = -1.0f;
    c->cyl_v_max = 1.0f;
    c->cyl_radius = 1.0f;
    c->fisheye_lens = 10.5f;
    c->lat_min = -0.5f * CAM_PI;
    c->lat_max = 0.5f * CAM_PI;
    c->lon_min = -CAM_PI;
    c->lon_max = CAM_PI;
    c->focus_distance = 10.0f;
    c->fstop = 2.8f;
    c->aperture_ratio = 1.0f;
    c->display_size = 1.0f;
    c->flags = CAM_SHOW_PASSEPARTOUT | CAM_SHOW_FOCUS_PLANE;
    c->passepartout_alpha = 0.5f;
}

float camera_sensor_size(const CameraSettings* c) {
    return c->sensor_fit == CAM_FIT_VERTICAL ? c->sensor_h : c->sensor_w;
}

bool camera_fit_horizontal(const CameraSettings* c, float aspect) {
    if (c->sensor_fit == CAM_FIT_HORIZONTAL) return true;
    if (c->sensor_fit == CAM_FIT_VERTICAL) return false;
    return aspect >= 1.0f;
}

float camera_fov_from_lens(float lens_mm, float sensor_mm) {
    return 2.0f * atanf(0.5f * sensor_mm / (lens_mm > 1e-4f ? lens_mm : 1e-4f));
}

float camera_lens_from_fov(float fov, float sensor_mm) {
    float t = tanf(0.5f * fov);
    return 0.5f * sensor_mm / (t > 1e-6f ? t : 1e-6f);
}

void camera_view_params(const CameraSettings* c, float lens_mm, int w, int h, CameraView* out) {
    memset(out, 0, sizeof *out);
    float aspect = h > 0 ? (float)w / (float)h : 1.0f;
    bool fit_h = camera_fit_horizontal(c, aspect);
    out->type = c->type;
    out->pano = c->pano_type;
    out->fisheye_fov = c->fisheye_fov;
    out->fisheye_lens = c->fisheye_lens;
    memcpy(out->poly_k, c->poly_k, sizeof out->poly_k);
    out->cyl_radius = c->cyl_radius > 1e-6f || c->cyl_radius < -1e-6f ? c->cyl_radius : 1.0f;
    out->clip_start = c->clip_start > 0.0f ? c->clip_start : 0.0f;
    out->clip_end = c->clip_end > out->clip_start ? c->clip_end : out->clip_start + 1e-4f;
    if (c->type == CAM_PANO) {
        // Cycles: the image covers its viewplane [0, 1]^2 plus the shift; each projection's coordinates are affine in it
        float sx = c->shift_x, sy = c->shift_y;
        switch (c->pano_type) {
        default:
        case CAM_PANO_EQUIRECT: // phi and theta (Cycles' equirectangular_range)
            out->half_w = 0.5f * (c->lon_min - c->lon_max);
            out->off_x = (c->lon_min - c->lon_max) * (0.5f + sx) - c->lon_min;
            out->half_h = 0.5f * (c->lat_min - c->lat_max);
            out->off_y = (c->lat_min - c->lat_max) * (0.5f + sy) - c->lat_min + 0.5f * CAM_PI;
            break;
        case CAM_PANO_FISHEYE_EQUIDISTANT:
        case CAM_PANO_MIRRORBALL: // (u - 0.5) * 2 and (v - 0.5) * 2
            out->half_w = out->half_h = 1.0f;
            out->off_x = 2.0f * sx;
            out->off_y = 2.0f * sy;
            break;
        case CAM_PANO_CUBEMAP_FACE: // the angles (u - 0.5) * pi / 2 and (v - 0.5) * pi / 2 of the face
            out->half_w = out->half_h = 0.25f * CAM_PI;
            out->off_x = 0.5f * CAM_PI * sx;
            out->off_y = 0.5f * CAM_PI * sy;
            break;
        case CAM_PANO_CENTRAL_CYLINDRICAL: // the azimuth (as the equirectangular's longitude) and the height
            out->half_w = 0.5f * (c->cyl_u_min - c->cyl_u_max);
            out->off_x = (c->cyl_u_min - c->cyl_u_max) * (0.5f + sx) - c->cyl_u_min;
            out->half_h = 0.5f * (c->cyl_v_max - c->cyl_v_min);
            out->off_y = (c->cyl_v_max - c->cyl_v_min) * (0.5f + sy) + c->cyl_v_min;
            break;
        case CAM_PANO_FISHEYE_POLYNOMIAL:
        case CAM_PANO_FISHEYE_EQUISOLID: { // mm on the sensor, fitted like a perspective camera
            float s = camera_sensor_size(c), sw, sh;
            if (fit_h) sw = s, sh = s / aspect;
            else sw = s * aspect, sh = s;
            out->half_w = 0.5f * sw;
            out->half_h = 0.5f * sh;
            out->off_x = sx * sw;
            out->off_y = sy * sh;
            break;
        }
        }
        return;
    }
    float half_fit;
    if (c->type == CAM_ORTHO) half_fit = 0.5f * (c->ortho_scale > 1e-6f ? c->ortho_scale : 1e-6f);
    else half_fit = 0.5f * camera_sensor_size(c) / (lens_mm > 1e-3f ? lens_mm : 1e-3f);
    if (fit_h) {
        out->half_w = half_fit;
        out->half_h = half_fit / aspect;
    } else {
        out->half_h = half_fit;
        out->half_w = half_fit * aspect;
    }
    out->off_x = c->shift_x * 2.0f * half_fit;
    out->off_y = c->shift_y * 2.0f * half_fit;
}

void camera_view_window(CameraView* v, float x0, float y0, float x1, float y1) {
    v->off_x += v->half_w * 0.5f * (x0 + x1);
    v->off_y += v->half_h * 0.5f * (y0 + y1);
    v->half_w *= 0.5f * (x1 - x0);
    v->half_h *= 0.5f * (y1 - y0);
}

// The kernel has the same code (kernel_camera.h: camera_pano_dir); this one serves the viewport and the tests.
bool camera_pano_direction(const CameraView* v, float px, float py, vec3* dir) {
    switch (v->pano) {
    default:
    case CAM_PANO_EQUIRECT: {
        float phi = px, theta = py;
        *dir = v3(-sinf(theta) * sinf(phi), cosf(theta), sinf(theta) * cosf(phi));
        return true;
    }
    case CAM_PANO_FISHEYE_EQUIDISTANT:
    case CAM_PANO_FISHEYE_EQUISOLID: {
        float r = sqrtf(px * px + py * py), theta;
        if (v->pano == CAM_PANO_FISHEYE_EQUIDISTANT) {
            if (r > 1.0f) return false;
            theta = r * v->fisheye_fov * 0.5f;
        } else {
            float lens = v->fisheye_lens > 1e-4f ? v->fisheye_lens : 1e-4f;
            if (r > 2.0f * lens * sinf(v->fisheye_fov * 0.25f)) return false;
            if (r == 0.0f) {
                *dir = v3(0, 0, 1);
                return true;
            }
            float a = r / (2.0f * lens);
            theta = 2.0f * asinf(a > 1.0f ? 1.0f : a);
        }
        float cu = r > 0.0f ? px / r : 1.0f, cv = r > 0.0f ? py / r : 0.0f;
        float st = sinf(theta);
        *dir = v3(cu * st, cv * st, cosf(theta));
        return true;
    }
    case CAM_PANO_FISHEYE_POLYNOMIAL: { // Cycles' fisheye_lens_polynomial_to_direction (r in mm)
        float r = sqrtf(px * px + py * py);
        const float* k = v->poly_k;
        float theta = -(k[0] + r * (k[1] + r * (k[2] + r * (k[3] + r * k[4]))));
        if (fabsf(theta) > CAM_PI) return false;
        float cu = r > 0.0f ? px / r : 1.0f, cv = r > 0.0f ? py / r : 0.0f;
        float st = sinf(theta);
        *dir = v3(cu * st, cv * st, cosf(theta));
        return true;
    }
    case CAM_PANO_CUBEMAP_FACE: {
        vec3 d = v3(tanf(px), tanf(py), 1.0f);
        *dir = v3_scale(d, 1.0f / sqrtf(v3_dot(d, d)));
        return true;
    }
    case CAM_PANO_CENTRAL_CYLINDRICAL: {
        vec3 d = v3(-sinf(px), py / v->cyl_radius, cosf(px));
        *dir = v3_scale(d, 1.0f / sqrtf(v3_dot(d, d)));
        return true;
    }
    case CAM_PANO_MIRRORBALL: {
        float x = px, z = py, rr = x * x + z * z;
        if (rr > 1.0f) return false;
        float y = -sqrtf(fmaxf(1.0f - rr, 0.0f));
        // reflection of I = (0, -1, 0) about the sphere's normal (Cycles' mirrorball_to_direction)
        float d = -y * 2.0f;
        vec3 r = v3(d * x, d * y + 1.0f, d * z);
        *dir = v3(r.x, r.z, -r.y);
        return true;
    }
    }
}

float camera_aperture_radius(const CameraSettings* c, float lens_mm) {
    if (!c->use_dof) return 0.0f;
    float n = c->fstop > 1e-5f ? c->fstop : 1e-5f;
    if (c->type == CAM_ORTHO) return 1.0f / (2.0f * n);
    return lens_mm * 1e-3f / (2.0f * n);
}

float camera_coc_mm(const CameraSettings* c) {
    if (c->coc_mm > 0.0f) return c->coc_mm;
    return sqrtf(c->sensor_w * c->sensor_w + c->sensor_h * c->sensor_h) / 1442.0f;
}

void camera_dof_limits(const CameraSettings* c, float lens_mm, float focus, float* near_m, float* far_m) {
    float s = focus > 1e-4f ? focus : 1e-4f;
    float coc = camera_coc_mm(c) * 1e-3f;
    float n = c->fstop > 1e-5f ? c->fstop : 1e-5f;
    if (c->type == CAM_ORTHO) {
        // blur diameter 2 A |1 - d / F| in meters; the circle in meters is the sensor's mapped onto the frame
        float a = 1.0f / (2.0f * n);
        float cw = camera_coc_mm(c) / camera_sensor_size(c) * c->ortho_scale;
        float k = cw / (2.0f * a);
        *near_m = s * (1.0f - k);
        *far_m = s * (1.0f + k);
        if (*near_m < 0.0f) *near_m = 0.0f;
        return;
    }
    float f = lens_mm * 1e-3f;
    float hyper = f * f / (n * coc) + f;
    *near_m = s * (hyper - f) / (hyper + s - 2.0f * f);
    *far_m = s < hyper ? s * (hyper - f) / (hyper - s) : INFINITY;
    if (*near_m < 0.0f) *near_m = 0.0f;
}

float camera_blur_mm(const CameraSettings* c, float lens_mm, float focus, float d) {
    float n = c->fstop > 1e-5f ? c->fstop : 1e-5f;
    if (d < 1e-6f) d = 1e-6f;
    if (c->type == CAM_ORTHO) {
        float a = 1.0f / (2.0f * n);
        float bw = 2.0f * a * fabsf(1.0f - d / (focus > 1e-6f ? focus : 1e-6f));
        return bw / (c->ortho_scale > 1e-6f ? c->ortho_scale : 1e-6f) * camera_sensor_size(c);
    }
    float f = lens_mm * 1e-3f, s = focus > f * 1.0001f ? focus : f * 1.0001f;
    return f * f / n * fabsf(d - s) / (d * (s - f)) * 1000.0f;
}

static const CameraPreset g_presets[] = {
    { "Full frame", 36.0f, 24.0f },
    { "APS-C", 23.6f, 15.6f },
    { "APS-C (Canon)", 22.3f, 14.9f },
    { "APS-H (Canon)", 27.9f, 18.6f },
    { "Micro Four Thirds", 17.3f, 13.0f },
    { "Medium format (Hasselblad)", 44.0f, 33.0f },
    { "Foveon (Sigma)", 20.7f, 13.8f },
    { "1\"", 13.2f, 8.8f },
    { "2/3\"", 8.8f, 6.6f },
    { "1/1.8\"", 7.18f, 5.32f },
    { "1/2.3\"", 6.17f, 4.55f },
    { "1/2.5\"", 5.76f, 4.29f },
    { "1/2.7\"", 5.37f, 4.04f },
    { "1/3.2\"", 4.54f, 3.42f },
    { "Analog 16mm", 10.26f, 7.49f },
    { "Analog Super 16", 12.35f, 7.42f },
    { "Analog 35mm", 22.0f, 16.0f },
    { "Analog Super 35", 24.89f, 18.66f },
    { "Analog 65mm", 52.45f, 23.01f },
    { "Analog IMAX", 71.41f, 52.63f },
    { "Arri Alexa 65", 54.12f, 25.58f },
    { "Arri Alexa LF", 36.70f, 25.54f },
    { "Arri Alexa Mini & SXT", 29.90f, 15.77f },
    { "Blackmagic Pocket & Studio", 12.48f, 7.02f },
    { "Blackmagic Pocket 4K", 18.96f, 10.00f },
    { "Blackmagic Pocket 6K", 23.10f, 12.99f },
    { "Blackmagic URSA 4.6K", 25.34f, 14.25f },
    { "RED Dragon 5K", 25.60f, 13.5f },
    { "RED Dragon 6K", 30.70f, 15.80f },
    { "RED Helium 8K", 29.90f, 15.77f },
    { "RED Monstro 8K", 40.96f, 21.60f },
};

int camera_preset_count(void) { return (int)(sizeof g_presets / sizeof g_presets[0]); }
const CameraPreset* camera_preset(int i) { return i >= 0 && i < camera_preset_count() ? &g_presets[i] : NULL; }
int camera_preset_find(float w, float h) {
    for (int i = 0; i < camera_preset_count(); i++)
        if (fabsf(g_presets[i].w - w) < 1e-3f && fabsf(g_presets[i].h - h) < 1e-3f) return i;
    return -1;
}

// key, type (f float, i int, u unsigned), offset
typedef struct CamKey {
    const char* key;
    char type;
    size_t off;
} CamKey;
#define CK(k, t, f) { k, t, offsetof(CameraSettings, f) }
static const CamKey g_keys[] = {
    CK("type", 'i', type), CK("lens_unit", 'i', lens_unit), CK("fit", 'i', sensor_fit), CK("pano", 'i', pano_type),
    CK("sensor_w", 'f', sensor_w), CK("sensor_h", 'f', sensor_h), CK("shift_x", 'f', shift_x), CK("shift_y", 'f', shift_y),
    CK("clip_start", 'f', clip_start), CK("clip_end", 'f', clip_end), CK("ortho", 'f', ortho_scale),
    CK("fish_fov", 'f', fisheye_fov), CK("fish_lens", 'f', fisheye_lens), CK("lat_min", 'f', lat_min),
    CK("lat_max", 'f', lat_max), CK("lon_min", 'f', lon_min), CK("lon_max", 'f', lon_max), CK("dof", 'b', use_dof),
    CK("focus", 'f', focus_distance), CK("fstop", 'f', fstop), CK("blades", 'i', blades),
    CK("blade_rot", 'f', blade_rotation), CK("ratio", 'f', aperture_ratio), CK("size", 'f', display_size),
    CK("flags", 'u', flags), CK("guides", 'u', guides), CK("pp_alpha", 'f', passepartout_alpha), CK("coc", 'f', coc_mm),
    // written only when not the default (older files and the reference files keep their lines; older Tlenders skip
    // the keys they don't know): the polynomial fisheye and the central cylindrical panorama
    CK("poly_k0", 'F', poly_k[0]), CK("poly_k1", 'F', poly_k[1]), CK("poly_k2", 'F', poly_k[2]), CK("poly_k3", 'F', poly_k[3]),
    CK("poly_k4", 'F', poly_k[4]), CK("cyl_umin", 'F', cyl_u_min), CK("cyl_umax", 'F', cyl_u_max),
    CK("cyl_vmin", 'F', cyl_v_min), CK("cyl_vmax", 'F', cyl_v_max), CK("cyl_r", 'F', cyl_radius),
};

void camera_settings_write(const CameraSettings* c, char* out, int cap) {
    int n = 0;
    out[0] = 0;
    CameraSettings def;
    camera_settings_default(&def);
    for (size_t i = 0; i < sizeof g_keys / sizeof g_keys[0] && n < cap; i++) {
        const char* p = (const char*)c + g_keys[i].off;
        const char* sep = i ? " " : "";
        switch (g_keys[i].type) {
        case 'F':
            if (*(const float*)p != *(const float*)((const char*)&def + g_keys[i].off))
                n += snprintf(out + n, (size_t)(cap - n), "%s%s=%.9g", sep, g_keys[i].key, *(const float*)p);
            break;
        case 'f': n += snprintf(out + n, (size_t)(cap - n), "%s%s=%.9g", sep, g_keys[i].key, *(const float*)p); break;
        case 'i': n += snprintf(out + n, (size_t)(cap - n), "%s%s=%d", sep, g_keys[i].key, *(const int*)p); break;
        case 'u': n += snprintf(out + n, (size_t)(cap - n), "%s%s=%u", sep, g_keys[i].key, *(const uint32_t*)p); break;
        case 'b': n += snprintf(out + n, (size_t)(cap - n), "%s%s=%d", sep, g_keys[i].key, *(const bool*)p ? 1 : 0); break;
        }
    }
}

void camera_settings_parse(CameraSettings* c, const char* text) {
    const char* s = text;
    while (*s) {
        while (*s == ' ' || *s == '\t') s++;
        const char* eq = strchr(s, '=');
        if (!eq) break;
        size_t kl = (size_t)(eq - s);
        const char* v = eq + 1;
        for (size_t i = 0; i < sizeof g_keys / sizeof g_keys[0]; i++) {
            if (strlen(g_keys[i].key) != kl || strncmp(g_keys[i].key, s, kl) != 0) continue;
            char* p = (char*)c + g_keys[i].off;
            switch (g_keys[i].type) {
            case 'f':
            case 'F': *(float*)p = strtof(v, NULL); break;
            case 'i': *(int*)p = (int)strtol(v, NULL, 10); break;
            case 'u': *(uint32_t*)p = (uint32_t)strtoul(v, NULL, 10); break;
            case 'b': *(bool*)p = strtol(v, NULL, 10) != 0; break;
            }
        }
        while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') s++;
    }
    if (c->type < CAM_PERSP || c->type > CAM_PANO) c->type = CAM_PERSP;
    if (c->pano_type < 0 || c->pano_type >= CAM_PANO_COUNT) c->pano_type = CAM_PANO_EQUIRECT;
    if (c->sensor_fit < 0 || c->sensor_fit > CAM_FIT_VERTICAL) c->sensor_fit = CAM_FIT_AUTO;
    if (!(c->sensor_w > 0.0f)) c->sensor_w = 36.0f;
    if (!(c->sensor_h > 0.0f)) c->sensor_h = 24.0f;
    if (!(c->ortho_scale > 0.0f)) c->ortho_scale = 6.0f;
    if (!(c->aperture_ratio > 0.0f)) c->aperture_ratio = 1.0f;
}

void safe_areas_default(SafeAreas* s) {
    s->title[0] = 0.1f, s->title[1] = 0.05f;
    s->action[0] = 0.035f, s->action[1] = 0.035f;
    s->title_center[0] = 0.175f, s->title_center[1] = 0.05f;
    s->action_center[0] = 0.15f, s->action_center[1] = 0.05f;
}
