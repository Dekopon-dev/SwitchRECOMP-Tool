/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* guest mutexes and condition variables. the mutex word lives in guest memory: the owner's handle, plus
   HANDLE_WAIT_MASK while others wait. the game only calls in here when there is something to wait for or
   somebody to wake */
#include "kernel_int.h"

#define MAX_HANDOVERS_PER_FRAME 64

static u32* guest_word(u64 addr) {
  return (u32*)GP(addr);
}

static u32 load_word(u64 addr) {
  return __atomic_load_n(guest_word(addr), __ATOMIC_SEQ_CST);
}

static void store_word(u64 addr, u32 v) {
  __atomic_store_n(guest_word(addr), v, __ATOMIC_SEQ_CST);
}

static int swap_word(u64 addr, u32 expected, u32 v) {
  return __atomic_compare_exchange_n(guest_word(addr), &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

/* the mutex word for a new owner: its handle, and the waiter bit when others stay queued */
static u32 owner_word(u32 tag, int others) {
  return tag | (others ? HANDLE_WAIT_MASK : 0);
}

static void start_wait_nl(KThread* t, int kind, u64 addr, u32 tag) {
  t->wait_kind = kind;
  t->wait_addr = addr;
  t->wait_tag = tag;
  t->woken = 0;
  waitlist_add(t);
}

static void wake_owner_nl(KThread* t) {
  waitlist_remove(t);
  t->wait_kind = WAIT_NONE;
  wake(t, 0);
}

static void unlock_nl(u64 addr) {
  KThread* next = waitlist_best(WAIT_MUTEX, addr);
  if (!next) {
    store_word(addr, 0);
    return;
  }
  store_word(addr, owner_word(next->wait_tag, waitlist_count(WAIT_MUTEX, addr) > 1));
  wake_owner_nl(next);
}

/* ============================================================ recovery */
/* on the console a mutex word only changes through the owner's exclusive store or through the kernel, and both
   are atomic against each other. code built by old runtimes did STXR with a compare-and-store that wasn't
   atomic against the kernel, so a guest store could leave a dead owner in the word or eat the waiter bit.
   cpu.h emits a real lock cmpxchg now, and all of this only runs for modules built before that (abi 1) */
int g_mutex_recovery;
static int g_recoveries;

static void log_recovery(const char* what, u64 addr, u32 word) {
  if (g_recoveries++ < 20 || !(g_recoveries & 1023))
    WARN("kernel: mutex %llx recovered (%s, word %x) [%d times]. recompile the game code to get rid of this\n",
         (unsigned long long)addr, what, word, g_recoveries);
}

/* dead: nobody owns it, the owner exited, or the owner is itself waiting on this mutex (or on a condition
   variable tied to it) */
static int owner_is_dead_nl(u32 word, u64 addr) {
  u32 handle = word & ~HANDLE_WAIT_MASK;
  if (!handle)
    return 1;
  if (handle == CUR_THREAD_HANDLE)
    return 0;
  KObj* o = h_get_nl(handle);
  if (!o || o->type != KO_THREAD)
    return 0; /* not a thread handle: never take a real lock */
  KThread* owner = (KThread*)o;
  if (owner->state == THREAD_EXITED)
    return 1;
  return (owner->wait_kind == WAIT_MUTEX || owner->wait_kind == WAIT_CONDVAR) && owner->wait_addr == addr &&
         waitlist_has(owner);
}

/* checks one sleeping thread's mutex. 1 when the mutex went to a new owner */
static int recover_nl(u64 addr) {
  u32 word = load_word(addr);
  if (owner_is_dead_nl(word, addr)) {
    KThread* next = waitlist_best(WAIT_MUTEX, addr);
    if (!swap_word(addr, word, owner_word(next->wait_tag, waitlist_count(WAIT_MUTEX, addr) > 1)))
      return 0;
    wake_owner_nl(next);
    log_recovery("dead owner, waiter asleep", addr, word);
    return 1;
  }
  if (!(word & HANDLE_WAIT_MASK) && swap_word(addr, word, word | HANDLE_WAIT_MASK))
    log_recovery("lost waiter bit", addr, word);
  return 0;
}

/* runs once per frame from the frontend loop, for threads already asleep on a mutex whose owner died or whose
   waiter bit got dropped after they went to sleep. one handover per pass, and a bound on the passes so a
   broken word can't stall the frame */
void kernel_mutex_recovery(void) {
  if (!g_mutex_recovery)
    return;
  pm_lock(&g_klock);
  for (int pass = 0; pass < MAX_HANDOVERS_PER_FRAME; pass++) {
    KThread* w = waitlist_next_on_mutex(NULL);
    while (w && !recover_nl(w->wait_addr))
      w = waitlist_next_on_mutex(w);
    if (!w)
      break;
  }
  pm_unlock(&g_klock);
}

/* ============================================================ mutex */
static u32 arbitrate_lock_nl(KThread* t, u32 owner, u64 addr, u32 tag) {
  u32 word = load_word(addr);
  if (word != (owner | HANDLE_WAIT_MASK))
    return 0; /* the owner already let go, the caller retries */
  if (g_mutex_recovery && owner_is_dead_nl(word, addr)) {
    /* the release got overwritten: hand the mutex to the caller, which rereads the word and retries */
    if (swap_word(addr, word, owner_word(tag, waitlist_count(WAIT_MUTEX, addr))))
      log_recovery("dead owner, on lock", addr, word);
    return 0;
  }
  start_wait_nl(t, WAIT_MUTEX, addr, tag);
  sleep_nl(t, -1);
  return t->wait_result;
}

u32 arbitrate_lock(KThread* t, u32 owner, u64 addr, u32 tag) {
  if (addr & 3)
    return SVC_RESULT_INVALID_ADDRESS;
  pm_lock(&g_klock);
  u32 r = arbitrate_lock_nl(t, owner, addr, tag);
  pm_unlock(&g_klock);
  return r;
}

u32 arbitrate_unlock(u64 addr) {
  if (addr & 3)
    return SVC_RESULT_INVALID_ADDRESS;
  pm_lock(&g_klock);
  unlock_nl(addr);
  pm_unlock(&g_klock);
  return 0;
}

/* ============================================================ condition variables */
/* the word at key tells the game whether anybody waits, so it can skip the signal call */
static void refresh_key_nl(u64 key) {
  if (!waitlist_count(WAIT_CONDVAR, key))
    store_word(key, 0);
}

static u32 wait_key_nl(KThread* t, u64 mutex, u64 key, u32 tag, i64 timeout) {
  unlock_nl(mutex);
  if (timeout == 0)
    return SVC_RESULT_TIMED_OUT;
  t->wait_key = key;
  start_wait_nl(t, WAIT_CONDVAR, mutex, tag);
  store_word(key, 1);
  if (sleep_nl(t, timeout))
    return t->wait_result;
  waitlist_remove(t);
  t->wait_kind = WAIT_NONE;
  refresh_key_nl(key);
  return SVC_RESULT_TIMED_OUT;
}

u32 wait_process_wide_key_atomic(KThread* t, u64 mutex, u64 key, u32 tag, i64 timeout) {
  pm_lock(&g_klock);
  u32 r = wait_key_nl(t, mutex, key, tag, timeout);
  pm_unlock(&g_klock);
  return r;
}

/* the woken thread has to own the mutex again before it returns: it gets a free one right here, otherwise it
   moves over to the mutex's own queue */
static void hand_mutex_to_nl(KThread* w) {
  u64 mutex = w->wait_addr;
  for (;;) {
    u32 word = load_word(mutex);
    if (word == 0) {
      if (swap_word(mutex, 0, w->wait_tag)) {
        w->wait_kind = WAIT_NONE;
        wake(w, 0);
        return;
      }
    } else if (swap_word(mutex, word, word | HANDLE_WAIT_MASK)) {
      w->wait_kind = WAIT_MUTEX;
      waitlist_add(w);
      return;
    }
  }
}

u32 signal_process_wide_key(u64 key, i32 count) {
  pm_lock(&g_klock);
  for (int n = 0; count <= 0 || n < count; n++) {
    KThread* w = waitlist_best(WAIT_CONDVAR, key);
    if (!w)
      break;
    waitlist_remove(w);
    hand_mutex_to_nl(w);
  }
  refresh_key_nl(key);
  pm_unlock(&g_klock);
  return 0;
}
