/* Brief whole-pose confirmation for multi-limb resets, in root-relative space. */
#ifndef RR_POSE_CONTINUITY_H
#define RR_POSE_CONTINUITY_H
#include "rr_game.h"
#include <math.h>
typedef struct { unsigned since; int pending; } RR_POSE_CONFIRM;

static int rr_pose_reset_hold(RR_POSE_CONFIRM* state, const float previous[][3],
                              RR_V3 previous_root, const float current[][3],
                              RR_V3 current_root, float previous_yaw, float current_yaw,
                              unsigned now, unsigned age) {
    float yaw = fabsf(current_yaw - previous_yaw);
    yaw = fmodf(yaw, 360.0f);
    if (yaw > 180.0f) yaw = 360.0f - yaw;
    if (age >= 100 || !isfinite(yaw) || yaw > 8.0f) { state->pending = 0; return 0; }
    const int joints[] = {RR_RIG_M_HEAD_1_JNT, RR_RIG_L_ARM_3_JNT, RR_RIG_R_ARM_3_JNT,
                          RR_RIG_L_LEG_3_JNT, RR_RIG_R_LEG_3_JNT};
    int changed = 0;
    for (size_t i = 0; i < sizeof(joints)/sizeof(joints[0]); ++i) {
        int b = joints[i];
        float x = (current[b][0]-current_root.x) - (previous[b][0]-previous_root.x);
        float y = (current[b][1]-current_root.y) - (previous[b][1]-previous_root.y);
        float z = (current[b][2]-current_root.z) - (previous[b][2]-previous_root.z);
        float distance2 = x*x + y*y + z*z;
        if (isfinite(distance2) && distance2 > .0625f) ++changed;
    }
    if (changed < 2) { state->pending = 0; return 0; }
    if (!state->pending) { state->pending = 1; state->since = now; }
    if (now - state->since < 16) return 1;
    state->pending = 0;
    return 0;
}
#endif
