/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* hid: the controllers and the touch screen. the input itself goes through shared memory once per frame, and
   most of the commands only turn sensors and vibration on or off. there's one controller: player 1 and
   handheld show it at the same time, whichever the game reads */
#include "services.h"
#include "hid_shared_memory.h"
#include "npad_buttons.h"

#define STICK_DIRECTION_THRESHOLD 16000 /* half way. from here on the stick also counts as a button */
#define TOUCH_DIAMETER 20
#define XPAD_LIFO_SIZE 0x1000

PadState g_pad;
static KShmem* g_shared;
static u64 g_sampling_number;
static u32 g_supported_styles = 0x7F; /* everything up to NPAD_STYLE_PALMA */
static KEvent* g_style_events[NPAD_COUNT];

static HidSharedMemory* shared_memory(void) {
  return (HidSharedMemory*)kshmem_ptr(g_shared);
}

/* ============================================================ setup */
static const HidNpadControllerColor g_pad_color = { 0xFF323232, 0xFF0A0A0A };
static const HidNpadControllerColor g_joycon_color = { 0xFF3C3C3C, 0xFF0A0A0A };

static void setup_npad(HidNpadInternalState* npad, u32 style, u32 device_type, u8 footer_type) {
  npad->style_set = style;
  npad->joy_assignment_mode = 0; /* dual */
  npad->full_key_color.attribute = 1;
  npad->full_key_color.color = g_pad_color;
  npad->joy_color.attribute = 1;
  npad->joy_color.left = npad->joy_color.right = g_joycon_color;
  npad->device_type = device_type;
  npad->system_properties =
      NPAD_IS_CHARGING | NPAD_IS_POWERED | NPAD_IS_ABXY_BUTTON_ORIENTED | NPAD_IS_SL_SR_BUTTON_ORIENTED;
  for (int i = 0; i < 3; i++)
    npad->battery_level[i] = NPAD_BATTERY_FULL;
  npad->applet_footer_ui_attribute = 0;
  npad->applet_footer_ui_type = footer_type;
}

/* player 1 gets exactly one style: a pro controller when the game takes it, dual joy-cons when it doesn't. a
   console never sets two at once and nn::hid::GetVibrationDeviceHandles aborts on that (kirby and the
   forgotten land at boot) */
static void setup_player1(void) {
  HidNpadInternalState* npad = &shared_memory()->npad[NPAD_PLAYER_1].state;
  if ((g_supported_styles & NPAD_STYLE_FULL_KEY) || !(g_supported_styles & NPAD_STYLE_JOY_DUAL))
    setup_npad(npad, NPAD_STYLE_FULL_KEY, DEVICE_TYPE_FULL_KEY, APPLET_FOOTER_UI_HANDHELD_JOYCON_RIGHT_ONLY);
  else
    setup_npad(npad, NPAD_STYLE_JOY_DUAL, DEVICE_TYPE_JOY_LEFT | DEVICE_TYPE_JOY_RIGHT,
               APPLET_FOOTER_UI_HANDHELD_JOYCON_RIGHT_ONLY);
  if (g_style_events[NPAD_PLAYER_1])
    kevent_signal(g_style_events[NPAD_PLAYER_1]);
}

/* ============================================================ input, once per frame */
/* the sampling number of an entry is its state's one shifted left. SDK 20 and later (nn::hid::GetNpadStates
   in tomodachi life: living the dream) try again until it matches, older ones only check that it didn't
   change while they copied the state */
static void push_entry(HidCommonLifoHeader* lifo, const void* state, u32 size) {
  u64 tail = (lifo->tail + 1) % HID_LIFO_ENTRIES;
  u64 entry_number = g_sampling_number << 1;
  u8* entry = (u8*)(lifo + 1) + tail * (sizeof entry_number + size);
  memcpy(entry, &entry_number, sizeof entry_number);
  memcpy(entry + sizeof entry_number, state, size);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  lifo->buffer_count = HID_LIFO_ENTRIES;
  lifo->tail = tail;
  if (lifo->count < HID_LIFO_COUNT_MAX)
    lifo->count++;
}

#define PUSH(lifo, new_state)                                                                                \
  do {                                                                                                       \
    _Static_assert(sizeof(lifo).storage[0].state == sizeof(new_state), "wrong kind of state");               \
    push_entry(&(lifo).header, &(new_state), sizeof(new_state));                                             \
  } while (0)

static u64 stick_buttons(i32 x, i32 y, u64 left, u64 up, u64 right, u64 down) {
  return (x < -STICK_DIRECTION_THRESHOLD ? left : 0) | (y > STICK_DIRECTION_THRESHOLD ? up : 0) |
         (x > STICK_DIRECTION_THRESHOLD ? right : 0) | (y < -STICK_DIRECTION_THRESHOLD ? down : 0);
}

static void update_buttons(HidSharedMemory* shared) {
  HidNpadCommonState state = {
    .sampling_number = g_sampling_number,
    .buttons = g_pad.buttons |
               stick_buttons(g_pad.lx, g_pad.ly, NPAD_BUTTON_STICK_L_LEFT, NPAD_BUTTON_STICK_L_UP,
                             NPAD_BUTTON_STICK_L_RIGHT, NPAD_BUTTON_STICK_L_DOWN) |
               stick_buttons(g_pad.rx, g_pad.ry, NPAD_BUTTON_STICK_R_LEFT, NPAD_BUTTON_STICK_R_UP,
                             NPAD_BUTTON_STICK_R_RIGHT, NPAD_BUTTON_STICK_R_DOWN),
    .analog_stick_l = { g_pad.lx, g_pad.ly },
    .analog_stick_r = { g_pad.rx, g_pad.ry },
    .attributes = NPAD_ATTRIBUTE_IS_CONNECTED,
  };
  HidNpadInternalState* player1 = &shared->npad[NPAD_PLAYER_1].state;
  PUSH(player1->full_key_lifo, state);
  PUSH(player1->joy_dual_lifo, state);
  PUSH(player1->handheld_lifo, state);
  HidNpadInternalState* handheld = &shared->npad[NPAD_HANDHELD].state;
  PUSH(handheld->handheld_lifo, state);
  PUSH(handheld->full_key_lifo, state);

  /* the SDK looks at the sampling number of the ones that aren't connected too */
  HidNpadCommonState disconnected = { .sampling_number = g_sampling_number };
  for (int i = 0; i < NPAD_COUNT; i++)
    if (i != NPAD_PLAYER_1 && i != NPAD_HANDHELD)
      PUSH(shared->npad[i].state.full_key_lifo, disconnected);
}

/* always at rest on a table */
static void update_motion(HidSharedMemory* shared) {
  HidSixAxisSensorState state = {
    .delta_time = g_sampling_number,
    .sampling_number = g_sampling_number,
    .acceleration = { 0, 0, -1 },
    .direction = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } },
    .attributes = SIX_AXIS_ATTRIBUTE_IS_CONNECTED,
  };
  HidNpadInternalState* player1 = &shared->npad[NPAD_PLAYER_1].state;
  PUSH(player1->full_key_six_axis_sensor_lifo, state);
  PUSH(player1->joy_dual_left_six_axis_sensor_lifo, state);
  PUSH(player1->joy_dual_right_six_axis_sensor_lifo, state);
  PUSH(shared->npad[NPAD_HANDHELD].state.handheld_six_axis_sensor_lifo, state);
}

static void update_touch(HidSharedMemory* shared) {
  HidTouchScreenState state = { .sampling_number = g_sampling_number };
  if (g_pad.touch) {
    state.count = 1;
    state.touches[0] = (HidTouchState){
      .x = (u32)g_pad.tx, .y = (u32)g_pad.ty, .diameter_x = TOUCH_DIAMETER, .diameter_y = TOUCH_DIAMETER
    };
  }
  PUSH(shared->touchscreen, state);
}

/* a console with nothing plugged in still counts samples for these */
static void update_other_devices(HidSharedMemory* shared) {
  HidKeyboardState keyboard = { .sampling_number = g_sampling_number };
  HidMouseState mouse = { .sampling_number = g_sampling_number };
  HidDebugPadState debug_pad = { .sampling_number = g_sampling_number };
  PUSH(shared->keyboard, keyboard);
  PUSH(shared->mouse, mouse);
  PUSH(shared->debug_pad, debug_pad);
}

void hid_update(void) {
  if (!g_shared)
    return;
  HidSharedMemory* shared = shared_memory();
  g_sampling_number++;
  update_buttons(shared);
  update_motion(shared);
  update_touch(shared);
  update_other_devices(shared);
}

/* ============================================================ vibration */
/* HidVibrationDeviceType, HidVibrationDevicePosition */
enum {
  VIBRATION_LINEAR_RESONANT_ACTUATOR = 1
};
enum {
  VIBRATION_POSITION_LEFT = 1,
  VIBRATION_POSITION_RIGHT = 2
};

typedef struct {
  float amp_low, freq_low, amp_high, freq_high;
} HidVibrationValue;

static void out_vibration_info(IpcCtx* c, u32 device_handle) {
  u8 device = (u8)(device_handle >> 16);
  out32(c, VIBRATION_LINEAR_RESONANT_ACTUATOR);
  out32(c, device == 0 ? VIBRATION_POSITION_LEFT : VIBRATION_POSITION_RIGHT);
}

/* the frequencies the SDK rests at */
static void out_no_vibration(IpcCtx* c) {
  static const HidVibrationValue still = { 0, 160, 0, 320 };
  outbytes(c, &still, sizeof still);
}

/* ============================================================ hid */
static u64 g_joy_hold_type, g_communication_mode, g_handheld_activation_mode;

static int npad_index(u32 id) {
  return id == NPAD_ID_HANDHELD ? NPAD_HANDHELD : id == NPAD_ID_OTHER ? NPAD_OTHER : (int)(id & 7);
}

/* starts signaled, so the game looks at the styles right away */
static void out_style_event(IpcCtx* c, int npad) {
  KEvent** e = &g_style_events[npad];
  if (!*e) {
    *e = permanent_event("npad style");
    kevent_signal(*e);
  }
  out_event(c, *e);
}

static int applet_resource(SvcObj* o, IpcCtx* c) {
  if (c->cmd != IAppletResource_GetSharedMemoryHandle)
    return stub_ok(o, c);
  out_copy_h(c, h_new(&g_shared->o));
  return 0;
}

/* commands with something to do or to answer. 0 when it isn't one of them */
static int npad_command(IpcCtx* c) {
  switch (c->cmd) {
    case IHidServer_SetSupportedNpadStyleSet:
      g_supported_styles = in32(c, 0);
      setup_player1();
      return 1;
    case IHidServer_GetSupportedNpadStyleSet:
      out32(c, g_supported_styles);
      return 1;
    case IHidServer_AcquireNpadStyleSetUpdateEventHandle:
      out_style_event(c, npad_index(in32(c, 0)));
      return 1;
    case IHidServer_GetPlayerLedPattern: {
      u32 id = in32(c, 0);
      out64(c, id < 8 ? 1ull << id : 0);
      return 1;
    }
    case IHidServer_SetNpadJoyHoldType:
      g_joy_hold_type = in64(c, 8);
      return 1;
    case IHidServer_GetNpadJoyHoldType:
      out64(c, g_joy_hold_type);
      return 1;
    /* the activation mode is one number below its two official commands */
    case IHidServer_StopLrAssignmentMode:
      g_handheld_activation_mode = in64(c, 8);
      return 1;
    case IHidServer_SetNpadHandheldActivationMode:
      out64(c, g_handheld_activation_mode);
      return 1;
    case IHidServer_GetNpadHandheldActivationMode:
      out32(c, 0);
      return 1;
    case IHidServer_SetNpadCommunicationMode:
      g_communication_mode = in64(c, 8);
      return 1;
    case IHidServer_GetNpadCommunicationMode:
      out64(c, g_communication_mode);
      return 1;
    case IHidServer_SetNpadJoyAssignmentModeSingleWithDestination:
    case IHidServer_SetNpadAnalogStickUseCenterClamp:
    case IHidServer_SetNpadCaptureButtonAssignment:
    case IHidServer_ClearNpadCaptureButtonAssignment:
    case IHidServer_SetNpadGcAnalogStick8bitRawValue:
    case IHidServer_SetSceneIdForPrivateApp:
    case IHidServer_IsUsbFullKeyControllerEnabled:
    case IHidServer_IsFirmwareUpdateNeededForNotification:
      out8(c, 0);
      return 1;
  }
  return 0;
}

static int sensor_command(IpcCtx* c) {
  switch (c->cmd) {
    case IHidServer_IsSixAxisSensorFusionEnabled:
    case IHidServer_IsSixAxisSensorAtRest:
      out8(c, 1);
      return 1;
    case IHidServer_GetSixAxisSensorFusionParameters:
    case IHidServer_SetAccelerometerParameters:
    case IHidServer_SetGyroscopeZeroDriftMode:
    case IHidServer_EnableSixAxisSensorUnalteredPassthrough:
    case IHidServer_StoreSixAxisSensorCalibrationParameter:
    case IHidServer_GetSixAxisSensorIcInformation:
      out32(c, 0);
      out32(c, 0);
      return 1;
  }
  return 0;
}

static int vibration_command(IpcCtx* c) {
  switch (c->cmd) {
    case IHidServer_GetVibrationDeviceInfo:
      out_vibration_info(c, in32(c, 0));
      return 1;
    case IHidServer_GetActualVibrationValue:
      out_no_vibration(c);
      return 1;
    case IHidServer_CreateActiveVibrationDeviceList:
      out_obj(c, svcobj_new("IActiveVibrationDeviceList", silent_ok, 0));
      return 1;
    case IHidServer_IsVibrationPermitted:
    case IHidServer_IsVibrationDeviceMounted:
      out8(c, 1);
      return 1;
    case IHidServer_GetActualVibrationGcErmCommand:
      out32(c, 0);
      return 1;
  }
  return 0;
}

/* xpad is the controller interface before npad */
static int xpad_command(IpcCtx* c) {
  switch (c->cmd) {
    case IHidServer_AcquireXpadIdEventHandle:
      out_new_event(c, "xpad id", 0);
      return 1;
    case IHidServer_GetXpadIds:
    case IHidServer_GetJoyXpadIds:
      out64(c, 0);
      return 1;
    case IHidServer_GetJoyXpadLifoHandle:
    case IHidServer_GetSixAxisSensorLifoHandle:
      out_copy_h(c, h_new(&kshmem_new(XPAD_LIFO_SIZE, "hid lifo")->o));
      return 1;
  }
  return 0;
}

/* these turn something on or off, or set something up, that's always the same here */
static int changes_nothing(u32 cmd) {
  static const u16 commands[] = {
    IHidServer_ActivateDebugPad,
    IHidServer_ActivateTouchScreen,
    IHidServer_ActivateMouse,
    IHidServer_ActivateKeyboard,
    IHidServer_SendKeyboardLockKeyEvent,
    IHidServer_ActivateXpad,
    IHidServer_ActivateJoyXpad,
    IHidServer_ActivateGesture,
    IHidServer_SetTouchScreenConfiguration,
    IHidServer_SetTouchScreenOutputRanges,
    IHidServer_SetSupportedNpadIdType,
    IHidServer_ActivateNpad,
    IHidServer_ActivateNpadWithRevision,
    IHidServer_DeactivateNpad,
    IHidServer_DisconnectNpad,
    IHidServer_SetNpadJoyAssignmentModeSingleByDefault,
    IHidServer_SetNpadJoyAssignmentModeSingle,
    IHidServer_SetNpadJoyAssignmentModeDual,
    IHidServer_MergeSingleJoyAsDualJoy,
    IHidServer_StartLrAssignmentMode,
    IHidServer_SwapNpadAssignment,
    IHidServer_IsUnintendedHomeButtonInputProtectionEnabled,
    IHidServer_EnableUnintendedHomeButtonInputProtection,
    IHidServer_ActivateSixAxisSensor,
    IHidServer_DeactivateSixAxisSensor,
    IHidServer_StartSixAxisSensor,
    IHidServer_StopSixAxisSensor,
    IHidServer_ActivateJoySixAxisSensor,
    IHidServer_DeactivateJoySixAxisSensor,
    IHidServer_GetJoySixAxisSensorLifoHandle,
    IHidServer_EnableSixAxisSensorFusion,
    IHidServer_SetSixAxisSensorFusionParameters,
    IHidServer_ResetSixAxisSensorFusionParameters,
    IHidServer_GetAccelerometerParameters,
    IHidServer_ResetAccelerometerParameters,
    IHidServer_SetAccelerometerPlayMode,
    IHidServer_GetAccelerometerPlayMode,
    IHidServer_ResetAccelerometerPlayMode,
    IHidServer_GetGyroscopeZeroDriftMode,
    IHidServer_ResetGyroscopeZeroDriftMode,
    IHidServer_IsFirmwareUpdateAvailableForSixAxisSensor,
    IHidServer_IsSixAxisSensorUnalteredPassthroughEnabled,
    IHidServer_LoadSixAxisSensorCalibrationParameter,
    IHidServer_ResetIsSixAxisSensorDeviceNewlyAssigned,
    IHidServer_ActivateConsoleSixAxisSensor,
    IHidServer_StartConsoleSixAxisSensor,
    IHidServer_StopConsoleSixAxisSensor,
    IHidServer_ForceActivateConsoleSixAxisSensor,
    IHidServer_ForceDeactivateConsoleSixAxisSensor,
    IHidServer_ActivateSevenSixAxisSensor,
    IHidServer_StartSevenSixAxisSensor,
    IHidServer_StopSevenSixAxisSensor,
    IHidServer_InitializeSevenSixAxisSensor,
    IHidServer_FinalizeSevenSixAxisSensor,
    IHidServer_SetSevenSixAxisSensorFusionStrength,
    IHidServer_GetSevenSixAxisSensorFusionStrength,
    IHidServer_ResetSevenSixAxisSensorTimestamp,
    IHidServer_Ignored313,
    IHidServer_Ignored314,
    IHidServer_Ignored315,
    IHidServer_Ignored316,
    IHidServer_Ignored317,
    IHidServer_SendVibrationValue,
    IHidServer_SendVibrationValues,
    IHidServer_SendVibrationValueInBool,
    IHidServer_SendVibrationGcErmCommand,
    IHidServer_PermitVibration,
    IHidServer_BeginPermitVibrationSession,
    IHidServer_EndPermitVibrationSession,
  };
  for (int i = 0; i < ARRAY_LEN(commands); i++)
    if (commands[i] == cmd)
      return 1;
  return 0;
}

static int hid_server(SvcObj* o, IpcCtx* c) {
  if (c->cmd == IHidServer_CreateAppletResource) {
    out_service(c, "IAppletResource", applet_resource);
    return 0;
  }
  if (npad_command(c) || sensor_command(c) || vibration_command(c) || xpad_command(c) ||
      changes_nothing(c->cmd))
    return 0;
  return stub_ok(o, c);
}

static SvcObj* new_hid(void) {
  return svcobj_new("hid", hid_server, 0);
}

static SvcObj* new_hid_system(void) {
  return svcobj_new("hid:sys", silent_ok, 0);
}

void hid_init(void) {
  static const ServiceEntry list[] = { { "hid", new_hid }, { "hid:sys", new_hid_system } };
  REGISTER_SERVICES(list);
  g_shared = kshmem_new(sizeof(HidSharedMemory), "hid");
  kobj_ref(&g_shared->o);
  setup_player1();
  setup_npad(&shared_memory()->npad[NPAD_HANDHELD].state, NPAD_STYLE_HANDHELD,
             DEVICE_TYPE_HANDHELD_LEFT | DEVICE_TYPE_HANDHELD_RIGHT,
             APPLET_FOOTER_UI_HANDHELD_JOYCON_LEFT_JOYCON_RIGHT);
  hid_update();
  hid_update();
}
