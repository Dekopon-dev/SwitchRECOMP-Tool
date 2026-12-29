/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ HOME */

#define TILE 256
#define PITCH 270
#define ROW_X 107
#define ROW_Y 194
#define VISIBLE 4
#define BUTTON_Y 545.5f
#define BUTTON_R 43
#define BUTTON_PITCH 108

enum {
  BTN_UPDATE,
  BTN_FOLDER,
  BTN_SETTINGS,
  BTN_POWER,
  BTN_COUNT
};
static const char* const g_button_names[BTN_COUNT] = { "Update all games", "Games folder", "Settings",
                                                       "Close" };
static const IconId g_button_icons[BTN_COUNT] = { ICON_REFRESH, ICON_FOLDER, ICON_GEAR, ICON_POWER };

static struct {
  int focus_buttons;
  int sel, first, button;
  float frame_x, scroll, pop, bump, intro;
  int bump_dir;
} H;

static void list_open_game(int game);
static void list_open_settings(void);
static void load_settings(void);
static void recompile(const char* src);

/* tile 0 is "recompile a game", games follow */
static int row_length(void) {
  return app.ngames + 1;
}
static float tile_x(int i) {
  return ROW_X + (i - H.scroll) * PITCH;
}

static void home_enter(void) {
  if (H.sel >= row_length())
    H.sel = row_length() - 1;
  if (H.first > H.sel)
    H.first = H.sel;
  H.frame_x = tile_x(H.sel);
  H.scroll = (float)H.first;
  H.pop = 1;
  H.bump = -1;
  H.intro = 0;
  app.screen = SCREEN_HOME;
}

static void select_tile(int i) {
  if (i == H.sel)
    return;
  H.sel = i;
  if (H.sel < H.first)
    H.first = H.sel;
  if (H.sel > H.first + VISIBLE - 1)
    H.first = H.sel - VISIBLE + 1;
  H.pop = 0;
}

static void move_selection(int dir) {
  int next = H.sel + dir;
  if (next < 0 || next >= row_length()) {
    H.bump = 0;
    H.bump_dir = dir;
    return;
  }
  select_tile(next);
}

static int outdated_games(void) {
  int n = 0;
  for (int i = 0; i < app.ngames; i++)
    n += !app.games[i].up_to_date;
  return n;
}

static void activate_tile(void) {
  if (H.sel == 0) {
    char dir[MAX_PATH];
    if (pick_folder(dir, "Pick the game dump: the folder with exefs and romfs inside"))
      recompile(dir);
  } else
    launch_game(&app.games[H.sel - 1]);
}

static void activate_button(int b) {
  char t[200];
  switch (b) {
    case BTN_UPDATE: {
      int n = outdated_games();
      if (!app.ngames)
        dialog_open(DLG_INFO, "There are no games yet.", "Recompile one first: the first tile of the row.",
                    "OK", NULL);
      else if (!n)
        dialog_open(DLG_INFO, "All games already have the latest runtime.", app.version, "OK", NULL);
      else {
        snprintf(t, sizeof t, "Update %d game%s to runtime %s?", n, n == 1 ? "" : "s", app.version);
        dialog_open(DLG_UPDATE_ALL, t, "Only the .exe changes: saves, options and game code stay.", "Cancel",
                    "Update");
      }
      break;
    }
    case BTN_FOLDER:
      open_folder(NULL);
      break;
    case BTN_SETTINGS:
      list_open_settings();
      break;
    case BTN_POWER:
      dialog_open(DLG_CLOSE, "Close SwitchRecomp?", "Games that are already running keep running.", "Cancel",
                  "Close");
      break;
  }
}

static void dialog_confirmed(int kind) {
  if (kind == DLG_CLOSE)
    app.quit = 1;
  if (kind == DLG_UPDATE_ALL) {
    int ok = 0, fail = 0;
    for (int i = 0; i < app.ngames; i++) {
      if (app.games[i].up_to_date)
        continue;
      if (update_game(&app.games[i]))
        ok++;
      else
        fail++;
    }
    char t[200], s[200];
    snprintf(t, sizeof t, "%d game%s updated to runtime %s.", ok, ok == 1 ? "" : "s", app.version);
    if (fail)
      snprintf(s, sizeof s, "%d could not be updated: close them and try again.", fail);
    else
      snprintf(s, sizeof s, "Saves, options and game code were not touched.");
    dialog_open(DLG_INFO, t, s, "OK", NULL);
  }
}

static int button_at(float mx, float my) {
  float x0 = SCREEN_W / 2.0f - (BTN_COUNT - 1) * BUTTON_PITCH / 2.0f;
  for (int i = 0; i < BTN_COUNT; i++) {
    float dx = mx - (x0 + i * BUTTON_PITCH), dy = my - BUTTON_Y;
    if (dx * dx + dy * dy <= (BUTTON_R + 8) * (BUTTON_R + 8))
      return i;
  }
  return -1;
}

static int tile_at(float mx, float my) {
  if (my < ROW_Y || my >= ROW_Y + TILE)
    return -1;
  for (int i = 0; i < row_length(); i++) {
    float x = tile_x(i);
    if (mx >= x && mx < x + TILE)
      return i;
  }
  return -1;
}

static void home_update(Input* in, float dt) {
  H.intro += dt;
  H.pop += dt;
  if (H.bump >= 0)
    H.bump = H.bump > 0.5f ? -1 : H.bump + dt;
  float k = 1 - expf(-dt * 22);
  H.frame_x += (tile_x(H.sel) - H.frame_x) * k;
  H.scroll += ((float)H.first - H.scroll) * (1 - expf(-dt * 16));

  /* mouse: hovering selects like touching the screen, a click acts */
  if (in->moved || in->click || in->rclick) {
    int t = tile_at(in->mx, in->my), b = button_at(in->mx, in->my);
    if (t >= 0) {
      float x = tile_x(t);
      int whole = x >= 0 && x + TILE <= SCREEN_W;
      if (whole || in->click || in->rclick) {
        if (H.focus_buttons) {
          H.focus_buttons = 0;
          H.pop = 0;
        }
        select_tile(t);
        if (in->click && whole)
          activate_tile();
        if (in->rclick && t > 0)
          list_open_game(t - 1);
      }
    } else if (b >= 0) {
      if (!H.focus_buttons || H.button != b) {
        H.focus_buttons = 1;
        H.button = b;
        H.pop = 0;
      }
      if (in->click)
        activate_button(b);
    }
  }
  if (in->wheel)
    move_selection(in->wheel < 0 ? 1 : -1);

  if (!H.focus_buttons) {
    if (in->left)
      move_selection(-1);
    if (in->right)
      move_selection(+1);
    if (in->down) {
      H.focus_buttons = 1;
      H.pop = 0;
    }
    if (in->a)
      activate_tile();
    if (in->opts && H.sel > 0)
      list_open_game(H.sel - 1);
  } else {
    if (in->left && H.button > 0) {
      H.button--;
      H.pop = 0;
    }
    if (in->right && H.button < BTN_COUNT - 1) {
      H.button++;
      H.pop = 0;
    }
    if (in->up || in->b) {
      H.focus_buttons = 0;
      H.pop = 0;
    }
    if (in->a)
      activate_button(H.button);
  }
}

static float pop_scale(void) {
  if (H.pop > 0.6f)
    return 1;
  return 1 + 0.045f * expf(-H.pop * 13) * cosf(H.pop * 26);
}

static float bump_offset(void) {
  if (H.bump < 0)
    return 0;
  return H.bump_dir * 12 * expf(-H.bump * 11) * sinf(H.bump * 38);
}

static void draw_tile(int i, float x, float y, float alpha) {
  const Theme* th = &app.theme;
  if (i >= row_length()) {
    gfx_rect(x, y, TILE, TILE, with_alpha(th->slot_edge, alpha));
    gfx_rect(x + 3, y + 3, TILE - 6, TILE - 6, with_alpha(th->slot, alpha));
    return;
  }
  gfx_shadow(x, y, TILE, TILE, 0, 3, with_alpha(rgb(0, 0, 0), alpha * (app.dark ? 0.4f : 0.16f)));
  Color card = app.dark ? rgb(70, 70, 70) : rgb(255, 255, 255);
  if (i == 0) {
    /* "recompile a game": a card with a big plus, like an empty slot */
    gfx_rect(x, y, TILE, TILE, with_alpha(card, alpha));
    gfx_circle(x + TILE / 2.0f, y + 104, 52, with_alpha(th->accent, alpha));
    gfx_icon(ICON_PLUS, x + TILE / 2.0f, y + 104, 48, with_alpha(rgb(255, 255, 255), alpha));
    gfx_text(FONT_TILE, "Recompile a game", x + TILE / 2.0f, y + 205, ALIGN_CENTER,
             with_alpha(th->text, alpha));
    return;
  }
  const Game* g = &app.games[i - 1];
  if (g->icon)
    gfx_texture(g->icon, x, y, TILE, TILE, alpha);
  else {
    gfx_rect(x, y, TILE, TILE, with_alpha(card, alpha));
    gfx_text_fit(FONT_TILE, g->title, x + TILE / 2.0f, y + TILE / 2.0f + 9, TILE - 32, ALIGN_CENTER,
                 with_alpha(th->text, alpha));
  }
  /* a game still on an older runtime gets a small badge */
  if (!g->up_to_date) {
    gfx_circle(x + TILE - 22, y + 22, 13, with_alpha(rgb(255, 255, 255), alpha));
    gfx_circle(x + TILE - 22, y + 22, 10, with_alpha(th->accent, alpha));
  }
}

static void draw_frame(float x, float y, float w, float h, float alpha) {
  const Theme* th = &app.theme;
  gfx_round_frame(x - 4, y - 4, w + 8, h + 8, 1, 4,
                  with_alpha(app.dark ? th->bg : rgb(255, 255, 255), alpha));
  gfx_round_frame(x - 10, y - 10, w + 20, h + 20, 5, 6, with_alpha(th->accent_glow, alpha * 0.18f));
  gfx_round_frame(x - 9, y - 9, w + 18, h + 18, 4, 5, with_alpha(pulse_color(), alpha));
}

static void home_draw(const Input* in) {
  const Theme* th = &app.theme;
  gfx_clear(th->bg);
  float alpha = ease_out(H.intro / 0.25f);
  draw_status(alpha);

  float bump = bump_offset();
  int last = (int)H.scroll + VISIBLE + 2;
  if (last < 5)
    last = 5;
  for (int i = (int)H.scroll - 1; i < last; i++) {
    if (i < 0)
      continue;
    float t = ease_out((H.intro - 0.04f * (i - (int)H.scroll)) / 0.35f);
    float x = tile_x(i) + (1 - t) * 60 + (i == H.sel ? bump : 0);
    if (x > SCREEN_W || x + TILE < 0)
      continue;
    draw_tile(i, x, ROW_Y, alpha * t);
  }
  if (!H.focus_buttons) {
    float s = pop_scale();
    float fx = H.frame_x + bump, fw = TILE * s;
    draw_frame(fx - (fw - TILE) / 2, ROW_Y - (fw - TILE) / 2, fw, fw, alpha * ease_out(H.intro / 0.3f));
    char title[200];
    if (H.sel == 0)
      snprintf(title, sizeof title,
               app.ngames ? "Recompile a game" : "Recompile a game: pick the folder with exefs and romfs");
    else {
      const Game* g = &app.games[H.sel - 1];
      snprintf(title, sizeof title, "%s%s", g->title,
               !g->up_to_date ? "  -  older runtime, update it"
               : g->tcc       ? "  -  built with TCC (slower)"
                              : "");
    }
    gfx_text_fit(FONT_TITLE, title, H.frame_x + 29, 175, SCREEN_W - H.frame_x - 60, ALIGN_LEFT,
                 with_alpha(th->accent, alpha));
  }

  float x0 = SCREEN_W / 2.0f - (BTN_COUNT - 1) * BUTTON_PITCH / 2.0f;
  for (int i = 0; i < BTN_COUNT; i++) {
    float t = ease_out((H.intro - 0.12f - 0.03f * i) / 0.3f);
    float cx = x0 + i * BUTTON_PITCH, cy = BUTTON_Y + (1 - t) * 24;
    float a = alpha * t;
    int sel = H.focus_buttons && H.button == i;
    float s = sel ? pop_scale() : 1;
    gfx_shadow(cx - BUTTON_R, cy - BUTTON_R + 2, BUTTON_R * 2, BUTTON_R * 2, BUTTON_R, 2,
               with_alpha(rgb(0, 0, 0), a * 0.10f));
    if (sel) {
      gfx_circle_scaled(cx, cy, BUTTON_R + 9, s, with_alpha(pulse_color(), a));
      gfx_circle_scaled(cx, cy, BUTTON_R + 4, s, with_alpha(th->bg, a));
    }
    gfx_circle_scaled(cx, cy, BUTTON_R, s, with_alpha(th->button, a));
    gfx_icon_scaled(g_button_icons[i], cx, cy, i == BTN_SETTINGS ? 42 : 40, s, with_alpha(th->icon, a));
    if (i == BTN_UPDATE && outdated_games()) {
      /* how many games are waiting for the new runtime */
      char n[8];
      snprintf(n, sizeof n, "%d", outdated_games());
      gfx_circle(cx + 30, cy - 30, 14, with_alpha(th->accent, a));
      gfx_text(FONT_CLOCK_SMALL, n, cx + 30, cy - 23, ALIGN_CENTER, with_alpha(rgb(255, 255, 255), a));
    }
    if (sel)
      gfx_text(FONT_HINT, g_button_names[i], cx, BUTTON_Y - BUTTON_R - 22, ALIGN_CENTER,
               with_alpha(th->accent, alpha));
  }

  static const Hint game_hints[] = { { HINT_PLUS_MINUS, "Options" }, { HINT_A, "Start" } };
  static const Hint add_hints[] = { { HINT_A, "Recompile" } };
  static const Hint button_hints[] = { { HINT_A, "OK" } };
  if (H.focus_buttons)
    draw_bottom_bar(button_hints, 1, alpha, in);
  else if (H.sel == 0)
    draw_bottom_bar(add_hints, 1, alpha, in);
  else
    draw_bottom_bar(game_hints, 2, alpha, in);
}
