/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* lists the vp9 frames of a .webm file */
#ifndef SWR_WEBM_H
#define SWR_WEBM_H
#include "cpu.h"

typedef struct {
  u32 offset, size; /* in the file */
} WebmFrame;

typedef struct {
  WebmFrame* frames; /* from malloc */
  u32 count;
  u32 track; /* 0 when the file has no vp9 track */
} WebmIndex;

WebmIndex webm_index(const u8* file, u64 size);
#endif
