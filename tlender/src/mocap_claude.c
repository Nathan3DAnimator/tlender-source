// "Conferir com o Claude" (mocap_claude.h)
#include "mocap_claude.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imageout.h"
#include "io_json.h"
#include "net_http.h"
#include "platform.h"

// --- The frames ------------------------------------------------------------------------------------------------------------
bool mocap_claude_frame(const uint8_t* rgba, int w, int h, int stride, float t, MocapClaudeFrame* out) {
    memset(out, 0, sizeof *out);
    out->t = t;
    if (!rgba || w < 1 || h < 1) return false;
    int big = w > h ? w : h;
    float k = big > 512 ? 512.0f / (float)big : 1.0f;
    int ow = (int)(w * k + 0.5f), oh = (int)(h * k + 0.5f);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    uint8_t* rgb = malloc((size_t)ow * oh * 3);
    if (!rgb) return false;
    // a box filter over the source pixels each output pixel covers
    for (int y = 0; y < oh; y++) {
        int y0 = (int)(y / k), y1 = (int)((y + 1) / k);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > h) y1 = h;
        for (int x = 0; x < ow; x++) {
            int x0 = (int)(x / k), x1 = (int)((x + 1) / k);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > w) x1 = w;
            unsigned acc[3] = { 0, 0, 0 }, m = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    const uint8_t* p = rgba + (size_t)yy * stride + (size_t)xx * 4;
                    acc[0] += p[0], acc[1] += p[1], acc[2] += p[2], m++;
                }
            uint8_t* o = rgb + ((size_t)y * ow + x) * 3;
            for (int c = 0; c < 3; c++) o[c] = (uint8_t)(m ? acc[c] / m : 0);
        }
    }
    out->jpeg = jpeg_encode(rgb, ow, oh, 3, 82, &out->jpeg_len);
    free(rgb);
    return out->jpeg != NULL;
}

void mocap_claude_frame_free(MocapClaudeFrame* f) {
    if (!f) return;
    free(f->jpeg);
    f->jpeg = NULL, f->jpeg_len = 0;
}

// --- The key -----------------------------------------------------------------------------------------------------------------
static char g_key[256];
static bool g_key_read;

static void key_path(char* out, size_t cap) {
    char dir[1024] = "";
    tl_config_dir(dir, sizeof dir);
    snprintf(out, cap, "%s/claude_key.txt", dir);
}

const char* mocap_claude_key(void) {
    const char* env = getenv("ANTHROPIC_API_KEY");
    if (env && *env) return env;
    if (!g_key_read) {
        g_key_read = true;
        char path[1100];
        key_path(path, sizeof path);
        FILE* f = tl_fopen(path, "rb");
        if (f) {
            size_t n = fread(g_key, 1, sizeof g_key - 1, f);
            g_key[n] = 0;
            fclose(f);
            while (n && (g_key[n - 1] == '\n' || g_key[n - 1] == '\r' || g_key[n - 1] == ' ')) g_key[--n] = 0;
        }
    }
    return g_key;
}

void mocap_claude_set_key(const char* key) {
    snprintf(g_key, sizeof g_key, "%s", key ? key : "");
    g_key_read = true;
    char path[1100];
    key_path(path, sizeof path);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fputs(g_key, f);
    fclose(f);
}

// --- The request -------------------------------------------------------------------------------------------------------------
static const char* k_parts[MCL_PARTS] = { "head", "torso", "left_arm", "right_arm", "left_leg", "right_leg" };

static const char* k_instructions =
    "These are frames of one motion capture video of a single person, in time order. A body-tracking network already "
    "measures where the joints are; it gets three things wrong and you settle them, one answer per frame (index as "
    "given). facing: where the person's chest points as the picture shows it: camera (toward the viewer), away (back "
    "to the camera), image_left or image_right (a profile, the chest pointing to that side of the picture), unknown "
    "when the chest cannot be seen at all. lean: the trunk's posture: upright, forward, back (reclined, as in a chair "
    "leaning back), lying, or unknown. Then, for each part, true only when the picture really shows it: head; torso "
    "(both shoulders or one shoulder with a hip); left_arm and right_arm (the person's own left and right; the "
    "elbow or the forearm on the picture); left_leg and right_leg (the knee or the shin on the picture). A part "
    "hidden by the frame's edge, by furniture or by another part is false. Mirror images: a webcam may mirror the "
    "picture; judge left and right by the body itself (the person's left arm is on the same side as the person's left "
    "shoulder), not by the side of the picture.";

static void schema(JsonWriter* w) {
    jw_obj_begin(w);
    jw_kstr(w, "type", "object");
    jw_key(w, "properties");
    jw_obj_begin(w);
    jw_key(w, "frames");
    jw_obj_begin(w);
    jw_kstr(w, "type", "array");
    jw_key(w, "items");
    jw_obj_begin(w);
    jw_kstr(w, "type", "object");
    jw_key(w, "properties");
    jw_obj_begin(w);
    jw_key(w, "index");
    jw_obj_begin(w), jw_kstr(w, "type", "integer"), jw_obj_end(w);
    jw_key(w, "facing");
    jw_obj_begin(w);
    jw_kstr(w, "type", "string");
    jw_key(w, "enum");
    jw_arr_begin(w), jw_str(w, "camera"), jw_str(w, "away"), jw_str(w, "image_left"), jw_str(w, "image_right"), jw_str(w, "unknown"),
        jw_arr_end(w);
    jw_obj_end(w);
    jw_key(w, "lean");
    jw_obj_begin(w);
    jw_kstr(w, "type", "string");
    jw_key(w, "enum");
    jw_arr_begin(w), jw_str(w, "upright"), jw_str(w, "forward"), jw_str(w, "back"), jw_str(w, "lying"), jw_str(w, "unknown"), jw_arr_end(w);
    jw_obj_end(w);
    for (int p = 0; p < MCL_PARTS; p++) {
        jw_key(w, k_parts[p]);
        jw_obj_begin(w), jw_kstr(w, "type", "boolean"), jw_obj_end(w);
    }
    jw_obj_end(w); // properties
    jw_key(w, "required");
    jw_arr_begin(w);
    jw_str(w, "index"), jw_str(w, "facing"), jw_str(w, "lean");
    for (int p = 0; p < MCL_PARTS; p++) jw_str(w, k_parts[p]);
    jw_arr_end(w);
    jw_kbool(w, "additionalProperties", false);
    jw_obj_end(w); // items
    jw_obj_end(w); // frames
    jw_obj_end(w); // properties
    jw_key(w, "required");
    jw_arr_begin(w), jw_str(w, "frames"), jw_arr_end(w);
    jw_kbool(w, "additionalProperties", false);
    jw_obj_end(w);
}

char* mocap_claude_request(const MocapClaudeFrame* f, int first, int n, size_t* len) {
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "model", MOCAP_CLAUDE_MODEL);
    jw_kint(&w, "max_tokens", 16000);
    jw_kstr(&w, "fallbacks", "default"); // a refusal re-run server side (server-side-fallback-2026-07-01)
    jw_key(&w, "output_config");
    jw_obj_begin(&w);
    jw_kstr(&w, "effort", "low"); // a look at each frame: fast
    jw_key(&w, "format");
    jw_obj_begin(&w);
    jw_kstr(&w, "type", "json_schema");
    jw_key(&w, "schema");
    schema(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    jw_key(&w, "messages");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "role", "user");
    jw_key(&w, "content");
    jw_arr_begin(&w);
    for (int i = 0; i < n; i++) {
        const MocapClaudeFrame* fr = &f[first + i];
        char label[64];
        snprintf(label, sizeof label, "Frame index %d (t = %.2f s):", i, fr->t);
        jw_obj_begin(&w), jw_kstr(&w, "type", "text"), jw_kstr(&w, "text", label), jw_obj_end(&w);
        char* b64 = malloc(4 * ((fr->jpeg_len + 2) / 3) + 1);
        if (!b64) {
            w.fail = true;
            break;
        }
        http_base64(fr->jpeg, fr->jpeg_len, b64);
        jw_obj_begin(&w);
        jw_kstr(&w, "type", "image");
        jw_key(&w, "source");
        jw_obj_begin(&w);
        jw_kstr(&w, "type", "base64");
        jw_kstr(&w, "media_type", "image/jpeg");
        jw_kstr(&w, "data", b64);
        jw_obj_end(&w);
        jw_obj_end(&w);
        free(b64);
    }
    jw_obj_begin(&w), jw_kstr(&w, "type", "text"), jw_kstr(&w, "text", k_instructions), jw_obj_end(&w);
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_arr_end(&w);
    jw_obj_end(&w);
    if (w.fail) {
        jw_free(&w);
        return NULL;
    }
    *len = w.len;
    return w.buf; // the writer's buffer is NUL-terminated and ours now
}

// --- The answer --------------------------------------------------------------------------------------------------------------
static int8_t pick(const char* s, const char* const* names, int n) {
    for (int i = 0; s && i < n; i++)
        if (!strcmp(s, names[i])) return (int8_t)i;
    return -1;
}

bool mocap_claude_parse(const char* body, size_t len, int first, int n, MocapClaudeView* views, char* err, size_t cap) {
    JsonDoc doc;
    char jerr[160];
    if (!json_parse(body, len, &doc, jerr, sizeof jerr)) {
        snprintf(err, cap, "resposta ilegível (%s)", jerr);
        return false;
    }
    bool ok = false;
    const JsonValue* root = &doc.root;
    const JsonValue* e = json_get(root, "error");
    const char* stop = json_get_str(root, "stop_reason", "");
    if (e) {
        snprintf(err, cap, "%s", json_get_str(e, "message", "erro da API"));
    } else if (!strcmp(stop, "refusal")) {
        snprintf(err, cap, "o Claude recusou estes quadros");
    } else {
        const JsonValue* content = json_get(root, "content");
        const char* text = NULL;
        for (size_t i = 0; i < json_len(content) && !text; i++) {
            const JsonValue* b = json_at(content, i);
            if (!strcmp(json_get_str(b, "type", ""), "text")) text = json_get_str(b, "text", NULL);
        }
        JsonDoc ans;
        if (!text) snprintf(err, cap, "resposta sem texto");
        else if (!json_parse(text, strlen(text), &ans, jerr, sizeof jerr)) snprintf(err, cap, "JSON do Claude ilegível (%s)", jerr);
        else {
            static const char* const facing[] = { "camera", "away", "image_left", "image_right" };
            static const char* const lean[] = { "upright", "forward", "back", "lying" };
            const JsonValue* frames = json_get(&ans.root, "frames");
            for (size_t i = 0; i < json_len(frames); i++) {
                const JsonValue* fr = json_at(frames, i);
                int idx = json_get_int(fr, "index", -1);
                if (idx < 0 || idx >= n) continue;
                MocapClaudeView* v = &views[first + idx];
                v->ok = true;
                v->facing = pick(json_get_str(fr, "facing", ""), facing, 4);
                v->lean = pick(json_get_str(fr, "lean", ""), lean, 4);
                for (int p = 0; p < MCL_PARTS; p++) v->seen[p] = (int8_t)json_get_bool(fr, k_parts[p], false);
                ok = true;
            }
            if (!ok) snprintf(err, cap, "nenhum quadro na resposta");
            json_free(&ans);
        }
    }
    json_free(&doc);
    return ok;
}

// --- The review ----------------------------------------------------------------------------------------------------------------
typedef struct Batch {
    const char* key;
    const MocapClaudeFrame* f;
    int first, n;
    MocapClaudeView* views;
    bool ok;
    char err[256];
} Batch;

static int batch_run(void* arg) {
    Batch* b = arg;
    size_t len = 0;
    char* body = mocap_claude_request(b->f, b->first, b->n, &len);
    if (!body) {
        snprintf(b->err, sizeof b->err, "sem memória");
        return 0;
    }
    char headers[512];
    snprintf(headers, sizeof headers,
             "Content-Type: application/json\r\nx-api-key: %s\r\nanthropic-version: 2026-10-21\r\n"
             "anthropic-beta: server-side-fallback-2026-07-01\r\n",
             b->key);
    HttpRequest rq = { 0 };
    rq.method = "POST";
    rq.url = "https://api.anthropic.com/v1/messages";
    rq.headers = headers;
    rq.body = body, rq.body_len = len;
    rq.timeout_ms = 180000;
    HttpResponse rs;
    for (int attempt = 0; attempt < 3; attempt++) { // 429 / 5xx / no answer: again after a moment
        if (!http_request(&rq, &rs)) {
            snprintf(b->err, sizeof b->err, "sem conexão (%s)", rs.error);
            http_response_free(&rs);
            tl_sleep_seconds(1.0 + attempt);
            continue;
        }
        bool again = rs.status == 429 || rs.status == 529 || rs.status >= 500;
        if (!again) {
            b->ok = mocap_claude_parse((const char*)rs.body, rs.len, b->first, b->n, b->views, b->err, sizeof b->err);
            if (!b->ok && rs.status != 200 && !b->err[0]) snprintf(b->err, sizeof b->err, "HTTP %d", rs.status);
            http_response_free(&rs);
            break;
        }
        snprintf(b->err, sizeof b->err, "HTTP %d", rs.status);
        http_response_free(&rs);
        tl_sleep_seconds(2.0 + 2.0 * attempt);
    }
    memset(headers, 0, sizeof headers); // the key does not linger
    free(body);
    return 0;
}

bool mocap_claude_review(const char* key, const MocapClaudeFrame* f, int n, MocapClaudeView* views, char* err, size_t cap) {
    if (err && cap) err[0] = 0;
    for (int i = 0; i < n; i++) {
        memset(&views[i], 0, sizeof views[i]);
        views[i].t = f[i].t, views[i].facing = MCL_FACE_UNKNOWN, views[i].lean = MCL_LEAN_UNKNOWN;
    }
    if (!key) key = mocap_claude_key();
    if (!key || !*key) {
        snprintf(err, cap, "falta a chave da API do Claude (Preferências ou ANTHROPIC_API_KEY)");
        return false;
    }
    int nb = (n + MOCAP_CLAUDE_BATCH - 1) / MOCAP_CLAUDE_BATCH;
    Batch* b = calloc((size_t)(nb > 0 ? nb : 1), sizeof *b);
    TlThread** th = calloc((size_t)(nb > 0 ? nb : 1), sizeof *th);
    if (!b || !th) {
        free(b), free(th);
        snprintf(err, cap, "sem memória");
        return false;
    }
    for (int i = 0; i < nb; i++) {
        b[i].key = key, b[i].f = f, b[i].views = views;
        b[i].first = i * MOCAP_CLAUDE_BATCH;
        b[i].n = n - b[i].first < MOCAP_CLAUDE_BATCH ? n - b[i].first : MOCAP_CLAUDE_BATCH;
        th[i] = tl_thread_start(batch_run, &b[i]);
        if (!th[i]) batch_run(&b[i]);
    }
    int good = 0;
    for (int i = 0; i < nb; i++) {
        if (th[i]) tl_thread_join(th[i]);
        good += b[i].ok;
        if (!b[i].ok && err && !err[0]) snprintf(err, cap, "%s", b[i].err);
    }
    free(b), free(th);
    return good > 0;
}
