/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* SwitchRecomp tool: the recompiler's front end and the place to play the games, drawn like the console's
   HOME menu but made for the PC: mouse first, keyboard and controller too.
   - recompiles a dump (exefs/ + romfs/) into games\
   - puts the latest runtime (bin\runtime_win64_win32.exe) into every game already made
   - edits each game's options (the .ini) and starts it
   build: see build_tool.sh */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <commdlg.h>
#define EXE_SUFFIX ".exe"
#define CODE_SUFFIX "_code.dll"
#define RUNTIME_FILE "bin\\runtime_win64_win32.exe"
#else
#include "posix_compat.h" /* linux: the same calls on posix */
#define EXE_SUFFIX ""
#define CODE_SUFFIX "_code.so"
#define RUNTIME_FILE "bin/runtime_linux_x11"
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL.h>
#include <SDL_image.h>
#ifndef _WIN32
#define IMG_Load(p) IMG_Load(px(p))
#define IMG_SavePNG(s, p) IMG_SavePNG(s, px(p))
#endif
#include "gfx.h"
#include "music.h"

#define SCREEN_W 1280
#define SCREEN_H 720
#define MAX_GAMES 256

#include "ui/01_state.inc"
#include "ui/02_files.inc"
#include "ui/03_actions.inc"
#include "ui/04_recompile_job.inc"
#include "ui/05_drawing.inc"
#include "ui/06_dialog.inc"
#include "ui/07_home.inc"
#include "ui/08_list_pages.inc"
#include "ui/09_progress.inc"
#include "ui/10_input.inc"

/* ------------------------------------------------------------------ main */

#include "splash_img.h"
/* the SwitchRECOMP startup screen: logo and copyright notice on black for 2 seconds, then it vanishes (fades
   out while it grows a little). NOTICE.txt (AGPL section 7 terms) says copies and forks keep it */
static void splash_show(SDL_Renderer* ren, double secs) {
  unsigned char* cov = malloc(SPLASH_W * SPLASH_H);
  Uint32* px = malloc(SPLASH_W * SPLASH_H * 4);
  SDL_Texture* t =
      SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, SPLASH_W, SPLASH_H);
  if (cov && px && t) {
    splash_unpack(cov);
    for (int i = 0; i < SPLASH_W * SPLASH_H; i++)
      px[i] = 0x00FFFFFFu | ((Uint32)cov[i] << 24);
    SDL_UpdateTexture(t, NULL, px, SPLASH_W * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    Uint64 t0 = SDL_GetPerformanceCounter();
    double freq = (double)SDL_GetPerformanceFrequency(), fin = 0.25, vstart = secs * 0.7;
    for (;;) {
      SDL_Event ev;
      int quit = 0;
      while (SDL_PollEvent(&ev))
        if (ev.type == SDL_QUIT) {
          SDL_PushEvent(&ev);
          quit = 1;
          break;
        }
      double tt = (double)(SDL_GetPerformanceCounter() - t0) / freq;
      if (quit || tt >= secs)
        break;
      double al = 1.0, e = 0.0;
      if (tt < fin)
        al = tt / fin;
      else if (tt > vstart) {
        e = (tt - vstart) / (secs - vstart);
        e = e * e * (3.0 - 2.0 * e);
        al = 1.0 - e;
      }
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderClear(ren);
      int w = (int)(SCREEN_W * (1.0 + 0.06 * e)), h = (int)(SCREEN_H * (1.0 + 0.06 * e));
      SDL_Rect d = { (SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h };
      SDL_SetTextureAlphaMod(t, (Uint8)(al * 255.0));
      SDL_RenderCopy(ren, t, NULL, &d);
      SDL_RenderPresent(ren);
      SDL_Delay(5);
    }
  }
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  SDL_RenderPresent(ren);
  if (t)
    SDL_DestroyTexture(t);
  free(px);
  free(cov);
}

int main(int argc, char** argv) {
  const char* shot = NULL;
  int shot_screen = 0;
  const char* test_icon = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "--shot=", 7))
      shot = argv[i] + 7;
    if (!strncmp(argv[i], "--screen=", 9))
      shot_screen = atoi(argv[i] + 9);
    if (!strncmp(argv[i], "--test-icon=", 12))
      test_icon = argv[i] + 12; /* checks: picture for game 0 */
  }
  char* base = SDL_GetBasePath();
  snprintf(app.here, sizeof app.here, "%s", base ? base : ".\\");
  SDL_free(base);
#ifdef _WIN32
  SetCurrentDirectoryA(app.here);
  CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
  SetProcessDPIAware();
#else
  if (chdir(app.here)) {
  }
  signal(SIGPIPE, SIG_IGN);
#endif

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) < 0) {
#ifdef _WIN32
    MessageBoxA(NULL, SDL_GetError(), "SwitchRecomp", MB_ICONERROR);
#else
    fprintf(stderr, "SwitchRecomp: %s\n", SDL_GetError());
#endif
    return 1;
  }
  SDL_Window* win = SDL_CreateWindow("SwitchRecomp v190", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                     SCREEN_W, SCREEN_H, SDL_WINDOW_RESIZABLE);
  SDL_Renderer* ren =
      win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : NULL;
  if (!ren && win)
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
  char fonts[MAX_PATH];
  path_join(fonts, sizeof fonts, app.here, "tool\\fonts\\");
#ifndef _WIN32
  px_inplace(fonts);
#endif
  if (!ren || !gfx_init(ren, fonts)) {
#ifdef _WIN32
    MessageBoxA(NULL, "Could not start the interface (tool\\fonts missing?). Unzip the complete package.",
                "SwitchRecomp", MB_ICONERROR);
#else
    fprintf(
        stderr,
        "SwitchRecomp: could not start the interface (tool/fonts missing?). Unzip the complete package.\n");
#endif
    return 1;
  }
  SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  splash_show(ren, 2.0);
  IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG);
  J.lock = SDL_CreateMutex();

  load_settings();
  CreateDirectoryA(app.games_dir, NULL);
  read_version();
  load_games(ren);
  if (test_icon && app.ngames) {
    if (!strcmp(test_icon, "restore"))
      restore_icon(&app.games[0]);
    else
      set_custom_icon(&app.games[0], test_icon);
    load_games(ren);
  }
  home_enter();

  SDL_GameController* pad = NULL;
  Input in;
  memset(&in, 0, sizeof in);
  in.mx = in.my = -1;
  Uint64 last = SDL_GetPerformanceCounter();
  int frames = 0;
  while (!app.quit) {
    Uint64 t = SDL_GetPerformanceCounter();
    float dt = (float)(t - last) / (float)SDL_GetPerformanceFrequency();
    last = t;
    if (dt > 0.1f)
      dt = 0.1f;
    app.now += dt;
    read_input(&in, dt, &pad);
    if (shot) {
      /* screenshots for checking the look: --shot=file.bmp --screen=0 home, 1 options, 2 settings, 3 dialog,
       * 4 progress */
      static int set;
      if (!set) {
        set = 1;
        if (shot_screen == 1 && app.ngames)
          list_open_game(0);
        if (shot_screen == 2)
          list_open_settings();
        if (shot_screen == 3)
          activate_button(BTN_UPDATE);
        if (shot_screen == 4) {
          app.screen = SCREEN_PROGRESS;
          snprintf(J.header, sizeof J.header, "Recompiling: Kirby and the Forgotten Land");
          J.running = 0;
          job_line("SwitchRecomp - bring a legally owned copy of the game. No games or keys included.");
          job_line("Translating ARM64 to C...");
          job_line("  C generated: 40/40 chunks (61s)");
          job_line("Compiling with x86_64-w64-mingw32-gcc.exe (-O2, 16 at a time)...");
          job_line("  compiled 25/40 (95s)");
          J.shown = J.progress;
          J.t0 = -154;
        }
      }
    }
    if (D.open) {
      Input none = in;
      dialog_update(&in, dt);
      memset(&in.left, 0, sizeof(int) * 7);
      in.moved = 0;
      in.click = in.rclick = in.back = in.wheel = 0;
      (void)none;
    } else
      hint_clicks(&in);
    if (app.screen == SCREEN_HOME) {
      home_update(&in, dt);
      home_draw(&in);
    } else if (app.screen == SCREEN_LIST) {
      list_update(&in, dt);
      list_draw(&in);
    } else {
      progress_update(&in, dt);
      progress_draw(&in);
    }
    if (D.open)
      dialog_draw();
    if (shot && ++frames == 90) {
      int w, h;
      SDL_GetRendererOutputSize(ren, &w, &h);
      SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
      SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
      SDL_SaveBMP(s, shot);
      SDL_FreeSurface(s);
      break;
    }
    SDL_RenderPresent(ren);
  }
  if (J.running)
    job_cancel();
  unload_games();
  music_close();
  IMG_Quit();
  gfx_exit();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
