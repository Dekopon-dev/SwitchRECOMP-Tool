/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the window where text for the game's keyboard gets typed, with the pc's own keyboard. it looks like the
   dialogs of the SwitchRecomp tool: a dark panel over the dimmed game, the Hind font and cyan buttons */
#include "rt.h"
#include "swkbd_font.h"
#include <math.h>

/* pixels on a 1280x720 screen, scaled to the game's window */
enum {
  SCREEN_HEIGHT = 720,
  PANEL_WIDTH = 680,
  PANEL_HEIGHT = 268,
  PANEL_RADIUS = 6,
  TITLE_Y = 54,
  FIELD_X = 40,
  FIELD_Y = 84,
  FIELD_HEIGHT = 56,
  FIELD_PADDING = 16,
  BUTTONS_HEIGHT = 84,
  TITLE_FONT = 24,
  LABEL_FONT = 22,
};

#define SCALE_MIN 0.75f
#define SCALE_MAX 3.0f
#define TICK_MS 30
#define CURSOR_BLINK_TICKS 16
#define DIM_ALPHA 140 /* 55%, like the tool */

#define COLOR_WHITE RGB(255, 255, 255)
#define COLOR_CYAN RGB(0, 200, 225)
#define COLOR_PANEL RGB(70, 70, 70)
#define COLOR_FIELD RGB(52, 52, 52)
#define COLOR_SELECTION RGB(0, 120, 140)
#define COLOR_COUNTER RGB(160, 160, 160)
#define COLOR_LINE RGB(80, 80, 80)

#define FONT_NAME L"Hind"
#define PANEL_CLASS L"SwrKeyboard"
#define DIM_CLASS L"SwrKeyboardDim"

typedef enum {
  TYPING,
  ACCEPTED,
  CANCELED
} State;
enum {
  BUTTON_NONE = -1,
  BUTTON_CANCEL,
  BUTTON_OK,
  BUTTON_COUNT
};

static struct {
  wchar_t text[1024];
  int length, max;
  int all_selected; /* the initial text. the first key replaces it */
  State state;
  int hover; /* the button under the mouse */
  int ticks;
  float scale;
  HFONT title_font, label_font;
} g_box;

static int scaled(float size) {
  return (int)(size * g_box.scale);
}

/* ============================================================ drawing */
static void fill_rect(HDC dc, int x, int y, int width, int height, COLORREF color) {
  RECT rect = { x, y, x + width, y + height };
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(dc, &rect, brush);
  DeleteObject(brush);
}

static void round_rect(HDC dc, int x, int y, int width, int height, int radius, HPEN pen, HGDIOBJ brush) {
  HGDIOBJ old_pen = SelectObject(dc, pen), old_brush = SelectObject(dc, brush);
  RoundRect(dc, x, y, x + width, y + height, radius * 2, radius * 2);
  SelectObject(dc, old_pen);
  SelectObject(dc, old_brush);
  DeleteObject(pen);
}

static void fill_round_rect(HDC dc, int x, int y, int width, int height, int radius, COLORREF color) {
  HBRUSH brush = CreateSolidBrush(color);
  round_rect(dc, x, y, width, height, radius, CreatePen(PS_SOLID, 1, color), brush);
  DeleteObject(brush);
}

static void frame_round_rect(HDC dc, int x, int y, int width, int height, int line, COLORREF color) {
  round_rect(dc, x, y, width, height, scaled(4), CreatePen(PS_INSIDEFRAME, line, color),
             GetStockObject(NULL_BRUSH));
}

static void draw_centered(HDC dc, HFONT font, const wchar_t* text, int x, int y, COLORREF color) {
  int length = (int)wcslen(text);
  SIZE size;
  SelectObject(dc, font);
  GetTextExtentPoint32W(dc, text, length, &size);
  SetTextColor(dc, color);
  TextOutW(dc, x - size.cx / 2, y - size.cy / 2, text, length);
}

/* a text that doesn't fit shows its end */
static void draw_field(HDC dc, int width) {
  int x = scaled(FIELD_X), y = scaled(FIELD_Y), height = scaled(FIELD_HEIGHT),
      padding = scaled(FIELD_PADDING);
  int field_width = width - 2 * x, start = 0;
  int line = scaled(2) < 1 ? 1 : scaled(2);
  SIZE size;
  fill_round_rect(dc, x, y, field_width, height, scaled(4), COLOR_FIELD);
  frame_round_rect(dc, x, y, field_width, height, line, COLOR_CYAN);
  SelectObject(dc, g_box.title_font);
  GetTextExtentPoint32W(dc, g_box.text, g_box.length, &size);
  while (start < g_box.length && size.cx > field_width - 2 * padding - scaled(8)) {
    start++;
    GetTextExtentPoint32W(dc, g_box.text + start, g_box.length - start, &size);
  }
  if (g_box.all_selected)
    fill_rect(dc, x + padding - 2, y + scaled(10), size.cx + 4, height - 2 * scaled(10), COLOR_SELECTION);
  SetTextColor(dc, COLOR_WHITE);
  TextOutW(dc, x + padding, y + (height - size.cy) / 2 + scaled(2), g_box.text + start, g_box.length - start);
  if (!g_box.all_selected && g_box.ticks / CURSOR_BLINK_TICKS % 2 == 0)
    fill_rect(dc, x + padding + size.cx + 1, y + scaled(12), scaled(2) < 2 ? 2 : scaled(2),
              height - 2 * scaled(12), COLOR_CYAN);
}

static void draw_counter(HDC dc, int width) {
  wchar_t text[32];
  swprintf(text, ARRAY_LEN(text), L"%d / %d", g_box.length, g_box.max);
  draw_centered(dc, g_box.label_font, text, width / 2, scaled(FIELD_Y) + scaled(FIELD_HEIGHT) + scaled(20),
                COLOR_COUNTER);
}

/* the frame around the chosen button goes between two tones of cyan */
static COLORREF pulse_color(void) {
  float t = (sinf(g_box.ticks * 0.12f) + 1) * 0.5f;
  return RGB((int)(t * 90), (int)(200 + t * 40), (int)(225 + t * 25));
}

static void draw_buttons(HDC dc, int width, int height) {
  static const wchar_t* const labels[BUTTON_COUNT] = { L"Cancel  (Esc)", L"OK  (Enter)" };
  int y = height - scaled(BUTTONS_HEIGHT), button_width = width / 2;
  int chosen = g_box.hover == BUTTON_NONE ? BUTTON_OK : g_box.hover;
  fill_rect(dc, 0, y, width, 1, COLOR_LINE);
  fill_rect(dc, button_width, y, 1, height - y, COLOR_LINE);
  for (int i = 0; i < BUTTON_COUNT; i++) {
    int x = i * button_width;
    if (i == chosen)
      frame_round_rect(dc, x + scaled(6), y + scaled(6), button_width - scaled(12),
                       scaled(BUTTONS_HEIGHT - 12), scaled(4), pulse_color());
    draw_centered(dc, g_box.label_font, labels[i], x + button_width / 2, y + scaled(BUTTONS_HEIGHT / 2),
                  COLOR_CYAN);
  }
}

static void paint(HWND window) {
  PAINTSTRUCT ps;
  RECT client;
  HDC screen = BeginPaint(window, &ps);
  GetClientRect(window, &client);
  int width = client.right, height = client.bottom;
  HDC dc = CreateCompatibleDC(screen);
  HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
  HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
  SetBkMode(dc, TRANSPARENT);
  fill_round_rect(dc, 0, 0, width, height, scaled(PANEL_RADIUS), COLOR_PANEL);
  draw_centered(dc, g_box.title_font, L"Enter text", width / 2, scaled(TITLE_Y), COLOR_WHITE);
  draw_field(dc, width);
  draw_counter(dc, width);
  draw_buttons(dc, width, height);
  BitBlt(screen, 0, 0, width, height, dc, 0, 0, SRCCOPY);
  SelectObject(dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
  EndPaint(window, &ps);
}

/* ============================================================ typing */
#define CTRL_V 0x16
#define DELETE_CHAR 0x7F

static void drop_selection(void) {
  if (g_box.all_selected)
    g_box.length = 0;
  g_box.all_selected = 0;
}

static void append(wchar_t c) {
  if (c >= L' ' && g_box.length < g_box.max)
    g_box.text[g_box.length++] = c;
}

static void paste(void) {
  HANDLE clipboard = GetClipboardData(CF_UNICODETEXT);
  const wchar_t* text = clipboard ? GlobalLock(clipboard) : NULL;
  if (!text)
    return;
  drop_selection();
  while (*text)
    append(*text++);
  GlobalUnlock(clipboard);
}

static void on_char(HWND window, wchar_t c) {
  if (c == CTRL_V && OpenClipboard(window)) {
    paste();
    CloseClipboard();
  } else if (c >= L' ' && c != DELETE_CHAR) {
    drop_selection();
    append(c);
  }
  InvalidateRect(window, NULL, 0);
}

static void on_backspace(HWND window) {
  if (g_box.all_selected)
    drop_selection();
  else if (g_box.length)
    g_box.length--;
  InvalidateRect(window, NULL, 0);
}

static int button_at(HWND window, int x, int y) {
  RECT client;
  GetClientRect(window, &client);
  if (y < client.bottom - scaled(BUTTONS_HEIGHT))
    return BUTTON_NONE;
  return x < client.right / 2 ? BUTTON_CANCEL : BUTTON_OK;
}

static LRESULT CALLBACK on_message(HWND window, UINT message, WPARAM w, LPARAM l) {
  switch (message) {
    case WM_PAINT:
      paint(window);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_TIMER:
      g_box.ticks++;
      InvalidateRect(window, NULL, 0);
      return 0;
    case WM_KEYDOWN:
      if (w == VK_RETURN)
        g_box.state = ACCEPTED;
      else if (w == VK_ESCAPE)
        g_box.state = CANCELED;
      else if (w == VK_BACK)
        on_backspace(window);
      else
        break;
      return 0;
    case WM_CHAR:
      on_char(window, (wchar_t)w);
      return 0;
    case WM_MOUSEMOVE:
      g_box.hover = button_at(window, (short)LOWORD(l), (short)HIWORD(l));
      return 0;
    case WM_LBUTTONUP:
      if (g_box.hover != BUTTON_NONE)
        g_box.state = g_box.hover == BUTTON_OK ? ACCEPTED : CANCELED;
      return 0;
    case WM_CLOSE:
      g_box.state = CANCELED;
      return 0;
  }
  return DefWindowProcW(window, message, w, l);
}

/* ============================================================ the window */
static void register_classes(HINSTANCE instance) {
  static int has_font;
  WNDCLASSW panel = { .lpfnWndProc = on_message,
                      .hInstance = instance,
                      .lpszClassName = PANEL_CLASS,
                      .hCursor = LoadCursor(NULL, IDC_ARROW) };
  WNDCLASSW dim = { .lpfnWndProc = DefWindowProcW,
                    .hInstance = instance,
                    .lpszClassName = DIM_CLASS,
                    .hbrBackground = GetStockObject(BLACK_BRUSH) };
  RegisterClassW(&panel);
  RegisterClassW(&dim);
  if (!has_font) {
    DWORD count = 0;
    AddFontMemResourceEx((void*)g_hind_ttf, sizeof g_hind_ttf, NULL, &count);
    has_font = 1;
  }
}

static HFONT create_font(int size) {
  return CreateFontW(-scaled(size), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                     0, FONT_NAME);
}

static void reset_box(const u16* initial, int max, int screen_height) {
  float scale = (float)screen_height / SCREEN_HEIGHT;
  memset(&g_box, 0, sizeof g_box);
  g_box.max = max > 0 && max < 1000 ? max : 32;
  g_box.scale = scale < SCALE_MIN ? SCALE_MIN : scale > SCALE_MAX ? SCALE_MAX : scale;
  g_box.hover = BUTTON_NONE;
  for (; initial && initial[g_box.length] && g_box.length < g_box.max; g_box.length++)
    g_box.text[g_box.length] = initial[g_box.length];
  g_box.all_selected = g_box.length > 0;
}

static HWND create_dim(HINSTANCE instance, const RECT* game) {
  HWND window =
      CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, DIM_CLASS, L"",
                      WS_POPUP | WS_VISIBLE, game->left, game->top, game->right - game->left,
                      game->bottom - game->top, NULL, NULL, instance, NULL);
  if (window)
    SetLayeredWindowAttributes(window, 0, DIM_ALPHA, LWA_ALPHA);
  return window;
}

static HWND create_panel(HINSTANCE instance, const RECT* game) {
  int width = scaled(PANEL_WIDTH), height = scaled(PANEL_HEIGHT);
  int x = game->left + (game->right - game->left - width) / 2,
      y = game->top + (game->bottom - game->top - height) / 2;
  HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, PANEL_CLASS, L"Keyboard", WS_POPUP, x, y,
                                width, height, NULL, NULL, instance, NULL);
  if (!window)
    return NULL;
  SetWindowRgn(
      window,
      CreateRoundRectRgn(0, 0, width + 1, height + 1, scaled(2 * PANEL_RADIUS), scaled(2 * PANEL_RADIUS)), 1);
  ShowWindow(window, SW_SHOW);
  SetForegroundWindow(window);
  SetFocus(window);
  return window;
}

static void run(HWND panel) {
  MSG message;
  SetTimer(panel, 1, TICK_MS, NULL);
  while (g_box.state == TYPING && GetMessageW(&message, NULL, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  KillTimer(panel, 1);
}

/* the game would take the key as a press of a button when it gets the focus back */
static void wait_for_release(void) {
  enum {
    DOWN = 0x8000
  };
  for (int i = 0; i < 100 && ((GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_ESCAPE)) & DOWN); i++)
    Sleep(10);
}

int plat_text_input(const u16* initial, u16* out, int max) {
  HINSTANCE instance = GetModuleHandleW(NULL);
  HWND game = GetForegroundWindow();
  RECT rect;
  int length = -1;
  if (!game || !GetWindowRect(game, &rect))
    SetRect(&rect, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
  register_classes(instance);
  reset_box(initial, max, rect.bottom - rect.top);
  g_box.title_font = create_font(TITLE_FONT);
  g_box.label_font = create_font(LABEL_FONT);
  HWND dim = create_dim(instance, &rect);
  HWND panel = create_panel(instance, &rect);
  if (panel) {
    run(panel);
    DestroyWindow(panel);
    if (g_box.state == ACCEPTED) {
      length = g_box.length;
      memcpy(out, g_box.text, (size_t)length * sizeof *out);
    }
  }
  if (dim)
    DestroyWindow(dim);
  DeleteObject(g_box.title_font);
  DeleteObject(g_box.label_font);
  if (!panel)
    return -1;
  wait_for_release();
  if (game)
    SetForegroundWindow(game);
  return length;
}
