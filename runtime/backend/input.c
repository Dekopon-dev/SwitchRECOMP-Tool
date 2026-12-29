/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* turns the keys that are down into a controller */
#include "common.h"

#define STICK_DEAD_ZONE 7000

u64 key_from_letter(int key) {
  switch (key) {
    case 'X':
    case ' ':
      return NPAD_BUTTON_A;
    case 'Z':
      return NPAD_BUTTON_B;
    case 'C':
      return NPAD_BUTTON_X;
    case 'V':
      return NPAD_BUTTON_Y;
    case 'Q':
      return NPAD_BUTTON_L;
    case 'E':
      return NPAD_BUTTON_R;
    case '1':
      return NPAD_BUTTON_ZL;
    case '3':
      return NPAD_BUTTON_ZR;
    case 'A':
      return KEY_STICK_L_LEFT;
    case 'W':
      return KEY_STICK_L_UP;
    case 'D':
      return KEY_STICK_L_RIGHT;
    case 'S':
      return KEY_STICK_L_DOWN;
    case 'J':
      return KEY_STICK_R_LEFT;
    case 'I':
      return KEY_STICK_R_UP;
    case 'L':
      return KEY_STICK_R_RIGHT;
    case 'K':
      return KEY_STICK_R_DOWN;
  }
  return 0;
}

static i32 axis(u64 keys, u64 negative, u64 positive) {
  return (keys & positive ? STICK_MAX : 0) - (keys & negative ? STICK_MAX : 0);
}

PadState pad_from_keys(u64 keys) {
  return (PadState){
    .buttons = keys & (KEY_STICK_L_LEFT - 1),
    .lx = axis(keys, KEY_STICK_L_LEFT, KEY_STICK_L_RIGHT),
    .ly = axis(keys, KEY_STICK_L_DOWN, KEY_STICK_L_UP),
    .rx = axis(keys, KEY_STICK_R_LEFT, KEY_STICK_R_RIGHT),
    .ry = axis(keys, KEY_STICK_R_DOWN, KEY_STICK_R_UP),
  };
}

static i32 without_dead_zone(i32 v) {
  return v > -STICK_DEAD_ZONE && v < STICK_DEAD_ZONE ? 0 : v;
}

void pad_add_sticks(PadState* pad, i32 lx, i32 ly, i32 rx, i32 ry) {
  if (!pad->lx && !pad->ly) {
    pad->lx = without_dead_zone(lx);
    pad->ly = without_dead_zone(ly);
  }
  if (!pad->rx && !pad->ry) {
    pad->rx = without_dead_zone(rx);
    pad->ry = without_dead_zone(ry);
  }
}
