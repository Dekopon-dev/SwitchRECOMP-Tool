/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* crashes on linux arrive as signals */
#define _GNU_SOURCE
#include "gpu_gl.h"
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

volatile int g_driver_recovered;
static __thread void* g_guard;

void plat_guard_enter(void* guard) {
  g_guard = guard;
}

void* plat_guard_get(void) {
  return g_guard;
}

static void* crash_pc(const ucontext_t* context) {
#if defined(__x86_64__)
  return (void*)context->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
  return (void*)context->uc_mcontext.pc;
#else
  (void)context;
  return NULL;
#endif
}

static void on_signal(int signal, siginfo_t* info, void* context) {
  plat_jmpbuf* guard = plat_guard_get();
  if (guard) {
    gpu_crash_note();
    plat_guard_enter(NULL);
    g_driver_recovered++;
    WARN("  (signal %d inside the video driver, recovered: only that effect is missing)\n", signal);
    siglongjmp(*guard, 1);
  }
  crash_report(crash_pc(context), info->si_addr, signal);
  _exit(1);
}

/* on a stack of its own, so a stack overflow can be reported too */
void plat_install_crash_handler(void) {
  static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE };
  static char stack[65536];
  stack_t alternate = { .ss_sp = stack, .ss_size = sizeof stack };
  struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO | SA_ONSTACK };
  sigaltstack(&alternate, NULL);
  for (int i = 0; i < ARRAY_LEN(signals); i++)
    sigaction(signals[i], &action, NULL);
}
