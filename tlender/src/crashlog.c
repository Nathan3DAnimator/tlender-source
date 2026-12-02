// Crash reports and the app's log (crashlog.h). Windows: SEH, dbghelp, minidumps. Android: signal handlers (sigaction
// on an alternate stack), the stack by _Unwind_Backtrace + dladdr, the report written with open/write.
#include "crashlog.h"

#include "i18n.h"
#include "platform.h"
#include "tlender_commit.h" // TLENDER_COMMIT, written by tools/gen_commit.cmake on every build

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TLENDER_VERSION
#define TLENDER_VERSION "(testes)"
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <fcntl.h>
#include <intrin.h>
#include <io.h>
#include <psapi.h>
#include <shellapi.h>
#include <signal.h>
#include <tlhelp32.h>
#include <time.h>
#endif
#ifndef _WIN32 // Android (Tlender Mobile): signal handlers, the report written with open/write
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/ucontext.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <sys/system_properties.h>
#endif
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Small text helpers (no allocation: they run inside a crashed process too)
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Buf {
    char* p;
    size_t n, cap;
} Buf;

static void bput(Buf* b, const char* s) {
    if (!s) return;
    size_t len = strlen(s);
    if (b->n + 1 >= b->cap) return;
    if (len > b->cap - 1 - b->n) len = b->cap - 1 - b->n;
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = 0;
}

static void bprintf(Buf* b, const char* fmt, ...) {
    if (b->n + 1 >= b->cap) return;
    va_list a;
    va_start(a, fmt);
    int w = vsnprintf(b->p + b->n, b->cap - b->n, fmt, a);
    va_end(a);
    if (w < 0) return;
    b->n += (size_t)w < b->cap - b->n ? (size_t)w : b->cap - 1 - b->n;
}

static void copy_str(char* dst, size_t cap, const char* src) {
    if (!cap) return;
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; i++) dst[i] = src[i];
    dst[i] = 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The log ring
// ---------------------------------------------------------------------------------------------------------------------

typedef struct LogLine {
    uint64_t when; // FILETIME (UTC, 100 ns) on Windows, seconds elsewhere
    uint32_t thread;
    uint8_t level;
    char text[CRASH_LOG_LINE_LEN];
} LogLine;

typedef struct ActionLine {
    uint64_t when;
    char text[CRASH_ACTION_LEN];
} ActionLine;

static LogLine g_lines[CRASH_LOG_LINES];
static ActionLine g_actions[CRASH_ACTIONS];
static volatile int32_t g_line_count, g_action_count;
static volatile int32_t g_log_lock;
static volatile int32_t g_capturing;

#ifndef _WIN32
// The wall clock in ms and the local time without localtime_r (it takes a lock: not in a signal handler). The offset
// from UTC is read once (crash_install, or the first line shown).
static long g_utc_offset;
static bool g_utc_offset_ok;
static void utc_offset_init(void) {
    time_t now = time(NULL);
    struct tm lt;
    if (localtime_r(&now, &lt)) g_utc_offset = lt.tm_gmtoff;
    g_utc_offset_ok = true;
}
static uint64_t wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
// Local date and time of a wall clock in ms (days from civil, H. Hinnant).
typedef struct CivilTime { int year, month, day, hour, minute, second, ms; } CivilTime;
static CivilTime civil_time(uint64_t ms) {
    CivilTime c;
    int64_t secs = (int64_t)(ms / 1000) + g_utc_offset;
    c.ms = (int)(ms % 1000);
    int64_t days = secs / 86400, rem = secs % 86400;
    if (rem < 0) { rem += 86400; days--; }
    c.hour = (int)(rem / 3600);
    c.minute = (int)(rem / 60 % 60);
    c.second = (int)(rem % 60);
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    unsigned doe = (unsigned)(days - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    c.day = (int)(doy - (153 * mp + 2) / 5 + 1);
    c.month = (int)(mp < 10 ? mp + 3 : mp - 9);
    c.year = (int)((int64_t)yoe + era * 400 + (c.month <= 2));
    return c;
}
static void put_digits(char* out, unsigned v, int n) {
    for (int i = n - 1; i >= 0; i--, v /= 10) out[i] = (char)('0' + v % 10);
}
// "HH:MM:SS.mmm" (out: 13 bytes at least)
static void clock_text(uint64_t ms, char* out) {
    CivilTime c = civil_time(ms);
    put_digits(out, (unsigned)c.hour, 2);
    out[2] = ':';
    put_digits(out + 3, (unsigned)c.minute, 2);
    out[5] = ':';
    put_digits(out + 6, (unsigned)c.second, 2);
    out[8] = '.';
    put_digits(out + 9, (unsigned)c.ms, 3);
    out[12] = 0;
}
// "YYYY-MM-DD_HH-MM-SS" (out: 20 bytes at least)
static void stamp_text(uint64_t ms, char* out) {
    CivilTime c = civil_time(ms);
    put_digits(out, (unsigned)c.year, 4);
    out[4] = '-';
    put_digits(out + 5, (unsigned)c.month, 2);
    out[7] = '-';
    put_digits(out + 8, (unsigned)c.day, 2);
    out[10] = '_';
    put_digits(out + 11, (unsigned)c.hour, 2);
    out[13] = '-';
    put_digits(out + 14, (unsigned)c.minute, 2);
    out[16] = '-';
    put_digits(out + 17, (unsigned)c.second, 2);
    out[19] = 0;
}
#endif

static uint64_t now_stamp(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
#else // (Mobile: it was the seconds since the app opened; the report showed "338" for the time of each line)
    return wall_ms();
#endif
}

// A spin lock; a reader inside a crashed process gives up after a while (the owner may be frozen) and reads anyway.
static bool log_lock(int tries) {
    for (int i = 0; tries < 0 || i < tries; i++) {
        if (tl_atomic_cas(&g_log_lock, 0, 1)) return true;
        if (i > 64) tl_yield();
    }
    return false;
}
static void log_unlock(void) { tl_atomic_store(&g_log_lock, 0); }

#ifdef _WIN32
static HANDLE g_console_err = NULL; // the real stderr while captured (tl_log echoes there)
#endif

#define LOG_FROM_STDOUT 0xFFFFFFFFu // the line came through the captured stdout / stderr (no thread of its own)
#define LOG_FROM_STDERR 0xFFFFFFFEu
static void log_text(TlLogLevel level, const char* text, size_t len, uint32_t thread);
static void log_file_line(uint64_t when, TlLogLevel level, uint32_t thread, const char* text, size_t len);

void tl_log_text(TlLogLevel level, const char* text, size_t len) { log_text(level, text, len, tl_thread_id()); }

static void log_text(TlLogLevel level, const char* text, size_t len, uint32_t thread) {
    if (!text) return;
    if (len == (size_t)-1) len = strlen(text);
    while (len && (text[len - 1] == '\n' || text[len - 1] == '\r')) len--;
    log_lock(-1);
    int32_t idx = g_line_count;
    LogLine* l = &g_lines[idx % CRASH_LOG_LINES];
    uint64_t when = now_stamp();
    l->when = when;
    l->thread = thread;
    l->level = (uint8_t)level;
    size_t n = len < CRASH_LOG_LINE_LEN - 1 ? len : CRASH_LOG_LINE_LEN - 1;
    if (n < len)
        while (n && ((unsigned char)text[n] & 0xC0) == 0x80) n--; // cut between UTF-8 characters, not inside one
    memcpy(l->text, text, n);
    l->text[n] = 0;
    for (size_t i = 0; i < n; i++) // one line per entry
        if (l->text[i] == '\n' || l->text[i] == '\r') l->text[i] = ' ';
    tl_atomic_store(&g_line_count, idx + 1);
    log_unlock();
    log_file_line(when, level, thread, l->text, n);
}

void tl_log(TlLogLevel level, const char* fmt, ...) {
    char buf[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    const char* s = buf;
    while (*s) { // one ring line per text line
        const char* e = strchr(s, '\n');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        tl_log_text(level, s, n);
        s += n + (e ? 1 : 0);
    }
    if (level == TL_LOG_INFO) return; // only warnings and errors reach the console
    // Shown on the console too (once: while stderr is captured its lines come back into the ring by themselves)
    static const char* const tags[] = { "", "aviso: ", "erro: " };
#ifdef _WIN32
    if (tl_atomic_load(&g_capturing)) {
        if (g_console_err) {
            char line[1100];
            int w = snprintf(line, sizeof line, "[Tlender] %s%s\n", tags[level], buf);
            DWORD wr;
            if (w > 0) WriteFile(g_console_err, line, (DWORD)(w < (int)sizeof line ? w : (int)sizeof line - 1), &wr, NULL);
        }
        return;
    }
#endif
    fprintf(stderr, "[Tlender] %s%s\n", tags[level], buf);
}

void tl_log_action(const char* fmt, ...) {
    char buf[CRASH_ACTION_LEN];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    char* nl = strchr(buf, '\n'); // a tooltip: its first line
    if (nl) *nl = 0;
    log_lock(-1);
    int32_t idx = g_action_count;
    ActionLine* l = &g_actions[idx % CRASH_ACTIONS];
    l->when = now_stamp();
    copy_str(l->text, sizeof l->text, buf);
    tl_atomic_store(&g_action_count, idx + 1);
    log_unlock();
}

static void format_clock(uint64_t when, char* out, size_t cap) {
#ifdef _WIN32
    FILETIME ft = { (DWORD)when, (DWORD)(when >> 32) }, lt;
    SYSTEMTIME st;
    FileTimeToLocalFileTime(&ft, &lt);
    FileTimeToSystemTime(&lt, &st);
    snprintf(out, cap, "%02d:%02d:%02d.%03d", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
#else
    if (!g_utc_offset_ok) utc_offset_init();
    char t[16];
    clock_text(when, t);
    copy_str(out, cap, t);
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// The log file and the debugging console (the app is a window app: no console of its own)
// ---------------------------------------------------------------------------------------------------------------------

#ifdef _WIN32
static HANDLE g_log_file = NULL;
#endif
static char g_log_path[1024];

static void log_file_line(uint64_t when, TlLogLevel level, uint32_t thread, const char* text, size_t len) {
#ifdef _WIN32
    HANDLE f = g_log_file;
    if (!f) return;
    static const char* const lv[] = { "info ", "aviso", "erro " };
    char clock[32], line[CRASH_LOG_LINE_LEN + 64], who[16];
    format_clock(when, clock, sizeof clock);
    if (thread >= LOG_FROM_STDERR) copy_str(who, sizeof who, thread == LOG_FROM_STDOUT ? "stdout" : "stderr");
    else snprintf(who, sizeof who, "t%u", thread);
    int w = snprintf(line, sizeof line, "%s %s %-7s %.*s\r\n", clock, lv[level <= 2 ? level : 0], who, (int)len, text);
    if (w <= 0) return;
    if (w >= (int)sizeof line) w = (int)sizeof line - 1;
    DWORD wr;
    WriteFile(f, line, (DWORD)w, &wr, NULL); // opened for appending: whole lines from any thread
#else
    (void)when; (void)level; (void)thread; (void)text; (void)len;
#endif
}

bool tl_log_open_file(void) {
#ifdef _WIN32
    if (g_log_file) return true;
    char dir[1024];
    if (!crash_reports_dir("logs", dir, sizeof dir)) return false;
    wchar_t wdir[1024], wpath[1100], wold[1100];
    MultiByteToWideChar(CP_UTF8, 0, dir, -1, wdir, 1024);
    swprintf(wpath, 1100, L"%ls\\tlender.log", wdir);
    swprintf(wold, 1100, L"%ls\\tlender_anterior.log", wdir);
    // The previous run's log kept once; a log another Tlender has open stays (this one writes its own)
    HANDLE h = CreateFileW(wpath, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    bool busy = false;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    else busy = GetLastError() == ERROR_SHARING_VIOLATION;
    if (!busy) MoveFileExW(wpath, wold, MOVEFILE_REPLACE_EXISTING);
    else swprintf(wpath, 1100, L"%ls\\tlender_%lu.log", wdir, (unsigned long)GetCurrentProcessId());
    h = CreateFileW(wpath, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr;
    WriteFile(h, "\xEF\xBB\xBF", 3, &wr, NULL); // UTF-8 (the Notepad shows the accents)
    WideCharToMultiByte(CP_UTF8, 0, wpath, -1, g_log_path, (int)sizeof g_log_path, NULL, NULL);
    // the lines the ring got before the file existed, then every new one
    log_lock(-1);
    int32_t total = g_line_count, n = total < CRASH_LOG_LINES ? total : CRASH_LOG_LINES;
    g_log_file = h;
    log_unlock();
    for (int32_t i = total - n; i < total; i++) {
        const LogLine* l = &g_lines[i % CRASH_LOG_LINES];
        log_file_line(l->when, (TlLogLevel)l->level, l->thread, l->text, strlen(l->text));
    }
    return true;
#else
    return false;
#endif
}

const char* tl_log_file_path(void) { return g_log_path; }

bool tl_console_open(void) {
#ifdef _WIN32
    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !AllocConsole()) return false;
    SetConsoleOutputCP(CP_UTF8); // the log is UTF-8
    HANDLE out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
    if (out == INVALID_HANDLE_VALUE) return false;
    SetStdHandle(STD_OUTPUT_HANDLE, out);
    SetStdHandle(STD_ERROR_HANDLE, out);
    return true;
#else
    return false;
#endif
}

size_t tl_log_dump(char* out, size_t cap, int max_lines) {
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    bool locked = log_lock(200000);
    int32_t total = tl_atomic_load(&g_line_count);
    int32_t n = total < CRASH_LOG_LINES ? total : CRASH_LOG_LINES;
    if (max_lines >= 0 && n > max_lines) n = max_lines;
    static const char* const lv[] = { "info ", "aviso", "erro " };
    for (int32_t i = total - n; i < total; i++) {
        const LogLine* l = &g_lines[i % CRASH_LOG_LINES];
        char clock[32];
        format_clock(l->when, clock, sizeof clock);
        if (l->thread >= LOG_FROM_STDERR)
            bprintf(&b, "%s %s %-7s %s\n", clock, lv[l->level <= 2 ? l->level : 0],
                    l->thread == LOG_FROM_STDOUT ? "stdout" : "stderr", l->text);
        else
            bprintf(&b, "%s %s t%-6u %s\n", clock, lv[l->level <= 2 ? l->level : 0], l->thread, l->text);
    }
    if (locked) log_unlock();
    return b.n;
}

size_t tl_log_actions_dump(char* out, size_t cap, int max_actions) {
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    bool locked = log_lock(200000);
    int32_t total = tl_atomic_load(&g_action_count);
    int32_t n = total < CRASH_ACTIONS ? total : CRASH_ACTIONS;
    if (max_actions >= 0 && n > max_actions) n = max_actions;
    for (int32_t i = total - n; i < total; i++) {
        const ActionLine* l = &g_actions[i % CRASH_ACTIONS];
        char clock[32];
        format_clock(l->when, clock, sizeof clock);
        bprintf(&b, "%s %s\n", clock, l->text);
    }
    if (locked) log_unlock();
    return b.n;
}

int tl_log_count(void) { return tl_atomic_load(&g_line_count); }

void tl_log_clear(void) {
    log_lock(-1);
    tl_atomic_store(&g_line_count, 0);
    tl_atomic_store(&g_action_count, 0);
    log_unlock();
}

// ---------------------------------------------------------------------------------------------------------------------
// stdout / stderr into the log
// ---------------------------------------------------------------------------------------------------------------------

#ifdef _WIN32
typedef struct StdPipe {
    HANDLE read, console;
    TlLogLevel level;
} StdPipe;
static StdPipe g_pipes[2];
static volatile int32_t g_pipe_pending; // bytes read and not yet ended by a newline (the report waits a moment)

static TlLogLevel stderr_level(const char* s, size_t n) {
    for (size_t i = 0; i + 4 < n; i++)
        if (!_strnicmp(s + i, "erro", 4) || !_strnicmp(s + i, "fail", 4) || !_strnicmp(s + i, "falh", 4) ||
            !_strnicmp(s + i, "assert", 6))
            return TL_LOG_ERROR;
    return TL_LOG_WARN;
}

static DWORD WINAPI pipe_reader(LPVOID arg) {
    StdPipe* p = arg;
    char chunk[4096], line[CRASH_LOG_LINE_LEN];
    size_t ln = 0;
    DWORD got;
    while (ReadFile(p->read, chunk, sizeof chunk, &got, NULL) && got) {
        DWORD wr;
        if (p->console) WriteFile(p->console, chunk, got, &wr, NULL);
        for (DWORD i = 0; i < got; i++) {
            char c = chunk[i];
            if (c == '\r') continue;
            if (c == '\n' || ln + 1 >= sizeof line) {
                if (ln)
                    log_text(p->level == TL_LOG_INFO ? TL_LOG_INFO : stderr_level(line, ln), line, ln,
                             p->level == TL_LOG_INFO ? LOG_FROM_STDOUT : LOG_FROM_STDERR);
                ln = 0;
                if (c == '\n') continue;
            }
            line[ln++] = c;
        }
        tl_atomic_store(&g_pipe_pending, (int32_t)ln);
    }
    return 0;
}

static bool redirect_fd(int fd, DWORD std_id, StdPipe* p, TlLogLevel level) {
    HANDLE rd, wr, cur = GetStdHandle(std_id), dup = NULL;
    if (cur && cur != INVALID_HANDLE_VALUE)
        DuplicateHandle(GetCurrentProcess(), cur, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    if (!CreatePipe(&rd, &wr, NULL, 1 << 16)) return false;
    int nfd = _open_osfhandle((intptr_t)wr, _O_TEXT | _O_WRONLY);
    if (nfd < 0) {
        CloseHandle(rd);
        CloseHandle(wr);
        return false;
    }
    FILE* fp = fd == 1 ? stdout : stderr;
    fflush(fp);
    // A window app starts with no stdout/stderr (the stream has no descriptor): it gets one first
    if (_fileno(fp) < 0) freopen("NUL", "w", fp);
    _dup2(nfd, fd);
    if (_fileno(fp) >= 0 && _fileno(fp) != fd) _dup2(nfd, _fileno(fp));
    _close(nfd);
    SetStdHandle(std_id, (HANDLE)_get_osfhandle(fd));
    p->read = rd;
    p->console = dup;
    p->level = level;
    HANDLE t = CreateThread(NULL, 64 * 1024, pipe_reader, p, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (t) CloseHandle(t);
    return true;
}
#endif

void tl_log_capture_std(void) {
#ifdef _WIN32
    if (tl_atomic_load(&g_capturing)) return;
    redirect_fd(1, STD_OUTPUT_HANDLE, &g_pipes[0], TL_LOG_INFO);
    if (redirect_fd(2, STD_ERROR_HANDLE, &g_pipes[1], TL_LOG_WARN)) g_console_err = g_pipes[1].console;
    setvbuf(stdout, NULL, _IONBF, 0); // a pipe would make stdout fully buffered: lines arrive as they are printed
    tl_atomic_store(&g_capturing, 1);
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// Folders and names
// ---------------------------------------------------------------------------------------------------------------------

void crash_native_slashes(char* path) {
#ifdef _WIN32
    for (char* c = path; *c; c++)
        if (*c == '/') *c = '\\';
#else
    (void)path;
#endif
}

static char g_base[1024];   // folder that gets crashes/ and bugReport/ (UTF-8)
static bool g_installed;
static CrashHooks g_hooks;
static char g_gpu[512] = "(desconhecida)";

void crash_timestamp(char* out, size_t cap) {
#ifdef _WIN32
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, cap, "%04d-%02d-%02d_%02d-%02d-%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
#else // (Mobile: it was the seconds since the app opened, folders named "teste_338" and the report without its date)
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    snprintf(out, cap, "%04d-%02d-%02d_%02d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min,
             lt.tm_sec);
#endif
}

#ifdef _WIN32
static int to_w(const char* s, wchar_t* out, int cap) { return MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap); }
static int to_u8(const wchar_t* s, char* out, int cap) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, out, cap, NULL, NULL);
    if (n <= 0 && cap) out[0] = 0;
    return n;
}

static bool exe_dir(char* out, size_t cap) {
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, 1024);
    if (!n || n >= 1024) return false;
    while (n && w[n - 1] != L'\\' && w[n - 1] != L'/') n--;
    if (n) w[n - 1] = 0;
    return to_u8(w, out, (int)cap) > 0;
}

static bool dir_writable(const char* dir) {
    wchar_t w[1100];
    to_w(dir, w, 1024);
    CreateDirectoryW(w, NULL);
    wcscat(w, L"\\.tlender_teste_escrita");
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
#endif

static const char* report_base(void) {
    if (!g_base[0]) {
#ifdef _WIN32
        if (!exe_dir(g_base, sizeof g_base) || !dir_writable(g_base)) {
            if (!tl_config_dir(g_base, sizeof g_base)) copy_str(g_base, sizeof g_base, ".");
        }
#else
        copy_str(g_base, sizeof g_base, ".");
#endif
    }
    return g_base;
}

bool crash_reports_dir(const char* sub, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s", report_base(), sub);
    crash_native_slashes(out);
#ifdef _WIN32
    wchar_t w[1024];
    to_w(out, w, 1024);
    CreateDirectoryW(w, NULL);
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    // (Mobile: the folder was never made and every report failed with "não foi possível gravar ./bugReport/...")
    mkdir(out, 0755);
    struct stat st;
    return stat(out, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

#ifdef _WIN32
// Creates path exclusively; INVALID_HANDLE_VALUE when it exists.
static HANDLE create_new(const char* path) {
    wchar_t w[1100];
    to_w(path, w, 1100);
    return CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
}
#endif

static void unique_name(char* out, size_t cap, const char* dir, const char* prefix, const char* stamp, int n,
                        const char* ext) {
    if (n <= 1) snprintf(out, cap, "%s/%s_%s%s", dir, prefix, stamp, ext);
    else snprintf(out, cap, "%s/%s_%s_%d%s", dir, prefix, stamp, n, ext);
    crash_native_slashes(out);
}

bool crash_create_unique(const char* dir, const char* prefix, const char* stamp, const char* ext, char* path,
                         size_t cap) {
#ifdef _WIN32
    for (int n = 1; n < 10000; n++) {
        unique_name(path, cap, dir, prefix, stamp, n, ext);
        HANDLE h = create_new(path);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return true;
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
#else // (Mobile: it always failed, nothing could be created this way)
    for (int n = 1; n < 10000; n++) {
        unique_name(path, cap, dir, prefix, stamp, n, ext);
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            close(fd);
            return true;
        }
        if (errno != EEXIST) break;
    }
#endif
    if (cap) path[0] = 0;
    return false;
}

bool crash_take_pending(char* report_path, size_t cap) {
    if (cap) report_path[0] = 0;
    char dir[1100], marker[1200];
    snprintf(dir, sizeof dir, "%s/crashes", report_base());
    snprintf(marker, sizeof marker, "%s/ultimo_crash.txt", dir);
    FILE* f = tl_fopen(marker, "rb");
    if (!f) return false;
    size_t n = fread(report_path, 1, cap ? cap - 1 : 0, f);
    fclose(f);
    if (cap) report_path[n] = 0;
    while (n && (report_path[n - 1] == '\n' || report_path[n - 1] == '\r')) report_path[--n] = 0;
    tl_remove_file(marker);
    return n > 0;
}

void crash_open_folder(const char* folder, const char* select) {
#ifdef _WIN32
    wchar_t args[2200];
    wchar_t w[1100];
    if (select && select[0]) {
        to_w(select, w, 1100);
        for (wchar_t* c = w; *c; c++)
            if (*c == L'/') *c = L'\\';
        _snwprintf(args, 2200, L"/select,\"%ls\"", w);
    } else {
        to_w(folder, w, 1100);
        for (wchar_t* c = w; *c; c++)
            if (*c == L'/') *c = L'\\';
        _snwprintf(args, 2200, L"\"%ls\"", w);
    }
    args[2199] = 0;
    if (!g_platform_synthetic_input) ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
#else
    (void)folder; (void)select;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// System information (gathered once at install: nothing slow nor allocating at crash time)
// ---------------------------------------------------------------------------------------------------------------------

static char g_sysinfo[4096];
static uint64_t g_start_tick;
static uint32_t g_main_thread;

void crash_set_gpu(const char* name, uint32_t vendor_id, uint32_t driver_version, uint32_t api_version, uint64_t vram) {
    char drv[64];
    if (vendor_id == 0x10DE) // NVIDIA: 10.8.8.6 bits
        snprintf(drv, sizeof drv, "%u.%u", (driver_version >> 22) & 0x3ff, (driver_version >> 14) & 0xff);
    else if (vendor_id == 0x8086) // Intel on Windows: 18.14 bits
        snprintf(drv, sizeof drv, "%u.%u", driver_version >> 14, driver_version & 0x3fff);
    else
        snprintf(drv, sizeof drv, "%u.%u.%u", driver_version >> 22, (driver_version >> 12) & 0x3ff, driver_version & 0xfff);
    const char* vendor = vendor_id == 0x10DE ? "NVIDIA" : vendor_id == 0x1002 ? "AMD" : vendor_id == 0x8086 ? "Intel" : "?";
    snprintf(g_gpu, sizeof g_gpu, "%s (%s, id 0x%04X), driver %s, Vulkan %u.%u.%u, VRAM %.1f GB", name ? name : "?", vendor,
             vendor_id, drv, api_version >> 22, (api_version >> 12) & 0x3ff, api_version & 0xfff,
             (double)vram / (1024.0 * 1024.0 * 1024.0));
}

#ifdef _WIN32
static void reg_string(HKEY root, const wchar_t* key, const wchar_t* name, char* out, size_t cap) {
    wchar_t w[256];
    DWORD size = sizeof w;
    if (cap) out[0] = 0;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, NULL, w, &size) == ERROR_SUCCESS) to_u8(w, out, (int)cap);
}

static DWORD reg_dword(HKEY root, const wchar_t* key, const wchar_t* name) {
    DWORD v = 0, size = sizeof v;
    RegGetValueW(root, key, name, RRF_RT_REG_DWORD, NULL, &v, &size);
    return v;
}

static void gather_sysinfo(void) {
    Buf b = { g_sysinfo, 0, sizeof g_sysinfo };
    // Windows: RtlGetVersion (GetVersionEx lies to unmanifested apps) and the registry's names
    RTL_OSVERSIONINFOW vi = { sizeof vi };
    typedef LONG(WINAPI * RtlGetVersionFn)(RTL_OSVERSIONINFOW*);
    RtlGetVersionFn rgv = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (rgv) rgv(&vi);
    const wchar_t* cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    char product[128], display[64];
    reg_string(HKEY_LOCAL_MACHINE, cv, L"ProductName", product, sizeof product);
    reg_string(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion", display, sizeof display);
    DWORD ubr = reg_dword(HKEY_LOCAL_MACHINE, cv, L"UBR");
    if (vi.dwBuildNumber >= 22000 && !strncmp(product, "Windows 10", 10)) product[9] = '1'; // the registry keeps "10"
    bprintf(&b, "- **Sistema**: %s %s (%lu.%lu.%lu.%lu)\n", product[0] ? product : "Windows", display, vi.dwMajorVersion,
            vi.dwMinorVersion, vi.dwBuildNumber, ubr);
    // CPU: the brand string
    int regs[4];
    char brand[64] = "";
    __cpuid(regs, 0x80000000);
    if ((unsigned)regs[0] >= 0x80000004u) {
        for (int i = 0; i < 3; i++) {
            __cpuid(regs, 0x80000002 + i);
            memcpy(brand + i * 16, regs, 16);
        }
        brand[48] = 0;
    }
    char* bp = brand;
    while (*bp == ' ') bp++;
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    bprintf(&b, "- **CPU**: %s, %lu threads\n", bp[0] ? bp : "?", si.dwNumberOfProcessors);
    MEMORYSTATUSEX ms = { sizeof ms };
    GlobalMemoryStatusEx(&ms);
    bprintf(&b, "- **RAM**: %.1f GB\n", (double)ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0));
    // Displays: the primary's size and DPI scale
    bprintf(&b, "- **Tela principal**: %d x %d\n", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
}
#endif

static void program_info(Buf* b) {
    bprintf(b, "- **Versão**: Tlender %s, commit `%s`", TLENDER_VERSION, TLENDER_COMMIT);
#ifdef NDEBUG
    bput(b, ", build Release");
#else
    bput(b, ", build Debug");
#endif
#ifdef _WIN32
    // The exe's link time (PE header): the build the report comes from
    HMODULE exe = GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)exe;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const char*)exe + dos->e_lfanew);
    time_t linked = (time_t)nt->FileHeader.TimeDateStamp;
    struct tm tmv;
    if (localtime_s(&tmv, &linked) == 0)
        bprintf(b, " de %04d-%02d-%02d %02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
    bprintf(b, ", MSVC %d\n", _MSC_FULL_VER);
    wchar_t w[1024];
    char u[2048];
    GetModuleFileNameW(NULL, w, 1024);
    to_u8(w, u, sizeof u);
    bprintf(b, "- **Executável**: `%s` (processo %lu)\n", u, GetCurrentProcessId());
    to_u8(GetCommandLineW(), u, sizeof u);
    bprintf(b, "- **Linha de comando**: `%s`\n", u);
    uint64_t up = (GetTickCount64() - g_start_tick) / 1000;
    if (g_start_tick) bprintf(b, "- **Tempo aberto**: %llu min %llu s\n", up / 60, up % 60);
#else
    bput(b, "\n");
#endif
}

// The app's memory (crash_set_app_memory): numbers the main loop sets now and then, only read by the reports.
static volatile uint64_t g_vram_used, g_vram_budget, g_undo_bytes;
static volatile int32_t g_undo_steps = -1; // -1: never set

void crash_set_app_memory(uint64_t vram_used, uint64_t vram_budget, int undo_steps, uint64_t undo_bytes) {
    g_vram_used = vram_used;
    g_vram_budget = vram_budget;
    g_undo_bytes = undo_bytes;
    g_undo_steps = undo_steps;
}

static void app_memory_info(Buf* b) {
    const double gb = 1024.0 * 1024.0 * 1024.0, mb = 1024.0 * 1024.0;
    uint64_t used = g_vram_used, budget = g_vram_budget;
    if (used && budget) bprintf(b, "- **VRAM**: %.2f GB em uso de %.2f GB\n", (double)used / gb, (double)budget / gb);
    else if (used) bprintf(b, "- **VRAM**: %.2f GB em uso\n", (double)used / gb);
    else bput(b, "- **VRAM**: desconhecida (o driver não informa: VK_EXT_memory_budget)\n");
    int steps = g_undo_steps;
    if (steps >= 0)
        bprintf(b, "- **Memória do desfazer**: %d passos, %.1f MB de malhas\n", steps, (double)g_undo_bytes / mb);
}

static void memory_info(Buf* b) {
    app_memory_info(b);
#ifdef _WIN32
    MEMORYSTATUSEX ms = { sizeof ms };
    GlobalMemoryStatusEx(&ms);
    PROCESS_MEMORY_COUNTERS_EX pm = { sizeof pm };
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm);
    const double gb = 1024.0 * 1024.0 * 1024.0;
    bprintf(b, "- **Memória livre**: %.2f GB de RAM (%lu%% em uso), %.2f GB de commit\n", (double)ms.ullAvailPhys / gb,
            ms.dwMemoryLoad, (double)ms.ullAvailPageFile / gb);
    bprintf(b, "- **Memória do processo**: %.2f GB (pico %.2f GB), privada %.2f GB\n", (double)pm.WorkingSetSize / gb,
            (double)pm.PeakWorkingSetSize / gb, (double)pm.PrivateUsage / gb);
    if (ms.ullAvailPhys < ms.ullTotalPhys / 20 || ms.ullAvailPageFile < 512ull * 1024 * 1024)
        bput(b, "- **Atenção**: pouca memória livre (pode ser falta de memória)\n");
#else
    (void)b;
#endif
}

#ifndef _WIN32
static size_t read_small_file(const char* path, char* buf, size_t cap);
static uint64_t proc_kb(const char* text, const char* key);
#endif

size_t crash_memory_line(char* out, size_t cap) {
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    const double gb = 1024.0 * 1024.0 * 1024.0, mb = 1024.0 * 1024.0;
#ifdef _WIN32
    MEMORYSTATUSEX ms = { sizeof ms };
    GlobalMemoryStatusEx(&ms);
    PROCESS_MEMORY_COUNTERS_EX pm = { sizeof pm };
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm);
    bprintf(&b, "privada %.2f GB, RAM do processo %.2f GB (pico %.2f GB), RAM livre %.1f GB, commit livre %.1f GB",
            (double)pm.PrivateUsage / gb, (double)pm.WorkingSetSize / gb, (double)pm.PeakWorkingSetSize / gb,
            (double)ms.ullAvailPhys / gb, (double)ms.ullAvailPageFile / gb);
#else
    static char status[4096], meminfo[2048];
    read_small_file("/proc/self/status", status, sizeof status);
    read_small_file("/proc/meminfo", meminfo, sizeof meminfo);
    bprintf(&b, "RAM do processo %llu MB (pico %llu MB), RAM livre %llu MB",
            (unsigned long long)(proc_kb(status, "VmRSS") / 1024), (unsigned long long)(proc_kb(status, "VmHWM") / 1024),
            (unsigned long long)(proc_kb(meminfo, "MemAvailable") / 1024));
#endif
    uint64_t used = g_vram_used, budget = g_vram_budget;
    if (used && budget) bprintf(&b, "; VRAM %.2f de %.2f GB", (double)used / gb, (double)budget / gb);
    else if (used) bprintf(&b, "; VRAM %.2f GB", (double)used / gb);
    else bput(&b, "; VRAM desconhecida");
    int steps = g_undo_steps;
    if (steps >= 0) bprintf(&b, "; desfazer %d passos, %.1f MB de malhas", steps, (double)g_undo_bytes / mb);
    return b.n;
}

// The app's state through its hook, guarded: the app's memory may be what broke.
static void state_info(Buf* b) {
    if (!g_hooks.state) {
        bput(b, "(sem estado do app)\n");
        return;
    }
    static char state[8192];
    state[0] = 0;
#ifdef _WIN32
    __try {
        g_hooks.state(state, sizeof state, g_hooks.user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        snprintf(state + strlen(state), sizeof state - strlen(state), "\n(falha ao ler o estado: exceção 0x%08lX)\n",
                 GetExceptionCode());
    }
#else
    g_hooks.state(state, sizeof state, g_hooks.user);
#endif
    bput(b, state);
    if (b->n && b->p[b->n - 1] != '\n') bput(b, "\n");
}

size_t crash_context_markdown(char* out, size_t cap, unsigned sections) {
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    if (sections & CRASH_CTX_SYSTEM) {
        bput(&b, "## Programa e sistema\n\n");
        program_info(&b);
        bput(&b, g_sysinfo);
        bprintf(&b, "- **GPU**: %s\n", g_gpu);
        memory_info(&b);
        bput(&b, "\n");
    }
    if (sections & CRASH_CTX_STATE) {
        bput(&b, "## Estado do app\n\n");
        state_info(&b);
        bput(&b, "\n");
    }
    if (sections & CRASH_CTX_ACTIONS) {
        static char actions[CRASH_ACTIONS * (CRASH_ACTION_LEN + 24)];
        tl_log_actions_dump(actions, sizeof actions, 50);
        bput(&b, "## Últimas ações (da mais antiga à mais nova)\n\n```text\n");
        bput(&b, actions[0] ? actions : "(nenhuma)\n");
        bput(&b, "```\n\n");
    }
    if (sections & CRASH_CTX_LOG) {
        static char log[CRASH_LOG_LINES * (CRASH_LOG_LINE_LEN + 32)];
        tl_log_dump(log, sizeof log, 200);
        bput(&b, "## Log (últimas 200 linhas)\n\n```text\n");
        bput(&b, log[0] ? log : "(vazio)\n");
        bput(&b, "```\n\n");
        if (g_log_path[0]) bprintf(&b, "O log inteiro desta sessão: `%s`\n\n", g_log_path);
    }
    return b.n;
}

void crash_set_hooks(const CrashHooks* hooks) {
    if (hooks) g_hooks = *hooks;
    else memset(&g_hooks, 0, sizeof g_hooks);
}

bool crash_installed(void) { return g_installed; }

// ---------------------------------------------------------------------------------------------------------------------
// The report (Windows)
// ---------------------------------------------------------------------------------------------------------------------

#ifdef _WIN32

#define MAX_THREADS 256
#define MAX_FRAMES 64
#define MAX_CRASH_FRAMES 256

typedef struct ThreadStack {
    DWORD id;
    HANDLE handle;
    int count;
    bool ok;
    DWORD64 frames[MAX_FRAMES];
} ThreadStack;

typedef struct CrashRequest {
    const char* kind;
    char message[2048];
    DWORD thread;
    DWORD code;
    bool has_exception;
    EXCEPTION_RECORD record;
    EXCEPTION_POINTERS pointers;
} CrashRequest;

static CrashConfig g_cfg;
static CrashRequest g_req;
static __declspec(align(16)) CONTEXT g_ctx;
static __declspec(align(16)) CONTEXT g_walk;
static DWORD64 g_crash_frames[MAX_CRASH_FRAMES];
static int g_crash_frame_count;
static ThreadStack g_threads[MAX_THREADS];
static int g_thread_count;
static HANDLE g_ev_request, g_ev_done, g_writer;
static DWORD g_writer_id;
static volatile LONG g_crashing;
static volatile LONG g_phase; // writer progress (the crashed thread stops waiting on a hung emergency save)
static volatile ULONGLONG g_phase_start;
static LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter;
static char g_crash_dir[1024];
enum { PHASE_IDLE, PHASE_WRITING, PHASE_SAVING, PHASE_DIALOG, PHASE_DONE };

// File output through WriteFile and a static buffer (no CRT FILE, no heap)
typedef struct Out {
    HANDLE h;
    char buf[16384];
    size_t n;
} Out;
static Out g_out;

static void out_flush(Out* o) {
    DWORD w;
    if (o->n && o->h != INVALID_HANDLE_VALUE) WriteFile(o->h, o->buf, (DWORD)o->n, &w, NULL);
    o->n = 0;
}
static void out_write(Out* o, const char* s, size_t len) {
    while (len) {
        size_t room = sizeof o->buf - o->n;
        if (!room) {
            out_flush(o);
            continue;
        }
        size_t k = len < room ? len : room;
        memcpy(o->buf + o->n, s, k);
        o->n += k;
        s += k;
        len -= k;
    }
}
static void out_puts(Out* o, const char* s) { out_write(o, s, strlen(s)); }
static void out_printf(Out* o, const char* fmt, ...) {
    char line[2048];
    va_list a;
    va_start(a, fmt);
    int w = vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    if (w > 0) out_write(o, line, (size_t)w < sizeof line ? (size_t)w : sizeof line - 1);
}

// --- Unwinding (RtlVirtualUnwind: no heap, safe while other threads are suspended) ---
static int unwind_stack(CONTEXT* c, DWORD64* out, int max) {
    int n = 0;
    __try {
        while (n < max) {
            DWORD64 pc = c->Rip, sp = c->Rsp;
            if (!pc) break;
            out[n++] = pc;
            DWORD64 base = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &base, NULL);
            if (fn) {
                PVOID handler_data = NULL;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, fn, c, &handler_data, &frame, NULL);
            } else { // leaf function: the return address is on top of the stack
                c->Rip = *(DWORD64*)c->Rsp;
                c->Rsp += 8;
            }
            if (c->Rsp < sp || (c->Rip == pc && c->Rsp == sp)) break; // no progress: a broken stack
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

// The other threads: suspended one at a time while their registers and frames are read (no allocation meanwhile).
static void collect_threads(void) {
    g_thread_count = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te = { sizeof te };
    DWORD pid = GetCurrentProcessId();
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == g_writer_id || te.th32ThreadID == g_req.thread) continue;
            if (g_thread_count >= MAX_THREADS) break;
            ThreadStack* t = &g_threads[g_thread_count++];
            memset(t, 0, sizeof *t);
            t->id = te.th32ThreadID;
            t->handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE,
                                   t->id);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    for (int i = 0; i < g_thread_count; i++) {
        ThreadStack* t = &g_threads[i];
        if (!t->handle) continue;
        if (SuspendThread(t->handle) == (DWORD)-1) continue;
        memset(&g_walk, 0, sizeof g_walk);
        g_walk.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(t->handle, &g_walk)) {
            t->count = unwind_stack(&g_walk, t->frames, MAX_FRAMES);
            t->ok = true;
        }
        ResumeThread(t->handle);
    }
}

// --- Symbols ---
static bool g_sym_ok;

static void sym_init(void) {
    static volatile LONG done; // once per process: the hang watchdog may have loaded them (a second SymInitialize fails)
    if (InterlockedCompareExchange(&done, 1, 0) != 0) return;
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS |
                  SYMOPT_NO_PROMPTS);
    wchar_t exe[1024];
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);
    while (n && exe[n - 1] != L'\\') n--;
    if (n) exe[n - 1] = 0;
    g_sym_ok = SymInitializeW(GetCurrentProcess(), exe, TRUE) != FALSE;
}

// "src/mesh.c" from the full path the .pdb keeps
static const char* short_source(const char* path) {
    static const char* const roots[] = { "\\src\\", "\\tests\\", "\\external\\", "/src/", "/tests/", "/external/" };
    const char* best = NULL;
    for (int i = 0; i < 6; i++) {
        const char* p = path, *hit;
        while ((hit = strstr(p, roots[i])) != NULL) {
            best = hit + 1 > best ? hit + 1 : best;
            p = hit + 1;
        }
    }
    return best ? best : path;
}

static void module_of(DWORD64 addr, char* name, size_t cap, DWORD64* base) {
    HMODULE m = NULL;
    *base = 0;
    if (cap) name[0] = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(uintptr_t)addr, &m) && m) {
        wchar_t w[1024];
        DWORD n = GetModuleFileNameW(m, w, 1024);
        const wchar_t* b = w + n;
        while (b > w && b[-1] != L'\\') b--;
        to_u8(b, name, (int)cap);
        *base = (DWORD64)(uintptr_t)m;
    } else {
        copy_str(name, cap, "?");
    }
}

// One frame as text: "função + 0x1a  src/mesh.c:123  [tlender.exe+0x1234]". A return address is looked up one byte
// back (the call, not the next statement).
static void describe_frame(DWORD64 addr, bool is_return, char* out, size_t cap) {
    char mod[256];
    DWORD64 base;
    module_of(addr, mod, sizeof mod, &base);
    DWORD64 look = is_return && addr ? addr - 1 : addr;
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    bool named = false;
    if (g_sym_ok) {
        __try {
            char storage[sizeof(SYMBOL_INFOW) + 512 * sizeof(wchar_t)];
            SYMBOL_INFOW* sym = (SYMBOL_INFOW*)storage;
            memset(sym, 0, sizeof(SYMBOL_INFOW));
            sym->SizeOfStruct = sizeof(SYMBOL_INFOW);
            sym->MaxNameLen = 511;
            DWORD64 disp = 0;
            if (SymFromAddrW(GetCurrentProcess(), look, &disp, sym)) {
                char name[1024];
                to_u8(sym->Name, name, sizeof name);
                bprintf(&b, "%s + 0x%llx", name, (unsigned long long)(addr - sym->Address));
                named = true;
            }
            IMAGEHLP_LINEW64 line = { sizeof line };
            DWORD ldisp = 0;
            if (SymGetLineFromAddrW64(GetCurrentProcess(), look, &ldisp, &line) && line.FileName) {
                char file[1024];
                to_u8(line.FileName, file, sizeof file);
                char* f = (char*)short_source(file);
                for (char* c = f; *c; c++)
                    if (*c == '\\') *c = '/';
                bprintf(&b, "  %s:%lu", f, line.LineNumber);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    if (!named) bput(&b, "?");
    bprintf(&b, "  [%s+0x%llx]", mod, (unsigned long long)(addr - base));
}

static void write_frames(Out* o, const DWORD64* frames, int count, int max_shown) {
    out_puts(o, "```text\n");
    int shown = 0;
    for (int i = 0; i < count && shown < max_shown; i++) {
        int run = 1; // a recursion (stack overflow): equal consecutive frames shown once
        while (i + run < count && frames[i + run] == frames[i]) run++;
        char line[1600];
        describe_frame(frames[i], i > 0, line, sizeof line);
        if (run > 1) out_printf(o, "#%-3d %s   (repetido %d vezes)\n", i, line, run);
        else out_printf(o, "#%-3d %s\n", i, line);
        i += run - 1;
        shown++;
    }
    if (count == 0) out_puts(o, "(pilha indisponível)\n");
    else if (count >= MAX_CRASH_FRAMES) out_puts(o, "(... a pilha continua: os primeiros quadros acima)\n");
    out_puts(o, "```\n\n");
}

static void thread_name(HANDLE h, char* out, size_t cap) {
    if (cap) out[0] = 0;
    typedef HRESULT(WINAPI * GetDescFn)(HANDLE, PWSTR*);
    static GetDescFn fn;
    if (!fn) fn = (GetDescFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription");
    PWSTR w = NULL;
    if (fn && h && SUCCEEDED(fn(h, &w)) && w) {
        to_u8(w, out, (int)cap);
        LocalFree(w);
    }
}

// --- What the exception was ---
static const char* exception_name(DWORD code, const char** ident) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: *ident = "EXCEPTION_ACCESS_VIOLATION"; return "Violação de acesso";
    case EXCEPTION_STACK_OVERFLOW: *ident = "EXCEPTION_STACK_OVERFLOW"; return "Estouro de pilha (recursão sem fim?)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: *ident = "EXCEPTION_INT_DIVIDE_BY_ZERO"; return "Divisão inteira por zero";
    case EXCEPTION_INT_OVERFLOW: *ident = "EXCEPTION_INT_OVERFLOW"; return "Estouro inteiro";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: *ident = "EXCEPTION_FLT_DIVIDE_BY_ZERO"; return "Divisão de ponto flutuante por zero";
    case EXCEPTION_FLT_INVALID_OPERATION: *ident = "EXCEPTION_FLT_INVALID_OPERATION"; return "Operação de ponto flutuante inválida";
    case EXCEPTION_ILLEGAL_INSTRUCTION: *ident = "EXCEPTION_ILLEGAL_INSTRUCTION"; return "Instrução ilegal";
    case EXCEPTION_PRIV_INSTRUCTION: *ident = "EXCEPTION_PRIV_INSTRUCTION"; return "Instrução privilegiada";
    case EXCEPTION_IN_PAGE_ERROR: *ident = "EXCEPTION_IN_PAGE_ERROR"; return "Erro de página (arquivo mapeado ou disco)";
    case EXCEPTION_DATATYPE_MISALIGNMENT: *ident = "EXCEPTION_DATATYPE_MISALIGNMENT"; return "Dado desalinhado";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: *ident = "EXCEPTION_ARRAY_BOUNDS_EXCEEDED"; return "Índice fora do array";
    case EXCEPTION_BREAKPOINT: *ident = "EXCEPTION_BREAKPOINT"; return "Ponto de parada (__debugbreak)";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: *ident = "EXCEPTION_NONCONTINUABLE_EXCEPTION"; return "Exceção não continuável";
    case EXCEPTION_INVALID_HANDLE: *ident = "EXCEPTION_INVALID_HANDLE"; return "Handle inválido";
    case 0xC0000374: *ident = "STATUS_HEAP_CORRUPTION"; return "Heap corrompido (escrita fora de um bloco, free duplo)";
    case 0xC0000409: *ident = "STATUS_STACK_BUFFER_OVERRUN"; return "Buffer da pilha estourado";
    case 0xC0000017: *ident = "STATUS_NO_MEMORY"; return "Falta de memória";
    case 0xE06D7363: *ident = "EXCEPTION_MSVC_CPP"; return "Exceção C++ não tratada";
    case 0x40000015: *ident = "STATUS_FATAL_APP_EXIT"; return "Erro fatal";
    default: *ident = "?"; return "Exceção";
    }
}

// "std::bad_alloc" from ".?AVbad_alloc@std@@"
static void demangle_type(const char* dec, char* out, size_t cap) {
    if (!strncmp(dec, ".?AV", 4) || !strncmp(dec, ".?AU", 4)) dec += 4;
    char parts[8][128];
    int np = 0;
    while (*dec && *dec != '@' && np < 8) {
        int k = 0;
        while (*dec && *dec != '@' && k < 127) parts[np][k++] = *dec++;
        parts[np++][k] = 0;
        if (*dec == '@') dec++;
    }
    Buf b = { out, 0, cap };
    if (cap) out[0] = 0;
    for (int i = np - 1; i >= 0; i--) {
        bput(&b, parts[i]);
        if (i) bput(&b, "::");
    }
}

// An MSVC C++ exception: its type (ThrowInfo) and, for std::exception, what().
static void cxx_exception_info(const EXCEPTION_RECORD* r, char* out, size_t cap) {
    if (cap) out[0] = 0;
    if (r->NumberParameters < 4 || r->ExceptionInformation[0] != 0x19930520) return;
    __try {
        const char* base = (const char*)r->ExceptionInformation[3];
        const int* throw_info = (const int*)r->ExceptionInformation[2];
        const int* catchables = (const int*)(base + throw_info[3]);
        int count = catchables[0];
        bool is_std = false;
        char type[256] = "";
        for (int i = 0; i < count && i < 16; i++) {
            const int* ct = (const int*)(base + catchables[1 + i]);
            const char* name = base + ct[1] + 16; // TypeDescriptor: vftable, spare, name
            if (i == 0) demangle_type(name, type, sizeof type);
            if (!strcmp(name, ".?AVexception@std@@")) is_std = true;
        }
        Buf b = { out, 0, cap };
        bprintf(&b, "tipo `%s`", type[0] ? type : "?");
        if (is_std) { // std::exception: vptr, then __std_exception_data { const char* what; bool free; }
            const char* what = *(const char* const*)((const char*)r->ExceptionInformation[1] + sizeof(void*));
            if (what) bprintf(&b, ", what(): \"%.400s\"", what);
        }
        if (strstr(type, "bad_alloc")) bput(&b, " (falta de memória)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void write_registers(Out* o, const CONTEXT* c) {
    out_printf(o, "```text\nRIP %016llX  RSP %016llX  RBP %016llX  EFLAGS %08lX\n", c->Rip, c->Rsp, c->Rbp, c->EFlags);
    out_printf(o, "RAX %016llX  RBX %016llX  RCX %016llX  RDX %016llX\n", c->Rax, c->Rbx, c->Rcx, c->Rdx);
    out_printf(o, "RSI %016llX  RDI %016llX  R8  %016llX  R9  %016llX\n", c->Rsi, c->Rdi, c->R8, c->R9);
    out_printf(o, "R10 %016llX  R11 %016llX  R12 %016llX  R13 %016llX\n", c->R10, c->R11, c->R12, c->R13);
    out_printf(o, "R14 %016llX  R15 %016llX\n```\n\n", c->R14, c->R15);
}

static void write_modules(Out* o) {
    HMODULE mods[512];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    int n = (int)(need / sizeof(HMODULE));
    if (n > 512) n = 512;
    out_puts(o, "## Módulos carregados\n\n```text\n");
    for (int i = 0; i < n; i++) {
        MODULEINFO mi;
        wchar_t w[1024];
        char u[2048];
        if (!K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof mi)) continue;
        GetModuleFileNameW(mods[i], w, 1024);
        to_u8(w, u, sizeof u);
        out_printf(o, "%016llX %9lu KB  %s\n", (unsigned long long)(uintptr_t)mi.lpBaseOfDll, mi.SizeOfImage / 1024, u);
    }
    out_puts(o, "```\n\n");
}

static bool write_minidump(HANDLE h) {
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId = g_req.thread;
    mei.ExceptionPointers = &g_req.pointers;
    mei.ClientPointers = FALSE;
    MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                         MiniDumpWithUnloadedModules | MiniDumpScanMemory);
    BOOL ok = FALSE;
    __try {
        ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, type, &mei, NULL, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = FALSE;
    }
    return ok != FALSE;
}

static void set_phase(LONG p) {
    g_phase_start = GetTickCount64();
    InterlockedExchange(&g_phase, p);
}

static const char* file_part(const char* path) {
    const char* s = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') s = c + 1;
    return s;
}

// Opens <crashes>/Tlender_crash_<stamp>[_n].txt and the .dmp of the same name, both created new.
static bool open_report_files(char* txt, char* dmp, char* stem, size_t cap, HANDLE* ht, HANDLE* hd) {
    char stamp[64];
    crash_timestamp(stamp, sizeof stamp);
    for (int pass = 0; pass < 2; pass++) {
        const char* dir = g_crash_dir;
        char tmp[1024];
        if (pass == 1) { // the folder went away or became read-only: %TEMP%
            wchar_t w[MAX_PATH];
            GetTempPathW(MAX_PATH, w);
            to_u8(w, tmp, sizeof tmp);
            size_t l = strlen(tmp);
            if (l && (tmp[l - 1] == '\\' || tmp[l - 1] == '/')) tmp[l - 1] = 0;
            dir = tmp;
        }
        for (int n = 1; n < 10000; n++) {
            unique_name(txt, cap, dir, "Tlender_crash", stamp, n, ".txt");
            unique_name(dmp, cap, dir, "Tlender_crash", stamp, n, ".dmp");
            *ht = create_new(txt);
            if (*ht == INVALID_HANDLE_VALUE) {
                DWORD e = GetLastError();
                if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) continue;
                break; // the folder can't be written
            }
            *hd = g_cfg.minidump ? create_new(dmp) : INVALID_HANDLE_VALUE;
            if (g_cfg.minidump && *hd == INVALID_HANDLE_VALUE) { // a .dmp of that name exists: next number
                CloseHandle(*ht);
                wchar_t w[1100];
                to_w(txt, w, 1100);
                DeleteFileW(w);
                continue;
            }
            copy_str(stem, cap, txt);
            stem[strlen(stem) - 4] = 0;
            return true;
        }
    }
    return false;
}

static void write_report(void) {
    set_phase(PHASE_WRITING);
    static char txt[1100], dmp[1100], stem[1100];
    HANDLE ht = INVALID_HANDLE_VALUE, hd = INVALID_HANDLE_VALUE;
    // 1. The other threads' stacks first: suspending them while nothing here allocates
    __try {
        collect_threads();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    // The crashed thread's own frames, from its context
    memcpy(&g_walk, &g_ctx, sizeof g_walk);
    g_crash_frame_count = unwind_stack(&g_walk, g_crash_frames, MAX_CRASH_FRAMES);
    if (!open_report_files(txt, dmp, stem, sizeof txt, &ht, &hd)) return;
    // The marker the app finds at its next start (its own file: the report is never overwritten)
    {
        char marker[1200];
        snprintf(marker, sizeof marker, "%s/ultimo_crash.txt", g_crash_dir);
        wchar_t w[1200];
        to_w(marker, w, 1200);
        HANDLE hm = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hm != INVALID_HANDLE_VALUE) {
            DWORD wr;
            WriteFile(hm, txt, (DWORD)strlen(txt), &wr, NULL);
            CloseHandle(hm);
        }
    }
    // Lines still in the stdout/stderr pipes (an assert message printed just before abort)
    for (int i = 0; i < 20 && tl_atomic_load(&g_capturing); i++) Sleep(5);
    __try {
        sym_init();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_sym_ok = false;
    }

    Out* o = &g_out;
    o->h = ht;
    o->n = 0;
    char stamp[64];
    crash_timestamp(stamp, sizeof stamp);
    stamp[10] = ' ';
    stamp[13] = stamp[16] = ':';
    out_puts(o, "# Tlender: relatório de crash\n\n");
    out_puts(o, "> Para corrigir: \"Onde\" e \"Pilha da thread que travou\" dizem a função e a linha; \"Últimas ações\" e "
                "\"Log\" dizem o que o usuário fazia. O `.dmp` de mesmo nome abre no Visual Studio ou no WinDbg com o "
                "`tlender.pdb` da mesma build (variáveis e memória).\n\n");
    // --- Summary ---
    __try {
        const char* ident = "";
        const char* name = g_req.kind ? g_req.kind : exception_name(g_req.code, &ident);
        out_printf(o, "- **Quando**: %s\n", stamp);
        if (g_req.has_exception) {
            exception_name(g_req.code, &ident);
            out_printf(o, "- **Tipo**: %s (%s, 0x%08lX)\n", name, ident, g_req.code);
            if (g_req.code == EXCEPTION_ACCESS_VIOLATION || g_req.code == EXCEPTION_IN_PAGE_ERROR) {
                ULONG_PTR rw = g_req.record.NumberParameters > 0 ? g_req.record.ExceptionInformation[0] : 0;
                ULONG_PTR at = g_req.record.NumberParameters > 1 ? g_req.record.ExceptionInformation[1] : 0;
                const char* what = rw == 0 ? "leitura" : rw == 1 ? "escrita" : rw == 8 ? "execução" : "acesso";
                out_printf(o, "- **Acesso**: %s no endereço 0x%016llX%s\n", what, (unsigned long long)at,
                           at < 0x10000 ? " (ponteiro nulo + deslocamento)" : "");
            }
            if (g_req.code == 0xE06D7363) {
                char cxx[600];
                cxx_exception_info(&g_req.record, cxx, sizeof cxx);
                if (cxx[0]) out_printf(o, "- **Exceção C++**: %s\n", cxx);
            }
        } else {
            out_printf(o, "- **Tipo**: %s\n", name);
        }
        if (g_req.message[0]) out_printf(o, "- **Mensagem**: %s\n", g_req.message);
        DWORD64 at = g_req.has_exception ? (DWORD64)(uintptr_t)g_req.record.ExceptionAddress : g_ctx.Rip;
        char where[1600], own[1600];
        describe_frame(at, false, where, sizeof where);
        // The first frame in Tlender's own code: for a report from code (abort, assert) the one past the handlers;
        // for an exception in a system or driver module, the caller in Tlender, on a line of its own.
        DWORD64 exe_base = (DWORD64)(uintptr_t)GetModuleHandleW(NULL);
        own[0] = 0;
        for (int i = 0; i < g_crash_frame_count; i++) {
            char mod[256];
            DWORD64 base;
            module_of(g_crash_frames[i], mod, sizeof mod, &base);
            if (base != exe_base) continue;
            describe_frame(g_crash_frames[i], i > 0, own, sizeof own);
            if (!g_req.has_exception &&
                (strstr(own, "crashlog.c") || strstr(own, "crash_now") || strstr(own, "crash_fatal") ||
                 strstr(own, "on_abort") || strstr(own, "tl_imgui_assert_fail") || strstr(own, "vk_check"))) {
                own[0] = 0;
                continue;
            }
            break;
        }
        if (!g_req.has_exception && own[0]) {
            out_printf(o, "- **Onde**: `%s`\n", own);
        } else {
            out_printf(o, "- **Onde**: `%s`\n", where);
            if (own[0] && strcmp(own, where)) out_printf(o, "- **No código do Tlender**: `%s`\n", own);
        }
        char tname[256];
        HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, g_req.thread);
        thread_name(th, tname, sizeof tname);
        if (th) CloseHandle(th);
        out_printf(o, "- **Thread**: %lu%s\n", g_req.thread,
                   tname[0] ? "" : (g_req.thread == g_main_thread ? " (principal)" : ""));
        if (tname[0]) out_printf(o, "- **Nome da thread**: %s\n", tname);
        out_printf(o, "- **Minidump**: %s\n", g_cfg.minidump ? file_part(dmp) : "(desligado)");
        out_printf(o, "- **Cena salva**: veja \"Salvamento de emergência\" no fim\n\n");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever o resumo)\n\n");
    }
    out_flush(o);
    // --- The crashed thread ---
    __try {
        out_puts(o, "## Pilha da thread que travou\n\n");
        write_frames(o, g_crash_frames, g_crash_frame_count, 96);
        out_puts(o, "## Registradores\n\n");
        write_registers(o, &g_ctx);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever a pilha)\n\n");
    }
    out_flush(o);
    // --- Context: program, system, state, actions, log ---
    __try {
        static char ctx[160 * 1024];
        size_t n = crash_context_markdown(ctx, sizeof ctx, CRASH_CTX_ALL);
        out_write(o, ctx, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever o contexto)\n\n");
    }
    out_flush(o);
    // --- The other threads ---
    __try {
        out_printf(o, "## Outras threads (%d)\n\n", g_thread_count);
        for (int i = 0; i < g_thread_count; i++) {
            ThreadStack* t = &g_threads[i];
            char tname[256];
            thread_name(t->handle, tname, sizeof tname);
            if (tname[0]) out_printf(o, "### Thread %lu: %s\n\n", t->id, tname);
            else out_printf(o, "### Thread %lu%s\n\n", t->id, t->id == g_main_thread ? " (principal)" : "");
            if (!t->ok) out_puts(o, "(não deu para ler)\n\n");
            else write_frames(o, t->frames, t->count, 40);
            out_flush(o);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever as threads)\n\n");
    }
    for (int i = 0; i < g_thread_count; i++)
        if (g_threads[i].handle) CloseHandle(g_threads[i].handle);
    __try {
        write_modules(o);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    out_flush(o);
    // --- Minidump ---
    if (hd != INVALID_HANDLE_VALUE) {
        bool ok = write_minidump(hd);
        CloseHandle(hd);
        if (!ok) out_printf(o, "## Minidump\n\nFalhou (erro %lu).\n\n", GetLastError());
    }
    out_flush(o);
    // --- Emergency save (last: it may hang on a lock the frozen thread holds; the crashed thread stops waiting) ---
    out_puts(o, "## Salvamento de emergência\n\n");
    out_flush(o);
    if (g_hooks.emergency_save) {
        char scene[1200];
        snprintf(scene, sizeof scene, "%s_cena.tlend", stem);
        set_phase(PHASE_SAVING);
        bool ok = false;
        __try {
            ok = g_hooks.emergency_save(scene, g_hooks.user);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ok = false;
        }
        set_phase(PHASE_WRITING);
        out_printf(o, ok ? "A cena foi salva em `%s` (pode estar incompleta: abra uma cópia).\n" : "Não foi possível salvar a cena.\n",
                   file_part(scene));
    } else {
        out_puts(o, "(sem salvamento)\n");
    }
    out_flush(o);
    CloseHandle(ht);
    if (g_cfg.dialog) {
        set_phase(PHASE_DIALOG);
        char msg[2400];
        snprintf(msg, sizeof msg, "%s\n\n%s\n%s\n\n%s", TR("O Tlender travou e precisa fechar."),
                 TR("Um relatório foi salvo em:"), txt, TR("Abrir a pasta dos relatórios?"));
        wchar_t wmsg[2400], wtitle[128];
        to_w(msg, wmsg, 2400);
        to_w(TR("Tlender: crash"), wtitle, 128);
        if (MessageBoxW(NULL, wmsg, wtitle, MB_YESNO | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND) == IDYES)
            crash_open_folder(g_crash_dir, txt);
    }
    set_phase(PHASE_DONE);
}

static DWORD WINAPI writer_main(LPVOID arg) {
    (void)arg;
    WaitForSingleObject(g_ev_request, INFINITE);
    write_report();
    SetEvent(g_ev_done);
    return 0;
}

// Hands the crash to the writer thread and ends the process. ep NULL: a report from code (the context is this
// thread's, here).
static void crash_now(const char* kind, const char* message, EXCEPTION_POINTERS* ep, DWORD exit_code) {
    DWORD me = GetCurrentThreadId();
    if (!g_installed || me == g_writer_id) TerminateProcess(GetCurrentProcess(), exit_code ? exit_code : 3);
    if (InterlockedCompareExchange(&g_crashing, 1, 0) != 0) {
        Sleep(INFINITE); // another thread is being reported: the writer ends the process
    }
    g_req.kind = kind;
    copy_str(g_req.message, sizeof g_req.message, message);
    g_req.thread = me;
    if (ep && ep->ExceptionRecord && ep->ContextRecord) {
        g_req.has_exception = true;
        g_req.record = *ep->ExceptionRecord;
        g_req.code = ep->ExceptionRecord->ExceptionCode;
        memcpy(&g_ctx, ep->ContextRecord, sizeof g_ctx);
    } else {
        RtlCaptureContext(&g_ctx);
        memset(&g_req.record, 0, sizeof g_req.record);
        g_req.record.ExceptionCode = 0x40000015; // STATUS_FATAL_APP_EXIT, as abort() raises
        g_req.record.ExceptionAddress = (PVOID)(uintptr_t)g_ctx.Rip;
        g_req.code = 0x40000015;
    }
    g_req.pointers.ExceptionRecord = &g_req.record;
    g_req.pointers.ContextRecord = &g_ctx;
    SetEvent(g_ev_request);
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (WaitForSingleObject(g_ev_done, 250) == WAIT_OBJECT_0) break;
        ULONGLONG now = GetTickCount64();
        LONG phase = g_phase;
        if (phase == PHASE_DIALOG) continue; // the user reads the message
        if (phase == PHASE_SAVING && now - g_phase_start > 20000) break; // a hung save: the report is written
        if (now - start > 120000) break;
    }
    TerminateProcess(GetCurrentProcess(), exit_code ? exit_code : g_req.code);
}

static LONG WINAPI on_unhandled(EXCEPTION_POINTERS* ep) {
    crash_now(NULL, "", ep, ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 1);
    return EXCEPTION_EXECUTE_HANDLER;
}

// First chance: what may never reach the unhandled filter (a stack overflow leaves no room to unwind; heap
// corruption is reported by the heap manager and ends the process). Everything else is left to its handlers (drivers
// probe memory with caught exceptions).
static LONG WINAPI on_vectored(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_STACK_OVERFLOW || code == 0xC0000374 || code == 0xC0000409)
        crash_now(NULL, "", ep, code);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void on_abort(int sig) {
    (void)sig;
    crash_now("abort() foi chamado", "Um assert da CRT ou um erro fatal de uma biblioteca (veja o fim do log).", NULL, 3);
}

static void on_invalid_parameter(const wchar_t* expr, const wchar_t* func, const wchar_t* file, unsigned line,
                                 uintptr_t reserved) {
    (void)reserved;
    char msg[1200] = "Uma função da CRT recebeu um parâmetro inválido";
    if (func) {
        char e[400] = "", f[200] = "", fl[300] = "";
        if (expr) to_u8(expr, e, sizeof e);
        to_u8(func, f, sizeof f);
        if (file) to_u8(file, fl, sizeof fl);
        snprintf(msg, sizeof msg, "%s: %s em %s (%s:%u)", "Parâmetro inválido", e, f, fl, line);
    }
    crash_now("Parâmetro inválido numa função da CRT", msg, NULL, 0xC000000D);
}

static void on_purecall(void) {
    crash_now("Chamada de função virtual pura", "Um objeto C++ foi usado durante a construção ou depois de destruído.",
              NULL, 0xC0000025);
}

// ---------------------------------------------------------------------------------------------------------------------
// The main thread's watchdog (Windows)
//
// A thread is suspended only for GetThreadContext and a copy of its stack by ReadProcessMemory (a system call: no
// heap, no lock of the process). The unwinding (RtlLookupFunctionEntry may take the loader's function table lock),
// the symbols and the files come after it runs again, on the copy: the registers that point into the stack are moved
// to the copy, and again after each frame (the saved ones come from the copy with the stack's addresses).
// ---------------------------------------------------------------------------------------------------------------------

#define WD_STACK_COPY (1u << 20) // the watched thread's stack copied (its innermost part)
#define WD_OTHER_COPY (64u << 10) // the other threads' (the report)
#define WD_FRAMES 96
#define WD_THREADS 64

typedef struct WdThread {
    DWORD id;
    int count;
    DWORD64 frames[MAX_FRAMES];
} WdThread;

static struct {
    volatile LONG running;
    volatile LONG64 beats;
    volatile LONG hung;            // set by the watchdog while warned: the next beat notes when it came back
    volatile LONG64 resume_time;   // unbiased 100 ns of the first beat after a hang
    volatile LONG64 last_beat_time;
    DWORD thread_id;
    HANDLE thread;                 // the watched thread (suspend, context)
    HANDLE ev_stop, worker;
    ULONG_PTR stack_low, stack_high;
    double warn, report;
    HWND window;
    char dir[1024];
    char report_path[1100];
} g_wd;
static TlWatchdogStats g_wd_stats;
static __declspec(align(16)) CONTEXT g_wd_ctx;
static uint8_t g_wd_stack[WD_STACK_COPY];
static DWORD64 g_wd_frames[WD_FRAMES], g_wd_warn_frames[WD_FRAMES];
static int g_wd_frame_count, g_wd_warn_count;
static WdThread g_wd_threads[WD_THREADS];
static int g_wd_thread_count;
static Out g_wd_out;

static uint64_t wd_now(void) { // 100 ns, without the time the PC was asleep or hibernated
    ULONGLONG t = 0;
    QueryUnbiasedInterruptTime(&t);
    return t;
}

// Moves a register that points into [lo, hi) of the real stack to the copy.
static void wd_rebase(DWORD64* r, DWORD64 lo, DWORD64 hi, DWORD64 copy) {
    if (*r >= lo && *r < hi) *r = *r - lo + copy;
}
static void wd_rebase_all(CONTEXT* c, DWORD64 lo, DWORD64 hi, DWORD64 copy) {
    DWORD64* regs[] = { &c->Rax, &c->Rbx, &c->Rcx, &c->Rdx, &c->Rsi, &c->Rdi, &c->Rbp, &c->Rsp,
                        &c->R8,  &c->R9,  &c->R10, &c->R11, &c->R12, &c->R13, &c->R14, &c->R15 };
    for (int i = 0; i < 16; i++) wd_rebase(regs[i], lo, hi, copy);
}

// The frames of a context whose stack [lo, lo + n) was copied to copy (unwind_stack on the copy).
static int wd_unwind_copy(CONTEXT* c, DWORD64 lo, size_t n, const uint8_t* copy, DWORD64* out, int max) {
    DWORD64 cb = (DWORD64)(uintptr_t)copy, ce = cb + n, hi = lo + n;
    wd_rebase_all(c, lo, hi, cb);
    int count = 0;
    __try {
        while (count < max) {
            DWORD64 pc = c->Rip, sp = c->Rsp;
            if (!pc) break;
            out[count++] = pc;
            if (sp < cb || sp + 8 > ce) break; // past the copy
            DWORD64 base = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &base, NULL);
            if (fn) {
                PVOID handler_data = NULL;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, fn, c, &handler_data, &frame, NULL);
            } else {
                c->Rip = *(DWORD64*)c->Rsp;
                c->Rsp += 8;
            }
            wd_rebase_all(c, lo, hi, cb); // saved registers read from the copy hold the stack's addresses
            if (c->Rsp < sp || (c->Rip == pc && c->Rsp == sp)) break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return count;
}

// Suspends a thread, reads its registers and copies up to cap bytes of its stack from RSP (not past stack_high when
// known), resumes it; then unwinds the copy. -1: it could not be read.
static int wd_thread_frames(HANDLE h, ULONG_PTR stack_high, size_t cap, DWORD64* out, int max) {
    if (SuspendThread(h) == (DWORD)-1) return -1;
    memset(&g_wd_ctx, 0, sizeof g_wd_ctx);
    g_wd_ctx.ContextFlags = CONTEXT_FULL;
    bool ok = GetThreadContext(h, &g_wd_ctx) != FALSE;
    DWORD64 lo = ok ? g_wd_ctx.Rsp : 0;
    SIZE_T got = 0;
    if (ok) {
        size_t n = cap;
        if (stack_high && lo < stack_high && stack_high - lo < n) n = (size_t)(stack_high - lo);
        MEMORY_BASIC_INFORMATION mbi; // the stack's committed part ends at its top (a system call, no lock)
        if (VirtualQuery((LPCVOID)(uintptr_t)lo, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
            DWORD64 end = (DWORD64)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            if (end > lo && end - lo < n) n = (size_t)(end - lo);
        }
        // a page that can't be read (an odd stack): try less
        while (n && !ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)lo, g_wd_stack, n, &got)) {
            got = 0;
            n = n > 4096 ? (n / 2) & ~(size_t)4095 : 0;
        }
    }
    ResumeThread(h);
    if (!ok) return -1;
    if (!got) { // the registers only: the frame where it stopped
        out[0] = g_wd_ctx.Rip;
        return 1;
    }
    return wd_unwind_copy(&g_wd_ctx, lo, (size_t)got, g_wd_stack, out, max);
}

static void wd_capture_main(DWORD64* frames, int* count) {
    int n = wd_thread_frames(g_wd.thread, g_wd.stack_high, WD_STACK_COPY, frames, WD_FRAMES);
    *count = n < 0 ? 0 : n;
}

// The other threads for the report (each suspended only while its registers and stack are copied).
static void wd_capture_others(void) {
    g_wd_thread_count = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    static DWORD ids[WD_THREADS];
    int nids = 0;
    THREADENTRY32 te = { sizeof te };
    DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == me || te.th32ThreadID == g_wd.thread_id ||
                te.th32ThreadID == g_writer_id)
                continue;
            if (nids < WD_THREADS) ids[nids++] = te.th32ThreadID;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    for (int i = 0; i < nids; i++) {
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, ids[i]);
        if (!h) continue;
        WdThread* t = &g_wd_threads[g_wd_thread_count++];
        t->id = ids[i];
        t->count = wd_thread_frames(h, 0, WD_OTHER_COPY, t->frames, MAX_FRAMES);
        CloseHandle(h);
    }
}

// The watched window still answers messages (a modal dialog's loop, a file dialog): not hung.
static bool wd_window_answers(void) {
    if (!g_wd.window || !IsWindow(g_wd.window)) return false;
    DWORD ms = (DWORD)(g_wd.warn * 250.0);
    if (ms < 100) ms = 100;
    if (ms > 1000) ms = 1000;
    DWORD_PTR res = 0;
    return SendMessageTimeoutW(g_wd.window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, ms, &res) != 0;
}

static void wd_log_frames(const DWORD64* frames, int count, int max) {
    for (int i = 0; i < count && i < max; i++) {
        char line[1600];
        describe_frame(frames[i], i > 0, line, sizeof line);
        tl_log(TL_LOG_INFO, "travada:   #%-2d %s", i, line);
    }
    if (!count) tl_log(TL_LOG_INFO, "travada:   (pilha indisponível)");
}

// No beat for warn seconds: the log lines.
static void wd_warn(double age) {
    wd_capture_main(g_wd_warn_frames, &g_wd_warn_count);
    tl_log(TL_LOG_WARN, "travada: a thread principal não responde há %.1f s (sem quadro novo)", age);
    char mem[512];
    crash_memory_line(mem, sizeof mem);
    tl_log(TL_LOG_INFO, "travada: memória: %s", mem);
    __try {
        sym_init();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    tl_log(TL_LOG_INFO, "travada: pilha da thread principal (%lu):", g_wd.thread_id);
    wd_log_frames(g_wd_warn_frames, g_wd_warn_count, 32);
    static char actions[CRASH_ACTIONS * (CRASH_ACTION_LEN + 24)];
    tl_log_actions_dump(actions, sizeof actions, 10);
    const char* s = actions;
    while (*s) {
        const char* e = strchr(s, '\n');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        if (n) tl_log(TL_LOG_INFO, "travada: ação: %.*s", (int)n, s);
        s += n + (e ? 1 : 0);
    }
}

// No beat for report seconds: the hang report (local; no marker, so the app never sends it). fresh: the thread is
// still stopped (its stack and the others' read now); else it came back while the warning was written (the symbols
// may take seconds the first time) and the report has the stack of the warning.
static void wd_write_report(double age, bool fresh) {
    g_wd_thread_count = 0;
    if (fresh) {
        wd_capture_main(g_wd_frames, &g_wd_frame_count);
        __try {
            wd_capture_others();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    } else {
        g_wd_frame_count = g_wd_warn_count;
        memcpy(g_wd_frames, g_wd_warn_frames, sizeof(DWORD64) * (size_t)g_wd_warn_count);
    }
    char stamp[64], path[1100];
    crash_timestamp(stamp, sizeof stamp);
    char dir[1024];
    if (g_wd.dir[0]) copy_str(dir, sizeof dir, g_wd.dir);
    else if (!crash_reports_dir("travadas", dir, sizeof dir)) return;
    if (!crash_create_unique(dir, "Tlender_travada", stamp, ".txt", path, sizeof path)) return;
    wchar_t w[1100];
    to_w(path, w, 1100);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    __try {
        sym_init();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Out* o = &g_wd_out;
    o->h = h;
    o->n = 0;
    stamp[10] = ' ';
    stamp[13] = stamp[16] = ':';
    out_puts(o, "# Tlender: relatório de travada\n\n");
    out_puts(o, "> A thread principal parou de desenhar quadros (o app não respondia). \"Pilha da thread principal\" diz "
                "onde ela estava; \"Memória\" e \"Últimas ações\" o que acontecia. O fim do relatório diz se o app voltou. "
                "Este relatório fica só no computador.\n\n");
    out_printf(o, "- **Quando**: %s\n", stamp);
    out_printf(o, fresh ? "- **Parada há**: %.1f s (o aviso foi dado aos %.1f s)\n"
                        : "- **Ficou parada**: %.1f s (o aviso foi dado aos %.1f s; a pilha é a do aviso)\n",
               age, g_wd.warn);
    out_printf(o, "- **Thread**: %lu%s\n\n", g_wd.thread_id, g_wd.thread_id == g_main_thread ? " (principal)" : "");
    out_flush(o);
    __try {
        out_puts(o, "## Pilha da thread principal\n\n");
        write_frames(o, g_wd_frames, g_wd_frame_count, WD_FRAMES);
        bool same = g_wd_warn_count == g_wd_frame_count &&
                    !memcmp(g_wd_warn_frames, g_wd_frames, sizeof(DWORD64) * (size_t)g_wd_frame_count);
        if (!same) {
            out_printf(o, "## Pilha da thread principal no aviso (aos %.1f s)\n\n", g_wd.warn);
            write_frames(o, g_wd_warn_frames, g_wd_warn_count, WD_FRAMES);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever a pilha)\n\n");
    }
    out_flush(o);
    __try {
        static char ctx[160 * 1024];
        // the app's state hook is not called: it reads the scene the stopped thread may be changing
        size_t n = crash_context_markdown(ctx, sizeof ctx, CRASH_CTX_SYSTEM | CRASH_CTX_ACTIONS | CRASH_CTX_LOG);
        out_write(o, ctx, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever o contexto)\n\n");
    }
    out_flush(o);
    __try {
        if (fresh) out_printf(o, "## Outras threads (%d)\n\n", g_wd_thread_count);
        for (int i = 0; i < g_wd_thread_count; i++) {
            WdThread* t = &g_wd_threads[i];
            char tname[256] = "";
            HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t->id);
            thread_name(th, tname, sizeof tname);
            if (th) CloseHandle(th);
            if (tname[0]) out_printf(o, "### Thread %lu: %s\n\n", t->id, tname);
            else out_printf(o, "### Thread %lu\n\n", t->id);
            if (t->count < 0) out_puts(o, "(não deu para ler)\n\n");
            else write_frames(o, t->frames, t->count, 40);
            out_flush(o);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_puts(o, "\n(falha ao escrever as threads)\n\n");
    }
    out_flush(o);
    CloseHandle(h);
    copy_str(g_wd.report_path, sizeof g_wd.report_path, path);
    copy_str(g_wd_stats.last_report, sizeof g_wd_stats.last_report, path);
    g_wd_stats.reports++;
    tl_log(TL_LOG_WARN, "travada: relatório salvo em %s", path);
}

static void wd_recovered(double seconds) {
    g_wd_stats.recoveries++;
    g_wd_stats.last_hang_seconds = seconds;
    tl_log(TL_LOG_WARN, "travada: a thread principal voltou a responder depois de %.1f s", seconds);
    if (!g_wd.report_path[0]) return;
    wchar_t w[1100];
    to_w(g_wd.report_path, w, 1100);
    HANDLE h = CreateFileW(w, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    g_wd.report_path[0] = 0;
    if (h == INVALID_HANDLE_VALUE) return;
    char line[200];
    int n = snprintf(line, sizeof line, "## Depois\n\nO app voltou a responder depois de %.1f s.\n", seconds);
    DWORD wr;
    if (n > 0) WriteFile(h, line, (DWORD)n, &wr, NULL);
    CloseHandle(h);
}

static DWORD WINAPI wd_main(LPVOID arg) {
    (void)arg;
    const double tick = 1e7; // 100 ns per second
    LONG64 seen = g_wd.beats;
    uint64_t since = wd_now(); // the last beat seen (or the last time it was not a hang)
    uint64_t prev = since;
    bool warned = false, reported = false;
    while (WaitForSingleObject(g_wd.ev_stop, 100) == WAIT_TIMEOUT) {
        uint64_t now = wd_now();
        bool gap = (double)(now - prev) / tick > 2.5; // this loop itself stood still: start again
        LONG64 b = g_wd.beats;
        if (b != seen) {
            seen = b;
            if (warned) {
                uint64_t back = (uint64_t)g_wd.resume_time;
                if (!back || back < since) back = now;
                double lasted = (double)(back - since) / tick;
                InterlockedExchange(&g_wd.hung, 0);
                if (!reported && lasted >= g_wd.report) wd_write_report(lasted, false);
                wd_recovered(lasted);
            }
            warned = reported = false;
            since = (uint64_t)g_wd.last_beat_time;
            if (!since || since > now) since = now;
        } else if (!b || gap || IsDebuggerPresent() || g_crashing) {
            // before the first beat (start-up), a debugger, the PC or this thread stopped, a crash being reported
            if (!warned) since = now;
        } else {
            double age = (double)(now - since) / tick;
            if (age >= g_wd.warn && (!warned || (!reported && age >= g_wd.report))) {
                if (wd_window_answers()) { // a modal loop answers the window: alive
                    if (warned) {
                        InterlockedExchange(&g_wd.hung, 0);
                        if (!reported && age >= g_wd.report) wd_write_report(age, false);
                        wd_recovered(age);
                    }
                    warned = reported = false;
                    since = wd_now();
                } else if (!warned) {
                    warned = true;
                    InterlockedExchange64(&g_wd.resume_time, 0);
                    InterlockedExchange(&g_wd.hung, 1);
                    g_wd_stats.warnings++;
                    wd_warn(age);
                } else {
                    reported = true;
                    wd_write_report(age, true);
                }
            }
        }
        prev = wd_now(); // after the work (the symbols may take seconds): only the wait counts as a gap
    }
    return 0;
}

bool tl_watchdog_start(const TlWatchdogConfig* cfg) {
    if (InterlockedCompareExchange(&g_wd.running, 1, 0) != 0) return false;
    g_wd.warn = cfg && cfg->warn_seconds > 0 ? cfg->warn_seconds : 4.0;
    g_wd.report = cfg && cfg->report_seconds > 0 ? cfg->report_seconds : 15.0;
    if (g_wd.report < g_wd.warn) g_wd.report = g_wd.warn;
    g_wd.window = cfg ? (HWND)cfg->window : NULL;
    copy_str(g_wd.dir, sizeof g_wd.dir, cfg && cfg->dir ? cfg->dir : "");
    g_wd.report_path[0] = 0;
    g_wd.beats = 0;
    g_wd.hung = 0;
    g_wd.resume_time = g_wd.last_beat_time = 0;
    g_wd.thread_id = GetCurrentThreadId();
    g_wd.thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE,
                             g_wd.thread_id);
    GetCurrentThreadStackLimits(&g_wd.stack_low, &g_wd.stack_high);
    g_wd.ev_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_wd.worker = g_wd.thread && g_wd.ev_stop ? CreateThread(NULL, 1 << 20, wd_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) : NULL;
    if (!g_wd.worker) {
        if (g_wd.thread) CloseHandle(g_wd.thread);
        if (g_wd.ev_stop) CloseHandle(g_wd.ev_stop);
        g_wd.thread = g_wd.ev_stop = NULL;
        InterlockedExchange(&g_wd.running, 0);
        return false;
    }
    typedef HRESULT(WINAPI * SetDescFn)(HANDLE, PCWSTR);
    SetDescFn sd = (SetDescFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription");
    if (sd) sd(g_wd.worker, L"vigia da thread principal");
    return true;
}

void tl_watchdog_beat(void) {
    if (!g_wd.running) return;
    LONG64 now = (LONG64)wd_now();
    if (g_wd.hung) InterlockedCompareExchange64(&g_wd.resume_time, now, 0);
    g_wd.last_beat_time = now;
    InterlockedIncrement64(&g_wd.beats);
}

void tl_watchdog_stop(void) {
    if (!g_wd.running || !g_wd.worker) return;
    SetEvent(g_wd.ev_stop);
    WaitForSingleObject(g_wd.worker, 30000);
    CloseHandle(g_wd.worker);
    CloseHandle(g_wd.ev_stop);
    CloseHandle(g_wd.thread);
    g_wd.worker = g_wd.ev_stop = g_wd.thread = NULL;
    InterlockedExchange(&g_wd.running, 0);
}

void tl_watchdog_stats(TlWatchdogStats* out) { *out = g_wd_stats; }
#endif // _WIN32

// ---------------------------------------------------------------------------------------------------------------------
// The report (Android): signal handlers on a stack of their own. The report is written with open/write and text
// formatted here (no stdio, no malloc, no locks but the log's spin lock, given up after a while). What is not signal
// safe comes last, guarded and under a watchdog (alarm): the app's state and the emergency save. Then the signal goes
// to the previous handler (the system's: the tombstone), which ends the process.
// ---------------------------------------------------------------------------------------------------------------------

#ifndef _WIN32

#define SIG_MAX_FRAMES 128
#define ALT_STACK_SIZE (1u << 20)
#if defined(__aarch64__)
#define RET_ADJUST 4 // a return address, one instruction back: the call (the line the report wants)
#else
#define RET_ADJUST 1
#endif

static CrashConfig g_cfg;
static char g_crash_dir[1024];
static char g_prog[1024];        // "- **Versão**..." and the library's line, formatted at install
static uintptr_t g_own_base;     // libtlender.so in memory
static char g_own_name[128] = "libtlender.so";
static pid_t g_main_tid;
static const int g_signals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT };
#define SIGNAL_COUNT ((int)(sizeof g_signals / sizeof g_signals[0]))
static struct sigaction g_prev_actions[SIGNAL_COUNT];
static volatile int32_t g_crashing;
static volatile pid_t g_crash_tid;
static sigjmp_buf g_guard;            // a fault inside a guarded part comes back here (siglongjmp)
static volatile sig_atomic_t g_guard_on;
static const char* volatile g_fatal_kind; // crash_fatal: the kind and the message, then abort()
static char g_fatal_msg[2048];
static uintptr_t g_frames[SIG_MAX_FRAMES], g_uw_frames[SIG_MAX_FRAMES], g_fp_frames[SIG_MAX_FRAMES];
static volatile int g_frame_count, g_uw_count, g_fp_count;
static char g_report_path[1100];
static char g_out_buf[16384];

static pid_t sys_gettid(void) { return (pid_t)syscall(SYS_gettid); }
static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

// --- Text without stdio: a buffer, flushed to fd when full (fd < 0: a string, cut when full) ---
typedef struct SOut {
    int fd;
    char* p;
    size_t n, cap;
} SOut;

static void so_flush(SOut* o) {
    if (o->fd < 0) return;
    size_t off = 0;
    while (off < o->n) {
        ssize_t w = write(o->fd, o->p + off, o->n - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (size_t)w;
    }
    o->n = 0;
    o->p[0] = 0;
}
static void so_write(SOut* o, const char* s, size_t len) {
    while (len) {
        size_t room = o->cap - 1 - o->n;
        if (!room) {
            if (o->fd < 0) break;
            so_flush(o);
            continue;
        }
        size_t k = len < room ? len : room;
        memcpy(o->p + o->n, s, k);
        o->n += k;
        s += k;
        len -= k;
    }
    o->p[o->n] = 0;
}
static void so_puts(SOut* o, const char* s) {
    if (s) so_write(o, s, strlen(s));
}
static void so_udec(SOut* o, uint64_t v) {
    char t[24];
    int i = 24;
    do t[--i] = (char)('0' + v % 10); while ((v /= 10) != 0);
    so_write(o, t + i, (size_t)(24 - i));
}
static void so_dec(SOut* o, int64_t v) {
    if (v < 0) {
        so_puts(o, "-");
        so_udec(o, (uint64_t)0 - (uint64_t)v);
    } else {
        so_udec(o, (uint64_t)v);
    }
}
static void so_hex(SOut* o, uint64_t v, int digits) { // lowercase, at least digits (zeros in front)
    char t[16];
    int i = 16;
    do {
        t[--i] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (i > 0 && (v || 16 - i < digits));
    so_write(o, t + i, (size_t)(16 - i));
}
static void so_spaces(SOut* o, size_t from, size_t width) { // up to width characters since o->n was from
    while (o->n - from < width && o->n + 1 < o->cap) so_write(o, " ", 1);
}
#define SO_STR(o_, buf_) SOut o_ = { -1, buf_, 0, sizeof buf_ }; buf_[0] = 0

static const char* base_name(const char* path) {
    const char* s = path;
    for (const char* c = path; *c; c++)
        if (*c == '/') s = c + 1;
    return s;
}

// A small file (/proc) into buf, NUL-terminated.
static size_t read_small_file(const char* path, char* buf, size_t cap) {
    size_t n = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        while (n + 1 < cap) {
            ssize_t r = read(fd, buf + n, cap - 1 - n);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            n += (size_t)r;
        }
        close(fd);
    }
    buf[n] = 0;
    return n;
}
// "VmRSS:   123456 kB" -> 123456
static uint64_t proc_kb(const char* text, const char* key) {
    size_t kl = strlen(key);
    for (const char* p = text; *p;) {
        if (!strncmp(p, key, kl) && p[kl] == ':') {
            p += kl + 1;
            while (*p == ' ' || *p == '\t') p++;
            uint64_t v = 0;
            while (*p >= '0' && *p <= '9') v = v * 10 + (uint64_t)(*p++ - '0');
            return v;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return 0;
}
static void thread_comm(pid_t tid, char* out, size_t cap) {
    char path[64];
    SO_STR(p, path);
    so_puts(&p, "/proc/self/task/");
    so_udec(&p, (uint64_t)tid);
    so_puts(&p, "/comm");
    size_t n = read_small_file(path, out, cap);
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
}

// --- What the signal was ---
static const char* signal_title(int sig, int code, const char** ident, const char** code_name) {
    *code_name = "";
    switch (sig) {
    case SIGSEGV:
        *ident = "SIGSEGV";
        if (code == SEGV_MAPERR) *code_name = "SEGV_MAPERR";
        else if (code == SEGV_ACCERR) *code_name = "SEGV_ACCERR";
        else if (code == 8) *code_name = "SEGV_MTEAERR";
        else if (code == 9) *code_name = "SEGV_MTESERR";
        return code == 8 || code == 9 ? "Violação de acesso (etiqueta de memória, MTE)" : "Violação de acesso";
    case SIGBUS:
        *ident = "SIGBUS";
        if (code == BUS_ADRALN) *code_name = "BUS_ADRALN";
        else if (code == BUS_ADRERR) *code_name = "BUS_ADRERR";
        else if (code == BUS_OBJERR) *code_name = "BUS_OBJERR";
        return code == BUS_ADRALN ? "Dado desalinhado" : "Erro de barramento (arquivo mapeado ou memória inexistente)";
    case SIGFPE:
        *ident = "SIGFPE";
        switch (code) {
        case FPE_INTDIV: *code_name = "FPE_INTDIV"; return "Divisão inteira por zero";
        case FPE_INTOVF: *code_name = "FPE_INTOVF"; return "Estouro inteiro";
        case FPE_FLTDIV: *code_name = "FPE_FLTDIV"; return "Divisão de ponto flutuante por zero";
        case FPE_FLTINV: *code_name = "FPE_FLTINV"; return "Operação de ponto flutuante inválida";
        default: return "Erro aritmético";
        }
    case SIGILL:
        *ident = "SIGILL";
        if (code == ILL_ILLOPC) *code_name = "ILL_ILLOPC";
        else if (code == ILL_ILLOPN) *code_name = "ILL_ILLOPN";
        else if (code == ILL_PRVOPC) *code_name = "ILL_PRVOPC";
        return "Instrução ilegal";
    case SIGTRAP:
        *ident = "SIGTRAP";
        return "Armadilha (__builtin_trap ou ponto de parada)";
    case SIGABRT:
        *ident = "SIGABRT";
        return "abort() foi chamado";
    default:
        *ident = "?";
        return "Sinal";
    }
}

#if defined(__aarch64__)
// The fault's syndrome register (ESR_EL1), kept by the kernel in the context's extra records: read, write or execute.
static uint64_t context_esr(const ucontext_t* uc) {
    const uint8_t* p = (const uint8_t*)uc->uc_mcontext.__reserved;
    const uint8_t* end = p + sizeof uc->uc_mcontext.__reserved;
    while (p + 8 <= end) {
        uint32_t magic, size;
        memcpy(&magic, p, 4);
        memcpy(&size, p + 4, 4);
        if (!magic || size < 8 || size > (size_t)(end - p)) break;
        if (magic == 0x45535201u && size >= 16) { // ESR_MAGIC
            uint64_t esr;
            memcpy(&esr, p + 8, 8);
            return esr;
        }
        p += size;
    }
    return 0;
}
#define ADDR_MASK 0x0000FFFFFFFFFFFFull // the top byte (tags) and pointer authentication bits off
#endif

static uintptr_t context_pc(const ucontext_t* uc) {
#if defined(__aarch64__)
    return uc ? (uintptr_t)uc->uc_mcontext.pc : 0;
#else
    (void)uc;
    return 0;
#endif
}

// --- The stack ---
static _Unwind_Reason_Code unwind_frame(struct _Unwind_Context* ctx, void* arg) {
    (void)arg;
    uintptr_t pc = (uintptr_t)_Unwind_GetIP(ctx);
    if (!pc || g_uw_count >= SIG_MAX_FRAMES) return _URC_END_OF_STACK;
    g_uw_frames[g_uw_count] = pc;
    g_uw_count = g_uw_count + 1;
    return _URC_NO_REASON;
}

// The frame pointer chain (x29) from the signal's context: the fallback when the unwinder doesn't get past the signal
// frame. pc, then lr when it is not the frame record's (a leaf function), then the records. Read under the guard.
static void walk_frame_pointers(const ucontext_t* uc) {
    g_fp_count = 0;
#if defined(__aarch64__)
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc, lr = (uintptr_t)uc->uc_mcontext.regs[30] & ADDR_MASK;
    uintptr_t fp = (uintptr_t)uc->uc_mcontext.regs[29] & ADDR_MASK, sp = (uintptr_t)uc->uc_mcontext.sp;
    g_fp_frames[g_fp_count] = pc;
    g_fp_count = g_fp_count + 1;
    if (sigsetjmp(g_guard, 1) == 0) {
        g_guard_on = 1;
        uintptr_t first = fp && !(fp & 7) && fp >= sp ? ((const uintptr_t*)fp)[1] & ADDR_MASK : 0;
        if (lr && lr != first && lr != pc) {
            g_fp_frames[g_fp_count] = lr;
            g_fp_count = g_fp_count + 1;
        }
        uintptr_t prev = sp;
        while (fp && g_fp_count < SIG_MAX_FRAMES && !(fp & 7) && fp >= prev) {
            uintptr_t next = ((const uintptr_t*)fp)[0] & ADDR_MASK, ret = ((const uintptr_t*)fp)[1] & ADDR_MASK;
            if (!ret) break;
            g_fp_frames[g_fp_count] = ret;
            g_fp_count = g_fp_count + 1;
            if (next <= fp) break;
            prev = fp;
            fp = next;
        }
    }
    g_guard_on = 0;
#else
    (void)uc;
#endif
}

// The crashed thread's frames into g_frames; returns how they were found. from_code: a report from code (crash_fatal),
// no signal context: the stack from that return address on.
static const char* collect_frames(const ucontext_t* uc, uintptr_t from_code) {
    uintptr_t pc = context_pc(uc);
    if (!uc && from_code) {
        g_uw_count = 0;
        if (sigsetjmp(g_guard, 1) == 0) {
            g_guard_on = 1;
            _Unwind_Backtrace(unwind_frame, NULL);
        }
        g_guard_on = 0;
        int n = 0, start = 0;
        for (int i = 0; i < g_uw_count; i++)
            if (g_uw_frames[i] == from_code) {
                start = i;
                break;
            }
        for (int i = start; i < g_uw_count; i++) g_frames[n++] = g_uw_frames[i];
        if (n) g_frames[0] -= RET_ADJUST; // the call in crash_fatal (frame 0 is not adjusted when shown)
        g_frame_count = n;
        return "_Unwind_Backtrace (um erro fatal achado pelo código: a pilha a partir de crash_fatal)";
    }
    g_uw_count = 0;
    if (sigsetjmp(g_guard, 1) == 0) {
        g_guard_on = 1;
        _Unwind_Backtrace(unwind_frame, NULL);
    }
    g_guard_on = 0;
    // The unwinder starts in this handler: the interrupted code begins at the context's pc
    int start = -1;
    for (int i = 0; i < g_uw_count && pc; i++)
        if (g_uw_frames[i] + 4 >= pc && g_uw_frames[i] <= pc + 4) {
            start = i;
            break;
        }
    if (pc) walk_frame_pointers(uc);
    int n = 0;
    const char* how = "";
    if (start >= 0 && g_uw_count - start + 1 >= g_fp_count) {
        for (int i = start; i < g_uw_count; i++) g_frames[n++] = g_uw_frames[i];
        g_frames[0] = pc;
        how = "_Unwind_Backtrace";
    } else if (g_fp_count) {
        for (int i = 0; i < g_fp_count; i++) g_frames[n++] = g_fp_frames[i];
        how = "a cadeia dos frame pointers (x29) desde o contexto do sinal";
    } else {
        for (int i = 0; i < g_uw_count; i++) g_frames[n++] = g_uw_frames[i];
        how = "_Unwind_Backtrace (com os quadros do próprio handler)";
    }
    g_frame_count = n;
    return how;
}

// One frame: "função + 0x1a  [libtlender.so+0x1234]" (a return address looked up one instruction back: the call).
// own: in libtlender.so; name: the symbol (NULL: a static function, or none).
static void frame_text(uintptr_t addr, bool is_return, char* out, size_t cap, bool* own, const char** name) {
    SOut o = { -1, out, 0, cap };
    out[0] = 0;
    uintptr_t look = is_return && addr > RET_ADJUST ? addr - RET_ADJUST : addr;
    Dl_info di;
    memset(&di, 0, sizeof di);
    *own = false;
    *name = NULL;
    if (dladdr((void*)look, &di) && di.dli_fname) {
        if (di.dli_sname) {
            so_puts(&o, di.dli_sname);
            so_puts(&o, " + 0x");
            so_hex(&o, look - (uintptr_t)di.dli_saddr, 0);
            *name = di.dli_sname;
        } else {
            so_puts(&o, "?");
        }
        so_puts(&o, "  [");
        so_puts(&o, base_name(di.dli_fname));
        so_puts(&o, "+0x");
        so_hex(&o, look - (uintptr_t)di.dli_fbase, 0);
        so_puts(&o, "]");
        *own = (uintptr_t)di.dli_fbase == g_own_base;
    } else {
        so_puts(&o, "?  [0x");
        so_hex(&o, look, 0);
        so_puts(&o, "]");
    }
}

static void write_frames(SOut* o, int max_shown) {
    so_puts(o, "```text\n");
    int shown = 0;
    for (int i = 0; i < g_frame_count && shown < max_shown; i++) {
        int run = 1; // a recursion (stack overflow): equal consecutive frames once
        while (i + run < g_frame_count && g_frames[i + run] == g_frames[i]) run++;
        char line[700];
        bool own;
        const char* name;
        frame_text(g_frames[i], i > 0, line, sizeof line, &own, &name);
        size_t from = o->n;
        so_puts(o, "#");
        so_udec(o, (uint64_t)i);
        so_spaces(o, from, 5);
        so_puts(o, line);
        if (run > 1) {
            so_puts(o, "   (repetido ");
            so_udec(o, (uint64_t)run);
            so_puts(o, " vezes)");
        }
        so_puts(o, "\n");
        i += run - 1;
        shown++;
    }
    if (!g_frame_count) so_puts(o, "(pilha indisponível)\n");
    else if (g_frame_count >= SIG_MAX_FRAMES) so_puts(o, "(... a pilha continua: os primeiros quadros acima)\n");
    so_puts(o, "```\n\n");
}

// The frames in libtlender.so without a name, ready for llvm-addr2line on the unstripped library of the same build.
static void write_addr2line(SOut* o) {
    int count = 0;
    for (int i = 0; i < g_frame_count && i < 96; i++) {
        uintptr_t look = i > 0 && g_frames[i] > RET_ADJUST ? g_frames[i] - RET_ADJUST : g_frames[i];
        Dl_info di;
        memset(&di, 0, sizeof di);
        if (!dladdr((void*)look, &di) || (uintptr_t)di.dli_fbase != g_own_base) continue;
        if (i > 0 && g_frames[i] == g_frames[i - 1]) continue;
        if (!count) {
            so_puts(o, "## Linhas do código\n\nOs quadros em `");
            so_puts(o, g_own_name);
            so_puts(o, "`, com a biblioteca sem strip da mesma build (`tlender/build-android/libtlender.so`):\n\n"
                       "```text\nllvm-addr2line -f -C -i -e libtlender.so");
        }
        so_puts(o, " 0x");
        so_hex(o, look - g_own_base, 0);
        count++;
    }
    if (count) so_puts(o, "\n```\n\n");
}

static void write_registers(SOut* o, const ucontext_t* uc) {
    if (!uc) {
        so_puts(o, "(um erro achado pelo código: sem o contexto de um sinal)\n\n");
        return;
    }
#if defined(__aarch64__)
    so_puts(o, "```text\n");
    for (int i = 0; i < 31; i++) {
        size_t from = o->n;
        so_puts(o, "x");
        so_udec(o, (uint64_t)i);
        so_spaces(o, from, 4);
        so_hex(o, uc->uc_mcontext.regs[i], 16);
        so_puts(o, (i % 4 == 3 || i == 30) ? "\n" : "  ");
    }
    so_puts(o, "sp  ");
    so_hex(o, uc->uc_mcontext.sp, 16);
    so_puts(o, "  pc  ");
    so_hex(o, uc->uc_mcontext.pc, 16);
    so_puts(o, "  pstate ");
    so_hex(o, uc->uc_mcontext.pstate, 8);
    so_puts(o, "\n```\n\n");
#else
    (void)uc;
    so_puts(o, "(não lidos nesta arquitetura)\n\n");
#endif
}

// The ring (the log and the actions) without stdio; the lock given up after a while (its owner may be the crash).
static void write_ring(SOut* o, bool actions, int max) {
    bool locked = log_lock(100000);
    int32_t total = actions ? g_action_count : g_line_count;
    int32_t keep = actions ? CRASH_ACTIONS : CRASH_LOG_LINES;
    int32_t n = total < keep ? total : keep;
    if (n > max) n = max;
    static const char* const lv[] = { "info ", "aviso", "erro " };
    for (int32_t i = total - n; i < total; i++) {
        char clock[16];
        const char* text;
        size_t cap;
        if (actions) {
            const ActionLine* l = &g_actions[i % CRASH_ACTIONS];
            clock_text(l->when, clock);
            so_puts(o, clock);
            so_puts(o, " ");
            text = l->text;
            cap = sizeof l->text;
        } else {
            const LogLine* l = &g_lines[i % CRASH_LOG_LINES];
            clock_text(l->when, clock);
            so_puts(o, clock);
            so_puts(o, " ");
            so_puts(o, lv[l->level <= 2 ? l->level : 0]);
            size_t from = o->n;
            so_puts(o, " t");
            so_udec(o, l->thread);
            so_spaces(o, from, 9);
            so_puts(o, " ");
            text = l->text;
            cap = sizeof l->text;
        }
        size_t len = 0;
        while (len < cap && text[len]) len++;
        so_write(o, text, len);
        so_puts(o, "\n");
    }
    if (!n) so_puts(o, actions ? "(nenhuma)\n" : "(vazio)\n");
    if (locked) log_unlock();
}

// The threads by name (/proc/self/task); their stacks are not read (the system's tombstone has them).
static void write_threads(SOut* o, pid_t crashed) {
    int fd = open("/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        so_puts(o, "(não deu para ler)\n\n");
        return;
    }
    static char dents[4096];
    int count = 0;
    long got;
    while ((got = syscall(SYS_getdents64, fd, dents, sizeof dents)) > 0) {
        for (long off = 0; off < got;) {
            // linux_dirent64: d_ino (8), d_off (8), d_reclen (2), d_type (1), d_name
            unsigned short reclen;
            memcpy(&reclen, dents + off + 16, 2);
            const char* nm = dents + off + 19;
            if (!reclen) break;
            off += reclen;
            if (nm[0] < '0' || nm[0] > '9') continue;
            pid_t tid = 0;
            for (const char* c = nm; *c >= '0' && *c <= '9'; c++) tid = tid * 10 + (*c - '0');
            char comm[64];
            thread_comm(tid, comm, sizeof comm);
            so_puts(o, "- ");
            so_udec(o, (uint64_t)tid);
            so_puts(o, " `");
            so_puts(o, comm[0] ? comm : "?");
            so_puts(o, "`");
            if (tid == crashed) so_puts(o, " (a que travou)");
            if (tid == g_main_tid) so_puts(o, " (principal)");
            so_puts(o, "\n");
            count++;
        }
    }
    close(fd);
    so_puts(o, "\n");
    so_udec(o, (uint64_t)count);
    so_puts(o, " threads. As pilhas das outras threads ficam no tombstone do sistema (`adb logcat -b crash`).\n\n");
}

static void write_memory(SOut* o) {
    static char status[4096], meminfo[2048];
    read_small_file("/proc/self/status", status, sizeof status);
    read_small_file("/proc/meminfo", meminfo, sizeof meminfo);
    uint64_t rss = proc_kb(status, "VmRSS"), hwm = proc_kb(status, "VmHWM");
    uint64_t total = proc_kb(meminfo, "MemTotal"), avail = proc_kb(meminfo, "MemAvailable");
    so_puts(o, "- **Memória livre**: ");
    so_udec(o, avail / 1024);
    so_puts(o, " MB de ");
    so_udec(o, total / 1024);
    so_puts(o, " MB\n- **Memória do processo**: ");
    so_udec(o, rss / 1024);
    so_puts(o, " MB (pico ");
    so_udec(o, hwm / 1024);
    so_puts(o, " MB)\n");
    if (total && avail < total / 20) so_puts(o, "- **Atenção**: pouca memória livre (pode ser falta de memória)\n");
    uint64_t vram = g_vram_used, budget = g_vram_budget; // crash_set_app_memory's numbers
    if (vram) {
        so_puts(o, "- **VRAM**: ");
        so_udec(o, vram >> 20);
        so_puts(o, " MB em uso");
        if (budget) {
            so_puts(o, " de ");
            so_udec(o, budget >> 20);
            so_puts(o, " MB");
        }
        so_puts(o, "\n");
    }
    int32_t steps = g_undo_steps;
    if (steps >= 0) {
        so_puts(o, "- **Memória do desfazer**: ");
        so_udec(o, (uint64_t)steps);
        so_puts(o, " passos, ");
        so_udec(o, g_undo_bytes >> 20);
        so_puts(o, " MB de malhas\n");
    }
}

static void restore_handlers(void) {
    for (int i = 0; i < SIGNAL_COUNT; i++) sigaction(g_signals[i], &g_prev_actions[i], NULL);
}

// The report file (<crashes>/Tlender_crash_<stamp>[_n].txt, created new) and the marker the next start finds.
static int open_report(const char* stamp) {
    for (int n = 1; n < 10000; n++) {
        SO_STR(p, g_report_path);
        so_puts(&p, g_crash_dir);
        so_puts(&p, "/Tlender_crash_");
        so_puts(&p, stamp);
        if (n > 1) {
            so_puts(&p, "_");
            so_udec(&p, (uint64_t)n);
        }
        so_puts(&p, ".txt");
        int fd = open(g_report_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            char marker[1100];
            SO_STR(m, marker);
            so_puts(&m, g_crash_dir);
            so_puts(&m, "/ultimo_crash.txt");
            int mfd = open(marker, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (mfd >= 0) {
                SOut mo = { mfd, marker, 0, sizeof marker };
                so_puts(&mo, g_report_path);
                so_flush(&mo);
                close(mfd);
            }
            return fd;
        }
        if (errno != EEXIST) break;
    }
    g_report_path[0] = 0;
    return -1;
}

static bool skip_for_where(const char* name) { // the report's own functions, for a crash from code (abort)
    return name && (!strcmp(name, "crash_fatal") || !strcmp(name, "tl_imgui_assert_fail") || !strcmp(name, "crash_test") ||
                    !strcmp(name, "abort"));
}

static void write_signal_report(int sig, const siginfo_t* si, const ucontext_t* uc, pid_t tid, uintptr_t from_code) {
    const char* how = collect_frames(uc, from_code);
    char stamp[24];
    stamp_text(wall_ms(), stamp);
    int fd = open_report(stamp);
    if (fd < 0) return;
    SOut out = { fd, g_out_buf, 0, sizeof g_out_buf };
    SOut* o = &out;
    // --- Summary ---
    so_puts(o, "# Tlender Mobile: relatório de crash\n\n");
    so_puts(o, "> Para corrigir: \"Onde\" e \"Pilha da thread que travou\" dizem a função; a linha sai com o "
               "`llvm-addr2line` de \"Linhas do código\". \"Últimas ações\" e \"Log\" dizem o que o usuário fazia. O "
               "tombstone do Android (`adb logcat -b crash`) tem as pilhas de todas as threads.\n\n");
    stamp[10] = ' ';
    stamp[13] = stamp[16] = ':';
    so_puts(o, "- **Quando**: ");
    so_puts(o, stamp);
    so_puts(o, "\n");
    const char *ident, *code_name;
    const char* title = signal_title(sig, si ? si->si_code : 0, &ident, &code_name);
#if defined(__aarch64__)
    if (sig == SIGSEGV && si && uc) { // the fault next to the stack pointer: the guard page under the stack
        uintptr_t at = (uintptr_t)si->si_addr, sp = (uintptr_t)uc->uc_mcontext.sp;
        if (at + 65536 > sp && at < sp + 65536) title = "Estouro de pilha (recursão sem fim?)";
    }
#endif
    so_puts(o, "- **Tipo**: ");
    so_puts(o, sig == SIGABRT && g_fatal_kind ? g_fatal_kind : title);
    so_puts(o, " (");
    so_puts(o, ident);
    if (code_name[0]) {
        so_puts(o, ", ");
        so_puts(o, code_name);
    }
    so_puts(o, ")\n");
    if (si && (sig == SIGSEGV || sig == SIGBUS)) {
        uintptr_t at = (uintptr_t)si->si_addr;
        const char* what = "leitura ou escrita"; // (the syndrome register is not always there: emulators)
#if defined(__aarch64__)
        uint64_t esr = uc ? context_esr(uc) : 0;
        unsigned ec = (unsigned)(esr >> 26) & 0x3F;
        if (ec == 0x24 || ec == 0x25) what = (esr >> 6) & 1 ? "escrita" : "leitura"; // data abort: WnR
        else if (ec == 0x20 || ec == 0x21) what = "execução";                        // instruction abort
#endif
        so_puts(o, "- **Acesso**: ");
        so_puts(o, what);
        so_puts(o, " no endereço 0x");
        so_hex(o, at, 16);
        if (at < 0x10000) so_puts(o, " (ponteiro nulo + deslocamento)");
        else if (code_name[0] && !strcmp(code_name, "SEGV_MAPERR")) so_puts(o, " (sem memória ali: liberada ou nunca alocada)");
        else if (code_name[0] && !strcmp(code_name, "SEGV_ACCERR")) so_puts(o, " (memória sem essa permissão)");
        so_puts(o, "\n");
    }
    if (sig == SIGABRT && g_fatal_kind) {
        so_puts(o, "- **Mensagem**: ");
        so_puts(o, g_fatal_msg);
        so_puts(o, "\n");
    } else if (sig == SIGABRT) {
        so_puts(o, "- **Mensagem**: Um assert ou um erro fatal de uma biblioteca (veja o fim do log e o tombstone do "
                   "Android: a mensagem do abort fica lá).\n");
    } else if (si && si->si_code <= 0) {
        so_puts(o, "- **Enviado por**: processo ");
        so_dec(o, si->si_pid);
        so_puts(o, "\n");
    }
    char where[700], own_where[700];
    own_where[0] = 0;
    bool own;
    const char* name;
    frame_text(g_frames[0], false, where, sizeof where, &own, &name);
    if (!g_frame_count) copy_str(where, sizeof where, "?");
    for (int i = 0; i < g_frame_count; i++) { // the first frame in Tlender's code (past the report's own, for abort)
        frame_text(g_frames[i], i > 0, own_where, sizeof own_where, &own, &name);
        if (own && !(sig == SIGABRT && skip_for_where(name))) break;
        own_where[0] = 0;
    }
    if (sig == SIGABRT && own_where[0]) {
        so_puts(o, "- **Onde**: `");
        so_puts(o, own_where);
        so_puts(o, "`\n");
    } else {
        so_puts(o, "- **Onde**: `");
        so_puts(o, where);
        so_puts(o, "`\n");
        if (own_where[0] && strcmp(own_where, where)) {
            so_puts(o, "- **No código do Tlender**: `");
            so_puts(o, own_where);
            so_puts(o, "`\n");
        }
    }
    char comm[64];
    thread_comm(tid, comm, sizeof comm);
    so_puts(o, "- **Thread**: ");
    so_udec(o, (uint64_t)tid);
    if (comm[0]) {
        so_puts(o, " `");
        so_puts(o, comm);
        so_puts(o, "`");
    }
    if (tid == g_main_tid) so_puts(o, " (principal)");
    so_puts(o, "\n- **Minidump**: (não há no Android: o tombstone do sistema tem a memória da pilha)\n");
    so_puts(o, "- **Cena salva**: veja \"Salvamento de emergência\" no fim\n\n");
    so_flush(o);
    // --- The crashed thread ---
    so_puts(o, "## Pilha da thread que travou\n\nLida com ");
    so_puts(o, how);
    so_puts(o, "; do quadro #1 em diante o endereço é o da chamada.\n\n");
    write_frames(o, 96);
    so_puts(o, "## Registradores\n\n");
    write_registers(o, uc);
    write_addr2line(o);
    so_flush(o);
    // --- Program, system, actions, log ---
    so_puts(o, "## Programa e sistema\n\n");
    so_puts(o, g_prog);
    uint64_t up = (mono_ms() - g_start_tick) / 1000;
    so_puts(o, "- **Tempo aberto**: ");
    so_udec(o, up / 60);
    so_puts(o, " min ");
    so_udec(o, up % 60);
    so_puts(o, " s\n");
    so_puts(o, g_sysinfo);
    so_puts(o, "- **GPU**: ");
    so_puts(o, g_gpu);
    so_puts(o, "\n");
    write_memory(o);
    so_puts(o, "\n## Últimas ações (da mais antiga à mais nova)\n\n```text\n");
    write_ring(o, true, 50);
    so_puts(o, "```\n\n## Log (últimas 200 linhas)\n\n```text\n");
    write_ring(o, false, 200);
    so_puts(o, "```\n\n## Threads\n\n");
    so_flush(o);
    write_threads(o, tid);
    so_flush(o);
    // --- Not signal safe from here (snprintf, the heap, files): guarded, the watchdog running ---
    so_puts(o, "## Estado do app\n\n");
    so_flush(o);
    if (g_hooks.state) {
        static char state[8192];
        state[0] = 0;
        alarm(10);
        if (sigsetjmp(g_guard, 1) == 0) {
            g_guard_on = 1;
            g_hooks.state(state, sizeof state, g_hooks.user);
            g_guard_on = 0;
            so_puts(o, state);
            if (o->n && o->p[o->n - 1] != '\n') so_puts(o, "\n");
        } else {
            g_guard_on = 0;
            so_puts(o, state);
            so_puts(o, "\n(falha ao ler o estado)\n");
        }
    } else {
        so_puts(o, "(sem estado do app)\n");
    }
    so_puts(o, "\n## Salvamento de emergência\n\n");
    so_flush(o);
    if (g_hooks.emergency_save) {
        static char scene[1200];
        SO_STR(sp, scene);
        so_write(&sp, g_report_path, strlen(g_report_path) - 4);
        so_puts(&sp, "_cena.tlend");
        alarm(20);
        volatile bool ok = false;
        if (sigsetjmp(g_guard, 1) == 0) {
            g_guard_on = 1;
            ok = g_hooks.emergency_save(scene, g_hooks.user);
        }
        g_guard_on = 0;
        so_puts(o, ok ? "A cena foi salva em `" : "Não foi possível salvar a cena.\n");
        if (ok) {
            so_puts(o, base_name(scene));
            so_puts(o, "` (pode estar incompleta: abra uma cópia).\n");
        }
    } else {
        so_puts(o, "(sem salvamento)\n");
    }
    so_flush(o);
    close(fd);
}

static void report_now(int sig, const siginfo_t* si, const ucontext_t* uc, pid_t me, uintptr_t from_code) {
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_ERROR, "Tlender", "crash: escrevendo o relatório");
#endif
    // abort() blocks every other signal: the guards' faults and the watchdog must get through
    sigset_t unblock;
    sigemptyset(&unblock);
    for (int i = 0; i < SIGNAL_COUNT; i++) sigaddset(&unblock, g_signals[i]);
    sigaddset(&unblock, SIGALRM);
    sigprocmask(SIG_UNBLOCK, &unblock, NULL);
    alarm(10); // a lock held by the crash (the linker's, in dladdr): the process ends, the marker is already there
    write_signal_report(sig, si, uc, me, from_code);
    alarm(0);
#ifdef __ANDROID__
    char msg[1200];
    SO_STR(m, msg);
    so_puts(&m, "relatório de crash: ");
    so_puts(&m, g_report_path[0] ? g_report_path : "(não foi possível gravar)");
    __android_log_write(ANDROID_LOG_ERROR, "Tlender", msg);
#endif
}

static void on_signal(int sig, siginfo_t* si, void* ctx) {
    int saved_errno = errno;
    pid_t me = sys_gettid();
    if (!tl_atomic_cas(&g_crashing, 0, 1)) {
        if (g_crash_tid == me) {
            if (g_guard_on) { // a fault inside a guarded part of the report
                g_guard_on = 0;
                siglongjmp(g_guard, 1);
            }
            restore_handlers(); // a fault while writing the report: the system's handler takes it
            errno = saved_errno;
            return;
        }
        for (;;) pause(); // another thread is being reported: the process ends with it
    }
    g_crash_tid = me;
    report_now(sig, si, (const ucontext_t*)ctx, me, 0);
    // The previous handler (the system's: the tombstone) and the end: a fault happens again when this returns; a
    // signal that was sent (abort, raise, kill) is sent again.
    restore_handlers();
    if (sig == SIGABRT || !si || si->si_code <= 0) syscall(SYS_tgkill, getpid(), me, sig);
    errno = saved_errno;
}

// crash_fatal: the report from here (no signal context), then abort() goes straight to the system's handler. Not left
// to abort's SIGABRT: under the emulator's ARM translation abort() runs in the host's libc and the signal never
// reaches this handler.
static __attribute__((noinline)) void report_from_code(void) {
    uintptr_t from = (uintptr_t)__builtin_return_address(0);
    if (!tl_atomic_cas(&g_crashing, 0, 1)) return;
    pid_t me = sys_gettid();
    g_crash_tid = me;
    report_now(SIGABRT, NULL, NULL, me, from);
    restore_handlers();
}

#ifdef __ANDROID__
static void prop(const char* name, char* out) { // out: PROP_VALUE_MAX
    out[0] = 0;
    __system_property_get(name, out);
}
#endif

static void gather_sysinfo(void) {
    Buf b = { g_sysinfo, 0, sizeof g_sysinfo };
    struct utsname u;
    bool has_uname = uname(&u) == 0;
#ifdef __ANDROID__
    char man[PROP_VALUE_MAX], model[PROP_VALUE_MAX], device[PROP_VALUE_MAX], rel[PROP_VALUE_MAX], sdk[PROP_VALUE_MAX];
    char abis[PROP_VALUE_MAX], soc_man[PROP_VALUE_MAX], soc[PROP_VALUE_MAX], bridge[PROP_VALUE_MAX], fp[PROP_VALUE_MAX];
    prop("ro.product.manufacturer", man);
    prop("ro.product.model", model);
    prop("ro.product.device", device);
    prop("ro.build.version.release", rel);
    prop("ro.build.version.sdk", sdk);
    prop("ro.product.cpu.abilist", abis);
    prop("ro.soc.manufacturer", soc_man);
    prop("ro.soc.model", soc);
    if (!soc[0]) prop("ro.hardware", soc);
    prop("ro.dalvik.vm.native.bridge", bridge);
    prop("ro.build.fingerprint", fp);
    bprintf(&b, "- **Aparelho**: %s %s (`%s`)\n", man, model, device);
    bprintf(&b, "- **Sistema**: Android %s (API %s)", rel, sdk);
    if (has_uname) bprintf(&b, ", kernel %s", u.release);
    bprintf(&b, "\n- **Build do sistema**: `%s`\n", fp);
    bprintf(&b, "- **ABIs**: %s", abis);
    if (bridge[0] && strcmp(bridge, "0")) bprintf(&b, " (código ARM traduzido: `%s`)", bridge);
    bput(&b, "\n");
    bprintf(&b, "- **CPU**: %s%s%s, ", soc_man, soc_man[0] ? " " : "", soc);
#else
    if (has_uname) bprintf(&b, "- **Sistema**: %s %s (%s)\n", u.sysname, u.release, u.machine);
    bput(&b, "- **CPU**: ");
#endif
    bprintf(&b, "%ld núcleos\n", sysconf(_SC_NPROCESSORS_ONLN));
    double ram = (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGESIZE);
    bprintf(&b, "- **RAM**: %.1f GB\n", ram / (1024.0 * 1024.0 * 1024.0));
}

static void posix_install(void) {
    if (g_cfg.dir && g_cfg.dir[0]) copy_str(g_base, sizeof g_base, g_cfg.dir);
    else if (!getcwd(g_base, sizeof g_base)) g_base[0] = 0; // the app's files folder on Android: a full path to show
    report_base();
    crash_reports_dir("crashes", g_crash_dir, sizeof g_crash_dir);
    utc_offset_init();
    g_start_tick = mono_ms();
    g_main_thread = tl_thread_id();
    g_main_tid = sys_gettid();
    gather_sysinfo();
    Dl_info di;
    memset(&di, 0, sizeof di);
    if (dladdr((void*)&crash_install, &di) && di.dli_fname) {
        g_own_base = (uintptr_t)di.dli_fbase;
        copy_str(g_own_name, sizeof g_own_name, base_name(di.dli_fname));
    }
    Buf b = { g_prog, 0, sizeof g_prog };
#ifdef TLENDER_MOBILE
    bprintf(&b, "- **Versão**: Tlender Mobile %s, commit `%s`", TLENDER_VERSION, TLENDER_COMMIT);
#else
    bprintf(&b, "- **Versão**: Tlender %s, commit `%s`", TLENDER_VERSION, TLENDER_COMMIT);
#endif
#ifdef NDEBUG
    bput(&b, ", build Release");
#else
    bput(&b, ", build Debug");
#endif
#ifdef __clang__
    bprintf(&b, ", clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#endif
    bprintf(&b, "\n- **Biblioteca**: `%s` em 0x%llx (processo %d)\n", di.dli_fname ? di.dli_fname : "?",
            (unsigned long long)g_own_base, (int)getpid());
    // A stack of its own for the handler (a stack overflow leaves none), a guard page under it. This thread only (the
    // main one); a thread attached to the VM has the one ART gives it, the others run the handler on their own stack.
    long page = sysconf(_SC_PAGESIZE);
    void* alt = mmap(NULL, ALT_STACK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (alt != MAP_FAILED) {
        mprotect(alt, (size_t)page, PROT_NONE);
        stack_t ss;
        memset(&ss, 0, sizeof ss);
        ss.ss_sp = (char*)alt + page;
        ss.ss_size = ALT_STACK_SIZE - (size_t)page;
        sigaltstack(&ss, NULL);
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER; // NODEFER: a fault in a guarded part reaches the handler
    for (int i = 0; i < SIGNAL_COUNT; i++) sigaction(g_signals[i], &sa, &g_prev_actions[i]);
    g_installed = true;
}
#endif // !_WIN32

void crash_install(const CrashConfig* cfg) {
#ifdef _WIN32
    if (g_installed) return;
    g_cfg = cfg ? *cfg : (CrashConfig){ NULL, true, true };
    if (g_cfg.dir && g_cfg.dir[0]) copy_str(g_base, sizeof g_base, g_cfg.dir);
    else g_base[0] = 0;
    report_base();
    crash_reports_dir("crashes", g_crash_dir, sizeof g_crash_dir);
    g_start_tick = GetTickCount64();
    g_main_thread = GetCurrentThreadId();
    gather_sysinfo();
    g_ev_request = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ev_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_writer = CreateThread(NULL, 1 << 20, writer_main, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, &g_writer_id);
    typedef HRESULT(WINAPI * SetDescFn)(HANDLE, PCWSTR);
    SetDescFn sd = (SetDescFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription");
    if (sd) {
        sd(g_writer, L"relatório de crash");
        sd(GetCurrentThread(), L"principal");
    }
    ULONG guarantee = 64 * 1024; // room for the handler when the main thread's stack overflows
    SetThreadStackGuarantee(&guarantee);
    g_installed = true;
    AddVectoredExceptionHandler(1, on_vectored);
    g_prev_filter = SetUnhandledExceptionFilter(on_unhandled);
    signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_invalid_parameter_handler(on_invalid_parameter);
    _set_purecall_handler(on_purecall);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no Windows "stopped working" box over ours
#else
    if (g_installed) return;
    g_cfg = cfg ? *cfg : (CrashConfig){ NULL, true, true };
    posix_install();
#endif
}

#ifndef _WIN32 // the watchdog is Windows only (Android has its own "not responding" and no way here to read the stack
               // of a running thread without a signal of our own): off, safely
bool tl_watchdog_start(const TlWatchdogConfig* cfg) {
    (void)cfg;
    return false;
}
void tl_watchdog_beat(void) {}
void tl_watchdog_stop(void) {}
void tl_watchdog_stats(TlWatchdogStats* out) { memset(out, 0, sizeof *out); }
#endif

void crash_tick(void) {
#ifdef _WIN32
    if (!g_installed) return;
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(on_unhandled);
    if (prev != on_unhandled) {
        char mod[256];
        DWORD64 base;
        module_of((DWORD64)(uintptr_t)prev, mod, sizeof mod, &base);
        tl_log(TL_LOG_WARN, "o filtro de exceções foi trocado por %s: restaurado", prev ? mod : "NULL");
    }
#endif
}

void crash_fatal(const char* kind, const char* fmt, ...) {
    char msg[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(msg, sizeof msg, fmt ? fmt : "", a);
    va_end(a);
    tl_log(TL_LOG_ERROR, "%s: %s", kind ? kind : "erro fatal", msg);
#ifdef _WIN32
    if (g_installed) crash_now(kind ? kind : "Erro fatal", msg, NULL, 0xE0000001);
#else // the report with the kind and the message, then abort() for the system's tombstone
    if (g_installed) {
        copy_str(g_fatal_msg, sizeof g_fatal_msg, msg);
        g_fatal_kind = kind ? kind : "Erro fatal";
        report_from_code();
    }
#endif
    fflush(stderr);
    abort();
}

void tl_imgui_assert_fail(const char* expr, const char* file, int line) {
    const char* f = file ? file : "?";
    for (const char* c = f; *c; c++)
        if (*c == '/' || *c == '\\') f = c + 1;
    crash_fatal("Assert do ImGui", "IM_ASSERT(%s) falhou em %s:%d", expr ? expr : "?", f, line);
}

// ---------------------------------------------------------------------------------------------------------------------
// Crashes on purpose (tests)
// ---------------------------------------------------------------------------------------------------------------------

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4717) // recursive on all control paths: the point
#define CRASH_NOINLINE __declspec(noinline)
#else
#define CRASH_NOINLINE __attribute__((noinline))
#endif

static CRASH_NOINLINE void crash_test_access_violation(void) {
    volatile int* p = (volatile int*)(uintptr_t)0x10;
    *p = 42;
}

static CRASH_NOINLINE int crash_test_divide(int d) {
    volatile int den = d, num = 10;
    return num / den;
}

static CRASH_NOINLINE int crash_test_recurse(volatile char* prev, int depth) {
    volatile char buf[2048];
    buf[0] = (char)depth;
    buf[1] = prev ? prev[0] : 0;
    return crash_test_recurse(buf, depth + 1) + buf[1]; // not a tail call
}

static CRASH_NOINLINE void crash_test_invalid_parameter(void) {
    char small[4];
    const char* volatile text = "longo demais para caber";
    strcpy_s(small, sizeof small, text);
}

#ifdef _WIN32
int __cdecl _purecall(void);
#endif

static volatile uint32_t g_test_main_thread;
static CRASH_NOINLINE void crash_test_pool_item(void* arg, int index) {
    (void)arg;
    (void)index;
    if (tl_thread_id() != g_test_main_thread) crash_test_access_violation();
    tl_sleep_seconds(0.002);
}

static CRASH_NOINLINE int crash_test_thread_main(void* arg) {
    (void)arg;
    crash_test_access_violation();
    return 0;
}

void crash_test(const char* kind) {
    if (!kind) return;
    tl_log(TL_LOG_WARN, "crash de teste: %s", kind);
    if (!strcmp(kind, "acesso")) crash_test_access_violation();
    else if (!strcmp(kind, "divisao")) printf("%d\n", crash_test_divide(0));
    else if (!strcmp(kind, "abort")) abort();
    else if (!strcmp(kind, "pilha")) printf("%d\n", crash_test_recurse(NULL, 0));
    else if (!strcmp(kind, "parametro")) crash_test_invalid_parameter();
#ifdef _WIN32
    else if (!strcmp(kind, "purecall")) _purecall();
#endif
    else if (!strcmp(kind, "heap")) {
        char* volatile p = malloc(64);
        free(p);
        free(p);
        crash_test_access_violation(); // a double free the heap did not notice
    } else if (!strcmp(kind, "thread")) {
        tl_thread_join(tl_thread_start(crash_test_thread_main, NULL));
    } else if (!strcmp(kind, "pool")) {
        g_test_main_thread = tl_thread_id();
        tl_parallel_for(256, crash_test_pool_item, NULL);
        tl_thread_join(tl_thread_start(crash_test_thread_main, NULL)); // the caller took every item
    } else if (!strcmp(kind, "imgui")) {
        tl_imgui_assert_fail("teste && \"assert de teste\"", __FILE__, __LINE__);
    } else if (!strcmp(kind, "gpu")) {
        crash_fatal("A GPU parou de responder (VK_ERROR_DEVICE_LOST)", "VK_ERROR_DEVICE_LOST (-4) em vkQueueSubmit (teste)");
    }
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

void crash_open_file(const char* path) {
#ifdef _WIN32
    wchar_t w[1100];
    to_w(path, w, 1100);
    for (wchar_t* c = w; *c; c++)
        if (*c == L'/') *c = L'\\';
    if (!g_platform_synthetic_input) ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
#else
    (void)path;
#endif
}
