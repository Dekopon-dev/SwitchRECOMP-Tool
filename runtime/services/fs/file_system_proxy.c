/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* fsp-srv: opens the game's RomFS, its saves and the SD card */
#include "fs.h"

/* ============================================================ saves */
enum { /* FsSaveDataType of libnx */
  SAVE_DATA_SYSTEM,
  SAVE_DATA_ACCOUNT,
  SAVE_DATA_BCAT,
  SAVE_DATA_DEVICE,
  SAVE_DATA_TEMPORARY,
  SAVE_DATA_CACHE,
  SAVE_DATA_SYSTEM_BCAT,
  SAVE_DATA_TYPE_COUNT,
};

/* what OpenSaveDataFileSystem gets: the space and FsSaveDataAttribute */
typedef struct {
  u8 space, padding[7];
  u64 application_id, user_id[2], system_save_data_id;
  u8 type, rank;
  u16 index;
} SaveDataArguments;

static const char* save_folder(u8 type) {
  static const char* const names[SAVE_DATA_TYPE_COUNT] = { "system", "user",  "bcat", "device",
                                                           "temp",   "cache", "bcat" };
  return type < SAVE_DATA_TYPE_COUNT ? names[type] : "temp";
}

/* each type has its own folder. older runtimes kept every save in save/system, so account and device saves
   start from a copy of that one the first time */
static void bring_old_saves(u8 type, const char* folder) {
  char old[1200];
  if ((type != SAVE_DATA_ACCOUNT && type != SAVE_DATA_DEVICE) || plat_is_dir(folder))
    return;
  snprintf(old, sizeof old, "%ssave/system", g_datadir);
  if (!plat_is_dir(old))
    return;
  LOG("fs: copying %s to %s (save folders are now separated by type)\n", old, folder);
  copy_tree(old, folder);
}

static void open_save_data(IpcCtx* c) {
  u8 type = in8(c, offsetof(SaveDataArguments, type));
  char folder[1200];
  snprintf(folder, sizeof folder, "%ssave/%s", g_datadir, save_folder(type));
  bring_old_saves(type, folder);
  out_obj(c, host_fs_new(folder));
}

static int save_data_info_reader(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == ISaveDataInfoReader_ReadSaveDataInfo)
    out64(c, 0);
  return 0;
}

/* ============================================================ */
static void open_sd_card(IpcCtx* c) {
  char folder[1200];
  snprintf(folder, sizeof folder, "%ssdmc", g_datadir);
  out_obj(c, host_fs_new(folder));
}

/* saves get created when they open, there's no SD card to format, and access logs go nowhere */
static int changes_nothing(u32 cmd) {
  static const u16 commands[] = {
    IFileSystemProxy_SetCurrentProcess,
    IFileSystemProxy_CreateSaveDataFileSystem,
    IFileSystemProxy_CreateSaveDataFileSystemBySystemSaveDataId,
    IFileSystemProxy_CreateSaveDataFileSystemWithHashSalt,
    IFileSystemProxy_CreateSaveDataFileSystemWithCreationInfo2,
    IFileSystemProxy_DeleteSaveDataFileSystemBySaveDataSpaceId,
    IFileSystemProxy_DeleteSaveDataFileSystemBySaveDataAttribute,
    IFileSystemProxy_ExtendSaveDataFileSystem,
    IFileSystemProxy_DeleteCacheStorage,
    IFileSystemProxy_GetCacheStorageSize,
    IFileSystemProxy_FormatSdCardDryRun,
    IFileSystemProxy_IsExFatSupported,
    IFileSystemProxy_OpenHostFileSystemWithOption,
    IFileSystemProxy_DisableAutoSaveDataCreation,
    IFileSystemProxy_SetGlobalAccessLogMode,
    IFileSystemProxy_OutputAccessLogToSdCard,
    IFileSystemProxy_RegisterUpdatePartition,
    IFileSystemProxy_OpenRegisteredUpdatePartition,
    IFileSystemProxy_GetProgramIndexForAccessLog,
    IFileSystemProxy_GetFsStackUsage,
    IFileSystemProxy_UnsetSaveDataRootPath,
    IFileSystemProxy_SetSdCardEncryptionSeed,
    IFileSystemProxy_SetSdCardAccessibility,
    IFileSystemProxy_IsSdCardAccessible,
    IFileSystemProxy_TestExternalKey,
    IFileSystemProxy_GetAndClearErrorInfo,
  };
  for (int i = 0; i < ARRAY_LEN(commands); i++)
    if (commands[i] == cmd)
      return 1;
  return 0;
}

static int file_system_proxy(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IFileSystemProxy_OpenSdCardFileSystem:
      open_sd_card(c);
      return 0;
    case IFileSystemProxy_OpenSaveDataFileSystem:
    case IFileSystemProxy_OpenSaveDataFileSystemBySystemSaveDataId:
    case IFileSystemProxy_OpenReadOnlySaveDataFileSystem:
      open_save_data(c);
      return 0;
    case IFileSystemProxy_OpenSaveDataInfoReader:
    case IFileSystemProxy_OpenSaveDataInfoReaderBySaveDataSpaceId:
    case IFileSystemProxy_OpenSaveDataInfoReaderOnlyCacheStorage:
      out_service(c, "ISaveDataInfoReader", save_data_info_reader);
      return 0;
    case IFileSystemProxy_OpenDataStorageByCurrentProcess:
      out_obj(c, romfs_storage_new());
      return 0;
    case IFileSystemProxy_OpenDataStorageByDataId:
      out_obj(c, system_data_storage_new(in64(c, 8)));
      return 0;
    case IFileSystemProxy_OpenDeviceOperator:
      out_obj(c, svc_generic("IDeviceOperator"));
      return 0;
    case IFileSystemProxy_OpenSdCardDetectionEventNotifier:
      out_obj(c, svc_generic("IEventNotifier"));
      return 0;
    case IFileSystemProxy_GetAndClearMemoryReportInfo:
      out_obj(c, svc_generic("IFileSystemProxyAccessLog"));
      return 0;
    case IFileSystemProxy_GetGlobalAccessLogMode:
      out32(c, 0);
      return 0;
    case IFileSystemProxy_OpenDataFileSystemByCurrentProcess:
    case IFileSystemProxy_OpenFileSystemWithPatch:
    case IFileSystemProxy_OpenFileSystemWithIdObsolete:
    case IFileSystemProxy_OpenBisFileSystem:
    case IFileSystemProxy_OpenHostFileSystem:
    case IFileSystemProxy_FormatSdCardFileSystem:
    case IFileSystemProxy_OpenGameCardFileSystem:
    case IFileSystemProxy_OpenPatchDataStorageByCurrentProcess:
      return FS_RESULT_PARTITION_NOT_FOUND;
  }
  return changes_nothing(c->cmd) ? 0 : stub_ok(o, c);
}

static SvcObj* new_file_system_proxy(void) {
  return svcobj_new("fsp-srv", file_system_proxy, 0);
}

static SvcObj* new_program_registry(void) {
  return svcobj_new("fsp-pr", silent_ok, 0);
}

void fs_init(void) {
  static const ServiceEntry list[] = { { "fsp-srv", new_file_system_proxy },
                                       { "fsp-pr", new_program_registry },
                                       { "fsp-ldr", new_program_registry } };
  REGISTER_SERVICES(list);
}
