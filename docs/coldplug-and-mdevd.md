<!-- SPDX-License-Identifier: 0BSD -->

# plugd, mdevd, and Coldplug Interplay

This document describes how `plugd` (Curve Linux's fork of `libudev-zero` 1.0.5,
ADR 0025) interacts with `mdevd` 0.1.8.2 (`skalibs` 2.16.0.0) and `runit` 2.3.1
(ADR 0017, ADR 0037).

## Build configuration

Build `plugd` with Meson so symbol versioning (`libudev.sym`) is enabled and
`usb.ids` lookup remains disabled until a permitted source is adopted
(ADR 0025 D15):

```sh
meson setup build --prefix=/usr \
    -Dsymbol-versioning=enabled \
    -Dusb-ids-path=/nonexistent
ninja -C build
meson test -C build
```

## Hotplug netlink rebroadcast (`mdevd -O 4`)

`plugd`'s `udev_monitor_new_from_netlink(udev, "udev")` listens on
`NETLINK_KOBJECT_UEVENT` multicast group `0x4` (`UDEV_MONITOR_NLGRP`), not on
kernel group `0x1`, so consumers do not race ahead of device-node creation and
permission changes.

`mdevd` runs under `runit` with `-O 4`:

```sh
# Example mdevd service invocation
exec mdevd -v 2 -O 4 -D 3 -f /etc/mdev.conf
```

After processing each kernel uevent and applying `/etc/mdev.conf`, `mdevd`
rebroadcasts the uevent to netlink group `4`, where `plugd` clients receive it.
Because `mdevd -O 4` performs rebroadcast natively, `contrib/helper.c` is not
needed in `/etc/mdev.conf`.

## Coldplug ordering under runit

Two coldplug modes exist in `mdevd`:

1. **`mdevd -C -O 4`** — `mdevd` spawns `mdevd-coldplug` itself when starting.
   Not recommended for Curve's boot sequence: restarting the `mdevd` service
   replays coldplug for all devices, and dependent services have no barrier to
   wait for coldplug completion.
2. **One-shot `mdevd-coldplug -O 4` after `mdevd` readiness (recommended)** —
   `mdevd -D <fd>` writes a newline to `<fd>` once its netlink socket is bound
   and listening. A readiness check waits for that signal, then stage 1 / early
   stage 2 runs `mdevd-coldplug -O 4` once. With `-O 4`, `mdevd-coldplug` does
   not exit until the last triggered uevent has been rebroadcast by `mdevd` to
   group `4`. Later services that open device nodes or listen on `plugd` can be
   ordered after `mdevd-coldplug -O 4` completes.

Note on enumeration vs. coldplug: `plugd`'s `udev_enumerate_scan_devices()`
reads `/sys/dev/block`, `/sys/dev/char`, and `/sys/class/*` directly from
sysfs, so device discovery works as soon as the kernel populates `/sys`.
Running `mdevd-coldplug -O 4` before starting desktop/audio services ensures
`/dev` nodes and `mdev.conf` ownership/permissions exist before those services
open the enumerated devices.

## Verification boundaries

- **Tested in rootless Podman (`curve/base:phase4`):** `mdevd -v 2 -O 4` in a
  nested user and network namespace rebroadcasting real kernel `dummy0` netlink
  `add`/`remove` uevents to a `plugd` monitor client on group `udev` (`0x4`).
- **Deferred to VM boot testing (W14, ADR 0035):** `mdevd-coldplug` writing to
  `/sys/**/uevent`, `mknod` device-node creation and `mdev.conf` permissions,
  and `runit` stage 1/2 readiness ordering. Rootless Podman mounts `/sys`
  read-only and refuses `mknod`.

## Future property layer (`PENDING_NAME_property_layer`)

ADR 0025 item 4 defers a per-device property layer (naming item N13) to a later
decision. Until `PENDING_NAME_property_layer` is named and designed:

- `plugd` sets `ID_SEAT=seat0` only when `ID_SEAT` is not already present on a
  device, and sets USB `ID_*` properties only when unset.
- Once `PENDING_NAME_property_layer` exists, its reader can load per-device
  properties (vendor, serial, tags, seat) ahead of those fallback helpers
  without overriding explicit values.

## `usb.ids` status (ADR 0025 D15)

- `vcrhonek/hwdata` distributes `usb.ids` (no embedded header in the file)
  under `hwdata/LICENSE`: `GPL-2.0-or-later OR XFree86-1.0`. Neither license is
  on Curve's permitted list, so `hwdata`'s `usb.ids` is not shipped.
- Upstream `http://www.linux-usb.org/usb.ids` also contains no embedded license
  header, while `http://www.linux-usb.org/usb-ids.html` states it may be
  distributed under `GPL-2.0-or-later OR BSD-3-Clause` (`BSD-3-Clause` is
  permitted).
- Until Curve adopts a verified `usb.ids` source, `plugd` defaults
  `usb-ids-path` to `/nonexistent`, disabling `udev_hwdb` USB ID lookup.

## Clean-room references (ADR 0029)

All Curve changes in `plugd` were written solely from:

- Upstream `libudev-zero` 1.0.5 source and open pull requests 69 and 71 (ISC).
- Public Linux kernel sysfs layout (`/sys/class`, `/sys/dev`, `/sys/bus/usb`,
  ALSA sound card sysfs nodes) and `udev_enumerate_add_match_parent(3)` public
  manual page semantics.
- PipeWire's public `SOUND_INITIALIZED` requirement (MIT).
- `mdevd` 0.1.8.2 documentation (ISC).
