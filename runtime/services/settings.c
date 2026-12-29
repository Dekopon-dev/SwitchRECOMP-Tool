/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* set and set:sys: languages, region, firmware version */
#include "services.h"

#define REGION_CODE_USA 1
#define DEVICE_NICKNAME "SwitchRecomp"

/* nn::settings::Language order, which is also the order of language= in the ini */
u64 language_code(u32 index) {
  static const char codes[LANGUAGE_COUNT][9] = { "ja",    "en-US", "fr",     "de",      "it",      "es",
                                                 "zh-CN", "ko",    "nl",     "pt",      "ru",      "zh-TW",
                                                 "en-GB", "fr-CA", "es-419", "zh-Hans", "zh-Hant", "pt-BR" };
  u64 code = 0;
  if (index < LANGUAGE_COUNT)
    memcpy(&code, codes[index], sizeof code);
  return code;
}

static void list_language_codes(IpcCtx* c, u32 known) {
  u64 size;
  u64* out = output_buffer(c, 0, &size);
  u32 n = out ? (u32)(size / sizeof *out) : 0;
  if (n > known)
    n = known;
  for (u32 i = 0; i < n; i++)
    out[i] = language_code(i);
  out32(c, n);
}

static int settings(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ISettingsServer_GetLanguageCode:
      out64(c, language_code(g_opt_lang % LANGUAGE_COUNT));
      return 0;
    case ISettingsServer_MakeLanguageCode:
      out64(c, language_code(in32(c, 0)));
      return 0;
    case ISettingsServer_GetAvailableLanguageCodes:
      list_language_codes(c, LANGUAGE_COUNT_1_0_0);
      return 0;
    case ISettingsServer_GetAvailableLanguageCodes2:
      list_language_codes(c, LANGUAGE_COUNT);
      return 0;
    case ISettingsServer_GetAvailableLanguageCodeCount:
      out32(c, LANGUAGE_COUNT_1_0_0);
      return 0;
    case ISettingsServer_GetAvailableLanguageCodeCount2:
      out32(c, LANGUAGE_COUNT);
      return 0;
    case ISettingsServer_GetRegionCode:
      out32(c, REGION_CODE_USA);
      return 0;
    case ISettingsServer_GetKeyCodeMap:
    case ISettingsServer_GetKeyCodeMap2:
      clear_output(c, 0);
      return 0;
    case ISettingsServer_GetQuestFlag:
      out32(c, 0);
      return 0;
    case ISettingsServer_GetDeviceNickName:
      clear_output(c, 0);
      fill_output(c, 0, DEVICE_NICKNAME, sizeof DEVICE_NICKNAME);
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ set:sys */
/* SetSysFirmwareVersion of libnx */
typedef struct {
  u8 major, minor, micro, padding1;
  u8 revision_major, revision_minor, padding2[2];
  char platform[0x20];
  char version_hash[0x40];
  char display_version[0x18];
  char display_title[0x80];
} FirmwareVersion;

static const FirmwareVersion k_firmware = {
  .major = 12,
  .minor = 1,
  .revision_major = 12,
  .revision_minor = 1,
  .platform = "NintendoSDK Firmware for NX",
  .version_hash = "12.1.0-1.0",
  .display_version = "12.1.0",
  .display_title = "NintendoSDK Firmware for NX 12.1.0-1.0",
};

static int system_settings(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ISystemSettingsServer_GetFirmwareVersion:
    case ISystemSettingsServer_GetFirmwareVersion2:
      fill_output(c, 0, &k_firmware, sizeof k_firmware);
      return 0;
    case ISystemSettingsServer_GetSettingsItemValueSize:
      clear_output(c, 0);
      out64(c, 0);
      return 0;
    case ISystemSettingsServer_GetColorSetId:
    case ISystemSettingsServer_GetSettingsItemValue:
    case ISystemSettingsServer_GetDebugModeFlag:
    case ISystemSettingsServer_GetMiiAuthorId:
    case ISystemSettingsServer_SetShutdownRtcValue:
      out32(c, 0);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_settings(void) {
  return svcobj_new("set", settings, 0);
}

static SvcObj* new_system_settings(void) {
  return svcobj_new("set:sys", system_settings, 0);
}

void settings_init(void) {
  static const ServiceEntry list[] = { { "set", new_settings }, { "set:sys", new_system_settings } };
  REGISTER_SERVICES(list);
}
