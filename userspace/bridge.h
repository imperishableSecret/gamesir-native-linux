/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <linux/uhid.h>
#include <stdbool.h>
#include "gs_startup.h"
#include "gs_runtime.h"

/* One open USB handle, no device switching or address reuse within a session. */
struct session {
	struct gs_boot_device dev;
	struct gs_startup boot;
	struct gs_runtime rt;
	struct gs_frame pad, imu;
	unsigned int pads, samples, guide, sequence, reports;
	gs_u64 heartbeat, last_imu, rumble_until;
	bool active, rumble, sent_motor;
	void *transport;
	gs_u64 (*clock_us)(void);
	int (*send)(void *, const gs_u8 *, int);
};

bool candidate(const struct gs_boot_device *dev, const char *name);
int start(struct session *s, gs_u64 now);
int receive(struct session *s, const gs_u8 *buf, size_t len, gs_u64 now);
int service(struct session *s, gs_u64 now);
int stop_motors(struct session *s);

void edge_create(struct uhid_event *out);
void edge_report(struct session *s, gs_u64 now, struct uhid_event *out);
bool edge_event(struct session *s, const struct uhid_event *in, gs_u64 now,
                struct uhid_event *out);
