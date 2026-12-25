// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <libusb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"

static volatile sig_atomic_t quit;

static void interrupted(int signo)
{
	(void)signo;
	quit = 1;
}

static gs_u64 clock_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_BOOTTIME, &ts);
	return (gs_u64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int transfer(void *handle, const gs_u8 *buf, int len)
{
	int actual = 0;
	int rc = libusb_interrupt_transfer(handle, 2, (unsigned char *)buf, len, &actual, 100);
	if (rc || actual != len) {
		fprintf(stderr, "USB OUT %d/%d: %s\n", actual, len, libusb_error_name(rc));
		return -EIO;
	}
	return 0;
}

static int emit(int fd, const struct uhid_event *msg)
{
	ssize_t n = write(fd, msg, sizeof(*msg));
	return n == sizeof(*msg) ? 0 : (n < 0 ? -errno : -EIO);
}

static int virtual_events(struct session *s, int fd, bool *ready)
{
	struct uhid_event in, out;
	/* Bound time spent processing output so USB input stays responsive. */
	for (unsigned int i = 0; i < 16; i++) {
		memset(&in, 0, sizeof(in));
		ssize_t n = read(fd, &in, sizeof(in));
		if (n < 0 && errno == EAGAIN)
			return 0;
		if (n < (ssize_t)sizeof(in.type))
			return n < 0 ? -errno : -EIO;
		if (in.type == UHID_START)
			*ready = true;
		if (in.type == UHID_STOP)
			return -EPIPE;
		if (edge_event(s, &in, clock_us(), &out)) {
			int rc = emit(fd, &out);
			if (rc)
				return rc;
		}
	}
	return 0;
}

static int run(struct session *s, int fd, int seconds)
{
	gs_u64 begin = clock_us(), last = begin, created = 0, published = 0;
	bool ready = false;
	struct uhid_event msg;
	int rc = start(s, begin);
	if (rc < 0)
		return rc;
	while (!quit) {
		gs_u8 data[64];
		int n = 0;
		gs_u64 now = clock_us();
		if (seconds && now - begin >= (gs_u64)seconds * 1000000)
			break;
		rc = service(s, now);
		if (rc < 0)
			return rc;
		if (s->active && fd >= 0) {
			if (!created) {
				edge_create(&msg);
				rc = emit(fd, &msg);
				if (rc)
					return rc;
				created = now;
			}
			rc = virtual_events(s, fd, &ready);
			if (rc)
				return rc;
			if (!ready && now - created > 5000000)
				return -ETIMEDOUT;
		}
		rc = libusb_interrupt_transfer(s->transport, 0x82, data, sizeof(data), &n, 3);
		if (rc && rc != LIBUSB_ERROR_TIMEOUT) {
			fprintf(stderr, "USB IN: %s\n", libusb_error_name(rc));
			return -EIO;
		}
		now = clock_us();
		int kind = n ? receive(s, data, n, now) : 0;
		if (kind < 0)
			return kind;
		if (ready && (kind > 0 || now - published >= 8000)) {
			edge_report(s, now, &msg);
			rc = emit(fd, &msg);
			if (rc)
				return rc;
			published = now;
		}
		if (now - last >= 1000000) {
			fprintf(stderr, "GIP %u, IMU %u, virtual %u, battery %u%%, extras %02x/%02x\n",
			        s->pads, s->samples, s->reports, s->imu.battery,
			        s->imu.extras[0], s->imu.extras[1]);
			last = now;
		}
	}
	if (quit)
		return 0;
	if (!s->pads)
		fprintf(stderr, "No ordinary pad input recorded. Move a stick during the test.\n");
	return s->active && s->pads && (fd < 0 || s->reports) ? 0 : -ENODATA;
}

static bool describe(libusb_device *device, struct gs_boot_device *d)
{
	struct libusb_device_descriptor desc;
	struct libusb_config_descriptor *cfg;
	if (libusb_get_device_descriptor(device, &desc) || desc.idVendor != 0x3537 ||
	    (desc.idProduct != 0x1004 && desc.idProduct != 0x109c) ||
	    libusb_get_active_config_descriptor(device, &cfg))
		return false;
	/* Single handle, single enumeration, no bootstrap across replug. */
	*d = (struct gs_boot_device){
		.vid = desc.idVendor, .pid = desc.idProduct,
		.configuration = cfg->bConfigurationValue,
		.port = (uintptr_t)device, .instance = (uintptr_t)device, .enumerated_us = clock_us()
	};
	for (unsigned int i = 0; i < cfg->bNumInterfaces; ++i) {
		const struct libusb_interface *intf = &cfg->interface[i];
		if (intf->num_altsetting != 1)
			continue;
		const struct libusb_interface_descriptor *a = intf->altsetting;
		if (a->bInterfaceNumber || a->bAlternateSetting || a->bNumEndpoints != 2)
			continue;
		d->interface_class = a->bInterfaceClass;
		d->subclass = a->bInterfaceSubClass;
		d->protocol = a->bInterfaceProtocol;
		for (int j = 0; j < 2; j++) {
			const struct libusb_endpoint_descriptor *ep = &a->endpoint[j];
			if (ep->bEndpointAddress == 0x82) {
				d->in_ep = ep->bEndpointAddress;
				d->in_type = ep->bmAttributes;
				d->in_interval = ep->bInterval;
				d->in_size = ep->wMaxPacketSize;
			} else if (ep->bEndpointAddress == 2) {
				d->out_ep = ep->bEndpointAddress;
				d->out_type = ep->bmAttributes;
				d->out_interval = ep->bInterval;
				d->out_size = ep->wMaxPacketSize;
			}
		}
	}
	libusb_free_config_descriptor(cfg);
	return gs_boot_supported(d);
}

/* Match the USB enumeration as well as the port. Do not displace a
 * third-party driver, even if its interface descriptors are identical. */
static bool owns_xpad(libusb_device *device)
{
	gs_u8 ports[8];
	int count = libusb_get_port_numbers(device, ports, sizeof(ports));
	if (count < 1)
		return false;
	char path[128], attr[160], target[256];
	int len = snprintf(path, sizeof(path), "/sys/bus/usb/devices/%u", libusb_get_bus_number(device));
	for (int i = 0; i < count; i++)
		len += snprintf(path + len, sizeof(path) - len, "%c%u", i ? '.' : '-', ports[i]);
	snprintf(attr, sizeof(attr), "%s/devnum", path);
	FILE *file = fopen(attr, "r");
	if (!file)
		return false;
	unsigned int address;
	bool same = fscanf(file, "%u", &address) == 1 && address == libusb_get_device_address(device);
	fclose(file);
	snprintf(attr, sizeof(attr), "%s:1.0/driver", path);
	ssize_t n = readlink(attr, target, sizeof(target) - 1);
	if (!same || n < 0)
		return false;
	target[n] = 0;
	const char *driver = strrchr(target, '/');
	return driver && !strcmp(driver, "/xpad");
}

static int connect_pad(struct session *s, libusb_device *device, bool probe, bool check, int seconds)
{
	struct libusb_device_descriptor desc;
	libusb_device_handle *handle;
	unsigned char product[256] = {0};
	int fd = -1, result = 1, rc;
	if (libusb_get_device_descriptor(device, &desc))
		return 1;
	fprintf(stderr, "Candidate %04x:%04x, USB revision %04x at %03d/%03d\n",
	        desc.idVendor, desc.idProduct, desc.bcdDevice,
	        libusb_get_bus_number(device), libusb_get_device_address(device));
	rc = libusb_open(device, &handle);
	if (rc) {
		fprintf(stderr, "USB open: %s. No interface claimed.\n", libusb_error_name(rc));
		return 1;
	}
	if (!desc.iProduct || libusb_get_string_descriptor_ascii(handle, desc.iProduct,
	                                product, sizeof(product)) < 0 ||
	    !candidate(&s->dev, (char *)product)) {
		fprintf(stderr, "Missing or unexpected product string. Refusing this device.\n");
		goto close;
	}
	fprintf(stderr, "Verified %s, GIP interface 0, interrupt IN 82 / OUT 02.\n", product);
	if (probe) {
		result = 0;
		goto close;
	}
	if (!check) {
		fd = open("/dev/uhid", O_RDWR | O_CLOEXEC | O_NONBLOCK);
		if (fd < 0) {
			perror("/dev/uhid");
			goto close;
		}
	}
	if (quit || !owns_xpad(device)) {
		fprintf(stderr, "No matching xpad binding. No interface claimed.\n");
		goto close;
	}
	rc = libusb_set_auto_detach_kernel_driver(handle, 1);
	if (!rc)
		rc = libusb_claim_interface(handle, 0);
	if (rc) {
		fprintf(stderr, "Cannot claim interface 0: %s\n", libusb_error_name(rc));
		goto close;
	}
	s->transport = handle;
	s->dev.exclusive = 1;
	fprintf(stderr, "Claimed interface 0. Move a stick to check input. Ctrl+C stops.\n");
	rc = run(s, fd, seconds);
	if (rc)
		fprintf(stderr, "Session failed: %s (startup step %u)\n", strerror(-rc), s->boot.step);
	result = rc ? 1 : 0;
	if (stop_motors(s))
		result = 1;
	if (fd >= 0) {
		close(fd);
		fd = -1;
	}
	rc = libusb_release_interface(handle, 0);
	if (rc || !owns_xpad(device)) {
		fprintf(stderr, "Stock driver return unconfirmed. Replug the receiver if needed.\n");
		result = 1;
	} else {
		fprintf(stderr, "Interface 0 returned to xpad.\n");
	}
close:
	if (fd >= 0)
		close(fd);
	libusb_close(handle);
	return result;
}

int main(int argc, char **argv)
{
	bool probe = argc == 2 && !strcmp(argv[1], "--probe");
	bool check = argc == 2 && !strcmp(argv[1], "--check");
	bool live = argc >= 2 && !strcmp(argv[1], "--run");
	bool test = argc == 2 && !strcmp(argv[1], "--test");
	bool rumble = live && argc == 3 && !strcmp(argv[2], "--rumble");
	if (!probe && !check && !test && !(live && (argc == 2 || rumble))) {
		puts("gs-user --probe | --check | --test | --run [--rumble]\n"
		     "Probe reads descriptors only. Check claims USB for 10s. Test adds UHID for 20s.\n"
		     "Run until Ctrl+C. Only use with a powered-on G7 Pro and games closed at startup.");
		return argc == 1 || (argc == 2 && !strcmp(argv[1], "--help")) ? 0 : 2;
	}
	if (geteuid() == 0) {
		fprintf(stderr, "Run as a normal user with access to the device nodes.\n");
		return 1;
	}
	signal(SIGINT, interrupted);
	signal(SIGTERM, interrupted);
	signal(SIGHUP, interrupted);
	signal(SIGPIPE, SIG_IGN);
	libusb_context *ctx;
	libusb_device **devices;
	int rc = libusb_init(&ctx);
	if (rc) {
		fprintf(stderr, "libusb: %s\n", libusb_error_name(rc));
		return 1;
	}
	ssize_t count = libusb_get_device_list(ctx, &devices);
	struct session session = {.send = transfer, .clock_us = clock_us, .rumble = rumble};
	libusb_device *selected = NULL;
	int result = 1;
	for (ssize_t i = 0; i < count; i++) {
		struct gs_boot_device d;
		if (!describe(devices[i], &d))
			continue;
		if (selected) {
			fprintf(stderr, "Multiple candidates. Connect only one receiver.\n");
			goto done;
		}
		selected = devices[i];
		session.dev = d;
	}
	if (selected)
		result = connect_pad(&session, selected, probe, check, check ? 10 : test ? 20 : 0);
	else
		fprintf(stderr, "No compatible G7 Pro receiver in direct GIP mode (1004/109c).\n");
done:
	if (count >= 0)
		libusb_free_device_list(devices, 1);
	libusb_exit(ctx);
	return result;
}
