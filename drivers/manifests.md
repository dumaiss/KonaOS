# Resident driver manifests

System selection reads these `kos-driver-1` manifests. Dependencies name endpoint classes and instances. The checker resolves them in load order and emits the resulting numbers, linked entry addresses and prepared CODE/DATA bindings for the recovery loader. Drivers that retain dependency numbers copy them from the reused init array.

The production compile and placement declarations live in [config/residency.json](../config/residency.json). The manifest supplies optional `boot` and `init` entries as linked symbol names. The checked placement owns compile inputs and all CODE and DATA extents. The MOD carries the link-bound publication metadata. See [driver binding records](../docs/module-format.md) and [the callback interface](include/driver.h).

| Manifest | Endpoint dispatch / publications | Required dependencies | Additional placement and lifecycle |
|---|---|---|---|
| [console-serial](console/console-serial.json) | CONSOLE, `console_driver_dispatch`, `/dev/console` object0 | SERIAL | CODE and primary DATA; init `console_driver_init`; compiled serial branch shares input/output endpoint |
| [console-v9958-hid](console/console-v9958-hid.json) | CONSOLE, same dispatch/publication | INPUT, VIDEO, SERIAL | CODE and primary DATA; dependency order selects input/output/rescue; no runtime fallback |
| [hid](hid/hid.json) | INPUT `hid_driver_dispatch` at `/dev/input/keyboard`, MOUSE `hid_mouse_dispatch` at `/dev/input/mouse`, both object0 | IOC | CODE and primary DATA; one shared `hid_driver_init`; no IRQ/event declaration |
| [ioc](ioc/ioc.json) | IOC `ioc_driver_dispatch`, `/dev/ioc` object0 and `/dev/rtclock` object1 | None | CODE and primary DATA, boot `ioc_boot_entry`; init `ioc_driver_init`; release notification declared |
| [iocfat](iocfat/iocfat.json) | FS `iocfat_dispatch`, `/fs` object0 | IOC | FILE CODE, primary and extension DATA, cache extent; init `iocfat_init`; cache extent is owned by dispatched endpoint |
| [joy](joy/joy.json) | JOY `joy_driver_dispatch`, `/dev/input/joy/0` object0 and `/dev/input/joy/1` object1 | None | Assembly CODE; no init, state, release or events |
| [sio](sio/sio.json) | SERIAL `sio_driver_dispatch`, `/dev/serial/0` object0 | None | CODE and primary DATA, boot `sio_boot_entry`; init `sio_driver_init`; release notification declared |
| [sound](sound/sound.json) | SOUND `sound_driver_dispatch`, `/dev/sound` object0 | None | CODE and primary DATA; init `sound_driver_init`; release notification declared |
| [timer](timer/timer.json) | TIMER `timer_driver_dispatch`, `/dev/timer` object0 | None | CODE and primary DATA, boot `timer_boot_entry`; init `timer_driver_init`; release and events declared |
| [v9958](v9958/v9958.json) | VIDEO `v9958_driver_dispatch`, `/dev/video` object0 | None | UI CODE, primary DATA, boot `v9958_boot_entry`, and a page-zero font and expansion extent; init `v9958_driver_init`; release/events declared |

All declared endpoints have instance0, version1 and explicit flags0. Optional
`release` and `events` booleans augment endpoint capabilities during packing;
flags0 alone does not mean that those capabilities are absent. Publications
are distinct from endpoint records: HID has two endpoints, while IOC and JOY
publish multiple objects of one endpoint. The `/fs` publication selects the
filesystem route rather than a `/dev` table row.

Mapped V9958 font bytes are immutable and scanline-major, eight 256-byte pages;
its six expansion pages are mutable init-built BSS. The reviewable CP850 bitmap
source assets preserve glyph comments and bytes; `tools/fontpack.py` produces the
paged include. IOCFAT bulk storage is 32×512-byte blocks followed by 8×128-byte path
records, reached through endpoint-bound bulk callbacks, not a raw caller pointer.
