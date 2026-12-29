/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* time:u, time:a, time:s. every clock is the PC's: the steady clock counts from the runtime's own monotonic
   one and the game's wall clock is the PC's local time. struct names from libnx time.h and the switchbrew
   Glue_services page */
#include "services.h"

#define NS_PER_SECOND 1000000000ull
#define SECONDS_PER_DAY 86400
#define LOCATION_NAME "UTC"
#define LOCATION_NAME_SIZE 0x24
#define TIME_ZONE_RULE_VERSION "2021a"

static const u8 k_clock_source_id[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

typedef struct {
  i64 time_point; /* seconds */
  u8 source_id[16];
} SteadyClockTimePoint;

typedef struct {
  i64 offset;
  SteadyClockTimePoint timestamp;
} SystemClockContext;

typedef struct {
  u16 year;
  u8 month, day, hour, minute, second, padding;
} CalendarTime;

typedef struct {
  u32 day_of_week, day_of_year;
  char timezone_name[8];
  u32 is_daylight_saving_time;
  i32 utc_offset;
} CalendarAdditionalInfo;

static SteadyClockTimePoint steady_time_point(i64 seconds) {
  SteadyClockTimePoint p = { .time_point = seconds };
  memcpy(p.source_id, k_clock_source_id, sizeof p.source_id);
  return p;
}

static i64 steady_seconds(void) {
  return (i64)(plat_ns() / NS_PER_SECOND);
}

/* ============================================================ calendar */
/* howard Hinnant's days_from_civil and civil_from_days: days since 1970-01-01, with years that start in March
   so the leap day comes last */
#define DAYS_PER_ERA 146097 /* 400 years */
#define DAYS_TO_1970 719468 /* from 0000-03-01 */

static i64 floor_div(i64 a, i64 b) {
  return a / b - (a % b < 0);
}

static i64 days_from_civil(i64 year, u32 month, u32 day) {
  year -= month <= 2;
  i64 era = floor_div(year, 400);
  u32 year_of_era = (u32)(year - era * 400);
  u32 day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  u32 day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * DAYS_PER_ERA + day_of_era - DAYS_TO_1970;
}

static void civil_from_days(i64 days, i64* year, int* month, int* day) {
  days += DAYS_TO_1970;
  i64 era = floor_div(days, DAYS_PER_ERA);
  int day_of_era = (int)(days - era * DAYS_PER_ERA);
  int year_of_era =
      (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / (DAYS_PER_ERA - 1)) / 365;
  int day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  int shifted_month = (5 * day_of_year + 2) / 153;
  *day = day_of_year - (153 * shifted_month + 2) / 5 + 1;
  *month = shifted_month < 10 ? shifted_month + 3 : shifted_month - 9;
  *year = year_of_era + era * 400 + (*month <= 2);
}

static i64 g_utc_offset;

/* 1970-01-01 was a thursday */
static u32 day_of_week(i64 days) {
  return (u32)((days % 7 + 11) % 7);
}

/* t is already in local time */
static void to_calendar(i64 t, CalendarTime* cal, CalendarAdditionalInfo* info) {
  i64 days = floor_div(t, SECONDS_PER_DAY), year;
  int second = (int)(t - days * SECONDS_PER_DAY), month, day;
  civil_from_days(days, &year, &month, &day);
  *cal = (CalendarTime){ .year = (u16)year,
                         .month = (u8)month,
                         .day = (u8)day,
                         .hour = (u8)(second / 3600),
                         .minute = (u8)(second % 3600 / 60),
                         .second = (u8)(second % 60) };
  *info = (CalendarAdditionalInfo){ .day_of_week = day_of_week(days),
                                    .day_of_year = (u32)(days - days_from_civil(year, 1, 1)),
                                    .timezone_name = LOCATION_NAME,
                                    .utc_offset = (i32)g_utc_offset };
}

static i64 from_calendar(const CalendarTime* cal) {
  return days_from_civil(cal->year, cal->month, cal->day) * SECONDS_PER_DAY + cal->hour * 3600 +
         cal->minute * 60 + cal->second;
}

/* ============================================================ clocks */
static int system_clock(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ISystemClock_GetCurrentTime:
      out64(c, (u64)plat_unix_time());
      return 0;
    case ISystemClock_GetSystemClockContext: {
      SystemClockContext context = { .offset = plat_unix_time() };
      outbytes(c, &context, sizeof context);
      return 0;
    }
    case ISystemClock_GetOperationEventReadableHandle:
      out_new_event(c, "clock op", 0);
      return 0;
    case ISystemClock_SetCurrentTime:
    case ISystemClock_SetSystemClockContext:
      return 0;
  }
  return stub_ok(o, c);
}

static int steady_clock(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case ISteadyClock_GetCurrentTimePoint: {
      SteadyClockTimePoint p = steady_time_point(steady_seconds());
      outbytes(c, &p, sizeof p);
      return 0;
    }
    case ISteadyClock_GetInternalOffset:
      out64(c, 0);
      out64(c, 0);
      return 0;
    case ISteadyClock_GetTestOffset:
    case ISteadyClock_SetTestOffset:
    case ISteadyClock_GetRtcValue:
    case ISteadyClock_GetZero300:
      out64(c, 0);
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ time zone */
static void load_utc_offset(void) {
  static int done;
  if (done)
    return;
  done = 1;
  g_utc_offset = plat_tz_offset();
  LOG("time: PC time zone UTC%+.1f\n", g_utc_offset / 3600.0);
}

static void out_calendar(IpcCtx* c, i64 t) {
  struct {
    CalendarTime time;
    CalendarAdditionalInfo info;
  } out;
  to_calendar(t + g_utc_offset, &out.time, &out.info);
  outbytes(c, &out, sizeof out);
}

static void out_posix_time(IpcCtx* c) {
  CalendarTime cal;
  memcpy(&cal, c->raw, sizeof cal);
  i64 t = from_calendar(&cal) - g_utc_offset;
  u64 size;
  void* out = output_buffer(c, 0, &size);
  if (out && size >= sizeof t)
    memcpy(out, &t, sizeof t);
  out32(c, 1); /* how many times match */
}

static int time_zone_service(SvcObj* o, IpcCtx* c) {
  load_utc_offset();
  switch (c->cmd) {
    case ITimeZoneService_GetDeviceLocationName: {
      char name[LOCATION_NAME_SIZE] = LOCATION_NAME;
      outbytes(c, name, sizeof name);
      return 0;
    }
    case ITimeZoneService_GetTotalLocationNameCount:
    case ITimeZoneService_LoadLocationNameList:
      out32(c, 1);
      return 0;
    case ITimeZoneService_LoadTimeZoneRule:
      clear_output(c, 0);
      return 0;
    case ITimeZoneService_GetTimeZoneRuleVersion: {
      char version[16] = TIME_ZONE_RULE_VERSION;
      outbytes(c, version, sizeof version);
      return 0;
    }
    case ITimeZoneService_ToCalendarTime:
    case ITimeZoneService_ToCalendarTimeWithMyRule:
      out_calendar(c, (i64)in64(c, 0));
      return 0;
    case ITimeZoneService_ToPosixTime:
    case ITimeZoneService_ToPosixTimeWithMyRule:
      out_posix_time(c);
      return 0;
    case ITimeZoneService_SetDeviceLocationName:
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ clock snapshots */
/* without it the game gets a zeroed date */
typedef struct {
  SystemClockContext user_context, network_context;
  i64 user_posix_time, network_posix_time;
  CalendarTime user_calendar_time, network_calendar_time;
  CalendarAdditionalInfo user_calendar_info, network_calendar_info;
  SteadyClockTimePoint steady_clock_time_point;
  char location_name[LOCATION_NAME_SIZE];
  u8 is_automatic_correction_enabled;
  u8 type;
  u8 padding[2];
} ClockSnapshot;

_Static_assert(sizeof(ClockSnapshot) == 0xD0, "ClockSnapshot is 0xD0 bytes");

static int same_clock(const SteadyClockTimePoint* a, const SteadyClockTimePoint* b) {
  return !memcmp(a->source_id, b->source_id, sizeof a->source_id);
}

/* a context from another steady clock can't be translated, so that one shows the PC time */
static i64 context_to_posix(const SystemClockContext* context, const SteadyClockTimePoint* now) {
  return same_clock(&context->timestamp, now) ? context->offset + now->time_point : plat_unix_time();
}

/* contexts are the user's and the network's, or NULL for the runtime's own clock */
static ClockSnapshot take_snapshot(u8 type, const SystemClockContext* contexts) {
  if (!g_utc_offset) /* the time zone service may not have run yet */
    g_utc_offset = plat_tz_offset();
  ClockSnapshot s = { .location_name = LOCATION_NAME, .is_automatic_correction_enabled = 1, .type = type };
  s.steady_clock_time_point = steady_time_point(steady_seconds());
  SystemClockContext own = { plat_unix_time() - s.steady_clock_time_point.time_point,
                             s.steady_clock_time_point };
  s.user_context = contexts ? contexts[0] : own;
  s.network_context = contexts ? contexts[1] : own;
  s.user_posix_time = context_to_posix(&s.user_context, &s.steady_clock_time_point);
  s.network_posix_time = context_to_posix(&s.network_context, &s.steady_clock_time_point);
  to_calendar(s.user_posix_time + g_utc_offset, &s.user_calendar_time, &s.user_calendar_info);
  to_calendar(s.network_posix_time + g_utc_offset, &s.network_calendar_time, &s.network_calendar_info);
  return s;
}

static void out_snapshot(IpcCtx* c, const SystemClockContext* contexts) {
  u64 size;
  void* out = output_buffer(c, 0, &size);
  if (!out || size < sizeof(ClockSnapshot))
    return;
  ClockSnapshot s = take_snapshot(c->raw[0], contexts);
  memcpy(out, &s, sizeof s);
}

/* CalculateSpanBetween goes by the steady clock when both snapshots share it */
static i64 seconds_between(const ClockSnapshot* a, const ClockSnapshot* b, int by_user_clock) {
  if (by_user_clock)
    return b->user_posix_time - a->user_posix_time;
  if (same_clock(&a->steady_clock_time_point, &b->steady_clock_time_point))
    return b->steady_clock_time_point.time_point - a->steady_clock_time_point.time_point;
  return b->network_posix_time - a->network_posix_time;
}

static void out_span(IpcCtx* c, int by_user_clock) {
  u64 size_a, size_b;
  const void* a = input_buffer(c, 0, &size_a);
  const void* b = input_buffer(c, 1, &size_b);
  i64 span = 0;
  if (a && b && size_a >= sizeof(ClockSnapshot) && size_b >= sizeof(ClockSnapshot)) {
    ClockSnapshot from, to;
    memcpy(&from, a, sizeof from);
    memcpy(&to, b, sizeof to);
    span = seconds_between(&from, &to, by_user_clock) * (i64)NS_PER_SECOND;
  }
  out64(c, (u64)span);
}

/* ============================================================ shared memory */
#define TIME_SHARED_MEMORY_SIZE 0x1000

/* every value is a counter and two copies. the reader picks the copy with counter & 1, so with the counter at
   0 and both copies equal it always gets a complete one */
typedef struct {
  u32 counter, padding;
  struct {
    i64 base_time;
    u8 source_id[16];
  } value[2];
} SharedSteadyClock;

typedef struct {
  u32 counter, padding;
  SystemClockContext value[2];
} SharedClockContext;

typedef struct {
  i64 rtc_offset, diff_scale;
  u32 shift_amount, padding;
  SteadyClockTimePoint lower, upper;
} ContinuousAdjustmentTimePoint;

typedef struct {
  SharedSteadyClock steady_clock_time_point; /* 0x00 */
  SharedClockContext local_system_clock_context; /* 0x38 */
  SharedClockContext network_system_clock_context; /* 0x80 */
  struct {
    u32 counter;
    u8 value[2];
    u8 padding[2];
  } automatic_correction_enabled; /* 0xC8 */
  struct {
    u32 counter, padding;
    ContinuousAdjustmentTimePoint value[2];
  } continuous_adjustment_time_point; /* 0xD0, firmware 17 and up */
} TimeSharedMemory;

static KShmem* g_shared_memory;

static void fill_shared_memory(TimeSharedMemory* m) {
  u64 since_start = plat_ns() - game_start_ns();
  SystemClockContext context = { .offset = plat_unix_time() - (i64)(since_start / NS_PER_SECOND),
                                 .timestamp = steady_time_point(0) };
  memset(m, 0, sizeof *m);
  for (int i = 0; i < 2; i++) {
    memcpy(m->steady_clock_time_point.value[i].source_id, k_clock_source_id, sizeof k_clock_source_id);
    m->local_system_clock_context.value[i] = context;
    m->network_system_clock_context.value[i] = context;
    m->automatic_correction_enabled.value[i] = 1;
    m->continuous_adjustment_time_point.value[i].lower = steady_time_point(0);
    m->continuous_adjustment_time_point.value[i].upper = steady_time_point(0);
  }
}

static void out_shared_memory(IpcCtx* c) {
  if (!g_shared_memory) {
    g_shared_memory = kshmem_new(TIME_SHARED_MEMORY_SIZE, "time");
    kobj_ref(&g_shared_memory->o);
    fill_shared_memory((TimeSharedMemory*)kshmem_ptr(g_shared_memory));
  }
  out_copy_h(c, h_new(&g_shared_memory->o));
}

/* ============================================================ IStaticService */
static int time_service(SvcObj* o, IpcCtx* c) {
  switch (c->cmd) {
    case timesrv_IStaticService_GetStandardUserSystemClock:
    case timesrv_IStaticService_GetStandardNetworkSystemClock:
    case timesrv_IStaticService_GetStandardLocalSystemClock:
      out_service(c, "ISystemClock", system_clock);
      return 0;
    case timesrv_IStaticService_GetEphemeralNetworkSystemClock:
      out_service(c, "IEphemeralNetworkSystemClock", system_clock);
      return 0;
    case timesrv_IStaticService_GetStandardSteadyClock:
      out_service(c, "ISteadyClock", steady_clock);
      return 0;
    case timesrv_IStaticService_GetTimeZoneService:
      out_service(c, "ITimeZoneService", time_zone_service);
      return 0;
    case timesrv_IStaticService_GetSharedMemoryNativeHandle:
      out_shared_memory(c);
      return 0;
    case timesrv_IStaticService_IsStandardUserSystemClockAutomaticCorrectionEnabled:
    case timesrv_IStaticService_SetStandardUserSystemClockAutomaticCorrectionEnabled:
    case timesrv_IStaticService_IsStandardNetworkSystemClockAccuracySufficient:
      out8(c, 1);
      return 0;
    case timesrv_IStaticService_CalculateMonotonicSystemClockBaseTimePoint:
      out64(c, (u64)plat_unix_time());
      return 0;
    case timesrv_IStaticService_GetClockSnapshot:
      out_snapshot(c, NULL);
      return 0;
    case timesrv_IStaticService_GetClockSnapshotFromSystemClockContext: {
      SystemClockContext contexts[2];
      memcpy(contexts, c->raw + 8, sizeof contexts); /* after the snapshot type */
      out_snapshot(c, contexts);
      return 0;
    }
    case timesrv_IStaticService_CalculateStandardUserSystemClockDifferenceByUser:
      out_span(c, 1);
      return 0;
    case timesrv_IStaticService_CalculateSpanBetween:
      out_span(c, 0);
      return 0;
  }
  return stub_ok(o, c);
}

static SvcObj* new_time(void) {
  return svcobj_new("time", time_service, 0);
}

void time_init(void) {
  static const ServiceEntry list[] = { { "time:u", new_time },
                                       { "time:a", new_time },
                                       { "time:s", new_time } };
  REGISTER_SERVICES(list);
}
