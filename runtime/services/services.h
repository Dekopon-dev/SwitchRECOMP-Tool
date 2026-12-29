/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* what every service file uses: buffers and replies in host terms, the shared stubs, and each file's init */
#ifndef SWR_SERVICES_H
#define SWR_SERVICES_H
#include "rt.h"
#include "ipc_cmds.h"

typedef int (*ServiceDispatch)(SvcObj* o, IpcCtx* c);
typedef SvcObj* (*ServiceConstructor)(void);

typedef struct {
  const char* name;
  ServiceConstructor create;
} ServiceEntry;

#define REGISTER_SERVICES(list) services_register(list, ARRAY_LEN(list))
void services_register(const ServiceEntry* list, int count);
SvcObj* svc_open(const char* name); /* NULL when nothing registered it */

/* ==== the game's buffers. NULL when the message has none at that index */
static inline void* input_buffer(IpcCtx* c, int index, u64* size) {
  u64 a;
  return buf_in(c, index, &a, size) && a ? GP(a) : NULL;
}

static inline void* output_buffer(IpcCtx* c, int index, u64* size) {
  u64 a;
  return buf_out(c, index, &a, size) && a ? GP(a) : NULL;
}

/* copies as much as fits */
static inline void fill_output(IpcCtx* c, int index, const void* data, u64 size) {
  u64 room;
  void* out = output_buffer(c, index, &room);
  if (out)
    memcpy(out, data, size < room ? size : room);
}

static inline void clear_output(IpcCtx* c, int index) {
  u64 room;
  void* out = output_buffer(c, index, &room);
  if (out)
    memset(out, 0, room);
}

/* ==== replies */
static inline void out_float(IpcCtx* c, float x) {
  u32 bits;
  memcpy(&bits, &x, sizeof bits);
  out32(c, bits);
}

static inline float in_float(IpcCtx* c, u32 offset) {
  u32 bits = in32(c, offset);
  float x;
  memcpy(&x, &bits, sizeof x);
  return x;
}

void out_event(IpcCtx* c, KEvent* e); /* a new handle to it */
void out_new_event(IpcCtx* c, const char* name, int signaled);
void out_service(IpcCtx* c, const char* name, ServiceDispatch dispatch);
KEvent* permanent_event(const char* name); /* one the runtime keeps: closing its handles never frees it */

/* ==== stubs. each command they answer goes to the log, but not every time */
int stub_ok(SvcObj* o, IpcCtx* c); /* the default of a dispatch: a command the runtime should have */
int empty_ok(SvcObj* o, IpcCtx* c); /* for a dispatch, or as the default of one */
int silent_ok(SvcObj* o, IpcCtx* c); /* the same without the log line */
SvcObj* stub_service(const char* name);
SvcObj* svc_generic(const char* name); /* for a service the runtime doesn't have at all */

/* ==== the console's only user */
#define USER_ID_SIZE 16
extern const u64 g_user_id[2];
#define USER_NICKNAME "Player"

/* ==== the state audren and audout answer with. AudioOutState of libnx */
enum {
  AUDIO_STARTED,
  AUDIO_STOPPED
};

/* ==== am storage */
SvcObj* storage_new(u64 size, const void* data);
const u8* storage_data(const SvcObj* storage, u64* size);

/* ==== set */
#define LANGUAGE_COUNT 18
#define LANGUAGE_COUNT_1_0_0 15 /* the ones the first firmware had */
u64 language_code(u32 index); /* an nn::settings::LanguageCode, 0 when there is no such language */

void applet_init(void);
void library_applet_create(IpcCtx* c);
void settings_init(void);
void time_init(void);
void account_init(void);
void ro_init(void);
void audio_renderer_init(void);
void audio_out_init(void);
void opus_init(void);
void network_init(void);
void nfp_init(void);
void mii_init(void);
void system_init(void);
void font_init(void);
void hid_init(void);
void fs_init(void);
void vi_init(void);
void nv_init(void);
#endif
