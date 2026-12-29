/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* library applets. there is no applet UI here: they finish right away with a plausible result. the keyboard
   asks the player for the text, and in inline mode it stays open (inline_keyboard.c) */
#include "keyboard.h"

/* AppletId_LibraryApplet* of libnx */
enum {
  APPLET_PLAYER_SELECT = 0x10,
  APPLET_SWKBD = 0x11,
  APPLET_WEB = 0x13,
  APPLET_SHOP = 0x14,
  APPLET_OFFLINE_WEB = 0x17,
  APPLET_LOGIN_SHARE = 0x18,
  APPLET_WIFI_WEB_AUTH = 0x19,
};

typedef struct {
  u32 id, mode; /* AppletId, LibAppletMode */
  int popped; /* the result was handed out */
  int finished; /* the game closed its inline keyboard */
  KEvent* state_event; /* one per inline keyboard */
} LibraryApplet;

/* the keyboard with any mode except AllForeground keeps running. if it looks finished the game creates it
   again every frame (tomodachi life) */
static int is_inline_keyboard(const LibraryApplet* a) {
  return a->id == APPLET_SWKBD && a->mode;
}

/* ============================================================ default text */
char g_opt_swkbd[64] = "Player"; /* keyboard_text= of the ini, UTF-8 */

int keyboard_default_text(u16* out, int max) {
  const u8* p = (const u8*)(g_opt_swkbd[0] ? g_opt_swkbd : "Player");
  int n = 0;
  while (*p && n < max) {
    u32 ch = *p++;
    if (ch >= 0xE0 && p[0] && p[1]) {
      ch = (ch & 0x0F) << 12 | (p[0] & 0x3F) << 6 | (p[1] & 0x3F);
      p += 2;
    } else if (ch >= 0xC0 && p[0]) {
      ch = (ch & 0x1F) << 6 | (p[0] & 0x3F);
      p++;
    }
    out[n++] = (u16)ch;
  }
  out[n] = 0;
  return n;
}

/* ============================================================ results */
#define SWKBD_TEXT_MAX 1002

typedef struct {
  u32 result; /* 0: the player pressed ok */
  u16 text[SWKBD_TEXT_MAX];
} SwkbdOutput;

typedef struct {
  u64 result;
  u64 user_id[2];
} PlayerSelectOutput;

/* the callers check this size */
typedef struct {
  u32 exit_reason, padding;
  char last_url[0x1000];
  u64 last_url_size;
} WebCommonReturnValue;

#define DEFAULT_OUTPUT_SIZE 0x10

/* on windows the player types in a text box over the game, with the default text selected. anywhere else the
   default is the answer */
static SvcObj* keyboard_result(void) {
  SwkbdOutput out = { 0 };
  u16 typed[SWKBD_TEXT_MAX];
  keyboard_default_text(out.text, 63);
  int n = plat_text_input(out.text, typed, KEYBOARD_TEXT_MAX);
  if (n > 0) {
    memset(out.text, 0, sizeof out.text);
    memcpy(out.text, typed, n * sizeof *typed);
    LOG("applet: keyboard text typed (%d characters)\n", n);
  }
  return storage_new(sizeof out, &out);
}

/* deltarune keeps asking forever if it gets "no user" */
static SvcObj* player_select_result(void) {
  PlayerSelectOutput out = { 0 };
  memcpy(out.user_id, g_user_id, sizeof out.user_id);
  return storage_new(sizeof out, &out);
}

static SvcObj* applet_result(u32 id) {
  switch (id) {
    case APPLET_SWKBD:
      return keyboard_result();
    case APPLET_PLAYER_SELECT:
      return player_select_result();
    case APPLET_WEB:
    case APPLET_SHOP:
    case APPLET_OFFLINE_WEB:
    case APPLET_LOGIN_SHARE:
    case APPLET_WIFI_WEB_AUTH:
      return storage_new(sizeof(WebCommonReturnValue), NULL);
    default:
      return storage_new(DEFAULT_OUTPUT_SIZE, NULL);
  }
}

static int pop_out_data(LibraryApplet* a, IpcCtx* c) {
  if (a->popped++)
    return AM_RESULT_NOT_AVAILABLE;
  SvcObj* result = applet_result(a->id);
  static int said;
  if (said < 4) {
    said++;
    u64 size;
    storage_data(result, &size);
    LOG("applet: library applet %02x closed right away (no applet UI here), %llu bytes of output\n", a->id,
        (unsigned long long)size);
  }
  out_obj(c, result);
  return 0;
}

/* ============================================================ ILibraryAppletAccessor */
static void out_state_event(LibraryApplet* a, IpcCtx* c) {
  if (!is_inline_keyboard(a)) {
    out_new_event(c, "applet state", 1);
    return;
  }
  if (!a->state_event)
    a->state_event = permanent_event("applet state");
  if (a->finished)
    a->state_event->signaled = 1;
  out_event(c, a->state_event);
}

static void push_interactive(SvcObj* o, LibraryApplet* a, IpcCtx* c) {
  SvcObj* storage = ipc_in_obj(c, 0);
  if (!storage)
    return;
  if (a->id == APPLET_SWKBD && inline_keyboard_request(o, storage)) {
    a->finished = 1;
    if (a->state_event) /* the game waits on it before it goes on */
      kevent_signal(a->state_event);
  }
  svcobj_unref(storage);
}

static int pop_interactive(SvcObj* o, LibraryApplet* a, IpcCtx* c) {
  if (!inline_keyboard_owned_by(o))
    return pop_out_data(a, c);
  SvcObj* reply = inline_keyboard_pop(a->finished);
  if (!reply)
    return AM_RESULT_NOT_AVAILABLE;
  out_obj(c, reply);
  return 0;
}

#define INDIRECT_LAYER_CONSUMER_HANDLE 0x1C0

static int library_applet_accessor(SvcObj* o, IpcCtx* c) {
  LibraryApplet* a = o->data;
  switch (c->cmd) {
    case ILibraryAppletAccessor_GetAppletStateChangedEvent:
      out_state_event(a, c);
      return 0;
    case ILibraryAppletAccessor_IsCompleted:
      out8(c, !is_inline_keyboard(a) || a->finished);
      return 0;
    case ILibraryAppletAccessor_Start:
      if (is_inline_keyboard(a))
        inline_keyboard_start(o);
      return 0;
    case ILibraryAppletAccessor_GetIndirectLayerConsumerHandle: /* the picture of the keyboard */
      out64(c, INDIRECT_LAYER_CONSUMER_HANDLE);
      return 0;
    case ILibraryAppletAccessor_PushInteractiveInData:
      push_interactive(o, a, c);
      return 0;
    case ILibraryAppletAccessor_PopInteractiveOutData:
      return pop_interactive(o, a, c);
    case ILibraryAppletAccessor_PopOutData:
      return pop_out_data(a, c);
    case ILibraryAppletAccessor_GetPopOutDataEvent:
      out_new_event(c, "applet data", 1);
      return 0;
    /* without interactive output the event stays clear. if it was signaled libnx's join loop would pop, fail
       and wait again forever */
    case ILibraryAppletAccessor_GetPopInteractiveOutDataEvent:
      if (a->id == APPLET_SWKBD)
        out_event(c, inline_keyboard_event(o));
      else
        out_new_event(c, "applet interactive data", 0);
      return 0;
    case ILibraryAppletAccessor_GetLibraryAppletInfo:
      out64(c, 0);
      return 0;
  }
  return 0;
}

void library_applet_create(IpcCtx* c) {
  SvcObj* o = svcobj_new("ILibraryAppletAccessor", library_applet_accessor, sizeof(LibraryApplet));
  LibraryApplet* a = o->data;
  a->id = in32(c, 0);
  a->mode = in32(c, 4);
  out_obj(c, o);
  static int said;
  if (said < 6) {
    said++;
    LOG("applet: library applet %02x created (cmd %u, mode %u)\n", a->id, c->cmd, a->mode);
  }
}
