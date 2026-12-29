/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the F1 page: the keys, and the settings that can change while the game runs. it looks like the settings of
   the SwitchRecomp tool, a light page with the values in cyan and a frame on the chosen row. what changes
   goes to the game's .ini */
#include "audio.h"
#include "snxvk_glue.h"
#include "win32.h"

int g_controls_open;

/* ============================================================ settings */
typedef struct {
  const char* name;
  void (*get_value)(char* text, size_t size);
  void (*change)(int direction); /* -1 or 1 */
} Setting;

static void get_right_stick(char* text, size_t size) {
  snprintf(text, size, "%s", g_mouse.is_right_stick ? "Mouse" : "I J K L keys");
}

static void change_right_stick(int direction) {
  (void)direction;
  g_mouse.is_right_stick = !g_mouse.is_right_stick;
  ini_set("mouse_right_stick", g_mouse.is_right_stick ? "1" : "0");
}

static void get_mouse_direction(char* text, size_t size) {
  static const char* const names[] = { "Normal", "Left / right inverted", "Up / down inverted",
                                       "Both inverted" };
  snprintf(text, size, "%s", names[g_mouse.invert]);
}

static void change_mouse_direction(int direction) {
  char value[8];
  g_mouse.invert = (g_mouse.invert + direction) & (MOUSE_INVERT_X | MOUSE_INVERT_Y);
  snprintf(value, sizeof value, "%ld", g_mouse.invert);
  ini_set("mouse_invert", value);
}

static void get_mouse_sensitivity(char* text, size_t size) {
  LONG percent = g_mouse.sensitivity;
  snprintf(text, size, "%s%ld%%%s", percent > MOUSE_SENSITIVITY_MIN ? "<  " : "", percent,
           percent < MOUSE_SENSITIVITY_MAX ? "  >" : "");
}

static void set_mouse_sensitivity(LONG percent) {
  char value[8];
  g_mouse.sensitivity = min(max(percent, MOUSE_SENSITIVITY_MIN), MOUSE_SENSITIVITY_MAX);
  snprintf(value, sizeof value, "%.2f", g_mouse.sensitivity / 100.0);
  ini_set("mouse_sensitivity", value);
}

static void change_mouse_sensitivity(int direction) {
  set_mouse_sensitivity(g_mouse.sensitivity + direction * 10);
}

static void get_audio_slowdown(char* text, size_t size) {
  snprintf(text, size, "%s", g_opt_audio_slowdown ? "On" : "Off");
}

static void change_audio_slowdown(int direction) {
  (void)direction;
  g_opt_audio_slowdown = !g_opt_audio_slowdown;
  ini_set("audio_slowdown", g_opt_audio_slowdown ? "1" : "0");
}

static int g_wants_vulkan; /* what the page shows. it changes when the page closes */

static int renderer_changed(void) {
  return g_wants_vulkan != g_snxvk_on;
}

static void get_renderer(char* text, size_t size) {
  snprintf(text, size, "%s%s", g_wants_vulkan ? "Vulkan" : "OpenGL",
           renderer_changed() ? "  (restarts the game)" : "");
}

static void change_renderer(int direction) {
  (void)direction;
  g_wants_vulkan = !g_wants_vulkan;
  ini_set("renderer", g_wants_vulkan ? "vulkan_native" : "opengl");
}

static const Setting g_settings[] = {
  { "Right stick", get_right_stick, change_right_stick },
  { "Mouse direction", get_mouse_direction, change_mouse_direction },
  { "Mouse sensitivity", get_mouse_sensitivity, change_mouse_sensitivity },
  { "Smooth audio slowdown", get_audio_slowdown, change_audio_slowdown },
  { "Renderer", get_renderer, change_renderer },
};
#define SENSITIVITY_ROW 2
static int g_chosen;

/* ============================================================ the page */
enum {
  PAGE_WIDTH = 760,
  PAGE_HEIGHT = 680,
  LIST_Y = 84,
  ROW_HEIGHT = 46,
  ROW_X = 38,
  ROW_WIDTH = PAGE_WIDTH - 2 * ROW_X,
  KEYS_Y = LIST_Y + ARRAY_LEN(g_settings) * ROW_HEIGHT + 22,
  KEYS_LINE = 28,
  KEYS_X = 64,
  FUNCTION_KEYS_X = 410,
  BOTTOM_HEIGHT = 60,
};

#define COLOR_PAGE RGB(235, 235, 235)
#define COLOR_LABEL RGB(45, 45, 45)
#define COLOR_DIM RGB(130, 130, 130)
#define COLOR_VALUE RGB(8, 175, 200)
#define COLOR_LINE RGB(205, 205, 205)
#define COLOR_HINT RGB(255, 255, 255)

typedef struct {
  const char *left, *right;
} KeyRow;

static const KeyRow g_controller_keys[] = {
  { "D-Pad", "Arrows" },
  { "Left stick", "W A S D" },
  { "Right stick", "I J K L (or the mouse)" },
  { "A  B  X  Y", "X/Space  Z  C  V" },
  { "L  R  ZL  ZR", "Q  E  1  3" },
  { "+  -", "Enter  Backspace" },
  { "Controller", "Xbox (XInput) pad" },
};

static const KeyRow g_function_keys[] = {
  { "F1", "This page" },        { "F3", "Screenshot" },     { "F4", "FPS limit on/off" },
  { "F5", "Diagnostic trace" }, { "F7", "Record video" },   { "F8", "Full resolution capture" },
  { "F11", "Fullscreen" },      { "Esc", "Quit the game" },
};

typedef struct {
  HDC dc;
  HFONT title, normal, small, hint;
} Page;

static HFONT create_font(int height, int weight) {
  return CreateFontA(-height, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
}

static void fill_rect(const Page* page, int x, int y, int width, int height, COLORREF color) {
  RECT rect = { x, y, x + width, y + height };
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(page->dc, &rect, brush);
  DeleteObject(brush);
}

/* align is DT_LEFT, DT_CENTER or DT_RIGHT */
static void draw_text(const Page* page, HFONT font, const char* text, int x, int y, int width, int height,
                      UINT align, COLORREF color) {
  RECT rect = { x, y, x + width, y + height };
  SelectObject(page->dc, font);
  SetTextColor(page->dc, color);
  DrawTextA(page->dc, text, -1, &rect, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}

static void draw_settings(const Page* page) {
  for (int i = 0; i < ARRAY_LEN(g_settings); i++) {
    int y = LIST_Y + i * ROW_HEIGHT;
    char value[64];
    g_settings[i].get_value(value, sizeof value);
    if (i)
      fill_rect(page, 40, y, PAGE_WIDTH - 80, 1, COLOR_LINE);
    draw_text(page, page->normal, g_settings[i].name, 64, y, 360, ROW_HEIGHT, DT_LEFT, COLOR_LABEL);
    draw_text(page, page->normal, value, PAGE_WIDTH - 380, y, 316, ROW_HEIGHT, DT_RIGHT, COLOR_VALUE);
  }
  int y = LIST_Y + g_chosen * ROW_HEIGHT;
  HPEN pen = CreatePen(PS_SOLID, 4, COLOR_VALUE);
  SelectObject(page->dc, pen);
  SelectObject(page->dc, GetStockObject(NULL_BRUSH));
  RoundRect(page->dc, ROW_X, y - 1, ROW_X + ROW_WIDTH, y + ROW_HEIGHT + 2, 10, 10);
  DeleteObject(pen);
}

static void draw_keys(const Page* page) {
  draw_text(page, page->small, "KEYBOARD", KEYS_X, KEYS_Y, 300, 24, DT_LEFT, COLOR_DIM);
  draw_text(page, page->small, "KEYS", FUNCTION_KEYS_X, KEYS_Y, 300, 24, DT_LEFT, COLOR_DIM);
  for (int i = 0; i < ARRAY_LEN(g_controller_keys); i++) {
    int y = KEYS_Y + (i + 1) * KEYS_LINE;
    draw_text(page, page->small, g_controller_keys[i].left, KEYS_X, y, 120, KEYS_LINE, DT_LEFT, COLOR_LABEL);
    draw_text(page, page->small, g_controller_keys[i].right, 170, y, 220, KEYS_LINE, DT_LEFT, COLOR_VALUE);
  }
  for (int i = 0; i < ARRAY_LEN(g_function_keys); i++) {
    int y = KEYS_Y + (i + 1) * KEYS_LINE;
    draw_text(page, page->small, g_function_keys[i].left, FUNCTION_KEYS_X, y, 50, KEYS_LINE, DT_LEFT,
              COLOR_VALUE);
    draw_text(page, page->small, g_function_keys[i].right, 460, y, 260, KEYS_LINE, DT_LEFT, COLOR_LABEL);
  }
}

/* a dark circle with a letter and what the button does, up to the x of its right side. returns where the next
 * one ends */
static int draw_hint(const Page* page, int right, int y, const char* button, const char* action) {
  SIZE size;
  SelectObject(page->dc, page->normal);
  GetTextExtentPoint32A(page->dc, action, (int)strlen(action), &size);
  int x = right - size.cx, center = x - 24;
  draw_text(page, page->normal, action, x, y - 16, size.cx + 2, 32, DT_LEFT, COLOR_LABEL);
  HBRUSH brush = CreateSolidBrush(COLOR_LABEL);
  SelectObject(page->dc, brush);
  SelectObject(page->dc, GetStockObject(NULL_PEN));
  Ellipse(page->dc, center - 14, y - 14, center + 15, y + 15);
  DeleteObject(brush);
  draw_text(page, page->hint, button, center - 14, y - 15, 29, 29, DT_CENTER, COLOR_HINT);
  return center - 50;
}

static void draw_page(const Page* page) {
  fill_rect(page, 0, 0, PAGE_WIDTH, PAGE_HEIGHT, COLOR_PAGE);
  draw_text(page, page->title, "Controls", 40, 18, 500, 48, DT_LEFT, COLOR_LABEL);
  fill_rect(page, 20, 66, PAGE_WIDTH - 40, 1, COLOR_LABEL);
  draw_settings(page);
  draw_keys(page);
  int y = PAGE_HEIGHT - BOTTOM_HEIGHT;
  fill_rect(page, 30, y, PAGE_WIDTH - 60, 1, COLOR_LABEL);
  int next = draw_hint(page, PAGE_WIDTH - 40, y + BOTTOM_HEIGHT / 2, "A", "Change");
  draw_hint(page, next, y + BOTTOM_HEIGHT / 2, "B", "Back");
  draw_text(page, page->small, "Esc or F1: back to the game", 40, y + 14, 300, 32, DT_LEFT, COLOR_DIM);
}

static void paint(HWND window) {
  PAINTSTRUCT ps;
  HDC screen = BeginPaint(window, &ps);
  Page page = { .dc = CreateCompatibleDC(screen),
                .title = create_font(30, FW_NORMAL),
                .normal = create_font(21, FW_NORMAL),
                .small = create_font(17, FW_NORMAL),
                .hint = create_font(16, FW_SEMIBOLD) };
  HBITMAP bitmap = CreateCompatibleBitmap(screen, PAGE_WIDTH, PAGE_HEIGHT);
  HGDIOBJ old_bitmap = SelectObject(page.dc, bitmap);
  SetBkMode(page.dc, TRANSPARENT);
  draw_page(&page);
  BitBlt(screen, 0, 0, PAGE_WIDTH, PAGE_HEIGHT, page.dc, 0, 0, SRCCOPY);
  SelectObject(page.dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(page.dc);
  DeleteObject(page.title);
  DeleteObject(page.normal);
  DeleteObject(page.small);
  DeleteObject(page.hint);
  EndPaint(window, &ps);
}

/* ============================================================ keys and mouse */
/* both the arrows and the keys that the game uses */
static void on_key(HWND window, WPARAM key) {
  switch (key) {
    case VK_ESCAPE:
    case VK_F1:
    case VK_BACK:
    case 'Z':
      DestroyWindow(window);
      return;
    case VK_UP:
    case 'W':
      g_chosen = max(g_chosen - 1, 0);
      break;
    case VK_DOWN:
    case 'S':
      g_chosen = min(g_chosen + 1, ARRAY_LEN(g_settings) - 1);
      break;
    case VK_LEFT:
    case 'A':
      g_settings[g_chosen].change(-1);
      break;
    case VK_RIGHT:
    case 'D':
    case VK_RETURN:
    case VK_SPACE:
    case 'X':
      g_settings[g_chosen].change(1);
      break;
    case 'R':
      if (g_chosen == SENSITIVITY_ROW)
        set_mouse_sensitivity(MOUSE_SENSITIVITY_DEFAULT);
      break;
  }
  InvalidateRect(window, NULL, FALSE);
}

static int row_at(int x, int y) {
  int row = (y - LIST_Y) / ROW_HEIGHT;
  return y >= LIST_Y && row < ARRAY_LEN(g_settings) && x >= ROW_X && x < ROW_X + ROW_WIDTH ? row : -1;
}

static void on_mouse(HWND window, UINT message, int x, int y) {
  int row = row_at(x, y), is_click = message != WM_MOUSEMOVE;
  if (row < 0) {
    if (message == WM_LBUTTONDOWN && y > PAGE_HEIGHT - BOTTOM_HEIGHT)
      DestroyWindow(window);
    return;
  }
  if (row == g_chosen && !is_click)
    return;
  g_chosen = row;
  if (is_click) {
    int is_left_half = row == SENSITIVITY_ROW && x < PAGE_WIDTH / 2;
    g_settings[row].change(message == WM_RBUTTONDOWN || is_left_half ? -1 : 1);
  }
  InvalidateRect(window, NULL, FALSE);
}

static LRESULT CALLBACK on_message(HWND window, UINT message, WPARAM w, LPARAM l) {
  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      paint(window);
      return 0;
    case WM_KEYDOWN:
      on_key(window, w);
      return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
      on_mouse(window, message, (short)LOWORD(l), (short)HIWORD(l));
      return 0;
    case WM_CLOSE:
      DestroyWindow(window);
      return 0;
  }
  return DefWindowProcA(window, message, w, l);
}

/* ============================================================ the window */
/* a game's textures and shaders belong to the renderer that made them, so to change it the game starts again
 */
static void restart_game(void) {
  STARTUPINFOA startup = { .cb = sizeof startup };
  PROCESS_INFORMATION process;
  ini_poll();
  hints_save();
  snxvk_exit();
  LOG("renderer changed in F1: restarting the game\n");
  fflush(NULL);
  if (CreateProcessA(NULL, GetCommandLineA(), NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    g_exit_logged = 1;
    ExitProcess(0);
  }
  MessageBoxA(g_window,
              "The renderer is saved in the game's .ini. Close the game and open it again to use it.",
              "SwitchRecomp", MB_OK | MB_ICONINFORMATION);
}

static HWND create_page(void) {
  WNDCLASSA class = { .lpfnWndProc = on_message,
                      .hInstance = GetModuleHandle(NULL),
                      .hCursor = LoadCursor(NULL, IDC_ARROW),
                      .lpszClassName = "SwitchRecompControls" };
  RECT game, page = { 0, 0, PAGE_WIDTH, PAGE_HEIGHT };
  RegisterClassA(&class);
  GetWindowRect(g_window, &game);
  AdjustWindowRect(&page, WS_CAPTION | WS_SYSMENU, FALSE);
  int width = page.right - page.left, height = page.bottom - page.top;
  int x = (game.left + game.right - width) / 2, y = (game.top + game.bottom - height) / 2;
  return CreateWindowA(class.lpszClassName, "SwitchRecomp - Controls", WS_CAPTION | WS_SYSMENU, max(x, 0),
                       max(y, 0), width, height, g_window, NULL, class.hInstance, NULL);
}

void controls_show(void) {
  int was_fullscreen = g_fullscreen;
  MSG message;
  g_controls_open = 1;
  g_wants_vulkan = g_snxvk_on;
  input_release_all();
  if (was_fullscreen)
    window_set_fullscreen(0);
  HWND page = create_page();
  EnableWindow(g_window, FALSE);
  ShowWindow(page, SW_SHOW);
  SetFocus(page);
  while (IsWindow(page) && GetMessageA(&message, NULL, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageA(&message);
  }
  EnableWindow(g_window, TRUE);
  SetForegroundWindow(g_window);
  if (was_fullscreen)
    window_set_fullscreen(1);
  g_controls_open = 0;
  input_release_all();
  mouse_confine();
  if (renderer_changed())
    restart_game();
}
