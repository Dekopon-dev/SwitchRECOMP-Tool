/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* RomFS tables: what the SDK reads to find files by name. used for the game's folder and for the small system
   archives the runtime makes up */
#ifndef SWR_ROMFS_IMAGE_H
#define SWR_ROMFS_IMAGE_H
#include "platform.h"

typedef struct RomfsTree RomfsTree;

#define ROMFS_ROOT 0

/* files go in the image in the order they're added */
RomfsTree* romfs_tree_new(void);
void romfs_tree_free(RomfsTree* t);
int romfs_add_dir(RomfsTree* t, const char* name, int parent);
int romfs_add_file(RomfsTree* t, const char* name, int parent, u64 size);
int romfs_dir_count(const RomfsTree* t);
int romfs_file_count(const RomfsTree* t);
u64 romfs_file_size(const RomfsTree* t, int file);
u64 romfs_file_offset(const RomfsTree* t, int file); /* from the start of the data, once there are tables */

typedef struct {
  u32 dir_buckets, file_buckets; /* of the hash tables */
  u32 data_align;
} RomfsLayout;

/* the size nintendo's tools pick for a hash table: the next number without small divisors */
u32 romfs_bucket_count(u32 entries);
/* header and tables, with extra zeroed bytes behind them. *data_offset is where the first file goes */
u8* romfs_write_tables(RomfsTree* t, const RomfsLayout* layout, u64 extra, u64* data_offset);
u64 romfs_data_size(const RomfsTree* t);
#endif
