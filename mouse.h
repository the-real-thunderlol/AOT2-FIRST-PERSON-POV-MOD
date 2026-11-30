#pragma once
#include "mod.h"

/* Mouse movement since the previous call, in DirectInput counts; +x right, +y down. Zero while the
 * mod's mouse device is not available. */
void mouse_take(float *dx, float *dy);
