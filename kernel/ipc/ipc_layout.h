/*
 * Channel-call core: the table layouts, limits and message offsets that the
 * assembler core (kernel/ipc/ipc_call.asm) and its C callers share.
 *
 * This file is the one source.  The build turns every `#define IPC_*`
 * line below into an assembler equate in the generated kos_abi.inc, which
 * kernel/ipc/ipc_call.inc includes; kernel/ipc/ipc_core.h includes this
 * header and checks each C structure's size and field offsets against it.
 * Keep the lines in the form `#define NAME value` (decimal or 0x hex, an
 * optional `u`), one per line, with no expressions: the generator reads
 * them literally.  The meaning of each field is stated in ipc_call.inc
 * (the dispatcher's view) and ipc_core.h (the C structures).
 */
#ifndef KONAOS_IPC_LAYOUT_H
#define KONAOS_IPC_LAYOUT_H

/* ---- buffer word (IY) and caller identity (A at provider entry) ---- */
#define IPC_BUF_MAX          0x1000u
#define IPC_BUF_LENGTH_MASK  0x1FFFu
#define IPC_DIR_IN           1u
#define IPC_DIR_OUT          2u
#define IPC_DIR_INOUT        3u
#define IPC_CALLER_PROVIDER  0x80u

/* ---- channel table: IPC_CH_ROWS rows of IPC_CH_SIZE bytes ---- */
#define IPC_CH_ROWS          24u
#define IPC_CH_SIZE          4u
#define IPC_CH_TAG           0u
#define IPC_CH_OWNER         1u
#define IPC_CH_ENDPOINT      2u
#define IPC_CH_OBJECT        3u
#define IPC_CH_ROW_MASK      0x1Fu
#define IPC_CH_GEN_SHIFT     5u
#define IPC_CH_ENDPOINT_MASK 0x0Fu
#define IPC_CH_EXCLUSIVE     0x80u
#define IPC_CH_FREE          0xFFu

/* ---- endpoint table: IPC_EP_ROWS rows of IPC_EP_SIZE bytes ---- */
#define IPC_EP_ROWS          16u
#define IPC_EP_SIZE          8u
#define IPC_EP_CODE3         0u
#define IPC_EP_CODE4         1u
#define IPC_EP_DATA5         2u
#define IPC_EP_DATA6         3u
#define IPC_EP_ENTRY         4u
#define IPC_EP_FLAGS         6u
#define IPC_EP_BUSY          7u
#define IPC_EP_REENTRANT_BIT 0u
/* The ROMFS FILE endpoint's row: above every host driver number. */
#define IPC_EP_ROMFS         15u

/* ---- requests: one slot per nesting level; a slot image is its first
 * IPC_SLOT_IMAGE bytes ---- */
#define IPC_MAX_DEPTH        4u
#define IPC_SLOT_SIZE        8u
#define IPC_SLOT_ADDR        0u
#define IPC_SLOT_LENGTH      2u
#define IPC_SLOT_DIR         4u
#define IPC_SLOT_PAGE0       5u
#define IPC_SLOT_PAGE1       6u
#define IPC_SLOT_IMAGE       7u

/* ---- the C message of one nucleus call (struct kos_ipc_msg) ---- */
#define IPC_MSG_OP           0u
#define IPC_MSG_OBJECT       1u
#define IPC_MSG_DE           2u
#define IPC_MSG_HL           4u
#define IPC_MSG_BUFFER       6u
#define IPC_MSG_WORD         8u
#define IPC_MSG_REPLY_DE     10u
#define IPC_MSG_REPLY_BC     12u
#define IPC_MSG_SIZE         14u

#endif
