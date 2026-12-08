/* rr_draw.c - Render ROB RUN snapshots with the gpu.cpp drawing interface.
 *
 * The frame includes player labels, boxes, radar, world markers, vehicle hulls
 * and a skinned reference body. Measured full-rig poses are projected directly
 * in world space. When a rig is unavailable, estimated body points keep
 * basic markers visible. rr_game.c supplies snapshots; this module draws them.
 *
 * Projection contract: game_w2s_many() leaves NAN for a point behind the near
 * plane and writes real coordinates for anything in front, on or off screen.
 * The player box is therefore built from NAN free endpoints only, so a point
 * that crossed the camera plane can never mirror to the opposite side of the
 * screen and leave a fragment glued there. Every value handed to the drawing
 * layer is finite and clamped, which is what keeps the labels on screen.
 *
 * Friend identity: the config stores id and object address, but both change on
 * a respawn or a model rebuild. The name is what actually identifies a player,
 * so names are kept in a session list and mirrored to friends.txt. Party
 * membership is always a friend.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

#include "gpu.h"
#include "menu_bridge.h"
#include "rr_game.h"
#include "rr_draw.h"
#include "rr_los.h"
#include "rr_cham_model.h"
#include "rr_vehicle_cham_model.h"
#include "rr_icon_decode.h"

#pragma comment(lib, "winmm.lib")

/* Explicit friends. Address and id are saved with the config; names are also
 * written to friends.txt so a respawn or a restart does not lose them. */
#define HEXA_FRIEND_NAMES 64
static char g_friend_name[HEXA_FRIEND_NAMES][RR_NAME_MAX];
static int g_friend_loaded;

static void hexa_friend_path(wchar_t* path, size_t n) {
    if (br_data_path(path, n, L"friends.txt")) return;
    if (n) path[0] = 0;
}

static void hexa_friend_load(void) {
    if (g_friend_loaded) return;
    g_friend_loaded = 1;
    wchar_t path[MAX_PATH];
    hexa_friend_path(path, MAX_PATH);
    if (!path[0]) return;
    FILE* f = _wfopen(path, L"r");
    if (!f) return;
    char line[RR_NAME_MAX + 2];
    int slot = 0;
    while (slot < HEXA_FRIEND_NAMES && fgets(line, sizeof line, f)) {
        char* nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0]) continue;
        strncpy(g_friend_name[slot], line, RR_NAME_MAX - 1);
        g_friend_name[slot][RR_NAME_MAX - 1] = 0;
        ++slot;
    }
    fclose(f);
}

static void hexa_friend_save(void) {
    wchar_t path[MAX_PATH];
    hexa_friend_path(path, MAX_PATH);
    if (!path[0]) return;
    FILE* f = _wfopen(path, L"w");
    if (!f) return;
    for (int i = 0; i < HEXA_FRIEND_NAMES; ++i)
        if (g_friend_name[i][0]) fprintf(f, "%s\n", g_friend_name[i]);
    fclose(f);
}

static int hexa_friend_named(const char* name) {
    if (!name || !name[0]) return 0;
    for (int i = 0; i < HEXA_FRIEND_NAMES; ++i)
        if (g_friend_name[i][0] && !_stricmp(g_friend_name[i], name)) return 1;
    return 0;
}

/* Friend edits from the menu and F2 share the persistent name store. */
static SRWLOCK g_friend_lock = SRWLOCK_INIT;

int hexa_friend_set(const RR_PLAYER* p, int excluded) {
    if (!p || p->id < 0 || !p->addr) return 0;
    AcquireSRWLockExclusive(&g_friend_lock);
    hexa_friend_load();
    int slot = -1, free_slot = -1;
    for (int i = 0; i < HEXA_FRIEND_NAMES; ++i) {
        if (p->name[0] && !_stricmp(g_friend_name[i], p->name)) slot = i;
        if (!g_friend_name[i][0] && free_slot < 0) free_slot = i;
    }
    if (excluded && p->name[0] && slot < 0 && free_slot < 0) {
        ReleaseSRWLockExclusive(&g_friend_lock);
        return 0;
    }
    if (!br_friend_set(br_get(), p->id, p->addr, excluded)) {
        ReleaseSRWLockExclusive(&g_friend_lock);
        return 0;
    }
    if (excluded && p->name[0]) {
        if (slot < 0) slot = free_slot;
        snprintf(g_friend_name[slot], RR_NAME_MAX, "%s", p->name);
    } else if (slot >= 0) g_friend_name[slot][0] = 0;
    hexa_friend_save();
    ReleaseSRWLockExclusive(&g_friend_lock);
    return 1;
}

void hexa_friends_clear(void) {
    AcquireSRWLockExclusive(&g_friend_lock);
    hexa_friend_load();
    memset(g_friend_name, 0, sizeof(g_friend_name));
    br_friends_clear(br_get());
    hexa_friend_save();
    ReleaseSRWLockExclusive(&g_friend_lock);
}

int hexa_friend_is(const RR_PLAYER* p) {
    if (!p) return 0;
    AcquireSRWLockExclusive(&g_friend_lock);
    hexa_friend_load();
    int result = (p->relationships & RR_REL_PARTY) ||
        br_friend_excluded(br_get(), p->id, p->addr) || hexa_friend_named(p->name);
    ReleaseSRWLockExclusive(&g_friend_lock);
    return result;
}

static RGBA hexa_slot_color(int i) {
    BR_Config* b = br_get();
    if (i < 0 || i >= BR_COLOR_COUNT) return RRGB(255, 255, 255);
    const unsigned char* c = b->color[i].rgb;
    return RARGB(255, c[0], c[1], c[2]);
}

/* Role colours are shared by ESP, chams and radar. */
static RGBA hexa_role_color(const char* role) {
    if (strstr(role, "cop") || strstr(role, "police")) return hexa_slot_color(BR_COLOR_COP);
    if (strstr(role, "robber") || strstr(role, "criminal")) return hexa_slot_color(BR_COLOR_CRIMINAL);
    if (strstr(role, "hubber") || strstr(role, "civilian") || strstr(role, "citizen"))
        return hexa_slot_color(BR_COLOR_CITIZEN);
    return 0;
}

static RGBA hexa_player_color(const RR_PLAYER* p) {
    if (p->dead) return hexa_slot_color(5);
    if (p->relationships & RR_REL_CLAN) return hexa_slot_color(BR_COLOR_CLAN);
    if (p->relationships & RR_REL_POLICE) return hexa_slot_color(BR_COLOR_POLICE_COWORKER);
    RGBA color = hexa_role_color(p->role);
    return color ? color : hexa_slot_color(0);
}

static int hexa_esp_player_allowed(const RR_PLAYER* p, const BR_Config* b) {
    return rr_visual_relationship_allowed(
        p->relationships, hexa_friend_is(p),
        b->esp_ignore_friends, b->show_clan, b->show_police);
}

static void hexa_draw_corner_box(float x, float y, float w, float h, RGBA col, float stroke) {
    float cx = w * 0.28f;
    float cy = h * 0.28f;
    if (cx < 3) cx = 3;
    if (cy < 3) cy = 3;
    float l = x, t = y, r = x + w, b = y + h;
    gpu_pen(col, stroke);
    r_line(l, t, l + cx, t);
    r_line(l, t, l, t + cy);
    r_line(r, t, r - cx, t);
    r_line(r, t, r, t + cy);
    r_line(l, b, l + cx, b);
    r_line(l, b, l, b - cy);
    r_line(r, b, r - cx, b);
    r_line(r, b, r, b - cy);
}

typedef struct {
    uint64_t object, rig;
    int32_t id;
    uint32_t sampled_at;
    uint32_t last_used;
    int crouch, dead, inveh, full_rig;
    RR_V3 root;
    RR_V3 diag_delta, diag_bone;
    int diag_have_delta, diag_have_bone;
    RR_V3 diag_shape[3], diag_shape_older[3];
    int diag_shape_count;
    RR_V3 anchors[RR_MAX_BONES + 2]; /* feet, head, then skeleton points */
    float skin[RR_CHAM_BONES][12];
} CHAM_VISUAL_POSE;
static int g_cham_diag_enabled;
static unsigned g_visual_scene_epoch;
static RR_CHAM_DIAG g_cham_diag;
void cham_diag_enable(void) { memset(&g_cham_diag,0,sizeof(g_cham_diag)); g_cham_diag_enabled=1; }
RR_CHAM_DIAG cham_diag_results(void) { return g_cham_diag; }

static const CHAM_VISUAL_POSE* hexa_highlight_visual_pose(const RR_PLAYER* p) {
    static CHAM_VISUAL_POSE poses[RR_MAX_PLAYERS];
    static uint32_t serial;
    static unsigned cached_scene_epoch;
    if (cached_scene_epoch != g_visual_scene_epoch) {
        memset(poses, 0, sizeof(poses)); serial = 0;
        cached_scene_epoch = g_visual_scene_epoch;
    }
    ++serial;
    CHAM_VISUAL_POSE* previous = &poses[0];
    for (int i = 0; i < RR_MAX_PLAYERS; ++i) {
        CHAM_VISUAL_POSE* candidate = &poses[i];
        if (candidate->object == p->addr && candidate->id == p->id && candidate->rig == p->cham_rig) {
            previous = candidate;
            break;
        }
        if (serial - candidate->last_used > serial - previous->last_used) previous = candidate;
    }
    previous->last_used = serial;
    int same = previous->object == p->addr && previous->id == p->id && previous->rig == p->cham_rig &&
               previous->crouch == p->crouch && previous->dead == p->dead && previous->inveh == p->inveh &&
               previous->full_rig == p->full_rig;
    uint32_t elapsed = p->cham_sample_at - previous->sampled_at;
    const float* first_bone = p->cham_skin[0];
    /* A skin matrix includes the inverse bind transform. Its translation
       moves as the torso rotates, even when the character root is stationary. */
    RR_V3 root = p->mesh_bones ? p->pos :
        (RR_V3){first_bone[3], first_bone[7], first_bone[11]};
    float dx = root.x - previous->root.x;
    float dy = root.y - previous->root.y;
    float dz = root.z - previous->root.z;
    if (same && elapsed == 0 && dx*dx + dy*dy + dz*dz < 0.000001f) {
        if (g_cham_diag_enabled) ++g_cham_diag.repeated;
        return previous;
    }
    if (g_cham_diag_enabled) {
        ++g_cham_diag.fresh;
        int identity = previous->object == p->addr && previous->id == p->id && previous->rig == p->cham_rig;
        if (!identity) ++g_cham_diag.initial;
        else {
            if (!same) ++g_cham_diag.state;
            if (elapsed >= 100) ++g_cham_diag.gap;
            if (dx*dx+dy*dy+dz*dz > 0.64f) ++g_cham_diag.jump;
            if (elapsed > g_cham_diag.max_gap_ms) g_cham_diag.max_gap_ms=elapsed;
            float jump=sqrtf(dx*dx+dy*dy+dz*dz);
            if (jump > g_cham_diag.max_jump_m) g_cham_diag.max_jump_m=jump;
            RR_V3 bone={p->cham_skin[RR_RIG_M_HEAD_1_JNT][3]-root.x,p->cham_skin[RR_RIG_M_HEAD_1_JNT][7]-root.y,p->cham_skin[RR_RIG_M_HEAD_1_JNT][11]-root.z};
            if (same && elapsed>0 && elapsed<100) {
                if (jump>.01f) {
                    ++g_cham_diag.moving_samples;
                    float prev_len=sqrtf(previous->diag_delta.x*previous->diag_delta.x + previous->diag_delta.y*previous->diag_delta.y + previous->diag_delta.z*previous->diag_delta.z);
                    float dot=dx*previous->diag_delta.x+dy*previous->diag_delta.y+dz*previous->diag_delta.z;
                    if (previous->diag_have_delta && prev_len>.01f && dot<-.5f*jump*prev_len) ++g_cham_diag.reversals;
                }
                if (previous->diag_have_bone) {
                    float bx=bone.x-previous->diag_bone.x, by=bone.y-previous->diag_bone.y, bz=bone.z-previous->diag_bone.z;
                    float delta=sqrtf(bx*bx+by*by+bz*bz);
                    if (delta>.15f) ++g_cham_diag.bone_jumps;
                    if (delta>g_cham_diag.max_bone_delta_m) g_cham_diag.max_bone_delta_m=delta;
                }
                const int indices[3]={RR_RIG_M_HEAD_1_JNT,RR_RIG_L_ARM_2_JNT,RR_RIG_R_ARM_2_JNT};
                for (int q=0;q<3;++q) {
                    const float* mat=p->cham_skin[indices[q]];
                    RR_V3 now_shape={mat[3]-root.x,mat[7]-root.y,mat[11]-root.z};
                    RR_V3 last=previous->diag_shape[q], older=previous->diag_shape_older[q];
                    float dx1=now_shape.x-last.x,dy1=now_shape.y-last.y,dz1=now_shape.z-last.z;
                    float dx2=now_shape.x-older.x,dy2=now_shape.y-older.y,dz2=now_shape.z-older.z;
                    if (previous->diag_shape_count>=2 && dx1*dx1+dy1*dy1+dz1*dz1>.0225f && dx2*dx2+dy2*dy2+dz2*dz2<.0064f) {
                        if (q==0) ++g_cham_diag.head_spikes;
                        else if (q==1) ++g_cham_diag.left_spikes;
                        else ++g_cham_diag.right_spikes;
                    }
                    previous->diag_shape_older[q]=last;
                    previous->diag_shape[q]=now_shape;
                }
                if (previous->diag_shape_count<2) ++previous->diag_shape_count;
            } else {
                previous->diag_shape_count=0;
            }
            previous->diag_delta=(RR_V3){dx,dy,dz}; previous->diag_have_delta=same && elapsed>0 && elapsed<100;
            previous->diag_bone=bone; previous->diag_have_bone=1;
        }
        if (!identity) { previous->diag_have_delta=0; previous->diag_have_bone=0; previous->diag_shape_count=0; }
    }
    memcpy(previous->skin, p->cham_skin, sizeof(previous->skin));
    /* Mesh, joints and labels use the same measured world pose. */
    for (int i = 0; i < RR_MAX_BONES + 2; ++i) {
        if (p->full_rig && i>=2) {
            int bone=i-2;
            if(!isfinite(p->bone[bone][0]) || !isfinite(p->bone[bone][1]) || !isfinite(p->bone[bone][2])) {
                previous->anchors[i]=(RR_V3){NAN,NAN,NAN};continue;
            }
            const float* m=previous->skin[bone];
            const float* a=rr_cham_bones[bone].anchor;
            previous->anchors[i]=(RR_V3){
                m[0]*a[0]+m[1]*a[1]+m[2]*a[2]+m[3],
                m[4]*a[0]+m[5]*a[1]+m[6]*a[2]+m[7],
                m[8]*a[0]+m[9]*a[1]+m[10]*a[2]+m[11]};
            continue;
        }
        RR_V3 live;
        if (i == 0) live = p->pos;
        else if (i == 1) live = p->head;
        else memcpy(&live, p->bone[i - 2], sizeof(live));
        RR_V3* anchor = &previous->anchors[i];
        *anchor = live;
    }
    previous->object = p->addr;
    previous->id = p->id;
    previous->rig = p->cham_rig;
    previous->sampled_at = p->cham_sample_at;
    previous->crouch = p->crouch;
    previous->dead = p->dead;
    previous->inveh = p->inveh;
    previous->full_rig = p->full_rig;
    previous->root = root;
    return previous;
}
void cham_diag_sample(const RR_PLAYER* player) {
    if (player && player->valid && !player->local && !player->is_vehicle && !player->is_loot &&
        player->cham_valid && player->cham_rig && player->cham_sample_at) (void)hexa_highlight_visual_pose(player);
}

/* Render the offline shared game mesh, skinned to this character's live rig.
 * Clothing and body variations may differ from this shared reference mesh. */
static int hexa_draw_mesh_highlight(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh, RGBA color) {
    if (!p->cham_valid) return 0;
    const float (*skin)[12] = p->cham_skin;
    if (p->cham_rig && p->cham_sample_at) skin = hexa_highlight_visual_pose(p)->skin;
    float points[RR_CHAM_VERTICES*2];
    RR_V3 positions[RR_CHAM_VERTICES];
    for (int i=0;i<RR_CHAM_VERTICES;++i) {
        const RR_CHAM_VERTEX* v=&rr_cham_vertices[i]; RR_V3 world={0,0,0}; float total=0;
        for (int k=0;k<4;++k) {
            float w=v->weight[k]; int bone=v->bone[k];
            if (w<=0.0001f || bone>=RR_CHAM_BONES) continue;
            const float* m=skin[bone];
            world.x+=w*(m[0]*v->p[0]+m[1]*v->p[1]+m[2]*v->p[2]+m[3]);
            world.y+=w*(m[4]*v->p[0]+m[5]*v->p[1]+m[6]*v->p[2]+m[7]);
            world.z+=w*(m[8]*v->p[0]+m[9]*v->p[1]+m[10]*v->p[2]+m[11]);
            total+=w;
        }
        positions[i].x=positions[i].y=positions[i].z=NAN;
        if (total<0.9f || total>1.1f || !isfinite(world.x) || !isfinite(world.y) || !isfinite(world.z)) continue;
        float dx=world.x-p->pos.x,dy=world.y-p->pos.y,dz=world.z-p->pos.z;
        if (dx*dx+dy*dy+dz*dz>36.0f) continue;
        positions[i]=world;
    }
    game_w2s_many(cam,positions,RR_CHAM_VERTICES,vw,vh,points);
    return r_fill_triangles(points,RR_CHAM_VERTICES,rr_cham_triangles,RR_CHAM_TRIANGLES,
                            (color&0x00FFFFFFu)|0x66000000u)>0;
}

/* Draw the main silhouette only. The full rig includes facial, finger and
 * attachment joints that make an ESP skeleton hard to read. */
static void hexa_draw_player_skeleton(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh) {
    static const unsigned char edges[][2] = {
        {RR_RIG_M_SPINE_1_JNT, RR_RIG_M_SPINE_2_JNT},
        {RR_RIG_M_SPINE_2_JNT, RR_RIG_M_SPINE_3_JNT},
        {RR_RIG_M_SPINE_3_JNT, RR_RIG_M_NECK_JNT},
        {RR_RIG_M_NECK_JNT, RR_RIG_M_HEAD_1_JNT},
        {RR_RIG_M_SPINE_3_JNT, RR_RIG_L_ARM_0_JNT},
        {RR_RIG_L_ARM_0_JNT, RR_RIG_L_ARM_1_JNT},
        {RR_RIG_L_ARM_1_JNT, RR_RIG_L_ARM_2_JNT},
        {RR_RIG_L_ARM_2_JNT, RR_RIG_L_ARM_3_JNT},
        {RR_RIG_M_SPINE_3_JNT, RR_RIG_R_ARM_0_JNT},
        {RR_RIG_R_ARM_0_JNT, RR_RIG_R_ARM_1_JNT},
        {RR_RIG_R_ARM_1_JNT, RR_RIG_R_ARM_2_JNT},
        {RR_RIG_R_ARM_2_JNT, RR_RIG_R_ARM_3_JNT},
        {RR_RIG_L_ARM_0_JNT, RR_RIG_R_ARM_0_JNT},
        {RR_RIG_M_SPINE_1_JNT, RR_RIG_L_LEG_1_JNT},
        {RR_RIG_L_LEG_1_JNT, RR_RIG_L_LEG_2_JNT},
        {RR_RIG_L_LEG_2_JNT, RR_RIG_L_LEG_3_JNT},
        {RR_RIG_L_LEG_3_JNT, RR_RIG_L_FOOT_1_JNT},
        {RR_RIG_M_SPINE_1_JNT, RR_RIG_R_LEG_1_JNT},
        {RR_RIG_R_LEG_1_JNT, RR_RIG_R_LEG_2_JNT},
        {RR_RIG_R_LEG_2_JNT, RR_RIG_R_LEG_3_JNT},
        {RR_RIG_R_LEG_3_JNT, RR_RIG_R_FOOT_1_JNT},
        {RR_RIG_L_LEG_1_JNT, RR_RIG_R_LEG_1_JNT},
    };
    RR_V3 world[RR_CHAM_BONES]; float xy[RR_CHAM_BONES*2];
    memcpy(world,p->bone,sizeof(world));
    game_w2s_many(cam,world,RR_CHAM_BONES,vw,vh,xy);
    for (size_t i=0; i<sizeof(edges)/sizeof(edges[0]); ++i) {
        int a=edges[i][0], b=edges[i][1];
        float px=xy[a*2], py=xy[a*2+1], x=xy[b*2], y=xy[b*2+1];
        if (isfinite(x) && isfinite(y) && isfinite(px) && isfinite(py)) r_line(px,py,x,y);
    }
}

/* Build short labels without variadic formatting in the draw loop. */
static void hexa_format_number(char* out, size_t n, unsigned v, const char* suffix) {
    char tmp[16];
    int k = 0;
    size_t o = 0;
    if (!n) return;
    do { tmp[k++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && k < 15);
    while (k > 0 && o + 1 < n) out[o++] = tmp[--k];
    while (suffix && *suffix && o + 1 < n) out[o++] = *suffix++;
    out[o] = 0;
}
static void hexa_format_label_pair(char* out, size_t n, const char* a, const char* b) {
    size_t o = 0;
    if (!n) return;
    if (a) while (*a && o + 1 < n) out[o++] = *a++;
    if (b) while (*b && o + 1 < n) out[o++] = *b++;
    out[o] = 0;
}

/* Weapon catalogue. The runtime field is "DP9_M1" while the catalogue id is
 * "dp_9_m_1", so both sides are reduced to lowercase letters and digits. The
 * PNG is packed into the exe under the same reduced key, so nothing has to sit
 * next to the built binary. */
enum { WPN_UNKNOWN, WPN_PISTOL, WPN_SMG, WPN_RIFLE, WPN_SHOTGUN,
       WPN_SNIPER, WPN_LMG, WPN_LAUNCHER, WPN_MELEE, WPN_EXPLOSIVE };

typedef struct { const char* key; const char* label; int kind; } WEAPON_INFO;
static const WEAPON_INFO g_weapons[] = {
    { "apscalar",     "AP Scalar",  WPN_RIFLE },
    { "cb45",         "CB45",       WPN_PISTOL },
    { "dp9",          "DP-9",       WPN_PISTOL },
    { "drm14",        "DRM-14",     WPN_RIFLE },
    { "harris500",    "Harris 500", WPN_PISTOL },
    { "jp7",          "JP-7",       WPN_SMG },
    { "kl545",        "KL-545",     WPN_RIFLE },
    { "lbr44",        "LBR-44",     WPN_PISTOL },
    { "lmg",          "LM 249",     WPN_LMG },
    { "mc10",         "MC-10",      WPN_SMG },
    { "ordr12",       "ORDR-12",    WPN_SHOTGUN },
    { "pdw90",        "PDW90",      WPN_SMG },
    { "rc556",        "RC 5.56",    WPN_RIFLE },
    { "srreaper",     "SR Reaper",  WPN_SNIPER },
    { "starh",        "STAR-H",     WPN_RIFLE },
    { "tag12k",       "TAG-12K",    WPN_SHOTGUN },
    { "vulture50",    "Vulture 50", WPN_SNIPER },
    { "flashgrenade", "Flash",      WPN_EXPLOSIVE },
    { "fraggrenade",  "Frag",       WPN_EXPLOSIVE },
    { "gasgrenade",   "Gas",        WPN_EXPLOSIVE },
    { "smokegrenade", "Smoke",      WPN_EXPLOSIVE },
};

/* The runtime field is "DP9_M1" while the catalogue id is "dp_9_m_1", so both
 * sides are reduced to lowercase letters and digits before comparing. */
static void hexa_norm_id(const char* in, char* out, size_t n) {
    size_t k = 0;
    for (const char* s = in; *s && k + 1 < n; s++) {
        if (*s == '_' || *s == ' ' || *s == '-') continue;
        out[k++] = (char)tolower((unsigned char)*s);
    }
    out[k] = 0;
}

static const WEAPON_INFO* hexa_weapon_info(const char* weapon) {
    char key[32];
    hexa_norm_id(weapon, key, sizeof key);
    for (size_t i = 0; i < sizeof(g_weapons) / sizeof(g_weapons[0]); ++i) {
        size_t l = strlen(g_weapons[i].key);
        if (!strncmp(key, g_weapons[i].key, l)) return &g_weapons[i];
    }
    return NULL;
}

/* The weapon picture has a fixed size on screen and is hidden past this
 * distance, so it never turns into noise. */
#define WPN_ICON_H 36.0f
#define WPN_ICON_MAX_M 65.0f
#define ITEM_ICON_H 26.0f
#define ITEM_ICON_MAX_M 140.0f

/* r_rect draws an outline; a thick short line is a solid bar, which is what a
 * pixel icon needs. */
static void hexa_bar(float x, float y, float w, float h, RGBA color) {
    if (w <= 0.0f || h <= 0.0f) return;
    gpu_pen(color, h);
    r_line(x, y + h * 0.5f, x + w, y + h * 0.5f);
}

/* Draw the packed PNG scaled to `h` pixels tall, sampling the source with the
 * nearest pixel so the colours stay exact. A run is a sequence of identical
 * source pixels and collapses into one bar. Returns 1 when something was
 * drawn, so the caller can fall back to the weapon name. */
static int hexa_draw_weapon_png(const char* key, float cx, float cy, float h) {
    const unsigned char* px = NULL;
    if (!rr_icon_get(key, &px) || !px) return 0;
    int dh = (int)(h + 0.5f);
    if (dh < 6) dh = 6;
    if (dh > ICON_H) dh = ICON_H;
    int dw = dh * ICON_W / ICON_H;
    if (dw < 1) dw = 1;
    int x0 = (int)(cx + 0.5f) - dw / 2;
    int y0 = (int)(cy + 0.5f) - dh / 2;
    for (int y = 0; y < dh; y++) {
        const unsigned char* row = px + (y * ICON_H / dh) * ICON_W * 4;
        int x = 0;
        while (x < dw) {
            const unsigned char* s = row + (x * ICON_W / dw) * 4;
            if (s[3] < 8) { x++; continue; }
            unsigned argb = ((unsigned)s[3] << 24) | ((unsigned)s[0] << 16) |
                            ((unsigned)s[1] << 8) | (unsigned)s[2];
            int start = x++;
            while (x < dw) {
                const unsigned char* q = row + (x * ICON_W / dw) * 4;
                unsigned v = ((unsigned)q[3] << 24) | ((unsigned)q[0] << 16) |
                             ((unsigned)q[1] << 8) | (unsigned)q[2];
                if (v != argb) break;
                x++;
            }
            hexa_bar((float)(x0 + start), (float)(y0 + y),
                     (float)(x - start), 1.0f, (RGBA)argb);
        }
    }
    return 1;
}

/* Loot names carry a numeric suffix ("armor_plate_2", "painkiller_1") while the
 * packed key is the shared stem, so the key is shortened until it matches. */
static int hexa_draw_item_png(const char* name, float cx, float cy) {
    char key[64];
    hexa_norm_id(name, key, sizeof key);
    size_t len = strlen(key);
    while (len >= 6) {
        if (hexa_draw_weapon_png(key, cx, cy, ITEM_ICON_H)) return 1;
        key[--len] = 0;
    }
    return 0;
}

/* F2 marks the player closest to the crosshair. No radius gate: a press must
 * always do something, otherwise a missed aim looks like a broken switch. The
 * name, id and object address are all stored, and the name list is mirrored to
 * disk so it survives a respawn and a restart. */
#define HEXA_FRIEND_KEY VK_F2
static void hexa_friend_hotkey(BR_Config* b, const RR_PLAYER* arr, int n,
                               const RR_CAMERA* cam, int vw, int vh) {
    static int was_down;
    if (!(GetAsyncKeyState(HEXA_FRIEND_KEY) & 0x8000)) { was_down = 0; return; }
    if (was_down) return;
    was_down = 1;
    const RR_PLAYER* best = NULL;
    float best_d2 = (float)vw * 0.75f * (float)vw * 0.75f;
    for (int i = 0; i < n; ++i) {
        const RR_PLAYER* p = &arr[i];
        if (!p->valid || p->local || p->is_vehicle || p->is_loot || !p->addr || p->id < 0) continue;
        float x, y;
        if (!game_w2s(cam, &p->head, vw, vh, &x, &y) &&
            !game_w2s(cam, &p->pos, vw, vh, &x, &y)) continue;
        float dx = x - (float)vw * 0.5f, dy = y - (float)vh * 0.5f;
        float d2 = dx*dx + dy*dy;
        if (d2 < best_d2) { best_d2 = d2; best = p; }
    }
    if (!best) return;
    int excluded = !hexa_friend_is(best);
    if (hexa_friend_set(best, excluded)) br_config_save();
}

static int hexa_world_marker_visible(const RR_PLAYER* p, const BR_Config* b) {
    return ((p->is_loot == 1 && b->show_loot) || (p->is_loot == 2 && b->show_loot_nodes))
               ? br_loot_rarity_visible(b, p->loot_rarity)
               : (p->is_loot == 3 && b->show_containers) ||
           (p->is_loot == 4 && b->show_doors) ||
           (p->is_loot == 5 && b->show_dropped_loot) ||
           (p->is_loot == 6 && b->show_vehicle_loot);
}

static void hexa_draw_radar(const RR_PLAYER* arr, int n, const RR_CAMERA* cam,
                       int vw, int vh, const BR_Config* b) {
    const RR_PLAYER* local = NULL;
    for (int i = 0; i < n; ++i) {
        if (arr[i].valid && arr[i].local == RR_LOCAL_CONFIRMED) {
            local = &arr[i];
            break;
        }
    }
    /* Match the centre of ROB RUN's top-left minimap at 1920x1080; scale the
     * HUD coordinates with height so the overlay follows the game client. */
    float width = fminf((float)vh * (210.0f / 1080.0f), (float)vw * .25f);
    float height = fminf((float)vh * (180.0f / 1080.0f), (float)vw * .25f);
    if (!local || width < 70.0f || height < 70.0f || b->radar_range <= 0) return;
    float fx = cam->fwd.x, fz = cam->fwd.z;
    float length = hypotf(fx, fz);
    if (!(length > 0.01f) || !isfinite(length)) {
        fx = sinf(local->rot_yaw);
        fz = cosf(local->rot_yaw);
    } else {
        fx /= length;
        fz /= length;
    }
    float cx = (float)vh * (148.0f / 1080.0f);
    float cy = (float)vh * (130.0f / 1080.0f);
    float left = cx - width * .5f, top = cy - height * .5f;
    float plot_x = width * .5f - 6.0f, plot_y = height * .5f - 6.0f;
    float range = (float)b->radar_range;
    /* The transparent centre leaves the game's map and icons visible. */
    r_rect(left, top, width, height, RARGB(180, 230, 224, 245), 1.0f);

    for (int i = 0; i < n; ++i) {
        const RR_PLAYER* p = &arr[i];
        if (!p->valid || p->local) continue;
        if (!p->is_vehicle && !p->is_loot && !hexa_esp_player_allowed(p, b)) continue;
        if (p->is_vehicle && (!b->radar_world || !b->show_vehicle_markers)) continue;
        if (p->is_loot) {
            if (!b->radar_world || !hexa_world_marker_visible(p, b)) continue;
        }
        float dx = p->pos.x - local->pos.x, dz = p->pos.z - local->pos.z;
        float lateral=dx*fz-dz*fx, forward=dx*fx+dz*fz;
        if (!(fabsf(lateral)<=range && fabsf(forward)<=range)) continue;
        float x = cx + lateral*(plot_x/range), y = cy - forward*(plot_y/range);
        if (p->is_vehicle) {
            r_fill_ellipse(x, y, 2.8f, 2.8f, RRGB(255, 214, 110));
            continue;
        }
        if (p->is_loot) {
            RGBA color = p->is_loot == 1 ? RRGB(235, 235, 235) :
                         p->is_loot == 2 ? RRGB(201, 155, 255) :
                         p->is_loot == 3 ? RRGB(255, 190, 92) :
                         p->is_loot == 4 ? RRGB(200, 200, 200) :
                         p->is_loot == 5 ? RRGB(111, 232, 145) : RRGB(105, 178, 255);
            r_fill_ellipse(x, y, 2.3f, 2.3f, color);
            continue;
        }
        RGBA color = hexa_player_color(p);
        if (p->dead) r_ellipse(x, y, 3.0f, 3.0f, color, 1.0f);
        else {
            r_fill_ellipse(x, y, 4.5f, 4.5f, RRGB(16, 11, 25));
            r_fill_ellipse(x, y, 3.1f, 3.1f, color);
        }
    }
}

static const RR_VEHICLE_MESH* hexa_vehicle_mesh(const RR_PLAYER* p) {
    char key[RR_NAME_MAX];
    size_t length = 0;
    for (const unsigned char* c = (const unsigned char*)p->name; *c && length < sizeof(key) - 1; ++c) {
        if (isalnum(*c)) key[length++] = (char)tolower(*c);
    }
    key[length] = '\0';
    for (size_t i = 0; i < sizeof(rr_vehicle_meshes) / sizeof(rr_vehicle_meshes[0]); ++i) {
        const RR_VEHICLE_MESH* mesh = &rr_vehicle_meshes[i];
        if (strstr(key, mesh->name)) return mesh;
    }
    return NULL;
}

static void hexa_draw_vehicle_highlight(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh) {
    const RR_VEHICLE_MESH* mesh = hexa_vehicle_mesh(p);
    if (!mesh) return;
    RR_V3 positions[RR_VEHICLE_MESH_MAX_VERTICES];
    float projected[2 * RR_VEHICLE_MESH_MAX_VERTICES];
    const float* pose = p->vehicle_pose;
    for (int i = 0; i < mesh->vertices; ++i) {
        const short* v = mesh->positions + 3 * i;
        float x = v[0] * 0.001f, y = v[1] * 0.001f, z = v[2] * 0.001f;
        positions[i] = (RR_V3){
            pose[0] * x + pose[1] * y + pose[2] * z + pose[3],
            pose[4] * x + pose[5] * y + pose[6] * z + pose[7],
            pose[8] * x + pose[9] * y + pose[10] * z + pose[11]
        };
    }
    game_w2s_many(cam, positions, mesh->vertices, vw, vh, projected);
    float left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
    for (int i = 0; i < mesh->vertices; ++i) {
        float x = projected[2 * i], y = projected[2 * i + 1];
        if (!isfinite(x) || !isfinite(y)) continue;
        left = fminf(left, x); right = fmaxf(right, x);
        top = fminf(top, y); bottom = fmaxf(bottom, y);
    }
    if (right < 0 || bottom < 0 || left > vw || top > vh || right - left < 2.0f || bottom - top < 2.0f) return;
    /* A single translucent amber identifies the vehicle independently of the
     * role colors used for its occupants. */
    RGBA color = RARGB(80, 255, 181, 65);
    r_fill_triangles(projected, mesh->vertices, mesh->triangles, mesh->faces, color);
}

static void hexa_draw_loot(const RR_PLAYER* p, const RR_CAMERA* cam, int vw, int vh) {
    static const char* const rarity_names[] = { "", "Common", "Uncommon", "Rare", "Epic", "Legendary", "Exotic" };
    static const RGBA rarity_colors[] = {
        RRGB(230, 230, 230), RRGB(230, 230, 230), RRGB(111, 232, 145), RRGB(105, 178, 255),
        RRGB(211, 155, 255), RRGB(255, 190, 92), RRGB(255, 113, 149)
    };
    float x, y;
    if (!game_w2s(cam, &p->pos, vw, vh, &x, &y)) return;
    int rarity = p->loot_rarity >= 1 && p->loot_rarity <= 6 ? p->loot_rarity : 0;
    const char* name = p->name[0] ? p->name : "Loot";
    const char* prefix = p->is_loot == 2 ? "Node: " : "";
    char label[RR_NAME_MAX + 48];
    snprintf(label, sizeof(label), "%s%s%s%s (%.0f m)", prefix, name,
             rarity ? " / " : "", rarity_names[rarity], p->dist);
    RGBA color = rarity_colors[rarity];
    /* The item picture sits above its marker like a weapon icon; the marker
     * keeps the rarity colour so the two never overlap. */
    if (p->dist <= ITEM_ICON_MAX_M)
        hexa_draw_item_png(name, x, y - 6.0f - ITEM_ICON_H * 0.5f);
    if (p->is_loot == 2) r_ellipse(x, y, 4.0f, 4.0f, color, 1.5f);
    else r_fill_ellipse(x, y, 4.0f, 4.0f, color);
    gpu_font(12.0f);
    r_text(x, y + 6.0f, label, color, RT_CENTER | RT_OUTLINE);
}

void hexa_esp_render(const RR_PLAYER* arr, int n, const RR_CAMERA* cam, int vw, int vh) {
    BR_Config* b = br_get();
    g_visual_scene_epoch = cam ? cam->scene_epoch : 0;
    b->telem_cham_n = 0;
    b->telem_targets = 0;
    /* Nothing is composed while the overlay is off, so a stale frame cannot
     * keep the ESP alive on screen. */
    if (!b->enabled) return;
    if (!arr || !cam || n < 0) n = 0;

    float line_w = (float)(b->line_w < 1 ? 1 : (b->line_w > 4 ? 4 : b->line_w));
    if (vw < 16 || vh < 16) return;
    if (n>RR_MAX_PLAYERS) n=RR_MAX_PLAYERS;

    if (n > 0) hexa_friend_hotkey(b, arr, n, cam, vw, vh);

    if ((b->cham_on || b->vehicle_chams) && n>0) {
        /* Always put vehicles behind player chams, regardless of roster order. */
        if (b->vehicle_chams) for (int i=0;i<n;++i) {
            const RR_PLAYER* p=&arr[i];
            if (!p->valid || !p->is_vehicle || !p->vehicle_cham_valid ||
                (b->max_distance>0 && p->dist>(float)b->max_distance/100.0f)) continue;
            hexa_draw_vehicle_highlight(p, cam, vw, vh);
        }
        gpu_mesh_flush();
        for (int i=0;i<n;++i) {
            const RR_PLAYER* p=&arr[i];
            if (!p->valid || (p->local && !b->show_self) || p->is_loot ||
                (b->max_distance>0 && p->dist>(float)b->max_distance/100.0f)) continue;
            if (p->is_vehicle) continue;
            if (!hexa_esp_player_allowed(p, b)) continue;
            if (!b->cham_on || !p->cham_valid || !rr_body_effects_visible(p)) continue;
            if (b->cham_ignore_visible) {
                RR_V3 chest = {
                    p->pos.x + (p->head.x - p->pos.x) * 0.65f,
                    p->pos.y + (p->head.y - p->pos.y) * 0.65f,
                    p->pos.z + (p->head.z - p->pos.z) * 0.65f
                };
                if (rr_los_check(cam->pos, p->head) == RR_LOS_CLEAR ||
                    rr_los_check(cam->pos, chest) == RR_LOS_CLEAR) continue;
            }
            float fx,fy,hx,hy;
            if (!game_w2s(cam,&p->pos,vw,vh,&fx,&fy) && !game_w2s(cam,&p->head,vw,vh,&hx,&hy)) continue;
            if (hexa_draw_mesh_highlight(p,cam,vw,vh,hexa_player_color(p))) {
                ++b->telem_cham_n;
            }
        }
        gpu_mesh_flush();
    }

    if (b->show_self) {
        const RR_PLAYER* self = NULL;
        for (int i = 0; i < n; ++i) if (arr[i].valid && arr[i].local) { self = &arr[i]; break; }
        gpu_font(12.0f);
        r_text(12.0f, 12.0f, !self ? "SELF: unavailable" :
               self->hidden_in_object ? "SELF: hiding object detected" : "SELF: no hiding object detected",
               RRGB(227, 215, 252), RT_LEFT | RT_OUTLINE);
    }
    int drawn = 0;
    for (int i = 0; i < n; i++) {
        /* Apply the player drawing budget while walking the mixed snapshot. */
        if (drawn >= RR_MAX_PLAYERS) continue;
        const RR_PLAYER* p = &arr[i];
        if (!p->valid || (p->local && !b->show_self)) continue;
        if (!p->is_vehicle && !p->is_loot && !hexa_esp_player_allowed(p, b)) continue;
        /* Menu settings are stored in centimetres; positions use metres. */
        if (b->max_distance > 0 && p->dist > (float)b->max_distance / 100.0f) continue;

        if (p->is_loot) {
            int visible = (p->is_loot == 1 && b->show_loot) ||
                          (p->is_loot == 2 && b->show_loot_nodes) ||
                          hexa_world_marker_visible(p, b);
            if (visible && (p->is_loot > 2 || br_loot_rarity_visible(b, p->loot_rarity)))
                hexa_draw_loot(p, cam, vw, vh);
            continue;
        }
        if (p->is_vehicle) {
            if (b->show_vehicle_markers) {
                float x, y;
                if (game_w2s(cam, &p->pos, vw, vh, &x, &y)) {
                    char label[RR_NAME_MAX + 32];
                    const char* name = p->name[0] ? p->name : (p->is_vehicle == 2 ? "Helicopter" : "Car");
                    if (b->show_vehicle_occupants && p->occupants_known)
                        snprintf(label, sizeof label, "%s [%d] (%.0f m)", name, p->occupants, p->dist);
                    else snprintf(label, sizeof label, "%s (%.0f m)", name, p->dist);
                    RGBA color = RRGB(255, 214, 110);
                    r_fill_ellipse(x, y, 4.0f, 4.0f, color);
                    gpu_font(12.0f); r_text(x, y + 6.0f, label, color, RT_CENTER | RT_OUTLINE);
                }
            }
            continue;
        }

        /* Do not draw a guessed standing-height body on a moving occupant. */
        if (p->inveh && (!p->mesh_bones || p->pose_reused)) continue;
        RR_PLAYER visual;
        if (p->cham_valid && p->cham_rig && p->cham_sample_at && (!p->inveh || p->full_rig)) {
            const CHAM_VISUAL_POSE* pose = hexa_highlight_visual_pose(p);
            visual = *p;
            visual.pos = pose->anchors[0];
            visual.head = pose->anchors[1];
            memcpy(visual.bone, &pose->anchors[2], sizeof(visual.bone));
            p = &visual;
        }

        /* Without a usable rig, estimate a seated body at 1.45 m and widen the
         * box to match the vehicle marker. */
        RR_V3 top = p->head;
        /* Use the resolved head joint for seated players when available; the
         * fixed-height fallback can place the marker above the vehicle roof. */
        if (p->inveh && !p->mesh_bones) { top.x = p->pos.x; top.y = p->pos.y + 1.45f; top.z = p->pos.z; }

        /* NAN means behind the near plane, so a mirrored endpoint can never be
         * used to size the box. */
        RR_V3 probe[2];
        probe[0] = p->pos;
        probe[1] = top;
        float xy[4];
        game_w2s_many(cam, probe, 2, vw, vh, xy);
        float fx = xy[0], fy = xy[1], hx = xy[2], hy = xy[3];
        int feet_ok = isfinite(fx) && isfinite(fy);
        int head_ok = isfinite(hx) && isfinite(hy);
        int projected = feet_ok || head_ok;

        /* A distant replicated player may occupy only a pixel or two. Draw a
         * legible marker at an actually projected point, not a guessed
         * location or a full-size body. This cannot reveal absent entities. */
        if (projected && p->dist >= 1000.0f) {
            float mx = head_ok ? hx : fx, my = head_ok ? hy : fy;
            if (mx >= 0.0f && mx <= (float)vw && my >= 0.0f && my <= (float)vh) {
                RGBA far_col = hexa_player_color(p);
                r_fill_ellipse(mx, my, 4.0f, 4.0f, far_col);
                if (b->show_distance) {
                    char meters[32];
                    hexa_format_number(meters, sizeof meters, (unsigned)(p->dist + 0.5f), " m");
                    gpu_font(11.0f);
                    r_text(mx, my + 6.0f, meters, far_col, RT_CENTER | RT_OUTLINE);
                }
                ++drawn;
            }
            continue;
        }

        float bx, by, bw, bh, anchor_x;
        if (!projected) {
            continue;
        } else {
            /* Pixels per metre at this depth, used when only one endpoint
             * projected. A close target then still gets a full-size box. */
            float py = (float)vh * 0.5f / tanf(cam->fov * 3.14159265f / 360.0f);
            if (!isfinite(py) || py <= 0.0f) py = (float)vh;
            float estimate = 1.70f * py / fmaxf(p->dist, 0.6f);
            if (estimate < 4.0f) estimate = 4.0f;
            if (estimate > 1200.0f) estimate = 1200.0f;
            if (feet_ok && head_ok) {
                bh = fabsf(fy - hy);
                if (bh < 4.0f) bh = 4.0f;
                if (bh > 1200.0f) bh = 1200.0f;
                by = fminf(fy, hy);
                anchor_x = (fx + hx) * 0.5f;
            } else if (head_ok) {
                bh = estimate; by = hy; anchor_x = hx;
            } else {
                bh = estimate; by = fy - estimate; anchor_x = fx;
            }
            bw = bh * (p->inveh ? 1.30f : 0.52f);
            bx = anchor_x - bw * 0.5f;
            if (!isfinite(bx) || !isfinite(by) || !isfinite(bw) || !isfinite(bh) ||
                !isfinite(anchor_x)) { continue; }
            if (bx + bw < -4.0f || bx > (float)vw + 4.0f ||
                by + bh < -4.0f || by > (float)vh + 4.0f) { continue; }

        }

        RGBA col = hexa_player_color(p);
        if (p->dead) {
            /* downed: dim, but still visible */
            int a = 255 * 60 / 100;
            col = (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
        }

        if (b->show_box) {
            hexa_draw_corner_box(bx, by, bw, bh, col, line_w);
        }
        /* A recovered standing pose is still a validated pose. Keep its head
         * and skeleton visible across a brief failed mesh read. Seated poses
         * are rejected above because their old root can move with the car. */
        if (b->show_head && p->mesh_bones) {
            /* Clamp the head-dot radius so nearby players do not produce
             * oversized markers. */
            float r = bw * 0.11f;
            if (r < 2.0f) r = 2.0f;
            if (r > 9.0f) r = 9.0f;
            int head_joint = p->bone_group[0];
            float marker_x, marker_y;
            if (head_joint >= 0 && head_joint < p->nbones &&
                game_w2s(cam, (const RR_V3*)p->bone[head_joint], vw, vh, &marker_x, &marker_y))
                r_fill_ellipse(marker_x, marker_y, r, r, col);
        }
        if (b->show_skeleton && rr_body_effects_visible(p) && p->mesh_bones &&
            !p->hidden_in_object &&
            (b->skel_distance <= 0 || p->dist <= (float)b->skel_distance / 100.0f)) {
            gpu_pen(col, line_w);
            if (p->full_rig && p->nbones == RR_CHAM_BONES) {
                hexa_draw_player_skeleton(p,cam,vw,vh);
            } else if (p->nbones == 7) {
                /* Partial rig: measured spine/neck/head only. Do not render
                 * estimated pelvis or top-of-head as actual skeleton joints. */
                for (int k = 2; k + 1 < p->nbones - 1; k++) {
                    float ax, ay, bx2, by2;
                    if (!game_w2s(cam, (const RR_V3*)p->bone[k], vw, vh, &ax, &ay)) continue;
                    if (!game_w2s(cam, (const RR_V3*)p->bone[k + 1], vw, vh, &bx2, &by2)) continue;
                    r_line(ax, ay, bx2, by2);
                }
            }
        }

        /* Text anchors are clamped inside the viewport, so a target at the
         * edge keeps readable labels instead of pushing them off screen. */
        float lx = anchor_x;
        if (lx < 8.0f) lx = 8.0f;
        if (lx > (float)vw - 8.0f) lx = (float)vw - 8.0f;

        /* A shown friend is tagged, so the switch state is visible at a
         * glance instead of being guessed from what is missing. */
        if (hexa_friend_is(p)) {
            float fy2 = (by - 29.0f >= 2.0f) ? by - 29.0f : by + 1.0f;
            gpu_font(11.0f);
            r_text(lx, fy2, "FRIEND", RRGB(120, 220, 255), RT_CENTER | RT_OUTLINE);
        }

        const char* rt = "Citizen";
        if (p->relationships == (RR_REL_CLAN | RR_REL_POLICE)) rt = "Clan / Police";
        else if (p->relationships & RR_REL_CLAN) rt = "Clan member";
        else if (p->relationships & RR_REL_POLICE) rt = "Police coworker";
        else if (strstr(p->role, "cop") || strstr(p->role, "police")) rt = "Police";
        else if (strstr(p->role, "robber") || strstr(p->role, "criminal")) rt = "Criminal";
        else if (strstr(p->role, "hubber")) rt = "Civilian";
        else if (strstr(p->role, "civilian")) rt = "Civilian";
        else if (!strstr(p->role, "citizen")) rt = 0;
        /* The role is the most useful line, so it does not depend on the name
         * toggle and sits above the box, or just inside when the top is cut. */
        if (rt && (p->role[0] || p->relationships) && p->dist < 150.0f) {
            float role_y = (by - 15.0f >= 2.0f) ? by - 15.0f : by + 1.0f;
            gpu_font(11.0f);
            r_text(lx, role_y, rt, col, RT_CENTER | RT_OUTLINE);
        }

        char label[RR_NAME_MAX];
        int name_line = 0;
        if (b->show_name) {
            if (p->local) hexa_format_label_pair(label, sizeof(label), "YOU", 0);
            else if (p->name[0]) hexa_format_label_pair(label, sizeof(label), p->name, 0);
            else if (p->id) { label[0] = 0x23; hexa_format_number(label + 1, sizeof(label) - 1, (unsigned)p->id, 0); }
            else label[0] = 0;
            name_line = label[0] != 0;
        }
        int dist_line = b->show_distance != 0;
        int wpn_line = b->show_weapon_img && p->weapon[0] && p->dist <= WPN_ICON_MAX_M;
        int hp_line = b->show_health && p->health >= 0;
        int crouch_line = b->show_crouch && p->crouch == 1;
        /* Reserve the whole stack first: if it would run off the bottom, start
         * it higher instead of clipping the last lines. */
        float stack = 2.0f + (name_line ? 13.0f : 0.0f) + (dist_line ? 12.0f : 0.0f) +
                      (wpn_line ? WPN_ICON_H + 2.0f : 0.0f) +
                      (hp_line ? 11.0f : 0.0f) + (crouch_line ? 11.0f : 0.0f);
        float label_y = by + bh + 2.0f;
        if (label_y + stack > (float)vh - 2.0f) label_y = (float)vh - 2.0f - stack;
        if (label_y < 2.0f) label_y = 2.0f;

        if (name_line) {
            gpu_font(12.0f);
            r_text(lx, label_y, label, hexa_slot_color(6), RT_CENTER | RT_OUTLINE);
            label_y += 13.0f;
        }
        if (dist_line) {
            char buf[32];
            hexa_format_number(buf, sizeof(buf), (unsigned)(p->dist + 0.5f), " m");
            gpu_font(11.0f);
            r_text(lx, label_y, buf, hexa_slot_color(8), RT_CENTER | RT_OUTLINE);
            label_y += 12.0f;
        }
        if (wpn_line) {
            char wkey[32];
            hexa_norm_id(p->weapon, wkey, sizeof wkey);
            if (hexa_draw_weapon_png(wkey, lx, label_y + WPN_ICON_H * 0.5f, WPN_ICON_H)) {
                label_y += WPN_ICON_H + 2.0f;
            } else {
                /* No packed image for this id: its readable name instead. */
                const WEAPON_INFO* wi = hexa_weapon_info(p->weapon);
                char wname[24];
                size_t k = 0;
                const char* src = wi ? wi->label : p->weapon;
                for (const char* s = src; *s && k < sizeof(wname) - 1; s++)
                    wname[k++] = wi ? *s : (char)toupper((unsigned char)*s);
                wname[k] = 0;
                gpu_font(10.0f);
                r_text(lx, label_y, wname, hexa_slot_color(7), RT_CENTER | RT_OUTLINE);
                label_y += 11.0f;
            }
        }
        if (hp_line) {
            char health[32];
            snprintf(health, sizeof health, "HP: %d", p->health);
            gpu_font(10.0f);
            r_text(lx, label_y, health, hexa_slot_color(6), RT_CENTER | RT_OUTLINE);
            label_y += 11.0f;
        }
        if (crouch_line) {
            gpu_font(10.0f);
            r_text(lx, label_y, "CROUCHING", hexa_slot_color(6), RT_CENTER | RT_OUTLINE);
            label_y += 11.0f;
        }
        if (p->hidden_in_object) {
            gpu_font(12.0f);
            r_text(lx, by - 49.0f >= 2.0f ? by - 49.0f : by + 14.0f,
                   p->hidden_in_object == 2 ? "POSSIBLY HIDING" : "HIDING",
                   col, RT_CENTER | RT_OUTLINE);
        }
        if (p->inveh) {
            char vbuf[32];
            if (p->veh[0]) hexa_format_label_pair(vbuf, sizeof(vbuf), "IN ", p->veh);
            else hexa_format_label_pair(vbuf, sizeof(vbuf), "IN VEHICLE", 0);
            gpu_font(12.0f);
            r_text(lx, by - 49.0f >= 2.0f ? by - 49.0f : by + 14.0f,
                   vbuf, col, RT_CENTER | RT_OUTLINE);
        }
        if (b->show_armor && p->armor == 1) {
            gpu_font(9.0f);
            r_text(bx + bw + 3.0f, by + 2.0f, "ARMOR", hexa_slot_color(9), RT_LEFT | RT_OUTLINE);
        }
        if (p->dead) {
            gpu_font(10.0f);
            r_text(lx, by + bh * 0.5f, "DOWN", hexa_slot_color(5), RT_CENTER | RT_OUTLINE);
        }
        drawn++;
    }

    /* Aim-assist FOV circle: same circle that defines the capture zone. */
    if (b->aa_on && b->aa_show_fov) {
        int r = b->aa_fov_px;
        if (r < 10) r = 10;
        if (r > 1200) r = 1200;
        r_ellipse((float)vw * 0.5f, (float)vh * 0.5f, (float)r, (float)r,
                  RRGB(255, 255, 255), 1.0f);
    }
    if (b->sa_on && b->sa_show_fov) {
        int r = b->sa_fov_px;
        if (r < 10) r = 10;
        if (r > 1200) r = 1200;
        r_ellipse((float)vw * 0.5f, (float)vh * 0.5f, (float)r, (float)r,
                  RRGB(255, 48, 64), 1.5f);
    }
    if (b->radar_on && n > 0) hexa_draw_radar(arr, n, cam, vw, vh, b);

    b->telem_targets = drawn;
}