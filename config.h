#pragma once
#include "mod.h"

/* Settings from fp_mod.ini next to the DLL. Distances are in game units (centimetres). */
typedef struct {
    int toggle_key;          /* virtual-key code that toggles first person */
    int start_mode;          /* view mode at launch, see fp_mode */
    float eye_forward;       /* camera distance from the head centre along the look direction */
    float eye_up;            /* head joint to head centre, along the head's own up axis */
    float fov_degrees;       /* vertical FOV in first person, 0 keeps the game's FOV */
    float near_clip;         /* near plane in first person */
    float position_smoothing; /* seconds; filters animation bob relative to the body */
    float rotation_smoothing; /* seconds; filters the head/body tilt in the True and Semi True modes */
    float lock_look_scale;   /* free look while locked on, relative to the normal camera speed */
    float blend_time;        /* seconds for the third/first person transition */
    int head_joint;          /* -1 = detect from skeleton */
} fp_config;

extern fp_config g_cfg;

void config_init(HINSTANCE self);
void config_poll(void);              /* reloads the INI when it changes on disk */

/* Edge-triggered key press, only while the game window has focus. */
int input_pressed(int vk);
