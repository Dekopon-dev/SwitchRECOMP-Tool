/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what the runtime needs from the host: threads, clocks, files, virtual memory, logging. platform/
   implements it */
#ifndef SWR_PLATFORM_H
#define SWR_PLATFORM_H
#include "cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef struct {
  SRWLOCK l;
} PMutex;

typedef struct {
  CONDITION_VARIABLE c;
} PCond;
#else
#include <pthread.h>
typedef struct {
  pthread_mutex_t l;
} PMutex;

typedef struct {
  pthread_cond_t c;
} PCond;
#endif
void pm_init(PMutex* m);
void pm_lock(PMutex* m);
void pm_unlock(PMutex* m);
void pc_init(PCond* c);
void pc_signal(PCond* c);
void pc_broadcast(PCond* c);
int pc_wait(PCond* c, PMutex* m, i64 timeout_ns); /* 0 woken, 1 timed out */
typedef void (*PThreadFn)(void* arg);
int plat_thread(PThreadFn fn, void* arg, size_t stack);
void plat_thread_low_priority(void);
void plat_thread_high_priority(void);
u64 plat_thread_cpu_ns(void);
int plat_ncpu(void);
void plat_thread_exit(void);
void* plat_thread_self(void);
void plat_thread_forget(void* h);
int plat_thread_pc(void* h, u64* pc);
int plat_addr_module(u64 a, char* name, int n, u64* off);
void plat_sleep_ns(i64 ns);
void plat_yield(void);
/* polling wait step: spin a bit, then yield, then sleep 100 us. plain yield loops burn a whole core on 2 core
   CPUs while the thread they wait for needs it */
static inline void plat_backoff(u32* n) {
  u32 k = (*n)++;
  if (k < 64) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
  } else if (k < 96)
    plat_yield();
  else
    plat_sleep_ns(100000);
}
u64 plat_ns(void); /* monotonic */
u64 plat_thread_cpu_ns(void); /* cpu time, this thread */
u64 plat_process_cpu_ns(void); /* cpu time, whole process */
i64 plat_unix_time(void);
i64 plat_tz_offset(void); /* local - UTC, seconds */
u8* plat_vm_reserve(u64 size);
int plat_ww_collect(u8* base, u64 size, void (*cb)(u64));
extern int g_ww_ok;
int plat_vm_commit(u8* p, u64 size);
void plat_vm_decommit(u8* p, u64 size);
void plat_vm_readonly(u8* p, u64 size);
void* plat_dl_open(const char* path);
void* plat_dl_sym(void* h, const char* name);
int plat_mkdir(const char* path);
int plat_is_dir(const char* path);
typedef struct {
  void* h;
  int first;
  char name[512];
  int is_dir;
  u64 size;
} PDir;

int plat_dir_open(PDir* d, const char* path);
int plat_dir_next(PDir* d);
void plat_dir_close(PDir* d);
u64 plat_file_size(const char* path);
int plat_pread(FILE* f, void* buf, u64 size, u64 off);
void plat_install_crash_handler(void);
void crash_report(void* host_pc, void* address, int signal); /* in crash.c, ends the game */
extern volatile int g_driver_recovered; /* crashes inside the video driver that the guard caught */
/* crash guard for code that runs inside the video driver (shader compiles): a crash there jumps back to
   plat_guard_set instead of closing the game. only for faults the driver didn't handle itself */
#ifdef _WIN32
typedef void* plat_jmpbuf[5];
#define plat_guard_set(b) __builtin_setjmp(b)
#else
#include <setjmp.h>
typedef sigjmp_buf plat_jmpbuf;
#define plat_guard_set(b) sigsetjmp(b, 1)
#endif
/* the guard record starts with the jump buffer. it's kept in real OS thread storage across calls, with
   mingw's emulated __thread GCC dropped the stores and the crash handler saw no guard */
void plat_guard_enter(void* rec); /* NULL leaves */
void* plat_guard_get(void);
void plat_message(const char* text, int error, int wait); /* desktop dialog, Linux only */
void plat_error_box(const char* text); /* an error dialog on any desktop, waits until it closes */
/* a text box on the pc's desktop. returns the length, or a negative number without an answer */
int plat_text_input(const u16* initial, u16* out, int max);
void plat_battery(int* percent, int* charging);
extern __thread void* tls_thread;

/* the cpu profiler behind profile=1 */
void plat_prof_start(int boot);
#ifdef _WIN32
void plat_prof_add_thread(HANDLE thread);
#endif

/* ======================================================= log */
extern int g_verbose;
int log_is_open(void);
void log_path(char* out, size_t size);
extern volatile int g_exit_logged; /* the log already says why the game closes */
extern __thread FILE* g_log_redirect; /* a report goes to this file and not to the log */
void logf_(int lvl, const char* fmt, ...);
#define LOG(...) logf_(1, __VA_ARGS__)
#define LOGV(...)                                                                                            \
  do {                                                                                                       \
    if (g_verbose >= 2)                                                                                      \
      logf_(2, __VA_ARGS__);                                                                                 \
  } while (0)
#define WARN(...) logf_(0, __VA_ARGS__)
#define ARRAY_LEN(a) ((int)(sizeof(a) / sizeof *(a)))

/* for lines that would repeat every frame: only the first times go to the log */
#define LOG_FIRST(times, ...)                                                                                \
  do {                                                                                                       \
    static int logged_;                                                                                      \
    if (logged_ < (times)) {                                                                                 \
      logged_++;                                                                                             \
      LOG(__VA_ARGS__);                                                                                      \
    }                                                                                                        \
  } while (0)
void fatal(const char* fmt, ...);
#endif
