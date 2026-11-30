/* Mouse movement, read independently of the game.
 *
 * The lock-on camera ignores look input and the game's own input state is not usable then, so the mod
 * keeps a DirectInput mouse device of its own (non-exclusive, so the game's device is unaffected) and
 * reads relative movement from it once per frame.
 */
#define DIRECTINPUT_VERSION 0x0800
#define COBJMACROS
#include <initguid.h>

#include <dinput.h>

#include "mouse.h"

typedef struct {
    LONG x, y;
} mouse_axes;

static IDirectInputDevice8A *g_device;
static int g_failed;

static BOOL CALLBACK pick_own_window(HWND window, LPARAM out)
{
    DWORD pid;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window))
        return TRUE;
    *(HWND *)out = window;
    return FALSE;
}

/* Opened on first use rather than at load: the game window has to exist. */
static void open_device(void)
{
    static DIOBJECTDATAFORMAT objects[] = {
        {&GUID_XAxis, offsetof(mouse_axes, x), DIDFT_AXIS | DIDFT_ANYINSTANCE, 0},
        {&GUID_YAxis, offsetof(mouse_axes, y), DIDFT_AXIS | DIDFT_ANYINSTANCE, 0},
    };
    static const DIDATAFORMAT format = {sizeof(DIDATAFORMAT), sizeof(DIOBJECTDATAFORMAT), DIDF_RELAXIS,
                                        sizeof(mouse_axes), 2, objects};
    HWND window = NULL;
    EnumWindows(pick_own_window, (LPARAM)&window);
    if (!window)
        return; /* no window yet: try again next frame */
    IDirectInput8A *dinput = NULL;
    IDirectInputDevice8A *device = NULL;
    HRESULT hr = dinput8_create_real(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8A, &dinput);
    if (SUCCEEDED(hr))
        hr = IDirectInput8_CreateDevice(dinput, &GUID_SysMouse, &device, NULL);
    if (SUCCEEDED(hr))
        hr = IDirectInputDevice8_SetDataFormat(device, &format);
    if (SUCCEEDED(hr))
        hr = IDirectInputDevice8_SetCooperativeLevel(device, window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    if (SUCCEEDED(hr)) {
        g_device = device;
        log_printf("mouse: own DirectInput device opened");
    } else {
        g_failed = 1;
        log_printf("mouse: DirectInput device failed (0x%08lx); no free look while locked on", hr);
        if (device)
            IDirectInputDevice8_Release(device);
    }
    if (dinput)
        IDirectInput8_Release(dinput);
}

void mouse_take(float *dx, float *dy)
{
    mouse_axes moved = {0, 0};
    if (!g_device && !g_failed)
        open_device();
    if (g_device && FAILED(IDirectInputDevice8_GetDeviceState(g_device, sizeof moved, &moved))) {
        IDirectInputDevice8_Acquire(g_device); /* not acquired yet, or input was lost */
        moved = (mouse_axes){0, 0};
    }
    *dx = (float)moved.x;
    *dy = (float)moved.y;
}
