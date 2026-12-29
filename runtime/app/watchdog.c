/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* looks at how the game is doing and leaves reports for when something hangs */
#include "app.h"
#include "gpu_gl.h"

#define TICKS_PER_SECOND 60

typedef struct {
  int frames, ticks;
} Stillness;

/* ticks since the last new image */
static int ticks_without_frames(Stillness* s) {
  if (s->frames == g_frames)
    return ++s->ticks;
  s->frames = g_frames;
  return s->ticks = 0;
}

/* SWR_VT turns the slow clock on without a recording. if the game stops showing images it goes back to normal
 */
void watchdog_slow_clock(void) {
  static Stillness still = { -1 };
  if (!g_slow_clock || g_recording)
    still = (Stillness){ -1 };
  else if (ticks_without_frames(&still) == 3 * TICKS_PER_SECOND) {
    slow_clock_set(0);
    WARN("smooth recording: the game stopped presenting images; back to the normal clock\n");
  }
}

/* threads.txt says what every thread is waiting for */
static void write_thread_report(int seconds) {
  char path[1200];
  snprintf(path, sizeof path, "%sthreads.txt", g_exedir);
  FILE* f = fopen(path, "w");
  if (!f)
    return;
  fprintf(f, "second %d, frames %d\n", seconds, g_frames);
  g_log_redirect = f;
  gpu_gl_stall_report();
  kernel_dump_threads();
  g_log_redirect = NULL;
  fclose(f);
}

/* after a crash inside the driver, the driver can keep a lock that it never lets go of and the game stops
   without an image. the shader is on the skip list by then, so closing with a message is better than hanging
 */
static void check_driver(void) {
  static Stillness still = { -1 };
  if (!g_driver_recovered)
    still = (Stillness){ g_frames };
  else if (ticks_without_frames(&still) == 8 * TICKS_PER_SECOND)
    fatal("The video driver crashed while compiling a shader and stopped responding.\n"
          "That shader is on the skip list now, open the game again: from now on this game compiles\n"
          "its shaders in a separate process, so a driver crash can't stop it.\n"
          "(if it keeps happening, update the video driver)");
}

/* the first report comes early, a frozen game gets closed soon */
static void check_frozen_game(void) {
  static Stillness still = { -1 };
  static int reports;
  int seconds = reports ? 15 : 6;
  if (ticks_without_frames(&still) != seconds * TICKS_PER_SECOND || reports == 4)
    return;
  reports++;
  still.ticks = 0;
  LOG("warning: %d s without a new image (frames=%d, GPU submits=%llu)\n", seconds, g_frames,
      (unsigned long long)g_gpu_submits);
  kernel_dump_threads_stall();
}

void watchdog_tick(int tick) {
  if (tick % (15 * TICKS_PER_SECOND) == 0)
    write_thread_report(tick / TICKS_PER_SECOND);
  if (g_opt_diag && (tick == 20 * TICKS_PER_SECOND || tick == 40 * TICKS_PER_SECOND))
    gpu_gl_dump_rts();
  check_driver();
  check_frozen_game();
}
