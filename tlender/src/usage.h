// Anonymous usage statistics (only with the user's permission): where Tlender is used, by country and state. A random
// UUID v4 made on the device (nothing from the hardware or the person) is sent with the product, the platform and the
// version in a tiny "ping" when the program opens and every 5 minutes while it is open (the "online" count). The relay
// (tools/report_relay/worker.js, POST /ping) keeps one row per UUID with the country and the state Cloudflare gives it;
// the IP is never stored. No UI here (ui_update.c draws the window, app_update.c runs the pings).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define USAGE_HEARTBEAT_S 300.0 // a ping every 5 minutes while open (the relay counts "online" for 10)

// The user's answer to the window (AppState.usage_consent). Nothing is sent unless USAGE_ALLOWED.
typedef enum UsageConsent { USAGE_UNASKED = 0, USAGE_ALLOWED = 1, USAGE_DECLINED = 2 } UsageConsent;

// A random UUID v4 ("xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx", lowercase) from the system's random generator. out: 37.
bool usage_uuid_new(char* out, size_t cap);
bool usage_uuid_valid(const char* s);
// A valid UUID stays; anything else is replaced by a new one (true: it was made now, save it).
bool usage_uuid_ensure(char* uuid, size_t cap);

// Where the pings go: <report_url>/ping with the X-Tlender-Key of endpoints.ini ("" url: nowhere). Main thread.
typedef struct UsageTarget {
    char url[512];
    char key[160];
} UsageTarget;
void usage_target_load(UsageTarget* t);

// "tlender" / "windows" on the PC, "tlender-mobile" / "android" on Tlender Mobile.
const char* usage_product(void);
const char* usage_platform(void);

// The ping's JSON (the relay's contract). Length, or 0 when something does not fit or is not valid.
size_t usage_ping_json(const char* uuid, const char* product, const char* platform, const char* version,
                       const char* event, char* out, size_t cap);
// Sends one ping (blocking: call it on a thread). The HTTP status, 0 with no answer. Never logs the answer's body.
int usage_send(const UsageTarget* t, const char* json, int timeout_ms);

// TLENDER_NO_USAGE_PING=1 or TLENDER_NO_UPDATE_CHECK=1 (the tests and the UI tests): no ping and no window.
bool usage_disabled_by_env(void);
// The window opens by itself only while the user has not answered (and not in the tests).
bool usage_should_ask(int consent, bool off);

// When to ping (pure, for the tests): "open" once per run as soon as it is allowed, then "heartbeat" every
// USAGE_HEARTBEAT_S. A failed ping is not retried sooner. Not allowed: nothing, and the next "allowed" starts again.
typedef struct UsageSchedule {
    bool opened;  // the "open" ping went in this run
    double next;  // time of the next heartbeat
} UsageSchedule;
// The event due at now ("open", "heartbeat") or NULL; when it returns one it counts it as sent (busy: a ping still in
// flight, nothing is due).
const char* usage_due(UsageSchedule* s, double now, bool allowed, bool busy);
