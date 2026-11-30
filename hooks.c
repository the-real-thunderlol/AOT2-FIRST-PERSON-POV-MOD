/* Draw-camera-builder hooks.
 *
 * Every scene owns an IDrawCameraBuilder whose vtable slot 3 copies the active camera block
 * (CBaseCamera+0x10 .. +0x1B0) into the renderer's camera. Patching that slot lets the mod
 * post-process the final render camera without touching game logic or the game camera state.
 * Each scene also has a transition ("wipe") builder. Its camera is not a live one (the battle one
 * sits at the origin, the lobby one follows a placeholder character) and editing it ends the game, so
 * only the main builders are hooked.
 */
#include "fpcam.h"

#define SLOT_GET_CAMERA 3
#define MAX_TRACE_LINES 96

typedef void (*get_camera_fn)(void *builder, cam_block *out);
typedef void (*resolve_fn)(uint8_t *builder, fp_view *v);

/* Changes of camera class and followed unit, so a log shows what the game did around a problem. */
static int g_trace_lines;
#define TRACE(...)                                                                                             do {                                                                                                           if (g_trace_lines < MAX_TRACE_LINES) {                                                                         g_trace_lines++;                                                                                           log_printf(__VA_ARGS__);                                                                               }                                                                                                      } while (0)

/* Battle: scripted cameras (kill animations, boss intros) may have no controller of their own, so
 * the last resolved player is kept while one of them runs. */
static void battle_view(uint8_t *builder, fp_view *v)
{
    static const uint8_t *last_player;
    static uint32_t last_class;
    (void)builder;
    const uint8_t *cam = game_battle_camera();
    if (!cam) {
        last_player = NULL;
        return;
    }
    v->scripted = !game_is_player_battle_camera(cam);
    const uint8_t *player = game_battle_camera_player(cam);
    if (player || !v->scripted)
        last_player = player;
    v->unit = last_player;
    v->lock = game_battle_camera_lock(cam);
    v->game_camera = cam;
    uint32_t class_rva = game_class_rva(cam);
    if (class_rva != last_class) {
        last_class = class_rva;
        TRACE("battle camera: class=game+0x%x player=%p", class_rva, (void *)player);
    }
}

static void walk_view(uint8_t *builder, fp_view *v) { v->unit = game_walk_camera_unit(builder); }

typedef struct {
    const char *name;
    uint32_t vtable_rva;
    uint32_t expected_rva; /* original slot-3 function, verifies the game build */
    resolve_fn resolve;
    get_camera_fn orig;
    fp_view last; /* last traced state */
} builder_hook;

static builder_hook g_hooks[] = {
    {.name = "Battle", .vtable_rva = 0x1adca38, .expected_rva = 0xa9dd70, .resolve = battle_view},
    {.name = "Daily", .vtable_rva = 0x1ade5a8, .expected_rva = 0xae3820, .resolve = walk_view},
    {.name = "Expedition", .vtable_rva = 0x1aeea20, .expected_rva = 0xc54370, .resolve = walk_view},
};
#define NHOOKS (int)(sizeof g_hooks / sizeof g_hooks[0])

static void on_get_camera(int idx, void *builder, cam_block *out)
{
    builder_hook *h = &g_hooks[idx];
    h->orig(builder, out);
    fp_view v = {.name = h->name};
    h->resolve(builder, &v);
    if (v.unit != h->last.unit || v.scripted != h->last.scripted || v.lock.yaw != h->last.lock.yaw ||
        v.lock.pitch != h->last.lock.pitch) {
        h->last = v;
        TRACE("view %s: unit=%p scripted=%d look_locked=%d/%d", v.name, (void *)v.unit, v.scripted, v.lock.yaw,
              v.lock.pitch);
    }
    fpcam_frame(&v, out);
}

#define HOOK_FN(i)                                                                                         \
    static void hook_##i(void *b, cam_block *o) { on_get_camera(i, b, o); }
HOOK_FN(0)
HOOK_FN(1)
HOOK_FN(2)
static const get_camera_fn g_hook_fns[NHOOKS] = {hook_0, hook_1, hook_2};

int hooks_install(void)
{
    for (int i = 0; i < NHOOKS; i++) {
        void **slot = (void **)RVA(g_hooks[i].vtable_rva) + SLOT_GET_CAMERA;
        if (!mem_readable(slot, sizeof *slot) || (uintptr_t)*slot != RVA(g_hooks[i].expected_rva)) {
            log_printf("hook %s: vtable slot mismatch, unsupported game build", g_hooks[i].name);
            return 0;
        }
    }
    for (int i = 0; i < NHOOKS; i++) {
        void **slot = (void **)RVA(g_hooks[i].vtable_rva) + SLOT_GET_CAMERA;
        patch_ptr(slot, (void *)g_hook_fns[i], (void **)&g_hooks[i].orig);
    }
    log_printf("installed %d draw-camera hooks", NHOOKS);
    return 1;
}
