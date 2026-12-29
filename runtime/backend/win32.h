/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* shared by the files of the windows backend */
#ifndef SWR_BACKEND_WIN32_H
#define SWR_BACKEND_WIN32_H
#include "common.h"

/* ============================================================ win32_window.c */
extern HWND g_window;
extern HDC g_window_dc;
extern volatile int g_window_width, g_window_height;
extern int g_fullscreen;
void window_set_fullscreen(int on);

/* ============================================================ win32_input.c */
enum {
  MOUSE_INVERT_X = 1,
  MOUSE_INVERT_Y = 2
};
enum {
  MOUSE_SENSITIVITY_MIN = 10,
  MOUSE_SENSITIVITY_DEFAULT = 100,
  MOUSE_SENSITIVITY_MAX = 500
}; /* percent */

typedef struct {
  volatile LONG is_right_stick, invert, sensitivity;
} MouseOptions;
extern MouseOptions g_mouse;

void input_init(void);
int input_option(const char* key, const char* value); /* 1 when it's one of the mouse */
void input_key(WPARAM key, int is_down);
void input_release_all(void);
void input_mouse_moved(HRAWINPUT input);
void mouse_confine(void); /* keeps the cursor inside the window while it's a stick */
int mouse_is_in_use(void);
void input_poll(PadState* pad);

/* ============================================================ win32_controls.c, the F1 page */
extern int g_controls_open;
void controls_show(void);

/* ============================================================ win32_gl.c */
void gl_set_pixel_format(HDC dc);

/* ============================================================ win32_lossless.c */
int lossless_option(const char* key, const char* value);
void lossless_start(void);
#endif
