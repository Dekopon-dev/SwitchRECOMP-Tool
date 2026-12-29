/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* keyboard, xbox controllers, and the mouse as the right stick */
#include "win32.h"
#include <math.h>
#include <xinput.h>

/* ============================================================ keyboard */
static u64 g_keys; /* the ones that are down */

static u64 key_button(WPARAM key) {
  switch (key) {
    case VK_RETURN:
      return NPAD_BUTTON_PLUS;
    case VK_BACK:
      return NPAD_BUTTON_MINUS;
    case VK_LEFT:
      return NPAD_BUTTON_LEFT;
    case VK_UP:
      return NPAD_BUTTON_UP;
    case VK_RIGHT:
      return NPAD_BUTTON_RIGHT;
    case VK_DOWN:
      return NPAD_BUTTON_DOWN;
  }
  return key_from_letter((int)key); /* windows uses their characters */
}

void input_key(WPARAM key, int is_down) {
  if (is_down)
    g_keys |= key_button(key);
  else
    g_keys &= ~key_button(key);
}

/* ============================================================ mouse */
MouseOptions g_mouse = { .sensitivity = MOUSE_SENSITIVITY_DEFAULT };
static volatile LONG g_moved_x, g_moved_y; /* since the last look */

int input_option(const char* key, const char* value) {
  if (!strcmp(key, "mouse_right_stick")) {
    g_mouse.is_right_stick = atoi(value) != 0;
  } else if (!strcmp(key, "mouse_invert")) {
    g_mouse.invert = atoi(value) & (MOUSE_INVERT_X | MOUSE_INVERT_Y);
  } else if (!strcmp(key, "mouse_sensitivity")) { /* 1 is 100% in the file */
    double percent = atof(value) * 100;
    if (!(percent > 0))
      percent = MOUSE_SENSITIVITY_DEFAULT;
    g_mouse.sensitivity = (LONG)(fmin(fmax(percent, MOUSE_SENSITIVITY_MIN), MOUSE_SENSITIVITY_MAX) + .5);
  } else {
    return 0;
  }
  return 1;
}

int mouse_is_in_use(void) {
  return g_mouse.is_right_stick && !g_controls_open && GetForegroundWindow() == g_window;
}

static void forget_movement(void) {
  InterlockedExchange(&g_moved_x, 0);
  InterlockedExchange(&g_moved_y, 0);
}

void mouse_confine(void) {
  if (mouse_is_in_use() && !IsIconic(g_window)) {
    RECT area;
    GetClientRect(g_window, &area);
    MapWindowPoints(g_window, NULL, (POINT*)&area, 2);
    ClipCursor(&area);
  } else {
    ClipCursor(NULL);
  }
  forget_movement();
}

void input_release_all(void) {
  g_keys = 0;
  ClipCursor(NULL);
  forget_movement();
}

void input_mouse_moved(HRAWINPUT input) {
  RAWINPUT raw;
  UINT size = sizeof raw;
  if (!mouse_is_in_use() || GetRawInputData(input, RID_INPUT, &raw, &size, sizeof raw.header) != sizeof raw ||
      raw.header.dwType != RIM_TYPEMOUSE || (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
    return;
  InterlockedExchangeAdd(&g_moved_x, raw.data.mouse.lLastX);
  InterlockedExchangeAdd(&g_moved_y, raw.data.mouse.lLastY);
}

static i32 clamp_axis(double v) {
  return (i32)fmax(-STICK_MAX, fmin(STICK_MAX, v));
}

/* the stick is the speed of the mouse. steps of 10% feel alike because the scale is a curve: 5 times at 10%,
   14 at 100% and 1250 at 500% */
static void mouse_to_stick(int focused, i32* x, i32* y) {
  static const u64 step = 8000000; /* ns, a mouse reports less often than the game asks */
  static u64 last;
  static i32 stick_x, stick_y;
  u64 now = plat_ns(), elapsed = now - last;
  if (!focused) {
    stick_x = stick_y = 0;
    last = now;
  } else if (elapsed >= step) {
    double curve = (g_mouse.sensitivity - MOUSE_SENSITIVITY_MIN) /
                   (double)(MOUSE_SENSITIVITY_MAX - MOUSE_SENSITIVITY_MIN);
    double scale = STICK_MAX * 500000.0 * (5.0 * pow(250.0, curve)) / (double)elapsed;
    stick_x = clamp_axis(InterlockedExchange(&g_moved_x, 0) * scale);
    stick_y = clamp_axis(-InterlockedExchange(&g_moved_y, 0) * scale);
    last = now;
  }
  *x = g_mouse.invert & MOUSE_INVERT_X ? -stick_x : stick_x;
  *y = g_mouse.invert & MOUSE_INVERT_Y ? -stick_y : stick_y;
}

/* ============================================================ xbox controllers */
#define TRIGGER_PRESSED 60 /* of 255 */

static DWORD(WINAPI* g_xinput_get_state)(DWORD, XINPUT_STATE*);

/* each version of windows has a different dll */
void input_init(void) {
  static const char* const names[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
  for (int i = 0; i < ARRAY_LEN(names) && !g_xinput_get_state; i++) {
    void* library = plat_dl_open(names[i]);
    if (library)
      g_xinput_get_state = plat_dl_sym(library, "XInputGetState");
  }
}

/* by position: on the console A is the right button, where an xbox controller has B */
static u64 controller_buttons(const XINPUT_GAMEPAD* gamepad) {
  static const struct {
    WORD xinput;
    u64 npad;
  } buttons[] = {
    { XINPUT_GAMEPAD_B, NPAD_BUTTON_A },
    { XINPUT_GAMEPAD_A, NPAD_BUTTON_B },
    { XINPUT_GAMEPAD_Y, NPAD_BUTTON_X },
    { XINPUT_GAMEPAD_X, NPAD_BUTTON_Y },
    { XINPUT_GAMEPAD_LEFT_THUMB, NPAD_BUTTON_STICK_L },
    { XINPUT_GAMEPAD_RIGHT_THUMB, NPAD_BUTTON_STICK_R },
    { XINPUT_GAMEPAD_LEFT_SHOULDER, NPAD_BUTTON_L },
    { XINPUT_GAMEPAD_RIGHT_SHOULDER, NPAD_BUTTON_R },
    { XINPUT_GAMEPAD_START, NPAD_BUTTON_PLUS },
    { XINPUT_GAMEPAD_BACK, NPAD_BUTTON_MINUS },
    { XINPUT_GAMEPAD_DPAD_LEFT, NPAD_BUTTON_LEFT },
    { XINPUT_GAMEPAD_DPAD_UP, NPAD_BUTTON_UP },
    { XINPUT_GAMEPAD_DPAD_RIGHT, NPAD_BUTTON_RIGHT },
    { XINPUT_GAMEPAD_DPAD_DOWN, NPAD_BUTTON_DOWN },
  };
  u64 pressed = 0;
  for (int i = 0; i < ARRAY_LEN(buttons); i++)
    if (gamepad->wButtons & buttons[i].xinput)
      pressed |= buttons[i].npad;
  if (gamepad->bLeftTrigger > TRIGGER_PRESSED)
    pressed |= NPAD_BUTTON_ZL;
  if (gamepad->bRightTrigger > TRIGGER_PRESSED)
    pressed |= NPAD_BUTTON_ZR;
  return pressed;
}

/* the first one that's connected */
static void controller_poll(PadState* pad) {
  XINPUT_STATE state;
  for (DWORD i = 0; i < XUSER_MAX_COUNT && g_xinput_get_state; i++) {
    if (g_xinput_get_state(i, &state) != ERROR_SUCCESS)
      continue;
    const XINPUT_GAMEPAD* gamepad = &state.Gamepad;
    pad->buttons |= controller_buttons(gamepad);
    pad_add_sticks(pad, gamepad->sThumbLX, gamepad->sThumbLY, gamepad->sThumbRX, gamepad->sThumbRY);
    return;
  }
}

/* ============================================================ all of it */
void input_poll(PadState* pad) {
  int focused = GetForegroundWindow() == g_window && !g_controls_open;
  *pad = pad_from_keys(focused ? g_keys : 0);
  if (g_mouse.is_right_stick)
    mouse_to_stick(focused, &pad->rx, &pad->ry);
  if (focused)
    controller_poll(pad);
}
