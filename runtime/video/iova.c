/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* nvdec and vic see memory through the SMMU. every nvmap handle that a command buffer uses gets its own range
   of 32 bit addresses */
#include "video.h"

#define MAPS_MAX 1024
#define FIRST_IOVA 0x10000000u
#define MAP_ALIGN 0x10000u
#define DEFAULT_SIZE 0x100000 /* for a handle without one */

typedef struct {
  u32 iova, size;
  u64 address;
  u32 handle;
} IovaMap;

static IovaMap g_maps[MAPS_MAX];
static int g_map_count;
static u32 g_next = FIRST_IOVA;

u32 iova_map(u32 handle) {
  u64 address = nvmap_addr(handle);
  if (!address)
    address = nvmap_addr_by_id(handle);
  if (!address)
    return 0;
  for (int i = 0; i < g_map_count; i++)
    if (g_maps[i].handle == handle && g_maps[i].address == address)
      return g_maps[i].iova;
  if (g_map_count == MAPS_MAX)
    return 0;
  u32 size = nvmap_size(handle);
  IovaMap* m = &g_maps[g_map_count++];
  *m = (IovaMap){ g_next, size ? size : DEFAULT_SIZE, address, handle };
  g_next += ((m->size + MAP_ALIGN - 1) & ~(MAP_ALIGN - 1)) + MAP_ALIGN; /* one free block between two */
  return m->iova;
}

u8* iova_pointer(u64 iova, u64 size) {
  for (int i = 0; i < g_map_count; i++) {
    const IovaMap* m = &g_maps[i];
    if (iova >= m->iova && iova + size <= (u64)m->iova + m->size)
      return GP(m->address + (iova - m->iova));
  }
  return NULL;
}
