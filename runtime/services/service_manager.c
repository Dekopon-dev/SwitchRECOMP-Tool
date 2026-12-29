/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* sm:, the service registry, and the stubs behind every service the runtime has no real version of */
#include "services.h"
#include "audio.h"

/* ============================================================ registry */
#define MAX_SERVICES 256
static ServiceEntry g_services[MAX_SERVICES];
static int g_nservices;

void services_register(const ServiceEntry* list, int count) {
  for (int i = 0; i < count && g_nservices < MAX_SERVICES; i++)
    g_services[g_nservices++] = list[i];
}

SvcObj* svc_open(const char* name) {
  for (int i = 0; i < g_nservices; i++)
    if (!strcmp(g_services[i].name, name))
      return g_services[i].create();
  return NULL;
}

/* ============================================================ replies */
void out_event(IpcCtx* c, KEvent* e) {
  out_copy_h(c, h_new(&e->o));
}

void out_new_event(IpcCtx* c, const char* name, int signaled) {
  KEvent* e = kevent_new(name);
  e->signaled = signaled;
  out_event(c, e);
}

void out_service(IpcCtx* c, const char* name, ServiceDispatch dispatch) {
  out_obj(c, svcobj_new(name, dispatch, 0));
}

KEvent* permanent_event(const char* name) {
  KEvent* e = kevent_new(name);
  kobj_ref(&e->o);
  return e;
}

/* ============================================================ stubs */
/* only warn the first few times per command, some games call them in a loop */
#define MAX_WARNED 512
#define WARN_TIMES 3

static int warn_again(const char* name, u32 cmd) {
  static struct {
    const char* name;
    u32 cmd, times;
  } seen[MAX_WARNED];
  static int nseen;
  for (int i = 0; i < nseen; i++)
    if (seen[i].cmd == cmd && !strcmp(seen[i].name, name))
      return ++seen[i].times <= WARN_TIMES;
  if (nseen < MAX_WARNED) {
    seen[nseen].name = name;
    seen[nseen].cmd = cmd;
    seen[nseen++].times = 1;
  }
  return 1;
}

int stub_ok(SvcObj* o, IpcCtx* c) {
  if (warn_again(o->name, c->cmd))
    LOG("  [stub] %s cmd %u -> ok\n", o->name, c->cmd);
  return 0;
}

/* each (service, command) gets logged once, so a game stuck waiting on one of them shows up in the log */
#define MAX_LOGGED 96

int empty_ok(SvcObj* o, IpcCtx* c) {
  static struct {
    const char* name;
    u32 cmd;
  } seen[MAX_LOGGED];
  static int nseen;
  for (int i = 0; i < nseen; i++)
    if (seen[i].name == o->name && seen[i].cmd == c->cmd)
      return 0;
  if (nseen < MAX_LOGGED) {
    seen[nseen].name = o->name;
    seen[nseen++].cmd = c->cmd;
    LOG("ipc: %s cmd %u answered empty\n", o->name, c->cmd);
  }
  return 0;
}

int silent_ok(SvcObj* o, IpcCtx* c) {
  (void)o;
  (void)c;
  return 0;
}

SvcObj* stub_service(const char* name) {
  return svcobj_new(name, empty_ok, 0);
}

/* a service or interface that isn't in the runtime at all: everything succeeds */
#define SERVICE_NAME_MAX 16

static int unknown_service(SvcObj* o, IpcCtx* c) {
  if (warn_again(o->name, c->cmd))
    WARN("  [not implemented] %s cmd %u -> ok\n", o->name, c->cmd);
  return 0;
}

SvcObj* svc_generic(const char* name) {
  SvcObj* o = svcobj_new("generic", unknown_service, SERVICE_NAME_MAX);
  strncpy(o->data, name, SERVICE_NAME_MAX - 1);
  o->name = o->data;
  return o;
}

/* ============================================================ sm: */
static void get_service_handle(IpcCtx* c) {
  char name[9] = { 0 };
  memcpy(name, c->raw, 8);
  SvcObj* s = svc_open(name);
  if (!s) {
    WARN("sm: service '%s' does not exist in SwitchRecomp: using a stub\n", name);
    s = svc_generic(name);
  }
  LOG("sm: GetServiceHandle(%s)\n", name);
  out_move_h(c, session_new(s));
}

static int service_manager(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IUserInterface_GetServiceHandle:
      get_service_handle(c);
      return 0;
    case IUserInterface_RegisterClient:
    case IUserInterface_RegisterService:
    case IUserInterface_UnregisterService:
    case IUserInterface_DetachClient:
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_service_manager(void) {
  return svcobj_new("sm:", service_manager, 0);
}

void services_init(void) {
  static const ServiceEntry list[] = { { "sm:", new_service_manager } };
  REGISTER_SERVICES(list);
  swr_audio_init(); /* the pc's output, before the services that use it */
  audio_renderer_init();
  audio_out_init();
  applet_init();
  settings_init();
  time_init();
  account_init();
  ro_init();
  opus_init();
  network_init();
  nfp_init();
  mii_init();
  system_init();
  hid_init();
  fs_init();
  vi_init();
  nv_init();
  font_init();
}
