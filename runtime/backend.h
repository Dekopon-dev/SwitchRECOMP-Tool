/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the window, the input and the OpenGL context. each build has one of them from backend/: win32, x11 or
 * headless */
#ifndef SWR_BACKEND_H
#define SWR_BACKEND_H
#include "cpu.h"

void backend_ini(const char* key, const char* value);

void video_init(const char* title);
void video_poll(void); /* window events and input */
void frontend_frame(void); /* what goes once per frame of the window */
int video_has_gl(void);
#ifdef _WIN32
void win_fatal_box(const char* text); /* waits until the user closes it */
#endif
void video_present_rgba(const u32* pixels, int width, int height, int stride);

int backend_gl_create(void); /* context for the thread that calls it */
int backend_gl_worker_current(void); /* a shared one for a shader thread */
int backend_glq_ok(void); /* GL calls may go to another thread */
void* backend_gl_proc(const char* name);
void backend_gl_swap(void);
void backend_window_size(int* width, int* height);

#ifdef SWR_HAVE_SNXVK /* for the vulkan renderer, which draws on the same window */
void* backend_vk_loader(void);
const char* const* backend_vk_extensions(u32* count);
int backend_vk_surface(void* instance, u64* surface);
u32 backend_window_generation(void);
void backend_window_safe(int* x, int* y, int* width, int* height);
int backend_window_shown(void);
#endif

/* the marks in the title bar */
void backend_rec_state(int on);
void backend_lsfg_state(int on, int multiplier);
extern volatile int g_rec_toggle; /* F7 was pressed */
#endif
