/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* IGraphicBufferProducer, the game's end of the buffer queue. there's no compositor behind it: QueueBuffer
   shows the buffer right away and gives it back */
#include "services.h"
#include "vi.h"
#include "parcel.h"
#include "display.h"

#define SLOT_COUNT 64
#define RELEASE_TIMEOUT_NS 16000000
#define FENCE_TIMEOUT_NS 100000000

/* ============================================================ what goes in the parcels */
#pragma pack(push, 1)
typedef struct {
  u32 width, height;
  u64 color_format;
  u32 layout, pitch, unused, offset, kind, block_height_log2, scan, second_field_offset;
  u64 flags, size;
  u32 compression[6];
} NvSurface;

/* android's flattened GraphicBuffer, and in it NvGraphicBuffer without its handle header */
typedef struct {
  u32 magic, width, height, stride, format, usage;
  u64 id;
  u32 fd_count, int_count;
  struct {
    i32 unused1, nvmap_id;
    u32 unused2, magic, pid, type, usage, format, ext_format, stride, total_size, plane_count, unused3;
    NvSurface planes[3];
    u64 unused4;
  } nv;
} GraphicBuffer;
_Static_assert(sizeof(GraphicBuffer) == 0x16C, "GraphicBuffer");

typedef struct {
  u32 id, value;
} NvFence;

#define MAX_FENCES 4
#define NO_FENCE 0xFFFFFFFF

typedef struct {
  u32 num_fences;
  NvFence fences[MAX_FENCES];
} NvMultiFence;

typedef struct {
  i32 left, top, right, bottom;
} BqRect;

typedef struct {
  i64 timestamp;
  i32 is_auto_timestamp;
  BqRect crop;
  i32 scaling_mode;
  u32 transform, sticky_transform, unused, swap_interval;
  NvMultiFence fence;
} BqBufferInput;
_Static_assert(sizeof(BqBufferInput) == 0x54, "BqBufferInput");

typedef struct {
  u32 width, height, transform_hint, num_pending_buffers;
} BqBufferOutput;
#pragma pack(pop)

/* ============================================================ slots */
typedef struct {
  int allocated;
  int dequeued; /* the game is drawing on it */
  GraphicBuffer buffer;
  u32 buffer_size; /* what the game sent of it */
} Slot;

static Slot g_slots[SLOT_COUNT];
static PMutex g_lock;
static PCond g_released;
static KEvent* g_buffer_available;

static Slot* slot_at(i32 index) {
  return index >= 0 && index < SLOT_COUNT ? &g_slots[index] : NULL;
}

static void release(Slot* s) {
  pm_lock(&g_lock);
  if (s)
    s->dequeued = 0;
  pc_broadcast(&g_released);
  pm_unlock(&g_lock);
}

static int free_slot(void) {
  for (int i = 0; i < SLOT_COUNT; i++)
    if (g_slots[i].allocated && !g_slots[i].dequeued)
      return i;
  return -1;
}

/* a game that dequeues more than it queues gets every buffer back after a frame, it would wait forever
 * otherwise */
static int dequeue(void) {
  int i;
  pm_lock(&g_lock);
  while ((i = free_slot()) < 0) {
    pc_wait(&g_released, &g_lock, RELEASE_TIMEOUT_NS);
    for (int k = 0; k < SLOT_COUNT; k++)
      g_slots[k].dequeued = 0;
  }
  g_slots[i].dequeued = 1;
  pm_unlock(&g_lock);
  return i;
}

/* ============================================================ presenting */
static void wait_fences(const NvMultiFence* f) {
  u32 count = f->num_fences < MAX_FENCES ? f->num_fences : MAX_FENCES;
  for (u32 i = 0; i < count; i++)
    if (f->fences[i].id != NO_FENCE)
      syncpt_wait(f->fences[i].id, f->fences[i].value, FENCE_TIMEOUT_NS);
}

static void set_crop(const BqRect* crop, u32 transform) {
  static BqRect last;
  static u32 last_transform = ~0u;
  g_vi_crop[0] = crop->left;
  g_vi_crop[1] = crop->top;
  g_vi_crop[2] = crop->right;
  g_vi_crop[3] = crop->bottom;
  g_vi_transform = transform;
  if (last_transform == transform && !memcmp(&last, crop, sizeof last))
    return;
  last = *crop;
  last_transform = transform;
  LOG("vi: crop (%d,%d)-(%d,%d) transform %x\n", crop->left, crop->top, crop->right, crop->bottom, transform);
}

static void show(const Slot* s) {
  const NvSurface* plane = &s->buffer.nv.planes[0];
  DisplayBuffer b = {
    .nvmap_id = (u32)s->buffer.nv.nvmap_id,
    .offset = plane->offset,
    .width = plane->width,
    .height = plane->height,
    .pitch = plane->pitch,
    .layout = plane->layout,
    .block_height_log2 = plane->block_height_log2,
    .pixel_format = s->buffer.format,
  };
  vi_show_buffer(&b);
}

/* ============================================================ transactions */
/* named in android's IGraphicBufferProducer.cpp, SET_PREALLOCATED_BUFFER is nintendo's */
enum {
  REQUEST_BUFFER = 1,
  SET_BUFFER_COUNT = 2,
  DEQUEUE_BUFFER = 3,
  QUEUE_BUFFER = 7,
  CANCEL_BUFFER = 8,
  QUERY = 9,
  CONNECT = 10,
  DISCONNECT = 11,
  SET_SIDEBAND_STREAM = 12,
  ALLOCATE_BUFFERS = 13,
  SET_PREALLOCATED_BUFFER = 14,
  GET_BUFFER_HISTORY = 17,
};
#define NO_ERROR 0

static void write_output(ParcelWriter* out) {
  BqBufferOutput o = { .width = display_width(), .height = display_height() };
  parcel_write(out, &o, sizeof o);
}

static void request_buffer(ParcelReader* in, ParcelWriter* out) {
  const Slot* s = slot_at((i32)parcel_read_u32(in));
  int found = s && s->allocated;
  parcel_write_u32(out, (u32)found);
  if (found)
    parcel_write_flattened(out, &s->buffer, s->buffer_size);
}

static void dequeue_buffer(ParcelWriter* out) {
  NvMultiFence none = { 0 };
  for (int i = 0; i < MAX_FENCES; i++)
    none.fences[i].id = NO_FENCE;
  parcel_write_u32(out, (u32)dequeue());
  parcel_write_u32(out, 1); /* there's a fence */
  parcel_write_flattened(out, &none, sizeof none);
}

static void queue_buffer(ParcelReader* in, ParcelWriter* out) {
  Slot* s = slot_at((i32)parcel_read_u32(in));
  BqBufferInput input;
  u32 size = parcel_read_flattened(in, &input, sizeof input);
  if (size >= sizeof input)
    wait_fences(&input.fence);
  if (size >= offsetof(BqBufferInput, unused))
    set_crop(&input.crop, input.transform);
  if (s && s->allocated)
    show(s);
  release(s);
  kevent_signal(g_buffer_available);
  write_output(out);
}

static u32 query(u32 what) {
  enum {
    NATIVE_WINDOW_WIDTH,
    NATIVE_WINDOW_HEIGHT,
    NATIVE_WINDOW_FORMAT,
    NATIVE_WINDOW_MIN_UNDEQUEUED_BUFFERS
  };
  switch (what) {
    case NATIVE_WINDOW_WIDTH:
      return display_width();
    case NATIVE_WINDOW_HEIGHT:
      return display_height();
    case NATIVE_WINDOW_FORMAT:
      return PIXEL_FORMAT_RGBA_8888;
    case NATIVE_WINDOW_MIN_UNDEQUEUED_BUFFERS:
      return 1;
  }
  return 0;
}

static void set_preallocated_buffer(ParcelReader* in) {
  i32 index = (i32)parcel_read_u32(in);
  int has_buffer = parcel_read_u32(in) != 0;
  Slot* s = slot_at(index);
  if (!s)
    return;
  memset(s, 0, sizeof *s);
  if (!has_buffer)
    return;
  u32 size = parcel_read_flattened(in, &s->buffer, sizeof s->buffer);
  s->buffer_size = size < sizeof s->buffer ? size : sizeof s->buffer;
  s->allocated = 1;
  const NvSurface* plane = &s->buffer.nv.planes[0];
  LOG("vi: buffer %d  %ux%u pitch=%u layout=%u bhl=%u fmt=%x nvmap=%u\n", index, plane->width, plane->height,
      plane->pitch, plane->layout, plane->block_height_log2, (u32)plane->color_format,
      (u32)s->buffer.nv.nvmap_id);
}

static void transact(u32 code, ParcelReader* in, ParcelWriter* out) {
  switch (code) {
    case REQUEST_BUFFER:
      request_buffer(in, out);
      break;
    case DEQUEUE_BUFFER:
      dequeue_buffer(out);
      break;
    case QUEUE_BUFFER:
      queue_buffer(in, out);
      break;
    case CANCEL_BUFFER:
      release(slot_at((i32)parcel_read_u32(in)));
      break;
    case QUERY:
      parcel_write_u32(out, query(parcel_read_u32(in)));
      break;
    case CONNECT:
      write_output(out);
      break;
    case SET_PREALLOCATED_BUFFER:
      set_preallocated_buffer(in);
      break;
    case GET_BUFFER_HISTORY: /* no entries. mario strikers asks for it every frame */
      parcel_write_u32(out, 0);
      break;
    case SET_BUFFER_COUNT:
    case DISCONNECT:
    case SET_SIDEBAND_STREAM:
    case ALLOCATE_BUFFERS:
      break;
    default:
      WARN("binder: code %u not implemented\n", code);
  }
  parcel_write_u32(out, NO_ERROR);
}

/* ============================================================ IHOSBinderDriver */
static void transact_parcel(IpcCtx* c) {
  u64 in_size, out_size;
  const u8* in = input_buffer(c, 0, &in_size);
  u8* out = output_buffer(c, 0, &out_size);
  ParcelReader reader = parcel_open(in, in_size);
  ParcelWriter writer = { 0 };
  transact(in32(c, 4), &reader, &writer);
  parcel_send(&writer, out, out_size);
}

static int binder_driver(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IHOSBinderDriver_TransactParcel:
    case IHOSBinderDriver_TransactParcelAuto:
      transact_parcel(c);
      return 0;
    case IHOSBinderDriver_AdjustRefcount:
      return 0;
    case IHOSBinderDriver_GetNativeHandle:
      out_event(c, g_buffer_available);
      return 0;
  }
  return stub_ok(o, c);
}

void out_binder_driver(IpcCtx* c) {
  out_service(c, "IHOSBinderDriver", binder_driver);
}

void buffer_queue_init(void) {
  pm_init(&g_lock);
  pc_init(&g_released);
  g_buffer_available = permanent_event("buffer");
  kevent_signal(g_buffer_available);
}
