/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* frame generation with the user's Lossless.dll. lsfg_stub.c is for the builds without it */
#ifndef SWR_LSFG_H
#define SWR_LSFG_H
#include "glfn.h"

extern int g_lsfg_mult; /* lsfg_multiplier: 2 = x2, 3 = x3 */
extern int g_lsfg_height; /* lsfg_resolution */
extern float g_lsfg_target; /* it only works below this fps */

int lsfg_init(void);
int lsfg_ready(void);
int lsfg_context(u32 width, u32 height);
void lsfg_reset(void);
GLuint lsfg_in_tex(void); /* where the next frame goes */
int lsfg_process(int count, GLuint* textures);
void lsfg_debug_tex(GLuint* previous, GLuint* current, u32* width, u32* height);
#endif
