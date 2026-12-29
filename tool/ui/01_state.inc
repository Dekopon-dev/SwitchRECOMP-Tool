/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ state */

typedef struct {
  Color bg, text, text_dim, accent, accent_glow, line, slot, slot_edge, button, icon, dim;
} Theme;

typedef struct {
  char name[128]; /* file name: games\<name>.exe + <name>_code.dll */
  char title[128];
  SDL_Texture* icon;
  int up_to_date; /* exe is the current runtime */
  int tcc; /* code built with TCC (slow) */
  char src[MAX_PATH]; /* dump it was made from, when recorded */
  char dir[MAX_PATH]; /* its folder, with a trailing backslash */
  int custom_icon; /* the player picked the picture */
} Game;

typedef enum {
  SCREEN_HOME,
  SCREEN_LIST,
  SCREEN_PROGRESS
} ScreenId;

typedef struct {
  int left, right, up, down, a, b, opts; /* edge or key repeat */
  /* mouse, in 1280x720 coordinates */
  float mx, my;
  int moved, click, rclick, back, wheel;
} Input;

static struct {
  Theme theme;
  int dark, clock_24h, gcc, native;
  Game games[MAX_GAMES];
  int ngames;
  double now;
  ScreenId screen;
  int quit;
  char here[MAX_PATH]; /* folder of this exe, with a trailing backslash */
  char version[32]; /* runtime version in bin\ */
  char games_dir[MAX_PATH]; /* where games are made and looked for, trailing backslash */
} app;

static void theme_apply(int dark) {
  app.dark = dark;
  if (!dark)
    app.theme = (Theme){ rgb(235, 235, 235), rgb(45, 45, 45),    rgb(130, 130, 130), rgb(8, 175, 200),
                         rgb(60, 228, 238),  rgb(45, 45, 45),    rgb(238, 238, 238), rgb(246, 246, 246),
                         rgb(255, 255, 255), rgb(110, 120, 120), rgb(205, 205, 205) };
  else
    app.theme = (Theme){ rgb(45, 45, 45),   rgb(255, 255, 255), rgb(160, 160, 160), rgb(0, 200, 225),
                         rgb(90, 240, 250), rgb(255, 255, 255), rgb(52, 52, 52),    rgb(62, 62, 62),
                         rgb(70, 70, 70),   rgb(225, 225, 225), rgb(80, 80, 80) };
}

static Color pulse_color(void) {
  float k = 0.5f + 0.5f * sinf((float)app.now * 3.6f);
  return color_mix(app.theme.accent, app.theme.accent_glow, k * 0.55f);
}

static float ease_out(float t) {
  if (t <= 0)
    return 0;
  if (t >= 1)
    return 1;
  float u = 1 - t;
  return 1 - u * u * u;
}

static int inside(float x, float y, float rx, float ry, float rw, float rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}
