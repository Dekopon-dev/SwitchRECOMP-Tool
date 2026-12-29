/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the pieces of the startup and the main loop */
#ifndef SWR_APP_H
#define SWR_APP_H
#include "rt.h"

/* game_profile.c */
void game_profile_load(void);
/* hints.c */
void hints_load(void);
void hints_note(u64 pc);
/* code_module.c: GAME_code.dll or .so. 0 ok */
int code_module_load(void);
void code_module_build_dispatch(void);
/* npdm.c */
void npdm_read_address_space(void);
void npdm_read_system_resource(void);
/* clock.c */
void clock_start(void);
void clock_frame(void);
int clock_vsync_due(void); /* called 60 times a second, 1 when it's time for a vsync of the game */
/* present.c */
void present_init(void);
/* watchdog.c, 60 times a second */
void watchdog_slow_clock(void); /* before the window's frame */
void watchdog_tick(int tick);
#endif
