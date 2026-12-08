/* Test the actual cache and complete-pose hold extracted from rr_game.c. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "rr_game.h"
#include "rr_pose_rebase.h"
#include "rr_pose_continuity.h"
#include ".test-build/pose_runtime.c"
static int checks,failures;
#define CHECK(condition,label) do { int ok=!!(condition);++checks;failures+=!ok;printf("[%s] %s\n",ok?"PASS":"FAIL",label); } while(0)
int main(void) {
    CHECK(MOTION_SLOTS>=RR_MAX_PLAYERS,"motion cache accommodates the complete supported player roster");
    for(int i=0;i<RR_MAX_PLAYERS;++i) {
        MOTION* slot=hexa_find_motion_slot(0x10000+(uint64_t)i);
        slot->ok=1;slot->t=100;slot->mesh_time=(DWORD)i+1;
    }
    int retained=0;
    for(int i=0;i<RR_MAX_PLAYERS;++i) {
        MOTION* slot=hexa_find_motion_slot(0x10000+(uint64_t)i);
        retained+=slot->mesh_time==(DWORD)i+1;
    }
    CHECK(retained==RR_MAX_PLAYERS,"a second full roster pass does not evict live pose histories");
    static MOTION saved;static RR_PLAYER player;
    saved.mesh_valid=saved.mesh_full_rig=saved.mesh_cham_valid=1;
    saved.mesh_nbones=RR_CHAM_BONES;saved.mesh_time=saved.cham_time=100;
    saved.mesh_feet=(RR_V3){10,0,0};saved.mesh_top=(RR_V3){10,1.8f,0};saved.cham_root=0x20000;
    for(int i=0;i<RR_CHAM_BONES;++i){saved.mesh_bone[i][0]=10;saved.cham_skin[i][3]=10;}
    CHECK(hexa_hold_complete_pose(&saved,&player,(RR_V3){10.1f,0,0},116)&&player.full_rig&&player.cham_valid&&
          player.nbones==RR_CHAM_BONES,"brief palette failure retains the complete skeleton and skin together");
    CHECK(fabsf(player.bone[0][0]-10.1f)<.00001f&&fabsf(player.cham_skin[0][3]-10.1f)<.00001f&&
          fabsf(player.head.x-10.1f)<.00001f,"retained joints, skin and head follow the freshly measured root");
    CHECK(saved.mesh_time==100&&saved.cham_time==100,"retaining a pose does not renew its cache lifetime");
    CHECK(hexa_hold_complete_pose(&saved,&player,(RR_V3){10.2f,0,0},150)&&fabsf(player.bone[0][0]-10.2f)<.00001f,
          "repeated holds use the original sample without accumulating translation twice");
    CHECK(!hexa_hold_complete_pose(&saved,&player,(RR_V3){10,0,0},200),"expired complete pose is never retained indefinitely");
    CHECK(!hexa_hold_complete_pose(&saved,&player,(RR_V3){11,0,0},120),"teleport invalidates a retained pose");
    player.inveh=1;CHECK(!hexa_hold_complete_pose(&saved,&player,(RR_V3){10,0,0},120),"moving seated poses cannot reuse an old world-space skeleton");
    printf("%d pose cache checks, %d failures\n",checks,failures);return failures!=0;
}
