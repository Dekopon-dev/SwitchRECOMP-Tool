/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the software keyboard: default text shared by both modes, and the inline one (the game draws its own text
 * field) */
#ifndef SWR_KEYBOARD_H
#define SWR_KEYBOARD_H
#include "services.h"

#define KEYBOARD_TEXT_MAX 32 /* characters the player can type in the runtime's text window */

/* keyboard_text= of the ini as UTF-16, at most max characters plus the terminator. gives back the length */
int keyboard_default_text(u16* out, int max);

/* the inline keyboard belongs to one applet accessor at a time */
void inline_keyboard_start(const SvcObj* accessor);
int inline_keyboard_request(const SvcObj* accessor, const SvcObj* storage); /* 1 when the game closed it */
int inline_keyboard_owned_by(const SvcObj* accessor);
SvcObj* inline_keyboard_pop(int finished); /* the next reply, NULL when there is none yet */
KEvent* inline_keyboard_event(const SvcObj* accessor);
#endif
