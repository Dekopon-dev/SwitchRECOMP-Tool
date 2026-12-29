/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ list pages */

#define ROW_H 64
#define LIST_Y 116
#define LIST_X 90
#define LIST_W 1100
#define LIST_ROWS 8 /* rows that fit above the bottom bar */

enum {
  ACT_NONE,
  ACT_START,
  ACT_RECOMPILE,
  ACT_UPDATE,
  ACT_FOLDER,
  ACT_TOOL,
  ACT_ICON,
  ACT_ICON_RESET,
  ACT_GAMES_DIR,
  ACT_MUSIC
};

typedef struct {
  const char* label;
  const char* key;
  const char* const* values;
  const char* const* names;
  int count, def, cur;
  int action;
  char value_text[160]; /* actions show this on the right */
} Row;

static const char* const k_off_on[] = { "0", "1" };
static const char* const n_off_on[] = { "Off", "On" };
static const char* const k_on_off[] = { "1", "0" };
static const char* const n_on_off[] = { "On", "Off" };
static const char* const k_docked[] = { "0", "1" };
static const char* const n_docked[] = { "Handheld (1280x720)", "TV (1920x1080)" };
static const char* const k_res[] = { "0.5", "0.75", "1", "1.5", "2", "3", "4" };
static const char* const n_res[] = { "x0.5", "x0.75", "x1 (native)", "x1.5", "x2", "x3", "x4" };
static const char* const n_fps[] = { "60 FPS", "Unlimited" };
static const char* const k_lang[] = { "0", "1", "2",  "3",  "4",  "5",  "6", "7",
                                      "8", "9", "10", "11", "12", "13", "14" };
static const char* const n_lang[] = { "Japanese",     "English (US)",    "French",
                                      "German",       "Italian",         "Spanish",
                                      "Chinese",      "Korean",          "Dutch",
                                      "Portuguese",   "Russian",         "Taiwanese",
                                      "English (UK)", "French (Canada)", "Spanish (Latin America)" };
static const char* const k_cc[] = { "gcc", "tcc" };
static const char* const n_cc[] = { "GCC (slower to build, faster game)",
                                    "TCC (builds in seconds, slower game)" };
static const char* const k_music_vol[] = { "0.1", "0.25", "0.5", "0.75", "1" };
static const char* const n_music_vol[] = { "10%", "25%", "50%", "75%", "100%" };
static const char* const k_memory[] = { "0", "4", "6", "8" };
static const char* const n_memory[] = { "Automatic", "4 GB", "6 GB", "8 GB" };
static const char* const k_theme[] = { "light", "dark" };
static const char* const n_theme[] = { "Basic White", "Basic Black" };
static const char* const n_clock[] = { "12-hour", "24-hour" };

#define ROW(label, key, k, n, def)                                                                           \
  { label, key, k, n, (int)(sizeof(k) / sizeof(k[0])), def, def, ACT_NONE, "" }
#define ACTION(label, act)                                                                                   \
  { label, NULL, NULL, NULL, 0, 0, 0, act, "" }

static const Row k_game_rows[] = {
  ACTION("Start", ACT_START),
  ACTION("Runtime", ACT_UPDATE),
  ACTION("Recompile the game code", ACT_RECOMPILE),
  ACTION("Open its folder", ACT_FOLDER),
  ACTION("Icon", ACT_ICON),
  ACTION("Use the game's own icon", ACT_ICON_RESET),
  ROW("Console mode", "docked", k_docked, n_docked, 0),
  ROW("Full screen", "fullscreen", k_on_off, n_on_off, 0),
  ROW("Resolution", "resolution", k_res, n_res, 2),
  ROW("Dynamic resolution", "dynamic_resolution", k_off_on, n_off_on, 0),
  ROW("Shadows", "shadows", k_on_off, n_on_off, 0),
  ROW("Frame rate", "fps_limit", k_on_off, n_fps, 0),
  ROW("Frame generation", "lsfg", k_off_on, n_off_on, 0),
  ROW("Language", "language", k_lang, n_lang, 1),
  ROW("Game memory", "memory_gb", k_memory, n_memory, 0),
};

static const Row k_settings_rows[] = {
  ACTION("Games folder", ACT_GAMES_DIR),
  ROW("Compiler", "compiler", k_cc, n_cc, 0),
  ROW("Optimize for this CPU (GCC)", "native", k_off_on, n_off_on, 0),
  ROW("Theme", "theme", k_theme, n_theme, 0),
  ROW("Clock", "clock_24h", k_off_on, n_clock, 0),
  ACTION("Background music file", ACT_MUSIC),
  ROW("Background music", "music_enabled", k_off_on, n_off_on, 0),
  ROW("Music volume", "music_volume", k_music_vol, n_music_vol, 1),
  ACTION("Runtime in this package", ACT_TOOL),
  ACTION("About", ACT_TOOL),
};

static struct {
  Row rows[16];
  int nrows, sel, top, game, closing; /* game < 0: the tool's settings */
  char header[200], ini[MAX_PATH];
  float t, sel_y, top_y, pop;
} L;

static void list_refresh_values(void) {
  for (int i = 0; i < L.nrows; i++) {
    Row* r = &L.rows[i];
    if (r->action == ACT_MUSIC) {
      char file[MAX_PATH];
      ini_get(L.ini, "music_file", file, sizeof file);
      const char* slash = strrchr(file, '\\');
      if (!slash)
        slash = strrchr(file, '/');
      snprintf(r->value_text, sizeof r->value_text, "%s",
               file[0] ? (slash ? slash + 1 : file) : "Choose WAV, OGG or MP3...");
    } else if (r->action == ACT_UPDATE) {
      const Game* g = &app.games[L.game];
      snprintf(r->value_text, sizeof r->value_text, g->up_to_date ? "Latest (%s)" : "Older: update to %s",
               app.version);
    } else if (r->action == ACT_RECOMPILE) {
      const Game* g = &app.games[L.game];
      snprintf(r->value_text, sizeof r->value_text, "%s%s", g->tcc ? "Built with TCC: " : "",
               app.gcc ? "with GCC" : "with TCC");
    } else if (r->action == ACT_ICON) {
      snprintf(r->value_text, sizeof r->value_text, "%s",
               app.games[L.game].custom_icon ? "Custom picture: change it" : "Choose a picture...");
    } else if (r->action == ACT_ICON_RESET) {
      snprintf(r->value_text, sizeof r->value_text, "%s",
               app.games[L.game].custom_icon ? "Restore"
               : app.games[L.game].icon      ? "In use"
                                             : "The dump has none");
    } else if (r->action == ACT_GAMES_DIR) {
      snprintf(r->value_text, sizeof r->value_text, "%s", app.games_dir);
    } else if (r->action == ACT_TOOL) {
      if (!strcmp(r->label, "About"))
        snprintf(r->value_text, sizeof r->value_text, "SwitchRecomp by MZ Labs");
      else
        snprintf(r->value_text, sizeof r->value_text, "%s", app.version);
    }
  }
}

static void open_page(const Row* rows, int n, int game, const char* header, const char* ini) {
  memcpy(L.rows, rows, sizeof(Row) * n);
  L.nrows = n;
  L.game = game;
  L.sel = L.top = 0;
  L.t = 0;
  L.pop = 1;
  L.closing = 0;
  L.sel_y = LIST_Y;
  L.top_y = 0;
  snprintf(L.header, sizeof L.header, "%s", header);
  snprintf(L.ini, sizeof L.ini, "%s", ini);
  for (int i = 0; i < n; i++) {
    Row* r = &L.rows[i];
    if (!r->key)
      continue;
    char v[256];
    ini_get(ini, r->key, v, sizeof v);
    for (int k = 0; k < r->count; k++)
      if (v[0] && !strcmp(v, r->values[k]))
        r->cur = k;
  }
  list_refresh_values();
  app.screen = SCREEN_LIST;
}

static void list_open_game(int game) {
  char header[200], ini[MAX_PATH];
  snprintf(header, sizeof header, "Options: %s", app.games[game].title);
  game_file(ini, sizeof ini, &app.games[game], ".ini");
  open_page(k_game_rows, sizeof k_game_rows / sizeof k_game_rows[0], game, header, ini);
}

static void list_open_settings(void) {
  char ini[MAX_PATH];
  tool_ini(ini, sizeof ini);
  open_page(k_settings_rows, sizeof k_settings_rows / sizeof k_settings_rows[0], -1, "Settings", ini);
}

static void load_settings(void) {
  char ini[MAX_PATH], v[64];
  tool_ini(ini, sizeof ini);
  ini_get(ini, "compiler", v, sizeof v);
  app.gcc = strcmp(v, "tcc") != 0;
  ini_get(ini, "native", v, sizeof v);
  app.native = !strcmp(v, "1");
  ini_get(ini, "theme", v, sizeof v);
  theme_apply(!strcmp(v, "dark"));
  ini_get(ini, "clock_24h", v, sizeof v);
  app.clock_24h = !strcmp(v, "1");
  char song[MAX_PATH], enabled[32], volume[32];
  ini_get(ini, "music_file", song, sizeof song);
  ini_get(ini, "music_enabled", enabled, sizeof enabled);
  ini_get(ini, "music_volume", volume, sizeof volume);
  music_config(song, !strcmp(enabled, "1"), volume[0] ? (float)atof(volume) : .25f);
  char gd[MAX_PATH];
  if (ini_get(ini, "games_dir", gd, sizeof gd) && gd[0]) {
    size_t l = strlen(gd);
    snprintf(app.games_dir, sizeof app.games_dir, "%s%s", gd,
             gd[l - 1] == '\\' || gd[l - 1] == '/' ? "" : "\\");
  } else
    snprintf(app.games_dir, sizeof app.games_dir, "%sgames\\", app.here);
#ifndef _WIN32
  px_inplace(app.games_dir);
#endif
}

static void load_games(SDL_Renderer* r);
static void reload_keep_sel(void) {
  char name[128], dir[MAX_PATH];
  snprintf(name, sizeof name, "%s", app.games[L.game].name);
  snprintf(dir, sizeof dir, "%s", app.games[L.game].dir);
  load_games(gfx_renderer());
  for (int i = 0; i < app.ngames; i++)
    if (!strcmp(app.games[i].name, name) && !strcmp(app.games[i].dir, dir))
      L.game = i;
}

static void list_action(Row* r) {
  Game* g = L.game >= 0 ? &app.games[L.game] : NULL;
  switch (r->action) {
    case ACT_MUSIC: {
      char file[MAX_PATH] = { 0 };
#ifdef _WIN32
      OPENFILENAMEA of = { 0 };
      of.lStructSize = sizeof of;
      of.lpstrFilter = "Music (WAV, OGG, MP3)\0*.wav;*.ogg;*.mp3\0All files\0*.*\0";
      of.lpstrFile = file;
      of.nMaxFile = MAX_PATH;
      of.lpstrTitle = "Choose background music";
      of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
      if (GetOpenFileNameA(&of)) {
#else
      if (px_dialog(file, sizeof file, "Choose background music", 0,
                    "--file-filter='Music | *.wav *.ogg *.mp3' --file-filter='All files | *'",
                    "'*.wav *.ogg *.mp3|Music'") > 0) {
#endif
        if (music_load(file)) {
          ini_set(L.ini, "music_file", file);
          ini_set(L.ini, "music_enabled", "1");
          for (int j = 0; j < L.nrows; j++)
            if (L.rows[j].key && !strcmp(L.rows[j].key, "music_enabled"))
              L.rows[j].cur = 1;
          load_settings();
        } else
          dialog_open(DLG_INFO, "Could not play this music file.", music_error(), "OK", NULL);
      }
      break;
    }
    case ACT_START:
      launch_game(g);
      break;
    case ACT_FOLDER:
      open_folder(g);
      break;
    case ACT_UPDATE:
      if (g->up_to_date)
        dialog_open(DLG_INFO, "This game already has the latest runtime.", app.version, "OK", NULL);
      else if (update_game(g))
        dialog_open(DLG_INFO, "Updated to the latest runtime.",
                    "Saves, options and game code were not touched.", "OK", NULL);
      else
        dialog_open(DLG_INFO, "Could not replace the .exe.", "Close the game and try again.", "OK", NULL);
      break;
    case ACT_ICON: {
      char file[MAX_PATH];
      if (pick_file(file, "Pick a picture for this game")) {
        if (set_custom_icon(g, file)) {
          reload_keep_sel();
          g = &app.games[L.game];
        } else
          dialog_open(DLG_INFO, "That file is not a picture SwitchRecomp can read.", "Use a JPG, PNG or BMP.",
                      "OK", NULL);
      }
      break;
    }
    case ACT_ICON_RESET:
      if (g->custom_icon) {
        restore_icon(g);
        reload_keep_sel();
      }
      break;
    case ACT_GAMES_DIR: {
      char dir[MAX_PATH];
      if (pick_folder(dir, "Pick the games folder (subfolders count too)")) {
        char ini[MAX_PATH];
        tool_ini(ini, sizeof ini);
        ini_set(ini, "games_dir", dir);
        load_settings();
        load_games(gfx_renderer());
        H.sel = H.first = 0;
      }
      break;
    }
    case ACT_RECOMPILE: {
      char dir[MAX_PATH];
      if (g->src[0] && file_exists(g->src))
        recompile(g->src);
      else if (pick_folder(dir, "Pick this game's dump: the folder with exefs and romfs inside"))
        recompile(dir);
      break;
    }
  }
  list_refresh_values();
}

static void change(int dir) {
  Row* r = &L.rows[L.sel];
  if (r->action) {
    if (dir > 0)
      list_action(r);
    L.pop = 0;
    return;
  }
  if (!r->key || r->count < 2)
    return;
  r->cur = (r->cur + dir + r->count) % r->count;
  ini_set(L.ini, r->key, r->values[r->cur]);
  if (L.game < 0)
    load_settings();
  list_refresh_values();
  L.pop = 0;
}

static void list_select(int i) {
  if (i < 0 || i >= L.nrows || i == L.sel)
    return;
  L.sel = i;
  if (L.sel < L.top)
    L.top = L.sel;
  if (L.sel > L.top + LIST_ROWS - 1)
    L.top = L.sel - LIST_ROWS + 1;
  L.pop = 0;
}

static void list_update(Input* in, float dt) {
  L.t += dt;
  L.pop += dt;
  L.sel_y += (LIST_Y + L.sel * ROW_H - L.sel_y) * (1 - expf(-dt * 22));
  L.top_y += ((float)L.top - L.top_y) * (1 - expf(-dt * 18));
  if (L.closing) {
    if (L.t > 0.16f)
      home_enter();
    return;
  }
  if (in->moved || in->click || in->rclick) {
    float rel = in->my - LIST_Y + L.top_y * ROW_H;
    if (in->mx >= LIST_X && in->mx < LIST_X + LIST_W && in->my >= LIST_Y && in->my < 640 && rel >= 0) {
      int i = (int)(rel / ROW_H);
      if (i < L.nrows) {
        list_select(i);
        if (in->click)
          change(+1);
        if (in->rclick)
          change(-1);
      }
    }
  }
  if (in->wheel) {
    L.top -= in->wheel;
    int maxtop = L.nrows > LIST_ROWS ? L.nrows - LIST_ROWS : 0;
    if (L.top < 0)
      L.top = 0;
    if (L.top > maxtop)
      L.top = maxtop;
  }
  if (in->up && L.sel > 0)
    list_select(L.sel - 1);
  if (in->down && L.sel < L.nrows - 1)
    list_select(L.sel + 1);
  if (in->left)
    change(-1);
  if (in->right || in->a)
    change(+1);
  if (in->b || in->back) {
    L.closing = 1;
    L.t = 0;
  }
}

static void list_draw(const Input* in) {
  const Theme* th = &app.theme;
  gfx_clear(th->bg);
  float alpha = L.closing ? 1 - ease_out(L.t / 0.16f) : ease_out(L.t / 0.2f);
  float slide = L.closing ? 0 : (1 - ease_out(L.t / 0.25f)) * 30;
  Color text = with_alpha(th->text, alpha);
  gfx_icon(L.game < 0 ? ICON_GEAR : ICON_HANDHELD, 74, 60, L.game < 0 ? 38 : 50, with_alpha(th->icon, alpha));
  gfx_text_fit(FONT_HEADER, L.header, 112, 71, SCREEN_W - 160, ALIGN_LEFT, text);
  gfx_rect(30, 88, 1220, 1, with_alpha(th->line, alpha));

  SDL_Rect clip = { 0, LIST_Y - 8, SCREEN_W, 640 - LIST_Y };
  SDL_RenderSetClipRect(gfx_renderer(), &clip);
  float off = L.top_y * ROW_H;
  for (int i = 0; i < L.nrows; i++) {
    const Row* r = &L.rows[i];
    float y = LIST_Y + i * ROW_H + slide - off;
    if (y < LIST_Y - ROW_H || y > 640)
      continue;
    if (i > 0)
      gfx_rect(LIST_X, y, LIST_W, 1, with_alpha(th->dim, alpha));
    gfx_text(FONT_BODY, r->label, LIST_X + 24, y + 41, ALIGN_LEFT, text);
    const char* v = r->action ? r->value_text : r->names[r->cur];
    Color vc = r->action == ACT_TOOL ? th->text_dim : th->accent;
    gfx_text_fit(FONT_BODY, v, LIST_X + LIST_W - 24, y + 41, LIST_W / 2, ALIGN_RIGHT, with_alpha(vc, alpha));
  }
  float s = L.pop > 0.5f ? 0 : 3 * expf(-L.pop * 12) * cosf(L.pop * 24);
  float y = L.sel_y + slide - off;
  gfx_round_frame(LIST_X - 4 - s, y - 2 - s, LIST_W + 8 + 2 * s, ROW_H + 4 + 2 * s, 4, 5,
                  with_alpha(pulse_color(), alpha));
  SDL_RenderSetClipRect(gfx_renderer(), NULL);

  /* more rows below / above */
  if (L.top + LIST_ROWS < L.nrows)
    gfx_text(FONT_HINT, "...", SCREEN_W / 2.0f, 636, ALIGN_CENTER, with_alpha(th->text_dim, alpha));

  const Row* r = &L.rows[L.sel];
  static const Hint change_hints[] = { { HINT_B, "Back" }, { HINT_A, "Change" } };
  static const Hint ok_hints[] = { { HINT_B, "Back" }, { HINT_A, "OK" } };
  draw_bottom_bar(r->action ? ok_hints : change_hints, 2, alpha, in);
}
