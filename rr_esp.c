/* rr_esp.c - ROB RUN overlay entry point and application lifecycle.
 *
 * Owns the window, hotkeys, configuration, worker threads and diagnostic
 * command dispatch. rr_game.c supplies snapshots, rr_draw.c renders them,
 * and menu_webview.cpp hosts the embedded HTML settings page. The transport
 * in rr_mem.c sends game-memory requests to the SmxRing driver.
 *
 * Offline modes: --menu, --demo and --selftest.
 * Other diagnostics may attach to a process, use the driver or modify state;
 * read their implementations before running them.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <mmsystem.h>
#include <tlhelp32.h>      /* Thread enumeration for diagnostic requests. */
#include <stdio.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

#include "menu_bridge.h"
#include "rr_skin.h"
#include "skeleton_bundle.h"
#include "rr_capture.h"
#include "rr_frame_pacing.h"
#include "gpu.h"
#include "rr_mem.h"
#include "rr_diag.h"
#include "rr_spawn.h"      /* Process-hide helper; success depends on the mapped driver. */

/* A focus-return event requests a rescan because scene pointers may have
 * changed while the game was inactive. The reader consumes the flag.
 */
static volatile LONG g_rescan_now = 0;
#include "rr_unity.h"
#include "rr_chain.h"
#include "rr_game.h"
#include "rr_draw.h"
#include "rr_aim.h"
#include "rr_weapon.h"
#include "rr_noclip.h"
#include "rr_silent.h"
#include "rr_los.h"
#include "rr_find.h"
#include "robrun_offsets.h"
#include "robrun_sdk_offsets.h"

#pragma comment(lib, "winmm.lib")

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

#define GAME_EXE      "ROB RUN.exe"

static HWND  g_hwnd   = NULL;
static int   g_sw = 0, g_sh = 0;
static volatile LONG g_quit = 0;

/* Snapshot. */

static CRITICAL_SECTION g_cs;
static RR_PLAYER g_buf[2][RR_MAX_PLAYERS];
static RR_CAMERA g_cam[2];
static int       g_nbuf[2];
static int       g_front = 0;
static unsigned  g_snapshot_seq;
static int       g_nrender = 0;
static RR_PLAYER g_render[RR_MAX_PLAYERS];
static RR_CAMERA g_rcam;
/* Read only the published snapshot; opening the menu never scans game memory. */
int br_player_list(BR_PlayerEntry* output, int capacity) {
    int n = 0;
    if (!output || capacity < 1) return 0;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_nrender && n < capacity; ++i) {
        const RR_PLAYER* p = &g_render[i];
        if (!p->valid || p->local || p->is_vehicle || p->is_loot || !p->addr || p->id < 0) continue;
        float x, y;
        int crosshair = 1000000;
        if (g_rcam.valid && game_w2s(&g_rcam, &p->head, g_sw, g_sh, &x, &y)) {
            float d = hypotf(x - g_sw * .5f, y - g_sh * .5f);
            if (isfinite(d) && d < 1000000) crosshair = (int)d;
        }
        output[n].id = p->id;
        output[n].address = p->addr;
        output[n].distance = isfinite(p->dist) && p->dist >= 0 && p->dist < 1000000 ? (int)p->dist : -1;
        output[n].crosshair = crosshair;
        ++n;
    }
    LeaveCriticalSection(&g_cs);
    /* Small stable insertion sort, closest to crosshair first. */
    for (int i = 1; i < n; ++i) {
        BR_PlayerEntry item = output[i]; int j = i;
        while (j > 0 && output[j-1].crosshair > item.crosshair) { output[j] = output[j-1]; --j; }
        output[j] = item;
    }
    return n;
}
int br_exclude_friend(int id, int excluded) {
    if (id == -1) { hexa_friends_clear(); return 1; }
    RR_PLAYER player = {0};
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_nrender; ++i) {
        const RR_PLAYER* p = &g_render[i];
        if (p->valid && !p->local && !p->is_vehicle && !p->is_loot && p->id == id) {
            player = *p;
            break;
        }
    }
    LeaveCriticalSection(&g_cs);
    return hexa_friend_set(&player, excluded);
}
static DWORD     g_snapshot_at;
static volatile LONG g_repaint_pending;
static volatile LONG g_present_retry;
static volatile LONG g_game_ok = 0;
static int g_show_footer = 1;   /* status line: useful while probing, hide once it works */

/* Hotkeys can arrive through WM_HOTKEY, Raw Input, a low-level hook or
 * GetAsyncKeyState polling. Each source is logged to distinguish missing
 * input from a failed action. Held-key state and a debounce interval combine
 * duplicate deliveries into one action.
 */
static int g_hk_menu = 0, g_hk_esp = 0, g_hk_quit = 0;
static HHOOK g_kb_hook = NULL;
static DWORD g_hk_last[4] = { 0, 0, 0, 0 };
/* 1 while the physical key is held. Set when a press is acted on, cleared by
 * the release. This is what makes a held key one action instead of a stream. */
static volatile LONG g_hk_down[4] = { 0, 0, 0, 0 };
static long g_cashfind_bad;

static void hexa_log_hotkey(const char* fmt, ...) {
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) *(slash + 1) = 0; else path[0] = 0;
    strncat(path, "hotkeys.log", MAX_PATH - strlen(path) - 1);
    FILE* f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%lu ", (unsigned long)GetTickCount());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}


static void hexa_handle_hotkey(int id) {
    BR_Config* b = br_get();
    if (id == 1) {
        br_request_toggle();
        hexa_log_hotkey("INSERT menu=%s", b->menu_open ? "open" : "closed");
        if (b->menu_open) g_show_footer = 1;
    } else if (id == 2) {
        b->enabled = !b->enabled;
        hexa_log_hotkey("F1 esp=%s", b->enabled ? "on" : "off");
    } else if (id == 3) {
        hexa_log_hotkey("END quit");
        InterlockedExchange(&g_quit, 1);
        if (g_hwnd) PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
    }
}

static int hexa_hotkey_id_from_vk(int vk) {
    if (vk == VK_INSERT) return 1;
    if (vk == VK_F1) return 2;
    if (vk == VK_END) return 3;
    return 0;
}

static void hexa_release_hotkey(int id) {
    if (id < 1 || id > 3) return;
    InterlockedExchange(&g_hk_down[id], 0);
}

static void hexa_dispatch_hotkey(int id, const char* src) {
    DWORD now, prev, age;
    int was_down;
    if (id < 1 || id > 3) return;
    now = GetTickCount();

    /* Ignore auto-repeat while the key is down. Release clears the state;
     * a timeout recovers if the release event was lost.
     */
    was_down = (int)InterlockedCompareExchange(&g_hk_down[id], 1, 0);
    prev = (DWORD)InterlockedExchange((volatile LONG*)&g_hk_last[id], (LONG)now);
    age = now - prev;

    if (was_down && age < 2000) {
        hexa_log_hotkey("key id=%d src=%s held, ignored", id, src);
        return;
    }
    /* Use an atomic exchange because input sources can run on different
     * threads. Only one caller should act on a duplicate delivery.
     */
    if (age < 300) {
        hexa_log_hotkey("key id=%d src=%s debounced (age=%lu)", id, src, (unsigned long)age);
        return;
    }
    hexa_log_hotkey("key id=%d src=%s act (age=%lu)", id, src, (unsigned long)age);
    hexa_handle_hotkey(id);
}

/* Low-level hook: catches the key even when another process (the game) owns
 * the foreground and even when RegisterHotKey was refused. */

static LRESULT CALLBACK hexa_keyboard_hook_callback(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)l;
        if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) {
            int id = hexa_hotkey_id_from_vk((int)k->vkCode);
            if (id) PostMessageA(g_hwnd, WM_APP + 2, (WPARAM)id, 0);
        } else if (w == WM_KEYUP || w == WM_SYSKEYUP) {
            /* The release is what separates a real second press from the
             * auto-repeat stream a held key produces. Without it, holding
             * F1 flips the ESP on and off for as long as it is held. */
            int id = hexa_hotkey_id_from_vk((int)k->vkCode);
            if (id) PostMessageA(g_hwnd, WM_APP + 3, (WPARAM)id, 0);
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int hexa_game_has_focus(void) {
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return g_rr_pid && pid == g_rr_pid;
}

typedef struct { DWORD pid; HWND window; long area; } GAME_WINDOW_SEARCH;
static BOOL CALLBACK hexa_find_game_window(HWND window, LPARAM param) {
    GAME_WINDOW_SEARCH* s = (GAME_WINDOW_SEARCH*)param;
    DWORD pid = 0; RECT rc;
    GetWindowThreadProcessId(window, &pid);
    if (pid != s->pid || !IsWindowVisible(window) || IsIconic(window) ||
        GetWindow(window, GW_OWNER) || !GetClientRect(window, &rc)) return TRUE;
    long width = rc.right - rc.left, height = rc.bottom - rc.top;
    if (width > 100 && height > 100 && width * height > s->area) {
        s->area = width * height; s->window = window;
    }
    return TRUE;
}

static void hexa_sync_game_window(void) {
    if (!g_hwnd) return;
    if (!hexa_game_has_focus()) {
        if (IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, SW_HIDE);
        return;
    }
    static DWORD cached_pid;
    static HWND cached_window;
    DWORD owner = 0;
    if (cached_window) GetWindowThreadProcessId(cached_window, &owner);
    if (cached_pid != g_rr_pid || !IsWindow(cached_window) || owner != g_rr_pid ||
        !IsWindowVisible(cached_window) || IsIconic(cached_window)) {
        GAME_WINDOW_SEARCH s = { g_rr_pid, NULL, 0 };
        EnumWindows(hexa_find_game_window, (LPARAM)&s);
        cached_window = s.window;
        cached_pid = g_rr_pid;
    }
    RECT client, overlay; POINT origin = {0, 0};
    if (!cached_window || !GetClientRect(cached_window, &client) ||
        !ClientToScreen(cached_window, &origin) || !GetWindowRect(g_hwnd, &overlay)) {
        if (IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, SW_HIDE);
        return;
    }
    int width = client.right - client.left, height = client.bottom - client.top;
    if (overlay.left != origin.x || overlay.top != origin.y ||
        overlay.right - overlay.left != width || overlay.bottom - overlay.top != height) {
        SetWindowPos(g_hwnd, HWND_TOPMOST, origin.x, origin.y, width, height,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
    if (!IsWindowVisible(g_hwnd)) {
        ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

/* Raw Input: device-level delivery, independent of focus and of the async key
 * table (which some anti-cheats filter for other processes). */
static int hexa_enable_raw_input(void) {
    RAWINPUTDEVICE rid;
    rid.usUsagePage = 0x01;       /* generic desktop */
    rid.usUsage = 0x06;           /* keyboard        */
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = g_hwnd;
    return RegisterRawInputDevices(&rid, 1, sizeof(rid)) ? 1 : 0;
}
static char g_exe[64] = GAME_EXE;  /* overridable with --exe for driver tests */
static int  g_demo = 0;            /* --demo: synthetic players, no driver/game */
static int  g_admin_license = 1;   /* launcher sets the validated server role */
static char g_status[192] = "starting";

/* Cfg. */

typedef struct {
    const char* key;
    size_t offset;
    int minimum, maximum;
} CFG_INT;

#define CFG_FIELD(field, initial, minimum, maximum) { #field, offsetof(BR_Config, field), minimum, maximum },
static const CFG_INT g_cfg_ints[] = { BR_SETTINGS(CFG_FIELD) };
#undef CFG_FIELD

int br_config_set(BR_Config* b, const char* key, int value) {
    for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
        const CFG_INT* field = &g_cfg_ints[i];
        if (strcmp(key, field->key) != 0) continue;
        if (value < field->minimum) value = field->minimum;
        if (value > field->maximum) value = field->maximum;
        *(int*)((char*)b + field->offset) = value;
        if (!strcmp(key, "aa_on") && !b->aa_on) b->aa_legit = 0;
        if (b->aa_legit) {
            b->aa_on = 1;
            if (b->aa_smooth < 8) b->aa_smooth = 8;
            if (b->aa_fov_px > 90) b->aa_fov_px = 90;
        }
        return 1;
    }
    return 0;
}

int br_data_path(wchar_t* path, size_t capacity, const wchar_t* filename) {
    if (!path || !capacity || !filename || !*filename) return 0;
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, (DWORD)capacity);
    if (!length || length >= capacity) return 0;
    if (wcscat_s(path, capacity, L"\\hexacfg") != 0) return 0;
    if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    return wcscat_s(path, capacity, L"\\") == 0 &&
           wcscat_s(path, capacity, filename) == 0;
}

static int hexa_legacy_config_path(wchar_t* path, size_t capacity) {
    DWORD length = GetModuleFileNameW(NULL, path, (DWORD)capacity);
    if (!length || length >= capacity) return 0;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return 0;
    size_t prefix = (size_t)(slash + 1 - path);
    return wcscpy_s(path + prefix, capacity - prefix, L"CoreRR.cfg") == 0;
}

static int hexa_save_config_file(const wchar_t* path, const BR_Config* b) {
    wchar_t temp[MAX_PATH + 20];
    if (swprintf_s(temp, _countof(temp), L"%ls.%lu.tmp", path, GetCurrentProcessId()) < 0) return 0;
    FILE* f = _wfopen(temp, L"w");
    if (!f) return 0;
    fprintf(f, "# CoreRR settings\n");
    for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
        const CFG_INT* field = &g_cfg_ints[i];
        int value = *(const int*)((const char*)b + field->offset);
        fprintf(f, "%s=%d\n", field->key, value);
    }
    for (int i = 0; i < BR_COLOR_COUNT; ++i)
        fprintf(f, "color%d=%u,%u,%u,0\n", i, (unsigned)b->color[i].rgb[0],
                (unsigned)b->color[i].rgb[1], (unsigned)b->color[i].rgb[2]);
    int ok = !ferror(f);
    if (fclose(f) != 0) ok = 0;
    if (ok && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileW(temp);
    return 0;
}

static int hexa_load_config_file(const wchar_t* path, BR_Config* b) {
    FILE* f = _wfopen(path, L"r");
    if (!f) return 0;
    BR_Config loaded = *b;
    int legacy_visible = -1, legacy_head = -1;
    int have_los = 0, have_bone = 0, have_launcher_color = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        char* value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        if (!strncmp(line, "color", 5)) {
            char* end;
            long index = strtol(line + 5, &end, 10);
            int red, green, blue;
            if (end != line + 5 && !*end && index >= 0 && index < BR_COLOR_COUNT &&
                sscanf(value, "%d,%d,%d", &red, &green, &blue) == 3 &&
                (unsigned)red <= 255 && (unsigned)green <= 255 && (unsigned)blue <= 255) {
                loaded.color[index].rgb[0] = (unsigned char)red;
                loaded.color[index].rgb[1] = (unsigned char)green;
                loaded.color[index].rgb[2] = (unsigned char)blue;
            }
            continue;
        }
        char* end;
        long number = strtol(value, &end, 10);
        if (end == value || *end) continue;
        if (!strcmp(line, "aa_visible") && (number == 0 || number == 1))
            legacy_visible = (int)number;
        else if (!strcmp(line, "aa_head") && (number == 0 || number == 1))
            legacy_head = (int)number;
        else if (br_config_set(&loaded, line, (int)number)) {
            if (!strcmp(line, "aa_los_on")) have_los = 1;
            if (!strcmp(line, "aa_bone")) have_bone = 1;
            if (!strcmp(line, "launcher_accent_color")) have_launcher_color = 1;
        }
    }
    int ok = !ferror(f);
    fclose(f);
    if (ok) {
        loaded.color[14].rgb[0] = 255;
        loaded.color[14].rgb[1] = 255;
        loaded.color[14].rgb[2] = 255;
        if (!have_launcher_color) {
            /* Older builds used the launcher picker for the menu as well. */
            loaded.launcher_accent_color = loaded.accent_color;
            loaded.accent_color = 0x2F70FF;
        }
        if (!have_los && legacy_visible >= 0) loaded.aa_los_on = legacy_visible;
        if (!have_bone && legacy_head >= 0) loaded.aa_bone = legacy_head ? 0 : 1;
#define BR_APPLY(field, initial, minimum, maximum) b->field = loaded.field;
        BR_SETTINGS(BR_APPLY)
#undef BR_APPLY
        memcpy(b->color, loaded.color, sizeof(b->color));
    }
    return ok;
}

static volatile LONG g_config_forget_until_restart = 0;

void br_config_forget_until_restart(void) {
    InterlockedExchange(&g_config_forget_until_restart, 1);
}

void br_config_resume_save(void) {
    InterlockedExchange(&g_config_forget_until_restart, 0);
}

int br_config_save(void) {
    if (InterlockedCompareExchange(&g_config_forget_until_restart, 0, 0)) return 1;
    wchar_t path[MAX_PATH];
    return br_data_path(path, MAX_PATH, L"CoreRR.cfg") && hexa_save_config_file(path, br_get());
}

int br_config_load(void) {
    wchar_t path[MAX_PATH];
    if (br_data_path(path, MAX_PATH, L"CoreRR.cfg") && hexa_load_config_file(path, br_get())) return 1;
    if (hexa_legacy_config_path(path, MAX_PATH) && hexa_load_config_file(path, br_get())) {
        br_config_save(); /* Migrate settings stored beside older executables. */
        return 1;
    }
    return 0;
}

/* Aim assist. */

static void hexa_move_aim_cursor(int dx, int dy) {
    if (!dx && !dy) return;
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof(in));
}

static int hexa_aim_path_clear(RR_V3 start, RR_V3 end) {
    return rr_los_check(start,end)==RR_LOS_CLEAR;
}

static void hexa_update_aim_assist(unsigned snapshot_seq, DWORD snapshot_at) {
    static unsigned last_snapshot;
    static DWORD last_update;
    static uint64_t locked_addr;
    static int32_t locked_id;
    static int last_group;
    static RR_V3 last_position;
    static DWORD last_position_at;
    static RR_AIM_STEER steer;
    static DWORD last_diag;
    static DWORD last_move_log;
    BR_Config* b = br_get();
    DWORD now = timeGetTime();
    int held = b->aa_on && (GetAsyncKeyState(b->aa_key) & 0x8000);
    if (!held) locked_addr = 0;

    /* Log aim-worker gating decisions twice per second while enabled: hold
     * key, foreground window, snapshot age and target selection.
     */
    if (b->aa_on && now - last_diag > 500) {
        last_diag = now;
        hexa_log_hotkey("aim: held=%d key=0x%02X menu=%d focused=%d cam=%d n=%d age=%lu keydown=%d",
               held, b->aa_key, b->menu_open, hexa_game_has_focus(),
               g_rcam.valid, g_nrender, (unsigned long)(now - snapshot_at),
               (GetAsyncKeyState(b->aa_key) & 0x8000) ? 1 : 0);
    }

    if (!held || b->menu_open ||
        !hexa_game_has_focus() || !g_rcam.valid || !game_snapshot_current(&g_rcam) ||
        !g_nrender || now - snapshot_at > 50) {
        locked_addr = 0;
        locked_id = 0;
        steer = (RR_AIM_STEER){0};
        last_position_at = 0;
        return;
    }
    /* Let the game apply the previous input before issuing a new correction. */
    DWORD elapsed = now - last_update;
    if (snapshot_seq == last_snapshot || elapsed < 8) return;
    last_snapshot = snapshot_seq;
    last_update = now;
    int group = b->aa_bone;
    RECT rc;
    int vw = g_sw, vh = g_sh;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) { vw = rc.right; vh = rc.bottom; }
    float cx = vw * 0.5f, cy = vh * 0.5f;
    RR_AIM_PICK pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, b,
                                  locked_addr, locked_id, b->aa_los_on ? hexa_aim_path_clear : NULL);
    if (!pick.player && locked_addr) {
        /* A lost/dead/seated-invalid target must not block acquisition until
         * the activation key is released. */
        locked_addr = 0;
        locked_id = 0;
        last_position_at = 0;
        steer = (RR_AIM_STEER){0};
        pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, b,
                           0, 0, b->aa_los_on ? hexa_aim_path_clear : NULL);
    }
    if (!pick.player) {
        steer = (RR_AIM_STEER){0};
        last_position_at = 0;
        return;
    }
    const RR_PLAYER* p = pick.player;
    if (!locked_addr || last_group != group) {
        steer = (RR_AIM_STEER){0};
    } else {
        RR_V3 predicted;
        float sx, sy;
        if (last_position_at && !p->inveh && rr_aim_motion_point(pick.point, p->pos, last_position,
                                            snapshot_at - last_position_at, now - snapshot_at,
                                            b->aa_legit ? (b->aa_smooth < 8 ? 8 : b->aa_smooth) : b->aa_smooth,
                                            &predicted) &&
            game_w2s(&g_rcam, &predicted, vw, vh, &sx, &sy)) {
            float dx = sx - cx, dy = sy - cy;
            if (isfinite(dx) && isfinite(dy) &&
                (!b->aa_los_on || hexa_aim_path_clear(g_rcam.pos, predicted))) {
                pick.dx = dx;
                pick.dy = dy;
            }
        }
    }
    locked_addr = p->addr;
    locked_id = p->id;
    last_group = group;
    last_position = p->pos;
    last_position_at = snapshot_at;
    int mx, my;
    float assist_strength = b->aa_legit ? 0.20f : 1.0f;
    int smooth = b->aa_legit && b->aa_smooth < 8 ? 8 : b->aa_smooth;
    rr_aim_step(&steer, pick.dx * assist_strength, pick.dy * assist_strength,
                g_rcam.fov, vh, smooth, b->aa_aim_cal,
                elapsed, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0, &mx, &my);
    if ((mx || my) && now - last_move_log >= 250) {
        last_move_log = now;
        hexa_log_hotkey("aim: move mx=%d my=%d dist=%.1f err=(%.1f,%.1f)", mx, my, p->dist,
                pick.dx, pick.dy);
    }
    /* Re-check immediately before input if the menu changed the exclusion.
     * hexa_friend_is also covers the party and names, not just id/address. */
    if (!hexa_friend_is(p)) hexa_move_aim_cursor(mx, my);
}

/* One click when a fresh, eligible target enters the crosshair radius. */
static void hexa_update_trigger(unsigned snapshot_seq, DWORD snapshot_at) {
    static unsigned last_snapshot;
    static uint64_t latched_addr;
    static int32_t latched_id;
    static DWORD last_fire;
    BR_Config* b = br_get();
    DWORD now = timeGetTime();
    if (!b->aa_trigger || b->menu_open || !hexa_game_has_focus() || !g_rcam.valid ||
        !game_snapshot_current(&g_rcam) || !g_nrender || now - snapshot_at > 50) {
        latched_addr = 0;
        latched_id = 0;
        return;
    }
    if (snapshot_seq == last_snapshot) return;
    last_snapshot = snapshot_seq;
    int vw = g_sw, vh = g_sh;
    RECT rc;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) { vw = rc.right; vh = rc.bottom; }
    BR_Config cfg = *b;
    cfg.aa_fov_px = b->aa_trigger_px;
    cfg.aa_closest_first = 0;
    RR_AIM_PICK pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &cfg,
                                   0, 0, b->aa_los_on ? hexa_aim_path_clear : NULL);
    if (!pick.player) { latched_addr = 0; latched_id = 0; return; }
    if ((pick.player->addr == latched_addr && pick.player->id == latched_id) ||
        now - last_fire < 180 || (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ||
        hexa_friend_is(pick.player)) return;
    INPUT click[2] = {0};
    click[0].type = click[1].type = INPUT_MOUSE;
    click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (SendInput(2, click, sizeof(INPUT)) == 2) {
        latched_addr = pick.player->addr;
        latched_id = pick.player->id;
        last_fire = now;
    }
}

/* Silent aim. The writer thread lives in rr_silent.c; this runs once per
 * published snapshot and only publishes the eye and the target point. The
 * thread does the direction math and the 4 kHz pin. */
static void hexa_update_silent_aim(unsigned snapshot_seq, DWORD snapshot_at) {
    static DWORD last_diag;
    static int diag_status = -1;
    BR_Config* b = br_get();
    DWORD now = timeGetTime();
    (void)snapshot_seq;
    int held = b->sa_on && (GetAsyncKeyState(b->sa_key) & 0x8000);
    if (!held || b->menu_open || !hexa_game_has_focus() || !g_rcam.valid ||
        !game_snapshot_current(&g_rcam) || !g_nrender || now - snapshot_at > 50) {
        rr_silent_idle(held ? 2 : 0);
        if (b->sa_on && now - last_diag > 1000) {
            last_diag = now;
            hexa_log_hotkey("silent: idle held=%d menu=%d focused=%d cam=%d n=%d age=%lu",
                   held, b->menu_open, hexa_game_has_focus(), g_rcam.valid, g_nrender,
                   (unsigned long)(now - snapshot_at));
        }
        return;
    }
    int vw = g_sw, vh = g_sh;
    RECT rc;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) { vw = rc.right; vh = rc.bottom; }
    /* Same joint, range, visibility, team and friend rules as the aim assist,
     * but its own circle so silent aim can cover a wider area. */
    BR_Config cfg = *b;
    cfg.aa_fov_px = b->sa_fov_px;
    RR_AIM_PICK pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &cfg, 0, 0,
                                   b->aa_los_on ? hexa_aim_path_clear : NULL);
    if (!pick.player) { rr_silent_idle(2); return; }
    /* Belt and braces: never pin a friend even if the picker changes. */
    if (hexa_friend_is(pick.player)) { rr_silent_idle(2); return; }

    /* The shot leaves the camera, not the head joint. */
    uint64_t local = rr_local_player();
    uint64_t model = game_battle_model();
    uint64_t input = model ? rr_u64(model + RR_OFF_BATTLE_INPUT) : 0;
    if (!local && !input) { rr_silent_idle(2); return; }
    RR_V3 eye = g_rcam.pos;
    rr_silent_mode(b->sa_mode);
    rr_silent_aim(local, input, &eye, &pick.point);

    if (now - last_diag > 1000) {
        last_diag = now;
        int st = rr_silent_status();
        if (st != diag_status) {
            diag_status = st;
            hexa_log_hotkey("silent: status=%d mode=%d writes=%d input=%d polls=%d skips=%d failures=%d",
                   st, b->sa_mode, rr_silent_writes(), rr_silent_input_writes(),
                   rr_silent_polls(), rr_silent_skips(), rr_silent_failures());
        }
    }
}

/* Threads. */

/* Demo. */

/* Deterministic synthetic players: six targets spread in front of a camera at
 * eye height looking down +Z. Positions rotate slowly so the frame is alive
 * and any projection mistake is obvious (boxes would slide together). */
static int hexa_build_demo_snapshot(RR_PLAYER* out, int max, RR_CAMERA* cam) {
    static const char* names[] = { "PLAYER ONE", "PLAYER TWO", "PLAYER THREE",
                                   "PLAYER FOUR", "PLAYER FIVE", "PLAYER SIX" };
    if (!out || max <= 0) return 0;

    memset(cam, 0, sizeof(*cam));
    cam->pos.x = 0.0f; cam->pos.y = 1.7f; cam->pos.z = 0.0f;
    cam->fwd.x = 0.0f; cam->fwd.y = -0.02f; cam->fwd.z = 1.0f;
    cam->rot.w = 1.0f;
    cam->fov = 70.0f;
    cam->valid = 1;

    static DWORD t0 = 0;
    if (!t0) t0 = GetTickCount();
    float t = (float)(GetTickCount() - t0) * 0.0004f;

    int n = max < 7 ? max : 7;
    for (int i = 0; i < n; i++) {
        RR_PLAYER* p = &out[i];
        memset(p, 0, sizeof(*p));
        float a = t + (float)i * 1.0472f;
        float dist = 9.0f + (float)i * 6.0f;
        p->addr = 0x1000 + (uint64_t)i;
        p->id = 100 + i;
        p->pos.x = sinf(a) * dist * 0.55f;
        p->pos.y = 0.0f;
        p->pos.z = cosf(a) * dist + 6.0f;
        p->head = p->pos;
        p->head.y += 1.8f;
        float dx = p->pos.x - cam->pos.x, dy = p->pos.y - cam->pos.y, dz = p->pos.z - cam->pos.z;
        p->dist = sqrtf(dx * dx + dy * dy + dz * dz);
        p->dead = (i == 4);
        if (i == 6) { p->local = RR_LOCAL_CONFIRMED; p->pos = (RR_V3){0}; }
        if (i == 1 || i == 3) p->relationships |= RR_REL_CLAN;
        if (i == 2 || i == 3) p->relationships |= RR_REL_POLICE;
        p->valid = 1;
        snprintf(p->name, sizeof(p->name), "%s", names[i % 6]);
    }
    return n;
}
/* Exit the overlay without requesting driver unload or process relinking.
 * rr_drv_close() closes this client handle only. The mapped driver remains
 * resident; the current hide implementation leaves its detached list entry
 * self-linked. This behavior is not a general guarantee of kernel safety.
 */
static void hexa_exit_overlay(int code) {
    br_config_save();
    ExitProcess((UINT)code);
}

/* A high-resolution one-shot wait yields the CPU between samples. Windows may
 * round the requested interval up; snapshot and present work still bound the
 * achievable rate. Never busy-spin against the game or the memory backend. */
static void hexa_wait_for_poll(HANDLE* timer, LONGLONG hundred_ns) {
    if (!*timer) {
        *timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        if (!*timer) *timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    }
    LARGE_INTEGER due;
    due.QuadPart = -hundred_ns;
    if (!*timer || !SetWaitableTimer(*timer, &due, 0, NULL, NULL, FALSE) ||
        WaitForSingleObject(*timer, INFINITE) == WAIT_FAILED) {
        if (*timer) { CloseHandle(*timer); *timer = NULL; }
        Sleep(1);
    }
}

static DWORD WINAPI hexa_reader_thread(LPVOID p) {
    (void)p;
    timeBeginPeriod(1);
    int tick = 0;
    int dead_ticks = 0;
    int game_gone = 0;
    DWORD next_attach_at = 0;
    DWORD last_reinit = GetTickCount();
    /* Measure snapshot construction separately from time since publication.
     * g_snapshot_at is stamped after sampling, so a fresh publication can still
     * contain data that took a long time to collect.
     */
    DWORD snap_started = 0, rate_t0 = 0, last_snap_ms = 0;
    DWORD last_diag_at = 0;
    int rate_n = 0, last_hz = 0;
    /* The snapshot grew with the skinned mesh; keeping two full player arrays
       on this thread's 1 MiB stack leaves too little room for rig traversal. */
    static RR_PLAYER tmp[RR_MAX_PLAYERS];
    for (;;) {
        /* The game can start after the overlay, or restart mid-session: keep
         * trying to attach so the tool recovers instead of reporting a
         * permanent "game not found". */
        DWORD loop_now = GetTickCount();
        if (!g_demo && g_rr_pid == 0 && loop_now >= next_attach_at) {
            next_attach_at = loop_now + 250;
            if (rr_drv_open()) rr_attach(GAME_EXE);
            if (g_rr_pid) {
                rr_diag("attach: game process found pid=%lu", (unsigned long)g_rr_pid);
                rr_diag("discovery: initial game_init result=%d", game_init());
            }
        }
        if (InterlockedCompareExchange(&g_quit, 0, 0)) break;

        /* --demo: the same snapshot the game produces, generated locally.
         * It exercises projection, culling, box/name/distance drawing and the
         * menu bridge without a driver, a game or an anchor. */
        if (g_demo) {
            RR_CAMERA cam;
            int n = hexa_build_demo_snapshot(tmp, RR_MAX_PLAYERS, &cam);
            EnterCriticalSection(&g_cs);
            int back = g_front ^ 1;
            memcpy(g_buf[back], tmp, sizeof(RR_PLAYER) * (size_t)n);
            g_nbuf[back] = n;
            g_cam[back] = cam;
            g_front = back;
            LeaveCriticalSection(&g_cs);
            InterlockedExchange(&g_game_ok, 1);
            Sleep(16);
            continue;
        }
        RR_CAMERA cam;
        memset(&cam, 0, sizeof(cam));
        int n = 0;
        snap_started = timeGetTime();
        __try {
            n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
            const BR_Config* skin_cfg = br_get();
            rr_skin_tick(skin_cfg->skin_outfit, skin_cfg->skin_choice,
                         skin_cfg->skin_gender, skin_cfg->skin_catalog_v2);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            hexa_log_hotkey("exception in game_snapshot");
            rr_diag("ERROR: exception in game_snapshot or skin update");
            n = 0;
        }
        {
            DWORD finished = timeGetTime();
            last_snap_ms = finished - snap_started;
            if (!rate_t0) rate_t0 = finished;
            ++rate_n;
            if (finished - rate_t0 >= 1000) {
                last_hz = (int)((rate_n * 1000u) / (finished - rate_t0));
                rate_n = 0;
                rate_t0 = finished;
            }
        }

        /* Retry discovery when snapshots are empty or the world anchor is missing.
         * A nonzero entry count alone does not establish that discovery succeeded.
         */
        /* Keep discovery retries time based when snapshot cadence changes. */
        /* Reattach after a failed initialization or a process restart. */
        if (InterlockedExchange(&g_rescan_now, 0) && !game_discovery_active()) {
            last_reinit = GetTickCount();
            game_init();
            n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
        }
        /* Check the image signature for attachment liveness. Three failed checks
         * trigger reattachment while tolerating a brief read failure.
         */
        if ((tick % 20) == 0) {
            uint8_t mz[2];
            uint64_t img = rr_image_base();
            if (img && rr_read(img, mz, sizeof(mz))) {
                dead_ticks = 0;
            } else if (++dead_ticks >= 3) {
                dead_ticks = 0;
                if (g_rr_pid && rr_process_visible(g_rr_pid) == 0) {
                    hexa_log_hotkey("target pid %u exited - shutting down", (unsigned)g_rr_pid);
                    hexa_exit_overlay(0);
                }
                /* Clear first: if the relaunch has not happened yet, the attach
                 * below fails and the loop at the top of this function takes
                 * over, so the stale anchors must already be gone by then. */
                hexa_log_hotkey("target process lost - clearing anchors and re-attaching");
                game_reattach_reset();
                br_friends_clear(br_get());
                if (rr_attach(g_exe)) {
                    hexa_log_hotkey("re-attached to pid %u", g_rr_pid);
                    game_init();
                    n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
                } else {
                    g_rr_pid = 0;   /* the attach loop at the loop head retries */
                }
            }
        }
        /* Close after two successful process snapshots omit the game. Enumeration
         * errors are handled separately so they do not count as confirmed exits.
         */
        static DWORD last_game_presence_check;
        if (g_rr_pid && loop_now - last_game_presence_check >= 250) {
            last_game_presence_check = loop_now;
            if (rr_process_visible(g_rr_pid) == 0) {
                if (++game_gone >= 2) {
                    hexa_log_hotkey("target pid %u exited - shutting down", (unsigned)g_rr_pid);
                    hexa_exit_overlay(0);
                }
            } else {
                game_gone = 0;
            }
        }
        DWORD reinit_now = GetTickCount();
        if (!game_discovery_active() && reinit_now - last_reinit >= 250 &&
            (n == 0 || game_world_addr() == 0)) {
            last_reinit = reinit_now;
            game_init();
            n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
        }

        EnterCriticalSection(&g_cs);
        int back = g_front ^ 1;
        memcpy(g_buf[back], tmp, sizeof(RR_PLAYER) * (size_t)n);
        g_nbuf[back] = n;
        g_cam[back] = cam;
        br_get()->telem_targets = n;
        g_front = back;
        ++g_snapshot_seq;
        g_snapshot_at = timeGetTime();
        LeaveCriticalSection(&g_cs);

        InterlockedExchange(&g_game_ok, n > 0);
        if (loop_now - last_diag_at >= 1000) {
            char diagnostic_status[192];
            game_status(diagnostic_status, sizeof(diagnostic_status));
            rr_diag("reader: pid=%lu backend=%d world=%d players=%d camera=%d snapshot_ms=%lu hz=%d focused=%d enabled=%d status=[%s]",
                    (unsigned long)g_rr_pid, rr_drv_ready() ? 1 : 0,
                    game_world_addr() ? 1 : 0, n, cam.valid ? 1 : 0,
                    (unsigned long)last_snap_ms, last_hz, hexa_game_has_focus() ? 1 : 0,
                    br_get()->enabled ? 1 : 0, diagnostic_status);
            last_diag_at = loop_now;
        }
        if ((tick % 3000) == 0) {
            char dpath[MAX_PATH];
            GetModuleFileNameA(NULL, dpath, MAX_PATH);
            char* dslash = strrchr(dpath, 0x5C);
            if (dslash) *(dslash + 1) = 0;
            strncat(dpath, "status.log", MAX_PATH - strlen(dpath) - 1);
            FILE* df = fopen(dpath, "a");
            if (df) {
                char stx[192];
                game_status(stx, sizeof(stx));
                fprintf(df, "%lu pid=%lu n=%d inst=%d world=%llX snap=%lums hz=%d status=[%s]\n",
                        (unsigned long)GetTickCount(), (unsigned long)GetCurrentProcessId(), n, game_instance_mode(),
                        (unsigned long long)game_world_addr(), (unsigned long)last_snap_ms, last_hz, stx);
                fclose(df);
            }
        }
        if (n > 0 && !br_get()->menu_open) g_show_footer = 0;   /* it was only a probe aid */
        if ((tick % 250) == 0) {
            char st[192];
            game_status(st, sizeof(st));
            EnterCriticalSection(&g_cs);
            snprintf(g_status, sizeof(g_status), "%s players=%d", st, n);
            LeaveCriticalSection(&g_cs);
            BR_Config* b = br_get();
            b->telem_game_pid = (int)g_rr_pid;
        }
        tick++;

        static HANDLE tick_timer;
        hexa_wait_for_poll(&tick_timer, n > 0 && hexa_game_has_focus() ? 2500 : 10000);
    }
    return 0;
}

/* Hash frame inputs to skip rendering when the signature is unchanged.
 * As with any finite hash, collisions are possible.
 */
static uint64_t hexa_frame_signature(void) {
    uint64_t h = 1469598103934665603ULL;
#define MIXB(v) do { uint32_t _b_; memcpy(&_b_, &(v), 4); h ^= _b_; h *= 1099511628211ULL; } while (0)
#define MIX(v)  do { h ^= (uint64_t)(v); h *= 1099511628211ULL; } while (0)
    MIX(g_nrender);
    MIX(g_demo || game_snapshot_current(&g_rcam));
    MIX(g_rcam.scene_epoch);
    /* raw float bits: any camera movement at all must change the frame */
    MIXB(g_rcam.pos.x); MIXB(g_rcam.pos.y); MIXB(g_rcam.pos.z);
    MIXB(g_rcam.fwd.x); MIXB(g_rcam.fwd.y); MIXB(g_rcam.fwd.z);
    MIXB(g_rcam.right.x); MIXB(g_rcam.right.y); MIXB(g_rcam.right.z);
    MIXB(g_rcam.up.x); MIXB(g_rcam.up.y); MIXB(g_rcam.up.z); MIXB(g_rcam.fov);
    MIXB(g_rcam.rot.x); MIXB(g_rcam.rot.y); MIXB(g_rcam.rot.z); MIXB(g_rcam.rot.w);
    BR_Config* b = br_get();
    MIX(b->enabled); MIX(b->show_box); MIX(b->show_name); MIX(b->show_distance);
    MIX(b->show_head); MIX(b->show_self); MIX(b->show_skeleton); MIX(b->show_weapon); MIX(b->show_weapon_img); MIX(b->show_armor); MIX(b->show_crouch); MIX(b->show_health); MIX(b->show_vehicle_markers); MIX(b->show_vehicle_occupants); MIX(b->cham_on); MIX(b->cham_ignore_visible);
    MIX(b->radar_on); MIX(b->radar_range); MIX(b->radar_world); MIX(b->show_containers); MIX(b->show_doors); MIX(b->show_dropped_loot); MIX(b->show_vehicle_loot);    MIX(b->line_w); MIX(b->aa_on); MIX(b->aa_fov_px); MIX(b->sa_on); MIX(b->sa_show_fov); MIX(b->sa_fov_px); MIX(b->menu_open);
    MIX(b->max_distance); MIX(b->skel_distance);
    MIX(b->show_clan); MIX(b->show_police); MIX(b->esp_ignore_friends);
    /* Setting-only changes must invalidate an otherwise stationary frame. */
    for (int i = 0; i < BR_MAX_FRIENDS; ++i) {
        if (b->friends[i].address) { MIX(b->friends[i].id); MIX(b->friends[i].address); }
    }
    for (int i = 0; i < BR_COLOR_COUNT; ++i)
        for (int channel = 0; channel < 3; ++channel) MIX(b->color[i].rgb[channel]);
    MIX(b->show_loot); MIX(b->show_loot_nodes); MIX(b->vehicle_chams);
    MIX(b->loot_tier_none); MIX(b->loot_tier_common); MIX(b->loot_tier_uncommon);
    MIX(b->loot_tier_rare); MIX(b->loot_tier_epic); MIX(b->loot_tier_legendary); MIX(b->loot_tier_exotic);
    int lim = g_nrender;
    for (int i = 0; i < lim; i++) {
        const RR_PLAYER* p = &g_render[i];
        MIXB(p->pos.x); MIXB(p->pos.y); MIXB(p->pos.z);
        MIXB(p->head.x); MIXB(p->head.y); MIXB(p->head.z);
        MIXB(p->dist);
        MIX(p->relationships); MIX(p->full_rig);
        if (b->radar_on && p->local) MIXB(p->rot_yaw);
        MIX(p->id); MIX(p->local); MIX(p->hidden_in_object); MIX(p->dead); MIX(p->down); MIX(p->armor); MIX(p->crouch); MIX(p->health); MIX(p->is_vehicle); MIX(p->is_loot); MIX(p->loot_rarity); MIX(p->occupants); MIX(p->occupants_known);
        if (b->vehicle_chams && p->is_vehicle) {
            MIX(p->vehicle_cham_valid);
            if (p->vehicle_cham_valid) for (int j = 0; j < 12; ++j) MIXB(p->vehicle_pose[j]);
        }
        if (b->cham_on) {
            MIX(p->cham_valid);
            MIX(p->cham_rig);
            if (p->cham_valid) for (int j=0;j<RR_CHAM_BONES;++j) for (int k=0;k<12;++k) MIXB(p->cham_skin[j][k]);
        }
        for (size_t j = 0; j < sizeof(p->name); ++j) MIX((unsigned char)p->name[j]);
        for (size_t j = 0; j < sizeof(p->weapon); ++j) MIX((unsigned char)p->weapon[j]);
        for (size_t j = 0; j < sizeof(p->role); ++j) MIX((unsigned char)p->role[j]);
        if ((b->show_skeleton || b->cham_on) && p->nbones > 0 && p->nbones <= RR_MAX_BONES) {
            MIX(p->nbones);
            for (int k = 0; k < p->nbones; ++k) {
                MIXB(p->bone[k][0]); MIXB(p->bone[k][1]); MIXB(p->bone[k][2]);
            }
        }
    }
#undef MIX
#undef MIXB
    return h;
}
/* A future standard license shows a subtle DVD-style promo on the overlay.
 * Admin licenses skip it. Time-based motion is independent
 * of the reader's snapshot cadence. */
static void hexa_draw_watermark(int vw, int vh) {
    static float x = 36.0f, y = 52.0f, vx = 112.0f, vy = 78.0f;
    static DWORD last_at;
    const char* label = "you can get this at dsc.gg/hexastudios";
    DWORD now = timeGetTime();
    float dt = last_at ? (float)(now - last_at) * 0.001f : 0.0f;
    last_at = now;
    if (dt > 0.1f) dt = 0.1f;
    gpu_font(18.0f);
    float max_x = (float)vw - r_text_width(label) - 12.0f;
    float max_y = (float)vh - r_text_height() - 12.0f;
    if (max_x < 12.0f) max_x = 12.0f;
    if (max_y < 12.0f) max_y = 12.0f;
    x += vx * dt; y += vy * dt;
    if (x < 12.0f) { x = 12.0f; vx = fabsf(vx); }
    if (x > max_x) { x = max_x; vx = -fabsf(vx); }
    if (y < 12.0f) { y = 12.0f; vy = fabsf(vy); }
    if (y > max_y) { y = max_y; vy = -fabsf(vy); }
    unsigned accent = (unsigned)br_get()->accent_color;
    r_text(x, y, label, RARGB(153, (accent >> 16) & 255,
                                 (accent >> 8) & 255, accent & 255), RT_LEFT);
}
static int hexa_key_pressed(int vk, int* was) {
    int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    int hit = down && !*was;
    *was = down;
    return hit;
}

static DWORD WINAPI hexa_renderer_thread(LPVOID p) {
    (void)p;
    timeBeginPeriod(1);
    int k_f1 = 0, k_ins = 0, k_end = 0;
    uint64_t last_sig = 0;
    DWORD last_post = 0;
    unsigned copied_snapshot = ~0u;
    LARGE_INTEGER frame_frequency;
    QueryPerformanceFrequency(&frame_frequency);
    uint64_t next_frame = 0;
    int was_active = 0;
    DWORD last_render_diag = 0;
    for (;;) {
        if (InterlockedCompareExchange(&g_quit, 0, 0)) break;

        if (hexa_key_pressed(VK_F1, &k_f1)) hexa_dispatch_hotkey(2, "poll");
        if (hexa_key_pressed(VK_INSERT, &k_ins)) hexa_dispatch_hotkey(1, "poll");
        if (hexa_key_pressed(VK_END, &k_end)) { hexa_dispatch_hotkey(3, "poll"); break; }

        /* publish a render snapshot */
        EnterCriticalSection(&g_cs);
        if (copied_snapshot != g_snapshot_seq) {
            g_nrender = g_nbuf[g_front];
            memcpy(g_render, g_buf[g_front], sizeof(RR_PLAYER) * (size_t)g_nrender);
            g_rcam = g_cam[g_front];
            copied_snapshot = g_snapshot_seq;
        }
        unsigned snapshot_seq = g_snapshot_seq;
        DWORD snapshot_at = g_snapshot_at;
        g_status[sizeof(g_status) - 1] = 0;
        LeaveCriticalSection(&g_cs);
        DWORD diagnostic_now = timeGetTime();
        if (diagnostic_now - last_render_diag >= 1000) {
            rr_diag("renderer: players=%d camera=%d snapshot_age_ms=%lu focused=%d overlay_visible=%d gpu=%d retry=%ld enabled=%d menu=%d",
                    g_nrender, g_rcam.valid ? 1 : 0,
                    (unsigned long)(snapshot_at ? diagnostic_now - snapshot_at : 0),
                    hexa_game_has_focus() ? 1 : 0,
                    g_hwnd && IsWindowVisible(g_hwnd) ? 1 : 0,
                    gpu_ready() ? 1 : 0,
                    (long)InterlockedCompareExchange(&g_present_retry, 0, 0),
                    br_get()->enabled ? 1 : 0, br_get()->menu_open ? 1 : 0);
            last_render_diag = diagnostic_now;
        }
        int active = g_nrender > 0;
        if (active != was_active) {
            /* An idle deadline may be 200 ms away. A fresh player snapshot
             * should be paintable immediately after a scene or respawn. */
            next_frame = 0;
            was_active = active;
        }

        /* Demo mode must not generate mouse input from synthetic targets. */
        if (!g_demo) {
            BR_Config* weapon_cfg = br_get();
            int weapon_pause = weapon_cfg->menu_open ? 5 : !hexa_game_has_focus() ? 6 :
                !g_rcam.valid || !game_snapshot_current(&g_rcam) ? 7 :
                timeGetTime() - snapshot_at > 50 ? 8 : 0;
            rr_weapon_publish(game_battle_entities(), rr_local_player(),
                              weapon_cfg->no_recoil, weapon_cfg->no_spread,
                              weapon_pause);
            __try { hexa_update_aim_assist(snapshot_seq, snapshot_at); }
            __except (EXCEPTION_EXECUTE_HANDLER) { hexa_log_hotkey("exception in hexa_update_aim_assist"); rr_diag("ERROR: exception in hexa_update_aim_assist"); }
            __try { hexa_update_silent_aim(snapshot_seq, snapshot_at); }
            __except (EXCEPTION_EXECUTE_HANDLER) { hexa_log_hotkey("exception in hexa_update_silent_aim"); rr_diag("ERROR: exception in hexa_update_silent_aim"); }
            __try { hexa_update_trigger(snapshot_seq, snapshot_at); }
            __except (EXCEPTION_EXECUTE_HANDLER) { hexa_log_hotkey("exception in hexa_update_trigger"); rr_diag("ERROR: exception in hexa_update_trigger"); }
        }

        /* Skip presenting an unchanged frame to reduce compositor work and leave
         * more time for window input and the WebView2 menu.
         */
        {
            DWORD now = timeGetTime();
            LARGE_INTEGER clock;
            QueryPerformanceCounter(&clock);
            uint64_t frame_now = (uint64_t)clock.QuadPart;
            uint64_t period = rr_frame_period((uint64_t)frame_frequency.QuadPart,
                                              g_nrender ? 1000 : (g_admin_license ? 5 : 60));
            if (g_hwnd && frame_now >= next_frame &&
                !InterlockedCompareExchange(&g_repaint_pending, 0, 0)) {
                int active_frame_due = g_nrender && now - last_post >= 1;
                /* Active-player frames are painted regardless of the pose
                 * hash because the camera is read at paint time. Skip hashing
                 * the full bone palette on those 1 ms wakeups. */
                uint64_t sig = active_frame_due ? last_sig : hexa_frame_signature();
                /* The displayed camera is sampled in WM_PAINT, not included in
                 * the reader snapshot's signature. Repaint at the 1 ms frame
                 * deadline while players are visible, even between rig samples,
                 * so a camera turn does not wait for the next roster update. */
                if ((sig != last_sig || active_frame_due ||
                     (!g_admin_license && now - last_post >= 16) ||
                     now - last_post > 500 ||
                     InterlockedCompareExchange(&g_present_retry, 0, 0)) && gpu_frame_ready()) {
                    InterlockedExchange(&g_repaint_pending, 1);
                    if (PostMessageA(g_hwnd, WM_APP + 1, 0, 0)) {
                        last_sig = sig;
                        last_post = now;
                        next_frame = rr_frame_advance(frame_now, next_frame, period);
                    } else {
                        InterlockedExchange(&g_repaint_pending, 0);
                    }
                }
            }
        }
        if (g_nrender > 0 && hexa_game_has_focus()) {
            static HANDLE frame_timer;
            hexa_wait_for_poll(&frame_timer, 5000); /* 0.5 ms, subject to OS scheduling */
        } else Sleep(g_nrender > 0 ? 1 : (g_admin_license ? 48 : 4));
    }
    return 0;
}

/* Window. */

static LRESULT CALLBACK hexa_overlay_window_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static RR_CaptureState capture = {-1, 0, 0};
    (void)l;
    switch (m) {
    case WM_TIMER:
        if (w == 19) {
            BR_Config* b = br_get();
            b->telem_capture_overlay = rr_capture_update(h, b->streamer_mode, &capture);
        }
        if (w == 18 && !g_demo) hexa_sync_game_window();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
    case WM_SETFOCUS:
        /* Request discovery when focus returns so changed world/camera pointers
         * can be checked again.
         */
        InterlockedExchange(&g_rescan_now, 1);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_APP + 1:
        /* WM_PAINT is otherwise dispatched only after higher-priority queued
         * messages. Draw now on this window thread while keeping the render
         * worker free for aim and the next frame request. */
        if (!g_demo) {
            hexa_sync_game_window();
            if (!IsWindowVisible(h)) {
                InterlockedExchange(&g_repaint_pending, 0);
                return 0;
            }
        }
        if (!RedrawWindow(h, NULL, NULL,
                          RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOCHILDREN))
            InterlockedExchange(&g_repaint_pending, 0);
        return 0;
    case WM_HOTKEY:
        hexa_dispatch_hotkey((int)w, "hotkey");
        return 0;
    case WM_APP + 2:                      /* from the low-level hook */
        hexa_dispatch_hotkey((int)w, "hook");
        return 0;
    case WM_APP + 3:                      /* key released (low-level hook) */
        hexa_release_hotkey((int)w);
        return 0;
    case WM_INPUT: {                      /* device-level keyboard */
        static BYTE buf[128];
        UINT size = sizeof(buf);
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            RAWINPUT* ri = (RAWINPUT*)buf;
            if (ri->header.dwType == RIM_TYPEKEYBOARD) {
                const RAWKEYBOARD* kb = &ri->data.keyboard;
                int id = hexa_hotkey_id_from_vk((int)kb->VKey);
                if (id && (kb->Flags & RI_KEY_BREAK)) hexa_release_hotkey(id);
                else if (id) hexa_dispatch_hotkey(id, "raw");
            }
        }
        return DefWindowProc(h, m, w, l);
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        static RR_PLAYER paint_players[RR_MAX_PLAYERS];
        RR_CAMERA paint_camera;
        int paint_count;
        EnterCriticalSection(&g_cs);
        paint_count = g_nrender;
        if (paint_count < 0) paint_count = 0;
        if (paint_count > RR_MAX_PLAYERS) paint_count = RR_MAX_PLAYERS;
        memcpy(paint_players, g_render, sizeof(RR_PLAYER) * (size_t)paint_count);
        paint_camera = g_rcam;
        LeaveCriticalSection(&g_cs);
        HDC hdc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        int vw = rc.right - rc.left, vh = rc.bottom - rc.top;
        if (vw > 0 && vh > 0) {
            if (!gpu_ready() && !gpu_init(h, vw, vh)) {
                rr_diag("ERROR: gpu_init failed size=%dx%d win32=%lu", vw, vh, (unsigned long)GetLastError());
                MessageBoxA(NULL, "GPU backend unavailable (D3D11/DComp)", "RobRunESP", 0);
                EndPaint(h, &ps);
                InterlockedExchange(&g_repaint_pending, 0);
                return 0;
            }
            gpu_size(vw, vh);
            if (!g_demo && !game_snapshot_current(&paint_camera)) {
                paint_count = 0; paint_camera.valid = 0;
            }
            /* Keep the late camera read close to the pose sampling time. A
             * delayed snapshot projected through a much newer camera makes
             * boxes and joints slide off moving characters. */
            const RR_CAMERA* shown_camera = &paint_camera;
            if (!g_demo && paint_camera.sampled_at &&
                timeGetTime() - paint_camera.sampled_at <= 60 &&
                game_refresh_render_camera(&paint_camera)) {
                game_refresh_render_positions(paint_players, paint_count, &paint_camera);
            }
            __try {
                gpu_begin();
                /* Nothing is composed while the master switch is off, so the
                 * frame is genuinely empty instead of showing the last one. */
                if (br_get()->enabled) {
                    __try { hexa_esp_render(paint_players, paint_count, shown_camera, vw, vh); }
                    __except (EXCEPTION_EXECUTE_HANDLER) { hexa_log_hotkey("exception in hexa_esp_render"); rr_diag("ERROR: exception in hexa_esp_render"); }
                }
                if (!g_admin_license) hexa_draw_watermark(vw, vh);

                /* footer: state, so an empty screen says *why* it is empty */
                if (g_show_footer) {
                    gpu_font(11.0f);
                    char line[256];
                    snprintf(line, sizeof(line), "ROB RUN  %s", g_status);
                    r_text(12.0f, (float)vh - 18.0f, line, RARGB(170, 170, 170, 170),
                           RT_LEFT | RT_OUTLINE);
                }
                {
                    static DWORD fps_since;
                    static unsigned frames;
                    int presented = gpu_present();
                    static int previous_presented = 1;
                    if (presented != previous_presented) {
                        rr_diag("gpu_present: %s win32=%lu", presented ? "recovered" : "failed",
                                (unsigned long)GetLastError());
                        previous_presented = presented;
                    }
                    DWORD measured = timeGetTime();
                    InterlockedExchange(&g_present_retry, !presented);
                    if (!fps_since) fps_since = measured;
                    if (presented) ++frames;
                    if (measured - fps_since >= 1000) {
                        BR_Config* b = br_get();
                        b->telem_overlay_fps = (int)((frames * 1000u) / (measured - fps_since));
                        b->telem_fps_at = measured;
                        frames = 0;
                        fps_since = measured;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                hexa_log_hotkey("exception in paint");
                rr_diag("ERROR: exception in paint");
                InterlockedExchange(&g_present_retry, 1);
            }
        }
        EndPaint(h, &ps);
        InterlockedExchange(&g_repaint_pending, 0);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProc(h, m, w, l);
}

/* Offline tests. */

/* A GUI-subsystem binary has no stdout of its own, so every test/probe line
 * goes to the console *and* to a log file: whoever runs --selftest from a
 * terminal sees it, whoever double-clicks it still has selftest.log. */
static FILE* g_out = NULL;

static void hexa_open_test_output(const char* path) {
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
    freopen("CONOUT$", "w", stdout);
    g_out = fopen(path, "w");
}

static void hexa_close_test_output(void) {
    if (g_out) { fclose(g_out); g_out = NULL; }
    FreeConsole();
}

static void hexa_write_test_output(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_out) {
        va_start(ap, fmt);
        vfprintf(g_out, fmt, ap);
        va_end(ap);
        fflush(g_out);
    }
}

static int g_fail = 0;
static void hexa_check_selftest_condition(int cond, const char* what) {
    hexa_write_test_output("  [%s] %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fail++;
}


static int hexa_run_selftest(void) {
    {
        BR_Config* config = br_get();
        uint64_t before = hexa_frame_signature();
        config->color[0].rgb[0] ^= 1;
        hexa_check_selftest_condition(before != hexa_frame_signature(), "color-only change invalidates a stationary frame");
        config->color[0].rgb[0] ^= 1;
        br_friend_set(config, 999, 0x100000, 1);
        hexa_check_selftest_condition(before != hexa_frame_signature(), "friend-only change invalidates a stationary frame");
        br_friends_clear(config);
        hexa_check_selftest_condition(before == hexa_frame_signature(), "clearing temporary exclusions restores frame signature");
    }
    {
        RR_V3 front = rr_look_forward(RR_LOOK_HYP_0, 90.0f, 0.0f);
        hexa_check_selftest_condition(fabsf(front.x - 1.0f) < 1e-4f, "silent aim: yaw basis points down +X");
        RR_V3 target = rr_look_forward(RR_LOOK_HYP_0, -42.0f, 17.0f);
        float yaw = 0.0f, pitch = 0.0f, score = 0.0f;
        hexa_check_selftest_condition(rr_look_angles(RR_LOOK_HYP_0, &target, &yaw, &pitch) &&
              fabsf(yaw + 42.0f) < 0.05f && fabsf(pitch - 17.0f) < 0.05f,
              "silent aim: angle round-trip");
        hexa_check_selftest_condition(rr_look_calibrate(-42.0f, 17.0f, &target, &score) >= 0 && score > 0.999f,
              "silent aim: calibration matches the live rotation");
    }
    wchar_t temp_dir[MAX_PATH], config_path[MAX_PATH];
    /* Use the same writable working directory as the self-test log. */
    DWORD temp_len = GetCurrentDirectoryW(_countof(temp_dir), temp_dir);
    int have_temp = temp_len && temp_len < _countof(temp_dir) &&
        GetTempFileNameW(temp_dir, L"rrc", 0, config_path);
    BR_Config written = {0}, loaded = {0};
    written.radar_range = 275;
    written.radar_on = 1;
    written.radar_world = 1;
    written.show_health = written.show_crouch = written.show_vehicle_markers = written.show_vehicle_occupants = 1;
    written.show_containers = written.show_doors = written.show_dropped_loot = written.show_vehicle_loot = 1;
    written.aa_los_on = 1;
    written.aa_closest_first = 1;
    written.show_loot = written.show_loot_nodes = written.vehicle_chams = 1;
    written.show_self = 1;
    written.streamer_mode = 1;
    written.loot_tier_none = written.loot_tier_uncommon = written.loot_tier_epic = written.loot_tier_exotic = 1;
    written.aa_key = VK_RBUTTON;
    written.aa_bone = RR_AIM_FEET;
    written.color[7].rgb[0] = 117;
    hexa_check_selftest_condition(have_temp && hexa_save_config_file(config_path, &written) && hexa_load_config_file(config_path, &loaded) &&
          loaded.radar_range == 275 && loaded.radar_on == 1 && loaded.radar_world == 1 &&
          loaded.show_containers == 1 && loaded.show_doors == 1 && loaded.show_dropped_loot == 1 && loaded.show_vehicle_loot == 1 &&
          loaded.show_health == 1 && loaded.show_crouch == 1 && loaded.show_vehicle_markers == 1 && loaded.show_vehicle_occupants == 1 && loaded.aa_los_on == 1 &&
          loaded.aa_closest_first == 1 && loaded.aa_key == VK_RBUTTON && loaded.aa_bone == RR_AIM_FEET && loaded.color[7].rgb[0] == 117,
          "config round trip saves radar, aim and colors");
    hexa_check_selftest_condition(loaded.show_loot && loaded.show_loot_nodes && loaded.vehicle_chams,
          "config round trip saves loot and vehicle chams switches");
    hexa_check_selftest_condition(loaded.show_self == 1, "config round trip saves self ESP switch");
    hexa_check_selftest_condition(loaded.streamer_mode == 1, "config round trip saves streamer mode");
    hexa_check_selftest_condition(br_config_set(&loaded, "streamer_mode", 2) && loaded.streamer_mode == 1,
          "streamer mode clamps to the boolean setting range");
    {
        BR_Config legit = loaded, restored = {0};
        legit.aa_on = 0;
        legit.aa_smooth = 0;
        legit.aa_fov_px = 600;
        hexa_check_selftest_condition(br_config_set(&legit, "aa_legit", 1) && legit.aa_on == 1 &&
              legit.aa_smooth == 8 && legit.aa_fov_px == 90,
              "Legit enables gentle aim limits");
        hexa_check_selftest_condition(br_config_set(&legit, "aa_smooth", 0) && legit.aa_smooth == 8 &&
              br_config_set(&legit, "aa_fov_px", 600) && legit.aa_fov_px == 90,
              "Legit keeps smoothing and FOV bounded");
        hexa_check_selftest_condition(have_temp && hexa_save_config_file(config_path, &legit) &&
              hexa_load_config_file(config_path, &restored) && restored.aa_legit == 1 &&
              restored.aa_on == 1 && restored.aa_smooth == 8 && restored.aa_fov_px == 90,
              "Legit profile persists and reloads");
        hexa_check_selftest_condition(br_config_set(&legit, "aa_on", 0) && !legit.aa_legit,
              "disabling Aim Assist also disables Legit");
    }
    hexa_check_selftest_condition(br_loot_rarity_visible(&loaded, 0) && !br_loot_rarity_visible(&loaded, 1) &&
          br_loot_rarity_visible(&loaded, 2) && !br_loot_rarity_visible(&loaded, 3) &&
          br_loot_rarity_visible(&loaded, 4) && !br_loot_rarity_visible(&loaded, 5) &&
          br_loot_rarity_visible(&loaded, 6) && br_loot_rarity_visible(&loaded, -1),
          "loot tier filters round trip and map each rarity");
    if (have_temp) {
        written.radar_range = 125;
        hexa_check_selftest_condition(hexa_save_config_file(config_path, &written) && hexa_load_config_file(config_path, &loaded) &&
              loaded.radar_range == 125, "config save replaces the previous profile");
        FILE* legacy = _wfopen(config_path, L"w");
        int legacy_written = 0;
        if (legacy) {
            fputs("aa_visible=1\naa_head=0\n", legacy);
            legacy_written = fclose(legacy) == 0;
        }
        loaded.aa_los_on = 0;
        hexa_check_selftest_condition(legacy_written && hexa_load_config_file(config_path, &loaded) &&
              loaded.aa_los_on == 1 && loaded.aa_bone == 1 && loaded.radar_range == 125,
              "config imports legacy aim settings and retains unspecified values");
        legacy = _wfopen(config_path, L"a");
        legacy_written = 0;
        if (legacy) {
            fputs("aa_los_on=0\naa_bone=2\naa_visible=1\naa_head=0\n", legacy);
            legacy_written = fclose(legacy) == 0;
        }
        hexa_check_selftest_condition(legacy_written && hexa_load_config_file(config_path, &loaded) &&
              loaded.aa_los_on == 0 && loaded.aa_bone == 2,
              "config prefers current keys over legacy aliases");
        DeleteFileW(config_path);
    }

    /* 1. Check the IL2CPP layout constants used by this reader. */
    hexa_check_selftest_condition(U_OBJ_HEADER == 0x10, "IL2CPP object header is 16 bytes");
    hexa_check_selftest_condition(U_CLASS_STATIC == 0xB8, "Il2CppClass.static_fields at 0xB8 (metadata 39 layout)");
    hexa_check_selftest_condition(U_STR_LEN == 0x10 && U_STR_CHARS == 0x14, "Il2CppString length/char layout");
    hexa_check_selftest_condition(U_DICT_ENTRIES == 0x18 && U_DICT_COUNT == 0x20, "Dictionary _entries/_count layout");

    /* 2. generated offsets: present and plausible */
    hexa_check_selftest_condition(RR_OFF_CHAR_TRANSFORM == 0x58, "BattleCharacterModel.Transform from dump (0x58)");
    hexa_check_selftest_condition(RR_OFF_WEM_BATTLE_CHARS == 0x18, "WorldEntitiesModel._battleCharacters from dump (0x18)");
    hexa_check_selftest_condition(RR_OFF_WORLD_ENTITIES == 0x38, "WorldModel.WorldEntitiesModel from dump (0x38)");
    hexa_check_selftest_condition(RR_OFF_CAM_POS == 0x10 && RR_OFF_CAM_ROT == 0x1C, "BattleCameraModel Position/Orientation");

    /* 3. projection math: camera at origin looking +Z, 90 deg vertical FOV */
    RR_CAMERA cam;
    memset(&cam, 0, sizeof(cam));
    cam.pos.x = 0; cam.pos.y = 0; cam.pos.z = 0;
    cam.fwd.x = 0; cam.fwd.y = 0; cam.fwd.z = 1;
    cam.rot.w = 1.0f;
    cam.fov = 90.0f;
    cam.valid = 1;

    const int W = 1920, H = 1080;
    float sx = 0, sy = 0;
    RR_V3 p = { 0, 0, 10 };
    hexa_check_selftest_condition(game_w2s(&cam, &p, W, H, &sx, &sy) == 1 &&
          fabsf(sx - 960.0f) < 0.5f && fabsf(sy - 540.0f) < 0.5f,
          "world point on the axis projects to the screen centre");

    p.x = 10; p.y = 0; p.z = 10;            /* 45 deg right */
    int inside = game_w2s(&cam, &p, W, H, &sx, &sy);
    /* 90 deg is the VERTICAL fov, so the horizontal half-angle is
     * atan(aspect * tan(45)) = 60.6 deg and a 45 deg ray is inside the frame:
     * ndc_x = tan(45) / aspect = 0.5625 -> x = 1500. */
    hexa_check_selftest_condition(inside == 1 && fabsf(sx - 1500.0f) < 1.0f && fabsf(sy - 540.0f) < 0.5f,
          "45 deg right ray lands where the aspect ratio puts it");

    /* the ray exactly on the horizontal edge: atan(aspect*tan(45)) */
    p.x = 1.7777778f * 10.0f; p.y = 0; p.z = 10;
    game_w2s(&cam, &p, W, H, &sx, &sy);
    hexa_check_selftest_condition(sx > 1918.0f && sx < 1922.0f, "ray on the horizontal edge lands on the right border");

    p.x = 0; p.y = 10; p.z = 10;            /* 45 deg up */
    game_w2s(&cam, &p, W, H, &sx, &sy);
    hexa_check_selftest_condition(fabsf(sx - 960.0f) < 0.5f && sy < 5.0f, "45 deg up ray lands on the top edge");

    p.x = 0; p.y = 0; p.z = -5;
    hexa_check_selftest_condition(game_w2s(&cam, &p, W, H, &sx, &sy) == 0, "point behind the camera is rejected");
    (void)inside;

    /* 4. chain file parser (no driver needed: parsing only) */
    {
        const char* tmp = "selftest_chain.txt";
        FILE* f = fopen(tmp, "w");
        if (f) {
            fprintf(f, "# build 27148287 test\nworld = GameAssembly.dll+0x%X\ncamera = world+0x38 +0x18\n",
                    RR_SF_WORLDENTITIESMODEL);
            fclose(f);
        }
        int n = chain_load(tmp);
        hexa_check_selftest_condition(n == 2, "chain file parsed two symbols");
        hexa_check_selftest_condition(chain_defined("world") && chain_defined("camera"), "chain symbols are registered");
        DeleteFileA(tmp);
    }

    hexa_write_test_output("\n%s (%d failure%s)\n", g_fail ? "SELFTEST FAILED" : "SELFTEST OK",
           g_fail, g_fail == 1 ? "" : "s");
    return g_fail;
}

/* Probe. */

static void hexa_class_name_of(uint64_t obj, char* out, size_t n) {
    out[0] = 0;
    uint64_t k = u_klass(obj);
    if (!k) { snprintf(out, n, "<no class>"); return; }
    char nm[120];
    if (!u_class_name(k, nm, sizeof(nm))) { snprintf(out, n, "<bad name>"); return; }
    snprintf(out, n, "%s", nm);
}

static int hexa_run_probe(void) {
    if (!rr_attach(g_exe)) {
        hexa_write_test_output("[probe] '%s' is not running\n", g_exe);
        return 2;
    }
    hexa_write_test_output("[probe] pid %u\n", g_rr_pid);
    if (!rr_drv_open()) {
        hexa_write_test_output("[probe] kernel backend unavailable (map kernel-mode.sys first)\n");
        return 3;
    }
    uint64_t mod = 0;
    uint32_t size = 0;
    if (!rr_module("GameAssembly.dll", &mod, &size)) {
        hexa_write_test_output("[probe] GameAssembly.dll not in the module list of '%s'\n", g_exe);
        /* List loaded modules to help diagnose a missing GameAssembly.dll and
         * check whether the PEB/loader walk returns plausible results.
         */
        {
            static char names[96][64];
            uint64_t bases[96];
            uint32_t sizes[96];
            int n = rr_modules(&names[0][0], bases, sizes, 96);
            hexa_write_test_output("[probe] target modules: %d\n", n);
            for (int i = 0; i < n && i < 16; i++)
                hexa_write_test_output("    %-40s base=%llX size=%X\n", names[i],
                    (unsigned long long)bases[i], sizes[i]);
        }
        return 4;
    }
    hexa_write_test_output("[probe] GameAssembly.dll base=%llX size=%X\n",
           (unsigned long long)mod, size);
    hexa_write_test_output("[probe] image base=%llX\n", (unsigned long long)rr_image_base());
    {
        uint64_t world = 0, battle = 0, camera = 0;
        int found = game_entry_probe(&world, &battle, &camera);
        hexa_write_test_output("[probe] UnityEntry: %s world=%llX battle=%llX camera=%llX\n",
            found ? "validated" : "unavailable; scan fallback",
            (unsigned long long)world, (unsigned long long)battle,
            (unsigned long long)camera);
    }

    chain_load("robrun_chain.txt");
    hexa_write_test_output("[probe] chain symbols: %d\n", chain_count());
    for (int i = 0; i < chain_count(); i++) {
        uint64_t v = chain_value(i);
        char cn[120];
        hexa_class_name_of(v, cn, sizeof(cn));
        hexa_write_test_output("  %-12s = %llX  (%s)\n", chain_name(i), (unsigned long long)v, v ? cn : "null");
    }

    /* static-field candidates straight from the generated header */
    const struct { const char* n; uint32_t rva; } statics[] = {
        { "WorldEntitiesModel", RR_SF_WORLDENTITIESMODEL },
        { "WorldModel",         RR_SF_WORLDMODEL },
        { "BattleCameraModel",  RR_SF_BATTLECAMERAMODEL },
        { "BattleCharacterModel", RR_SF_BATTLECHARACTERMODEL },
    };
    for (int i = 0; i < (int)(sizeof(statics) / sizeof(statics[0])); i++) {
        if (!statics[i].rva) continue;
        uint64_t p = rr_u64(mod + statics[i].rva);
        char cn[120];
        hexa_class_name_of(p, cn, sizeof(cn));
        hexa_write_test_output("  static %-22s rva=%07X -> %llX (%s)\n", statics[i].n,
               statics[i].rva, (unsigned long long)p, p ? cn : "null");
    }

    int ok = game_init();
    hexa_write_test_output("[probe] game_init: %s\n", ok ? "world found" : "no world");
    char st[192];
    game_status(st, sizeof(st));
    hexa_write_test_output("[probe] status: %s\n", st);
    hexa_write_test_output("[probe] prim offset=0x%X dict offset=0x%X\n",
           game_prim_offset(), game_dict_offset());

    static RR_PLAYER players[RR_MAX_PLAYERS];
    RR_CAMERA cam;
    int n = 0;
    /* The scene guard deliberately needs two coherent samples. */
    for (int sample = 0; sample < 3; ++sample) {
        n = game_snapshot(players, RR_MAX_PLAYERS, &cam);
        if (n > 0 && cam.valid) break;
        Sleep(20);
    }
    game_status(st, sizeof(st));
    hexa_write_test_output("[probe] party: %s\n", st);
    hexa_write_test_output("[probe] players=%d camera=%s\n", n, cam.valid ? "valid" : "missing");
    for (int i = 0; i < n && i < 16; i++) {
        hexa_write_test_output("  #%-3d id=%-5d pos=(%.2f, %.2f, %.2f) dist=%.1f dead=%d local=%d rel=%u\n",
               i, players[i].id, players[i].pos.x, players[i].pos.y, players[i].pos.z,
               players[i].dist, players[i].dead, players[i].local, players[i].relationships);
    }
    if (n > 0) {
        uint64_t obj = players[0].addr;
        char cn[120];
        hexa_class_name_of(obj, cn, sizeof(cn));
        hexa_write_test_output("[probe] player[0] class=%s\n", cn);
        uint64_t hits[8];
        int h = chain_sweep_ptr(obj, 0x10, 0x200, "BattleCameraModel", hits, 8);
        hexa_write_test_output("[probe] player[0] -> BattleCameraModel hits: %d\n", h);
        for (int i = 0; i < h; i++) hexa_write_test_output("    %llX\n", (unsigned long long)hits[i]);
    }
    if (PL(chain_addr("world"))) {
        uint64_t w = chain_addr("world");
        uint64_t hits[8];
        int h = chain_sweep_ptr(w, 0x10, 0x200, "WorldEntitiesModel", hits, 8);
        hexa_write_test_output("[probe] world -> WorldEntitiesModel hits (offset 0x38 expected): %d\n", h);
        for (int i = 0; i < h; i++) {
            uint64_t e = hits[i];
            for (uint32_t off = 0x10; off <= 0x200; off += 8) {
                if (rr_u64(w + off) == e) hexa_write_test_output("    at +0x%X\n", off);
            }
        }
    }
    return n >= 0 ? 0 : 1;
}

/* --salook: read-only check that the three look models rr_silent.c pins are
 * where the dump says. Reads pointers, class names and the three direction
 * vectors; writes nothing. */
static int hexa_run_silent_aim_probe(void) {
    if (!rr_attach(g_exe)) { hexa_write_test_output("[salook] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[salook] kernel backend unavailable\n"); return 3; }
    uint64_t world = 0, battle = 0, camera = 0;
    int entry = game_entry_probe(&world, &battle, &camera);
    hexa_write_test_output("[salook] entry=%d world=%llX battle=%llX camera=%llX\n", entry,
        (unsigned long long)world, (unsigned long long)battle,
        (unsigned long long)camera);
    RR_CAMERA cam;
    memset(&cam, 0, sizeof cam);
    static RR_PLAYER list[128];
    int n = game_snapshot(list, 128, &cam);
    uint64_t local = 0;
    for (int i = 0; i < n; ++i) {
        if (list[i].local && list[i].addr) { local = list[i].addr; break; }
    }
    hexa_write_test_output("[salook] players=%d local=%llX cam=%d\n", n,
        (unsigned long long)local, cam.valid);
    if (!local) return 4;

    static const struct { const char* name; uint32_t ptr, field; } slots[3] = {
        { "LookDirectionModel",     0x70u,  0x10u },
        { "ShotInterpolationModel", 0x108u, 0x1Cu },
        { "LastLookDirectionModel", 0x88u,  0x18u }
    };
    for (int i = 0; i < 3; ++i) {
        uint64_t p = rr_u64(local + slots[i].ptr);
        char cls[160];
        cls[0] = 0;
        if (p) u_class_name(u_klass(p), cls, sizeof cls);
        float v[3] = { 0.0f, 0.0f, 0.0f };
        int got = p && rr_read(p + slots[i].field, v, sizeof v);
        float len = got ? sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) : 0.0f;
        hexa_write_test_output("[salook] %-24s ptr=%llX class='%s' vec=%d (%.3f %.3f %.3f) len=%.3f\n",
            slots[i].name, (unsigned long long)p, cls, got,
            v[0], v[1], v[2], len);
    }
    return 0;
}

/* Input test. */

/* --inputtest logs events from the same low-level keyboard hook used by
 * the overlay. Compare this log with the hotkey log to narrow down where
 * input delivery or action handling fails.
 */
static LRESULT CALLBACK hexa_input_test_callback(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN)) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)l;
        hexa_write_test_output("key vk=0x%02X %s ctrl=%d\n", (unsigned)k->vkCode,
            hexa_hotkey_id_from_vk((int)k->vkCode) ? "<hotkey>" : "",
            (GetAsyncKeyState(VK_CONTROL) & 0x8000) ? 1 : 0);
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int hexa_run_input_test(int seconds) {
    if (seconds <= 0) seconds = 30;
    hexa_write_test_output("input test: %d s, press INSERT / Ctrl+INSERT / F1 / END ...\n", seconds);
    HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, hexa_input_test_callback, GetModuleHandleW(NULL), 0);
    hexa_write_test_output("low-level hook: %s\n", h ? "installed" : "FAILED");
    if (!h) return 1;
    DWORD end = GetTickCount() + (DWORD)seconds * 1000;
    while (GetTickCount() < end) {
        MSG m;
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessage(&m);
        }
        Sleep(10);
    }
    UnhookWindowsHookEx(h);
    hexa_write_test_output("input test done\n");
    return 0;
}

/* Crash log. */

/* Record unhandled exceptions so an unexpected exit leaves diagnostics. */
/* Proper x64 walk (StackWalk64), so a crash log names the caller, not just the
 * CRT routine that happened to fault. */
static void hexa_log_exception_stack(EXCEPTION_POINTERS* ep, FILE* f) {
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (!dbg) return;
    typedef BOOL (WINAPI *PFN_SW64)(DWORD,HANDLE,HANDLE,LPSTACKFRAME64,PVOID,
        PREAD_PROCESS_MEMORY_ROUTINE64,PFUNCTION_TABLE_ACCESS_ROUTINE64,
        PGET_MODULE_BASE_ROUTINE64,PTRANSLATE_ADDRESS_ROUTINE64);
    typedef BOOL (WINAPI *PFN_SYM)(HANDLE,PCSTR,BOOL);
    typedef BOOL (WINAPI *PFN_SF)(HANDLE,DWORD64,PSYMBOL_INFO,PDWORD64);
    PFN_SW64 pSW = (PFN_SW64)(void*)GetProcAddress(dbg, "StackWalk64");
    PFN_SYM pSI = (PFN_SYM)(void*)GetProcAddress(dbg, "SymInitialize");
    PFN_SF pSF = (PFN_SF)(void*)GetProcAddress(dbg, "SymFromAddr");
    if (!pSW || !pSI) return;
    static int inited = 0;
    if (!inited) { pSI(GetCurrentProcess(), NULL, TRUE); inited = 1; }

    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf;
    memset(&sf, 0, sizeof(sf));
    sf.AddrPC.Offset = ctx.Rip;    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;

    for (int k = 0; k < 12; k++) {
        if (!pSW(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(),
                 &sf, &ctx, NULL, NULL, NULL, NULL)) break;
        HMODULE hm = NULL;
        char m[MAX_PATH] = "?";
        if (GetModuleHandleExA(0x4 | 0x2, (LPCSTR)sf.AddrPC.Offset, &hm) && hm)
            GetModuleFileNameA(hm, m, MAX_PATH);
        fprintf(f, "  frame[%d] %s+0x%llX\n", k, m,
                (unsigned long long)(sf.AddrPC.Offset - (uint64_t)hm));
    }
}

static LONG WINAPI rr_crash_filter(EXCEPTION_POINTERS* ep) {
    FILE* f = fopen("crash.log", "a");
    if (f) {
        {
            /* Name the module and RVA so the fault can be placed in a source file */
            char mod[MAX_PATH] = "?";
            HMODULE hm = NULL;
            if (GetModuleHandleExA(0x00000004 /*FROM_ADDRESS*/ | 0x00000002 /*UNCHANGED_REFCOUNT*/,
                                  (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &hm) && hm)
                GetModuleFileNameA(hm, mod, MAX_PATH);
            fprintf(f, "%lu exception=%08lX address=%p module=%s rva=0x%llX\n",
                    (unsigned long)GetTickCount(),
                    (unsigned long)ep->ExceptionRecord->ExceptionCode,
                    ep->ExceptionRecord->ExceptionAddress, mod,
                    (unsigned long long)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - (uintptr_t)hm));
        }
        hexa_log_exception_stack(ep, f);
        fclose(f);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

/* Loot object dump. */

/* --lootdump prints the cached objects behind displayed loot names.
 * Inspect the model, description, loot description and item description at
 * their resolved addresses to study fields not used by the renderer.
 */
static void hexa_dump_loot_bytes(uint64_t base, const uint8_t* p, unsigned len) {
    unsigned i, j;
    for (i = 0; i < len; i += 16) {
        unsigned n = len - i;
        if (n > 16) n = 16;
        hexa_write_test_output("    %016llX  ", (unsigned long long)(base + i));
        for (j = 0; j < 16; j++) {
            if (j < n) hexa_write_test_output("%02X ", p[i + j]);
            else hexa_write_test_output("   ");
        }
        hexa_write_test_output(" |");
        for (j = 0; j < n; j++) {
            unsigned char c = p[i + j];
            hexa_write_test_output("%c", (c >= 32 && c < 127) ? c : '.');
        }
        hexa_write_test_output("|\n");
    }
}

static void hexa_dump_loot_object(uint64_t addr, const char* label) {
    static uint8_t buf[0x800];
    char cn[96];
    uint64_t klass;
    uint32_t isz_e8 = 0, isz_f0 = 0;
    int ok_e8, ok_f0;
    unsigned isize, want, o;

    if (!PL(addr)) {
        hexa_write_test_output("  %s ---\n", label);
        return;
    }
    klass = u_klass(addr);
    if (!u_class_name(klass, cn, sizeof cn)) strcpy(cn, "?");
    ok_e8 = PL(klass) ? rr_read(klass + U_CLASS_GENCONT, &isz_e8, 4) : 0;
    ok_f0 = PL(klass) ? rr_read(klass + U_CLASS_INST_SIZE, &isz_f0, 4) : 0;

    /* Try the current and older instance-size locations, then use a bounded
     * measured window. A fallback size is an estimate and may omit fields.
     */
    if (ok_f0 && isz_f0 >= 0x18 && isz_f0 <= 0x800) isize = isz_f0;
    else if (ok_e8 && isz_e8 >= 0x18 && isz_e8 <= 0x800) isize = isz_e8;
    else if (strstr(cn, "LootNodeModel") || strstr(cn, "RandomLootObjectModel")) isize = 0xC0;
    else isize = 0x100;

    hexa_write_test_output("  %s @ %016llX  class=%s  size=0x%X  [0xF0=%u/%s 0xE8=%u/%s]\n",
        label, (unsigned long long)addr, cn, isize,
        isz_f0, ok_f0 ? "ok" : "unreadable", isz_e8, ok_e8 ? "ok" : "unreadable");

    want = isize;
    while (want > 0x18 && !rr_read(addr, buf, want)) want -= 8;
    if (!rr_read(addr, buf, want)) { hexa_write_test_output("    (unreadable)\n"); return; }

    for (o = 0x10; o + 8 <= want; o += 8) {
        uint64_t v, k2;
        char c2[96];
        memcpy(&v, buf + o, 8);
        if (!v) continue;
        if (!PL(v)) {
            uint32_t lo;
            float fv;
            memcpy(&lo, &v, 4);
            memcpy(&fv, &lo, 4);
            hexa_write_test_output("    +0x%02X = %d, %d   (0x%016llX)  lo32 f=%g\n",
                o, (int)lo, (int)(uint32_t)(v >> 32),
                (unsigned long long)v, (double)fv);
            continue;
        }
        k2 = u_klass(v);
        if (!u_class_name(k2, c2, sizeof c2)) {
            /* Print both 32-bit halves when a value is not identified as a pointer;
             * a packed pair of integers can be numerically larger than the pointer cutoff.
             */
            uint32_t lo;
            float fv;
            memcpy(&lo, &v, 4);
            memcpy(&fv, &lo, 4);
            hexa_write_test_output("    +0x%02X = %d, %d   (0x%016llX)  lo32 f=%g\n",
                o, (int)lo, (int)(uint32_t)(v >> 32),
                (unsigned long long)v, (double)fv);
            continue;
        }
        hexa_write_test_output("    +0x%02X -> %s @ %016llX", o, c2, (unsigned long long)v);
        if (strcmp(c2, "String") == 0) {
            char s[128];
            if (u_string(v, s, sizeof s)) hexa_write_test_output("  \"%s\"", s);
        } else if (strstr(c2, "IntData")) {
            hexa_write_test_output("  value=%d", rr_i32(v + 0x18));
        } else if (strstr(c2, "BoolData")) {
            hexa_write_test_output("  value=%u", (unsigned)rr_u32(v + 0x18));
        } else if (strstr(c2, "FloatData")) {
            hexa_write_test_output("  value=%.3f", rr_f32(v + 0x18));
        }
        hexa_write_test_output("\n");

        /* One level deeper for the wrapper types. A PrimitiveModel`1 /
         * ReferenceData`1 holds the real value at +0x10, so a field whose class
         * is only a wrapper tells us nothing until it is opened: the node's
         * per-instance amount, if it has one, is exactly this shape -
         * node+0x20 -> PrimitiveModel`1 -> +0x10 -> IntData -> +0x18. */
        if (strstr(c2, "PrimitiveModel") || strstr(c2, "ReferenceData")) {
            uint64_t inner = rr_u64(v + 0x10);
            char c3[96];
            if (PL(inner) && u_class_name(u_klass(inner), c3, sizeof c3)) {
                hexa_write_test_output("        inner %s @ %016llX", c3, (unsigned long long)inner);
                if (strstr(c3, "IntData")) hexa_write_test_output(" value=%d", rr_i32(inner + 0x18));
                else if (strstr(c3, "FloatData")) hexa_write_test_output(" value=%.3f", rr_f32(inner + 0x18));
                else if (strstr(c3, "BoolData")) hexa_write_test_output(" value=%u", (unsigned)rr_u32(inner + 0x18));
                else if (strstr(c3, "StringData")) {
                    uint64_t sp = rr_u64(inner + 0x18);
                    char s[96];
                    if (PL(sp) && u_string(sp, s, sizeof s)) hexa_write_test_output(" \"%s\"", s);
                } else if (strcmp(c3, "String") == 0) {
                    char s[96];
                    if (u_string(inner, s, sizeof s)) hexa_write_test_output(" \"%s\"", s);
                }
                hexa_write_test_output("\n");
            }
        }
    }
    hexa_dump_loot_bytes(addr, buf, want);
}

/* Case-insensitive substring test. Used for the name filter because the item
 * name in the data does not have to match the case the ESP draws. */
static int hexa_contains_ignore_case(const char* hay, const char* needle) {
    size_t nl = strlen(needle);
    if (!nl) return 1;
    for (; *hay; ++hay) {
        size_t k = 0;
        while (k < nl && hay[k]) {
            char a = hay[k], b = needle[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            ++k;
        }
        if (k == nl) return 1;
    }
    return 0;
}

static void hexa_dump_loot_entry(const RR_LOOT_ENT* e, int idx, const char* tag) {
    hexa_write_test_output("\n%s[%d] id=%d kind=%d rarity=%d name=\"%s\" pos=(%.1f, %.1f, %.1f)\n",
        tag, idx, e->id, e->kind, e->rarity, e->name, e->pos.x, e->pos.y, e->pos.z);
    hexa_dump_loot_object(e->obj, "node");
    hexa_dump_loot_object(e->desc, "desc");
    hexa_dump_loot_object(e->loot, "loot");
    hexa_dump_loot_object(e->inv, "item");
}

static void hexa_report_loot(const RR_LOOT_DEBUG* d, int got) {
    hexa_write_test_output("[lootdump] world=%016llX nodes dict=%016llX count=%d loose dict=%016llX count=%d cached=%d\n",
        (unsigned long long)d->world,
        (unsigned long long)d->dict_nodes, d->entries_nodes,
        (unsigned long long)d->dict_loose, d->entries_loose, got);
    hexa_write_test_output("[lootdump] nodes: seen=%d empty=%d unresolved=%d   loose: seen=%d empty=%d unresolved=%d\n",
        d->nodes_seen, d->nodes_empty, d->nodes_bad,
        d->loose_seen, d->loose_empty, d->loose_bad);
}

static int hexa_run_loot_dump(const char* filter) {
    static RR_LOOT_ENT ents[256];
    RR_LOOT_DEBUG dbg;
    int loops, n = 0, i, shown = 0, got;
    enum { MAX_SHOW = 3 };

    if (!rr_attach(g_exe)) { hexa_write_test_output("[lootdump] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[lootdump] kernel backend unavailable\n"); return 3; }
    if (!game_init()) { hexa_write_test_output("[lootdump] game_init: no world\n"); return 4; }
    hexa_write_test_output("[lootdump] pid %u filter=\"%s\"\n", g_rr_pid, filter ? filter : "");

    /* Drive the cache directly: the discovery worker only refreshes it every two
     * seconds and only when the overlay's loot switches are on, which a CLI
     * process cannot rely on. */
    memset(&dbg, 0, sizeof dbg);
    got = rr_loot_refresh(&dbg);
    hexa_report_loot(&dbg, got);
    for (loops = 0; got <= 0 && loops < 40; ++loops) {
        Sleep(200);
        got = rr_loot_refresh(&dbg);
    }
    if (got > 0) n = rr_loot_snapshot(ents, 256);
    hexa_write_test_output("[lootdump] %d loot entries after %d poll(s)\n", n, loops);
    if (!n) {
        hexa_report_loot(&dbg, got);
        hexa_write_test_output("[lootdump] nothing published.\n"
            "           world=0 means the scan found no WorldEntitiesModel;\n"
            "           count=0 means the dictionary is empty (area not streamed in);\n"
            "           count>0 with cached=0 means the entries failed validation.\n");
        return 5;
    }

    /* The names first: the filter is a convenience, and guessing at a name that
     * the data does not use is what makes a good dump look like an empty one. */
    hexa_write_test_output("\n[lootdump] all entries:\n");
    for (i = 0; i < n; ++i)
        hexa_write_test_output("  [%02d] kind=%d id=%-5d rarity=%d name=\"%s\"\n",
            i, ents[i].kind, ents[i].id, ents[i].rarity, ents[i].name);

    /* "#73" dumps exactly that index from the list above; otherwise nodes are
     * preferred over loose loot, because a filter like "cash" matches both and
     * the interesting one is the node. */
    {
        int want_idx = (filter && filter[0] == '#') ? atoi(filter + 1) : -1;
        if (want_idx >= 0) {
            if (want_idx < n) {
                hexa_dump_loot_entry(&ents[want_idx], want_idx, "");
                shown = 1;
            } else {
                hexa_write_test_output("\n[lootdump] index %d out of range (0..%d)\n", want_idx, n - 1);
            }
        } else {
            int pass, k;
            for (pass = 0; pass < 2 && shown < MAX_SHOW; ++pass) {
                int want_kind = pass == 0 ? 2 : 1;
                for (k = 0; k < n && shown < MAX_SHOW; ++k) {
                    if (ents[k].kind != want_kind) continue;
                    if (!hexa_contains_ignore_case(ents[k].name, filter)) continue;
                    hexa_dump_loot_entry(&ents[k], k, "");
                    ++shown;
                }
            }
        }
    }

    /* Nothing matched: the node's structure does not depend on its name, so dump
     * a couple of them anyway rather than returning empty-handed again. */
    if (!shown) {
        int fallback = 0;
        hexa_write_test_output("\n[lootdump] no name matched \"%s\" - dumping nodes regardless\n", filter);
        for (i = 0; i < n && fallback < 2; ++i) {
            if (ents[i].kind != 2) continue;
            hexa_dump_loot_entry(&ents[i], i, "  ");
            ++fallback;
        }
        shown = fallback;
    }

    hexa_write_test_output("\n[lootdump] %d of %d entries dumped\n", shown, n);
    return shown ? 0 : 6;
}

/* --lootset writes a requested range to each distinct cached loot-table
 * record. Read back each write to check the client value at that moment.
 * This does not establish that the server accepted a change.
 */
static int hexa_run_loot_set(const char* filter, int vmin, int vmax) {
    static RR_LOOT_ENT ents[256];
    static uint64_t done[32];
    RR_LOOT_DEBUG dbg;
    int n, i, k, ndone = 0, written = 0;

    if (!rr_attach(g_exe)) { hexa_write_test_output("[lootset] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[lootset] kernel backend unavailable\n"); return 3; }
    if (!game_init()) { hexa_write_test_output("[lootset] game_init: no world\n"); return 4; }
    (void)rr_loot_refresh(&dbg);
    n = rr_loot_snapshot(ents, 256);
    hexa_write_test_output("[lootset] %d entries, filter=\"%s\", target %d..%d\n",
        n, filter ? filter : "", vmin, vmax);
    if (!n) return 5;

    for (i = 0; i < n; ++i) {
        RR_LOOT_ENT* e = &ents[i];
        int old_min, old_max, new_min = -1, new_max = -1, dup = 0;

        if (!hexa_contains_ignore_case(e->name, filter)) continue;
        if (!u_is(e->loot, "LootNodeLootDescription")) continue;
        for (k = 0; k < ndone; ++k) if (done[k] == e->loot) { dup = 1; break; }
        if (dup) continue;
        if (ndone < (int)(sizeof(done) / sizeof(done[0]))) done[ndone++] = e->loot;

        old_min = rr_i32(e->loot + 0x28);
        old_max = rr_i32(e->loot + 0x2C);
        if (rr_write(e->loot + 0x28, &vmin, 4) && rr_write(e->loot + 0x2C, &vmax, 4)) {
            new_min = rr_i32(e->loot + 0x28);
            new_max = rr_i32(e->loot + 0x2C);
        }
        hexa_write_test_output("  %-22s table %016llX  %d..%d -> %d..%d  %s\n",
            e->name, (unsigned long long)e->loot, old_min, old_max,
            new_min, new_max,
            (new_min == vmin && new_max == vmax) ? "VERIFIED" : "NOT APPLIED");
        if (new_min == vmin && new_max == vmax) written++;
    }
    hexa_write_test_output("[lootset] %d distinct table(s), %d written and verified\n", ndone, written);
    return written ? 0 : 6;
}

/* --itemset writes the shared item-description value and checks the
 * client result. The meaning and persistence of that value depend on the
 * game build; a successful local write does not prove a payout changed.
 */
static int hexa_run_item_set(const char* filter, int value) {
    static RR_LOOT_ENT ents[256];
    static uint64_t done[32];
    RR_LOOT_DEBUG dbg;
    int n, i, k, ndone = 0, written = 0;

    if (!rr_attach(g_exe)) { hexa_write_test_output("[itemset] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[itemset] kernel backend unavailable\n"); return 3; }
    if (!game_init()) { hexa_write_test_output("[itemset] game_init: no world\n"); return 4; }
    (void)rr_loot_refresh(&dbg);
    n = rr_loot_snapshot(ents, 256);
    hexa_write_test_output("[itemset] %d entries, filter=\"%s\", value=%d\n", n, filter ? filter : "", value);
    if (!n) return 5;

    for (i = 0; i < n; ++i) {
        RR_LOOT_ENT* e = &ents[i];
        int old_v, new_v = -1, dup = 0;

        if (!hexa_contains_ignore_case(e->name, filter)) continue;
        if (!u_is(e->inv, "InventoryItemDescription")) continue;
        for (k = 0; k < ndone; ++k) if (done[k] == e->inv) { dup = 1; break; }
        if (dup) continue;
        if (ndone < (int)(sizeof(done) / sizeof(done[0]))) done[ndone++] = e->inv;

        old_v = rr_i32(e->inv + 0x2C);
        if (rr_write(e->inv + 0x2C, &value, 4)) new_v = rr_i32(e->inv + 0x2C);
        hexa_write_test_output("  %-22s item %016llX  value %d -> %d  %s\n",
            e->name, (unsigned long long)e->inv, old_v, new_v,
            (new_v == value) ? "VERIFIED" : "NOT APPLIED");
        if (new_v == value) written++;

        /* Loose loot also stores an instance quantity at +0x28 in this build.
         * Write it separately from the shared item-description value.
         */
        if (u_is(e->loot, "LootObjectItemDescription")) {
            int lo = rr_i32(e->loot + 0x28), ln = -1;
            if (rr_write(e->loot + 0x28, &value, 4)) ln = rr_i32(e->loot + 0x28);
            hexa_write_test_output("  %-22s loot %016llX  count %d -> %d  %s\n",
                e->name, (unsigned long long)e->loot, lo, ln,
                (ln == value) ? "VERIFIED" : "NOT APPLIED");
        }
    }
    hexa_write_test_output("[itemset] %d distinct item(s), %d written and verified\n", ndone, written);
    return written ? 0 : 6;
}

/* --cashscan searches the local character object graph for a supplied
 * amount as int32 and int64 values at four-byte alignment. Search depth
 * bounds traversal cost. A numeric match is a candidate, not proof that the
 * field controls the displayed balance. This diagnostic only reads memory.
 */
typedef struct { uint64_t addr, parent; uint32_t poff; int depth; } CASHNODE;

static int hexa_cash_node_visited(const CASHNODE* q, int n, uint64_t a) {
    int i;
    for (i = 0; i < n; ++i) if (q[i].addr == a) return 1;
    return 0;
}

static int hexa_run_cash_scan(long long amount, int maxdepth) {
    static CASHNODE q[3000];
    char cn[96];
    uint64_t start;
    int qn = 0, head = 0, hits = 0;

    if (!rr_attach(g_exe)) { hexa_write_test_output("[cashscan] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[cashscan] kernel backend unavailable\n"); return 3; }
    if (!game_init()) { hexa_write_test_output("[cashscan] game_init: no world\n"); return 4; }

    start = rr_local_player();
    if (!start) {
        RR_CAMERA cam;
        static RR_PLAYER players[RR_MAX_PLAYERS];
        int n = game_snapshot(players, RR_MAX_PLAYERS, &cam);
        hexa_write_test_output("[cashscan] no local player flagged yet (%d entities) - try again in game\n", n);
        return 5;
    }
    if (!u_class_name(u_klass(start), cn, sizeof cn)) strcpy(cn, "?");
    hexa_write_test_output("[cashscan] local player %016llX (%s), looking for %lld, depth %d\n",
        (unsigned long long)start, cn, amount, maxdepth);

    q[qn].addr = start; q[qn].parent = 0; q[qn].poff = 0; q[qn].depth = 0; qn++;

    while (head < qn) {
        CASHNODE n = q[head++];
        uint64_t klass = u_klass(n.addr);
        uint32_t isz = 0;
        unsigned want = 0x120, o;
        static uint8_t buf[0x400];

        if (!u_class_name(klass, cn, sizeof cn)) strcpy(cn, "?");
        if (PL(klass)) {
            isz = rr_u32(klass + U_CLASS_INST_SIZE);
            if (isz >= 0x18 && isz < 0x401) want = isz;
        }
        while (want > 0x18 && !rr_read(n.addr, buf, want)) want -= 8;
        if (!rr_read(n.addr, buf, want)) continue;

        /* 4-byte granularity catches an int32 wallet that is not 8-aligned. */
        for (o = 0x10; o + 4 <= want; o += 4) {
            int32_t v32;
            memcpy(&v32, buf + o, 4);
            if ((long long)v32 == amount) {
                hexa_write_test_output("[cashscan] HIT int32 %lld at %016llX  [%s]%s\n", amount,
                    (unsigned long long)(n.addr + o), cn,
                    n.parent ? "" : " (root object)");
                if (n.parent)
                    hexa_write_test_output("[cashscan]    reached from %016llX +0x%X\n",
                        (unsigned long long)n.parent, n.poff);
                hits++;
            }
            if (o + 8 <= want) {
                int64_t v64;
                memcpy(&v64, buf + o, 8);
                if (v64 == amount) {
                    hexa_write_test_output("[cashscan] HIT int64 %lld at %016llX  [%s]\n", amount,
                        (unsigned long long)(n.addr + o), cn);
                    hits++;
                }
            }
        }

        /* Any IntData/Int32Data in the graph is worth listing by value even when
         * it does not match: it shows what the wallet-sized fields look like. */
        if (strstr(cn, "IntData") || strstr(cn, "Int32Data")) {
            hexa_write_test_output("[cashscan]   intdata %016llX %s value=%d\n",
                (unsigned long long)n.addr, cn, rr_i32(n.addr + 0x18));
        }

        if (n.depth >= maxdepth) continue;
        for (o = 0x10; o + 8 <= want; o += 8) {
            uint64_t v, k2;
            char c2[96];
            memcpy(&v, buf + o, 8);
            if (!PL(v)) continue;
            k2 = u_klass(v);
            if (!u_class_name(k2, c2, sizeof c2)) continue;
            if (qn >= (int)(sizeof(q) / sizeof(q[0]))) break;
            if (hexa_cash_node_visited(q, qn, v)) continue;
            q[qn].addr = v; q[qn].parent = n.addr; q[qn].poff = o; q[qn].depth = n.depth + 1; qn++;
        }
    }
    hexa_write_test_output("[cashscan] %d object(s) walked, %d hit(s)\n", qn, hits);
    return hits ? 0 : 6;
}

/* Read a printable class name from a candidate Il2CppClass. Check the
 * embedded type self-pointer at both supported offsets and report the result
 * as stronger/weaker evidence rather than assuming one universal layout.
 */
static int hexa_class_name_at(uint64_t v, char* name, size_t n, int* strong) {
    uint64_t image, self;
    int i, any = 0;

    *strong = 0;
    if (!PL(v) || (v & 7)) return 0;
    image = rr_u64(v);
    if (!PL(image)) return 0;
    if (!u_class_name(v, name, n)) return 0;
    for (i = 0; name[i] && i < (int)n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 32 || c > 126) return 0;
        any = 1;
    }
    if (!any) return 0;
    if (rr_read(v + 0x20, &self, sizeof self) && self == v) *strong = 1;
    else if (rr_read(v + 0x18, &self, sizeof self) && self == v) *strong = 1;
    return 1;
}

/* Distinct class names seen behind the value matches, so a class that appears
 * many times can be told from a one-off false positive at a glance. */
typedef struct { char name[64]; int count, strong; } CASHCLS;
static CASHCLS g_cashcls[48];
static int g_ncashcls;

static void hexa_note_cash_class(const char* n, int strong) {
    int i;
    for (i = 0; i < g_ncashcls; ++i) {
        if (strcmp(g_cashcls[i].name, n) == 0) { g_cashcls[i].count++; g_cashcls[i].strong |= strong; return; }
    }
    if (g_ncashcls < (int)(sizeof(g_cashcls) / sizeof(g_cashcls[0]))) {
        memset(&g_cashcls[g_ncashcls], 0, sizeof(g_cashcls[g_ncashcls]));
        strncpy(g_cashcls[g_ncashcls].name, n, sizeof(g_cashcls[g_ncashcls].name) - 1);
        g_cashcls[g_ncashcls].count = 1;
        g_cashcls[g_ncashcls].strong = strong;
        g_ncashcls++;
    }
}

/* Report one hit, with the class of the object that contains it found by
 * scanning back for the object header (klass pointer at offset 0). Returns 1
 * when a class was identified, 0 when the hit was just a number. */
static int hexa_report_cash_match(uint64_t hit, long long amount, int verbose) {
    char cn[96];
    unsigned off;
    for (off = 0x10; off <= 0x400; off += 8) {
        uint64_t base = hit - off;
        int strong = 0;
        if (base < 0x10000) break;
        if (hexa_class_name_at(base, cn, sizeof cn, &strong)) {
            hexa_note_cash_class(cn, strong);
            if (verbose)
                hexa_write_test_output("[cashfind] %016llX = %lld   in %s +0x%X (%s)\n",
                    (unsigned long long)hit, amount, cn, off, strong ? "strong" : "weak");
            return 1;
        }
    }
    return 0;
}

/* --cashfind searches committed memory for a supplied int32 value and
 * keeps matches near a plausible managed-object header. This filters noise
 * but does not prove that a matched field controls the displayed amount.
 */
static int hexa_run_cash_find(long long amount) {
    enum { BATCH = 64, CHUNK = 0x1000, MAXSHOW = 80 };
    uint64_t addr = 0x10000;
    const uint64_t limit = 0x7FFFFFFEFFFFull;
    uint8_t* pool;
    long chunks = 0;
    int hits = 0, raw = 0;
    long long last_mb = -1;

    if (!rr_attach(g_exe)) { hexa_write_test_output("[cashfind] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[cashfind] kernel backend unavailable\n"); return 3; }
    pool = (uint8_t*)malloc((size_t)BATCH * CHUNK);
    if (!pool) return 6;
    hexa_write_test_output("[cashfind] searching all private memory for the int32 %lld\n", amount);

    /* Check class identification against the independently resolved local
     * player before interpreting search results. Failure here makes negative
     * results from the same identification logic inconclusive.
     */
    {
        uint64_t lp = rr_local_player();
        if (!lp) {
            hexa_write_test_output("[cashfind] self-check skipped: no local player flagged yet\n");
        } else {
            uint64_t k = u_klass(lp);
            char n[96];
            int strong = 0;
            if (hexa_class_name_at(k, n, sizeof n, &strong))
                hexa_write_test_output("[cashfind] self-check: player klass %016llX -> %s (%s)\n",
                    (unsigned long long)k, n, strong ? "strong" : "weak");
            else {
                free(pool);
                hexa_write_test_output("[cashfind] self-check FAILED: could not name the local player's own class\n"
                    "[cashfind] the identification logic is broken, so a scan would mean nothing - stop\n");
                return 7;
            }
        }
    }

    while (addr < limit) {
        RR_REGION rg;
        if (!rr_query_region(addr, &rg) || !rg.size) { addr += 0x10000; continue; }
        {
            uint64_t start = rg.base < 0x10000 ? 0x10000 : rg.base;
            uint64_t end = rg.base + rg.size;
            uint32_t pr = rg.protect & 0xFF;
            int usable = rg.state == 0x1000 && rg.type == 0x20000 &&
                         pr != 0 && !(pr & 0x01) && !(pr & 0x100);
            uint64_t q;
            for (q = start; usable && q < end; q += (uint64_t)BATCH * CHUNK) {
                RR_RD_REQ req[BATCH];
                int n = 0, i;
                for (i = 0; i < BATCH && q + (uint64_t)i * CHUNK < end; i++) {
                    uint64_t a = q + (uint64_t)i * CHUNK;
                    unsigned sz = (unsigned)((end - a) < CHUNK ? (end - a) : CHUNK);
                    req[n].addr = a; req[n].size = sz; req[n].dst = pool + (size_t)n * CHUNK;
                    memset(req[n].dst, 0, sz);
                    n++;
                }
                if (!n) break;
                if (rr_read_batch(req, n) <= 0) g_cashfind_bad++;
                for (i = 0; i < n; i++) {
                    uint8_t* p = (uint8_t*)(pool + (size_t)i * CHUNK);
                    unsigned o;
                    for (o = 0; o + 4 <= req[i].size; o += 4) {
                        int32_t v;
                        memcpy(&v, p + o, 4);
                        if ((long long)v != amount) continue;
                        raw++;
                        if (hexa_report_cash_match(req[i].addr + (uint64_t)o, amount, hits < MAXSHOW))
                            hits++;
                    }
                }
                chunks += n;
                {
                    long long mb = ((long long)chunks * CHUNK) >> 20;
                    if (mb != last_mb) {
                        last_mb = mb;
                        hexa_write_test_output("[cashfind] %lld MB read, %d raw, %d identified\n", mb, raw, hits);
                    }
                }
            }
            addr = (end > addr) ? end : addr + 0x10000;
        }
    }
    free(pool);
    hexa_write_test_output("[cashfind] %ld chunks, %d value(s) matched, %d inside an identifiable object%s\n",
        chunks, raw, hits, hits >= MAXSHOW ? " (display limit reached)" : "");
    /* Group matches by candidate class to highlight repeated patterns for
     * further inspection. Match frequency alone does not establish field meaning.
     */
    if (g_ncashcls) {
        int i, k;
        hexa_write_test_output("[cashfind] classes behind the matches:\n");
        for (i = 0; i < g_ncashcls; ++i) {
            int best = i;
            for (k = i + 1; k < g_ncashcls; ++k)
                if (g_cashcls[k].count > g_cashcls[best].count) best = k;
            if (best != i) { CASHCLS t = g_cashcls[i]; g_cashcls[i] = g_cashcls[best]; g_cashcls[best] = t; }
            hexa_write_test_output("  %-40s %3d  %s\n", g_cashcls[i].name, g_cashcls[i].count,
                g_cashcls[i].strong ? "strong" : "weak");
        }
    }
    if (g_cashfind_bad)
        hexa_write_test_output("[cashfind] WARNING: %ld batches returned no data\n", g_cashfind_bad);
    return hits ? 0 : 6;
}

/* --xfprobe samples both character transform fields and counts observed
 * changes. Comparing their cadence helps separate replicated updates from
 * rendered interpolation. The observed rate depends on the current session.
 */
static int hexa_run_transform_probe(int ms) {
    static RR_PLAYER players[RR_MAX_PLAYERS];
    RR_CAMERA cam;
    uint64_t addr = 0, t58 = 0, t60 = 0;
    float pa[3], pb[3];
    int have = 0, ca = 0, cb = 0, differ = 0, samples = 0;
    DWORD last_a = 0, last_b = 0;
    long sum_a = 0, sum_b = 0;

    if (!rr_attach(g_exe)) { hexa_write_test_output("[xfprobe] '%s' is not running\n", g_exe); return 2; }
    if (!rr_drv_open()) { hexa_write_test_output("[xfprobe] kernel backend unavailable\n"); return 3; }
    if (!game_init()) { hexa_write_test_output("[xfprobe] no world - get into a match first\n"); return 4; }

    int n = game_snapshot(players, RR_MAX_PLAYERS, &cam);
    float best = 1e30f;
    int best_i = -1;
    for (int i = 0; i < n; ++i) {
        if (!players[i].valid || players[i].local || players[i].is_loot ||
            players[i].is_vehicle || players[i].dead) continue;
        if (players[i].dist > 0.5f && players[i].dist < best) {
            best = players[i].dist;
            best_i = i;
        }
    }
    if (best_i < 0) { hexa_write_test_output("[xfprobe] no remote player in view (%d entries)\n", n); return 5; }

    addr = players[best_i].addr;
    t58 = rr_u64(addr + RR_OFF_CHAR_TRANSFORM);
    t60 = rr_u64(addr + RR_OFF_CHAR_REPL_TRANSFORM);
    hexa_write_test_output("[xfprobe] %d entries, target %016llX at %.1f m\n",
        n, (unsigned long long)addr, (double)best);
    hexa_write_test_output("[xfprobe] Transform          0x58 -> %016llX\n", (unsigned long long)t58);
    hexa_write_test_output("[xfprobe] ReplicatedTransform 0x60 -> %016llX\n", (unsigned long long)t60);
    if (!PL(t58) && !PL(t60)) {
        hexa_write_test_output("[xfprobe] neither offset resolved to a model - offsets are stale\n");
        return 6;
    }
    if (PL(t58) && rr_read(t58 + 0x10, pa, sizeof(pa)) == 0) memset(pa, 0, sizeof(pa));
    if (PL(t60) && rr_read(t60 + 0x10, pb, sizeof(pb)) == 0) memset(pb, 0, sizeof(pb));
    have = 1;

    if (ms < 500) ms = 500;
    if (ms > 5000) ms = 5000;
    hexa_write_test_output("[xfprobe] sampling for %d ms - keep the target moving\n", ms);
    DWORD t0 = timeGetTime();
    for (;;) {
        DWORD now = timeGetTime();
        if ((int)(now - t0) >= ms) break;
        if (PL(t58)) {
            float v[3];
            if (rr_read(t58 + 0x10, v, sizeof(v)) && memcmp(v, pa, sizeof(v)) != 0) {
                if (have && last_a) sum_a += (long)(now - last_a);
                ++ca;
                last_a = now;
                memcpy(pa, v, sizeof(pa));
            }
        }
        if (PL(t60)) {
            float v[3];
            if (rr_read(t60 + 0x10, v, sizeof(v)) && memcmp(v, pb, sizeof(v)) != 0) {
                if (have && last_b) sum_b += (long)(now - last_b);
                ++cb;
                last_b = now;
                memcpy(pb, v, sizeof(pb));
            }
        }
        if (PL(t58) && PL(t60) && memcmp(pa, pb, sizeof(pa)) != 0) ++differ;
        ++samples;
        Sleep(1);
    }

    hexa_write_test_output("[xfprobe] %d samples over %d ms\n", samples, ms);
    hexa_write_test_output("[xfprobe] 0x58 Transform          : %d changes, mean interval %.1f ms\n",
        ca, ca > 1 ? (double)sum_a / (double)(ca - 1) : 0.0);
    hexa_write_test_output("[xfprobe] 0x60 ReplicatedTransform: %d changes, mean interval %.1f ms\n",
        cb, cb > 1 ? (double)sum_b / (double)(cb - 1) : 0.0);
    hexa_write_test_output("[xfprobe] samples where the two disagree: %d of %d\n", differ, samples);
    hexa_write_test_output("[xfprobe] --- read this ---\n");
    hexa_write_test_output("[xfprobe] an interval near the simulated tick is the network transform;\n"
        "[xfprobe] one changing far more often is interpolated and is what the\n"
        "[xfprobe] overlay should be reading. If they never disagree, 0x60 is not\n"
        "[xfprobe] a separate transform on this build and the fix has to be\n"
        "[xfprobe] extrapolation by time-since-last-change instead.\n");
    return 0;
}

/* --aimtest samples the camera around a known SendInput movement to
 * estimate the current counts-to-angle ratio. No observed rotation can have
 * several causes, including focus, input filtering or a stale camera sample.
 */
static float hexa_aim_test_yaw(const RR_CAMERA* c) {
    return atan2f(c->fwd.x, c->fwd.z) * 57.29577951f;
}

static int hexa_run_aim_test(void) {
    static RR_PLAYER players[RR_MAX_PLAYERS];
    RR_CAMERA cam;
    float before, after;
    int n;

    if (!rr_attach(g_exe)) {
        hexa_write_test_output("[aimtest] '%s' is not running\n", g_exe);
        return 2;
    }
    if (!rr_drv_open()) {
        hexa_write_test_output("[aimtest] kernel backend unavailable\n");
        return 3;
    }
    if (!game_init()) {
        hexa_write_test_output("[aimtest] no world - get into a match first\n");
        return 4;
    }

    n = game_snapshot(players, RR_MAX_PLAYERS, &cam);
    if (!cam.valid) {
        hexa_write_test_output("[aimtest] camera invalid (players=%d) - cannot measure\n", n);
        return 5;
    }
    before = hexa_aim_test_yaw(&cam);
    hexa_write_test_output("[aimtest] players=%d  yaw before = %.3f deg\n", n, before);
    hexa_write_test_output("[aimtest] click into the game now - injecting in 5 s\n");
    Sleep(5000);

    hexa_write_test_output("[aimtest] sending 20 x +8 px horizontal\n");
    for (int i = 0; i < 20; i++) {
        hexa_move_aim_cursor(8, 0);
        Sleep(15);
    }
    Sleep(250);

    n = game_snapshot(players, RR_MAX_PLAYERS, &cam);
    after = cam.valid ? hexa_aim_test_yaw(&cam) : before;
    hexa_write_test_output("[aimtest] players=%d  yaw after  = %.3f deg  (delta %.3f)\n", n, after,
        after - before);

    /* Estimate mouse counts per degree from the observed yaw change. This
     * calibration depends on the current game sensitivity and valid camera reads.
     */
    float counts_sent = 20.0f * 8.0f;
    if (fabsf(after - before) > 0.05f) {
        float delta = fabsf(after - before);
        float deg_per_count = delta / counts_sent;
        /* Convert counts per degree into counts per reference pixel using the
         * vertical angle represented by a reference pixel.
         */
        int vh = g_sh > 16 ? g_sh : 1080;
        float deg_per_px = cam.fov / (float)vh;
        float counts_per_px = deg_per_px / deg_per_count;
        hexa_write_test_output("[aimtest] PASS: injected input moves the view (delta %.3f deg for %.0f counts)\n",
            after - before, (double)counts_sent);
        hexa_write_test_output("[aimtest] CALIBRATION %.2f mouse counts per degree   (%.4f deg per count)\n",
            (double)(counts_sent / delta), (double)deg_per_count);
        hexa_write_test_output("[aimtest] at %.0f deg FOV over %d px: %.3f counts per screen pixel\n",
            (double)cam.fov, vh, (double)counts_per_px);
        hexa_write_test_output("[aimtest] aim maths assumed 1.000 -> set aa_aim_cal=%d\n",
            (int)(counts_per_px * 100.0f + 0.5f));
        hexa_write_test_output("[aimtest] (CoreRR.cfg: aa_aim_cal=%d, then restart the overlay)\n",
            (int)(counts_per_px * 100.0f + 0.5f));
    } else
        hexa_write_test_output("[aimtest] FAIL: the view did not move. The game is not accepting\n"
            "           injected mouse input, so no aim tuning can help.\n");
    return 0;
}

/* --ctxread requests a thread context and logs the returned status.
 * It requests no suspension or register modification. The result tests this
 * driver operation only; it does not establish thread execution behavior.
 */
static int hexa_find_game_threads(uint32_t pid, uint32_t* out, int max);

static int hexa_run_context_read(void) {
    uint32_t tids[64];
    int n, got = 0, denied = 0;
    long first_fail = 0;

    if (!rr_attach(g_exe)) {
        hexa_write_test_output("[ctx] '%s' is not running\n", g_exe);
        return 2;
    }
    if (!rr_drv_open()) {
        hexa_write_test_output("[ctx] kernel backend unavailable (map the new kernel-mode.sys)\n");
        return 3;
    }

    n = hexa_find_game_threads(g_rr_pid, tids, 64);
    hexa_write_test_output("[ctx] pid %u, %d thread(s)\n", g_rr_pid, n);
    if (!n) return 4;

    for (int i = 0; i < n && i < 16; i++) {
        RR_THREAD_CTX ctx;
        long st = rr_drv_get_context(tids[i], &ctx);

        if (st == 0 && ctx.ok) {
            got++;
            hexa_write_test_output("[ctx] tid %-6u rip=%016llX rsp=%016llX rbp=%016llX flags=%08llX\n",
                tids[i], (unsigned long long)ctx.rip, (unsigned long long)ctx.rsp,
                (unsigned long long)ctx.rbp, (unsigned long long)ctx.rflags);
        } else {
            denied++;
            if (!first_fail) first_fail = st;
        }
    }

    hexa_write_test_output("[ctx] %d context(s) readable, %d not", got, denied);
    if (denied && first_fail)
        hexa_write_test_output(" (first status %08lX)\n", (unsigned long)first_fail);
    else
        hexa_write_test_output("\n");

    if (!got) {
        hexa_write_test_output("[ctx] no context obtainable - a context hijack is not available\n"
            "      on this system, and the write-only feature set stands.\n");
        return 5;
    }
    hexa_write_test_output("[ctx] contexts are readable; the next step is a stub that restores\n"
        "      the saved registers before resuming.\n");
    return 0;
}

/* Enumerate up to max thread IDs belonging to pid. Return the stored count,
 * or zero if the process has no matching threads or enumeration fails.
 */
static int hexa_find_game_threads(uint32_t pid, uint32_t* out, int max) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te;
    int n = 0;

    if (snap == INVALID_HANDLE_VALUE) return 0;
    memset(&te, 0, sizeof(te));
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            if (n < max) out[n++] = te.th32ThreadID;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return n;
}

/* Driver write self-test. */

/* --writetest checks driver reads and writes against a buffer owned by
 * this process, including rejection of an invalid address and split-batch
 * behavior. It requires the driver; it is separate from --selftest.
 */
static int hexa_run_write_test(void) {
    const size_t N = 64;
    uint8_t pattern[64], back[64];
    uint8_t* buf;
    int pass = 0, fail = 0;

    hexa_write_test_output("driver write test\n");

    if (!rr_drv_open()) {
        hexa_write_test_output("FAIL: driver not available (mapped? elevated? session key?)\n");
        return 1;
    }

    buf = (uint8_t*)VirtualAlloc(NULL, N, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) {
        hexa_write_test_output("FAIL: could not allocate the test buffer\n");
        rr_drv_close();
        return 1;
    }

    /* Address requests to this process so the test uses its own allocation. */
    g_rr_pid = GetCurrentProcessId();
    hexa_write_test_output("target pid %u (this process)\n", (unsigned)g_rr_pid);
    hexa_write_test_output("buffer %p, %u bytes\n", (void*)buf, (unsigned)N);

    for (size_t i = 0; i < N; i++) pattern[i] = (uint8_t)(0xA5u ^ (unsigned)(i * 7u));
    memset(buf, 0, N);

    if (rr_write((uint64_t)(uintptr_t)buf, pattern, N)) {
        pass++;
        hexa_write_test_output("write: accepted\n");
    } else {
        fail++;
        hexa_write_test_output("FAIL: rr_write rejected\n");
    }

    memset(back, 0, sizeof(back));
    if (!rr_read((uint64_t)(uintptr_t)buf, back, N)) {
        fail++;
        hexa_write_test_output("FAIL: read back rejected\n");
    } else if (memcmp(back, pattern, N) != 0) {
        fail++;
        hexa_write_test_output("FAIL: memory does not hold what was written\n");
    } else {
        pass++;
        hexa_write_test_output("read back: %u bytes match\n", (unsigned)N);
    }

    /* A write to an address no process maps must be refused, not "succeed":
     * reporting a failed write as done is the failure mode that would make a
     * feature look like it worked while changing nothing. */
    if (rr_write(0x10, pattern, 8)) {
        fail++;
        hexa_write_test_output("FAIL: write to 0x10 reported success\n");
    } else {
        pass++;
        hexa_write_test_output("write to 0x10 correctly refused\n");
    }

    /* Check a 64-page request (256 KiB) to exercise client-side splitting
     * across the driver reply limit. Verify item statuses and returned contents.
     */
    {
        enum { PAGES = 64, PSIZE = 0x1000 };
        const size_t BIG = (size_t)PAGES * PSIZE;
        static uint8_t back2[PAGES * PSIZE];
        uint8_t* big = (uint8_t*)VirtualAlloc(NULL, BIG, MEM_COMMIT | MEM_RESERVE,
                                              PAGE_READWRITE);
        if (!big) {
            fail++;
            hexa_write_test_output("FAIL: could not allocate the batch buffer\n");
        } else {
            RR_RD_REQ req[PAGES];
            int i, got, match = 1;
            size_t k;
            for (k = 0; k < BIG; k++) big[k] = (uint8_t)(k * 13u + 7u);
            memset(back2, 0, sizeof(back2));
            for (i = 0; i < PAGES; i++) {
                req[i].addr = (uint64_t)(uintptr_t)(big + (size_t)i * PSIZE);
                req[i].size = PSIZE;
                req[i].dst = back2 + (size_t)i * PSIZE;
            }
            got = rr_read_batch(req, PAGES);
            for (k = 0; k < BIG && match; k++) if (back2[k] != big[k]) match = 0;
            if (got == PAGES && match) {
                pass++;
                hexa_write_test_output("batch read: %d x 4 KB copied and matched (%u KB)\n",
                    PAGES, (unsigned)(BIG >> 10));
            } else {
                fail++;
                hexa_write_test_output("FAIL: batch read returned %d of %d want, content %s\n",
                    got, PAGES, match ? "ok" : "MISMATCH");
            }
            VirtualFree(big, 0, MEM_RELEASE);
        }
    }

    VirtualFree(buf, 0, MEM_RELEASE);
    g_rr_pid = 0;
    rr_drv_close();

    hexa_write_test_output("result: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}

/* Main. */

/* Scanner entry points live in their own translation units (rr_nodescan.c,
 * rr_classscan.c) because they own a whole-address-space read loop and have
 * nothing to do with the overlay. */
int run_nodescan(const char* text);
int run_classscan(const char* text);

/* `--no-pause`: the diagnostic modes normally wait for a key so a double-clicked
 * window does not vanish, but a .bat driving them would block forever. */
static int g_cli_no_pause;

static void hexa_pause_console(void) {
    if (g_cli_no_pause) return;
    hexa_write_test_output("press enter...");
    (void)getchar();
}

/* Read-only, headless sample of the same pose filter used by the renderer. */
static int hexa_run_cham_diagnostic(int trace) {
    if (!rr_attach(g_exe) || !rr_drv_open()) { hexa_write_test_output("attach or driver unavailable\n"); return 2; }
    BR_Config* cfg=br_get();
    cfg->enabled=1; cfg->cham_on=1; cfg->show_self=0;
    cfg->vehicle_chams=0; cfg->show_loot=0; cfg->show_loot_nodes=0; cfg->aa_on=0;
    hexa_write_test_output("initializing live reader\n");
    uint64_t world_hint=0;
    FILE* status=fopen("..\\1_run\\status.log","r");
    if (status) {
        char line[512];
        while (fgets(line,sizeof(line),status)) {
            char* found=strstr(line,"world=");
            if (found) world_hint=_strtoui64(found+6,NULL,16);
        }
        fclose(status);
    }
    if (!game_pose_diag_init(world_hint)) { hexa_write_test_output("live roster unavailable\n"); return 3; }
    game_pose_diag_enable(); cham_diag_enable();
    FILE* trace_file=trace?fopen("chamtrace.csv","w"):NULL;
    uint64_t trace_target=0;
    if (trace && !trace_file) { hexa_write_test_output("could not open trace file\n"); return 4; }
    if (trace_file) {
        fprintf(trace_file,"utc_ms,tick_ms,frame,id,player_x,player_y,player_z");
        const char* labels[4]={"head","neck","left","right"};
        for(int b=0;b<4;++b) for(int k=0;k<12;++k) fprintf(trace_file,",%s_%d",labels[b],k);
        fputc('\n',trace_file);
    }
    static RR_PLAYER players[RR_MAX_PLAYERS]; RR_CAMERA camera;
    DWORD start=timeGetTime(), report=start;
    unsigned ticks=0, players_seen=0;
    while (timeGetTime()-start < (trace?90000u:30000u)) {
        int n=game_snapshot(players,RR_MAX_PLAYERS,&camera);
        if (trace_file && !trace_target) {
            int chosen=-1;
            for (int i=0;i<n;++i) if (players[i].valid && !players[i].local && !players[i].is_loot &&
                !players[i].is_vehicle && players[i].cham_valid) {
                if (!_stricmp(players[i].name,"Ranzar")) { chosen=i; break; }
            }
            if (chosen>=0) { trace_target=players[chosen].addr; hexa_write_test_output("trace target name=%s id=%d\n",players[chosen].name,players[chosen].id); }
        }
        for (int i=0;i<n;++i) {
            if (players[i].valid && !players[i].local && !players[i].is_vehicle && !players[i].is_loot) ++players_seen;
            cham_diag_sample(&players[i]);
            if (trace_file && trace_target && players[i].addr==trace_target && players[i].cham_valid) {
                FILETIME ft; ULARGE_INTEGER utc;
                GetSystemTimeAsFileTime(&ft); utc.LowPart=ft.dwLowDateTime; utc.HighPart=ft.dwHighDateTime;
                unsigned long long utc_ms=(utc.QuadPart-116444736000000000ULL)/10000ULL;
                RR_PLAYER* x=&players[i];
                fprintf(trace_file,"%llu,%lu,%u,%d,%.6f,%.6f,%.6f",utc_ms,(unsigned long)timeGetTime(),ticks,x->id,x->pos.x,x->pos.y,x->pos.z);
                const int bones[4]={4,3,6,17};
                for(int b=0;b<4;++b) for(int k=0;k<12;++k) fprintf(trace_file,",%.7g",x->cham_skin[bones[b]][k]);
                fputc('\n',trace_file);
            }
        }
        ++ticks;
        DWORD now=timeGetTime();
        if (now-report >= 10000) {
            RR_CHAM_DIAG c=cham_diag_results(); RR_POSE_DIAG p=game_pose_diag_results();
            hexa_write_test_output("elapsed=%lu ticks=%u observed=%u fresh=%u repeated=%u initial=%u state=%u gap=%u jump=%u max_gap_ms=%u max_jump_m=%.3f attempts=%u success=%u failed=%u mesh_reused=%u cham_reused=%u no_mesh=%u\n",
                (unsigned long)(now-start),ticks,players_seen,c.fresh,c.repeated,c.initial,c.state,c.gap,c.jump,c.max_gap_ms,c.max_jump_m,
                p.attempts,p.success,p.failed,p.reused_mesh,p.reused_cham,p.missing_rig);
            hexa_write_test_output("motion moving=%u reversals=%u bone_jumps=%u max_bone_delta_m=%.3f head_spikes=%u left_spikes=%u right_spikes=%u\n",c.moving_samples,c.reversals,c.bone_jumps,c.max_bone_delta_m,c.head_spikes,c.left_spikes,c.right_spikes);
            hexa_write_test_output("local_quaternions samples=%u neck_reversals=%u left_reversals=%u right_reversals=%u paired_reads=%u paired_changes=%u\n",p.quat_samples,p.neck_reversals,p.left_reversals,p.right_reversals,p.pair_samples,p.pair_changes);
            hexa_write_test_output("asset_rest both_arms=%u rest_then_return=%u\n",p.both_arms_rest,p.rest_reversions);
            hexa_write_test_output("rotation_return_run_lengths 1=%u 2=%u 3=%u 4=%u 5=%u 6=%u\n",p.rotation_run_return[0],p.rotation_run_return[1],p.rotation_run_return[2],p.rotation_run_return[3],p.rotation_run_return[4],p.rotation_run_return[5]);
            hexa_write_test_output("coordinated_pose_holds=%u\n",p.held_spikes);
            hexa_write_test_output("standing_samples=%u seated_samples=%u seated_holds=%u seated_root_bypass=%u\n",p.standing_samples,p.seated_samples,p.seated_holds,p.seated_root_bypass);
            hexa_write_test_output("rotation_masks none=%u head=%u left=%u head_left=%u right=%u head_right=%u arms=%u all=%u\n",p.change_mask[0],p.change_mask[1],p.change_mask[2],p.change_mask[3],p.change_mask[4],p.change_mask[5],p.change_mask[6],p.change_mask[7]);
            hexa_write_test_output("rig_mapping_joints=%u close_alternatives=%u\n",p.mapping_joints,p.mapping_ambiguous);
            hexa_write_test_output("rig_named_joints=%u name_mismatches=%u\n",p.named_joints,p.mismatched_joints);
            for (int b=0;b<RR_CHAM_BONES;++b) if (p.ambiguous_by_bone[b]) hexa_write_test_output("rig_ambiguous bone=%d count=%u\n",b,p.ambiguous_by_bone[b]);
            for (int b=0;b<RR_CHAM_BONES;++b) if (p.mismatch_by_bone[b]) hexa_write_test_output("rig_mismatch bone=%d count=%u\n",b,p.mismatch_by_bone[b]);
            report=now;
        }
        Sleep(8);
    }
    if (trace_file) fclose(trace_file);
    return 0;
}
static int hexa_opened_from_archive(void) {
    wchar_t executable[MAX_PATH], temporary[MAX_PATH];
    DWORD exe_length = GetModuleFileNameW(NULL, executable, _countof(executable));
    DWORD temp_length = GetTempPathW(_countof(temporary), temporary);
    if (!exe_length || exe_length >= _countof(executable) ||
        !temp_length || temp_length >= _countof(temporary) ||
        _wcsnicmp(executable, temporary, temp_length) != 0) return 0;
    const wchar_t* folder = executable + temp_length;
    const wchar_t* end = wcschr(folder, L'\\');
    if (!end) return 0;
    size_t length = (size_t)(end - folder);
    if (length >= 4 && _wcsnicmp(folder, L"Rar$", 4) == 0) return 1;
    if (length >= 2 && _wcsnicmp(folder, L"7z", 2) == 0) return 1;
    for (size_t i = 0; i + 4 <= length; ++i)
        if (_wcsnicmp(folder + i, L".zip", 4) == 0) return 1;
    return 0;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hPrev; (void)nShow;
    rr_diag_begin("Hexa build 27148287 offline-offsets test");
    rr_diag("startup: executable opened");
    if (hexa_opened_from_archive()) {
        rr_diag("startup: blocked because executable is running inside archive preview");
        MessageBoxW(NULL,
                    L"Extract the ZIP first. Run the EXE from your Desktop or another folder.",
                    L"Hexa Studios", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    SetUnhandledExceptionFilter(rr_crash_filter);
    int mode_menu = lpCmd && strstr(lpCmd, "--menu");
    int mode_probe = lpCmd && strstr(lpCmd, "--probe");
    int mode_chamdiag = lpCmd && strstr(lpCmd, "--chamdiag");
    int mode_chamtrace = lpCmd && strstr(lpCmd, "--chamtrace");
    int mode_test = lpCmd && strstr(lpCmd, "--selftest");
    int mode_input = lpCmd && strstr(lpCmd, "--inputtest");
    int mode_write = lpCmd && strstr(lpCmd, "--writetest");
    int mode_nodescan = lpCmd && strstr(lpCmd, "--nodescan");
    int mode_classscan = lpCmd && strstr(lpCmd, "--classscan");
    int mode_lootdump = lpCmd && strstr(lpCmd, "--lootdump");
    int mode_lootset = lpCmd && strstr(lpCmd, "--lootset");
    int mode_itemset = lpCmd && strstr(lpCmd, "--itemset");
    int mode_cashscan = lpCmd && strstr(lpCmd, "--cashscan");
    int mode_cashfind = lpCmd && strstr(lpCmd, "--cashfind");
    int mode_ctx = lpCmd && strstr(lpCmd, "--ctxread");
    int mode_aimtest = lpCmd && strstr(lpCmd, "--aimtest");
    int mode_xfprobe = lpCmd && strstr(lpCmd, "--xfprobe");
    int mode_demo = lpCmd && strstr(lpCmd, "--demo");
    /* Process hiding is disabled. Legacy --nohide remains harmless for older
     * launchers. Capture exclusion is controlled separately by Streamer Mode. */
    /* Scripted runs must not stop at the end-of-mode prompt. */
    g_cli_no_pause = (lpCmd && strstr(lpCmd, "--no-pause")) ? 1 : 0;
    g_demo = mode_demo;
    {
        const char* e = lpCmd ? strstr(lpCmd, "--exe ") : NULL;
        if (e) {
            e += 6;
            size_t i = 0;
            while (*e && *e != ' ' && i + 1 < sizeof(g_exe)) g_exe[i++] = *e++;
            g_exe[i] = 0;
        }
    }

    if (mode_test) {
        hexa_open_test_output("selftest.log");
        hexa_write_test_output("RobRunESP selftest\n");
        int rc = hexa_run_selftest();
        if (getenv("RR_PAUSE")) { hexa_write_test_output("press enter..."); (void)getchar(); }
        hexa_close_test_output();
        return rc;
    }
    if (mode_chamdiag || mode_chamtrace) {
        hexa_open_test_output("chamdiag.log");
        int rc=hexa_run_cham_diagnostic(mode_chamtrace);
        hexa_close_test_output();
        return rc;
    }
    if (mode_input) {
        hexa_open_test_output("inputtest.log");
        int secs = 30;
        const char* s = lpCmd ? strstr(lpCmd, "--inputtest") : NULL;
        if (s) { s += 11; while (*s == ' ') s++; if (*s >= '0' && *s <= '9') secs = atoi(s); }
        int rc = hexa_run_input_test(secs);
        hexa_close_test_output();
        return rc;
    }
    if (mode_probe) {
        hexa_open_test_output("probe.log");
        hexa_write_test_output("RobRunESP probe\n");
        int rc = hexa_run_probe();
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (lpCmd && strstr(lpCmd, "--salook")) {
        hexa_open_test_output("salook.log");
        hexa_write_test_output("RobRunESP silent-aim look probe\n");
        int rc = hexa_run_silent_aim_probe();
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (mode_write) {
        hexa_open_test_output("writetest.log");
        int rc = hexa_run_write_test();
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (mode_xfprobe) {
        int ms = 2000;
        const char* a = lpCmd ? strstr(lpCmd, "--xfprobe ") : NULL;
        if (a) { int v = atoi(a + 10); if (v > 0) ms = v; }
        hexa_open_test_output("xfprobe.log");
        hexa_write_test_output("RobRunESP transform probe\n");
        int rc = hexa_run_transform_probe(ms);
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (mode_aimtest) {
        hexa_open_test_output("aimtest.log");
        hexa_write_test_output("RobRunESP injected input test\n");
        int rc = hexa_run_aim_test();
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (mode_nodescan) {
        hexa_open_test_output("nodescan.log");
        hexa_write_test_output("RobRunESP node scan\n");
        const char* a = strstr(lpCmd, "--nodescan ");
        int rc = run_nodescan(a ? a + 11 : "node_cash_1");
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }
    if (mode_cashfind) {
        const char* a = lpCmd ? strstr(lpCmd, "--cashfind ") : NULL;
        long long amount = 0;
        if (a) (void)sscanf(a + 11, "%lld", &amount);
        hexa_open_test_output("cashfind.log");
        hexa_write_test_output("RobRunESP whole-heap value search");
        int rc = hexa_run_cash_find(amount);
        hexa_close_test_output();
        return rc;
    }
    if (mode_cashscan) {
        const char* a = lpCmd ? strstr(lpCmd, "--cashscan ") : NULL;
        long long amount = 0;
        int depth = 3;
        if (a) (void)sscanf(a + 11, "%lld %d", &amount, &depth);
        if (depth < 1) depth = 1;
        if (depth > 5) depth = 5;
        hexa_open_test_output("cashscan.log");
        hexa_write_test_output("RobRunESP cash field scan");
        int rc = hexa_run_cash_scan(amount, depth);
        hexa_close_test_output();
        return rc;
    }
    if (mode_itemset) {
        const char* a = lpCmd ? strstr(lpCmd, "--itemset ") : NULL;
        int value = 0;
        char filt[64];
        memset(filt, 0, sizeof filt);
        strcpy(filt, "cash");
        if (a) (void)sscanf(a + 10, "%d %63s", &value, filt);
        hexa_open_test_output("itemset.log");
        hexa_write_test_output("RobRunESP item value write");
        int rc = hexa_run_item_set(filt, value);
        hexa_close_test_output();
        return rc;
    }
    if (mode_lootset) {
        const char* a = lpCmd ? strstr(lpCmd, "--lootset ") : NULL;
        int vmin = 0, vmax = 0;
        char filt[64];
        memset(filt, 0, sizeof filt);
        strcpy(filt, "cash");
        if (a) (void)sscanf(a + 10, "%d %d %63s", &vmin, &vmax, filt);
        hexa_open_test_output("lootset.log");
        hexa_write_test_output("RobRunESP loot table write\n");
        int rc = hexa_run_loot_set(filt, vmin, vmax);
        hexa_close_test_output();
        return rc;
    }
    if (mode_lootdump) {
        const char* a = lpCmd ? strstr(lpCmd, "--lootdump ") : NULL;
        const char* f = a ? a + 11 : "";
        hexa_open_test_output("lootdump.log");
        hexa_write_test_output("RobRunESP loot object dump\n");
        int rc = hexa_run_loot_dump(f);
        hexa_close_test_output();
        return rc;
    }
    if (mode_classscan) {
        /* run_classscan owns its own log and console; it must not share the
         * hexa_write_test_output() file handle or the two would truncate each other's log. */
        const char* a = strstr(lpCmd, "--classscan ");
        int rc = run_classscan(a ? a + 12 : "LootNodeModel,InventoryItemDescription");
        return rc;
    }
    if (mode_ctx) {
        hexa_open_test_output("ctxread.log");
        hexa_write_test_output("RobRunESP thread context probe\n");
        int rc = hexa_run_context_read();
        hexa_pause_console();
        hexa_close_test_output();
        return rc;
    }

    g_sw = GetSystemMetrics(SM_CXSCREEN);
    g_sh = GetSystemMetrics(SM_CYSCREEN);
    rr_diag("startup: screen=%dx%d menu_mode=%d demo_mode=%d", g_sw, g_sh,
            mode_menu ? 1 : 0, mode_demo ? 1 : 0);

    InitializeCriticalSection(&g_cs);
    br_get();                       /* allocates the shared config + defaults */
    br_config_load();

    if (!mode_menu && !mode_demo) {
        /* Remove any model bundles left by an interrupted older test before
         * Steam starts the game. This build never applies modified bundles. */
        int originals_ok = skeleton_bundle_restore();
        rr_diag("startup: original game bundles restored=%d", originals_ok);
        if (!originals_ok) {
            MessageBoxA(NULL,
                "Could not restore the original ROB RUN asset files. Close the game and verify its files in Steam before launching.",
                "Hexa Studios", MB_OK | MB_ICONERROR);
            return 2;
        }
        rr_diag("launcher: opening");
        int license_kind = br_launcher_run();
        rr_diag("launcher: result=%d", license_kind);
        if (!license_kind) return 0;
        g_admin_license = license_kind == 1;
    } else if (mode_demo && lpCmd && strstr(lpCmd, "--watermark-preview")) {
        g_admin_license = 0;
    }

    if (!mode_menu && !mode_demo) {
        /* The launcher already opened Steam and waited for the process.
         * If it exits during the handoff, ReadThread retries the attach. */
        g_rr_pid = 0;
        int attach_result = rr_attach(GAME_EXE);
        rr_diag("attach: initial result=%d pid=%lu", attach_result,
                (unsigned long)g_rr_pid);
        if (!rr_drv_open()) {
            rr_diag("ERROR: memory backend unavailable at overlay startup");
            MessageBoxA(NULL, "Memory backend unavailable. Check that the driver is running.",
                        "RobRunESP", 0);
            return 2;
        }
        /* Run discovery on ReadThread because scanning can take seconds. This
         * keeps the window, menu and hotkeys responsive while the footer shows progress.
         */
        g_show_footer = 1;
        snprintf(g_status, sizeof(g_status), "starting - discovering world...");
    }
    if (mode_demo) {
        snprintf(g_status, sizeof(g_status), "DEMO - synthetic players");
        g_show_footer = 1;
    }
    /* Standalone UI opens immediately; the overlay opens its menu with Insert. */
    br_set_menu_visible(mode_menu ? 1 : 0);
    br_start_menu(!mode_menu && !mode_demo);
    rr_diag("menu: start requested");

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = hexa_overlay_window_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = "RR_Overlay";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);

    g_hwnd = CreateWindowExA(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        "RR_Overlay", "RobRunESP", WS_POPUP, 0, 0, g_sw, g_sh,
        NULL, NULL, hInst, NULL);
    if (!g_hwnd) {
        rr_diag("ERROR: overlay window creation failed win32=%lu", (unsigned long)GetLastError());
        return 4;
    }
    rr_diag("overlay: window created");
    /* Apply before first presentation; timer also covers menu/demo-only modes. */
    SendMessageA(g_hwnd, WM_TIMER, 19, 0);
    SetTimer(g_hwnd, 19, 100, NULL);

    SetLayeredWindowAttributes(g_hwnd, 0, 255, LWA_ALPHA);
    if (mode_menu || mode_demo) ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);

    /* Real system hotkeys: delivered as WM_HOTKEY to the overlay thread even
     * while the game (or the menu) has the foreground. MOD_NOREPEAT so holding
     * the key does not flap the menu. The polled path in the render thread
     * covers the keys another application already registered. */
    g_hk_menu = RegisterHotKey(g_hwnd, 1, MOD_CONTROL | MOD_NOREPEAT, VK_INSERT) ? 1 : 0;
    g_hk_esp  = RegisterHotKey(g_hwnd, 2, MOD_CONTROL | MOD_NOREPEAT, VK_F1) ? 1 : 0;
    g_hk_quit = RegisterHotKey(g_hwnd, 3, MOD_CONTROL | MOD_NOREPEAT, VK_END) ? 1 : 0;
    g_kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, hexa_keyboard_hook_callback, GetModuleHandleW(NULL), 0);
    if (!mode_menu && !mode_demo) { hexa_sync_game_window(); SetTimer(g_hwnd, 18, 16, NULL); }
    int raw_ok = hexa_enable_raw_input();
    hexa_log_hotkey("init F1=%d INSERT=%d END=%d llhook=%d rawinput=%d",
           g_hk_menu, g_hk_esp, g_hk_quit, g_kb_hook ? 1 : 0, raw_ok);
    rr_diag("input: hotkey_f1=%d hotkey_insert=%d hotkey_end=%d hook=%d rawinput=%d",
            g_hk_esp, g_hk_menu, g_hk_quit, g_kb_hook ? 1 : 0, raw_ok);

    if (!mode_menu && !mode_demo) rr_los_start();
    if (!mode_menu) {
        HANDLE reader = CreateThread(NULL, 0, hexa_reader_thread, NULL, 0, NULL);
        rr_diag("thread: reader=%d win32=%lu", reader ? 1 : 0, (unsigned long)GetLastError());
        if (reader) CloseHandle(reader);
    }
    if (!mode_menu) {
        HANDLE renderer = CreateThread(NULL, 0, hexa_renderer_thread, NULL, 0, NULL);
        rr_diag("thread: renderer=%d win32=%lu", renderer ? 1 : 0, (unsigned long)GetLastError());
        if (renderer) CloseHandle(renderer);
    }
    if (!mode_menu && !mode_demo) rr_silent_start();
    if (!mode_menu && !mode_demo) rr_weapon_start();
    if (!mode_menu && !mode_demo) rr_noclip_start();

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    rr_diag("shutdown: message loop ended code=%ld", (long)msg.wParam);

    InterlockedExchange(&g_quit, 1);
    rr_noclip_stop();
    rr_silent_stop();
    rr_weapon_stop();
    rr_skin_restore();
    skeleton_bundle_restore();
    game_inventory_reveal_stop();
    br_stop_menu();
    br_config_save();
    rr_los_stop();
    /* After the message loop exits, close this client device handle. The
     * mapped image stays resident. overlay_exit() describes the exit policy.
     */
    rr_drv_close();
    return 0;
}