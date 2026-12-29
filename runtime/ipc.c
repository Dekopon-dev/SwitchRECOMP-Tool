/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the ipc server side: sessions, domains and the message parser. requests get served on the calling thread,
   no server threads and no context switches */
#include "rt.h"
#include "ipc_wire.h"

/* ============================================================ service objects */
SvcObj* svcobj_new(const char* name, int (*dispatch)(SvcObj*, IpcCtx*), size_t ds) {
  SvcObj* o = calloc(1, sizeof *o);
  o->name = name;
  o->dispatch = dispatch;
  o->refs = 1;
  if (ds)
    o->data = calloc(1, ds);
  return o;
}

void svcobj_unref(SvcObj* o) {
  if (!o)
    return;
  if (__atomic_sub_fetch(&o->refs, 1, __ATOMIC_SEQ_CST) == 0) {
    if (o->destroy)
      o->destroy(o);
    free(o->data);
    free(o);
  }
}

static void domain_unref(Domain* d) {
  if (!d)
    return;
  pm_lock(&d->lk);
  int r = --d->refs;
  pm_unlock(&d->lk);
  if (r)
    return;
  for (int i = 0; i < d->n; i++)
    if (d->obj[i])
      svcobj_unref(d->obj[i]);
  free(d->obj);
  free(d);
}

static void sess_destroy(KObj* k) {
  KSession* s = (KSession*)k;
  svcobj_unref(s->obj);
  domain_unref(s->domain);
  free(k->waiters);
  free(s);
}

static u32 domain_add(Domain* d, SvcObj* o) {
  pm_lock(&d->lk);
  int id = -1;
  for (int i = 1; i < d->n; i++)
    if (!d->obj[i]) {
      id = i;
      break;
    } /* reuse freed ids */
  if (id < 0) {
    if (d->n == d->cap) {
      d->cap = d->cap ? d->cap * 2 : 16;
      d->obj = realloc(d->obj, sizeof(SvcObj*) * d->cap);
    }
    id = d->n++;
  }
  d->obj[id] = o;
  pm_unlock(&d->lk);
  return (u32)id + 1;
}

u32 session_new(SvcObj* obj) {
  KSession* s = calloc(1, sizeof *s);
  s->o.type = KO_SESSION;
  s->o.destroy = sess_destroy;
  s->o.name = obj && obj->name ? obj->name : "session";
  s->obj = obj;
  return h_new(&s->o);
}

/* ============================================================ buffers */
int buf_a(IpcCtx* c, int i, u64* a, u64* s) {
  if (i >= c->na) {
    *a = 0;
    *s = 0;
    return 0;
  }
  *a = c->a[i].addr;
  *s = c->a[i].size;
  return 1;
}

int buf_b(IpcCtx* c, int i, u64* a, u64* s) {
  if (i >= c->nb) {
    *a = 0;
    *s = 0;
    return 0;
  }
  *a = c->b[i].addr;
  *s = c->b[i].size;
  return 1;
}

int buf_xs(IpcCtx* c, int i, u64* a, u64* s) {
  if (i >= c->nx) {
    *a = 0;
    *s = 0;
    return 0;
  }
  *a = c->x[i].addr;
  *s = c->x[i].size;
  return 1;
}

int buf_cs(IpcCtx* c, int i, u64* a, u64* s) {
  if (i >= c->nc) {
    *a = 0;
    *s = 0;
    return 0;
  }
  *a = c->c[i].addr;
  *s = c->c[i].size;
  return 1;
}

int buf_in(IpcCtx* c, int i, u64* a, u64* s) {
  if (i < c->na && c->a[i].addr && c->a[i].size)
    return buf_a(c, i, a, s);
  if (i < c->nx && c->x[i].addr)
    return buf_xs(c, i, a, s);
  if (i < c->na)
    return buf_a(c, i, a, s);
  *a = 0;
  *s = 0;
  return 0;
}

int buf_out(IpcCtx* c, int i, u64* a, u64* s) {
  if (i < c->nb && c->b[i].addr && c->b[i].size)
    return buf_b(c, i, a, s);
  if (i < c->nc && c->c[i].addr)
    return buf_cs(c, i, a, s);
  if (c->nc == 1 && i > 0 && c->c[0].addr) {
    *a = 0;
    *s = 0;
    return 0;
  }
  if (i < c->nb)
    return buf_b(c, i, a, s);
  *a = 0;
  *s = 0;
  return 0;
}

void buf_x_out(IpcCtx* c, int i, u64 a, u64 s) {
  if (c->nx_out < MAX_BUFS) {
    c->x_out_addr[c->nx_out] = a;
    c->x_out_size[c->nx_out] = s;
    c->nx_out++;
  }
  (void)i;
}

void out_copy_h(IpcCtx* c, u32 h) {
  c->out_copy[c->nout_copy++] = h;
}

void out_move_h(IpcCtx* c, u32 h) {
  c->out_move[c->nout_move++] = h;
}

void out_obj(IpcCtx* c, SvcObj* o) {
  c->out_objs[c->nout_objs++] = o;
}

/* ============================================================ request log */
#define REQUEST_LOG_LEN 32
static char g_requests[REQUEST_LOG_LEN][80];
static u32 g_nrequests;

static void log_request(const SvcObj* obj, const IpcCtx* c) {
  u32 i = __atomic_fetch_add(&g_nrequests, 1, __ATOMIC_RELAXED) % REQUEST_LOG_LEN;
  u32 in[2];
  memcpy(in, c->raw, sizeof in);
  snprintf(g_requests[i], sizeof g_requests[i], "%s cmd %u (in %x %x) -> %x", obj->name, c->cmd, in[0], in[1],
           c->rc);
}

void ipc_log_dump(int level) {
  for (u32 n = g_nrequests, i = n > REQUEST_LOG_LEN ? n - REQUEST_LOG_LEN : 0; i < n; i++)
    logf_(level, "    %s\n", g_requests[i % REQUEST_LOG_LEN]);
}

#define POINTER_BUFFER_SIZE 0x8000

static int min_int(u32 count, int max) {
  return count < (u32)max ? (int)count : max;
}

/* ============================================================ parsing */
/* a header can announce 15 handles or buffers of a kind, the context keeps the first 8 */
static u8* parse_handles(u8* p, u32 count, u32* handles, int* kept) {
  *kept = min_int(count, MAX_HANDLES);
  memcpy(handles, p, *kept * sizeof *handles);
  return p + count * sizeof *handles;
}

static u8* parse_special_header(IpcCtx* c, u8* p) {
  HipcSpecialHeader special;
  memcpy(&special, p, sizeof special);
  p += sizeof special;
  c->has_pid = special.pid;
  if (c->has_pid) {
    memcpy(&c->pid, p, sizeof c->pid);
    p += sizeof c->pid;
  }
  p = parse_handles(p, special.copy_handle_count, c->copy_h, &c->ncopy);
  return parse_handles(p, special.move_handle_count, c->move_h, &c->nmove);
}

static u8* parse_pointers(IpcCtx* c, u8* p, u32 count) {
  c->nx = min_int(count, MAX_BUFS);
  for (int i = 0; i < c->nx; i++) {
    HipcPointerDescriptor d;
    memcpy(&d, p + i * sizeof d, sizeof d);
    c->x[i].addr = d.address_0 | (u64)d.address_32 << 32 | (u64)d.address_36 << 36;
    c->x[i].size = d.size;
    c->x_counters[i] = d.index | d.index_6 << 6;
  }
  return p + count * sizeof(HipcPointerDescriptor);
}

static u8* parse_maps(u8* p, u32 count, IpcBuf* bufs, int* kept) {
  *kept = min_int(count, MAX_BUFS);
  for (int i = 0; i < *kept; i++) {
    HipcMapDescriptor d;
    memcpy(&d, p + i * sizeof d, sizeof d);
    bufs[i].addr = d.address_0 | (u64)d.address_32 << 32 | (u64)d.address_36 << 36;
    bufs[i].size = d.size_0 | (u64)d.size_32 << 32;
    bufs[i].flags = d.transfer_attribute;
  }
  return p + count * sizeof(HipcMapDescriptor);
}

static u32 receive_list_entries(u32 receive_list_count) {
  if (receive_list_count <= HIPC_RECEIVE_LIST_INLINE)
    return 0;
  return receive_list_count == HIPC_RECEIVE_LIST_SINGLE ? 1
                                                        : receive_list_count - HIPC_RECEIVE_LIST_COUNT_OFFSET;
}

static void parse_receive_list(IpcCtx* c, const u8* p, u32 count) {
  c->nc = min_int(count, MAX_BUFS);
  for (int i = 0; i < c->nc; i++) {
    HipcReceiveListEntry e;
    memcpy(&e, p + i * sizeof e, sizeof e);
    c->c[i].addr = e.address_0 | (u64)e.address_32 << 32;
    c->c[i].size = e.size;
  }
}

/* the domain header in front of the CMIF one. gives back the request type */
static u32 parse_domain_header(IpcCtx* c, const u8* d) {
  CmifDomainInHeader h;
  memcpy(&h, d, sizeof h);
  c->is_domain = 1;
  c->domain_obj = h.object_id;
  c->nin_objs = min_int(h.num_in_objects, MAX_OBJECTS);
  memcpy(c->in_objs, d + sizeof h + h.data_size, c->nin_objs * sizeof *c->in_objs);
  return h.type;
}

static u8* align_data(const IpcCtx* c, u8* p) {
  return c->msg + (((p - c->msg) + IPC_DATA_ALIGN - 1) & ~(IPC_DATA_ALIGN - 1));
}

/* fills the context from the message, gives back the domain request type (0 outside of domains) */
static u32 parse(IpcCtx* c) {
  HipcHeader h;
  memcpy(&h, c->msg, sizeof h);
  c->type = h.tag;
  u8* p = c->msg + sizeof h;
  if (h.special_count)
    p = parse_special_header(c, p);
  p = parse_pointers(c, p, h.pointer_count);
  p = parse_maps(p, h.send_count, c->a, &c->na);
  p = parse_maps(p, h.receive_count, c->b, &c->nb);
  p = parse_maps(p, h.exchange_count, c->w, &c->nw);
  parse_receive_list(c, p + h.raw_count * sizeof(u32), receive_list_entries(h.receive_list_count));
  c->raw_size = IPC_MESSAGE_SIZE;
  /* TIPC (newer SDKs) puts the arguments right after the descriptors, with no header of its own */
  if (c->type >= TIPC_COMMAND_REQUEST) {
    c->tipc = 1;
    c->cmd = c->type - TIPC_COMMAND_REQUEST;
    c->raw = p;
    return 0;
  }
  u8* data = align_data(c, p);
  u32 domain_request = 0;
  c->is_domain = 0;
  if (c->sess && c->sess->is_domain &&
      (c->type == CMIF_COMMAND_REQUEST || c->type == CMIF_COMMAND_REQUEST_WITH_CONTEXT)) {
    domain_request = parse_domain_header(c, data);
    data += sizeof(CmifDomainInHeader);
  }
  CmifInHeader in;
  memcpy(&in, data, sizeof in);
  c->cmd = in.command_id;
  c->token = in.token;
  c->raw = data + sizeof in;
  return domain_request;
}

/* ============================================================ reply */
static u8* put_words(u8* p, const void* words, u32 count) {
  memcpy(p, words, count * sizeof(u32));
  return p + count * sizeof(u32);
}

/* outside of a domain every object in the reply goes out as a new session handle */
static u8* write_special_header(IpcCtx* c, u8* p, int objects_as_handles) {
  HipcSpecialHeader special = { .copy_handle_count = (u32)c->nout_copy,
                                .move_handle_count = (u32)c->nout_move + objects_as_handles };
  p = put_words(p, &special, 1);
  p = put_words(p, c->out_copy, c->nout_copy);
  p = put_words(p, c->out_move, c->nout_move);
  for (int i = 0; i < objects_as_handles; i++) {
    u32 h = session_new(c->out_objs[i]);
    p = put_words(p, &h, 1);
  }
  return p;
}

static u8* write_pointers(const IpcCtx* c, u8* p) {
  for (int i = 0; i < c->nx_out; i++) {
    u64 address = c->x_out_addr[i];
    HipcPointerDescriptor d = { .index = (u32)i,
                                .address_36 = (u32)(address >> 36) & 7,
                                .address_32 = (u32)(address >> 32) & 15,
                                .size = (u32)c->x_out_size[i] & 0xFFFF,
                                .address_0 = (u32)address };
    memcpy(p, &d, sizeof d);
    p += sizeof d;
  }
  return p;
}

static void write_tipc_data(const IpcCtx* c, u8* p, u32 payload) {
  memcpy(p, &c->rc, sizeof c->rc);
  memcpy(p + sizeof c->rc, c->out, payload);
}

static void write_cmif_data(IpcCtx* c, u8* p, u32 payload, int in_domain) {
  u8* data = align_data(c, p);
  if (in_domain) {
    CmifDomainOutHeader dh = { .num_out_objects = (u32)c->nout_objs };
    memcpy(data, &dh, sizeof dh);
    data += sizeof dh;
  }
  CmifOutHeader out = { CMIF_OUT_HEADER_MAGIC, 0, c->rc, c->token };
  memcpy(data, &out, sizeof out);
  memcpy(data + sizeof out, c->out, payload);
  if (!in_domain)
    return;
  u8* ids = data + sizeof out + payload;
  for (int i = 0; i < c->nout_objs; i++) {
    u32 id = domain_add(c->sess->domain, c->out_objs[i]);
    ids = put_words(ids, &id, 1);
  }
}

static void respond(IpcCtx* c) {
  memset(c->msg, 0, IPC_MESSAGE_SIZE);
  int in_domain = c->is_domain && !c->tipc;
  int objects_as_handles = in_domain ? 0 : c->nout_objs;
  u32 handles = c->nout_copy + c->nout_move + objects_as_handles;
  u32 payload = (c->out_size + 3) & ~3u;
  HipcHeader h = { .pointer_count = (u32)c->nx_out & 15, .special_count = handles != 0 };
  if (c->tipc) {
    h.raw_count = 1 + payload / sizeof(u32); /* the result code and the payload */
  } else {
    u32 head = sizeof h + (handles ? sizeof(HipcSpecialHeader) + handles * sizeof(u32) : 0) +
               c->nx_out * sizeof(HipcPointerDescriptor);
    u32 padding = ((head + IPC_DATA_ALIGN - 1) & ~(IPC_DATA_ALIGN - 1)) - head;
    u32 data = sizeof(CmifOutHeader) + payload;
    if (in_domain)
      data += sizeof(CmifDomainOutHeader) + c->nout_objs * sizeof(u32);
    /* the real kernel leaves the same 16 bytes of slack */
    h.raw_count = (padding + data + 3 + IPC_DATA_ALIGN) / sizeof(u32);
  }
  memcpy(c->msg, &h, sizeof h);
  u8* p = c->msg + sizeof h;
  if (handles)
    p = write_special_header(c, p, objects_as_handles);
  p = write_pointers(c, p);
  if (c->tipc)
    write_tipc_data(c, p, payload);
  else
    write_cmif_data(c, p, payload, in_domain);
}

/* ============================================================ requests */
static SvcObj* domain_get(KSession* s, u32 id) {
  Domain* d = s->domain;
  if (!d)
    return NULL;
  pm_lock(&d->lk);
  SvcObj* o = (id && id <= (u32)d->n) ? d->obj[id - 1] : NULL;
  if (o)
    __atomic_add_fetch(&o->refs, 1, __ATOMIC_SEQ_CST);
  pm_unlock(&d->lk);
  return o;
}

static void domain_close_object(Domain* d, u32 id) {
  if (!d)
    return;
  SvcObj* old = NULL;
  pm_lock(&d->lk);
  if (id && id <= (u32)d->n) {
    old = d->obj[id - 1];
    d->obj[id - 1] = NULL;
  }
  pm_unlock(&d->lk);
  svcobj_unref(old);
}

/* object passed IN to a command (IStorage pushed to an applet...): domain id or a moved session handle. it
   comes back referenced, the caller unrefs it */
SvcObj* ipc_in_obj(IpcCtx* c, int i) {
  if (c->is_domain)
    return (i < c->nin_objs && c->sess) ? domain_get(c->sess, c->in_objs[i]) : NULL;
  if (i >= c->nmove)
    return NULL;
  KSession* s = (KSession*)h_get_type(c->move_h[i], KO_SESSION);
  if (!s || !s->obj)
    return NULL;
  __atomic_add_fetch(&s->obj->refs, 1, __ATOMIC_SEQ_CST);
  return s->obj;
}

static u32 convert_to_domain(KSession* s) {
  s->is_domain = 1;
  if (s->domain)
    return 1;
  Domain* d = calloc(1, sizeof *d);
  pm_init(&d->lk);
  d->refs = 1;
  s->domain = d;
  s->obj->refs++;
  return domain_add(d, s->obj);
}

static u32 clone_session(KSession* s) {
  s->obj->refs++;
  u32 h = session_new(s->obj);
  KSession* clone = (KSession*)h_get_type(h, KO_SESSION);
  if (s->is_domain && s->domain) {
    clone->is_domain = 1;
    clone->domain = s->domain;
    pm_lock(&s->domain->lk);
    s->domain->refs++;
    pm_unlock(&s->domain->lk);
  }
  return h;
}

/* messages for the session itself, not for the service behind it */
static void handle_control(IpcCtx* c) {
  KSession* s = c->sess;
  switch (c->cmd) {
    case CONTROL_CONVERT_CURRENT_OBJECT_TO_DOMAIN:
      out32(c, convert_to_domain(s));
      break;
    case CONTROL_CLONE_CURRENT_OBJECT:
    case CONTROL_CLONE_CURRENT_OBJECT_EX:
      out_move_h(c, clone_session(s));
      break;
    case CONTROL_QUERY_POINTER_BUFFER_SIZE:
      out32(c, POINTER_BUFFER_SIZE);
      break;
    default:
      WARN("control %u\n", c->cmd);
      break;
  }
}

static void dispatch(SvcObj* obj, IpcCtx* c) {
  LOGV("IPC %s cmd %u\n", obj->name, c->cmd);
  c->rc = (u32)obj->dispatch(obj, c);
  log_request(obj, c);
}

static void handle_domain_request(IpcCtx* c, u32 request) {
  if (request == CMIF_DOMAIN_REQUEST_CLOSE) {
    domain_close_object(c->sess->domain, c->domain_obj);
    return;
  }
  SvcObj* obj = domain_get(c->sess, c->domain_obj);
  if (!obj) {
    WARN("invalid domain object %u\n", c->domain_obj);
    c->rc = SF_CMIF_RESULT_INVALID_NUM_IN_OBJECTS;
    return;
  }
  dispatch(obj, c);
  svcobj_unref(obj);
}

void ipc_handle(KThread* t, u32 handle, u64 msg_addr) {
  CPU* cpu = &t->cpu;
  KSession* s = (KSession*)h_get_type(handle, KO_SESSION);
  if (!s) {
    WARN("SendSyncRequest to invalid handle %x (pc=%llx)\n", handle, (unsigned long long)cpu->pc);
    cpu->x[0] = SVC_RESULT_INVALID_HANDLE;
    return;
  }
  cpu->x[0] = 0;
  IpcCtx* c = calloc(1, sizeof *c);
  c->th = t;
  c->msg = GP(msg_addr);
  c->msg_addr = msg_addr;
  c->sess = s;
  u32 domain_request = parse(c);
  if (c->type != CMIF_COMMAND_CLOSE && c->type != TIPC_COMMAND_CLOSE) { /* the client closes the handle */
    if (c->type == CMIF_COMMAND_CONTROL || c->type == CMIF_COMMAND_CONTROL_WITH_CONTEXT)
      handle_control(c);
    else if (c->is_domain)
      handle_domain_request(c, domain_request);
    else
      dispatch(s->obj, c);
    respond(c);
  }
  free(c);
}
