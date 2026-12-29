/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* FNV-1a, 64 bits */
#ifndef SWR_FNV_H
#define SWR_FNV_H
#include "cpu.h"

#define FNV1A_OFFSET_BASIS 14695981039346656037ull
/* the basis without its last digit. screenshots and the shader files of the games already have hashes made
 * with it */
#define FNV1A_SHORT_BASIS 1469598103934665603ull
#define FNV1A_PRIME 1099511628211ull

static inline u64 fnv1a(u64 hash, const void* data, size_t size) {
  for (const u8 *p = data, *end = p + size; p < end; p++)
    hash = (hash ^ *p) * FNV1A_PRIME;
  return hash;
}
#endif
