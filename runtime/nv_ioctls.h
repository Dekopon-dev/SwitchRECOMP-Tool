/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* ioctls of the nvidia driver as nvdrv forwards them. names and layouts follow nvidia's nvmap/nvhost/nvgpu
   uapi headers, as listed on the switchbrew wiki and in libnx (nvidia/ioctl.h) */
#ifndef SWR_NV_IOCTLS_H
#define SWR_NV_IOCTLS_H
#include "cpu.h"

/* an ioctl word is the linux one: number, type, argument size, direction */
#define NV_IOC_NR(cmd) ((cmd) & 0xFF)
#define NV_IOC_TYPE(cmd) (((cmd) >> 8) & 0xFF)
#define NV_IOC_SIZE(cmd) (((cmd) >> 16) & 0x3FFF)
#define NV_IOC_DIR(cmd) ((cmd) >> 30)
#define NV_IOC_READ_WRITE 3

enum { /* NvError, what every ioctl answers next to its data */
  NvError_Success = 0,
  NvError_NotImplemented = 1,
  NvError_Timeout = 5,
  NvError_InsufficientMemory = 6,
  NvError_InvalidState = 8,
};

/* ------------------------------------------------------------ /dev/nvmap */
enum {
  NVMAP_IOC_CREATE = 0x01,
  NVMAP_IOC_FROM_ID = 0x03,
  NVMAP_IOC_ALLOC = 0x04,
  NVMAP_IOC_FREE = 0x05,
  NVMAP_IOC_PARAM = 0x09,
  NVMAP_IOC_GET_ID = 0x0E,
};

enum { /* nvmap_param_args.param */
  NvMapParam_Size = 1,
  NvMapParam_Alignment = 2,
  NvMapParam_Base = 3,
  NvMapParam_Heap = 4,
  NvMapParam_Kind = 5,
  NvMapParam_Compression = 6,
};

#define NVMAP_HEAP_CARVEOUT_GENERIC 0x40000000u

typedef struct {
  u32 size;
  u32 handle; /* out */
} nvmap_create_args;

typedef struct {
  u32 id;
  u32 handle; /* out */
} nvmap_from_id_args;

typedef struct {
  u32 handle;
  u32 heapmask;
  u32 flags;
  u32 align;
  u8 kind;
  u8 pad[7];
  u64 addr;
} nvmap_alloc_args;

typedef struct {
  u32 handle;
  u32 pad;
  u64 address; /* out, all three */
  u32 size;
  u32 flags;
} nvmap_free_args;

typedef struct {
  u32 handle;
  u32 param;
  u32 result; /* out */
} nvmap_param_args;

typedef struct {
  u32 id; /* out */
  u32 handle;
} nvmap_get_id_args;

/* ------------------------------------------------------------ /dev/nvhost-ctrl */
enum {
  NVHOST_IOCTL_CTRL_SYNCPT_READ = 0x14,
  NVHOST_IOCTL_CTRL_SYNCPT_INCR = 0x15,
  NVHOST_IOCTL_CTRL_SYNCPT_WAIT = 0x16,
  NVHOST_IOCTL_CTRL_SYNCPT_WAITEX = 0x19,
  NVHOST_IOCTL_CTRL_SYNCPT_READ_MAX = 0x1A,
  NVHOST_IOCTL_CTRL_GET_CONFIG = 0x1B,
  NVHOST_IOCTL_CTRL_SYNCPT_CLEAR_EVENT_WAIT = 0x1C,
  NVHOST_IOCTL_CTRL_SYNCPT_WAIT_EVENT = 0x1D,
  NVHOST_IOCTL_CTRL_SYNCPT_WAIT_EVENT_EX = 0x1E,
  NVHOST_IOCTL_CTRL_SYNCPT_ALLOC_EVENT = 0x1F,
  NVHOST_IOCTL_CTRL_SYNCPT_FREE_EVENT = 0x20,
  NVHOST_IOCTL_CTRL_SYNCPT_FREE_EVENT_BATCH = 0x21,
};

typedef struct {
  u32 id;
  u32 value; /* out */
} nvhost_ctrl_syncpt_read_args;

typedef struct {
  u32 id;
  u32 thresh;
  i32 timeout; /* ms, negative waits forever */
  u32 value; /* out, WAITEX and the event waits only. the event waits get the event slot in here */
} nvhost_ctrl_syncpt_waitex_args;

#define NVHOST_CONFIG_STR_LEN 0x41
typedef struct {
  char domain[NVHOST_CONFIG_STR_LEN];
  char param[NVHOST_CONFIG_STR_LEN];
  char value[0x101]; /* out */
} nvhost_ctrl_get_config_args;

/* what the event waits give back for QueryEvent: slot, syncpoint and a bit that marks it as allocated */
#define NVHOST_EVENT_SLOTS 64
#define NVHOST_EVENT_ALLOCATED 0x10000000u
#define NVHOST_EVENT_VALUE(slot, syncpt) (NVHOST_EVENT_ALLOCATED | (slot) | ((syncpt) << 16))
#define NVHOST_EVENT_KIND(value) (((value) >> 28) & 0xF)

/* ------------------------------------------------------------ /dev/nvhost-as-gpu */
enum {
  NVGPU_AS_IOCTL_BIND_CHANNEL = 0x01,
  NVGPU_AS_IOCTL_ALLOC_SPACE = 0x02,
  NVGPU_AS_IOCTL_FREE_SPACE = 0x03,
  NVGPU_AS_IOCTL_UNMAP_BUFFER = 0x05,
  NVGPU_AS_IOCTL_MAP_BUFFER_EX = 0x06,
  NVGPU_AS_IOCTL_GET_VA_REGIONS = 0x08,
  NVGPU_AS_IOCTL_ALLOC_AS_EX = 0x09,
  NVGPU_AS_IOCTL_REMAP = 0x14,
};

#define NVGPU_AS_ALLOC_SPACE_FLAGS_FIXED_OFFSET 0x1u
#define NVGPU_AS_MAP_BUFFER_FLAGS_FIXED_OFFSET 0x1u
#define NVGPU_AS_MAP_BUFFER_FLAGS_MODIFY 0x100u

typedef struct {
  u32 pages;
  u32 page_size;
  u32 flags;
  u32 pad;
  u64 offset; /* in: the alignment, or the address with FIXED_OFFSET. out: the address */
} nvgpu_as_alloc_space_args;

typedef struct {
  u64 offset;
  u32 pages;
  u32 page_size;
} nvgpu_as_free_space_args;

typedef struct {
  u64 offset;
} nvgpu_as_unmap_buffer_args;

typedef struct {
  u32 flags;
  i32 kind;
  u32 nvmap_handle;
  u32 page_size;
  i64 buffer_offset;
  u64 mapping_size;
  u64 offset; /* in with FIXED_OFFSET, out without it */
} nvgpu_as_map_buffer_ex_args;

typedef struct {
  u64 offset;
  u32 page_size;
  u32 reserved;
  u64 pages;
} nvgpu_as_va_region;

typedef struct {
  u64 buf_addr;
  u32 buf_size;
  u32 reserved;
  nvgpu_as_va_region regions[2]; /* small pages, big pages */
} nvgpu_as_get_va_regions_args;

typedef struct {
  u32 flags;
  i32 as_fd;
  u32 big_page_size;
  u32 reserved;
  u64 va_range_start;
  u64 va_range_end;
  u64 va_range_split;
} nvgpu_as_alloc_as_ex_args;

typedef struct { /* offsets and sizes count big pages */
  u16 flags;
  u16 kind;
  u32 mem_handle;
  u32 mem_offset;
  u32 virt_offset;
  u32 num_pages;
} nvgpu_as_remap_op;

/* ------------------------------------------------------------ /dev/nvhost-ctrl-gpu */
enum {
  NVGPU_GPU_IOCTL_ZCULL_GET_CTX_SIZE = 0x01,
  NVGPU_GPU_IOCTL_ZCULL_GET_INFO = 0x02,
  NVGPU_GPU_IOCTL_ZBC_SET_TABLE = 0x03,
  NVGPU_GPU_IOCTL_ZBC_QUERY_TABLE = 0x04,
  NVGPU_GPU_IOCTL_GET_CHARACTERISTICS = 0x05,
  NVGPU_GPU_IOCTL_GET_TPC_MASKS = 0x06,
  NVGPU_GPU_IOCTL_VSMS_MAPPING = 0x13,
  NVGPU_GPU_IOCTL_ZBC_GET_ACTIVE_SLOT_MASK = 0x14,
  NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD = 0x15,
  NVGPU_GPU_IOCTL_GET_GPU_TIME = 0x1C,
};

typedef struct {
  u32 width_align_pixels;
  u32 height_align_pixels;
  u32 pixel_squares_by_aliquots;
  u32 aliquot_total;
  u32 region_byte_multiplier;
  u32 region_header_size;
  u32 subregion_header_size;
  u32 subregion_width_align_pixels;
  u32 subregion_height_align_pixels;
  u32 subregion_count;
} nvgpu_gpu_zcull_get_info_args;

typedef struct {
  u32 arch;
  u32 impl;
  u32 rev;
  u32 num_gpc;
  u64 L2_cache_size;
  u64 on_board_video_memory_size;
  u32 num_tpc_per_gpc;
  u32 bus_type;
  u32 big_page_size;
  u32 compression_page_size;
  u32 pde_coverage_bit_count;
  u32 available_big_page_sizes;
  u32 gpc_mask;
  u32 sm_arch_sm_version;
  u32 sm_arch_spa_version;
  u32 sm_arch_warp_count;
  u32 gpu_va_bit_count;
  u32 reserved;
  u64 flags;
  u32 twod_class;
  u32 threed_class;
  u32 compute_class;
  u32 gpfifo_class;
  u32 inline_to_memory_class;
  u32 dma_copy_class;
  u32 max_fbps_count;
  u32 fbp_en_mask;
  u32 max_ltc_per_fbp;
  u32 max_lts_per_ltc;
  u32 max_tex_per_tpc;
  u32 max_gpc_count;
  u32 rop_l2_en_mask_0;
  u32 rop_l2_en_mask_1;
  u64 chipname;
  u64 gr_compbit_store_base_hw;
} nvgpu_gpu_characteristics;

typedef struct {
  u64 buf_size;
  u64 buf_addr;
  nvgpu_gpu_characteristics gc; /* out */
} nvgpu_gpu_get_characteristics;

enum { /* engine classes, names from nvidia's open-gpu-doc (cl902d.h, clb197.h, clb1c0.h...) */
  FERMI_TWOD_A = 0x902D,
  KEPLER_INLINE_TO_MEMORY_B = 0xA140,
  MAXWELL_CHANNEL_GPFIFO_A = 0xB06F,
  MAXWELL_DMA_COPY_A = 0xB0B5,
  MAXWELL_B = 0xB197,
  MAXWELL_COMPUTE_B = 0xB1C0,
};

#define NVGPU_GPU_ARCH_GM200 0x120
#define NVGPU_GPU_IMPL_GM20B 0xB
#define NVGPU_GPU_REV_A1 0xA1
#define NVGPU_GPU_BUS_TYPE_AXI 0x20

typedef struct {
  u32 mask_buf_size;
  u32 reserved;
  u64 mask_buf_addr;
  u32 tpc_mask; /* out */
} nvgpu_gpu_get_tpc_masks_args;

typedef struct {
  u8 gpc_index;
  u8 tpc_index;
} nvgpu_gpu_vsms_mapping_entry;

typedef struct {
  u32 slot;
  u32 mask;
} nvgpu_gpu_zbc_slot_mask;

/* ------------------------------------------------------------ /dev/nvhost-gpu */
enum {
  NVGPU_IOCTL_CHANNEL_SET_NVMAP_FD = 0x01,
  NVGPU_IOCTL_CHANNEL_SET_TIMEOUT = 0x03,
  NVGPU_IOCTL_CHANNEL_SUBMIT_GPFIFO = 0x08,
  NVGPU_IOCTL_CHANNEL_ALLOC_OBJ_CTX = 0x09,
  NVGPU_IOCTL_CHANNEL_FREE_OBJ_CTX = 0x0A,
  NVGPU_IOCTL_CHANNEL_ZCULL_BIND = 0x0B,
  NVGPU_IOCTL_CHANNEL_SET_ERROR_NOTIFIER = 0x0C,
  NVGPU_IOCTL_CHANNEL_SET_PRIORITY = 0x0D,
  NVGPU_IOCTL_CHANNEL_SET_USER_DATA = 0x14,
  NVGPU_IOCTL_CHANNEL_GET_USER_DATA = 0x15,
  NVGPU_IOCTL_CHANNEL_GET_ERROR_INFO = 0x16,
  NVGPU_IOCTL_CHANNEL_GET_ERROR_NOTIFICATION = 0x17,
  NVGPU_IOCTL_CHANNEL_ALLOC_GPFIFO_EX2 = 0x1A,
  NVGPU_IOCTL_CHANNEL_SUBMIT_GPFIFO2 = 0x1B,
  NVGPU_IOCTL_CHANNEL_SET_TIMESLICE = 0x1D,
};

#define NVGPU_SUBMIT_GPFIFO_FLAGS_FENCE_WAIT (1u << 0)
#define NVGPU_SUBMIT_GPFIFO_FLAGS_FENCE_GET (1u << 1)
#define NVGPU_SUBMIT_GPFIFO_FLAGS_INCREMENT_VALUE (1u << 8)
#define SYNCPT_INVALID 0xFFFFFFFFu

typedef struct {
  u32 id;
  u32 value;
} nvgpu_fence;

typedef struct {
  u64 gpfifo;
  u32 num_entries;
  u32 flags;
  nvgpu_fence fence; /* in with FENCE_WAIT, out always */
  u64 entries[]; /* SUBMIT_GPFIFO only, SUBMIT_GPFIFO2 has them in the second buffer */
} nvgpu_submit_gpfifo_args;

typedef struct {
  u32 class_num;
  u32 flags;
  u64 obj_id; /* out */
} nvgpu_alloc_obj_ctx_args;

typedef struct {
  u32 num_entries;
  u32 num_jobs;
  u32 flags;
  nvgpu_fence fence_out;
  u32 reserved;
  nvgpu_fence fence_mesa; /* out. mesa takes its fence from here, given one in fence_out it reuses pushbuffers
                             the gpu hasn't read yet */
} nvgpu_alloc_gpfifo_ex2_args;

/* ------------------------------------------------------------ host1x channels (nvdec, vic) */
#define NVHOST_IOCTL_TYPE 0x00
#define NVGPU_IOCTL_CHANNEL_TYPE 0x48

enum {
  NVHOST_IOCTL_CHANNEL_SUBMIT = 0x01,
  NVHOST_IOCTL_CHANNEL_GET_SYNCPOINT = 0x02,
  NVHOST_IOCTL_CHANNEL_GET_WAITBASE = 0x03,
  NVHOST_IOCTL_CHANNEL_SET_SUBMIT_TIMEOUT = 0x07,
  NVHOST_IOCTL_CHANNEL_MAP_CMD_BUFFER = 0x09,
  NVHOST_IOCTL_CHANNEL_UNMAP_CMD_BUFFER = 0x0A,
};

typedef struct { /* followed by the arrays it counts, in this order, plus one relocation shift per relocation
                  */
  u32 num_cmdbufs;
  u32 num_relocs;
  u32 num_syncpt_incrs;
  u32 num_fences;
} nvhost_submit_args;

typedef struct {
  u32 mem;
  u32 offset;
  u32 words;
} nvhost_cmdbuf;

typedef struct {
  u32 cmdbuf_mem;
  u32 cmdbuf_offset;
  u32 target;
  u32 target_offset;
} nvhost_reloc;

typedef struct {
  u32 shift;
} nvhost_reloc_shift;

typedef struct {
  u32 syncpt_id;
  u32 syncpt_incrs;
  u32 waitbase_id;
  u32 next;
  u32 prev;
} nvhost_syncpt_incr;

typedef struct {
  u32 module_id;
  u32 value; /* out */
} nvhost_get_param_args;

typedef struct {
  u32 handle;
  u32 iova; /* out */
} nvhost_map_cmd_buffer_entry;

typedef struct {
  u32 num_maps;
  u32 reserved;
  u8 is_compressed;
  u8 pad[3];
  nvhost_map_cmd_buffer_entry maps[];
} nvhost_map_cmd_buffer_args;

#endif
