/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* memory as the gpu sees it. its pages can be anywhere in the game's memory */
#include "gpu.h"
#include "gpu_gl.h"

void (*g_ww_touch)(u64 address);

/* how much of a range is in the page where it starts */
static u64 rest_of_page(u64 gva, u64 size) {
  u64 rest = GUEST_PAGE_SIZE - (gva & GUEST_PAGE_MASK);
  return rest < size ? rest : size;
}

/* pages that aren't mapped read as zero */
int gmem_read(u64 gva, void* dst, u64 size) {
  u8* out = dst;
  if (g_cs_any)
    cs_mem_need(gva, size);
  for (u64 n; size; out += n, gva += n, size -= n) {
    u64 address = gmmu_translate(gva);
    n = rest_of_page(gva, size);
    if (address)
      memcpy(out, GP(address), n);
    else
      memset(out, 0, n);
  }
  return 0;
}

int gmem_write(u64 gva, const void* src, u64 size) {
  const u8* in = src;
  u64 start = gva, left = size;
  for (u64 n; left; in += n, gva += n, left -= n) {
    u64 address = gmmu_translate(gva);
    n = rest_of_page(gva, left);
    if (!address)
      continue;
    memcpy(GP(address), in, n);
    if (g_ww_touch)
      g_ww_touch(address);
  }
  gpu_mem_written(start, size);
  return 0;
}

u8* gmem_ptr(u64 gva, u64 size) {
  if (g_cs_any)
    cs_mem_need(gva, size);
  u64 start = gmmu_translate(gva);
  if (!start)
    return NULL;
  for (u64 offset = GUEST_PAGE_SIZE - (gva & GUEST_PAGE_MASK); offset < size; offset += GUEST_PAGE_SIZE)
    if (gmmu_translate(gva + offset) != start + offset)
      return NULL;
  return GP(start);
}

u32 gmem_r32(u64 gva) {
  u32 v = 0;
  gmem_read(gva, &v, sizeof v);
  return v;
}

void gmem_w32(u64 gva, u32 v) {
  gmem_write(gva, &v, sizeof v);
}

void gmem_w64(u64 gva, u64 v) {
  gmem_write(gva, &v, sizeof v);
}

/* ============================================================ what the gpu wrote */
/* two records: the last write of each page, for small ranges, and a log of the last ranges, for the big ones.
   each write has a number, its generation */
#define LOG_SIZE 1024
#define TRACKED_PAGES 65536 /* pages with the same low bits share an entry */
#define SMALL_RANGE (1u << 20)

typedef struct {
  u64 start, end;
  u64 first_generation, last_generation;
} WriteRange;

u64 g_gw_gen;
static u64 g_page_generation[TRACKED_PAGES];
static WriteRange g_log[LOG_SIZE];
static u64 g_log_count;

static void note_pages(u64 gva, u64 size) {
  u64 first = gva / GUEST_PAGE_SIZE, last = (gva + size - 1) / GUEST_PAGE_SIZE;
  if (last - first >= TRACKED_PAGES)
    last = first + TRACKED_PAGES - 1;
  for (u64 page = first; page <= last; page++)
    g_page_generation[page % TRACKED_PAGES] = g_gw_gen;
}

/* constants come word by word, so a write that goes on where the last one ended makes it longer */
static int extend_last(u64 gva, u64 size) {
  WriteRange* last = g_log_count ? &g_log[(g_log_count - 1) % LOG_SIZE] : NULL;
  if (!last || (gva != last->end && (gva < last->start || gva + size > last->end)))
    return 0;
  if (gva + size > last->end)
    last->end = gva + size;
  last->last_generation = g_gw_gen;
  return 1;
}

void gpu_mem_written(u64 gva, u64 size) {
  if (!size)
    return;
  g_gw_gen++;
  note_pages(gva, size);
  if (!extend_last(gva, size))
    g_log[g_log_count++ % LOG_SIZE] = (WriteRange){ gva, gva + size, g_gw_gen, g_gw_gen };
}

static int pages_dirty_since(u64 generation, u64 gva, u64 size) {
  for (u64 page = gva / GUEST_PAGE_SIZE; page <= (gva + size - 1) / GUEST_PAGE_SIZE; page++)
    if (g_page_generation[page % TRACKED_PAGES] > generation)
      return 1;
  return 0;
}

/* when the log doesn't go back that far, it counts as changed */
static int log_dirty_since(u64 generation, u64 gva, u64 size) {
  u64 oldest = g_log_count > LOG_SIZE ? g_log_count - LOG_SIZE : 0;
  for (u64 i = g_log_count; i > oldest; i--) {
    const WriteRange* w = &g_log[(i - 1) % LOG_SIZE];
    if (w->last_generation <= generation)
      return 0;
    if (w->start < gva + size && gva < w->end)
      return 1;
    if (w->first_generation <= generation)
      return 0;
  }
  return 1;
}

int gpu_mem_dirty_since(u64 generation, u64 gva, u64 size) {
  if (generation >= g_gw_gen)
    return 0;
  if (size && size <= SMALL_RANGE)
    return pages_dirty_since(generation, gva, size);
  return log_dirty_since(generation, gva, size);
}
