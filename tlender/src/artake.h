// A camera tracking take recorded with ARCore (B4, the RealScan's take format: copied and adapted from its
// core/rs_take.h and docs/PROTOCOLO.md, same author; the Tlender and the RealScan read the same folder). A take is a
// folder:
//   tomada.json       metadata (UTF-8): device, video, orientation, locks, warnings, IMU rates...
//   video.mp4         H.264 in frame order: video frame i <-> record i of quadros.bin
//   quadros.bin       ArTakeFrame per video frame (ARCore's pose, intrinsics, exposure, rolling shutter...)
//   imu.bin           ArTakeImu at a high rate (raw gyroscope and accelerometer, the sensor's clock)
//   profundidade.bin  optional: ArTakeDepth + u16 mm (w*h) [+ u8 confidence (w*h)] per depth map
//   planos.json       the planes ARCore found by the end ({"planos": [{"tipo", "pose" [16], "extensao", "poligono"}]})
//   luz.bin           optional (B5): ArTakeLight [+ the HDR cubemap] per light estimate (the RealScan's rs_take_light)
// Conventions: poses and intrinsics are the SENSOR's camera (the image as ARCore gives it, landscape), ARCore's world
// (meters, Y up), OpenCV camera (x right, y down, z forward), column-major 4x4 matrices. The video may be turned from
// the sensor ('rotacao' in tomada.json, degrees clockwise): artake_rot_* convert. Little-endian, packed structs.
// One file for the Wi-Fi (artake_pack): "TLTAKE\0\0", u32 version, u32 count, then per file u32 name length, name,
// u64 size, bytes.
#ifndef TLENDER_ARTAKE_H
#define TLENDER_ARTAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ARTAKE_VERSION 1
#define ARTAKE_PACK_EXT ".tltake"

enum {
    ARTAKE_TRACKING = 1, // ARCore's pose is valid on this frame
    ARTAKE_EXPOSURE = 2, // exposure / frame duration / rolling shutter skew came from the frame's metadata
    ARTAKE_DEPTH = 4,    // a new depth map came with this frame
};
enum { ARTAKE_IMU_GYRO = 0, ARTAKE_IMU_ACCEL = 1, ARTAKE_IMU_GYRO_RAW = 2, ARTAKE_IMU_ACCEL_RAW = 3 };

#pragma pack(push, 1)
typedef struct ArTakeFrame {
    uint32_t index;          // video frame (0..)
    uint32_t flags;          // ARTAKE_*
    int64_t timestamp_ns;    // the camera sensor's clock (start of the first line's exposure; the IMU's clock)
    int64_t pts_us;          // presentation time in the video (us from the first frame)
    float view[16];          // world (ARCore) -> sensor camera (OpenCV, column-major)
    float fx, fy, cx, cy;    // intrinsics of the sensor image (sensor_w x sensor_h, pixels)
    int64_t exposure_ns;
    int64_t frame_duration_ns;
    int64_t rs_skew_ns;      // rolling shutter: first -> last sensor line (0 unknown)
    int32_t iso;
    float focus_diopters;    // 0 = infinity
    uint8_t ois, eis, af_state, ae_state; // 1/0, 255 unknown; Camera2's AF/AE states
    uint16_t features;       // ARCore's tracked points seen on this frame
    uint16_t tracking_fail;  // ArTrackingFailureReason while not tracking
    float ang_speed;         // degrees/s
    float lin_speed;         // m/s
    float blur_px;           // motion blur estimate (pixels)
    float luma;              // mean brightness (0-255)
    float reserved[2];
} ArTakeFrame;               // 168 bytes

typedef struct ArTakeImu {
    int64_t t_ns;            // the sensor's clock
    uint32_t type;           // ARTAKE_IMU_*
    float v[3];              // rad/s or m/s^2, the device's axes (Android: x right, y up, z out of the screen)
} ArTakeImu;                 // 24 bytes

typedef struct ArTakeDepth {
    int64_t t_ns;
    uint32_t frame;          // the nearest video frame
    uint16_t w, h;
    float fx, fy, cx, cy;    // the map's intrinsics (w x h pixels, the sensor's field of view)
    float view[16];          // the sensor camera's pose at the map (world -> camera, OpenCV)
    uint32_t has_conf;       // 1: a u8 confidence (w*h) follows the u16 depths
} ArTakeDepth;               // 100 bytes

// luz.bin (optional; the RealScan's rs_take_light, its docs/PROTOCOLO.md section 5): ARCore's Environmental HDR
// estimate, written when it changes (~1 per second). ARCore's world (Y up).
typedef struct ArTakeLight {
    int64_t t_ns;
    uint32_t frame;          // the video frame
    uint32_t valid;          // ArLightEstimateState == VALID
    float main_dir[3];       // TOWARDS the main light (unit)
    float main_rgb[3];       // the main light's intensity (linear)
    float sh[27];            // the ambient light's order 2 spherical harmonics (9 coefficients x RGB, ARCore's basis)
    float pixel_intensity;   // the pixels' mean intensity (AMBIENT_INTENSITY)
    float color_correction[4];
    uint32_t cube_size;      // the HDR cubemap right after (6 faces +X -X +Y -Y +Z -Z, OpenGL, cube_size^2 half RGBA);
                             // 0 = none
} ArTakeLight;               // 172 bytes
#pragma pack(pop)

// tomada.json
typedef struct ArTakeInfo {
    int version;
    char name[96], created[32], device[96], app[48];
    char video[64], codec[16], encoder[64];
    int width, height;          // the video
    int sensor_w, sensor_h;     // ARCore's CPU image
    int rotation;               // degrees clockwise, sensor -> video
    char orientation[16];       // "retrato" / "paisagem"
    int sensor_orientation;
    double fps;
    int bitrate;
    int frames, dropped;
    double duration;
    char clock[16];             // "realtime": the IMU shares the camera's clock
    int focus_locked, depth, depth_maps;
    int imu_samples;
    double gyro_hz, accel_hz;
    int planes;
    char warnings[4][160];
    int warning_count;
} ArTakeInfo;

typedef struct ArTake {
    char dir[1024];
    ArTakeInfo info;
    ArTakeFrame* frames;
    int frame_count;
    int tracked;     // frames with ARCORE's pose
    int imu_count;   // records of imu.bin
    int depth_count; // maps of profundidade.bin
    int plane_count; // planes of planos.json
    int light_count; // estimates of luz.bin (B5; the RealScan's takes, the Tlender Mobile's)
} ArTake;

void artake_info_default(ArTakeInfo* in);
bool artake_write_info(const char* dir, const ArTakeInfo* in);
// A take folder: tomada.json and quadros.bin there
bool artake_is_dir(const char* dir);
// Reads tomada.json and quadros.bin (and counts the others); false with the reason in err
bool artake_read(const char* dir, ArTake* t, char* err, size_t err_cap);
void artake_free(ArTake* t);

// The video's size, intrinsics (fx fy cx cy) and camera from the sensor's (the RealScan's rs_take_rot_*)
void artake_rot_size(int rot, int sw, int sh, int* vw, int* vh);
void artake_rot_intr(int rot, int sw, int sh, const float* in, float* out);
void artake_rot_cam(int rot, double M[9]); // row-major: X_video = M X_sensor
// Frame i's video camera: world -> camera (OpenCV, row-major R, t) and its center C; false without ARCore's pose
bool artake_frame_camera(const ArTake* t, int i, double R[9], double tr[3], double C[3]);
// The video's intrinsics on frame i (fx fy cx cy, video pixels)
void artake_frame_intr(const ArTake* t, int i, float out[4]);
// The reading of the sensor (rolling shutter) on the video: seconds (median skew, 0 unknown) and the RollingAxis
float artake_rolling(const ArTake* t, int* axis);

// One file for the Wi-Fi: the take folder's files (not its subfolders); unpack makes parent/<name> (a free name) and
// gives it in out_dir
bool artake_pack(const char* dir, const char* out_file, char* err, size_t err_cap);
bool artake_unpack(const char* file, const char* parent, char* out_dir, size_t out_cap, char* err, size_t err_cap);
// The same with the limits: the whole take (its files together) and each file (0: the defaults below). A name that is
// not a plain file name on every system (a path, "..", Windows' reserved CON/NUL/COM1..., a final dot or space) or a
// limit passed refuses the pack, and the folder made for it is deleted.
#define ARTAKE_MAX_TAKE_BYTES (8ull << 30) // 8 GB
#define ARTAKE_MAX_FILE_BYTES (6ull << 30) // 6 GB (the video)
#define ARTAKE_MAX_META_BYTES (64ull << 20) // the .json files (parsed whole)
bool artake_unpack_ex(const char* file, const char* parent, uint64_t max_total, uint64_t max_file, char* out_dir,
                      size_t out_cap, char* err, size_t err_cap);
// A name a take may carry (artake_unpack_ex's check)
bool artake_safe_name(const char* name);

// --- B5: the planes, the depth maps and the light of a take ----------------------------------------------------------
enum { ARTAKE_PLANE_FLOOR, ARTAKE_PLANE_WALL, ARTAKE_PLANE_TABLE, ARTAKE_PLANE_CEILING, ARTAKE_PLANE_OTHER };
// One plane of planos.json: its pose (plane -> ARCore's world, column-major; the plane's Y axis is its normal, the
// polygon and the extent lie on its X-Z), the extent of its bounding rectangle (x, z; meters) and its polygon
// (poly_n points: x z pairs, the plane's frame; ARCore's are convex)
typedef struct ArTakePlane {
    int kind;                // ARTAKE_PLANE_*
    float pose[16];
    float ext[2];
    float* poly;             // 2 floats per point (malloc'd, NULL when empty)
    int poly_n;
} ArTakePlane;
// The planes of planos.json (malloc'd into *out); the count, 0 without the file or with none
int artake_read_planes(const char* dir, ArTakePlane** out);
void artake_planes_free(ArTakePlane* p, int n);
// The kind of a "tipo" ("chao", "parede", "mesa", "teto")
int artake_plane_kind(const char* tipo);

// One depth map of profundidade.bin: its header and the depths in meters (0 unknown), the confidence when it has one
typedef struct ArTakeDepthMap {
    ArTakeDepth h;
    float* z;                // h.w * h.h
    uint8_t* conf;           // h.w * h.h or NULL
} ArTakeDepthMap;
// The depth maps (malloc'd into *out), at most max_maps of them spread evenly over the take (0: all); the count
int artake_read_depths(const char* dir, int max_maps, ArTakeDepthMap** out);
void artake_depths_free(ArTakeDepthMap* d, int n);

// The light estimate a scene takes from luz.bin (the RealScan's choice): the last valid one with a cubemap, else the
// last valid one. *cube (malloc'd 6 * cube_size^2 * 4 halves, or NULL) gets its cubemap. False without a valid one.
bool artake_read_light(const char* dir, ArTakeLight* out, uint16_t** cube);
// How many estimates luz.bin holds (valid or not; 0 without the file)
int artake_light_count(const char* dir);

// --- The PC: a take opened as a clip ---------------------------------------------------------------------------------
struct MovieClip;
struct TrackPosePrior;
// The clip's lens from the take (the median focal of ARCore's intrinsics, the optical center, the rolling shutter)
void artake_apply_clip(const ArTake* t, struct MovieClip* c);
// The solve's pose priors (SolveSettings.pose_priors): one per frame with ARCore's pose (clip frame = index + 1),
// malloc'd into *out; the count
int artake_priors(const ArTake* t, struct TrackPosePrior** out);
// Opens a take (its folder, tomada.json or video) as a clip of the scene: the video, and with ARCore's poses the lens
// and the rolling shutter (MovieClip.artake: the solve takes the poses as priors). The clip's index; -2 when the path is
// no take (open it as a plain clip), -1 on an error. out (optional) gets the take (artake_free).
struct Scene;
int artake_open(struct Scene* s, const char* path, ArTake* out, char* err, size_t err_cap);
// The take of a clip opened from one (MovieClip.artake: the video's folder); false when it is not one
bool artake_of_clip(const struct MovieClip* c, ArTake* t);

#endif
