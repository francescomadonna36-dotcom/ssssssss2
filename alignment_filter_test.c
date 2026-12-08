/* Offline regression checks. br_data_path points only at the test directory. */
#include "rr_draw.c"
#include "rr_aim.h"
#include "rr_target_state.h"

static BR_Config config;
static int failures, checks;
/* Drawing backends are inert in these offline checks. */
void gpu_pen(RGBA c, float width) { (void)c; (void)width; }
void gpu_font(float size) { (void)size; }
void gpu_mesh_flush(void) {}
void r_line(float a, float b, float c, float d) { (void)a; (void)b; (void)c; (void)d; }
void r_rect(float x, float y, float w, float h, RGBA c, float s) { (void)x; (void)y; (void)w; (void)h; (void)c; (void)s; }
void r_ellipse(float x, float y, float w, float h, RGBA c, float s) { (void)x; (void)y; (void)w; (void)h; (void)c; (void)s; }
void r_fill_ellipse(float x, float y, float w, float h, RGBA c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
int r_fill_triangles(const float* xy, int n, const unsigned short* indices, int count, RGBA c) {
    (void)xy; (void)n; (void)indices; (void)count; (void)c; return 0;
}
void r_text(float x, float y, const char* text, RGBA c, int flags) { (void)x; (void)y; (void)text; (void)c; (void)flags; }
int br_config_save(void) { return 1; }
void game_w2s_many(const RR_CAMERA* camera, const RR_V3* points, int n, int w, int h, float* xy) {
    (void)camera; (void)points; (void)n; (void)w; (void)h; (void)xy;
}
int rr_los_check(RR_V3 start, RR_V3 end) { (void)start; (void)end; return RR_LOS_UNKNOWN; }
int rr_icon_get(const char* key, const unsigned char** px) { (void)key; (void)px; return 0; }
#define CHECK(condition, label) do { \
    int passed = !!(condition); ++checks; failures += !passed; \
    printf("[%s] %s\n", passed ? "PASS" : "FAIL", label); \
} while (0)

BR_Config* br_get(void) { return &config; }
int br_data_path(wchar_t* path, size_t capacity, const wchar_t* filename) {
    if (!GetCurrentDirectoryW((DWORD)capacity, path)) return 0;
    if (wcscat_s(path, capacity, L"\\friend-test-data")) return 0;
    if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    return !wcscat_s(path, capacity, L"\\") && !wcscat_s(path, capacity, filename);
}
int game_w2s(const RR_CAMERA* camera, const RR_V3* point, int width, int height, float* x, float* y) {
    (void)camera;
    if (!isfinite(point->x) || !isfinite(point->y) || !isfinite(point->z)) return 0;
    *x = width * .5f + point->x;
    *y = height * .5f - point->y;
    return 1;
}

enum { CHARACTER = 0x10000, STATE = 0x10400, KNOCKOUT = 0x10800,
       WRAPPER = 0x10c00, DATA = 0x11000 };
static uint8_t memory[0x1400];
static int direct_data, fail_reads;
static int state_read(uint64_t address, void* output, size_t size) {
    if (fail_reads || address < CHARACTER || address - CHARACTER > sizeof(memory) ||
        size > sizeof(memory) - (size_t)(address - CHARACTER)) return 0;
    memcpy(output, memory + address - CHARACTER, size);
    return 1;
}
static uint64_t state_pointer(uint64_t address) {
    uint64_t value = 0;
    state_read(address, &value, sizeof(value));
    return value;
}
static void state_write(uint64_t address, const void* input, size_t size) {
    memcpy(memory + address - CHARACTER, input, size);
}
static void state_edge(uint64_t address, uint64_t value) {
    state_write(address, &value, sizeof(value));
}
static int state_type(uint64_t object, const char* type) {
    const char* expected = object == CHARACTER ? "BattleCharacterModel" :
        object == STATE ? "BattleCharacterStateModel" :
        object == KNOCKOUT ? "KnockoutModel" :
        object == WRAPPER ? "PrimitiveModel`1" :
        object == DATA ? "LongData" : "";
    return !strcmp(type, expected);
}
static int state_string(uint64_t address, char* output, size_t size) {
    (void)address; (void)output; (void)size;
    return 0;
}
static void test_knockout(void) {
    const RR_TARGET_STATE_IO io = {state_pointer, state_type, state_read, state_string};
    const int64_t now = 1800000000000LL;
    state_edge(CHARACTER + RR_OFF_CHAR_STATE, STATE);
    state_edge(STATE + 0x30, KNOCKOUT);
    state_edge(KNOCKOUT + 0x10, WRAPPER);
    state_edge(WRAPPER + 0x10, DATA);
    int64_t end = now + 500;
    state_write(DATA + 0x18, &end, sizeof(end));
    RR_TARGET_STATE result = rr_target_state(CHARACTER, now, &io);
    CHECK(result.down_known && result.down, "knockout remains active during its last 500 ms");
    end = now + 1;
    state_write(DATA + 0x18, &end, sizeof(end));
    result = rr_target_state(CHARACTER, now, &io);
    CHECK(result.down_known && result.down, "knockout remains active until the last millisecond");
    end = now;
    state_write(DATA + 0x18, &end, sizeof(end));
    result = rr_target_state(CHARACTER, now, &io);
    CHECK(result.down_known && !result.down, "expired knockout releases the filter");
    end = now + 2000;
    state_write(DATA + 0x18, &end, sizeof(end));
    state_edge(KNOCKOUT + 0x10, DATA);
    result = rr_target_state(CHARACTER, now, &io);
    CHECK(result.down_known && result.down, "validated direct LongData layout is accepted");
    fail_reads = 1;
    result = rr_target_state(CHARACTER, now, &io);
    CHECK(!result.down_known && !result.down, "failed state reads remain unknown");
    fail_reads = 0;
}

static void test_friends_and_selection(void) {
    static RR_PLAYER player;
    RR_CAMERA camera = {0};
    player.addr = 0x20000; player.id = 7; player.valid = 1; player.health = 100;
    player.mesh_bones = 1; player.nbones = 1; player.bone_group[0] = 0;
    player.bone[0][0] = 5; player.bone[0][1] = 1; player.bone[0][2] = 10;
    strcpy_s(player.name, sizeof(player.name), "RegressionFriend");
    camera.valid = 1;
    config.aa_fov_px = 50; config.aa_ignore_knocked = 1;
    hexa_friends_clear();
    CHECK(rr_aim_pick(&player, 1, &camera, 1920, 1080, &config, 0, 0, NULL).player,
          "eligible player is initially selectable");
    CHECK(hexa_friend_set(&player, 1) && hexa_friend_is(&player), "GUI friend addition updates the shared name store");
    CHECK(!rr_aim_pick(&player, 1, &camera, 1920, 1080, &config, player.addr, player.id, NULL).player,
          "marking a friend releases a held target");
    player.addr = 0x30000; player.id = 8;
    CHECK(hexa_friend_is(&player), "friend remains excluded after model and entity ID change");
    memset(g_friend_name, 0, sizeof(g_friend_name)); g_friend_loaded = 0;
    CHECK(hexa_friend_is(&player), "persisted friend names reload from disk");
    CHECK(hexa_friend_set(&player, 0) && !hexa_friend_is(&player), "removing a friend clears its saved name");
    CHECK(hexa_friend_set(&player, 1), "friend can be marked again");
    hexa_friends_clear();
    memset(g_friend_name, 0, sizeof(g_friend_name)); g_friend_loaded = 0;
    CHECK(!hexa_friend_is(&player), "clear removes both address and persisted name exclusions");
    BR_Config copied = config;
    br_friend_set(&copied, player.id, player.addr, 1);
    CHECK(!rr_aim_pick(&player, 1, &camera, 1920, 1080, &copied, 0, 0, NULL).player,
          "selection honors exclusions in the supplied configuration");
    player.relationships = RR_REL_PARTY;
    CHECK(!rr_aim_pick(&player, 1, &camera, 1920, 1080, &config, player.addr, player.id, NULL).player,
          "party relationship releases a held target");
    player.relationships = 0; player.down = 1;
    CHECK(!rr_aim_pick(&player, 1, &camera, 1920, 1080, &config, player.addr, player.id, NULL).player,
          "active knockout releases a held target");
    config.aa_ignore_knocked = 0;
    CHECK(rr_aim_pick(&player, 1, &camera, 1920, 1080, &config, 0, 0, NULL).player,
          "disabling the knockout filter permits selection");
    player.down = 0; player.head = player.pos;
    CHECK(!rr_knocked(&player), "a low measured head alone does not classify a player as knocked");
}

static void test_live_visual_pose(void) {
    static RR_PLAYER player;
    player.addr = 0x40000; player.id = 9; player.cham_rig = 0x50000;
    player.mesh_bones = player.cham_valid = 1; player.cham_sample_at = 100;
    player.pos = (RR_V3){1, 0, 10}; player.head = (RR_V3){1, 1.8f, 10};
    player.bone[0][0] = 1; player.bone[0][1] = 1.6f; player.bone[0][2] = 10;
    (void)hexa_highlight_visual_pose(&player);
    player.cham_sample_at = 108;
    player.pos.x = 2; player.head.x = 2; player.bone[0][0] = 3;
    player.cham_skin[RR_RIG_L_ARM_1_JNT][3] = 3;
    const CHAM_VISUAL_POSE* pose = hexa_highlight_visual_pose(&player);
    CHECK(pose->anchors[0].x == 2 && pose->anchors[1].x == 2 && pose->anchors[2].x == 3,
          "box and skeleton anchors follow the current pose without blending lag");
    CHECK(!memcmp(pose->skin, player.cham_skin, sizeof(pose->skin)),
          "arm matrices retain the current measured transform");
}

int main(void) {
    test_knockout();
    test_friends_and_selection();
    test_live_visual_pose();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
