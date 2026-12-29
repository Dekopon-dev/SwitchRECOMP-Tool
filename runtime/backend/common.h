/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what the backends have in common: the keyboard as a controller, screenshots, reports, and the options to
   run a game without anybody in front */
#ifndef SWR_BACKEND_COMMON_H
#define SWR_BACKEND_COMMON_H
#include "npad_buttons.h"
#include "rt.h"

/* ============================================================ input.c */
/* the keys of the sticks, above the buttons of the controller */
#define KEY_STICK_L_LEFT (1ull << 40)
#define KEY_STICK_L_UP (1ull << 41)
#define KEY_STICK_L_RIGHT (1ull << 42)
#define KEY_STICK_L_DOWN (1ull << 43)
#define KEY_STICK_R_LEFT (1ull << 44)
#define KEY_STICK_R_UP (1ull << 45)
#define KEY_STICK_R_RIGHT (1ull << 46)
#define KEY_STICK_R_DOWN (1ull << 47)

#define STICK_MAX 32767

/* key is a letter, a digit or a space */
u64 key_from_letter(int key);
PadState pad_from_keys(u64 keys);
/* a controller moves the sticks that the keyboard leaves at rest */
void pad_add_sticks(PadState* pad, i32 lx, i32 ly, i32 rx, i32 ry);

/* ============================================================ captures.c */
void save_screenshot(void); /* F3, captures/screenshot_DATE */
void write_report(void); /* F5 */

/* ============================================================ unattended.c */
int unattended_option(const char* key, const char* value); /* 1 when it's one of them */
void unattended_start(void);
u64 unattended_buttons(void); /* what's pressed now */
int unattended_is_over(void);
const char* unattended_screenshot(void); /* path= of the last image, NULL without one */
#endif
