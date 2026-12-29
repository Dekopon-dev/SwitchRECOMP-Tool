/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* command ids of the services the runtime answers, one enum per interface. the names are the ones on the
   switchbrew wiki, atmosphere's interface definitions and swipc. "CmdN" is a command those lists have no
   name for */
#ifndef SWR_IPC_CMDS_H
#define SWR_IPC_CMDS_H

/* GetEventNNN, IgnoredNNN and GetZeroNNN have no public name. those are ours, after what the runtime does with them */

/* nn::sm::detail::IUserInterface */
enum {
  IUserInterface_RegisterClient = 0,
  IUserInterface_GetServiceHandle = 1,
  IUserInterface_RegisterService = 2,
  IUserInterface_UnregisterService = 3,
  IUserInterface_DetachClient = 4,
};

/* nn::am::service::IStorageAccessor */
enum {
  IStorageAccessor_GetSize = 0,
  IStorageAccessor_Write = 10,
  IStorageAccessor_Read = 11,
};

/* nn::am::service::IStorage */
enum {
  am_IStorage_Open = 0,
  am_IStorage_OpenTransferStorage = 1,
};

/* nn::am::service::ICommonStateGetter */
enum {
  ICommonStateGetter_GetEventHandle = 0,
  ICommonStateGetter_ReceiveMessage = 1,
  ICommonStateGetter_GetOperationMode = 5,
  ICommonStateGetter_GetPerformanceMode = 6,
  ICommonStateGetter_GetBootMode = 8,
  ICommonStateGetter_GetCurrentFocusState = 9,
  ICommonStateGetter_RequestToAcquireSleepLock = 10,
  ICommonStateGetter_ReleaseSleepLock = 11,
  ICommonStateGetter_ReleaseSleepLockTransiently = 12,
  ICommonStateGetter_GetAcquiredSleepLockEvent = 13,
  ICommonStateGetter_IsVrModeEnabled = 50,
  ICommonStateGetter_SetVrModeEnabled = 51,
  ICommonStateGetter_SetLcdBacklightOffEnabled = 52,
  ICommonStateGetter_BeginVrModeEx = 53,
  ICommonStateGetter_EndVrModeEx = 54,
  ICommonStateGetter_IsInControllerFirmwareUpdateSection = 55,
  ICommonStateGetter_SetVrPositionForDebug = 59,
  ICommonStateGetter_GetDefaultDisplayResolution = 60,
  ICommonStateGetter_GetDefaultDisplayResolutionChangeEvent = 61,
  ICommonStateGetter_GetHdcpAuthenticationState = 62,
  ICommonStateGetter_GetHdcpAuthenticationStateChangeEvent = 63,
  ICommonStateGetter_SetCpuBoostMode = 66,
  ICommonStateGetter_CancelCpuBoostMode = 67,
  ICommonStateGetter_GetBuiltInDisplayType = 68,
  ICommonStateGetter_SetHandlingHomeButtonShortPressedEnabled = 100,
  ICommonStateGetter_GetSettingsPlatformRegion = 300,
  ICommonStateGetter_ActivateMigrationService = 400,
  ICommonStateGetter_DeactivateMigrationService = 401,
  ICommonStateGetter_GetEvent403 = 403,
  ICommonStateGetter_SetRequestExitToLibraryAppletAtExecuteNextProgramEnabled = 900,
};

/* nn::am::service::ISelfController */
enum {
  ISelfController_Exit = 0,
  ISelfController_GetLibraryAppletLaunchableEvent = 9,
  ISelfController_CreateManagedDisplayLayer = 40,
  ISelfController_IsSystemBufferSharingEnabled = 41,
  ISelfController_CreateManagedDisplaySeparableLayer = 44,
  ISelfController_SetIdleTimeDetectionExtension = 62,
  ISelfController_GetIdleTimeDetectionExtension = 63,
  ISelfController_IsAutoSleepDisabled = 69,
  ISelfController_GetAccumulatedSuspendedTickValue = 90,
  ISelfController_GetAccumulatedSuspendedTickChangedEvent = 91,
  ISelfController_SetAlbumImageTakenNotificationEnabled = 100,
  ISelfController_SetApplicationAlbumUserData = 110,
  ISelfController_SaveCurrentScreenshot = 120,
};

/* nn::am::service::IWindowController */
enum {
  IWindowController_GetAppletResourceUserId = 1,
  IWindowController_AcquireForegroundRights = 10,
  IWindowController_ReleaseForegroundRights = 11,
  IWindowController_RejectToChangeIntoBackground = 12,
};

/* nn::am::service::IApplicationFunctions */
enum {
  IApplicationFunctions_PopLaunchParameter = 1,
  IApplicationFunctions_CreateApplicationAndPushAndRequestToStart = 10,
  IApplicationFunctions_EnsureSaveData = 20,
  IApplicationFunctions_GetDesiredLanguage = 21,
  IApplicationFunctions_SetTerminateResult = 22,
  IApplicationFunctions_GetDisplayVersion = 23,
  IApplicationFunctions_ExtendSaveData = 25,
  IApplicationFunctions_GetSaveDataSize = 26,
  IApplicationFunctions_CreateCacheStorage = 27,
  IApplicationFunctions_GetSaveDataSizeMax = 28,
  IApplicationFunctions_BeginBlockingHomeButton = 32,
  IApplicationFunctions_EndBlockingHomeButton = 33,
  IApplicationFunctions_SelectApplicationLicense = 34,
  IApplicationFunctions_GetDeviceSaveDataSizeMax = 35,
  IApplicationFunctions_GetLimitedApplicationLicense = 36,
  IApplicationFunctions_GetLimitedApplicationLicenseUpgradableEvent = 37,
  IApplicationFunctions_NotifyRunning = 40,
  IApplicationFunctions_GetPseudoDeviceId = 50,
  IApplicationFunctions_SetMediaPlaybackStateForApplication = 60,
  IApplicationFunctions_Ignored61 = 61,
  IApplicationFunctions_InitializeGamePlayRecording = 66,
  IApplicationFunctions_SetGamePlayRecordingState = 67,
  IApplicationFunctions_RequestFlushGamePlayingMovieForDebug = 68,
  IApplicationFunctions_EnableApplicationCrashReport = 90,
  IApplicationFunctions_InitializeApplicationCopyrightFrameBuffer = 100,
  IApplicationFunctions_SetApplicationCopyrightImage = 101,
  IApplicationFunctions_QueryApplicationPlayStatistics = 110,
  IApplicationFunctions_ExecuteProgram = 120,
  IApplicationFunctions_EnableApplicationAllThreadDumpOnCrash = 124,
  IApplicationFunctions_GetGpuErrorDetectedSystemEvent = 130,
  IApplicationFunctions_GetFriendInvitationStorageChannelEvent = 140,
  IApplicationFunctions_TryPopFromFriendInvitationStorageChannel = 141,
  IApplicationFunctions_GetNotificationStorageChannelEvent = 150,
  IApplicationFunctions_TryPopFromNotificationStorageChannel = 151,
  IApplicationFunctions_GetHealthWarningDisappearedSystemEvent = 160,
  IApplicationFunctions_SetHdcpAuthenticationActivated = 170,
  IApplicationFunctions_GetEvent210 = 210,
};

/* nn::am::service::ILibraryAppletAccessor */
enum {
  ILibraryAppletAccessor_GetAppletStateChangedEvent = 0,
  ILibraryAppletAccessor_IsCompleted = 1,
  ILibraryAppletAccessor_Start = 10,
  ILibraryAppletAccessor_RequestExit = 20,
  ILibraryAppletAccessor_Terminate = 25,
  ILibraryAppletAccessor_GetResult = 30,
  ILibraryAppletAccessor_SetOutOfFocusApplicationSuspendingEnabled = 50,
  ILibraryAppletAccessor_PresetLibraryAppletGpuTimeSliceZero = 60,
  ILibraryAppletAccessor_PushInData = 100,
  ILibraryAppletAccessor_PopOutData = 101,
  ILibraryAppletAccessor_PushInteractiveInData = 103,
  ILibraryAppletAccessor_PopInteractiveOutData = 104,
  ILibraryAppletAccessor_GetPopOutDataEvent = 105,
  ILibraryAppletAccessor_GetPopInteractiveOutDataEvent = 106,
  ILibraryAppletAccessor_GetLibraryAppletInfo = 120,
  ILibraryAppletAccessor_RequestForAppletToGetForeground = 150,
  ILibraryAppletAccessor_GetIndirectLayerConsumerHandle = 160,
};

/* nn::am::service::ILibraryAppletCreator */
enum {
  ILibraryAppletCreator_CreateLibraryApplet = 0,
  ILibraryAppletCreator_CreateLibraryAppletEx = 3,
  ILibraryAppletCreator_CreateStorage = 10,
  ILibraryAppletCreator_CreateTransferMemoryStorage = 11,
};

/* nn::am::service::IAudioController */
enum {
  IAudioController_GetMainAppletExpectedMasterVolume = 1,
  IAudioController_GetLibraryAppletExpectedMasterVolume = 2,
};

/* nn::am::service::IApplicationProxy */
enum {
  IApplicationProxy_GetCommonStateGetter = 0,
  IApplicationProxy_GetSelfController = 1,
  IApplicationProxy_GetWindowController = 2,
  IApplicationProxy_GetAudioController = 3,
  IApplicationProxy_GetDisplayController = 4,
  IApplicationProxy_GetProcessWindingController = 10,
  IApplicationProxy_GetLibraryAppletCreator = 11,
  IApplicationProxy_GetApplicationFunctions = 20,
  IApplicationProxy_GetDebugFunctions = 1000,
};

/* nn::am::service::IApplicationProxyService */
enum {
  IApplicationProxyService_OpenApplicationProxy = 0,
};

/* nn::settings::ISettingsServer */
enum {
  ISettingsServer_GetLanguageCode = 0,
  ISettingsServer_GetAvailableLanguageCodes = 1,
  ISettingsServer_MakeLanguageCode = 2,
  ISettingsServer_GetAvailableLanguageCodeCount = 3,
  ISettingsServer_GetRegionCode = 4,
  ISettingsServer_GetAvailableLanguageCodes2 = 5,
  ISettingsServer_GetAvailableLanguageCodeCount2 = 6,
  ISettingsServer_GetKeyCodeMap = 7,
  ISettingsServer_GetQuestFlag = 8,
  ISettingsServer_GetKeyCodeMap2 = 9,
  ISettingsServer_GetDeviceNickName = 11,
};

/* nn::settings::ISystemSettingsServer */
enum {
  ISystemSettingsServer_GetFirmwareVersion = 3,
  ISystemSettingsServer_GetFirmwareVersion2 = 4,
  ISystemSettingsServer_GetColorSetId = 23,
  ISystemSettingsServer_GetSettingsItemValueSize = 37,
  ISystemSettingsServer_GetSettingsItemValue = 38,
  ISystemSettingsServer_GetDebugModeFlag = 62,
  ISystemSettingsServer_GetMiiAuthorId = 90,
  ISystemSettingsServer_SetShutdownRtcValue = 91,
};

/* nn::timesrv::detail::service::ISystemClock */
enum {
  ISystemClock_GetCurrentTime = 0,
  ISystemClock_SetCurrentTime = 1,
  ISystemClock_GetSystemClockContext = 2,
  ISystemClock_SetSystemClockContext = 3,
  ISystemClock_GetOperationEventReadableHandle = 4,
};

/* nn::timesrv::detail::service::ISteadyClock */
enum {
  ISteadyClock_GetCurrentTimePoint = 0,
  ISteadyClock_GetTestOffset = 2,
  ISteadyClock_SetTestOffset = 3,
  ISteadyClock_GetRtcValue = 100,
  ISteadyClock_GetInternalOffset = 200,
  ISteadyClock_GetZero300 = 300,
};

/* nn::timesrv::detail::service::ITimeZoneService */
enum {
  ITimeZoneService_GetDeviceLocationName = 0,
  ITimeZoneService_SetDeviceLocationName = 1,
  ITimeZoneService_GetTotalLocationNameCount = 2,
  ITimeZoneService_LoadLocationNameList = 3,
  ITimeZoneService_LoadTimeZoneRule = 4,
  ITimeZoneService_GetTimeZoneRuleVersion = 5,
  ITimeZoneService_ToCalendarTime = 100,
  ITimeZoneService_ToCalendarTimeWithMyRule = 101,
  ITimeZoneService_ToPosixTime = 201,
  ITimeZoneService_ToPosixTimeWithMyRule = 202,
};

/* nn::timesrv::detail::service::IStaticService */
enum {
  timesrv_IStaticService_GetStandardUserSystemClock = 0,
  timesrv_IStaticService_GetStandardNetworkSystemClock = 1,
  timesrv_IStaticService_GetStandardSteadyClock = 2,
  timesrv_IStaticService_GetTimeZoneService = 3,
  timesrv_IStaticService_GetStandardLocalSystemClock = 4,
  timesrv_IStaticService_GetEphemeralNetworkSystemClock = 5,
  timesrv_IStaticService_GetSharedMemoryNativeHandle = 20,
  timesrv_IStaticService_IsStandardUserSystemClockAutomaticCorrectionEnabled = 100,
  timesrv_IStaticService_SetStandardUserSystemClockAutomaticCorrectionEnabled = 101,
  timesrv_IStaticService_IsStandardNetworkSystemClockAccuracySufficient = 200,
  timesrv_IStaticService_CalculateMonotonicSystemClockBaseTimePoint = 300,
  timesrv_IStaticService_GetClockSnapshot = 400,
  timesrv_IStaticService_GetClockSnapshotFromSystemClockContext = 401,
  timesrv_IStaticService_CalculateStandardUserSystemClockDifferenceByUser = 500,
  timesrv_IStaticService_CalculateSpanBetween = 501,
};

/* nn::account::profile::IProfile */
enum {
  IProfile_Get = 0,
  IProfile_GetBase = 1,
  IProfile_GetImageSize = 10,
  IProfile_LoadImage = 11,
};

/* nn::account::baas::IManagerForApplication */
enum {
  IManagerForApplication_CheckAvailability = 0,
  IManagerForApplication_GetAccountId = 1,
};

/* nn::account::IAccountServiceForApplication */
enum {
  IAccountServiceForApplication_GetUserCount = 0,
  IAccountServiceForApplication_GetUserExistence = 1,
  IAccountServiceForApplication_ListAllUsers = 2,
  IAccountServiceForApplication_ListOpenUsers = 3,
  IAccountServiceForApplication_GetLastOpenedUser = 4,
  IAccountServiceForApplication_GetProfile = 5,
  IAccountServiceForApplication_IsUserRegistrationRequestPermitted = 50,
  IAccountServiceForApplication_TrySelectUserWithoutInteraction = 51,
  IAccountServiceForApplication_ListOpenContextStoredUsers_5_0_0 = 60,
  IAccountServiceForApplication_InitializeApplicationInfoV0 = 100,
  IAccountServiceForApplication_GetBaasAccountManagerForApplication = 101,
  IAccountServiceForApplication_StoreSaveDataThumbnail = 110,
  IAccountServiceForApplication_ClearSaveDataThumbnail = 111,
  IAccountServiceForApplication_LoadOpenContext = 130,
  IAccountServiceForApplication_ListOpenContextStoredUsers = 131,
  IAccountServiceForApplication_InitializeApplicationInfo = 140,
  IAccountServiceForApplication_IsUserAccountSwitchLocked = 150,
};

/* nn::ro::detail::IRoInterface */
enum {
  IRoInterface_MapManualLoadModuleMemory = 0,
  IRoInterface_UnmapManualLoadModuleMemory = 1,
  IRoInterface_RegisterModuleInfo = 2,
  IRoInterface_UnregisterModuleInfo = 3,
  IRoInterface_RegisterProcessHandle = 4,
  IRoInterface_RegisterModuleInfoWithUserProcessHandle = 10,
};

/* nn::apm::ISession */
enum {
  ISession_GetPerformanceConfiguration = 1,
};

/* nn::apm::IManager */
enum {
  IManager_OpenSession = 0,
  IManager_GetPerformanceMode = 1,
  IManager_IsCpuOverclockEnabled = 6,
};

/* nn::lm::ILogger */
enum {
  ILogger_Log = 0,
};

/* nn::lm::ILogService */
enum {
  ILogService_OpenLogger = 0,
};

/* nn::pctl::detail::ipc::IParentalControlService */
enum {
  IParentalControlService_CheckFreeCommunicationPermission = 1001,
  IParentalControlService_ConfirmLaunchApplicationPermission = 1002,
  IParentalControlService_ConfirmSnsPostPermission = 1004,
  IParentalControlService_IsFreeCommunicationAvailable = 1018,
  IParentalControlService_IsRestrictionEnabled = 1031,
  IParentalControlService_GetSafetyLevel = 1032,
  IParentalControlService_GetFreeCommunicationApplicationListCount = 1039,
  IParentalControlService_IsStereoVisionPermitted = 1065,
  IParentalControlService_IsPairingActive = 1403,
  IParentalControlService_GetSynchronizationEvent = 1432,
  IParentalControlService_GetEvent1433 = 1433,
  IParentalControlService_GetEvent1434 = 1434,
  IParentalControlService_IsPlayTimerEnabled = 1453,
  IParentalControlService_GetPlayTimerEventToRequestSuspension = 1457,
  IParentalControlService_GetUnlinkedEvent = 1473,
};

/* nn::pctl::detail::ipc::IParentalControlServiceFactory */
enum {
  IParentalControlServiceFactory_CreateService = 0,
  IParentalControlServiceFactory_CreateServiceWithoutInitialize = 1,
};

/* nn::nifm::detail::IRequest */
enum {
  nifm_IRequest_GetRequestState = 0,
  nifm_IRequest_GetResult = 1,
  nifm_IRequest_GetSystemEventReadableHandles = 2,
  nifm_IRequest_Cancel = 3,
  nifm_IRequest_Submit = 4,
  nifm_IRequest_SetRequirement = 5,
  nifm_IRequest_SetRequirementPreset = 6,
  nifm_IRequest_SetConnectionConfirmationOption = 11,
  nifm_IRequest_GetAppletInfo = 21,
};

/* nn::nifm::detail::IGeneralService */
enum {
  IGeneralService_GetClientId = 1,
  IGeneralService_CreateScanRequest = 2,
  IGeneralService_CreateRequest = 4,
  IGeneralService_GetCurrentNetworkProfile = 5,
  IGeneralService_GetCurrentIpAddress = 12,
  IGeneralService_GetInternetConnectionStatus = 18,
  IGeneralService_IsAnyInternetRequestAccepted = 21,
  IGeneralService_IsAnyForegroundRequestAccepted = 22,
};

/* nn::nifm::detail::IStaticService */
enum {
  nifm_IStaticService_CreateGeneralServiceOld = 4,
  nifm_IStaticService_CreateGeneralService = 5,
};

/* nn::friends::detail::ipc::IFriendService */
enum {
  IFriendService_GetCompletionEvent = 0,
  IFriendService_GetFriendListIds = 10100,
  IFriendService_UpdateFriendInfo = 10102,
};

/* nn::friends::detail::ipc::INotificationService */
enum {
  INotificationService_GetEvent = 0,
  INotificationService_Pop = 2,
};

/* nn::friends::detail::ipc::IServiceCreator */
enum {
  friends_IServiceCreator_CreateFriendService = 0,
  friends_IServiceCreator_CreateNotificationService = 1,
  friends_IServiceCreator_CreateDaemonSuspendSessionService = 2,
};

/* nn::ns::detail::IServiceGetterInterface */
enum {
  IServiceGetterInterface_GetDynamicRightsInterface = 7988,
  IServiceGetterInterface_GetReadOnlyApplicationControlDataInterface = 7989,
  IServiceGetterInterface_GetReadOnlyApplicationRecordInterface = 7991,
  IServiceGetterInterface_GetFactoryResetInterface = 7994,
  IServiceGetterInterface_GetAccountProxyInterface = 7995,
  IServiceGetterInterface_GetApplicationManagerInterface = 7996,
  IServiceGetterInterface_GetDownloadTaskInterface = 7997,
  IServiceGetterInterface_GetContentManagementInterface = 7998,
  IServiceGetterInterface_GetDocumentInterface = 7999,
};

/* nn::audio::detail::IAudioRenderer */
enum {
  IAudioRenderer_GetSampleRate = 0,
  IAudioRenderer_GetSampleCount = 1,
  IAudioRenderer_GetMixBufferCount = 2,
  IAudioRenderer_GetState = 3,
  IAudioRenderer_RequestUpdate = 4,
  IAudioRenderer_Start = 5,
  IAudioRenderer_Stop = 6,
  IAudioRenderer_QuerySystemEvent = 7,
  IAudioRenderer_SetRenderingTimeLimit = 8,
  IAudioRenderer_GetRenderingTimeLimit = 9,
  IAudioRenderer_RequestUpdateAuto = 10,
  IAudioRenderer_ExecuteAudioRendererRendering = 11,
};

/* nn::audio::detail::IAudioDevice */
enum {
  IAudioDevice_ListAudioDeviceName = 0,
  IAudioDevice_GetAudioDeviceOutputVolume = 2,
  IAudioDevice_GetActiveAudioDeviceName = 3,
  IAudioDevice_QueryAudioDeviceSystemEvent = 4,
  IAudioDevice_GetActiveChannelCount = 5,
  IAudioDevice_ListAudioDeviceNameAuto = 6,
  IAudioDevice_GetAudioDeviceOutputVolumeAuto = 8,
  IAudioDevice_GetActiveAudioDeviceNameAuto = 10,
  IAudioDevice_QueryAudioDeviceInputEvent = 11,
  IAudioDevice_QueryAudioDeviceOutputEvent = 12,
  IAudioDevice_GetActiveAudioOutputDeviceName = 13,
};

/* nn::audio::detail::IAudioRendererManager */
enum {
  IAudioRendererManager_OpenAudioRenderer = 0,
  IAudioRendererManager_GetWorkBufferSize = 1,
  IAudioRendererManager_GetAudioDeviceService = 2,
  IAudioRendererManager_GetAudioDeviceServiceWithRevisionInfo = 4,
};

/* nn::audio::detail::IAudioOut */
enum {
  IAudioOut_GetAudioOutState = 0,
  IAudioOut_Start = 1,
  IAudioOut_Stop = 2,
  IAudioOut_AppendAudioOutBuffer = 3,
  IAudioOut_RegisterBufferEvent = 4,
  IAudioOut_GetReleasedAudioOutBuffers = 5,
  IAudioOut_ContainsAudioOutBuffer = 6,
  IAudioOut_AppendAudioOutBufferAuto = 7,
  IAudioOut_GetReleasedAudioOutBuffersAuto = 8,
  IAudioOut_GetAudioOutBufferCount = 9,
  IAudioOut_GetAudioOutPlayedSampleCount = 10,
  IAudioOut_FlushAudioOutBuffers = 11,
  IAudioOut_SetAudioOutVolume = 12,
  IAudioOut_GetAudioOutVolume = 13,
};

/* nn::audio::detail::IAudioOutManager */
enum {
  IAudioOutManager_ListAudioOuts = 0,
  IAudioOutManager_OpenAudioOut = 1,
  IAudioOutManager_ListAudioOutsAuto = 2,
  IAudioOutManager_OpenAudioOutAuto = 3,
};

/* nn::codec::detail::IHardwareOpusDecoder */
enum {
  IHardwareOpusDecoder_DecodeInterleavedOld = 0,
  IHardwareOpusDecoder_DecodeInterleavedForMultiStreamOld = 2,
  IHardwareOpusDecoder_DecodeInterleavedWithPerfOld = 4,
  IHardwareOpusDecoder_DecodeInterleavedForMultiStreamWithPerfOld = 5,
  IHardwareOpusDecoder_DecodeInterleavedWithPerfAndResetOld = 6,
  IHardwareOpusDecoder_DecodeInterleavedForMultiStreamWithPerfAndResetOld = 7,
  IHardwareOpusDecoder_DecodeInterleaved = 8,
  IHardwareOpusDecoder_DecodeInterleavedForMultiStream = 9,
};

/* nn::codec::detail::IHardwareOpusDecoderManager */
enum {
  IHardwareOpusDecoderManager_OpenHardwareOpusDecoder = 0,
  IHardwareOpusDecoderManager_GetWorkBufferSize = 1,
  IHardwareOpusDecoderManager_OpenHardwareOpusDecoderForMultiStream = 2,
  IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStream = 3,
  IHardwareOpusDecoderManager_OpenHardwareOpusDecoderEx = 4,
  IHardwareOpusDecoderManager_GetWorkBufferSizeEx = 5,
  IHardwareOpusDecoderManager_OpenHardwareOpusDecoderForMultiStreamEx = 6,
  IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStreamEx = 7,
  IHardwareOpusDecoderManager_GetWorkBufferSizeExEx = 8,
  IHardwareOpusDecoderManager_GetWorkBufferSizeForMultiStreamExEx = 9,
};

/* nn::socket::sf::IClient */
enum {
  IClient_RegisterClient = 0,
  IClient_StartMonitoring = 1,
  IClient_Socket = 2,
};

/* nn::ssl::sf::ISslService */
enum {
  ISslService_CreateContext = 0,
};

/* nn::psm::IPsmSession */
enum {
  IPsmSession_BindStateChangeEvent = 0,
};

/* nn::psm::IPsmServer */
enum {
  IPsmServer_GetBatteryChargePercentage = 0,
  IPsmServer_GetChargerType = 1,
  IPsmServer_IsBatteryChargingEnabled = 4,
  IPsmServer_AcquireControllerPowerSupply = 5,
  IPsmServer_OpenSession = 7,
};

/* nn::spl::detail::IRandomInterface */
enum {
  IRandomInterface_GetRandomBytes = 0,
};

/* nn::mmnv::IRequest */
enum {
  mmnv_IRequest_Initialize = 4,
  mmnv_IRequest_SetAndWait = 6,
};

/* nn::nfp::detail::IUser */
enum {
  IUser_Initialize = 0,
  IUser_Finalize = 1,
  IUser_ListDevices = 2,
  IUser_StartDetection = 3,
  IUser_StopDetection = 4,
  IUser_Mount = 5,
  IUser_GetModelInfo = 16,
  IUser_AttachActivateEvent = 17,
  IUser_AttachDeactivateEvent = 18,
  IUser_GetState = 19,
  IUser_GetDeviceState = 20,
  IUser_GetNpadId = 21,
  IUser_GetApplicationArea2 = 22,
  IUser_AttachAvailabilityChangeEvent = 23,
  IUser_RecreateApplicationArea = 24,
};

/* nn::nfp::detail::IUserManager */
enum {
  IUserManager_CreateUserInterface = 0,
};

/* nn::bcat::detail::ipc::IDeliveryCacheProgressService */
enum {
  IDeliveryCacheProgressService_GetEvent = 0,
  IDeliveryCacheProgressService_GetImpl = 1,
};

/* nn::bcat::detail::ipc::IDeliveryCacheDirectoryService */
enum {
  IDeliveryCacheDirectoryService_Open = 0,
  IDeliveryCacheDirectoryService_Read = 1,
  IDeliveryCacheDirectoryService_GetCount = 2,
};

/* nn::bcat::detail::ipc::IDeliveryCacheFileService */
enum {
  IDeliveryCacheFileService_Open = 0,
  IDeliveryCacheFileService_Read = 1,
  IDeliveryCacheFileService_GetSize = 2,
  IDeliveryCacheFileService_GetDigest = 3,
};

/* nn::bcat::detail::ipc::IDeliveryCacheStorageService */
enum {
  IDeliveryCacheStorageService_CreateFileService = 0,
  IDeliveryCacheStorageService_CreateDirectoryService = 1,
  IDeliveryCacheStorageService_EnumerateDeliveryCacheDirectory = 10,
};

/* nn::bcat::detail::ipc::IBcatService */
enum {
  IBcatService_RequestSyncDeliveryCache = 10100,
  IBcatService_RequestSyncDeliveryCacheWithDirectoryName = 10101,
  IBcatService_RequestSyncDeliveryCacheWithApplicationId = 20100,
  IBcatService_RequestSyncDeliveryCacheWithApplicationIdAndDirectoryName = 20101,
  IBcatService_GetDeliveryCacheStorageUpdateNotifier = 20300,
  IBcatService_RequestSuspendDeliveryTask = 20301,
};

/* nn::bcat::detail::ipc::IServiceCreator */
enum {
  bcat_IServiceCreator_CreateBcatService = 0,
  bcat_IServiceCreator_CreateDeliveryCacheStorageService = 1,
  bcat_IServiceCreator_CreateDeliveryCacheStorageServiceWithApplicationId = 2,
};

/* nn::ec::IPurchaseEventManager */
enum {
  IPurchaseEventManager_GetPurchasedEventReadableHandle = 2,
  IPurchaseEventManager_PopPurchasedProductInfo = 3,
  IPurchaseEventManager_PopPurchasedProductInfoWithUid = 4,
};

/* nn::aocsrv::detail::IAddOnContentManager */
enum {
  IAddOnContentManager_CountAddOnContentByApplicationId = 0,
  IAddOnContentManager_ListAddOnContentByApplicationId = 1,
  IAddOnContentManager_CountAddOnContent = 2,
  IAddOnContentManager_ListAddOnContent = 3,
  IAddOnContentManager_GetAddOnContentBaseId = 5,
  IAddOnContentManager_PrepareAddOnContentByApplicationId = 6,
  IAddOnContentManager_PrepareAddOnContent = 7,
  IAddOnContentManager_GetAddOnContentListChangedEvent = 8,
  IAddOnContentManager_GetAddOnContentLostErrorCode = 9,
  IAddOnContentManager_GetAddOnContentListChangedEventWithProcessId = 10,
  IAddOnContentManager_NotifyMountAddOnContent = 11,
  IAddOnContentManager_NotifyUnmountAddOnContent = 12,
  IAddOnContentManager_IsAddOnContentMountedForDebug = 13,
  IAddOnContentManager_CheckAddOnContentMountStatus = 50,
  IAddOnContentManager_CreateEcPurchasedEventManager = 100,
  IAddOnContentManager_CreatePermanentEcPurchasedEventManager = 101,
};

/* nn::irsensor::IIrSensorServer */
enum {
  IIrSensorServer_DeactivateIrsensor = 303,
  IIrSensorServer_GetIrsensorSharedMemoryHandle = 304,
  IIrSensorServer_GetNpadIrCameraHandle = 311,
};

/* nn::mii::detail::IDatabaseService */
enum {
  IDatabaseService_IsUpdated = 0,
  IDatabaseService_IsFullDatabase = 1,
  IDatabaseService_GetCount = 2,
  IDatabaseService_Get = 3,
  IDatabaseService_BuildRandom = 6,
  IDatabaseService_BuildDefault = 7,
};

/* nn::mii::detail::IStaticService */
enum {
  mii_IStaticService_GetDatabaseService = 0,
};

/* nn::ldn::detail::IUserServiceCreator */
enum {
  IUserServiceCreator_CreateUserLocalCommunicationService = 0,
};

/* nn::spl::detail::IGeneralInterface */
enum {
  IGeneralInterface_GetConfig = 0,
  IGeneralInterface_GetRandomBytes = 7,
};

/* nn::ngc::detail::IService */
enum {
  IService_GetContentVersion = 0,
  IService_Check = 1,
  IService_Mask = 2,
  IService_Reload = 3,
};

/* nn::fssrv::sf::IStorage */
enum {
  fssrv_IStorage_Read = 0,
  fssrv_IStorage_Write = 1,
  fssrv_IStorage_Flush = 2,
  fssrv_IStorage_SetSize = 3,
  fssrv_IStorage_GetSize = 4,
  fssrv_IStorage_OperateRange = 5,
};

/* nn::fssrv::sf::IFile */
enum {
  IFile_Read = 0,
  IFile_Write = 1,
  IFile_Flush = 2,
  IFile_SetSize = 3,
  IFile_GetSize = 4,
  IFile_OperateRange = 5,
};

/* nn::fssrv::sf::IDirectory */
enum {
  IDirectory_Read = 0,
  IDirectory_GetEntryCount = 1,
};

/* nn::fssrv::sf::IFileSystem */
enum {
  IFileSystem_CreateFile = 0,
  IFileSystem_DeleteFile = 1,
  IFileSystem_CreateDirectory = 2,
  IFileSystem_DeleteDirectory = 3,
  IFileSystem_DeleteDirectoryRecursively = 4,
  IFileSystem_RenameFile = 5,
  IFileSystem_RenameDirectory = 6,
  IFileSystem_GetEntryType = 7,
  IFileSystem_OpenFile = 8,
  IFileSystem_OpenDirectory = 9,
  IFileSystem_Commit = 10,
  IFileSystem_GetFreeSpaceSize = 11,
  IFileSystem_GetTotalSpaceSize = 12,
  IFileSystem_CleanDirectoryRecursively = 13,
  IFileSystem_GetFileTimeStampRaw = 14,
  IFileSystem_QueryEntry = 15,
  IFileSystem_GetFileSystemAttribute = 16,
};

/* nn::fssrv::sf::ISaveDataInfoReader */
enum {
  ISaveDataInfoReader_ReadSaveDataInfo = 0,
};

/* nn::fssrv::sf::IFileSystemProxy */
enum {
  IFileSystemProxy_SetCurrentProcess = 1,
  IFileSystemProxy_OpenDataFileSystemByCurrentProcess = 2,
  IFileSystemProxy_OpenFileSystemWithPatch = 7,
  IFileSystemProxy_OpenFileSystemWithIdObsolete = 8,
  IFileSystemProxy_OpenBisFileSystem = 11,
  IFileSystemProxy_OpenHostFileSystem = 17,
  IFileSystemProxy_OpenSdCardFileSystem = 18,
  IFileSystemProxy_FormatSdCardFileSystem = 19,
  IFileSystemProxy_CreateSaveDataFileSystem = 22,
  IFileSystemProxy_CreateSaveDataFileSystemBySystemSaveDataId = 23,
  IFileSystemProxy_DeleteSaveDataFileSystemBySaveDataSpaceId = 25,
  IFileSystemProxy_FormatSdCardDryRun = 26,
  IFileSystemProxy_IsExFatSupported = 27,
  IFileSystemProxy_DeleteSaveDataFileSystemBySaveDataAttribute = 28,
  IFileSystemProxy_OpenGameCardFileSystem = 31,
  IFileSystemProxy_ExtendSaveDataFileSystem = 32,
  IFileSystemProxy_DeleteCacheStorage = 33,
  IFileSystemProxy_GetCacheStorageSize = 34,
  IFileSystemProxy_CreateSaveDataFileSystemWithHashSalt = 35,
  IFileSystemProxy_OpenHostFileSystemWithOption = 36,
  IFileSystemProxy_CreateSaveDataFileSystemWithCreationInfo2 = 37,
  IFileSystemProxy_OpenSaveDataFileSystem = 51,
  IFileSystemProxy_OpenSaveDataFileSystemBySystemSaveDataId = 52,
  IFileSystemProxy_OpenReadOnlySaveDataFileSystem = 53,
  IFileSystemProxy_OpenSaveDataInfoReader = 60,
  IFileSystemProxy_OpenSaveDataInfoReaderBySaveDataSpaceId = 61,
  IFileSystemProxy_OpenSaveDataInfoReaderOnlyCacheStorage = 62,
  IFileSystemProxy_OpenDataStorageByCurrentProcess = 200,
  IFileSystemProxy_OpenDataStorageByDataId = 202,
  IFileSystemProxy_OpenPatchDataStorageByCurrentProcess = 203,
  IFileSystemProxy_OpenDeviceOperator = 400,
  IFileSystemProxy_OpenSdCardDetectionEventNotifier = 500,
  IFileSystemProxy_SetSdCardEncryptionSeed = 620,
  IFileSystemProxy_SetSdCardAccessibility = 630,
  IFileSystemProxy_IsSdCardAccessible = 631,
  IFileSystemProxy_TestExternalKey = 632,
  IFileSystemProxy_GetAndClearErrorInfo = 800,
  IFileSystemProxy_DisableAutoSaveDataCreation = 1003,
  IFileSystemProxy_SetGlobalAccessLogMode = 1004,
  IFileSystemProxy_GetGlobalAccessLogMode = 1005,
  IFileSystemProxy_OutputAccessLogToSdCard = 1006,
  IFileSystemProxy_RegisterUpdatePartition = 1007,
  IFileSystemProxy_OpenRegisteredUpdatePartition = 1008,
  IFileSystemProxy_GetAndClearMemoryReportInfo = 1009,
  IFileSystemProxy_GetProgramIndexForAccessLog = 1011,
  IFileSystemProxy_GetFsStackUsage = 1012,
  IFileSystemProxy_UnsetSaveDataRootPath = 1013,
};

/* nn::hid::IAppletResource */
enum {
  IAppletResource_GetSharedMemoryHandle = 0,
};

/* nn::hid::IHidServer */
enum {
  IHidServer_CreateAppletResource = 0,
  IHidServer_ActivateDebugPad = 1,
  IHidServer_ActivateTouchScreen = 11,
  IHidServer_ActivateMouse = 21,
  IHidServer_ActivateKeyboard = 31,
  IHidServer_SendKeyboardLockKeyEvent = 32,
  IHidServer_AcquireXpadIdEventHandle = 40,
  IHidServer_ActivateXpad = 51,
  IHidServer_GetXpadIds = 55,
  IHidServer_ActivateJoyXpad = 56,
  IHidServer_GetJoyXpadLifoHandle = 58,
  IHidServer_GetJoyXpadIds = 59,
  IHidServer_ActivateSixAxisSensor = 60,
  IHidServer_DeactivateSixAxisSensor = 61,
  IHidServer_GetSixAxisSensorLifoHandle = 62,
  IHidServer_ActivateJoySixAxisSensor = 63,
  IHidServer_DeactivateJoySixAxisSensor = 64,
  IHidServer_GetJoySixAxisSensorLifoHandle = 65,
  IHidServer_StartSixAxisSensor = 66,
  IHidServer_StopSixAxisSensor = 67,
  IHidServer_IsSixAxisSensorFusionEnabled = 68,
  IHidServer_EnableSixAxisSensorFusion = 69,
  IHidServer_SetSixAxisSensorFusionParameters = 70,
  IHidServer_GetSixAxisSensorFusionParameters = 71,
  IHidServer_ResetSixAxisSensorFusionParameters = 72,
  IHidServer_SetAccelerometerParameters = 73,
  IHidServer_GetAccelerometerParameters = 74,
  IHidServer_ResetAccelerometerParameters = 75,
  IHidServer_SetAccelerometerPlayMode = 76,
  IHidServer_GetAccelerometerPlayMode = 77,
  IHidServer_ResetAccelerometerPlayMode = 78,
  IHidServer_SetGyroscopeZeroDriftMode = 79,
  IHidServer_GetGyroscopeZeroDriftMode = 80,
  IHidServer_ResetGyroscopeZeroDriftMode = 81,
  IHidServer_IsSixAxisSensorAtRest = 82,
  IHidServer_IsFirmwareUpdateAvailableForSixAxisSensor = 83,
  IHidServer_EnableSixAxisSensorUnalteredPassthrough = 84,
  IHidServer_IsSixAxisSensorUnalteredPassthroughEnabled = 85,
  IHidServer_StoreSixAxisSensorCalibrationParameter = 86,
  IHidServer_LoadSixAxisSensorCalibrationParameter = 87,
  IHidServer_GetSixAxisSensorIcInformation = 88,
  IHidServer_ResetIsSixAxisSensorDeviceNewlyAssigned = 89,
  IHidServer_ActivateGesture = 91,
  IHidServer_SetSupportedNpadStyleSet = 100,
  IHidServer_GetSupportedNpadStyleSet = 101,
  IHidServer_SetSupportedNpadIdType = 102,
  IHidServer_ActivateNpad = 103,
  IHidServer_DeactivateNpad = 104,
  IHidServer_AcquireNpadStyleSetUpdateEventHandle = 106,
  IHidServer_DisconnectNpad = 107,
  IHidServer_GetPlayerLedPattern = 108,
  IHidServer_ActivateNpadWithRevision = 109,
  IHidServer_SetNpadJoyHoldType = 120,
  IHidServer_GetNpadJoyHoldType = 121,
  IHidServer_SetNpadJoyAssignmentModeSingleByDefault = 122,
  IHidServer_SetNpadJoyAssignmentModeSingle = 123,
  IHidServer_SetNpadJoyAssignmentModeDual = 124,
  IHidServer_MergeSingleJoyAsDualJoy = 125,
  IHidServer_StartLrAssignmentMode = 126,
  IHidServer_StopLrAssignmentMode = 127,
  IHidServer_SetNpadHandheldActivationMode = 128,
  IHidServer_GetNpadHandheldActivationMode = 129,
  IHidServer_SwapNpadAssignment = 130,
  IHidServer_IsUnintendedHomeButtonInputProtectionEnabled = 131,
  IHidServer_EnableUnintendedHomeButtonInputProtection = 132,
  IHidServer_SetNpadJoyAssignmentModeSingleWithDestination = 133,
  IHidServer_SetNpadAnalogStickUseCenterClamp = 134,
  IHidServer_SetNpadCaptureButtonAssignment = 135,
  IHidServer_ClearNpadCaptureButtonAssignment = 136,
  IHidServer_SetNpadGcAnalogStick8bitRawValue = 137,
  IHidServer_SetSceneIdForPrivateApp = 138,
  IHidServer_GetVibrationDeviceInfo = 200,
  IHidServer_SendVibrationValue = 201,
  IHidServer_GetActualVibrationValue = 202,
  IHidServer_CreateActiveVibrationDeviceList = 203,
  IHidServer_PermitVibration = 204,
  IHidServer_IsVibrationPermitted = 205,
  IHidServer_SendVibrationValues = 206,
  IHidServer_SendVibrationGcErmCommand = 207,
  IHidServer_GetActualVibrationGcErmCommand = 208,
  IHidServer_BeginPermitVibrationSession = 209,
  IHidServer_EndPermitVibrationSession = 210,
  IHidServer_IsVibrationDeviceMounted = 211,
  IHidServer_SendVibrationValueInBool = 212,
  IHidServer_ActivateConsoleSixAxisSensor = 300,
  IHidServer_StartConsoleSixAxisSensor = 301,
  IHidServer_StopConsoleSixAxisSensor = 302,
  IHidServer_ActivateSevenSixAxisSensor = 303,
  IHidServer_StartSevenSixAxisSensor = 304,
  IHidServer_StopSevenSixAxisSensor = 305,
  IHidServer_InitializeSevenSixAxisSensor = 306,
  IHidServer_FinalizeSevenSixAxisSensor = 307,
  IHidServer_SetSevenSixAxisSensorFusionStrength = 308,
  IHidServer_GetSevenSixAxisSensorFusionStrength = 309,
  IHidServer_ResetSevenSixAxisSensorTimestamp = 310,
  IHidServer_ForceActivateConsoleSixAxisSensor = 311,
  IHidServer_ForceDeactivateConsoleSixAxisSensor = 312,
  IHidServer_Ignored313 = 313,
  IHidServer_Ignored314 = 314,
  IHidServer_Ignored315 = 315,
  IHidServer_Ignored316 = 316,
  IHidServer_Ignored317 = 317,
  IHidServer_IsUsbFullKeyControllerEnabled = 400,
  IHidServer_SetNpadCommunicationMode = 1000,
  IHidServer_GetNpadCommunicationMode = 1001,
  IHidServer_SetTouchScreenConfiguration = 1002,
  IHidServer_IsFirmwareUpdateNeededForNotification = 1003,
  IHidServer_SetTouchScreenOutputRanges = 1004,
};

/* nns::hosbinder::IHOSBinderDriver */
enum {
  IHOSBinderDriver_TransactParcel = 0,
  IHOSBinderDriver_AdjustRefcount = 1,
  IHOSBinderDriver_GetNativeHandle = 2,
  IHOSBinderDriver_TransactParcelAuto = 3,
};

/* nn::visrv::sf::ISystemDisplayService */
enum {
  ISystemDisplayService_GetZOrderCountMin = 1200,
  ISystemDisplayService_GetZOrderCountMax = 1202,
  ISystemDisplayService_GetDisplayLogicalResolution = 1203,
  ISystemDisplayService_GetDisplayMode = 3200,
};

/* nn::visrv::sf::IManagerDisplayService */
enum {
  IManagerDisplayService_CreateManagedLayer = 2010,
};

/* nn::visrv::sf::IApplicationDisplayService */
enum {
  IApplicationDisplayService_GetRelayService = 100,
  IApplicationDisplayService_GetSystemDisplayService = 101,
  IApplicationDisplayService_GetManagerDisplayService = 102,
  IApplicationDisplayService_GetIndirectDisplayTransactionService = 103,
  IApplicationDisplayService_ListDisplays = 1000,
  IApplicationDisplayService_OpenDisplay = 1010,
  IApplicationDisplayService_OpenDefaultDisplay = 1011,
  IApplicationDisplayService_CloseDisplay = 1020,
  IApplicationDisplayService_SetDisplayEnabled = 1101,
  IApplicationDisplayService_GetDisplayResolution = 1102,
  IApplicationDisplayService_OpenLayer = 2020,
  IApplicationDisplayService_CloseLayer = 2021,
  IApplicationDisplayService_CreateStrayLayer = 2030,
  IApplicationDisplayService_DestroyStrayLayer = 2031,
  IApplicationDisplayService_SetLayerScalingMode = 2101,
  IApplicationDisplayService_ConvertScalingMode = 2102,
  IApplicationDisplayService_GetIndirectLayerImageMap = 2450,
  IApplicationDisplayService_GetIndirectLayerImageCropMap = 2451,
  IApplicationDisplayService_GetIndirectLayerImageRequiredMemoryInfo = 2460,
  IApplicationDisplayService_GetDisplayVsyncEvent = 5202,
  IApplicationDisplayService_GetDisplayVsyncEventForDebug = 5203,
};

/* nn::visrv::sf::IApplicationRootService */
enum {
  IApplicationRootService_GetDisplayServiceWithProxyNameExchange = 3,
};

/* nns::nvdrv::INvDrvServices */
enum {
  INvDrvServices_Open = 0,
  INvDrvServices_Ioctl = 1,
  INvDrvServices_Close = 2,
  INvDrvServices_Initialize = 3,
  INvDrvServices_QueryEvent = 4,
  INvDrvServices_MapSharedMem = 5,
  INvDrvServices_GetStatus = 6,
  INvDrvServices_SetClientPID = 8,
  INvDrvServices_DumpGraphicsMemoryInfo = 9,
  INvDrvServices_InitializeDevtools = 10,
  INvDrvServices_Ioctl2 = 11,
  INvDrvServices_Ioctl3 = 12,
  INvDrvServices_FinishInitialize = 13,
};

/* nn::pl::detail::ISharedFontManager */
enum {
  ISharedFontManager_RequestLoad = 0,
  ISharedFontManager_GetLoadState = 1,
  ISharedFontManager_GetSize = 2,
  ISharedFontManager_GetSharedMemoryAddressOffset = 3,
  ISharedFontManager_GetSharedMemoryNativeHandle = 4,
  ISharedFontManager_GetSharedFontInOrderOfPriority = 5,
  ISharedFontManager_GetSharedFontInOrderOfPriorityForSystem = 6,
};

#endif
