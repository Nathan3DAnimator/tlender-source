// B4: recording a camera tracking take with ARCore on the phone (artake.h is the format). Adapted from the RealScan's
// recorder (android/app/src/main/cpp: recorder.c, imu.c, ar_session.c; same author, copied and adapted): ARCore's
// CPU image of every frame (vcam_ar_open_capture) goes through a queue of 4 to the hardware encoder (H.264 by
// MediaCodec + MediaMuxer, the pixels turned for a portrait take), and a frame's record goes into quadros.bin when the
// frame enters the encoder (video frame i <-> record i); the gyroscope and the accelerometer at their fastest rate
// into imu.bin; ARCore's depth maps into profundidade.bin; at the end the planes (planos.json) and tomada.json.
// Takes go to takes_dir/tomada_AAAAMMDD_HHMMSS/. The PC has no ARCore: open says so and gives NULL.
#ifndef TLENDER_ARTAKE_REC_H
#define TLENDER_ARTAKE_REC_H

#include <stdbool.h>
#include <stddef.h>

typedef struct ArTakeRec ArTakeRec;

typedef struct ArTakeRecStatus {
    int ar_state;        // VcamArState
    char ar_msg[200];
    bool ready;          // the camera runs (img_w x img_h at img_fps)
    int img_w, img_h, img_fps;
    bool depth;          // ARCore's depth runs
    bool tracking;
    int features;        // ARCore's points on the last frame
    float fps;           // frames arriving per second
    float blur_px;       // motion blur estimate
    float ang_speed, lin_speed; // degrees/s, m/s
    float luma;          // 0..255
    bool recording;
    double seconds;
    int frames, dropped, depth_maps, imu_samples;
    int tracked_frames;  // of the take's frames, with ARCore's pose
    char take_dir[1024]; // the take being recorded (or the last one)
    char msg[256];       // the last problem
} ArTakeRecStatus;

ArTakeRec* artake_rec_open(const char* takes_dir, const char* device_name, char* err, size_t err_cap);
void artake_rec_close(ArTakeRec* r);
// A new take: rotation = the video's turn from the sensor (90: a portrait take on a phone whose sensor is landscape)
bool artake_rec_start(ArTakeRec* r, int rotation, char* err, size_t err_cap);
// Ends it (the encoder emptied, the planes, tomada.json); its folder in dir
bool artake_rec_stop(ArTakeRec* r, char* dir, size_t dir_cap);
void artake_rec_status(ArTakeRec* r, ArTakeRecStatus* out);

#endif
