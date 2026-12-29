/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* texture formats that the pc's gpu may not have, decoded on the cpu */
#ifndef SWR_TEXTURE_DECODE_H
#define SWR_TEXTURE_DECODE_H
#include "cpu.h"

/* bcn/bcn.cpp. kind is the number of the BC format */
int swr_bc_decode(int kind, const u8* src, u32 width, u32 height, u32* out);
/* astc.c. the block rows from first to end, as RGBA8 */
void astc_decode_rows(const u8* src, u32 width, u32 height, u32 block_width, u32 block_height, u8* out,
                      u32 first, u32 end);
#endif
