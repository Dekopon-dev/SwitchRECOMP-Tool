/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the keyboard in inline mode: the game draws its own text field, like tomodachi life. it pushes requests
   with PushInteractiveInData, a command word and its argument, and the applet answers with
   PopInteractiveOutData. when the game makes the keyboard appear the player types in the runtime's own text
   window, and the game gets ChangedString and DecidedEnter like with a real keyboard. names from libnx
   applets/swkbd.h */
#include "keyboard.h"

enum {
  REQUEST_FINALIZE = 0x4,
  REQUEST_CALC = 0xA,
  REQUEST_SET_CHANGED_STRING_V2_FLAG = 0xD
};

enum {
  REPLY_FINISHED_INITIALIZE = 0x0,
  REPLY_DEFAULT = 0x1,
  REPLY_CHANGED_STRING = 0x2,
  REPLY_DECIDED_ENTER = 0x5,
  REPLY_CHANGED_STRING_UTF8 = 0x7,
  REPLY_DECIDED_ENTER_UTF8 = 0x9,
  REPLY_CHANGED_STRING_V2 = 0xD,
  REPLY_CHANGED_STRING_UTF8_V2 = 0xF,
};

enum {
  STATE_INACTIVE = 0,
  STATE_INITIALIZED = 1,
  STATE_SHOWN = 3
};

/* CalcArg flags: which parts of the argument changed */
#define CALC_INITIALIZE (1u << 0)
#define CALC_APPEAR (1u << 2)
#define CALC_INPUT_TEXT (1u << 3)
#define CALC_UTF8_MODE (1u << 5)
#define CALC_DISAPPEAR (1u << 7)

/* the start of a Calc request */
typedef struct {
  u32 command;
  u32 reserved;
  u16 size; /* of the argument, which starts after command */
  u8 padding[2];
  u64 flags;
} __attribute__((packed)) CalcRequest;

/* utf8Mode moved when the argument grew from 0x4A0 to 0x4E8 bytes */
#define CALC_ARG_SIZE_V2 0x4E8
#define UTF8_MODE_OFFSET (sizeof(u32) + 0x45C)
#define UTF8_MODE_OFFSET_V2 (sizeof(u32) + 0x484)

/* the text field of a reply has a fixed size and the arguments go right after it. libnx checks the sizes, and
   with the length in the wrong place tomodachi reads 0 and says "the pronunciation can't be read" */
#define TEXT_BYTES_UTF16 0x3EC
#define TEXT_BYTES_UTF8 0x7D4
#define TEXT_MAX (TEXT_BYTES_UTF16 / 2 - 1)

typedef struct {
  u32 string_len;
  i32 dic_start_cursor_pos, dic_end_cursor_pos, cursor_pos;
} ChangedStringArg;

#define MAX_REPLIES 16
#define FIELD_TEXT_MAX 64
#define NS_PER_MS 1000000ull
#define LETTER_INTERVAL (100 * NS_PER_MS)
#define ENTER_DELAY (1000 * NS_PER_MS)
#define ENTER_POLLS 20
#define AUTO_SHOW_DELAY (1500 * NS_PER_MS)

static struct {
  const SvcObj* accessor;
  SvcObj* replies[MAX_REPLIES];
  int nreplies;
  u32 state;
  int utf8, changed_string_v2;
  int initialized, appeared, auto_shown;
  u64 init_ns;
  u16 field_text[FIELD_TEXT_MAX]; /* what the game put in the field */
  int field_len;
  /* text on its way to the game */
  u16 typed[TEXT_MAX + 1];
  int typed_len, sent, typing, polls;
  u64 last_letter_ns;
} g_kb;

static KEvent* g_event;

static void signal_replies(void) {
  if (g_event)
    kevent_signal(g_event);
}

/* ============================================================ replies */
static void reply(u32 type, const void* payload, u32 size) {
  if (g_kb.nreplies >= MAX_REPLIES)
    return;
  u8* b = calloc(1, 2 * sizeof(u32) + size);
  memcpy(b, &g_kb.state, sizeof g_kb.state);
  memcpy(b + 4, &type, sizeof type);
  if (size)
    memcpy(b + 8, payload, size);
  g_kb.replies[g_kb.nreplies++] = storage_new(2 * sizeof(u32) + size, b);
  free(b);
  signal_replies();
}

static void utf16_to_utf8(const u16* text, int len, u8* out, int max) {
  int n = 0;
  for (int i = 0; i < len && n < max; i++) {
    u32 ch = text[i];
    if (ch < 0x80) {
      out[n++] = ch;
    } else if (ch < 0x800) {
      out[n++] = 0xC0 | (ch >> 6);
      out[n++] = 0x80 | (ch & 0x3F);
    } else {
      out[n++] = 0xE0 | (ch >> 12);
      out[n++] = 0x80 | ((ch >> 6) & 0x3F);
      out[n++] = 0x80 | (ch & 0x3F);
    }
  }
}

typedef struct {
  u8 bytes[TEXT_BYTES_UTF8 + sizeof(ChangedStringArg) + 1];
  u32 text_bytes;
} TextReply;

static TextReply text_reply(const u16* text, int len) {
  TextReply r = { .text_bytes = g_kb.utf8 ? TEXT_BYTES_UTF8 : TEXT_BYTES_UTF16 };
  if (g_kb.utf8)
    utf16_to_utf8(text, len, r.bytes, TEXT_BYTES_UTF8 - 4);
  else
    memcpy(r.bytes, text, len * sizeof *text);
  return r;
}

/* lengths and the cursor count characters, also in UTF-8 */
static void reply_changed_string(const u16* text, int len) {
  TextReply r = text_reply(text, len);
  ChangedStringArg arg = { (u32)len, -1, -1, len };
  memcpy(r.bytes + r.text_bytes, &arg, sizeof arg);
  u32 type = g_kb.utf8 ? REPLY_CHANGED_STRING_UTF8 : REPLY_CHANGED_STRING;
  u32 size = r.text_bytes + sizeof arg;
  if (g_kb.changed_string_v2) {
    type = g_kb.utf8 ? REPLY_CHANGED_STRING_UTF8_V2 : REPLY_CHANGED_STRING_V2;
    size++; /* V2 has one more byte */
  }
  reply(type, r.bytes, size);
}

static void reply_decided_enter(const u16* text, int len) {
  TextReply r = text_reply(text, len);
  u32 string_len = (u32)len;
  memcpy(r.bytes + r.text_bytes, &string_len, sizeof string_len);
  reply(g_kb.utf8 ? REPLY_DECIDED_ENTER_UTF8 : REPLY_DECIDED_ENTER, r.bytes,
        r.text_bytes + sizeof string_len);
}

/* ============================================================ typing */
/* the text goes out like a person typing: one ChangedString per letter, then enter a second later. tomodachi
   checks the pronunciation in the background every time the text changes, and with the text and enter in the
   same frame it takes the result for the empty text */
static void start_typing(const u16* text, int len) {
  if (len > TEXT_MAX)
    len = TEXT_MAX;
  memcpy(g_kb.typed, text, len * sizeof *text);
  g_kb.typed_len = len;
  g_kb.typing = 1;
  g_kb.polls = 0;
  g_kb.last_letter_ns = plat_ns();
  g_kb.sent = len ? 1 : 0;
  reply_changed_string(text, g_kb.sent);
  signal_replies();
}

/* runs on every poll of the game. it goes by time too: a game that pops until the queue is empty would get
   every letter in one frame */
static void typing_step(void) {
  if (!g_kb.typing || g_kb.nreplies)
    return;
  g_kb.polls++;
  u64 waited = plat_ns() - g_kb.last_letter_ns;
  if (g_kb.sent < g_kb.typed_len) {
    if (g_kb.polls < 2 || waited < LETTER_INTERVAL)
      return;
    g_kb.polls = 0;
    g_kb.sent++;
    reply_changed_string(g_kb.typed, g_kb.sent);
    g_kb.last_letter_ns = plat_ns();
    return;
  }
  if (waited < ENTER_DELAY || g_kb.polls < ENTER_POLLS)
    return;
  g_kb.typing = 0;
  reply_decided_enter(g_kb.typed, g_kb.typed_len);
}

static void log_entered(const u16* text, int len, int is_default, int auto_shown) {
  char ascii[72];
  int n = 0;
  for (; n < len && n < (int)sizeof ascii - 2; n++)
    ascii[n] = text[n] >= 0x20 && text[n] < 0x7F ? (char)text[n] : '?';
  ascii[n] = 0;
  LOG("applet: inline keyboard text entered: \"%s\" (%d characters%s%s, %s)\n", ascii, len,
      is_default ? ", default" : "", auto_shown ? ", opened by the runtime" : "",
      g_kb.utf8 ? "UTF-8" : "UTF-16");
}

/* the text window starts with what the game had in the field (the name, when it asks for the pronunciation).
   with auto_shown the game never asked for the keyboard (a field it only opens on touch, like the island name
   in tomodachi), there Esc sends nothing */
static void ask_player(int auto_shown) {
  u16 text[FIELD_TEXT_MAX], typed[FIELD_TEXT_MAX];
  int len = keyboard_default_text(text, KEYBOARD_TEXT_MAX);
  if (g_kb.field_len > 0) {
    len = g_kb.field_len;
    memcpy(text, g_kb.field_text, len * sizeof *text);
    text[len] = 0;
  }
  int n = plat_text_input(text, typed, KEYBOARD_TEXT_MAX);
  if (auto_shown && n <= 0) {
    LOG("applet: inline keyboard opened by the runtime, cancelled\n");
    return;
  }
  if (n > 0) {
    memcpy(text, typed, n * sizeof *text);
    len = n;
  }
  g_kb.state = STATE_SHOWN;
  log_entered(text, len, n <= 0, auto_shown);
  start_typing(text, len);
}

/* ============================================================ ownership */
static void bind(const SvcObj* accessor) {
  if (g_kb.accessor == accessor)
    return;
  for (int i = 0; i < g_kb.nreplies; i++)
    svcobj_unref(g_kb.replies[i]);
  memset(&g_kb, 0, sizeof g_kb);
  g_kb.accessor = accessor;
  if (g_event)
    kevent_clear(g_event);
}

int inline_keyboard_owned_by(const SvcObj* accessor) {
  return g_kb.accessor == accessor;
}

static void finish_initialize(void) {
  if (g_kb.initialized)
    return;
  g_kb.initialized = 1;
  g_kb.state = STATE_INITIALIZED;
  u8 zero = 0;
  reply(REPLY_FINISHED_INITIALIZE, &zero, sizeof zero);
}

void inline_keyboard_start(const SvcObj* accessor) {
  g_kb.accessor = NULL; /* a new accessor can get the address of the one that was freed */
  bind(accessor);
  finish_initialize();
  static int said;
  if (said++ < 8)
    LOG("applet: inline keyboard started\n");
}

/* the event outlives every keyboard, the games keep waiting on the first one they got */
KEvent* inline_keyboard_event(const SvcObj* accessor) {
  bind(accessor);
  if (!g_event)
    g_event = permanent_event("keyboard interactive data");
  if (g_kb.nreplies)
    g_event->signaled = 1;
  return g_event;
}

/* ============================================================ requests */
#define TEXT_SEARCH_START 0x10 /* the upper half of the flags, no flag lives there */

static int is_text(u16 ch) {
  return ch >= 0x20 && ch != 0xFFFF && !(ch > 0x7E && ch < 0xA0);
}

/* the longest printable UTF-16 run after the flags. gives back its length */
static int find_text(const u8* d, u32 size, u32* offset) {
  int best = 0;
  *offset = 0;
  for (u32 o = TEXT_SEARCH_START; o + 2 <= size; o += 2) {
    int len = 0;
    for (u16 ch; o + len * 2 + 2 <= size; len++) {
      memcpy(&ch, d + o + len * 2, sizeof ch);
      if (!is_text(ch))
        break;
    }
    if (len > best) {
      best = len;
      *offset = o;
    }
    if (len)
      o += (len - 1) * 2;
  }
  return best;
}

static int row_is_zero(const u8* d, u32 n) {
  for (u32 i = 0; i < n; i++)
    if (d[i])
      return 0;
  return 1;
}

/* the first keyboards log the bytes of the request, the field's mode is in there */
static void log_appear_request(const u8* d, u32 size, u32 text_offset, int text_len) {
  static int said;
  if (said >= 6)
    return;
  said++;
  LOG("applet: inline keyboard appear request, text field at %#x (%d chars), non-zero bytes:", text_offset,
      text_len);
  for (u32 row = 0; row < size; row += 16) {
    u32 n = size - row < 16 ? size - row : 16;
    if (row_is_zero(d + row, n))
      continue;
    LOG("\n    %03x:", row);
    for (u32 i = 0; i < n; i++)
      LOG(" %02x", d[row + i]);
  }
  LOG("\n");
}

static void read_field_text(const u8* d, u32 size, u64 flags) {
  u32 offset;
  int len = find_text(d, size, &offset);
  if (len >= 1 && len < FIELD_TEXT_MAX && (flags & CALC_INPUT_TEXT)) {
    g_kb.field_len = len;
    memcpy(g_kb.field_text, d + offset, len * sizeof(u16));
  }
  if (flags & CALC_APPEAR)
    log_appear_request(d, size, offset, len);
}

static void calc(const u8* d, u64 size) {
  CalcRequest r;
  memcpy(&r, d, sizeof r);
  /* the flag only says that the mode changed, its value is in the argument */
  if (r.flags & CALC_UTF8_MODE) {
    u32 offset = r.size >= CALC_ARG_SIZE_V2 ? UTF8_MODE_OFFSET_V2 : UTF8_MODE_OFFSET;
    if (offset < size)
      g_kb.utf8 = d[offset] != 0;
  }
  read_field_text(d, (u32)size, r.flags);
  if (r.flags & CALC_INITIALIZE) {
    g_kb.init_ns = plat_ns();
    finish_initialize();
  }
  if (r.flags & CALC_APPEAR) {
    g_kb.appeared = 1;
    ask_player(0);
  }
  if (r.flags & CALC_DISAPPEAR) {
    g_kb.state = STATE_INITIALIZED;
    g_kb.typing = 0;
    reply(REPLY_DEFAULT, NULL, 0);
  }
}

static void log_request(u32 command, const u8* d, u64 size) {
  static int said;
  if (said >= 40)
    return;
  said++;
  LOG("applet: inline keyboard request %u (%llu bytes)", command, (unsigned long long)size);
  if (command == REQUEST_CALC && size >= sizeof(CalcRequest)) {
    CalcRequest r;
    memcpy(&r, d, sizeof r);
    LOG(" flags %llx", (unsigned long long)r.flags);
  }
  LOG("\n");
}

int inline_keyboard_request(const SvcObj* accessor, const SvcObj* storage) {
  u64 size;
  const u8* d = storage_data(storage, &size);
  u32 command;
  if (!d || size < sizeof command)
    return 0;
  memcpy(&command, d, sizeof command);
  bind(accessor);
  log_request(command, d, size);
  switch (command) {
    case REQUEST_SET_CHANGED_STRING_V2_FLAG:
      g_kb.changed_string_v2 = 1;
      return 0;
    case REQUEST_CALC:
      if (size >= sizeof(CalcRequest))
        calc(d, size);
      return 0;
    case REQUEST_FINALIZE:
      g_kb.state = STATE_INACTIVE;
      g_kb.typing = 0;
      return 1;
  }
  return 0;
}

/* a keyboard that got initialized and never shown opens the text window on its own after a while */
static void show_if_forgotten(int finished) {
  if (g_kb.nreplies || !g_kb.init_ns || g_kb.appeared || g_kb.auto_shown || finished)
    return;
  if (plat_ns() - g_kb.init_ns <= AUTO_SHOW_DELAY)
    return;
  g_kb.auto_shown = 1;
  ask_player(1);
}

SvcObj* inline_keyboard_pop(int finished) {
  show_if_forgotten(finished);
  typing_step();
  SvcObj* next = NULL;
  if (g_kb.nreplies) {
    next = g_kb.replies[0];
    memmove(g_kb.replies, g_kb.replies + 1, --g_kb.nreplies * sizeof *g_kb.replies);
  }
  /* while text is on its way the event stays signaled, so the game keeps polling */
  if (!g_kb.nreplies && g_event && !g_kb.typing)
    kevent_clear(g_event);
  return next;
}
