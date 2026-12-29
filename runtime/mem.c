/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the game's address space. all of it is one reservation on the host, so a guest address is an offset into
   it. the list of blocks is for svcQueryMemory and to find free space */
#include "guest_mem.h"
#include "rt.h"
#include "snxvk_glue.h"

u8* g_mem;
u64 g_heap_size, g_heap_max = 6 * GIB;
int g_as36;

/* a 39 bit address space. mem_layout_36bit changes it */
u64 g_alias_size = 64 * GIB, g_stack_base = 76 * GIB, g_kern_base = 80 * GIB, g_kern_end = 96 * GIB;

void mem_layout_36bit(void) {
  g_as36 = 1;
  g_alias_size = 40 * GIB;
  g_stack_base = 52 * GIB;
  g_kern_base = 56 * GIB;
  g_kern_end = 64 * GIB;
}

/* ============================================================ blocks */
static MemBlock* g_blocks; /* by address, without overlaps */
static int g_block_count, g_block_capacity;
static PMutex g_lock;

static u64 block_end(const MemBlock* b) {
  return b->addr + b->size;
}

static void insert_block(int at, MemBlock b) {
  if (g_block_count == g_block_capacity) {
    g_block_capacity = g_block_capacity ? g_block_capacity * 2 : 256;
    g_blocks = realloc(g_blocks, (size_t)g_block_capacity * sizeof b);
  }
  memmove(g_blocks + at + 1, g_blocks + at, (size_t)(g_block_count - at) * sizeof b);
  g_blocks[at] = b;
  g_block_count++;
}

static void remove_blocks(int at, int count) {
  if (!count)
    return;
  memmove(g_blocks + at, g_blocks + at + count, (size_t)(g_block_count - at - count) * sizeof *g_blocks);
  g_block_count -= count;
}

/* the first block that ends after an address, or the count when none does */
static int first_block_after(u64 address) {
  int first = 0, last = g_block_count;
  while (first < last) {
    int middle = first + (last - first) / 2;
    if (block_end(&g_blocks[middle]) <= address)
      first = middle + 1;
    else
      last = middle;
  }
  return first;
}

static void add_block(u64 address, u64 size, u32 state, u32 permission) {
  insert_block(first_block_after(address),
               (MemBlock){ .addr = address, .size = size, .state = state, .perm = permission });
}

/* makes a block start at this address, if there's one across it */
static void split_block(u64 address) {
  int i = first_block_after(address);
  if (i == g_block_count || g_blocks[i].addr >= address)
    return;
  MemBlock second = g_blocks[i];
  second.addr = address;
  second.size = block_end(&g_blocks[i]) - address;
  g_blocks[i].size = address - g_blocks[i].addr;
  insert_block(i + 1, second);
}

static int is_same_kind(const MemBlock* a, const MemBlock* b) {
  return a->state == b->state && a->perm == b->perm && a->attr == b->attr && a->ipc == b->ipc &&
         a->dev == b->dev;
}

static void merge_blocks(void) {
  for (int i = 0; i + 1 < g_block_count;) {
    MemBlock* b = &g_blocks[i];
    if (block_end(b) == b[1].addr && is_same_kind(b, b + 1)) {
      b->size += b[1].size;
      remove_blocks(i + 1, 1);
    } else {
      i++;
    }
  }
}

typedef struct {
  int first, end;
} BlockRange;

/* splits the ones at the edges, so the range has whole blocks */
static BlockRange blocks_in(u64 address, u64 size) {
  split_block(address);
  split_block(address + size);
  BlockRange range = { first_block_after(address), 0 };
  range.end = range.first;
  while (range.end < g_block_count && block_end(&g_blocks[range.end]) <= address + size)
    range.end++;
  return range;
}

/* ============================================================ map, unmap and changes */
#define NULL_PAGE_SIZE 0x10000

void mem_init(void) {
  pm_init(&g_lock);
  g_mem = plat_vm_reserve(AS_SIZE);
  if (!g_mem)
    fatal("Could not reserve %llu GB of virtual memory for the game.", (unsigned long long)(AS_SIZE / GIB));
  plat_vm_commit(g_mem, NULL_PAGE_SIZE); /* a read from NULL gives 0 */
}

void mem_trap_null(void) {
  plat_vm_readonly(g_mem, NULL_PAGE_SIZE);
}

int mem_is_free(u64 address, u64 size) {
  if (address < AS_BASE || address + size > AS_SIZE || address + size < address)
    return 0;
  int i = first_block_after(address);
  return i == g_block_count || g_blocks[i].addr >= address + size;
}

int mem_map(u64 address, u64 size, u32 state, u32 permission) {
  int result = MEM_OK;
  if (!size)
    return MEM_OK;
  address &= ~GUEST_PAGE_MASK;
  size = GUEST_PAGE_ALIGN(size);
  pm_lock(&g_lock);
  if (!mem_is_free(address, size)) {
    result = MEM_TAKEN;
  } else if (plat_vm_commit(GP(address), size)) {
    result = MEM_NO_MEMORY;
  } else {
    add_block(address, size, state, permission);
    merge_blocks();
  }
  pm_unlock(&g_lock);
  return result;
}

void mem_touch(u64 address, u64 size) {
  if (!g_ww_touch || !size)
    return;
  for (u64 offset = 0; offset < size; offset += WRITE_TRACK_BLOCK)
    g_ww_touch(address + offset);
  g_ww_touch(address + size - 1);
}

/* the pages read as zero if they get mapped again, so for the renderers this is a write */
int mem_unmap(u64 address, u64 size) {
  address &= ~GUEST_PAGE_MASK;
  size = GUEST_PAGE_ALIGN(size);
  pm_lock(&g_lock);
  BlockRange range = blocks_in(address, size);
  remove_blocks(range.first, range.end - range.first);
  snxvk_cpu_map_begin(address, size);
  plat_vm_decommit(GP(address), size);
  snxvk_cpu_map_end(address, size, 1);
  mem_touch(address, size);
  pm_unlock(&g_lock);
  return MEM_OK;
}

int mem_set_state(u64 address, u64 size, u32 state, u32 permission) {
  pm_lock(&g_lock);
  BlockRange range = blocks_in(address & ~GUEST_PAGE_MASK, GUEST_PAGE_ALIGN(size));
  for (int i = range.first; i < range.end; i++) {
    if (state != MEM_KEEP)
      g_blocks[i].state = state;
    if (permission != MEM_KEEP)
      g_blocks[i].perm = permission;
  }
  merge_blocks();
  pm_unlock(&g_lock);
  return MEM_OK;
}

int mem_set_attr(u64 address, u64 size, u32 mask, u32 attributes) {
  pm_lock(&g_lock);
  BlockRange range = blocks_in(address, size);
  for (int i = range.first; i < range.end; i++)
    g_blocks[i].attr = (g_blocks[i].attr & ~mask) | (attributes & mask);
  merge_blocks();
  pm_unlock(&g_lock);
  return MEM_OK;
}

/* ============================================================ queries */
/* what's not mapped counts as a block too: the free space between two of them, or the two ends of the address
   space that the game can't use */
static MemBlock find_block(u64 address) {
  if (address >= AS_SIZE)
    return (MemBlock){ .addr = AS_SIZE, .size = 0 - AS_SIZE, .state = MS_INACCESSIBLE };
  int i = first_block_after(address);
  if (i < g_block_count && g_blocks[i].addr <= address)
    return g_blocks[i];
  u64 start = i ? block_end(&g_blocks[i - 1]) : 0;
  u64 end = i < g_block_count ? g_blocks[i].addr : AS_SIZE;
  if (address < AS_BASE)
    return (MemBlock){ .addr = 0, .size = end < AS_BASE ? end : AS_BASE, .state = MS_INACCESSIBLE };
  if (start < AS_BASE)
    start = AS_BASE;
  return (MemBlock){ .addr = start, .size = end - start, .state = MS_FREE };
}

void mem_query(u64 address, MemBlock* out) {
  pm_lock(&g_lock);
  *out = find_block(address);
  pm_unlock(&g_lock);
}

/* 0 when it goes past the end of the 64 bits */
static u64 align_up(u64 address, u64 align) {
  u64 aligned = (address + align - 1) & ~(align - 1);
  return aligned < address ? 0 : aligned;
}

static u64 find_free(u64 low, u64 high, u64 size, u64 align) {
  u64 address = align_up(low, align);
  for (int i = first_block_after(address);; i++) {
    if ((!address && low) || address + size < address || address + size > high)
      return 0;
    if (i == g_block_count || g_blocks[i].addr >= address + size)
      return address;
    if (block_end(&g_blocks[i]) > address)
      address = align_up(block_end(&g_blocks[i]), align);
  }
}

u64 mem_find_free(u64 low, u64 high, u64 size, u64 align) {
  pm_lock(&g_lock);
  u64 address = find_free(low, high, size, align ? align : GUEST_PAGE_SIZE);
  pm_unlock(&g_lock);
  return address;
}

/* ============================================================ the runtime's own blocks and the heap */
/* with a free page after each block. another thread can take the space between the search and the map, then
 * it looks again */
u64 kmem_alloc(u64 size, u32 state, u32 permission) {
  size = GUEST_PAGE_ALIGN(size);
  int result = MEM_TAKEN;
  while (result == MEM_TAKEN) {
    u64 address = mem_find_free(KERN_BASE, KERN_END, size + GUEST_PAGE_SIZE, GUEST_PAGE_SIZE);
    if (!address)
      break;
    result = mem_map(address, size, state, permission);
    if (result == MEM_OK)
      return address;
  }
  fatal("kmem_alloc: out of memory (%llx)", (unsigned long long)size);
  return 0;
}

/* never less than what svcGetInfo tells the game that it has. with memory_gb=8 kirby's dream buffet asks for
   all of what's left (7.1 GB) and closes if it doesn't get it */
static u64 heap_limit(void) {
  u64 total = kernel_mem_total();
  u64 limit = total > g_heap_max ? total : g_heap_max;
  return limit > HEAP_SIZE ? HEAP_SIZE : limit;
}

static int grow_heap(u64 size) {
  u64 end = HEAP_BASE + g_heap_size, added = size - g_heap_size;
  pm_lock(&g_lock);
  int ok = !plat_vm_commit(GP(end), added);
  if (ok) {
    MemBlock* last = NULL;
    for (int i = 0; i < g_block_count && g_heap_size; i++)
      if (block_end(&g_blocks[i]) == end && g_blocks[i].state == MS_NORMAL)
        last = &g_blocks[i];
    if (last)
      last->size += added;
    else
      add_block(end, added, MS_NORMAL, PERM_RW);
    merge_blocks();
  }
  pm_unlock(&g_lock);
  return ok;
}

u64 mem_heap_set(u64 size) {
  if (size > heap_limit() || (size > g_heap_size && !grow_heap(size)))
    return 0;
  if (size < g_heap_size)
    mem_unmap(HEAP_BASE + size, g_heap_size - size);
  g_heap_size = size;
  return HEAP_BASE;
}
