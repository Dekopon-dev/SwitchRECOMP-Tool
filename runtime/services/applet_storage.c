/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* am IStorage: the memory blocks applets and applications pass around */
#include "services.h"

typedef struct {
  u8* data;
  u64 size;
} Storage;

static void storage_destroy(SvcObj* o) {
  free(((Storage*)o->data)->data);
}

/* compared against size - offset, offset + size could wrap around */
static int accessor_write(Storage* s, IpcCtx* c) {
  u64 offset = in64(c, 0), a, n;
  buf_in(c, 0, &a, &n);
  if (offset > s->size || n > s->size - offset)
    return AM_RESULT_OUT_OF_BOUNDS;
  memcpy(s->data + offset, GP(a), n);
  return 0;
}

static int accessor_read(Storage* s, IpcCtx* c) {
  u64 offset = in64(c, 0), a, n;
  buf_out(c, 0, &a, &n);
  if (offset > s->size)
    return AM_RESULT_OUT_OF_BOUNDS;
  if (n > s->size - offset)
    n = s->size - offset;
  memcpy(GP(a), s->data + offset, n);
  return 0;
}

#define ACCESSED_STORAGE(o) ((SvcObj*)(size_t)(o)->u[0])

static int storage_accessor(SvcObj* o, IpcCtx* c) {
  Storage* s = ACCESSED_STORAGE(o)->data;
  switch (c->cmd) {
    case IStorageAccessor_GetSize:
      out64(c, s->size);
      return 0;
    case IStorageAccessor_Write:
      return accessor_write(s, c);
    case IStorageAccessor_Read:
      return accessor_read(s, c);
  }
  return stub_ok(o, c);
}

static void accessor_destroy(SvcObj* o) {
  svcobj_unref(ACCESSED_STORAGE(o));
}

static int storage(SvcObj* o, IpcCtx* c) {
  if (c->cmd != am_IStorage_Open && c->cmd != am_IStorage_OpenTransferStorage)
    return stub_ok(o, c);
  SvcObj* a = svcobj_new("IStorageAccessor", storage_accessor, 0);
  a->u[0] = (u64)(size_t)o;
  a->destroy = accessor_destroy;
  __atomic_add_fetch(&o->refs, 1, __ATOMIC_SEQ_CST);
  out_obj(c, a);
  return 0;
}

SvcObj* storage_new(u64 size, const void* data) {
  SvcObj* o = svcobj_new("IStorage", storage, sizeof(Storage));
  Storage* s = o->data;
  s->data = calloc(1, size ? size : 1);
  s->size = size;
  if (data)
    memcpy(s->data, data, size);
  o->destroy = storage_destroy;
  return o;
}

const u8* storage_data(const SvcObj* o, u64* size) {
  const Storage* s = o->data;
  *size = s ? s->size : 0;
  return s ? s->data : NULL;
}
