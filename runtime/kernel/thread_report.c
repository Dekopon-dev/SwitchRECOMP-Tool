/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* threads.txt: what every game thread is doing, for games that stop moving */
#include "kernel_int.h"
#include "gpu_gl.h"

#define STACK_SHOWN 10
#define VALUES_PER_ROW 8

static int readable(u64 a, MemBlock* b) {
  return a >= AS_BASE && a < AS_SIZE && guest_block(a, b) && (b->perm & PERM_R);
}

/* values from a, never past the end of its block: this dump also runs every 15 s on a healthy game */
static void log_values(u64 a, int count, const MemBlock* b, const char* row_start) {
  for (int i = 0; i < count && a + i * 8 + 8 <= b->addr + b->size; i++)
    LOG("%s%llx", i % VALUES_PER_ROW == 0 ? row_start : " ", (unsigned long long)gr64(a + i * 8));
  LOG("\n");
}

static void log_registers(const u64* x) {
  LOG("    regs:");
  for (int r = 0; r < 31; r++)
    LOG("%s x%d=%llx", r % 6 == 0 ? "\n     " : "", r, (unsigned long long)x[r]);
  LOG("\n");
}

/* ============================================================ one line per thread */
static void dump_thread(const KThread* t) {
  static const char* const kinds[] = { [WAIT_NONE] = "running/in svc",
                                       [WAIT_OBJECTS] = "objects",
                                       [WAIT_MUTEX] = "mutex",
                                       [WAIT_CONDVAR] = "condvar",
                                       [WAIT_ADDRESS] = "address" };
  int kind = t->wait_kind;
  LOG("thread %llu '%s' prio %d core %d: %s", (unsigned long long)t->id, t->name, t->prio, t->core,
      kinds[kind]);
  if (kind == WAIT_OBJECTS)
    LOG(" [%s%s]", t->wait_name ? t->wait_name : "?", t->wait_timeout < 0 ? "" : " with timeout");
  else if (kind != WAIT_NONE)
    LOG(" [addr %llx value %x]", (unsigned long long)t->wait_addr, gr32(t->wait_addr));
  LOG("  lr=%llx pc=%llx sp=%llx\n", (unsigned long long)t->cpu.x[30], (unsigned long long)t->cpu.pc,
      (unsigned long long)t->cpu.x[31]);
  u64 lr[STACK_SHOWN];
  int n = guest_callers(t->cpu.x[29], lr, STACK_SHOWN);
  LOG("    stack:");
  for (int i = 0; i < n; i++)
    LOG(" %llx", (unsigned long long)lr[i]);
  LOG("\n");
}

static const char* handle_name(u32 h) {
  KObj* o = h_get(h);
  if (!o)
    return "(closed)";
  return o->name ? o->name : "?";
}

/* with_targets also says what a wait waits on (a poll with timeout 0 that keeps timing out is waiting for an
   event nobody signals) and which session a request goes to */
static void dump_svc_history(const KThread* t, int with_targets) {
  for (u32 n = t->svc_hist_n, i = n > SVC_HISTORY_LEN ? n - SVC_HISTORY_LEN : 0; i < n; i++) {
    const SvcCall* s = &t->svc_hist[i % SVC_HISTORY_LEN];
    LOG(with_targets ? "      %x %llx %llx %llx %llx -> %x  x%u  lr=%llx"
                     : "      %02x %llx %llx %llx %llx -> %x  x%u  lr=%llx",
        s->imm, (unsigned long long)s->a[0], (unsigned long long)s->a[1], (unsigned long long)s->a[2],
        (unsigned long long)s->a[3], s->res, s->n, (unsigned long long)s->lr);
    if (with_targets && s->imm == SVC_WAIT_SYNCHRONIZATION && s->h0)
      LOG("  waits on: %x=%s", s->h0, handle_name(s->h0));
    if (with_targets && s->imm == SVC_SEND_SYNC_REQUEST)
      LOG("  session: %s", handle_name((u32)s->a[0]));
    LOG("\n");
  }
}

/* ============================================================ sampling */
/* a thread that runs without SVCs (spinning in game code) has no useful state, so this samples where its host
   thread really is: the game function it spins in and that function's code */
#define SAMPLES 64
#define SAMPLE_INTERVAL_NS 2000000
#define MAX_SAMPLED_THREADS 4
#define MAX_HOT_SPOTS 16
#define MAX_FUNCTION_SIZE 0x100000
#define HOST_GRANULARITY 0x3Full
#define HOT_CODE_WORDS 256

static struct {
  u64 lo, hi;
  char module[64];
} g_game_code; /* the host addresses of the recompiled code */

static void find_game_code(void) {
  if (g_game_code.hi)
    return;
  g_game_code.lo = ~0ull;
  for (u32 i = 0; i < g_mod->nentries; i++) {
    u64 f = (u64)(uintptr_t)g_mod->entry_fn[i];
    if (f < g_game_code.lo)
      g_game_code.lo = f;
    if (f > g_game_code.hi)
      g_game_code.hi = f;
  }
  u64 off;
  if (!plat_addr_module(g_game_code.lo, g_game_code.module, sizeof g_game_code.module, &off))
    g_game_code.module[0] = 0;
}

static int in_game_code(u64 host_pc) {
  find_game_code();
  if (host_pc < g_game_code.lo || host_pc > g_game_code.hi + MAX_FUNCTION_SIZE)
    return 0;
  char module[64];
  u64 off;
  return !g_game_code.module[0] ||
         (plat_addr_module(host_pc, module, sizeof module, &off) && !strcmp(module, g_game_code.module));
}

/* the game function a host address belongs to, and the offset into its recompiled code */
static int host_to_guest(u64 host_pc, u64* guest_fn, u64* off) {
  if (!g_mod || !g_mod->nentries || !in_game_code(host_pc))
    return 0;
  u64 best = 0;
  for (u32 i = 0; i < g_mod->nentries; i++) {
    u64 f = (u64)(uintptr_t)g_mod->entry_fn[i];
    if (f <= host_pc && f > best) {
      best = f;
      *guest_fn = g_mod->entry_addr[i];
    }
  }
  *off = host_pc - best;
  return best != 0;
}

typedef struct {
  u64 guest_fn; /* 0 when it's in the runtime or a system library, then module says which */
  u64 lo, hi;
  char module[48];
  int samples;
} HotSpot;

static HotSpot locate(u64 host_pc) {
  HotSpot s = { 0 };
  u64 off;
  if (!host_to_guest(host_pc, &s.guest_fn, &off)) {
    s.guest_fn = 0;
    if (!plat_addr_module(host_pc, s.module, sizeof s.module, &off)) {
      snprintf(s.module, sizeof s.module, "?");
      off = host_pc;
    }
    off &= ~HOST_GRANULARITY;
  }
  s.lo = s.hi = off;
  return s;
}

static int same_spot(const HotSpot* a, const HotSpot* b) {
  return a->guest_fn == b->guest_fn && !strcmp(a->module, b->module) && (!b->module[0] || a->lo == b->lo);
}

static void add_sample(HotSpot* spots, int* n, u64 host_pc) {
  HotSpot s = locate(host_pc);
  int i = 0;
  while (i < *n && !same_spot(&spots[i], &s))
    i++;
  if (i == MAX_HOT_SPOTS)
    return;
  if (i == *n)
    spots[(*n)++] = s;
  spots[i].samples++;
  if (s.lo < spots[i].lo)
    spots[i].lo = s.lo;
  if (s.hi > spots[i].hi)
    spots[i].hi = s.hi;
}

/* most samples first, ties in the order they showed up */
static void sort_spots(HotSpot* spots, int n) {
  for (int i = 1; i < n; i++) {
    HotSpot s = spots[i];
    int j = i;
    for (; j > 0 && spots[j - 1].samples < s.samples; j--)
      spots[j] = spots[j - 1];
    spots[j] = s;
  }
}

static void log_function_code(u64 fn) {
  MemBlock b;
  if (!guest_block(fn, &b) || !(b.perm & PERM_X))
    return;
  LOG("    code %llx:", (unsigned long long)fn);
  for (int i = 0; i < HOT_CODE_WORDS && fn + i * 4 < b.addr + b.size; i++)
    LOG("%s%08x", i % 16 == 0 ? "\n     " : " ", gr32(fn + i * 4));
  LOG("\n");
}

static int collect_samples(void* host_thread, u64* pcs) {
  int n = 0;
  for (int i = 0; i < SAMPLES; i++) {
    if (plat_thread_pc(host_thread, &pcs[n]))
      n++;
    plat_sleep_ns(SAMPLE_INTERVAL_NS);
  }
  return n;
}

static void sample_thread(KThread* t) {
  void* host_thread = __atomic_load_n(&t->host, __ATOMIC_ACQUIRE);
  u64 pcs[SAMPLES + 1];
  int n = host_thread ? collect_samples(host_thread, pcs) : 0;
  if (!n)
    return;
  HotSpot spots[MAX_HOT_SPOTS];
  int nspots = 0;
  for (int i = 0; i < n; i++)
    add_sample(spots, &nspots, pcs[i]);
  sort_spots(spots, nspots);

  LOG("    thread %llu: where it runs (%d samples, 2 ms apart):\n", (unsigned long long)t->id, n);
  u64 hottest = 0;
  for (int i = 0; i < nspots; i++) {
    const HotSpot* s = &spots[i];
    if (s->module[0]) {
      LOG("      %3d%%  %s+%llx\n", s->samples * 100 / n, s->module, (unsigned long long)s->lo);
      continue;
    }
    LOG("      %3d%%  game function %llx (recompiled code +%llx..+%llx)\n", s->samples * 100 / n,
        (unsigned long long)s->guest_fn, (unsigned long long)s->lo, (unsigned long long)s->hi);
    if (!hottest)
      hottest = s->guest_fn;
  }
  log_registers(t->cpu.x); /* as last stored, a tight loop may keep some in host registers */
  if (hottest)
    log_function_code(hottest);
}

static int is_running(const KThread* t) {
  return t && t->state == THREAD_RUNNING && t->wait_kind == WAIT_NONE;
}

static void sample_running_threads(void) {
  int sampled = 0;
  if (is_running(g_main)) {
    sample_thread(g_main);
    sampled++;
  }
  for (int i = 0; i < kthread_count() && sampled < MAX_SAMPLED_THREADS; i++) {
    KThread* t = kthread_at(i);
    if (t == g_main || !is_running(t))
      continue;
    sample_thread(t);
    sampled++;
  }
}

/* ============================================================ threads spinning on SleepThread */
#define FIRST_SAVED_REGISTER 19 /* x19 to x23: where a loop keeps the object it polls */
#define LAST_POLLED_REGISTER 23
#define LOOP_BYTES 0x80
#define LOOP_CALLERS 3

static void dump_register_targets(const u64* x) {
  for (int r = 0; r < 31; r++) {
    u64 a = x[r] & ~7ull;
    MemBlock b;
    if (!readable(a, &b))
      continue;
    LOG("    mem x%d [%llx]:", r, (unsigned long long)a);
    log_values(a, 8, &b, " ");
  }
}

/* one level of the pointers inside x19: the flag the loop waits for tends to live in a member object */
static void dump_members(u64 object, const MemBlock* b) {
  for (int i = 0; i < 12 && object + i * 8 + 8 <= b->addr + b->size; i++) {
    u64 member = gr64(object + i * 8) & ~7ull;
    MemBlock mb;
    if (!readable(member, &mb) || (mb.perm & PERM_X))
      continue;
    LOG("      [x19+%#x] -> %llx:", i * 8, (unsigned long long)member);
    log_values(member, 44, &mb, "\n        ");
  }
}

static void dump_polled_objects(const u64* x) {
  for (int r = FIRST_SAVED_REGISTER; r <= LAST_POLLED_REGISTER; r++) {
    u64 a = x[r] & ~7ull;
    MemBlock b;
    if (!readable(a, &b))
      continue;
    LOG("    obj x%d [%llx]:", r, (unsigned long long)a);
    log_values(a, 24, &b, "\n      ");
    if (r == FIRST_SAVED_REGISTER)
      dump_members(a, &b);
  }
}

static void dump_loop_callees(u64 lr) {
  MemBlock b;
  mem_query(lr, &b);
  if (b.state == MS_FREE || !(b.perm & PERM_X))
    return;
  for (u64 a = lr - LOOP_BYTES; a < lr; a += 4) {
    u64 target;
    if (a < b.addr || !guest_call_target(a, &target))
      continue;
    LOG("    loop calls %llx (from %llx)\n", (unsigned long long)target, (unsigned long long)a);
    log_code_around(target + 0x180);
  }
}

static void dump_callers_code(u64 fp, int max) {
  u64 lr[4];
  int n = guest_callers(fp, lr, max);
  for (int i = 0; i < n; i++)
    log_code_around(lr[i]);
}

static void dump_sleep_loop(const KThread* t) {
  LOG("thread %llu looping on SleepThread (%llu times) from lr=%llx\n", (unsigned long long)t->id,
      (unsigned long long)t->sleep_n, (unsigned long long)t->sleep_lr);
  log_registers(t->sleep_x);
  dump_register_targets(t->sleep_x);
  dump_polled_objects(t->sleep_x);
  LOG("    thread %llu own SVCs (oldest first):\n", (unsigned long long)t->id);
  dump_svc_history(t, 1);
  dump_loop_callees(t->sleep_lr & ~3ull);
  log_code_around(t->sleep_lr);
  dump_callers_code(t->cpu.x[29], LOOP_CALLERS);
}

static void dump_sleep_loops(void) {
  for (int i = 0; i < kthread_count(); i++) {
    const KThread* t = kthread_at(i);
    if (t && t->wait_kind == WAIT_NONE && t->sleep_n)
      dump_sleep_loop(t);
  }
  if (g_main)
    dump_callers_code(g_main->cpu.x[29], 4);
}

/* ============================================================ threads waiting on an address */
#define MAX_ADDRESSES 64
#define MEMORY_BEFORE 0x200
#define MEMORY_VALUES 72
#define NEAR_MAIN_WAIT 0x400
#define COMMON_CALL_SITE 3 /* more threads than this waiting at one place are a worker pool */
#define VIRTUALS_SHOWN 6
#define VIRTUAL_WORDS 64

static int waits_on_address(const KThread* t) {
  return t && t->wait_kind == WAIT_ADDRESS;
}

static int threads_waiting_from(u64 lr) {
  int n = 0;
  for (int i = 0; i < kthread_count(); i++) {
    const KThread* t = kthread_at(i);
    n += waits_on_address(t) && t->cpu.x[30] == lr;
  }
  return n;
}

/* main's wait, its neighbours, and unusual call sites */
static int is_interesting_wait(const KThread* t) {
  u64 a = t->wait_addr, main_addr = g_main && g_main->wait_kind == WAIT_ADDRESS ? g_main->wait_addr : 0;
  u64 distance = a > main_addr ? a - main_addr : main_addr - a;
  return t == g_main || (main_addr && distance < NEAR_MAIN_WAIT) ||
         threads_waiting_from(t->cpu.x[30]) <= COMMON_CALL_SITE;
}

static void dump_virtual_function(int index, u64 fn) {
  MemBlock b;
  mem_query(fn, &b);
  if (b.state == MS_FREE || !(b.perm & PERM_X) || (fn & 3))
    return;
  LOG("    vfunc %d %llx:", index, (unsigned long long)fn);
  for (int i = 0; i < VIRTUAL_WORDS && fn + i * 4 < b.addr + b.size; i++)
    LOG("%s%08x", i % 16 == 0 ? "\n     " : " ", gr32(fn + i * 4));
  LOG("\n");
}

/* read only memory whose first value points at code */
static int is_vtable(u64 v) {
  MemBlock b, fb;
  if ((v & 7) || !readable(v, &b) || (b.perm & PERM_X))
    return 0;
  mem_query(gr64(v), &fb);
  return fb.state != MS_FREE && (fb.perm & PERM_X);
}

/* the objects around the address: the code of their first virtual functions */
static void dump_nearby_objects(u64 from) {
  int shown = 0;
  for (int i = 0; i < MEMORY_VALUES && shown < 2; i++) {
    u64 v = gr64(from + i * 8);
    if (!is_vtable(v))
      continue;
    shown++;
    LOG("    vtable %llx (at %llx):", (unsigned long long)v, (unsigned long long)(from + i * 8));
    for (int k = 0; k < 8; k++)
      LOG(" %llx", (unsigned long long)gr64(v + k * 8));
    LOG("\n");
    for (int k = 0; k < VIRTUALS_SHOWN; k++)
      dump_virtual_function(k, gr64(v + k * 8));
  }
}

static void dump_waited_memory(const KThread* t) {
  u64 from = (t->wait_addr & ~7ull) - MEMORY_BEFORE;
  MemBlock b;
  int ok = guest_block(from, &b) && from >= b.addr;
  if (ok) {
    LOG("    mem [%llx]:", (unsigned long long)from);
    for (int i = 0; i < MEMORY_VALUES; i++)
      LOG("%s%llx", i % VALUES_PER_ROW == 0 ? "\n     " : " ", (unsigned long long)gr64(from + i * 8));
    LOG("\n");
  }
  log_code_around(t->cpu.x[30]);
  for (int i = 0; i < kthread_count(); i++) {
    const KThread* u = kthread_at(i);
    if (!waits_on_address(u) || u->wait_addr != t->wait_addr)
      continue;
    LOG("    thread %llu last SVCs:\n", (unsigned long long)u->id);
    dump_svc_history(u, 0);
  }
  if (ok)
    dump_nearby_objects(from);
}

static void dump_address_waits(void) {
  u64 seen[MAX_ADDRESSES];
  int n = 0;
  for (int i = 0; i < kthread_count() && n < MAX_ADDRESSES; i++) {
    const KThread* t = kthread_at(i);
    if (!waits_on_address(t))
      continue;
    int known = 0;
    for (int j = 0; j < n; j++)
      known |= seen[j] == t->wait_addr;
    if (known)
      continue;
    seen[n++] = t->wait_addr;
    arbiter_log_dump(t->wait_addr);
    if (is_interesting_wait(t))
      dump_waited_memory(t);
  }
}

/* ============================================================ the report */
static void dump_threads(int with_samples) {
  LOG("---- game thread state ----\n");
  for (int i = 0; i < kthread_count(); i++) {
    const KThread* t = kthread_at(i);
    if (t)
      dump_thread(t);
  }
  if (with_samples)
    sample_running_threads();
  dump_sleep_loops();
  dump_address_waits();
  LOG("  last SVCs:\n");
  svc_log_dump(1);
  LOG("  last IPCs:\n");
  ipc_log_dump(1);
  LOG("---------------------------------------\n");
  fflush(NULL);
}

void kernel_dump_threads(void) {
  dump_threads(0);
}

void kernel_dump_threads_stall(void) {
  gpu_gl_stall_report();
  dump_threads(1);
}
