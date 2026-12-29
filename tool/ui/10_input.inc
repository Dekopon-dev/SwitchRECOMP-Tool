/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ input */

static void read_input(Input* in, float dt, SDL_GameController** pad) {
  static float hold[4];
  static int held[4];
  int down[4] = { 0 };
  float mx = in->mx, my = in->my;
  memset(in, 0, sizeof *in);
  in->mx = mx;
  in->my = my;
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
      case SDL_QUIT:
        app.quit = 1;
        break;
      case SDL_MOUSEMOTION:
        in->mx = (float)e.motion.x;
        in->my = (float)e.motion.y;
        in->moved = 1;
        break;
      case SDL_MOUSEBUTTONDOWN:
        in->mx = (float)e.button.x;
        in->my = (float)e.button.y;
        if (e.button.button == SDL_BUTTON_LEFT)
          in->click = 1;
        if (e.button.button == SDL_BUTTON_RIGHT)
          in->rclick = 1;
        if (e.button.button == SDL_BUTTON_X1)
          in->back = 1;
        break;
      case SDL_MOUSEWHEEL:
        in->wheel += e.wheel.y;
        break;
      case SDL_KEYDOWN: {
        SDL_Keycode k = e.key.keysym.sym;
        int dir = k == SDLK_LEFT ? 0 : k == SDLK_RIGHT ? 1 : k == SDLK_UP ? 2 : k == SDLK_DOWN ? 3 : -1;
        if (dir >= 0) {
          if (!e.key.repeat)
            down[dir] = 1;
        } else if (!e.key.repeat) {
          if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE)
            in->a = 1;
          if (k == SDLK_ESCAPE || k == SDLK_BACKSPACE)
            in->b = 1;
          if (k == SDLK_PLUS || k == SDLK_MINUS || k == SDLK_KP_PLUS || k == SDLK_KP_MINUS ||
              k == SDLK_EQUALS)
            in->opts = 1;
        }
        break;
      }
      case SDL_CONTROLLERDEVICEADDED:
        if (!*pad)
          *pad = SDL_GameControllerOpen(e.cdevice.which);
        break;
      case SDL_CONTROLLERBUTTONDOWN: {
        int b = e.cbutton.button;
        if (b == SDL_CONTROLLER_BUTTON_A)
          in->a = 1;
        if (b == SDL_CONTROLLER_BUTTON_B)
          in->b = 1;
        if (b == SDL_CONTROLLER_BUTTON_START || b == SDL_CONTROLLER_BUTTON_BACK)
          in->opts = 1;
        if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT)
          down[0] = 1;
        if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT)
          down[1] = 1;
        if (b == SDL_CONTROLLER_BUTTON_DPAD_UP)
          down[2] = 1;
        if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN)
          down[3] = 1;
        break;
      }
    }
  }
  /* held directions repeat like the HOME menu */
  const Uint8* ks = SDL_GetKeyboardState(NULL);
  int now[4] = { ks[SDL_SCANCODE_LEFT], ks[SDL_SCANCODE_RIGHT], ks[SDL_SCANCODE_UP], ks[SDL_SCANCODE_DOWN] };
  if (*pad) {
    const int bt[4] = { SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
                        SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN };
    int ax = SDL_GameControllerGetAxis(*pad, SDL_CONTROLLER_AXIS_LEFTX),
        ay = SDL_GameControllerGetAxis(*pad, SDL_CONTROLLER_AXIS_LEFTY);
    int st[4] = { ax < -20000, ax > 20000, ay < -20000, ay > 20000 };
    for (int i = 0; i < 4; i++) {
      now[i] |= SDL_GameControllerGetButton(*pad, bt[i]) | st[i];
      if (st[i] && !held[i])
        down[i] = 1;
    }
  }
  int* out[4] = { &in->left, &in->right, &in->up, &in->down };
  for (int i = 0; i < 4; i++) {
    if (down[i]) {
      *out[i] = 1;
      hold[i] = -0.32f;
    } else if (now[i]) {
      hold[i] += dt;
      if (hold[i] >= 0) {
        *out[i] = 1;
        hold[i] -= 0.075f;
      }
    }
    held[i] = now[i];
  }
}
