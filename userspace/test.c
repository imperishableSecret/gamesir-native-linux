// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "bridge.h"
#include "capture.h"

static const struct gs_boot_device white = {
	.vid = 0x3537, .pid = 0x1004, .port = 7, .instance = 8,
	.configuration = 1, .interface_class = 255, .subclass = 0x47, .protocol = 0xd0,
	.in_ep = 0x82, .out_ep = 2, .in_type = 3, .out_type = 3,
	.in_size = 64, .out_size = 64, .in_interval = 2, .out_interval = 4, .exclusive = 1
};

struct recorder {
	unsigned int sent;
	gs_u8 bytes[64];
};

static int record(void *ctx, const gs_u8 *buf, int len)
{
	struct recorder *log = ctx;
	assert(len > 0 && len <= 64);
	if (log->sent < 6) {
		assert(captured_writes[log->sent].len == len);
		assert(!memcmp(captured_writes[log->sent].data, buf, len));
	}
	memcpy(log->bytes, buf, len);
	log->sent++;
	return 0;
}

static int fail(void *ctx, const gs_u8 *buf, int len)
{
	(void)ctx;
	(void)buf;
	(void)len;
	return -EIO;
}

static void guard_tests(void)
{
	struct gs_boot_device d = white;
	assert(candidate(&d, "GameSir-G7 Pro"));
	assert(!candidate(&d, NULL));
	assert(!candidate(&d, "GameSir T4 Kaleid"));
	assert(!candidate(&d, "GameSir-G7 Pro 8K"));
	d.pid = 0x109c;
	assert(candidate(&d, "GameSir-G7 Pro"));
	d.pid = 0x100a;
	assert(!candidate(&d, "GameSir-G7 Pro"));
	d = white;
	d.subclass = 0x5d;
	assert(!candidate(&d, "GameSir-G7 Pro"));
	d = white;
	d.in_size = 32;
	assert(!candidate(&d, "GameSir-G7 Pro"));
	struct session s = {.dev = white, .send = fail};
	s.dev.exclusive = 0;
	assert(start(&s, 1) == -EBUSY);
	s = (struct session){.dev = white, .send = fail};
	assert(!start(&s, 1));
	assert(service(&s, 1) == -EIO);
	assert(!s.active);
	assert(service(&s, 3000001) == -ETIMEDOUT);
}

static void session_tests(void)
{
	struct recorder log = {0};
	struct session s = {.dev = white, .send = record, .transport = &log};
	gs_u8 imu[64] = {16, 0, 0, 60, 224}, pad[36] = {32, 0, 0, 32};
	struct uhid_event input = {0}, out;
	assert(!start(&s, 0));
	for (int i = 0; i < 6; i++) {
		static const int ops[] = {5, 10, 6, 15, 15, 15};
		assert(!service(&s, i * 50000));
		assert(log.bytes[0] == ops[i] && log.bytes[2] == i + 1);
	}
	assert(!service(&s, 300000) && !s.active);
	assert(receive(&s, captured_motion, sizeof(captured_motion), 301000) == GS_IMU);
	assert(!service(&s, 302000) && s.active && log.sent == 6);
	assert(receive(&s, captured_input, sizeof(captured_input), 302001) == GS_PAD_GIP);
	edge_report(&s, 302002, &out);
	assert(out.u.input2.data[53] == 8 && out.u.input2.data[6] == 3);
	assert(out.u.input2.data[16] == 255 && out.u.input2.data[17] == 255);
	assert(!service(&s, 750000) && log.sent == 7 && log.bytes[2] == 7);
	assert(receive(&s, pad, 35, 750100) == -EPROTO);
	pad[7] = 4;
	assert(receive(&s, pad, 36, 750110) == -EPROTO);
	pad[7] = 3;
	pad[6] = 255;
	pad[11] = 128;
	pad[13] = 127;
	pad[5] = 9;
	imu[17] = 0xff;
	imu[18] = 0xfe;
	imu[26] = 32;
	imu[33] = 84;
	imu[32] = 1;
	for (int i = 0; i < 32; i++) {
		pad[4] = (i & 1) << 4;
		imu[57] = ((i >> 1) & 3) << 3;
		imu[58] = i >> 3;
		assert(receive(&s, imu, 64, 751000) == GS_IMU);
		assert(receive(&s, pad, 36, 751001) == GS_PAD_GIP);
		edge_report(&s, 751002, &out);
		const gs_u8 *p = out.u.input2.data;
		assert(out.type == UHID_INPUT2 && out.u.input2.size == 64);
		assert(p[0] == 1 && !p[1] && !p[2] && p[5] == 255);
		assert(p[8] == (1 | ((i & 1) << 5)) && p[10] == (i >> 1) * 16);
		assert(p[16] == 255 && p[17] == 254 && p[25] == 32 && p[53] == 24);
	}
	input.type = UHID_OUTPUT;
	input.u.output.rtype = UHID_OUTPUT_REPORT;
	input.u.output.size = 48;
	input.u.output.data[0] = 2;
	input.u.output.data[1] = 1;
	input.u.output.data[4] = 255;
	assert(!edge_event(&s, &input, 752000, &out) && !s.rt.dirty);
	s.rumble = true;
	assert(!edge_event(&s, &input, 752000, &out));
	assert(!service(&s, 752001) && log.bytes[0] == 9 && log.bytes[8] == 100);
	assert(receive(&s, imu, 64, 1750000) == GS_IMU);
	assert(!service(&s, 1752000) && log.bytes[0] == 9 && log.bytes[8] == 0);
	assert(service(&s, 2750001) == -ETIMEDOUT);
	assert(!stop_motors(&s) && log.bytes[0] == 9 && log.bytes[8] == 0);
}

static void features(void)
{
	struct session s = {0};
	struct uhid_event req = {.type = UHID_GET_REPORT}, out;
	unsigned int sizes[256] = {[5] = 41, [9] = 20, [32] = 64};
	edge_create(&out);
	assert(out.type == UHID_CREATE2 && out.u.create2.product == 0x0df2);
	for (int i = 0; i < 256; i++) {
		req.u.get_report.id = 123;
		req.u.get_report.rnum = i;
		assert(edge_event(&s, &req, 0, &out));
		assert(out.type == UHID_GET_REPORT_REPLY);
		assert(out.u.get_report_reply.id == 123);
		assert(out.u.get_report_reply.size == sizes[i]);
		assert(!!out.u.get_report_reply.err == !sizes[i]);
	}
}

int main(void)
{
	guard_tests();
	session_tests();
	features();
	puts("PASS: receiver checks, USB startup, watchdog, 32 button combinations, motion, rumble, HID features");
}
