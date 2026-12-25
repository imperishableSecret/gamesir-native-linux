// SPDX-License-Identifier: GPL-2.0-only
/* USB DualSense Edge report layout for stock hid-playstation and SDL HIDAPI.
 * See README for format references. All features describe the virtual device.
 */
#include <errno.h>
#include <string.h>
#include "bridge.h"

static void le16(gs_u8 *p, int x)
{
	p[0] = x;
	p[1] = (gs_u16)x >> 8;
}

static void le32(gs_u8 *p, gs_u32 x)
{
	le16(p, x & 0xffff);
	le16(p + 2, x >> 16);
}

void edge_create(struct uhid_event *out)
{
	/* Gamepad application, vendor-defined byte reports, counts exclude ID. */
	static const gs_u8 desc[] = {
		0x05, 1, 0x09, 5, 0xa1, 1, 0x06, 0, 0xff,
		0x15, 0, 0x26, 0xff, 0, 0x75, 8,
		0x85, 1, 0x09, 1, 0x95, 63, 0x81, 2,
		0x85, 2, 0x09, 2, 0x95, 62, 0x91, 2,
		0x85, 5, 0x09, 5, 0x95, 40, 0xb1, 2,
		0x85, 9, 0x09, 9, 0x95, 19, 0xb1, 2,
		0x85, 32, 0x09, 32, 0x95, 63, 0xb1, 2, 0xc0
	};
	struct uhid_create2_req *c = &out->u.create2;
	memset(out, 0, sizeof(*out));
	out->type = UHID_CREATE2;
	c->bus = BUS_USB;
	c->vendor = 0x054c;
	c->product = 0x0df2;
	c->version = 1;
	strcpy((char *)c->name, "GameSir G7 Pro (virtual Edge)");
	strcpy((char *)c->phys, "gs-user/input0");
	strcpy((char *)c->uniq, "02:47:53:55:53:01");
	c->rd_size = sizeof(desc);
	memcpy(c->rd_data, desc, sizeof(desc));
}

static unsigned int feature(gs_u8 *p, unsigned int id)
{
	p[0] = id;
	switch (id) {
	case 5:
		/* 700 dps per 10000 counts, 8192 counts/g, identity axes.
		 * Experimental scale from upstream's 109c tests. */
		for (unsigned int i = 0; i < 3; i++) {
			le16(p + 7 + i * 4, 10000);
			le16(p + 9 + i * 4, -10000);
			le16(p + 23 + i * 4, 8192);
			le16(p + 25 + i * 4, -8192);
		}
		le16(p + 19, 700);
		le16(p + 21, 700);
		return 41;
	case 9:
		memcpy(p + 1, (gs_u8[]){1, 0x53, 0x55, 0x53, 0x47, 2}, 6);
		return 20;
	case 32:
		return 64;
	default:
		return 0;
	}
}

void edge_report(struct session *s, gs_u64 now, struct uhid_event *out)
{
	static const gs_u8 hat[16] = {8, 0, 4, 8, 6, 7, 5, 8, 2, 1, 3, 8, 8, 8, 8, 8};
	const struct gs_frame *f = &s->pad, *imu = &s->imu;
	unsigned int b = f->buttons, ex = imu->extras[0];
	gs_u8 *p = out->u.input2.data;
	memset(out, 0, sizeof(*out));
	out->type = UHID_INPUT2;
	out->u.input2.size = 64;
	p[0] = 1;
	for (int i = 0; i < 4; i++)
		p[1 + i] = ((i % 2 ? -1 - f->sticks[i] : f->sticks[i]) + 32768) >> 8;
	p[5] = f->triggers[0] >> 2;
	p[6] = f->triggers[1] >> 2;
	p[7] = ++s->reports;
	p[8] = hat[(b >> 8) & 15] | ((b & 0x30) << 1) | ((b & 0x40) >> 2) | (b & 0x80);
	p[9] = ((b >> 12) & 3) | (p[5] ? 4 : 0) | (p[6] ? 8 : 0) |
	       ((b & 8) << 1) | ((b & 4) << 3) | ((b >> 8) & 0xc0);
	/* L4/R4 -> Fn pair, L5/R5 -> back pair, Share -> touchpad click. */
	p[10] = s->guide | (ex & 2) | ((ex & 0x18) << 1) | ((imu->extras[1] & 3) << 6);
	le32(p + 12, s->reports);
	for (int i = 0; i < 3; i++) {
		le16(p + 16 + i * 2, imu->gyro[i]);
		le16(p + 22 + i * 2, imu->accel[i]);
	}
	le32(p + 28, now * 3); /* 3 MHz virtual sensor clock */
	p[33] = p[37] = 0x80; /* No touch contacts. */
	p[53] = imu->battery <= 100 ? (imu->charging == 1 ? 16 : 0) + imu->battery / 10 : 0xf0;
	p[54] = 8;
}

bool edge_event(struct session *s, const struct uhid_event *in, gs_u64 now,
                struct uhid_event *out)
{
	const struct uhid_output_req *o = &in->u.output;
	struct uhid_get_report_reply_req *reply = &out->u.get_report_reply;
	memset(out, 0, sizeof(*out));
	switch (in->type) {
	case UHID_GET_REPORT:
		out->type = UHID_GET_REPORT_REPLY;
		reply->id = in->u.get_report.id;
		if (in->u.get_report.rtype == UHID_FEATURE_REPORT)
			reply->size = feature(reply->data, in->u.get_report.rnum);
		if (!reply->size)
			reply->err = EOPNOTSUPP;
		return true;
	case UHID_SET_REPORT:
		out->type = UHID_SET_REPORT_REPLY;
		out->u.set_report_reply.id = in->u.set_report.id;
		out->u.set_report_reply.err = EOPNOTSUPP;
		return true;
	case UHID_OUTPUT:
		/* Never forward arbitrary output or feature writes to the receiver. */
		if (s->rumble && o->rtype == UHID_OUTPUT_REPORT && o->size >= 5 &&
		    o->size <= 64 && o->data[0] == 2 &&
		    ((o->data[1] & 1) || (o->size >= 40 && (o->data[39] & 4)))) {
			if (!gs_runtime_rumble(&s->rt, o->data[4] * 257, o->data[3] * 257, now / 1000))
				s->rumble_until = now + 1000000;
		}
		break;
	case UHID_CLOSE:
		if (s->rumble)
			gs_runtime_rumble(&s->rt, 0, 0, now / 1000);
		s->rumble_until = 0;
		break;
	}
	return false;
}
