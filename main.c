#include "config.h"
#include "fpcam.h"

void mod_init(HINSTANCE self)
{
    g_base = (uintptr_t)GetModuleHandleA(NULL);
    log_open(self);
    log_printf("AOT2 first-person mod: base=%p", (void *)g_base);
    config_init(self);
    fpcam_init();
    if (!hooks_install())
        log_printf("hooks not installed; mod inactive");
}
