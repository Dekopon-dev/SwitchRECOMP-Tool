/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* helpers that get compiled into the game code module: FP with the exact arm behaviour (saturation, NaN
   handling, min/max, recip estimates), the AdvSIMD ops not emitted inline, crypto (AES/SHA/CRC/PMULL) and
   sysregs. no libm on purpose, this has to build the same with gcc, clang and tcc */
#include "cpu.h"

#include "cpu_helpers/01_rounding.inc"
#include "cpu_helpers/02_min_max.inc"
#include "cpu_helpers/03_advsimd.inc"
