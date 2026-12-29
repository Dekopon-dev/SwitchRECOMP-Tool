/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* appletOE / appletAE: the message queue, the application proxy and the objects behind it. the library
   applets (keyboard, error...) are in library_applet.c */
#include "services.h"

/* ============================================================ messages */
/* AppletMessage. 1 isn't in libnx, switchbrew calls it ChangeIntoForeground */
enum {
  APPLET_MESSAGE_CHANGE_INTO_FOREGROUND = 1,
  APPLET_MESSAGE_FOCUS_STATE_CHANGED = 15,
  APPLET_MESSAGE_OPERATION_MODE_CHANGED = 30,
  APPLET_MESSAGE_PERFORMANCE_MODE_CHANGED = 31,
};

#define APPLET_FOCUS_STATE_IN_FOCUS 1
#define MAX_MESSAGES 16

static KEvent* g_message_event;
static u32 g_messages[MAX_MESSAGES];
static int g_nmessages;

static KEvent* g_launchable_event;
static KEvent* g_resolution_event;

static void push_message(u32 message) {
  pm_lock(&g_klock);
  if (g_nmessages < MAX_MESSAGES)
    g_messages[g_nmessages++] = message;
  pm_unlock(&g_klock);
  kevent_signal(g_message_event);
}

/* the event stays signaled while messages are left */
static int pop_message(u32* message) {
  pm_lock(&g_klock);
  int any = g_nmessages > 0;
  if (any) {
    *message = g_messages[0];
    memmove(g_messages, g_messages + 1, --g_nmessages * sizeof *g_messages);
  }
  if (!g_nmessages)
    g_message_event->signaled = 0;
  pm_unlock(&g_klock);
  return any;
}

static int receive_message(IpcCtx* c) {
  u32 message;
  if (!pop_message(&message))
    return AM_RESULT_NO_MESSAGES;
  static int said;
  if (said < 16) {
    said++;
    LOG("applet: message %u delivered (%d left)\n", message, g_nmessages);
  }
  out32(c, message);
  return 0;
}

/* ============================================================ ICommonStateGetter */
static void out_display_resolution(IpcCtx* c) {
  out32(c, g_opt_docked ? 1920 : 1280);
  out32(c, g_opt_docked ? 1080 : 720);
}

static int common_state_getter(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ICommonStateGetter_GetEventHandle:
      out_event(c, g_message_event);
      return 0;
    case ICommonStateGetter_ReceiveMessage:
      return receive_message(c);
    case ICommonStateGetter_GetOperationMode:
      out8(c, (u8)g_opt_docked);
      return 0;
    case ICommonStateGetter_GetPerformanceMode:
      out32(c, (u32)g_opt_docked);
      return 0;
    case ICommonStateGetter_GetBootMode:
    case ICommonStateGetter_SetHandlingHomeButtonShortPressedEnabled:
      out8(c, 0);
      return 0;
    case ICommonStateGetter_GetCurrentFocusState:
      out8(c, APPLET_FOCUS_STATE_IN_FOCUS);
      return 0;
    case ICommonStateGetter_GetAcquiredSleepLockEvent:
      out_new_event(c, "sleep lock", 0);
      return 0;
    case ICommonStateGetter_GetDefaultDisplayResolution:
    case ICommonStateGetter_GetHdcpAuthenticationState:
      out_display_resolution(c);
      return 0;
    case ICommonStateGetter_GetDefaultDisplayResolutionChangeEvent:
    case ICommonStateGetter_GetHdcpAuthenticationStateChangeEvent:
      out_event(c, g_resolution_event);
      return 0;
    case ICommonStateGetter_GetSettingsPlatformRegion:
      out32(c, 0);
      return 0;
    case ICommonStateGetter_ActivateMigrationService:
    case ICommonStateGetter_DeactivateMigrationService:
    case ICommonStateGetter_GetEvent403:
      out_new_event(c, "csg ev", 0);
      return 0;
    case ICommonStateGetter_RequestToAcquireSleepLock:
    case ICommonStateGetter_ReleaseSleepLock:
    case ICommonStateGetter_ReleaseSleepLockTransiently:
    case ICommonStateGetter_IsVrModeEnabled:
    case ICommonStateGetter_SetVrModeEnabled:
    case ICommonStateGetter_SetLcdBacklightOffEnabled:
    case ICommonStateGetter_BeginVrModeEx:
    case ICommonStateGetter_EndVrModeEx:
    case ICommonStateGetter_IsInControllerFirmwareUpdateSection:
    case ICommonStateGetter_SetVrPositionForDebug:
    case ICommonStateGetter_SetCpuBoostMode:
    case ICommonStateGetter_CancelCpuBoostMode:
    case ICommonStateGetter_GetBuiltInDisplayType:
    case ICommonStateGetter_SetRequestExitToLibraryAppletAtExecuteNextProgramEnabled:
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ ISelfController, IWindowController */
static int self_controller(SvcObj* o, IpcCtx* c) {
  static u64 next_layer = 1;
  switch (c->cmd) {
    case ISelfController_Exit: /* the system kills the process, libnx just sleeps until that happens */
      process_exit(0);
      return 0;
    case ISelfController_GetLibraryAppletLaunchableEvent:
      out_event(c, g_launchable_event);
      return 0;
    case ISelfController_CreateManagedDisplayLayer:
      out64(c, next_layer++);
      return 0;
    case ISelfController_CreateManagedDisplaySeparableLayer:
      out64(c, 1);
      out64(c, 2);
      return 0;
    case ISelfController_IsSystemBufferSharingEnabled:
    case ISelfController_GetAccumulatedSuspendedTickValue:
      out64(c, 0);
      return 0;
    case ISelfController_GetIdleTimeDetectionExtension:
      out32(c, 0);
      return 0;
    case ISelfController_IsAutoSleepDisabled:
      out8(c, 0);
      return 0;
    case ISelfController_GetAccumulatedSuspendedTickChangedEvent:
      out_new_event(c, "suspend", 0);
      return 0;
    case ISelfController_SetIdleTimeDetectionExtension:
    case ISelfController_SetAlbumImageTakenNotificationEnabled:
    case ISelfController_SetApplicationAlbumUserData:
    case ISelfController_SaveCurrentScreenshot:
      return 0;
  }
  return empty_ok(o, c);
}

#define APPLET_RESOURCE_USER_ID 0x1234

static int window_controller(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IWindowController_GetAppletResourceUserId:
      out64(c, APPLET_RESOURCE_USER_ID);
      return 0;
    case IWindowController_AcquireForegroundRights:
    case IWindowController_ReleaseForegroundRights:
    case IWindowController_RejectToChangeIntoBackground:
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ IApplicationFunctions */
#define LAUNCH_PARAMETER_KIND_PRESELECTED_USER 2
#define PRESELECTED_USER_MAGIC 0xC79497CAu /* LaunchParameterMagic */
#define SAVE_DATA_SIZE 0x4000000

typedef struct {
  u32 magic;
  u8 is_account_selected;
  u8 padding[3];
  u64 user_id[2];
  u8 reserved[0x70];
} PreselectedUserParameter;

/* the user the game was started with, once. there's no user channel data */
static int pop_launch_parameter(IpcCtx* c) {
  static int given;
  if (in32(c, 0) != LAUNCH_PARAMETER_KIND_PRESELECTED_USER || given)
    return AM_RESULT_NOT_AVAILABLE;
  given = 1;
  PreselectedUserParameter p = { .magic = PRESELECTED_USER_MAGIC, .is_account_selected = 1 };
  memcpy(p.user_id, g_user_id, sizeof p.user_id);
  out_obj(c, storage_new(sizeof p, &p));
  return 0;
}

static int application_functions(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IApplicationFunctions_PopLaunchParameter:
      return pop_launch_parameter(c);
    case IApplicationFunctions_CreateApplicationAndPushAndRequestToStart:
      out_obj(c, storage_new(in64(c, 0), NULL));
      return 0;
    case IApplicationFunctions_GetDesiredLanguage:
      out64(c, language_code(g_opt_lang % LANGUAGE_COUNT_1_0_0));
      return 0;
    case IApplicationFunctions_EnsureSaveData:
    case IApplicationFunctions_ExtendSaveData:
      out64(c, 0);
      return 0;
    case IApplicationFunctions_GetSaveDataSize:
      out64(c, SAVE_DATA_SIZE);
      out64(c, SAVE_DATA_SIZE); /* the journal */
      return 0;
    case IApplicationFunctions_QueryApplicationPlayStatistics:
      out32(c, 0);
      return 0;
    case IApplicationFunctions_GetDisplayVersion: {
      char version[16] = "1.0.0";
      outbytes(c, version, sizeof version);
      return 0;
    }
    case IApplicationFunctions_NotifyRunning:
    case IApplicationFunctions_SetHdcpAuthenticationActivated:
      out8(c, 0);
      return 0;
    case IApplicationFunctions_GetPseudoDeviceId:
      out64(c, 0x1111222233334444ull);
      out64(c, 0x5555666677778888ull);
      return 0;
    case IApplicationFunctions_TryPopFromNotificationStorageChannel:
    case IApplicationFunctions_TryPopFromFriendInvitationStorageChannel:
      return AM_RESULT_NOT_AVAILABLE;
    case IApplicationFunctions_GetGpuErrorDetectedSystemEvent:
    case IApplicationFunctions_GetFriendInvitationStorageChannelEvent:
    case IApplicationFunctions_GetNotificationStorageChannelEvent:
    case IApplicationFunctions_GetHealthWarningDisappearedSystemEvent:
    case IApplicationFunctions_GetEvent210: /* SDK 20 games ask for it and wait on the event */
      out_new_event(c, "appfn ev", 0);
      return 0;
    case IApplicationFunctions_SetTerminateResult:
    case IApplicationFunctions_CreateCacheStorage:
    case IApplicationFunctions_GetSaveDataSizeMax:
    case IApplicationFunctions_BeginBlockingHomeButton:
    case IApplicationFunctions_EndBlockingHomeButton:
    case IApplicationFunctions_SelectApplicationLicense:
    case IApplicationFunctions_GetDeviceSaveDataSizeMax:
    case IApplicationFunctions_GetLimitedApplicationLicense:
    case IApplicationFunctions_GetLimitedApplicationLicenseUpgradableEvent:
    case IApplicationFunctions_InitializeGamePlayRecording:
    case IApplicationFunctions_SetGamePlayRecordingState:
    case IApplicationFunctions_RequestFlushGamePlayingMovieForDebug:
    case IApplicationFunctions_EnableApplicationCrashReport:
    case IApplicationFunctions_InitializeApplicationCopyrightFrameBuffer:
    case IApplicationFunctions_SetApplicationCopyrightImage:
    case IApplicationFunctions_ExecuteProgram:
    case IApplicationFunctions_EnableApplicationAllThreadDumpOnCrash:
    case IApplicationFunctions_SetMediaPlaybackStateForApplication:
    case IApplicationFunctions_Ignored61:
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ the small ones, and the proxy that hands them
 * out */
#define FLOAT_ONE_BITS 0x3F800000u

static int audio_controller(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IAudioController_GetMainAppletExpectedMasterVolume:
      out32(c, FLOAT_ONE_BITS);
      return 0;
    case IAudioController_GetLibraryAppletExpectedMasterVolume:
      out32(c, FLOAT_ONE_BITS);
      out32(c, FLOAT_ONE_BITS);
      return 0;
  }
  return 0;
}

static int library_applet_creator(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ILibraryAppletCreator_CreateLibraryApplet:
    case ILibraryAppletCreator_CreateLibraryAppletEx: /* SDK 20 (tomodachi uses it for the keyboard). same first arguments, and
                                        it has to return the object or the game calls through a null pointer
                                      */
      library_applet_create(c);
      return 0;
    case ILibraryAppletCreator_CreateStorage:
    case ILibraryAppletCreator_CreateTransferMemoryStorage:
      out_obj(c, storage_new(in64(c, 0), NULL));
      return 0;
  }
  return stub_ok(o, c);
}

static int application_proxy(SvcObj* o, IpcCtx* c) {
  static const struct {
    u32 cmd;
    const char* name;
    ServiceDispatch dispatch;
  } objects[] = {
    { IApplicationProxy_GetCommonStateGetter, "ICommonStateGetter", common_state_getter },
    { IApplicationProxy_GetSelfController, "ISelfController", self_controller },
    { IApplicationProxy_GetWindowController, "IWindowController", window_controller },
    { IApplicationProxy_GetAudioController, "IAudioController", audio_controller },
    { IApplicationProxy_GetDisplayController, "IDisplayController", silent_ok },
    { IApplicationProxy_GetProcessWindingController, "IProcessWindingController", empty_ok },
    { IApplicationProxy_GetLibraryAppletCreator, "ILibraryAppletCreator", library_applet_creator },
    { IApplicationProxy_GetApplicationFunctions, "IApplicationFunctions", application_functions },
    { IApplicationProxy_GetDebugFunctions, "IDebugFunctions", silent_ok },
  };
  for (int i = 0; i < ARRAY_LEN(objects); i++)
    if (objects[i].cmd == c->cmd) {
      out_service(c, objects[i].name, objects[i].dispatch);
      return 0;
    }
  return stub_ok(o, c);
}

static int proxy_service(SvcObj* o, IpcCtx* c) {
  if (c->cmd != IApplicationProxyService_OpenApplicationProxy)
    return stub_ok(o, c);
  out_service(c, "IApplicationProxy", application_proxy);
  return 0;
}

static SvcObj* new_applet_oe(void) {
  return svcobj_new("appletOE", proxy_service, 0);
}

static SvcObj* new_applet_ae(void) {
  return svcobj_new("appletAE", proxy_service, 0);
}

void applet_init(void) {
  static const ServiceEntry list[] = { { "appletOE", new_applet_oe }, { "appletAE", new_applet_ae } };
  REGISTER_SERVICES(list);
  g_message_event = permanent_event("applet msg");
  g_launchable_event = permanent_event("launchable");
  g_resolution_event = permanent_event("res change");
  kevent_signal(g_launchable_event);
  /* what a console sends right after launch. newer SDKs wait for ChangeIntoForeground before they create the
     display layer (tomodachi life stays black without it) */
  push_message(APPLET_MESSAGE_FOCUS_STATE_CHANGED);
  push_message(APPLET_MESSAGE_CHANGE_INTO_FOREGROUND);
  push_message(APPLET_MESSAGE_OPERATION_MODE_CHANGED);
  push_message(APPLET_MESSAGE_PERFORMANCE_MODE_CHANGED);
}
