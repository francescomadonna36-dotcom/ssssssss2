/* menu_webview.cpp - WebView2 host for the embedded HTML settings menu.
 *
 * A dedicated window thread hosts the page compiled into app.rc. BR_Config
 * provides settings shared with the overlay. Messages are strings:
 *   HTML -> host: set:<key>:<int>, col:<index>:r,g,b,
 *                 drag:<x>,<y>,<dx>,<dy>, dragend:, close:, hello:
 *   host -> HTML: state:<json>, telem:<json>, toast:<text>
 *
 * Launcher mode adds the driver and spoof bridge:
 *   HTML -> host: launcher:hello, launcher:start, launcher:close,
 *                 launcher:minimize, launcher:elevate, launcher:reboot,
 *                 launcher:spoof-log, license:<key>,
 *                 launcher:spoof:<hwid>, launcher:spoof-restore,
 *                 launcher:driver:install, launcher:driver:state
 *   host -> HTML: launcher:accent, launcher:unlocked, launcher:status:<t>,
 *                 launcher:error:<t>, launcher:spoof:<kind>:<t>,
 *                 launcher:driver:<kind>:<t>, launcher:driver:state:<0|1>
 *
 * The driver is external: install runs map-driver.bat from the folder the
 * cheat lives in. The spoof worker needs a manually typed HWID.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <cstdlib>
#include <ctime>
#include <string>
#include <deque>
#include <memory>
#include <cctype>
#include <cmath>

#include "menu_bridge.h"
#include "rr_skin.h"
#include "rr_skin_catalog.h"
#include "rr_capture.h"
#include "app_resources.h"
#include "skeleton_bundle.h"
#include "rr_diag.h"
#include "wv2_cb.h"
#include "rr_game.h"
#include "rr_mem.h"
#include "rr_silent.h"
#include "rr_weapon.h"
#include "rr_unity.h"
#include "license_http.h"
#include "license_device.h"

/* Include the COM declarations before the WebView2 SDK header. */
#include <dwmapi.h>
#include <objbase.h>
#include <rpc.h>
#include <rpcndr.h>
#include <combaseapi.h>
#include "WebView2.h"
#include "wv2_cb_impl.h"
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "WebView2LoaderStatic.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "rpcrt4.lib")

/* Menu window state. */
static HWND              g_hwnd   = NULL;
static ICoreWebView2Environment*         g_env  = nullptr;
static ICoreWebView2*                   g_wv   = nullptr;
static ICoreWebView2Controller*          g_ctl  = nullptr;

static HANDLE  g_thread     = NULL;
static DWORD   g_thread_id  = 0;
static volatile LONG g_quit = 0;
static volatile LONG g_visible = 1;
static bool g_menu_follows_game = false;
static bool    g_dragging   = false;
static bool    g_page_ready = false;
static ULONGLONG g_menu_hide_after = 0;
static unsigned int g_menu_motion_sequence = 0;
static DWORD   g_launcher_ready_at = 0;
static constexpr UINT_PTR kLauncherLoadingTimer = 1;
static constexpr DWORD kLauncherLoadingHoldMs = 2000;
static ULONGLONG g_launcher_loading_started = 0;
static HRESULT g_start_error = S_OK;
static HWND    g_prev_fg = NULL;
static POINT   g_drag_origin= {0,0};   /* Window position at the start of a drag. */
static volatile LONG g_launcher_mode = 0;
static volatile LONG g_launcher_result = 0;
static volatile LONG g_launcher_waiting = 0;
static volatile LONG g_launcher_unlocked = 0;
static volatile LONG g_launcher_admin = 0;
static volatile LONG g_license_busy = 0;
static volatile LONG64 g_license_expires = 0;
static volatile LONG64 g_license_server_now = 0;
static volatile LONG64 g_license_verified_tick = 0;
static std::string g_launcher_key;
static DWORD g_launcher_started = 0;
static DWORD g_launcher_last_probe = 0;
static bool g_config_dirty = false;
static DWORD g_config_changed_at = 0;

static void wv_send(const std::string& msg);
static void reset_config_defaults(BR_Config* config);

static bool load_saved_license_key(std::string& key) {
    wchar_t path[MAX_PATH];
    if (!br_data_path(path, _countof(path), L"license.key")) return false;
    FILE* file = _wfopen(path, L"rb");
    if (!file) return false;
    char line[160] = {};
    bool read = fgets(line, sizeof(line), file) != nullptr;
    fclose(file);
    if (!read) return false;
    line[strcspn(line, "\r\n")] = '\0';
    size_t length = strlen(line);
    if (!length || length > 128) return false;
    for (size_t i = 0; i < length; ++i)
        if (!isalnum((unsigned char)line[i]) && line[i] != '-') return false;
    key.assign(line);
    return true;
}

static bool save_license_key(const std::string& key) {
    wchar_t path[MAX_PATH], temp[MAX_PATH + 20];
    if (!br_data_path(path, _countof(path), L"license.key") ||
        swprintf_s(temp, _countof(temp), L"%ls.%lu.tmp", path, GetCurrentProcessId()) < 0)
        return false;
    FILE* file = _wfopen(temp, L"wb");
    if (!file) return false;
    bool ok = fwrite(key.data(), 1, key.size(), file) == key.size() &&
              fputc('\n', file) != EOF;
    if (fclose(file) != 0) ok = false;
    if (ok && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp);
    return false;
}

static void config_changed() {
    br_config_resume_save();
    g_config_dirty = true;
    g_config_changed_at = GetTickCount();
}

static const int WIN_W = 1110;
static const int WIN_H = 610;
static const int WIN_CORNER_RADIUS = 8;

static void round_menu_window(HWND h) {
    const DWM_WINDOW_CORNER_PREFERENCE preference = DWMWCP_ROUND;
    if (SUCCEEDED(DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE,
                                       &preference, sizeof(preference)))) {
        return;
    }
    RECT rect{};
    if (!GetClientRect(h, &rect)) return;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width < 1 || height < 1) return;
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     WIN_CORNER_RADIUS * 2, WIN_CORNER_RADIUS * 2);
    if (region && !SetWindowRgn(h, region, TRUE)) DeleteObject(region);
}

static void menu_log(const char* stage, HRESULT hr) {
    if (FILE* f = fopen("wv2_error.log", "a")) {
        fprintf(f, "%lu Port menu: %s (0x%08lX)\n",
                GetTickCount(), stage, static_cast<unsigned long>(hr));
        fclose(f);
    }
}

static void menu_failed(const char* stage, HRESULT hr) {
    g_start_error = FAILED(hr) ? hr : E_FAIL;
    menu_log(stage, g_start_error);
    InvalidateRect(g_hwnd, NULL, TRUE);
}

static HRESULT navigate_menu(ICoreWebView2* webview) {
    HMODULE module = GetModuleHandleW(NULL);
    int resource_id = g_launcher_mode ? IDR_LAUNCHER_HTML : IDR_MENU_HTML;
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resource_id), MAKEINTRESOURCEW(10));
    if (!resource) return E_FAIL;
    HGLOBAL data = LoadResource(module, resource);
    const char* bytes = static_cast<const char*>(LockResource(data));
    int size = (int)SizeofResource(module, resource);
    if (!bytes || size <= 0) return E_FAIL;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, size, NULL, 0);
    if (!count) return E_FAIL;
    std::wstring html((size_t)count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, size, &html[0], count))
        return E_FAIL;
    if (g_launcher_mode) {
        HRSRC logo_resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_LAUNCHER_LOGO), MAKEINTRESOURCEW(10));
        if (!logo_resource) return E_FAIL;
        HGLOBAL logo_data = LoadResource(module, logo_resource);
        const unsigned char* logo = static_cast<const unsigned char*>(LockResource(logo_data));
        const DWORD logo_size = SizeofResource(module, logo_resource);
        if (!logo || !logo_size) return E_FAIL;
        static const wchar_t alphabet[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::wstring data_uri = L"data:image/png;base64,";
        data_uri.reserve(data_uri.size() + ((size_t)logo_size + 2) / 3 * 4);
        for (DWORD index = 0; index < logo_size; index += 3) {
            const unsigned a = logo[index];
            const unsigned b = index + 1 < logo_size ? logo[index + 1] : 0;
            const unsigned c = index + 2 < logo_size ? logo[index + 2] : 0;
            data_uri.push_back(alphabet[a >> 2]);
            data_uri.push_back(alphabet[((a & 3) << 4) | (b >> 4)]);
            data_uri.push_back(index + 1 < logo_size ? alphabet[((b & 15) << 2) | (c >> 6)] : L'=');
            data_uri.push_back(index + 2 < logo_size ? alphabet[c & 63] : L'=');
        }
        const std::wstring marker = L"src=\"hexa-logo.png\"";
        const size_t marker_at = html.find(marker);
        if (marker_at == std::wstring::npos) return E_FAIL;
        html.replace(marker_at, marker.size(), L"src=\"" + data_uri + L"\"");
    }
    return webview->NavigateToString(html.c_str());
}

/* JSON serialization helpers. */
static void jcat_int(std::string& s, const char* k, int v, bool first=false){
    char b[96]; snprintf(b,sizeof(b),"%s\"%s\":%d", first?"":",",k,v); s+=b;
}
static void jcat_string_value(std::string& s, const char* value) {
    s += '"';
    for (const unsigned char* p = (const unsigned char*)value; *p; ++p) {
        if (*p == '"' || *p == '\\') s += '\\';
        if (*p >= 32) s += (char)*p;
    }
    s += '"';
}
static void jcat_friends(std::string& s, const BR_Config* b) {
    s += ",\"friends\":[";
    bool first = true;
    for (int i = 0; i < BR_MAX_FRIENDS; ++i) if (b->friends[i].address) {
        if (!first) s += ",";
        s += std::to_string(b->friends[i].id); first = false;
    }
    s += "]";
}
static std::string build_state_json(BR_Config* b) {
    std::string s("{");
#define BR_JSON(field, initial, minimum, maximum) jcat_int(s, #field, b->field, s.size() == 1);
    BR_SETTINGS(BR_JSON)
#undef BR_JSON
    s += ",\"colors\":{";
    for (int i = 0; i < BR_COLOR_COUNT; ++i) {
        char rgb[40];
        snprintf(rgb, sizeof(rgb), "%s\"%d\":[%u,%u,%u]", i ? "," : "", i,
                 (unsigned)b->color[i].rgb[0], (unsigned)b->color[i].rgb[1], (unsigned)b->color[i].rgb[2]);
        s += rgb;
    }
    s += "}}";
    return s;
}

static std::string build_telem_json(BR_Config* b) {
    std::string s("{");
    /* Process attachment precedes discovery. Do not display "No game" while
     * the reader is still inside its first (potentially slow) scan. */
    jcat_int(s,"pid",(int)g_rr_pid,1);
    jcat_int(s,"backend",rr_drv_ready());
    jcat_int(s,"targets",b->telem_targets);
    jcat_int(s,"los",b->telem_los_state);
    jcat_int(s,"capture_menu",b->telem_capture_menu);
    jcat_int(s,"capture_overlay",b->telem_capture_overlay);
    jcat_int(s,"overlay_fps",timeGetTime() - b->telem_fps_at < 2000 ? b->telem_overlay_fps : 0);
    jcat_int(s,"overlay_target",240);
    jcat_int(s,"startup_ms",b->telem_startup_ms);
    jcat_int(s,"startup_fast",b->telem_startup_fast);
    jcat_int(s,"reveal_state",b->telem_reveal_state);
    jcat_int(s,"reveal_fields",b->telem_reveal_fields);
    jcat_int(s,"reveal_skipped",b->telem_reveal_skipped);
    jcat_int(s,"sa_state",rr_silent_status());
    jcat_int(s,"sa_writes",rr_silent_writes());
    jcat_int(s,"recoil_state",rr_weapon_recoil_status());
    jcat_int(s,"spread_state",rr_weapon_spread_status());
    RR_SKIN_OPTION skin_options[RR_SKIN_MAX];
    int skin_count = rr_skin_options(skin_options, RR_SKIN_MAX);
    jcat_int(s,"skin_live_gender",rr_skin_detected_gender());
    s += ",\"skin_catalog\":[";
    for (int i = 0; i < skin_count; ++i) {
        if (i) s += ',';
        jcat_string_value(s, skin_options[i].label);
    }
    s += ']';
    s += ",\"skin_catalog_ids\":[";
    for (int i = 0; i < skin_count; ++i) {
        if (i) s += ',';
        jcat_string_value(s, skin_options[i].id);
    }
    s += ']';
    char skin_status[160] = {0};
    rr_skin_status(skin_status, sizeof(skin_status));
    s += ",\"skin_status\":";
    jcat_string_value(s, skin_status);
    char skeleton_status[160] = {0};
    rr_skeleton_status(skeleton_status, sizeof(skeleton_status));
    s += ",\"skeleton_status\":";
    jcat_string_value(s, skeleton_status);
    jcat_int(s,"skeleton_supported",skeleton_bundle_supported());
    char status[256] = {0};
    game_status(status, sizeof(status));
    s += ",\"reader_status\":\"";
    for (const unsigned char* p = (const unsigned char*)status; *p; ++p) {
        if (*p == '\\' || *p == '"') s += '\\';
        if (*p >= 32) s += (char)*p;
    }
    s += "\"";
    s += "}";
    return s;
}

static void wv_send(const std::string& msg){
    if (msg.rfind("launcher:error:", 0) == 0 ||
        msg.rfind("launcher:status:", 0) == 0)
        rr_diag("LAUNCHER %s", msg.c_str());
    if(!g_wv) return;
    std::wstring w(msg.begin(), msg.end());
    g_wv->PostWebMessageAsString(w.c_str());
}

/* Thumbnail assets stay in the EXE. The HTML remains below WebView2's
 * NavigateToString size limit and receives the images after it is ready. */
static void send_skin_images() {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < IDR_SKIN_COUNT; ++i) {
        const RR_SKIN_CATALOG_ENTRY* entry =
            &rr_skin_catalog[i / RR_SKIN_CATALOG_COUNT][i % RR_SKIN_CATALOG_COUNT];
        HRSRC resource = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_SKIN_FIRST + i), MAKEINTRESOURCEW(10));
        if (!resource) continue;
        HGLOBAL loaded = LoadResource(NULL, resource);
        const unsigned char* bytes = loaded ? (const unsigned char*)LockResource(loaded) : nullptr;
        DWORD length = SizeofResource(NULL, resource);
        if (!bytes || length < 16 || length > 65536 ||
            memcmp(bytes, "RIFF", 4) != 0 || memcmp(bytes + 8, "WEBP", 4) != 0) continue;
        std::string message = std::string("skinimg:") + entry->id + ":";
        message.reserve(message.size() + ((size_t)length + 2) / 3 * 4);
        for (size_t j = 0; j < length; j += 3) {
            unsigned a = bytes[j];
            unsigned b = j + 1 < length ? bytes[j + 1] : 0;
            unsigned c = j + 2 < length ? bytes[j + 2] : 0;
            message += alphabet[a >> 2];
            message += alphabet[((a & 3) << 4) | (b >> 4)];
            message += j + 1 < length ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
            message += j + 2 < length ? alphabet[c & 63] : '=';
        }
        wv_send(message);
    }
    HRSRC preview = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_SKELETON_PREVIEW), MAKEINTRESOURCEW(10));
    HGLOBAL loaded = preview ? LoadResource(NULL, preview) : NULL;
    const unsigned char* bytes = loaded ? (const unsigned char*)LockResource(loaded) : nullptr;
    DWORD length = preview ? SizeofResource(NULL, preview) : 0;
    if (bytes && length > 16 && length < 500000 &&
        memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) == 0) {
        std::string message = "skeletonimg:";
        message.reserve(message.size() + ((size_t)length + 2) / 3 * 4);
        for (size_t j = 0; j < length; j += 3) {
            unsigned a = bytes[j];
            unsigned b = j + 1 < length ? bytes[j + 1] : 0;
            unsigned c = j + 2 < length ? bytes[j + 2] : 0;
            message += alphabet[a >> 2];
            message += alphabet[((a & 3) << 4) | (b >> 4)];
            message += j + 1 < length ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
            message += j + 2 < length ? alphabet[c & 63] : '=';
        }
        wv_send(message);
    }
}

/* ================================================================ */
/* Elevation                                                        */
/* ================================================================ */
static bool is_elevated() {
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation = {0};
    DWORD size = sizeof(elevation);
    bool ok = GetTokenInformation(token, TokenElevation, &elevation, size, &size) != 0;
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

/* ================================================================ */
/* Spoof                                                            */
/* ================================================================ */
#define WM_APP_SPOOF (WM_APP + 2)

/* Codici gia' calcolati: CTL_CODE(9, 21/53/6/7, 0, 0). */
#define SPOOF_FSCTL_SET_SERIAL      0x00090054u
#define SPOOF_FSCTL_SET_SERIAL_ALT  0x000900D4u
#define SPOOF_FSCTL_SET_SERIAL_DEV  0x001C0054u
#define SPOOF_FSCTL_LOCK_VOLUME     0x00090018u
#define SPOOF_FSCTL_UNLOCK_VOLUME   0x0009001Cu
#define SPOOF_FSCTL_DISMOUNT_VOLUME 0x00090000u

#define SPOOF_BPB_NTFS   0x48
#define SPOOF_BPB_EXFAT  0x64
#define SPOOF_BPB_FAT32  0x43
#define SPOOF_BPB_FAT    0x27

#define MACHINE_GUID_KEY L"SOFTWARE\\Microsoft\\Cryptography"
#define SQM_CLIENT_KEY   L"SOFTWARE\\Microsoft\\SQMClient"
#define SUS_CLIENT_KEY   L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsUpdate"
#define HW_PROFILE_KEY   L"SYSTEM\\CurrentControlSet\\Control\\IDConfigDB\\Hardware Profiles\\0001"
#define NET_CLASS_KEY    L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}"
#define WINVER_KEY       L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define BIOS_HIVE_KEY    L"HARDWARE\\DESCRIPTION\\System\\BIOS"

static volatile LONG g_spoof_state = 0;
static DWORD         g_spoof_rng = 0;
static volatile LONG g_driver_busy = 0;

static CRITICAL_SECTION g_q_cs;
static bool g_q_ready = false;
static std::deque<std::string> g_q;

static void spoof_drain(void);

/* Log su file accanto alla licenza. */
static void spoof_log(const char* text) {
    wchar_t path[MAX_PATH];
    if (!br_data_path(path, _countof(path), L"spooflog.txt")) return;
    FILE* f = _wfopen(path, L"a");
    if (!f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(f, "[%02u:%02u:%02u] %s\n", st.wHour, st.wMinute, st.wSecond, text);
    fclose(f);
}

static void spoof_send(const char* kind, const std::string& text) {
    std::string m = std::string("launcher:spoof:") + kind + ":" + text;
    if (g_q_ready) {
        EnterCriticalSection(&g_q_cs);
        g_q.push_back(m);
        LeaveCriticalSection(&g_q_cs);
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_SPOOF, 0, 0);
    spoof_log((std::string(kind) + ": " + text).c_str());
}

static void spoof_note(const char* kind, const char* fmt, ...) {
    char buf[400];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    spoof_send(kind, buf);
}

/* RNG deterministico seminato a ogni run. */
static void spoof_seed() {
    g_spoof_rng = GetTickCount() ^ (GetCurrentProcessId() << 8) ^ 0x9E3779B9u;
    if (!g_spoof_rng) g_spoof_rng = 0x1234567u;
}
static DWORD spoof_next() {
    g_spoof_rng ^= g_spoof_rng << 13;
    g_spoof_rng ^= g_spoof_rng >> 17;
    g_spoof_rng ^= g_spoof_rng << 5;
    return g_spoof_rng;
}
static void spoof_hex(char* out, int n) {
    static const char* H = "0123456789ABCDEF";
    for (int i = 0; i < n; ++i) out[i] = H[spoof_next() & 15];
    out[n] = 0;
}
static void spoof_guid(wchar_t* out, size_t chars) {
    char ba[9], bb[5], bc[5], bd[5], be[13];
    spoof_hex(ba, 8); spoof_hex(bb, 4); spoof_hex(bc, 4); spoof_hex(bd, 4); spoof_hex(be, 12);
    wchar_t a[9], b[5], c[5], d[5], e[13];
    MultiByteToWideChar(CP_ACP, 0, ba, -1, a, 9);
    MultiByteToWideChar(CP_ACP, 0, bb, -1, b, 5);
    MultiByteToWideChar(CP_ACP, 0, bc, -1, c, 5);
    MultiByteToWideChar(CP_ACP, 0, bd, -1, d, 5);
    MultiByteToWideChar(CP_ACP, 0, be, -1, e, 13);
    swprintf_s(out, chars, L"{%s-%s-%s-%s-%s}", a, b, c, d, e);
}

/* Esecuzione con tetto di tempo: il worker non resta mai appeso. */
struct SpoofCall { void (*fn)(void*); void* p; HANDLE done; };

static DWORD WINAPI spoof_call_tramp(LPVOID lp) {
    SpoofCall* c = (SpoofCall*)lp;
    c->fn(c->p);
    SetEvent(c->done);
    return 0;
}

static bool spoof_bounded(void (*fn)(void*), void* p, DWORD ms) {
    SpoofCall* c = (SpoofCall*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SpoofCall));
    if (!c) return false;
    c->fn = fn; c->p = p;
    c->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!c->done) { HeapFree(GetProcessHeap(), 0, c); return false; }

    HANDLE th = CreateThread(NULL, 0, spoof_call_tramp, c, 0, NULL);
    if (!th) { CloseHandle(c->done); HeapFree(GetProcessHeap(), 0, c); return false; }

    DWORD w = WaitForSingleObject(c->done, ms);
    if (w == WAIT_TIMEOUT) { CloseHandle(th); return false; }
    CloseHandle(th);
    CloseHandle(c->done);
    HeapFree(GetProcessHeap(), 0, c);
    return true;
}

/* Cancellazione ricorsiva. */
static void spoof_delete(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return;

    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        wchar_t pat[MAX_PATH];
        swprintf_s(pat, L"%s\\*", path);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                wchar_t full[MAX_PATH];
                swprintf_s(full, L"%s\\%s", path, fd.cFileName);
                spoof_delete(full);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(path);
    } else {
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path);
    }
}

/* Svuota il contenuto di una cartella con una sola chiamata. */
static void spoof_wipe(const wchar_t* dir) {
    if (!dir || !*dir) return;
    if (GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES) return;

    wchar_t from[MAX_PATH + 4] = {0};
    swprintf_s(from, L"%s\\*", dir);

    SHFILEOPSTRUCTW op = {0};
    op.wFunc  = FO_DELETE;
    op.pFrom  = from;
    op.fFlags = FOF_NO_UI | FOF_NOCONFIRMATION;
    SHFileOperationW(&op);
}

/* Registro. */
static bool reg_read_sz(HKEY root, const wchar_t* sub, const wchar_t* name, std::wstring& out) {
    HKEY k = NULL;
    if (RegOpenKeyExW(root, sub, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    wchar_t buf[512] = {0};
    DWORD type = 0, size = sizeof(buf);
    LONG r = RegQueryValueExW(k, name, NULL, &type, (BYTE*)buf, &size);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || type != REG_SZ) return false;
    out.assign(buf);
    return true;
}

static bool reg_write_sz(HKEY root, const wchar_t* sub, const wchar_t* name, const wchar_t* value) {
    HKEY k = NULL;
    if (RegCreateKeyExW(root, sub, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value,
                            (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

/* Backup degli originali. */
static void backup_add(const char* key, const wchar_t* value) {
    wchar_t path[MAX_PATH];
    if (!br_data_path(path, _countof(path), L"spoof_backup.ini")) return;

    FILE* r = _wfopen(path, L"rb");
    if (r) {
        char line[512]; bool found = false;
        while (fgets(line, sizeof(line), r)) {
            if (!strncmp(line, key, strlen(key)) && line[strlen(key)] == '=') { found = true; break; }
        }
        fclose(r);
        if (found) return;
    }

    FILE* f = _wfopen(path, L"ab");
    if (!f) return;
    char utf8[512] = {0};
    WideCharToMultiByte(CP_UTF8, 0, value, -1, utf8, sizeof(utf8), NULL, NULL);
    fprintf(f, "%s=%s\n", key, utf8);
    fclose(f);
}

static bool backup_get(const char* key, wchar_t* out, DWORD chars) {
    wchar_t path[MAX_PATH];
    if (!br_data_path(path, _countof(path), L"spoof_backup.ini")) return false;
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    char line[512]; bool found = false; size_t klen = strlen(key);
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, key, klen) && line[klen] == '=') {
            MultiByteToWideChar(CP_UTF8, 0, line + klen + 1, -1, out, chars);
            found = true; break;
        }
    }
    fclose(f);
    return found;
}

/* Volume. */
static int spoof_fs_offset(const unsigned char* sec) {
    if (!memcmp(sec + 3, "NTFS    ", 8)) return SPOOF_BPB_NTFS;
    if (!memcmp(sec + 3, "EXFAT   ", 8)) return SPOOF_BPB_EXFAT;
    if (!memcmp(sec + 54, "FAT32   ", 8)) return SPOOF_BPB_FAT32;
    if (!memcmp(sec + 54, "FAT     ", 8)) return SPOOF_BPB_FAT;
    if (!memcmp(sec + 54, "FAT16   ", 8)) return SPOOF_BPB_FAT;
    return -1;
}

static bool spoof_system_drive(wchar_t drive) {
    wchar_t win[MAX_PATH];
    DWORD n = GetWindowsDirectoryW(win, _countof(win));
    if (n < 2) return false;
    return win[0] == drive || win[0] == drive + 32;
}

struct SpoofSerialJob { wchar_t drive; DWORD serial; bool ok; DWORD err; };

static void spoof_serial_job(void* p) {
    SpoofSerialJob* j = (SpoofSerialJob*)p;
    wchar_t path[8] = { L'\\', L'\\', L'.', L'\\', j->drive, L':', 0 };

    HANDLE vol = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
    if (vol == INVALID_HANDLE_VALUE) {
        vol = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                          OPEN_EXISTING, 0, NULL);
    }
    if (vol == INVALID_HANDLE_VALUE) { j->err = GetLastError(); j->ok = false; return; }

    struct { ULONG serial; ULONG pad[2]; } info = { j->serial, {0,0} };
    static const DWORD codes[3] = { SPOOF_FSCTL_SET_SERIAL, SPOOF_FSCTL_SET_SERIAL_ALT, SPOOF_FSCTL_SET_SERIAL_DEV };
    DWORD br = 0;
    bool ok = false;
    for (int i = 0; i < 3 && !ok; ++i)
        ok = DeviceIoControl(vol, codes[i], &info, sizeof(info), NULL, 0, &br, NULL) != 0;

    /* Volume non di sistema: smonto e riprovo, cosi' il seriale passa. */
    if (!ok && !spoof_system_drive(j->drive)) {
        if (DeviceIoControl(vol, SPOOF_FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &br, NULL)) {
            for (int i = 0; i < 3 && !ok; ++i)
                ok = DeviceIoControl(vol, codes[i], &info, sizeof(info), NULL, 0, &br, NULL) != 0;
        }
    }

    /* Ultimo tentativo: lock esclusivo del volume. */
    if (!ok) {
        if (DeviceIoControl(vol, SPOOF_FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &br, NULL)) {
            for (int i = 0; i < 3 && !ok; ++i)
                ok = DeviceIoControl(vol, codes[i], &info, sizeof(info), NULL, 0, &br, NULL) != 0;

            /* Ancora nulla: riscrivo il BPB a mano mentre il volume e' bloccato.
             * Funziona anche su C:, dove il boot sector non e' altrimenti scrivibile. */
            if (!ok) {
                unsigned char sec[512];
                DWORD got = 0, put = 0;
                if (ReadFile(vol, sec, sizeof(sec), &got, NULL) && got >= 512) {
                    int off = spoof_fs_offset(sec);
                    if (off > 0) {
                        sec[off + 0] = (unsigned char)(j->serial & 0xFF);
                        sec[off + 1] = (unsigned char)((j->serial >> 8) & 0xFF);
                        sec[off + 2] = (unsigned char)((j->serial >> 16) & 0xFF);
                        sec[off + 3] = (unsigned char)((j->serial >> 24) & 0xFF);
                        SetFilePointer(vol, 0, NULL, FILE_BEGIN);
                        ok = WriteFile(vol, sec, 512, &put, NULL) && put == 512;
                    }
                }
            }
            DeviceIoControl(vol, SPOOF_FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &br, NULL);
        }
    }

    if (!ok) j->err = GetLastError();
    j->ok = ok;
    CloseHandle(vol);
}

/* MAC. */
static bool spoof_is_virtual(const wchar_t* desc) {
    static const wchar_t* names[] = {
        L"wan miniport", L"virtual", L"vmware", L"virtualbox", L"hyper-v", L"loopback",
        L"tap-", L"teredo", L"isatap", L"npcap", L"wintun", L"openvpn", L"wireguard",
        L"zerotier", L"radmin", L"hamachi", L"bluetooth"
    };
    for (const wchar_t* n : names)
        if (StrStrIW(desc, n)) return true;
    return false;
}

static void spoof_mac_job(void* p) {
    int* changed = (int*)p;
    *changed = 0;

    for (int idx = 0; idx < 64; ++idx) {
        wchar_t sub[160];
        swprintf_s(sub, L"%s\\%04d", NET_CLASS_KEY, idx);

        std::wstring desc, id;
        if (!reg_read_sz(HKEY_LOCAL_MACHINE, sub, L"DriverDesc", desc)) continue;
        if (!reg_read_sz(HKEY_LOCAL_MACHINE, sub, L"NetCfgInstanceId", id)) continue;
        if (spoof_is_virtual(desc.c_str())) continue;

        char mac[13];
        spoof_hex(mac, 12);
        mac[0] = "26AE"[spoof_next() & 3];
        mac[1] = "048C"[spoof_next() & 3];
        wchar_t wmac[13];
        MultiByteToWideChar(CP_ACP, 0, mac, -1, wmac, 13);

        if (reg_write_sz(HKEY_LOCAL_MACHINE, sub, L"NetworkAddress", wmac)) ++*changed;
    }
}

/* GUID di sistema. */
static void spoof_guid_job(void* p) {
    int* changed = (int*)p;
    *changed = 0;

    struct Item { const wchar_t* sub; const wchar_t* name; const char* backup; bool braced; };
    static const Item items[] = {
        { MACHINE_GUID_KEY, L"MachineGuid", "MachineGuid", false },
        { SQM_CLIENT_KEY,   L"MachineId",   "MachineId",   true  },
        { SUS_CLIENT_KEY,   L"SusClientId", "SusClientId", true  },
        { HW_PROFILE_KEY,   L"HwProfileGuid", "HwProfileGuid", true },
    };

    for (const Item& it : items) {
        wchar_t g[64];
        spoof_guid(g, _countof(g));
        if (!it.braced && g[0] == L'{') {
            size_t n = wcslen(g);
            memmove(g, g + 1, (n - 1) * sizeof(wchar_t));
            g[n - 2] = 0;
        }
        if (reg_write_sz(HKEY_LOCAL_MACHINE, it.sub, it.name, g)) {
            backup_add(it.backup, g);
            ++*changed;
        }
    }
}

/* SMBIOS: UUID e seriali, stessa lunghezza, in place. */
static void spoof_smbios(void) {
    HKEY k = NULL;
    DWORD cb = 0, type = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\mssmbios\\Data",
                      0, KEY_READ | KEY_WRITE, &k) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(k, L"SMBiosData", NULL, &type, NULL, &cb) != ERROR_SUCCESS ||
        type != REG_BINARY || cb < 64) { RegCloseKey(k); return; }

    BYTE* blob = (BYTE*)HeapAlloc(GetProcessHeap(), 0, cb);
    if (!blob) { RegCloseKey(k); return; }
    DWORD got = cb;
    if (RegQueryValueExW(k, L"SMBiosData", NULL, &type, blob, &got) != ERROR_SUCCESS) {
        HeapFree(GetProcessHeap(), 0, blob); RegCloseKey(k); return;
    }

    DWORD off = 8;                 /* salta l'header RawSMBIOSData */
    int changed = 0;
    while (off + 4 < got) {
        BYTE stype = blob[off], slen = blob[off + 1];
        if (slen < 4 || off + slen >= got) break;

        if ((stype == 1 || stype == 2 || stype == 3) && slen > 8) {
            /* La prima stringa della struttura e' il seriale: la sovrascrivo
             * con la stessa lunghezza, cosi' la tabella non si sposta. */
            DWORD s = off + slen, e = s;
            while (e < got && blob[e]) ++e;
            DWORD n = e - s;
            if (n >= 4) {
                char hex[80];
                if (n > 79) n = 79;
                spoof_hex(hex, (int)n);
                memcpy(blob + s, hex, n);
                ++changed;
            }
            if (stype == 1 && slen >= 0x19) {
                for (int i = 0; i < 16; ++i) blob[off + 8 + i] = (BYTE)spoof_next();
                blob[off + 8 + 6] = (BYTE)((blob[off + 8 + 6] & 0x0F) | 0x40); /* UUID v4 */
                blob[off + 8 + 8] = (BYTE)((blob[off + 8 + 8] & 0x3F) | 0x80); /* variante RFC */
                ++changed;
            }
        }

        DWORD p = off + slen;
        while (p + 1 < got && !(blob[p] == 0 && blob[p + 1] == 0)) ++p;
        off = p + 2;
    }

    if (changed) RegSetValueExW(k, L"SMBiosData", 0, REG_BINARY, blob, got);
    HeapFree(GetProcessHeap(), 0, blob);
    RegCloseKey(k);
}

/* Seriali nella hive BIOS (volatile: si applica al riavvio). */
static void spoof_bios_hive(void) {
    static const wchar_t* names[] = { L"SystemSerialNumber", L"BaseBoardSerialNumber" };
    for (const wchar_t* n : names) {
        char raw[16];
        wchar_t v[16];
        spoof_hex(raw, 10);
        MultiByteToWideChar(CP_ACP, 0, raw, -1, v, 16);
        reg_write_sz(HKEY_LOCAL_MACHINE, BIOS_HIVE_KEY, n, v);
    }
}

/* ProductId, BuildGUID, InstallDate e nome del computer. */
static void spoof_product_id(void) {
    wchar_t pid[40];
    int o = 0;
    for (int g = 0; g < 5; ++g) {
        for (int i = 0; i < 5; ++i) pid[o++] = (wchar_t)(L'0' + (spoof_next() % 10));
        if (g < 4) pid[o++] = L'-';
    }
    pid[o] = 0;
    reg_write_sz(HKEY_LOCAL_MACHINE, WINVER_KEY, L"ProductId", pid);

    wchar_t guid[64];
    spoof_guid(guid, _countof(guid));
    reg_write_sz(HKEY_LOCAL_MACHINE, WINVER_KEY, L"BuildGUID", guid);

    HKEY k = NULL;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, WINVER_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        DWORD days = 1 + spoof_next() % 90;
        DWORD when = (DWORD)time(NULL) - days * 86400u;
        RegSetValueExW(k, L"InstallDate", 0, REG_DWORD, (const BYTE*)&when, sizeof(when));
        RegCloseKey(k);
    }

    char raw[16];
    wchar_t tail[16], name[32];
    spoof_hex(raw, 10);
    MultiByteToWideChar(CP_ACP, 0, raw, -1, tail, 16);
    swprintf_s(name, L"DESKTOP-%s", tail);
    SetComputerNameExW(ComputerNamePhysicalDnsHostname, name);
}

/* Cache di Easy Anti-Cheat: vengono rigenerate al primo avvio. */
static void spoof_eac_caches(void) {
    wchar_t p[MAX_PATH];
    spoof_delete(L"C:\\ProgramData\\EasyAntiCheat");

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, p))) {
        wchar_t w[MAX_PATH];
        swprintf_s(w, L"%s\\EasyAntiCheat", p);
        spoof_delete(w);
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILESX86, NULL, 0, p))) {
        wchar_t w[MAX_PATH];
        swprintf_s(w, L"%s\\EasyAntiCheat\\Certificates", p);
        spoof_delete(w);
    }
}

/* Profili web. */
static void spoof_clean_profile(const wchar_t* base) {
    static const wchar_t* subs[] = {
        L"Cookies", L"Network", L"Local Storage", L"Session Storage",
        L"Service Worker", L"IndexedDB", L"Web Data"
    };
    for (const wchar_t* s : subs) {
        wchar_t p[MAX_PATH];
        swprintf_s(p, L"%s\\%s", base, s);
        spoof_delete(p);
    }
}

static void spoof_clean_browsers(void) {
    wchar_t la[MAX_PATH] = {0};
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, la))) return;

    static const wchar_t* roots[] = {
        L"Google\\Chrome\\User Data",
        L"Microsoft\\Edge\\User Data",
        L"BraveSoftware\\Brave-Browser\\User Data",
        L"Opera Software\\Opera Stable"
    };
    for (const wchar_t* r : roots) {
        wchar_t base[MAX_PATH];
        swprintf_s(base, L"%s\\%s", la, r);
        spoof_clean_profile(base);

        wchar_t pat[MAX_PATH];
        swprintf_s(pat, L"%s\\*", base);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (wcscmp(fd.cFileName, L"Default") && wcsncmp(fd.cFileName, L"Profile", 7)) continue;
            wchar_t prof[MAX_PATH];
            swprintf_s(prof, L"%s\\%s", base, fd.cFileName);
            spoof_clean_profile(prof);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    wchar_t ff[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, ff))) {
        wchar_t base[MAX_PATH];
        swprintf_s(base, L"%s\\Mozilla\\Firefox\\Profiles", ff);
        wchar_t pat[MAX_PATH];
        swprintf_s(pat, L"%s\\*", base);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                wchar_t prof[MAX_PATH], f[MAX_PATH];
                swprintf_s(prof, L"%s\\%s", base, fd.cFileName);
                swprintf_s(f, L"%s\\cookies.sqlite", prof);      spoof_delete(f);
                swprintf_s(f, L"%s\\cookies.sqlite-wal", prof);  spoof_delete(f);
                swprintf_s(f, L"%s\\localstorage", prof);        spoof_delete(f);
                swprintf_s(f, L"%s\\storage", prof);             spoof_delete(f);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
}

/* Steam: chiusura, logout, cache. */
static bool spoof_kill_name(const wchar_t* exe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {0}; pe.dwSize = sizeof(pe);
    bool killed = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exe)) continue;
            HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (p) {
                if (TerminateProcess(p, 0)) killed = true;
                CloseHandle(p);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return killed;
}

static bool spoof_steam_running(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {0}; pe.dwSize = sizeof(pe);
    bool running = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (!_wcsicmp(pe.szExeFile, L"steam.exe") ||
                !_wcsicmp(pe.szExeFile, L"steamwebhelper.exe")) { running = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return running;
}

static void spoof_steam_close(void) {
    if (!spoof_steam_running()) { spoof_send("ok", "Steam was not running"); return; }

    for (int i = 0; i < 20 && spoof_steam_running(); ++i) {
        spoof_kill_name(L"steam.exe");
        spoof_kill_name(L"steamwebhelper.exe");
        spoof_kill_name(L"GameOverlayUI.exe");
        Sleep(500);
    }

    if (spoof_steam_running())
        spoof_send("warn", "Steam is still running: logout was forced, but ssfn files may remain");
    else
        spoof_send("ok", "Steam closed");

    Sleep(1500);
}

static wchar_t* spoof_steam_path(void) {
    static wchar_t steam[MAX_PATH];
    steam[0] = 0;

    HKEY k = NULL;
    DWORD type = 0, cb = sizeof(steam);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        RegQueryValueExW(k, L"SteamPath", NULL, &type, (BYTE*)steam, &cb);
        RegCloseKey(k);
    }
    if (!steam[0]) {
        wchar_t pf[MAX_PATH] = {0};
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILESX86, NULL, 0, pf)))
            swprintf_s(steam, L"%s\\Steam", pf);
    }
    return steam[0] ? steam : NULL;
}

static void spoof_steam_logout(void) {
    wchar_t* steam = spoof_steam_path();
    int removed = 0;
    wchar_t w[MAX_PATH];

    if (steam) {
        swprintf_s(w, L"%s\\ssfn*", steam);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(w, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                wchar_t f[MAX_PATH];
                swprintf_s(f, L"%s\\%s", steam, fd.cFileName);
                if (GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES) { spoof_delete(f); ++removed; }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }

        swprintf_s(w, L"%s\\config\\loginusers.vdf", steam);
        if (GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES) { spoof_delete(w); ++removed; }

        swprintf_s(w, L"%s\\userdata\\*", steam);
        HANDLE u = FindFirstFileW(w, &fd);
        if (u != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                wchar_t lc[MAX_PATH];
                swprintf_s(lc, L"%s\\userdata\\%s\\config\\localconfig.vdf", steam, fd.cFileName);
                spoof_delete(lc);
            } while (FindNextFileW(u, &fd));
            FindClose(u);
        }

        static const wchar_t* caches[] = { L"appcache", L"logs", L"depotcache" };
        for (const wchar_t* c : caches) {
            swprintf_s(w, L"%s\\%s", steam, c);
            spoof_delete(w);
        }
    }

    wchar_t la[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, la))) {
        static const wchar_t* lc[] = { L"htmlcache", L"Cache", L"Code Cache", L"GPUCache", L"ShaderCache" };
        for (const wchar_t* c : lc) {
            swprintf_s(w, L"%s\\Steam\\%s", la, c);
            spoof_delete(w);
        }
        swprintf_s(w, L"%s\\Steam\\ssfn*", la);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(w, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                wchar_t f[MAX_PATH];
                swprintf_s(f, L"%s\\Steam\\%s", la, fd.cFileName);
                spoof_delete(f);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    if (removed) spoof_note("ok", "Steam: %d credential files removed; cache cleared", removed);
    else         spoof_send("warn", "Steam: no credential files found");
}

/* Sistema e tracce. */
static void spoof_clean_system(void) {
    wchar_t p[MAX_PATH] = {0};

    GetTempPathW(_countof(p), p);
    spoof_wipe(p);
    spoof_wipe(L"C:\\Windows\\Temp");
    spoof_wipe(L"C:\\Windows\\Prefetch");

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, p))) {
        wchar_t w[MAX_PATH];
        swprintf_s(w, L"%s\\Microsoft\\Windows\\WER", p);
        spoof_delete(w);
    }
    spoof_delete(L"C:\\ProgramData\\Microsoft\\Windows\\WER");

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, p))) {
        wchar_t w[MAX_PATH];
        swprintf_s(w, L"%s\\Rockstar Games", p);
        spoof_delete(w);
    }
}

static void spoof_clear_traces(void) {
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Kefir");

    wchar_t p[MAX_PATH];
    if (br_data_path(p, _countof(p), L"hotkeys.log")) DeleteFileW(p);
    if (br_data_path(p, _countof(p), L"wv2_error.log")) DeleteFileW(p);
}

/* Job wrapper: le pulizie pesanti girano con tetto di tempo. */
static void spoof_browsers_job(void*) { spoof_clean_browsers(); }
static void spoof_system_job(void*)   { spoof_clean_system(); }
static void spoof_steam_close_job(void*)  { spoof_steam_close(); }
static void spoof_steam_logout_job(void*) { spoof_steam_logout(); }

/* Chiusura gioco e anti-cheat. */
static bool kill_process(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {0}; pe.dwSize = sizeof(pe);
    bool killed = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, name)) continue;
            HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
            if (p) { TerminateProcess(p, 0); CloseHandle(p); killed = true; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return killed;
}

static void close_game(void) {
    static const wchar_t* names[] = {
        L"ROB RUN.exe", L"EasyAntiCheat.exe", L"EasyAntiCheat_EOS.exe", L"start_protected_game.exe"
    };
    bool killed = false;
    for (const wchar_t* n : names) if (kill_process(n)) killed = true;
    if (killed) Sleep(2500);

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (scm) {
        static const wchar_t* svc[] = { L"EasyAntiCheat", L"EasyAntiCheat_EOS" };
        for (const wchar_t* s : svc) {
            SC_HANDLE h = OpenServiceW(scm, s, SERVICE_STOP | SERVICE_QUERY_STATUS);
            if (h) {
                SERVICE_STATUS st = {0};
                ControlService(h, SERVICE_CONTROL_STOP, &st);
                CloseServiceHandle(h);
            }
        }
        CloseServiceHandle(scm);
    }
}

/* ---------------------------------------------------------------- */
/* Driver: map-driver.bat accanto al cheat                           */
/* ---------------------------------------------------------------- */
static void driver_say(const char* kind, const char* fmt, ...) {
    char buf[400];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);

    std::string m = std::string("launcher:driver:") + kind + ":" + buf;
    if (g_q_ready) {
        EnterCriticalSection(&g_q_cs);
        g_q.push_back(m);
        LeaveCriticalSection(&g_q_cs);
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_SPOOF, 0, 0);
    spoof_log((std::string("driver ") + kind + ": " + buf).c_str());
}

static void driver_finish(void) {
    driver_say("end", "");
    InterlockedExchange(&g_driver_busy, 0);
}

/* Percorso di un file nella cartella dell'eseguibile. */
static bool exe_dir_file(wchar_t* out, size_t chars, const wchar_t* name) {
    if (!GetModuleFileNameW(NULL, out, (DWORD)chars)) return false;
    wchar_t* slash = wcsrchr(out, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    size_t len = wcslen(out);
    if (len + wcslen(name) >= chars) return false;
    wcscpy_s(out + len, chars - len, name);
    return true;
}

/* Remove settings without traversing directory junctions. */
static bool fix_remove_children(const std::wstring& folder, bool preserve_license) {
    const std::wstring pattern = folder + L"\\*";
    WIN32_FIND_DATAW entry = {};
    HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool ok = true;
    do {
        if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
        if (preserve_license && !(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            (!_wcsicmp(entry.cFileName, L"license.key") ||
             !_wcsicmp(entry.cFileName, L"license-device.bin") ||
             !_wcsicmp(entry.cFileName, L"spoof_backup.ini"))) continue;
        const std::wstring child = folder + L"\\" + entry.cFileName;
        const bool directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool link = (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (preserve_license && directory && !link &&
            (!_wcsicmp(entry.cFileName, L"WebView2Launcher") ||
             !_wcsicmp(entry.cFileName, L"WebView2Menu") ||
             !_wcsicmp(entry.cFileName, L"skel_backup"))) continue;
        if (directory && !link && !fix_remove_children(child, false)) { ok = false; break; }
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
            SetFileAttributesW(child.c_str(), entry.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
        if (!(directory ? RemoveDirectoryW(child.c_str()) : DeleteFileW(child.c_str()))) {
            ok = false;
            break;
        }
    } while (FindNextFileW(search, &entry));
    const DWORD final_error = GetLastError();
    FindClose(search);
    return ok && final_error == ERROR_NO_MORE_FILES;
}

static void fix_local_settings(BR_Config* config) {
    wchar_t key_path[MAX_PATH] = {};
    if (!br_data_path(key_path, _countof(key_path), L"license.key")) {
        wv_send("launcher:fix:err:Could not locate local settings.");
        return;
    }
    wchar_t* slash = wcsrchr(key_path, L'\\');
    if (!slash) { wv_send("launcher:fix:err:Invalid settings path."); return; }
    *slash = 0;
    const DWORD root_attributes = GetFileAttributesW(key_path);
    if (root_attributes == INVALID_FILE_ATTRIBUTES ||
        !(root_attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (root_attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        wv_send("launcher:fix:err:Settings folder is not a normal directory.");
        return;
    }
    wv_send("launcher:fix:step:Removing local settings...");
    if (!fix_remove_children(key_path, true)) {
        wv_send("launcher:fix:err:Could not remove every settings file. Close other processes and try again.");
        return;
    }
    br_config_forget_until_restart();
    reset_config_defaults(config);
    wv_send("launcher:accent:#2F70FF");
    wv_send("launcher:fix:progress:1/2");
    wv_send("launcher:fix:step:Checking map-driver.bat...");
    wchar_t mapper[MAX_PATH] = {};
    const DWORD mapper_attributes = exe_dir_file(mapper, _countof(mapper), L"map-driver.bat")
        ? GetFileAttributesW(mapper) : INVALID_FILE_ATTRIBUTES;
    const bool mapper_present = mapper_attributes != INVALID_FILE_ATTRIBUTES &&
        (mapper_attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    wv_send("launcher:fix:progress:2/2");
    wv_send(mapper_present
        ? "launcher:fix:done:Local settings reset. License and spoof backup preserved. map-driver.bat found."
        : "launcher:fix:done:Local settings reset. License and spoof backup preserved. map-driver.bat is missing from the launcher folder.");
}

static DWORD WINAPI driver_worker(LPVOID param) {
    (void)param;
    wchar_t path[MAX_PATH], dir[MAX_PATH];

    driver_say("step", "Looking for map-driver.bat...");
    if (!exe_dir_file(path, _countof(path), L"map-driver.bat") ||
        GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        driver_say("err", "Driver files missing. Check that the launcher was extracted correctly.");
        driver_finish();
        return 0;
    }
    wcscpy_s(dir, _countof(dir), path);
    if (wchar_t* s = wcsrchr(dir, L'\\')) *s = 0;

    driver_say("step", "Starting map-driver.bat (approve the UAC prompt)...");
    HINSTANCE r = ShellExecuteW(NULL, L"runas", path, NULL, dir, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        if ((INT_PTR)r == SE_ERR_ACCESSDENIED)
            driver_say("err", "UAC was declined. Restart the launcher as administrator.");
        else
            driver_say("err", "map-driver.bat did not start (error %ld).", (long)(INT_PTR)r);
        driver_finish();
        return 0;
    }

    driver_say("step", "Waiting for the driver...");
    bool ready = false;
    for (int i = 0; i < 240 && !ready; ++i) {
        if (rr_drv_open() || rr_drv_ready()) ready = true;
        else Sleep(500);
    }

    if (ready) {
        driver_say("ok", "Driver ready.");
        driver_say("done", "Installation complete.");
        driver_say("state", "1");
    } else {
        driver_say("warn", "map-driver.bat exited, but the driver is not responding. Restart the PC and try again.");
        driver_say("done", "Installation needs verification.");
    }
    driver_finish();
    return 0;
}

static DWORD remove_driver_service(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return GetLastError();

    SC_HANDLE svc = OpenServiceW(scm, L"SmxRingDrv", SERVICE_ALL_ACCESS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        return err == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : err;
    }

    SERVICE_STATUS st = {0};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);

    for (int i = 0; i < 40; ++i) {
        SERVICE_STATUS_PROCESS ssp = {0};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (BYTE*)&ssp, sizeof(ssp), &needed)) break;
        if (ssp.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(250);
    }

    DWORD err = 0;
    if (!DeleteService(svc)) {
        DWORD e = GetLastError();
        if (e != ERROR_SERVICE_MARKED_FOR_DELETE) err = e;
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return err;
}

static bool game_running(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {0}; pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (!_wcsicmp(pe.szExeFile, L"ROB RUN.exe")) { found = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static void try_launch_now(void) {
    if (!g_launcher_unlocked || g_launcher_waiting) return;

    const LONG64 expiry = InterlockedCompareExchange64(&g_license_expires, 0, 0);
    const LONG64 server_now = InterlockedCompareExchange64(&g_license_server_now, 0, 0);
    const LONG64 verified_tick = InterlockedCompareExchange64(&g_license_verified_tick, 0, 0);
    const LONG64 elapsed = ((LONG64)GetTickCount64() - verified_tick) / 1000;
    if (!g_launcher_admin && expiry > 0 && server_now > 0 &&
        server_now + elapsed >= expiry) {
        wv_send("launcher:error:This license has expired.");
        return;
    }

    if (!rr_drv_open()) {
        wv_send("launcher:error:Install the driver before launching.");
        return;
    }
    if (rr_attach("ROB RUN.exe")) {
        wv_send("launcher:error:Close ROB RUN before launching.");
        return;
    }

    const int originals_ok = skeleton_bundle_restore();
    rr_diag("launcher: original game bundles restored=%d", originals_ok);
    if (!originals_ok) {
        wv_send("launcher:error:Could not verify or restore the installed ROB RUN asset files.");
        return;
    }

    HINSTANCE opened = ShellExecuteW(g_hwnd, L"open", L"steam://run/4262460", NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)opened <= 32) {
        wv_send("launcher:error:Could not start ROB RUN through Steam. Check that Steam is installed.");
        return;
    }
    g_launcher_started = GetTickCount();
    g_launcher_last_probe = g_launcher_started - 500;
    InterlockedExchange(&g_launcher_waiting, 1);
    wv_send("launcher:status:Waiting for the game...");
}

/* Worker spoof. */
static DWORD WINAPI spoof_worker(LPVOID param) {
    std::string hwid = param ? (const char*)param : "";
    delete[] (char*)param;
    InterlockedExchange(&g_spoof_state, 1);
    spoof_seed();

    if (!is_elevated()) {
        spoof_send("needadmin", "Spoof needs administrator rights. Restart the launcher elevated.");
        spoof_send("end", "");
        InterlockedExchange(&g_spoof_state, 0);
        return 0;
    }

    spoof_send("step", "Closing Steam...");
    spoof_bounded(spoof_steam_close_job, NULL, 25000);

    spoof_send("step", "Closing the game and Easy Anti-Cheat...");
    close_game();

    spoof_send("step", "Backing up identifiers...");
    {
        std::wstring cur;
        if (reg_read_sz(HKEY_LOCAL_MACHINE, MACHINE_GUID_KEY, L"MachineGuid", cur))
            backup_add("MachineGuid", cur.c_str());
        if (reg_read_sz(HKEY_LOCAL_MACHINE, SQM_CLIENT_KEY, L"MachineId", cur))
            backup_add("MachineId", cur.c_str());
        if (reg_read_sz(HKEY_LOCAL_MACHINE, SUS_CLIENT_KEY, L"SusClientId", cur))
            backup_add("SusClientId", cur.c_str());
        if (reg_read_sz(HKEY_LOCAL_MACHINE, HW_PROFILE_KEY, L"HwProfileGuid", cur))
            backup_add("HwProfileGuid", cur.c_str());
    }
    spoof_send("ok", "Original identifiers saved in spoof_backup.ini");

    spoof_send("step", "Volume...");
    {
        int done = 0;
        for (wchar_t d = L'C'; d <= L'H'; ++d) {
            wchar_t root[4] = { d, L':', L'\\', 0 };
            if (GetDriveTypeW(root) != DRIVE_FIXED) continue;

            char msg[96];
            snprintf(msg, sizeof(msg), "Volume %c: processing...", (char)d);
            spoof_send("step", msg);

            SpoofSerialJob sj;
            sj.drive = d; sj.serial = spoof_next(); sj.ok = false; sj.err = 0;

            if (spoof_bounded(spoof_serial_job, &sj, 15000) && sj.ok) {
                snprintf(msg, sizeof(msg), "Volume %c: serial changed", (char)d);
                spoof_send("ok", msg);
                wchar_t key[8], hex[16];
                swprintf_s(key, L"Vol_%c", d);
                swprintf_s(hex, L"%08lX", (unsigned long)sj.serial);
                char k[8]; WideCharToMultiByte(CP_ACP, 0, key, -1, k, sizeof(k), NULL, NULL);
                backup_add(k, hex);
                ++done;
            } else {
                snprintf(msg, sizeof(msg), "Volume %c: skipped (error %lu)", (char)d, (unsigned long)sj.err);
                spoof_send("warn", msg);
            }
        }
        if (!done) spoof_send("warn", "No volumes changed");
    }

    spoof_send("step", "SMBIOS and BIOS serials...");
    spoof_smbios();
    spoof_bios_hive();
    spoof_send("ok", "SMBIOS and BIOS serials changed (effective after restart)");

    spoof_send("step", "ProductId, BuildGUID and PC name...");
    spoof_product_id();
    spoof_send("ok", "Software identifiers changed");

    spoof_send("step", "Network adapters...");
    {
        int changed = 0;
        if (spoof_bounded(spoof_mac_job, &changed, 15000) && changed)
            spoof_note("ok", "MAC addresses changed on %d adapters", changed);
        else
            spoof_send("warn", "MAC: no writable physical adapters found");
    }

    spoof_send("step", "System GUIDs...");
    {
        int changed = 0;
        if (spoof_bounded(spoof_guid_job, &changed, 10000) && changed)
            spoof_note("ok", "%d GUIDs changed", changed);
        else
            spoof_send("warn", "GUID: write access denied");
    }

    spoof_send("step", "Easy Anti-Cheat cache...");
    spoof_eac_caches();
    spoof_send("ok", "EAC cache removed");

    spoof_send("step", "Browser...");
    spoof_bounded(spoof_browsers_job, NULL, 25000);
    spoof_send("ok", "Browsers cleaned");

    spoof_send("step", "System and games...");
    spoof_bounded(spoof_system_job, NULL, 40000);
    spoof_send("ok", "System and game caches cleaned");

    spoof_send("step", "Steam logout and cache...");
    spoof_bounded(spoof_steam_logout_job, NULL, 30000);

    spoof_send("step", "Clearing traces...");
    spoof_clear_traces();
    spoof_send("ok", "Traces removed");

    if (!hwid.empty()) spoof_note("ok", "Reference HWID: %s", hwid.c_str());

    spoof_send("done", "Completed. Restart before launching the game: SMBIOS and volume serial changes apply at boot.");
    spoof_send("end", "");
    InterlockedExchange(&g_spoof_state, 0);
    return 0;
}

/* Worker ripristino. */
static DWORD WINAPI spoof_restore_worker(LPVOID) {
    InterlockedExchange(&g_spoof_state, 1);

    spoof_send("step", "Restoring identifiers...");
    wchar_t value[128];

    struct Item { const char* backup; const wchar_t* sub; const wchar_t* name; };
    static const Item items[] = {
        { "MachineGuid",   MACHINE_GUID_KEY, L"MachineGuid" },
        { "MachineId",     SQM_CLIENT_KEY,   L"MachineId" },
        { "SusClientId",   SUS_CLIENT_KEY,   L"SusClientId" },
        { "HwProfileGuid", HW_PROFILE_KEY,   L"HwProfileGuid" },
    };
    for (const Item& it : items) {
        if (backup_get(it.backup, value, _countof(value)))
            reg_write_sz(HKEY_LOCAL_MACHINE, it.sub, it.name, value);
    }
    spoof_send("ok", "GUIDs restored");

    spoof_send("step", "Restoring volumes...");
    for (wchar_t d = L'C'; d <= L'H'; ++d) {
        wchar_t key[8];
        swprintf_s(key, L"Vol_%c", d);
        char k[8]; WideCharToMultiByte(CP_ACP, 0, key, -1, k, sizeof(k), NULL, NULL);
        if (!backup_get(k, value, _countof(value))) continue;

        SpoofSerialJob sj;
        sj.drive = d; sj.serial = wcstoul(value, NULL, 16); sj.ok = false; sj.err = 0;
        if (spoof_bounded(spoof_serial_job, &sj, 15000) && sj.ok)
            spoof_note("ok", "Volume %c restored", (char)d);
        else
            spoof_note("warn", "Volume %c could not be restored", (char)d);
    }

    spoof_send("done", "Restore complete. Restart the PC.");
    spoof_send("end", "");
    InterlockedExchange(&g_spoof_state, 0);
    return 0;
}

/* HWID obbligatorio: nessun fallback automatico. */
static void start_spoof(std::string hwid) {
    if (InterlockedCompareExchange(&g_spoof_state, 1, 0) != 0) {
        spoof_send("warn", "Spoof is already running");
        return;
    }
    if (hwid.size() > 64) hwid = hwid.substr(0, 64);
    if (hwid.empty()) {
        spoof_send("err", "Enter a fake HWID; one is not generated automatically.");
        InterlockedExchange(&g_spoof_state, 0);
        return;
    }

    char* copy = new char[hwid.size() + 1];
    memcpy(copy, hwid.c_str(), hwid.size() + 1);

    HANDLE th = CreateThread(NULL, 0, spoof_worker, copy, 0, NULL);
    if (!th) { delete[] copy; InterlockedExchange(&g_spoof_state, 0); spoof_send("err", "Could not create the worker thread"); return; }
    CloseHandle(th);
}

static void start_restore(void) {
    if (InterlockedCompareExchange(&g_spoof_state, 1, 0) != 0) {
        spoof_send("warn", "Operation already in progress");
        return;
    }
    HANDLE th = CreateThread(NULL, 0, spoof_restore_worker, NULL, 0, NULL);
    if (!th) { InterlockedExchange(&g_spoof_state, 0); spoof_send("err", "Could not create the worker thread"); return; }
    CloseHandle(th);
}

static void spoof_drain(void) {
    if (!g_q_ready) return;
    std::deque<std::string> local;
    EnterCriticalSection(&g_q_cs);
    local.swap(g_q);
    LeaveCriticalSection(&g_q_cs);
    for (auto& m : local) wv_send(m);
}

/* License requests run off the UI thread; only the window thread talks to WebView2. */
enum LicenseKind { LICENSE_VERIFY, LICENSE_CREATE, LICENSE_LIST, LICENSE_SEARCH,
                   LICENSE_REVOKE, LICENSE_RESET_DEVICE };
struct LicenseWork {
    LicenseKind kind;
    std::string key;
    std::string argument;
};

static void license_send(const std::string& message) {
    if (!g_q_ready) return;
    EnterCriticalSection(&g_q_cs);
    g_q.push_back(message);
    LeaveCriticalSection(&g_q_cs);
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_SPOOF, 0, 0);
}

static bool license_key_chars(const std::string& key) {
    if (key.empty() || key.size() > 128) return false;
    for (unsigned char c : key)
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
            !(c >= '0' && c <= '9') && c != '-') return false;
    return true;
}

static LONG64 license_json_number(const std::string& json, const char* name) {
    std::string marker = std::string("\"") + name + "\":";
    size_t position = json.find(marker);
    if (position == std::string::npos) return 0;
    position += marker.size();
    if (position >= json.size() || json[position] < '0' || json[position] > '9') return 0;
    char* end = nullptr;
    unsigned long long value = _strtoui64(json.c_str() + position, &end, 10);
    return end == json.c_str() + position || value > 0x7fffffffffffffffULL
        ? 0 : (LONG64)value;
}

static LONG64 license_current_server_time() {
    const LONG64 base = InterlockedCompareExchange64(&g_license_server_now, 0, 0);
    const LONG64 tick = InterlockedCompareExchange64(&g_license_verified_tick, 0, 0);
    return base > 0 ? base + ((LONG64)GetTickCount64() - tick) / 1000 : 0;
}

static std::string license_unlock_message() {
    if (g_launcher_admin) return "launcher:unlocked:admin";
    const LONG64 expiry = InterlockedCompareExchange64(&g_license_expires, 0, 0);
    return "launcher:unlocked:user:" + std::to_string((long long)expiry) +
           ":" + std::to_string((long long)license_current_server_time());
}

static DWORD WINAPI license_worker(LPVOID context) {
    std::unique_ptr<LicenseWork> work(static_cast<LicenseWork*>(context));
    std::string request;
    if (work->kind == LICENSE_VERIFY) {
        request = "{\"action\":\"validate\",\"key\":\"" + work->key + "\"";
        if (work->key.compare(0, 7, "HX-ADM-") != 0) {
            wchar_t path[MAX_PATH] = {};
            std::string token;
            if (!br_data_path(path, _countof(path), L"license-device.bin") ||
                !license_device_token(path, token)) {
                InterlockedExchange(&g_license_busy, 0);
                license_send("launcher:error:Could not access this PC's license identity.");
                return 0;
            }
            request += ",\"device_token\":\"" + token + "\"";
        }
        request += "}";
    }
    else if (work->kind == LICENSE_CREATE)
        request = "{\"action\":\"create\",\"admin_key\":\"" + work->key +
                  "\",\"duration\":\"" + work->argument + "\"}";
    else if (work->kind == LICENSE_LIST)
        request = "{\"action\":\"list\",\"admin_key\":\"" + work->key + "\"}";
    else if (work->kind == LICENSE_SEARCH)
        request = "{\"action\":\"search\",\"admin_key\":\"" + work->key +
                  "\",\"query\":\"" + work->argument + "\"}";
    else if (work->kind == LICENSE_REVOKE)
        request = "{\"action\":\"revoke\",\"admin_key\":\"" + work->key +
                  "\",\"id\":\"" + work->argument + "\"}";
    else
        request = "{\"action\":\"reset_device\",\"admin_key\":\"" + work->key +
                  "\",\"id\":\"" + work->argument + "\"}";

    std::string response;
    std::string message;
    DWORD status = 0;
    bool connected = license_http_post(request, response, status);
    if (work->kind == LICENSE_VERIFY) {
        if (!connected || status != 200) {
            message = "launcher:error:Could not verify the key online. Check your connection and try again.";
        } else if (response.find("\"valid\":true") == std::string::npos) {
            message = response.find("\"reason\":\"expired\"") != std::string::npos
                ? "launcher:error:This license has expired."
                : response.find("\"reason\":\"device_mismatch\"") != std::string::npos
                    ? "launcher:error:Device doesn't match. Ask the admin to reset this license."
                : response.find("\"reason\":\"device_required\"") != std::string::npos
                    ? "launcher:error:This license requires a device identity."
                : "launcher:error:Invalid license key. Try again.";
        } else if (!save_license_key(work->key)) {
            message = "launcher:error:Could not save the key in LocalAppData.";
        } else {
            bool admin = response.find("\"role\":\"admin\"") != std::string::npos;
            LONG64 expiry = license_json_number(response, "expires_at");
            LONG64 server_now = license_json_number(response, "server_now");
            if (!server_now) server_now = (LONG64)time(nullptr);
            InterlockedExchange64(&g_license_expires, expiry);
            InterlockedExchange64(&g_license_server_now, server_now);
            InterlockedExchange64(&g_license_verified_tick, (LONG64)GetTickCount64());
            InterlockedExchange(&g_launcher_admin, admin ? 1 : 0);
            InterlockedExchange(&g_launcher_unlocked, 1);
            message = license_unlock_message();
        }
    } else if (!connected || status < 200 || status >= 300) {
        message = "launcher:admin:error:License service unavailable or admin access denied.";
    } else if (work->kind == LICENSE_CREATE) {
        message = "launcher:admin:create:" + response;
    } else if (work->kind == LICENSE_LIST) {
        message = "launcher:admin:list:" + response;
    } else if (work->kind == LICENSE_SEARCH) {
        message = "launcher:admin:search:" + response;
    } else if (work->kind == LICENSE_REVOKE) {
        message = "launcher:admin:revoke:" + response;
    } else {
        message = "launcher:admin:reset:" + response;
    }
    InterlockedExchange(&g_license_busy, 0);
    license_send(message);
    return 0;
}

static void start_license_job(LicenseKind kind, const std::string& key,
                              const std::string& argument = std::string()) {
    const bool admin_action = kind != LICENSE_VERIFY;
    if (!license_key_chars(key)) {
        wv_send(admin_action ? "launcher:admin:error:Invalid admin key."
                             : "launcher:error:Invalid license key format.");
        return;
    }
    if (InterlockedCompareExchange(&g_license_busy, 1, 0) != 0) {
        wv_send(admin_action ? "launcher:admin:error:Another license request is running."
                             : "launcher:error:License verification is already running.");
        return;
    }
    std::unique_ptr<LicenseWork> work(new LicenseWork{kind, key, argument});
    HANDLE thread = CreateThread(nullptr, 0, license_worker, work.get(), 0, nullptr);
    if (thread) {
        work.release();
        CloseHandle(thread);
    } else {
        InterlockedExchange(&g_license_busy, 0);
        wv_send(admin_action ? "launcher:admin:error:Could not start the request."
                             : "launcher:error:Could not start license verification.");
    }
}

static void start_driver(bool install) {
    (void)install;
    if (!g_launcher_unlocked) {
        wv_send("launcher:driver:err:Enter a license key first.");
        wv_send("launcher:driver:end:");
        return;
    }
    if (InterlockedCompareExchange(&g_driver_busy, 1, 0) != 0) {
        wv_send("launcher:driver:err:A driver operation is already in progress.");
        wv_send("launcher:driver:end:");
        return;
    }
    HANDLE th = CreateThread(NULL, 0, driver_worker, NULL, 0, NULL);
    if (th) { CloseHandle(th); return; }
    InterlockedExchange(&g_driver_busy, 0);
    wv_send("launcher:driver:err:Could not create the worker thread.");
    wv_send("launcher:driver:end:");
}

/* Integer setting fields are resolved by name through the shared schema. */
/* Messages sent from the HTML page. */
static HRESULT STDMETHODCALLTYPE msg_cb(ICoreWebView2* sender,
    ICoreWebView2WebMessageReceivedEventArgs* args, void* ctx)
{
    (void)sender;(void)ctx;
    if(!args) return S_OK;
    LPWSTR w = nullptr;
    if(FAILED(args->TryGetWebMessageAsString(&w)) || !w) return S_OK;
    std::string msg;
    for(const wchar_t* p=w; *p; ++p){
        if(*p<128) msg+=(char)*p;
    }
    CoTaskMemFree(w);
    BR_Config* b = br_get();

    /* Split the message at the first colon into command and body. */
    size_t c1 = msg.find(':');
    if(c1==std::string::npos) return S_OK;
    std::string cmd = msg.substr(0,c1), body = msg.substr(c1+1);

    if (g_launcher_mode && cmd != "drag" && cmd != "dragend") {
        if (cmd == "launcher") {
            if (body == "hello") {
                g_page_ready = true;
                g_launcher_ready_at = GetTickCount();
                g_start_error = S_OK;
                char color[48];
                snprintf(color, sizeof(color), "launcher:accent:#%06X", b->launcher_accent_color & 0xFFFFFF);
                wv_send(color);
                if (g_launcher_unlocked) {
                    wv_send(license_unlock_message());
                } else {
                    std::string saved;
                    if (load_saved_license_key(saved)) {
                        g_launcher_key = saved;
                        wv_send("launcher:license:checking");
                        start_license_job(LICENSE_VERIFY, saved);
                    }
                }
                {
                    char state[48];
                    snprintf(state, sizeof(state), "launcher:driver:state:%d", rr_drv_ready() ? 1 : 0);
                    wv_send(state);
                }
            } else if (body == "buy-key") {
                HINSTANCE opened = ShellExecuteW(g_hwnd, L"open",
                    L"https://discord.gg/HBY9AHmCy8", NULL, NULL, SW_SHOWNORMAL);
                if ((INT_PTR)opened <= 32)
                    wv_send("launcher:buy-key-error");
            } else if (body == "close") {
                InterlockedExchange(&g_quit, 1);
            } else if (body == "minimize" && g_hwnd) {
                ShowWindow(g_hwnd, SW_MINIMIZE);
            } else if (body == "start" && g_launcher_unlocked) {
                try_launch_now();
            } else if (body == "elevate") {
                wchar_t exe[MAX_PATH];
                GetModuleFileNameW(NULL, exe, _countof(exe));
                HINSTANCE r = ShellExecuteW(g_hwnd, L"runas", exe, NULL, NULL, SW_SHOWNORMAL);
                if ((INT_PTR)r > 32) InterlockedExchange(&g_quit, 1);
                else wv_send("launcher:error:Elevation refused.");
            } else if (body == "reboot") {
                system("shutdown /r /t 3");
            } else if (body == "spoof-log") {
                wchar_t p[MAX_PATH];
                if (br_data_path(p, _countof(p), L"spooflog.txt"))
                    ShellExecuteW(g_hwnd, L"open", L"notepad.exe", p, NULL, SW_SHOWNORMAL);
            } else if (body == "driver:install") {
                start_driver(true);
            } else if (body == "driver:remove") {
                start_driver(false);
            } else if (body == "driver:state") {
                char state[48];
                snprintf(state, sizeof(state), "launcher:driver:state:%d", rr_drv_ready() ? 1 : 0);
                wv_send(state);
            } else if (body == "fix" && g_launcher_unlocked) {
                fix_local_settings(b);
            } else if (body == "admin:list" && g_launcher_unlocked && g_launcher_admin) {
                start_license_job(LICENSE_LIST, g_launcher_key);
            } else if (!body.compare(0, 13, "admin:search:") &&
                       g_launcher_unlocked && g_launcher_admin) {
                std::string query = body.substr(13);
                if (query.size() >= 4 && license_key_chars(query))
                    start_license_job(LICENSE_SEARCH, g_launcher_key, query);
                else wv_send("launcher:admin:error:Enter at least four key characters.");
            } else if (!body.compare(0, 13, "admin:create:") &&
                       g_launcher_unlocked && g_launcher_admin) {
                std::string duration = body.substr(13);
                if (duration == "1day" || duration == "3days" || duration == "1week" ||
                    duration == "1month" || duration == "lifetime")
                    start_license_job(LICENSE_CREATE, g_launcher_key, duration);
                else wv_send("launcher:admin:error:Choose a valid duration.");
            } else if (!body.compare(0, 13, "admin:revoke:") &&
                       g_launcher_unlocked && g_launcher_admin) {
                std::string id = body.substr(13);
                bool valid_id = id.size() == 64;
                for (unsigned char ch : id)
                    if (!isxdigit(ch)) valid_id = false;
                if (valid_id) start_license_job(LICENSE_REVOKE, g_launcher_key, id);
                else wv_send("launcher:admin:error:Invalid license ID.");
            } else if (!body.compare(0, 12, "admin:reset:") &&
                       g_launcher_unlocked && g_launcher_admin) {
                std::string id = body.substr(12);
                bool valid_id = id.size() == 64;
                for (unsigned char ch : id)
                    if (!isxdigit(ch)) valid_id = false;
                if (valid_id) start_license_job(LICENSE_RESET_DEVICE, g_launcher_key, id);
                else wv_send("launcher:admin:error:Invalid license ID.");
            } else if (body == "spoof" || !body.compare(0, 6, "spoof:")) {
                if (!g_launcher_unlocked) wv_send("launcher:spoof:err:Enter a license key first.");
                else start_spoof(body.size() > 6 ? body.substr(6) : "");
            } else if (body == "spoof-restore") {
                start_restore();
            }
        } else if (cmd == "accent" && g_launcher_unlocked && body.size() == 7 && body[0] == '#') {
            char* end = nullptr;
            unsigned long color = strtoul(body.c_str() + 1, &end, 16);
            if (end == body.c_str() + body.size() && color <= 0xFFFFFFul) {
                b->launcher_accent_color = (int)color;
                br_config_resume_save();
                br_config_save();
            }
        } else if (cmd == "license" && !g_launcher_unlocked) {
            g_launcher_key = body;
            start_license_job(LICENSE_VERIFY, body);
        }
        return S_OK;
    }

    if (cmd == "friend") {
        if (body == "clear") {
            br_exclude_friend(-1, 0);
            wv_send("state:" + build_state_json(b));
            wv_send("toast:All friend exclusions removed");
        } else {
            size_t cut = body.find(':');
            std::string action = body.substr(0,cut);
            const char* value = cut == std::string::npos ? "" : body.c_str()+cut+1;
            char* end = nullptr; long id = strtol(value, &end, 10);
            if (end != value && !*end && id >= 0 &&
                (action == "add" || action == "remove") &&
                br_exclude_friend((int)id, action == "add")) {
                wv_send("state:" + build_state_json(b));
                wv_send(action == "add" ? "toast:Friend excluded" : "toast:Player exclusion removed");
            } else wv_send("toast:Player unavailable or exclusion list full");
        }
    }
    else if (cmd == "skinpick") {
        int gender = -1, choice = -1;
        char trailing = 0;
        if (sscanf(body.c_str(), "%d:%d%c", &gender, &choice, &trailing) == 2 &&
            (gender == 0 || gender == 1) &&
            choice >= 0 && choice <= RR_SKIN_CATALOG_COUNT) {
            b->skin_gender = gender;
            b->skin_choice = choice;
            b->skin_outfit = 0;
            b->skin_catalog_v2 = 1;
            config_changed();
            wv_send("state:" + build_state_json(b));
        }
    }
    else if (cmd == "set") {
        size_t c2 = body.find(':');
        if (c2 != std::string::npos) {
            std::string key = body.substr(0, c2);
            int value = atoi(body.substr(c2 + 1).c_str());
            if (key == "instant_inventory_reveal") {
                if (br_config_set(b, key.c_str(), value)) {
                    config_changed();
                    if (!b->instant_inventory_reveal) game_inventory_reveal_restore();
                }
            } else {
                if (br_config_set(b, key.c_str(), value)) {
                    config_changed();
                    if (key == "aa_legit" || key == "aa_on" ||
                        (b->aa_legit && (key == "aa_smooth" || key == "aa_fov_px")))
                        wv_send("state:" + build_state_json(b));
                }
            }
        }
    }
    else if (cmd == "col") {
        int index, red, green, blue;
        if (sscanf(body.c_str(), "%d:%d,%d,%d", &index, &red, &green, &blue) == 4 &&
            index >= 0 && index < BR_COLOR_COUNT && index != 14 &&
            (unsigned)red <= 255 && (unsigned)green <= 255 && (unsigned)blue <= 255) {
            b->color[index].rgb[0] = (unsigned char)red;
            b->color[index].rgb[1] = (unsigned char)green;
            b->color[index].rgb[2] = (unsigned char)blue;
            config_changed();
        }
    }
    else if(cmd=="drag"){
        /* The page sends total displacement from the start of the drag. Apply it
         * to the original window position; adding it to the current position would
         * count earlier movement again.
         */
        int sx=0, sy=0, dx=0, dy=0;
        if(sscanf(body.c_str(),"%d,%d,%d,%d",&sx,&sy,&dx,&dy)==4){
            if(!g_dragging){
                g_dragging=true;
                /* Remember the window position once, when the drag begins. */
                RECT wr; GetWindowRect(g_hwnd,&wr);
                g_drag_origin.x=wr.left; g_drag_origin.y=wr.top;
            }
            SetWindowPos(g_hwnd,NULL,
                         g_drag_origin.x+dx, g_drag_origin.y+dy,
                         0,0, SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            (void)sx; (void)sy;
        }
    }
    else if(cmd=="dragend"){
        g_dragging=false;
        g_drag_origin.x=g_drag_origin.y=0;
    }
    else if(cmd=="close"){
        br_set_menu_visible(0);
    }
    else if (cmd == "menu-motion-done") {
        if (g_menu_hide_after && body == std::to_string(g_menu_motion_sequence))
            g_menu_hide_after = GetTickCount64();
    }
    else if (cmd == "hello") {
        if (!g_page_ready) menu_log("embedded menu ready", S_OK);
        g_page_ready = true;
        g_start_error = S_OK;
        wv_send("state:" + build_state_json(b));
        wv_send("telem:" + build_telem_json(b));
        send_skin_images();
    }
    return S_OK;
}

/* The WebView2 event handler above applies page commands to shared settings. */

static HBITMAP g_launcher_loading_pattern = NULL;

static void clear_launcher_loading_pattern() {
    if (g_launcher_loading_pattern) DeleteObject(g_launcher_loading_pattern);
    g_launcher_loading_pattern = NULL;
}

static HBITMAP launcher_loading_pattern(HDC dc, int width, int height) {
    BITMAP existing = {};
    if (g_launcher_loading_pattern &&
        GetObjectW(g_launcher_loading_pattern, sizeof(existing), &existing) &&
        existing.bmWidth == width && existing.bmHeight == height) {
        return g_launcher_loading_pattern;
    }
    clear_launcher_loading_pattern();

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return NULL;
    }

    // Same top-right origin, 78 px ring spacing, and glow as launcher.html.
    const double glow_radius = 0.4 * std::hypot(static_cast<double>(width), static_cast<double>(height));
    DWORD* pixel = static_cast<DWORD*>(bits);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const double dx = width - x - 0.5;
            const double dy = y + 0.5;
            const double distance = std::sqrt(dx * dx + dy * dy);
            const double phase = std::fmod(distance, 78.0);
            const double ring_edge = phase < 74.0 ? phase - 73.0 : phase <= 75.0 ? 1.0 : 76.0 - phase;
            const double ring = ring_edge > 0.0 ? ring_edge * (18.0 / 255.0) : 0.0;
            const double glow = distance < glow_radius
                ? (1.0 - distance / glow_radius) * (22.0 / 255.0) : 0.0;

            const double gray = 10.0 + 136.0 * ring;
            const double blue = 11.0 + 141.0 * ring;
            const DWORD rg = static_cast<DWORD>(gray + (103.0 - gray) * glow + 0.5);
            const DWORD b = static_cast<DWORD>(blue + (109.0 - blue) * glow + 0.5);
            *pixel++ = (rg << 16) | (rg << 8) | b;
        }
    }
    g_launcher_loading_pattern = bitmap;
    return bitmap;
}

static void draw_launcher_loading_background(HDC dc, int width, int height) {
    HBITMAP pattern = launcher_loading_pattern(dc, width, height);
    HDC image_dc = pattern ? CreateCompatibleDC(dc) : NULL;
    if (image_dc) {
        HGDIOBJ previous = SelectObject(image_dc, pattern);
        BitBlt(dc, 0, 0, width, height, image_dc, 0, 0, SRCCOPY);
        SelectObject(image_dc, previous);
        DeleteDC(image_dc);
    } else {
        const RECT bounds = {0, 0, width, height};
        SetDCBrushColor(dc, RGB(10, 10, 11));
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
}

static void paint_launcher_loading(HDC dc, const RECT& rect) {
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return;

    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP bitmap = buffer ? CreateCompatibleBitmap(dc, width, height) : NULL;
    HDC target = bitmap ? buffer : dc;
    HGDIOBJ previous_bitmap = bitmap ? SelectObject(buffer, bitmap) : NULL;
    draw_launcher_loading_background(target, width, height);

    const ULONGLONG elapsed = g_launcher_loading_started ?
        GetTickCount64() - g_launcher_loading_started : 240;
    const int intro = elapsed < 240 ? static_cast<int>(elapsed) : 240;
    const int offset = 8 * (240 - intro) / 240;
    const int center = height / 2 + offset;
    RECT label = {0, center - 25, width, center + 2};
    const int shade = 88 + 155 * intro / 240;
    SetBkMode(target, TRANSPARENT);
    SetTextColor(target, RGB(shade, shade, shade));
    HFONT font = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ previous_font = font ? SelectObject(target, font) : NULL;
    DrawTextW(target, L"Loading undetected.core", -1, &label,
              DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    if (previous_font) SelectObject(target, previous_font);
    if (font) DeleteObject(font);

    HGDIOBJ previous_brush = SelectObject(target, GetStockObject(DC_BRUSH));
    HGDIOBJ previous_pen = SelectObject(target, GetStockObject(NULL_PEN));
    const int active_dot = static_cast<int>((elapsed / 145) % 3);
    for (int i = 0; i < 3; ++i) {
        const bool active = i == active_dot;
        const int x = width / 2 + (i - 1) * 13;
        const int radius = active ? 4 : 3;
        SetDCBrushColor(target, active ? RGB(175, 135, 250) : RGB(81, 58, 121));
        Ellipse(target, x - radius, center + 16 - radius,
                x + radius, center + 16 + radius);
    }
    SelectObject(target, previous_pen);
    SelectObject(target, previous_brush);

    if (bitmap) {
        BitBlt(dc, 0, 0, width, height, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, previous_bitmap);
        DeleteObject(bitmap);
    }
    if (buffer) DeleteDC(buffer);
}

/* Window messages and dragging. */
static LRESULT WINAPI wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l){
    switch(m){
    case WM_TIMER:
        if (w == kLauncherLoadingTimer) {
            if (g_launcher_mode && SUCCEEDED(g_start_error) &&
                (!g_page_ready || g_launcher_ready_at)) {
                InvalidateRect(h, NULL, FALSE);
            } else {
                KillTimer(h, kLauncherLoadingTimer);
            }
            return 0;
        }
        break;
    case WM_APP_SPOOF:
        spoof_drain();
        return 0;
    case WM_SIZE:
        round_menu_window(h);
        if (g_ctl) {
            RECT bounds{};
            GetClientRect(h, &bounds);
            g_ctl->put_Bounds(bounds);
        }
        return 0;
    case WM_DESTROY:
        clear_launcher_loading_pattern();
        PostQuitMessage(0);
        break;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(h, &paint);
        if (!g_launcher_mode) {
            SetDCBrushColor(dc, RGB(10, 10, 11));
            FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        if (FAILED(g_start_error) || !g_page_ready || (g_launcher_mode && g_launcher_ready_at &&
            GetTickCount() - g_launcher_ready_at < kLauncherLoadingHoldMs)) {
            RECT rect;
            GetClientRect(h, &rect);
            if (g_launcher_mode && SUCCEEDED(g_start_error)) {
                paint_launcher_loading(dc, rect);
                EndPaint(h, &paint);
                return 0;
            }
            FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetTextColor(dc, RGB(241, 235, 251));
            SetBkMode(dc, TRANSPARENT);
            const wchar_t* text = FAILED(g_start_error)
                ? L"undetected.core could not open WebView2. Check wv2_error.log. Press Alt+F4 to close."
                : g_launcher_mode ? L"Loading undetected.core Launcher..." : L"Loading undetected.core Menu...";
            DrawTextW(dc, text, -1, &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
        EndPaint(h, &paint);
        return 0;
    }
    }
    return DefWindowProcW(h,m,w,l);
}

static HRESULT controller_ready(HRESULT hr, ICoreWebView2Controller* controller) {
    if (FAILED(hr) || !controller) {
        menu_failed("create browser controller", hr);
        return S_OK;
    }
    g_ctl = controller;
    g_ctl->AddRef();
    RECT bounds;
    GetClientRect(g_hwnd, &bounds);
    g_ctl->put_Bounds(bounds);
    g_ctl->put_IsVisible(FALSE);
    if (!g_launcher_mode) {
        ICoreWebView2Controller2* appearance = nullptr;
        if (SUCCEEDED(g_ctl->QueryInterface(IID_PPV_ARGS(&appearance)))) {
            appearance->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, 10, 10, 11});
            appearance->Release();
        }
    }

    hr = g_ctl->get_CoreWebView2(&g_wv);
    if (SUCCEEDED(hr) && g_wv) {
        auto handler = MakeMsgCb([](ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) {
            return msg_cb(sender, args, nullptr);
        });
        EventRegistrationToken token{};
        hr = g_wv->add_WebMessageReceived(handler, &token);
        handler->Release();
        if (SUCCEEDED(hr)) hr = navigate_menu(g_wv);
    } else if (SUCCEEDED(hr)) {
        hr = E_FAIL;
    }
    if (FAILED(hr)) {
        g_ctl->put_IsVisible(FALSE);
        menu_failed("open embedded menu", hr);
    }
    return S_OK;
}

static void start_webview(const wchar_t* data_dir, bool allow_retry);

static void browser_start_failed(HRESULT hr, bool allow_retry) {
    wchar_t fallback[MAX_PATH];
    DWORD length = GetTempPathW(_countof(fallback), fallback);
    if (allow_retry && length && length < _countof(fallback) &&
        swprintf_s(fallback + length, _countof(fallback) - length,
                   L"RRToolPortWebView2_%lu", GetCurrentProcessId()) >= 0) {
        menu_log("retry browser with a separate profile", hr);
        start_webview(fallback, false);
        return;
    }
    menu_failed("create browser environment", hr);
}

static void start_webview(const wchar_t* data_dir, bool allow_retry) {
    auto handler = MakeEnvCb([allow_retry](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            browser_start_failed(FAILED(hr) ? hr : E_FAIL, allow_retry);
            return S_OK;
        }
        g_env = env;
        g_env->AddRef();
        auto controller = MakeCtlCb(controller_ready);
        hr = env->CreateCoreWebView2Controller(g_hwnd, controller);
        controller->Release();
        if (FAILED(hr)) menu_failed("request browser controller", hr);
        return S_OK;
    });
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, data_dir, nullptr, handler);
    handler->Release();
    if (FAILED(hr)) browser_start_failed(hr, allow_retry);
}

static bool game_or_menu_is_foreground(HWND foreground) {
    if (!foreground || !g_rr_pid) return false;
    if (GetAncestor(foreground, GA_ROOT) == g_hwnd) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    return pid == g_rr_pid;
}

/* Menu window thread. */
static DWORD WINAPI menu_thread(LPVOID){
    /* Initialize COM on this thread before creating WebView2. A failed COM
     * initialization can leave the host window visible with no rendered page.
     */
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) { menu_log("initialize COM", com); return 1; }
    WNDCLASSEXW wc={0};
    wc.cbSize=sizeof(wc); wc.style=CS_CLASSDC;
    wc.lpfnWndProc=wnd_proc; wc.hInstance=GetModuleHandleW(NULL);
    wc.lpszClassName=L"mrzvCoreWebMenu";
    wc.hCursor=LoadCursorW(NULL,(LPCWSTR)IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);

    int sw=GetSystemMetrics(SM_CXSCREEN), sh=GetSystemMetrics(SM_CYSCREEN);
    int width = g_launcher_mode ? 870 : WIN_W;
    int height = g_launcher_mode ? 547 : WIN_H;
    if (width > sw - 32) width = sw - 32;
    if (height > sh - 32) height = sh - 32;
    g_hwnd=CreateWindowExW(
        g_launcher_mode ? WS_EX_APPWINDOW : (WS_EX_TOPMOST|WS_EX_TOOLWINDOW),
        wc.lpszClassName, g_launcher_mode ? L"undetected.core" : L"undetected.core Menu",
        WS_POPUP | WS_CLIPCHILDREN,
        sw/2-width/2, sh/2-height/2, width, height,
        NULL,NULL,wc.hInstance,NULL);
    if(!g_hwnd) {
        menu_log("create menu window", HRESULT_FROM_WIN32(GetLastError()));
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        CoUninitialize();
        return 1;
    }
    round_menu_window(g_hwnd);

    wchar_t data_dir[MAX_PATH];
    bool have_profile_root = rr_data_directory(data_dir, _countof(data_dir)) != 0;
    if (!have_profile_root) {
        const DWORD length = GetTempPathW(_countof(data_dir), data_dir);
        have_profile_root = length && length < _countof(data_dir);
    }
    if (!have_profile_root ||
        wcscat_s(data_dir, g_launcher_mode ? L"\\WebView2Launcher" : L"\\WebView2Menu") != 0) {
        menu_failed("resolve browser profile directory", E_FAIL);
    } else if (g_launcher_mode) {
        start_webview(data_dir, true);
    }

    BR_Config* b = br_get();
    DWORD last_telem=0;
    RR_CaptureState capture = {-1, 0, 0};
    b->telem_capture_menu = rr_capture_update(g_hwnd, b->streamer_mode, &capture);
    DWORD shown_at = 0;
    ULONGLONG menu_browser_started_at = 0;
    bool menu_browser_visible = false;
    g_menu_hide_after = 0;
    g_launcher_loading_started = 0;

    MSG msg; ZeroMemory(&msg,sizeof(msg));
    while(msg.message!=WM_QUIT && !g_quit){
        spoof_drain();
        if (!g_launcher_mode && g_config_dirty && GetTickCount() - g_config_changed_at >= 600) {
            if (br_config_save()) g_config_dirty = false;
            else g_config_changed_at = GetTickCount();
        }
        b->telem_capture_menu = rr_capture_update(g_hwnd, b->streamer_mode, &capture);
        if(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)){
            TranslateMessage(&msg); DispatchMessageW(&msg); continue;
        }
        const bool requested_visible = InterlockedCompareExchange(&g_visible, 0, 0) != 0;
        const HWND foreground = g_menu_follows_game ? GetForegroundWindow() : NULL;
        const bool focus_lost = g_menu_follows_game && !game_or_menu_is_foreground(foreground);
        if (!requested_visible || focus_lost) {
            if (requested_visible) br_set_menu_visible(0);
            if (IsWindowVisible(g_hwnd)) {
                if (!focus_lost && !g_launcher_mode && g_ctl && g_wv &&
                    g_page_ready && SUCCEEDED(g_start_error)) {
                    const ULONGLONG now = GetTickCount64();
                    if (!g_menu_hide_after) {
                        g_menu_hide_after = now + 260;
                        wv_send("menu-motion:close:" + std::to_string(++g_menu_motion_sequence));
                    }
                    if (now < g_menu_hide_after) {
                        MsgWaitForMultipleObjectsEx(0, NULL, 15, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                        continue;
                    }
                }
                g_menu_hide_after = 0;
                if (g_ctl) g_ctl->put_IsVisible(FALSE);
                menu_browser_visible = false;
                const bool restore_focus = !g_menu_follows_game ||
                    (!focus_lost && GetAncestor(foreground, GA_ROOT) == g_hwnd);
                ShowWindow(g_hwnd, SW_HIDE);
                if (restore_focus && g_prev_fg && IsWindow(g_prev_fg))
                    SetForegroundWindow(g_prev_fg);
                g_prev_fg = NULL;
            }
            MsgWaitForMultipleObjectsEx(0, NULL, 80, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            continue;
        }
        // Create the in-game browser only on the first request to open the menu.
        if (!g_launcher_mode && !g_page_ready && SUCCEEDED(g_start_error)) {
            const ULONGLONG now = GetTickCount64();
            if (!menu_browser_started_at) {
                menu_browser_started_at = now;
                start_webview(data_dir, true);
            }
            if (SUCCEEDED(g_start_error)) {
                if (now - menu_browser_started_at < 15000) {
                    MsgWaitForMultipleObjectsEx(0, NULL, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                    continue;
                }
                menu_failed("wait for embedded menu", HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            }
        }

        const bool reopening = g_menu_hide_after != 0;
        g_menu_hide_after = 0;
        const bool was_hidden = !IsWindowVisible(g_hwnd);
        const bool show_menu_browser = !g_launcher_mode && !menu_browser_visible &&
            g_ctl && g_page_ready && SUCCEEDED(g_start_error);
        if (show_menu_browser) {
            // Prepare the browser before exposing the parent window.
            const HRESULT result = g_ctl->put_IsVisible(TRUE);
            menu_browser_visible = SUCCEEDED(result);
            if (!menu_browser_visible) menu_failed("show embedded menu", result);
        }
        if (was_hidden) {
            shown_at = GetTickCount();
            if (g_launcher_mode && (!g_page_ready || g_launcher_ready_at) && SUCCEEDED(g_start_error)) {
                BOOL animate = TRUE;
                SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
                if (animate && SetTimer(g_hwnd, kLauncherLoadingTimer, 30, NULL))
                    g_launcher_loading_started = GetTickCount64();
            }
            g_prev_fg = GetForegroundWindow();
            SetWindowPos(g_hwnd, g_launcher_mode ? HWND_TOP : HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
        }
        if (!g_launcher_mode && menu_browser_visible &&
            (was_hidden || show_menu_browser || reopening)) {
            InvalidateRect(g_hwnd, NULL, FALSE);
            wv_send("menu-motion:open");
        }

        DWORD now=GetTickCount();
        if (g_launcher_mode && g_ctl && g_page_ready && g_launcher_ready_at &&
            now - g_launcher_ready_at >= kLauncherLoadingHoldMs) {
            KillTimer(g_hwnd, kLauncherLoadingTimer);
            clear_launcher_loading_pattern();
            if (SUCCEEDED(g_ctl->put_IsVisible(TRUE))) wv_send("launcher:license-visible");
            g_launcher_ready_at = 0;
            InvalidateRect(g_hwnd, NULL, FALSE);
        }
        if (g_launcher_mode && !g_page_ready && SUCCEEDED(g_start_error) && now - shown_at > 15000) {
            if (g_ctl) g_ctl->put_IsVisible(FALSE);
            menu_failed("wait for embedded menu", HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        }
        if (g_launcher_mode && g_launcher_waiting && now - g_launcher_last_probe >= 500) {
            g_launcher_last_probe = now;
            if (rr_attach("ROB RUN.exe")) {
                InterlockedExchange(&g_launcher_result, g_launcher_admin ? 1 : 2);
                InterlockedExchange(&g_quit, 1);
                continue;
            }
            if (now - g_launcher_started >= 120000) {
                InterlockedExchange(&g_launcher_waiting, 0);
                wv_send("launcher:error:ROB RUN did not open within two minutes. Check Steam, then try again.");
            }
        }
        if(!g_launcher_mode && g_wv && now-last_telem>500){
            last_telem=now;
            wv_send("telem:"+build_telem_json(b));
        }
        /* Wake for input immediately instead of leaving messages queued until
           the fixed sleep ends. The timeout still services telemetry. */
        MsgWaitForMultipleObjectsEx(0, NULL, 15, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }

    if (!g_launcher_mode && g_config_dirty && br_config_save()) g_config_dirty = false;
    if(g_ctl){ g_ctl->Close(); g_ctl->Release(); g_ctl=nullptr; }
    if(g_wv){ g_wv->Release(); g_wv=nullptr; }
    if(g_env){ g_env->Release(); g_env=nullptr; }
    DestroyWindow(g_hwnd);
    g_hwnd = NULL;
    UnregisterClassW(L"mrzvCoreWebMenu",GetModuleHandleW(NULL));
    CoUninitialize();
    return 0;
}

/* Public menu bridge. */
static BR_Config g_br_inst;
static volatile LONG g_br_inited = 0;

static void reset_config_defaults(BR_Config* config) {
    ZeroMemory(config, sizeof(*config));
    config->magic = BR_MAGIC;
    config->version = BR_VERSION;
#define BR_DEFAULT(field, initial, minimum, maximum) config->field = initial;
    BR_SETTINGS(BR_DEFAULT)
#undef BR_DEFAULT
    config->menu_open = 1;
    static const unsigned char palette[BR_COLOR_COUNT][3] = {
        { 86,168,255},{255, 86, 86},{120,255,140},{ 86,255,246},
        {158,158,158},{255,255,255},{255,255,255},{255,255,255},
        {255,255,255},{255,255,255},{255,255,255},{120,255,140},
        {255,176, 66},{139, 92,246},{255,255,255},
        { 90,170,255},{200,230,200},{255, 86, 86},
        {218,153,255},{ 86,255,246},
    };
    for (int i = 0; i < BR_COLOR_COUNT; ++i) {
        config->color[i].rgb[0] = palette[i][0];
        config->color[i].rgb[1] = palette[i][1];
        config->color[i].rgb[2] = palette[i][2];
    }
}

BR_Config* br_get(void){
    if(InterlockedCompareExchange(&g_br_inited,1,0)==0){
        reset_config_defaults(&g_br_inst);
        InitializeCriticalSection(&g_q_cs);
        g_q_ready = true;
    }
    return &g_br_inst;
}

int br_start_menu(int follow_game){
    if(g_thread) return 0;
    g_menu_follows_game = follow_game != 0;
    g_quit=0;
    g_page_ready=false;
    g_launcher_ready_at=0;
    g_start_error=S_OK;
    g_dragging=false;
    g_config_dirty=false;
    g_thread=CreateThread(NULL,0,menu_thread,NULL,0,&g_thread_id);
    return g_thread?0:1;
}
int br_launcher_run(void){
    rr_diag("LAUNCHER opened");
    if (g_thread) return 0;
    InterlockedExchange(&g_launcher_mode, 1);
    InterlockedExchange(&g_launcher_result, 0);
    InterlockedExchange(&g_launcher_waiting, 0);
    InterlockedExchange(&g_launcher_unlocked, 0);
    InterlockedExchange(&g_launcher_admin, 0);
    InterlockedExchange(&g_license_busy, 0);
    InterlockedExchange64(&g_license_expires, 0);
    InterlockedExchange64(&g_license_server_now, 0);
    InterlockedExchange64(&g_license_verified_tick, 0);
    g_launcher_key.clear();
    InterlockedExchange(&g_visible, 1);
    if (br_start_menu(0)) {
        rr_diag("LAUNCHER WebView window creation failed");
        InterlockedExchange(&g_launcher_mode, 0);
        return 0;
    }
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread); g_thread=NULL;
    int result=(int)InterlockedCompareExchange(&g_launcher_result, 0, 0);
    rr_diag("LAUNCHER closed result=%d", result);
    InterlockedExchange(&g_launcher_mode, 0);
    return result;
}
void br_stop_menu(void){
    if(!g_thread) return;
    g_quit=1;
    if(g_hwnd) PostMessageW(g_hwnd,WM_NULL,0,0);
    WaitForSingleObject(g_thread,3000);
    CloseHandle(g_thread); g_thread=NULL;
}
void br_request_toggle(void){
    br_set_menu_visible(!InterlockedCompareExchange(&g_visible, 0, 0));
}

void br_set_menu_visible(int visible) {
    br_get()->menu_open = visible != 0;
    int was_visible = (int)InterlockedExchange(&g_visible, visible != 0);
    if (visible && !was_visible && !g_launcher_mode)
        rr_skin_request_refresh();
    if (g_hwnd) PostMessageW(g_hwnd, WM_NULL, 0, 0);
}
