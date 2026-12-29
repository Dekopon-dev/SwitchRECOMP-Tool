/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* GAME.hints: addresses that the game jumped to and the recompiler hadn't found, so they ran in the
   interpreter. the next recompilation reads the file and compiles them too */
#include "app.h"

static char g_path[1200];
static PMutex g_lock;
static u64* g_hints;
static int g_count, g_capacity, g_changed;

static void add(u64 pc) {
  if (g_count == g_capacity) {
    g_capacity = g_capacity ? g_capacity * 2 : 256;
    g_hints = realloc(g_hints, g_capacity * sizeof *g_hints);
  }
  g_hints[g_count++] = pc;
}

static int is_known(u64 pc) {
  for (int i = g_count - 1; i >= 0; i--) /* the last ones repeat the most */
    if (g_hints[i] == pc)
      return 1;
  return 0;
}

void hints_note(u64 pc) {
  pm_lock(&g_lock);
  if (!is_known(pc)) {
    add(pc);
    g_changed = 1;
    LOGV("interpreter: entering %llx (not recompiled)\n", (unsigned long long)pc);
  }
  pm_unlock(&g_lock);
}

void hints_save(void) {
  FILE* f = g_changed ? fopen(g_path, "w") : NULL;
  if (!f)
    return;
  pm_lock(&g_lock);
  for (int i = 0; i < g_count; i++)
    fprintf(f, "%llx\n", (unsigned long long)g_hints[i]);
  g_changed = 0;
  pm_unlock(&g_lock);
  fclose(f);
}

void hints_load(void) {
  char line[64];
  pm_init(&g_lock);
  snprintf(g_path, sizeof g_path, "%s%s.hints", g_exedir, g_exename);
  FILE* f = fopen(g_path, "r");
  if (!f)
    return;
  while (fgets(line, sizeof line, f)) {
    u64 pc = strtoull(line, NULL, 16);
    if (pc)
      add(pc);
  }
  fclose(f);
}
