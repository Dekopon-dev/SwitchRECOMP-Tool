/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the window on x11, its keys and its events */
#include "gpu_gl.h"
#include "x11.h"
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

Display* g_display;
Window g_window;
static volatile int g_width = 1280, g_height = 720;
static char g_title[256];
static Atom g_delete_window, g_state, g_state_fullscreen;
static Cursor g_no_cursor;
static int g_fullscreen, g_start_fullscreen = 1;
static u64 g_keys; /* the ones that are down */
static int g_wants_screenshot;

void backend_ini(const char* key, const char* value) {
  if (!strcmp(key, "fullscreen"))
    g_start_fullscreen = atoi(value);
  else
    unattended_option(key, value);
}

int video_has_gl(void) {
  return 1;
}

void backend_window_size(int* width, int* height) {
  *width = g_width;
  *height = g_height;
}

void video_present_rgba(const u32* pixels, int width, int height, int stride) {
  gpu_gl_present_cpu(pixels, width, height, stride);
}

/* ============================================================ window */
/* a message to the window manager, as the extended window manager hints say */
static void set_fullscreen(int on) {
  enum {
    NET_WM_STATE_REMOVE,
    NET_WM_STATE_ADD
  };
  enum {
    SOURCE_APPLICATION = 1
  };
  XEvent event = { .xclient = {
                       .type = ClientMessage, .window = g_window, .message_type = g_state, .format = 32 } };
  if (on == g_fullscreen)
    return;
  event.xclient.data.l[0] = on ? NET_WM_STATE_ADD : NET_WM_STATE_REMOVE;
  event.xclient.data.l[1] = (long)g_state_fullscreen;
  event.xclient.data.l[3] = SOURCE_APPLICATION;
  XSendEvent(g_display, DefaultRootWindow(g_display), False,
             SubstructureRedirectMask | SubstructureNotifyMask, &event);
  if (on)
    XDefineCursor(g_display, g_window, g_no_cursor);
  else
    XUndefineCursor(g_display, g_window);
  XFlush(g_display);
  g_fullscreen = on;
}

static Cursor create_no_cursor(void) {
  static char empty[8]; /* 8x8 pixels of one bit */
  XColor black = { 0 };
  Pixmap image = XCreateBitmapFromData(g_display, g_window, empty, 8, 8);
  Cursor cursor = XCreatePixmapCursor(g_display, image, image, &black, &black, 0, 0);
  XFreePixmap(g_display, image);
  return cursor;
}

static void create_window(void) {
  GLXFBConfig config = choose_fb_config(24);
  if (!config)
    fatal("The graphics driver has no OpenGL support for this display (GLX).");
  XVisualInfo* visual = glXGetVisualFromFBConfig(g_display, config);
  Window root = RootWindow(g_display, visual->screen);
  XSetWindowAttributes attributes = {
    .colormap = XCreateColormap(g_display, root, visual->visual, AllocNone),
    .background_pixel = BlackPixel(g_display, DefaultScreen(g_display)),
    .event_mask = KeyPressMask | KeyReleaseMask | StructureNotifyMask | FocusChangeMask,
  };
  g_window = XCreateWindow(g_display, root, 0, 0, g_width, g_height, 0, visual->depth, InputOutput,
                           visual->visual, CWColormap | CWEventMask | CWBackPixel, &attributes);
  XFree(visual);
  XClassHint class = { "switchrecomp", "SwitchRecomp" };
  XSetClassHint(g_display, g_window, &class);
  XStoreName(g_display, g_window, g_title);
}

static void show_window(void) {
  g_delete_window = XInternAtom(g_display, "WM_DELETE_WINDOW", False);
  g_state = XInternAtom(g_display, "_NET_WM_STATE", False);
  g_state_fullscreen = XInternAtom(g_display, "_NET_WM_STATE_FULLSCREEN", False);
  XSetWMProtocols(g_display, g_window, &g_delete_window, 1);
  g_no_cursor = create_no_cursor();
  /* or a key that's held sends a release before each repeat */
  XkbSetDetectableAutoRepeat(g_display, True, NULL);
  if (g_start_fullscreen) { /* the window manager reads the state when the window shows up */
    XChangeProperty(g_display, g_window, g_state, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)&g_state_fullscreen, 1);
    XDefineCursor(g_display, g_window, g_no_cursor);
    g_fullscreen = 1;
  }
  XMapWindow(g_display, g_window);
  XFlush(g_display);
}

void video_init(const char* title) {
  snprintf(g_title, sizeof g_title, "%s - SwitchRecomp  (F1 help)", title);
  XInitThreads();
  /* mesa's own thread for the driver work, so the one that draws has less to do */
  if (!getenv("SWR_NO_GLTHREAD"))
    setenv("mesa_glthread", "true", 0);
  g_display = XOpenDisplay(NULL);
  if (!g_display)
    fatal("No X11 display (DISPLAY is not set). Start the game from a desktop session.");
  create_window();
  show_window();
  game_controller_init();
  unattended_start();
  gpu_gl_start();
}

/* ============================================================ function keys */
static void quit(void) {
  g_quit = 1;
}

static void show_help(void) {
  static const char help[] =
      "SwitchRecomp - controls\n\n"
      "Controller: same as the Switch controller (buttons by position).\n\n"
      "Keyboard:\n"
      "  Arrows = D-Pad     W A S D = Left stick    I J K L = Right stick\n"
      "  X / Space = A    Z = B    C = X    V = Y\n"
      "  Q = L   E = R   1 = ZL   3 = ZR   Enter = +   Backspace = -\n\n"
      "F1 = this help   F3 = screenshot   F4 = FPS limit 60 / unlimited   F5 = diagnostic dump (trace)\n"
      "F8 = instant full-resolution screenshot (PNG in the captures folder)\n"
      "F11 / Alt+Enter = fullscreen   Esc = quit";
  LOG("%s\n", help);
  plat_message(help, 0, 0);
}

static void ask_screenshot(void) {
  g_wants_screenshot = 1;
}

static void toggle_fps_limit(void) {
  char title[300];
  g_opt_fps = !g_opt_fps;
  ini_set("fps_limit", g_opt_fps ? "1" : "0");
  snprintf(title, sizeof title, "%s  |  FPS limit: %s", g_title, g_opt_fps ? "60" : "unlimited");
  XStoreName(g_display, g_window, title);
  XFlush(g_display);
}

static void refuse_recording(void) {
  LOG("F7 video recording is only available on Windows\n");
}

static void ask_full_size_screenshot(void) {
  g_shot8_req = 1;
}

static void toggle_fullscreen(void) {
  set_fullscreen(!g_fullscreen);
}

static const struct {
  KeySym key;
  void (*action)(void);
} g_function_keys[] = {
  { XK_Escape, quit },
  { XK_F1, show_help },
  { XK_F3, ask_screenshot },
  { XK_F4, toggle_fps_limit },
  { XK_F5, write_report },
  { XK_F7, refuse_recording },
  { XK_F8, ask_full_size_screenshot },
  { XK_F11, toggle_fullscreen },
};

/* ============================================================ keys and events */
static u64 key_button(KeySym key) {
  switch (key) {
    case XK_Return:
    case XK_KP_Enter:
      return NPAD_BUTTON_PLUS;
    case XK_BackSpace:
      return NPAD_BUTTON_MINUS;
    case XK_Left:
      return NPAD_BUTTON_LEFT;
    case XK_Up:
      return NPAD_BUTTON_UP;
    case XK_Right:
      return NPAD_BUTTON_RIGHT;
    case XK_Down:
      return NPAD_BUTTON_DOWN;
  }
  if (key >= XK_a && key <= XK_z)
    return key_from_letter((int)(key - XK_a) + 'A');
  return key == XK_space || key == XK_1 || key == XK_3 ? key_from_letter((int)key) : 0;
}

static KeySym g_down[8]; /* to tell a press from its repeats */

static KeySym* find_down(KeySym key) {
  for (int i = 0; i < ARRAY_LEN(g_down); i++)
    if (g_down[i] == key)
      return &g_down[i];
  return NULL;
}

static int is_repeat(KeySym key) {
  if (find_down(key))
    return 1;
  KeySym* empty = find_down(NoSymbol);
  if (empty)
    *empty = key;
  return 0;
}

static void on_key_press(XKeyEvent* event) {
  KeySym key = XLookupKeysym(event, 0);
  int repeat = is_repeat(key);
  if (key == XK_Return && (event->state & Mod1Mask)) { /* alt */
    if (!repeat)
      toggle_fullscreen();
    return;
  }
  for (int i = 0; i < ARRAY_LEN(g_function_keys); i++) {
    if (g_function_keys[i].key != key)
      continue;
    if (!repeat)
      g_function_keys[i].action();
    return;
  }
  g_keys |= key_button(key);
}

static void on_key_release(XKeyEvent* event) {
  KeySym key = XLookupKeysym(event, 0);
  KeySym* down = find_down(key);
  if (down)
    *down = NoSymbol;
  g_keys &= ~key_button(key);
}

static void on_event(XEvent* event) {
  switch (event->type) {
    case KeyPress:
      on_key_press(&event->xkey);
      break;
    case KeyRelease:
      on_key_release(&event->xkey);
      break;
    case FocusOut:
      g_keys = 0;
      break;
    case ConfigureNotify:
      g_width = event->xconfigure.width > 0 ? event->xconfigure.width : 1;
      g_height = event->xconfigure.height > 0 ? event->xconfigure.height : 1;
      break;
    case ClientMessage:
      if ((Atom)event->xclient.data.l[0] == g_delete_window) {
        LOG("window: closed by the user\n");
        g_quit = 1;
      }
      break;
  }
}

void video_poll(void) {
  while (XPending(g_display)) {
    XEvent event;
    XNextEvent(g_display, &event);
    on_event(&event);
  }
  PadState pad = pad_from_keys(g_keys);
  game_controller_poll(&pad);
  g_pad.buttons = pad.buttons | unattended_buttons();
  g_pad.lx = pad.lx;
  g_pad.ly = pad.ly;
  g_pad.rx = pad.rx;
  g_pad.ry = pad.ry;
}

void frontend_frame(void) {
  if (g_wants_screenshot) {
    g_wants_screenshot = 0;
    save_screenshot();
  }
  if (!unattended_is_over())
    return;
  u64 hash = gpu_gl_screenshot(unattended_screenshot());
  fprintf(stderr, "\nframes=%d hash=%016llx\n", g_frames, (unsigned long long)hash);
  hints_save();
  fflush(NULL);
  _exit(0);
}
