/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* android's Parcel, the way the console's binder sends it: a header with offsets, 32 bit words, and flattened
   objects with their size in front */
#ifndef SWR_PARCEL_H
#define SWR_PARCEL_H
#include "cpu.h"
#include <string.h>

#define PARCEL_MAX_PAYLOAD 0x800

typedef struct {
  u32 payload_size, payload_off, objects_size, objects_off;
} ParcelHeader;

/* ==== reading. past the end everything is 0 */
typedef struct {
  const u8* data;
  u32 size, pos;
} ParcelReader;

static inline u32 parcel_align(u32 n) {
  return (n + 3) & ~3u;
}

static inline void parcel_skip(ParcelReader* p, u32 n) {
  p->pos = n < p->size - p->pos ? p->pos + n : p->size;
}

static inline u32 parcel_read_u32(ParcelReader* p) {
  u32 v = 0;
  if (p->size - p->pos >= sizeof v)
    memcpy(&v, p->data + p->pos, sizeof v);
  parcel_skip(p, sizeof v);
  return v;
}

/* copies up to out_size and clears the rest. returns the size the object has in the parcel */
static inline u32 parcel_read_flattened(ParcelReader* p, void* out, u32 out_size) {
  u32 size = parcel_read_u32(p);
  parcel_read_u32(p); /* file descriptors */
  u32 left = p->size - p->pos, n = size < out_size ? size : out_size;
  if (n > left)
    n = left;
  memset(out, 0, out_size);
  memcpy(out, p->data + p->pos, n);
  parcel_skip(p, parcel_align(size));
  return size;
}

/* every call starts with a strict mode word and the interface's name in UTF-16 */
static inline ParcelReader parcel_open(const u8* parcel, u64 size) {
  ParcelHeader h = { 0 };
  ParcelReader p = { 0 };
  if (!parcel || size < sizeof h)
    return p;
  memcpy(&h, parcel, sizeof h);
  if (h.payload_off > size)
    return p;
  p.data = parcel + h.payload_off;
  p.size = h.payload_size < size - h.payload_off ? h.payload_size : (u32)(size - h.payload_off);
  parcel_read_u32(&p);
  i32 length = (i32)parcel_read_u32(&p);
  if (length > 0)
    parcel_skip(&p, parcel_align(((u32)length + 1) * 2));
  return p;
}

/* ==== writing */
typedef struct {
  u8 payload[PARCEL_MAX_PAYLOAD];
  u32 size;
} ParcelWriter;

static inline void parcel_write(ParcelWriter* p, const void* data, u32 n) {
  memcpy(p->payload + p->size, data, n);
  p->size += parcel_align(n);
}

static inline void parcel_write_u32(ParcelWriter* p, u32 v) {
  parcel_write(p, &v, sizeof v);
}

static inline void parcel_write_flattened(ParcelWriter* p, const void* object, u32 size) {
  parcel_write_u32(p, size);
  parcel_write_u32(p, 0); /* file descriptors */
  parcel_write(p, object, size);
}

/* nothing gets written when it doesn't fit */
static inline void parcel_send(const ParcelWriter* p, u8* out, u64 room) {
  ParcelHeader h = { p->size, sizeof h, 0, sizeof h + p->size };
  if (!out || room < sizeof h + p->size)
    return;
  memcpy(out, &h, sizeof h);
  memcpy(out + sizeof h, p->payload, p->size);
}
#endif
