/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* threads, clocks, memory and files on windows */
#include "backend.h"
#include "rt.h"
#include <io.h> /* _get_osfhandle */
#include <mmsystem.h>
#include <process.h>
#include <time.h>

/* ============================================================ locks */
void pm_init(PMutex* m) {
  InitializeSRWLock(&m->l);
}

void pm_lock(PMutex* m) {
  AcquireSRWLockExclusive(&m->l);
}

void pm_unlock(PMutex* m) {
  ReleaseSRWLockExclusive(&m->l);
}

void pc_init(PCond* c) {
  InitializeConditionVariable(&c->c);
}

void pc_signal(PCond* c) {
  WakeConditionVariable(&c->c);
}

void pc_broadcast(PCond* c) {
  WakeAllConditionVariable(&c->c);
}

int pc_wait(PCond* c, PMutex* m, i64 ns) {
  DWORD ms = ns < 0 ? INFINITE : (DWORD)((ns + 999999) / 1000000);
  return !SleepConditionVariableSRW(&c->c, &m->l, ms, 0) && GetLastError() == ERROR_TIMEOUT;
}

/* ============================================================ threads */
typedef struct {
  PThreadFn function;
  void* argument;
} ThreadStart;

/* past the guard page, so a stack overflow can still write its line in the log */
#define STACK_GUARANTEE (64 * 1024)
/* only what's used of it gets committed. the video driver compiles shaders on the calling thread and needs a
   lot: with the 1 MB that the vulkan renderer asks for, tomodachi life closed at its first draw on intel
   without a line in the log */
#define STACK_MIN (8u << 20)

static unsigned __stdcall start_thread(void* p) {
  ThreadStart start = *(ThreadStart*)p;
  ULONG guarantee = STACK_GUARANTEE;
  free(p);
  SetThreadStackGuarantee(&guarantee);
  start.function(start.argument);
  return 0;
}

int plat_thread(PThreadFn function, void* argument, size_t stack) {
  ThreadStart* start = malloc(sizeof *start);
  *start = (ThreadStart){ function, argument };
  uintptr_t thread = _beginthreadex(NULL, stack < STACK_MIN ? STACK_MIN : (unsigned)stack, start_thread,
                                    start, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
  if (!thread)
    return -1;
  plat_prof_add_thread((HANDLE)thread);
  CloseHandle((HANDLE)thread);
  return 0;
}

void plat_thread_exit(void) {
  _endthreadex(0);
}

void plat_yield(void) {
  SwitchToThread();
}

/* the high resolution one is from windows 10 1803 on */
static HANDLE create_timer(void) {
  HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  return timer ? timer : CreateWaitableTimerW(NULL, TRUE, NULL);
}

void plat_sleep_ns(i64 ns) {
  static LONG has_period;
  static __thread HANDLE timer;
  if (!has_period) { /* the system's tick, 15.6 ms by default */
    timeBeginPeriod(1);
    has_period = 1;
  }
  if (ns <= 0) {
    SwitchToThread();
    return;
  }
  if (!timer)
    timer = create_timer();
  if (!timer) {
    Sleep((DWORD)(ns / 1000000));
    return;
  }
  LARGE_INTEGER due = { .QuadPart = ns < 100 ? -1 : -(ns / 100) }; /* negative counts from now, in 100 ns */
  SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
  WaitForSingleObject(timer, INFINITE);
}

int plat_ncpu(void) {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return (int)info.dwNumberOfProcessors;
}

/* for the shader compiler. on a celeron with 2 cores a shader takes 300 to 400 ms and in busy scenes they
   take more than a core, so there it only gets the time that the game doesn't use */
void plat_thread_low_priority(void) {
  SetThreadPriority(GetCurrentThread(),
                    plat_ncpu() <= 2 ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_BELOW_NORMAL);
}

void plat_thread_high_priority(void) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
}

/* ============================================================ where a thread is, for the stall report */
void* plat_thread_self(void) {
  HANDLE handle = NULL;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle,
                  THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
  return handle;
}

void plat_thread_forget(void* thread) {
  if (thread)
    CloseHandle(thread);
}

/* the thread can be holding any lock while it's stopped, so nothing in between may allocate or log */
int plat_thread_pc(void* thread, u64* pc) {
  CONTEXT context = { .ContextFlags = CONTEXT_CONTROL };
  if (!thread || SuspendThread(thread) == (DWORD)-1)
    return 0;
  int ok = GetThreadContext(thread, &context) != 0;
  ResumeThread(thread);
  if (ok)
    *pc = context.Rip;
  return ok;
}

int plat_addr_module(u64 address, char* name, int size, u64* offset) {
  HMODULE module = NULL;
  char path[MAX_PATH];
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCSTR)(uintptr_t)address, &module) ||
      !module || !GetModuleFileNameA(module, path, sizeof path))
    return 0;
  const char* file = strrchr(path, '\\');
  snprintf(name, size, "%s", module == GetModuleHandleA(NULL) ? "runtime" : file ? file + 1 : path);
  *offset = address - (u64)(uintptr_t)module;
  return 1;
}

/* ============================================================ time */
static u64 filetime_ns(FILETIME a, FILETIME b) {
  u64 first = (u64)a.dwHighDateTime << 32 | a.dwLowDateTime;
  u64 second = (u64)b.dwHighDateTime << 32 | b.dwLowDateTime;
  return (first + second) * 100;
}

u64 plat_thread_cpu_ns(void) {
  FILETIME created, exited, kernel, user;
  return GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user) ? filetime_ns(kernel, user)
                                                                               : 0;
}

u64 plat_process_cpu_ns(void) {
  FILETIME created, exited, kernel, user;
  return GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) ? filetime_ns(kernel, user)
                                                                                 : 0;
}

u64 plat_ns(void) {
  static LARGE_INTEGER frequency;
  LARGE_INTEGER count;
  if (!frequency.QuadPart)
    QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&count);
  return (u64)((double)count.QuadPart * 1e9 / (double)frequency.QuadPart);
}

i64 plat_unix_time(void) {
  return (i64)time(NULL);
}

i64 plat_tz_offset(void) {
  TIME_ZONE_INFORMATION zone;
  long minutes;
  switch (GetTimeZoneInformation(&zone)) {
    case TIME_ZONE_ID_INVALID:
      return 0;
    case TIME_ZONE_ID_DAYLIGHT:
      minutes = zone.Bias + zone.DaylightBias;
      break;
    case TIME_ZONE_ID_STANDARD:
      minutes = zone.Bias + zone.StandardBias;
      break;
    default:
      minutes = zone.Bias;
  }
  return -(i64)minutes * 60;
}

/* ============================================================ memory */
int g_ww_ok;

/* with SWR_WW windows keeps a list of the pages that get written, so the renderer doesn't read again the
   buffers that didn't change */
u8* plat_vm_reserve(u64 size) {
  void* p = getenv("SWR_WW") ? VirtualAlloc(NULL, size, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_NOACCESS) : NULL;
  g_ww_ok = p != NULL;
  return p ? p : VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
}

int plat_ww_collect(u8* base, u64 size, void (*callback)(u64)) {
  static void* pages[16384];
  ULONG_PTR count = ARRAY_LEN(pages);
  if (!g_ww_ok)
    return -1;
  for (int i = 0; i < 64 && count == ARRAY_LEN(pages); i++) {
    ULONG page_size;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, base, (SIZE_T)size, pages, &count, &page_size))
      return -1;
    for (ULONG_PTR p = 0; p < count; p++)
      callback((u64)((u8*)pages[p] - base));
  }
  return 0;
}

int plat_vm_commit(u8* p, u64 size) {
  return VirtualAlloc(p, size, MEM_COMMIT, PAGE_READWRITE) ? 0 : -1;
}

void plat_vm_readonly(u8* p, u64 size) {
  DWORD before;
  VirtualProtect(p, size, PAGE_READONLY, &before);
}

/* with size 0, at the start it would free the whole reservation */
void plat_vm_decommit(u8* p, u64 size) {
  if (size)
    VirtualFree(p, size, MEM_DECOMMIT);
}

/* ============================================================ files */
void* plat_dl_open(const char* path) {
  return LoadLibraryA(path);
}

void* plat_dl_sym(void* library, const char* name) {
  return (void*)GetProcAddress(library, name);
}

int plat_mkdir(const char* path) {
  return CreateDirectoryA(path, NULL) ? 0 : -1;
}

int plat_is_dir(const char* path) {
  DWORD attributes = GetFileAttributesA(path);
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

u64 plat_file_size(const char* path) {
  WIN32_FILE_ATTRIBUTE_DATA file;
  if (!GetFileAttributesExA(path, GetFileExInfoStandard, &file))
    return 0;
  return (u64)file.nFileSizeHigh << 32 | file.nFileSizeLow;
}

int plat_pread(FILE* f, void* buffer, u64 size, u64 offset) {
  OVERLAPPED at = { .Offset = (DWORD)offset, .OffsetHigh = (DWORD)(offset >> 32) };
  DWORD count = 0;
  return ReadFile((HANDLE)_get_osfhandle(_fileno(f)), buffer, (DWORD)size, &count, &at) ? (int)count : -1;
}

static void take_entry(PDir* d, const WIN32_FIND_DATAA* found) {
  snprintf(d->name, sizeof d->name, "%s", found->cFileName);
  d->is_dir = (found->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  d->size = (u64)found->nFileSizeHigh << 32 | found->nFileSizeLow;
}

int plat_dir_open(PDir* d, const char* path) {
  char pattern[1100];
  WIN32_FIND_DATAA found;
  snprintf(pattern, sizeof pattern, "%s\\*", path);
  HANDLE search = FindFirstFileA(pattern, &found);
  if (search == INVALID_HANDLE_VALUE)
    return -1;
  d->h = search;
  d->first = 1; /* the search starts with an entry already */
  take_entry(d, &found);
  return 0;
}

int plat_dir_next(PDir* d) {
  do {
    WIN32_FIND_DATAA found;
    if (d->first)
      d->first = 0;
    else if (FindNextFileA(d->h, &found))
      take_entry(d, &found);
    else
      return 0;
  } while (!strcmp(d->name, ".") || !strcmp(d->name, ".."));
  return 1;
}

void plat_dir_close(PDir* d) {
  FindClose(d->h);
}

/* ============================================================ the desktop */
#define NO_BATTERY 128 /* BatteryFlag */

void plat_battery(int* percent, int* charging) {
  SYSTEM_POWER_STATUS power;
  *percent = 100;
  *charging = 1;
  if (!GetSystemPowerStatus(&power) || (power.BatteryFlag & NO_BATTERY) || power.BatteryLifePercent > 100)
    return;
  *percent = power.BatteryLifePercent;
  *charging = power.ACLineStatus == 1;
}

void plat_error_box(const char* text) {
  win_fatal_box(text);
}
