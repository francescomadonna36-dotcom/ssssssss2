#include <stdio.h>
#include "rr_pose_snapshot.h"
#include "rr_pose_continuity.h"
static int checks, failures, reads, mode;
static MESH_TRS remote[3];
#define CHECK(condition,label) do { int ok=!!(condition);++checks;failures+=!ok;printf("[%s] %s\n",ok?"PASS":"FAIL",label); } while(0)
static int read_pose(uint64_t address,void* output,size_t bytes) {
    (void)address;++reads;
    if(mode==3)return 0;
    if(mode==1 && reads==1)remote[1].p[0]+=1;
    if(mode==2)remote[1].p[0]+=1;
    if(mode==4)remote[0].p[0]+=1;
    if(mode==5)remote[1].p[3]+=1;
    memcpy(output,remote,bytes);return 1;
}
static void reset(MESH_TRS* sample) {
    memset(remote,0,sizeof(remote));reads=mode=0;
    for(int i=0;i<3;++i){remote[i].q[3]=1;remote[i].s[0]=remote[i].s[1]=remote[i].s[2]=1;}
    memcpy(sample,remote,sizeof(remote));
}
int main(void) {
    MESH_TRS sample[3];uint8_t used[3]={0,1,1};
    reset(sample);CHECK(rr_pose_read_stable(0,sample,3,used,read_pose)&&reads==1,"stable animation snapshot publishes immediately");
    reset(sample);mode=1;
    CHECK(rr_pose_read_stable(0,sample,3,used,read_pose)&&reads==2&&sample[1].p[0]==1,
          "one animation boundary retries and publishes the complete newer sample");
    reset(sample);mode=2;CHECK(!rr_pose_read_stable(0,sample,3,used,read_pose)&&reads==2,
          "continually changing joints are rejected after a bounded retry");
    reset(sample);mode=3;CHECK(!rr_pose_read_stable(0,sample,3,used,read_pose),"read failure never publishes a partial pose");
    reset(sample);mode=4;CHECK(rr_pose_read_stable(0,sample,3,used,read_pose)&&reads==1,
          "unrelated hierarchy slots do not invalidate this character's pose");
    reset(sample);mode=5;CHECK(rr_pose_read_stable(0,sample,3,used,read_pose),"unused TRS padding does not cause artificial updates");
    reset(sample);remote[1].q[3]=0;CHECK(!rr_pose_read_stable(0,sample,3,used,read_pose),"invalid joint quaternion is rejected");
    reset(sample);remote[1].p[0]=NAN;CHECK(!rr_pose_read_stable(0,sample,3,used,read_pose),"nonfinite joint translation is rejected");
    int parents[3]={-1,10,11},seeds[2]={12,-1};
    CHECK(rr_pose_used_joints(parents,10,3,seeds,2,used)&&used[0]&&used[1]&&used[2],"joint verification includes every ancestor and accepts missing optional joints");
    parents[0]=12;CHECK(!rr_pose_used_joints(parents,10,3,seeds,2,used),"cyclic hierarchy cannot enter the stable pose reader");
    parents[0]=-1;seeds[0]=13;CHECK(!rr_pose_used_joints(parents,10,3,seeds,1,used),"joint outside the sampled span is rejected");

    float old[RR_CHAM_BONES][3]={0},next[RR_CHAM_BONES][3]={0};
    RR_POSE_CONFIRM state={0};RR_V3 root={0};
    next[RR_RIG_L_ARM_3_JNT][0]=.8f;next[RR_RIG_R_ARM_3_JNT][0]=-.8f;
    CHECK(rr_pose_reset_hold(&state,old,root,next,root,0,0,100,8),"simultaneous abrupt limb reset briefly retains a complete pose");
    CHECK(!rr_pose_reset_hold(&state,old,root,old,root,0,0,108,16)&&!state.pending,"single-update reset disappears when the accepted pose returns");
    CHECK(rr_pose_reset_hold(&state,old,root,next,root,0,0,200,8),"persistent new posture starts confirmation");
    CHECK(!rr_pose_reset_hold(&state,old,root,next,root,0,0,216,24),"persistent posture is accepted after 16 ms without indefinite freezing");
    memset(next,0,sizeof(next));
    for(int i=0;i<RR_CHAM_BONES;++i)next[i][0]=10;
    CHECK(!rr_pose_reset_hold(&state,old,root,next,(RR_V3){10,0,0},0,0,300,8),"whole-player translation remains immediate");
    memset(next,0,sizeof(next));next[RR_RIG_L_ARM_3_JNT][0]=.1f;next[RR_RIG_R_ARM_3_JNT][0]=-.1f;
    CHECK(!rr_pose_reset_hold(&state,old,root,next,root,0,0,310,8),"ordinary animation motion remains immediate");
    next[RR_RIG_L_ARM_3_JNT][0]=.3f;next[RR_RIG_R_ARM_3_JNT][0]=-.3f;
    CHECK(rr_pose_reset_hold(&state,old,root,next,root,0,0,315,8),"a 30 cm simultaneous arm reset is confirmed before display");
    next[RR_RIG_L_ARM_3_JNT][0]=.8f;next[RR_RIG_R_ARM_3_JNT][0]=-.8f;
    CHECK(!rr_pose_reset_hold(&state,old,root,next,root,0,30,320,8),"character turns are not mistaken for animation resets");
    CHECK(!rr_pose_reset_hold(&state,old,root,next,root,0,0,330,100),"expired pose cannot suppress a new posture");
    state=(RR_POSE_CONFIRM){0};
    CHECK(rr_pose_reset_hold(&state,old,root,next,root,0,0,0xfffffff8u,8)&&
          !rr_pose_reset_hold(&state,old,root,next,root,0,0,8,24),"confirmation expiry survives the millisecond clock wrapping");
    printf("%d pose snapshot checks, %d failures\n",checks,failures);return failures!=0;
}
