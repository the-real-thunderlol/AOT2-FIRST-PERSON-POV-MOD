#include <stdio.h>
#include <stdlib.h>

#include "config.h"

fp_config g_cfg;
static char g_ini[MAX_PATH];
static FILETIME g_ini_time;
static DWORD g_last_check;

#define SECTION "FirstPerson"

static const char DEFAULT_INI[] =
    "; AOT2 first-person mod settings. Saved changes are picked up while the game runs.\r\n"
    "[" SECTION "]\r\n"
    "; Virtual-key code (0x50 = P). Each press steps the mode: 0 TPS -> 1 FPS -> 2 True -> 3 Semi True -> 0.\r\n"
    "; FPS: level view. True: the view tilts with the head. Semi True: it tilts with the body only.\r\n"
    "; The mouse/stick looks around in every first-person mode\r\n"
    "ToggleKey=0x50\r\n"
    "; View at launch: 0 = TPS, 1 = FPS, 2 = True, 3 = Semi True\r\n"
    "StartMode=0\r\n"
    "; Camera placement in centimetres: EyeUp from the head joint to the head centre along the head's\r\n"
    "; own axis, EyeForward from there along the look direction (raise it if hair or face shows)\r\n"
    "EyeForward=23\r\n"
    "EyeUp=6\r\n"
    "; Vertical field of view in first person (0 = keep the game's 35). Lower costs less performance\r\n"
    "FovDegrees=55\r\n"
    "NearClip=4\r\n"
    "; Smoothing time constants in seconds (0 = off)\r\n"
    "PositionSmoothing=0.035\r\n"
    "RotationSmoothing=0.08\r\n"
    "; Mouse speed while locked onto a target, relative to the normal camera speed (negative inverts)\r\n"
    "LockLookScale=1\r\n"
    "BlendTime=0.25\r\n"
    "; -1 = detect the head joint automatically\r\n"
    "HeadJoint=-1\r\n";

static float read_float(const char *key, float def)
{
    char buf[64], defs[32];
    snprintf(defs, sizeof defs, "%g", def);
    GetPrivateProfileStringA(SECTION, key, defs, buf, sizeof buf, g_ini);
    return strtof(buf, NULL);
}

static int read_int(const char *key, int def)
{
    char buf[64], defs[32];
    snprintf(defs, sizeof defs, "%d", def);
    GetPrivateProfileStringA(SECTION, key, defs, buf, sizeof buf, g_ini);
    return (int)strtol(buf, NULL, 0);
}

static int ini_time(FILETIME *t)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a))
        return 0;
    *t = a.ftLastWriteTime;
    return 1;
}

static void config_load(void)
{
    g_cfg = (fp_config){
        .toggle_key = read_int("ToggleKey", 'P'),
        .start_mode = read_int("StartMode", 0),
        .eye_forward = read_float("EyeForward", 23.f),
        .eye_up = read_float("EyeUp", 6.f),
        .fov_degrees = read_float("FovDegrees", 55.f),
        .near_clip = read_float("NearClip", 4.f),
        .position_smoothing = read_float("PositionSmoothing", 0.035f),
        .rotation_smoothing = read_float("RotationSmoothing", 0.08f),
        .lock_look_scale = read_float("LockLookScale", 1.f),
        .blend_time = read_float("BlendTime", 0.25f),
        .head_joint = read_int("HeadJoint", -1),
    };
    ini_time(&g_ini_time);
    log_printf("config: toggle=%#x start_mode=%d eye=(fwd %.1f up %.1f) fov=%.1f near=%.1f "
               "smooth=(%.3f %.3f) blend=%.2f head=%d",
               g_cfg.toggle_key, g_cfg.start_mode, g_cfg.eye_forward, g_cfg.eye_up, g_cfg.fov_degrees,
               g_cfg.near_clip, g_cfg.position_smoothing, g_cfg.rotation_smoothing,
               g_cfg.blend_time, g_cfg.head_joint);
}

void config_init(HINSTANCE self)
{
    DWORD n = GetModuleFileNameA(self, g_ini, MAX_PATH);
    while (n && g_ini[n - 1] != '\\')
        n--;
    lstrcpyA(g_ini + n, "fp_mod.ini");
    if (GetFileAttributesA(g_ini) == INVALID_FILE_ATTRIBUTES) {
        FILE *f = fopen(g_ini, "wb");
        if (f) {
            fwrite(DEFAULT_INI, 1, sizeof DEFAULT_INI - 1, f);
            fclose(f);
        }
    }
    config_load();
}

void config_poll(void)
{
    DWORD now = GetTickCount();
    if (now - g_last_check < 1000)
        return;
    g_last_check = now;
    FILETIME t;
    if (ini_time(&t) && CompareFileTime(&t, &g_ini_time) != 0)
        config_load();
}

static int game_has_focus(void)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

int input_pressed(int vk)
{
    static uint8_t down[256];
    vk &= 0xFF;
    int now = (GetAsyncKeyState(vk) & 0x8000) != 0;
    int edge = now && !down[vk];
    down[vk] = (uint8_t)now;
    return edge && game_has_focus();
}
