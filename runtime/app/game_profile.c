/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* game_profiles.ini, next to the exe: defaults for the games that need something else. it has a section per
   title id, like [0100F2C0115B6000], and this only knows what each key does */
#include "app.h"
#include "ini_line.h"
#include <ctype.h>

int g_profile_vp9_frame_cache;

static void set_value(const char* key, const char* value) {
  if (!strcmp(key, "memory_gb"))
    g_profile_mem_gb = atoi(value);
  else if (!strcmp(key, "vp9_frame_cache"))
    g_profile_vp9_frame_cache = atoi(value);
  else {
    if (strcmp(key, "name"))
      WARN("game profile: unknown key %s\n", key);
    return;
  }
  LOG("game profile: %s=%d\n", key, atoi(value));
}

void game_profile_load(void) {
  char path[1200], section[32], line[512];
  int here = 0, found = 0;
  snprintf(path, sizeof path, "%sgame_profiles.ini", g_exedir);
  snprintf(section, sizeof section, "[%016llX]", (unsigned long long)g_title_id);
  FILE* f = fopen(path, "r");
  if (!f) {
    LOG("game profiles: %s not found, no per-game defaults\n", path);
    return;
  }
  while (fgets(line, sizeof line, f)) {
    char *key = ini_trim(line), *value;
    if (*key == '[') {
      for (char* c = key; *c; c++)
        *c = (char)toupper((u8)*c);
      here = !strcmp(key, section);
      found |= here;
    } else if (here && ini_split(key, &value))
      set_value(key, value);
  }
  fclose(f);
  if (!found)
    LOG("game profile: no entry for %016llX, console defaults\n", (unsigned long long)g_title_id);
}
