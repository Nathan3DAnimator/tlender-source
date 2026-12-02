// Automatic updates from GitHub Releases ([update] of endpoints.ini): the release channel (never a draft, a pre-release
// or a _b version) or, with "Use Tlender Beta Version", the betas too (pre-releases). The check reads the release
// list (no token); installing downloads the package,
// checks its SHA-256 against the signature made with the project's private key (the public one is in endpoints.ini;
// without it nothing is installed: the release page opens in the browser), unpacks it into a staging folder and,
// after the program closes, tlender_updater.exe copies it over the installation (keeping the replaced files until it
// worked) and opens the new version. No UI here; also in the tests (a local server).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net_http.h"

// "0.08" < "0.08.1" < "0.09_b" < "0.09" < "0.10" < "1.0". Leading 'v' and "Tlender " are ignored. Returns <0, 0, >0.
int tl_version_compare(const char* a, const char* b);
bool tl_version_is_beta(const char* v); // ends in _b (any case)
// "v0.09" / "Tlender 0.09" -> "0.09".
void tl_version_clean(const char* tag, char* out, size_t cap);

typedef struct UpdateInfo {
    char version[48]; // from the tag
    char tag[64];
    char name[160];
    char* notes;      // the release's text (Markdown; malloc'd; NULL when empty)
    char page_url[512];
    bool draft, prerelease;
    char asset_name[160];
    char asset_url[1024];
    uint64_t asset_size;
    char sig_url[1024];    // <asset>.sig: the ECDSA signature of the package's SHA-256 (hex)
    char sha_url[1024];    // <asset>.sha256: the SHA-256 (hex), when there is no signature
    char files_url[1024];     // <package>.files.txt: every file with its size, SHA-256 and address (the delta update)
    char files_sig_url[1024]; // <package>.files.txt.sig: its signature
} UpdateInfo;

void update_info_free(UpdateInfo* u);
// GitHub's release JSON into u; the package is the first asset whose name matches pattern ('*' wildcards).
bool update_parse_release(const char* json, size_t len, const char* pattern, UpdateInfo* u, char* err, size_t err_cap);
// A release to offer the user: newer than current, not a draft, a pre-release or a beta, with a package.
bool update_is_offer(const UpdateInfo* u, const char* current);
// The channels (Preferences: "Use Tlender Beta Version"): betas are GitHub pre-releases (or versions ending in _b).
// beta on: the newest of any kind, when ahead of current. beta off: only releases, newer than current; or, with a beta
// in use, the release even when older (unticking the box goes back to the release).
bool update_is_offer_channel(const UpdateInfo* u, const char* current, bool beta);
bool update_is_beta(const UpdateInfo* u);
bool update_is_return(const UpdateInfo* u, const char* current); // the offer goes back from a beta to an older release
// The release list (GitHub's /releases, newest first) into the channel's newest with a package; a single release
// object is read as it is. False when there is none.
bool update_parse_channel(const char* json, size_t len, const char* pattern, bool beta, UpdateInfo* u, char* err,
                          size_t err_cap);
// The same from the repository's public release feed (https://github.com/<repo>/releases.atom), which GitHub does not
// count against the API's 60 queries an hour per address (several programs on one connection used them up, 20/11/2026):
// each entry's tag gives the version (a beta by "_b"), the package's name is the pattern with its '*' as the version,
// and its files are the release's downloads by name (<package>, .sig, .sha256, <package without .zip>.files.txt,
// .files.txt.sig: what tools/make_dist.ps1 publishes). No notes (the feed has them as HTML), no size.
bool update_parse_atom(const char* xml, size_t len, const char* repo, const char* pattern, bool beta, UpdateInfo* u,
                       char* err, size_t err_cap);
bool update_wildcard(const char* pattern, const char* s);

// The API and page addresses from [update]: releases_repo ("owner/repo": https://api.github.com/repos/<it>/releases?per_page=100
// and https://github.com/<it>/releases), latest_url overriding the API one (the tests). Empty when neither is set.
void update_endpoint_urls(const char* releases_repo, const char* latest_url, char* api, size_t api_cap, char* page,
                          size_t page_cap);
// GET the releases (update_parse_channel) and pick the channel's newest. False when it could not be read (no
// network...): err says why. update_fetch_latest: the release channel.
bool update_fetch_channel(const char* url, const char* pattern, bool beta, UpdateInfo* u, char* err, size_t err_cap);
// The relay's address for a releases repository: "<relay>/releases?repo=<repo>" (endpoints.ini [update] releases_relay,
// the Cloudflare Worker of the reports). update_fetch_channel asks it first and falls back to the API and the feed.
void update_relay_url(const char* relay, const char* repo, char* out, size_t cap);
bool update_fetch_latest(const char* url, const char* pattern, UpdateInfo* u, char* err, size_t err_cap);

typedef struct UpdateStage {
    char stage_dir[1024]; // where the package was unpacked
    char version[48];
    int files;
    bool delta;          // only the changed and new files were downloaded (the manifest), not the whole package
    uint64_t downloaded; // bytes
    char package[1024];  // Tlender Mobile: the checked APK itself (not unpacked: the system installs it)
} UpdateStage;

// Downloads the package into work_dir, checks it (signature with pubkey_hex, which must be set), and unpacks it into
// work_dir/<version>/files. progress(user, done, total) of the download; false cancels.
bool update_download_and_stage(const UpdateInfo* u, const char* pubkey_hex, const char* work_dir, HttpProgress progress,
                               void* user, UpdateStage* out, char* err, size_t err_cap);
// The same, downloading only what changed when the release has the signed file list (<package>.files.txt, one line
// per file: "<sha256>\t<size>\t<compressed size, 0: stored>\t<url>\t<path>" after "tlender-files 1"): the files of
// install_dir whose SHA-256 differs, and the new ones, each checked against the list, go to the staging folder (the
// installer copies only those). Without the list, or when it fails (not cancelled), the whole package as above.
bool update_download_and_stage_ex(const UpdateInfo* u, const char* pubkey_hex, const char* work_dir,
                                  const char* install_dir, HttpProgress progress, void* user, UpdateStage* out, char* err,
                                  size_t err_cap);
// The check alone: the SHA-256 of the file and its signature (hex) with the public key (hex).
bool update_verify_file(const char* path, const char* sig_hex, const char* pubkey_hex, char* err, size_t err_cap);

// Starts tlender_updater.exe (a copy in work_dir, so it can replace its own file) to wait for this process to end, copy
// stage_dir over install_dir and open exe_name again. Asks for administrator rights when install_dir is not writable.
bool update_launch_installer(const char* work_dir, const UpdateStage* st, const char* install_dir, const char* exe_name,
                             char* err, size_t err_cap);
// The folder of the running executable (UTF-8, no trailing slash).
bool update_exe_dir(char* out, size_t cap);
// A web page in the browser (UTF-8 URL).
void update_open_url(const char* url);
// %LOCALAPPDATA%\Tlender\update (created).
bool update_work_dir(char* out, size_t cap);

// What the last install left (work_dir/result.txt: "ok <version>" or "erro <text>"), read once and removed.
bool update_take_result(const char* work_dir, bool* ok, char* text, size_t cap);

// The installer itself (tlender_updater.exe and the tests): copies every file of stage into install (the replaced
// ones go to install/.tlender_update_old first and come back when something fails). False with the reason.
bool update_install_files(const char* stage, const char* install, int* copied, char* err, size_t err_cap);
// A version usable as a folder name (digits, letters, '.', '_', '-'; no ".."): the release tag comes from the server.
bool update_version_safe(const char* v);
// Removes a folder with everything in it (Windows API only: tlender_updater.exe).
void update_remove_dir(const char* dir);
