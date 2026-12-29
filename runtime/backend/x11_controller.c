/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* game controllers through SDL2, loaded at run time. without it there's only the keyboard */
#include "x11.h"

/* ============================================================ SDL_gamecontroller.h */
typedef struct SDL_GameController SDL_GameController;
#define SDL_INIT_GAMECONTROLLER 0x2000u
#define SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS "SDL_GAMECONTROLLER_USE_BUTTON_LABELS"
#define SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"
enum {
  SDL_CONTROLLER_AXIS_LEFTX,
  SDL_CONTROLLER_AXIS_LEFTY,
  SDL_CONTROLLER_AXIS_RIGHTX,
  SDL_CONTROLLER_AXIS_RIGHTY,
  SDL_CONTROLLER_AXIS_TRIGGERLEFT,
  SDL_CONTROLLER_AXIS_TRIGGERRIGHT,
};
enum {
  SDL_CONTROLLER_BUTTON_A,
  SDL_CONTROLLER_BUTTON_B,
  SDL_CONTROLLER_BUTTON_X,
  SDL_CONTROLLER_BUTTON_Y,
  SDL_CONTROLLER_BUTTON_BACK,
  SDL_CONTROLLER_BUTTON_GUIDE,
  SDL_CONTROLLER_BUTTON_START,
  SDL_CONTROLLER_BUTTON_LEFTSTICK,
  SDL_CONTROLLER_BUTTON_RIGHTSTICK,
  SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
  SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
  SDL_CONTROLLER_BUTTON_DPAD_UP,
  SDL_CONTROLLER_BUTTON_DPAD_DOWN,
  SDL_CONTROLLER_BUTTON_DPAD_LEFT,
  SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
};

#define SDL_FUNCTIONS(F)                                                                                     \
  F(int, Init, (u32))                                                                                        \
  F(int, SetHint, (const char*, const char*))                                                                \
  F(int, NumJoysticks, (void))                                                                               \
  F(int, IsGameController, (int))                                                                            \
  F(SDL_GameController*, GameControllerOpen, (int))                                                          \
  F(int, GameControllerGetAttached, (SDL_GameController*))                                                   \
  F(void, GameControllerClose, (SDL_GameController*))                                                        \
  F(void, GameControllerUpdate, (void))                                                                      \
  F(u8, GameControllerGetButton, (SDL_GameController*, int))                                                 \
  F(i16, GameControllerGetAxis, (SDL_GameController*, int))                                                  \
  F(const char*, GameControllerName, (SDL_GameController*))

static struct {
#define FIELD(type, name, args) type(*name) args;
  SDL_FUNCTIONS(FIELD)
#undef FIELD
} g_sdl;

static int load_functions(void) {
  void* library = plat_dl_open("libSDL2-2.0.so.0");
  if (!library)
    library = plat_dl_open("libSDL2.so");
  if (!library) {
    LOG("controllers: SDL2 not found (install libsdl2), keyboard only\n");
    return 0;
  }
#define LOAD(type, name, args)                                                                               \
  g_sdl.name = (type(*) args)plat_dl_sym(library, "SDL_" #name);                                             \
  if (!g_sdl.name)                                                                                           \
    return 0;
  SDL_FUNCTIONS(LOAD)
#undef LOAD
  return 1;
}

/* ============================================================ the controller */
#define SEARCH_EVERY_NS 1000000000ull
#define TRIGGER_PRESSED 7700 /* a quarter of the way, more or less */

static int g_has_sdl;
static SDL_GameController* g_controller;

/* the labels hint is for nintendo's controllers, to have their buttons by position like the others */
void game_controller_init(void) {
  if (!load_functions())
    return;
  g_sdl.SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
  g_sdl.SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  g_has_sdl = !g_sdl.Init(SDL_INIT_GAMECONTROLLER);
}

static void close_if_gone(void) {
  if (!g_controller || g_sdl.GameControllerGetAttached(g_controller))
    return;
  g_sdl.GameControllerClose(g_controller);
  g_controller = NULL;
  LOG("controllers: disconnected\n");
}

static void search(void) {
  static u64 last_search;
  u64 now = plat_ns();
  if (now - last_search < SEARCH_EVERY_NS)
    return;
  last_search = now;
  for (int i = 0; i < g_sdl.NumJoysticks() && !g_controller; i++)
    if (g_sdl.IsGameController(i))
      g_controller = g_sdl.GameControllerOpen(i);
  if (!g_controller)
    return;
  const char* name = g_sdl.GameControllerName(g_controller);
  LOG("controllers: %s\n", name ? name : "connected");
}

/* by position: SDL has the names of an xbox controller, where A is the bottom button */
static u64 pressed_buttons(void) {
  static const struct {
    int sdl;
    u64 npad;
  } buttons[] = {
    { SDL_CONTROLLER_BUTTON_B, NPAD_BUTTON_A },
    { SDL_CONTROLLER_BUTTON_A, NPAD_BUTTON_B },
    { SDL_CONTROLLER_BUTTON_Y, NPAD_BUTTON_X },
    { SDL_CONTROLLER_BUTTON_X, NPAD_BUTTON_Y },
    { SDL_CONTROLLER_BUTTON_LEFTSTICK, NPAD_BUTTON_STICK_L },
    { SDL_CONTROLLER_BUTTON_RIGHTSTICK, NPAD_BUTTON_STICK_R },
    { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, NPAD_BUTTON_L },
    { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, NPAD_BUTTON_R },
    { SDL_CONTROLLER_BUTTON_START, NPAD_BUTTON_PLUS },
    { SDL_CONTROLLER_BUTTON_BACK, NPAD_BUTTON_MINUS },
    { SDL_CONTROLLER_BUTTON_DPAD_LEFT, NPAD_BUTTON_LEFT },
    { SDL_CONTROLLER_BUTTON_DPAD_UP, NPAD_BUTTON_UP },
    { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, NPAD_BUTTON_RIGHT },
    { SDL_CONTROLLER_BUTTON_DPAD_DOWN, NPAD_BUTTON_DOWN },
  };
  u64 pressed = 0;
  for (int i = 0; i < ARRAY_LEN(buttons); i++)
    if (g_sdl.GameControllerGetButton(g_controller, buttons[i].sdl))
      pressed |= buttons[i].npad;
  if (g_sdl.GameControllerGetAxis(g_controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > TRIGGER_PRESSED)
    pressed |= NPAD_BUTTON_ZL;
  if (g_sdl.GameControllerGetAxis(g_controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > TRIGGER_PRESSED)
    pressed |= NPAD_BUTTON_ZR;
  return pressed;
}

/* down is positive in SDL and up is on the console. -32768 has no opposite in 16 bits */
static i32 flipped_axis(int axis) {
  i32 v = -(i32)g_sdl.GameControllerGetAxis(g_controller, axis);
  return v > STICK_MAX ? STICK_MAX : v;
}

void game_controller_poll(PadState* pad) {
  if (!g_has_sdl)
    return;
  g_sdl.GameControllerUpdate();
  close_if_gone();
  if (!g_controller)
    search();
  if (!g_controller)
    return;
  pad->buttons |= pressed_buttons();
  pad_add_sticks(pad, g_sdl.GameControllerGetAxis(g_controller, SDL_CONTROLLER_AXIS_LEFTX),
                 flipped_axis(SDL_CONTROLLER_AXIS_LEFTY),
                 g_sdl.GameControllerGetAxis(g_controller, SDL_CONTROLLER_AXIS_RIGHTX),
                 flipped_axis(SDL_CONTROLLER_AXIS_RIGHTY));
}
