/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the supervisor calls. every call has a small function that reads x0.. and leaves the results in x0.. */
#include "kernel_int.h"
#include "services/services.h"

#define APPLICATION_PROCESS_ID 0x51
#define PORT_NAME_MAX 12
#define DEBUG_STRING_MAX 4096

typedef void (*SvcFn)(CPU* c, KThread* t);

/* the thread behind the handle in the given register, or x0 says it isn't one */
static KThread* thread_arg(CPU* c, int reg) {
  KThread* t = (KThread*)h_get_type((u32)c->x[reg], KO_THREAD);
  if (!t)
    c->x[0] = SVC_RESULT_INVALID_HANDLE;
  return t;
}

static void return_ok(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = 0;
}

static void return_not_found(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = SVC_RESULT_NOT_FOUND;
}

static void return_session_closed(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = SVC_RESULT_SESSION_CLOSED;
}

/* ============================================================ memory */
static void set_heap_size(CPU* c, KThread* t) {
  (void)t;
  u64 size = c->x[1];
  if (!mem_heap_set(size) && size) {
    c->x[0] = SVC_RESULT_OUT_OF_MEMORY;
    return;
  }
  c->x[0] = 0;
  c->x[1] = HEAP_BASE;
}

static void set_memory_permission(CPU* c, KThread* t) {
  (void)t;
  mem_set_state(c->x[0], c->x[1], MEM_KEEP, (u32)c->x[2]);
  c->x[0] = 0;
}

static void set_memory_attribute(CPU* c, KThread* t) {
  (void)t;
  mem_set_attr(c->x[0], c->x[1], (u32)c->x[2], (u32)c->x[3]);
  c->x[0] = 0;
}

static void svc_map_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = map_memory(c->x[0], c->x[1], c->x[2]);
}

static void svc_unmap_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = unmap_memory(c->x[0], c->x[1], c->x[2]);
}

static void svc_query_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = query_memory(c->x[0], c->x[2]);
  c->x[1] = 0;
}

static void svc_map_shared_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = map_shared_memory((u32)c->x[0], c->x[1], c->x[2], (u32)c->x[3]);
}

static void svc_unmap_shared_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = unmap_shared_memory((u32)c->x[0], c->x[1], c->x[2]);
}

static void svc_create_transfer_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[1] = create_transfer_memory(c->x[1], c->x[2], (u32)c->x[3]);
  c->x[0] = 0;
}

static void svc_map_physical_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = map_physical_memory(c->x[0], c->x[1]);
}

static void svc_unmap_physical_memory(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = unmap_physical_memory(c->x[0], c->x[1]);
}

/* ============================================================ threads */
static void create_thread(CPU* c, KThread* t) {
  (void)t;
  u64 entry = c->x[1], arg = c->x[2], stack_top = c->x[3];
  int prio = (int)(u32)c->x[4], core = (int)(u32)c->x[5];
  if (core == IDEAL_CORE_USE_PROCESS_VALUE)
    core = default_core();
  KThread* n = kthread_create(entry, arg, stack_top, prio, core);
  u32 h = h_new(&n->o);
  c->x[0] = 0;
  c->x[1] = h;
  LOGV("CreateThread entry=%llx stack=%llx prio=%d core=%d -> %x\n", (unsigned long long)entry,
       (unsigned long long)stack_top, prio, core, h);
}

static void start_thread(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 0);
  if (!n)
    return;
  if (n->state == THREAD_CREATED)
    kthread_start(n);
  c->x[0] = 0;
}

static void exit_thread(CPU* c, KThread* t) {
  (void)c;
  kthread_exit(t);
}

static void sleep_thread(CPU* c, KThread* t) {
  i64 ns = (i64)c->x[0];
  t->sleep_lr = c->x[30];
  t->sleep_n++;
  memcpy(t->sleep_x, c->x, sizeof t->sleep_x);
  if (ns <= 0)
    plat_yield();
  else
    plat_sleep_ns(ns);
}

static void get_thread_priority(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 1);
  if (!n)
    return;
  c->x[0] = 0;
  c->x[1] = (u32)n->prio;
}

static void set_thread_priority(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 0);
  if (!n)
    return;
  n->prio = (int)(u32)c->x[1];
  c->x[0] = 0;
}

static void get_thread_core_mask(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 2);
  if (!n)
    return;
  c->x[0] = 0;
  c->x[1] = (u32)n->ideal;
  c->x[2] = n->affinity;
}

/* like on horizon, the thread moves when the mask leaves out the core it's on. games pin threads with
   IDEAL_CORE_DONT_CARE and one bit, then use GetCurrentProcessorNumber to pick per core data, so if every
   thread stays on core 0 they deadlock */
static void set_thread_core_mask(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 0);
  if (!n)
    return;
  int core = (int)(u32)c->x[1];
  u64 mask = c->x[2];
  if (core == IDEAL_CORE_USE_PROCESS_VALUE) {
    core = default_core();
    mask = 1ull << core;
  } else if (core == IDEAL_CORE_NO_UPDATE) {
    core = n->ideal;
  }
  if (mask)
    n->affinity = mask;
  n->ideal = core;
  if (core >= 0)
    n->core = core;
  else if (!(n->affinity >> n->core & 1))
    n->core = 63 - __builtin_clzll(n->affinity);
  c->x[0] = 0;
}

static void get_current_processor_number(CPU* c, KThread* t) {
  c->x[0] = (u32)(t ? t->core : 0);
}

static void get_thread_id(CPU* c, KThread* t) {
  KThread* n = (KThread*)h_get_type((u32)c->x[1], KO_THREAD);
  c->x[0] = 0;
  c->x[1] = (n ? n : t)->id;
}

/* ThreadContext of svcGetThreadContext3 */
typedef struct {
  u64 cpu_gprs[29], fp, lr, sp, pc;
  u32 psr, padding;
  u8 fpu_gprs[32][16];
  u32 fpcr, fpsr;
  u64 tpidr;
} GuestThreadContext;

static void get_thread_context3(CPU* c, KThread* t) {
  (void)t;
  u64 out = c->x[0];
  KThread* n = thread_arg(c, 1);
  if (!n)
    return;
  GuestThreadContext ctx = { .fp = n->cpu.x[29], .lr = n->cpu.x[30], .sp = n->cpu.x[31], .pc = n->cpu.pc };
  memcpy(ctx.cpu_gprs, n->cpu.x, sizeof ctx.cpu_gprs);
  memcpy(ctx.fpu_gprs, n->cpu.v, sizeof ctx.fpu_gprs);
  memcpy(GP(out), &ctx, sizeof ctx);
  c->x[0] = 0;
}

/* ============================================================ synchronization */
static void signal_event(CPU* c, KThread* t) {
  (void)t;
  KEvent* e = (KEvent*)h_get_type((u32)c->x[0], KO_EVENT);
  if (!e) {
    c->x[0] = SVC_RESULT_INVALID_HANDLE;
    return;
  }
  kevent_signal(e);
  c->x[0] = 0;
}

/* on anything that isn't an event (a process, a thread) there's nothing to clear */
static void clear_event(CPU* c, KThread* t) {
  (void)t;
  KObj* o = h_get((u32)c->x[0]);
  if (o && o->type == KO_EVENT)
    kevent_clear((KEvent*)o);
  c->x[0] = o ? 0 : SVC_RESULT_INVALID_HANDLE;
}

static void reset_signal(CPU* c, KThread* t) {
  (void)t;
  KObj* o = h_get((u32)c->x[0]);
  if (!o)
    c->x[0] = SVC_RESULT_INVALID_HANDLE;
  else
    c->x[0] = o->type == KO_EVENT && !event_reset((KEvent*)o) ? SVC_RESULT_INVALID_STATE : 0;
}

static void create_event(CPU* c, KThread* t) {
  (void)t;
  KEvent* e = kevent_new("user event");
  u32 write_handle = h_new(&e->o), read_handle = h_new(&e->o);
  c->x[0] = 0;
  c->x[1] = write_handle;
  c->x[2] = read_handle;
}

static void svc_wait_synchronization(CPU* c, KThread* t) {
  u32 index = 0;
  c->x[0] = wait_synchronization(t, c->x[1], (u32)c->x[2], (i64)c->x[3], &index);
  c->x[1] = index;
}

static void svc_cancel_synchronization(CPU* c, KThread* t) {
  (void)t;
  KThread* n = thread_arg(c, 0);
  if (!n)
    return;
  cancel_synchronization(n);
  c->x[0] = 0;
}

static void svc_arbitrate_lock(CPU* c, KThread* t) {
  c->x[0] = arbitrate_lock(t, (u32)c->x[0], c->x[1], (u32)c->x[2]);
}

static void svc_arbitrate_unlock(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = arbitrate_unlock(c->x[0]);
}

static void svc_wait_process_wide_key_atomic(CPU* c, KThread* t) {
  c->x[0] = wait_process_wide_key_atomic(t, c->x[0], c->x[1], (u32)c->x[2], (i64)c->x[3]);
}

static void svc_signal_process_wide_key(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = signal_process_wide_key(c->x[0], (i32)(u32)c->x[1]);
}

static void svc_wait_for_address(CPU* c, KThread* t) {
  c->x[0] = wait_for_address(t, c->x[0], (u32)c->x[1], (i32)(u32)c->x[2], (i64)c->x[3]);
}

static void svc_signal_to_address(CPU* c, KThread* t) {
  c->x[0] = signal_to_address(t, c->x[0], (u32)c->x[1], (i32)(u32)c->x[2], (i32)(u32)c->x[3]);
}

/* ============================================================ handles and sessions */
static void close_handle(CPU* c, KThread* t) {
  (void)t;
  u32 h = (u32)c->x[0];
  c->x[0] = h == CUR_THREAD_HANDLE || h == CUR_PROCESS_HANDLE ? 0 : (u32)h_close(h);
}

static void connect_to_named_port(CPU* c, KThread* t) {
  (void)t;
  char name[PORT_NAME_MAX + 1] = { 0 };
  memcpy(name, GP(c->x[1]), PORT_NAME_MAX);
  if (strcmp(name, "sm:")) {
    WARN("ConnectToNamedPort(%s) unknown\n", name);
    c->x[0] = SVC_RESULT_NOT_FOUND;
    return;
  }
  c->x[0] = 0;
  c->x[1] = session_new(svc_open("sm:"));
}

static void send_sync_request(CPU* c, KThread* t) {
  ipc_handle(t, (u32)c->x[0], t->tls);
}

static void send_sync_request_with_user_buffer(CPU* c, KThread* t) {
  ipc_handle(t, (u32)c->x[2], c->x[0]);
}

/* ============================================================ process */
static void exit_process(CPU* c, KThread* t) {
  (void)c;
  (void)t;
  process_exit(0);
}

static void get_process_id(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = 0;
  c->x[1] = APPLICATION_PROCESS_ID;
}

static void get_system_tick(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = c->rt->ticks();
}

static void svc_get_info(CPU* c, KThread* t) {
  (void)t;
  u64 value;
  c->x[0] = get_info((u32)c->x[1], c->x[3], &value);
  c->x[1] = value;
}

static void svc_get_system_info(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = 0;
  c->x[1] = get_system_info((u32)c->x[1], c->x[3]);
}

static void get_resource_limit_value(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = 0;
  c->x[1] = resource_limit_value((u32)c->x[2]);
}

static void get_resource_limit_current_value(CPU* c, KThread* t) {
  (void)t;
  c->x[0] = 0;
  c->x[1] = resource_limit_current((u32)c->x[2]);
}

static void output_debug_string(CPU* c, KThread* t) {
  (void)t;
  char text[DEBUG_STRING_MAX + 1];
  u64 n = c->x[1] < DEBUG_STRING_MAX ? c->x[1] : DEBUG_STRING_MAX;
  memcpy(text, GP(c->x[0]), n);
  text[n] = 0;
  LOG("[game] %s%s", text, n && text[n - 1] == '\n' ? "" : "\n");
  c->x[0] = 0;
}

static void break_process(CPU* c, KThread* t) {
  (void)t;
  u32 reason = (u32)c->x[0];
  if (reason & BREAK_REASON_NOTIFICATION_ONLY_FLAG) {
    LOGV("svcBreak (notice) %x\n", reason);
    c->x[0] = 0;
    return;
  }
  break_report(c, reason, c->x[1], c->x[2]);
  fatal("The game stopped (svcBreak). See the .log for details.");
}

/* ============================================================ dispatch */
static const SvcFn k_calls[] = {
  [SVC_SET_HEAP_SIZE] = set_heap_size,
  [SVC_SET_MEMORY_PERMISSION] = set_memory_permission,
  [SVC_SET_MEMORY_ATTRIBUTE] = set_memory_attribute,
  [SVC_MAP_MEMORY] = svc_map_memory,
  [SVC_UNMAP_MEMORY] = svc_unmap_memory,
  [SVC_QUERY_MEMORY] = svc_query_memory,
  [SVC_EXIT_PROCESS] = exit_process,
  [SVC_CREATE_THREAD] = create_thread,
  [SVC_START_THREAD] = start_thread,
  [SVC_EXIT_THREAD] = exit_thread,
  [SVC_SLEEP_THREAD] = sleep_thread,
  [SVC_GET_THREAD_PRIORITY] = get_thread_priority,
  [SVC_SET_THREAD_PRIORITY] = set_thread_priority,
  [SVC_GET_THREAD_CORE_MASK] = get_thread_core_mask,
  [SVC_SET_THREAD_CORE_MASK] = set_thread_core_mask,
  [SVC_GET_CURRENT_PROCESSOR_NUMBER] = get_current_processor_number,
  [SVC_SIGNAL_EVENT] = signal_event,
  [SVC_CLEAR_EVENT] = clear_event,
  [SVC_RESET_SIGNAL] = reset_signal,
  [SVC_MAP_SHARED_MEMORY] = svc_map_shared_memory,
  [SVC_UNMAP_SHARED_MEMORY] = svc_unmap_shared_memory,
  [SVC_CREATE_TRANSFER_MEMORY] = svc_create_transfer_memory,
  [SVC_CLOSE_HANDLE] = close_handle,
  [SVC_WAIT_SYNCHRONIZATION] = svc_wait_synchronization,
  [SVC_CANCEL_SYNCHRONIZATION] = svc_cancel_synchronization,
  [SVC_ARBITRATE_LOCK] = svc_arbitrate_lock,
  [SVC_ARBITRATE_UNLOCK] = svc_arbitrate_unlock,
  [SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC] = svc_wait_process_wide_key_atomic,
  [SVC_SIGNAL_PROCESS_WIDE_KEY] = svc_signal_process_wide_key,
  [SVC_GET_SYSTEM_TICK] = get_system_tick,
  [SVC_CONNECT_TO_NAMED_PORT] = connect_to_named_port,
  [SVC_SEND_SYNC_REQUEST] = send_sync_request,
  [SVC_SEND_SYNC_REQUEST_WITH_USER_BUFFER] = send_sync_request_with_user_buffer,
  [SVC_GET_PROCESS_ID] = get_process_id,
  [SVC_GET_THREAD_ID] = get_thread_id,
  [SVC_BREAK] = break_process,
  [SVC_OUTPUT_DEBUG_STRING] = output_debug_string,
  [SVC_GET_INFO] = svc_get_info,
  [SVC_FLUSH_ENTIRE_DATA_CACHE] = return_ok,
  [SVC_FLUSH_DATA_CACHE] = return_ok,
  [SVC_INVALIDATE_PROCESS_DATA_CACHE] = return_ok,
  [SVC_STORE_PROCESS_DATA_CACHE] = return_ok,
  [SVC_FLUSH_PROCESS_DATA_CACHE] = return_ok,
  [SVC_SYNCHRONIZE_PREEMPTION_STATE] = return_ok,
  [SVC_MAP_PHYSICAL_MEMORY] = svc_map_physical_memory,
  [SVC_UNMAP_PHYSICAL_MEMORY] = svc_unmap_physical_memory,
  [SVC_GET_DEBUG_FUTURE_THREAD_INFO] = return_not_found,
  [SVC_GET_LAST_THREAD_INFO] = return_not_found,
  [SVC_GET_RESOURCE_LIMIT_LIMIT_VALUE] = get_resource_limit_value,
  [SVC_GET_RESOURCE_LIMIT_PEAK_VALUE] = get_resource_limit_value,
  [SVC_GET_RESOURCE_LIMIT_CURRENT_VALUE] = get_resource_limit_current_value,
  [SVC_SET_THREAD_ACTIVITY] = return_ok,
  [SVC_GET_THREAD_CONTEXT3] = get_thread_context3,
  [SVC_WAIT_FOR_ADDRESS] = svc_wait_for_address,
  [SVC_SIGNAL_TO_ADDRESS] = svc_signal_to_address,
  [SVC_CREATE_EVENT] = create_event,
  [SVC_CREATE_CODE_MEMORY] = return_session_closed,
  [SVC_GET_SYSTEM_INFO] = svc_get_system_info,
};

static void call(CPU* c, KThread* t, u32 number) {
  SvcFn fn = number < sizeof k_calls / sizeof *k_calls ? k_calls[number] : NULL;
  if (fn) {
    fn(c, t);
    return;
  }
  WARN("SVC 0x%x not implemented (pc=%llx)\n", number, (unsigned long long)c->pc);
  c->x[0] = SVC_RESULT_SESSION_CLOSED;
}

/* ============================================================ call log */
typedef struct {
  u32 number, result;
  u64 lr, a[4], out1;
} SvcLogEntry;

#define SVC_LOG_LEN 64
static SvcLogEntry g_log[SVC_LOG_LEN];
static u32 g_log_n;

static void log_shared(const CPU* c, u32 number, const u64 args[4]) {
  /* these would fill the log on their own */
  if (number == SVC_GET_SYSTEM_TICK || number == SVC_SLEEP_THREAD ||
      number == SVC_GET_CURRENT_PROCESSOR_NUMBER)
    return;
  SvcLogEntry* e = &g_log[__atomic_fetch_add(&g_log_n, 1, __ATOMIC_RELAXED) % SVC_LOG_LEN];
  e->number = number;
  e->lr = c->x[30];
  memcpy(e->a, args, sizeof e->a);
  e->result = (u32)c->x[0];
  e->out1 = c->x[1];
}

static void log_own(KThread* t, const CPU* c, u32 number, const u64 args[4]) {
  u64 lr = c->x[30];
  SvcCall* last = &t->svc_hist[(t->svc_hist_n - 1) % SVC_HISTORY_LEN];
  if (t->svc_hist_n && last->imm == number && last->lr == lr) {
    last->n++;
  } else {
    last = &t->svc_hist[t->svc_hist_n++ % SVC_HISTORY_LEN];
    last->imm = number;
    last->lr = lr;
    last->n = 1;
    memcpy(last->a, args, sizeof last->a);
    /* the handle array of a wait lives on the caller's stack, so keep the first one now */
    last->h0 = number == SVC_WAIT_SYNCHRONIZATION && args[2] >= 1 && args[1] >= AS_BASE && args[1] < AS_SIZE
                   ? gr32(args[1])
                   : 0;
  }
  last->res = (u32)c->x[0];
}

static void warn_invalid_handle(const CPU* c, u32 number, const u64 args[4]) {
  static u32 times;
  if ((u32)c->x[0] != SVC_RESULT_INVALID_HANDLE || number == SVC_CLOSE_HANDLE)
    return;
  if (times++ < 20 || !(times & 0xFFFF))
    WARN("SVC 0x%x with invalid handle (args %llx %llx %llx) pc=%llx\n", number, (unsigned long long)args[0],
         (unsigned long long)args[1], (unsigned long long)args[2], (unsigned long long)c->pc);
}

void svc_log_dump(int level) {
  for (u32 n = g_log_n, i = n > SVC_LOG_SHOWN ? n - SVC_LOG_SHOWN : 0; i < n; i++) {
    const SvcLogEntry* e = &g_log[i % SVC_LOG_LEN];
    logf_(level, "    %02x %llx %llx %llx %llx -> %x %llx  lr=%llx\n", e->number, (unsigned long long)e->a[0],
          (unsigned long long)e->a[1], (unsigned long long)e->a[2], (unsigned long long)e->a[3], e->result,
          (unsigned long long)e->out1, (unsigned long long)e->lr);
  }
}

int svc_log_callers(u64* lr, int max) {
  int n = 0;
  for (u32 i = g_log_n; i > 0 && i + SVC_CALLERS_LOOKBACK > g_log_n && n < max; i--) {
    u64 caller = g_log[(i - 1) % SVC_LOG_LEN].lr;
    int seen = 0;
    for (int j = 0; j < n; j++)
      seen |= lr[j] == caller;
    if (!seen)
      lr[n++] = caller;
  }
  return n;
}

void swr_svc(CPU* c, u32 number) {
  KThread* t = kthread_cur();
  const u64 args[4] = { c->x[0], c->x[1], c->x[2], c->x[3] };
  call(c, t, number);
  if (t)
    log_own(t, c, number, args);
  log_shared(c, number, args);
  warn_invalid_handle(c, number, args);
}
