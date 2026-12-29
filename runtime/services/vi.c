/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* vi, the display services: one display, the console's own or a TV when it starts docked, and the vsync event
 */
#include "vi.h"
#include "parcel.h"

#define DISPLAY_ID 1
#define DISPLAY_NAME "Default"
#define REFRESH_RATE 60.f
#define FIRST_MANAGED_LAYER 100
#define FIRST_STRAY_LAYER 200

static KEvent* g_vsync;
static u32 g_width = 1280, g_height = 720;

u32 display_width(void) {
  return g_width;
}

u32 display_height(void) {
  return g_height;
}

void vi_vsync_tick(void) {
  kevent_signal(g_vsync);
}

/* ============================================================ layers */
#define BINDER_TYPE 2
#define PRODUCER_BINDER 1 /* the buffer queue's id in the binder driver */
#define NATIVE_WINDOW_SIZE 0x100

/* what a layer's native window is: a parcel with linux's flat_binder_object and the name of the driver behind
 * it */
typedef struct {
  ParcelHeader header;
  struct {
    u32 type, flags;
    u64 handle, cookie;
    char driver[8];
    u64 unused;
  } binder;
  u32 object_offset; /* of the binder, in the payload */
} NativeWindow;
_Static_assert(offsetof(NativeWindow, object_offset) == 0x38, "NativeWindow");

static void out_layer(IpcCtx* c) {
  static const NativeWindow window = {
    .header = { sizeof window.binder, offsetof(NativeWindow, binder), sizeof window.object_offset,
                offsetof(NativeWindow, object_offset) },
    .binder = { .type = BINDER_TYPE, .flags = 1, .handle = PRODUCER_BINDER, .driver = "dispdrv" },
  };
  static const u8 zeros[NATIVE_WINDOW_SIZE];
  fill_output(c, 0, zeros, sizeof zeros);
  fill_output(c, 0, &window, offsetof(NativeWindow, object_offset) + sizeof window.object_offset);
  out64(c, sizeof window.header + sizeof window.binder + sizeof window.object_offset);
}

/* ============================================================ ISystemDisplayService, IManagerDisplayService
 */
static void out_resolution(IpcCtx* c) {
  out64(c, g_width);
  out64(c, g_height);
}

static int system_display(SvcObj* o, IpcCtx* c) {
  (void)o;
  switch (c->cmd) {
    case ISystemDisplayService_GetZOrderCountMin:
      out64(c, 1);
      return 0;
    case ISystemDisplayService_GetZOrderCountMax:
    case ISystemDisplayService_GetDisplayLogicalResolution:
      out_resolution(c);
      return 0;
    case ISystemDisplayService_GetDisplayMode:
      out32(c, g_width);
      out32(c, g_height);
      out_float(c, REFRESH_RATE);
      out32(c, 0);
      return 0;
  }
  return 0;
}

static int manager_display(SvcObj* o, IpcCtx* c) {
  static u64 next_layer = FIRST_MANAGED_LAYER;
  (void)o;
  if (c->cmd == IManagerDisplayService_CreateManagedLayer)
    out64(c, next_layer++);
  return 0;
}

/* ============================================================ the inline keyboard's picture */
/* the game draws it over its own screen every frame. the runtime's keyboard is a window of its own, so the
   picture is fully transparent. without the clear, whatever was in that memory shows up over tomodachi life's
   name screens */
#define MAX_KEYBOARD_IMAGE (64u << 20)
#define MAX_KEYBOARD_IMAGE_SIDE 8192

static void clear_keyboard_image(IpcCtx* c) {
  u64 size;
  u8* image = output_buffer(c, 0, &size);
  if (image && size && size <= MAX_KEYBOARD_IMAGE) {
    memset(image, 0, size);
    mem_touch((u64)(image - g_mem), size);
  }
  out64(c, 0); /* size and stride */
  out64(c, 0);
}

/* RGBA8 with room for block linear */
static void out_keyboard_image_memory(IpcCtx* c, u64 width, u64 height) {
  u64 size = ((width * 4 + 63) & ~63ull) * ((height + 127) & ~127ull);
  if (!width || !height || width > MAX_KEYBOARD_IMAGE_SIDE || height > MAX_KEYBOARD_IMAGE_SIDE)
    size = GUEST_PAGE_SIZE;
  out64(c, (size + 0x1FFFF) & ~0x1FFFFull);
  out64(c, GUEST_PAGE_SIZE); /* alignment */
}

/* ============================================================ IApplicationDisplayService */
typedef struct {
  char name[0x40];
  u8 has_limited_layers, padding[7];
  u64 max_layers, width, height;
} DisplayInfo;

static void list_displays(IpcCtx* c) {
  DisplayInfo info = {
    .name = DISPLAY_NAME, .has_limited_layers = 1, .max_layers = 1, .width = g_width, .height = g_height
  };
  fill_output(c, 0, &info, sizeof info);
  out64(c, 1);
}

/* ViScalingMode to android's NATIVE_WINDOW_SCALING_MODE */
static u64 convert_scaling_mode(u32 mode) {
  enum {
    VI_FIT_TO_LAYER = 2
  };
  enum {
    ANDROID_FREEZE,
    ANDROID_SCALE_TO_WINDOW
  };
  return mode == VI_FIT_TO_LAYER ? ANDROID_SCALE_TO_WINDOW : ANDROID_FREEZE;
}

static int application_display(SvcObj* o, IpcCtx* c) {
  static u64 next_stray_layer = FIRST_STRAY_LAYER;
  switch (c->cmd) {
    case IApplicationDisplayService_GetRelayService:
    case IApplicationDisplayService_GetIndirectDisplayTransactionService:
      out_binder_driver(c);
      return 0;
    case IApplicationDisplayService_GetSystemDisplayService:
      out_service(c, "ISystemDisplayService", system_display);
      return 0;
    case IApplicationDisplayService_GetManagerDisplayService:
      out_service(c, "IManagerDisplayService", manager_display);
      return 0;
    case IApplicationDisplayService_ListDisplays:
      list_displays(c);
      return 0;
    case IApplicationDisplayService_OpenDisplay:
    case IApplicationDisplayService_OpenDefaultDisplay:
      out64(c, DISPLAY_ID);
      return 0;
    case IApplicationDisplayService_GetDisplayResolution:
      out_resolution(c);
      return 0;
    case IApplicationDisplayService_OpenLayer:
      out_layer(c);
      return 0;
    case IApplicationDisplayService_CreateStrayLayer:
      out64(c, next_stray_layer++);
      out_layer(c);
      return 0;
    case IApplicationDisplayService_CloseDisplay:
    case IApplicationDisplayService_SetDisplayEnabled:
    case IApplicationDisplayService_CloseLayer:
    case IApplicationDisplayService_DestroyStrayLayer:
    case IApplicationDisplayService_SetLayerScalingMode:
      return 0;
    case IApplicationDisplayService_ConvertScalingMode:
      out64(c, convert_scaling_mode(in32(c, 0)));
      return 0;
    case IApplicationDisplayService_GetIndirectLayerImageMap:
    case IApplicationDisplayService_GetIndirectLayerImageCropMap:
      clear_keyboard_image(c);
      return 0;
    case IApplicationDisplayService_GetIndirectLayerImageRequiredMemoryInfo:
      out_keyboard_image_memory(c, in64(c, 0), in64(c, 8));
      return 0;
    case IApplicationDisplayService_GetDisplayVsyncEvent:
    case IApplicationDisplayService_GetDisplayVsyncEventForDebug:
      out_event(c, g_vsync);
      return 0;
  }
  return stub_ok(o, c);
}

/* ============================================================ vi:u, vi:s, vi:m */
static int root_service(SvcObj* o, IpcCtx* c) {
  if (c->cmd > IApplicationRootService_GetDisplayServiceWithProxyNameExchange)
    return stub_ok(o, c);
  out_service(c, "IApplicationDisplayService", application_display);
  return 0;
}

static SvcObj* new_vi(void) {
  return svcobj_new("vi", root_service, 0);
}

void vi_init(void) {
  static const ServiceEntry list[] = { { "vi:u", new_vi }, { "vi:s", new_vi }, { "vi:m", new_vi } };
  REGISTER_SERVICES(list);
  if (g_opt_docked) {
    g_width = 1920;
    g_height = 1080;
  }
  g_vsync = permanent_event("vsync");
  buffer_queue_init();
}
