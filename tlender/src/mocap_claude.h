// "Conferir com o Claude": key frames of a take looked at by Claude (Anthropic's API, vision) for what the body
// networks get wrong from one camera: which way the actor faces (a 3D guess turned round spins the character), how the
// trunk leans, and which parts of the body the picture shows (a limb off the picture the networks still place, a limb
// on it they lose). The networks keep the measure (where every joint is); Claude settles those questions.
//
// The frames go out downscaled (512 px on the long side, JPEG) in batches of up to 16 per request, the batches at the
// same time; the answer is JSON by a schema (structured outputs). The key: the user's (Preferences, or the
// ANTHROPIC_API_KEY environment variable); it is sent only to api.anthropic.com and never written to a log.
//
// Pure apart from net_http (WinHTTP on the PC, Java's HttpURLConnection on Android).
#ifndef TLENDER_MOCAP_CLAUDE_H
#define TLENDER_MOCAP_CLAUDE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MOCAP_CLAUDE_MODEL "claude-opus-5-5"
#define MOCAP_CLAUDE_BATCH 16

// The actor's facing (where the chest points, as the picture shows it)
enum { MCL_FACE_UNKNOWN = -1, MCL_FACE_CAMERA = 0, MCL_FACE_AWAY, MCL_FACE_IMAGE_LEFT, MCL_FACE_IMAGE_RIGHT };
// The trunk's lean
enum { MCL_LEAN_UNKNOWN = -1, MCL_LEAN_UPRIGHT = 0, MCL_LEAN_FORWARD, MCL_LEAN_BACK, MCL_LEAN_LYING };
// The parts (the actor's own left and right)
enum { MCL_HEAD = 0, MCL_TORSO, MCL_L_ARM, MCL_R_ARM, MCL_L_LEG, MCL_R_LEG, MCL_PARTS };

typedef struct MocapClaudeFrame {
    uint8_t* jpeg; // the frame downscaled (mocap_claude_frame), malloc'd
    size_t jpeg_len;
    float t;       // take seconds
} MocapClaudeFrame;

typedef struct MocapClaudeView {
    float t;
    bool ok;                 // Claude answered for this frame
    int8_t facing, lean;     // MCL_FACE_*, MCL_LEAN_*
    int8_t seen[MCL_PARTS];  // 1 on the picture, 0 not
} MocapClaudeView;

// A frame (RGBA, w x h) downscaled to at most 512 px and encoded for the request. false without memory.
bool mocap_claude_frame(const uint8_t* rgba, int w, int h, int stride, float t, MocapClaudeFrame* out);
void mocap_claude_frame_free(MocapClaudeFrame* f);

// The key: ANTHROPIC_API_KEY, else the one saved in the preferences (mocap_claude_set_key). "" when none.
const char* mocap_claude_key(void);
void mocap_claude_set_key(const char* key);

// The request body of one batch (frames first..first+n-1), malloc'd JSON (NUL-terminated); the tests read it.
char* mocap_claude_request(const MocapClaudeFrame* f, int first, int n, size_t* len);
// One answer's body into views[first..first+n-1]. false with the reason (a refusal, an API error, no JSON).
bool mocap_claude_parse(const char* body, size_t len, int first, int n, MocapClaudeView* views, char* err, size_t cap);

// The whole review: every frame, the batches at the same time. views: n. True when at least one batch answered (the
// others' frames have ok = false); err says what failed. key NULL: mocap_claude_key().
bool mocap_claude_review(const char* key, const MocapClaudeFrame* f, int n, MocapClaudeView* views, char* err, size_t cap);

#endif
