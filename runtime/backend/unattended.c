/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* options to run a game without anybody in front, for tests:
   press=HEX with press_at=MS and press_len=MS, or script=MS:HEX,MS:HEX,... hold buttons for a while
   frames=N or seconds=N close the game, and shot=PATH saves the last image */
#include "common.h"

static struct {
  int frames, seconds;
  char screenshot[1024], script[1024];
  u64 press, press_at, press_length; /* ms */
  u64 start;
} g_run = { .frames = -1, .press_length = 300 };

int unattended_option(const char* key, const char* value) {
  if (!strcmp(key, "frames"))
    g_run.frames = atoi(value);
  else if (!strcmp(key, "seconds"))
    g_run.seconds = atoi(value);
  else if (!strcmp(key, "shot"))
    snprintf(g_run.screenshot, sizeof g_run.screenshot, "%s", value);
  else if (!strcmp(key, "press"))
    g_run.press = strtoull(value, NULL, 16);
  else if (!strcmp(key, "press_at"))
    g_run.press_at = strtoull(value, NULL, 10);
  else if (!strcmp(key, "press_len"))
    g_run.press_length = strtoull(value, NULL, 10);
  else if (!strcmp(key, "script"))
    snprintf(g_run.script, sizeof g_run.script, "%s", value);
  else
    return 0;
  return 1;
}

void unattended_start(void) {
  g_run.start = plat_ns();
}

static u64 script_buttons(u64 now) {
  u64 buttons = 0;
  char* p = g_run.script;
  while (*p) {
    u64 at = strtoull(p, &p, 10);
    if (*p != ':')
      break;
    u64 mask = strtoull(p + 1, &p, 16);
    if (now >= at && now < at + g_run.press_length)
      buttons |= mask;
    if (*p == ',')
      p++;
  }
  return buttons;
}

u64 unattended_buttons(void) {
  u64 now = (plat_ns() - g_run.start) / 1000000;
  int is_pressed = now >= g_run.press_at && now < g_run.press_at + g_run.press_length;
  return (is_pressed ? g_run.press : 0) | script_buttons(now);
}

int unattended_is_over(void) {
  if (g_run.frames >= 0 && g_frames >= g_run.frames)
    return 1;
  return g_run.seconds && plat_ns() - g_run.start >= (u64)g_run.seconds * 1000000000;
}

const char* unattended_screenshot(void) {
  return g_run.screenshot[0] ? g_run.screenshot : NULL;
}
