# gs-user

An experimental foreground driver for one GameSir G7 Pro receiver. It uses
libusb and the Linux UHID interface. The app never installs a kernel module,
edits boot files, blacklists xpad, updates firmware or writes profiles. The
kernel may automatically load its own HID modules as it would for a USB pad.

**Start with games, Steam and configuration tools closed.** Keep a keyboard
available. The receiver temporarily disappears from xpad and a virtual
DualSense Edge appears. Games can show PlayStation button prompts. A crash
can interrupt input and may require unplugging and reconnecting the receiver.

## Build on Arch or CachyOS

Install any missing build dependencies with `sudo pacman -S --needed base-devel libusb sdl3 python`.
Run these commands from the repository root.

```sh
make -C userspace test sdl-check
build/userspace/gs-user --help
```

The default build only needs a C compiler, make, pkg-config and libusb.
The optional sdl-check utility also needs SDL3. The tests use Python 3 to import the saved startup capture.
They compare six USB writes byte for byte, replay recorded motion and pad
reports on a simulated clock, and exercise synthetic inputs. They never open a controller or create a HID device.

## Device access

Power on the controller in 2.4 GHz mode. Only one matching receiver may be
connected. The driver checks the exact product string `GameSir-G7 Pro`,
VID `3537`, PID `1004` or `109c`, and the direct GIP interface 0 layout.
The name matters because the T4 Kaleid also uses `1004`. Mode switching,
Bluetooth, cable and other PIDs are outside this prototype.

Run as your regular desktop user. libusb requires read/write access to the
specific receiver even for the descriptor probe. Virtual output needs
read/write access to `/dev/uhid`. This permission lets programs acting as
your user create virtual devices, including keyboards. Keep it temporary.
Avoid world-writable device rules. Check for existing access first.

```sh
lsusb -d 3537:
# Replace the example path with the bus and device numbers from lsusb.
receiver=/dev/bus/usb/001/008
getfacl -p "$receiver" /dev/uhid
```

If these nodes lack an ACL for your user and are owned by root, an example
temporary grant for this session is below. Skip nodes you can already access.
If UHID is unavailable, check for the distribution's standard uhid module.

```sh
sudo setfacl -m "u:$(id -u):rw" "$receiver" /dev/uhid
build/userspace/gs-user --probe
```

## Try a bounded test first

* `--probe` reads USB descriptors, leaving the interface bound.
* `--check` claims interface 0 for ten seconds, starts input and counts
  packets. It never creates a virtual device.
* `--test` runs for twenty seconds with virtual input enabled.
* `--run` stays in the foreground until Ctrl+C, unplug or a stream error.
  Add `--rumble` to opt into grip vibration. No physical motor commands are
  sent by default.

```sh
build/userspace/gs-user --test
# In another terminal during the test
build/userspace/sdl-check
```

Move both sticks, tilt the pad, then press L4, R4, L5 and R5 separately.
The SDL check opens the first Edge device it sees, so disconnect other Edge
controllers first. It checks for eight seconds of SDL events and reports
sensor counts, peak motion, stick travel and paddle masks. A mask of
`0xf` means all four. Check the pressed mask as well as capability flags.
If successful, start `build/userspace/gs-user --run` before opening your game.
Steam Input or a bundled SDL may present a different set of inputs.

## Stop and recover

Use Ctrl+C and check for the xpad return message. Closing the UHID file
automatically unregisters the virtual pad. libusb requests kernel reattachment
on normal release. A forced kill or a USB reset can skip that step. Replug
the receiver if necessary. xpad can label `1004` as a T4 Kaleid even when
the receiver is the G7 Pro. Restoring xpad does not correct that mismatch.

Remove only the ACL entries added above. Recheck the bus and device numbers
if the receiver was replugged. Unplugging removes that USB node's grant.

```sh
sudo setfacl -x "u:$(id -u)" "$receiver" /dev/uhid
```

## Implementation and limits

The userspace target opts into the `1004` candidate in the shared header.
The kernel build keeps the original ID list. The adapter runs the existing
bounded initialization, heartbeat and packet decoder. It only proceeds to
virtual input after a valid motion report. A second without motion reports
ends the session. Re-run after reconnect or suspend. Mode changes and
automatic reacquisition are deliberately omitted.

The virtual device uses the [Linux UHID API](https://docs.kernel.org/hid/uhid.html)
and an independently written descriptor following the USB report layouts
used by [hid-playstation](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)
and [SDL 3.4.22](https://github.com/libsdl-org/SDL/blob/release-3.4.22/src/joystick/hidapi/SDL_hidapi_ps5.c).
L4/R4 map to the Edge function pair, L5/R5 to the back pair, and Share to
the touchpad click. Output reports are parsed locally. Raw application
commands are never forwarded to the receiver.

* Sticks and triggers are quantized to eight bits. Battery levels are approximate.
* The virtual calibration expresses the upstream [experimental scale](../docs/STEAM_ACCEL_EXTENSION.md)
  of 0.07 degrees/s per count and 8192 counts/g. Physical units and axis
  orientation need verification per model. Timestamps use the host clock.
* Grip rumble stops after one second without a new request. Trigger effects,
  touch position, audio, LEDs and the upstream Control Center are unsupported.
* No latency, polling-rate, game compatibility or suspend reliability claims.
  This branch is experimental and has no signed binary release.
