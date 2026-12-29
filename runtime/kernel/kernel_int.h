/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* shared between the kernel's own files. functions ending in _nl expect g_klock to be held */
#ifndef SWR_KERNEL_INT_H
#define SWR_KERNEL_INT_H
#include "rt.h"
#include "svc_numbers.h"

/* ==== handles.c */
KObj* h_get_nl(u32 h);

/* ==== wait.c */
void wake(KThread* t, int result);
int sleep_nl(KThread* t, i64 timeout); /* 1 woken, 0 timed out */
void kobj_signal_nl(KObj* o);
u32 wait_synchronization(KThread* t, u64 handles, u32 count, i64 timeout, u32* index);
void cancel_synchronization(KThread* t);
u32 event_reset(KEvent* e); /* the old signaled state */

/* the threads asleep on a mutex, a condition variable or an address */
void waitlist_add(KThread* t);
void waitlist_remove(KThread* t);
int waitlist_has(const KThread* t);
KThread* waitlist_best(int kind, u64 key);
int waitlist_count(int kind, u64 key);
KThread* waitlist_next_on_mutex(KThread* after); /* NULL starts from the first */

/* ==== mutex.c */
u32 arbitrate_lock(KThread* t, u32 owner, u64 addr, u32 tag);
u32 arbitrate_unlock(u64 addr);
u32 wait_process_wide_key_atomic(KThread* t, u64 mutex, u64 key, u32 tag, i64 timeout);
u32 signal_process_wide_key(u64 key, i32 count);

/* ==== address_arbiter.c */
u32 wait_for_address(KThread* t, u64 addr, u32 type, i32 value, i64 timeout);
u32 signal_to_address(KThread* t, u64 addr, u32 type, i32 value, i32 count);
void arbiter_log_dump(u64 addr);

/* ==== thread.c */
extern KThread* g_main;
int kthread_count(void);
KThread* kthread_at(int i); /* NULL past the end and for threads that exited */
void kthread_exit(KThread* t);

/* ==== svc_memory.c */
u32 query_memory(u64 info, u64 addr);
u32 map_memory(u64 dst, u64 src, u64 size);
u32 unmap_memory(u64 dst, u64 src, u64 size);
u32 map_shared_memory(u32 handle, u64 addr, u64 size, u32 perm);
u32 unmap_shared_memory(u32 handle, u64 addr, u64 size);
u32 create_transfer_memory(u64 addr, u64 size, u32 perm);
u32 map_physical_memory(u64 addr, u64 size);
u32 unmap_physical_memory(u64 addr, u64 size);
u64 physical_memory_mapped(void);

/* ==== get_info.c */
u32 get_info(u32 type, u64 subtype, u64* out);
u64 get_system_info(u32 type, u64 subtype);
u64 resource_limit_value(u32 which);
u64 resource_limit_current(u32 which);
int default_core(void);

/* ==== svc.c */
#define SVC_LOG_SHOWN 40
#define SVC_CALLERS_LOOKBACK 12
void svc_log_dump(int level); /* the last calls of every thread */
int svc_log_callers(u64* lr, int max); /* where the last few came from, newest first, no repeats */

/* ==== crash_report.c */
void break_report(CPU* c, u32 reason, u64 info, u64 size);

/* ==== guest_code.c */
const char* guest_symbol(u64 addr); /* " <name+offset>", or "" */
void guest_symbols_each(void (*fn)(const char* name, u64 addr));
void dump_unresolved_imports(void);
int guest_block(u64 addr, MemBlock* b); /* 0 when the memory there isn't committed */
int guest_callers(u64 fp, u64* lr, int max); /* return addresses along the frame chain */
int guest_call_target(u64 addr, u64* target); /* 0 when the instruction isn't a BL */
void log_code_around(u64 lr);
#define CODE_ROW_BYTES 0x40
void warn_code_rows(u64 from, u64 to);
#endif
