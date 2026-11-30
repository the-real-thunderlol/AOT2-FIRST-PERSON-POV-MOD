#pragma once
/* Interface to AOT2_EU.exe (Steam build, md5 32eff94918016b96d77eafaa14306c06).
 * All addresses are RVAs; see docs/REVERSE_ENGINEERING.md for how each was derived. */
#include "mod.h"
#include "vecmath.h"

/* ---- functions ---- */
#define RVA_CAMERA_BUILD_VIEW 0x4d6280       /* void(ktgl::CCamera*): lookat + view from eye/target/up/roll */
#define RVA_CAMERA_BUILD_PROJECTION 0x4d6310 /* void(ktgl::CCamera*): projection from fov/aspect/near/far */
#define RVA_SKELETON_BIND_MATRIX 0x4cc8f0        /* void(model_inst*, int joint, mat4 *out) */

/* ---- vtables ---- */
#define RVA_VT_CACTIONCAMERA 0x1adcab8
#define RVA_VT_CBOSSCAMERA 0x1adccc8 /* active while locked onto a target */
#define RVA_VT_CACTIONMODEL 0x1ada240
#define RVA_VT_CAPPBASEMODEL 0x1aeff78
#define RVA_VT_CDAILYWALKCAMERA 0x1adeb18
#define RVA_VT_CEXPEDITIONWALKCAMERA 0x1aeeaf0

/* ---- globals ---- */
#define RVA_BATTLE_CAMERA_MANAGER 0x1ef5790 /* CActionCameraManager* */

/* Render camera block: the 0x1A0 bytes at CBaseCamera+0x10 that draw-camera builders copy out. */
typedef struct {
    float eye[4];        /* 0x000 */
    float target[4];     /* 0x010 */
    float up[4];         /* 0x020 */
    float lookat[16];    /* 0x030 */
    float view[16];      /* 0x070 */
    float proj[16];      /* 0x0B0 */
    float viewproj[16];  /* 0x0F0 */
    float znear, zfar;   /* 0x130 */
    float fovy, aspect;  /* 0x138 */
    float roll;          /* 0x140 */
    float ortho_param;   /* 0x144 */
    uint32_t proj_flags; /* 0x148: bit 0 = size-based (non-perspective) projection */
    uint8_t pad0[4];     /* 0x14C */
    uint8_t view_dirty, proj_dirty; /* 0x150 */
    uint8_t pad1[0x0E];  /* 0x152 */
    float lookat_t[16];  /* 0x160: transposed lookat with an empty fourth column */
} cam_block;
_Static_assert(sizeof(cam_block) == 0x1A0, "cam_block layout");

/* Live skeleton of a unit's character model. */
typedef struct {
    const uint8_t *inst;    /* ktgl model instance (CModelObject+8), argument of the engine helpers */
    const mat4 *model;      /* model world matrix (scene node), written together with the joint matrices */
    const mat4 *world;      /* world matrix per local joint */
    const uint8_t *joints;  /* bind table, 0x30 bytes per joint, parent index (int32) at +0x0C */
    int count;
} skeleton;

static inline int skel_parent(const skeleton *s, int j) { return *(const int32_t *)(s->joints + j * 0x30 + 0x0C); }

/* Live skeleton of a unit (CActionUnit); 0 when the unit has no character model. Cheap enough for
 * every frame: the pointers are followed with fault-tolerant reads, the tables are not checked. */
int game_unit_skeleton(const uint8_t *unit, skeleton *out);

/* Full readability check of the joint table and matrices; required before game_bind_matrix. */
int game_skeleton_readable(const skeleton *s);

/* Fault-tolerant copy of a joint or model matrix; 0 when it is not readable. */
int game_read_matrix(const mat4 *src, mat4 *out);

/* Bind-pose (model space) matrix of a joint, computed by the engine. */
void game_bind_matrix(const skeleton *s, int joint, mat4 *out);

/* 1 when the block is a live perspective camera whose matrices can be rebuilt from its
 * eye/target/fov/near/far (cameras that are not in use carry stale or empty values). */
int game_camera_usable(const cam_block *b);

/* Rebuild view/projection matrices of a camera block after editing eye/target/up/fov/near.
 * Returns 0 and leaves the block unchanged when the result is not finite. */
int game_camera_rebuild(cam_block *b);

/* RVA of an object's vtable (its class), 0 when unreadable. */
uint32_t game_class_rva(const void *object);

/* Battle: the active CActionCameraBase-derived camera. */
const uint8_t *game_battle_camera(void);
int game_is_free_battle_camera(const uint8_t *cam);
/* The player still owns the view: the free camera, or the lock-on camera that aims at the target. */
int game_is_player_battle_camera(const uint8_t *cam);

/* Battle: the player character behind a camera. This is the unit of the camera's controller, which
 * stays the same through lock-on and scripted cameras; the free camera's own target is the fallback.
 * NULL when neither is a character with a skeleton. */
const uint8_t *game_battle_camera_player(const uint8_t *cam);

/* Battle: the axes on which the camera ignores the player's look input because it is locked onto a
 * target: both on the lock-on camera, or those flagged on the free camera. */
typedef struct {
    int yaw, pitch;
} look_lock;
look_lock game_battle_camera_lock(const uint8_t *cam);

/* Battle: replaces the camera block of the game's own camera object. This is the one place the mod
 * writes game state: the game takes the movement direction ("forward") from this camera. */
void game_battle_camera_steer(const uint8_t *cam, const cam_block *b);

/* Battle: orbit angles (yaw, pitch) of the free camera, which it turns with the look input and aims
 * from. 0 when `cam` is not the free camera. Setting them turns the camera itself. */
int game_free_camera_angles(const uint8_t *cam, float angles[2]);
void game_free_camera_set_angles(const uint8_t *cam, const float angles[2]);

/* Lobby / expedition: unit followed by the builder's walk camera (NULL when none). */
const uint8_t *game_walk_camera_unit(uint8_t *builder);
