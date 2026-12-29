/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the game's clock */
#include "app.h"
#include "gpu_gl.h"

#define NS_PER_SECOND 1000000000ull
#define VSYNC_NS (NS_PER_SECOND / 60 + 1)
#define VSYNC_LATE_NS 50000000ull

volatile int g_slow_clock, g_recording;
static u64 g_start;

void clock_start(void) {
  g_start = plat_ns();
}

u64 game_start_ns(void) {
  return g_start;
}

static u64 real_ns(void) {
  return plat_ns() - g_start;
}

/* ============================================================ rate */
/* guest = guest_anchor + (real - real_anchor) * rate. until the first recording it's real time as it is */
static struct {
  PMutex lock;
  int ready;
  u64 real_anchor, guest_anchor;
  double rate;
  double frame_ns; /* what a frame costs the pc, 0 when it isn't measured yet */
  int has_frame;
} g_clock = { .rate = 1.0 };

static u64 guest_at(u64 real) {
  return g_clock.guest_anchor + (u64)((double)(real - g_clock.real_anchor) * g_clock.rate);
}

static void set_rate(u64 real, double rate) {
  g_clock.guest_anchor = guest_at(real);
  g_clock.real_anchor = real;
  g_clock.rate = rate;
}

/* it never goes back, not even between two threads */
u64 guest_ns(void) {
  static volatile u64 latest;
  u64 now = real_ns();
  if (g_clock.ready) {
    pm_lock(&g_clock.lock);
    now = guest_at(now);
    pm_unlock(&g_clock.lock);
  }
  u64 seen = __atomic_load_n(&latest, __ATOMIC_RELAXED);
  while (now > seen)
    if (__atomic_compare_exchange_n(&latest, &seen, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
      return now;
  return seen;
}

/* ============================================================ slow clock */
#define RATE_MIN 0.02
#define FRAME_MARGIN 1.25 /* so the pc has time left in every frame */
#define FRAME_MAX_NS 2e9

/* the busiest of the gpu thread and the one that presents. the real time between frames doesn't work for
   this: it has the game's own waits in it, mostly in 30 fps games */
static double last_frame_work(void) {
  static u64 last_gpu;
  static __thread u64 last_cpu;
  u64 gpu = gpu_busy_ns(), cpu = plat_thread_cpu_ns();
  double gpu_work = (double)(gpu - last_gpu);
  double cpu_work = last_cpu && cpu >= last_cpu ? (double)(cpu - last_cpu) : 0;
  double work = cpu_work > gpu_work ? cpu_work : gpu_work;
  last_gpu = gpu;
  last_cpu = cpu;
  return work > FRAME_MAX_NS ? FRAME_MAX_NS : work;
}

/* up right away, down slowly */
static void measure_frame(void) {
  double work = last_frame_work();
  if (!g_clock.has_frame)
    g_clock.has_frame = 1;
  else if (g_clock.frame_ns <= 0 || work > g_clock.frame_ns)
    g_clock.frame_ns = work;
  else
    g_clock.frame_ns = g_clock.frame_ns * 0.92 + work * 0.08;
}

/* SWR_VT_SCALE sets the rate by hand, for tests */
static double forced_rate(void) {
  static double rate = -1;
  if (rate < 0) {
    const char* e = getenv("SWR_VT_SCALE");
    rate = e ? atof(e) : 0;
  }
  return rate;
}

static double wanted_rate(void) {
  if (!g_slow_clock)
    return 1;
  if (forced_rate() > 0)
    return forced_rate();
  if (g_clock.frame_ns <= 0)
    return 1;
  double rate = (1e9 / (double)g_opt_rec_fps) / (g_clock.frame_ns * FRAME_MARGIN);
  return rate > 1 ? 1 : rate < RATE_MIN ? RATE_MIN : rate;
}

void clock_frame(void) {
  if (!g_clock.ready)
    return;
  u64 now = real_ns();
  pm_lock(&g_clock.lock);
  measure_frame();
  set_rate(now, wanted_rate());
  pm_unlock(&g_clock.lock);
}

void slow_clock_set(int on) {
  if (!g_clock.ready) {
    pm_init(&g_clock.lock);
    g_clock.real_anchor = g_clock.guest_anchor = real_ns();
    g_clock.ready = 1;
  }
  pm_lock(&g_clock.lock);
  set_rate(real_ns(), 1.0);
  g_clock.frame_ns = 0;
  g_clock.has_frame = 0;
  pm_unlock(&g_clock.lock);
  g_slow_clock = on && g_opt_rec_smooth;
}

int clock_vsync_due(void) {
  static u64 next;
  if (!g_slow_clock) {
    next = 0;
    return 1;
  }
  u64 now = guest_ns();
  if (!next)
    next = now;
  if (now < next)
    return 0;
  next += VSYNC_NS;
  if (now > next + VSYNC_LATE_NS)
    next = now;
  return 1;
}
