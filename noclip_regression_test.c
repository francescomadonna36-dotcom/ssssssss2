/* Synthetic memory and input only. No driver, game, or real keyboard access. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static SHORT test_key(int key);
static HWND test_foreground(void);
static DWORD test_window_pid(HWND window, DWORD* pid);
static BOOL test_counter(LARGE_INTEGER* value);
static BOOL test_frequency(LARGE_INTEGER* value);
static DWORD test_ticks(void);
static void test_sleep(DWORD milliseconds);
static DWORD test_temp(DWORD capacity, LPSTR path);
#define GetAsyncKeyState test_key
#define GetForegroundWindow test_foreground
#define GetWindowThreadProcessId test_window_pid
#define QueryPerformanceCounter test_counter
#define QueryPerformanceFrequency test_frequency
#define GetTickCount test_ticks
#define Sleep test_sleep
#define GetTempPathA test_temp
#include "rr_noclip.c"

enum { CHARACTER=0x10000, TRANSFORM=0x11000, BATTLE=0x12000, CAMERA=0x13000,
       INVEH=0x14000, VEHID=0x15000, ENTITIES=0x16000, WORLD=0x17000,
       DICTIONARY=0x18000, ROWS=0x19000, CAR=0x1a000, VEH_TRANSFORM=0x1b000,
       FLOAT_X=0x1c000, FLOAT_Y=0x1d000, FLOAT_Z=0x1e000, NEW_TRANSFORM=0x1f000 };
static unsigned char memory[0x11000];
static BR_Config config;
static uint64_t current_local = CHARACTER;
static int keys[256], focused=1, ready=1, fail_read, fail_write, write_count, invalid_writes;
static int checks, failures, worker_sleeps;
static int64_t microseconds;
static int unknown_layout;
uint32_t g_rr_pid=123;

#define CHECK(condition, label) do { \
    int passed=!!(condition); ++checks; failures+=!passed; \
    printf("[%s] %s\n",passed?"PASS":"FAIL",label); \
} while(0)
static void put(uint64_t address, const void* input, size_t size) {
    memcpy(memory+address-CHARACTER,input,size);
}
static void edge(uint64_t address, uint64_t value) { put(address,&value,sizeof(value)); }
static void number(uint64_t address, int32_t value) { put(address,&value,sizeof(value)); }
static void scalar(uint64_t address, float value) { put(address,&value,sizeof(value)); }
int rr_read(uint64_t address, void* output, size_t size) {
    if(fail_read || address<CHARACTER || address-CHARACTER>sizeof(memory) ||
       size>sizeof(memory)-(size_t)(address-CHARACTER))return 0;
    memcpy(output,memory+address-CHARACTER,size);return 1;
}
int rr_write(uint64_t address,const void* input,size_t size) {
    if(fail_write)return 0;
    if(!((address==TRANSFORM+RR_OFF_CTM_X || address==NEW_TRANSFORM+RR_OFF_CTM_X) && size==12) &&
       !((address==FLOAT_X+0x18 || address==FLOAT_Y+0x18 || address==FLOAT_Z+0x18) && size==4)) {
        ++invalid_writes;return 0;
    }
    ++write_count;put(address,input,size);return 1;
}
uint64_t rr_u64(uint64_t address) { uint64_t value=0;rr_read(address,&value,8);return value; }
int rr_drv_ready(void) { return ready; }
uint64_t rr_local_player(void) { return current_local; }
uint64_t game_battle_model(void) { return BATTLE; }
int game_skin_roots(uint64_t* battle,uint64_t* updater) { (void)battle;(void)updater;return 0; }
int game_entry_probe(uint64_t* world,uint64_t* battle,uint64_t* camera) {
    if(world)*world=WORLD;if(battle)*battle=BATTLE;if(camera)*camera=CAMERA;return 1;
}
BR_Config* br_get(void) { return &config; }
int u_is(uint64_t address,const char* type) {
    const char* expected = address==CHARACTER?"BattleCharacterModel":
        (address==TRANSFORM || address==NEW_TRANSFORM)?(unknown_layout?"Unsupported":"CharacterTransformModel"):
        address==BATTLE?"BattleModel":address==CAMERA?"BattleCameraModel":
        address==INVEH?"InVehicleModel":address==VEHID?"BattleEntityIdData":
        address==ENTITIES?"BattleEntitiesModel":address==WORLD?"WorldEntitiesModel":
        address==DICTIONARY?"Dictionary`2":address==CAR?"CarModel":
        address==VEH_TRANSFORM?"TransformModel":
        (address==FLOAT_X || address==FLOAT_Y || address==FLOAT_Z)?"FloatData":"";
    return !strcmp(type,expected);
}
int u_dict(uint64_t dictionary,int* count,uint64_t* entries,int* stride) {
    if(dictionary!=DICTIONARY)return 0;
    *count=1;*entries=ROWS;*stride=0x18;return 1;
}
static SHORT test_key(int key) { return key>=0 && key<256 && keys[key]?(SHORT)0x8000:0; }
static HWND test_foreground(void) { return focused?(HWND)1:NULL; }
static DWORD test_window_pid(HWND window,DWORD* pid) { (void)window;*pid=g_rr_pid;return 1; }
static BOOL test_counter(LARGE_INTEGER* value) { value->QuadPart=microseconds;return TRUE; }
static BOOL test_frequency(LARGE_INTEGER* value) { value->QuadPart=1000000;return TRUE; }
static DWORD test_ticks(void) { return (DWORD)(microseconds/1000); }
static void test_sleep(DWORD milliseconds) {
    microseconds+=(int64_t)milliseconds*1000;
    if(++worker_sleeps>=3)InterlockedExchange(&g_nc_quit,1);
}
static DWORD test_temp(DWORD capacity,LPSTR path) { (void)capacity;(void)path;return 0; }

static RR_V3 position(uint64_t transform) {
    RR_V3 value={0};rr_read(transform+RR_OFF_CTM_X,&value,sizeof(value));return value;
}
static void reset(void) {
    memset(memory,0,sizeof(memory));memset(&config,0,sizeof(config));memset(keys,0,sizeof(keys));
    g_nc=(RR_NoclipCtx){.speed=6,.fast_mult=2};
    g_nc_cam_ptr=0;g_nc_cam_at=0;current_local=CHARACTER;
    focused=ready=1;fail_read=fail_write=unknown_layout=0;write_count=invalid_writes=0;
    config.noclip_on=1;config.noclip_key=VK_F6;config.noclip_speed=6;
    microseconds=1000000;worker_sleeps=0;
    edge(CHARACTER+RR_OFF_CHAR_TRANSFORM,TRANSFORM);
    edge(CHARACTER+RR_OFF_CHAR_REPL_TRANSFORM,ENTITIES);
    edge(BATTLE+RR_OFF_BATTLE_CAMERA,CAMERA);
    RR_V3 forward={0,0,1},right={1,0,0},up={0,1,0};
    put(CAMERA+RR_OFF_CAM_FWD,&forward,sizeof(forward));
    put(CAMERA+RR_OFF_CAM_RIGHT,&right,sizeof(right));
    put(CAMERA+RR_OFF_CAM_UP,&up,sizeof(up));
}
static void step(void) {
    microseconds+=16000;
    rr_noclip_set_hold(true);
    rr_noclip_tick(current_local,NULL,BATTLE);
}

static void test_movement(void) {
    reset();keys[VK_F6]=keys['W']=1;step();
    CHECK(config.noclip_on && rr_noclip_is_enabled(),"F6 hold keeps the GUI master switch enabled");
    CHECK(write_count==1 && fabsf(position(TRANSFORM).z-.096f)<.00001f,"packed character coordinates receive one XYZ write");
    CHECK(rr_u64(CHARACTER+RR_OFF_CHAR_REPL_TRANSFORM)==ENTITIES && !invalid_writes,
          "replicated transform references and object headers are preserved");
    RR_V3 original={0};put(TRANSFORM+RR_OFF_CTM_X,&original,sizeof(original));
    step();
    CHECK(position(TRANSFORM).z>.19f,"repeated hold calls preserve the accumulated movement anchor");
    reset();keys['W']=keys['D']=1;step();RR_V3 diagonal=position(TRANSFORM);
    CHECK(fabsf(sqrtf(diagonal.x*diagonal.x+diagonal.z*diagonal.z)-.096f)<.00001f,
          "diagonal movement retains the configured speed");
    reset();keys['W']=keys['S']=1;step();
    CHECK(!write_count,"opposite movement keys cancel without writes");
    reset();keys['W']=keys[VK_SHIFT]=1;step();
    CHECK(fabsf(position(TRANSFORM).z-.192f)<.00001f,"Shift doubles movement speed");
    reset();keys[VK_SPACE]=1;RR_V3 tilted={0,0,1};put(CAMERA+RR_OFF_CAM_UP,&tilted,sizeof(tilted));step();
    CHECK(position(TRANSFORM).y>.09f && position(TRANSFORM).z==0,"Space rises along world vertical despite camera tilt");
    reset();keys[VK_CONTROL]=1;step();
    CHECK(position(TRANSFORM).y<-.09f,"Ctrl descends along world vertical");
}

static void test_gating_and_failures(void) {
    reset();keys['W']=1;focused=0;step();CHECK(!write_count && !rr_noclip_is_working(),"focus loss suppresses movement writes");
    reset();keys['W']=1;config.menu_open=1;step();CHECK(!write_count,"open menu suppresses movement writes");
    reset();keys['W']=1;config.noclip_on=0;step();CHECK(!write_count,"disabled master suppresses movement writes");
    reset();keys['W']=1;ready=0;step();CHECK(!write_count && !g_nc.has_anchor,"driver failure discards the movement anchor");
    reset();keys['W']=1;fail_read=1;step();CHECK(!write_count,"failed reads suppress movement writes");
    reset();keys['W']=1;fail_write=1;step();CHECK(!rr_noclip_is_working() && !g_nc.has_anchor,"failed writes reset state and report failure");
    reset();keys['W']=1;unknown_layout=1;step();CHECK(!write_count,"unknown transform classes are rejected");
    reset();keys['W']=1;scalar(TRANSFORM+RR_OFF_CTM_X,NAN);step();CHECK(!write_count,"nonfinite coordinates are rejected");
    reset();keys['W']=1;RR_V3 zero={0};put(CAMERA+RR_OFF_CAM_FWD,&zero,sizeof(zero));step();
    CHECK(!write_count,"invalid camera basis does not freeze or move the player");
    reset();keys['W']=1;step();edge(CHARACTER+RR_OFF_CHAR_TRANSFORM,NEW_TRANSFORM);
    scalar(NEW_TRANSFORM+RR_OFF_CTM_X,100);step();
    CHECK(position(NEW_TRANSFORM).x==100 && position(NEW_TRANSFORM).z<.1f,"replacement transform starts a fresh movement anchor");
    reset();keys['W']=1;step();rr_noclip_set_hold(false);memset(keys,0,sizeof(keys));
    for(int i=0;i<8;++i){microseconds+=16000;rr_noclip_tick(CHARACTER,NULL,BATTLE);}
    CHECK(nc_settling(),"reading back our own writes does not prematurely acknowledge a release");
    microseconds+=1100000;rr_noclip_tick(CHARACTER,NULL,BATTLE);
    CHECK(!nc_settling() && !rr_noclip_is_working(),"local release writes stop after their explicit time bound");
    reset();keys['W']=1;step();rr_noclip_set_hold(false);int before=write_count;focused=0;
    rr_noclip_tick(CHARACTER,NULL,BATTLE);
    CHECK(write_count==before && !nc_settling(),"focus loss also cancels release settling");
}

static void test_release_feedback(void) {
    reset();keys['W']=1;step();
    RR_V3 destination=position(TRANSFORM);
    rr_noclip_set_hold(false);memset(keys,0,sizeof(keys));
    for(int i=0;i<10;++i) {
        RR_V3 overwritten=destination;overwritten.z-=.03f*(i+1);
        put(TRANSFORM+RR_OFF_CTM_X,&overwritten,sizeof(overwritten));
        microseconds+=16000;rr_noclip_tick(CHARACTER,NULL,BATTLE);
    }
    CHECK(nc_dist(g_nc.release_pos,destination)<.00001f,
          "backward engine samples never replace the final local release target");
    CHECK(nc_dist(position(TRANSFORM),destination)<.00001f,
          "release-phase local writes use the final target throughout the bounded interval");
}

static void test_vehicle_layout(void) {
    reset();edge(CHARACTER+RR_OFF_CHAR_INVEH,INVEH);edge(INVEH+RR_OFF_INVEH_ID,VEHID);number(VEHID+0x18,17);
    edge(BATTLE+RR_OFF_BATTLE_ENTITIES,ENTITIES);edge(ENTITIES+RR_OFF_BATTLE_WORLD,WORLD);
    edge(WORLD+RR_OFF_WEM_CARS,DICTIONARY);number(ROWS,1);number(ROWS+8,17);edge(ROWS+16,CAR);
    number(CAR+RR_OFF_CAR_ID,17);edge(CAR+RR_OFF_CAR_TRANSFORM,VEH_TRANSFORM);
    edge(VEH_TRANSFORM+RR_OFF_TRANSFORM_X,FLOAT_X);edge(VEH_TRANSFORM+RR_OFF_TRANSFORM_Y,FLOAT_Y);
    edge(VEH_TRANSFORM+RR_OFF_TRANSFORM_Z,FLOAT_Z);scalar(FLOAT_X+0x18,30);
    keys['W']=1;step();float z=0;rr_read(FLOAT_Z+0x18,&z,4);
    CHECK(z>.09f && rr_u64(VEH_TRANSFORM+RR_OFF_TRANSFORM_X)==FLOAT_X &&
          rr_u64(VEH_TRANSFORM+RR_OFF_TRANSFORM_Y)==FLOAT_Y && rr_u64(VEH_TRANSFORM+RR_OFF_TRANSFORM_Z)==FLOAT_Z,
          "vehicle movement updates FloatData values while preserving all axis references");
    CHECK(position(TRANSFORM).x==0 && !invalid_writes,"seated movement uses the vehicle pivot without overwriting the character transform");
    NC_POSITION target;RR_V3 pos;CHECK(nc_position(VEH_TRANSFORM,&target,&pos),"vehicle FloatData layout is readable");
    edge(VEH_TRANSFORM+RR_OFF_TRANSFORM_Z,FLOAT_X);
    CHECK(!nc_write_position(&target,(RR_V3){1,2,3}),"changed axis references invalidate a previously resolved write target");
}
int main(void) {
    test_movement();test_gating_and_failures();test_vehicle_layout();test_release_feedback();
    reset();keys[VK_F6]=keys['W']=1;InterlockedExchange(&g_nc_quit,0);nc_worker(NULL);
    CHECK(worker_sleeps==3 && config.noclip_on && write_count==3,
          "actual worker loop processes F6 hold repeatedly without toggling its master off");
    printf("%d noclip checks, %d failures\n",checks,failures);
    return failures!=0;
}
