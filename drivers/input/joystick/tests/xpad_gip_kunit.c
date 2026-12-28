// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * KUnit tests for Xbox One GIP framing, reassembly, and metadata parsing
 */

#include <kunit/test.h>
#include <linux/errno.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <linux/uuid.h>

#include "../xpad-gip.h"

MODULE_IMPORT_NS("EXPORTED_FOR_KUNIT_TESTING");

static void xpad_gip_test_framing(struct kunit *test)
{
	static const u8 stream[] = {
		GIP_CMD_STATUS, GIP_OPT_INTERNAL, 0x01, 0x81, 0x00, 0x55,
		GIP_CMD_IDENTIFY,
		GIP_OPT_FRAGMENT | GIP_OPT_INIT_FRAG | GIP_OPT_INTERNAL,
		0x02, 0x02, 0x43, 0xaa, 0xbb,
		GIP_CMD_ANNOUNCE, GIP_OPT_INTERNAL, 0x03, 0x00,
	};
	static const u8 truncated[] = { GIP_CMD_INPUT, 0x00, 0x01, 0x10, 0x00 };
	static const u8 bad_varint[] = {
		GIP_CMD_STATUS, GIP_OPT_INTERNAL, 0x01,
		0x80, 0x80, 0x80, 0x80, 0x00,
	};
	struct xpad_gip_frame frame;
	size_t pos = 0;

	/* Overlong varint length = 1 */
	KUNIT_ASSERT_EQ(test,
			xpad_gip_next_frame(stream, sizeof(stream), &pos, &frame),
			1);
	KUNIT_EXPECT_EQ(test, frame.msg_type, (u8)GIP_CMD_STATUS);
	KUNIT_EXPECT_EQ(test, frame.payload_len, (size_t)1);
	KUNIT_EXPECT_EQ(test, frame.payload[0], (u8)0x55);

	/* Fragmented header with TLO = 67 */
	KUNIT_ASSERT_EQ(test,
			xpad_gip_next_frame(stream, sizeof(stream), &pos, &frame),
			1);
	KUNIT_EXPECT_EQ(test, frame.msg_type, (u8)GIP_CMD_IDENTIFY);
	KUNIT_EXPECT_EQ(test, frame.tlo, 67U);
	KUNIT_EXPECT_EQ(test, frame.payload_len, (size_t)2);

	/* Zero-byte payload */
	KUNIT_ASSERT_EQ(test,
			xpad_gip_next_frame(stream, sizeof(stream), &pos, &frame),
			1);
	KUNIT_EXPECT_EQ(test, frame.payload_len, (size_t)0);
	KUNIT_EXPECT_NULL(test, frame.payload);
	KUNIT_EXPECT_EQ(test,
			xpad_gip_next_frame(stream, sizeof(stream), &pos, &frame),
			0);

	pos = 0;
	KUNIT_EXPECT_EQ(test,
			xpad_gip_next_frame(truncated, sizeof(truncated),
					    &pos, &frame), -EINVAL);

	pos = 0;
	KUNIT_EXPECT_EQ(test,
			xpad_gip_next_frame(bad_varint, sizeof(bad_varint),
					    &pos, &frame), -EINVAL);
}

static void xpad_gip_test_reassemble(struct kunit *test)
{
	static const u8 c1[] = { 0x11, 0x22, 0x33 };
	static const u8 c2[] = { 0x44, 0x55 };
	static const u8 expected[] = { 0x11, 0x22, 0x33, 0x44, 0x55 };
	struct xpad_gip_rx_frag frag = {};
	struct xpad_gip_frame frame = {};
	struct xpad_gip_ack ack = {};
	u32 completed_len = 0;

	frag.buf = kunit_kzalloc(test, GIP_MAX_RX_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, frag.buf);

	frame.msg_type = GIP_CMD_IDENTIFY;
	frame.flags = GIP_OPT_FRAGMENT | GIP_OPT_INIT_FRAG | GIP_OPT_INTERNAL;
	frame.seq = 0x05;
	frame.tlo = 5;
	frame.payload = c1;
	frame.payload_len = sizeof(c1);

	KUNIT_EXPECT_FALSE(test,
			   xpad_gip_reassemble_fragment(&frag, &frame, &ack,
							&completed_len));
	KUNIT_EXPECT_TRUE(test, ack.send);
	KUNIT_EXPECT_EQ(test, ack.offset, 3U);
	KUNIT_EXPECT_EQ(test, ack.remaining, (u16)2);

	/* Out-of-order chunk triggers recovery ACK */
	frame.flags = GIP_OPT_FRAGMENT | GIP_OPT_INTERNAL;
	frame.tlo = 1;
	frame.payload = c2;
	frame.payload_len = sizeof(c2);
	KUNIT_EXPECT_FALSE(test,
			   xpad_gip_reassemble_fragment(&frag, &frame, &ack,
							&completed_len));
	KUNIT_EXPECT_TRUE(test, ack.send);
	KUNIT_EXPECT_EQ(test, ack.offset, 3U);

	/* Zero-length continuation polls for current offset ACK */
	frame.tlo = 3;
	frame.payload = NULL;
	frame.payload_len = 0;
	KUNIT_EXPECT_FALSE(test,
			   xpad_gip_reassemble_fragment(&frag, &frame, &ack,
							&completed_len));
	KUNIT_EXPECT_TRUE(test, ack.send);
	KUNIT_EXPECT_EQ(test, ack.offset, 3U);
	KUNIT_EXPECT_EQ(test, ack.remaining, (u16)2);

	/* Final chunk completes reassembly */
	frame.tlo = 3;
	frame.payload = c2;
	frame.payload_len = sizeof(c2);
	KUNIT_ASSERT_TRUE(test,
			  xpad_gip_reassemble_fragment(&frag, &frame, &ack,
						       &completed_len));
	KUNIT_EXPECT_EQ(test, completed_len, 5U);
	KUNIT_EXPECT_EQ(test, ack.remaining, (u16)0);
	KUNIT_EXPECT_MEMEQ(test, frag.buf, expected, sizeof(expected));

	/* Single-fragment INIT_FRAG completes immediately */
	frame.flags = GIP_OPT_FRAGMENT | GIP_OPT_INIT_FRAG | GIP_OPT_INTERNAL;
	frame.seq = 0x06;
	frame.tlo = sizeof(c1);
	frame.payload = c1;
	frame.payload_len = sizeof(c1);
	KUNIT_ASSERT_TRUE(test,
			  xpad_gip_reassemble_fragment(&frag, &frame, &ack,
						       &completed_len));
	KUNIT_EXPECT_EQ(test, completed_len, (u32)sizeof(c1));
	KUNIT_EXPECT_TRUE(test, ack.send);
	KUNIT_EXPECT_EQ(test, ack.remaining, (u16)0);
	KUNIT_EXPECT_MEMEQ(test, frag.buf, c1, sizeof(c1));

	/* Oversized INIT_FRAG is rejected and clears stale ack.send */
	frame.tlo = GIP_MAX_RX_SIZE + 1;
	frame.payload = c1;
	frame.payload_len = sizeof(c1);
	KUNIT_EXPECT_FALSE(test,
			   xpad_gip_reassemble_fragment(&frag, &frame, &ack,
							&completed_len));
	KUNIT_EXPECT_FALSE(test, ack.send);
}

static size_t build_test_metadata(u8 *buf, size_t intf_off,
				  size_t trailing_size,
				  bool with_share, bool with_dli)
{
	static const guid_t share_guid =
		GUID_INIT(0xecddd2fe, 0xd387, 0x4294,
			  0xbd, 0x96, 0x1a, 0x71, 0x2e, 0x3d, 0xc7, 0x7d);
	static const guid_t dli_guid =
		GUID_INIT(0x87f2e56b, 0xc3bb, 0x49b1,
			  0x82, 0x65, 0xff, 0xff, 0xf3, 0x77, 0x99, 0xee);
	size_t dev_off = 16;
	u8 count = (with_share ? 1 : 0) + (with_dli ? 1 : 0);
	size_t dev_size = intf_off + (count ? 1 + count * sizeof(guid_t) : 0);
	size_t total_size = dev_off + dev_size + trailing_size;
	size_t cur = dev_off + intf_off;

	memset(buf, 0, total_size);
	put_unaligned_le16(dev_off, buf + 0);
	put_unaligned_le16(total_size, buf + 14);
	put_unaligned_le16(dev_size, buf + dev_off + 0);
	put_unaligned_le16(count ? intf_off : 0, buf + dev_off + 12);

	if (count) {
		buf[cur++] = count;
		if (with_share) {
			export_guid(buf + cur, &share_guid);
			cur += sizeof(guid_t);
		}
		if (with_dli)
			export_guid(buf + cur, &dli_guid);
	}

	return total_size;
}

static void xpad_gip_test_metadata(struct kunit *test)
{
	u8 buf[128];
	struct xpad_gip_meta info;
	size_t len;

	len = build_test_metadata(buf, 16, 0, true, true);
	KUNIT_ASSERT_TRUE(test, xpad_gip_parse_metadata(buf, len, &info));
	KUNIT_EXPECT_TRUE(test, info.has_share);
	KUNIT_EXPECT_TRUE(test, info.has_dli);

	/* v1.0 14-byte DeviceMetadata header followed by MessageMetadata */
	len = build_test_metadata(buf, 14, 16, true, false);
	KUNIT_ASSERT_TRUE(test, xpad_gip_parse_metadata(buf, len, &info));
	KUNIT_EXPECT_TRUE(test, info.has_share);
	KUNIT_EXPECT_FALSE(test, info.has_dli);

	len = build_test_metadata(buf, 16, 0, false, false);
	KUNIT_ASSERT_TRUE(test, xpad_gip_parse_metadata(buf, len, &info));
	KUNIT_EXPECT_FALSE(test, info.has_share);
	KUNIT_EXPECT_FALSE(test, info.has_dli);

	len = build_test_metadata(buf, 16, 0, true, true);
	KUNIT_EXPECT_FALSE(test, xpad_gip_parse_metadata(buf, len - 1, &info));

	/* Header size smaller than MetadataHeader */
	put_unaligned_le16(8, buf + 0);
	KUNIT_EXPECT_FALSE(test, xpad_gip_parse_metadata(buf, len, &info));

	/* interfaces_off inside DeviceMetadata fixed header */
	len = build_test_metadata(buf, 16, 0, true, false);
	put_unaligned_le16(12, buf + 16 + 12);
	KUNIT_EXPECT_FALSE(test, xpad_gip_parse_metadata(buf, len, &info));

	/* GUID count extends past DeviceMetadata */
	len = build_test_metadata(buf, 16, 0, true, false);
	buf[16 + 16] = 2;
	KUNIT_EXPECT_FALSE(test, xpad_gip_parse_metadata(buf, len, &info));
}

static struct kunit_case xpad_gip_test_cases[] = {
	KUNIT_CASE(xpad_gip_test_framing),
	KUNIT_CASE(xpad_gip_test_reassemble),
	KUNIT_CASE(xpad_gip_test_metadata),
	{}
};

static struct kunit_suite xpad_gip_test_suite = {
	.name = "xpad_gip",
	.test_cases = xpad_gip_test_cases,
};

kunit_test_suite(xpad_gip_test_suite);

MODULE_DESCRIPTION("KUnit tests for xpad Xbox One GIP metadata helpers");
MODULE_LICENSE("GPL");
