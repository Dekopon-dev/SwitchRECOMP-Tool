/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* guest threads (one host thread each) and the process they belong to */
#include "kernel_int.h"

#define MAX_THREADS 256
#define FIRST_THREAD_ID 0x50
#define HOST_STACK_SIZE ((size_t)64 << 20)
#define STACK_GUARD_SIZE GUEST_PAGE_SIZE

int g_exiting;
KThread* g_main;

static KThread* g_threads[MAX_THREADS]; /* never freed, exited ones stay in here */
static int g_nthreads;
static u64 g_next_tid = FIRST_THREAD_ID;

KThread* kthread_cur(void) {
  return (KThread*)tls_thread;
}

int kthread_count(void) {
  return g_nthreads;
}

KThread* kthread_at(int i) {
  if (i >= g_nthreads || !g_threads[i] || g_threads[i]->state == THREAD_EXITED)
    return NULL;
  return g_threads[i];
}

static int thread_has_exited(KObj* o) {
  return ((KThread*)o)->state == THREAD_EXITED;
}

static void keep_thread(KObj* o) {
  (void)o;
}

static u64 alloc_thread_local_region(void) {
  u64 a = kmem_alloc(GUEST_PAGE_SIZE, MS_TLS, PERM_RW);
  memset(GP(a), 0, GUEST_PAGE_SIZE);
  return a;
}

static void register_thread(KThread* t) {
  pm_lock(&g_klock);
  t->id = g_next_tid++;
  if (g_nthreads < MAX_THREADS)
    g_threads[g_nthreads++] = t;
  pm_unlock(&g_klock);
}

static void init_cpu(KThread* t) {
  CPU* c = &t->cpu;
  c->mem = g_mem;
  c->disp = g_disp;
  c->code_lo = g_code_lo;
  c->code_hi = g_code_hi;
  c->rt = &g_rtapi;
  c->thread = t;
  c->tpidrro = t->tls;
  c->x[0] = t->arg;
  c->x[31] = t->stack_top;
  c->pc = t->entry;
}

KThread* kthread_create(u64 entry, u64 arg, u64 stack_top, int prio, int core) {
  KThread* t = calloc(1, sizeof *t);
  t->o.type = KO_THREAD;
  t->o.is_signaled = thread_has_exited;
  t->o.destroy = keep_thread;
  t->o.name = "thread";
  t->entry = entry;
  t->arg = arg;
  t->stack_top = stack_top;
  t->prio = prio;
  t->core = core < 0 ? 0 : core;
  t->ideal = t->core;
  t->affinity = 1ull << t->core;
  t->tls = alloc_thread_local_region();
  pc_init(&t->cv);
  register_thread(t);
  init_cpu(t);
  return t;
}

void swr_fpcr_apply(CPU* c);

static void thread_body(void* p) {
  KThread* t = p;
  CPU* c = &t->cpu;
  tls_thread = t;
  __atomic_store_n(&t->host, plat_thread_self(), __ATOMIC_RELEASE);
  swr_fpcr_apply(c);
  LOGV("[thread %llu] starts at %llx\n", (unsigned long long)t->id, (unsigned long long)c->pc);
  for (;;) {
    if (UNLIKELY(c->pc == 0)) /* the entry function returned */
      kthread_exit(t);
    GuestFn f = swr_lookup(c, c->pc);
    f(c, c->pc);
  }
}

void kthread_start(KThread* t) {
  t->state = THREAD_RUNNING;
  if (plat_thread(thread_body, t, HOST_STACK_SIZE))
    fatal("could not create a system thread");
}

void kthread_exit(KThread* t) {
  pm_lock(&g_klock);
  t->state = THREAD_EXITED;
  kobj_signal_nl(&t->o);
  pm_unlock(&g_klock);
  plat_thread_forget(__atomic_exchange_n(&t->host, (void*)0, __ATOMIC_ACQ_REL));
  LOGV("[thread %llu] exits\n", (unsigned long long)t->id);
  plat_thread_exit();
}

/* ============================================================ process */
void kernel_init(void) {
  pm_init(&g_klock);
}

/* the main thread starts with x0 = 0 and its own handle in x1. its stack size comes from main.npdm */
void kernel_run_main(u64 entry, u64 stack_size, int prio, int core) {
  stack_size = GUEST_PAGE_ALIGN(stack_size);
  u64 stack =
      mem_find_free(STACK_BASE, STACK_BASE + STACK_SIZE, stack_size + 2 * STACK_GUARD_SIZE, GUEST_PAGE_SIZE) +
      STACK_GUARD_SIZE;
  mem_map(stack, stack_size, MS_STACK, PERM_RW);
  KThread* t = kthread_create(entry, 0, stack + stack_size, prio, core);
  t->is_main = 1;
  g_main = t;
  strcpy(t->name, "main");
  t->cpu.x[1] = h_new(&t->o);
  kthread_start(t);
}

void process_exit(int code) {
  g_exiting = 1;
  LOG("The game exited (code %d)\n", code);
  fflush(NULL);
  exit(code);
}
