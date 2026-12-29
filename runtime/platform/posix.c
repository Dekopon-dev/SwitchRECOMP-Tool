/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* threads, clocks, memory and files on linux */
#define _GNU_SOURCE
#include "rt.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NS_PER_SECOND 1000000000ull

/* ============================================================ locks */
void pm_init(PMutex* m) {
  pthread_mutex_init(&m->l, NULL);
}

void pm_lock(PMutex* m) {
  pthread_mutex_lock(&m->l);
}

void pm_unlock(PMutex* m) {
  pthread_mutex_unlock(&m->l);
}

void pc_init(PCond* c) {
  pthread_condattr_t attributes;
  pthread_condattr_init(&attributes);
  pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
  pthread_cond_init(&c->c, &attributes);
}

void pc_signal(PCond* c) {
  pthread_cond_signal(&c->c);
}

void pc_broadcast(PCond* c) {
  pthread_cond_broadcast(&c->c);
}

static u64 clock_ns(clockid_t clock) {
  struct timespec t;
  clock_gettime(clock, &t);
  return (u64)t.tv_sec * NS_PER_SECOND + (u64)t.tv_nsec;
}

int pc_wait(PCond* c, PMutex* m, i64 ns) {
  if (ns < 0) {
    pthread_cond_wait(&c->c, &m->l);
    return 0;
  }
  u64 end = clock_ns(CLOCK_MONOTONIC) + (u64)ns;
  struct timespec t = { (time_t)(end / NS_PER_SECOND), (long)(end % NS_PER_SECOND) };
  return pthread_cond_timedwait(&c->c, &m->l, &t) == ETIMEDOUT;
}

/* ============================================================ threads */
typedef struct {
  PThreadFn function;
  void* argument;
} ThreadStart;

static void* start_thread(void* p) {
  ThreadStart start = *(ThreadStart*)p;
  free(p);
  start.function(start.argument);
  return NULL;
}

int plat_thread(PThreadFn function, void* argument, size_t stack) {
  ThreadStart* start = malloc(sizeof *start);
  pthread_attr_t attributes;
  pthread_t thread;
  *start = (ThreadStart){ function, argument };
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, stack);
  pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
  int error = pthread_create(&thread, &attributes, start_thread, start);
  pthread_attr_destroy(&attributes);
  return error ? -1 : 0;
}

void plat_thread_exit(void) {
  pthread_exit(NULL);
}

void plat_yield(void) {
  sched_yield();
}

void plat_sleep_ns(i64 ns) {
  if (ns <= 0) {
    sched_yield();
    return;
  }
  struct timespec left = { (time_t)(ns / (i64)NS_PER_SECOND), (long)(ns % (i64)NS_PER_SECOND) };
  while (nanosleep(&left, &left) == -1 && errno == EINTR)
    ;
}

/* priorities are only set on windows */
void plat_thread_low_priority(void) {
}

void plat_thread_high_priority(void) {
}

int plat_ncpu(void) {
  long count = sysconf(_SC_NPROCESSORS_ONLN);
  return count > 0 ? (int)count : 1;
}

/* the stall report asks where a thread is. only the windows version can tell */
void* plat_thread_self(void) {
  return NULL;
}

void plat_thread_forget(void* thread) {
  (void)thread;
}

int plat_thread_pc(void* thread, u64* pc) {
  (void)thread;
  (void)pc;
  return 0;
}

int plat_addr_module(u64 address, char* name, int size, u64* offset) {
  (void)address;
  (void)name;
  (void)size;
  (void)offset;
  return 0;
}

void plat_prof_start(int boot) {
  (void)boot;
}

/* ============================================================ time */
u64 plat_ns(void) {
  return clock_ns(CLOCK_MONOTONIC);
}

u64 plat_thread_cpu_ns(void) {
  return clock_ns(CLOCK_THREAD_CPUTIME_ID);
}

u64 plat_process_cpu_ns(void) {
  return clock_ns(CLOCK_PROCESS_CPUTIME_ID);
}

i64 plat_unix_time(void) {
  return (i64)time(NULL);
}

i64 plat_tz_offset(void) {
  time_t now = time(NULL);
  struct tm local;
  localtime_r(&now, &local);
  return (i64)local.tm_gmtoff;
}

/* ============================================================ memory */
int g_ww_ok;

int plat_ww_collect(u8* base, u64 size, void (*callback)(u64)) {
  (void)base;
  (void)size;
  (void)callback;
  return -1;
}

u8* plat_vm_reserve(u64 size) {
  void* p = mmap(NULL, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  return p == MAP_FAILED ? NULL : (u8*)p;
}

int plat_vm_commit(u8* p, u64 size) {
  return mprotect(p, size, PROT_READ | PROT_WRITE);
}

void plat_vm_readonly(u8* p, u64 size) {
  mprotect(p, size, PROT_READ);
}

void plat_vm_decommit(u8* p, u64 size) {
  madvise(p, size, MADV_DONTNEED);
  mprotect(p, size, PROT_NONE);
}

/* ============================================================ files */
void* plat_dl_open(const char* path) {
  return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

void* plat_dl_sym(void* library, const char* name) {
  return dlsym(library, name);
}

int plat_mkdir(const char* path) {
  return mkdir(path, 0755);
}

int plat_is_dir(const char* path) {
  struct stat s;
  return !stat(path, &s) && S_ISDIR(s.st_mode);
}

u64 plat_file_size(const char* path) {
  struct stat s;
  return stat(path, &s) ? 0 : (u64)s.st_size;
}

int plat_pread(FILE* f, void* buffer, u64 size, u64 offset) {
  return (int)pread(fileno(f), buffer, size, (off_t)offset);
}

typedef struct {
  DIR* dir;
  char path[1024];
} OpenDir;

int plat_dir_open(PDir* d, const char* path) {
  DIR* dir = opendir(path);
  if (!dir)
    return -1;
  OpenDir* open = malloc(sizeof *open);
  open->dir = dir;
  snprintf(open->path, sizeof open->path, "%s", path);
  d->h = open;
  return 0;
}

int plat_dir_next(PDir* d) {
  OpenDir* open = d->h;
  struct dirent* entry;
  while ((entry = readdir(open->dir))) {
    char path[1600];
    struct stat s;
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
      continue;
    snprintf(path, sizeof path, "%s/%s", open->path, entry->d_name);
    if (stat(path, &s))
      continue;
    snprintf(d->name, sizeof d->name, "%s", entry->d_name);
    d->is_dir = S_ISDIR(s.st_mode);
    d->size = (u64)s.st_size;
    return 1;
  }
  return 0;
}

void plat_dir_close(PDir* d) {
  OpenDir* open = d->h;
  closedir(open->dir);
  free(open);
}

/* ============================================================ the desktop */
#define BATTERY "/sys/class/power_supply/BAT0/"

static int read_line(const char* path, char* line, int size) {
  FILE* f = fopen(path, "r");
  int ok = f && fgets(line, size, f);
  if (f)
    fclose(f);
  return ok;
}

void plat_battery(int* percent, int* charging) {
  char line[32];
  *percent = 100;
  *charging = 1;
  if (!read_line(BATTERY "capacity", line, sizeof line))
    return;
  int value;
  if (sscanf(line, "%d", &value) == 1 && value >= 0 && value <= 100)
    *percent = value;
  if (read_line(BATTERY "status", line, sizeof line))
    *charging = strncmp(line, "Discharging", 11) != 0;
}

static void wait_process(void* pid) {
  int status;
  waitpid((pid_t)(size_t)pid, &status, 0);
}

/* zenity comes with gnome and most desktops, kdialog with kde and the steam deck. without either one the text
   is only in the log */
void plat_message(const char* text, int error, int wait) {
  char* zenity[] = { "zenity",
                     error ? "--error" : "--info",
                     "--no-markup",
                     "--no-wrap",
                     "--title=SwitchRecomp",
                     "--text",
                     (char*)text,
                     NULL };
  char* kdialog[] = {
    "kdialog", "--title", "SwitchRecomp", error ? "--error" : "--msgbox", (char*)text, NULL
  };
  pid_t pid;
  if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"))
    return;
  if (posix_spawnp(&pid, zenity[0], NULL, NULL, zenity, environ) &&
      posix_spawnp(&pid, kdialog[0], NULL, NULL, kdialog, environ))
    return;
  if (wait)
    wait_process((void*)(size_t)pid);
  else
    plat_thread(wait_process, (void*)(size_t)pid, 1 << 16);
}

void plat_error_box(const char* text) {
  plat_message(text, 1, 1);
}

int plat_text_input(const u16* initial, u16* out, int max) {
  (void)initial;
  (void)out;
  (void)max;
  return -1;
}
