#pragma once
#include <stdint.h>
#include <windows.h>

/* The system dinput8.dll's DirectInput8Create (this DLL is its proxy). */
HRESULT dinput8_create_real(HINSTANCE inst, DWORD version, REFIID riid, void *out);

/* Boot entry, called from DllMain. */
void mod_init(HINSTANCE self);
int hooks_install(void);

/* Logging to fp_mod.log next to the DLL */
void log_open(HINSTANCE self);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Memory helpers */
extern uintptr_t g_base; /* AOT2 image base */
#define RVA(x) (g_base + (uintptr_t)(x))
int mem_readable(const void *p, size_t n); /* VirtualQuery based: slow, not for per-frame use */
int mem_copy(void *dst, const void *src, size_t n); /* 0 instead of a crash when src is not readable */
int patch_ptr(void *slot, void *value, void **old);
