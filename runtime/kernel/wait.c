/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* sleeping and waking guest threads, events, WaitSynchronization */
#include "kernel_int.h"

#define MAX_WAIT_HANDLES 64 /* ArgumentHandleCountMax */

void wake(KThread* t, int result) {
  t->woken = 1;
  t->wait_result = result;
  pc_signal(&t->cv);
}

int sleep_nl(KThread* t, i64 timeout) {
  if (timeout < 0) {
    while (!t->woken)
      pc_wait(&t->cv, &g_klock, -1);
    return 1;
  }
  u64 end = plat_ns() + (u64)timeout;
  while (!t->woken) {
    u64 now = plat_ns();
    if (now >= end)
      return 0;
    pc_wait(&t->cv, &g_klock, (i64)(end - now));
  }
  return 1;
}

/* ============================================================ threads asleep on a mutex, condvar or address
 */
static KThread* g_waiting; /* newest first */

void waitlist_add(KThread* t) {
  t->next_waiter = g_waiting;
  g_waiting = t;
}

void waitlist_remove(KThread* t) {
  for (KThread** p = &g_waiting; *p; p = &(*p)->next_waiter)
    if (*p == t) {
      *p = t->next_waiter;
      t->next_waiter = NULL;
      return;
    }
}

int waitlist_has(const KThread* t) {
  for (const KThread* w = g_waiting; w; w = w->next_waiter)
    if (w == t)
      return 1;
  return 0;
}

static int waits_for(const KThread* w, int kind, u64 key) {
  return w->wait_kind == kind && (kind == WAIT_CONDVAR ? w->wait_key : w->wait_addr) == key;
}

/* the best priority (lowest number) goes first, and the oldest of those: the list is newest first, so <= ends
   on the oldest */
KThread* waitlist_best(int kind, u64 key) {
  KThread* best = NULL;
  for (KThread* w = g_waiting; w; w = w->next_waiter)
    if (waits_for(w, kind, key) && (!best || w->prio <= best->prio))
      best = w;
  return best;
}

int waitlist_count(int kind, u64 key) {
  int n = 0;
  for (KThread* w = g_waiting; w; w = w->next_waiter)
    n += waits_for(w, kind, key);
  return n;
}

KThread* waitlist_next_on_mutex(KThread* after) {
  KThread* w = after ? after->next_waiter : g_waiting;
  while (w && w->wait_kind != WAIT_MUTEX)
    w = w->next_waiter;
  return w;
}

/* ============================================================ objects */
static void object_waiter_add(KObj* o, KThread* t) {
  if (o->nwait == o->capwait) {
    o->capwait = o->capwait ? o->capwait * 2 : 4;
    o->waiters = realloc(o->waiters, sizeof(KThread*) * o->capwait);
  }
  o->waiters[o->nwait++] = t;
}

static void object_waiter_remove(KObj* o, KThread* t) {
  for (int i = 0; i < o->nwait; i++)
    if (o->waiters[i] == t) {
      o->waiters[i] = o->waiters[--o->nwait];
      return;
    }
}

void kobj_signal_nl(KObj* o) {
  for (int i = 0; i < o->nwait; i++)
    wake(o->waiters[i], 0);
}

void kobj_signal(KObj* o) {
  pm_lock(&g_klock);
  kobj_signal_nl(o);
  pm_unlock(&g_klock);
}

static int event_is_signaled(KObj* o) {
  return ((KEvent*)o)->signaled;
}

static void event_destroy(KObj* o) {
  free(o->waiters);
  free(o);
}

KEvent* kevent_new(const char* name) {
  KEvent* e = calloc(1, sizeof *e);
  e->o.type = KO_EVENT;
  e->o.is_signaled = event_is_signaled;
  e->o.destroy = event_destroy;
  e->o.name = name;
  return e;
}

void kevent_signal(KEvent* e) {
  pm_lock(&g_klock);
  e->signaled = 1;
  kobj_signal_nl(&e->o);
  pm_unlock(&g_klock);
}

u32 event_reset(KEvent* e) {
  pm_lock(&g_klock);
  u32 was = e->signaled;
  e->signaled = 0;
  pm_unlock(&g_klock);
  return was;
}

void kevent_clear(KEvent* e) {
  event_reset(e);
}

/* ============================================================ WaitSynchronization */
static u32 lookup_objects_nl(const u32* handles, u32 count, KObj** objs) {
  for (u32 i = 0; i < count; i++) {
    objs[i] = h_get_nl(handles[i]);
    if (!objs[i]) {
      static u32 times;
      if (times++ < 20 || !(times & 0xFFFF))
        WARN("WaitSynchronization: invalid handle %x (%u times)\n", handles[i], times);
    }
    if (!objs[i] || !objs[i]->is_signaled)
      return SVC_RESULT_INVALID_HANDLE;
  }
  return 0;
}

static int take_cancel_nl(KThread* t) {
  int was = t->cancel;
  t->cancel = 0;
  return was;
}

/* a wait on no objects at all is a plain sleep that CancelSynchronization ends (nn::os MultiWait with only
   user objects) */
static void sleep_on_objects_nl(KThread* t, KObj** objs, u32 count, i64 left, i64 timeout) {
  t->woken = 0;
  t->wait_kind = WAIT_OBJECTS;
  t->wait_name = count ? objs[0]->name : "sleep";
  t->wait_timeout = timeout;
  for (u32 i = 0; i < count; i++)
    object_waiter_add(objs[i], t);
  sleep_nl(t, left);
  for (u32 i = 0; i < count; i++)
    object_waiter_remove(objs[i], t);
  t->wait_kind = WAIT_NONE;
}

static u32 wait_objects_nl(KThread* t, KObj** objs, u32 count, i64 timeout, u32* index) {
  if (take_cancel_nl(t))
    return SVC_RESULT_CANCELLED;
  u64 end = timeout < 0 ? 0 : plat_ns() + (u64)timeout;
  for (;;) {
    for (u32 i = 0; i < count; i++)
      if (objs[i]->is_signaled(objs[i])) {
        *index = i;
        return 0;
      }
    if (timeout == 0)
      return SVC_RESULT_TIMED_OUT;
    i64 left = -1;
    if (timeout > 0) {
      u64 now = plat_ns();
      if (now >= end)
        return SVC_RESULT_TIMED_OUT;
      left = (i64)(end - now);
    }
    sleep_on_objects_nl(t, objs, count, left, timeout);
    if (take_cancel_nl(t))
      return SVC_RESULT_CANCELLED;
  }
}

u32 wait_synchronization(KThread* t, u64 handles_addr, u32 count, i64 timeout, u32* index) {
  if (count > MAX_WAIT_HANDLES)
    return SVC_RESULT_OUT_OF_RANGE;
  KObj* objs[MAX_WAIT_HANDLES];
  u32 handles[MAX_WAIT_HANDLES];
  memcpy(handles, GP(handles_addr), count * sizeof *handles);
  pm_lock(&g_klock);
  u32 r = lookup_objects_nl(handles, count, objs);
  if (!r)
    r = wait_objects_nl(t, objs, count, timeout, index);
  pm_unlock(&g_klock);
  return r;
}

void cancel_synchronization(KThread* t) {
  pm_lock(&g_klock);
  if (t->wait_kind == WAIT_OBJECTS)
    wake(t, SVC_RESULT_CANCELLED);
  t->cancel = 1;
  pm_unlock(&g_klock);
}
