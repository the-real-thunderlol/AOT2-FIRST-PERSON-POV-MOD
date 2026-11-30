/* dinput8.dll proxy: forwards DirectInput8Create to the system DLL and boots the mod. */
#include <windows.h>

#include "mod.h"

typedef HRESULT(WINAPI *DirectInput8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

static DirectInput8Create_t real_DirectInput8Create;

static void load_real_dinput8(void)
{
    char path[MAX_PATH];
    UINT n = GetSystemDirectoryA(path, MAX_PATH);
    lstrcpyA(path + n, "\\dinput8.dll");
    HMODULE real = LoadLibraryA(path);
    if (real)
        real_DirectInput8Create = (DirectInput8Create_t)(void *)GetProcAddress(real, "DirectInput8Create");
}

HRESULT dinput8_create_real(HINSTANCE inst, DWORD version, REFIID riid, void *out)
{
    if (!real_DirectInput8Create)
        load_real_dinput8();
    return real_DirectInput8Create ? real_DirectInput8Create(inst, version, riid, out, NULL) : E_FAIL;
}

__declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID *out,
                                                        LPUNKNOWN outer)
{
    if (!real_DirectInput8Create)
        load_real_dinput8();
    if (!real_DirectInput8Create)
        return E_FAIL;
    return real_DirectInput8Create(inst, ver, riid, out, outer);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        mod_init(inst);
    } else if (reason == DLL_PROCESS_DETACH && reserved) {
        /* Only reached when the game ends through ExitProcess; a crash or kill leaves no such line. */
        log_printf("process exit (normal shutdown path)");
    }
    return TRUE;
}
