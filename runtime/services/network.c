/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* everything that talks to a network, on a console that has none: nifm, friends, sockets, ssl, bcat, local
   play and the shops. the interfaces exist and answer what an offline console does */
#include "services.h"

/* ============================================================ nifm */
#define NIFM_REQUEST_NOT_SUBMITTED 1 /* a NifmRequestState */

static int nifm_request(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case nifm_IRequest_GetRequestState:
      out32(c, NIFM_REQUEST_NOT_SUBMITTED);
      return 0;
    case nifm_IRequest_GetResult:
      return NIFM_RESULT_NO_CONNECTION;
    case nifm_IRequest_GetSystemEventReadableHandles:
      out_new_event(c, "nifm0", 1);
      out_new_event(c, "nifm1", 0);
      return 0;
  }
  return 0;
}

static int nifm_general_service(SvcObj* o, IpcCtx* c) {
  static const u8 client_id[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
  (void)o;
  switch (c->cmd) {
    case IGeneralService_CreateRequest:
      out_service(c, "IRequest", nifm_request);
      return 0;
    case IGeneralService_CreateScanRequest:
      out_service(c, "IScanRequest", nifm_request);
      return 0;
    case IGeneralService_GetCurrentNetworkProfile:
    case IGeneralService_GetCurrentIpAddress:
      return NIFM_RESULT_NO_CONNECTION;
    case IGeneralService_GetInternetConnectionStatus:
      out32(c, 0);
      return 0;
    case IGeneralService_IsAnyInternetRequestAccepted:
    case IGeneralService_IsAnyForegroundRequestAccepted:
      out8(c, 0);
      return 0;
    case IGeneralService_GetClientId:
      outbytes(c, client_id, sizeof client_id);
      return 0;
  }
  return 0;
}

static int nifm_service(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case nifm_IStaticService_CreateGeneralServiceOld:
    case nifm_IStaticService_CreateGeneralService:
      out_service(c, "IGeneralService", nifm_general_service);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_nifm(void) {
  return svcobj_new("nifm", nifm_service, 0);
}

/* ============================================================ friends */
static int friend_service(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == IFriendService_GetCompletionEvent)
    out_new_event(c, "friend", 0);
  else if (c->cmd >= IFriendService_GetFriendListIds && c->cmd <= IFriendService_UpdateFriendInfo)
    out32(c, 0); /* friends */
  return 0;
}

static int friend_notifications(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == INotificationService_GetEvent)
    out_new_event(c, "friend notif", 0);
  return c->cmd == INotificationService_Pop ? FRIENDS_RESULT_NO_NOTIFICATION : 0;
}

static int friend_creator(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case friends_IServiceCreator_CreateFriendService:
      out_service(c, "IFriendService", friend_service);
      return 0;
    case friends_IServiceCreator_CreateNotificationService:
      out_service(c, "INotificationService", friend_notifications);
      return 0;
    case friends_IServiceCreator_CreateDaemonSuspendSessionService:
      out_obj(c, stub_service("IDaemonSuspendSessionService"));
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_friend(void) {
  return svcobj_new("friend", friend_creator, 0);
}

/* ============================================================ sockets */
#define LINUX_EISCONN 106 /* bsd answers with linux's numbers, whatever the game's libc uses */

static int socket_client(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IClient_RegisterClient:
      out32(c, 0);
      return 0;
    case IClient_StartMonitoring:
      return 0;
  }
  out32(c, (u32)-1);
  out32(c, LINUX_EISCONN);
  return 0;
}

static SvcObj* new_bsd(void) {
  return svcobj_new("bsd", socket_client, 0);
}

static int ssl_service(SvcObj* o, IpcCtx* c) {
  if (c->cmd != ISslService_CreateContext)
    return empty_ok(o, c);
  out_obj(c, stub_service("ISslContext"));
  return 0;
}

static SvcObj* new_ssl(void) {
  return svcobj_new("ssl", ssl_service, 0);
}

/* ============================================================ bcat, news and data the publisher sends */
/* the delivery cache is empty and every sync is done as soon as it starts. games wait on the progress object
 */
#define DELIVERY_CACHE_PROGRESS_DONE 9

typedef struct {
  u32 status, result;
} DeliveryCacheProgress; /* the start of it, the rest stays 0 */

static int bcat_progress(SvcObj* o, IpcCtx* c) {
  static const DeliveryCacheProgress done = { DELIVERY_CACHE_PROGRESS_DONE, 0 };
  (void)o;
  switch (c->cmd) {
    case IDeliveryCacheProgressService_GetEvent:
      out_new_event(c, "bcat progress", 1);
      return 0;
    case IDeliveryCacheProgressService_GetImpl:
      clear_output(c, 0);
      fill_output(c, 0, &done, sizeof done);
      return 0;
  }
  return 0;
}

static int bcat_directory(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == IDeliveryCacheDirectoryService_Read || c->cmd == IDeliveryCacheDirectoryService_GetCount)
    out32(c, 0);
  return 0;
}

static int bcat_file(SvcObj* o, IpcCtx* c) {
  static const u8 digest[16];
  (void)o;
  switch (c->cmd) {
    case IDeliveryCacheFileService_Open:
      return BCAT_RESULT_NOT_FOUND;
    case IDeliveryCacheFileService_Read:
    case IDeliveryCacheFileService_GetSize:
      out64(c, 0);
      return 0;
    case IDeliveryCacheFileService_GetDigest:
      outbytes(c, digest, sizeof digest);
      return 0;
  }
  return 0;
}

static int bcat_storage(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IDeliveryCacheStorageService_CreateFileService:
      out_service(c, "IDeliveryCacheFileService", bcat_file);
      return 0;
    case IDeliveryCacheStorageService_CreateDirectoryService:
      out_service(c, "IDeliveryCacheDirectoryService", bcat_directory);
      return 0;
    case IDeliveryCacheStorageService_EnumerateDeliveryCacheDirectory:
      out32(c, 0);
      return 0;
  }
  return 0;
}

static int bcat_service(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IBcatService_RequestSyncDeliveryCache:
    case IBcatService_RequestSyncDeliveryCacheWithDirectoryName:
    case IBcatService_RequestSyncDeliveryCacheWithApplicationId:
    case IBcatService_RequestSyncDeliveryCacheWithApplicationIdAndDirectoryName:
    case IBcatService_GetDeliveryCacheStorageUpdateNotifier:
    case IBcatService_RequestSuspendDeliveryTask:
      out_service(c, "IDeliveryCacheProgressService", bcat_progress);
      return 0;
  }
  return 0;
}

static int bcat_creator(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case bcat_IServiceCreator_CreateBcatService:
      out_service(c, "IBcatService", bcat_service);
      return 0;
    case bcat_IServiceCreator_CreateDeliveryCacheStorageService:
    case bcat_IServiceCreator_CreateDeliveryCacheStorageServiceWithApplicationId:
      out_service(c, "IDeliveryCacheStorageService", bcat_storage);
      return 0;
  }
  return 0;
}

static SvcObj* new_bcat(void) {
  return svcobj_new("bcat", bcat_creator, 0);
}

/* ============================================================ local play */
static int ldn_creator(SvcObj* o, IpcCtx* c) {
  if (c->cmd != IUserServiceCreator_CreateUserLocalCommunicationService)
    return empty_ok(o, c);
  out_obj(c, stub_service("IUserLocalCommunicationService"));
  return 0;
}

static SvcObj* new_ldn(void) {
  return svcobj_new("ldn:u", ldn_creator, 0);
}

/* ============================================================ add-on content and its shop */
#define ADD_ON_CONTENT_OFFSET 0x1000 /* a title's add-ons start this far after its own id */

static int purchase_events(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IPurchaseEventManager_GetPurchasedEventReadableHandle:
      out_new_event(c, "aoc purchase", 0);
      return 0;
    case IPurchaseEventManager_PopPurchasedProductInfo:
    case IPurchaseEventManager_PopPurchasedProductInfoWithUid:
      return NIM_SHOP_RESULT_NO_PURCHASE;
  }
  return 0;
}

static int add_on_content_manager(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IAddOnContentManager_CountAddOnContentByApplicationId:
    case IAddOnContentManager_ListAddOnContentByApplicationId:
    case IAddOnContentManager_CountAddOnContent:
    case IAddOnContentManager_ListAddOnContent:
      out32(c, 0);
      return 0;
    case IAddOnContentManager_GetAddOnContentBaseId:
    case IAddOnContentManager_PrepareAddOnContentByApplicationId:
      out64(c, (g_title_id & ~0xFFFull) + ADD_ON_CONTENT_OFFSET);
      return 0;
    case IAddOnContentManager_GetAddOnContentListChangedEvent:
    case IAddOnContentManager_GetAddOnContentListChangedEventWithProcessId:
      out_new_event(c, "aoc", 0);
      return 0;
    case IAddOnContentManager_CreateEcPurchasedEventManager:
    case IAddOnContentManager_CreatePermanentEcPurchasedEventManager:
      out_service(c, "IPurchaseEventManager", purchase_events);
      return 0;
  }
  return 0;
}

static SvcObj* new_aoc(void) {
  return svcobj_new("aoc:u", add_on_content_manager, 0);
}

/* ============================================================ */
void network_init(void) {
  static const ServiceEntry list[] = {
    { "nifm:u", new_nifm },     { "nifm:a", new_nifm },     { "nifm:s", new_nifm },
    { "friend:u", new_friend }, { "friend:a", new_friend }, { "friend:v", new_friend },
    { "bsd:u", new_bsd },       { "bsd:s", new_bsd },       { "ssl", new_ssl },
    { "bcat:u", new_bcat },     { "bcat:a", new_bcat },     { "ldn:u", new_ldn },
    { "aoc:u", new_aoc },
  };
  REGISTER_SERVICES(list);
}
