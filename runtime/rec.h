/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the F7 recorder, windows only (rec_win32.c). times are in 100 ns units, the way Media Foundation counts */
#ifndef SWR_REC_H
#define SWR_REC_H
#include "cpu.h"
#include <wchar.h>

int rec_open(const wchar_t* path, int width, int height, int fps);
void rec_close(void);
void rec_frame(const u8* nv12, i64 time, i64 duration);
void rec_audio_start(u64 guest_epoch);
void rec_audio(const float* stereo, unsigned frames, u64 guest_time);
int rec_failed(void);
void rec_watchdog(void);
#endif
