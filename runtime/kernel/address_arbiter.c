/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* WaitForAddress / SignalToAddress, and a log of the last calls per address for threads.txt */
#include "kernel_int.h"

/* ============================================================ call log */
typedef struct {
  u64 tid, lr;
  i64 arg;
  u32 type, res;
  i32 value, before, after;
  char op; /* w a wait starts, W it returns, S a signal */
  u8 waiters;
} ArbiterCall;

/* kept per address, so a thread that polls like crazy can't push the others out */
#define CALLS_PER_ADDRESS 8
#define LOGGED_ADDRESSES 4096
#define MAX_PROBES 16

typedef struct {
  u64 addr;
  u32 n;
  ArbiterCall calls[CALLS_PER_ADDRESS];
} ArbiterLog;

static ArbiterLog g_log[LOGGED_ADDRESSES];
static PMutex g_log_lock;

static u32 hash_address(u64 addr) {
  const u32 golden_ratio = 2654435761u; /* knuth's multiplicative hash */
  return (u32)((addr >> 2) * golden_ratio) & (LOGGED_ADDRESSES - 1);
}

static ArbiterLog* find_log(u64 addr) {
  u32 h = hash_address(addr);
  for (int i = 0; i < MAX_PROBES; i++) {
    ArbiterLog* s = &g_log[(h + i) & (LOGGED_ADDRESSES - 1)];
    if (s->addr == addr)
      return s;
    if (!s->addr)
      return NULL;
  }
  return NULL;
}

/* takes the first free slot, or the hash's own slot when the neighbourhood is full */
static ArbiterLog* find_or_add_log(u64 addr) {
  u32 h = hash_address(addr);
  ArbiterLog* s = NULL;
  for (int i = 0; i < MAX_PROBES; i++) {
    s = &g_log[(h + i) & (LOGGED_ADDRESSES - 1)];
    if (s->addr == addr)
      return s;
    if (!s->addr)
      break;
    s = NULL;
  }
  if (!s)
    s = &g_log[h];
  s->addr = addr;
  s->n = 0;
  return s;
}

static i32 word_or_zero(u64 addr) {
  return (addr & 3) ? 0 : (i32)gr32(addr);
}

static void log_call(const KThread* t, u64 addr, ArbiterCall call) {
  call.tid = t ? t->id : 0;
  call.lr = t ? t->cpu.x[30] : 0;
  pm_lock(&g_log_lock);
  ArbiterLog* s = find_or_add_log(addr);
  call.after = word_or_zero(addr);
  s->calls[s->n++ % CALLS_PER_ADDRESS] = call;
  pm_unlock(&g_log_lock);
}

void arbiter_log_dump(u64 addr) {
  pm_lock(&g_log_lock);
  ArbiterLog* s = find_log(addr);
  u32 n = s ? s->n : 0;
  LOG("  address %llx (now %x), %u arbiter calls (last 8):\n", (unsigned long long)addr, gr32(addr), n);
  for (u32 i = n > CALLS_PER_ADDRESS ? n - CALLS_PER_ADDRESS : 0; i < n; i++) {
    const ArbiterCall* r = &s->calls[i % CALLS_PER_ADDRESS];
    LOG("    %c thread %llu type %u value %d arg %lld -> %x  mem %d->%d waiters %u  lr=%llx\n", r->op,
        (unsigned long long)r->tid, r->type, r->value, (long long)r->arg, r->res, r->before, r->after,
        r->waiters, (unsigned long long)r->lr);
  }
  pm_unlock(&g_log_lock);
}

/* ============================================================ waiting */
/* whether the word lets the thread sleep. 0 means yes */
static u32 check_word_nl(i32* p, u32 type, i32 value) {
  i32 cur = __atomic_load_n(p, __ATOMIC_SEQ_CST);
  switch (type) {
    case ARBITRATION_WAIT_IF_LESS_THAN:
      return cur < value ? 0 : SVC_RESULT_INVALID_STATE;
    case ARBITRATION_DECREMENT_AND_WAIT_IF_LESS_THAN:
      while (cur < value)
        if (__atomic_compare_exchange_n(p, &cur, cur - 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
          return 0;
      return SVC_RESULT_INVALID_STATE;
    case ARBITRATION_WAIT_IF_EQUAL:
      return cur == value ? 0 : SVC_RESULT_INVALID_STATE;
    default:
      return SVC_RESULT_INVALID_ENUM_VALUE;
  }
}

static u32 wait_nl(KThread* t, u64 addr, u32 type, i32 value, i64 timeout) {
  u32 r = check_word_nl((i32*)GP(addr), type, value);
  if (r)
    return r;
  if (timeout == 0)
    return SVC_RESULT_TIMED_OUT;
  t->wait_kind = WAIT_ADDRESS;
  t->wait_addr = addr;
  t->woken = 0;
  waitlist_add(t);
  if (sleep_nl(t, timeout)) {
    r = t->wait_result;
  } else {
    waitlist_remove(t);
    r = SVC_RESULT_TIMED_OUT;
  }
  t->wait_kind = WAIT_NONE;
  return r;
}

u32 wait_for_address(KThread* t, u64 addr, u32 type, i32 value, i64 timeout) {
  ArbiterCall call = {
    .op = 'w', .type = type, .value = value, .arg = timeout, .before = word_or_zero(addr)
  };
  log_call(t, addr, call);
  u32 r = SVC_RESULT_INVALID_ADDRESS;
  if (!(addr & 3)) {
    pm_lock(&g_klock);
    r = wait_nl(t, addr, type, value, timeout);
    pm_unlock(&g_klock);
  }
  call.op = 'W';
  call.res = r;
  log_call(t, addr, call);
  return r;
}

/* ============================================================ signaling */
/* the word after a signal that depends on the waiters. nobody waiting: +1 (signaled). a count of 0 or less
   wakes everybody: -2. with a count: -1 (nobody waits) when that covers all of them, and the same value while
   some stay asleep, so the next signal comes back here and wakes them (auto clear LightEvents need this). one
   waiter has to give -1 too, newer SDK games (mario wonder) hang with +1 */
static i32 word_after_signal(i32 value, i32 count, int waiting) {
  if (waiting == 0)
    return value + 1;
  if (count <= 0)
    return value - 2;
  return waiting <= count ? value - 1 : value;
}

static u32 update_word_nl(u64 addr, u32 type, i32 value, i32 count) {
  i32* p = (i32*)GP(addr);
  i32 next;
  switch (type) {
    case SIGNAL_TYPE_SIGNAL:
      return 0;
    case SIGNAL_TYPE_SIGNAL_AND_INCREMENT_IF_EQUAL:
      next = value + 1;
      break;
    case SIGNAL_TYPE_SIGNAL_AND_MODIFY_BASED_ON_WAITING_THREAD_COUNT_IF_EQUAL:
      next = word_after_signal(value, count, waitlist_count(WAIT_ADDRESS, addr));
      break;
    default:
      return SVC_RESULT_INVALID_ENUM_VALUE;
  }
  int equal = next == value ? __atomic_load_n(p, __ATOMIC_SEQ_CST) == value
                            : __atomic_compare_exchange_n(p, &(i32){ value }, next, 0, __ATOMIC_SEQ_CST,
                                                          __ATOMIC_SEQ_CST);
  return equal ? 0 : SVC_RESULT_INVALID_STATE;
}

static void wake_waiters_nl(u64 addr, i32 count) {
  for (int n = 0; count <= 0 || n < count; n++) {
    KThread* w = waitlist_best(WAIT_ADDRESS, addr);
    if (!w)
      return;
    waitlist_remove(w);
    w->wait_kind = WAIT_NONE;
    wake(w, 0);
  }
}

static u32 signal_address(u64 addr, u32 type, i32 value, i32 count) {
  if (addr & 3)
    return SVC_RESULT_INVALID_ADDRESS;
  static int said[SIGNAL_TYPE_COUNT];
  if (type < SIGNAL_TYPE_COUNT && !said[type]) {
    said[type] = 1;
    LOG("kernel: SignalToAddress type %u in use\n", type);
  }
  pm_lock(&g_klock);
  u32 r = update_word_nl(addr, type, value, count);
  if (!r)
    wake_waiters_nl(addr, count);
  pm_unlock(&g_klock);
  return r;
}

u32 signal_to_address(KThread* t, u64 addr, u32 type, i32 value, i32 count) {
  pm_lock(&g_klock);
  int waiting = waitlist_count(WAIT_ADDRESS, addr);
  pm_unlock(&g_klock);
  ArbiterCall call = { .op = 'S', .type = type, .value = value, .arg = count, .before = word_or_zero(addr) };
  call.waiters = (u8)(waiting > 255 ? 255 : waiting);
  call.res = signal_address(addr, type, value, count);
  log_call(t, addr, call);
  return call.res;
}
