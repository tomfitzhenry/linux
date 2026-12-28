/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Microsoft Xbox GIP definitions shared between xpad and KUnit tests
 */
#ifndef _XPAD_GIP_H
#define _XPAD_GIP_H

#include <linux/types.h>

#define GIP_CMD_ACK		0x01
#define GIP_CMD_ANNOUNCE	0x02
#define GIP_CMD_STATUS		0x03
#define GIP_CMD_IDENTIFY	0x04
#define GIP_CMD_POWER		0x05
#define GIP_CMD_AUTHENTICATE	0x06
#define GIP_CMD_VIRTUAL_KEY	0x07
#define GIP_CMD_RUMBLE		0x09
#define GIP_CMD_LED		0x0a
#define GIP_CMD_FIRMWARE	0x0c
#define GIP_CMD_INPUT		0x20

#define GIP_SEQ0		0x00

#define GIP_OPT_CLIENT_MASK	0x07
#define GIP_OPT_ACK		0x10
#define GIP_OPT_INTERNAL	0x20
#define GIP_OPT_INIT_FRAG	0x40
#define GIP_OPT_FRAGMENT	0x80

#define GIP_HDR_LEN		4
#define GIP_ACK_PKT_LEN		13
#define GIP_MAX_RX_SIZE		4096

/* [MS-GIPUSB] section 2.2.10 (Message Header) */
struct xpad_gip_frame {
	u8 msg_type;
	u8 flags;
	u8 seq;
	u32 tlo;
	const u8 *payload;
	size_t payload_len;
};

/* [MS-GIPUSB] section 2.2.2 (DeviceMetadata) */
struct xpad_gip_meta {
	bool has_share;
	bool has_dli;
};

/* [MS-GIPUSB] section 3.1.5.2 (Reliable Large Message Transmission ACK) */
struct xpad_gip_ack {
	bool send;
	u8 seq;
	u8 msg_type;
	u8 flags;
	u32 offset;
	u16 remaining;
};

/* [MS-GIPUSB] section 3.1.5.2 (Reliable Large Message Transmission) */
struct xpad_gip_rx_frag {
	bool active;
	u8 msg_type;
	u8 flags;
	u8 seq;
	u32 total_len;
	u32 received;
	u8 *buf;
};

#if IS_ENABLED(CONFIG_KUNIT)
int xpad_gip_next_frame(const u8 *buf, size_t len, size_t *pos,
			struct xpad_gip_frame *frame);
bool xpad_gip_reassemble_fragment(struct xpad_gip_rx_frag *frag,
				  const struct xpad_gip_frame *frame,
				  struct xpad_gip_ack *ack,
				  u32 *completed_len);
bool xpad_gip_parse_metadata(const u8 *meta, size_t len,
			     struct xpad_gip_meta *info);
#endif

#endif /* _XPAD_GIP_H */
