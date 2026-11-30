#include <stdarg.h>
#include <stdio.h>

#include "mod.h"

uintptr_t g_base;
static HMODULE g_self;
static FILE *g_log;
static CRITICAL_SECTION g_log_cs;

#define MAX_CRASH_LOGS 6
#define CPP_EXCEPTION 0xE06D7363u
#define CRASH_STACK_SCAN 512 /* qwords above the faulting stack pointer searched for return addresses */
#define CRASH_STACK_LOGS 8

/* Names an address as "dinput8.dll+0x1234" / "AOT2_EU.exe+0x1234" when it lies in the mod or the game. */
static int code_location(uintptr_t addr, char *out, size_t size)
{
    HMODULE m;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &m) ||
        (m != g_self && (uintptr_t)m != g_base))
        return 0;
    snprintf(out, size, "%s+0x%llx", m == g_self ? "dinput8.dll" : "game",
             (unsigned long long)(addr - (uintptr_t)m));
    return 1;
}

/* Logs error-severity exceptions (first chance: access violations, stack overflows, C++ throws, ...)
 * with the faulting code and the mod/game return addresses found on the stack, so a crash report
 * identifies the code path. Never handles the exception. */
static LONG CALLBACK log_exception(EXCEPTION_POINTERS *e)
{
    static volatile LONG count[2]; /* C++ throws are counted apart: a game may throw and catch routinely */
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    if (r->ExceptionCode >> 30 != 3 ||
        InterlockedIncrement(&count[r->ExceptionCode == CPP_EXCEPTION]) > MAX_CRASH_LOGS)
        return EXCEPTION_CONTINUE_SEARCH;
    char pc[64] = "outside mod/game", frames[CRASH_STACK_LOGS * 64] = "", loc[40];
    code_location((uintptr_t)r->ExceptionAddress, pc, sizeof pc);
    const uintptr_t *sp = (const uintptr_t *)e->ContextRecord->Rsp;
    size_t used = 0;
    for (int i = 0, found = 0; i < CRASH_STACK_SCAN && found < CRASH_STACK_LOGS &&
                               mem_readable(sp + i, sizeof *sp);
         i++) {
        if (code_location(sp[i], loc, sizeof loc)) {
            used += snprintf(frames + used, sizeof frames - used, " %s", loc);
            found++;
        }
    }
    log_printf("exception 0x%08lx at %s (info %p %p) thread=%lu; stack:%s", r->ExceptionCode, pc,
               (void *)r->ExceptionInformation[0], (void *)r->ExceptionInformation[1], GetCurrentThreadId(),
               frames);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* mem_copy: a byte copy whose only faulting instruction is known, so the handler below can turn an
 * access violation on an unreadable source into a 0 return instead of a crash. */
__asm__(".text\n"
        ".globl mem_copy\n"
        "mem_copy:\n"
        "    pushq %rsi\n"
        "    pushq %rdi\n"
        "    movq %rcx, %rdi\n"
        "    movq %rdx, %rsi\n"
        "    movq %r8, %rcx\n"
        "mem_copy_access:\n"
        "    rep movsb\n"
        "    movl $1, %eax\n"
        "    popq %rdi\n"
        "    popq %rsi\n"
        "    ret\n"
        "mem_copy_failed:\n"
        "    xorl %eax, %eax\n"
        "    popq %rdi\n"
        "    popq %rsi\n"
        "    ret\n");
extern const char mem_copy_access[], mem_copy_failed[];

static LONG CALLBACK recover_mem_copy(EXCEPTION_POINTERS *e)
{
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        e->ContextRecord->Rip != (uintptr_t)mem_copy_access)
        return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Rip = (uintptr_t)mem_copy_failed;
    return EXCEPTION_CONTINUE_EXECUTION;
}

void log_open(HINSTANCE self)
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(self, path, MAX_PATH);
    while (n && path[n - 1] != '\\')
        n--;
    lstrcpyA(path + n, "fp_mod.log");
    InitializeCriticalSection(&g_log_cs);
    g_self = self;
    g_log = fopen(path, "a"); /* appended, so the log of a crashed session survives the next launch */
    SYSTEMTIME t;
    GetLocalTime(&t);
    log_printf("==== session %04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    AddVectoredExceptionHandler(0, log_exception);
    AddVectoredExceptionHandler(1, recover_mem_copy);
}

void log_printf(const char *fmt, ...)
{
    if (!g_log)
        return;
    EnterCriticalSection(&g_log_cs);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_log_cs);
}

int mem_readable(const void *p, size_t n)
{
    uintptr_t a = (uintptr_t)p;
    if (a < 0x10000 || a > 0x7FFFFFFFFFFF || a + n < a)
        return 0;
    while (n) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((void *)a, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                             PAGE_EXECUTE_READWRITE)))
            return 0;
        uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        size_t chunk = end - a;
        if (chunk >= n)
            return 1;
        n -= chunk;
        a = end;
    }
    return 1;
}

int patch_ptr(void *slot, void *value, void **old)
{
    DWORD prot;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &prot))
        return 0;
    if (old)
        *old = *(void **)slot;
    *(void **)slot = value;
    VirtualProtect(slot, sizeof(void *), prot, &prot);
    return 1;
}
