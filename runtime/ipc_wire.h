/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* the ipc message format: HIPC outside, CMIF or TIPC inside. field names from the switchbrew IPC_Marshalling
   page, message types from libnx cmif.h and tipc.h. address_32 = the address bits from 32 up, and so on */
#ifndef SWR_IPC_WIRE_H
#define SWR_IPC_WIRE_H

#define IPC_MESSAGE_SIZE 0x100
#define IPC_DATA_ALIGN 16

enum {
  CMIF_COMMAND_CLOSE = 2,
  CMIF_COMMAND_REQUEST = 4,
  CMIF_COMMAND_CONTROL = 5,
  CMIF_COMMAND_REQUEST_WITH_CONTEXT = 6,
  CMIF_COMMAND_CONTROL_WITH_CONTEXT = 7,
  TIPC_COMMAND_CLOSE = 15,
  TIPC_COMMAND_REQUEST = 16, /* + the command id */
};

/* commands of a control message */
enum {
  CONTROL_CONVERT_CURRENT_OBJECT_TO_DOMAIN = 0,
  CONTROL_COPY_FROM_CURRENT_DOMAIN = 1,
  CONTROL_CLONE_CURRENT_OBJECT = 2,
  CONTROL_QUERY_POINTER_BUFFER_SIZE = 3,
  CONTROL_CLONE_CURRENT_OBJECT_EX = 4,
};

typedef struct {
  u32 tag : 16, pointer_count : 4, send_count : 4, receive_count : 4, exchange_count : 4;
  u32 raw_count : 10, receive_list_count : 4, reserved : 6, receive_list_offset : 11, special_count : 1;
} HipcHeader;

typedef struct {
  u32 pid : 1, copy_handle_count : 4, move_handle_count : 4, reserved : 23;
} HipcSpecialHeader;

/* X descriptor */
typedef struct {
  u32 index : 6, address_36 : 3, index_6 : 3, address_32 : 4, size : 16;
  u32 address_0;
} HipcPointerDescriptor;

/* A, B and W descriptors */
typedef struct {
  u32 size_0;
  u32 address_0;
  u32 transfer_attribute : 2, address_36 : 3, reserved : 19, size_32 : 4, address_32 : 4;
} HipcMapDescriptor;

/* C descriptor */
typedef struct {
  u32 address_0;
  u32 address_32 : 16, size : 16;
} HipcReceiveListEntry;

/* receive_list_count: 0 none, 1 the data goes inline, 2 one entry, 3 and up count - 2 entries */
enum {
  HIPC_RECEIVE_LIST_INLINE = 1,
  HIPC_RECEIVE_LIST_SINGLE = 2,
  HIPC_RECEIVE_LIST_COUNT_OFFSET = 2
};

#define CMIF_OUT_HEADER_MAGIC 0x4F434653u /* "SFCO" */

typedef struct {
  u32 magic, version, command_id, token;
} CmifInHeader;

typedef struct {
  u32 magic, version, result, token;
} CmifOutHeader;

enum {
  CMIF_DOMAIN_REQUEST_SEND_MESSAGE = 1,
  CMIF_DOMAIN_REQUEST_CLOSE = 2
};

typedef struct {
  u8 type, num_in_objects;
  u16 data_size;
  u32 object_id, padding, token;
} CmifDomainInHeader;

typedef struct {
  u32 num_out_objects, padding[3];
} CmifDomainOutHeader;

#endif
