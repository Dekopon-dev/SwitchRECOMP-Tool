/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* nfp:user and nfc:user, amiibo. no figure ever shows up on the reader, but the states follow the calls:
   super mario odyssey finalizes nfp on every scene change and a thread of it waits for GetState to say so
   before it exits */
#include "services.h"

/* NfcState and NfpDeviceState of libnx */
enum {
  NFC_STATE_NON_INITIALIZED,
  NFC_STATE_INITIALIZED
};
enum {
  NFP_DEVICE_INITIALIZED,
  NFP_DEVICE_SEARCHING_FOR_TAG,
  NFP_DEVICE_TAG_FOUND,
  NFP_DEVICE_TAG_REMOVED,
  NFP_DEVICE_TAG_MOUNTED,
  NFP_DEVICE_UNAVAILABLE,
  NFP_DEVICE_FINALIZED,
};

#define PLAYER_1 0 /* its controller is the only reader, and this is its handle too */

typedef struct {
  int initialized;
  u32 device_state;
  KEvent *activate, *deactivate, *availability_change;
} NfpUser;

static void set_state(NfpUser* u, int initialized, u32 device_state) {
  u->initialized = initialized;
  u->device_state = device_state;
}

static u32 list_devices(const NfpUser* u, IpcCtx* c) {
  u64 size;
  u64* devices = output_buffer(c, 0, &size);
  if (!u->initialized || !devices || size < sizeof *devices)
    return 0;
  devices[0] = PLAYER_1;
  return 1;
}

/* the same event every time, and it stays around until the interface closes */
static void out_kept_event(IpcCtx* c, KEvent** e) {
  if (!*e)
    *e = permanent_event("nfp");
  out_event(c, *e);
}

static int nfp_user(SvcObj* o, IpcCtx* c) {
  NfpUser* u = o->data;
  switch (c->cmd) {
    case IUser_Initialize:
      set_state(u, 1, NFP_DEVICE_INITIALIZED);
      return 0;
    case IUser_Finalize:
      set_state(u, 0, NFP_DEVICE_INITIALIZED);
      return 0;
    case IUser_ListDevices:
      out32(c, list_devices(u, c));
      return 0;
    case IUser_StartDetection:
      if (u->initialized)
        u->device_state = NFP_DEVICE_SEARCHING_FOR_TAG;
      return 0;
    case IUser_StopDetection:
      if (u->initialized)
        u->device_state = NFP_DEVICE_INITIALIZED;
      return 0;
    case IUser_AttachActivateEvent:
      out_kept_event(c, &u->activate);
      return 0;
    case IUser_AttachDeactivateEvent:
      out_kept_event(c, &u->deactivate);
      return 0;
    case IUser_AttachAvailabilityChangeEvent:
      out_kept_event(c, &u->availability_change);
      return 0;
    case IUser_GetState:
      out32(c, u->initialized ? NFC_STATE_INITIALIZED : NFC_STATE_NON_INITIALIZED);
      return 0;
    case IUser_GetDeviceState:
      out32(c, u->initialized ? u->device_state : NFP_DEVICE_FINALIZED);
      return 0;
    case IUser_GetNpadId:
      out32(c, PLAYER_1);
      return 0;
    case IUser_GetApplicationArea2:
      out32(c, 0);
      return 0;
    case IUser_RecreateApplicationArea:
      return NFP_RESULT_DEVICE_NOT_FOUND;
  }
  /* the rest reads or writes a tag */
  return c->cmd >= IUser_Mount && c->cmd <= IUser_GetModelInfo ? NFP_RESULT_DEVICE_NOT_FOUND : 0;
}

static void nfp_user_destroy(SvcObj* o) {
  NfpUser* u = o->data;
  KEvent* events[] = { u->activate, u->deactivate, u->availability_change };
  for (int i = 0; i < ARRAY_LEN(events); i++)
    if (events[i])
      kobj_unref(&events[i]->o);
}

static int nfp_manager(SvcObj* o, IpcCtx* c) {
  if (c->cmd != IUserManager_CreateUserInterface)
    return empty_ok(o, c);
  SvcObj* user = svcobj_new("IUser", nfp_user, sizeof(NfpUser));
  user->destroy = nfp_user_destroy;
  out_obj(c, user);
  return 0;
}

static SvcObj* new_nfp(void) {
  return svcobj_new("nfp:user", nfp_manager, 0);
}

void nfp_init(void) {
  static const ServiceEntry list[] = { { "nfp:user", new_nfp }, { "nfc:user", new_nfp } };
  REGISTER_SERVICES(list);
}
