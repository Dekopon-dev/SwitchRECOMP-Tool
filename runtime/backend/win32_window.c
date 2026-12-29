/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the window on windows, its messages and the function keys. it has its own thread, so nothing in the game
 * stops it */
#include "gpu_gl.h"
#include "lsfg.h"
#include "snxvk_glue.h"
#include "win32.h"
#include <hidusage.h>
#include <mmsystem.h>
#include <process.h>

HWND g_window;
HDC g_window_dc;
volatile int g_window_width = 1280, g_window_height = 720;
int g_fullscreen;
volatile int g_rec_toggle;
static int g_start_fullscreen = 1;
static char g_title[256];
static volatile int g_wants_screenshot;

void backend_ini(const char* key, const char* value) {
  if (!strcmp(key, "fullscreen"))
    g_start_fullscreen = atoi(value);
  else if (!strcmp(key, "audio_slowdown"))
    g_opt_audio_slowdown = atoi(value) != 0;
  else if (!strcmp(key, "renderer"))
    snxvk_ini(value);
  else if (!strcmp(key, "vk_trace") || !strcmp(key, "vk_record_thread") || !strcmp(key, "vk_gpu_sync"))
    snxvk_ini_debug(key, value);
  else if (!input_option(key, value) && !lossless_option(key, value))
    unattended_option(key, value);
}

int video_has_gl(void) {
  return 1;
}

void win_fatal_box(const char* text) {
  MessageBoxA(g_window, text, "SwitchRecomp", MB_OK | MB_ICONERROR);
}

void backend_window_size(int* width, int* height) {
  *width = g_window_width;
  *height = g_window_height;
}

void video_present_rgba(const u32* pixels, int width, int height, int stride) {
  gpu_gl_present_cpu(pixels, width, height, stride);
}

void window_set_fullscreen(int on) {
  static WINDOWPLACEMENT before = { .length = sizeof before };
  DWORD style = GetWindowLong(g_window, GWL_STYLE);
  if (on == g_fullscreen)
    return;
  if (on) {
    MONITORINFO monitor = { .cbSize = sizeof monitor };
    if (GetWindowPlacement(g_window, &before) &&
        GetMonitorInfo(MonitorFromWindow(g_window, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
      const RECT* area = &monitor.rcMonitor;
      SetWindowLong(g_window, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
      SetWindowPos(g_window, HWND_TOP, area->left, area->top, area->right - area->left,
                   area->bottom - area->top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
  } else {
    SetWindowLong(g_window, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(g_window, &before);
    SetWindowPos(g_window, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  }
  ShowCursor(!on);
  g_fullscreen = on;
}

/* ============================================================ function keys */
static void quit(void) {
  g_quit = 1;
}

static void ask_screenshot(void) {
  g_wants_screenshot = 1;
}

static void toggle_fps_limit(void) {
  g_opt_fps = !g_opt_fps;
  SetWindowTextA(g_window, g_opt_fps ? "FPS limit: 60" : "FPS limit: unlimited");
  ini_set("fps_limit", g_opt_fps ? "1" : "0");
}

static void toggle_recording(void) {
  g_rec_toggle = 1;
}

static void ask_full_size_screenshot(void) {
  g_shot8_req = 1;
}

static void toggle_fullscreen(void) {
  window_set_fullscreen(!g_fullscreen);
}

static const struct {
  WPARAM key;
  void (*action)(void);
} g_function_keys[] = {
  { VK_ESCAPE, quit },
  { VK_F1, controls_show },
  { VK_F3, ask_screenshot },
  { VK_F4, toggle_fps_limit },
  { VK_F5, write_report },
  { VK_F7, toggle_recording },
  { VK_F8, ask_full_size_screenshot },
  { VK_F11, toggle_fullscreen },
};

static void on_key_down(WPARAM key, int is_repeat) {
  for (int i = 0; i < ARRAY_LEN(g_function_keys); i++) {
    if (g_function_keys[i].key != key)
      continue;
    if (!is_repeat)
      g_function_keys[i].action();
    return;
  }
  input_key(key, 1);
}

/* ============================================================ messages */
enum { /* from the thread that draws, the title belongs to the window's */
  MESSAGE_LSFG = WM_APP + 7,
  MESSAGE_RECORDING,
};

void backend_lsfg_state(int on, int multiplier) {
  if (g_window)
    PostMessageA(g_window, MESSAGE_LSFG, (WPARAM)on, multiplier);
}

void backend_rec_state(int on) {
  if (g_window)
    PostMessageA(g_window, MESSAGE_RECORDING, (WPARAM)on, 0);
}

static void set_title_mark(const char* format, ...) {
  char mark[80], title[sizeof g_title + sizeof mark];
  va_list args;
  va_start(args, format);
  vsnprintf(mark, sizeof mark, format, args);
  va_end(args);
  snprintf(title, sizeof title, "%s  |  %s", g_title, mark);
  SetWindowTextA(g_window, title);
}

static void log_power_change(WPARAM event) {
  if (event == PBT_APMSUSPEND)
    LOG("window: the PC is going to sleep\n");
  else if (event == PBT_APMRESUMEAUTOMATIC)
    LOG("window: the PC resumed from sleep\n");
}

static LRESULT CALLBACK on_message(HWND window, UINT message, WPARAM w, LPARAM l) {
  int is_repeat = (HIWORD(l) & KF_REPEAT) != 0; /* of a key that's held */
  switch (message) {
    case WM_CLOSE:
      LOG("window: closed by the user or the system\n");
      g_quit = 1;
      return 0;
    case WM_QUERYENDSESSION:
      LOG("window: Windows is logging off / shutting down\n");
      break;
    case WM_POWERBROADCAST:
      log_power_change(w);
      break;
    case WM_MOVE:
      mouse_confine();
      break;
    case WM_SIZE:
      mouse_confine();
      g_window_width = max(LOWORD(l), 1);
      g_window_height = max(HIWORD(l), 1);
      return 0;
    case WM_SETFOCUS:
      mouse_confine();
      return 0;
    case WM_KILLFOCUS:
      input_release_all();
      return 0;
    case WM_SYSKEYDOWN: /* with alt */
      if (w == VK_F4)
        break; /* closes the window */
      if (w != VK_RETURN)
        on_key_down(w, is_repeat);
      else if (!is_repeat)
        toggle_fullscreen();
      return 0;
    case WM_KEYDOWN:
      on_key_down(w, is_repeat);
      return 0;
    case WM_SYSKEYUP:
    case WM_KEYUP:
      input_key(w, 0);
      return 0;
    case WM_INPUT:
      input_mouse_moved((HRAWINPUT)l);
      break;
    case WM_SETCURSOR:
      if ((g_fullscreen || mouse_is_in_use()) && LOWORD(l) == HTCLIENT) {
        SetCursor(NULL);
        return TRUE;
      }
      break;
    case MESSAGE_LSFG:
      if (w)
        set_title_mark("LSFG ON x%d (frame generation)", (int)l);
      else
        set_title_mark("LSFG standby");
      return 0;
    case MESSAGE_RECORDING:
      set_title_mark("%s", w ? "RECORDING (F7 to stop)" : "Video saved in the recordings folder");
      return 0;
  }
  return DefWindowProcA(window, message, w, l);
}

/* ============================================================ the window and its thread */
static void create_window(void) {
  HINSTANCE instance = GetModuleHandle(NULL);
  HICON icon = LoadIcon(instance, MAKEINTRESOURCE(1)); /* the game's, from its .rc */
  WNDCLASSA class = { .style = CS_OWNDC,
                      .lpfnWndProc = on_message,
                      .hInstance = instance,
                      .hCursor = LoadCursor(NULL, IDC_ARROW),
                      .hIcon = icon ? icon : LoadIcon(NULL, IDI_APPLICATION),
                      .hbrBackground = GetStockObject(BLACK_BRUSH),
                      .lpszClassName = "SwitchRecompWnd" };
  RECT area = { 0, 0, g_window_width, g_window_height };
  RegisterClassA(&class);
  AdjustWindowRect(&area, WS_OVERLAPPEDWINDOW, FALSE);
  g_window = CreateWindowA(class.lpszClassName, g_title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT,
                           CW_USEDEFAULT, area.right - area.left, area.bottom - area.top, NULL, NULL,
                           instance, NULL);
  RAWINPUTDEVICE mouse = { HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_MOUSE, 0, g_window };
  RegisterRawInputDevices(&mouse, 1, sizeof mouse);
  g_window_dc = GetDC(g_window);
}

static void window_thread(void* ready) {
  MSG message;
  create_window();
  /* with a pixel format for OpenGL some drivers can't put a vulkan swapchain in the window */
  if (!g_snxvk_want)
    gl_set_pixel_format(g_window_dc);
  if (g_start_fullscreen)
    window_set_fullscreen(1);
  lossless_start();
  mouse_confine();
  SetEvent(ready);
  while (GetMessageA(&message, NULL, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageA(&message);
  }
  g_quit = 1;
}

static void open_window(void) {
  HANDLE ready = CreateEventA(NULL, TRUE, FALSE, NULL);
  _beginthread(window_thread, 1 << 20, ready);
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
}

/* with proton the driver is mesa, and its thread for the driver work has to be turned on from the launch
 * options */
static void log_proton_tip(void) {
  HMODULE ntdll = GetModuleHandleA("ntdll.dll");
  if (ntdll && GetProcAddress(ntdll, "wine_get_version"))
    LOG("Proton/Wine detected: for more FPS put   mesa_glthread=true %%command%%   in the game's Steam "
        "launch options (moves the OpenGL driver work to another core)\n");
}

/* when vulkan can't start, OpenGL takes the same window */
static void start_renderer(void) {
  if (g_snxvk_want && snxvk_start()) {
    strncat(g_title, "  |  Vulkan", sizeof g_title - strlen(g_title) - 1);
    SetWindowTextA(g_window, g_title);
    return;
  }
  if (g_snxvk_want)
    gl_set_pixel_format(g_window_dc);
  gpu_gl_start();
}

void video_init(const char* title) {
  snprintf(g_title, sizeof g_title, "%s - SwitchRecomp  (F1 help)", title);
  input_init();
  timeBeginPeriod(1);
  open_window();
  unattended_start();
  if (getenv("SWR_REC"))
    g_rec_toggle = 1;
  log_proton_tip();
  start_renderer();
}

void video_poll(void) {
  PadState pad;
  input_poll(&pad);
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
  gpu_gl_rec_finish();
  fflush(NULL);
  g_exit_logged = 1;
  ExitProcess(0);
}
