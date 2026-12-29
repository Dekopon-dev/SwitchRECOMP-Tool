/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* everything that can end the game on windows leaves a line in the log: crashes, abort(), and someone calling
 * ExitProcess */
#include "gpu_gl.h"
#include <signal.h>

volatile int g_driver_recovered;

/* ============================================================ guard */
static DWORD g_guard_slot = TLS_OUT_OF_INDEXES;

void plat_guard_enter(void* guard) {
  if (g_guard_slot != TLS_OUT_OF_INDEXES)
    TlsSetValue(g_guard_slot, guard);
}

void* plat_guard_get(void) {
  return g_guard_slot == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue(g_guard_slot);
}

/* ============================================================ crashes */
extern char __ImageBase; /* from the linker */

/* a crash inside another dll (memcpy, the video driver) says nothing by itself. the return addresses on the
   stack that are in the runtime show what called it */
static void log_callers(const CONTEXT* c) {
  enum {
    CALLERS_MAX = 8,
    HEADERS_SIZE = 0x1000
  };
  u64 base = (u64)(size_t)&__ImageBase;
  const IMAGE_DOS_HEADER* image = (IMAGE_DOS_HEADER*)base;
  const IMAGE_NT_HEADERS* headers = (IMAGE_NT_HEADERS*)(base + (u64)image->e_lfanew);
  u64 end = base + headers->OptionalHeader.SizeOfImage;
  const u64* top = (const u64*)((NT_TIB*)NtCurrentTeb())->StackBase;
  int count = 0;
  if (c->Rip >= base && c->Rip < end)
    return;
  for (const u64* p = (const u64*)c->Rsp; p < top && count < CALLERS_MAX; p++)
    if (*p > base + HEADERS_SIZE && *p < end)
      WARN("%s +%llx", count++ ? "" : "  called from the runtime at", (unsigned long long)(*p - base));
  if (count)
    WARN(" (exe offsets)\n");
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* record = e->ExceptionRecord;
  void* pc = (void*)e->ContextRecord->Rip;
  plat_jmpbuf* guard = plat_guard_get();
  if (guard) { /* a shader that the driver can't compile. it gets skipped and the game goes on */
    gpu_crash_note();
    plat_guard_enter(NULL);
    g_driver_recovered++;
    WARN("  (exception %08lx at %p inside the video driver, recovered: only that effect is missing)\n",
         (unsigned long)record->ExceptionCode, pc);
    __builtin_longjmp(*guard, 1);
  }
  log_callers(e->ContextRecord);
  gpu_crash_note();
  g_exit_logged = 1;
  crash_report(pc, (void*)record->ExceptionInformation[1], (int)record->ExceptionCode);
  return EXCEPTION_EXECUTE_HANDLER;
}

#define EXCEPTION_HEAP_CORRUPTION 0xC0000374
#define EXCEPTION_STACK_BUFFER_OVERRUN 0xC0000409 /* fail fast too */

/* these don't get to the filter of unhandled exceptions */
static LONG WINAPI on_exception(EXCEPTION_POINTERS* e) {
  static volatile LONG logged;
  DWORD code = e->ExceptionRecord->ExceptionCode;
  if (code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_STACK_BUFFER_OVERRUN &&
      code != EXCEPTION_HEAP_CORRUPTION)
    return EXCEPTION_CONTINUE_SEARCH;
  if (!InterlockedExchange(&logged, 1)) {
    WARN("\n*** Shutdown: exception %08lx at %p (stack/heap) ***\n", (unsigned long)code,
         (void*)e->ContextRecord->Rip);
    g_exit_logged = 1;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

/* ============================================================ the other ways to end */
static void on_abort(int signal) {
  WARN("\n*** Shutdown: abort() (signal %d), probably the video driver or out of memory ***\n", signal);
}

static void on_exit_called(void) {
  g_exit_logged = 1;
  WARN("program shutdown\n");
}

/* a driver or a library can call ExitProcess and skip exit(), but this still runs then. with no line at all
   in the log, it was TerminateProcess or a fail fast (the windows event log has its code). it opens the file
   by itself, because the other threads are gone and one of them could have the log's lock */
static void NTAPI on_process_end(PVOID module, DWORD reason, PVOID reserved) {
  static const char line[] =
      "\n*** Shutdown: ExitProcess was called outside the game's own exit (a driver or library ended "
      "the process) ***\n";
  char path[1300];
  DWORD written;
  (void)module;
  (void)reserved;
  if (reason != DLL_PROCESS_DETACH || g_exit_logged || !log_is_open())
    return;
  log_path(path, sizeof path);
  HANDLE f =
      CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE)
    return;
  WriteFile(f, line, sizeof line - 1, &written, NULL);
  CloseHandle(f);
}
/* the linker puts it in the list of TLS callbacks, and the reference keeps the TLS directory in the exe */
PIMAGE_TLS_CALLBACK __attribute__((section(".CRT$XLB"), used)) g_on_process_end = on_process_end;
extern const IMAGE_TLS_DIRECTORY _tls_used;
const void* const g_tls_directory = &_tls_used;

static void on_invalid_parameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                 unsigned line, uintptr_t reserved) {
  (void)expression;
  (void)function;
  (void)file;
  (void)line;
  (void)reserved;
  WARN("warning: invalid parameter in the C library\n");
}

void plat_install_crash_handler(void) {
  g_guard_slot = TlsAlloc();
  SetUnhandledExceptionFilter(on_crash);
  AddVectoredExceptionHandler(0, on_exception);
  signal(SIGABRT, on_abort);
  atexit(on_exit_called);
  _set_invalid_parameter_handler(on_invalid_parameter);
  SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED); /* the screen stays on */
}
