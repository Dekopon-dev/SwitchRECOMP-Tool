/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* renderer=vulkan_native: ScarletNX's gpu front end and vulkan renderer. without it in the build these do
 * nothing */
#ifndef SWR_SNXVK_GLUE_H
#define SWR_SNXVK_GLUE_H
#include "cpu.h"

extern int g_snxvk_want; /* the .ini asks for it */
extern int g_snxvk_on; /* it started, so submits and presents go to it */

void snxvk_ini(const char* value);
void snxvk_ini_debug(const char* key, const char* value);
void snxvk_gpu_init(void);
int snxvk_start(void);
void snxvk_exit(void);
void snxvk_tick(int tick); /* 60 times a second. it saves the pipeline cache now and then */

void snxvk_submit(const void* entries, u32 n, u32 channel, u32 incs, u32 wait_id, u32 wait_value, u32 syncpt);
void snxvk_kick(void);
void snxvk_present(u64 address, u32 width, u32 height, u32 pitch, u32 layout, u32 block_height_log2,
                   u32 pixel_format);
u64 snxvk_screenshot(const char* path);

/* around a change of the gpu's address space, and of guest memory */
void snxvk_map_begin(u64 gva, u64 size);
void snxvk_map_end(u64 gva, u64 size);
void snxvk_cpu_map_begin(u64 address, u64 size);
void snxvk_cpu_map_end(u64 address, u64 size, int changed);
#endif
