/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ shared drawing */

static void draw_status(float alpha) {
  const Theme* th = &app.theme;
  Color text = with_alpha(th->text, alpha);
  time_t now = time(NULL);
  struct tm* tm = localtime(&now);
  char hm[16];
  float right = 1098;
  if (app.clock_24h)
    snprintf(hm, sizeof hm, "%d:%02d", tm->tm_hour, tm->tm_min);
  else {
    int h = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
    snprintf(hm, sizeof hm, "%d:%02d", h, tm->tm_min);
    right -= gfx_text(FONT_CLOCK_SMALL, tm->tm_hour < 12 ? "AM" : "PM", right, 75, ALIGN_RIGHT, text) + 3;
  }
  gfx_text(FONT_CLOCK, hm, right, 75, ALIGN_RIGHT, text);
  gfx_icon(ICON_WIFI, 1136, 63, 27, with_alpha(th->dim, alpha));
  gfx_circle(1136, 72, 3.5f, text);
  int pct = 100, charging = 1;
#ifdef _WIN32
  SYSTEM_POWER_STATUS ps;
  if (GetSystemPowerStatus(&ps) && !(ps.BatteryFlag & 128) && ps.BatteryLifePercent <= 100) {
    pct = ps.BatteryLifePercent;
    charging = ps.ACLineStatus == 1;
  }
#else
  px_battery(&pct, &charging);
#endif
  gfx_battery(1175, 55, pct, charging, text);
}

typedef enum {
  HINT_A,
  HINT_B,
  HINT_PLUS_MINUS
} HintButton;
typedef struct {
  HintButton button;
  const char* label;
} Hint;
/* where the hints were drawn, so a click on one acts like the button */
static struct {
  float x, w;
  HintButton b;
} g_hint_hit[4];
static int g_nhint_hit;

static void draw_button_glyph(HintButton b, float x, float baseline, Color c, Color bg) {
  if (b == HINT_PLUS_MINUS) {
    float w = 0;
    gfx_icon(ICON_MINUS, x + 10, baseline - 8, 20, c);
    w += 21;
    w += gfx_text(FONT_HINT, "/", x + w, baseline, ALIGN_LEFT, c) + 1;
    gfx_icon(ICON_PLUS, x + w + 10, baseline - 8, 20, c);
    return;
  }
  gfx_circle(x + 12, baseline - 7, 12, c);
  gfx_text(FONT_BODY_BOLD, b == HINT_A ? "A" : "B", x + 12, baseline - 0.5f, ALIGN_CENTER, bg);
}

static void draw_bottom_bar(const Hint* hints, int n, float alpha, const Input* in) {
  const Theme* th = &app.theme;
  Color c = with_alpha(th->text, alpha);
  gfx_rect(30, 647, 1220, 1, with_alpha(th->line, alpha));
  gfx_icon(ICON_HANDHELD, 89, 684, 68, with_alpha(app.dark ? th->text : rgb(70, 70, 70), alpha));
  float x = 1218;
  g_nhint_hit = 0;
  for (int i = n - 1; i >= 0; i--) {
    float lw = gfx_text_width(FONT_HINT, hints[i].label);
    float gw = hints[i].button == HINT_PLUS_MINUS ? 62 : 24;
    float start = x - lw - 12 - gw;
    if (in && inside(in->mx, in->my, start - 10, 658, x - start + 20, 50))
      gfx_round_rect(start - 10, 662, x - start + 20, 42, 6, with_alpha(th->dim, alpha * 0.6f));
    draw_button_glyph(hints[i].button, start, 691, c, th->bg);
    gfx_text(FONT_HINT, hints[i].label, x, 691, ALIGN_RIGHT, c);
    if (g_nhint_hit < 4) {
      g_hint_hit[g_nhint_hit].x = start - 10;
      g_hint_hit[g_nhint_hit].w = x - start + 20;
      g_hint_hit[g_nhint_hit].b = hints[i].button;
      g_nhint_hit++;
    }
    x = start - 44;
  }
}

/* a click on a hint of the bottom bar becomes that button */
static void hint_clicks(Input* in) {
  if (!in->click || in->my < 658 || in->my > 708)
    return;
  for (int i = 0; i < g_nhint_hit; i++)
    if (in->mx >= g_hint_hit[i].x && in->mx < g_hint_hit[i].x + g_hint_hit[i].w) {
      in->click = 0;
      if (g_hint_hit[i].b == HINT_A)
        in->a = 1;
      else if (g_hint_hit[i].b == HINT_B)
        in->b = 1;
      else
        in->opts = 1;
    }
}
