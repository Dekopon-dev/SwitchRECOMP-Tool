/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* checks on sound data in guest memory, and the PCM16 buffers audout gets, which come interleaved already */
#include "audio.h"
#include <math.h>

int guest_range_has(u64 address, u64 size, u32 perm) {
  if (!address || address >= AS_SIZE || size > AS_SIZE - address)
    return 0;
  while (size) {
    MemBlock b;
    mem_query(address, &b);
    if ((b.perm & perm) != perm || address < b.addr || address - b.addr >= b.size)
      return 0;
    u64 here = b.size - (address - b.addr);
    if (here > size)
      here = size;
    address += here;
    size -= here;
  }
  return 1;
}

int swr_audio_read_pcm16(u64 address, unsigned frames, unsigned channels, float volume, float* stereo) {
  enum {
    LEFT,
    RIGHT,
    CENTER,
    LFE,
    BACK_LEFT,
    BACK_RIGHT
  };
  if (frames > SWR_AUDIO_FRAMES || !channels || channels > AUDREN_MAX_CHANNELS)
    return 0;
  memset(stereo, 0, (size_t)frames * 2 * sizeof(float));
  if (!guest_range_has(address, (u64)frames * channels * sizeof(i16), PERM_R))
    return 0;
  const u8* pcm = GP(address);
  if (!isfinite(volume))
    volume = 0;
  for (unsigned f = 0; f < frames; f++) {
    i16 raw[AUDREN_MAX_CHANNELS] = { 0 };
    memcpy(raw, pcm + (u64)f * channels * sizeof(i16), channels * sizeof(i16));
    float ch[AUDREN_MAX_CHANNELS];
    for (unsigned i = 0; i < AUDREN_MAX_CHANNELS; i++)
      ch[i] = raw[i] / 32768.f;
    float l = ch[LEFT], r = channels > 1 ? ch[RIGHT] : ch[LEFT];
    if (channels == AUDREN_MAX_CHANNELS) {
      l += MINUS_3DB * (ch[CENTER] + ch[BACK_LEFT]) + .5f * ch[LFE];
      r += MINUS_3DB * (ch[CENTER] + ch[BACK_RIGHT]) + .5f * ch[LFE];
    }
    stereo[f * 2] = l * volume;
    stereo[f * 2 + 1] = r * volume;
  }
  return 1;
}
