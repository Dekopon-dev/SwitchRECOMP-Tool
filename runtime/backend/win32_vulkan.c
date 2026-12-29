/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the window as a surface for the vulkan renderer. the runtime builds without vulkan's headers, so the little
   that this needs from them is here */
#ifdef SWR_HAVE_SNXVK
#include "win32.h"

#define VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR 1000009000
#define VK_KHR_SURFACE_EXTENSION_NAME "VK_KHR_surface"
#define VK_KHR_WIN32_SURFACE_EXTENSION_NAME "VK_KHR_win32_surface"

typedef struct {
  int sType;
  const void* pNext;
  u32 flags;
  HINSTANCE hinstance;
  HWND hwnd;
} VkWin32SurfaceCreateInfoKHR;

typedef void*(WINAPI* PFN_vkGetInstanceProcAddr)(void* instance, const char* name);
typedef int(WINAPI* PFN_vkCreateWin32SurfaceKHR)(void* instance, const VkWin32SurfaceCreateInfoKHR* info,
                                                 const void* allocator, u64* surface);

void* backend_vk_loader(void) {
  void* library = plat_dl_open("vulkan-1.dll");
  return library ? plat_dl_sym(library, "vkGetInstanceProcAddr") : NULL;
}

const char* const* backend_vk_extensions(u32* count) {
  static const char* const names[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
  *count = ARRAY_LEN(names);
  return names;
}

int backend_vk_surface(void* instance, u64* surface) {
  VkWin32SurfaceCreateInfoKHR info = { .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                       .hinstance = GetModuleHandle(NULL),
                                       .hwnd = g_window };
  PFN_vkGetInstanceProcAddr get = backend_vk_loader();
  PFN_vkCreateWin32SurfaceKHR create = get ? get(instance, "vkCreateWin32SurfaceKHR") : NULL;
  if (create && !create(instance, &info, NULL, surface))
    return 1;
  LOG("vulkan_native: no Vulkan surface on the window\n");
  return 0;
}

/* it's the same window until the game closes */
u32 backend_window_generation(void) {
  return 1;
}

/* the part that nothing covers */
void backend_window_safe(int* x, int* y, int* width, int* height) {
  *x = *y = 0;
  backend_window_size(width, height);
}

int backend_window_shown(void) {
  return g_window && !IsIconic(g_window);
}
#endif
