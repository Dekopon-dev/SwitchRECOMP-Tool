/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* semaphores and reports: words in memory that the gpu writes when it gets to a point, or waits for */
#include "gpu.h"
#include "gpu_gl.h"

/* ============================================================ time */
#define GPU_TICKS(ns) ((ns) * 384 / 625) /* 614.4 MHz */
#define FAST_GPU 256

volatile u64 g_gpu_sub_ns;

/* games that change their resolution on the go take the gpu's time from here, and the real one says nothing
   about a console. on a slow cpu mario odyssey went down to half width, which came out blue or black. so the
   time is the one when the commands were submitted, on a clock 256 times slower, and it looks like a very
   fast gpu. it starts from guest_ns because the sdk compares it with the cpu's ticks
   (convertGPUTimeStampToSystemTick). game_dynamic_resolution=1 gives the real one */
u64 gpu_ticks(void) {
  static u64 last;
  u64 ns = g_opt_drs ? guest_ns() : (g_gpu_sub_ns ? g_gpu_sub_ns : guest_ns()) / FAST_GPU;
  if (ns <= last)
    ns = last + 16; /* it always goes forward */
  last = ns;
  return GPU_TICKS(ns);
}

/* ============================================================ writes */
/* they can have to wait for compute results that aren't in memory yet */
void semaphore_release(u64 address, u64 value, int is_one_word) {
  struct {
    u64 value, time;
  } report = { value, is_one_word ? 0 : gpu_ticks() };
  u32 size = is_one_word ? sizeof(u32) : sizeof report;
  if (!gpu_gl_hold_write(address, &report, size))
    gmem_write(address, &report, size);
}

void semaphore_reduce(u64 address, u32 op, u32 payload, int is_signed) {
  if (!gpu_gl_hold_reduce(address, op, payload, is_signed))
    gpu_sem_reduce(address, op, payload, is_signed);
}

/* INC goes back to 0 past the payload, and DEC goes from 0 to the payload */
void gpu_sem_reduce(u64 address, u32 op, u32 payload, int is_signed) {
  u32 v = gmem_r32(address);
  int is_less = is_signed ? (i32)v < (i32)payload : v < payload;
  switch (op) {
    case MHOST_SEMAPHORED_REDUCTION_MIN:
      v = is_less ? v : payload;
      break;
    case MHOST_SEMAPHORED_REDUCTION_MAX:
      v = is_less ? payload : v;
      break;
    case MHOST_SEMAPHORED_REDUCTION_XOR:
      v ^= payload;
      break;
    case MHOST_SEMAPHORED_REDUCTION_AND:
      v &= payload;
      break;
    case MHOST_SEMAPHORED_REDUCTION_OR:
      v |= payload;
      break;
    case MHOST_SEMAPHORED_REDUCTION_ADD:
      v += payload;
      break;
    case MHOST_SEMAPHORED_REDUCTION_INC:
      v = v >= payload ? 0 : v + 1;
      break;
    case MHOST_SEMAPHORED_REDUCTION_DEC:
      v = v == 0 || v > payload ? payload : v - 1;
      break;
  }
  gmem_w32(address, v);
}

/* ============================================================ counters */
/* the OpenGL renderer doesn't count samples or primitives, so these reports get an estimate, and their
   addresses go on a list. when the game makes a draw depend on one (render_condition.h) it draws anyway: an
   object that nobody sees costs some time, and one that's missing is a bug on the screen. the vulkan renderer
   has real counts (snxvk vk/query.c) and doesn't use this */
#define SAMPLES_PASSED 1000 /* for the game, anything but 0 is visible */
#define VERTICES_PER_DRAW 3

static u64 g_estimates[256]; /* addresses */
static u32 g_next_estimate;
static PMutex g_estimates_lock;

static u64* find_estimate(u64 address) {
  for (int i = 0; i < ARRAY_LEN(g_estimates); i++)
    if (g_estimates[i] == address)
      return &g_estimates[i];
  return NULL;
}

static void mark_estimate(u64 address, int is_estimate) {
  pm_lock(&g_estimates_lock);
  u64* known = find_estimate(address);
  if (known && !is_estimate)
    *known = 0;
  else if (!known && is_estimate && address)
    g_estimates[g_next_estimate++ % ARRAY_LEN(g_estimates)] = address;
  pm_unlock(&g_estimates_lock);
}

int gpu_report_is_estimate(u64 address) {
  pm_lock(&g_estimates_lock);
  int is_estimate = address && find_estimate(address);
  pm_unlock(&g_estimates_lock);
  return is_estimate;
}

static u64 counter_value(u32 counter) {
  switch (counter) {
    case M3D_SET_REPORT_SEMAPHORE_D_REPORT_NONE:
      return 0;
    case M3D_SET_REPORT_SEMAPHORE_D_REPORT_DA_VERTICES_GENERATED:
      return g_draws * VERTICES_PER_DRAW;
    case M3D_SET_REPORT_SEMAPHORE_D_REPORT_ZPASS_PIXEL_CNT:
    case M3D_SET_REPORT_SEMAPHORE_D_REPORT_ZPASS_PIXEL_CNT64:
    case M3D_SET_REPORT_SEMAPHORE_D_REPORT_TILED_ZPASS_PIXEL_CNT64:
      LOG_FIRST(1, "gpu: the game reads occlusion queries (counter %u)\n", counter);
  }
  return SAMPLES_PASSED;
}

/* ============================================================ SET_REPORT_SEMAPHORE */
#define ACQUIRE_TIMEOUT_NS 1000000000ull

/* the order of the 3D engine isn't the host's */
static u32 host_reduction(u32 op) {
  static const u8 ops[] = {
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_ADD] = MHOST_SEMAPHORED_REDUCTION_ADD,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_MIN] = MHOST_SEMAPHORED_REDUCTION_MIN,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_MAX] = MHOST_SEMAPHORED_REDUCTION_MAX,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_INC] = MHOST_SEMAPHORED_REDUCTION_INC,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_DEC] = MHOST_SEMAPHORED_REDUCTION_DEC,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_AND] = MHOST_SEMAPHORED_REDUCTION_AND,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_OR] = MHOST_SEMAPHORED_REDUCTION_OR,
    [M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP_RED_XOR] = MHOST_SEMAPHORED_REDUCTION_XOR,
  };
  return ops[op];
}

static void wait_equal(u64 address, u32 payload) {
  gpu_gl_before_syncwait();
  u64 end = plat_ns() + ACQUIRE_TIMEOUT_NS;
  u32 tries = 0;
  while (gmem_r32(address) != payload && plat_ns() < end)
    plat_backoff(&tries);
}

/* the compute engine has the same registers in the same place */
void report_semaphore(const u32* regs, u32 command) {
  u64 address = (u64)FIELD(M3D_SET_REPORT_SEMAPHORE_A_OFFSET_UPPER, regs[M3D_SET_REPORT_SEMAPHORE_A]) << 32 |
                regs[M3D_SET_REPORT_SEMAPHORE_B];
  u32 payload = regs[M3D_SET_REPORT_SEMAPHORE_C];
  u32 operation = FIELD(M3D_SET_REPORT_SEMAPHORE_D_OPERATION, command);
  u32 counter = FIELD(M3D_SET_REPORT_SEMAPHORE_D_REPORT, command);
  int is_one_word = FIELD(M3D_SET_REPORT_SEMAPHORE_D_STRUCTURE_SIZE, command) ==
                    M3D_SET_REPORT_SEMAPHORE_D_STRUCTURE_SIZE_ONE_WORD;
  LOG_FIRST(24, "gpu: report semaphore op %u at %llx payload %x (word %x, now %x)\n", operation,
            (unsigned long long)address, payload, command, gmem_r32(address));
  switch (operation) {
    case M3D_SET_REPORT_SEMAPHORE_D_OPERATION_RELEASE:
      if (FIELD(M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_ENABLE, command)) {
        semaphore_reduce(address, host_reduction(FIELD(M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_OP, command)),
                         payload,
                         FIELD(M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_FORMAT, command) ==
                             M3D_SET_REPORT_SEMAPHORE_D_REDUCTION_FORMAT_SIGNED_32);
        break;
      }
      mark_estimate(address, 0);
      semaphore_release(address, payload, is_one_word || FIELD(M3D_SET_REPORT_SEMAPHORE_D_RELEASE, command));
      break;
    case M3D_SET_REPORT_SEMAPHORE_D_OPERATION_ACQUIRE:
      wait_equal(address, payload);
      break;
    case M3D_SET_REPORT_SEMAPHORE_D_OPERATION_REPORT_ONLY:
      mark_estimate(address, counter != M3D_SET_REPORT_SEMAPHORE_D_REPORT_NONE);
      semaphore_release(address, counter_value(counter), is_one_word);
      break;
  }
}
