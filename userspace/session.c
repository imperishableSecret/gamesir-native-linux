// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <string.h>
#include "bridge.h"

bool candidate(const struct gs_boot_device *dev, const char *name)
{
	return name && !strcmp(name, "GameSir-G7 Pro") &&
	       (dev->pid == 0x1004 || dev->pid == 0x109c) && gs_boot_supported(dev);
}

static gs_u8 next_sequence(struct session *s)
{
	s->sequence = s->sequence % 255 + 1;
	return s->sequence;
}

int start(struct session *s, gs_u64 now)
{
	if (s->dev.pid != 0x1004 && s->dev.pid != 0x109c)
		return -ENODEV;
	return gs_boot_begin(&s->boot, &s->dev, 1, now);
}

int receive(struct session *s, const gs_u8 *buf, size_t len, gs_u64 now)
{
	struct gs_frame f;
	int kind;
	if (!s->active) {
		int ret = gs_boot_input(&s->boot, &s->dev, 0x82, 0, buf, len, now);
		if (ret < 0)
			return ret;
	}
	kind = gs_decode(buf, len, &f);
	if (kind < 0 || kind == GS_PAD_XINPUT)
		return -EPROTO;
	switch (kind) {
	case GS_IMU:
		s->imu = f;
		s->samples++;
		s->last_imu = now;
		break;
	case GS_PAD_GIP:
		s->pad = f;
		s->pads++;
		break;
	case GS_GUIDE:
		s->guide = f.guide;
		if (f.ack) {
			gs_u8 ack[13];
			gs_guide_ack(ack, f.sequence);
			return s->send(s->transport, ack, sizeof(ack));
		}
		break;
	default:
		return 0;
	}
	if (s->active)
		gs_runtime_note_input(&s->rt, kind, now / 1000);
	return kind;
}

static int bootstrap(struct session *s, gs_u64 now)
{
	struct gs_boot_tx tx;
	struct gs_boot_handoff handoff;
	int rc = gs_boot_next(&s->boot, &s->dev, now, &tx);
	if (rc < 0)
		return rc;
	if (rc > 0) {
		rc = s->send(s->transport, tx.data, tx.length);
		if (rc < 0)
			return rc;
		/* The transport returns the completion time separately for the
		 * startup deadline. Offline transports can use the supplied clock. */
		return gs_boot_complete(&s->boot, &s->dev, tx.token, 0, tx.length,
		                        s->clock_us ? s->clock_us() : now);
	}
	if (s->boot.state != GS_BOOT_READY)
		return 0;
	rc = gs_boot_takeover(&s->boot, &s->dev, now, &handoff);
	if (rc < 0)
		return rc;
	rc = gs_runtime_init(&s->rt, s->dev.pid, 1);
	if (rc < 0)
		return rc;
	s->rt.owner = 1;
	rc = gs_runtime_start_persistent(&s->rt, now / 1000);
	if (rc < 0)
		return rc;
	s->sequence = handoff.sequence;
	s->heartbeat = handoff.next_heartbeat_us;
	s->active = true;
	return 0;
}

int service(struct session *s, gs_u64 now)
{
	gs_u8 packet[64];
	int rc;
	if (!s->active)
		return bootstrap(s, now);
	/* Don't keep publishing stuck keys or repeating a stale gyro sample. */
	if (now - s->last_imu > GS_BOOT_FRESH_US)
		return -ETIMEDOUT;
	if (now >= s->heartbeat) {
		gs_heartbeat(packet, next_sequence(s));
		rc = s->send(s->transport, packet, 64);
		if (rc < 0)
			return rc;
		s->heartbeat = now + GS_BOOT_HEARTBEAT_US;
	}
	if (s->rumble_until && now >= s->rumble_until) {
		gs_runtime_rumble(&s->rt, 0, 0, now / 1000);
		s->rumble_until = 0;
	}
	if (s->rumble && gs_runtime_tick(&s->rt, now / 1000)) {
		if (gs_haptic_packet(packet, next_sequence(s), &s->rt.motors, now / 1000) < 0)
			return -EPROTO;
		s->sent_motor = true;
		s->rt.dirty = 0;
		return s->send(s->transport, packet, 13);
	}
	return 0;
}

int stop_motors(struct session *s)
{
	gs_u8 packet[13], zero[4] = {0};
	if (!s->sent_motor)
		return 0;
	gs_motor_packet(packet, next_sequence(s), zero);
	return s->send(s->transport, packet, sizeof(packet));
}
