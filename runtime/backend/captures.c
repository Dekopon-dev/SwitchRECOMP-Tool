/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the files that the function keys write to captures/ */
#include "common.h"
#include "gpu_gl.h"
#include <time.h>

void save_screenshot(void) {
  char path[64];
  time_t now = time(NULL);
  strftime(path, sizeof path, "captures/screenshot_%Y%m%d_%H%M%S", localtime(&now));
  plat_mkdir("captures");
  gpu_gl_screenshot(path);
}

/* the threads go to their own file and to the log, and the renderer writes a trace of the next frame */
void write_report(void) {
  plat_mkdir("captures");
  FILE* f = fopen("captures/threads.txt", "w");
  if (f) {
    g_log_redirect = f;
    kernel_dump_threads();
    g_log_redirect = NULL;
    fclose(f);
  }
  kernel_dump_threads();
  gpu_gl_dump_rts();
}
