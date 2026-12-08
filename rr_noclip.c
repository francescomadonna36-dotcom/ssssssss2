/* rr_noclip.c - No-clip movement, status reporting and menu integration. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

#include "rr_noclip.h"
#include "rr_game.h"
#include "rr_mem.h"
#include "rr_unity.h"
#include "menu_bridge.h"
#include "robrun_offsets.h"
#include "robrun_sdk_offsets.h"

#ifndef PL
#define PL(p) (((uint64_t)(p)) >= 0x10000ULL && ((uint64_t)(p)) <= 0x00007FFFFFFEFFFFULL)
#endif

#ifndef RR_OFF_BATTLE_CAM_MODEL
#define RR_OFF_BATTLE_CAM_MODEL 0x358u
#endif

#ifndef RR_OFF_CHAR_TRANSFORM
#define RR_OFF_CHAR_TRANSFORM 0x58u
#endif

#if RR_OFF_CTM_Y != RR_OFF_CTM_X + 4 || RR_OFF_CTM_Z != RR_OFF_CTM_X + 8
#error CharacterTransformModel coordinates are no longer contiguous.
#endif

/* Limite di passo per tick. */
#define RR_NOCLIP_MAX_STEP 2.0f

/* Finestra in cui, dopo il rilascio, continuiamo a riaffermare la posizione. */
#define RR_NOCLIP_SETTLE_S 1.0

/* Differenza minima perche' valga la pena riscrivere. */
#define RR_NOCLIP_WRITE_EPS 0.0005f

/* TTL delle cache (ms). */
#define RR_NOCLIP_CAM_TTL 500
#define RR_OFF_PRIM_VALUE 0x18u

extern uint32_t g_rr_pid;

typedef struct {
    bool enabled;
    bool working;
    bool release_hold;
    double release_until;
    float speed;
    float fast_mult;
    bool has_anchor;
    RR_V3 anchor_pos;
    RR_V3 release_pos;
    char status[96];
    LARGE_INTEGER prev_counter;
    LARGE_INTEGER freq;
    bool has_timer;
} RR_NoclipCtx;

static RR_NoclipCtx g_nc = {
    .enabled = false,
    .working = false,
    .release_hold = false,
    .release_until = 0.0,
    .speed = 6.0f,
    .fast_mult = 2.0f,
    .has_anchor = false,
    .anchor_pos = { 0.0f, 0.0f, 0.0f },
    .release_pos = { 0.0f, 0.0f, 0.0f },
    .status = "No clip off",
    .prev_counter = { 0 },
    .freq = { 0 },
    .has_timer = false
};

static SRWLOCK g_nc_lock = SRWLOCK_INIT;

/* Diagnostica su %TEMP%\noclip_debug.txt, indipendente da rr_diag. */
static void nc_log(const char* fmt, ...) {
    char path[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, path);
    if (!n || n >= MAX_PATH) return;
    if (strcat_s(path, MAX_PATH, "noclip_debug.txt") != 0) return;
    FILE* f = NULL;
    if (fopen_s(&f, path, "a") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void nc_set_status(bool working, const char* text) {
    AcquireSRWLockExclusive(&g_nc_lock);
    g_nc.working = working;
    if (text) {
        strncpy(g_nc.status, text, sizeof(g_nc.status) - 1);
        g_nc.status[sizeof(g_nc.status) - 1] = '\0';
    }
    ReleaseSRWLockExclusive(&g_nc_lock);
}

static RR_V3 nc_add(RR_V3 a, RR_V3 b) {
    RR_V3 r = { a.x + b.x, a.y + b.y, a.z + b.z };
    return r;
}

static RR_V3 nc_scale(RR_V3 v, float s) {
    RR_V3 r = { v.x * s, v.y * s, v.z * s };
    return r;
}

static float nc_dist(RR_V3 a, RR_V3 b) {
    float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return sqrtf(x * x + y * y + z * z);
}

static bool v3_finite(RR_V3 v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static bool v3_sane_world(RR_V3 v) {
    return v3_finite(v) &&
           fabsf(v.x) <= 500000.0f &&
           fabsf(v.y) <= 500000.0f &&
           fabsf(v.z) <= 500000.0f;
}

static bool v3_normalize_safe(RR_V3 v, RR_V3 fallback, RR_V3* out) {
    if (!out) return false;
    float len = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len > 1e-6f && isfinite(len)) {
        out->x = v.x / len;
        out->y = v.y / len;
        out->z = v.z / len;
        return true;
    }
    *out = fallback;
    return false;
}

static bool game_is_focused(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || !g_rr_pid) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return (g_rr_pid != 0 && pid == g_rr_pid);
}

static float compute_dt(void) {
    if (!g_nc.has_timer) {
        g_nc.has_timer = QueryPerformanceFrequency(&g_nc.freq) != FALSE && g_nc.freq.QuadPart != 0;
        QueryPerformanceCounter(&g_nc.prev_counter);
        return 0.016f;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double elapsed = (double)(now.QuadPart - g_nc.prev_counter.QuadPart) / (double)g_nc.freq.QuadPart;
    g_nc.prev_counter = now;
    if (elapsed <= 0.0) return 0.001f;
    if (elapsed > 0.05) return 0.05f;
    return (float)elapsed;
}

static double qpc_seconds(void) {
    LARGE_INTEGER now, freq;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) return 0.0;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)freq.QuadPart;
}

/* BattleModel: prima il getter pubblico, poi la catena documentata
 * BattleEntitiesUpdater+0x70 -> BattleModel. */
static uint64_t nc_battle_model(void) {
    uint64_t b = game_battle_model();
    if (PL(b)) return b;
    uint64_t battle = 0, updater = 0;
    if (!game_skin_roots(&battle, &updater) || !PL(updater)) return 0;
    uint64_t model = 0;
    if (!rr_read(updater + 0x70, &model, sizeof(model)) || !PL(model)) return 0;
    return model;
}

/* Puntatore camera, con cache: la scansione di game_entry_probe e' la parte
 * costosa, i tre vettori li rileggiamo comunque ad ogni tick. */
static uint64_t g_nc_cam_ptr = 0;
static DWORD g_nc_cam_at = 0;

static uint64_t nc_camera_ptr(uint64_t battle_model) {
    DWORD now = GetTickCount();
    if (PL(g_nc_cam_ptr) && (DWORD)(now - g_nc_cam_at) < RR_NOCLIP_CAM_TTL) {
        return g_nc_cam_ptr;
    }
    uint64_t cam = 0;
    if (PL(battle_model) && rr_read(battle_model + RR_OFF_BATTLE_CAM_MODEL, &cam, sizeof(cam)) &&
        u_is(cam, "BattleCameraModel")) {
        g_nc_cam_ptr = cam;
        g_nc_cam_at = now;
        return cam;
    }
    if (game_entry_probe(NULL, NULL, &cam) && u_is(cam, "BattleCameraModel")) {
        g_nc_cam_ptr = cam;
        g_nc_cam_at = now;
        return cam;
    }
    g_nc_cam_ptr = 0;
    return 0;
}

static int nc_read_camera(RR_CAMERA* cam, uint64_t battle_model) {
    memset(cam, 0, sizeof(*cam));
    uint64_t camera = nc_camera_ptr(battle_model);
    if (!PL(camera)) return 0;
    RR_V3 fwd, right, up;
    if (!rr_read(camera + RR_OFF_CAM_FWD, &fwd, sizeof(fwd)) ||
        !rr_read(camera + RR_OFF_CAM_RIGHT, &right, sizeof(right)) ||
        !rr_read(camera + RR_OFF_CAM_UP, &up, sizeof(up))) {
        g_nc_cam_ptr = 0;
        return 0;
    }
    if (!v3_finite(fwd) || !v3_finite(right) || !v3_finite(up)) {
        g_nc_cam_ptr = 0;
        return 0;
    }
    cam->fwd = fwd;
    cam->right = right;
    cam->up = up;
    cam->fov = 60.0f;
    cam->valid = 1;
    return 1;
}

typedef struct {
    uint64_t model, axis[3];
    int contiguous;
} NC_POSITION;

/* CharacterTransformModel stores packed floats. TransformModel stores three
 * IPrimitiveData<float> references whose FloatData payload is at +0x18. */
static int nc_position(uint64_t model, NC_POSITION* target, RR_V3* pos) {
    memset(target, 0, sizeof(*target));
    target->model = model;
    if (u_is(model, "CharacterTransformModel")) {
        target->contiguous = 1;
        target->axis[0] = model + RR_OFF_CTM_X;
        target->axis[1] = model + RR_OFF_CTM_Y;
        target->axis[2] = model + RR_OFF_CTM_Z;
        return rr_read(target->axis[0], pos, sizeof(*pos)) && v3_sane_world(*pos);
    }
    if (!u_is(model, "TransformModel")) return 0;
    const uint32_t offsets[3] = {RR_OFF_TRANSFORM_X, RR_OFF_TRANSFORM_Y, RR_OFF_TRANSFORM_Z};
    float values[3];
    for (int i = 0; i < 3; ++i) {
        uint64_t data = 0;
        if (!rr_read(model + offsets[i], &data, sizeof(data)) || !u_is(data, "FloatData")) return 0;
        target->axis[i] = data + RR_OFF_PRIM_VALUE;
        if (!rr_read(target->axis[i], &values[i], sizeof(values[i]))) return 0;
    }
    *pos = (RR_V3){values[0], values[1], values[2]};
    return v3_sane_world(*pos);
}

static int nc_write_position(const NC_POSITION* target, RR_V3 pos) {
    NC_POSITION current;
    RR_V3 memory;
    if (!v3_sane_world(pos) || !nc_position(target->model, &current, &memory) ||
        memcmp(target->axis, current.axis, sizeof(target->axis)) ||
        target->contiguous != current.contiguous) return 0;
    if (target->contiguous) {
        if (nc_dist(pos, memory) <= RR_NOCLIP_WRITE_EPS) return 1;
        return rr_write(target->axis[0], &pos, sizeof(pos));
    }
    const float next[3] = {pos.x, pos.y, pos.z};
    const float previous[3] = {memory.x, memory.y, memory.z};
    for (int i = 0; i < 3; ++i) {
        if (fabsf(next[i] - previous[i]) > RR_NOCLIP_WRITE_EPS &&
            !rr_write(target->axis[i], &next[i], sizeof(next[i]))) return 0;
    }
    return 1;
}

/* Resolve a seated vehicle through the same dictionaries and entity-ID
 * layouts used by the snapshot reader. Its pivot preserves the seat offset. */
static int nc_active_transform(uint64_t character, uint64_t battle, uint64_t* transform) {
    uint64_t in_vehicle = 0;
    if (!rr_read(character + RR_OFF_CHAR_INVEH, &in_vehicle, sizeof(in_vehicle))) return 0;
    if (in_vehicle) {
        if (!u_is(in_vehicle, "InVehicleModel")) return 0;
        uint64_t data = rr_u64(in_vehicle + RR_OFF_INVEH_ID);
        int32_t vehicle_id = -1;
        if ((!u_is(data, "IntData") && !u_is(data, "BattleEntityIdData")) ||
            !rr_read(data + RR_OFF_PRIM_VALUE, &vehicle_id, sizeof(vehicle_id))) return 0;
        if (vehicle_id >= 0) {
            uint64_t entities = rr_u64(battle + RR_OFF_BATTLE_ENTITIES);
            uint64_t world = rr_u64(entities + RR_OFF_BATTLE_WORLD);
            if (!u_is(battle, "BattleModel") || !u_is(entities, "BattleEntitiesModel") ||
                !u_is(world, "WorldEntitiesModel")) return 0;
            for (int kind = 0; kind < 2; ++kind) {
                uint64_t dictionary = rr_u64(world + (kind ? RR_OFF_WEM_HELICOPTERS : RR_OFF_WEM_CARS));
                uint64_t entries = 0;
                int count = 0, stride = 0;
                if (!u_is(dictionary, "Dictionary`2") || !u_dict(dictionary, &count, &entries, &stride) ||
                    count > 4096 || stride != 0x18) continue;
                for (int i = 0; i < count; ++i) {
                    uint8_t row[0x18]; int32_t hash, key, id; uint64_t vehicle;
                    if (!rr_read(entries + (uint64_t)i * sizeof(row), row, sizeof(row))) return 0;
                    memcpy(&hash, row, 4); memcpy(&key, row + 8, 4); memcpy(&vehicle, row + 16, 8);
                    if (hash < 0 || key != vehicle_id || !u_is(vehicle, kind ? "HelicopterModel" : "CarModel")) continue;
                    if (!rr_read(vehicle + (kind ? RR_OFF_HELI_ID : RR_OFF_CAR_ID), &id, sizeof(id)) || id != key) return 0;
                    *transform = rr_u64(vehicle + (kind ? RR_OFF_HELI_TRANSFORM : RR_OFF_CAR_TRANSFORM));
                    return PL(*transform);
                }
            }
            return 0;
        }
    }
    *transform = rr_u64(character + RR_OFF_CHAR_TRANSFORM);
    return PL(*transform);
}

static int nc_write_current(uint64_t character, uint64_t battle, const NC_POSITION* target, RR_V3 pos) {
    BR_Config* cfg = br_get();
    uint64_t current_transform = 0;
    if (!cfg->noclip_on || cfg->menu_open || !game_is_focused() ||
        character != rr_local_player() || !u_is(character, "BattleCharacterModel") ||
        !nc_active_transform(character, battle, &current_transform) || current_transform != target->model) return 0;
    return nc_write_position(target, pos);
}

void rr_noclip_set_enabled(bool enabled) {
    AcquireSRWLockExclusive(&g_nc_lock);
    g_nc.enabled = enabled;
    g_nc.release_hold = false;
    if (!enabled) {
        g_nc.has_anchor = false;
    }
    ReleaseSRWLockExclusive(&g_nc_lock);

    BR_Config* cfg = br_get();
#ifdef RR_HAS_NOCLIP_CFG
    if (cfg) cfg->noclip_on = enabled ? 1 : 0;
#else
    (void)cfg;
#endif

    if (!enabled) {
        nc_set_status(false, "No clip off");
    }
}

bool rr_noclip_is_enabled(void) {
    AcquireSRWLockExclusive(&g_nc_lock);
    bool en = g_nc.enabled;
    ReleaseSRWLockExclusive(&g_nc_lock);
    return en;
}

bool rr_noclip_is_working(void) {
    AcquireSRWLockExclusive(&g_nc_lock);
    bool w = g_nc.working;
    ReleaseSRWLockExclusive(&g_nc_lock);
    return w;
}

void rr_noclip_get_status(char* out, size_t n) {
    if (!out || n == 0) return;
    AcquireSRWLockExclusive(&g_nc_lock);
    strncpy(out, g_nc.status, n - 1);
    out[n - 1] = '\0';
    ReleaseSRWLockExclusive(&g_nc_lock);
}

void rr_noclip_set_speed(float speed, float fast_mult) {
    AcquireSRWLockExclusive(&g_nc_lock);
    if (speed > 0.0f && isfinite(speed)) g_nc.speed = speed;
    if (fast_mult > 0.0f && isfinite(fast_mult)) g_nc.fast_mult = fast_mult;
    ReleaseSRWLockExclusive(&g_nc_lock);
}

void rr_noclip_set_hold(bool on) {
    AcquireSRWLockExclusive(&g_nc_lock);
    if (on) {
        if (!g_nc.enabled) {
            g_nc.release_hold = false;
            g_nc.has_anchor = false;
            g_nc.has_timer = false;
        }
        g_nc.enabled = true;
    } else {
        if (g_nc.enabled && g_nc.has_anchor) {
            /* Keep one immutable local destination for the bounded release.
             * Reading our own writes back does not prove engine acceptance. */
            g_nc.release_pos = g_nc.anchor_pos;
            g_nc.release_until = qpc_seconds() + RR_NOCLIP_SETTLE_S;
            g_nc.release_hold = true;
        }
        g_nc.enabled = false;
        g_nc.has_anchor = false;
    }
    ReleaseSRWLockExclusive(&g_nc_lock);
}

static int nc_settling(void) {
    AcquireSRWLockExclusive(&g_nc_lock);
    int s = g_nc.release_hold ? 1 : 0;
    ReleaseSRWLockExclusive(&g_nc_lock);
    return s;
}

static void nc_end_settle(const char* text) {
    AcquireSRWLockExclusive(&g_nc_lock);
    g_nc.release_hold = false;
    g_nc.has_anchor = false;
    ReleaseSRWLockExclusive(&g_nc_lock);
    if (text) nc_set_status(false, text);
}

void rr_noclip_tick(uint64_t local_char_model, const RR_CAMERA* cam, uint64_t battle_model) {
    float dt = compute_dt();
    BR_Config* cfg = br_get();
    bool focused = game_is_focused();
    if (!focused || cfg->menu_open || !cfg->noclip_on) {
        rr_noclip_set_hold(false);
        nc_end_settle(cfg->noclip_on ? "No clip paused" : "No clip off");
        return;
    }

    AcquireSRWLockExclusive(&g_nc_lock);
    bool releasing = g_nc.release_hold;
    bool enabled = g_nc.enabled;
    RR_V3 rel_pos = g_nc.release_pos;
    double rel_until = g_nc.release_until;
    ReleaseSRWLockExclusive(&g_nc_lock);

    if (!enabled && !releasing) {
        nc_set_status(false, "No clip off");
        return;
    }

    if (!rr_drv_ready() || !g_rr_pid) {
        nc_end_settle("No clip not work (driver/game)");
        return;
    }

    if (!PL(local_char_model) || local_char_model != rr_local_player() ||
        !u_is(local_char_model, "BattleCharacterModel")) {
        nc_end_settle("No clip waiting for local player");
        return;
    }
    uint64_t ctm = 0;
    NC_POSITION target;
    RR_V3 mem_pos;
    if (!nc_active_transform(local_char_model, battle_model, &ctm) ||
        !nc_position(ctm, &target, &mem_pos)) {
        nc_end_settle("No clip unavailable (transform layout)");
        return;
    }
    static uint64_t previous_character, previous_transform;
    static uint32_t previous_pid;
    if (local_char_model != previous_character || ctm != previous_transform || g_rr_pid != previous_pid) {
        nc_end_settle(NULL);
        releasing = false;
        previous_character = local_char_model;
        previous_transform = ctm;
        previous_pid = g_rr_pid;
        if (!enabled) return;
    }

    RR_V3 pos = mem_pos;

    if (releasing) {
        /* The release target is the last requested point. Engine rewinds
         * must not be accumulated into that target as normal movement. */
        pos = rel_pos;

        if (qpc_seconds() >= rel_until) {
            if (!nc_write_current(local_char_model, battle_model, &target, pos)) {
                nc_end_settle("No clip write failed");
                return;
            }
            nc_log("release end target=%.4f,%.4f,%.4f observed=%.4f,%.4f,%.4f error_m=%.4f; local write is not engine acknowledgement",
                   pos.x,pos.y,pos.z,mem_pos.x,mem_pos.y,mem_pos.z,nc_dist(pos,mem_pos));
            nc_end_settle("No clip released (local writes ended)");
            return;
        }

    } else {
        AcquireSRWLockExclusive(&g_nc_lock);
        if (!g_nc.has_anchor) {
            g_nc.anchor_pos = mem_pos;
            g_nc.has_anchor = true;
        }
        pos = g_nc.anchor_pos;
        float base_speed = g_nc.speed;
        float fast_mult = g_nc.fast_mult;
        ReleaseSRWLockExclusive(&g_nc_lock);

        RR_V3 fwd_fb = { 0.0f, 0.0f, 1.0f };
        RR_V3 right_fb = { 1.0f, 0.0f, 0.0f };
        RR_V3 up_fb = { 0.0f, 1.0f, 0.0f };
        RR_V3 fwd = fwd_fb;
        RR_V3 right = right_fb;
        RR_V3 up = up_fb;
        bool got_dir = false;

        RR_CAMERA local_cam;
        const RR_CAMERA* use_cam = cam;
        if (!use_cam || !use_cam->valid) {
            if (nc_read_camera(&local_cam, battle_model)) use_cam = &local_cam;
        }

        if (use_cam && use_cam->valid) {
            bool ok_f = v3_normalize_safe(use_cam->fwd, fwd_fb, &fwd);
            bool ok_r = v3_normalize_safe(use_cam->right, right_fb, &right);
            /* Space/Ctrl use world vertical, independently of camera pitch. */
            got_dir = (ok_f && ok_r);
        }

        if (!got_dir) {
            nc_end_settle("No clip waiting for camera");
            return;
        }
        RR_V3 move = { 0.0f, 0.0f, 0.0f };
        if (GetAsyncKeyState('W') & 0x8000)        move = nc_add(move, fwd);
        if (GetAsyncKeyState('S') & 0x8000)        move = nc_add(move, nc_scale(fwd, -1.0f));
        if (GetAsyncKeyState('D') & 0x8000)        move = nc_add(move, right);
        if (GetAsyncKeyState('A') & 0x8000)        move = nc_add(move, nc_scale(right, -1.0f));
        if (GetAsyncKeyState(VK_SPACE) & 0x8000)   move = nc_add(move, up);
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) move = nc_add(move, nc_scale(up, -1.0f));

        RR_V3 move_dir = { 0.0f, 0.0f, 0.0f };
        if (v3_normalize_safe(move, move_dir, &move_dir)) {
            float spd = base_speed;
            if (focused && (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
                spd *= fast_mult;
            }
            float step = spd * dt;
            if (step > RR_NOCLIP_MAX_STEP) step = RR_NOCLIP_MAX_STEP;
            RR_V3 next_pos = nc_add(pos, nc_scale(move_dir, step));
            if (v3_sane_world(next_pos)) pos = next_pos;
        }

        AcquireSRWLockExclusive(&g_nc_lock);
        g_nc.anchor_pos = pos;
        g_nc.has_anchor = true;
        ReleaseSRWLockExclusive(&g_nc_lock);
    }

    if (!nc_write_current(local_char_model, battle_model, &target, pos)) {
        nc_end_settle("No clip write failed");
        return;
    }


    nc_set_status(true, releasing ? "No clip settle" : "No clip active (local write)");
}

/* ---------------------------------------------------------------------------
 * Worker del bind: thread proprio, nessuna dipendenza dal renderer.
 * ------------------------------------------------------------------------- */

static HANDLE g_nc_thread;
static volatile LONG g_nc_quit = 0;

static uint64_t g_nc_lp = 0;
static uint64_t g_nc_bm = 0;

static void nc_refresh_ids(void) {
    uint64_t player = rr_local_player(), battle = nc_battle_model();
    if (player != g_nc_lp || battle != g_nc_bm) g_nc_cam_ptr = 0;
    g_nc_lp = player;
    g_nc_bm = battle;
}

static DWORD WINAPI nc_worker(LPVOID p) {
    (void)p;

    nc_log("worker avviato");

    DWORD last_diag = 0;
    int first_fly = 1;

    for (;;) {
        if (InterlockedCompareExchange(&g_nc_quit, 0, 0)) break;

        BR_Config* cfg = br_get();
        if (!cfg) {
            Sleep(50);
            continue;
        }

        int held = (GetAsyncKeyState(cfg->noclip_key) & 0x8000) != 0;
        int focused = game_is_focused() ? 1 : 0;
        int ready = cfg->noclip_on && !cfg->menu_open && focused;
        int settling = nc_settling();

        if (held && ready) {
            rr_noclip_set_hold(true);
        } else {
            rr_noclip_set_hold(false);
        }

        if (!ready) {
            nc_end_settle(cfg->noclip_on ? "No clip paused" : "No clip off");
            g_nc_cam_ptr = 0;
            g_nc.has_timer = false;
        }
        if (ready && (held || settling)) {
            nc_refresh_ids();
            RR_CAMERA cam;
            int cam_ok = nc_read_camera(&cam, g_nc_bm);
            rr_noclip_set_speed((float)cfg->noclip_speed, 2.0f);
            rr_noclip_tick(g_nc_lp, cam_ok ? &cam : NULL, g_nc_bm);
            if (held && first_fly) {
                first_fly = 0;
                nc_log("primo volo: lp=%llX bm=%llX cam=%d",
                       (unsigned long long)g_nc_lp,
                       (unsigned long long)g_nc_bm, cam_ok);
            }
        }

        DWORD now = GetTickCount();
        if (now - last_diag >= 1000) {
            last_diag = now;
            char st[96];
            rr_noclip_get_status(st, sizeof(st));
            nc_log("on=%d menu=%d focus=%d key=0x%X held=%d drv=%d pid=%lu lp=%llX bm=%llX en=%d wk=%d st=%s",
                   cfg->noclip_on, cfg->menu_open, focused, cfg->noclip_key, held,
                   rr_drv_ready() ? 1 : 0, (unsigned long)g_rr_pid,
                   (unsigned long long)g_nc_lp, (unsigned long long)g_nc_bm,
                   rr_noclip_is_enabled() ? 1 : 0,
                   rr_noclip_is_working() ? 1 : 0, st);
        }

        Sleep(held ? 8 : (settling ? 12 : 20));
    }

    nc_log("worker terminato");
    return 0;
}

/* Started explicitly after the application initializes its shared state. */
void rr_noclip_start(void) {
    if (g_nc_thread) return;
    InterlockedExchange(&g_nc_quit, 0);
    g_nc_thread = CreateThread(NULL, 0, nc_worker, NULL, 0, NULL);
    if (!g_nc_thread) nc_set_status(false, "No clip worker unavailable");
}

void rr_noclip_stop(void) {
    InterlockedExchange(&g_nc_quit, 1);
    if (g_nc_thread) {
        WaitForSingleObject(g_nc_thread, INFINITE);
        CloseHandle(g_nc_thread);
        g_nc_thread = NULL;
    }
    nc_end_settle("No clip off");
}
