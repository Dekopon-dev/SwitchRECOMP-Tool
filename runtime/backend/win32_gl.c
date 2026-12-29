/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the OpenGL contexts on windows: one for the thread that draws, and more that share its objects for the ones
   that compile shaders */
#include "win32.h"
#include <GL/gl.h>
#include <GL/wglext.h>

#define WORKER_CONTEXTS 3

static HGLRC g_context, g_worker_contexts[WORKER_CONTEXTS];

void gl_set_pixel_format(HDC dc) {
  PIXELFORMATDESCRIPTOR format = {
    .nSize = sizeof format,
    .nVersion = 1,
    .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
    .iPixelType = PFD_TYPE_RGBA,
    .cColorBits = 32,
    .cDepthBits = 24,
    .cStencilBits = 8,
    .iLayerType = PFD_MAIN_PLANE,
  };
  SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format);
}

static int create_contexts(PFNWGLCREATECONTEXTATTRIBSARBPROC create, int major, int minor) {
  const int wanted[] = { WGL_CONTEXT_MAJOR_VERSION_ARB,
                         major,
                         WGL_CONTEXT_MINOR_VERSION_ARB,
                         minor,
                         WGL_CONTEXT_PROFILE_MASK_ARB,
                         WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                         0 };
  g_context = create(g_window_dc, NULL, wanted);
  for (int i = 0; i < WORKER_CONTEXTS && g_context; i++)
    g_worker_contexts[i] = create(g_window_dc, g_context, wanted);
  return g_context != NULL;
}

/* the function that creates a context of a given version can only be asked for with another context active */
int backend_gl_create(void) {
  HGLRC first = wglCreateContext(g_window_dc);
  if (!first)
    return 0;
  wglMakeCurrent(g_window_dc, first);
  PFNWGLCREATECONTEXTATTRIBSARBPROC create = (void*)wglGetProcAddress("wglCreateContextAttribsARB");
  for (int minor = 6; minor >= 3 && create && !create_contexts(create, 4, minor); minor--)
    ;
  wglMakeCurrent(NULL, NULL);
  wglDeleteContext(first);
  if (!g_context)
    fatal("The graphics card does not support OpenGL 4.3.\nUpdate the GPU driver.");
  wglMakeCurrent(g_window_dc, g_context);
  PFNWGLSWAPINTERVALEXTPROC set_vsync = (void*)wglGetProcAddress("wglSwapIntervalEXT");
  if (set_vsync)
    set_vsync(g_opt_vsync != 0);
  return 1;
}

/* each thread that calls it takes the next one */
int backend_gl_worker_current(void) {
  static volatile int next;
  int i = __atomic_fetch_add(&next, 1, __ATOMIC_ACQ_REL);
  return i < WORKER_CONTEXTS && g_worker_contexts[i] && wglMakeCurrent(g_window_dc, g_worker_contexts[i]);
}

int backend_glq_ok(void) {
  return 1;
}

/* the functions of OpenGL 1.1 are in the dll. for them wglGetProcAddress gives NULL, 1, 2, 3 or -1, it
 * depends on the driver */
void* backend_gl_proc(const char* name) {
  static void* library;
  intptr_t function = (intptr_t)wglGetProcAddress(name);
  if (function > 3 || function < -1)
    return (void*)function;
  if (!library)
    library = plat_dl_open("opengl32.dll");
  return plat_dl_sym(library, name);
}

void backend_gl_swap(void) {
  SwapBuffers(g_window_dc);
}
