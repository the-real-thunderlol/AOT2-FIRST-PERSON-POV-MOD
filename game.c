#include <string.h>

#include "game.h"

typedef void (*camera_build_fn)(void *camera);
typedef void (*bind_matrix_fn)(const void *inst, int joint, mat4 *out);
typedef const uint8_t *(*walk_unit_fn)(void *walk_camera);

#define UNIT_MODEL 0x1C8      /* CActionUnit -> CActionModel / CAppBaseModel */
#define MODEL_NODE 0x08       /* CAppBaseModel -> scene model node */
#define NODE_WORLD_MATRIX 0x1F0  /* scene model node -> current model world matrix (0xBCD870) */
#define NODE_MODEL_OBJECT 0x11C0 /* scene model node -> ktgl::CModelObject */
#define MODEL_OBJECT_INST 0x08   /* ktgl::CModelObject -> model instance */
#define INST_PART 0x00        /* u32 part index */
#define INST_RESOURCE 0x08    /* -> resource; resource+0x40 -> +0x10 = part table */
#define INST_MATRICES 0x10    /* -> world joint matrices (mat4[count]) */
#define INST_PARENT 0x18      /* -> parent instance (attached models) */
#define INST_SIZE 0x20
#define PART_HEADER_COUNT 0x0A /* u16 local joint count in part header */
#define BUILDER_WALK_CAMERA 0x1E0
#define WALK_CAMERA_GET_UNIT 0xC0 /* vtable byte offset */
#define CAMERA_CONTROLLER 0x1C0    /* CActionCameraBase -> controller (input state, camera parameter sets) */
#define CONTROLLER_UNIT 0x1E8      /* controller -> its CActionUnit (0xA9EDB0) */
#define ACTION_CAMERA_LOCK_MODE 0xBF4 /* 1 while locked onto a target */
#define ACTION_CAMERA_FLAGS 0xC08  /* 0x800 / 0x1000: yaw / pitch input ignored while locked */
#define ACTION_CAMERA_ANGLES 0x1EC /* float yaw, pitch; then three smoothing copies 0x20 apart (0xAA4D30) */
#define ACTION_CAMERA_TARGET 0x1D0 /* unit the camera was initialised on (0xAA4D30) */
#define MANAGER_ACTIVE_UNIT 0x48
#define CAMERA_UNIT_CAMERA 0x48

static const void *read_ptr(const void *p)
{
    const void *value;
    return mem_copy(&value, p, sizeof value) ? value : NULL;
}

int game_unit_skeleton(const uint8_t *unit, skeleton *out)
{
    const uint8_t *model = read_ptr(unit + UNIT_MODEL);
    uint32_t model_class = model ? game_class_rva(model) : 0;
    if (model_class != RVA_VT_CACTIONMODEL && model_class != RVA_VT_CAPPBASEMODEL)
        return 0;
    const uint8_t *node = read_ptr(model + MODEL_NODE);
    const uint8_t *obj = node ? read_ptr(node + NODE_MODEL_OBJECT) : NULL;
    const mat4 *model_world = node ? read_ptr(node + NODE_WORLD_MATRIX) : NULL;
    if (!obj || !model_world)
        return 0;
    const uint8_t *inst = obj + MODEL_OBJECT_INST;
    const uint8_t *res = read_ptr(inst + INST_RESOURCE);
    const uint8_t *res40 = res ? read_ptr(res + 0x40) : NULL;
    const uint8_t *parts = res40 ? read_ptr(res40 + 0x10) : NULL;
    uint32_t part_index;
    const uint8_t *part[2]; /* { header, joint table } */
    uint16_t count;
    if (!parts || !mem_copy(&part_index, inst + INST_PART, sizeof part_index))
        return 0;
    const uint8_t *entry = read_ptr(parts + (size_t)part_index * 8);
    if (!entry || !mem_copy(part, entry, sizeof part) ||
        !mem_copy(&count, part[0] + PART_HEADER_COUNT, sizeof count))
        return 0;
    const mat4 *world = read_ptr(inst + INST_MATRICES);
    if (!count || !world || !part[1])
        return 0;
    *out = (skeleton){inst, model_world, world, part[1], count};
    return 1;
}

int game_skeleton_readable(const skeleton *s)
{
    return mem_readable(s->inst, INST_SIZE) && mem_readable(s->joints, (size_t)s->count * 0x30) &&
           mem_readable(s->world, (size_t)s->count * sizeof(mat4));
}

int game_read_matrix(const mat4 *src, mat4 *out) { return mem_copy(out, src, sizeof *out); }

void game_bind_matrix(const skeleton *s, int joint, mat4 *out)
{
    /* The engine continues into the parent instance (+0x18) with this model's root joint index, which
     * can be out of range for the parent's skeleton. The bind pose is only wanted relative to this
     * model, so the call gets a copy of the instance without the parent. */
    uint64_t inst[INST_SIZE / 8];
    memcpy(inst, s->inst, sizeof inst);
    inst[INST_PARENT / 8] = 0;
    ((bind_matrix_fn)RVA(RVA_SKELETON_BIND_MATRIX))(inst, joint, out);
}

static int all_finite(const float *v, int n)
{
    for (int i = 0; i < n; i++)
        if (!isfinite(v[i]))
            return 0;
    return 1;
}

int game_camera_usable(const cam_block *b)
{
    float dx = b->target[0] - b->eye[0], dy = b->target[1] - b->eye[1], dz = b->target[2] - b->eye[2];
    return !(b->proj_flags & 1) && all_finite(b->eye, 3) && all_finite(b->target, 3) &&
           dx * dx + dy * dy + dz * dz > 1e-4f && b->fovy > 0.02f && b->fovy < 3.f && b->aspect > 0.1f &&
           b->aspect < 10.f && b->znear > 0.f && b->zfar > b->znear && isfinite(b->zfar);
}

int game_camera_rebuild(cam_block *b)
{
    /* Same steps as CBaseCamera::UpdateMatrices (0xAB9F60), without its query of the render device:
     * that call blocks for most of a frame when made from the draw-camera builder. The engine's own
     * view and projection builders work on a camera object, block at +0x10. */
    static __attribute__((aligned(16))) struct {
        uint8_t header[0x10];
        cam_block block;
    } cam;
    cam.block = *b;
    cam_block *c = &cam.block;
    ((camera_build_fn)RVA(RVA_CAMERA_BUILD_VIEW))(&cam);
    ((camera_build_fn)RVA(RVA_CAMERA_BUILD_PROJECTION))(&cam);
    c->view_dirty = c->proj_dirty = 0;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            c->lookat_t[i * 4 + j] = j < 3 || i == 3 ? c->lookat[j * 4 + i] : 0.f;
            float sum = 0.f;
            for (int k = 0; k < 4; k++)
                sum += c->view[i * 4 + k] * c->proj[k * 4 + j];
            c->viewproj[i * 4 + j] = sum;
        }
    }
    if (!all_finite(c->lookat, 16) || !all_finite(c->view, 16) || !all_finite(c->proj, 16) ||
        !all_finite(c->viewproj, 16))
        return 0;
    *b = *c;
    return 1;
}

uint32_t game_class_rva(const void *object)
{
    const void *vt = read_ptr(object);
    return vt ? (uint32_t)((uintptr_t)vt - g_base) : 0;
}

const uint8_t *game_battle_camera(void)
{
    const uint8_t *mgr = read_ptr((void *)RVA(RVA_BATTLE_CAMERA_MANAGER));
    const uint8_t *unit = mgr ? read_ptr(mgr + MANAGER_ACTIVE_UNIT) : NULL;
    return unit ? read_ptr(unit + CAMERA_UNIT_CAMERA) : NULL;
}

int game_is_free_battle_camera(const uint8_t *cam) { return game_class_rva(cam) == RVA_VT_CACTIONCAMERA; }

int game_is_player_battle_camera(const uint8_t *cam)
{
    uint32_t class_rva = game_class_rva(cam);
    return class_rva == RVA_VT_CACTIONCAMERA || class_rva == RVA_VT_CBOSSCAMERA;
}

const uint8_t *game_battle_camera_player(const uint8_t *cam)
{
    const uint8_t *controller = read_ptr(cam + CAMERA_CONTROLLER);
    const uint8_t *candidates[] = {
        controller ? read_ptr(controller + CONTROLLER_UNIT) : NULL,
        game_is_free_battle_camera(cam) ? read_ptr(cam + ACTION_CAMERA_TARGET) : NULL,
    };
    skeleton s;
    for (int i = 0; i < 2; i++)
        if (candidates[i] && game_unit_skeleton(candidates[i], &s))
            return candidates[i];
    return NULL;
}

look_lock game_battle_camera_lock(const uint8_t *cam)
{
    look_lock lock = {0};
    int32_t lock_mode;
    uint32_t flags;
    if (game_class_rva(cam) == RVA_VT_CBOSSCAMERA) {
        lock.yaw = lock.pitch = 1;
    } else if (game_is_free_battle_camera(cam) &&
               mem_copy(&lock_mode, cam + ACTION_CAMERA_LOCK_MODE, sizeof lock_mode) &&
               mem_copy(&flags, cam + ACTION_CAMERA_FLAGS, sizeof flags) && lock_mode == 1) {
        lock.yaw = (flags & 0x800) != 0;
        lock.pitch = (flags & 0x1000) != 0;
    }
    return lock;
}

void game_battle_camera_steer(const uint8_t *cam, const cam_block *b)
{
    mem_copy((uint8_t *)(uintptr_t)cam + 0x10, b, sizeof *b);
}

int game_free_camera_angles(const uint8_t *cam, float angles[2])
{
    return game_is_free_battle_camera(cam) && mem_copy(angles, cam + ACTION_CAMERA_ANGLES, 2 * sizeof(float)) &&
           all_finite(angles, 2);
}

void game_free_camera_set_angles(const uint8_t *cam, const float angles[2])
{
    for (int copy = 0; copy < 4; copy++)
        mem_copy((uint8_t *)(uintptr_t)cam + ACTION_CAMERA_ANGLES + copy * 0x20, angles, 2 * sizeof(float));
}

const uint8_t *game_walk_camera_unit(uint8_t *builder)
{
    uint8_t *walk = builder + BUILDER_WALK_CAMERA;
    const void *vt = read_ptr(walk);
    if (vt != (void *)RVA(RVA_VT_CDAILYWALKCAMERA) && vt != (void *)RVA(RVA_VT_CEXPEDITIONWALKCAMERA))
        return NULL;
    walk_unit_fn get = (walk_unit_fn)read_ptr((const uint8_t *)vt + WALK_CAMERA_GET_UNIT);
    return get ? get(walk) : NULL;
}
