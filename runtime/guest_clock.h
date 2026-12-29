/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the time the game sees. it's real time, except in a smooth recording (F7): there it slows down when the pc
   can't keep up, so that every frame takes the same in the video. it never stops, so the game's timeouts
   still fire */
#ifndef SWR_GUEST_CLOCK_H
#define SWR_GUEST_CLOCK_H
#include "cpu.h"

extern volatile int g_slow_clock; /* it can run behind real time */
extern volatile int g_recording; /* F7 is recording */

u64 guest_ns(void); /* since the game started */
u64 game_start_ns(void); /* the plat_ns of that moment */
void slow_clock_set(int on);
#endif
