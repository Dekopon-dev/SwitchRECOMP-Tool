/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* GAME.log, stderr and the end of the game when something can't go on */
#include "rt.h"

int g_verbose = 1;
volatile int g_exit_logged;
__thread FILE* g_log_redirect;
__thread void* tls_thread;

static FILE* g_file;

int log_is_open(void) {
  return g_file != NULL;
}

void log_path(char* out, size_t size) {
  snprintf(out, size, "%s%s.log", g_exedir, g_exename[0] ? g_exename : "switchrecomp");
}

/* the seconds since the first line go at the start of each one */
static void write_to_file(const char* text) {
  static u64 start;
  static int at_line_start = 1;
  u64 now = plat_ns();
  if (!start)
    start = now;
  if (!g_file) {
    char path[1300];
    log_path(path, sizeof path);
    g_file = fopen(path, "w");
  }
  if (!g_file)
    return;
  if (at_line_start)
    fprintf(g_file, "[%7.2f] ", (double)(now - start) / 1e9);
  fputs(text, g_file);
  fflush(g_file);
  size_t length = strlen(text);
  at_line_start = length && text[length - 1] == '\n';
}

void logf_(int level, const char* format, ...) {
  static PMutex lock;
  static int has_lock;
  char text[2048];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  if (g_log_redirect) {
    fputs(text, g_log_redirect);
    return;
  }
  if (!has_lock) {
    pm_init(&lock);
    has_lock = 1;
  }
  pm_lock(&lock);
  write_to_file(text);
  if (level <= 1 || g_verbose >= 2)
    fputs(text, stderr);
  pm_unlock(&lock);
}

void fatal(const char* format, ...) {
  char text[4096], message[4400];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  WARN("FATAL: %s\n", text);
  g_exit_logged = 1;
#if defined(_WIN32)
  snprintf(message, sizeof message, "%s", text);
#else
  snprintf(message, sizeof message, "%s\n\nDetails are in %s.log", text, g_exename);
#endif
  plat_error_box(message);
  fflush(NULL);
  _exit(1);
}
