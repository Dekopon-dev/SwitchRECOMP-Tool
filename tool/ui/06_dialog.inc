/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* part of main.c, which includes the parts in order */
/* ------------------------------------------------------------------ dialog (on top of any screen) */

static struct {
  int open, sel, nbuttons, kind;
  float t;
  char title[200], text[300];
  const char* buttons[2];
} D;
enum {
  DLG_INFO,
  DLG_UPDATE_ALL,
  DLG_CLOSE
};

static void dialog_open(int kind, const char* title, const char* text, const char* b0, const char* b1) {
  D.open = 1;
  D.kind = kind;
  D.t = 0;
  D.sel = b1 ? 1 : 0;
  D.nbuttons = b1 ? 2 : 1;
  snprintf(D.title, sizeof D.title, "%s", title);
  snprintf(D.text, sizeof D.text, "%s", text ? text : "");
  D.buttons[0] = b0;
  D.buttons[1] = b1;
}

static void dialog_rect(float* x, float* y, float* w, float* h) {
  *w = 680;
  *h = 268;
  *x = (SCREEN_W - *w) / 2;
  *y = (SCREEN_H - *h) / 2 + (1 - ease_out(D.t / 0.18f)) * 20;
}

static void dialog_confirmed(int kind);

static void dialog_update(Input* in, float dt) {
  D.t += dt;
  float x, y, w, h;
  dialog_rect(&x, &y, &w, &h);
  float by = y + h - 84, bw = w / D.nbuttons;
  if (in->moved && inside(in->mx, in->my, x, by, w, 84))
    D.sel = (int)((in->mx - x) / bw);
  if ((in->left || in->right) && D.nbuttons == 2)
    D.sel ^= 1;
  int pressed = in->a;
  if (in->click) {
    if (inside(in->mx, in->my, x, by, w, 84)) {
      D.sel = (int)((in->mx - x) / bw);
      pressed = 1;
    } else if (!inside(in->mx, in->my, x, y, w, h)) {
      D.open = 0;
      return;
    } /* click outside = cancel */
  }
  if (in->b || in->back) {
    D.open = 0;
    return;
  }
  if (pressed) {
    D.open = 0;
    if (D.nbuttons == 1 || D.sel == 1)
      dialog_confirmed(D.kind);
  }
}

static void dialog_draw(void) {
  const Theme* th = &app.theme;
  float t = ease_out(D.t / 0.18f);
  gfx_rect(0, 0, SCREEN_W, SCREEN_H, with_alpha(rgb(0, 0, 0), 0.55f * t));
  float x, y, w, h;
  dialog_rect(&x, &y, &w, &h);
  Color panel = app.dark ? rgb(70, 70, 70) : rgb(255, 255, 255);
  gfx_round_rect(x, y, w, h, 6, with_alpha(panel, t));
  gfx_text_fit(FONT_BODY, D.title, x + w / 2, y + 96, w - 60, ALIGN_CENTER, with_alpha(th->text, t));
  gfx_text_fit(FONT_BODY, D.text, x + w / 2, y + 132, w - 60, ALIGN_CENTER, with_alpha(th->text_dim, t));
  float by = y + h - 84;
  gfx_rect(x, by, w, 1, with_alpha(th->dim, t));
  if (D.nbuttons == 2)
    gfx_rect(x + w / 2, by, 1, 84, with_alpha(th->dim, t));
  float bw = w / D.nbuttons;
  for (int i = 0; i < D.nbuttons; i++) {
    float bx = x + i * bw;
    if (D.sel == i)
      gfx_round_frame(bx + 6, by + 6, bw - 12, 72, 4, 4, with_alpha(pulse_color(), t));
    gfx_text(FONT_HINT, D.buttons[i], bx + bw / 2, by + 51, ALIGN_CENTER, with_alpha(th->accent, t));
  }
}
