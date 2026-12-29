/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* acc:u0, acc:u1, acc:su: one local user with no network account */
#include "services.h"

const u64 g_user_id[2] = { 0x0123456789ABCDEFull, 0xFEDCBA9876543210ull };

#define NETWORK_SERVICE_ACCOUNT_ID 0x0123456789ABCDEFull
#define LAST_EDIT_TIMESTAMP 1600000000

/* AccountProfileBase of libnx */
typedef struct {
  u64 user_id[2];
  u64 last_edit_timestamp;
  char nickname[0x20];
} ProfileBase;

static void out_profile_base(IpcCtx* c) {
  ProfileBase base = { .last_edit_timestamp = LAST_EDIT_TIMESTAMP, .nickname = USER_NICKNAME };
  memcpy(base.user_id, g_user_id, sizeof base.user_id);
  outbytes(c, &base, sizeof base);
}

static int profile(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IProfile_Get:
      clear_output(c, 0); /* UserData */
      out_profile_base(c);
      return 0;
    case IProfile_GetBase:
      out_profile_base(c);
      return 0;
    case IProfile_GetImageSize:
    case IProfile_LoadImage:
      out32(c, 0);
      return 0;
  }
  return stub_ok(o, c);
}

/* IManagerForApplication, the network service side of a user. there's no NSA on pc, so CheckAvailability says
   "not available" (same as yuzu) and the account id is a fixed non-zero value */
static int manager_for_application(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IManagerForApplication_CheckAvailability:
      out8(c, 0);
      return 0;
    case IManagerForApplication_GetAccountId:
      out64(c, NETWORK_SERVICE_ACCOUNT_ID);
      return 0;
  }
  return stub_ok(o, c);
}

/* the only user first and zeros for the rest. nn::account::PopOpenUsers counts the non-zero entries and
   aborts if there are more than it asked for (bayonetta 3 at boot had stack garbage in the buffer) */
static void list_users(IpcCtx* c) {
  u64 size;
  u8* out = output_buffer(c, 0, &size);
  if (!out)
    return;
  memset(out, 0, size);
  if (size >= USER_ID_SIZE)
    memcpy(out, g_user_id, USER_ID_SIZE);
}

static int account_service(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IAccountServiceForApplication_GetUserCount:
    case IAccountServiceForApplication_ListOpenContextStoredUsers_5_0_0:
      out32(c, 1);
      return 0;
    case IAccountServiceForApplication_GetUserExistence:
      out8(c, 1);
      return 0;
    case IAccountServiceForApplication_ListAllUsers:
    case IAccountServiceForApplication_ListOpenUsers:
    case IAccountServiceForApplication_ListOpenContextStoredUsers:
      list_users(c);
      return 0;
    case IAccountServiceForApplication_GetLastOpenedUser:
    case IAccountServiceForApplication_TrySelectUserWithoutInteraction:
      outbytes(c, g_user_id, USER_ID_SIZE);
      return 0;
    case IAccountServiceForApplication_GetProfile:
      out_service(c, "IProfile", profile);
      return 0;
    case IAccountServiceForApplication_IsUserRegistrationRequestPermitted:
    case IAccountServiceForApplication_IsUserAccountSwitchLocked:
      out8(c, 0);
      return 0;
    /* LoadOpenContext gives back the manager of the user the game started with. splatoon 3 calls through it
       in IsNetworkServiceAccountAvailable */
    case IAccountServiceForApplication_GetBaasAccountManagerForApplication:
    case IAccountServiceForApplication_LoadOpenContext:
      out_service(c, "IManagerForApplication", manager_for_application);
      return 0;
    case IAccountServiceForApplication_InitializeApplicationInfoV0:
    case IAccountServiceForApplication_InitializeApplicationInfo:
    case IAccountServiceForApplication_StoreSaveDataThumbnail:
    case IAccountServiceForApplication_ClearSaveDataThumbnail:
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_account(void) {
  return svcobj_new("acc:u0", account_service, 0);
}

void account_init(void) {
  static const ServiceEntry list[] = { { "acc:u0", new_account },
                                       { "acc:u1", new_account },
                                       { "acc:su", new_account } };
  REGISTER_SERVICES(list);
}
