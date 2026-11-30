#pragma once
#include <math.h>

typedef struct {
    float x, y, z;
} vec3;

/* ktgl matrices are row-major, row-vector convention: rows 0..2 are the local X/Y/Z axes in world
 * space and row 3 (+0x30) is the translation. */
typedef struct {
    float m[4][4];
} mat4;

static inline vec3 v3(float x, float y, float z) { return (vec3){x, y, z}; }
static inline vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 v3_scale(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 v3_cross(vec3 a, vec3 b)
{
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
static inline int v3_finite(vec3 a) { return isfinite(a.x) && isfinite(a.y) && isfinite(a.z); }
static inline vec3 v3_norm(vec3 a)
{
    float l = v3_len(a);
    return l > 1e-6f ? v3_scale(a, 1.f / l) : a;
}
static inline vec3 v3_lerp(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }

static inline vec3 mat_row(const mat4 *m, int r) { return v3(m->m[r][0], m->m[r][1], m->m[r][2]); }
static inline vec3 mat_pos(const mat4 *m) { return mat_row(m, 3); }

/* Transform a direction given in the local frame of `m` (row-vector convention). */
static inline vec3 mat_dir(const mat4 *m, vec3 local)
{
    return v3_add(v3_add(v3_scale(mat_row(m, 0), local.x), v3_scale(mat_row(m, 1), local.y)),
                  v3_scale(mat_row(m, 2), local.z));
}

/* Rotation-only versions that ignore any scale in `m`; mat_dir_inv(m, mat_dir_unit(m, v)) == v. */
static inline vec3 mat_dir_unit(const mat4 *m, vec3 local)
{
    return v3_add(v3_add(v3_scale(v3_norm(mat_row(m, 0)), local.x), v3_scale(v3_norm(mat_row(m, 1)), local.y)),
                  v3_scale(v3_norm(mat_row(m, 2)), local.z));
}

/* Express a world direction in the local frame of an orthogonal `m` (inverse rotation). */
static inline vec3 mat_dir_inv(const mat4 *m, vec3 world)
{
    return v3(v3_dot(world, v3_norm(mat_row(m, 0))), v3_dot(world, v3_norm(mat_row(m, 1))),
              v3_dot(world, v3_norm(mat_row(m, 2))));
}

/* Frame-rate independent exponential smoothing factor for time constant tau (seconds). */
static inline float smooth_factor(float dt, float tau) { return tau <= 0.f ? 1.f : 1.f - expf(-dt / tau); }
