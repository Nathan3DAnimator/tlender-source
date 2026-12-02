// Mocap by video, MC1: the phone as a camera of the PC over Wi-Fi. Tlender Mobile records in high quality on the
// phone (mocap_cam.h: Camera2 + the hardware encoder), shows the PC a live preview while it films, and when the take
// ends sends the PC the file with the time of every frame, already on the PC's clock.
//
//   PC (server)                                 phone (client)
//   listens on TCP and UDP port P               finds the PC: a UDP broadcast "TLMC?" answered by "TLMC! P name",
//                                               or the address typed (MC11: a QR code)
//                  <- HELLO (name, camera, mode, rotation)
//   PING t0 ->     (4/s, then 1/s after 10 s)   PONG t0 t1 t2 (its clock at receive and at answer)
//                  <- PREVIEW (small JPEG, its time; ~8 a second)
//   START w h fps ->                            records into a file of its own
//   STOP ->                                     ends the file
//                  <- TIMES (every frame's time on the phone's clock), FILE_BEGIN size, FILE_DATA..., FILE_END hash
// The pings give the common clock (mocap_clock.h: the quickest round trips, the offset and the drift); the frame times
// become PC times through it, so the phone's source comes into the take with sync_method MOCAP_SYNC_CLOCK.
// Several phones at once: one connection each. Messages: "TLMC" u16 type u16 0 u32 length, then the payload
// (little-endian, strings as u32 length + bytes). Nothing listens until the user starts it.
//
// The same link carries the phone as a virtual camera (vcam.h; mocap_link_vcam_start): HELLO says so (flags 1 after
// the fields above), the phone sends VCAM (its orientation, sticks, zoom and buttons, ~60 a second) and the PC answers
// VCAM_FB (the camera it moves, the lens, the take) and VCAM_IMG (what that camera films, a small JPEG, as the VCam's
// monitor: compressed on the phone's link thread of the PC, decoded on the phone's). Its server listens on MOCAP_LINK_VCAM_PORT, so it runs beside the
// mocap's; a virtual camera never records video (START skips it).
#ifndef TLENDER_MOCAP_LINK_H
#define TLENDER_MOCAP_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_clock.h"
#include "mocap_take.h"
#include "vcam.h"

#define MOCAP_LINK_PORT 39640
#define MOCAP_LINK_VCAM_PORT 39641
#define MOCAP_LINK_MAX_PHONES 8
#define MOCAP_LINK_VERSION 1

// --- The PC's side ------------------------------------------------------------------------------------------------
typedef enum MocapPhoneState {
    MOCAP_PHONE_CONNECTED = 0, // said hello, syncing the clock
    MOCAP_PHONE_READY,         // the clock is known, the preview comes
    MOCAP_PHONE_RECORDING,
    MOCAP_PHONE_SENDING,       // the file comes
    MOCAP_PHONE_DONE,          // the file is here (mocap_link_collect takes it)
    MOCAP_PHONE_ERROR,
    MOCAP_PHONE_GONE,          // disconnected
} MocapPhoneState;

typedef struct MocapPhoneInfo {
    char name[64];        // the phone's model ("SM-S918B")
    char camera[128];     // its camera's name
    char address[48];
    int state;            // MocapPhoneState
    int width, height, rotation;
    double fps;
    bool clock_valid;
    double clock_offset;  // phone - PC (s)
    double clock_error;   // s
    double clock_drift;   // ppm-ish fraction (1e-5 = 10 ppm)
    int clock_samples;
    int preview_serial;   // bumped with every preview that arrives
    double preview_rate;  // previews per second
    int frames_recorded;
    int64_t file_bytes, file_total;
    char status[160];     // the phone's last message or the error
    bool vcam;            // a virtual camera (vcam.h), not a camera filming
    int vcam_serial;      // bumped with every VCAM message
    double vcam_rate;     // VCAM messages per second
    int vcam_images;      // monitor images sent to it
    double vcam_image_kb; // the last one's size (KB)
    double vcam_image_ms; // its compression (ms, on the link thread)
    int connection;       // bumped by every connection the server takes (a phone in a slot another one left is another one)
    bool take;            // (B4) it only sends an ARCore take (mocap_link_send_take)
    char take_dir[512];   // the take it sent, unpacked (media_dir/tomadas/<name>), when it arrived
} MocapPhoneInfo;

typedef struct MocapLinkServer MocapLinkServer;

// Listens on port on every address (MOCAP_LINK_PORT normally; 0: any free port on 127.0.0.1 only, the tests). Files from the phones go into media_dir (created).
MocapLinkServer* mocap_link_server_start(int port, const char* media_dir, char* err, size_t err_cap);
// (B4) The server's limits. Zeroed (or NULL to _start_ex): no origin check, every file, the take's limits by default.
typedef struct MocapServerOpts {
    bool local_only;         // only connections (and discovery) from the local network: mocap_link_addr_is_local
    bool takes_only;         // only ARCore takes (.tltake): no videos written by this server
    uint64_t take_max_bytes; // a take's pack (the whole take); 0: ARTAKE_MAX_TAKE_BYTES
    uint64_t take_max_file;  // one file inside it; 0: ARTAKE_MAX_FILE_BYTES
} MocapServerOpts;
MocapLinkServer* mocap_link_server_start_ex(int port, const char* media_dir, const MocapServerOpts* opts, char* err,
                                            size_t err_cap);
// Loopback, private (10/8, 172.16/12, 192.168/16) and link-local (169.254/16) IPv4 addresses ("192.168.0.7")
bool mocap_link_addr_is_local(const char* ipv4);
// The connections refused for coming from outside the local network; the last one's address in last (may be NULL)
int mocap_link_server_refused(MocapLinkServer* s, char* last, size_t cap);
void mocap_link_server_stop(MocapLinkServer* s);
int mocap_link_server_port(const MocapLinkServer* s);
void mocap_link_server_set_media_dir(MocapLinkServer* s, const char* media_dir);
// The PC's addresses on the local network the phones can type ("192.168.0.10"), one per line in out
void mocap_link_local_addresses(char* out, size_t cap);
int mocap_link_phone_count(MocapLinkServer* s);
bool mocap_link_phone_info(MocapLinkServer* s, int i, MocapPhoneInfo* out);
// The phone's latest preview (top row first RGBA, malloc'd into *rgba) when newer than *serial
bool mocap_link_phone_preview(MocapLinkServer* s, int i, uint8_t** rgba, int* w, int* h, int* serial);
// Every connected phone starts recording (width x height at fps on each: the closest mode it has; 0: its best)
int mocap_link_record_start(MocapLinkServer* s, int width, int height, double fps);
// Every recording phone stops and sends its file
void mocap_link_record_stop(MocapLinkServer* s);
bool mocap_link_busy(MocapLinkServer* s); // a phone is recording or sending
// The phones' finished recordings into the take (kind PHONE, times relative to their first frame, sync_offset =
// that frame on the take clock: take time 0 = take_origin on the PC's tl_time_seconds clock, sync_scale from the
// drift). Each recording once: the count added.
int mocap_link_collect(MocapLinkServer* s, MocapTake* take, double take_origin);
// A virtual camera phone's latest input (true when phone i is one and has sent any); *serial: its message count
bool mocap_link_phone_vcam(MocapLinkServer* s, int i, VcamInput* out, int* serial);
// What the PC tells it (sent at once by the phone's link thread, then again ~8 a second)
void mocap_link_phone_vcam_feedback(MocapLinkServer* s, int i, const VcamFeedback* fb);
// The camera's image for the phone's monitor (RGBA, top row first; copied): compressed at quality (JPEG 1..100) and sent
// by the phone's link thread. False (dropped) while the previous one is still waiting to go: the network sets the pace.
bool mocap_link_phone_vcam_image(MocapLinkServer* s, int i, const uint8_t* rgba, int w, int h, int quality);

// (B4) The PC's port for the ARCore takes the phones send (its own server, beside the mocap's and the VCam's)
#define MOCAP_LINK_TAKE_PORT 39642

// --- The phone's side --------------------------------------------------------------------------------------------
// (B4) Sends an ARCore take packed in one file (artake_pack) to the PC listening on host:port, and waits for the PC to
// say it unpacked it (up to a minute). *progress: 0..100 while it goes (may be NULL); *cancel stops it. The PC's folder
// for the take, or the reason, in msg. Blocking (a thread of the UI).
bool mocap_link_send_take(const char* host, int port, const char* pack_file, const char* device_name,
                          volatile int* progress, volatile int* cancel, char* msg, size_t msg_cap);
// The tests: a phone that declares `declared` bytes for a file (ext: ARTAKE_PACK_EXT, ".mp4"...) and sends the n bytes of
// data (more, or fewer); true when the PC said it unpacked the take, its answer in msg
bool mocap_link_test_send_take_raw(const char* host, int port, const char* ext, uint64_t declared, const void* data,
                                   size_t n, char* msg, size_t msg_cap);
typedef struct MocapLinkPeer {
    char address[48];
    int port;
    char name[64];
} MocapLinkPeer;
// Looks for PCs listening on the network for up to seconds: a UDP broadcast to port (or to host when given, e.g.
// "127.0.0.1"). The count found.
int mocap_link_discover(const char* host, int port, MocapLinkPeer* out, int cap, double seconds);

typedef enum MocapClientState {
    MOCAP_CLIENT_CONNECTING = 0,
    MOCAP_CLIENT_CONNECTED,   // camera open, the preview goes
    MOCAP_CLIENT_RECORDING,
    MOCAP_CLIENT_SENDING,
    MOCAP_CLIENT_ERROR,
    MOCAP_CLIENT_CLOSED,
} MocapClientState;

typedef struct MocapLinkClient MocapLinkClient;
// Connects to the PC and serves the camera cam_id (mocap_cam.h ids; "synth:..." in the tests) with its preview at
// width x height (0: the camera's best); recordings are written in work_dir (and kept there).
MocapLinkClient* mocap_link_client_start(const char* host, int port, const char* cam_id, int width, int height,
                                         double fps, const char* work_dir, const char* device_name, char* err,
                                         size_t err_cap);
void mocap_link_client_stop(MocapLinkClient* c);
// MocapClientState, and what it is doing in words
int mocap_link_client_state(MocapLinkClient* c, char* status, size_t cap);
// The camera's latest frame on the phone's screen (mocap_cam_preview)
bool mocap_link_client_preview(MocapLinkClient* c, int max_w, uint8_t** rgba, int* w, int* h, int* serial);

// The phone as a virtual camera of the PC (no camera opened): connects, says hello as a VCam and sends the input
// given to mocap_link_client_vcam_input whenever it changes (its seq). Stopped with mocap_link_client_stop.
MocapLinkClient* mocap_link_vcam_start(const char* host, int port, const char* device_name, char* err, size_t err_cap);
void mocap_link_client_vcam_input(MocapLinkClient* c, const VcamInput* in);
// What the PC said last (false: nothing yet)
bool mocap_link_client_vcam_feedback(MocapLinkClient* c, VcamFeedback* out);
// The PC's latest monitor image, decoded (RGBA, top row first, realloc'd into *rgba) when newer than *serial
bool mocap_link_client_vcam_image(MocapLinkClient* c, uint8_t** rgba, int* w, int* h, int* serial);
// How the monitor goes: images received, per second, the last one's size and decoding time
void mocap_link_client_vcam_image_stats(MocapLinkClient* c, int* count, double* rate, double* kb, double* decode_ms);

#endif
