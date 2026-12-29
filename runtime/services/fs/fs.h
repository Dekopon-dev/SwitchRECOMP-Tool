/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the parts of fsp-srv: the game's RomFS, system archives, and folders of the pc as file systems */
#ifndef SWR_FS_H
#define SWR_FS_H
#include "services/services.h"

/* romfs.c. romfs_init, romfs_size and romfs_read are in rt.h */
SvcObj* romfs_storage_new(void);
/* system_data.c */
SvcObj* system_data_storage_new(u64 data_id);
/* host_fs.c */
SvcObj* host_fs_new(const char* root);
void copy_tree(const char* from, const char* to);

/* the answer of OperateRange: nothing emulated, nothing encrypted */
static inline void out_range_info(IpcCtx* c) {
  static const u8 range_info[0x40];
  outbytes(c, range_info, sizeof range_info);
}
#endif
