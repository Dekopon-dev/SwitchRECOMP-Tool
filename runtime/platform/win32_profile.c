/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the profiler behind profile=1. every millisecond it stops each thread, notes where it is, and lets it go
   on. the counts go to profile.txt every 10 seconds, with the game's functions, the runtime by offset, and
   the other dlls by name */
#include "guest_mem.h"
#include "rt.h"
#include <process.h>

/* ============================================================ the threads to look at */
#define THREADS_MAX 256

static HANDLE g_threads[THREADS_MAX];
static volatile LONG g_thread_count;

void plat_prof_add_thread(HANDLE thread) {
  HANDLE copy = NULL;
  if (!DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &copy, 0, FALSE,
                       DUPLICATE_SAME_ACCESS))
    return;
  LONG i = InterlockedIncrement(&g_thread_count) - 1;
  if (i < THREADS_MAX)
    g_threads[i] = copy;
  else
    CloseHandle(copy);
}

/* ============================================================ samples */
typedef struct {
  u64 host; /* where its code starts */
  u64 guest;
  u32 samples;
} GameFunction;

typedef struct {
  u64 base;
  u32 samples;
  char name[64];
} Module;

typedef struct {
  u32 offset;
  u32 samples;
} ExeBlock;

#define MODULES_MAX 32
#define EXE_BLOCK_SIZE 64 /* bytes */
#define EXE_BLOCKS_BITS 12
#define EXE_BLOCKS_MAX (1 << EXE_BLOCKS_BITS)
#define LAST_FUNCTION_SIZE 0x4000 /* the end of the last function isn't in the list */

static GameFunction* g_functions; /* by host address */
static u32 g_function_count;
static Module g_modules[MODULES_MAX];
static int g_module_count;
static ExeBlock g_exe_blocks[EXE_BLOCKS_MAX]; /* a hash table */
static u64 g_samples, g_game_samples;

static int count_game_code(u64 pc) {
  if (pc < g_functions[0].host || pc >= g_functions[g_function_count - 1].host + LAST_FUNCTION_SIZE)
    return 0;
  u32 first = 0, end = g_function_count;
  while (end - first > 1) {
    u32 middle = (first + end) / 2;
    if (g_functions[middle].host <= pc)
      first = middle;
    else
      end = middle;
  }
  g_functions[first].samples++;
  g_game_samples++;
  return 1;
}

static void count_exe_block(u32 offset) {
  u32 slot = (offset * 2654435761u) >> (32 - EXE_BLOCKS_BITS); /* 2^32 divided by the golden ratio */
  for (int i = 0; i < EXE_BLOCKS_MAX; i++) {
    ExeBlock* b = &g_exe_blocks[(slot + i) % EXE_BLOCKS_MAX];
    if (!b->samples || b->offset == offset) {
      b->offset = offset;
      b->samples++;
      return;
    }
  }
}

static Module* find_module(HMODULE module) {
  u64 base = (u64)(uintptr_t)module;
  for (int i = 0; i < g_module_count; i++)
    if (g_modules[i].base == base)
      return &g_modules[i];
  if (g_module_count == MODULES_MAX)
    return NULL;
  Module* m = &g_modules[g_module_count++];
  char path[MAX_PATH] = "";
  m->base = base;
  if (module)
    GetModuleFileNameA(module, path, MAX_PATH);
  const char* file = strrchr(path, '\\');
  snprintf(m->name, sizeof m->name, "%s",
           !module ? "(no module: generated/JIT code)"
           : file  ? file + 1
                   : path);
  return m;
}

static void count_sample(u64 pc) {
  HMODULE module = NULL;
  g_samples++;
  if (count_game_code(pc))
    return;
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCSTR)(uintptr_t)pc, &module))
    module = NULL;
  if (module == GetModuleHandleA(NULL))
    count_exe_block((u32)((pc - (u64)(uintptr_t)module) / EXE_BLOCK_SIZE * EXE_BLOCK_SIZE));
  Module* m = find_module(module);
  if (m)
    m->samples++;
}

/* ============================================================ report */
/* waiting threads are inside one of these */
static int is_wait(const Module* m) {
  static const char* const dlls[] = { "ntdll.dll", "kernelbase.dll", "win32u.dll", "kernel32.dll" };
  for (int i = 0; i < ARRAY_LEN(dlls); i++)
    if (!_stricmp(m->name, dlls[i]))
      return 1;
  return 0;
}

static u64 active_samples(void) {
  u64 waits = 0;
  for (int i = 0; i < g_module_count; i++)
    if (is_wait(&g_modules[i]))
      waits += g_modules[i].samples;
  return g_samples > waits ? g_samples - waits : 1;
}

/* the entries with more samples, in order. it skips the ones under 0.05% of the active time */
typedef struct {
  u32 samples;
  u32 index;
} Hot;

static int by_samples(const void* a, const void* b) {
  const Hot *x = a, *y = b;
  if (x->samples != y->samples)
    return x->samples > y->samples ? -1 : 1;
  return x->index < y->index ? -1 : x->index > y->index;
}

static u32 cut_hot(Hot* hot, u32 count, u32 max, u64 active) {
  u32 n = 0;
  qsort(hot, count, sizeof *hot, by_samples);
  while (n < count && n < max && hot[n].samples && hot[n].samples * 2000ull >= active)
    n++;
  return n;
}

static double percent(u64 samples, u64 active) {
  return 100.0 * (double)samples / (double)active;
}

static void write_modules(FILE* f, u64 active) {
  fprintf(f, "modules:\n");
  for (int i = 0; i < g_module_count; i++) {
    const Module* m = &g_modules[i];
    if (is_wait(m))
      fprintf(f, "   (waits) %s: %u samples\n", m->name, m->samples);
    else
      fprintf(f, "  %6.2f%%  %s\n", percent(m->samples, active), m->name);
  }
  fprintf(f, "  %6.2f%%  game code (functions below)\n", percent(g_game_samples, active));
}

/* the arm64 code of a function, to disassemble it later */
static void write_code(FILE* f, u64 guest) {
  enum {
    INSTRUCTIONS = 96,
    PER_LINE = 16
  };
  const u32* code = (const u32*)GP(guest);
  fprintf(f, "  %llx:", (unsigned long long)guest);
  for (int i = 0; i < INSTRUCTIONS; i++)
    fprintf(f, "%s %08x", i % PER_LINE ? "" : "\n   ", code[i]);
  fprintf(f, "\n");
}

static void write_game_functions(FILE* f, u64 active) {
  enum {
    FUNCTIONS = 60,
    WITH_CODE = 6
  };
  Hot* hot = malloc(g_function_count * sizeof *hot);
  if (!hot)
    return;
  for (u32 i = 0; i < g_function_count; i++)
    hot[i] = (Hot){ g_functions[i].samples, i };
  u32 count = cut_hot(hot, g_function_count, FUNCTIONS, active);
  fprintf(f, "\ngame functions (guest address):\n");
  for (u32 i = 0; i < count; i++)
    fprintf(f, "  %6.2f%%  %llx\n", percent(hot[i].samples, active),
            (unsigned long long)g_functions[hot[i].index].guest);
  fprintf(f, "\ncode of the hottest game functions (first 96 instructions):\n");
  for (u32 i = 0; i < count && i < WITH_CODE; i++)
    write_code(f, g_functions[hot[i].index].guest);
  free(hot);
}

static void write_exe_blocks(FILE* f, u64 active) {
  enum {
    BLOCKS = 40
  };
  static Hot hot[EXE_BLOCKS_MAX];
  for (u32 i = 0; i < EXE_BLOCKS_MAX; i++)
    hot[i] = (Hot){ g_exe_blocks[i].samples, i };
  u32 count = cut_hot(hot, EXE_BLOCKS_MAX, BLOCKS, active);
  fprintf(f, "\nruntime (offset in the exe):\n");
  for (u32 i = 0; i < count; i++)
    fprintf(f, "  %6.2f%%  +%x\n", percent(hot[i].samples, active), g_exe_blocks[hot[i].index].offset);
}

static void write_report(const char* path) {
  FILE* f = fopen(path, "w");
  if (!f)
    return;
  u64 active = active_samples();
  fprintf(f, "SwitchRecomp profile: %llu samples, %llu active (excluding waits). %% of active time\n\n",
          (unsigned long long)g_samples, (unsigned long long)active);
  write_modules(f, active);
  write_game_functions(f, active);
  write_exe_blocks(f, active);
  fclose(f);
}

/* ============================================================ the profiler's thread */
/* how often it samples and writes, and when it ends */
typedef struct {
  const char* path;
  u32 sample_ms, report_ms, end_ms;
} Mode;

static const Mode g_whole_game = { "profile.txt", 1, 10000, 0 };
static const Mode g_startup = { "startup.txt", 2, 5000, 90000 };

/* the thread goes on before anything gets counted, because it could be holding a lock that the count needs */
static void sample_thread(HANDLE thread) {
  u64 pc;
  if (thread && GetThreadId(thread) != GetCurrentThreadId() && plat_thread_pc(thread, &pc))
    count_sample(pc);
}

static unsigned __stdcall profile(void* arg) {
  const Mode* mode = arg;
  u64 start = GetTickCount64(), last_report = start;
  for (;;) {
    Sleep(mode->sample_ms);
    LONG count = g_thread_count;
    for (LONG i = 0; i < count && i < THREADS_MAX; i++)
      sample_thread(g_threads[i]);
    if (GetTickCount64() - last_report >= mode->report_ms) {
      last_report = GetTickCount64();
      write_report(mode->path);
    }
    if (mode->end_ms && GetTickCount64() - start >= mode->end_ms) {
      write_report(mode->path);
      return 0;
    }
  }
}

static int by_host(const void* a, const void* b) {
  u64 x = ((const GameFunction*)a)->host, y = ((const GameFunction*)b)->host;
  return x < y ? -1 : x > y;
}

void plat_prof_start(int boot) {
  if (!g_mod || !g_mod->nentries)
    return;
  g_function_count = g_mod->nentries;
  g_functions = calloc(g_function_count, sizeof *g_functions);
  for (u32 i = 0; i < g_function_count; i++) {
    g_functions[i].host = (u64)(uintptr_t)g_mod->entry_fn[i];
    g_functions[i].guest = g_mod->entry_addr[i];
  }
  qsort(g_functions, g_function_count, sizeof *g_functions, by_host);
  plat_prof_add_thread(
      GetCurrentThread()); /* duplicating it turns the pseudo handle into one that others can use */
  uintptr_t thread = _beginthreadex(NULL, 0, profile, (void*)(boot ? &g_startup : &g_whole_game), 0, NULL);
  if (thread) {
    SetThreadPriority((HANDLE)thread, THREAD_PRIORITY_TIME_CRITICAL);
    CloseHandle((HANDLE)thread);
  }
}
