/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ progress page */

static void recompile(const char* src) {
  char ex[MAX_PATH];
  snprintf(ex, sizeof ex, "%s\\exefs", src);
  if (!file_exists(ex) && !(strlen(src) > 4 && !_stricmp(src + strlen(src) - 4, ".nro"))) {
    dialog_open(DLG_INFO, "That folder has no exefs inside.",
                "Pick the folder that has exefs and romfs (extracted with hactool).", "OK", NULL);
    return;
  }
  job_start(src);
  app.screen = SCREEN_PROGRESS;
}

static void progress_update(Input* in, float dt) {
  job_poll();
  J.shown += (J.progress - J.shown) * (1 - expf(-dt * 6));
  if (J.running) {
    if (in->b || in->back)
      job_cancel();
    return;
  }
  if (in->a || in->b || in->back || in->click) {
    int made = -1;
    load_games(gfx_renderer());
    for (int i = 0; i < app.ngames; i++)
      if (J.ok && !strcmp(app.games[i].name, J.made))
        made = i;
    if (made >= 0) {
      H.sel = made + 1;
      H.first = H.sel > VISIBLE - 1 ? H.sel - VISIBLE + 1 : 0;
      H.focus_buttons = 0;
    }
    home_enter();
  }
}

static void progress_draw(const Input* in) {
  const Theme* th = &app.theme;
  gfx_clear(th->bg);
  Color text = with_alpha(th->text, 1);
  gfx_icon(ICON_REFRESH, 74, 60, 40, th->icon);
  gfx_text_fit(FONT_HEADER, J.header, 112, 71, SCREEN_W - 160, ALIGN_LEFT, text);
  gfx_rect(30, 88, 1220, 1, th->line);

  gfx_text_fit(FONT_TITLE, J.phase, SCREEN_W / 2.0f, 200, 1100, ALIGN_CENTER,
               J.finished && !J.ok ? th->text : th->accent);
  /* bar */
  float bx = 190, by = 240, bw = 900, bh = 14;
  gfx_round_rect(bx, by, bw, bh, 7, th->dim);
  float f = J.shown < 0 ? 0 : J.shown > 1 ? 1 : J.shown;
  if (f > 0.01f)
    gfx_round_rect(bx, by, bw * f, bh, 7, J.finished && !J.ok ? th->text_dim : pulse_color());
  char pct[64];
  int secs = (int)(app.now - J.t0);
  snprintf(pct, sizeof pct, "%d%%   %d:%02d", (int)(f * 100 + 0.5f), secs / 60, secs % 60);
  gfx_text(FONT_HINT, pct, SCREEN_W / 2.0f, 290, ALIGN_CENTER, th->text_dim);

  /* what the recompiler says, last lines */
  gfx_round_rect(90, 320, 1100, 300, 6, app.dark ? rgb(58, 58, 58) : rgb(245, 245, 245));
  for (int i = 0; i < J.nlines && i < 9; i++)
    gfx_text_fit(FONT_BODY, J.lines[J.nlines > 9 ? J.nlines - 9 + i : i], 110, 356 + i * 30, 1060, ALIGN_LEFT,
                 th->text_dim);

  static const Hint run_hints[] = { { HINT_B, "Cancel" } };
  static const Hint done_hints[] = { { HINT_A, "OK" } };
  draw_bottom_bar(J.running ? run_hints : done_hints, 1, 1, in);
}
