/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* shared by the files of the x11 backend. wayland desktops run it through XWayland */
#ifndef SWR_BACKEND_X11_H
#define SWR_BACKEND_X11_H
#include "common.h"
#include <GL/glx.h>
#include <X11/Xlib.h>

extern Display* g_display;
extern Window g_window;

GLXFBConfig choose_fb_config(int depth_bits); /* NULL when there's none */

void game_controller_init(void);
void game_controller_poll(PadState* pad); /* adds it to what the keyboard does */
#endif
