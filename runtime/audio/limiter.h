/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* peak limiter for both channels at once: goes down right away, comes back in about 100 ms. it runs before
   the samples become 16 bits, so loud mixes don't clip */
#ifndef SWR_LIMITER_H
#define SWR_LIMITER_H
#include <math.h>

#define LIMITER_CEILING .95f
#define LIMITER_RELEASE_FRAMES 4800.f

/* the gain for this packet, from the one the packet before had */
static inline float limiter_gain(const float* pcm, unsigned frames, float previous) {
  float peak = 0;
  for (unsigned i = 0; i < frames * 2; i++)
    if (isfinite(pcm[i]) && fabsf(pcm[i]) > peak)
      peak = fabsf(pcm[i]);
  float allowed = peak > LIMITER_CEILING ? LIMITER_CEILING / peak : 1.f;
  float released = 1.f - (1.f - previous) * expf(-(float)frames / LIMITER_RELEASE_FRAMES);
  return allowed < released ? allowed : released;
}
#endif
