/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the buttons of a controller, as hid gives them to the game. HidNpadButton of libnx */
#ifndef SWR_NPAD_BUTTONS_H
#define SWR_NPAD_BUTTONS_H

#define NPAD_BUTTON_A (1ull << 0)
#define NPAD_BUTTON_B (1ull << 1)
#define NPAD_BUTTON_X (1ull << 2)
#define NPAD_BUTTON_Y (1ull << 3)
#define NPAD_BUTTON_STICK_L (1ull << 4)
#define NPAD_BUTTON_STICK_R (1ull << 5)
#define NPAD_BUTTON_L (1ull << 6)
#define NPAD_BUTTON_R (1ull << 7)
#define NPAD_BUTTON_ZL (1ull << 8)
#define NPAD_BUTTON_ZR (1ull << 9)
#define NPAD_BUTTON_PLUS (1ull << 10)
#define NPAD_BUTTON_MINUS (1ull << 11)
#define NPAD_BUTTON_LEFT (1ull << 12)
#define NPAD_BUTTON_UP (1ull << 13)
#define NPAD_BUTTON_RIGHT (1ull << 14)
#define NPAD_BUTTON_DOWN (1ull << 15)
/* a stick pushed past the half counts as a button too */
#define NPAD_BUTTON_STICK_L_LEFT (1ull << 16)
#define NPAD_BUTTON_STICK_L_UP (1ull << 17)
#define NPAD_BUTTON_STICK_L_RIGHT (1ull << 18)
#define NPAD_BUTTON_STICK_L_DOWN (1ull << 19)
#define NPAD_BUTTON_STICK_R_LEFT (1ull << 20)
#define NPAD_BUTTON_STICK_R_UP (1ull << 21)
#define NPAD_BUTTON_STICK_R_RIGHT (1ull << 22)
#define NPAD_BUTTON_STICK_R_DOWN (1ull << 23)

#endif
