/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* two things of the game's main.npdm that change its memory */
#include "app.h"
#include "executables.h"

static int read_npdm(NpdmHeader* h) {
  char path[1200];
  snprintf(path, sizeof path, "%sexefs/main.npdm", g_datadir);
  FILE* f = fopen(path, "rb");
  if (!f)
    return 0;
  int ok = fread(h, 1, sizeof *h, f) == sizeof *h && !memcmp(h->magic, NPDM_MAGIC, sizeof h->magic);
  fclose(f);
  return ok;
}

void npdm_read_address_space(void) {
  NpdmHeader h;
  if (!read_npdm(&h) || NPDM_PROCESS_ADDRESS_SPACE(h.flags0) != PROCESS_ADDRESS_SPACE_64BIT36)
    return;
  mem_layout_36bit();
  LOG("npdm: 36-bit address space (stack and TLS kept below 64 GB)\n");
}

/* newer SDKs only start their allocator of virtual memory when there's some */
void npdm_read_system_resource(void) {
  NpdmHeader h;
  if (read_npdm(&h))
    g_sysres_size = h.system_resource_size;
  LOG("npdm: system resource %.1f MB\n", (double)g_sysres_size / 1048576.0);
}
