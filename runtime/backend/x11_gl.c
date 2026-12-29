/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the OpenGL contexts on x11: one for the thread that draws, and more that share its objects for the ones
 * that compile shaders */
#include "x11.h"

#define WORKER_CONTEXTS 3

static GLXContext g_context, g_worker_contexts[WORKER_CONTEXTS];
static GLXFBConfig g_config;

GLXFBConfig choose_fb_config(int depth_bits) {
  const int wanted[] = { GLX_X_RENDERABLE,
                         True,
                         GLX_DRAWABLE_TYPE,
                         GLX_WINDOW_BIT,
                         GLX_RENDER_TYPE,
                         GLX_RGBA_BIT,
                         GLX_RED_SIZE,
                         8,
                         GLX_GREEN_SIZE,
                         8,
                         GLX_BLUE_SIZE,
                         8,
                         GLX_ALPHA_SIZE,
                         8,
                         GLX_DOUBLEBUFFER,
                         True,
                         depth_bits ? GLX_DEPTH_SIZE : None,
                         depth_bits,
                         None };
  int count = 0;
  GLXFBConfig* configs = glXChooseFBConfig(g_display, DefaultScreen(g_display), wanted, &count);
  GLXFBConfig best = configs && count ? configs[0] : NULL;
  if (configs)
    XFree(configs);
  return best;
}

/* xlib closes the program at the first error, and asking for a version that the driver doesn't have is one */
static int ignore_error(Display* display, XErrorEvent* error) {
  (void)display;
  (void)error;
  return 0;
}

static int create_contexts(PFNGLXCREATECONTEXTATTRIBSARBPROC create, int major, int minor) {
  const int wanted[] = { GLX_CONTEXT_MAJOR_VERSION_ARB,
                         major,
                         GLX_CONTEXT_MINOR_VERSION_ARB,
                         minor,
                         GLX_CONTEXT_PROFILE_MASK_ARB,
                         GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
                         None };
  g_context = create(g_display, g_config, NULL, True, wanted);
  XSync(g_display, False);
  if (!g_context)
    return 0;
  for (int i = 0; i < WORKER_CONTEXTS; i++)
    g_worker_contexts[i] = create(g_display, g_config, g_context, True, wanted);
  XSync(g_display, False);
  return 1;
}

static void set_vsync(int on) {
  PFNGLXSWAPINTERVALEXTPROC set_ext = backend_gl_proc("glXSwapIntervalEXT");
  PFNGLXSWAPINTERVALMESAPROC set_mesa = backend_gl_proc("glXSwapIntervalMESA");
  if (set_ext)
    set_ext(g_display, g_window, on);
  else if (set_mesa)
    set_mesa((unsigned)on);
}

int backend_gl_create(void) {
  PFNGLXCREATECONTEXTATTRIBSARBPROC create = backend_gl_proc("glXCreateContextAttribsARB");
  g_config = choose_fb_config(0);
  if (!g_config)
    return 0;
  XErrorHandler old_handler = XSetErrorHandler(ignore_error);
  for (int minor = 6; minor >= 3 && create && !create_contexts(create, 4, minor); minor--)
    ;
  XSetErrorHandler(old_handler);
  if (!g_context)
    fatal("The graphics driver does not support OpenGL 4.3.\nUpdate Mesa or the GPU driver.");
  glXMakeCurrent(g_display, g_window, g_context);
  set_vsync(g_opt_vsync != 0);
  return 1;
}

/* each thread that calls it takes the next one. they don't draw, but some drivers want a surface anyway */
int backend_gl_worker_current(void) {
  static volatile int next;
  static const int size[] = { GLX_PBUFFER_WIDTH, 4, GLX_PBUFFER_HEIGHT, 4, None };
  int i = __atomic_fetch_add(&next, 1, __ATOMIC_ACQ_REL);
  GLXContext context = i < WORKER_CONTEXTS ? g_worker_contexts[i] : NULL;
  if (!context)
    return 0;
  XErrorHandler old_handler = XSetErrorHandler(ignore_error);
  GLXPbuffer surface = glXCreatePbuffer(g_display, g_config, size);
  XSync(g_display, False);
  XSetErrorHandler(old_handler);
  if (surface && glXMakeContextCurrent(g_display, surface, surface, context))
    return 1;
  return glXMakeContextCurrent(g_display, None, None, context) != 0;
}

int backend_glq_ok(void) {
  return 1;
}

void* backend_gl_proc(const char* name) {
  return (void*)glXGetProcAddressARB((const GLubyte*)name);
}

void backend_gl_swap(void) {
  glXSwapBuffers(g_display, g_window);
}
