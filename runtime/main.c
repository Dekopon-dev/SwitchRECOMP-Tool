/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* startup: loads the game's code, sets up the console around it, starts its main thread and then keeps the
 * window going */
#define _GNU_SOURCE
#include "app/app.h"
#include "gpu_gl.h"
#include "rec.h"
#include "snxvk_glue.h"

/* it goes in the first line of every log, to tell the builds apart */
#ifndef SWR_RUNTIME_VERSION
#define SWR_RUNTIME_VERSION "v190 test"
#endif
/* 1 is older builds, 2 has the real lock cmpxchg in its code */
#define MODULE_ABI 2
#define DEFAULT_STACK_SIZE 0x100000

const char* g_runtime_version = SWR_RUNTIME_VERSION;
char g_datadir[1024], g_exename[256], g_exedir[1024];
volatile int g_quit;
int g_frames;

/* ============================================================ startup */
/* folder and name of the exe, without its extension: every file of the game is named after it */
static void split_path(const char* exe) {
  const char *slash = strrchr(exe, '/'), *backslash = strrchr(exe, '\\');
  const char* last = slash > backslash ? slash : backslash;
  const char* name = last ? last + 1 : exe;
  snprintf(g_exedir, sizeof g_exedir, "%.*s", (int)(name - exe), exe);
  snprintf(g_exename, sizeof g_exename, "%s", name);
  char* extension = strrchr(g_exename, '.');
  if (extension && (!strcmp(extension, ".exe") || !strcmp(extension, ".EXE")))
    *extension = 0;
  snprintf(g_datadir, sizeof g_datadir, "%s%s_data/", g_exedir, g_exename);
}

static void read_options(int argc, char** argv) {
  char path[1400];
  snprintf(path, sizeof path, "%s%s.ini", g_exedir, g_exename);
  ini_open(path);
  for (int i = 1; i < argc; i++)
    if (!strcmp(argv[i], "-v"))
      g_verbose = 2;
    else
      options_read_argument(argv[i]);
}

static void load_module(void) {
  if (code_module_load())
    fatal("Could not load the game's recompiled code.");
  if (g_mod->abi < 1 || g_mod->abi > MODULE_ABI)
    fatal("The recompiled code is from another SwitchRecomp version.");
  g_mutex_recovery = g_mod->abi < MODULE_ABI;
  g_title_id = g_mod->title_id;
}

static void start_console(void) {
  npdm_read_address_space();
  mem_init();
  if (g_opt_null_trap) {
    mem_trap_null();
    LOG("null_trap: writes to page 0 crash with a log\n");
  }
  kernel_init();
  code_module_build_dispatch();
  if (g_mod->init)
    g_mod->init(&g_rtapi);
  hints_load();
  if (loader_load())
    fatal("Could not load the game executables from %sexefs/", g_datadir);
  npdm_read_system_resource();
  services_init();
  romfs_init();
  gpu_init();
  snxvk_gpu_init();
  hle_install();
}

static void start_game(void) {
  const SwrModInfo* main_module = &g_mod->mods[0];
  video_init(g_mod->title ? g_mod->title : g_exename);
  if (g_opt_prof) {
    plat_prof_start(0);
    LOG("profile: active (profile.txt every 10 s)\n");
  }
  kernel_run_main(main_module->base + main_module->text_off,
                  g_mod->main_stack ? g_mod->main_stack : DEFAULT_STACK_SIZE, (int)g_mod->main_prio,
                  (int)g_mod->main_core);
}

/* ============================================================ main loop */
#define TICK_NS 16666667ull
#define LATE_NS 100000000ull

/* tick counts from 0 before frontend_frame and from 1 after it */
static void run_tick(int tick) {
  video_poll();
  hid_update();
  if (clock_vsync_due())
    vi_vsync_tick();
#if defined(SWR_RECORD_AUDIO)
  rec_watchdog();
#endif
  swr_audout_tick();
  if (tick % 60 == 0)
    ini_poll();
  kernel_mutex_recovery();
  watchdog_slow_clock();
  frontend_frame();
  tick++;
  if (tick % 300 == 0)
    hints_save();
  snxvk_tick(tick);
  watchdog_tick(tick);
}

static void main_loop(void) {
  u64 next = plat_ns();
  for (int tick = 0; !g_quit; tick++) {
    run_tick(tick);
    next += TICK_NS;
    u64 now = plat_ns();
    if (next > now)
      plat_sleep_ns((i64)(next - now));
    else if (now - next > LATE_NS)
      next = now;
  }
}

int swr_main(int argc, char** argv) {
  split_path(argv[0] ? argv[0] : "");
  read_options(argc, argv);
  present_init();
  plat_install_crash_handler();
  clock_start();
  LOG("SwitchRecomp - %s (runtime %s, built %s)\n", g_exename, SWR_RUNTIME_VERSION, __DATE__);
  swr_opts_report();
  load_module();
  game_profile_load();
  start_console();
  start_game();
  main_loop();
  hints_save();
  gpu_gl_rec_finish();
  snxvk_exit();
  LOG("Exit.\n");
  fflush(NULL);
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), 0); /* ExitProcess would wait for the game's threads */
#endif
  _exit(0);
}
