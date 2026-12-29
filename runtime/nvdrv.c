/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* nvdrv: nvmap, nvhost-as-gpu, nvhost-ctrl, nvhost-ctrl-gpu, nvhost-gpu. enough for NVN and deko3d */
#include "services/services.h"
#include "snxvk_glue.h"
#include "nv_ioctls.h"

#define GPU_SMALL_PAGE 0x1000ull
#define GPU_SMALL_PAGE_MASK (GPU_SMALL_PAGE - 1)
#define GPU_BIG_PAGE 0x10000ull
#define SUBMIT_FENCE_INCREMENTS 2

/* ============================================================ nvmap */
#define NVMAP_MAX 8192 /* handles, slot 0 stays free: a handle is never 0 */

typedef struct {
  u32 size, align, heap, flags;
  u8 kind;
  u64 addr;
  u32 id;
  int alive;
} NvMapH;

static NvMapH nvh[NVMAP_MAX];
static u32 nvh_next = 1;
static PMutex g_nvlock;

u64 nvmap_addr(u32 h) {
  if (h >= NVMAP_MAX)
    return 0;
  return nvh[h].addr;
}

u32 nvmap_size(u32 h) {
  if (h >= NVMAP_MAX)
    return 0;
  return nvh[h].size;
}

static u32 nvmap_from_id(u32 id) {
  for (u32 i = 1; i < nvh_next; i++)
    if (nvh[i].alive && nvh[i].id == id)
      return i;
  return 0;
}

u64 nvmap_addr_by_id(u32 id) {
  u32 h = nvmap_from_id(id);
  if (!h)
    h = id < NVMAP_MAX ? id : 0;
  return nvmap_addr(h);
}

/* ============================================================ GPU VA space (40 bit) */

/* two level table, gva -> guest address, small page granularity. 40 - 12 = 28 bits of page number, split
   16 + 12 */
#define GPAGE_BITS 12
#define GMMU_L2_BITS 12
#define GMMU_L1_SIZE (1u << 16)
#define GMMU_L2_SIZE (1u << GMMU_L2_BITS)
#define GMMU_VALID 1ull
static u64** gmmu; /* gmmu[i] -> GMMU_L2_SIZE entries of (guest addr | GMMU_VALID) */

static u32 gmmu_l1_index(u64 page) {
  return (u32)(page >> GMMU_L2_BITS) & (GMMU_L1_SIZE - 1);
}

static u32 gmmu_l2_index(u64 page) {
  return (u32)page & (GMMU_L2_SIZE - 1);
}

u64 gmmu_translate(u64 gva) {
  u64 page = gva >> GPAGE_BITS;
  u64* table = gmmu[gmmu_l1_index(page)];
  if (!table)
    return 0;
  u64 entry = table[gmmu_l2_index(page)];
  if (!(entry & GMMU_VALID))
    return 0;
  return (entry & ~GMMU_VALID) + (gva & GPU_SMALL_PAGE_MASK);
}

/* the longest run from gva (up to max) that maps to contiguous guest memory, and where it starts */
u64 gmmu_run(u64 gva, u64 max, u64* cpu) {
  if (!max)
    return 0;
  u64 start = gmmu_translate(gva);
  if (!start)
    return 0;
  *cpu = start;
  u64 n = GPU_SMALL_PAGE - (gva & GPU_SMALL_PAGE_MASK);
  u64 want = (start & ~GPU_SMALL_PAGE_MASK) + GPU_SMALL_PAGE;
  while (n < max) {
    u64 next = gmmu_translate(gva + n);
    if (!next || (next & ~GPU_SMALL_PAGE_MASK) != want)
      break;
    n += GPU_SMALL_PAGE;
    want += GPU_SMALL_PAGE;
  }
  return n < max ? n : max;
}

/* renderer=vulkan_native wants the mapped runs {gva, cpu, size} looked up from the guest side: the same
   memory can be mapped at several GPU addresses and a CPU write has to reach all of them. kept with the page
   table, under g_runs_lk */
typedef struct {
  u64 gva, cpu, size;
} GRun;
static GRun* g_runs;
static u32 g_nruns, g_capruns;
static PMutex g_runs_lk;
static void runs_push(GRun r) {
  if (g_nruns == g_capruns) {
    g_capruns = g_capruns ? g_capruns * 2 : 256;
    g_runs = realloc(g_runs, g_capruns * sizeof *g_runs);
  }
  g_runs[g_nruns++] = r;
}
static void runs_cut(u64 gva,
                     u64 size) { /* drop [gva, gva+size), keeping what the cut runs have outside it */
  u64 e = gva + size;
  for (u32 i = 0; i < g_nruns;) {
    GRun r = g_runs[i];
    u64 re = r.gva + r.size;
    if (re <= gva || r.gva >= e) {
      i++;
      continue;
    }
    g_runs[i] = g_runs[--g_nruns];
    if (r.gva < gva)
      runs_push((GRun){ r.gva, r.cpu, gva - r.gva });
    if (re > e)
      runs_push((GRun){ e, r.cpu + (e - r.gva), re - e });
  }
}
void gmmu_aliases(u64 cpu, u64 size, void (*fn)(void* ctx, u64 gva, u64 n), void* ctx) {
  u64 e = cpu + size;
  if (!size)
    return;
  pm_lock(&g_runs_lk);
  for (u32 i = 0; i < g_nruns; i++) {
    const GRun* r = &g_runs[i];
    u64 lo = r->cpu > cpu ? r->cpu : cpu, hi = r->cpu + r->size < e ? r->cpu + r->size : e;
    if (lo < hi)
      fn(ctx, r->gva + (lo - r->cpu), hi - lo);
  }
  pm_unlock(&g_runs_lk);
}
void gmmu_pieces(u64 gva, u64 size, void (*fn)(void* ctx, u64 gva, u64 cpu, u64 n), void* ctx) {
  pm_lock(&g_runs_lk);
  while (size) {
    u64 cpu = 0, n = gmmu_run(gva, size, &cpu);
    if (n)
      fn(ctx, gva, cpu, n);
    else {
      n = GPU_SMALL_PAGE - (gva & GPU_SMALL_PAGE_MASK);
      if (n > size)
        n = size;
    }
    gva += n;
    size -= n;
  }
  pm_unlock(&g_runs_lk);
}

static void gmmu_map(u64 gva, u64 cpu, u64 size) {
  snxvk_map_begin(gva, size);
  pm_lock(&g_runs_lk);
  runs_cut(gva, size);
  if (size)
    runs_push((GRun){ gva, cpu, size });
  for (u64 o = 0; o < size; o += GPU_SMALL_PAGE) {
    u64 page = (gva + o) >> GPAGE_BITS;
    u32 i = gmmu_l1_index(page);
    if (!gmmu[i])
      gmmu[i] = calloc(GMMU_L2_SIZE, sizeof(u64));
    gmmu[i][gmmu_l2_index(page)] = (cpu + o) | GMMU_VALID;
  }
  pm_unlock(&g_runs_lk);
  snxvk_map_end(gva, size);
}

static void gmmu_unmap(u64 gva, u64 size) {
  snxvk_map_begin(gva, size);
  pm_lock(&g_runs_lk);
  runs_cut(gva, size);
  for (u64 o = 0; o < size; o += GPU_SMALL_PAGE) {
    u64 page = (gva + o) >> GPAGE_BITS;
    u32 i = gmmu_l1_index(page);
    if (gmmu[i])
      gmmu[i][gmmu_l2_index(page)] = 0;
  }
  pm_unlock(&g_runs_lk);
  snxvk_map_end(gva, size);
}

/* what MAP_BUFFER_EX mapped, UNMAP_BUFFER only gets the address */
#define GMAPS_MAX 16384
typedef struct {
  u64 gva, size;
  u32 h;
  u64 off;
} GMap;

static GMap gmaps[GMAPS_MAX];
static int ngmaps;

/* a mapping stops at the end of its nvmap handle. games map small buffers with a bigger size (12 KB as a 64
   KB big page) and unmap the guest page right after the buffer as a guard. on the console the rest of the
   page is other memory, here it would point the GPU at that hole and crash the GPU thread */
static void gmmu_map_handle(u64 gva, u32 h, u64 off, u64 size) {
  u64 hs = ((u64)nvh[h].size + GPU_SMALL_PAGE_MASK) & ~GPU_SMALL_PAGE_MASK, n = off < hs ? hs - off : 0;
  if (n > size)
    n = size;
  gmmu_map(gva, nvh[h].addr + off, n);
  if (n < size)
    gmmu_unmap(gva + n, size - n);
}

/* the two regions GET_VA_REGIONS reports. addresses the driver picks come from the big page one, in order
   and never reused */
#define VA_SMALL_START 0x04000000ull
#define VA_SMALL_PAGES 0x3FFBFFFull
#define VA_BIG_START 0x0400000000ull
#define VA_BIG_PAGES 0x1BFFFull
static u64 g_va_next = VA_BIG_START;
static u64 va_alloc(u64 size, u64 align) {
  if (align < GPU_BIG_PAGE)
    align = GPU_BIG_PAGE;
  u64 a = (g_va_next + align - 1) & ~(align - 1);
  g_va_next = a + ((size + GPU_BIG_PAGE - 1) & ~(GPU_BIG_PAGE - 1));
  return a;
}

/* ============================================================ syncpoints */
/* the hw has 192, the arrays have room for any byte sized id */
#define SYNCPT_HW_COUNT 192
#define SYNCPT_FIRST_FREE 20 /* the ones below belong to the display and the system */
#define SYNCPT_SLOTS 256
#define SYNCPT_SLOT(id) ((id) & (SYNCPT_SLOTS - 1))
static u32 syncpt[SYNCPT_SLOTS];
static u32 syncpt_max[SYNCPT_SLOTS];
static PCond g_sync_cv;
static PMutex g_sync_lk;

u32 syncpt_read(u32 id) {
  return __atomic_load_n(&syncpt[SYNCPT_SLOT(id)], __ATOMIC_SEQ_CST);
}

void syncpt_incr(u32 id) {
  pm_lock(&g_sync_lk);
  syncpt[SYNCPT_SLOT(id)]++;
  pc_broadcast(&g_sync_cv);
  pm_unlock(&g_sync_lk);
  snxvk_kick();
  nv_events_check();
}

int syncpt_wait(u32 id, u32 thresh, i64 timeout) {
  pm_lock(&g_sync_lk);
  u64 end = plat_ns() + (u64)(timeout < 0 ? 0 : timeout);
  while ((i32)(syncpt[SYNCPT_SLOT(id)] - thresh) < 0) {
    if (timeout == 0) {
      pm_unlock(&g_sync_lk);
      return 0;
    }
    i64 rem = -1;
    if (timeout > 0) {
      u64 now = plat_ns();
      if (now >= end) {
        pm_unlock(&g_sync_lk);
        return 0;
      }
      rem = (i64)(end - now);
    }
    pc_wait(&g_sync_cv, &g_sync_lk, rem);
  }
  pm_unlock(&g_sync_lk);
  return 1;
}

/* the video channels take theirs from here too */
u32 syncpt_alloc(void) {
  static u32 next = SYNCPT_FIRST_FREE;
  u32 id = next++;
  if (next >= SYNCPT_HW_COUNT)
    next = SYNCPT_FIRST_FREE;
  return id;
}

/* nvhost-ctrl events = async syncpoint waits */
typedef struct {
  KEvent* ev;
  u32 id, thresh;
  volatile int armed;
} NvEvent;

static NvEvent nvev[NVHOST_EVENT_SLOTS];
/* arming (game thread) races with nv_events_check (GPU/video threads after an incr). the event gets cleared
   before arming and keep both under one lock, if not an incr in between signals it, the clear wipes that
   signal and the game never wakes up */
static volatile u32 g_nvev_lk;

static void nvev_lock(void) {
  while (__atomic_exchange_n(&g_nvev_lk, 1, __ATOMIC_ACQUIRE)) {
    while (__atomic_load_n(&g_nvev_lk, __ATOMIC_RELAXED))
      ;
  }
}

static void nvev_unlock(void) {
  __atomic_store_n(&g_nvev_lk, 0, __ATOMIC_RELEASE);
}

void nv_events_check(void) {
  nvev_lock();
  for (int i = 0; i < NVHOST_EVENT_SLOTS; i++)
    if (nvev[i].armed && (i32)(syncpt_read(nvev[i].id) - nvev[i].thresh) >= 0) {
      nvev[i].armed = 0;
      kevent_signal(nvev[i].ev);
    }
  nvev_unlock();
}

/* ============================================================ files (fds) */
enum {
  DEV_NONE,
  DEV_NVMAP,
  DEV_AS,
  DEV_CTRL,
  DEV_CTRLGPU,
  DEV_GPU,
  DEV_NVDEC,
  DEV_VIC,
  DEV_OTHER
};

#define NVF_CLASSES 8
typedef struct {
  int dev;
  u32 syncpt;
  u64 user_data;
  u32 class_ids[NVF_CLASSES];
  int nclass;
  KEvent *ev_sm, *ev_err;
} NvFile;

#define NVF_MAX 256
static NvFile nvf[NVF_MAX]; /* fd 0 is never handed out */

static u32 nvmap_create(nvmap_create_args* a) {
  pm_lock(&g_nvlock);
  /* reuse freed handles once the table is full instead of writing past it */
  u32 h = 0;
  if (nvh_next < NVMAP_MAX)
    h = nvh_next++;
  else
    for (u32 i = 1; i < NVMAP_MAX; i++)
      if (!nvh[i].alive) {
        h = i;
        break;
      }
  if (!h) {
    pm_unlock(&g_nvlock);
    return NvError_NotImplemented;
  }
  u32 size = a->size;
  memset(&nvh[h], 0, sizeof nvh[h]);
  nvh[h].size = size;
  nvh[h].id = h;
  nvh[h].alive = 1;
  pm_unlock(&g_nvlock);
  a->handle = h;
  return 0;
}

static u32 nvmap_param(const NvMapH* m, u32 param) {
  switch (param) {
    case NvMapParam_Size:
      return m->size;
    case NvMapParam_Alignment:
      return m->align ? m->align : GPU_SMALL_PAGE;
    case NvMapParam_Heap:
      return NVMAP_HEAP_CARVEOUT_GENERIC;
    case NvMapParam_Kind:
      return m->kind;
  }
  return 0;
}

static u32 ioctl_nvmap(u32 cmd, u8* d) {
  switch (NV_IOC_NR(cmd)) {
    case NVMAP_IOC_CREATE:
      return nvmap_create((nvmap_create_args*)d);
    case NVMAP_IOC_FROM_ID: {
      nvmap_from_id_args* a = (nvmap_from_id_args*)d;
      u32 h = nvmap_from_id(a->id);
      if (!h)
        return NvError_NotImplemented;
      a->handle = h;
      return 0;
    }
    case NVMAP_IOC_ALLOC: {
      const nvmap_alloc_args* a = (const nvmap_alloc_args*)d;
      u32 h = a->handle;
      if (!h || h >= NVMAP_MAX)
        return NvError_NotImplemented;
      NvMapH* m = &nvh[h];
      m->heap = a->heapmask;
      m->flags = a->flags;
      m->align = a->align;
      m->kind = a->kind;
      m->addr = a->addr;
      LOGV("nvmap alloc h=%u size=%x addr=%llx\n", h, m->size, (unsigned long long)m->addr);
      return 0;
    }
    case NVMAP_IOC_FREE: {
      nvmap_free_args* a = (nvmap_free_args*)d;
      u32 h = a->handle;
      if (h && h < NVMAP_MAX) {
        a->address = nvh[h].addr;
        a->size = nvh[h].size;
        a->flags = nvh[h].flags;
        nvh[h].alive = 0;
      }
      return 0;
    }
    case NVMAP_IOC_PARAM: {
      nvmap_param_args* a = (nvmap_param_args*)d;
      if (a->handle >= NVMAP_MAX)
        return NvError_NotImplemented;
      a->result = nvmap_param(&nvh[a->handle], a->param);
      return 0;
    }
    case NVMAP_IOC_GET_ID: {
      nvmap_get_id_args* a = (nvmap_get_id_args*)d;
      a->id = a->handle < NVMAP_MAX ? nvh[a->handle].id : 0;
      return 0;
    }
  }
  WARN("nvmap ioctl %x\n", cmd);
  return 0;
}

/* ALLOC_AS_EX picks 64K or 128K, a size of 0 means 128K. REMAP counts in these pages */
#define GPU_DEFAULT_BIG_PAGE 0x20000u
static u32 g_big_page_bits = 16;

static u32 as_map_buffer_ex(nvgpu_as_map_buffer_ex_args* a, u32 n) {
  u32 flags = a->flags, h = a->nvmap_handle, page_size = a->page_size;
  i64 buffer_offset = a->buffer_offset;
  u64 mapping_size = a->mapping_size, offset = a->offset;
  if ((flags & NVGPU_AS_MAP_BUFFER_FLAGS_MODIFY) && h == 0)
    return 0; /* just updates kind on an existing map */
  if (h >= NVMAP_MAX || !nvh[h].alive) {
    WARN("as map: invalid nvmap handle %u flags=%x kind=%x psz=%x boff=%llx msize=%llx off=%llx n=%u\n", h,
         flags, (u32)a->kind, page_size, (unsigned long long)buffer_offset, (unsigned long long)mapping_size,
         (unsigned long long)offset, n);
    return NvError_NotImplemented;
  }
  u64 size = mapping_size ? mapping_size : nvh[h].size;
  if (flags & NVGPU_AS_MAP_BUFFER_FLAGS_MODIFY) { /* remap inside an existing mapping */
    gmmu_map_handle(offset, h, (u64)buffer_offset, size);
    return 0;
  }
  u64 gva = (flags & NVGPU_AS_MAP_BUFFER_FLAGS_FIXED_OFFSET)
                ? offset
                : va_alloc(size, page_size ? page_size : GPU_BIG_PAGE);
  gmmu_map_handle(gva, h, (u64)buffer_offset, size);
  if (ngmaps < GMAPS_MAX) {
    gmaps[ngmaps].gva = gva;
    gmaps[ngmaps].size = size;
    gmaps[ngmaps].h = h;
    gmaps[ngmaps].off = (u64)buffer_offset;
    ngmaps++;
  }
  a->offset = gva;
  LOGV("as map h=%u cpu=%llx gva=%llx size=%llx\n", h, (unsigned long long)(nvh[h].addr + buffer_offset),
       (unsigned long long)gva, (unsigned long long)size);
  return 0;
}

static void as_unmap_buffer(u64 offset) {
  for (int i = 0; i < ngmaps; i++)
    if (gmaps[i].gva == offset) {
      gmmu_unmap(offset, gmaps[i].size);
      gmaps[i] = gmaps[--ngmaps];
      break;
    }
}

static void as_remap(const nvgpu_as_remap_op* op) {
  u32 h = op->mem_handle;
  u64 gva = (u64)op->virt_offset << g_big_page_bits, size = (u64)op->num_pages << g_big_page_bits;
  if (!h)
    gmmu_unmap(gva, size);
  else if (h < NVMAP_MAX)
    gmmu_map_handle(gva, h, (u64)op->mem_offset << g_big_page_bits, size);
  static int said;
  if (said < 4) {
    said++;
    LOG("nvdrv: remap handle %u: %llx bytes at gpu %llx (big page %u KB)\n", h, (unsigned long long)size,
        (unsigned long long)gva, (1u << g_big_page_bits) >> 10);
  }
}

static u32 ioctl_as(u32 cmd, u8* d, u32 n, u8* extra, u32 nextra) {
  switch (NV_IOC_NR(cmd)) {
    case NVGPU_AS_IOCTL_BIND_CHANNEL:
      return 0;
    case NVGPU_AS_IOCTL_ALLOC_SPACE: {
      nvgpu_as_alloc_space_args* a = (nvgpu_as_alloc_space_args*)d;
      u64 size = (u64)a->pages * a->page_size;
      if (!(a->flags & NVGPU_AS_ALLOC_SPACE_FLAGS_FIXED_OFFSET))
        a->offset = va_alloc(size, a->offset > a->page_size ? a->offset : a->page_size);
      LOGV("as alloc_space %llx size %llx\n", (unsigned long long)a->offset, (unsigned long long)size);
      return 0;
    }
    case NVGPU_AS_IOCTL_FREE_SPACE: {
      const nvgpu_as_free_space_args* a = (const nvgpu_as_free_space_args*)d;
      gmmu_unmap(a->offset, (u64)a->pages * a->page_size);
      return 0;
    }
    case NVGPU_AS_IOCTL_UNMAP_BUFFER:
      as_unmap_buffer(((const nvgpu_as_unmap_buffer_args*)d)->offset);
      return 0;
    case NVGPU_AS_IOCTL_MAP_BUFFER_EX:
      return as_map_buffer_ex((nvgpu_as_map_buffer_ex_args*)d, n);
    case NVGPU_AS_IOCTL_GET_VA_REGIONS: {
      nvgpu_as_get_va_regions_args* a = (nvgpu_as_get_va_regions_args*)d;
      a->buf_size = sizeof a->regions;
      a->regions[0] = (nvgpu_as_va_region){ VA_SMALL_START, (u32)GPU_SMALL_PAGE, 0, VA_SMALL_PAGES };
      a->regions[1] = (nvgpu_as_va_region){ VA_BIG_START, 1u << g_big_page_bits, 0, VA_BIG_PAGES };
      if (extra && nextra)
        memcpy(extra, a->regions, nextra < sizeof a->regions ? nextra : sizeof a->regions);
      return 0;
    }
    case NVGPU_AS_IOCTL_ALLOC_AS_EX: {
      u32 big_page = ((const nvgpu_as_alloc_as_ex_args*)d)->big_page_size;
      if (!big_page)
        big_page = GPU_DEFAULT_BIG_PAGE;
      if (big_page == GPU_BIG_PAGE || big_page == GPU_DEFAULT_BIG_PAGE)
        g_big_page_bits = big_page == GPU_DEFAULT_BIG_PAGE ? 17 : 16;
      LOG("nvdrv: GPU address space init (big page field %x) -> %u KB big pages\n", big_page,
          (1u << g_big_page_bits) >> 10);
      return 0;
    }
    case NVGPU_AS_IOCTL_REMAP: {
      const nvgpu_as_remap_op* ops = (const nvgpu_as_remap_op*)d;
      for (u32 i = 0; i < n / sizeof *ops; i++)
        as_remap(&ops[i]);
      return 0;
    }
  }
  WARN("as ioctl %x\n", cmd);
  return 0;
}

static NvEvent* nvev_get(u32 slot, const char* name) {
  if (!nvev[slot].ev) {
    nvev[slot].ev = kevent_new(name);
    kobj_ref(&nvev[slot].ev->o);
  }
  return &nvev[slot];
}

/* cancel the pending wait and wake the waiter. NVN does this before reusing an event and the waiter stays
   blocked if this ignores it */
static void nvev_cancel(u32 slot) {
  nvev_lock();
  if (nvev[slot].ev) {
    nvev[slot].armed = 0;
    kevent_signal(nvev[slot].ev);
  }
  nvev_unlock();
  static int said;
  if (said < 2) {
    said++;
    LOG("nvdrv: event %u signaled by the game\n", slot);
  }
}

static void nvev_arm(u32 slot, u32 id, u32 thresh) {
  if (!nvev[slot].ev)
    return;
  nvev_lock();
  kevent_clear(nvev[slot].ev);
  nvev[slot].id = id;
  nvev[slot].thresh = thresh;
  nvev[slot].armed = 1;
  nvev_unlock();
  nv_events_check();
}

static i64 ms_to_ns(i32 ms) {
  return ms < 0 ? -1 : (i64)ms * 1000000;
}

/* done already: the syncpoint's value. not yet: arm the event and answer timeout, the caller waits on it */
static u32 ctrl_wait_event(nvhost_ctrl_syncpt_waitex_args* a, int may_block) {
  u32 id = a->id, thresh = a->thresh, slot = a->value % NVHOST_EVENT_SLOTS;
  if (syncpt_wait(id, thresh, 0) ||
      (may_block && a->timeout != 0 && syncpt_wait(id, thresh, ms_to_ns(a->timeout)))) {
    a->value = syncpt_read(id);
    return 0;
  }
  nvev_arm(slot, id, thresh);
  a->value = NVHOST_EVENT_VALUE(slot, id);
  return NvError_Timeout;
}

static u32 ioctl_ctrl(u32 cmd, u8* d, u32 n) {
  switch (NV_IOC_NR(cmd)) {
    case NVHOST_IOCTL_CTRL_SYNCPT_READ: {
      nvhost_ctrl_syncpt_read_args* a = (nvhost_ctrl_syncpt_read_args*)d;
      a->value = syncpt_read(a->id);
      return 0;
    }
    case NVHOST_IOCTL_CTRL_SYNCPT_INCR:
      syncpt_incr(((const nvhost_ctrl_syncpt_read_args*)d)->id);
      return 0;
    case NVHOST_IOCTL_CTRL_SYNCPT_WAIT:
    case NVHOST_IOCTL_CTRL_SYNCPT_WAITEX: {
      nvhost_ctrl_syncpt_waitex_args* a = (nvhost_ctrl_syncpt_waitex_args*)d;
      int ok = syncpt_wait(a->id, a->thresh, ms_to_ns(a->timeout));
      if (n >= sizeof *a)
        a->value = syncpt_read(a->id);
      return ok ? 0 : NvError_Timeout;
    }
    case NVHOST_IOCTL_CTRL_SYNCPT_READ_MAX: {
      nvhost_ctrl_syncpt_read_args* a = (nvhost_ctrl_syncpt_read_args*)d;
      a->value = syncpt_max[SYNCPT_SLOT(a->id)];
      return 0;
    }
    case NVHOST_IOCTL_CTRL_GET_CONFIG: /* no setting is set: the parameter name goes back empty */
      memset(((nvhost_ctrl_get_config_args*)d)->param, 0, NVHOST_CONFIG_STR_LEN);
      return 0;
    case NVHOST_IOCTL_CTRL_SYNCPT_CLEAR_EVENT_WAIT:
      nvev_cancel(*(const u32*)d % NVHOST_EVENT_SLOTS);
      return 0;
    case NVHOST_IOCTL_CTRL_SYNCPT_WAIT_EVENT:
      return ctrl_wait_event((nvhost_ctrl_syncpt_waitex_args*)d, 1);
    case NVHOST_IOCTL_CTRL_SYNCPT_WAIT_EVENT_EX:
      return ctrl_wait_event((nvhost_ctrl_syncpt_waitex_args*)d, 0);
    case NVHOST_IOCTL_CTRL_SYNCPT_ALLOC_EVENT:
      nvev_get(*(const u32*)d % NVHOST_EVENT_SLOTS, "nvhost event");
      return 0;
    case NVHOST_IOCTL_CTRL_SYNCPT_FREE_EVENT:
    case NVHOST_IOCTL_CTRL_SYNCPT_FREE_EVENT_BATCH:
      return 0;
  }
  WARN("ctrl ioctl %x\n", cmd);
  return 0;
}

/* the switch's GM20B */
static const nvgpu_gpu_zcull_get_info_args k_zcull_info = {
  .width_align_pixels = 32,
  .height_align_pixels = 32,
  .pixel_squares_by_aliquots = 1024,
  .aliquot_total = 2048,
  .region_byte_multiplier = 32,
  .region_header_size = 32,
  .subregion_header_size = 192,
  .subregion_width_align_pixels = 32,
  .subregion_height_align_pixels = 64,
  .subregion_count = 16,
};

static const nvgpu_gpu_characteristics k_gpu_characteristics = {
  .arch = NVGPU_GPU_ARCH_GM200,
  .impl = NVGPU_GPU_IMPL_GM20B,
  .rev = NVGPU_GPU_REV_A1,
  .num_gpc = 1,
  .L2_cache_size = 256 << 10,
  .num_tpc_per_gpc = 2,
  .bus_type = NVGPU_GPU_BUS_TYPE_AXI,
  .big_page_size = 128 << 10,
  .compression_page_size = 128 << 10,
  .pde_coverage_bit_count = 27,
  .available_big_page_sizes = (64 << 10) | (128 << 10),
  .gpc_mask = 1,
  .sm_arch_sm_version = 0x503,
  .sm_arch_spa_version = 0x503,
  .sm_arch_warp_count = 128,
  .gpu_va_bit_count = 40,
  .flags = 0x55,
  .twod_class = FERMI_TWOD_A,
  .threed_class = MAXWELL_B,
  .compute_class = MAXWELL_COMPUTE_B,
  .gpfifo_class = MAXWELL_CHANNEL_GPFIFO_A,
  .inline_to_memory_class = KEPLER_INLINE_TO_MEMORY_B,
  .dma_copy_class = MAXWELL_DMA_COPY_A,
  .max_fbps_count = 1,
  .max_ltc_per_fbp = 2,
  .max_lts_per_ltc = 1,
  .max_gpc_count = 1,
  .rop_l2_en_mask_0 = 0x21D70,
  .chipname = 0x6230326D67ull, /* "gm20b" */
};

#define GPU_ZCULL_CTX_SIZE 0x28000
#define GPU_TPC_MASK 0x3
static const nvgpu_gpu_vsms_mapping_entry k_vsms_mapping[2] = { { 0, 0 }, { 0, 1 } }; /* 1 GPC, 2 TPCs */

static u32 ioctl_ctrlgpu(u32 cmd, u8* d, u8* extra, u32 nextra) {
  switch (NV_IOC_NR(cmd)) {
    case NVGPU_GPU_IOCTL_ZCULL_GET_CTX_SIZE:
      *(u32*)d = GPU_ZCULL_CTX_SIZE;
      return 0;
    case NVGPU_GPU_IOCTL_ZCULL_GET_INFO:
      memcpy(d, &k_zcull_info, sizeof k_zcull_info);
      return 0;
    case NVGPU_GPU_IOCTL_ZBC_SET_TABLE:
    case NVGPU_GPU_IOCTL_ZBC_QUERY_TABLE:
      return 0;
    case NVGPU_GPU_IOCTL_GET_CHARACTERISTICS: {
      nvgpu_gpu_get_characteristics* a = (nvgpu_gpu_get_characteristics*)d;
      a->buf_size = sizeof a->gc;
      a->buf_addr = 0xdeadbeef;
      a->gc = k_gpu_characteristics;
      if (extra && nextra) /* Ioctl3 takes it in the extra buffer */
        memcpy(extra, &a->gc, nextra < sizeof a->gc ? nextra : sizeof a->gc);
      return 0;
    }
    case NVGPU_GPU_IOCTL_GET_TPC_MASKS: {
      u32 mask = GPU_TPC_MASK;
      ((nvgpu_gpu_get_tpc_masks_args*)d)->tpc_mask = mask;
      if (extra && nextra >= sizeof mask)
        memcpy(extra, &mask, sizeof mask);
      return 0;
    }
    case NVGPU_GPU_IOCTL_VSMS_MAPPING: { /* how many SMs in d, {gpc, tpc} of each one in the extra buffer */
      u32 count[2] = { 2, 0 };
      memcpy(d, count, sizeof count);
      if (extra && nextra)
        memcpy(extra, k_vsms_mapping, nextra < sizeof k_vsms_mapping ? nextra : sizeof k_vsms_mapping);
      return 0;
    }
    case NVGPU_GPU_IOCTL_ZBC_GET_ACTIVE_SLOT_MASK:
      /* a read/write ioctl with this number passes a pointer and wants the SM mapping there */
      if (NV_IOC_DIR(cmd) == NV_IOC_READ_WRITE) {
        u64 dst = *(const u64*)d;
        if (extra && nextra)
          memcpy(extra, k_vsms_mapping, nextra < sizeof k_vsms_mapping ? nextra : sizeof k_vsms_mapping);
        else if (dst >= 0x10000 && dst < AS_SIZE - sizeof k_vsms_mapping)
          memcpy(GP(dst), k_vsms_mapping, sizeof k_vsms_mapping);
        return 0;
      }
      /* fall through */
    case NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD: {
      nvgpu_gpu_zbc_slot_mask mask = { 7, 1 };
      memcpy(d, &mask, sizeof mask);
      return 0;
    }
    case NVGPU_GPU_IOCTL_GET_GPU_TIME: /* same timebase as the system tick */
      *(u64*)d = guest_ns();
      return 0;
  }
  WARN("ctrl-gpu ioctl %x\n", cmd);
  return 0;
}

/* how many increments a submit promises: two with FENCE_GET, plus the ones the game asked for itself */
static u32 submit_increments(u32 flags, u32 value) {
  u32 n = (flags & NVGPU_SUBMIT_GPFIFO_FLAGS_FENCE_GET) ? SUBMIT_FENCE_INCREMENTS : 0;
  return n + ((flags & NVGPU_SUBMIT_GPFIFO_FLAGS_INCREMENT_VALUE) ? value : 0);
}

/* call with g_sync_lk held */
static u32 syncpt_promise(u32 id, u32 increments) {
  if ((i32)(syncpt_max[id] - syncpt[id]) < 0)
    syncpt_max[id] = syncpt[id];
  syncpt_max[id] += increments;
  return syncpt_max[id];
}

static void channel_submit(NvFile* f, nvgpu_submit_gpfifo_args* a, u64* entries, u32 room) {
  u32 num = a->num_entries, flags = a->flags;
  nvgpu_fence wait = a->fence;
  /* never read entries past what the guest sent */
  if ((u64)num * sizeof *entries > room)
    num = room / sizeof *entries;
  if (!f->syncpt)
    f->syncpt = syncpt_alloc();
  u32 wait_id = (flags & NVGPU_SUBMIT_GPFIFO_FLAGS_FENCE_WAIT) ? wait.id : SYNCPT_INVALID;
  u32 increments = submit_increments(flags, wait.value), promised;
  pm_lock(&g_sync_lk);
  promised = syncpt_promise(f->syncpt, increments);
  if (g_snxvk_on) { /* renderer=vulkan_native: its GPU thread waits for the fence and increments the syncpoint
                     */
    snxvk_submit(entries, num, f->syncpt, submit_increments(flags & NVGPU_SUBMIT_GPFIFO_FLAGS_FENCE_GET, 0),
                 wait_id, wait.value, promised);
    pm_unlock(&g_sync_lk);
  } else {
    pm_unlock(&g_sync_lk);
    /* the fence to wait for is waited for by the GPU thread before it runs these entries, like on hw. waiting
       here blocked the game thread, and the switch's GBA app increments that fence itself from another thread
       that was waiting for this one: 2 s per frame and a black screen */
    gpu_submit(entries, num, f->syncpt, increments, wait_id, wait.value);
  }
  a->fence.id = f->syncpt;
  a->fence.value = promised;
}

static u32 ioctl_gpu(NvFile* f, u32 cmd, u8* d, u32 n, u8* extra, u32 nextra) {
  switch (NV_IOC_NR(cmd)) {
    case NVGPU_IOCTL_CHANNEL_SET_NVMAP_FD:
    case NVGPU_IOCTL_CHANNEL_SET_TIMEOUT:
    case NVGPU_IOCTL_CHANNEL_ZCULL_BIND:
    case NVGPU_IOCTL_CHANNEL_SET_ERROR_NOTIFIER:
    case NVGPU_IOCTL_CHANNEL_SET_PRIORITY:
    case NVGPU_IOCTL_CHANNEL_SET_TIMESLICE:
    case NVGPU_IOCTL_CHANNEL_FREE_OBJ_CTX:
    case NVGPU_IOCTL_CHANNEL_GET_ERROR_NOTIFICATION:
      return 0;
    case NVGPU_IOCTL_CHANNEL_SET_USER_DATA:
      f->user_data = *(const u64*)d;
      return 0;
    case NVGPU_IOCTL_CHANNEL_GET_USER_DATA:
      *(u64*)d = f->user_data;
      return 0;
    case NVGPU_IOCTL_CHANNEL_GET_ERROR_INFO:
      memset(d, 0, n);
      return 0;
    case NVGPU_IOCTL_CHANNEL_ALLOC_OBJ_CTX: {
      nvgpu_alloc_obj_ctx_args* a = (nvgpu_alloc_obj_ctx_args*)d;
      if (f->nclass < NVF_CLASSES)
        f->class_ids[f->nclass++] = a->class_num;
      a->obj_id = a->class_num;
      return 0;
    }
    case NVGPU_IOCTL_CHANNEL_ALLOC_GPFIFO_EX2: {
      if (!f->syncpt)
        f->syncpt = syncpt_alloc();
      ((nvgpu_alloc_gpfifo_ex2_args*)d)->fence_mesa = (nvgpu_fence){ f->syncpt, syncpt_read(f->syncpt) };
      return 0;
    }
    case NVGPU_IOCTL_CHANNEL_SUBMIT_GPFIFO: {
      nvgpu_submit_gpfifo_args* a = (nvgpu_submit_gpfifo_args*)d;
      channel_submit(f, a, a->entries, n > sizeof *a ? n - sizeof *a : 0);
      return 0;
    }
    case NVGPU_IOCTL_CHANNEL_SUBMIT_GPFIFO2:
      channel_submit(f, (nvgpu_submit_gpfifo_args*)d, (u64*)extra, nextra);
      return 0;
  }
  WARN("gpu channel ioctl %x\n", cmd);
  return 0;
}

static int dev_from_path(const char* path) {
  static const struct {
    const char* path;
    int dev;
  } k_devs[] = {
    { "/dev/nvmap", DEV_NVMAP },      { "/dev/nvhost-as-gpu", DEV_AS },
    { "/dev/nvhost-ctrl", DEV_CTRL }, { "/dev/nvhost-ctrl-gpu", DEV_CTRLGPU },
    { "/dev/nvhost-gpu", DEV_GPU },   { "/dev/nvhost-nvdec", DEV_NVDEC },
    { "/dev/nvhost-vic", DEV_VIC },
  };
  for (size_t i = 0; i < sizeof k_devs / sizeof *k_devs; i++)
    if (!strcmp(path, k_devs[i].path))
      return k_devs[i].dev;
  return DEV_OTHER;
}

static int nv_open(const char* path) {
  int dev = dev_from_path(path), fd = -1;
  pm_lock(&g_nvlock);
  for (int i = 1; i < NVF_MAX; i++)
    if (!nvf[i].dev) {
      fd = i;
      memset(&nvf[i], 0, sizeof nvf[i]);
      nvf[i].dev = dev;
      break;
    }
  pm_unlock(&g_nvlock);
  LOG("nvdrv: open %s -> %d\n", path, fd);
  return fd;
}

/* every (device, ioctl) pair goes to the log once */
static void log_new_ioctl(u32 cmd, int dev, u32 ipc, u64 in, u64 out, u64 extra) {
  static u32 seen[256];
  static int nseen;
  u32 key = cmd ^ ((u32)dev << 28);
  for (int k = 0; k < nseen; k++)
    if (seen[k] == key)
      return;
  if (nseen >= 256)
    return;
  seen[nseen++] = key;
  LOG("nvdrv: ioctl %08x (disp %d, ipc %u, in %llu out %llu extra %llu)\n", cmd, dev, ipc,
      (unsigned long long)in, (unsigned long long)out, (unsigned long long)extra);
}

static u32 nv_ioctl(NvFile* f, u32 cmd, u8* d, u32 n, u32 nmax, u8* extra, int extra_is_out, u32 nextra) {
  u8* extra_out = extra_is_out ? extra : NULL;
  switch (f->dev) {
    case DEV_NVMAP:
      return ioctl_nvmap(cmd, d);
    case DEV_AS:
      return ioctl_as(cmd, d, nmax, extra_out, nextra);
    case DEV_CTRL:
      return ioctl_ctrl(cmd, d, n);
    case DEV_CTRLGPU:
      return ioctl_ctrlgpu(cmd, d, extra_out, nextra);
    case DEV_GPU:
      return ioctl_gpu(f, cmd, d, nmax, extra, nextra);
    case DEV_NVDEC:
      return host1x_ioctl(0, cmd, d, nmax);
    case DEV_VIC:
      return host1x_ioctl(1, cmd, d, nmax);
  }
  WARN("nvdrv: ioctl %x to unknown device\n", cmd);
  return 0;
}

#define IOCTL_STACK_BYTES 0x4000
#define IOCTL_MAX_BYTES (64ull << 20)

static u32 nvdrv_ioctl(IpcCtx* c) {
  u32 fd = in32(c, 0), cmd = in32(c, 4);
  u64 in_addr = 0, in_size = 0, out_addr = 0, out_size = 0, extra_addr = 0, extra_size = 0;
  buf_in(c, 0, &in_addr, &in_size);
  buf_out(c, 0, &out_addr, &out_size);
  if (c->cmd == INvDrvServices_Ioctl2)
    buf_in(c, 1, &extra_addr, &extra_size);
  if (c->cmd == INvDrvServices_Ioctl3)
    buf_out(c, 1, &extra_addr, &extra_size);
  if (fd >= NVF_MAX || !nvf[fd].dev)
    return NvError_InvalidState;
  /* handlers get the guest's size so the buffer has to hold all of it (a big REMAP batch is bigger than what
     fits on the stack) */
  u64 biggest = in_size > out_size ? in_size : out_size, need = biggest;
  u32 n = NV_IOC_SIZE(cmd) ? NV_IOC_SIZE(cmd) : (u32)biggest;
  if (need < n)
    need = n;
  if (need > IOCTL_MAX_BYTES)
    need = IOCTL_MAX_BYTES;
  u8 stack[IOCTL_STACK_BYTES];
  u8* d = need > sizeof stack ? calloc(1, (size_t)need) : stack;
  if (!d)
    return NvError_InsufficientMemory;
  if (d == stack) {
    memset(stack, 0, sizeof stack);
    need = sizeof stack;
  }
  u64 copied = in_size > need ? need : in_size;
  if (in_addr)
    memcpy(d, GP(in_addr), copied);
  if (n > need)
    n = (u32)need;
  NvFile* f = &nvf[fd];
  log_new_ioctl(cmd, f->dev, c->cmd, in_size, out_size, extra_size);
  u32 r = nv_ioctl(f, cmd, d, n, (u32)(copied > n ? copied : n), extra_addr ? GP(extra_addr) : NULL,
                   c->cmd == INvDrvServices_Ioctl3, (u32)extra_size);
  if (out_addr)
    memcpy(GP(out_addr), d, out_size > need ? need : out_size);
  if (d != stack)
    free(d);
  return r;
}

static KEvent* nv_query_event(u32 value) {
  if (NVHOST_EVENT_KIND(value) == NVHOST_EVENT_KIND(NVHOST_EVENT_ALLOCATED) || value < NVHOST_EVENT_SLOTS)
    return nvev_get(value % NVHOST_EVENT_SLOTS, "nv event")->ev;
  return kevent_new("nv query");
}

static int nvdrv_disp(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case INvDrvServices_Open: {
      char path[64] = { 0 };
      u64 a, s;
      buf_in(c, 0, &a, &s);
      memcpy(path, GP(a), s < sizeof path - 1 ? s : sizeof path - 1);
      out32(c, (u32)nv_open(path));
      out32(c, NvError_Success);
      return 0;
    }
    case INvDrvServices_Ioctl:
    case INvDrvServices_Ioctl2:
    case INvDrvServices_Ioctl3:
      out32(c, nvdrv_ioctl(c));
      return 0;
    case INvDrvServices_Close: {
      u32 fd = in32(c, 0);
      if (fd < NVF_MAX)
        nvf[fd].dev = DEV_NONE;
      out32(c, NvError_Success);
      return 0;
    }
    case INvDrvServices_QueryEvent:
      out_copy_h(c, h_new(&nv_query_event(in32(c, 4))->o));
      out32(c, NvError_Success);
      return 0;
    case INvDrvServices_Initialize:
    case INvDrvServices_MapSharedMem:
    case INvDrvServices_GetStatus:
    case INvDrvServices_SetClientPID:
    case INvDrvServices_DumpGraphicsMemoryInfo:
    case INvDrvServices_InitializeDevtools:
    case INvDrvServices_FinishInitialize:
      out32(c, NvError_Success);
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_nvdrv(void) {
  return svcobj_new("nvdrv", nvdrv_disp, 0);
}

void nv_init(void) {
  host1x_init();
  pm_init(&g_nvlock);
  pm_init(&g_sync_lk);
  pm_init(&g_runs_lk);
  pc_init(&g_sync_cv);
  gmmu = calloc(GMMU_L1_SIZE, sizeof(u64*));
  static const ServiceEntry list[] = {
    { "nvdrv", new_nvdrv }, { "nvdrv:a", new_nvdrv }, { "nvdrv:s", new_nvdrv }, { "nvdrv:t", new_nvdrv }
  };
  REGISTER_SERVICES(list);
}
