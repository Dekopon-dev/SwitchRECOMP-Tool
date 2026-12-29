/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* mii:u. the database is empty and every mii that gets built is the console's default one. tomodachi life
   builds its first mii with BuildDefault and never finishes loading when it comes back as zeros */
#include "services.h"

/* MiiCharInfo of libnx */
typedef struct {
  u8 create_id[16];
  u16 name[11];
  u8 font_region, color, sex, height, width, padding[2];
  struct {
    u8 shape, color, wrinkles, makeup;
  } face;
  struct {
    u8 style, color, flipped;
  } hair;
  struct {
    u8 style, color, size, thickness, angle, x, y;
  } eye, eyebrow;
  struct {
    u8 style, size, y;
  } nose;
  struct {
    u8 style, color, size, thickness, y;
  } mouth;
  struct {
    u8 color, beard_style, mustache_style, mustache_size, mustache_y;
  } facial_hair;
  struct {
    u8 style, color, size, y;
  } glasses;
  struct {
    u8 present, size, x, y;
  } mole;
  u8 padding2;
} MiiCharInfo;
_Static_assert(sizeof(MiiCharInfo) == 0x58, "MiiCharInfo");

static const MiiCharInfo default_mii = {
  .create_id = { 0x5b, 0x3e, 0x11, 0x9a, 0x2c, 0x47, 0x4d, 0x0e, 0x9f, 0x31, 0x6a, 0x52, 0x8e, 0x07, 0xc4,
                 0x21 },
  .name = u"no name",
  .height = 64,
  .width = 64,
  .hair = { .style = 33, .color = 1 },
  .eye = { .style = 2, .size = 4, .thickness = 3, .angle = 4, .x = 2, .y = 12 },
  .eyebrow = { .style = 6, .color = 1, .size = 4, .thickness = 3, .angle = 6, .x = 2, .y = 10 },
  .nose = { .style = 1, .size = 4, .y = 9 },
  .mouth = { .style = 23, .size = 4, .thickness = 3, .y = 13 },
  .facial_hair = { .mustache_size = 4, .mustache_y = 10 },
  .glasses = { .size = 4, .y = 10 },
  .mole = { .size = 4, .x = 2, .y = 20 },
};

static void log_command_once(u32 cmd) {
  static u64 seen[2];
  u64 bit = 1ull << (cmd & 63);
  u64* word = &seen[cmd >> 6 & 1];
  if (*word & bit)
    return;
  *word |= bit;
  LOG("mii: IDatabaseService cmd %u\n", cmd);
}

static int mii_database(SvcObj* o, IpcCtx* c) {
  (void)o;
  log_command_once(c->cmd);
  switch (c->cmd) {
    case IDatabaseService_IsUpdated:
    case IDatabaseService_GetCount:
    case IDatabaseService_Get:
      out32(c, 0);
      return 0;
    case IDatabaseService_IsFullDatabase:
      out8(c, 0);
      return 0;
    case IDatabaseService_BuildRandom:
    case IDatabaseService_BuildDefault:
      outbytes(c, &default_mii, sizeof default_mii);
      return 0;
  }
  return 0;
}

static int mii_service(SvcObj* o, IpcCtx* c) {
  if (c->cmd != mii_IStaticService_GetDatabaseService)
    return empty_ok(o, c);
  out_service(c, "IDatabaseService", mii_database);
  return 0;
}

static SvcObj* new_mii(void) {
  return svcobj_new("mii:u", mii_service, 0);
}

void mii_init(void) {
  static const ServiceEntry list[] = { { "mii:e", new_mii }, { "mii:u", new_mii } };
  REGISTER_SERVICES(list);
}
