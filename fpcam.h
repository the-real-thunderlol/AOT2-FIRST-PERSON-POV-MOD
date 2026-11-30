#pragma once
#include "game.h"

/* One scene camera as seen by a draw-camera-builder hook. */
typedef struct {
    const char *name;    /* builder the camera block comes from, for the log */
    const uint8_t *unit; /* player character (CActionUnit) the camera belongs to, NULL when none */
    int scripted;        /* the game runs a non-player-controlled camera (kill animations, intros) */
    look_lock lock;      /* look axes the game camera ignores (locked onto a target) */
    const uint8_t *game_camera; /* battle: the game's active camera object, NULL elsewhere */
} fp_view;

void fpcam_init(void);

/* Post-process the render camera block of a view for one frame. */
void fpcam_frame(const fp_view *v, cam_block *b);
