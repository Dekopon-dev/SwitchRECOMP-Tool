/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the 256 KiB the console's hid shares with every game, input goes through here and not through commands.
   layouts and names from libnx (hid.h) */
#ifndef SWR_HID_SHARED_MEMORY_H
#define SWR_HID_SHARED_MEMORY_H
#include "cpu.h"

/* ==== every kind of state is in a ring of 17 like this. tail is the newest entry */
#define HID_LIFO_ENTRIES 17
#define HID_LIFO_COUNT_MAX 16

typedef struct {
  u64 unused, buffer_count, tail, count;
} HidCommonLifoHeader;

#define HID_LIFO(State)                                                                                      \
  struct {                                                                                                   \
    HidCommonLifoHeader header;                                                                              \
    struct {                                                                                                 \
      u64 sampling_number;                                                                                   \
      State state;                                                                                           \
    } storage[HID_LIFO_ENTRIES];                                                                             \
  }

typedef struct {
  i32 x, y;
} HidAnalogStickState;

/* ==== debug pad, touch screen, mouse, keyboard */
typedef struct {
  u64 sampling_number;
  u32 attributes, buttons;
  HidAnalogStickState analog_stick_r, analog_stick_l;
} HidDebugPadState;

typedef struct {
  u64 delta_time;
  u32 attributes, finger_id, x, y, diameter_x, diameter_y, rotation_angle, reserved;
} HidTouchState;

typedef struct {
  u64 sampling_number;
  i32 count;
  u32 reserved;
  HidTouchState touches[16];
} HidTouchScreenState;

typedef struct {
  u64 sampling_number;
  i32 x, y, delta_x, delta_y, wheel_delta_x, wheel_delta_y;
  u32 buttons, attributes;
} HidMouseState;

typedef struct {
  u64 sampling_number, modifiers, keys[4];
} HidKeyboardState;

/* ==== controllers */
enum { /* HidNpadStyleTag */
  NPAD_STYLE_FULL_KEY = 1 << 0,
  NPAD_STYLE_HANDHELD = 1 << 1,
  NPAD_STYLE_JOY_DUAL = 1 << 2,
  NPAD_STYLE_JOY_LEFT = 1 << 3,
  NPAD_STYLE_JOY_RIGHT = 1 << 4,
  NPAD_STYLE_GC = 1 << 5,
  NPAD_STYLE_PALMA = 1 << 6,
};

enum { /* HidDeviceTypeBits */
  DEVICE_TYPE_FULL_KEY = 1 << 0,
  DEVICE_TYPE_DEBUG_PAD = 1 << 1,
  DEVICE_TYPE_HANDHELD_LEFT = 1 << 2,
  DEVICE_TYPE_HANDHELD_RIGHT = 1 << 3,
  DEVICE_TYPE_JOY_LEFT = 1 << 4,
  DEVICE_TYPE_JOY_RIGHT = 1 << 5,
};

enum { /* HidNpadSystemProperties */
  NPAD_IS_CHARGING = 7 << 0, /* a bit for the pad and one per joy-con */
  NPAD_IS_POWERED = 1 << 3,
  NPAD_IS_ABXY_BUTTON_ORIENTED = 1 << 11,
  NPAD_IS_SL_SR_BUTTON_ORIENTED = 1 << 12,
};

enum { /* HidAppletFooterUiType */
  APPLET_FOOTER_UI_HANDHELD_JOYCON_RIGHT_ONLY = 3,
  APPLET_FOOTER_UI_HANDHELD_JOYCON_LEFT_JOYCON_RIGHT = 4,
};

enum {
  NPAD_ID_OTHER = 0x10,
  NPAD_ID_HANDHELD = 0x20
}; /* HidNpadIdType, 0 to 7 are players */
enum {
  NPAD_ATTRIBUTE_IS_CONNECTED = 1 << 0
};
enum {
  SIX_AXIS_ATTRIBUTE_IS_CONNECTED = 1 << 0
};
#define NPAD_BATTERY_FULL 4

typedef struct {
  u32 main, sub; /* RGBA8 */
} HidNpadControllerColor;

typedef struct {
  u64 sampling_number, buttons;
  HidAnalogStickState analog_stick_l, analog_stick_r;
  u32 attributes, reserved;
} HidNpadCommonState;

typedef struct {
  u64 delta_time, sampling_number;
  float acceleration[3], angular_velocity[3], angle[3], direction[3][3];
  u32 attributes, reserved;
} HidSixAxisSensorState;

typedef HID_LIFO(HidNpadCommonState) HidNpadCommonLifo;
typedef HID_LIFO(HidSixAxisSensorState) HidNpadSixAxisSensorLifo;

typedef struct {
  u32 style_set, joy_assignment_mode;
  struct {
    u32 attribute;
    HidNpadControllerColor color;
  } full_key_color;
  struct {
    u32 attribute;
    HidNpadControllerColor left, right;
  } joy_color;
  HidNpadCommonLifo full_key_lifo, handheld_lifo, joy_dual_lifo, joy_left_lifo, joy_right_lifo, palma_lifo,
      system_ext_lifo;
  HidNpadSixAxisSensorLifo full_key_six_axis_sensor_lifo, handheld_six_axis_sensor_lifo,
      joy_dual_left_six_axis_sensor_lifo, joy_dual_right_six_axis_sensor_lifo, joy_left_six_axis_sensor_lifo,
      joy_right_six_axis_sensor_lifo;
  u32 device_type, reserved;
  u64 system_properties;
  u32 system_button_properties;
  u32 battery_level[3];
  u32 applet_footer_ui_attribute;
  u8 applet_footer_ui_type;
} HidNpadInternalState;

typedef union {
  HidNpadInternalState state;
  u8 bytes[0x5000];
} HidNpadSharedMemoryEntry;

/* players 1 to 8, handheld, other */
enum {
  NPAD_PLAYER_1 = 0,
  NPAD_HANDHELD = 8,
  NPAD_OTHER = 9,
  NPAD_COUNT = 10
};

/* ==== the whole block */
typedef struct {
  HID_LIFO(HidDebugPadState) debug_pad;
  u8 padding1[0x400 - 0x2C8];
  HID_LIFO(HidTouchScreenState) touchscreen;
  u8 padding2[0x3400 - 0x3038];
  HID_LIFO(HidMouseState) mouse;
  u8 padding3[0x3800 - 0x3750];
  HID_LIFO(HidKeyboardState) keyboard;
  u8 other_devices[0x9A00 - 0x3BD8];
  HidNpadSharedMemoryEntry npad[NPAD_COUNT];
  u8 other_sensors[0x40000 - 0x3BA00];
} HidSharedMemory;

_Static_assert(offsetof(HidNpadInternalState, device_type) == 0x4188, "HidNpadInternalState");
_Static_assert(offsetof(HidNpadInternalState, applet_footer_ui_type) == 0x41AC, "HidNpadInternalState");
_Static_assert(offsetof(HidSharedMemory, touchscreen) == 0x400, "HidSharedMemory");
_Static_assert(offsetof(HidSharedMemory, mouse) == 0x3400, "HidSharedMemory");
_Static_assert(offsetof(HidSharedMemory, keyboard) == 0x3800, "HidSharedMemory");
_Static_assert(offsetof(HidSharedMemory, npad) == 0x9A00, "HidSharedMemory");
_Static_assert(sizeof(HidSharedMemory) == 0x40000, "HidSharedMemory");
#endif
