/* First-person camera: places the render camera at the followed unit's head.
 *
 * The look direction always comes from the game camera, so the mouse/stick looks around in every mode:
 *   - level:      the game camera's direction with a level horizon
 *   - true:       the same direction tilted with the head (lean, roll, flips, nodding)
 *   - semi true:  the same direction tilted with the body root only
 * Scripted cameras (kill animations, boss intros) look at the player from outside, so the view follows
 * the head there.
 */
#include "config.h"
#include "fpcam.h"
#include "mouse.h"

#define MAX_JOINTS 1024
#define HEAD_REGION 0.88f   /* bind-pose height fraction that only head joints (eyes, hair, skull) reach */
#define MAX_HEAD_REACH 500.f /* cm; a head farther from the model origin means the matrices are not world space */
#define DIAG_FRAMES 3        /* frames logged after a mode change or a new rig */
#define MAX_SKIP_LOGS 8
#define PI 3.14159265f
#define MAX_ELEVATION 1.45f    /* radians; free look stops short of straight up/down */
#define LOOK_RETURN_TIME 0.15f /* s; the free-look offset fades this fast once the lock ends */

typedef enum { MODE_THIRD_PERSON, MODE_LEVEL, MODE_HEAD_ANGLE, MODE_BODY_ANGLE, MODE_COUNT } fp_mode;
static const char *const MODE_NAMES[MODE_COUNT] = {"0 TPS", "1 FPS", "2 True", "3 Semi True"};

/* Radians per mouse count, as the game's free camera turns at its default sensitivity (measured in
 * game, 2026-11-30 logs). Heading decreases to the right; elevation decreases downwards. */
#define YAW_LOOK_RATE -0.00086f
#define PITCH_LOOK_RATE -0.00039f

/* One look axis. While the game camera is locked onto a target it turns by itself and ignores the
 * mouse, so the first-person view keeps its own angle and only the mouse turns it; `offset` is that
 * angle relative to the game camera. Once the lock ends the offset fades and the game camera leads. */
typedef struct {
    float view;   /* angle of the first-person view on the previous frame */
    float offset; /* view minus game camera, radians */
} look_axis;

/* How an orbit angle of the game's free camera relates to the view angle it produces
 * (field = sign * angle + base). Learned while the camera is free, used to hand the camera the
 * first-person direction when a lock ends. */
typedef struct {
    float last_field, last_angle;
    float agreement; /* > 0: field and view angle turn the same way */
    float base;
    int seen;
} angle_map;

typedef struct {
    const uint8_t *unit;
    const uint8_t *joints; /* identifies the skeleton the rig was built for */
    int head_cfg;          /* HeadJoint setting the rig was built with */
    int head;
    vec3 fwd_local, up_local; /* model forward (+Z) and up (+Y) in the head joint's frame */
    int torso;                /* two joints down the chain from the head: gives the direction of the spine */
    int count;                /* joints in the skeleton */
} head_rig;

static struct {
    fp_mode mode;
    float blend;       /* 0 = game camera, 1 = first person */
    float body_weight; /* 0 = level, 1 = one of the angle modes */
    head_rig rig;
    int tracking;           /* state below is valid for rig.unit */
    vec3 offset;            /* smoothed eye position in the model's local frame */
    vec3 body_fwd, body_up; /* smoothed basis of the head or the body, by mode */
    look_axis yaw, pitch;
    angle_map yaw_map, pitch_map;
    int locked;             /* the game camera ignored look input on the last frame */
    int diag;               /* frames left to log */
    int skips;              /* frames left untouched because of invalid data */
    struct {
        int frames;                  /* frames since the last report */
        float seconds, mod, rebuild; /* elapsed time, time inside the mod, and its matrix rebuild part */
    } perf;
    LARGE_INTEGER last, freq;
} g;

/* Head = lowest common ancestor of every joint in the top HEAD_REGION of the bind pose. Those joints
 * (eyes, brows, hair, skull top) all hang off the head, so their common ancestor is the head joint. */
static int find_head_joint(const skeleton *s, mat4 *bind)
{
    static float height[MAX_JOINTS];
    float lo = 1e30f, hi = -1e30f;
    for (int j = 0; j < s->count; j++) {
        game_bind_matrix(s, j, &bind[j]);
        height[j] = bind[j].m[3][1];
        lo = height[j] < lo ? height[j] : lo;
        hi = height[j] > hi ? height[j] : hi;
    }
    float cut = lo + HEAD_REGION * (hi - lo);
    int lca = -1;
    for (int j = 0; j < s->count; j++) {
        if (height[j] < cut)
            continue;
        if (lca < 0) {
            lca = j;
            continue;
        }
        /* climb from j until reaching an ancestor of lca (or lca itself) */
        for (int a = j; a >= 0; a = skel_parent(s, a)) {
            int b = lca;
            while (b >= 0 && b != a)
                b = skel_parent(s, b);
            if (b == a) {
                lca = a;
                break;
            }
        }
    }
    log_printf("head detect: joints=%d bind height %.1f..%.1f cut %.1f -> joint %d", s->count, lo, hi, cut, lca);
    return lca;
}

static int build_rig(const fp_view *v, const skeleton *s)
{
    static mat4 bind[MAX_JOINTS] __attribute__((aligned(16)));
    if (s->count > MAX_JOINTS || !game_skeleton_readable(s))
        return 0;
    int head = g_cfg.head_joint >= 0 && g_cfg.head_joint < s->count ? g_cfg.head_joint : find_head_joint(s, bind);
    if (head < 0)
        return 0;
    if (g_cfg.head_joint >= 0)
        game_bind_matrix(s, head, &bind[head]);
    g.rig = (head_rig){.unit = v->unit,
                       .joints = s->joints,
                       .head_cfg = g_cfg.head_joint,
                       .head = head,
                       .fwd_local = v3_norm(mat_dir_inv(&bind[head], v3(0, 0, 1))),
                       .up_local = v3_norm(mat_dir_inv(&bind[head], v3(0, 1, 0))),
                       .torso = head,
                       .count = s->count};
    for (int level = 0; level < 2 && skel_parent(s, g.rig.torso) >= 0; level++)
        g.rig.torso = skel_parent(s, g.rig.torso);
    g.tracking = 0;
    g.diag = DIAG_FRAMES;
    log_printf("rig (%s): unit=%p head=%d fwd_local=(%.2f %.2f %.2f) up_local=(%.2f %.2f %.2f)", v->name,
               (void *)v->unit, head, g.rig.fwd_local.x, g.rig.fwd_local.y, g.rig.fwd_local.z,
               g.rig.up_local.x, g.rig.up_local.y, g.rig.up_local.z);
    return 1;
}

static LARGE_INTEGER now(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t;
}

static float seconds_between(LARGE_INTEGER a, LARGE_INTEGER b)
{
    return (float)(b.QuadPart - a.QuadPart) / (float)g.freq.QuadPart;
}

static float frame_dt(void)
{
    LARGE_INTEGER t = now();
    float dt = g.last.QuadPart ? seconds_between(g.last, t) : 0.f;
    g.last = t;
    return dt > 0.1f ? 0.1f : dt;
}

/* Frame rate of the mode that was active since the last report, and the mod's own share of it. */
static void log_perf(void)
{
    if (g.perf.frames > 10)
        log_printf("perf: %s %.1f fps over %.1f s, mod %.3f ms/frame (matrix rebuild %.3f)", MODE_NAMES[g.mode],
                   (float)g.perf.frames / g.perf.seconds, g.perf.seconds,
                   1000.f * g.perf.mod / (float)g.perf.frames, 1000.f * g.perf.rebuild / (float)g.perf.frames);
    g.perf.frames = 0;
    g.perf.seconds = g.perf.mod = g.perf.rebuild = 0.f;
}

static void poll_input(void)
{
    config_poll();
    if (input_pressed(g_cfg.toggle_key)) {
        log_perf();
        g.mode = (g.mode + 1) % MODE_COUNT;
        g.diag = g.mode != MODE_THIRD_PERSON ? DIAG_FRAMES : 0;
        log_printf("mode: %s", MODE_NAMES[g.mode]);
    }
    if (input_pressed(VK_F9)) {
        log_perf();
        g.diag = 1;
    }
}

static float smoothstep(float t) { return t * t * (3.f - 2.f * t); }
static float approach(float value, float goal, float step)
{
    return goal > value ? fminf(value + step, goal) : fmaxf(value - step, goal);
}
static float wrap_angle(float a) { return a - 2.f * PI * floorf((a + PI) / (2.f * PI)); }

/* Returns the view angle for this frame given the game camera's angle. */
static float look_axis_update(look_axis *a, float mouse, int locked, float game_angle, float dt, float rate)
{
    if (locked && g.tracking)
        a->offset = wrap_angle(a->view + rate * mouse * g_cfg.lock_look_scale - game_angle);
    else /* fade from where the view was, wherever the game camera is now */
        a->offset = fabsf(a->offset) > 1e-3f ? wrap_angle(a->view - game_angle) * expf(-dt / LOOK_RETURN_TIME) : 0.f;
    a->view = game_angle + a->offset;
    return a->view;
}

static float angle_map_sign(const angle_map *m) { return m->agreement < 0.f ? -1.f : 1.f; }

static void angle_map_learn(angle_map *m, float field, float angle)
{
    if (m->seen)
        m->agreement = m->agreement * 0.99f + wrap_angle(field - m->last_field) * wrap_angle(angle - m->last_angle);
    m->last_field = field;
    m->last_angle = angle;
    m->seen = 1;
    m->base = wrap_angle(field - angle_map_sign(m) * angle);
}

/* Field value that makes the camera look along `angle`; the current value while nothing is learned. */
static float angle_map_field(const angle_map *m, float angle, float current)
{
    return fabsf(m->agreement) > 1e-7f ? wrap_angle(angle_map_sign(m) * angle + m->base) : current;
}

/* Applies `weight` of the shortest rotation that takes world up to `up`. */
static vec3 tilt_with(vec3 v, vec3 up, float weight)
{
    vec3 axis = v3_cross(v3(0, 1, 0), up);
    float sine = v3_len(axis);
    axis = sine > 1e-4f ? v3_scale(axis, 1.f / sine) : v3(1, 0, 0); /* any axis works when `up` is vertical */
    float angle = atan2f(sine, up.y) * weight, c = cosf(angle), s = sinf(angle);
    return v3_add(v3_add(v3_scale(v, c), v3_scale(v3_cross(axis, v), s)),
                  v3_scale(axis, v3_dot(axis, v) * (1.f - c)));
}

/* One-line camera state: logged for the first frames after a mode change, and on F9. */
static void log_snapshot(const fp_view *v, const mat4 *model, vec3 head_pos, vec3 game_eye, vec3 eye, vec3 fwd)
{
    vec3 m = mat_pos(model), hl = mat_dir_inv(model, v3_sub(head_pos, m));
    log_printf("snapshot (%s): unit=%p scripted=%d head=%d model=(%.1f %.1f %.1f) head_local=(%.1f %.1f %.1f) "
               "game_eye=(%.1f %.1f %.1f) eye=(%.1f %.1f %.1f) fwd=(%.2f %.2f %.2f) body_up=(%.2f %.2f %.2f)",
               v->name, (void *)v->unit, v->scripted, g.rig.head, m.x, m.y, m.z, hl.x, hl.y, hl.z, game_eye.x,
               game_eye.y, game_eye.z, eye.x, eye.y, eye.z, fwd.x, fwd.y, fwd.z, g.body_up.x, g.body_up.y,
               g.body_up.z);
}

/* Leaves the game camera untouched for this frame. */
static void skip_frame(const fp_view *v, const char *why, vec3 a, vec3 b)
{
    if (g.skips++ < MAX_SKIP_LOGS)
        log_printf("frame skipped (%s, %s): (%.1f %.1f %.1f) (%.1f %.1f %.1f)", v->name, why, a.x, a.y, a.z, b.x,
                   b.y, b.z);
    g.tracking = 0;
}

void fpcam_init(void)
{
    QueryPerformanceFrequency(&g.freq);
    g.mode = g_cfg.start_mode > 0 && g_cfg.start_mode < MODE_COUNT ? (fp_mode)g_cfg.start_mode : MODE_THIRD_PERSON;
    g.blend = g.mode != MODE_THIRD_PERSON;
    g.body_weight = g.mode >= MODE_HEAD_ANGLE;
}

void fpcam_frame(const fp_view *v, cam_block *b)
{
    poll_input();
    float dt = frame_dt(), mouse_x, mouse_y;
    mouse_take(&mouse_x, &mouse_y);
    g.perf.frames++;
    g.perf.seconds += dt;
    float step = g_cfg.blend_time > 0.f ? dt / g_cfg.blend_time : 1.f;
    g.blend = approach(g.blend, g.mode != MODE_THIRD_PERSON, step);
    g.body_weight = approach(g.body_weight, g.mode >= MODE_HEAD_ANGLE, step);
    skeleton s;
    if (g.blend <= 0.f || !v->unit || !game_unit_skeleton(v->unit, &s)) {
        g.tracking = 0;
        return;
    }
    vec3 game_eye = v3(b->eye[0], b->eye[1], b->eye[2]);
    vec3 game_target = v3(b->target[0], b->target[1], b->target[2]);
    if (!game_camera_usable(b)) {
        skip_frame(v, "camera not in use", game_eye, game_target);
        return;
    }
    int stale = g.rig.unit != v->unit || g.rig.joints != s.joints || g.rig.head_cfg != g_cfg.head_joint ||
                g.rig.count != s.count;
    if (stale && !build_rig(v, &s))
        return;

    mat4 head, torso, model;
    if (!game_read_matrix(&s.world[g.rig.head], &head) || !game_read_matrix(&s.world[g.rig.torso], &torso) ||
        !game_read_matrix(s.model, &model)) {
        skip_frame(v, "matrices unreadable", game_eye, game_target);
        return;
    }
    vec3 origin = mat_pos(&model), head_pos = mat_pos(&head);
    if (!v3_finite(head_pos) || !v3_finite(origin) || v3_len(v3_sub(head_pos, origin)) > MAX_HEAD_REACH) {
        skip_frame(v, "head not near model", origin, head_pos);
        return;
    }

    /* The frame that carries the view: the head (which also nods and tilts on its own) or the body
     * root, smoothed. */
    vec3 head_fwd = v3_norm(mat_dir(&head, g.rig.fwd_local));
    vec3 head_up = v3_norm(mat_dir(&head, g.rig.up_local));
    int body_only = g.mode == MODE_BODY_ANGLE && !v->scripted;
    vec3 carrier_fwd = body_only ? mat_dir_unit(&model, v3(0, 0, 1)) : head_fwd;
    vec3 carrier_up = body_only ? mat_dir_unit(&model, v3(0, 1, 0)) : head_up;
    float k = g.tracking ? smooth_factor(dt, g_cfg.rotation_smoothing) : 1.f;
    g.body_fwd = v3_norm(v3_lerp(g.body_fwd, carrier_fwd, k));
    g.body_up = v3_norm(v3_lerp(g.body_up, carrier_up, k));

    /* orientation */
    float dist = v3_len(v3_sub(game_target, game_eye));
    vec3 fwd = v3_scale(v3_sub(game_target, game_eye), 1.f / dist), up = v3(0, 1, 0);
    float game_heading = atan2f(fwd.x, fwd.z), game_elevation = asinf(fmaxf(-1.f, fminf(1.f, fwd.y)));
    float orbit[2];
    if (v->game_camera && !v->lock.yaw && !v->lock.pitch && game_free_camera_angles(v->game_camera, orbit)) {
        if (g.locked && g.tracking) {
            /* The lock just ended and the free camera is back, facing the target. It is turned to
             * where the first-person view already looks, so releasing the lock does not move the view. */
            float keep[2] = {angle_map_field(&g.yaw_map, g.yaw.view, orbit[0]),
                             angle_map_field(&g.pitch_map, g.pitch.view, orbit[1])};
            game_free_camera_set_angles(v->game_camera, keep);
            g.yaw.offset = wrap_angle(g.yaw.view - game_heading);
            g.pitch.offset = g.pitch.view - game_elevation;
            g.yaw_map.seen = g.pitch_map.seen = 0;
        } else {
            angle_map_learn(&g.yaw_map, orbit[0], game_heading);
            angle_map_learn(&g.pitch_map, orbit[1], game_elevation);
        }
    }
    float heading = look_axis_update(&g.yaw, mouse_x, v->lock.yaw, game_heading, dt, YAW_LOOK_RATE);
    float elevation = look_axis_update(&g.pitch, mouse_y, v->lock.pitch, game_elevation, dt, PITCH_LOOK_RATE);
    if ((v->lock.yaw || v->lock.pitch) != g.locked) {
        g.locked = v->lock.yaw || v->lock.pitch;
        log_printf("look lock %s: view offset from the game camera yaw %.2f pitch %.2f; orbit map yaw %+.0f/%.2f "
                   "pitch %+.0f/%.2f",
                   g.locked ? "on" : "off", g.yaw.offset, g.pitch.offset, angle_map_sign(&g.yaw_map), g.yaw_map.base,
                   angle_map_sign(&g.pitch_map), g.pitch_map.base);
    }
    if (fabsf(elevation) > MAX_ELEVATION) { /* keep the free look inside the range instead of winding up */
        elevation = g.pitch.view = copysignf(MAX_ELEVATION, elevation);
        g.pitch.offset = elevation - game_elevation;
    }
    if (g.yaw.offset != 0.f || g.pitch.offset != 0.f)
        fwd = v3(sinf(heading) * cosf(elevation), sinf(elevation), cosf(heading) * cosf(elevation));
    if (v->game_camera && (v->lock.yaw || v->lock.pitch) && g.blend >= 1.f) {
        /* Locked on: the game takes "forward" for movement from its own camera, which keeps facing
         * the target. That camera is turned to the first-person aim (from its own position), so
         * walking forward goes where the view looks. The lock-on camera re-aims itself every frame. */
        cam_block steer = *b;
        vec3 aim_at = v3_add(game_eye, v3_scale(fwd, dist));
        steer.target[0] = aim_at.x, steer.target[1] = aim_at.y, steer.target[2] = aim_at.z;
        if (game_camera_rebuild(&steer))
            game_battle_camera_steer(v->game_camera, &steer);
    }
    if (v->scripted) {
        fwd = g.body_fwd;
        up = g.body_up;
    } else if (g.body_weight > 0.f) {
        fwd = tilt_with(fwd, g.body_up, g.body_weight);
        up = tilt_with(up, g.body_up, g.body_weight);
    }

    /* Position: the eye circles the head centre (EyeUp along the head's own axis, so it follows the
     * head's tilt) at EyeForward along the horizontal look direction. The head is therefore behind the
     * camera for every look direction and body lean, and looking down shows the body. The offset is
     * smoothed in the model's frame (written together with the joints), which filters animation bob
     * without lagging behind body motion or rotation. */
    vec3 flat = v3_norm(v3(fwd.x, 0, fwd.z));
    if (v3_len(flat) < 0.5f)
        flat = v3_norm(v3(head_fwd.x, 0, head_fwd.z));
    /* Looking along the body (flying head first, hanging, lying): pushing the eye that way would put
     * it inside the shoulders. The push is mirrored off the spine instead, so the eye moves out past
     * the top of the head and the body is seen from a distance. */
    vec3 spine = v3_norm(v3_sub(mat_pos(&torso), head_pos));
    vec3 push = v3_sub(flat, v3_scale(spine, 2.f * fmaxf(0.f, v3_dot(flat, spine))));
    vec3 eye_world =
        v3_add(head_pos, v3_add(v3_scale(head_up, g_cfg.eye_up), v3_scale(push, g_cfg.eye_forward)));
    vec3 eye_local = mat_dir_inv(&model, v3_sub(eye_world, origin));
    g.offset = g.tracking ? v3_lerp(g.offset, eye_local, smooth_factor(dt, g_cfg.position_smoothing)) : eye_local;
    g.tracking = 1;
    vec3 eye = v3_add(origin, mat_dir_unit(&model, g.offset));
    vec3 target = v3_add(eye, v3_scale(fwd, dist));

    /* Looking along the up axis: the top of the screen is the heading (down) or behind it (up). */
    if (fabsf(v3_dot(fwd, up)) > 0.995f)
        up = v3_scale(flat, fwd.y < 0.f ? 1.f : -1.f);

    float t = smoothstep(g.blend);
    cam_block out = *b;
    if (g.diag > 0 && game_camera_rebuild(&out)) {
        /* rebuilding the untouched block must reproduce the game's own matrices */
        float error = 0.f, scale = 1e-6f;
        for (int i = 0; i < 16; i++) {
            error = fmaxf(error, fabsf(out.viewproj[i] - b->viewproj[i]));
            scale = fmaxf(scale, fabsf(b->viewproj[i]));
        }
        log_printf("rebuild check (%s): view-projection differs from the game's by %.5f (relative)", v->name,
                   error / scale);
        out = *b;
    }
    eye = v3_lerp(game_eye, eye, t);
    target = v3_lerp(game_target, target, t);
    up = v3_norm(v3_lerp(v3(b->up[0], b->up[1], b->up[2]), up, t));
    out.eye[0] = eye.x, out.eye[1] = eye.y, out.eye[2] = eye.z;
    out.target[0] = target.x, out.target[1] = target.y, out.target[2] = target.z;
    out.up[0] = up.x, out.up[1] = up.y, out.up[2] = up.z, out.up[3] = 0.f;
    out.roll *= 1.f - t;
    if (g_cfg.fov_degrees > 0.f)
        out.fovy += (g_cfg.fov_degrees * 0.017453292f - out.fovy) * t;
    if (g_cfg.near_clip > 0.f)
        out.znear += (g_cfg.near_clip - out.znear) * t;
    LARGE_INTEGER rebuild_start = now();
    if (!v3_finite(eye) || !v3_finite(target) || !v3_finite(up) || !game_camera_rebuild(&out)) {
        skip_frame(v, "non-finite camera", eye, target);
        return;
    }
    *b = out;
    if (g.diag > 0) {
        log_snapshot(v, &model, head_pos, game_eye, eye, fwd);
        g.diag--;
    }
    LARGE_INTEGER end = now();
    g.perf.rebuild += seconds_between(rebuild_start, end);
    g.perf.mod += seconds_between(g.last, end);
}
