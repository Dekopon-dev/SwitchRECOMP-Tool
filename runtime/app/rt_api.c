/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what the recompiled code calls in the runtime, g_rtapi */
#include "app.h"
#if defined(__x86_64__)
#include <pmmintrin.h>
#endif

#define COUNTER_TICKS_PER_NS 0.0192 /* cntfrq_el0 is 19.2 MHz */

static void stop_at(CPU* c, u64 pc) {
  c->pc = pc;
  kernel_dump_regs(c);
  hints_save();
}

static void undefined_instruction(CPU* c, u64 pc, u32 word) {
  WARN("\nUnsupported instruction %08x at %llx\n", word, (unsigned long long)pc);
  stop_at(c, pc);
  fatal("Unsupported instruction %08x at %llx", word, (unsigned long long)pc);
}

static void breakpoint(CPU* c, u64 pc, u32 number) {
  WARN("\nBRK #%u at %llx\n", number, (unsigned long long)pc);
  stop_at(c, pc);
  fatal("The game executed BRK at %llx", (unsigned long long)pc);
}

static u64 counter_ticks(void) {
  return (u64)((double)guest_ns() * COUNTER_TICKS_PER_NS);
}

/* ============================================================ rounding and denormals of the guest thread */
enum { /* FPCR, from the arm architecture manual */
  FPCR_RMODE_SHIFT = 22,
  FPCR_RMODE = 3 << FPCR_RMODE_SHIFT,
  FPCR_FZ = 1 << 24,
  FPCR_DN = 1 << 25,
  FPCR_AHP = 1 << 26,
};

void swr_fpcr_apply(CPU* c) {
#if defined(__aarch64__)
  u64 v = c->fpcr & (FPCR_RMODE | FPCR_FZ | FPCR_DN | FPCR_AHP);
  __asm__ __volatile__("msr fpcr, %0" ::"r"(v));
#elif defined(__x86_64__)
  static const u32 rounding[4] = { _MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO };
  u32 v = _mm_getcsr() & ~(_MM_ROUND_MASK | _MM_FLUSH_ZERO_MASK | _MM_DENORMALS_ZERO_MASK);
  v |= rounding[(c->fpcr & FPCR_RMODE) >> FPCR_RMODE_SHIFT];
  if (c->fpcr & FPCR_FZ)
    v |= _MM_FLUSH_ZERO_ON | _MM_DENORMALS_ZERO_ON;
  _mm_setcsr(v);
#else
  (void)c;
#endif
}

/* ============================================================ */
static void send_event(void) {
}

static void wait_for_event(CPU* c) {
  (void)c;
  plat_yield();
}

const RtAPI g_rtapi = { swr_svc,    undefined_instruction, hints_note, counter_ticks,
                        breakpoint, swr_fpcr_apply,        send_event, wait_for_event };
