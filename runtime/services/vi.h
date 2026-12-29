/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* between vi.c and buffer_queue.c */
#ifndef SWR_VI_H
#define SWR_VI_H
#include "services.h"

u32 display_width(void);
u32 display_height(void);

void buffer_queue_init(void);
void out_binder_driver(IpcCtx* c);
#endif
