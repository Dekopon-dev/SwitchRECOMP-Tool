/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the small system services: performance, logs, parental control, battery, random numbers, the word filter,
   and the ones that only have to exist */
#include "services.h"

/* ============================================================ apm, clock speeds */
/* the name the switchbrew PTM_services page gives it. it's what a console in handheld mode starts with */
#define APM_CPU_1020MHZ_GPU_307MHZ_EMC_1331MHZ 0x00020003

static int apm_session(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == ISession_GetPerformanceConfiguration)
    out32(c, APM_CPU_1020MHZ_GPU_307MHZ_EMC_1331MHZ);
  return 0;
}

static int apm_manager(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IManager_OpenSession:
      out_service(c, "apm:ISession", apm_session);
      return 0;
    case IManager_GetPerformanceMode:
      out32(c, (u32)g_opt_docked);
      return 0;
    case IManager_IsCpuOverclockEnabled:
      out8(c, 0);
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_apm(void) {
  return svcobj_new("apm", apm_manager, 0);
}

/* ============================================================ lm, the game's own log */
#define LOG_PACKET_HEADER_SIZE 0x18
#define LOG_CHUNK_TEXT_LOG 2
#define MAX_LOG_TEXT 1000

/* a packet is a header and then chunks, each a type, a length and that many bytes */
static int collect_text(const u8* packet, u64 size, char* text) {
  int length = 0;
  for (u64 at = LOG_PACKET_HEADER_SIZE; at + 2 < size;) {
    u8 key = packet[at], bytes = packet[at + 1];
    at += 2;
    if (at + bytes > size)
      break;
    if (key == LOG_CHUNK_TEXT_LOG && length + bytes < MAX_LOG_TEXT) {
      memcpy(text + length, packet + at, bytes);
      length += bytes;
    }
    at += bytes;
  }
  text[length] = 0;
  return length;
}

static int logger(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd != ILogger_Log)
    return 0;
  u64 size;
  const u8* packet = input_buffer(c, 0, &size);
  char text[MAX_LOG_TEXT + 1];
  int length = packet ? collect_text(packet, size, text) : 0;
  if (length)
    LOG("[game lm] %s%s", text, text[length - 1] == '\n' ? "" : "\n");
  return 0;
}

static int log_service(SvcObj* o, IpcCtx* c) {
  if (c->cmd != ILogService_OpenLogger)
    return empty_ok(o, c);
  out_service(c, "ILogger", logger);
  return 0;
}

static SvcObj* new_lm(void) {
  return svcobj_new("lm", log_service, 0);
}

/* ============================================================ pctl, parental control: nothing is restricted
 */
static int parental_control(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IParentalControlService_GetSafetyLevel:
    case IParentalControlService_GetFreeCommunicationApplicationListCount:
      out32(c, 0);
      return 0;
    case IParentalControlService_IsRestrictionEnabled:
    case IParentalControlService_IsPairingActive:
    case IParentalControlService_IsPlayTimerEnabled:
    case IParentalControlService_GetUnlinkedEvent:
      out8(c, 0);
      return 0;
    case IParentalControlService_IsFreeCommunicationAvailable:
    case IParentalControlService_IsStereoVisionPermitted:
      out8(c, 1);
      return 0;
    case IParentalControlService_GetSynchronizationEvent:
    case IParentalControlService_GetEvent1433:
    case IParentalControlService_GetEvent1434:
    case IParentalControlService_GetPlayTimerEventToRequestSuspension:
      out_new_event(c, "pctl ev", 0);
      return 0;
  }
  return 0;
}

static int parental_control_factory(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case IParentalControlServiceFactory_CreateService:
    case IParentalControlServiceFactory_CreateServiceWithoutInitialize:
      out_service(c, "IParentalControlService", parental_control);
      return 0;
  }
  return empty_ok(o, c);
}

static SvcObj* new_pctl(void) {
  return svcobj_new("pctl", parental_control_factory, 0);
}

/* ============================================================ ns, application management */
static int application_management(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IServiceGetterInterface_GetApplicationManagerInterface:
    case IServiceGetterInterface_GetReadOnlyApplicationControlDataInterface:
    case IServiceGetterInterface_GetAccountProxyInterface:
    case IServiceGetterInterface_GetDynamicRightsInterface:
    case IServiceGetterInterface_GetFactoryResetInterface:
    case IServiceGetterInterface_GetDownloadTaskInterface:
    case IServiceGetterInterface_GetContentManagementInterface:
    case IServiceGetterInterface_GetDocumentInterface:
    case IServiceGetterInterface_GetReadOnlyApplicationRecordInterface:
      out_obj(c, stub_service("ns:sub"));
      return 0;
  }
  return 0;
}

static SvcObj* new_ns(void) {
  return svcobj_new("ns", application_management, 0);
}

/* ============================================================ psm, the pc's battery. a desktop is full and
 * charging */
enum {
  CHARGER_UNCONNECTED,
  CHARGER_ENOUGH_POWER
}; /* PsmChargerType of libnx */

static int battery_session(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == IPsmSession_BindStateChangeEvent)
    out_new_event(c, "psm", 0);
  return 0;
}

static int battery(SvcObj* o, IpcCtx* c) {
  (void)o;
  int percent, charging;
  plat_battery(&percent, &charging);
  switch (c->cmd) {
    case IPsmServer_GetBatteryChargePercentage:
      out32(c, (u32)percent);
      return 0;
    case IPsmServer_GetChargerType:
      out32(c, charging ? CHARGER_ENOUGH_POWER : CHARGER_UNCONNECTED);
      return 0;
    case IPsmServer_OpenSession:
      out_service(c, "IPsmSession", battery_session);
      return 0;
    case IPsmServer_IsBatteryChargingEnabled:
    case IPsmServer_AcquireControllerPowerSupply:
      out8(c, 0);
      return 0;
  }
  return 0;
}

static SvcObj* new_psm(void) {
  return svcobj_new("psm", battery, 0);
}

/* ============================================================ fatal:u, the game gives up */
static int fatal_error(SvcObj* o, IpcCtx* c) {
  (void)o;
  fatal("The game called fatal:u (code %x)", in32(c, 0));
  return 0;
}

static SvcObj* new_fatal(void) {
  return svcobj_new("fatal:u", fatal_error, 0);
}

/* ============================================================ csrng and spl:, random numbers and console
 * keys */
#define SPL_RANDOM_BYTE 0x5A

static int random_interface(SvcObj* o, IpcCtx* c) {
  static u64 state = 0x9E3779B97F4A7C15ull; /* xorshift, any seed but 0 */
  (void)o;
  if (c->cmd != IRandomInterface_GetRandomBytes)
    return 0;
  u64 size;
  u8* out = output_buffer(c, 0, &size);
  for (u64 i = 0; out && i < size; i++) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    out[i] = (u8)state;
  }
  return 0;
}

static SvcObj* new_csrng(void) {
  return svcobj_new("csrng", random_interface, 0);
}

static int secure_monitor(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == IGeneralInterface_GetConfig)
    out64(c, 0);
  else if (c->cmd == IGeneralInterface_GetRandomBytes) {
    u64 size;
    void* out = output_buffer(c, 0, &size);
    if (out)
      memset(out, SPL_RANDOM_BYTE, size);
  }
  return 0;
}

static SvcObj* new_spl(void) {
  return svcobj_new("spl:", secure_monitor, 0);
}

/* ============================================================ mm:u, memory clock requests */
static int multimedia_clock(SvcObj* o, IpcCtx* c) {
  (void)o;
  if (c->cmd == mmnv_IRequest_Initialize || c->cmd == mmnv_IRequest_SetAndWait)
    out32(c, 1); /* request id */
  return 0;
}

static SvcObj* new_mm(void) {
  return svcobj_new("mm:u", multimedia_clock, 0);
}

/* ============================================================ irs, the infrared camera */
#define IRS_SHARED_MEMORY_SIZE 0x8000

static int infrared_sensor(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IIrSensorServer_DeactivateIrsensor:
    case IIrSensorServer_GetIrsensorSharedMemoryHandle:
      out_copy_h(c, h_new(&kshmem_new(IRS_SHARED_MEMORY_SIZE, "irs")->o));
      return 0;
    case IIrSensorServer_GetNpadIrCameraHandle:
      out32(c, 0);
      return 0;
  }
  return 0;
}

static SvcObj* new_irs(void) {
  return svcobj_new("irs", infrared_sensor, 0);
}

/* ============================================================ ngc:u, the word filter: no word is bad */
static void copy_text(IpcCtx* c) {
  u64 in_size, out_size;
  const void* in = input_buffer(c, 0, &in_size);
  void* out = output_buffer(c, 0, &out_size);
  if (in && out)
    memmove(out, in, in_size < out_size ? in_size : out_size);
}

static int word_filter(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case IService_GetContentVersion:
      out32(c, 1);
      return 0;
    case IService_Check:
      out32(c, 0); /* matches */
      return 0;
    case IService_Mask:
      copy_text(c);
      out32(c, 0);
      return 0;
  }
  return 0;
}

static SvcObj* new_ngc(void) {
  return svcobj_new("ngc:u", word_filter, 0);
}

/* ============================================================ everything succeeds and nothing happens */
static SvcObj* new_prepo(void) { /* play reports */
  return svcobj_new("prepo", silent_ok, 0);
}

static SvcObj* new_caps(void) { /* screenshots */
  return svcobj_new("caps", silent_ok, 0);
}

static SvcObj* new_ectx(void) { /* error context */
  return svcobj_new("ectx:aw", silent_ok, 0);
}

/* ============================================================ */
void system_init(void) {
  static const ServiceEntry list[] = {
    { "apm", new_apm },        { "apm:p", new_apm },   { "apm:am", new_apm },    { "lm", new_lm },
    { "pctl", new_pctl },      { "pctl:a", new_pctl }, { "pctl:s", new_pctl },   { "pctl:r", new_pctl },
    { "ns:am2", new_ns },      { "ns:ec", new_ns },    { "ns:rid", new_ns },     { "ns:rt", new_ns },
    { "ns:web", new_ns },      { "ns:ro", new_ns },    { "prepo:u", new_prepo }, { "prepo:a", new_prepo },
    { "prepo:a2", new_prepo }, { "psm", new_psm },     { "fatal:u", new_fatal }, { "csrng", new_csrng },
    { "mm:u", new_mm },        { "caps:u", new_caps }, { "caps:a", new_caps },   { "caps:su", new_caps },
    { "caps:ss", new_caps },   { "irs", new_irs },     { "ectx:aw", new_ectx },  { "spl:", new_spl },
    { "spl:mig", new_spl },    { "ngc:u", new_ngc },
  };
  REGISTER_SERVICES(list);
}
