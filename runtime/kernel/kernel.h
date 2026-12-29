/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the HLE kernel as the rest of the runtime sees it */
#ifndef SWR_KERNEL_H
#define SWR_KERNEL_H
#include "guest_mem.h"
#include "results.h"

/* what an object in the handle table is */
enum {
  KO_EVENT = 1,
  KO_THREAD,
  KO_SESSION,
  KO_SHMEM = 5,
  KO_TMEM
};

typedef struct KThread KThread;
typedef struct KObj {
  int type;
  int refs;
  void (*destroy)(struct KObj*);
  int (*is_signaled)(struct KObj*); /* NULL: not something a thread can wait on */
  KThread** waiters;
  int nwait, capwait;
  const char* name;
} KObj;

typedef struct KEvent {
  KObj o;
  int signaled;
} KEvent;

enum {
  THREAD_CREATED,
  THREAD_RUNNING,
  THREAD_EXITED
};
/* what a thread is blocked on */
enum {
  WAIT_NONE,
  WAIT_OBJECTS,
  WAIT_MUTEX,
  WAIT_CONDVAR,
  WAIT_ADDRESS
};

/* one line of a thread's own svc history. the same call repeated from the same place only bumps the count */
typedef struct SvcCall {
  u32 imm, res, n, h0;
  u64 lr, a[4];
} SvcCall;

#define SVC_HISTORY_LEN 24

struct KThread {
  KObj o;
  CPU cpu;
  u64 id;
  int prio;
  int core; /* where it runs */
  int ideal; /* -1 when it has none */
  u64 affinity;
  u64 tls;
  u64 entry, arg, stack_top;
  int state;
  PCond cv;
  int woken, cancel;
  int wait_kind;
  u64 wait_addr, wait_key;
  u32 wait_tag;
  int wait_result;
  KThread* next_waiter;
  char name[32];
  const char* wait_name;
  i64 wait_timeout;
  int is_main;
  /* for threads.txt: catches SleepThread polling loops and shows the last SVCs */
  u64 sleep_lr, sleep_n, sleep_x[31];
  SvcCall svc_hist[SVC_HISTORY_LEN];
  u32 svc_hist_n;
  void* host; /* host thread handle, the stall dump samples where it runs */
};

typedef struct KShmem {
  KObj o;
  u64 size;
  u8* host;
  u64 gaddr; /* 0 while the game hasn't mapped it */
  u32 perm;
} KShmem;

typedef struct KTmem {
  KObj o;
  u64 addr, size;
  u32 perm;
} KTmem;

extern PMutex g_klock;
extern u64 g_title_id;
extern int g_exiting;

/* ==== handles */
u32 h_new(KObj* o); /* new handle, takes a ref */
KObj* h_get(u32 h); /* no ref taken */
KObj* h_get_type(u32 h, int type);
int h_close(u32 h);
void kobj_ref(KObj* o);
void kobj_unref(KObj* o);
void kobj_signal(KObj* o); /* wakes waiters */

/* ==== events and shared memory */
KEvent* kevent_new(const char* name);
void kevent_signal(KEvent* e);
void kevent_clear(KEvent* e);
KShmem* kshmem_new(u64 size, const char* name);
u8* kshmem_ptr(KShmem* s);

/* ==== threads */
KThread* kthread_cur(void);
KThread* kthread_create(u64 entry, u64 arg, u64 stack_top, int prio, int core);
void kthread_start(KThread* t);

/* ==== process */
void kernel_init(void);
void kernel_run_main(u64 entry, u64 stack_size, int prio, int core);
void swr_svc(CPU* c, u32 imm);
void process_exit(int code);
extern int g_mutex_recovery;    /* only for code built without the lock cmpxchg */
void kernel_mutex_recovery(void); /* once per frame */
void hle_install(void); /* native versions of a few SDK functions */

/* ==== memory the game is told it has. see get_info.c */
extern int g_opt_mem_gb; /* from the game's .ini, 0 = automatic */
extern int g_profile_mem_gb; /* from game_profiles.ini, 0 = no entry */
extern u64 g_sysres_size; /* SystemResourceSize of main.npdm */
u64 kernel_mem_total(void);
void mem_report(char* out, int n);

/* ==== reports for the .log and threads.txt */
void kernel_dump_regs(CPU* c);
void kernel_dump_threads(void);
void kernel_dump_threads_stall(void); /* the same plus where each running thread spins */
#endif
