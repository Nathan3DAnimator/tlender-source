// The phone's position for the virtual camera: ARCore (vcam_arcore.h).
#include "vcam_arcore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "vcam.h"

#ifdef __ANDROID__
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <jni.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include <camera/NdkCameraMetadataTags.h>
#include <math.h>

#include "../android/tl_android.h"
#include "updater.h"

// The part of ARCore's C API (arcore_c_api.h, ARCore SDK 1.57) used here: opaque handles, the values of the enums
// read or set, and the functions, looked up with dlsym
typedef struct ArSession_ ArSession;
typedef struct ArConfig_ ArConfig;
typedef struct ArFrame_ ArFrame;
typedef struct ArCamera_ ArCamera;
typedef struct ArPose_ ArPose;
typedef int32_t ArStatus;
enum { AR_SUCCESS = 0 };
// (B4) the capture's part (vcam_ar_open_capture): optional, looked up without failing
typedef struct ArCameraIntrinsics_ ArCameraIntrinsics;
typedef struct ArImage_ ArImage;
typedef struct ArImageMetadata_ ArImageMetadata;
typedef struct ArCameraConfig_ ArCameraConfig;
typedef struct ArCameraConfigFilter_ ArCameraConfigFilter;
typedef struct ArCameraConfigList_ ArCameraConfigList;
typedef struct ArPointCloud_ ArPointCloud;
typedef struct ArTrackable_ ArTrackable;
typedef struct ArTrackableList_ ArTrackableList;
typedef struct ArLightEstimate_ ArLightEstimate;
typedef struct ArImageMetadata_const_entry {
    uint32_t tag;
    uint8_t type;
    uint32_t count;
    union {
        const uint8_t* u8;
        const int32_t* i32;
        const float* f;
        const int64_t* i64;
        const double* d;
        const void* r;
    } data;
} ArImageMetadata_const_entry;
enum { AR_CAMERA_CONFIG_FACING_DIRECTION_BACK = 0, AR_CAMERA_CONFIG_TARGET_FPS_30 = 1, AR_CAMERA_CONFIG_TARGET_FPS_60 = 2 };
enum { AR_PLANE_FINDING_MODE_HORIZONTAL_AND_VERTICAL = 3, AR_DEPTH_MODE_AUTOMATIC = 1, AR_FOCUS_MODE_FIXED = 0 };
enum { AR_TRACKABLE_PLANE = 0x41520101 };
enum { AR_PLANE_HORIZONTAL_UPWARD_FACING = 0, AR_PLANE_HORIZONTAL_DOWNWARD_FACING = 1, AR_PLANE_VERTICAL = 2 };
enum {
    AR_AVAILABILITY_UNKNOWN_ERROR = 0, AR_AVAILABILITY_UNKNOWN_CHECKING = 1, AR_AVAILABILITY_UNKNOWN_TIMED_OUT = 2,
    AR_AVAILABILITY_UNSUPPORTED_DEVICE_NOT_CAPABLE = 100, AR_AVAILABILITY_SUPPORTED_NOT_INSTALLED = 201,
    AR_AVAILABILITY_SUPPORTED_APK_TOO_OLD = 202, AR_AVAILABILITY_SUPPORTED_INSTALLED = 203
};
enum { AR_TRACKING_STATE_TRACKING = 0, AR_TRACKING_STATE_PAUSED = 1, AR_TRACKING_STATE_STOPPED = 2 };
enum { AR_PLANE_FINDING_MODE_DISABLED = 0, AR_LIGHT_ESTIMATION_MODE_DISABLED = 0 };
enum { AR_LIGHT_ESTIMATION_MODE_ENVIRONMENTAL_HDR = 2, AR_LIGHT_ESTIMATE_STATE_VALID = 1 };

static struct {
    void (*checkAvailability)(void* env, void* context, int32_t* out);
    ArStatus (*session_create)(void* env, void* context, ArSession** out);
    void (*session_destroy)(ArSession*);
    ArStatus (*session_resume)(ArSession*);
    ArStatus (*session_pause)(ArSession*);
    ArStatus (*session_configure)(ArSession*, const ArConfig*);
    ArStatus (*session_update)(ArSession*, ArFrame*);
    void (*session_set_display)(ArSession*, int32_t rotation, int32_t w, int32_t h);
    void (*session_set_texture)(ArSession*, uint32_t tex);
    void (*config_create)(const ArSession*, ArConfig**);
    void (*config_destroy)(ArConfig*);
    void (*config_plane_finding)(const ArSession*, ArConfig*, int32_t);
    void (*config_light)(const ArSession*, ArConfig*, int32_t);
    void (*frame_create)(const ArSession*, ArFrame**);
    void (*frame_destroy)(ArFrame*);
    void (*frame_acquire_camera)(const ArSession*, const ArFrame*, ArCamera**);
    void (*camera_tracking_state)(const ArSession*, const ArCamera*, int32_t*);
    void (*camera_display_pose)(const ArSession*, const ArCamera*, ArPose*);
    void (*camera_release)(ArCamera*);
    void (*pose_create)(const ArSession*, const float* raw, ArPose**);
    void (*pose_destroy)(ArPose*);
    void (*pose_raw)(const ArSession*, const ArPose*, float* raw);
    // (B4) capture
    void (*frame_timestamp)(const ArSession*, const ArFrame*, int64_t*);
    void (*camera_pose)(const ArSession*, const ArCamera*, ArPose*);
    void (*pose_matrix)(const ArSession*, const ArPose*, float*);
    void (*camera_fail)(const ArSession*, const ArCamera*, int32_t*);
    void (*camera_image_intr)(const ArSession*, const ArCamera*, ArCameraIntrinsics*);
    void (*camera_texture_intr)(const ArSession*, const ArCamera*, ArCameraIntrinsics*);
    void (*intr_create)(const ArSession*, ArCameraIntrinsics**);
    void (*intr_destroy)(ArCameraIntrinsics*);
    void (*intr_focal)(const ArSession*, const ArCameraIntrinsics*, float*, float*);
    void (*intr_pp)(const ArSession*, const ArCameraIntrinsics*, float*, float*);
    void (*intr_dims)(const ArSession*, const ArCameraIntrinsics*, int32_t*, int32_t*);
    ArStatus (*frame_camera_image)(ArSession*, ArFrame*, ArImage**);
    void (*image_width)(const ArSession*, const ArImage*, int32_t*);
    void (*image_height)(const ArSession*, const ArImage*, int32_t*);
    void (*image_plane)(const ArSession*, const ArImage*, int32_t, const uint8_t**, int32_t*);
    void (*image_row)(const ArSession*, const ArImage*, int32_t, int32_t*);
    void (*image_pix)(const ArSession*, const ArImage*, int32_t, int32_t*);
    void (*image_ts)(const ArSession*, const ArImage*, int64_t*);
    void (*image_release)(ArImage*);
    ArStatus (*frame_metadata)(const ArSession*, const ArFrame*, ArImageMetadata**);
    ArStatus (*metadata_entry)(const ArSession*, const ArImageMetadata*, uint32_t, ArImageMetadata_const_entry*);
    void (*metadata_release)(ArImageMetadata*);
    ArStatus (*frame_depth)(const ArSession*, const ArFrame*, ArImage**);
    ArStatus (*frame_depth_conf)(const ArSession*, const ArFrame*, ArImage**);
    void (*config_depth)(const ArSession*, ArConfig*, int32_t);
    void (*config_focus)(const ArSession*, ArConfig*, int32_t);
    void (*depth_supported)(const ArSession*, int32_t, int32_t*);
    ArStatus (*frame_points)(const ArSession*, const ArFrame*, ArPointCloud**);
    void (*points_count)(const ArSession*, const ArPointCloud*, int32_t*);
    void (*points_release)(ArPointCloud*);
    void (*ccf_create)(const ArSession*, ArCameraConfigFilter**);
    void (*ccf_destroy)(ArCameraConfigFilter*);
    void (*ccf_facing)(const ArSession*, ArCameraConfigFilter*, int32_t);
    void (*ccf_fps)(const ArSession*, ArCameraConfigFilter*, uint32_t);
    void (*ccl_create)(const ArSession*, ArCameraConfigList**);
    void (*ccl_destroy)(ArCameraConfigList*);
    void (*session_configs)(const ArSession*, const ArCameraConfigFilter*, ArCameraConfigList*);
    void (*ccl_size)(const ArSession*, const ArCameraConfigList*, int32_t*);
    void (*ccl_item)(const ArSession*, const ArCameraConfigList*, int32_t, ArCameraConfig*);
    void (*cc_create)(const ArSession*, ArCameraConfig**);
    void (*cc_destroy)(ArCameraConfig*);
    void (*cc_dims)(const ArSession*, const ArCameraConfig*, int32_t*, int32_t*);
    void (*cc_fps)(const ArSession*, const ArCameraConfig*, int32_t*, int32_t*);
    ArStatus (*session_set_config)(const ArSession*, const ArCameraConfig*);
    void (*tl_create)(const ArSession*, ArTrackableList**);
    void (*tl_destroy)(ArTrackableList*);
    void (*session_trackables)(const ArSession*, int32_t, ArTrackableList*);
    void (*tl_size)(const ArSession*, const ArTrackableList*, int32_t*);
    void (*tl_item)(const ArSession*, const ArTrackableList*, int32_t, ArTrackable**);
    void (*trackable_state)(const ArSession*, const ArTrackable*, int32_t*);
    void (*trackable_release)(ArTrackable*);
    void (*plane_subsumed)(const ArSession*, const ArTrackable*, ArTrackable**);
    void (*plane_type)(const ArSession*, const ArTrackable*, int32_t*);
    void (*plane_center)(const ArSession*, const ArTrackable*, ArPose*);
    void (*plane_ex)(const ArSession*, const ArTrackable*, float*);
    void (*plane_ez)(const ArSession*, const ArTrackable*, float*);
    void (*plane_poly_size)(const ArSession*, const ArTrackable*, int32_t*);
    void (*plane_poly)(const ArSession*, const ArTrackable*, float*);
    // (B5) the light estimate (Environmental HDR)
    void (*le_create)(const ArSession*, ArLightEstimate**);
    void (*le_destroy)(ArLightEstimate*);
    void (*frame_light)(const ArSession*, const ArFrame*, ArLightEstimate*);
    void (*le_state)(const ArSession*, const ArLightEstimate*, int32_t*);
    void (*le_ts)(const ArSession*, const ArLightEstimate*, int64_t*);
    void (*le_dir)(const ArSession*, const ArLightEstimate*, float*);
    void (*le_rgb)(const ArSession*, const ArLightEstimate*, float*);
    void (*le_sh)(const ArSession*, const ArLightEstimate*, float*);
    void (*le_pixel)(const ArSession*, const ArLightEstimate*, float*);
    void (*le_cc)(const ArSession*, const ArLightEstimate*, float*);
    void (*le_cube)(const ArSession*, const ArLightEstimate*, ArImage** out_6); // ArImageCubemap
    bool light_ok;  // the light's symbols are all there
    bool cap_ok;    // the capture's symbols are all there
    bool loaded, tried;
} g_ar;

static bool ar_load(char* err, int cap) {
    if (g_ar.tried) return g_ar.loaded;
    g_ar.tried = true;
    void* h = dlopen("libarcore_sdk_c.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        snprintf(err, (size_t)cap, "%s", TR("O ARCore não veio neste Tlender Mobile (tools/fetch_arcore.ps1 antes de montar o APK)."));
        return false;
    }
#define AR_SYM(field, name)                                                                                              \
    do {                                                                                                                 \
        *(void**)&g_ar.field = dlsym(h, name);                                                                           \
        if (!g_ar.field) {                                                                                               \
            snprintf(err, (size_t)cap, "ARCore: %s", name);                                                              \
            return false;                                                                                                \
        }                                                                                                                \
    } while (0)
    AR_SYM(checkAvailability, "ArCoreApk_checkAvailability");
    AR_SYM(session_create, "ArSession_create");
    AR_SYM(session_destroy, "ArSession_destroy");
    AR_SYM(session_resume, "ArSession_resume");
    AR_SYM(session_pause, "ArSession_pause");
    AR_SYM(session_configure, "ArSession_configure");
    AR_SYM(session_update, "ArSession_update");
    AR_SYM(session_set_display, "ArSession_setDisplayGeometry");
    AR_SYM(session_set_texture, "ArSession_setCameraTextureName");
    AR_SYM(config_create, "ArConfig_create");
    AR_SYM(config_destroy, "ArConfig_destroy");
    AR_SYM(frame_create, "ArFrame_create");
    AR_SYM(frame_destroy, "ArFrame_destroy");
    AR_SYM(frame_acquire_camera, "ArFrame_acquireCamera");
    AR_SYM(camera_tracking_state, "ArCamera_getTrackingState");
    AR_SYM(camera_display_pose, "ArCamera_getDisplayOrientedPose");
    AR_SYM(camera_release, "ArCamera_release");
    AR_SYM(pose_create, "ArPose_create");
    AR_SYM(pose_destroy, "ArPose_destroy");
    AR_SYM(pose_raw, "ArPose_getPoseRaw");
#undef AR_SYM
    *(void**)&g_ar.config_plane_finding = dlsym(h, "ArConfig_setPlaneFindingMode"); // optional: less work when there
    *(void**)&g_ar.config_light = dlsym(h, "ArConfig_setLightEstimationMode");
    // (B4) the capture: all or none
    bool cap_all = true;
#define AR_OPT(field, name)                                                                                              \
    do {                                                                                                                 \
        *(void**)&g_ar.field = dlsym(h, name);                                                                           \
        if (!g_ar.field) cap_all = false;                                                                                    \
    } while (0)
    AR_OPT(frame_timestamp, "ArFrame_getTimestamp");
    AR_OPT(camera_pose, "ArCamera_getPose");
    AR_OPT(pose_matrix, "ArPose_getMatrix");
    AR_OPT(camera_fail, "ArCamera_getTrackingFailureReason");
    AR_OPT(camera_image_intr, "ArCamera_getImageIntrinsics");
    AR_OPT(camera_texture_intr, "ArCamera_getTextureIntrinsics");
    AR_OPT(intr_create, "ArCameraIntrinsics_create");
    AR_OPT(intr_destroy, "ArCameraIntrinsics_destroy");
    AR_OPT(intr_focal, "ArCameraIntrinsics_getFocalLength");
    AR_OPT(intr_pp, "ArCameraIntrinsics_getPrincipalPoint");
    AR_OPT(intr_dims, "ArCameraIntrinsics_getImageDimensions");
    AR_OPT(frame_camera_image, "ArFrame_acquireCameraImage");
    AR_OPT(image_width, "ArImage_getWidth");
    AR_OPT(image_height, "ArImage_getHeight");
    AR_OPT(image_plane, "ArImage_getPlaneData");
    AR_OPT(image_row, "ArImage_getPlaneRowStride");
    AR_OPT(image_pix, "ArImage_getPlanePixelStride");
    AR_OPT(image_ts, "ArImage_getTimestamp");
    AR_OPT(image_release, "ArImage_release");
    AR_OPT(frame_metadata, "ArFrame_acquireImageMetadata");
    AR_OPT(metadata_entry, "ArImageMetadata_getConstEntry");
    AR_OPT(metadata_release, "ArImageMetadata_release");
    AR_OPT(frame_depth, "ArFrame_acquireDepthImage16Bits");
    AR_OPT(frame_depth_conf, "ArFrame_acquireRawDepthConfidenceImage");
    AR_OPT(config_depth, "ArConfig_setDepthMode");
    AR_OPT(config_focus, "ArConfig_setFocusMode");
    AR_OPT(depth_supported, "ArSession_isDepthModeSupported");
    AR_OPT(frame_points, "ArFrame_acquirePointCloud");
    AR_OPT(points_count, "ArPointCloud_getNumberOfPoints");
    AR_OPT(points_release, "ArPointCloud_release");
    AR_OPT(ccf_create, "ArCameraConfigFilter_create");
    AR_OPT(ccf_destroy, "ArCameraConfigFilter_destroy");
    AR_OPT(ccf_facing, "ArCameraConfigFilter_setFacingDirection");
    AR_OPT(ccf_fps, "ArCameraConfigFilter_setTargetFps");
    AR_OPT(ccl_create, "ArCameraConfigList_create");
    AR_OPT(ccl_destroy, "ArCameraConfigList_destroy");
    AR_OPT(session_configs, "ArSession_getSupportedCameraConfigsWithFilter");
    AR_OPT(ccl_size, "ArCameraConfigList_getSize");
    AR_OPT(ccl_item, "ArCameraConfigList_getItem");
    AR_OPT(cc_create, "ArCameraConfig_create");
    AR_OPT(cc_destroy, "ArCameraConfig_destroy");
    AR_OPT(cc_dims, "ArCameraConfig_getImageDimensions");
    AR_OPT(cc_fps, "ArCameraConfig_getFpsRange");
    AR_OPT(session_set_config, "ArSession_setCameraConfig");
    AR_OPT(tl_create, "ArTrackableList_create");
    AR_OPT(tl_destroy, "ArTrackableList_destroy");
    AR_OPT(session_trackables, "ArSession_getAllTrackables");
    AR_OPT(tl_size, "ArTrackableList_getSize");
    AR_OPT(tl_item, "ArTrackableList_acquireItem");
    AR_OPT(trackable_state, "ArTrackable_getTrackingState");
    AR_OPT(trackable_release, "ArTrackable_release");
    AR_OPT(plane_subsumed, "ArPlane_acquireSubsumedBy");
    AR_OPT(plane_type, "ArPlane_getType");
    AR_OPT(plane_center, "ArPlane_getCenterPose");
    AR_OPT(plane_ex, "ArPlane_getExtentX");
    AR_OPT(plane_ez, "ArPlane_getExtentZ");
    AR_OPT(plane_poly_size, "ArPlane_getPolygonSize");
    AR_OPT(plane_poly, "ArPlane_getPolygon");
#undef AR_OPT
    g_ar.cap_ok = cap_all;
    // (B5) the light estimate: all or none (without it the take has no luz.bin)
    bool light_all = g_ar.config_light != NULL;
#define AR_LT(field, name)                                                                                               \
    do {                                                                                                                 \
        *(void**)&g_ar.field = dlsym(h, name);                                                                           \
        if (!g_ar.field) light_all = false;                                                                              \
    } while (0)
    AR_LT(le_create, "ArLightEstimate_create");
    AR_LT(le_destroy, "ArLightEstimate_destroy");
    AR_LT(frame_light, "ArFrame_getLightEstimate");
    AR_LT(le_state, "ArLightEstimate_getState");
    AR_LT(le_ts, "ArLightEstimate_getTimestamp");
    AR_LT(le_dir, "ArLightEstimate_getEnvironmentalHdrMainLightDirection");
    AR_LT(le_rgb, "ArLightEstimate_getEnvironmentalHdrMainLightIntensity");
    AR_LT(le_sh, "ArLightEstimate_getEnvironmentalHdrAmbientSphericalHarmonics");
    AR_LT(le_pixel, "ArLightEstimate_getPixelIntensity");
    AR_LT(le_cc, "ArLightEstimate_getColorCorrection");
    AR_LT(le_cube, "ArLightEstimate_acquireEnvironmentalHdrCubemap");
#undef AR_LT
    g_ar.light_ok = light_all;
    g_ar.loaded = true;
    return true;
}

struct VcamAr {
    pthread_t thread;
    volatile int quit;
    pthread_mutex_t lock;
    int state;
    char msg[200];
    float q[4], pos[3];
    bool has;
    int rot_deg, w, h;
    bool display_dirty;
    // (B4) capture
    bool capture;
    VcamArCaptureOpts copts;
    VcamArFrameFn fn;
    void* user;
    int img_w, img_h, img_fps;
    bool depth_on, cap_ready;
    bool light_on; // (B5) the session estimates the light (Environmental HDR)
    char planes_path[1024];
    volatile int planes_req; // 1 asked, 2 done
    int planes_n;
};

static void set_state(VcamAr* a, int st, const char* msg) {
    pthread_mutex_lock(&a->lock);
    a->state = st;
    if (msg) snprintf(a->msg, sizeof a->msg, "%s", msg);
    pthread_mutex_unlock(&a->lock);
}

// --- (B4) Capture -------------------------------------------------------------------------------------------------------

// The back camera's largest CPU image at the frame rate asked (the RealScan's choose_config)
static void cap_choose_config(VcamAr* a, ArSession* ses) {
    ArCameraConfigFilter* flt = NULL;
    ArCameraConfigList* list = NULL;
    ArCameraConfig *cc = NULL, *best = NULL;
    g_ar.ccf_create(ses, &flt);
    g_ar.ccl_create(ses, &list);
    g_ar.cc_create(ses, &cc);
    g_ar.cc_create(ses, &best);
    if (!flt || !list || !cc || !best) goto out;
    g_ar.ccf_facing(ses, flt, AR_CAMERA_CONFIG_FACING_DIRECTION_BACK);
    g_ar.ccf_fps(ses, flt, a->copts.fps60 ? AR_CAMERA_CONFIG_TARGET_FPS_60 : AR_CAMERA_CONFIG_TARGET_FPS_30);
    g_ar.session_configs(ses, flt, list);
    int32_t n = 0;
    g_ar.ccl_size(ses, list, &n);
    if (n == 0) {
        g_ar.ccf_fps(ses, flt, AR_CAMERA_CONFIG_TARGET_FPS_30 | AR_CAMERA_CONFIG_TARGET_FPS_60);
        g_ar.session_configs(ses, flt, list);
        g_ar.ccl_size(ses, list, &n);
    }
    int bw = 0, bh = 0, bfps = 30;
    bool fits = false;
    for (int32_t i = 0; i < n; i++) {
        int32_t w = 0, h = 0, fmin = 0, fmax = 0;
        g_ar.ccl_item(ses, list, i, cc);
        g_ar.cc_dims(ses, cc, &w, &h);
        g_ar.cc_fps(ses, cc, &fmin, &fmax);
        bool f = a->copts.max_h <= 0 || h <= a->copts.max_h;
        if ((f && !fits) || (f == fits && (w * h > bw * bh || (w * h == bw * bh && fmax > bfps)))) {
            fits = f, bw = w, bh = h, bfps = fmax;
            g_ar.ccl_item(ses, list, i, best);
        }
    }
    if (bw > 0) g_ar.session_set_config(ses, best);
    a->img_w = bw, a->img_h = bh, a->img_fps = bfps;
out:
    if (cc) g_ar.cc_destroy(cc);
    if (best) g_ar.cc_destroy(best);
    if (list) g_ar.ccl_destroy(list);
    if (flt) g_ar.ccf_destroy(flt);
}

// ARCore's pose (the camera -> world of a GL camera: x right, y up, looking down -z) as world -> OpenCV camera
static void cap_view(const float* gl, float* view) {
    float R[9], t[3];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) R[r * 3 + c] = gl[c * 4 + r];
    t[0] = gl[12], t[1] = gl[13], t[2] = gl[14];
    // world -> GL camera: R^T, -R^T t; then y and z flipped (OpenCV)
    static const float F[3] = { 1, -1, -1 };
    memset(view, 0, sizeof(float) * 16);
    for (int r = 0; r < 3; r++) {
        float tr = 0;
        for (int c = 0; c < 3; c++) {
            view[c * 4 + r] = F[r] * R[c * 3 + r];
            tr -= R[c * 3 + r] * t[c];
        }
        view[12 + r] = F[r] * tr;
    }
    view[15] = 1;
}

static int64_t md_i64(ArSession* s, const ArImageMetadata* md, uint32_t tag) {
    ArImageMetadata_const_entry e;
    memset(&e, 0, sizeof e);
    return g_ar.metadata_entry(s, md, tag, &e) == AR_SUCCESS && e.count ? e.data.i64[0] : 0;
}
static int md_i32(ArSession* s, const ArImageMetadata* md, uint32_t tag) {
    ArImageMetadata_const_entry e;
    memset(&e, 0, sizeof e);
    return g_ar.metadata_entry(s, md, tag, &e) == AR_SUCCESS && e.count ? e.data.i32[0] : 0;
}
static int md_u8(ArSession* s, const ArImageMetadata* md, uint32_t tag) {
    ArImageMetadata_const_entry e;
    memset(&e, 0, sizeof e);
    return g_ar.metadata_entry(s, md, tag, &e) == AR_SUCCESS && e.count ? e.data.u8[0] : -1;
}
static float md_f(ArSession* s, const ArImageMetadata* md, uint32_t tag) {
    ArImageMetadata_const_entry e;
    memset(&e, 0, sizeof e);
    return g_ar.metadata_entry(s, md, tag, &e) == AR_SUCCESS && e.count ? e.data.f[0] : -1.0f;
}

typedef struct CapDepth {
    uint16_t* mm;
    uint8_t* conf;
    int cap;
    int64_t last;
    // (B5) the light: its estimate object, the last one given, the cubemap's buffer
    ArLightEstimate* le;
    int64_t light_last;
    uint16_t* cube;
    int cube_cap; // texels
} CapDepth;

// (B5) A new light estimate, about one a second (the RealScan's acquire_light): the main light, the harmonics, the
// pixels' intensity and color correction, the HDR cubemap (16 x 16 half RGBA faces)
static void cap_light(VcamAr* a, ArSession* ses, ArFrame* frame, CapDepth* cd, VcamArFrame* f) {
    if (!a->light_on || !cd->le) return;
    g_ar.frame_light(ses, frame, cd->le);
    int32_t st = 0;
    g_ar.le_state(ses, cd->le, &st);
    if (st != AR_LIGHT_ESTIMATE_STATE_VALID) return;
    int64_t ts = 0;
    g_ar.le_ts(ses, cd->le, &ts);
    if (ts == cd->light_last || (cd->light_last && ts - cd->light_last < 900000000LL)) return;
    f->light_ts = ts;
    g_ar.le_dir(ses, cd->le, f->light_dir);
    g_ar.le_rgb(ses, cd->le, f->light_rgb);
    g_ar.le_sh(ses, cd->le, f->light_sh);
    g_ar.le_pixel(ses, cd->le, &f->light_pixel);
    g_ar.le_cc(ses, cd->le, f->light_cc);
    ArImage* cm[6] = { 0 };
    g_ar.le_cube(ses, cd->le, cm);
    int n = 0;
    bool ok = true;
    for (int k = 0; k < 6; k++) {
        if (!cm[k]) {
            ok = false;
            continue;
        }
        int32_t w = 0, h = 0, rs = 0, l = 0;
        const uint8_t* p = NULL;
        g_ar.image_width(ses, cm[k], &w);
        g_ar.image_height(ses, cm[k], &h);
        g_ar.image_plane(ses, cm[k], 0, &p, &l);
        g_ar.image_row(ses, cm[k], 0, &rs);
        if (k == 0) {
            n = w;
            if (n > 0 && n <= 256 && n * n * 6 > cd->cube_cap) {
                uint16_t* nb = realloc(cd->cube, (size_t)n * n * 6 * 8);
                if (nb) cd->cube = nb, cd->cube_cap = n * n * 6;
            }
        }
        if (!p || w != n || h != n || n <= 0 || n > 256 || !cd->cube || n * n * 6 > cd->cube_cap) ok = false;
        else
            for (int y = 0; y < n; y++)
                memcpy((uint8_t*)cd->cube + ((size_t)k * n * n + (size_t)y * n) * 8, p + (size_t)y * rs, (size_t)n * 8);
        g_ar.image_release(cm[k]);
    }
    f->cube_size = ok ? n : 0;
    f->cube = ok ? cd->cube : NULL;
    f->light_new = true;
    cd->light_last = ts;
}

// One new frame for the capture's callback
static void cap_frame(VcamAr* a, ArSession* ses, ArFrame* frame, ArCamera* cam, ArPose* pose, ArCameraIntrinsics* intr,
                      bool tracking, CapDepth* cd) {
    VcamArFrame f;
    memset(&f, 0, sizeof f);
    g_ar.frame_timestamp(ses, frame, &f.ts_ns);
    f.tracking = tracking;
    f.ois = f.eis = f.af_state = f.ae_state = -1;
    f.focus_d = -1;
    if (tracking) {
        float gl[16];
        g_ar.camera_pose(ses, cam, pose);
        g_ar.pose_matrix(ses, pose, gl);
        cap_view(gl, f.view);
    } else {
        int32_t fail = 0;
        g_ar.camera_fail(ses, cam, &fail);
        f.fail = fail;
    }
    int32_t iw = 0, ih = 0;
    g_ar.camera_image_intr(ses, cam, intr);
    g_ar.intr_focal(ses, intr, &f.intr[0], &f.intr[1]);
    g_ar.intr_pp(ses, intr, &f.intr[2], &f.intr[3]);
    g_ar.intr_dims(ses, intr, &iw, &ih);
    ArImageMetadata* md = NULL;
    if (g_ar.frame_metadata(ses, frame, &md) == AR_SUCCESS && md) {
        f.exposure_ns = md_i64(ses, md, ACAMERA_SENSOR_EXPOSURE_TIME);
        f.frame_ns = md_i64(ses, md, ACAMERA_SENSOR_FRAME_DURATION);
        f.skew_ns = md_i64(ses, md, ACAMERA_SENSOR_ROLLING_SHUTTER_SKEW);
        f.iso = md_i32(ses, md, ACAMERA_SENSOR_SENSITIVITY);
        f.focus_d = md_f(ses, md, ACAMERA_LENS_FOCUS_DISTANCE);
        f.ois = md_u8(ses, md, ACAMERA_LENS_OPTICAL_STABILIZATION_MODE);
        f.eis = md_u8(ses, md, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE);
        f.af_state = md_u8(ses, md, ACAMERA_CONTROL_AF_STATE);
        f.ae_state = md_u8(ses, md, ACAMERA_CONTROL_AE_STATE);
        g_ar.metadata_release(md);
    }
    ArPointCloud* pc = NULL;
    if (tracking && g_ar.frame_points(ses, frame, &pc) == AR_SUCCESS && pc) {
        int32_t np = 0;
        g_ar.points_count(ses, pc, &np);
        f.features = np;
        g_ar.points_release(pc);
    }
    // a new depth map (its own timestamp; the texture's intrinsics scaled to the map)
    ArImage* d = NULL;
    if (a->depth_on && tracking && g_ar.frame_depth(ses, frame, &d) == AR_SUCCESS && d) {
        int64_t dts = 0;
        g_ar.image_ts(ses, d, &dts);
        int32_t w = 0, h = 0, rs = 0, l = 0;
        const uint8_t* dp = NULL;
        g_ar.image_width(ses, d, &w);
        g_ar.image_height(ses, d, &h);
        g_ar.image_plane(ses, d, 0, &dp, &l);
        g_ar.image_row(ses, d, 0, &rs);
        if (dts != cd->last && w > 0 && h > 0 && dp) {
            if (w * h > cd->cap) {
                uint16_t* nm = realloc(cd->mm, (size_t)w * h * 2);
                uint8_t* nc = realloc(cd->conf, (size_t)w * h);
                if (nm) cd->mm = nm;
                if (nc) cd->conf = nc;
                if (nm && nc) cd->cap = w * h;
            }
            if (w * h <= cd->cap) {
                for (int y = 0; y < h; y++) memcpy((uint8_t*)cd->mm + (size_t)y * w * 2, dp + (size_t)y * rs, (size_t)w * 2);
                ArImage* c = NULL;
                bool has_conf = false;
                if (g_ar.frame_depth_conf(ses, frame, &c) == AR_SUCCESS && c) {
                    int32_t cw = 0, chh = 0, crs = 0, cl = 0;
                    const uint8_t* cp = NULL;
                    g_ar.image_width(ses, c, &cw);
                    g_ar.image_height(ses, c, &chh);
                    g_ar.image_plane(ses, c, 0, &cp, &cl);
                    g_ar.image_row(ses, c, 0, &crs);
                    if (cw == w && chh == h && cp) {
                        for (int y = 0; y < h; y++) memcpy(cd->conf + (size_t)y * w, cp + (size_t)y * crs, (size_t)w);
                        has_conf = true;
                    }
                    g_ar.image_release(c);
                }
                float fx, fy, cx, cy;
                int32_t tw = 0, th = 0;
                g_ar.camera_texture_intr(ses, cam, intr);
                g_ar.intr_focal(ses, intr, &fx, &fy);
                g_ar.intr_pp(ses, intr, &cx, &cy);
                g_ar.intr_dims(ses, intr, &tw, &th);
                if (tw > 0 && th > 0) {
                    float sx = (float)w / (float)tw, sy = (float)h / (float)th;
                    f.dintr[0] = fx * sx, f.dintr[1] = fy * sy, f.dintr[2] = cx * sx, f.dintr[3] = cy * sy;
                    f.depth = cd->mm, f.depth_conf = has_conf ? cd->conf : NULL, f.dw = w, f.dh = h, f.dts = dts;
                    memcpy(f.dview, f.view, sizeof f.view); // the frame's pose (the map is within a frame of it)
                    cd->last = dts;
                }
            }
        }
        g_ar.image_release(d);
    }
    if (tracking) cap_light(a, ses, frame, cd, &f);
    ArImage* im = NULL;
    if (g_ar.frame_camera_image(ses, frame, &im) == AR_SUCCESS && im) {
        int32_t ly = 0, lu = 0, lv = 0, ry = 0, ruv = 0, puv = 0;
        g_ar.image_width(ses, im, &f.w);
        g_ar.image_height(ses, im, &f.h);
        g_ar.image_plane(ses, im, 0, &f.y, &ly);
        g_ar.image_plane(ses, im, 1, &f.u, &lu);
        g_ar.image_plane(ses, im, 2, &f.v, &lv);
        g_ar.image_row(ses, im, 0, &ry);
        g_ar.image_row(ses, im, 1, &ruv);
        g_ar.image_pix(ses, im, 1, &puv);
        f.row_y = ry, f.row_uv = ruv, f.pix_uv = puv;
        if (iw > 0 && iw != f.w) { // the intrinsics' image vs the CPU image
            float sc = (float)f.w / (float)iw;
            for (int k = 0; k < 4; k++) f.intr[k] *= sc;
        }
        if (a->fn && f.w > 0 && f.y && f.u && f.v) a->fn(a->user, &f);
        g_ar.image_release(im);
    }
}

// planos.json (the RealScan's rs_ar_planes_json): the planes tracked and not subsumed; the floor = the lowest large
// upward one
static int cap_planes(ArSession* ses, const char* path) {
    ArTrackableList* list = NULL;
    g_ar.tl_create(ses, &list);
    if (!list) return -1;
    g_ar.session_trackables(ses, AR_TRACKABLE_PLANE, list);
    int32_t n = 0;
    g_ar.tl_size(ses, list, &n);
    FILE* f = fopen(path, "wb");
    if (!f) {
        g_ar.tl_destroy(list);
        return -1;
    }
    fprintf(f, "{\"planos\": [\n");
    ArPose* ps = NULL;
    const float ident[7] = { 0, 0, 0, 1, 0, 0, 0 };
    g_ar.pose_create(ses, ident, &ps);
    float floor_y = 1e9f;
    int written = 0;
    for (int pass = 0; pass < 2 && ps; pass++) {
        for (int32_t i = 0; i < n; i++) {
            ArTrackable* t = NULL;
            g_ar.tl_item(ses, list, i, &t);
            if (!t) continue;
            int32_t st = AR_TRACKING_STATE_STOPPED, ty = 0;
            g_ar.trackable_state(ses, t, &st);
            ArTrackable* sub = NULL;
            g_ar.plane_subsumed(ses, t, &sub);
            if (sub || st == AR_TRACKING_STATE_STOPPED) {
                if (sub) g_ar.trackable_release(sub);
                g_ar.trackable_release(t);
                continue;
            }
            g_ar.plane_type(ses, t, &ty);
            float m[16], ex = 0, ez = 0;
            g_ar.plane_center(ses, t, ps);
            g_ar.pose_matrix(ses, ps, m);
            g_ar.plane_ex(ses, t, &ex);
            g_ar.plane_ez(ses, t, &ez);
            if (pass == 0) {
                if (ty == AR_PLANE_HORIZONTAL_UPWARD_FACING && m[13] < floor_y && ex * ez > 0.2f) floor_y = m[13];
                g_ar.trackable_release(t);
                continue;
            }
            const char* kind = ty == AR_PLANE_VERTICAL ? "parede" : ty == AR_PLANE_HORIZONTAL_DOWNWARD_FACING ? "teto"
                             : fabsf(m[13] - floor_y) < 0.15f ? "chao" : "mesa";
            fprintf(f, "%s  {\"tipo\": \"%s\", \"pose\": [", written ? ",\n" : "", kind);
            for (int k = 0; k < 16; k++) fprintf(f, "%s%.6f", k ? ", " : "", m[k]);
            fprintf(f, "], \"extensao\": [%.4f, %.4f], \"poligono\": [", ex, ez);
            int32_t pn = 0;
            g_ar.plane_poly_size(ses, t, &pn);
            if (pn > 0 && pn < 4096) {
                float* poly = malloc(sizeof(float) * (size_t)pn);
                if (poly) {
                    g_ar.plane_poly(ses, t, poly);
                    for (int k = 0; k < pn; k++) fprintf(f, "%s%.4f", k ? ", " : "", poly[k]);
                    free(poly);
                }
            }
            fprintf(f, "]}");
            written++;
            g_ar.trackable_release(t);
        }
    }
    fprintf(f, "\n]}\n");
    fclose(f);
    if (ps) g_ar.pose_destroy(ps);
    g_ar.tl_destroy(list);
    return written;
}

static void* ar_main(void* arg) {
    VcamAr* a = arg;
    char err[200] = "";
    if (!ar_load(err, sizeof err)) {
        set_state(a, VAR_ERROR, err);
        return NULL;
    }
    bool attached = false;
    JNIEnv* env = tl_android_thread_env(&attached);
    jobject act = tl_android_activity();
    if (!env || !act) {
        set_state(a, VAR_ERROR, "JNI");
        return NULL;
    }
    // is ARCore there (the answer may take a moment)
    int32_t av = AR_AVAILABILITY_UNKNOWN_CHECKING;
    for (int i = 0; i < 100 && !a->quit; i++) {
        g_ar.checkAvailability(env, act, &av);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        if (av != AR_AVAILABILITY_UNKNOWN_CHECKING) break;
        usleep(100000);
    }
    if (av == AR_AVAILABILITY_SUPPORTED_NOT_INSTALLED || av == AR_AVAILABILITY_SUPPORTED_APK_TOO_OLD) {
        set_state(a, VAR_NEEDS_INSTALL, TR("Instale ou atualize o \"Google Play Services para RA\" (Play Store) para usar a posição."));
        tl_android_thread_env_end(attached);
        return NULL;
    }
    if (av != AR_AVAILABILITY_SUPPORTED_INSTALLED) {
        snprintf(err, sizeof err, TR("Este celular não tem o ARCore (resposta %d): só a rotação."), (int)av);
        set_state(a, VAR_ERROR, err);
        tl_android_thread_env_end(attached);
        return NULL;
    }
    if (!tl_android_camera_permission(true)) {
        for (int i = 0; i < 300 && !a->quit && !tl_android_camera_permission(false); i++) usleep(100000);
        if (!tl_android_camera_permission(false)) {
            set_state(a, VAR_ERROR, TR("Sem permissão da câmera: a posição precisa dela (só a rotação)."));
            tl_android_thread_env_end(attached);
            return NULL;
        }
    }
    // the EGL context ARCore wants (a texture for the camera's image; never drawn)
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig cfg = NULL;
    EGLint n = 0;
    const EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8,
                          EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
    const EGLint cx[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    const EGLint pb[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLContext ctx = EGL_NO_CONTEXT;
    EGLSurface surf = EGL_NO_SURFACE;
    bool gl = eglInitialize(dpy, NULL, NULL) && eglChooseConfig(dpy, ca, &cfg, 1, &n) && n > 0 &&
              (ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cx)) != EGL_NO_CONTEXT &&
              (surf = eglCreatePbufferSurface(dpy, cfg, pb)) != EGL_NO_SURFACE && eglMakeCurrent(dpy, surf, surf, ctx);
    GLuint tex = 0;
    if (gl) {
        glGenTextures(1, &tex);
        glBindTexture(0x8D65 /* GL_TEXTURE_EXTERNAL_OES */, tex);
        glTexParameteri(0x8D65, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(0x8D65, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    ArSession* ses = NULL;
    ArStatus st = gl ? g_ar.session_create(env, act, &ses) : -1;
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (!gl || st != AR_SUCCESS || !ses) {
        snprintf(err, sizeof err, TR("O ARCore não começou (%s %d): só a rotação."), gl ? "ArSession" : "EGL", (int)st);
        set_state(a, VAR_ERROR, err);
    } else {
        ArConfig* conf = NULL;
        g_ar.config_create(ses, &conf);
        if (a->capture) cap_choose_config(a, ses); // (B4) before configure (the camera config is part of it)
        if (conf) {
            if (a->capture) { // planes, depth when there, fixed focus (the focal does not breathe during a take)
                if (g_ar.config_plane_finding) g_ar.config_plane_finding(ses, conf, AR_PLANE_FINDING_MODE_HORIZONTAL_AND_VERTICAL);
                int32_t dsup = 0;
                if (a->copts.depth) g_ar.depth_supported(ses, AR_DEPTH_MODE_AUTOMATIC, &dsup);
                if (dsup) g_ar.config_depth(ses, conf, AR_DEPTH_MODE_AUTOMATIC);
                a->depth_on = dsup != 0;
                g_ar.config_focus(ses, conf, AR_FOCUS_MODE_FIXED);
            } else if (g_ar.config_plane_finding) {
                g_ar.config_plane_finding(ses, conf, AR_PLANE_FINDING_MODE_DISABLED);
            }
            // (B5) the capture estimates the light (Environmental HDR) when asked and the symbols are there
            a->light_on = a->capture && a->copts.light && g_ar.light_ok;
            if (g_ar.config_light)
                g_ar.config_light(ses, conf, a->light_on ? AR_LIGHT_ESTIMATION_MODE_ENVIRONMENTAL_HDR : AR_LIGHT_ESTIMATION_MODE_DISABLED);
            ArStatus cst = g_ar.session_configure(ses, conf);
            if (cst != AR_SUCCESS && a->light_on) { // without the light first (the RealScan's order), then without depth
                g_ar.config_light(ses, conf, AR_LIGHT_ESTIMATION_MODE_DISABLED);
                a->light_on = false;
                cst = g_ar.session_configure(ses, conf);
            }
            if (cst != AR_SUCCESS && a->capture && a->depth_on) {
                g_ar.config_depth(ses, conf, 0); // without depth, then
                a->depth_on = false;
                g_ar.session_configure(ses, conf);
            }
            g_ar.config_destroy(conf);
        }
        g_ar.session_set_texture(ses, tex);
        ArFrame* frame = NULL;
        g_ar.frame_create(ses, &frame);
        ArPose* pose = NULL;
        const float ident[7] = { 0, 0, 0, 1, 0, 0, 0 };
        g_ar.pose_create(ses, ident, &pose);
        ArCameraIntrinsics* intr = NULL;
        if (a->capture) g_ar.intr_create(ses, &intr);
        CapDepth cdep = { 0 };
        if (a->light_on) g_ar.le_create(ses, &cdep.le);
        int64_t last_ts = 0;
        st = g_ar.session_resume(ses);
        if (st != AR_SUCCESS) {
            snprintf(err, sizeof err, TR("O ARCore não começou (resume %d): só a rotação."), (int)st);
            set_state(a, VAR_ERROR, err);
        } else {
            set_state(a, VAR_LOST, TR("ARCore: mova o celular devagar para ele achar o lugar"));
            pthread_mutex_lock(&a->lock);
            a->cap_ready = a->capture;
            pthread_mutex_unlock(&a->lock);
        }
        int fails = 0;
        while (st == AR_SUCCESS && !a->quit) {
            pthread_mutex_lock(&a->lock);
            bool dirty = a->display_dirty;
            int rot = a->rot_deg / 90, w = a->w, h = a->h;
            a->display_dirty = false;
            pthread_mutex_unlock(&a->lock);
            if (dirty && w > 0 && h > 0) g_ar.session_set_display(ses, rot, w, h);
            if (g_ar.session_update(ses, frame) != AR_SUCCESS) { // paused by the system (the app in the background)
                if (++fails > 200) set_state(a, VAR_LOST, TR("ARCore parado"));
                usleep(20000);
                continue;
            }
            fails = 0;
            ArCamera* cam = NULL;
            g_ar.frame_acquire_camera(ses, frame, &cam);
            int32_t ts = AR_TRACKING_STATE_STOPPED;
            if (cam) g_ar.camera_tracking_state(ses, cam, &ts);
            if (cam && ts == AR_TRACKING_STATE_TRACKING) {
                float raw[7], q[4], p[3];
                g_ar.camera_display_pose(ses, cam, pose);
                g_ar.pose_raw(ses, pose, raw);
                vcam_ar_to_zup(raw, q, p);
                pthread_mutex_lock(&a->lock);
                memcpy(a->q, q, sizeof q);
                memcpy(a->pos, p, sizeof p);
                a->has = true;
                a->state = VAR_TRACKING;
                snprintf(a->msg, sizeof a->msg, "%s", TR("ARCore: posição e rotação"));
                pthread_mutex_unlock(&a->lock);
            } else {
                pthread_mutex_lock(&a->lock);
                a->has = false;
                a->state = VAR_LOST;
                snprintf(a->msg, sizeof a->msg, "%s", TR("ARCore: perdeu o lugar (pouca luz, coberto ou rápido demais)"));
                pthread_mutex_unlock(&a->lock);
            }
            // (B4) the capture: every new frame to the callback; the planes when asked
            if (a->capture && cam && intr) {
                int64_t fts = 0;
                g_ar.frame_timestamp(ses, frame, &fts);
                if (fts != last_ts) {
                    last_ts = fts;
                    cap_frame(a, ses, frame, cam, pose, intr, ts == AR_TRACKING_STATE_TRACKING, &cdep);
                }
            }
            if (a->planes_req == 1) {
                a->planes_n = cap_planes(ses, a->planes_path);
                a->planes_req = 2;
            }
            if (cam) g_ar.camera_release(cam);
        }
        if (a->planes_req == 1) a->planes_n = -1, a->planes_req = 2;
        if (intr) g_ar.intr_destroy(intr);
        free(cdep.mm);
        free(cdep.conf);
        free(cdep.cube);
        if (cdep.le) g_ar.le_destroy(cdep.le);
        if (pose) g_ar.pose_destroy(pose);
        if (frame) g_ar.frame_destroy(frame);
        g_ar.session_pause(ses);
        g_ar.session_destroy(ses);
    }
    if (tex) glDeleteTextures(1, &tex);
    if (gl) eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
    if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
    tl_android_thread_env_end(attached);
    return NULL;
}

VcamAr* vcam_ar_open(char* err, int err_cap) {
    VcamAr* a = calloc(1, sizeof *a);
    if (!a) return NULL;
    pthread_mutex_init(&a->lock, NULL);
    a->state = VAR_STARTING;
    snprintf(a->msg, sizeof a->msg, "%s", TR("ARCore: começando..."));
    if (pthread_create(&a->thread, NULL, ar_main, a) != 0) {
        pthread_mutex_destroy(&a->lock);
        free(a);
        if (err && err_cap) snprintf(err, (size_t)err_cap, "thread");
        return NULL;
    }
    return a;
}

void vcam_ar_close(VcamAr* a) {
    if (!a) return;
    a->quit = 1;
    pthread_join(a->thread, NULL);
    pthread_mutex_destroy(&a->lock);
    free(a);
}

int vcam_ar_state(VcamAr* a, char* msg, int cap) {
    pthread_mutex_lock(&a->lock);
    int st = a->state;
    if (msg && cap) snprintf(msg, (size_t)cap, "%s", a->msg);
    pthread_mutex_unlock(&a->lock);
    return st;
}

bool vcam_ar_read(VcamAr* a, float q[4], float pos[3]) {
    pthread_mutex_lock(&a->lock);
    bool has = a->has && a->state == VAR_TRACKING;
    if (has) {
        memcpy(q, a->q, sizeof a->q);
        memcpy(pos, a->pos, sizeof a->pos);
    }
    pthread_mutex_unlock(&a->lock);
    return has;
}

void vcam_ar_set_display(VcamAr* a, int rotation_deg, int w, int h) {
    pthread_mutex_lock(&a->lock);
    if (a->rot_deg != rotation_deg || a->w != w || a->h != h) {
        a->rot_deg = rotation_deg;
        a->w = w;
        a->h = h;
        a->display_dirty = true;
    }
    pthread_mutex_unlock(&a->lock);
}

void vcam_ar_install(void) { update_open_url("market://details?id=com.google.ar.core"); }

VcamAr* vcam_ar_open_capture(const VcamArCaptureOpts* o, VcamArFrameFn fn, void* user, char* err, int err_cap) {
    char e2[200] = "";
    if (!ar_load(e2, sizeof e2) || !g_ar.cap_ok) {
        if (err && err_cap) snprintf(err, (size_t)err_cap, "%s", e2[0] ? e2 : TR("Este ARCore não tem a imagem da câmera para gravar."));
        return NULL;
    }
    VcamAr* a = calloc(1, sizeof *a);
    if (!a) return NULL;
    pthread_mutex_init(&a->lock, NULL);
    a->state = VAR_STARTING;
    a->capture = true;
    if (o) a->copts = *o;
    a->fn = fn;
    a->user = user;
    snprintf(a->msg, sizeof a->msg, "%s", TR("ARCore: começando..."));
    if (pthread_create(&a->thread, NULL, ar_main, a) != 0) {
        pthread_mutex_destroy(&a->lock);
        free(a);
        if (err && err_cap) snprintf(err, (size_t)err_cap, "thread");
        return NULL;
    }
    return a;
}

bool vcam_ar_capture_info(VcamAr* a, int* w, int* h, int* fps, bool* depth) {
    if (!a) return false;
    pthread_mutex_lock(&a->lock);
    bool ok = a->cap_ready && a->img_w > 0;
    if (w) *w = a->img_w;
    if (h) *h = a->img_h;
    if (fps) *fps = a->img_fps;
    if (depth) *depth = a->depth_on;
    pthread_mutex_unlock(&a->lock);
    return ok;
}

int vcam_ar_write_planes(VcamAr* a, const char* path) {
    if (!a || !a->capture) return -1;
    snprintf(a->planes_path, sizeof a->planes_path, "%s", path);
    a->planes_n = 0;
    a->planes_req = 1;
    for (int i = 0; i < 200 && a->planes_req != 2; i++) usleep(10000);
    int n = a->planes_req == 2 ? a->planes_n : -1;
    a->planes_req = 0;
    return n;
}

#else // the PC

struct VcamAr {
    int unused;
};
VcamAr* vcam_ar_open(char* err, int err_cap) {
    if (err && err_cap) snprintf(err, (size_t)err_cap, "%s", TR("A posição pelo ARCore é só no celular."));
    return NULL;
}
void vcam_ar_close(VcamAr* a) { free(a); }
int vcam_ar_state(VcamAr* a, char* msg, int cap) {
    (void)a;
    if (msg && cap) msg[0] = 0;
    return VAR_ERROR;
}
bool vcam_ar_read(VcamAr* a, float q[4], float pos[3]) {
    (void)a;
    (void)q;
    (void)pos;
    return false;
}
void vcam_ar_set_display(VcamAr* a, int rotation_deg, int w, int h) {
    (void)a;
    (void)rotation_deg;
    (void)w;
    (void)h;
}
void vcam_ar_install(void) {}
VcamAr* vcam_ar_open_capture(const VcamArCaptureOpts* o, VcamArFrameFn fn, void* user, char* err, int err_cap) {
    (void)o;
    (void)fn;
    (void)user;
    if (err && err_cap) snprintf(err, (size_t)err_cap, "%s", TR("A gravação com o ARCore é só no celular."));
    return NULL;
}
bool vcam_ar_capture_info(VcamAr* a, int* w, int* h, int* fps, bool* depth) {
    (void)a;
    (void)w;
    (void)h;
    (void)fps;
    (void)depth;
    return false;
}
int vcam_ar_write_planes(VcamAr* a, const char* path) {
    (void)a;
    (void)path;
    return -1;
}

#endif
